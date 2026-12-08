#include "protocols.h"
#include "serialreceiver.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QtEndian>
#include <QJsonDocument>
#include <QJsonArray>
#include <iostream>
#include <stdexcept>

namespace {
int checks=0;
void expect(bool ok,const char *text) {++checks; if(!ok) throw std::runtime_error(text);}
void put16(QByteArray &b,int at,quint16 n) {qToLittleEndian(n,b.data()+at);}
void put32(QByteArray &b,int at,quint32 n) {qToLittleEndian(n,b.data()+at);}
void put64(QByteArray &b,int at,quint64 n) {qToLittleEndian(n,b.data()+at);}
QByteArray finish(QByteArray b) {put16(b,b.size()-2,Protocol::crc16(QByteArrayView(b).first(b.size()-2))); return b;}
QByteArray imu(quint16 seq=0,quint32 tick=0,quint16 flags=7) {
    QByteArray b(36,0); b[0]=char(0xaa); b[1]=char(0x56); put16(b,2,seq); put32(b,4,tick);
    put16(b,8,quint16(qint16(-8192))); put16(b,12,8192); put16(b,14,quint16(qint16(-655))); put16(b,18,655);
    put64(b,20,1796083200000000ULL+quint64(seq)*625); put16(b,28,128); put16(b,30,flags); put16(b,32,1600); return finish(b);
}
QByteArray edge(quint16 seq=0,int channel=0,quint64 ticks=8000013,bool valid=true,bool rising=true) {
    QByteArray b(36,0); b[0]=char(0xa5); b[1]=char(0x5b); b[2]=1; b[3]=36; put16(b,4,seq); b[6]=char(channel);
    b[7]=char((rising?1:0)|(valid?2:0)|4); put64(b,8,ticks); put64(b,16,valid?1796083201000001ULL:0); put32(b,24,3); put32(b,28,4); return finish(b);
}
QByteArray status() {
    QByteArray b(112,0); b[0]=char(0xa5); b[1]=char(0x5a); b[2]=3; b[3]=112;
    put32(b,4,1000); put32(b,8,8000000); put32(b,12,72000000);
    for(int at:{44,76}) {put32(b,at,2); put32(b,at+4,133333); put32(b,at+8,80000); put32(b,at+28,1);}
    // A valid outer status frame must consume a fake inner IMU header whole.
    b[60]=char(0xaa); b[61]=char(0x56); return finish(b);
}
QByteArray appJpeg(const QByteArray &blob,int marker=0xe0) {
    QByteArray result=QByteArray::fromHex("ffd8ff"); result.append(char(marker));
    char length[2]; qToBigEndian<quint16>(quint16(blob.size()+2),length); result.append(length,2); result+=blob; result+=QByteArray::fromHex("ffd9"); return result;
}
QByteArray pps(int bytes=62,quint32 seq=2320,quint32 sub=713380) {
    QByteArray b(bytes,0); b.replace(0,4,"AVI1"); b.replace(18,4,"PPS1");
    put32(b,22,849398481); put32(b,26,sub); put32(b,30,seq); return b;
}
QByteArray read(const QString &path) {QFile f(path); expect(f.open(QIODevice::ReadOnly),"open test output"); return f.readAll();}
void testSerial() {
    expect(Protocol::crc16(QByteArray("123456789"))==0x29b1,"CCITT-FALSE published check value");
    Protocol::SerialDecoder decoder;
    const auto real=decoder.feed(QByteArray::fromHex("aa5683eaadf20b0095f83900d11ef0ffefff1b00fb17c13987610600b80c07004006a7cd"));
    expect(real.size()==1,"real AA56 sample parsed");
    expect(real[0]["seq"].toInt()==60035,"real AA56 sequence");
    expect(real[0]["utc_unix_us"].toInteger()==1796083277699067LL,"real AA56 UTC integer microseconds");
    expect(real[0]["utc"].toString()=="2026-12-01 00:01:17.699067Z","real AA56 formatted UTC");
    const auto stream=imu(65535,12)+status()+edge(65535,0)+edge(9,1,8000021)+imu(0,19)+edge(0,0,8010013,false,false);
    for(int chunk=1;chunk<=stream.size();++chunk) {
        Protocol::SerialDecoder d; QVector<QJsonObject> rows;
        for(int at=0;at<stream.size();at+=chunk) rows+=d.feed(QByteArrayView(stream).sliced(at,qMin(chunk,stream.size()-at)));
        expect(rows.size()==6,"mixed stream arbitrary fragmentation");
        expect(rows[1]["kind"]=="status"&&rows[2]["kind"]=="edge","status does not leak embedded sync bytes");
        expect(d.badCrc==0&&d.skipped==0&&d.imuMissing==0&&d.edgeMissing==0,"fragmented stream counters and wrap");
        expect(rows[2]["device_time_us_exact"].toString()=="1000001.625","exact fractional edge time");
        expect(!rows.last()["utc_valid"].toBool()&&rows.last().value("utc_unix_us").isUndefined(),"invalid edge UTC left unavailable");
        expect(!rows.last()["rising"].toBool(),"falling edge decoded");
        expect(rows[0]["accel_g"].toArray()[0].toDouble()==-1.0,"acceleration units");
        expect(rows[0]["gyro_dps"].toArray()[2].toDouble()==10.0,"angular velocity units");
    }
    Protocol::SerialDecoder d; auto broken=imu(2,2); broken[10]^=0x20;
    auto invalid=edge(); invalid[6]=2; invalid=finish(invalid);
    auto badFlags=edge(); badFlags[7]=char(0x80); badFlags=finish(badFlags);
    auto rows=d.feed(imu(0,1)+"noise"+broken+invalid+badFlags+imu(3,10));
    expect(rows.size()==2&&d.badCrc>0&&d.skipped>0&&d.imuMissing==2,"CRC corruption, noise, semantic rejection and recovery");
    Protocol::SerialDecoder wrap; rows=wrap.feed(imu(10,0xfffffff0)+imu(11,3));
    expect(rows[1]["device_time_us"].toInteger()==((1LL<<32)+3)*100,"MCU tick wrap");
    Protocol::SerialDecoder legacy; auto old=imu(); old[1]=char(0x55); old=finish(old); rows=legacy.feed(old);
    expect(!rows[0]["utc_valid"].toBool()&&rows[0].contains("legacy_camera_ticks"),"AA55 legacy fields never labeled UTC");
    Protocol::SerialDecoder gaps; gaps.feed(edge(65535,0,10000)+edge(1,1,10008)); gaps.feed(edge(0,0,20000)+edge(2,1,20008));
    gaps.feed(edge(3,0,30000)+edge(3,0,30000)); expect(gaps.edgeMissing==2&&gaps.duplicates==1,"per-channel edge gap/wrap/duplicate");
    rows=gaps.feed(edge(0,0,100)); expect(rows[0]["epoch"].toInt()>0,"edge clock reset makes a new epoch");
    Protocol::SerialDecoder exact; rows=exact.feed(edge(0,0,(quint64(1)<<53)+1));
    expect(rows[0]["device_time_us_exact"].toString()=="1125899906842624.125","large edge ticks keep exact 0.125 us");
    Protocol::SerialDecoder bounded; bounded.feed(QByteArray(3*1024*1024,'x')); expect(bounded.pendingBytes()<=1,"noise storage bounded");
}
void testVideo() {
    const auto frame=Protocol::jpegMetadata(appJpeg(pps()));
    expect(frame.sequenceValid&&frame.sequence==2320&&frame.frameTimeValid,"PPS1 sequence and time");
    expect(Protocol::utcText(frame.unixUs())=="2026-12-01 00:01:21.713380Z","PPS1 confirmed 2000 epoch");
    expect(frame.unixUs()-frame.unixUs(false)==946684800000000LL,"selectable PPS1 epoch");
    auto blob=pps(); put32(blob,12,0x12345678); blob.replace(40,2,QByteArray::fromHex("ffd9"));
    expect(Protocol::jpegMetadata(appJpeg(blob)).sequence==2320,"PPS1-relative offset and length-delimited APP0");
    auto shortFrame=Protocol::jpegMetadata(appJpeg(pps(34,0xffffffff)));
    expect(shortFrame.sequenceValid&&shortFrame.sequence==0xffffffffU&&!shortFrame.frameTimeValid,"frame ID independent of time availability");
    expect(!Protocol::jpegMetadata(appJpeg(pps(62,0,1000000))).frameTimeValid,"invalid subsecond rejected");
    auto duplicate=appJpeg(pps()); duplicate.insert(2,appJpeg(pps()).mid(2,66));
    expect(!Protocol::jpegMetadata(duplicate).sequenceValid,"ambiguous APP0 not silently selected");
    const auto text=QByteArray("seq=73 utc=2026-11-27 00:01:00.004");
    auto ascii=Protocol::jpegMetadata(appJpeg(text)); expect(ascii.sequence==73&&ascii.frameTimeValid,"ASCII APP0 compatibility");
    expect(!Protocol::jpegMetadata(appJpeg(text,0xe1)).frameTimeValid,"ASCII APP1 not guessed as APP0");
    QByteArray body="GPRMC,123456.00,V,,,,,,,021226,,,N"; quint8 checksum=0; for(char ch:body) checksum^=quint8(ch);
    QByteArray sentence="$"+body+"*"+QByteArray::number(checksum,16).rightJustified(2,'0');
    const auto rmc=Protocol::jpegMetadata(appJpeg(sentence)); expect(rmc.referenceOnly&&!rmc.frameTimeValid&&!rmc.sequenceValid,"RMC is only a PPS-second reference");
    sentence[10]='9'; expect(!Protocol::jpegMetadata(appJpeg(sentence)).referenceOnly,"bad RMC checksum rejected");
    expect(!Protocol::jpegMetadata(QByteArray::fromHex("ffd8ffe0ffff01")).frameTimeValid,"truncated JPEG APP length rejected");
    QByteArray header=QByteArray::fromHex("0c8f"); header.resize(12); put32(header,2,123456); put32(header,6,987654); put16(header,10,0xffff);
    const auto uvc=Protocol::uvcHeader(header,24000000);
    expect(uvc["valid"].toBool()&&uvc["pts_ticks"].toInteger()==123456&&uvc["scr_stc_ticks"].toInteger()==987654&&uvc["scr_usb_sof"].toInt()==2047,"actual UVC PTS/SCR decoded");
    expect(uvc["utc"].isNull()&&!uvc.contains("device_frame_seq"),"UVC device ticks/FID never invented as UTC/sequence");
    for(const auto &bad:{QByteArray(),QByteArray::fromHex("1080"),QByteArray::fromHex("0284"),QByteArray::fromHex("068c01020304")}) expect(!Protocol::uvcHeader(bad)["valid"].toBool(),"truncated UVC fields rejected");
}
void testRecording() {
    QTemporaryDir directory; expect(directory.isValid(),"temporary recording directory");
    QByteArray stream;
    for(int i=0;i<1600;++i) {
        stream+=imu(quint16(i),quint32(i*6));
        if(i%160==0) stream+=status();
        if(i<120) for(int ch=0;ch<2;++ch) stream+=edge(quint16(i),ch,8000013ULL+quint64(i)*66666+ch*8,i!=0,i%2);
    }
    const QString input=QDir(directory.path()).filePath("input.bin"); QFile source(input); expect(source.open(QIODevice::WriteOnly),"create replay input"); source.write(stream); source.close();
    const QString output=QDir(directory.path()).filePath("record"); QDir().mkpath(output);
    SerialReceiver receiver; receiver.setRecordingPath(output); expect(receiver.begin("FILE",0,input),"start replay worker"); expect(receiver.wait(5000),"worker finishes without GUI refresh");
    const auto state=receiver.snapshot(); expect(state.imuCount==1600&&state.edgeCount==240&&state.statusCount==10,"full-rate mixed replay, no GUI sampling");
    expect(state.badCrc==0&&state.imuGaps==0&&state.edgeGaps==0,"recording continuity");
    expect(state.edges.size()==200,"preview history bounded independently of recording");
    const auto points=receiver.takePlotSamples();
    expect(points.size()==1840&&receiver.takePlotSamples().isEmpty(),"plot batch contains all samples once, independent of GUI");
    expect(points.first().channel==-1&&points.first().values[0]==-1.0,"typed plot acceleration units");
    expect(points[1].channel==0&&points[1].ticks==8000013ULL,"typed plot edge ticks retain exact integer precision");
    expect(state.publishedNs>=state.lastReceiveNs&&state.parseMs>=0&&state.maxParseMs>=state.parseMs,"worker timing instrumentation");
    expect(receiver.imuBefore(Protocol::monotonicNs()).isEmpty(),"replay samples excluded from live timing pairs");
    expect(read(QDir(output).filePath("raw.bin"))==stream,"raw stream recorded byte-for-byte");
    expect(read(QDir(output).filePath("imu.csv")).count('\n')==1601,"all 1600 IMUs exported");
    auto edges=read(QDir(output).filePath("pwm_edges.csv")); expect(edges.count('\n')==241,"all 240 edges exported");
    expect(edges.contains("1000001.625")&&edges.contains("file_replay"),"CSV exact edge time and receive provenance");
    const auto report=Protocol::serialFileReport(input); expect(report["imu_count"].toInt()==1600&&report["edge_count"].toInt()==240,"offline CLI parser matches worker");
    const auto captured=Protocol::serialFileReport(QStringLiteral(WIT_FIXTURE_DIR)+"/captured_imu_20261203.bin");
    expect(captured["imu_count"].toInt()==117&&captured["status_count"].toInt()==1,"donor real raw capture record counts");
    expect(captured["crc_errors"].toInt()==0&&captured["skipped_bytes"].toInt()==34&&captured["pending_bytes"].toInt()==27,"donor real raw capture fragmentation/noise parity");
    expect(captured["last_imu"].toObject()["utc_unix_us"].toInteger()==1796083222325352LL,"donor real raw capture exact UTC parity");
}
}
void testJpegIntegrity() {
    QByteArray full=QByteArray::fromHex("ffd8ffc0001108011001"); full+=QByteArray(400,'\0'); full+=QByteArray::fromHex("ffd9");
    expect(Protocol::mjpgSampleComplete(full),"complete JPEG sample accepted");
    expect(!Protocol::mjpgSampleComplete(full.left(full.size()-2)),"missing EOI rejected");
    QByteArray noSof=QByteArray::fromHex("ffd8ffda"); noSof+=QByteArray(300,'\0'); noSof+=QByteArray::fromHex("ffd9");
    expect(!Protocol::mjpgSampleComplete(noSof),"scan without SOF rejected");
    expect(!Protocol::mjpgSampleComplete(QByteArray(100,'\0')),"short sample rejected");
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {testSerial(); testVideo(); testRecording(); testJpegIntegrity(); std::cout<<"PASS "<<checks<<" protocol/recording assertions\n"; return 0;}
    catch(const std::exception &error) {std::cerr<<"FAIL after "<<checks<<" assertions: "<<error.what()<<'\n'; return 1;}
}
