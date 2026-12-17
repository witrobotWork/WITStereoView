#include "serialreceiver.h"
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMap>
#include <limits>

namespace {
std::atomic<quint64> nextSerialScope{0};
QString winError(const QString &what,DWORD error) {return QStringLiteral("%1（Windows 错误 %2）").arg(what).arg(error);}
QString cell(const QJsonValue &v) {
    QString value=v.isString()?v.toString():v.isBool()?(v.toBool()?"1":"0"):v.isDouble()?QString::number(v.toDouble(),'g',17):QString();
    // QJsonValue stores qint64 exactly; do not round host nanoseconds via double.
    if(v.isDouble()) {
        constexpr auto fallback=std::numeric_limits<qint64>::min();
        const auto integer=v.toInteger(fallback);
        if(integer!=fallback)value=QString::number(integer);
    }
    value.replace('"',"\"\""); return '"'+value+'"';
}
QByteArray csv(const QJsonObject &record,const QStringList &fields) {
    QStringList row; for(const auto &field:fields) row.append(cell(record.value(field))); return (row.join(',')+'\n').toUtf8();
}
void countExposureFrames(SerialSnapshot &state,const QJsonObject &status) {
    if(state.status.isEmpty())return;
    const auto previousUptime=state.status.value("uptime_ms").toInteger();
    const auto uptime=status.value("uptime_ms").toInteger();
    // A firmware reboot establishes a fresh baseline within this connection.
    if(previousUptime>uptime&&previousUptime-uptime<0x80000000LL)return;
    const auto previous=state.status.value("channels").toArray();
    const auto current=status.value("channels").toArray();
    for(int ch=0;ch<int(state.exposureFrames.size())&&ch<previous.size()&&ch<current.size();++ch) {
        const auto before=previous[ch].toObject().value("cycles");
        const auto after=current[ch].toObject().value("cycles");
        if(!before.isDouble()||!after.isDouble())continue;
        const quint32 delta=quint32(after.toInteger())-quint32(before.toInteger());
        if(delta<0x80000000U)state.exposureFrames[ch]+=delta;
    }
}
const QStringList imuFields={"host_mono_ns","receive_source","serial_connection_id","seq","epoch","device_time_us","utc_valid","utc_unix_us","utc","simulated","drdy_timestamp_valid","odr_hz","temperature_c","ax_g","ay_g","az_g","gx_dps","gy_dps","gz_dps","sequence_gap",
    "protocol_version","wire_version","time_domain","mcu_timestamp_us","flags","flags_valid","data_valid","saturated","acquisition_gap",
    "temperature_valid","temperature_timestamp_us","config_verified","info_seq","accel_range_g","gyro_range_dps","raw_output_hz","attitude_output_hz","calibration_version","algorithm_id",
    "ax_raw","ay_raw","az_raw","gx_raw","gy_raw","gz_raw","ax_mps2","ay_mps2","az_mps2","gx_radps","gy_radps","gz_radps","duplicate","sequence_discontinuity","timestamp_nonincreasing","utc_unix_us_raw","utc_source"};
const QStringList attitudeFields={"host_mono_ns","receive_source","serial_connection_id","seq","epoch","wire_version","mcu_timestamp_us","flags","flags_valid","valid","initialized","bias_compensated","qw","qx","qy","qz","quaternion_finite","quaternion_norm","quaternion_norm_valid","sequence_gap","duplicate","sequence_discontinuity","timestamp_nonincreasing","raw_hex"};
const QStringList infoFields={"host_mono_ns","receive_source","serial_connection_id","seq","epoch","wire_version","mcu_timestamp_us","flags","flags_valid","temperature_c","temperature_valid","temperature_timestamp_us","config_verified","accel_range_g","gyro_range_dps","odr_hz","raw_output_hz","attitude_output_hz","calibration_version","algorithm_id","sequence_gap","duplicate","raw_hex"};
const QStringList edgeFields={"host_mono_ns","receive_source","serial_connection_id","seq","epoch","channel","pin","rising","mcu_ticks","device_time_us","utc_valid","utc_unix_us","utc","simulated","uart_dropped","capture_overruns","sequence_gap"};
struct SerialLog {
    QFile raw,imu,edge,status,attitude,info,bias,gpioDiag;
    bool active=false;
    void close() {raw.close(); imu.close(); edge.close(); status.close();attitude.close();info.close();bias.close();gpioDiag.close();active=false;}
    bool open(const QString &path,bool rawBinary) {
        close(); QDir dir(path);
        raw.setFileName(dir.filePath("raw.bin")); imu.setFileName(dir.filePath("imu.csv"));
        edge.setFileName(dir.filePath("pwm_edges.csv")); status.setFileName(dir.filePath("status.jsonl"));
        attitude.setFileName(dir.filePath("attitude.csv"));info.setFileName(dir.filePath("imu_info.csv"));
        bias.setFileName(dir.filePath("bias.jsonl"));
        gpioDiag.setFileName(dir.filePath("gpio_inputs.jsonl"));
        if((rawBinary&&!raw.open(QIODevice::WriteOnly|QIODevice::Append))||!imu.open(QIODevice::WriteOnly|QIODevice::Append)||
           !edge.open(QIODevice::WriteOnly|QIODevice::Append)||!status.open(QIODevice::WriteOnly|QIODevice::Append)||
           !attitude.open(QIODevice::WriteOnly|QIODevice::Append)||!info.open(QIODevice::WriteOnly|QIODevice::Append)||
           !bias.open(QIODevice::WriteOnly|QIODevice::Append)||!gpioDiag.open(QIODevice::WriteOnly|QIODevice::Append)) {close(); return false;}
        for(auto item:{qMakePair(&imu,imuFields),qMakePair(&edge,edgeFields),qMakePair(&attitude,attitudeFields),qMakePair(&info,infoFields)}) {
            const auto header=QByteArray::fromHex("efbbbf")+item.second.join(',').toUtf8()+'\n';
            if(item.first->size()==0) {
                if(item.first->write(header)!=header.size()) {close(); return false;}
            } else {
                QFile existing(item.first->fileName());
                if(!existing.open(QIODevice::ReadOnly)||existing.readLine()!=header) {close();return false;}
            }
        }
        active=true;return true;
    }
    bool write(QByteArrayView bytes,const QVector<QJsonObject> &records) {
        if(!active) return true;
        if(raw.isOpen()&&raw.write(bytes.data(),bytes.size())!=bytes.size()) return false;
        QByteArray imus,edges,statuses,attitudes,infos,biases,gpioRows;
        for(auto record:records) {
            if(record["utc_valid"].toBool()) record["utc"]=Protocol::utcText(record["utc_unix_us"].toInteger());
            const auto kind=record["kind"].toString();
            if(kind=="imu") {
                const auto a=record["accel_g"].toArray(),g=record["gyro_dps"].toArray();
                for(int i=0;i<3;++i) {record[QStringList{"ax_g","ay_g","az_g"}[i]]=a[i]; record[QStringList{"gx_dps","gy_dps","gz_dps"}[i]]=g[i];}
                for(const auto &group:{"accel_raw","gyro_raw","accel_mps2","gyro_radps"}) {
                    const auto values=record.value(group).toArray();
                    const QString prefix=QString::fromLatin1(group).startsWith("accel")?"a":"g";
                    const QString suffix=QString::fromLatin1(group).section('_',1);
                    for(int i=0;i<values.size()&&i<3;++i)record[prefix+QString("xyz")[i]+"_"+suffix]=values[i];
                }
                imus+=csv(record,imuFields);
            } else if(kind=="edge") {const auto exact=record.value("device_time_us_exact"); record["device_time_us"]=exact; edges+=csv(record,edgeFields);}
            else if(kind=="attitude") {
                const auto q=record["q_wxyz"].toArray();
                for(int i=0;i<q.size()&&i<4;++i)record[QStringList{"qw","qx","qy","qz"}[i]]=q[i];
                attitudes+=csv(record,attitudeFields);
            } else if(kind=="imu_info")infos+=csv(record,infoFields);
            else if(kind=="imu_bias")biases+=QJsonDocument(record).toJson(QJsonDocument::Compact)+'\n';
            else if(kind=="gpio_input_diag")gpioRows+=QJsonDocument(record).toJson(QJsonDocument::Compact)+'\n';
            else if(kind=="status")statuses+=QJsonDocument(record).toJson(QJsonDocument::Compact)+'\n';
        }
        return imu.write(imus)==imus.size()&&edge.write(edges)==edges.size()&&status.write(statuses)==statuses.size()&&
            attitude.write(attitudes)==attitudes.size()&&info.write(infos)==infos.size()&&bias.write(biases)==biases.size()&&gpioDiag.write(gpioRows)==gpioRows.size();
    }
};
}
SerialReceiver::~SerialReceiver() {stop(); wait();}
void SerialReceiver::setRecordObserver(RecordObserver observer) {
    QMutexLocker lock(&m_observerMutex);
    m_recordObserver=std::move(observer);
}
QVector<QPair<QString,QString>> SerialReceiver::ports() {
    QMap<int,QPair<QString,QString>> result;
    const QRegularExpression pattern(QStringLiteral("\\b(COM(\\d+))\\b"),QRegularExpression::CaseInsensitiveOption);
    HDEVINFO devices=SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS,nullptr,nullptr,DIGCF_PRESENT);
    if(devices!=INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA info{}; info.cbSize=sizeof(info);
        for(DWORD i=0;SetupDiEnumDeviceInfo(devices,i,&info);++i) {
            wchar_t name[1024]{}; DWORD type=0;
            if(SetupDiGetDeviceRegistryPropertyW(devices,&info,SPDRP_FRIENDLYNAME,&type,reinterpret_cast<BYTE*>(name),sizeof(name),nullptr)) {
                const QString description=QString::fromWCharArray(name); const auto match=pattern.match(description);
                if(match.hasMatch()) result[match.captured(2).toInt()]={match.captured(1).toUpper(),description};
            }
        }
        SetupDiDestroyDeviceInfoList(devices);
    }
    HKEY key=nullptr;
    if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"HARDWARE\\DEVICEMAP\\SERIALCOMM",0,KEY_QUERY_VALUE,&key)==ERROR_SUCCESS) {
        for(DWORD i=0;;++i) {
            wchar_t name[512]{},value[512]{}; DWORD nameSize=512,bytes=sizeof(value),type=0;
            const auto code=RegEnumValueW(key,i,name,&nameSize,nullptr,&type,reinterpret_cast<BYTE*>(value),&bytes);
            if(code==ERROR_NO_MORE_ITEMS) break;
            if(code!=ERROR_SUCCESS||type!=REG_SZ) continue;
            const auto match=pattern.match(QString::fromWCharArray(value));
            if(match.hasMatch()&&!result.contains(match.captured(2).toInt())) result[match.captured(2).toInt()]={match.captured(1).toUpper(),QString::fromWCharArray(value)};
        }
        RegCloseKey(key);
    }
    QVector<QPair<QString,QString>> out; for(const auto &port:result) out.append(port); return out;
}
bool SerialReceiver::begin(const QString &port,int baud,const QString &replayPath,std::function<qint64()> startFrameCounts) {
    if(isRunning()) return false;
    const auto connection=++nextSerialScope;
    {QMutexLocker lock(&m_mutex); m_state=SerialSnapshot(); m_state.connectionId=connection; m_state.port=port; m_state.baud=baud; m_state.replay=!replayPath.isEmpty(); m_replayPath=replayPath; m_startFrameCounts=std::move(startFrameCounts); m_history.clear(); m_plotSamples.clear(); m_exposureEdges.clear(); m_imuRecords.clear();}
    m_stop=false; start(); return true;
}
void SerialReceiver::stop() {
    // Reads have a finite 5 ms timeout. Let the owning thread finish its read
    // and close its handle; do not race the USB driver with cross-thread cancel.
    m_stop=true;
}
bool SerialReceiver::clearHistory() {
    QMutexLocker lock(&m_mutex);
    if(!m_recordPath.isEmpty()||!m_state.recordingPath.isEmpty())return false;
    SerialSnapshot empty;
    empty.port=m_state.port;empty.baud=m_state.baud;empty.replay=m_state.replay;
    empty.connected=m_state.connected;empty.error=m_state.error;
    empty.connectionId=++nextSerialScope;
    empty.connectedNs=empty.connected?Protocol::monotonicNs():0;
    empty.clockEpochStartedNs=empty.connectedNs;
    m_state=empty;
    m_history.clear();m_plotSamples.clear();m_exposureEdges.clear();m_imuRecords.clear();
    return true;
}
SerialSnapshot SerialReceiver::snapshot() const {
    SerialSnapshot state;
    {QMutexLocker lock(&m_mutex); state=m_state;}
    if(state.imu.value("utc_valid").toBool()) state.imu["utc"]=Protocol::utcText(state.imu.value("utc_unix_us").toInteger());
    return state;
}
QVector<TelemetrySample> SerialReceiver::takePlotSamples() {
    QMutexLocker lock(&m_mutex); QVector<TelemetrySample> samples; samples.swap(m_plotSamples); return samples;
}
SerialSyncBatch SerialReceiver::takeSyncBatch() {
    QMutexLocker lock(&m_mutex);
    SerialSyncBatch batch;
    batch.snapshot=m_state;batch.edges.swap(m_exposureEdges);batch.imus.swap(m_imuRecords);
    return batch;
}
QJsonObject SerialReceiver::imuBefore(qint64 monoNs) const {
    QMutexLocker lock(&m_mutex);
    if(m_state.replay||!m_state.connected) return {};
    for(auto it=m_history.rbegin();it!=m_history.rend();++it) if(it->receivedNs<=monoNs)
        return {{"host_mono_ns",it->receivedNs},{"utc_valid",it->valid},{"utc_unix_us",it->utcUs},{"seq",it->seq},{"epoch",qint64(it->epoch)},{"simulated",it->simulated}};
    return {};
}
QJsonObject SerialReceiver::imuNearestUtc(qint64 utcUs,quint64 connection,quint32 epoch) const {
    QMutexLocker lock(&m_mutex);
    if(!m_state.connected||m_state.replay||connection!=m_state.connectionId)return {};
    return nearestImuUtc(m_history,utcUs,epoch);
}
void SerialReceiver::setRecordingPath(const QString &directory,qint64 boundaryNs,bool rawBinary) {
    QMutexLocker lock(&m_mutex); m_recordPath=directory;
    m_recordRawBinary=rawBinary;
    m_recordBoundaryNs=boundaryNs?boundaryNs:Protocol::monotonicNs();
    if(!directory.isEmpty()) m_state.recordError.clear();
}
bool SerialReceiver::startTextRecording(const QString &directory,quint64 connection,quint32 epoch,const std::function<qint64()> &startVideo) {
    QMutexLocker lock(&m_mutex);
    if(m_stop.load()||!m_state.connected||m_state.replay||m_state.connectionId!=connection||m_state.clockEpoch!=epoch)return false;
    const auto boundary=startVideo();
    if(!boundary)return false;
    m_recordPath=directory;m_recordBoundaryNs=boundary;m_recordRawBinary=false;
    m_state.recordError.clear();m_state.recordingStoppedNs=0;
    return true;
}
qint64 SerialReceiver::stopTextRecording(const std::function<qint64()> &stopVideo) {
    QMutexLocker lock(&m_mutex);
    const auto boundary=stopVideo();
    m_recordPath.clear();m_recordBoundaryNs=boundary;m_recordRawBinary=true;
    return boundary;
}
void SerialReceiver::run() {
    QString port,replayPath; int baud=0;
    std::function<qint64()> startFrameCounts;
    {QMutexLocker lock(&m_mutex); port=m_state.port; baud=m_state.baud; replayPath=m_replayPath;startFrameCounts=std::move(m_startFrameCounts);}
    const auto failure=[this](const QString &text){ {QMutexLocker lock(&m_mutex); m_state.error=text;} emit message(text); };
    HANDLE handle=INVALID_HANDLE_VALUE; QFile replay(replayPath);
    if(!replayPath.isEmpty()) {
        if(!replay.open(QIODevice::ReadOnly)) {failure(QStringLiteral("回放文件无法打开：")+replay.errorString()); return;}
    } else {
        if(!QRegularExpression(QStringLiteral("^COM[1-9][0-9]*$"),QRegularExpression::CaseInsensitiveOption).match(port).hasMatch()||baud<300||baud>12000000) {
            failure(QStringLiteral("串口名或波特率无效")); return;
        }
        const QString path="\\\\.\\"+port.toUpper();
        handle=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
        if(handle==INVALID_HANDLE_VALUE) {failure(winError(QStringLiteral("无法打开 ")+port+QStringLiteral("，请关闭其他占用该串口的软件"),GetLastError())); return;}
        DCB dcb{}; dcb.DCBlength=sizeof(dcb);
        bool ok=GetCommState(handle,&dcb);
        dcb.BaudRate=DWORD(baud); dcb.ByteSize=8; dcb.Parity=NOPARITY; dcb.StopBits=ONESTOPBIT; dcb.fBinary=TRUE;
        dcb.fParity=FALSE; dcb.fOutxCtsFlow=FALSE; dcb.fOutxDsrFlow=FALSE; dcb.fDtrControl=DTR_CONTROL_DISABLE;
        dcb.fDsrSensitivity=FALSE; dcb.fOutX=FALSE; dcb.fInX=FALSE; dcb.fRtsControl=RTS_CONTROL_DISABLE; dcb.fAbortOnError=FALSE;
        dcb.fNull=FALSE; dcb.fErrorChar=FALSE; dcb.fTXContinueOnXoff=TRUE;
        ok=ok&&SetCommState(handle,&dcb);
        // Coalesce incoming bytes for up to 5 ms, rather than completing on
        // each first byte and issuing thousands of reads/IOCTLs per second.
        COMMTIMEOUTS timeouts{}; timeouts.ReadTotalTimeoutConstant=5; timeouts.WriteTotalTimeoutConstant=200;
        ok=ok&&SetCommTimeouts(handle,&timeouts);
        if(!ok) {const auto error=GetLastError(); CloseHandle(handle); failure(winError(QStringLiteral("串口参数设置失败"),error)); return;}
        SetupComm(handle,262144,4096);
    }
    const auto connectedNs=startFrameCounts?startFrameCounts():Protocol::monotonicNs();
    {QMutexLocker lock(&m_mutex); m_state.connected=true;m_state.connectedNs=connectedNs;m_state.clockEpochStartedNs=connectedNs;}
    emit message(replayPath.isEmpty()?QStringLiteral("已打开 %1 · %2 · 8N1 · 无流控").arg(port).arg(baud):QStringLiteral("开始文件回放（不是实时串口）：")+replayPath);
    Protocol::SerialDecoder decoder(false); SerialSnapshot state=snapshot(); QElapsedTimer elapsed; elapsed.start(); SerialLog log; QString logPath;bool logRawBinary=true;
    // Bound live decode work per publication; replay still uses larger reads.
    QByteArray buffer(replayPath.isEmpty()?4096:65536,0);
    qint64 nextDriverPollMs=0,logStartNs=0;
    quint64 publishedFaults=0;
    while(!m_stop.load()) {
        {
            QMutexLocker lock(&m_mutex);
            if(state.connectionId!=m_state.connectionId) {
                state=m_state;
                decoder=Protocol::SerialDecoder(false);
                elapsed.restart();nextDriverPollMs=0;publishedFaults=0;
            }
        }
        const auto updateRecording=[&](qint64 batchNs=0) {
            QString wanted; qint64 boundary;bool wantedRaw;
            {QMutexLocker lock(&m_mutex); wanted=m_recordPath; boundary=m_recordBoundaryNs;wantedRaw=m_recordRawBinary;}
            const bool changed=wanted!=logPath||wantedRaw!=logRawBinary;
            if(changed||(wanted.isEmpty()&&state.recordingStoppedNs<boundary)) {
                // A batch received before the requested boundary belongs to
                // the previous recording state, even if parsing finished later.
                if(batchNs>0&&(wanted.isEmpty()?batchNs<=boundary:batchNs<boundary))return;
                log.close(); logPath=wanted;logRawBinary=wantedRaw;
                logStartNs=boundary;
                if(!logPath.isEmpty()){state.recordError.clear();state.recordingStoppedNs=0;}
                if(!logPath.isEmpty()&&!log.open(logPath,logRawBinary)) state.recordError=QStringLiteral("串口记录文件无法创建");
                state.recordingPath=logPath;
                if(logPath.isEmpty()) state.recordingStoppedNs=boundary;
                QMutexLocker lock(&m_mutex);
                m_state.recordingPath=state.recordingPath;m_state.recordingStoppedNs=state.recordingStoppedNs;m_state.recordError=state.recordError;
            }
        };
        updateRecording();
        qint64 size=0;
        if(!replayPath.isEmpty()) {size=replay.read(buffer.data(),buffer.size()); if(size<=0) break;}
        else {
            DWORD received=0;
            const auto readStart=Protocol::monotonicNs();
            if(!ReadFile(handle,buffer.data(),DWORD(buffer.size()),&received,nullptr)) {
                if(!m_stop.load()) failure(winError(QStringLiteral("串口读取失败或设备已移除"),GetLastError()));
                break;
            }
            size=received;
            state.readMs=(Protocol::monotonicNs()-readStart)/1e6;
        }
        if(!size) continue;
        const qint64 now=Protocol::monotonicNs(); const QByteArrayView chunk(buffer.constData(),size);
        auto records=decoder.feed(chunk,now);
        if(state.clockEpoch!=decoder.epoch) {
            state.clockEpoch=decoder.epoch;state.clockEpochStartedNs=now;
        }
        const bool receiveFaultChanged=decoder.faultEvents!=publishedFaults;
        if(receiveFaultChanged){state.receiveFaults=decoder.recentFaults();publishedFaults=decoder.faultEvents;}
        state.parseMs=(Protocol::monotonicNs()-now)/1e6; state.maxParseMs=qMax(state.maxParseMs,state.parseMs);
        for(auto &record:records) {
            record["receive_source"]=replayPath.isEmpty()?"serial_live":"file_replay";
            record["serial_connection_id"]=qint64(state.connectionId);
        }
        {
            QMutexLocker lock(&m_observerMutex);
            if(m_recordObserver)m_recordObserver(chunk,records);
        }
        QVector<ImuStamp> stamps; QVector<TelemetrySample> samples; QVector<QJsonObject> exposureEdges,imuRecords;
        stamps.reserve(records.size()); samples.reserve(records.size());
        state.bytes+=size; state.lastReceiveNs=now; state.elapsedMs=elapsed.elapsed(); state.lastBatchBytes=int(size);
        for(const auto &record:records) {
            const auto kind=record["kind"].toString(); const quint32 epoch=quint32(record["epoch"].toInteger());
            for(auto *latest:{&state.imu,&state.attitude,&state.imuInfo,&state.imuBias,&state.gpioDiag,&state.status})
                if(!latest->isEmpty()&&latest->value("epoch").toInteger()!=epoch)*latest={};
            if(kind=="imu") {
                imuRecords.append(record);
                ++state.imuCount; state.imu=record;
                stamps.append({now,record["utc_unix_us"].toInteger(),epoch,record["seq"].toInt(),record["utc_valid"].toBool(),record["simulated"].toBool()});
                TelemetrySample point; point.deviceUs=record["device_time_us"].toInteger(); point.epoch=epoch;
                point.gap=record["sequence_gap"].toInt()>0||record["acquisition_gap"].toBool()||
                    (record.contains("data_valid")&&!record["data_valid"].toBool());
                const auto a=record["accel_g"].toArray(),g=record["gyro_dps"].toArray();
                for(int i=0;i<3;++i) {point.values[i]=a[i].toDouble(); point.values[i+3]=g[i].toDouble();}
                if(!record["duplicate"].toBool()&&record.contains("device_time_us")&&
                   (!record.contains("data_valid")||record["data_valid"].toBool()))samples.append(point);
            } else if(kind=="edge") {
                exposureEdges.append(record);
                const int ch=record["channel"].toInt();
                if(record["rising"].toBool()) ++state.risingCount[ch]; else ++state.fallingCount[ch];
                ++state.edgeCount; state.edges.append(record);
                TelemetrySample point; point.channel=record["channel"].toInt(); point.epoch=epoch;
                point.ticks=record["mcu_ticks"].toString().toULongLong(); point.rising=record["rising"].toBool(); point.gap=record["sequence_gap"].toInt()>0; samples.append(point);
            } else if(kind=="attitude") {
                ++state.attitudeCount;state.attitude=record;
            } else if(kind=="imu_info") {
                ++state.infoCount;state.imuInfo=record;
            } else if(kind=="imu_bias") {
                ++state.biasCount;state.imuBias=record;
            } else if(kind=="gpio_input_diag") {
                ++state.gpioDiagCount;state.gpioDiag=record;
            } else if(kind=="status") {
                countExposureFrames(state,record);
                ++state.statusCount;state.status=record;
            }
        }
        if(state.edges.size()>200) state.edges.remove(0,state.edges.size()-200);
        state.badCrc=decoder.badCrc; state.skipped=decoder.skipped; state.imuGaps=decoder.imuMissing;
        state.edgeGaps=decoder.edgeMissing; state.duplicates=decoder.duplicates; state.pending=decoder.pendingBytes();
        state.imuDuplicates=decoder.imuDuplicates; state.edgeDuplicates=decoder.edgeDuplicates;
        state.attitudeGaps=decoder.attitudeMissing;state.infoGaps=decoder.infoMissing;
        state.attitudeDuplicates=decoder.attitudeDuplicates;state.infoDuplicates=decoder.infoDuplicates;
        state.processingMs=(Protocol::monotonicNs()-now)/1e6;
        // Sample after processing, before the next read can drain the queue.
        if(handle!=INVALID_HANDLE_VALUE&&(receiveFaultChanged||elapsed.elapsed()>=nextDriverPollMs)) {
            nextDriverPollMs=elapsed.elapsed()+250;
            DWORD errors=0; COMSTAT comm{};
            if(ClearCommError(handle,&errors,&comm)) {
                state.driverQueued=comm.cbInQue; state.maxDriverQueued=qMax(state.maxDriverQueued,state.driverQueued);
                if(errors&(CE_OVERRUN|CE_RXOVER)) ++state.driverOverruns;
                if(errors&CE_FRAME)++state.driverFramingErrors;
                if(errors&CE_RXPARITY)++state.driverParityErrors;
                if(errors&CE_BREAK)++state.driverBreaks;
                if(errors) {
                    state.driverFaults.append(QJsonObject{{"host_mono_ns",now},{"flags",qint64(errors)},
                        {"queued_bytes",qint64(comm.cbInQue)},{"framing",bool(errors&CE_FRAME)},
                        {"parity",bool(errors&CE_RXPARITY)},{"break",bool(errors&CE_BREAK)},
                        {"overrun",bool(errors&(CE_OVERRUN|CE_RXOVER))}});
                    while(state.driverFaults.size()>16)state.driverFaults.removeAt(0);
                }
            }
        }
        {
            QMutexLocker lock(&m_mutex);
            // A clear may occur during ReadFile/decoding. Discard that old
            // scope's batch; only the worker may start the next decoder scope.
            if(state.connectionId!=m_state.connectionId)continue;
            for(const auto &stamp:stamps) {
                if(!m_history.empty()&&m_history.back().epoch!=stamp.epoch) m_history.clear();
                m_history.push_back(stamp);
            }
            if(!m_history.empty()&&m_history.back().epoch!=decoder.epoch) m_history.clear();
            while(m_history.size()>32000) m_history.pop_front();
            m_plotSamples+=samples;
            m_exposureEdges+=exposureEdges;
            m_imuRecords+=imuRecords;
            if(m_imuRecords.size()>6400) {
                const auto removed=m_imuRecords.size()-6400;
                m_imuRecords.remove(0,removed);state.frameImuQueueDropped+=removed;
            }
            if(m_exposureEdges.size()>8192) {
                const auto removed=m_exposureEdges.size()-8192; m_exposureEdges.remove(0,removed); state.exposureEdgesDropped+=removed;
            }
            constexpr int capacity=64000;
            if(m_plotSamples.size()>capacity) {const auto removed=m_plotSamples.size()-capacity; m_plotSamples.remove(0,removed); state.plotDropped+=removed;}
            state.publishedNs=Protocol::monotonicNs(); m_state=state;
        }
        // Publish the latest values before filesystem work, so a slow write
        // does not hold already-decoded samples away from the dashboard.
        updateRecording(now);
        // The logging request can arrive while this read is being parsed or
        // published. The active file has its own lower bound even after opening.
        if(now>=logStartNs&&!log.write(chunk,records)) {
            log.close(); state.recordError=QStringLiteral("串口记录写入失败，请检查空间和权限");
            QMutexLocker lock(&m_mutex); m_state.recordError=state.recordError;
        }
        updateRecording();
    }
    log.close(); if(handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);
    {QMutexLocker lock(&m_mutex); m_state.connected=false; m_state.recordingPath.clear(); m_state.recordingStoppedNs=Protocol::monotonicNs();
        if(state.connectionId==m_state.connectionId){m_state.elapsedMs=elapsed.elapsed();m_state.pending=decoder.pendingBytes();}}
    emit message(replayPath.isEmpty()?QStringLiteral("串口已关闭"):QStringLiteral("文件回放结束；显示末次数据"));
}
