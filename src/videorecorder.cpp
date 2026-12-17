#include "videorecorder.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QtEndian>
#include <cmath>
#include <stdexcept>

namespace {
void put32(QByteArray &b,quint32 n) {char v[4];qToLittleEndian(n,v);b.append(v,4);}
void put16(QByteArray &b,quint16 n) {char v[2];qToLittleEndian(n,v);b.append(v,2);}
void writeAll(QFile &f,const QByteArray &b) {
    if(f.write(b)!=b.size()) throw std::runtime_error((f.fileName()+": "+f.errorString()).toStdString());
}
QByteArray csvCell(const QJsonValue &v) {
    QString s=v.isString()?v.toString():v.isBool()?(v.toBool()?"1":"0"):
        v.isDouble()?QString::number(v.toInteger()):QString();
    s.replace('"',"\"\"");return ('"'+s+'"').toUtf8();
}
const QStringList fields={"saved_frame_index","video_file","video_frame_index","host_mono_ns","capture_session",
    "local_receive_index","device_frame_seq","device_unix_us","device_utc","source","parse_state","frame_time_valid","sequence_gap"};
QByteArray csvRow(const QJsonObject &o) {
    QByteArray row;for(const auto &key:fields){if(!row.isEmpty())row+=',';row+=csvCell(o.value(key));}return row+'\n';
}

// Classic RIFF AVI, one MJPG stream. Each file is finalized with idx1 and
// rolled over well below the 32-bit RIFF limit. Original JPEG/APP0 bytes remain
// unchanged. The CSV, not the AVI playback timebase, defines sample time.
class Avi {
public:
    QFile file;
    QString name;
    quint32 frames=0,maxSample=0;
    qint64 moviSize=0,moviType=0,mainHeader=0,streamHeader=0,firstNs=0,lastNs=0;
    double nominalFps=60;
    struct Index {quint32 offset,size;};QVector<Index> index;
    void patch(qint64 at,quint32 value) {
        const auto end=file.pos();if(!file.seek(at))throw std::runtime_error("AVI seek failed");
        QByteArray b;put32(b,value);writeAll(file,b);if(!file.seek(end))throw std::runtime_error("AVI seek failed");
    }
    qint64 begin(const char *kind) {writeAll(file,QByteArray(kind,4)+QByteArray(4,0));return file.pos()-4;}
    void end(qint64 sizeAt) {patch(sizeAt,quint32(file.pos()-sizeAt-4));}
    void open(const QString &directory,int part,QSize size,double fps) {
        name=QStringLiteral("video_%1.avi").arg(part,4,10,QChar('0'));
        file.setFileName(QDir(directory).filePath(name));
        if(!file.open(QIODevice::WriteOnly|QIODevice::Truncate))throw std::runtime_error(file.errorString().toStdString());
        frames=maxSample=0;firstNs=lastNs=0;index.clear();nominalFps=fps;
        writeAll(file,"RIFF"+QByteArray(4,0)+"AVI ");
        const auto hdrl=begin("LIST");writeAll(file,"hdrl");
        const auto avih=begin("avih");mainHeader=file.pos();
        QByteArray h;for(quint32 n:{quint32(std::llround(1e6/fps)),0U,0U,0U,0U,0U,1U,0U,
            quint32(size.width()),quint32(size.height()),0U,0U,0U,0U})put32(h,n);
        writeAll(file,h);end(avih);
        const auto strl=begin("LIST");writeAll(file,"strl");
        const auto strh=begin("strh");streamHeader=file.pos();h="vidsMJPG";
        for(quint32 n:{0U,0U,0U,1000000U,quint32(std::llround(fps*1e6)),0U,0U,0U,0xffffffffU,0U})put32(h,n);
        put16(h,0);put16(h,0);put16(h,quint16(size.width()));put16(h,quint16(size.height()));
        writeAll(file,h);end(strh);
        const auto strf=begin("strf");h.clear();put32(h,40);put32(h,quint32(size.width()));put32(h,quint32(size.height()));
        put16(h,1);put16(h,24);h+="MJPG";put32(h,quint32(size.width()*size.height()*3));
        for(int i=0;i<4;++i)put32(h,0);
        writeAll(file,h);end(strf);end(strl);end(hdrl);
        moviSize=begin("LIST");moviType=file.pos();writeAll(file,"movi");
    }
    qint64 projectedSize(qsizetype bytes) const {return file.pos()+8+bytes+(bytes&1)+8+16LL*(frames+1);}
    void append(const QByteArray &jpeg,qint64 ns) {
        const auto offset=file.pos()-moviType;
        QByteArray h="00dc";put32(h,quint32(jpeg.size()));writeAll(file,h);writeAll(file,jpeg);
        if(jpeg.size()&1)writeAll(file,QByteArray(1,0));
        index.append({quint32(offset),quint32(jpeg.size())});maxSample=qMax(maxSample,quint32(jpeg.size()));
        if(!frames)firstNs=ns;
        lastNs=ns;++frames;
    }
    void close() {
        if(!file.isOpen())return;
        end(moviSize);const auto idx=begin("idx1");
        QByteArray b;b.reserve(index.size()*16);
        for(const auto &entry:index){b+="00dc";put32(b,0x10);put32(b,entry.offset);put32(b,entry.size);}writeAll(file,b);end(idx);
        double fps=nominalFps;
        if(frames>1&&lastNs>firstNs)fps=(frames-1)*1e9/(lastNs-firstNs);
        fps=qBound(.001,fps,1000.0);
        patch(mainHeader,quint32(std::llround(1e6/fps)));patch(mainHeader+12,0x10);patch(mainHeader+16,frames);patch(mainHeader+28,maxSample);
        patch(streamHeader+24,quint32(std::llround(fps*1e6)));patch(streamHeader+32,frames);patch(streamHeader+36,maxSample);
        patch(4,quint32(file.size()-8));if(!file.flush())throw std::runtime_error("AVI flush failed");file.close();
    }
};
}

QJsonObject VideoRecorder::State::json() const {
    return {{"active",active},{"finalizing",finalizing},{"directory",directory},{"error",error},
        {"received_frames",qint64(received)},{"video_frames",qint64(videoEnabled?written:0)},{"timestamp_rows",qint64(indexed)},
        {"recording_mode",videoEnabled?"video_and_text":"text_only"},
        {"dropped_frames",qint64(dropped)},{"device_sequence_missing",qint64(sequenceMissing)},{"device_sequence_duplicates",qint64(duplicates)},
        {"queued_bytes",queuedBytes},{"jpeg_bytes_written",writtenBytes},{"segments",segments},
        {"peak_queued_bytes",peakQueuedBytes},{"max_frame_write_ms",maxWriteMs},{"max_segment_close_ms",maxSegmentCloseMs},
        {"start_host_mono_ns",QString::number(startNs)},{"end_host_mono_ns",QString::number(endNs)},
        {"complete",!active&&error.isEmpty()&&dropped==0&&written==indexed&&written>0}};
}
VideoRecorder::~VideoRecorder(){stop();if(m_worker.joinable())m_worker.join();}
bool VideoRecorder::start(const Options &o,QString *error) {
    {std::lock_guard lock(m_mutex);if(m_state.active){if(error)*error=QStringLiteral("上一轮录制仍在保存");return false;}}
    if(o.directory.isEmpty()||o.size.width()<=0||o.size.height()<=0||o.size.width()>32767||o.size.height()>32767||
       !std::isfinite(o.nominalFps)||o.nominalFps<=0||o.nominalFps>1000||o.segmentBytes<1024||o.segmentBytes>1500LL*1024*1024||o.queueBytes<1024) {
        if(error)*error=QStringLiteral("录制参数无效");
        return false;
    }
    if(m_worker.joinable())m_worker.join();
    {std::lock_guard lock(m_mutex);m_options=o;if(!m_options.startNs)m_options.startNs=Protocol::monotonicNs();
        m_state={};m_state.active=true;m_state.videoEnabled=o.recordVideo;m_state.directory=o.directory;m_state.startNs=m_options.startNs;
        m_queue.clear();m_receivedSeconds.clear();m_accept=true;m_finish=false;}
    m_worker=std::thread([this,options=m_options]{run(options);});return true;
}
void VideoRecorder::submit(const QByteArray &jpeg,const Protocol::FrameMetadata &metadata) {
    std::lock_guard lock(m_mutex);if(!m_accept||metadata.receivedNs<m_state.startNs)return;
    ++m_state.received;++m_receivedSeconds[(metadata.receivedNs-m_state.startNs)/1000000000LL];
    qint64 queueCost=jpeg.size();
    if(!m_options.recordVideo) {queueCost=512;for(const auto &part:metadata.app0)queueCost+=part.size();}
    const bool overflow=queueCost>m_options.queueBytes-m_state.queuedBytes;
    if(overflow||(m_options.recordVideo&&!jpeg.startsWith(QByteArray::fromHex("ffd8")))) {
        ++m_state.dropped;
        m_state.error=overflow?
            QStringLiteral("采集写盘缓存不足：当前 %1 MiB，当前记录 %2 MiB，上限 %3 MiB；已停止采集，请检查磁盘写速")
                .arg(m_state.queuedBytes/1048576.0,0,'f',2).arg(queueCost/1048576.0,0,'f',2).arg(m_options.queueBytes/1048576.0,0,'f',2):
            QStringLiteral("收到非MJPG样本，已停止录制");
        m_accept=false;m_finish=true;m_state.finalizing=true;m_state.endNs=metadata.receivedNs;
    } else {m_queue.push_back({m_options.recordVideo?jpeg:QByteArray(),metadata,queueCost});m_state.queuedBytes+=queueCost;m_state.peakQueuedBytes=qMax(m_state.peakQueuedBytes,m_state.queuedBytes);}
    m_ready.notify_one();
}
void VideoRecorder::stop(qint64 endNs) {
    std::lock_guard lock(m_mutex);if(!m_state.active)return;
    if(!m_finish){m_state.endNs=endNs?endNs:Protocol::monotonicNs();m_finish=true;}
    m_accept=false;m_state.finalizing=true;m_ready.notify_one();
}
VideoRecorder::State VideoRecorder::state() const {std::lock_guard lock(m_mutex);return m_state;}
void VideoRecorder::run(Options options) {
    Avi avi;QFile frames,headers,compat,fps;QString failure;
    std::map<qint64,quint64> savedSeconds,deviceSeconds;
    quint64 session=0;quint32 lastSequence=0;bool haveSequence=false;
    try {
        const QDir dir(options.directory);
        if(!QDir().mkpath(options.directory))throw std::runtime_error("Cannot create recording directory");
        for(auto item:{qMakePair(&frames,QString("video_frames.csv")),qMakePair(&headers,QString("camera_headers.jsonl")),
            qMakePair(&compat,QString("camera_frames.csv")),qMakePair(&fps,QString("fps_per_second.csv"))}) {
            item.first->setFileName(dir.filePath(item.second));
            if(!item.first->open(QIODevice::WriteOnly|QIODevice::Truncate))throw std::runtime_error(item.first->errorString().toStdString());
        }
        const auto heading=fields.join(',').toUtf8()+'\n';writeAll(frames,heading);writeAll(compat,heading);
        writeAll(fps,"clock,second_start_ns,interval_ns,partial_second,received_frames,saved_frames,saved_fps\n");
        while(true) {
            Sample sample;
            {std::unique_lock lock(m_mutex);m_ready.wait(lock,[this]{return m_finish||!m_queue.empty();});
                if(m_queue.empty()){if(m_finish)break;continue;}
                sample=std::move(m_queue.front());m_queue.pop_front();m_state.queuedBytes-=sample.queueCost;}
            const auto &m=sample.metadata;
            const auto writeStarted=Protocol::monotonicNs();
            if(session&&session!=m.captureSession)throw std::runtime_error("Camera session changed during recording");
            session=m.captureSession;
            if(options.recordVideo&&(!avi.file.isOpen()||(avi.frames&&avi.projectedSize(sample.jpeg.size())>options.segmentBytes))) {
                const auto closeStarted=Protocol::monotonicNs();
                avi.close();int part;{std::lock_guard lock(m_mutex);part=++m_state.segments;
                    m_state.maxSegmentCloseMs=qMax(m_state.maxSegmentCloseMs,(Protocol::monotonicNs()-closeStarted)/1e6);}
                avi.open(options.directory,part,options.size,options.nominalFps);
            }
            int missing=0;
            if(m.sequenceValid&&haveSequence){const quint32 delta=m.sequence-lastSequence;
                std::lock_guard lock(m_mutex);if(!delta)++m_state.duplicates;else if(delta<0x80000000U){missing=int(delta-1);m_state.sequenceMissing+=delta-1;}}
            if(m.sequenceValid){lastSequence=m.sequence;haveSequence=true;}
            auto row=m.json(options.epoch2000);quint64 index;
            {std::lock_guard lock(m_mutex);index=m_state.written;}
            row["saved_frame_index"]=qint64(index);row["video_file"]=avi.name;row["video_frame_index"]=options.recordVideo?QJsonValue(qint64(avi.frames)):QJsonValue();row["sequence_gap"]=missing;
            if(options.recordVideo)avi.append(sample.jpeg,m.receivedNs);
            {std::lock_guard lock(m_mutex);++m_state.written;m_state.writtenBytes+=sample.jpeg.size();}
            const auto bytes=csvRow(row);writeAll(frames,bytes);writeAll(compat,bytes);writeAll(headers,QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n');
            ++savedSeconds[(m.receivedNs-options.startNs)/1000000000LL];
            if(m.frameTimeValid&&!m.referenceOnly)++deviceSeconds[m.unixUs(options.epoch2000)/1000000];
            {std::lock_guard lock(m_mutex);++m_state.indexed;m_state.maxWriteMs=qMax(m_state.maxWriteMs,(Protocol::monotonicNs()-writeStarted)/1e6);}
        }
        avi.close();State final;std::map<qint64,quint64> received;
        {std::lock_guard lock(m_mutex);final=m_state;received=m_receivedSeconds;}
        const qint64 duration=qMax(qint64(1),final.endNs-options.startNs),seconds=(duration+999999999)/1000000000;
        for(qint64 second=0;second<seconds;++second) {
            const qint64 ns=qMin(1000000000LL,duration-second*1000000000LL);
            writeAll(fps,"host_monotonic,"+QByteArray::number(options.startNs+second*1000000000LL)+','+QByteArray::number(ns)+','+
                (ns<1000000000LL?"1":"0")+','+QByteArray::number(received[second])+','+QByteArray::number(savedSeconds[second])+','+
                QByteArray::number(savedSeconds[second]*1e9/ns,'f',6)+'\n');
        }
        for(const auto &entry:deviceSeconds) {
            const bool partial=entry.first==deviceSeconds.begin()->first||entry.first==deviceSeconds.rbegin()->first;
            writeAll(fps,"device_utc,"+QByteArray::number(entry.first*1000000000LL)+",,"+(partial?"1":"0")+",,"+
                QByteArray::number(entry.second)+",\n");
        }
        for(auto *file:{&frames,&headers,&compat,&fps})if(!file->flush())throw std::runtime_error("Timestamp file flush failed");
    } catch(const std::exception &e){failure=QString::fromUtf8(e.what());try{avi.close();}catch(...){} }
    frames.close();headers.close();compat.close();fps.close();
    State final;
    {std::lock_guard lock(m_mutex);if(!failure.isEmpty())m_state.error=failure;
        m_accept=false;m_finish=true;m_state.dropped+=m_queue.size();m_queue.clear();m_state.queuedBytes=0;
        if(!m_state.endNs)m_state.endNs=Protocol::monotonicNs();
        final=m_state;final.active=false;final.finalizing=false;}
    QSaveFile summary(QDir(options.directory).filePath(options.recordVideo?"video_summary.json":"camera_summary.json"));const auto bytes=QJsonDocument(final.json()).toJson();
    if(!summary.open(QIODevice::WriteOnly)||summary.write(bytes)!=bytes.size()||!summary.commit()) {
        std::lock_guard lock(m_mutex);if(m_state.error.isEmpty())m_state.error=QStringLiteral("视频摘要写入失败");
    }
    {std::lock_guard lock(m_mutex);m_state.active=false;m_state.finalizing=false;}
}
