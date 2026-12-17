#include "videorecorder.h"
#include "serialreceiver.h"
#include "captureissues.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QThread>
#include <QJsonDocument>
#include <QtEndian>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
QByteArray read(const QString &path) {QFile f(path);check(f.open(QIODevice::ReadOnly),"open output");return f.readAll();}
void metadataOnly() {
    QTemporaryDir tmp;VideoRecorder recorder;VideoRecorder::Options o;
    o.directory=tmp.path();o.size={64,32};o.recordVideo=false;o.startNs=Protocol::monotonicNs();
    check(recorder.start(o),"start text metadata recorder");
    const auto payload=QByteArray::fromHex("ffd8")+QByteArray("SHOULD_NOT_BE_SAVED_AS_IMAGE")+QByteArray::fromHex("ffd9");
    for(int i=0;i<180;++i) {
        Protocol::FrameMetadata m;m.localIndex=quint64(i+1);m.captureSession=1;m.sequenceValid=m.frameTimeValid=true;
        m.sequence=quint32(i);m.asciiUnixUs=1796083200000000LL+i*16667;m.receivedNs=o.startNs+i*16667000LL;
        recorder.submit(payload,m);
    }
    recorder.stop(o.startNs+3000000000LL);
    for(int i=0;recorder.state().active&&i<5000;++i)QThread::msleep(1);
    check(!recorder.state().active&&recorder.state().error.isEmpty(),"text metadata finalized");
    const QDir dir(tmp.path());
    check(dir.entryList({"*.avi","*.jpg","*.jpeg","*.bin"},QDir::Files).isEmpty(),"text mode never creates image or binary files");
    check(read(dir.filePath("camera_frames.csv")).count('\n')==181,"every received frame has text metadata");
    check(recorder.state().writtenBytes==0&&recorder.state().segments==0,"zero JPEG payload bytes and AVI segments");
    check(recorder.state().json()["video_frames"].toInteger()==0,"metadata rows are not reported as saved video frames");
}
void serialTextOnly() {
    QTemporaryDir tmp;const QString out=tmp.filePath("out");QDir().mkpath(out);
    QByteArray stream;
    for(int i=0;i<64;++i) {
        QByteArray p(36,0);p[0]=char(0xaa);p[1]=char(0x56);qToLittleEndian<quint16>(quint16(i),p.data()+2);
        qToLittleEndian<quint32>(quint32(1000+i*7),p.data()+4);
        qToLittleEndian<quint64>(1796083200000000ULL+quint64(i)*625,p.data()+20);
        qToLittleEndian<quint16>(7,p.data()+30);qToLittleEndian<quint16>(1600,p.data()+32);
        qToLittleEndian<quint16>(Protocol::crc16(QByteArrayView(p).first(34)),p.data()+34);stream+=p;
    }
    QFile input(tmp.filePath("input.bin"));check(input.open(QIODevice::WriteOnly),"create replay input");input.write(stream);input.close();
    SerialReceiver receiver;receiver.setRecordingPath(out,0,false);check(receiver.begin("FILE",0,input.fileName()),"start serial text replay");
    check(receiver.wait(5000),"serial text replay completes");
    check(receiver.snapshot().recordError.isEmpty(),"serial text recording has no errors");
    check(!QFile::exists(QDir(out).filePath("raw.bin")),"text mode excludes raw serial binary");
    check(read(QDir(out).filePath("imu.csv")).count('\n')==65,"all IMU records kept as CSV");
    const QString future=tmp.filePath("future");QDir().mkpath(future);
    receiver.setRecordingPath(future,std::numeric_limits<qint64>::max(),false);
    check(receiver.begin("FILE",0,input.fileName())&&receiver.wait(5000),"read serial records before the requested save boundary");
    check(receiver.snapshot().imuCount==64,"save cutoff leaves live parsing intact");
    check(read(QDir(future).filePath("imu.csv")).count('\n')==1,"queued pre-save batches cannot leak into an already-open CSV");
    check(read(QDir(future).filePath("pwm_edges.csv")).count('\n')==1&&read(QDir(future).filePath("status.jsonl")).isEmpty(),"pre-save edge and status logs stay empty");
}
void exposureFramesAfterReconnect() {
    QTemporaryDir tmp;
    SerialReceiver receiver;
    const auto status=[](quint32 uptime,quint32 pa15,quint32 pb3) {
        QByteArray packet(192,0);
        packet[0]=char(0xa5);packet[1]=char(0x5a);packet[2]=5;packet[3]=char(packet.size());
        qToLittleEndian(uptime,packet.data()+4);
        qToLittleEndian(pa15,packet.data()+60);
        qToLittleEndian(pb3,packet.data()+92);
        qToLittleEndian(Protocol::crc16(QByteArrayView(packet).first(190)),packet.data()+190);
        return packet;
    };
    const auto replay=[&](const QByteArray &data) {
        QFile input(tmp.filePath("exposure.bin"));
        check(input.open(QIODevice::WriteOnly)&&input.write(data)==data.size(),"write exposure replay");
        input.close();
        check(receiver.begin("FILE",0,input.fileName())&&receiver.wait(5000),"read exposure statuses through the receiver");
        return receiver.snapshot();
    };
    const auto first=replay(status(1000,2767,5738)+status(2000,2827,5800));
    check(first.exposureFrames==std::array<quint64,2>{60,62},"count both channel deltas within one serial read");
    const auto reconnected=replay(status(3000,2887,5862));
    check(reconnected.connectionId!=first.connectionId&&reconnected.exposureFrames==std::array<quint64,2>{0,0},
        "first nonzero device totals after reconnect establish zero on both channels");
    check(reconnected.status.value("channels").toArray().at(0).toObject().value("cycles").toInteger()==2887,
        "raw GD32 counts remain available for diagnostics");
    const auto wrap=replay(status(0xfffffff0U,0xfffffffeU,6000)+status(20,2,6010)+status(10,0,0)+status(30,5,7));
    check(wrap.exposureFrames==std::array<quint64,2>{9,17},"firmware rollover and reset cannot inject a false count jump");
}
void issueDocuments() {
    QTemporaryDir tmp;CaptureIssues issues;const qint64 start=1000000000LL;
    check(issues.start(tmp.path(),start,{{"mode","text_only"}},{{"edge_missing",0}}),"open issue documents");
    const QJsonArray events{QJsonObject{{"kind","sequence_gap"},{"record_kind","edge"},{"host_mono_ns",start+500000000},
        {"event_index",1},{"channel",1},{"sequence_previous",65535},{"seq",2},{"sequence_gap",2}}};
    issues.observe(start+1000000000,{{"edge_missing",2}},events,true);
    issues.observe(start+2000000000,{{"edge_missing",2}},events,true);
    issues.observe(start+4000000000,{{"edge_missing",2}},events,true);
    issues.stop(start+5000000000,{{"historical_missing",2}});
    check(issues.error().isEmpty(),"issue documents closed successfully");
    const auto md=QString::fromUtf8(read(QDir(tmp.path()).filePath(QStringLiteral("异常记录.md"))));
    check(md.contains("PB3")&&md.contains(QStringLiteral("序号 0～1")),"issue document records channel and exact missing sequence range");
    check(md.contains(QStringLiteral("恢复正常"))&&md.contains("historical_missing"),"recovery keeps historical issue summary");
    const auto clean=textOnlyVideoDiagnostics({{"preview_decode_failures",QJsonArray{QJsonObject{{"raw_hex","ffd8ffd9"},{"decode_error","truncated"}}}}});
    const auto entry=clean["preview_decode_failures"].toArray()[0].toObject();
    check(!entry.contains("raw_hex")&&entry["decode_error"]=="truncated","text diagnostics omit image payload but keep its error");
}
void stopDuringInterruption() {
    QTemporaryDir tmp;CaptureIssues issues;const qint64 start=1000000000LL;
    check(captureReceptionCurrent(start+500000000,true,start,start),"recent live sources are receiving");
    check(captureReceptionCurrent(start,true,start,start+1000000),"a frame published after the poll timestamp is fresh");
    check(!captureReceptionCurrent(start+500000000,false,start,start),"disconnected sources are not receiving");
    check(!captureReceptionCurrent(start+1000000000,true,start,start),"one-second stale sources are interrupted");
    check(!captureReceptionCurrent(start,true,0,start),"no serial sample is not current");
    check(issues.start(tmp.path(),start,{},{{"device_time_jumps",0}}),"start final-observation document");
    // A fault is followed by no fresh data; stopping must not manufacture recovery.
    issues.observe(start+100000000,{{"device_time_jumps",1}},{},true);
    const qint64 end=start+2900000000;
    issues.observe(end,{{"device_time_jumps",1}},{},captureReceptionCurrent(end,true,start,start));
    issues.stop(end,{});
    const auto events=read(tmp.filePath("events.jsonl"));
    check(events.contains("stream_interrupted"),"manual stop records the final interruption");
    check(!events.contains("\"kind\":\"recovered\""),"manual stop cannot report recovery from stale data");
    check(issues.start(tmp.path(),end+1000000,{},{{"device_time_jumps",0}}),"restart with reset session counters");
    issues.observe(end+2000000,{{"device_time_jumps",0}},{},true);
    issues.stop(end+3000000,{});
    check(!read(tmp.filePath("events.jsonl")).contains("counter_reset"),"new session baseline does not inherit prior jumps");
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {metadataOnly();serialTextOnly();exposureFramesAfterReconnect();issueDocuments();stopDuringInterruption();std::cout<<"PASS: text-only capture, serial reconnect counters, and issue documents\n";}
    catch(const std::exception &e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
