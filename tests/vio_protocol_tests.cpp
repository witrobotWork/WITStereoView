#include "protocols.h"
#include "serialreceiver.h"
#include "frameimusync.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
int checks=0;
void check(bool v,const char *why) {++checks;if(!v)throw std::runtime_error(why);}
void put16(QByteArray &b,int at,quint16 n) {qToLittleEndian(n,b.data()+at);}
void finish(QByteArray &b) {put16(b,int(b.size())-2,Protocol::crc16(QByteArrayView(b).first(b.size()-2)));}
void putFloat(QByteArray &b,int at,float n) {quint32 bits;std::memcpy(&bits,&n,4);qToLittleEndian(bits,b.data()+at);}
QByteArray packet(int type,quint16 seq,quint64 us,quint16 flags=3) {
    QByteArray b(type==0x60?30:34,0);b[0]=char(0xa5);b[1]=char(type);b[2]=1;b[3]=char(b.size());
    put16(b,4,seq);put16(b,6,flags);qToLittleEndian(us,b.data()+8);
    if(type==0x60) {
        const qint16 values[]={8192,-4096,16384,655,-131,32767};
        for(int i=0;i<6;++i)put16(b,16+i*2,quint16(values[i]));
    } else if(type==0x61)putFloat(b,16,1);
    else {
        const quint16 values[]={2635,4,500,1600,1600,200,0,1};
        for(int i=0;i<8;++i)put16(b,16+i*2,values[i]);
    }
    finish(b);return b;
}
QByteArray read(const QString &path) {QFile f(path);check(f.open(QIODevice::ReadOnly),"read output");return f.readAll();}
QByteArray rawV2(quint16 seq,quint64 us,quint64 utc,quint16 flags=51) {
    auto b=packet(0x60,seq,us,flags);b.resize(38);b[2]=2;b[3]=38;
    qToLittleEndian(utc,b.data()+28);finish(b);return b;
}
QJsonObject one(Protocol::SerialDecoder &d,const QByteArray &b) {
    const auto records=d.feed(b,9007199254740993LL);check(records.size()==1,"decode single packet");return records[0];
}
void decode() {
    const auto info=packet(0x62,20,999),raw=packet(0x60,65535,1000),att=packet(0x61,100,1000);
    const QByteArray bytes=info+raw+att+packet(0x60,0,1625)+packet(0x61,102,6000)+packet(0x60,2,6625)+packet(0x62,22,6000);
    for(int chunk=1;chunk<=int(bytes.size());++chunk) {
        Protocol::SerialDecoder d;QVector<QJsonObject> r;
        for(int at=0;at<bytes.size();at+=chunk)r+=d.feed(QByteArrayView(bytes).sliced(at,qMin(chunk,int(bytes.size())-at)));
        check(r.size()==7&&d.pendingBytes()==0,"all fragmentation boundaries");
        check(d.imuMissing==1&&d.attitudeMissing==1&&d.infoMissing==1&&d.epoch==0,"independent sequences, wrap and older info sample");
        check(r[1]["protocol_version"]==4&&r[1]["wire_version"]==1&&!r[1]["utc_valid"].toBool()&&!r[1].contains("utc_unix_us"),"MCU time is never UTC");
        check(r[1]["accel_raw"].toArray()[1].toInt()==-4096&&r[1]["accel_g"].toArray()[1].toDouble()==-0.5,"signed raw axis and correct g scale");
        check(std::abs(r[1]["accel_mps2"].toArray()[0].toDouble()-9.80665)<1e-10,"SI acceleration scale");
        check(std::abs(r[1]["gyro_radps"].toArray()[0].toDouble()-10*3.141592653589793/180)<1e-12,"SI angular velocity scale");
        check(r[1]["temperature_timestamp_us"]=="999"&&r[1]["temperature_c"].toDouble()==26.35,"cached temperature retains own time and fraction");
        check(r[2]["valid"].toBool()&&r[2]["q_wxyz"].toArray()[0]==1,"Hamilton wxyz attitude");
    }
    Protocol::SerialDecoder d;
    one(d,info);one(d,raw);one(d,att);one(d,packet(0x60,0,1625));
    check(one(d,raw)["duplicate"].toBool()&&d.epoch==0&&d.imuDuplicates==1,"recent duplicate does not look like reboot");
    check(one(d,att)["duplicate"].toBool()&&d.attitudeDuplicates==1,"attitude duplicate independent");
    check(one(d,info)["duplicate"].toBool()&&d.infoDuplicates==1,"info duplicate independent");
    const auto reset=one(d,packet(0x60,0,5));
    check(d.epoch==1&&!reset.contains("temperature_c")&&!reset.contains("odr_hz"),"reboot clears stale configuration");
    one(d,packet(0x62,0,10,2));
    check(!one(d,packet(0x60,1,630)).contains("temperature_c"),"invalid temperature is unavailable");
    auto invalid=packet(0x61,0,640);putFloat(invalid,16,2);finish(invalid);
    check(!one(d,invalid)["valid"].toBool(),"wrong norm rejected without normalizing");
    invalid=packet(0x61,1,700);putFloat(invalid,20,std::numeric_limits<float>::quiet_NaN());finish(invalid);
    auto a=one(d,invalid);check(!a["valid"].toBool()&&a["q_wxyz"].toArray()[1].isNull()&&!a["raw_hex"].toString().isEmpty(),"non-finite quaternion retained as invalid with evidence");
    check(!one(d,packet(0x61,2,800,1))["valid"].toBool(),"uninitialized attitude invalid");
    check(!one(d,packet(0x61,3,900,11))["valid"].toBool(),"reserved attitude flags invalid");
    auto r=one(d,packet(0x60,2,1000,15));check(r["data_valid"].toBool()&&r["saturated"].toBool()&&r["acquisition_gap"].toBool(),"raw saturation and acquisition gap preserved");
    check(!one(d,packet(0x60,3,1625,16))["data_valid"].toBool(),"reserved raw flags invalidate data");
    Protocol::SerialDecoder precision;
    const auto huge=one(precision,packet(0x60,0,std::numeric_limits<quint64>::max()));
    check(huge["mcu_timestamp_us"]=="18446744073709551615"&&!huge.contains("device_time_us"),"all u64 timestamps retained exactly without signed overflow");
    Protocol::SerialDecoder recovery;
    auto bad=raw;bad[20]=char(bad[20]^1);auto wrong=att;wrong[3]=30;
    check(recovery.feed(bad+wrong+raw).size()==1&&recovery.badCrc>0,"CRC/length recovery");
    Protocol::SerialDecoder noInfo;
    check(!one(noInfo,raw).contains("temperature_c"),"no fabricated temperature before info");
    Protocol::SerialDecoder futureInfo;one(futureInfo,packet(0x62,0,2000));
    check(!one(futureInfo,raw).contains("temperature_c"),"do not attach future temperature to past sample");
}
void recording() {
    QTemporaryDir tmp;check(tmp.isValid(),"temp folder");
    const quint64 stamp=9007199254740993ULL;
    const auto stream=packet(0x62,0,stamp)+packet(0x60,0,stamp+1)+packet(0x61,0,stamp+1)+packet(0x60,2,stamp+626);
    QFile input(tmp.filePath("input.bin"));check(input.open(QIODevice::WriteOnly),"input");input.write(stream);input.close();
    const auto out=tmp.filePath("out");QDir().mkpath(out);
    SerialReceiver receiver;receiver.setRecordingPath(out);check(receiver.begin("FILE",1000000,input.fileName())&&receiver.wait(5000),"receiver replay");
    const auto s=receiver.snapshot();
    check(s.recordError.isEmpty()&&s.imuCount==2&&s.attitudeCount==1&&s.infoCount==1&&s.statusCount==0,"new packet routing and logging");
    check(s.imuGaps==1&&s.attitude["valid"].toBool()&&s.imuInfo["temperature_valid"].toBool(),"snapshot independent state");
    check(read(out+"/raw.bin")==stream,"lossless binary recording");
    check(read(out+"/status.jsonl").isEmpty(),"attitude and info never mixed into status");
    const auto imu=read(out+"/imu.csv"),att=read(out+"/attitude.csv"),info=read(out+"/imu_info.csv");
    check(imu.count('\n')==3&&att.count('\n')==2&&info.count('\n')==2,"separate CSV record counts");
    check(imu.contains("\"9007199254740994\"")&&imu.contains("\"9007199254740993\""),"exact MCU and temperature integer times");
    check(imu.contains("\"26.350")||imu.contains("\"26.35\""),"fractional temperature preserved by CSV");
    check(imu.contains("\"-0.5\""),"fractional acceleration preserved by CSV");
    const auto report=Protocol::serialFileReport(input.fileName());
    check(report["passed"].toBool()&&report["imu_count"]==2&&report["attitude_count"]==1&&report["imu_info_count"]==1&&report["status_count"]==0,"replay report distinguishes packet kinds");
    check(receiver.takeSyncBatch().imus.size()==2,"only raw IMU enters synchronization queue");
    // A reboot with no new info/attitude must not leave old live values behind.
    QByteArray resetStream=packet(0x62,0,10000)+packet(0x61,0,10000)+packet(0x60,0,10000)+packet(0x60,0,10);
    QFile reset(tmp.filePath("reset.bin"));check(reset.open(QIODevice::WriteOnly),"reset fixture");reset.write(resetStream);reset.close();
    SerialReceiver reboot;check(reboot.begin("FILE",1000000,reset.fileName())&&reboot.wait(5000),"reboot replay");
    check(reboot.snapshot().clockEpoch==1&&reboot.snapshot().attitude.isEmpty()&&reboot.snapshot().imuInfo.isEmpty(),"UI cannot display pre-reboot attitude/config");
    const auto resetReport=Protocol::serialFileReport(reset.fileName());
    check(resetReport["last_attitude"].toObject().isEmpty()&&resetReport["last_imu_info"].toObject().isEmpty(),"replay report clears pre-reboot cached values");
}
void utcV2() {
    constexpr quint64 base=1796083200000000ULL;
    const auto b=rawV2(10,1234567,base+1234567);
    for(int chunk=1;chunk<=38;++chunk) {
        Protocol::SerialDecoder d;QVector<QJsonObject> r;
        const auto stream=packet(0x62,0,100)+b+packet(0x61,0,1234567)+rawV2(11,1235192,base+1235192);
        for(int at=0;at<stream.size();at+=chunk)r+=d.feed(QByteArrayView(stream).sliced(at,qMin(chunk,int(stream.size())-at)));
        check(r.size()==4&&r[1]["wire_version"]==2&&r[1]["utc_valid"].toBool()&&r[1]["data_valid"].toBool(),"v2 fragmented mixed stream");
        check(r[1]["utc_unix_us"].toInteger()==qint64(base+1234567)&&r[1]["mcu_timestamp_us"]=="1234567"&&r[1]["simulated"].toBool(),"independent exact sample clocks and simulated source");
        check(d.imuMissing==0&&d.epoch==0&&!r[2]["utc_valid"].toBool(),"attitude never invents UTC");
    }
    Protocol::SerialDecoder d;
    auto invalid=one(d,rawV2(0,100,0,35));
    check(!invalid["utc_valid"].toBool()&&invalid["simulated"].toBool()&&invalid["data_valid"].toBool()&&!invalid.contains("utc_unix_us"),"before PPS: simulated bit alone does not validate UTC");
    invalid=one(d,rawV2(1,725,base,35));
    check(!invalid["utc_valid"].toBool()&&invalid["utc_unix_us_raw"].toString()==QString::number(base),"UTC flag required even with plausible timestamp");
    invalid=one(d,rawV2(2,1350,0));check(!invalid["utc_valid"].toBool(),"UTC valid bit cannot validate zero");
    invalid=one(d,rawV2(3,1975,123));check(!invalid["utc_valid"].toBool(),"UTC range validation");
    invalid=one(d,rawV2(4,2600,base,115));check(!invalid["utc_valid"].toBool()&&!invalid["data_valid"].toBool(),"reserved v2 flags invalid");
    auto valid=one(d,rawV2(5,3225,base,19));check(valid["utc_valid"].toBool()&&!valid["simulated"].toBool(),"external source bit handled independently");
    auto corrupt=b;corrupt[31]=char(corrupt[31]^1);Protocol::SerialDecoder recovery;
    check(recovery.feed(corrupt+b).size()==1&&recovery.badCrc>0,"CRC covers added UTC bytes");
    Protocol::SerialDecoder mixed;
    check(mixed.feed(packet(0x60,0,100)+rawV2(1,725,base)).size()==2&&mixed.imuMissing==0,"v1 and v2 legacy recording compatibility");
    QTemporaryDir tmp;QFile input(tmp.filePath("v2.bin"));check(input.open(QIODevice::WriteOnly),"v2 replay file");
    QByteArray bytes=packet(0x62,0,1)+rawV2(0,100,0,35)+rawV2(1,725,base+725)+packet(0x61,0,725);
    input.write(bytes);input.close();QDir().mkpath(tmp.filePath("out"));SerialReceiver receiver;
    receiver.setRecordingPath(tmp.filePath("out"));check(receiver.begin("FILE",1000000,input.fileName())&&receiver.wait(5000),"v2 receiver replay");
    check(receiver.snapshot().imu["utc_unix_us"].toInteger()==qint64(base+725)&&receiver.snapshot().recordError.isEmpty(),"v2 live snapshot");
    const auto csv=read(tmp.filePath("out/imu.csv"));
    check(csv.contains(QByteArray::number(base+725))&&csv.contains("2026-12-01 00:00:00.000725Z"),"v2 CSV exact sample UTC");
    check(Protocol::serialFileReport(input.fileName())["last_imu"].toObject()["utc_valid"].toBool(),"v2 file report UTC");
    FrameImuSync sync;sync.context(7,0,3);sync.setClockConfirmed(true);
    Protocol::SerialDecoder syncDecoder;
    for(int i=0;i<=28;++i) {
        auto record=one(syncDecoder,rawV2(quint16(i),100+quint64(i)*625,base+quint64(i)*625));
        record["serial_connection_id"]=7;sync.imu(record);
    }
    for(int i=0;i<2;++i) {
        Protocol::FrameMetadata f;f.captureSession=3;f.receivedNs=1;f.sequenceValid=f.frameTimeValid=true;
        f.sequence=quint32(i);f.asciiUnixUs=qint64(base)+i*16667;sync.frame(f,true);
    }
    sync.advance(1000000000);const auto groups=sync.takeGroups();
    check(groups.size()==2&&groups[1]["complete"].toBool()&&groups[1]["sample_count"]==26,"decoded v2 samples enter existing per-frame UTC grouping");
}
void firmware136() {
    QByteArray status(216,0);status[0]=char(0xa5);status[1]=char(0x5a);status[2]=6;status[3]=char(216);
    qToLittleEndian(quint32(0x010306),status.data()+112);
    qToLittleEndian(quint32(4508),status.data()+192);
    qToLittleEndian(quint32(365),status.data()+196);finish(status);
    QByteArray bias(66,0);bias[0]=char(0xa5);bias[1]=char(0x63);bias[2]=1;bias[3]=66;
    put16(bias,4,65535);put16(bias,6,7);qToLittleEndian(quint64(1000),bias.data()+8);
    qToLittleEndian(quint32(qint32(-9045)),bias.data()+24);bias[52]=2;bias[55]=7;finish(bias);
    auto next=bias;put16(next,4,0);qToLittleEndian(quint64(101000),next.data()+8);finish(next);
    Protocol::SerialDecoder decoder;QVector<QJsonObject> rows;
    for(char c:status+bias+packet(0x62,0,1000)+next)rows+=decoder.feed(QByteArray(1,c));
    check(rows.size()==4&&rows[0]["version"]==6,"v6 status fragmentation");
    check(rows[0]["diagnostics"].toObject()["fusion_max_ticks"]==4508&&rows[0]["diagnostics"].toObject()["imu_read_max_ticks"]==365,"v6 fusion diagnostics");
    check(rows[1]["kind"]=="imu_bias"&&rows[1]["bias_raw_q7"].toArray()[2].toInteger()==-9045,"A563 signed Q7");
    check(rows[1]["bias_z_dps"].toDouble()<0&&rows[1]["axis_mask"]==7,"A563 scale and state");
    check(decoder.biasMissing==0&&decoder.infoMissing==0&&decoder.skipped==0&&decoder.badCrc==0,"bias sequence wraps independently of config");
    QTemporaryDir temp;QFile input(temp.filePath("firmware136.bin"));check(input.open(QIODevice::WriteOnly),"fixture136");
    input.write(status+bias);input.close();QDir().mkpath(temp.filePath("out"));
    SerialReceiver serial;serial.setRecordingPath(temp.filePath("out"));
    check(serial.begin("FILE",1000000,input.fileName())&&serial.wait(5000),"136 replay");
    check(serial.snapshot().biasCount==1&&serial.snapshot().statusCount==1,"136 snapshot routing");
    check(read(temp.filePath("out/bias.jsonl")).contains("imu_bias"),"bias diagnostics archived separately");
}
void firmware137() {
    QByteArray gpio(44,0);gpio[0]=char(0xa5);gpio[1]=char(0x64);gpio[2]=1;gpio[3]=44;
    put16(gpio,4,65535);put16(gpio,6,1);qToLittleEndian(quint64(1200000),gpio.data()+8);
    qToLittleEndian(quint32(0x80000001),gpio.data()+16);qToLittleEndian(quint32(51),gpio.data()+24);
    qToLittleEndian(quint32(50122),gpio.data()+32);gpio[36]=3;gpio[37]=3;finish(gpio);
    auto next=gpio;put16(next,4,0);qToLittleEndian(quint64(1300000),next.data()+8);finish(next);
    Protocol::SerialDecoder decoder;QVector<QJsonObject> rows;
    for(char c:gpio+next+next)rows+=decoder.feed(QByteArray(1,c));
    check(rows.size()==3&&rows[0]["kind"]=="gpio_input_diag","A564 fragmentation");
    check(rows[0]["pb4_rising"].toInteger()==0x80000001LL&&rows[0]["pa8_rising"]==51,"GPIO unsigned counters");
    check(rows[0]["pb4_level"]==true&&rows[0]["pa8_level"]==true&&rows[0]["pa8_max_poll_us"]==50122,"GPIO levels polling diagnostics");
    check(decoder.gpioDiagMissing==0&&decoder.gpioDiagDuplicates==1&&decoder.imuMissing==0&&decoder.badCrc==0,"GPIO independent sequence wrap and duplicate");
    auto bad=gpio;bad[20]^=1;
    Protocol::SerialDecoder recover;const auto recovered=recover.feed(bad+next);
    check(recovered.size()==1&&recover.badCrc>0,"GPIO CRC reject and recover");
    QTemporaryDir temp;QFile input(temp.filePath("gpio.bin"));check(input.open(QIODevice::WriteOnly),"GPIO fixture");
    input.write(gpio+next);input.close();QDir().mkpath(temp.filePath("out"));
    SerialReceiver serial;serial.setRecordingPath(temp.filePath("out"));
    check(serial.begin("FILE",1000000,input.fileName())&&serial.wait(5000),"GPIO replay");
    check(serial.snapshot().gpioDiagCount==2&&serial.snapshot().imuCount==0,"GPIO never counts as raw IMU");
    check(read(temp.filePath("out/gpio_inputs.jsonl")).contains("gpio_input_diag"),"GPIO diagnostic archive");
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {decode();recording();utcV2();firmware136();firmware137();std::cout<<"PASS "<<checks<<" VIO assertions\n";return 0;}
    catch(const std::exception &e){std::cerr<<"FAIL "<<checks<<": "<<e.what()<<'\n';return 1;}
}
