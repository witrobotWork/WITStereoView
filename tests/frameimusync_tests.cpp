#include "frameimusync.h"
#include <QCoreApplication>
#include <iostream>
#include <stdexcept>

namespace {
constexpr qint64 base=1796083200000000LL,host=1000000000LL;
void check(bool value,const char *reason) {if(!value)throw std::runtime_error(reason);}
Protocol::FrameMetadata video(int i,qint64 time=-1) {
    Protocol::FrameMetadata f;f.localIndex=quint64(i+1);f.captureSession=3;f.receivedNs=host+i*1000000LL;
    f.sequenceValid=f.frameTimeValid=f.sampleValid=true;f.sequence=quint32(i);
    f.asciiUnixUs=base+(time<0?i*1000000LL/60:time);return f;
}
QJsonObject sample(int i,quint32 epoch=0) {
    return {{"kind","imu"},{"serial_connection_id",7},{"epoch",qint64(epoch)},
        {"seq",int(quint16(i))},{"utc_valid",true},{"utc_unix_us",base+i*625LL},
        {"host_mono_ns",host+i*625000LL},{"receive_source","serial_live"},
        {"odr_hz",1600},{"accel_g",QJsonArray{1,2,3}},{"gyro_dps",QJsonArray{4,5,6}},
        {"raw_hex",QString::number(i,16)}};
}
void initialize(FrameImuSync &s) {s.context(7,0,3);s.setClockConfirmed(true);}
void fullRate(bool imuFirst) {
    FrameImuSync s;initialize(s);
    if(imuFirst)for(int i=0;i<=1601;++i)s.imu(sample(i));
    for(int i=0;i<=60;++i)s.frame(video(i),true);
    if(!imuFirst)for(int i=0;i<=1601;++i)s.imu(sample(i));
    s.advance(host+2000000000LL);
    const auto groups=s.takeGroups();
    check(groups.size()==61,"one group per video frame including first boundary");
    check(groups[0]["status"]=="boundary","first frame is explicitly a boundary");
    int count=0,lastSequence=0;
    for(int i=1;i<groups.size();++i) {
        const auto g=groups[i];check(g["complete"].toBool(),"all valid intervals complete");
        const auto samples=g["imu_samples"].toArray();check(samples.size()==26||samples.size()==27,"1600/60 retains 26 or 27 samples");
        for(const auto &v:samples) {const auto r=v.toObject();check(r["seq"].toInt()==++lastSequence,"every sample exactly once and ordered");check(r["raw_hex"].toString()==QString::number(lastSequence,16),"full original record retained");}
        count+=samples.size();
    }
    check(count==1600,"all 1600 samples preserved across 60 intervals");
}
void waitsAndGaps() {
    FrameImuSync s;initialize(s);s.frame(video(0),true);s.frame(video(1),true);s.advance(host);
    check(s.takeGroups().size()==1,"video alone cannot release an empty complete group");
    for(int i=0;i<27;++i)if(i!=10)s.imu(sample(i));
    s.advance(host+100000000LL);check(s.takeGroups().isEmpty(),"wait until IMU passes frame UTC");
    s.imu(sample(27));s.advance(host+100000000LL);auto rows=s.takeGroups();
    check(rows.size()==1&&!rows[0]["complete"].toBool(),"missing IMU makes interval incomplete");
    check(rows[0]["missing_samples"].toInteger()==1,"sequence gap counted");
    FrameImuSync timeout;initialize(timeout);timeout.frame(video(0),true);timeout.frame(video(1),true);
    timeout.advance(host+3000000000LL);rows=timeout.takeGroups();
    check(rows.size()==2&&rows[1]["status"]=="imu_timeout","missing stream times out explicitly");
}
void identitiesAndLimits() {
    FrameImuSync s;initialize(s);s.frame(video(0),true);s.frame(video(1),true);
    s.context(7,1,3);auto rows=s.takeGroups();
    check(rows.size()==2&&rows[1]["status"]=="context_changed","epoch change flushes pending without cross-pairing");
    s.imu(sample(0));check(s.summary()["rejected_samples"].toInteger()==1,"old epoch rejected");
    FrameImuSync duplicate;initialize(duplicate);for(int i=0;i<=27;++i){duplicate.imu(sample(i));if(i==10)duplicate.imu(sample(i));}
    duplicate.frame(video(0),true);duplicate.frame(video(1),true);duplicate.advance(host);rows=duplicate.takeGroups();
    check(rows.size()==2&&rows[1]["sample_count"].toInt()==26,"duplicates never create extra samples");
    check(duplicate.summary()["duplicate_samples"].toInteger()==1,"duplicates visible in summary");
    FrameImuSync limited(8,4);initialize(limited);limited.frame(video(0),true);limited.frame(video(1),true);
    for(int i=0;i<=27;++i)limited.imu(sample(i));
    limited.advance(host);rows=limited.takeGroups();
    check(limited.summary()["sample_evictions"].toInteger()>0,"bounded queue reports eviction");
    check(rows.size()==2&&!rows[1]["complete"].toBool(),"eviction cannot produce complete interval");
    FrameImuSync noClock;noClock.context(7,0,3);for(int i=0;i<=27;++i)noClock.imu(sample(i));
    noClock.frame(video(0),true);noClock.frame(video(1),true);noClock.advance(host);rows=noClock.takeGroups();
    check(rows[1]["data_complete"].toBool()&&!rows[1]["complete"].toBool()&&rows[1]["status"]=="clock_unconfirmed","no unverified clock claim");
}
void wrapAndStop() {
    FrameImuSync s;initialize(s);
    for(int i=0;i<=27;++i){auto r=sample(i);r["seq"]=int(quint16(65525+i));s.imu(r);}
    s.frame(video(0),true);s.frame(video(1),true);s.advance(host);auto rows=s.takeGroups();
    check(rows.size()==2&&rows[1]["complete"].toBool(),"16-bit IMU sequence wraps without a gap");
    s.frame(video(2),true);s.advance(host,true);rows=s.takeGroups();
    check(rows.size()==1&&!rows[0]["complete"].toBool(),"stop flush cannot invent future samples");
}
void videoGapStillWaitsForImu() {
    FrameImuSync s;initialize(s);
    s.frame(video(0),true);s.frame(video(2),true);
    for(int i=0;i<=27;++i)s.imu(sample(i));
    s.advance(host+100000000LL);
    check(s.takeGroups().size()==1,"video gap interval must wait for its late IMU samples");
    for(int i=28;i<=54;++i)s.imu(sample(i));
    s.advance(host+200000000LL);const auto rows=s.takeGroups();
    check(rows.size()==1&&rows[0]["status"]=="video_gap","video gap remains explicit");
    check(rows[0]["sample_count"].toInt()==53,"all available IMU samples retained through video gap");
}
void lostSampleAfterEndBelongsToNextFrame() {
    FrameImuSync s;initialize(s);
    for(int i=0;i<=28;++i)if(i!=27)s.imu(sample(i));
    s.frame(video(0),true);s.frame(video(1,16250),true);s.advance(host);
    const auto rows=s.takeGroups();
    check(rows.size()==2&&rows[1]["complete"].toBool(),"post-end sample loss cannot invalidate previous frame");
    check(rows[1]["missing_samples"].toInteger()==0,"post-end missing sample belongs to next interval only");
}
void vioSampleQuality() {
    for(const auto &flag:QStringList{"data_valid","acquisition_gap","saturated"}) {
        FrameImuSync s;initialize(s);
        for(int i=0;i<=27;++i) {
            auto r=sample(i);r["data_valid"]=true;
            if(i==10)r[flag]=flag!="data_valid";
            s.imu(r);
        }
        s.frame(video(0),true);s.frame(video(1),true);s.advance(host);
        const auto rows=s.takeGroups();
        const auto expected=flag=="data_valid"?"imu_invalid_data":flag=="acquisition_gap"?"imu_acquisition_gap":"imu_saturated";
        check(rows.size()==2&&rows[1]["status"]==expected&&!rows[1]["complete"].toBool(),"VIO quality flags prevent complete interval");
        check(rows[1]["sample_count"].toInt()==26,"flagged samples remain available for diagnosis");
    }
    FrameImuSync invalidUtc;initialize(invalidUtc);
    auto r=sample(0);r["utc_valid"]=false;r["simulated"]=true;invalidUtc.imu(r);
    check(invalidUtc.summary()["rejected_samples"].toInteger()==1,"unmapped UTC never enters grouping even with simulated bit");
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {fullRate(true);fullRate(false);waitsAndGaps();identitiesAndLimits();wrapAndStop();lostSampleAfterEndBelongsToNextFrame();videoGapStillWaitsForImu();vioSampleQuality();}
    catch(const std::exception &e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
    std::cout<<"PASS: full-rate frame IMU association, arrival order, gaps, deadlines, identities, limits, sequence wrap and stop\n";
}
