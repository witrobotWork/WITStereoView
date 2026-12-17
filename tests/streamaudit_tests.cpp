#include "streamaudit.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <iostream>
#include <stdexcept>

namespace {
constexpr qint64 base=1796083200000000LL;
void check(bool v,const char *text) {if(!v) throw std::runtime_error(text);}
QJsonObject edge(quint64 index,int ch,qint64 us,bool rise,qint64 host) {
    return {{"channel",ch},{"seq",int(quint16(index))},{"rising",rise},{"utc_valid",true},
        {"utc_unix_us",base+us},{"mcu_ticks",QString::number(quint64(us)*8)},
        {"epoch",0},{"host_mono_ns",host},{"receive_source","serial_live"},
        {"serial_connection_id",1},{"uart_dropped",0},{"capture_overruns",0},{"simulated",true}};
}
Protocol::FrameMetadata frame(quint32 seq,qint64 us,qint64 host,bool valid=true) {
    Protocol::FrameMetadata f; f.sequenceValid=f.frameTimeValid=true; f.captureSession=1;
    f.localIndex=quint64(seq)+1; f.sequence=seq; f.asciiUnixUs=base+us;
    f.receivedNs=host; f.sampleValid=valid; return f;
}
void basic() {
    SequenceAudit s;
    for(auto seq:{0xfffffffeU,0xffffffffU,0U,2U,2U,1U}) s.observe(true,seq,1);
    s.observe(false,0,1); s.observe(true,900,2);
    auto j=s.json();
    check(j["received"].toInteger()==8&&j["sequence_missing"].toInteger()==1,"sequence gaps include 32-bit wrap");
    check(j["duplicates"].toInteger()==1&&j["backwards_or_resets"].toInteger()==1&&j["without_sequence"].toInteger()==1,"duplicate/reset/unknown separate");
    CycleAudit a;
    // Four cycles: zero samples, one valid sample, two samples, one broken JPEG.
    for(int ch=0;ch<2;++ch) {
        for(int i=0;i<4;++i) {
            a.edge(edge(quint64(i)*2,ch,10000+i*20000,true,1000000000LL+i*20000000));
            a.edge(edge(quint64(i)*2+1,ch,20000+i*20000,false,1010000000LL+i*20000000));
        }
        a.edge(edge(8,ch,90000,true,1080000000));
    }
    a.frame(frame(1,35000,1025000000),true);
    a.frame(frame(2,55000,1045000000),true); a.frame(frame(3,57000,1047000000),true);
    a.frame(frame(4,75000,1065000000,false),true);
    a.advance(4000000000LL);
    auto summary=a.summary();
    for(const auto &entry:summary["channels"].toArray()) {
        const auto c=entry.toObject();
        check(c["complete_cycles"].toInteger()==4,"complete cycles independent of video arrivals");
        check(c["no_frame_cycles"].toInteger()==1&&c["one_frame_cycles"].toInteger()==1,"zero and one frame cycle classification");
        check(c["multiple_frame_cycles"].toInteger()==1&&c["bad_video_cycles"].toInteger()==1,"multiple and rejected JPEG cycle classification");
    }
    const auto rows=a.takeRows(); check(rows.size()==8,"one row per channel per complete period");
    check(rows[1]["midpoint_unix_ns"].toString()==QString::number((base+35000)*1000),"midpoint belongs to same sealed cycle");
    // Missing edge must never manufacture a complete high interval.
    CycleAudit broken;
    broken.edge(edge(0,0,10000,true,1000000000));
    broken.edge(edge(2,0,20000,false,1010000000));
    broken.edge(edge(3,0,30000,true,1020000000));
    broken.advance(5000000000LL);
    check(broken.summary()["channels"].toArray()[0].toObject()["complete_cycles"].toInteger()==0,"gap rejects partial period");
    CycleAudit delayed;
    for(int ch=0;ch<2;++ch) {
        delayed.edge(edge(65535,ch,10000,true,1000000000));
        delayed.edge(edge(65536,ch,20001,false,1010000000));
        delayed.edge(edge(65537,ch,30000,true,1020000000));
    }
    delayed.advance(1500000000); check(delayed.takeRows().isEmpty(),"wait for reordered pipeline arrivals");
    delayed.frame(frame(8,25000,1200000000),true); delayed.advance(3100000000);
    const auto d=delayed.takeRows(); check(d.size()==2&&d[0]["state"]=="one_frame_in_cycle","late frames and 16-bit edge wrap");
    check(d[0]["midpoint_unix_ns"].toString().endsWith("500"),"half microsecond retained");
}
void captureExposureScope() {
    CaptureExposureCounts counts;
    const auto status=[](qint64 ns,quint32 pa,quint32 pb,qint64 uptime=1000) {
        return QJsonObject{{"host_mono_ns",ns},{"uptime_ms",uptime},
            {"channels",QJsonArray{QJsonObject{{"cycles",qint64(pa)}},QJsonObject{{"cycles",qint64(pb)}}}}};
    };
    counts.observe(status(100,5082,5081),7);
    counts.context(1,110,7);
    counts.observe(status(120,5215,5214),7);
    auto j=counts.json();auto c=j["counts"].toArray();
    check(c[0].toInteger()==133&&c[1].toInteger()==133,"capture counters subtract independent GD32 baselines");
    counts.context(0,0,7);counts.observe(status(130,6000,6000),7);
    check(counts.json()["counts"].toArray()[0].isNull(),"disconnect stays empty while serial status continues");
    counts.context(2,140,7);counts.observe(status(150,6010,6012),7);
    c=counts.json()["counts"].toArray();
    check(c[0].toInteger()==10&&c[1].toInteger()==12,"camera reopen resets despite unchanged serial connection, does not force equal counts");
    counts.observe(status(145,999999,999999),7);
    check(counts.json()["counts"].toArray()==c,"out of order status cannot inflate exposure counts");
    counts.context(3,200,8);
    check(!counts.json()["ready"].toBool(),"new connection does not reuse old raw baseline");
    counts.observe(status(220,9400,9399),8);
    check(counts.json()["baseline_after_stream_start"].toBool()&&counts.json()["counts"].toArray()[0].toInteger()==0,
        "missing pre-open baseline is marked late, never derived from video index");
    counts.observe(status(230,9533,9532),8);
    check(counts.json()["counts"].toArray()[0].toInteger()==133,"late baseline accumulates genuine status increments");
    counts.observe(status(240,1,1,1),8);
    check(counts.json()["device_counter_reset"].toBool()&&counts.json()["counts"].toArray()[0].isNull(),
        "device reboot invalidates comparison rather than creating huge increments");
    counts.clear();counts.observe(status(100,0xfffffffeU,0xffffffffU),9);counts.context(4,110,9);
    counts.observe(status(120,1,2),9);
    c=counts.json()["counts"].toArray();
    check(c[0].toInteger()==3&&c[1].toInteger()==3,"32-bit device counter wrap keeps correct per-open increments");
}
void startupShortCycle() {
    constexpr qint64 t=1000000000LL;
    const auto status=[](qint64 ns,int pa,int pb,int paPeriod=26667,int pbPeriod=133333) {
        const auto ch=[](int cycles,int ticks) {return QJsonObject{{"cycles",cycles},{"status",2},{"valid",true},
            {"period_ticks",ticks},{"high_ticks",ticks/2}};};
        return QJsonObject{{"host_mono_ns",ns},{"capture_tick_hz",8000000},
            {"channels",QJsonArray{ch(pa,paPeriod),ch(pb,pbPeriod)}}};
    };
    const auto init=[&](CaptureExposureCounts &c,double fps=60) {
        c.observe(status(t-1,100,100),7);c.context(1,t,7,fps);
    };
    CaptureExposureCounts c;init(c);
    c.observe(status(t+100,101,100),7,true);
    auto j=c.json();
    check(j["counts"].toArray()==QJsonArray{0,0}&&j["unfiltered_counts"].toArray()==QJsonArray{1,0}&&
        j["startup_excluded_cycles"].toArray()==QJsonArray{1,0},"only observed first short startup cycle is excluded");
    c.observe(status(t+200,2562,2561,133333),7,false);
    j=c.json();
    check(j["counts"].toArray()==QJsonArray{2461,2461}&&j["baseline_device_cycles"].toArray()==QJsonArray{100,100},
        "later equal real exposures retain subtraction of documented startup cycle, unchanged raw baseline");
    check(j["startup_exclusion_evidence"].toArray()[0].toObject()["original_status"].toObject()==status(t+100,101,100),
        "excluded cycle preserves original independent status");
    c.observe(status(t+300,2563,2562),7,false);
    check(c.json()["counts"].toArray()==QJsonArray{2462,2462},"short period during streaming is retained");
    CaptureExposureCounts normal;init(normal);normal.observe(status(t+100,101,101,133333),7,true);
    check(normal.json()["counts"].toArray()==QJsonArray{1,1},"normal startup cycles are not subtracted");
    normal.observe(status(t+200,102,101),7,true);
    check(normal.json()["counts"].toArray()==QJsonArray{2,1},"later short startup cycle does not become first");
    CaptureExposureCounts streaming;init(streaming);streaming.observe(status(t+100,101,100),7,false);
    check(streaming.json()["counts"].toArray()==QJsonArray{1,0},"post-first-video short cycle is never hidden");
    CaptureExposureCounts batch;init(batch);batch.observe(status(t+100,102,100),7,true);
    check(batch.json()["counts"].toArray()==QJsonArray{2,0},"multi-cycle status cannot identify which period caused increments");
    CaptureExposureCounts unknown;init(unknown,0);unknown.observe(status(t+100,101,100),7,true);
    check(unknown.json()["counts"].toArray()==QJsonArray{1,0},"unknown requested frame rate cannot filter");
    CaptureExposureCounts invalid;init(invalid);
    auto bad=status(t+100,101,100);auto channels=bad["channels"].toArray();auto pa=channels[0].toObject();
    pa["high_ticks"]=0;channels[0]=pa;bad["channels"]=channels;invalid.observe(bad,7,true);
    check(invalid.json()["counts"].toArray()==QJsonArray{1,0},"incomplete period does not justify exclusion");
    c.context(0,0,7);c.context(2,t+400,7,60);c.observe(status(t+500,2564,2562),7,true);
    check(c.json()["counts"].toArray()==QJsonArray{0,0}&&c.json()["startup_excluded_cycles"].toArray()==QJsonArray{1,0},
        "reopen uses its own baseline and independently observed startup cycle");
    CaptureExposureCounts pb;init(pb);pb.observe(status(t+100,100,101,133333,19133),7,true);
    check(pb.json()["counts"].toArray()==QJsonArray{0,0}&&pb.json()["startup_excluded_cycles"].toArray()==QJsonArray{0,1},
        "same evidence rule is independent for both channels, not a hardcoded PA15 minus one");
}
void startupLongCycle() {
    constexpr qint64 t=1000000000LL;
    const auto status=[](qint64 ns,int pa,int pb,int paPeriod,int pbPeriod) {
        const auto ch=[](int cycles,int ticks){return QJsonObject{{"cycles",cycles},{"status",2},{"valid",true},
            {"period_ticks",ticks},{"high_ticks",ticks/2}};};
        return QJsonObject{{"host_mono_ns",ns},{"capture_tick_hz",8000000},
            {"channels",QJsonArray{ch(pa,paPeriod),ch(pb,pbPeriod)}}};
    };
    const auto init=[&](CaptureExposureCounts &c,double fps=60){
        c.observe(status(t-1,100,100,133333,133333),7);c.context(1,t,7,fps);
    };
    CaptureExposureCounts c;init(c);
    const auto original=status(t+100,101,101,18604651,18604651); // about 0.43 Hz
    c.observe(original,7,true);auto j=c.json();
    check(j["counts"].toArray()==QJsonArray{0,0}&&j["unfiltered_counts"].toArray()==QJsonArray{1,1},
        "both long startup cycles excluded while raw increments remain");
    check(j["startup_exclusion_evidence"].toArray().size()==2&&
        j["startup_exclusion_evidence"].toArray()[0].toObject()["classification"]=="long_startup_cycle"&&
        j["startup_exclusion_evidence"].toArray()[0].toObject()["original_status"].toObject()==original,
        "long startup exclusion records classification and original status");
    c.observe(status(t+200,107,107,133333,133333),7,false);
    check(c.json()["counts"].toArray()==QJsonArray{6,6},"normal stream counts continue after exclusion");
    CaptureExposureCounts boundary;init(boundary,50);
    boundary.observe(status(t+100,101,101,640000,640001),7,true);
    check(boundary.json()["counts"].toArray()==QJsonArray{1,0},"four periods retained; strictly longer excluded using requested FPS");
    CaptureExposureCounts stream;init(stream);stream.observe(original,7,false);
    check(stream.json()["counts"].toArray()==QJsonArray{1,1},"long period after first video remains diagnostic");
    CaptureExposureCounts later;init(later);later.observe(status(t+100,101,100,133333,133333),7,true);
    later.observe(status(t+200,102,101,18604651,18604651),7,true);
    check(later.json()["counts"].toArray()==QJsonArray{2,0},"first increment eligibility independent per channel");
    CaptureExposureCounts batch;init(batch);batch.observe(status(t+100,102,102,18604651,18604651),7,true);
    check(batch.json()["counts"].toArray()==QJsonArray{2,2},"latest period cannot classify multiple unseen cycles");
    CaptureExposureCounts unknown;init(unknown,0);unknown.observe(original,7,true);
    check(unknown.json()["counts"].toArray()==QJsonArray{1,1},"no invented long threshold without requested FPS");
    CaptureExposureCounts invalid;init(invalid);
    auto bad=original;auto channels=bad["channels"].toArray();auto pa=channels[0].toObject();
    pa["valid"]=false;channels[0]=pa;bad["channels"]=channels;invalid.observe(bad,7,true);
    check(invalid.json()["counts"].toArray()==QJsonArray{1,0},"invalid measurement cannot justify exclusion");
}
void latestDisplay() {
    std::deque<ImuUtcStamp> imuHistory{{100,base+100,2,10,true,false},{200,base+600,2,11,true,false}};
    check(nearestImuUtc(imuHistory,base+450,2).value("seq").toInt()==11,"nearest IMU uses device UTC, including following sample");
    check(nearestImuUtc(imuHistory,base+350,2).value("seq").toInt()==10,"equidistant IMU consistently selects earlier sample");
    check(nearestImuUtc(imuHistory,base+100,2).value("delta_us").toInteger()==0,"exact IMU timestamp match");
    check(nearestImuUtc(imuHistory,base+700,2).isEmpty(),"one-sided IMU remains pending until later sample arrives");
    check(nearestImuUtc(imuHistory,base+450,3).isEmpty()&&nearestImuUtc(imuHistory,base+450,2,100).isEmpty(),"epoch mismatch and excessive IMU distance rejected");
    CycleAudit audit;LatestValidFrame latest;
    audit.edge(edge(10,0,10000,true,1000000000));
    check(completeTimestampTexts(latest,audit.latestCompleteCycles())[1].isEmpty(),"rising edge alone is not displayed");
    audit.edge(edge(11,0,20001,false,1010001000));
    check(audit.latestCompleteCycles()[0].toObject().isEmpty(),"rise/fall waits for next rise to seal period");
    audit.edge(edge(12,0,30000,true,1020000000));
    const auto sealed=audit.latestCompleteCycles()[0].toObject();
    check(sealed["rise_unix_us"].toInteger()==base+10000&&sealed["fall_unix_us"].toInteger()==base+20001,
        "latest timestamps use rise/fall from the same sealed period, not newest unpaired rise");
    check(sealed["midpoint_unix_ns"].toString()==QString::number((base+15000)*1000+500),"sealed midpoint retains half microsecond");
    check(audit.takeRows().isEmpty(),"timestamp display does not wait for video audit arrival grace");
    audit.edge(edge(13,0,40000,false,1030000000));
    check(audit.latestCompleteCycles()[0].toObject()==sealed,"partial next period does not overwrite completed display");
    auto texts=completeTimestampTexts(latest,audit.latestCompleteCycles());
    check(texts[0].isEmpty()&&texts[2].isEmpty()&&texts[1].contains(sealed["rise_utc"].toString())&&
        texts[1].contains(sealed["fall_utc"].toString())&&texts[1].contains(sealed["midpoint_utc"].toString()),"only completed channel is displayed with all three matching timestamps");
    LatestValidFrame alignedFrame;alignedFrame.observe(frame(10,21000,1040000000));
    const QJsonObject imu{{"seq",99},{"utc_valid",true},{"utc_unix_us",base+21001}};
    const auto aligned=alignedTimestampRows(alignedFrame,imu,audit.latestCompleteCycles());
    check(aligned[0].utc==Protocol::utcNanosecondsText((base+21000)*1000)&&
        aligned[1].utc==Protocol::utcNanosecondsText((base+21001)*1000),"video and IMU use the same fixed timestamp format");
    check(aligned[2].utc==Protocol::utcNanosecondsText((base+10000)*1000)&&
        aligned[3].utc==Protocol::utcNanosecondsText((base+20001)*1000)&&aligned[4].utc.endsWith("000500Z"),"aligned pulse rows preserve full period and fractional midpoint");
    check(aligned[5].utc.isEmpty()&&aligned[6].utc.isEmpty()&&aligned[7].utc.isEmpty(),"unready channel adds no fake aligned rows");
    check(aligned[0].utc.size()==aligned[1].utc.size()&&aligned[1].utc.size()==aligned[4].utc.size(),"all fractional timestamp digits line up");
    audit.edge(edge(16,0,50000,true,1040000000));
    check(audit.latestCompleteCycles()[0].toObject().isEmpty(),"sequence gap clears uncertain pulse display");
    latest.observe(frame(7,12000,1002000000));
    latest.observe(frame(8,13000,1003000000,false));
    auto noTime=frame(9,14000,1004000000);noTime.frameTimeValid=false;latest.observe(noTime);
    check(latest.available&&latest.value.sequence==7,"rejected JPEG and unfinished timestamp never replace latest valid video time");
    latest.observe(frame(2,10000,1000000000));
    check(latest.value.sequence==7,"late older sample cannot replace current value");
    auto newSession=frame(10,15000,1005000000,false);newSession.captureSession=2;latest.observe(newSession);
    check(!latest.available&&completeTimestampTexts(latest,audit.latestCompleteCycles())[0].isEmpty(),"invalid first frame in new session hides old timestamp");
    newSession.sampleValid=true;latest.observe(newSession);
    check(latest.available&&completeTimestampTexts(latest,audit.latestCompleteCycles())[0].contains(Protocol::utcText(base+15000)),"complete video timestamp publishes immediately");
    for(int ch=0;ch<2;++ch) {
        audit.edge(edge(20,ch,60000,true,1050000000));audit.edge(edge(21,ch,70000,false,1060000000));audit.edge(edge(22,ch,80000,true,1070000000));
    }
    audit.frame(frame(44,75000,1065000000),true);audit.advance(3100000000);
    const auto paired=audit.latestSharedFrame();
    check(paired.value("pa15").toObject().value("first_frame_seq").toInt()==44&&
        paired.value("pb3").toObject().value("first_frame_seq").toInt()==44,"paired display selects the same video frame on both channels");
    check(timestampPairCurrent(paired,1,1,0,3100000000LL),"camera/exposure pairing needs no IMU");
    check(!timestampPairCurrent(paired,2,1,0,3100000000LL)&&
          !timestampPairCurrent(paired,1,2,0,3100000000LL)&&
          !timestampPairCurrent(paired,1,1,1,3100000000LL),"old session, connection or clock cannot display");
    check(!timestampPairCurrent(paired,1,1,0,5000000000LL),"expired timestamp comparison hidden");
    auto incomplete=paired;incomplete.remove("pb3");
    check(!timestampPairCurrent(incomplete,1,1,0,3100000000LL),"missing exposure channel cannot form pair");
    auto mixed=paired;auto other=mixed["pb3"].toObject();other["first_receive_index"]=999;mixed["pb3"]=other;
    check(!timestampPairCurrent(mixed,1,1,0,3100000000LL),"different video frames cannot share a comparison");
    auto restarted=paired;
    for(const auto &pin:{"pa15","pb3"}) {auto row=restarted[pin].toObject();row["serial_epoch"]=3;restarted[pin]=row;}
    check(timestampPairCurrent(restarted,1,1,3,3100000000LL),"nonzero clock epoch works without a latest IMU");
    auto reset=edge(0,0,1,true,1080000000);reset["epoch"]=1;audit.edge(reset);
    check(audit.latestSharedFrame().isEmpty(),"serial epoch change clears paired frame values");
    check(audit.latestCompleteCycles()[0].toObject().isEmpty()&&audit.latestCompleteCycles()[1].toObject().isEmpty(),"MCU epoch change hides completed timestamps on both channels");
}
void videoFirstGate() {
    VideoFirstStrobe gate;gate.context(1,1,0);
    check(!gate.edge(edge(0,0,10000,true,1000000000)),"serial before first video is not counted");
    gate.frame(frame(0,11000,1010000000,false));
    check(!gate.ready(),"bad first video does not open gate");
    gate.frame(frame(1,12000,1020000000));
    check(gate.ready()&&gate.startNs()==1020000000,"first complete video opens gate");
    check(!gate.edge(edge(1,0,15000,false,1019000000)),"queued old edge excluded by arrival boundary");
    gate.edge(edge(1,0,16000,false,1021000000));
    check(gate.summary()["strobe_pairs_pa15"].toInteger()==0,"first falling edge cannot invent a cycle");
    gate.edge(edge(65535,0,20000,true,1030000000));gate.edge(edge(0,0,21000,false,1031000000));
    gate.edge(edge(1,0,22000,true,1040000000));gate.edge(edge(1,0,22000,true,1040000001));
    gate.edge(edge(2,0,23000,false,1041000000));
    check(gate.summary()["strobe_pairs_pa15"].toInteger()==2,"sequence wrap and duplicate do not create extra cycles");
    gate.edge(edge(3,0,24000,true,1050000000));gate.edge(edge(5,0,25000,false,1051000000));
    check(gate.summary()["strobe_pairs_pa15"].toInteger()==2,"missing edge never forms a pair");
    gate.context(2,1,0);check(!gate.ready(),"camera restart closes gate while serial stays connected");
    gate.frame(frame(9,26000,1060000000));check(!gate.ready(),"old camera session cannot reopen gate");
    auto next=frame(0,26000,1070000000);next.captureSession=2;gate.frame(next);
    check(gate.ready()&&gate.summary()["strobe_pairs_pa15"].toInteger()==0,"new first video resets prior counts");
    gate.context(2,2,0);check(!gate.ready(),"serial reconnection waits for new video sample");
    gate.frame(next);auto stale=edge(0,0,27000,true,1071000000);
    check(!gate.edge(stale),"old serial connection excluded");
    gate.context(2,2,1);check(!gate.ready(),"MCU clock reset waits for new video sample");
}
void delayedPublicationAndRebase() {
    VideoFirstStrobe gate;
    gate.context(1,1,0,1000);
    gate.edge(edge(4,0,9900,true,1099));
    gate.edge(edge(5,0,10000,false,1100));
    gate.edge(edge(6,0,11000,true,1101));
    gate.edge(edge(7,0,12000,false,1102));
    check(!gate.ready(),"earlier poll may publish edges before video");
    gate.frame(frame(0,10000,1090,false));
    gate.frame(frame(1,11000,1100));
    gate.frame(frame(2,12000,1105,false));
    auto counts=gate.summary();
    check(counts["video_parsed"].toInteger()==2&&counts["video_bad"].toInteger()==1,"pre-roll bad video excluded; later bad video recorded");
    check(counts["strobe_pairs_pa15"].toInteger()==1,"already queued post-cutoff edges are counted, including equality at cutoff");
    check(counts["strobe_frames"].toInteger()==0,"two-channel headline uses the smaller pair count");
    gate.discardFrameHistoryBefore(1102);
    gate.frame(frame(3,13000,1120));
    gate.frame(frame(4,14000,1130));
    // Reset arrives before frames 3 and 4 but its serial publication is delayed.
    gate.context(1,1,1,1115);
    check(gate.startNs()==1120&&gate.summary()["video_complete"].toInteger()==2,"late MCU reset reuses only video captured after reset");
    check(!gate.edge(edge(8,0,13000,true,1140)),"old MCU epoch cannot enter new comparison");
    gate.context(1,2,0,1135);
    check(!gate.ready(),"reconnect excludes already polled video from before connection");
    gate.frame(frame(5,15000,1140,false));
    gate.frame(frame(6,16000,1145));
    check(gate.startNs()==1145&&gate.summary()["video_complete"].toInteger()==1,"serial reconnect rebases the video count on a complete frame");
    auto rise=edge(10,1,16000,true,1146);rise["serial_connection_id"]=2;
    auto badFall=edge(11,1,16000,false,1147);badFall["serial_connection_id"]=2;
    gate.edge(rise);gate.edge(badFall);
    check(gate.summary()["strobe_pairs_pb3"].toInteger()==0,"non-increasing device time rejects the pair");
    check(gate.takeIssues().last().toObject()["kind"]=="strobe_non_increasing_device_time","rejected pair retains diagnostic evidence");
}
void sharedUtcFirstFrame() {
    VideoFirstStrobe gate;
    gate.context(0,1,0,0,true);
    gate.edge(edge(0,0,10000,true,1010000000));
    gate.edge(edge(1,0,10500,false,1010500000));
    gate.edge(edge(2,0,26000,true,1026000000));
    gate.edge(edge(0,1,11000,true,1011000000));
    gate.edge(edge(1,1,11500,false,1011500000));
    gate.context(1,1,0,0,true);
    gate.frame(frame(8,12000,1030000000,false));
    check(!gate.ready(),"a bad JPEG does not anchor exposure");
    gate.frame(frame(9,12000,1035000000));
    auto counts=gate.summary();
    check(counts["exposure_count_basis"]=="shared_device_utc"&&counts["strobe_pairs_pa15"].toInteger()==1&&
        counts["strobe_pairs_pb3"].toInteger()==0,"first UTC cycle survives earlier USB delivery and waits for an unfinished channel");
    gate.edge(edge(2,1,27000,true,1040000000));
    counts=gate.summary();
    check(counts["video_complete"].toInteger()==1&&counts["strobe_frames"].toInteger()==1,
        "two independently delivered channels align to the same first video frame");
    for(const auto &channel:counts["channels"].toArray())
        check(channel.toObject()["first_video_cycle_confirmed"].toBool(),"actual consecutive edges confirm each first-frame cycle");
    gate.context(2,1,0,0,true);
    auto reopened=frame(20,27000,1041000000);reopened.captureSession=2;gate.frame(reopened);
    check(gate.summary()["strobe_frames"].toInteger()==0,"next rise at exactly the frame UTC starts a new period");
    gate.context(2,2,0,1042000000,true);
    reopened.receivedNs=1043000000;gate.frame(reopened);
    gate.edge(edge(3,1,27500,false,1044000000));
    auto lastFall=edge(3,1,27500,false,1044000000);lastFall["serial_connection_id"]=2;
    auto nextRise=edge(4,1,43000,true,1045000000);nextRise["serial_connection_id"]=2;
    gate.edge(lastFall);gate.edge(nextRise);
    check(gate.summary()["strobe_pairs_pb3"].toInteger()==0,"an old connection or a missing rise cannot complete a cycle");
    gate.context(3,2,0,1042000000,true);
    auto noUtc=frame(0,45000,1050000000);noUtc.captureSession=3;noUtc.frameTimeValid=false;gate.frame(noUtc);
    check(gate.summary()["exposure_count_basis"]=="host_arrival","unavailable frame UTC is reported as host-arrival counting");
}
void recordingBoundaryCycleEvidence() {
    CycleAudit live,recording;
    live.frame(frame(10,12000,1070000000),true);
    recording.beginRecordingWindow(1100000000,1,0,live);
    recording.frame(frame(11,22000,1090000000),true); // Queued before save, polled afterward.
    for(int i=0;i<=4;++i) {
        recording.edge(edge(i*2,0,10000+i*10000,true,1110000000+i*10000000LL));
        if(i!=4)recording.edge(edge(i*2+1,0,15000+i*10000,false,1115000000+i*10000000LL));
    }
    recording.frame(frame(13,42000,1150000000),true);
    recording.advance(3200000000,true);
    const auto rows=recording.takeRows();
    check(rows.size()==4&&rows[0]["state"]=="video_before_recording_start"&&rows[1]["state"]=="video_before_recording_start",
        "both kinds of pre-save video identify boundary cycles without logging pre-save video metadata");
    check(rows[0]["first_receive_index"].isNull()&&rows[2]["state"]=="no_video_frame"&&rows[3]["state"]=="one_frame_in_cycle",
        "actual in-window missing video is still reported");
    const auto report=recording.summary();const auto channel=report["channels"].toArray().first().toObject();
    check(report["received_frames"].toInteger()==1&&channel["boundary_cycles"].toInteger()==2&&channel["no_frame_cycles"].toInteger()==1,
        "boundary coverage and actual missing video use distinct totals");
}
void longRun() {
    CycleAudit audit; SequenceAudit sequences; QElapsedTimer timer; timer.start();
    constexpr int frames=4*60*60*60;
    // 4h of every 60 Hz frame and every edge, accelerated; not a hardware soak.
    for(int i=0;i<=frames;++i) {
        const qint64 us=10000+qint64(i)*1000000/60,host=1000000000LL+us*1000;
        for(int ch=0;ch<2;++ch) audit.edge(edge(quint64(i)*2,ch,us,true,host));
        if(i==frames) break;
        audit.frame(frame(quint32(i),us+12000,host+13000000),true);
        sequences.observe(true,quint32(i),1);
        for(int ch=0;ch<2;++ch) audit.edge(edge(quint64(i)*2+1,ch,us+10000,false,host+10000000));
        audit.advance(host+14000000);
        audit.takeRows();
        if(i%6000==0) check(audit.summary()["retained_frames"].toInteger()<400,"long-run history remains bounded");
    }
    audit.advance(20000000000000LL,true); audit.takeRows();
    for(const auto &entry:audit.summary()["channels"].toArray()) {
        const auto c=entry.toObject();
        check(c["complete_cycles"].toInteger()==frames&&c["one_frame_cycles"].toInteger()==frames,"4h: every cycle has exactly one original frame");
        check(c["no_frame_cycles"].toInteger()==0&&c["multiple_frame_cycles"].toInteger()==0&&c["invalid_edge_transitions"].toInteger()==0,"4h: no wrap-induced missing/duplicate cycles");
    }
    check(audit.summary()["queue_drops"].toInteger()==0&&audit.summary()["row_drops"].toInteger()==0,"4h: no history overflow");
    std::cout<<"Accelerated 4h: "<<frames<<" video frames, "<<quint64(frames)*4+2<<" edges; "<<timer.elapsed()<<" ms; PASS\n";
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {basic();captureExposureScope();startupShortCycle();startupLongCycle();latestDisplay();videoFirstGate();delayedPublicationAndRebase();sharedUtcFirstFrame();recordingBoundaryCycleEvidence(); if(app.arguments().contains("--long")) longRun(); std::cout<<"Stream audit PASS\n";return 0;}
    catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
}
