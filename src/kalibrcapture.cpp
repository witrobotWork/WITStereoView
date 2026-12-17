#include "kalibrcapture.h"
#include "jpegdecode.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QDateTime>
#include <QImage>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>

namespace {
void require(bool condition,const QString &message) {
    if(!condition)throw std::runtime_error(message.toUtf8().constData());
}
void writeBytes(QFileDevice &file,const QByteArray &bytes) {
    require(file.write(bytes)==bytes.size(),QStringLiteral("文件写入失败：")+file.fileName());
}
void saveJson(const QString &path,const QJsonObject &object) {
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly),QStringLiteral("无法创建：")+path);
    writeBytes(file,QJsonDocument(object).toJson());
    require(file.commit(),QStringLiteral("提交文件失败：")+path);
}
QJsonObject readJson(const QString &path) {
    QFile file(path);require(file.open(QIODevice::ReadOnly),QStringLiteral("无法读取：")+path);
    QJsonParseError error;const auto doc=QJsonDocument::fromJson(file.readAll(),&error);
    require(error.error==QJsonParseError::NoError&&doc.isObject(),QStringLiteral("JSON 无效：")+path);
    return doc.object();
}
template<class F> void lines(const QString &path,F callback) {
    QFile file(path);require(file.open(QIODevice::ReadOnly),QStringLiteral("无法读取：")+path);
    while(!file.atEnd()) {
        const auto bytes=file.readLine(8*1024*1024);
        QJsonParseError error;const auto doc=QJsonDocument::fromJson(bytes,&error);
        require(error.error==QJsonParseError::NoError&&doc.isObject(),QStringLiteral("JSONL 不完整：")+path);
        callback(doc.object());
    }
    require(file.error()==QFileDevice::NoError,QStringLiteral("读取失败：")+path);
}
QJsonObject distribution(QVector<double> values) {
    if(values.isEmpty())return {};
    std::sort(values.begin(),values.end());
    const auto q=[&](double fraction) {const double p=(values.size()-1)*fraction;const int lo=int(p),hi=qMin(lo+1,int(values.size()-1));return values[lo]+(values[hi]-values[lo])*(p-lo);};
    return {{"count",qint64(values.size())},{"min",values.first()},{"median",q(.5)},{"p05",q(.05)},{"p95",q(.95)},{"max",values.last()},{"p95_minus_p05",q(.95)-q(.05)}};
}
}

KalibrCapture::~KalibrCapture() {stop();wait();}
bool KalibrCapture::start(const QString &directory,QJsonObject manifest,QString *error) {
    if(running()) {if(error)*error=QStringLiteral("采集尚未结束");return false;}
    wait();
    try {
        require(!QFileInfo::exists(directory),QStringLiteral("请使用新的采集目录"));
        require(QDir().mkpath(directory+"/diagnostics/original"),QStringLiteral("无法创建采集目录"));
        std::lock_guard<std::mutex> lock(m_mutex);
        m_directory=directory;m_manifest=manifest;m_error.clear();m_stopReason.clear();m_transport={};m_queue.clear();
        m_queuedBytes=m_peakBytes=m_dropped=m_images=m_records=0;m_startNs=Protocol::monotonicNs();m_endNs=0;
        m_manifest["schema"]="wit.kalibr.capture.v1";m_manifest["started_host_ns"]=m_startNs;
        m_manifest["created_utc"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        m_manifest["image_timestamp_policy"]="per_frame_exposure_midpoint";
        m_manifest["imu_timestamp_policy"]="original_drdy_utc";
        m_manifest["imu_bias_subtracted"]=false;m_manifest["gravity_removed"]=false;
        saveJson(directory+"/session.json",m_manifest);
        m_accept=true;m_running=true;m_thread=std::thread([this]{run();});
        return true;
    }catch(const std::exception &e) {if(error)*error=QString::fromUtf8(e.what());return false;}
}
void KalibrCapture::enqueue(Packet packet) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(!m_accept)return;
    packet.cost=quint64(packet.bytes.size())+quint64(packet.records.size())*2048U+1024U;
    constexpr quint64 capacity=128ULL*1024*1024;
    if(m_queuedBytes+packet.cost>capacity||m_queue.size()>=8192) {++m_dropped;return;}
    m_queuedBytes+=packet.cost;m_peakBytes=qMax(m_peakBytes,m_queuedBytes);
    m_queue.push_back(std::move(packet));m_ready.notify_one();
}
void KalibrCapture::frame(const QByteArray &jpeg,const Protocol::FrameMetadata &metadata) {
    if(!m_accept||metadata.receivedNs<m_startNs)return;
    Packet p;p.image=true;p.bytes=jpeg;p.frame=metadata;enqueue(std::move(p));
}
void KalibrCapture::serial(QByteArrayView bytes,const QVector<QJsonObject> &records) {
    if(!m_accept)return;
    Packet p;p.bytes=bytes.toByteArray();
    for(const auto &record:records)if(record["host_mono_ns"].toInteger()>=m_startNs)p.records.append(record);
    enqueue(std::move(p));
}
void KalibrCapture::stop(const QJsonObject &transport,const QString &reason) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(!m_accept.exchange(false))return;
    m_endNs=Protocol::monotonicNs();m_transport=transport;m_stopReason=reason;m_ready.notify_all();
}
void KalibrCapture::wait() {if(m_thread.joinable())m_thread.join();}
QJsonObject KalibrCapture::status() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return {{"running",m_running.load()},{"accepting",m_accept.load()},{"directory",m_directory},{"error",m_error},
        {"images",qint64(m_images)},{"serial_records",qint64(m_records)},{"queue_bytes",qint64(m_queuedBytes)},
        {"queue_peak_bytes",qint64(m_peakBytes)},{"queue_dropped",qint64(m_dropped)},
        {"elapsed_s",m_startNs?((m_endNs?m_endNs:Protocol::monotonicNs())-m_startNs)/1e9:0}};
}
void KalibrCapture::run() {
    try {
        QDir dir(m_directory+"/diagnostics");
        QFile frames(dir.filePath("frames.jsonl")),serialFile(dir.filePath("serial.jsonl")),raw(dir.filePath("raw.bin"));
        for(auto *f:{&frames,&serialFile,&raw})require(f->open(QIODevice::WriteOnly|QIODevice::NewOnly),QStringLiteral("无法创建：")+f->fileName());
        while(true) {
            Packet packet;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_ready.wait(lock,[this]{return !m_queue.empty()||!m_accept;});
                if(m_queue.empty())break;
                packet=std::move(m_queue.front());m_queue.pop_front();m_queuedBytes-=packet.cost;
            }
            if(packet.image) {
                const auto name=QStringLiteral("original/%1_%2.jpg").arg(packet.frame.captureSession).arg(packet.frame.localIndex,10,10,QChar('0'));
                QFile jpeg(dir.filePath(name));require(jpeg.open(QIODevice::WriteOnly|QIODevice::NewOnly),QStringLiteral("无法保存原始图像：")+name);
                writeBytes(jpeg,packet.bytes);require(jpeg.flush(),QStringLiteral("图像写入失败：")+name);
                auto row=packet.frame.json(m_manifest["epoch2000"].toBool(true));row["original_file"]=name;row["bytes"]=qint64(packet.bytes.size());
                writeBytes(frames,QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n');
                std::lock_guard<std::mutex> lock(m_mutex);++m_images;
            }else {
                writeBytes(raw,packet.bytes);
                QByteArray encoded;
                for(const auto &record:packet.records)encoded+=QJsonDocument(record).toJson(QJsonDocument::Compact)+'\n';
                writeBytes(serialFile,encoded);
                std::lock_guard<std::mutex> lock(m_mutex);m_records+=quint64(packet.records.size());
            }
        }
        require(frames.flush()&&serialFile.flush()&&raw.flush(),QStringLiteral("采集文件刷新失败"));
    }catch(const std::exception &e) {
        std::lock_guard<std::mutex> lock(m_mutex);m_error=QString::fromUtf8(e.what());m_accept=false;m_queue.clear();m_queuedBytes=0;
    }
    try {
        auto report=status();report["running"]=false;report["accepting"]=false;
        {std::lock_guard<std::mutex> lock(m_mutex);report["transport_end"]=m_transport;report["stop_reason"]=m_stopReason;}
        saveJson(m_directory+"/capture_summary.json",report);
    }catch(const std::exception &e) {std::lock_guard<std::mutex> lock(m_mutex);m_error=QString::fromUtf8(e.what());}
    m_running=false;
}

namespace KalibrDataset {
QJsonObject process(const QString &directory,bool prepare) {
    QJsonObject report{{"schema","wit.kalibr.quality.v1"},{"prepared",false},{"physical_sync_accuracy_verified",false}};
    try {
        const QDir root(directory),diagnostics(root.filePath("diagnostics"));
        // A committed export and its successful report are immutable.
        if(QFileInfo::exists(root.filePath("dataset"))) {
            auto existing=readJson(root.filePath("quality.json"));
            existing["existing_export"]=true;return existing;
        }
        auto session=readJson(root.filePath("session.json"));
        const auto capture=readJson(root.filePath("capture_summary.json"));
        if(QFileInfo::exists(root.filePath("confirmations.json"))) {
            const auto review=readJson(root.filePath("confirmations.json"));
            for(const auto &key:{"left_strobe_channel","clock_confirmed","frame_mapping_confirmed","swap_halves"})
                if(review.contains(key))session[key]=review[key];
            report["confirmation_review"]=review;
        }
        const bool staticNoise=session["purpose"]=="static_noise";
        report["purpose"]=session["purpose"];
        QStringList errors,warnings;
        const auto fail=[&](bool condition,const QString &message){if(!condition)errors.append(message);};
        fail(capture["error"].toString().isEmpty(),QStringLiteral("采集发生文件写入错误"));
        fail(capture["queue_dropped"].toInteger()==0,QStringLiteral("采集保存队列溢出，数据不完整"));
        fail(capture["stop_reason"].toString().isEmpty(),QStringLiteral("采集异常结束：")+capture["stop_reason"].toString());
        const int leftChannel=session["left_strobe_channel"].toInt(-1);
        const bool mapping=leftChannel==0||leftChannel==1;
        report["left_strobe_channel"]=leftChannel;
        QJsonArray confirmations;
        if(!staticNoise) {
            if(!mapping)confirmations.append(QStringLiteral("确认 cam0/左目、cam1/右目与 PA15/PB3 接线映射"));
            if(!session["clock_confirmed"].toBool())confirmations.append(QStringLiteral("确认相机与 IMU 同源 PPS/RMC 授时且 STROBE 高电平代表完整曝光"));
            if(!session["frame_mapping_confirmed"].toBool())confirmations.append(QStringLiteral("独立验证视频图像与所配曝光周期的同帧关系"));
        }
        report["pending_confirmations"]=confirmations;
        const auto connection=session["serial_connection_id"].toInteger(),epoch=session["serial_epoch"].toInteger();
        const auto cameraSession=session["capture_session"].toInteger();
        std::array<QVector<QJsonObject>,2> edges;
        quint64 rawCount=0,biasCount=0,statusCount=0,configCount=0;
        qint64 rawFirstUtc=0,rawLastUtc=0;
        bool contextGood=true,configGood=true;
        lines(diagnostics.filePath("serial.jsonl"),[&](const QJsonObject &r){
            contextGood&=r["serial_connection_id"].toInteger()==connection&&r["epoch"].toInteger()==epoch&&r["receive_source"]!="file_replay";
            const auto kind=r["kind"].toString();
            if(kind=="edge") {const int ch=r["channel"].toInt(-1);if(ch==0||ch==1)edges[ch].append(r);}
            else if(kind=="imu") {
                ++rawCount;
                if(r["utc_valid"].toBool()) {
                    const auto t=r["utc_unix_us"].toInteger();
                    if(!rawFirstUtc)rawFirstUtc=t;
                    rawLastUtc=t;
                }
            }
            else if(kind=="imu_bias")++biasCount;
            else if(kind=="status")++statusCount;
            else if(kind=="imu_info") {
                ++configCount;
                configGood&=r["config_verified"].toBool()&&r["accel_range_g"].toInt()==4&&r["gyro_range_dps"].toInt()==500&&
                    r["odr_hz"].toInt()==1600&&r["calibration_version"].toInt()==0;
            }
        });
        fail(contextGood,QStringLiteral("串口重连、时钟会话变化或混入回放数据"));
        fail(configGood&&configCount>0,QStringLiteral("缺少已验证的 ±4g / ±500°/s / 1600Hz 原始配置"));
        struct Cycle {QJsonObject rise,fall,next;int frames=0;};
        std::array<QVector<Cycle>,2> cycles;
        for(int ch=0;ch<2;++ch) {
            const auto &e=edges[ch];
            for(int i=0;i+2<e.size();++i) {
                const auto &a=e[i],&b=e[i+1],&c=e[i+2];
                if(!a["rising"].toBool()||b["rising"].toBool()||!c["rising"].toBool())continue;
                const auto rise=a["utc_unix_us"].toInteger(),fall=b["utc_unix_us"].toInteger(),next=c["utc_unix_us"].toInteger();
                if(!a["utc_valid"].toBool()||!b["utc_valid"].toBool()||!c["utc_valid"].toBool()||!(rise<fall&&fall<next))continue;
                bool good=true;
                for(const auto *r:{&a,&b,&c})good&=!r->value("duplicate").toBool()&&r->value("sequence_gap").toInt()==0;
                good&=quint16(b["seq"].toInt()-a["seq"].toInt())==1&&quint16(c["seq"].toInt()-b["seq"].toInt())==1;
                good&=a["uart_dropped"]==b["uart_dropped"]&&a["uart_dropped"]==c["uart_dropped"]&&
                    a["capture_overruns"]==b["capture_overruns"]&&a["capture_overruns"]==c["capture_overruns"];
                const auto at=a["mcu_ticks"].toString().toULongLong(),bt=b["mcu_ticks"].toString().toULongLong(),ct=c["mcu_ticks"].toString().toULongLong();
                good&=at<bt&&bt<ct;
                if(good)good=std::abs(double(fall-rise)-double(bt-at)/8)<2&&std::abs(double(next-rise)-double(ct-at)/8)<2;
                // Exclude startup/abnormally long pulses, never invent an edge.
                const double nominal=session["nominal_fps"].toDouble(60);
                if(good&&next-rise>=.5e6/nominal&&next-rise<=1.5e6/nominal)cycles[ch].append({a,b,c,0});
            }
        }
        struct Frame {QJsonObject metadata;std::array<int,2> cycle{{-1,-1}};std::array<qint64,2> middle{{0,0}};};
        QVector<Frame> frames;int startupExcluded=0; qint64 firstValid=0;
        bool cameraGood=true;quint32 previousSequence=0;bool havePrevious=false;
        bool sequenceGood=true,timestampGood=true; qint64 previousTime=0;
        lines(diagnostics.filePath("frames.jsonl"),[&](const QJsonObject &r){
            cameraGood&=r["capture_session"].toInteger()==cameraSession;
            const auto t=r["device_unix_us"].toInteger();
            // The camera emits a syntactically valid year-2000 placeholder before PPS lock.
            if(!r["frame_time_valid"].toBool()||r["reference_only"].toBool()||t<=946684801000000LL) {++startupExcluded;return;}
            if(!firstValid)firstValid=t;
            if(t<firstValid+3000000LL) {++startupExcluded;return;}
            sequenceGood&=r["sequence_valid"].toBool();
            const auto seq=quint32(r["device_frame_seq"].toInteger());
            if(havePrevious)sequenceGood&=quint32(seq-previousSequence)==1;
            if(previousTime)timestampGood&=t>previousTime;
            previousSequence=seq;havePrevious=true;previousTime=t;
            Frame frame;frame.metadata=r;
            for(int ch=0;ch<2;++ch) {
                auto &all=cycles[ch];
                const auto it=std::upper_bound(all.begin(),all.end(),t,[](qint64 time,const Cycle &cycle){return time<cycle.rise["utc_unix_us"].toInteger();});
                if(it==all.begin())continue;
                const int index=int(it-all.begin()-1);auto &cycle=all[index];
                const auto rise=cycle.rise["utc_unix_us"].toInteger(),fall=cycle.fall["utc_unix_us"].toInteger(),next=cycle.next["utc_unix_us"].toInteger();
                if(t<next&&t>=fall) {frame.cycle[ch]=index;frame.middle[ch]=rise*1000+(fall-rise)*500;++cycle.frames;}
            }
            frames.append(frame);
        });
        if(!staticNoise) {
            fail(cameraGood,QStringLiteral("采集中相机会话变化"));
            fail(sequenceGood&&timestampGood,QStringLiteral("稳定段视频序号或时间戳不连续"));
            fail(frames.size()>=20,QStringLiteral("授时稳定并预热3秒后，图像不足20帧"));
        }
        QVector<Frame> matched; int boundaryExcluded=0,unmatchedInterior=0;
        std::array<QVector<double>,2> delay,width,offset;QVector<double> skew;
        for(int i=0;i<frames.size();++i) {
            const auto &f=frames[i];bool good=f.metadata["sample_valid"].toBool();
            for(int ch=0;ch<2;++ch)good&=f.cycle[ch]>=0&&(f.cycle[ch]<0||cycles[ch][f.cycle[ch]].frames==1);
            if(!good) {
                if(i==0||i==frames.size()-1)++boundaryExcluded;else ++unmatchedInterior;
                continue;
            }
            matched.append(f);
            const auto time=f.metadata["device_unix_us"].toInteger();
            for(int ch=0;ch<2;++ch) {
                const auto &cycle=cycles[ch][f.cycle[ch]];const auto rise=cycle.rise["utc_unix_us"].toInteger(),fall=cycle.fall["utc_unix_us"].toInteger();
                delay[ch].append(double(time-fall));width[ch].append(double(fall-rise));
                offset[ch].append(double(time*1000-f.middle[ch])/1000);
            }
            skew.append(double(f.middle[0]-f.middle[1])/1000);
        }
        if(!staticNoise) {
            fail(unmatchedInterior==0,QStringLiteral("稳定段存在缺边沿、多帧同周期或无法配对的图像"));
            fail(matched.size()>=20,QStringLiteral("完整双路曝光配对不足20帧"));
        }
        const qint64 start=staticNoise?(rawFirstUtc+3000000LL)*1000:
            (matched.isEmpty()?0:qMin(matched.first().middle[0],matched.first().middle[1]));
        const qint64 end=staticNoise?(rawLastUtc-10000LL)*1000:
            (matched.isEmpty()?0:qMax(matched.last().middle[0],matched.last().middle[1]));
        fail(start>0&&end>start,QStringLiteral("预热后的有效采集区间不足"));
        qint64 firstImu=0,lastImu=0,firstMcu=0,lastMcu=0,previousUtc=0,previousMcu=0;int previousSeq=-1;
        quint64 selected=0,missing=0,invalid=0,saturated=0,gaps=0,nonincreasing=0;
        bool coversStart=false,coversEnd=false;
        QVector<double> intervals;
        lines(diagnostics.filePath("serial.jsonl"),[&](const QJsonObject &r){
            if(r["kind"]!="imu"||start<=0)return;
            const auto utc=r["utc_unix_us"].toInteger(),ns=utc*1000;
            if(!r["utc_valid"].toBool())return;
            if(ns<=start)coversStart=true;
            if(ns>=end)coversEnd=true;
            // Keep 10 ms of measured IMU on both sides for endpoint support.
            if(ns<start-10000000LL||ns>end+10000000LL)return;
            ++selected;const auto mcu=r["mcu_timestamp_us"].toString().toLongLong();const int seq=r["seq"].toInt();
            const int flags=r["flags"].toInt();
            if(r["wire_version"].toInt()!=2||(flags&0x13)!=0x13||!r["data_valid"].toBool()||
               !r["drdy_timestamp_valid"].toBool()||r["accel_raw"].toArray().size()!=3||r["gyro_raw"].toArray().size()!=3)++invalid;
            if(r["saturated"].toBool())++saturated;
            if(r["acquisition_gap"].toBool())++gaps;
            if(previousSeq>=0) {
                const auto delta=quint16(seq-previousSeq);if(delta!=1)missing+=delta?delta-1:1;
                if(utc<=previousUtc||mcu<=previousMcu)++nonincreasing;
                if(std::abs(double(utc-previousUtc)-double(mcu-previousMcu))>2)++invalid;
                intervals.append(double(mcu-previousMcu));
            }else {firstImu=utc;firstMcu=mcu;}
            previousSeq=seq;previousUtc=lastImu=utc;previousMcu=lastMcu=mcu;
        });
        fail(coversStart&&coversEnd,QStringLiteral("IMU 未覆盖首尾图像曝光中点"));
        fail(selected>2&&invalid==0&&saturated==0&&gaps==0&&missing==0&&nonincreasing==0,QStringLiteral("有效区间内 IMU 缺帧、非DRDY、时间异常、无效数据或削顶"));
        const double rate=lastMcu>firstMcu?(selected-1)*1e6/double(lastMcu-firstMcu):0;
        fail(rate>1500&&rate<1700,QStringLiteral("IMU 实测频率与当前1600Hz配置不符"));
        const auto transportStart=session["transport_start"].toObject(),transportEnd=capture["transport_end"].toObject();
        QJsonObject transportDelta;
        for(const auto &key:{"bad_crc","driver_overruns","driver_framing","driver_parity","driver_breaks"}) {
            const auto delta=transportEnd.value(key).toInteger()-transportStart.value(key).toInteger();
            transportDelta[key]=delta;fail(delta==0,QStringLiteral("采集期间通信错误计数变化：")+key);
        }
        if(!staticNoise)warnings<<QStringLiteral("周期窗口配对不能独立证明同帧关系；曝光脉冲时间也包含中断响应误差。");
        warnings<<QStringLiteral("本检查未评估标定板可见性、运动激励、模糊和IMU噪声参数。");
        report["frames_saved"]=qint64(capture["images"].toInteger());report["startup_excluded"]=startupExcluded;
        report["boundary_excluded"]=boundaryExcluded;report["paired_frames"]=qint64(matched.size());report["unmatched_interior"]=unmatchedInterior;
        report["raw_imu_records"]=qint64(rawCount);report["bias_records"]=qint64(biasCount);report["status_records"]=qint64(statusCount);
        report["selected_imu_records"]=qint64(selected);report["imu_missing"]=qint64(missing);report["imu_invalid"]=qint64(invalid);
        report["imu_saturated"]=qint64(saturated);report["imu_gap_flags"]=qint64(gaps);report["imu_nonincreasing"]=qint64(nonincreasing);
        report["imu_measured_rate_hz"]=rate;report["imu_dt_us"]=distribution(intervals);report["transport_delta"]=transportDelta;
        report["range_start_ns"]=QString::number(start);report["range_end_ns"]=QString::number(end);
        report["pa15_minus_pb3_midpoint_us"]=distribution(skew);
        QJsonArray channelReport;
        for(int ch=0;ch<2;++ch)channelReport.append(QJsonObject{{"channel",ch},{"frame_minus_fall_us",distribution(delay[ch])},
            {"exposure_us",distribution(width[ch])},{"frame_minus_midpoint_us",distribution(offset[ch])}});
        report["channels"]=channelReport;
        report["data_checks_passed"]=errors.isEmpty();
        report["ready_for_export"]=errors.isEmpty()&&confirmations.isEmpty();
        report["errors"]=QJsonArray::fromStringList(errors);report["warnings"]=QJsonArray::fromStringList(warnings);
        saveJson(root.filePath("quality.json"),report);
        if(!prepare||!report["ready_for_export"].toBool())return report;
        const auto staging=root.filePath("dataset.partial"),final=root.filePath("dataset");
        require(!QFileInfo::exists(staging)&&!QFileInfo::exists(final),QStringLiteral("导出目录已存在；保留已有结果，请使用新采集目录或先归档该目录"));
        const double tag=session["tag_size_mm"].toDouble()/1000,gap=session["tag_gap_mm"].toDouble()/1000;
        require(staticNoise||(session["tag_columns"].toInt()>=2&&session["tag_rows"].toInt()>=2&&
            std::isfinite(tag)&&std::isfinite(gap)&&tag>0&&gap>0),QStringLiteral("AprilGrid 几何参数无效"));
        require(QDir().mkpath(staging),QStringLiteral("无法创建导出目录"));
        if(!staticNoise)require(QDir().mkpath(staging+"/cam0")&&QDir().mkpath(staging+"/cam1"),QStringLiteral("无法创建图像目录"));
        QFile mappingFile(root.filePath("frame_timestamps.jsonl.partial"));
        require(mappingFile.open(QIODevice::WriteOnly|QIODevice::NewOnly),QStringLiteral("帧对应表已存在或无法创建"));
        QSize eyeSize;
        for(const auto &f:matched) {
            const auto name=f.metadata["original_file"].toString();
            require(name.startsWith("original/")&&!name.contains("..")&&!QDir::isAbsolutePath(name),QStringLiteral("原图路径无效"));
            QFile image(diagnostics.filePath(name));require(image.open(QIODevice::ReadOnly),QStringLiteral("原始图像缺失"));
            const auto decoded=decodeJpegStrict(image.readAll());
            require(!decoded.image.isNull(),QStringLiteral("JPEG完整解码失败：")+decoded.error);
            const auto size=decoded.image.size();
            require(size.width()%2==0,QStringLiteral("视频宽度不能等分为左右目"));
            const QSize half(size.width()/2,size.height());
            if(eyeSize.isEmpty())eyeSize=half;
            require(half==eyeSize&&size.width()==session["width"].toInt()&&size.height()==session["height"].toInt(),QStringLiteral("图像分辨率变化"));
            QJsonObject stamp=f.metadata;QJsonArray cameraTimes;
            for(int eye=0;eye<2;++eye) {
                const int ch=eye==0?leftChannel:1-leftChannel;
                const int sourceHalf=session["swap_halves"].toBool()?1-eye:eye;
                const auto png=QStringLiteral("%1/cam%2/%3.png").arg(staging).arg(eye).arg(f.middle[ch]);
                require(decoded.image.copy(sourceHalf*half.width(),0,half.width(),half.height()).save(png,"PNG",1),QStringLiteral("PNG保存失败"));
                const auto &cycle=cycles[ch][f.cycle[ch]];
                cameraTimes.append(QJsonObject{{"camera",eye},{"strobe_channel",ch},{"exposure_midpoint_ns",QString::number(f.middle[ch])},
                    {"rise_utc_us",cycle.rise["utc_unix_us"]},{"fall_utc_us",cycle.fall["utc_unix_us"]},
                    {"rise_ticks",cycle.rise["mcu_ticks"]},{"fall_ticks",cycle.fall["mcu_ticks"]}});
            }
            stamp["camera_times"]=cameraTimes;
            writeBytes(mappingFile,QJsonDocument(stamp).toJson(QJsonDocument::Compact)+'\n');
        }
        QFile csv(staging+"/imu0.csv");require(csv.open(QIODevice::WriteOnly|QIODevice::NewOnly),QStringLiteral("无法创建 imu0.csv"));
        writeBytes(csv,"timestamp,omega_x,omega_y,omega_z,alpha_x,alpha_y,alpha_z\n");
        lines(diagnostics.filePath("serial.jsonl"),[&](const QJsonObject &r){
            if(r["kind"]!="imu"||!r["utc_valid"].toBool())return;
            const auto ns=r["utc_unix_us"].toInteger()*1000;
            if(ns<start-10000000LL||ns>end+10000000LL)return;
            QStringList row{QString::number(ns)};
            const auto g=r["gyro_raw"].toArray(),a=r["accel_raw"].toArray();
            for(const auto &v:g)row.append(QString::number(v.toDouble()/65.5*3.14159265358979323846/180,'g',17));
            for(const auto &v:a)row.append(QString::number(v.toDouble()/8192*9.80665,'g',17));
            writeBytes(csv,(row.join(',')+'\n').toUtf8());
        });
        require(csv.flush()&&mappingFile.flush(),QStringLiteral("导出文件刷新失败"));csv.close();mappingFile.close();
        if(!staticNoise) {
            QFile target(root.filePath("target.yaml.partial"));require(target.open(QIODevice::WriteOnly|QIODevice::NewOnly),QStringLiteral("无法创建target.yaml"));
            writeBytes(target,QString("target_type: aprilgrid\ntagCols: %1\ntagRows: %2\ntagSize: %3\ntagSpacing: %4\n")
                .arg(session["tag_columns"].toInt()).arg(session["tag_rows"].toInt()).arg(tag,0,'g',17).arg(gap/tag,0,'g',17).toUtf8());
            require(target.flush(),QStringLiteral("target.yaml写入失败"));target.close();
            require(QFile::rename(target.fileName(),root.filePath("target.yaml")),QStringLiteral("target.yaml提交失败"));
        }
        require(QFile::rename(mappingFile.fileName(),root.filePath("frame_timestamps.jsonl")),QStringLiteral("帧对应表提交失败"));
        require(QDir().rename(staging,final),QStringLiteral("导出目录提交失败"));
        report["prepared"]=true;report["dataset_directory"]=final;
        report["eye_width"]=eyeSize.width();report["eye_height"]=eyeSize.height();
        report["imu_first_utc_us"]=QString::number(firstImu);report["imu_last_utc_us"]=QString::number(lastImu);
        report["timestamp_units"]="integer nanoseconds; retained measured precision is microseconds/half-microseconds";
        saveJson(root.filePath("quality.json"),report);
    }catch(const std::exception &e) {
        report["prepared"]=false;report["ready_for_export"]=false;report["processing_error"]=QString::fromUtf8(e.what());
        try{saveJson(QDir(directory).filePath("quality.json"),report);}catch(...){}
    }
    return report;
}
}
