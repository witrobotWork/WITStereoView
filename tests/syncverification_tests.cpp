#include "syncverification.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <iostream>
#include <stdexcept>
namespace {
constexpr qint64 base=1796083200000000LL,start=1000000000LL;
void check(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
Protocol::FrameMetadata frame(quint64 index=1) {
    Protocol::FrameMetadata f;f.sequenceValid=f.frameTimeValid=f.sampleValid=true;f.sequence=quint32(100+index);
    f.localIndex=index;f.captureSession=1;f.receivedNs=start+20000000+qint64(index-1)*20000000;
    f.asciiUnixUs=base+12000+qint64(index-1)*20000;return f;
}
QJsonObject row(int ch,qint64 deltaNs=0,quint64 index=1) {
    const auto offset=qint64(index-1)*20000,shift=ch?deltaNs/1000:0;
    return {{"channel",ch},{"state","one_frame_in_cycle"},{"serial_connection_id",3},{"serial_epoch",4},
        {"capture_session",1},{"first_receive_index",qint64(index)},{"first_frame_seq",qint64(100+index)},
        {"receive_indices",QJsonArray{qint64(index)}},{"rise_host_ns",start+10000000+offset*1000},
        {"next_rise_host_ns",start+30000000+offset*1000},{"rise_unix_us",base+1000+offset+shift},
        {"next_rise_unix_us",base+21000+offset+shift},{"raw_frame_unix_us",base+12000+offset},
        {"frame_host_ns",start+20000000+offset*1000},
        {"midpoint_unix_ns",QString::number((base+5000+offset)*1000+(ch?deltaNs:0))}};
}
void edges(SyncVerification &v,quint64 index) {
    for(int ch=0;ch<2;++ch)for(int i=0;i<3;++i)v.edge({{"channel",ch},{"rising",i!=1},
        {"host_mono_ns",start+10000000+qint64(index-1)*20000000+i*10000000},
        {"serial_connection_id",3},{"epoch",4}});
}
void pair(SyncVerification &v,qint64 difference=2500,quint64 index=1) {
    v.frame(frame(index));edges(v,index);v.cycle(row(0,0,index));v.cycle(row(1,difference,index));
}
SyncVerification begin(const QJsonObject &transport={{"crc",0}}){SyncVerification v;v.begin(start,1,3,4,transport);return v;}
QJsonObject finish(SyncVerification &v,qint64 end=start+100000000) {v.end(end);v.advance(end+2200000000LL);return v.summary(end+10000000000LL);}
void tests() {
    {
        auto v=begin();
        for(int i=1;i<=300;++i){pair(v,2500,quint64(i));v.advance(frame(quint64(i)).receivedNs+15000000);}
        v.frame(frame(301));edges(v,301);v.cycle(row(0,0,301));
        auto bad=row(1,2500,301);bad["first_frame_seq"]=99999;v.cycle(bad);
        const bool rejected=!v.summary(frame(301).receivedNs+15000000)["live_reception"].toObject()["normal"].toBool();
        auto outage=begin();pair(outage);outage.advance(start+1500000000LL);outage.advance(start+5000000000LL);
        auto resumed=frame(2);resumed.receivedNs=start+5010000000LL;outage.frame(resumed);
        for(int ch=0;ch<2;++ch)outage.edge({{"channel",ch},{"host_mono_ns",resumed.receivedNs},{"rising",true},{"serial_connection_id",3},{"epoch",4}});
        for(int ch=0;ch<2;++ch){auto r=row(ch,2500,2);r["rise_host_ns"]=start+5000000000LL;r["next_rise_host_ns"]=start+5020000000LL;r["frame_host_ns"]=resumed.receivedNs;outage.cycle(r);}
        const bool held=!outage.summary(start+5025000000LL)["live_reception"].toObject()["normal"].toBool();
        if(!rejected)std::cerr<<"FAIL: new mismatched pair did not revoke recovery\n";
        if(!held)std::cerr<<"FAIL: a long outage consumed the recovery holdoff\n";
        check(rejected&&held,"live recovery fault refresh regressions");
    }
    {
        auto recovery=begin({{"serial_edge_gaps",0},{"serial_crc",0}});
        for(int i=1;i<=300;++i) {
            pair(recovery,2500,quint64(i));
            if(i==50)recovery.transport({{"serial_edge_gaps",2},{"serial_crc",1}});
            recovery.advance(frame(quint64(i)).receivedNs+15000000);
            if(i==51)check(!recovery.summary(frame(51).receivedNs)["live_reception"].toObject()["normal"].toBool(),
                          "new loss must remain visible during recovery interval");
        }
        const auto result=recovery.summary(frame(300).receivedNs+15000000);
        check(result["live_reception"].toObject()["normal"].toBool(),"stable new data recovers the live status");
        check(result["state"]=="exposure_error"&&result["data_error"].toBool(),"live recovery never erases historical failure");
        check(result["transport_delta"].toObject()["serial_edge_gaps"].toInt()==2,"missing edges remain in exported totals");
        const QJsonArray faults{QJsonObject{{"kind","sequence_gap"},{"record_kind","edge"},{"event_index",1},
            {"host_mono_ns",start+1000000000LL},{"channel",1},{"sequence_previous",65535},{"seq",2},{"sequence_gap",2}}};
        recovery.faults(faults,{});recovery.faults(faults,{});
        const auto history=recovery.summary(frame(300).receivedNs)["fault_history"].toArray();
        check(history.size()==1&&history[0].toObject()["missing_first_seq"].toInt()==0&&history[0].toObject()["missing_last_seq"].toInt()==1,
              "fault history deduplicates and records wrapped missing sequence range");
        recovery.advance(frame(300).receivedNs+2000000000LL);
        check(!recovery.summary(frame(300).receivedNs+2000000000LL)["live_reception"].toObject()["normal"].toBool(),
              "old good frames cannot hide a stopped stream");
    }
    auto v=begin();pair(v,2000000);auto s=finish(v);
    check(s["state"]=="pass"&&s["covered_video_frames"].toInt()==1,"2ms inter-camera skew is reference only; one video per exposure passes");
    check(!s["exposure_skew_controls_verdict"].toBool()&&s["exposure_skew_over_reference_frames"].toInt()==1,"reference threshold never determines correspondence verdict");
    check(s["elapsed_seconds"].toDouble()==.1&&s["completed"].toBool(),"host duration stops at explicit end");
    v=begin();pair(v);v.frame(frame(2));pair(v,2500,3);s=finish(v);
    check(s["state"]=="correspondence_error"&&s["video_without_exposure"].toInt()==1&&s["video"].toObject()["sequence_missing"].toInt()==0,
        "contiguous video with an entirely absent exposure cycle is detected in reverse direction");
    v=begin();pair(v);v.frame(frame(2));v.cycle(row(0,0,2));pair(v,2500,3);s=finish(v);
    check(s["channels"].toArray()[0].toObject()["video_without_exposure"].toInt()==0&&s["channels"].toArray()[1].toObject()["video_without_exposure"].toInt()==1,
        "reverse association identifies which exposure channel is missing");
    v=begin();pair(v);auto noVideo=row(0,0,2);noVideo["state"]="no_video_frame";noVideo["receive_indices"]=QJsonArray{};noVideo["first_receive_index"]=QJsonValue();v.cycle(noVideo);s=finish(v);
    check(s["state"]=="correspondence_error"&&s["channels"].toArray()[0].toObject()["no_frame"].toInt()==1,"exposure without video blocks pass despite tiny skew");
    v=begin();pair(v);auto multi=row(0,0,2);multi["state"]="multiple_video_frames";v.cycle(multi);s=finish(v);
    check(s["state"]=="correspondence_error","multiple video frames in one exposure interval blocks pass");
    v=begin();pair(v);auto f=frame(2);f.sequence=104;v.frame(f);s=finish(v);
    check(s["state"]=="video_error"&&s["video"].toObject()["sequence_missing"].toInt()==2,"video frame-number gap identified independently");
    v=begin();pair(v);f=frame(2);f.sampleValid=false;v.frame(f);check(finish(v)["state"]=="video_error","bad video identified");
    v=begin();pair(v);f=frame(2);f.sequence=101;v.frame(f);check(finish(v)["state"]=="video_error","repeated video frame identified");
    v=begin();pair(v);v.transport({{"crc",1}});check(finish(v)["state"]=="link_error","CRC error cannot be masked by good exposure timing");
    v=begin({{"firmware_dma_errors",2}});pair(v);v.transport({{"firmware_dma_errors",3}});
    check(finish(v)["state"]=="link_error","new firmware DMA recovery blocks pass even if timing looks good");
    v=begin({{"capture_same_level_irqs0",0}});pair(v);v.transport({{"capture_same_level_irqs0",1}});
    check(finish(v)["state"]=="exposure_error","same-level capture IRQ is not silently treated as a clean exposure stream");
    v=begin({{"serial_edge_gaps",0}});pair(v);v.transport({{"serial_edge_gaps",1}});check(finish(v)["state"]=="exposure_error","missing edge record classified as exposure reception error");
    v=begin({{"serial_imu_gaps",0}});pair(v);v.transport({{"serial_imu_gaps",1}});check(finish(v)["state"]=="pass","IMU-only gaps do not replace video/exposure verdict");
    v=begin();pair(v);v.advance(start+2300000000LL);s=v.summary(start+2300000000LL);
    check(s["state"]=="exposure_error"&&s["channels"].toArray()[0].toObject()["signal_timeout"].toBool(),"stopped exposure stream cannot leave old green result");
    v=begin();pair(v);v.interrupt(start+50000000,"disconnect");check(v.summary(start)["state"]=="interrupted","disconnect preserves interruption");
    v=begin();pair(v);v.end(start+100000000);v.transport({{"crc",10}});s=finish(v);
    check(s["state"]=="pass","post-end link events excluded while late cycle results settle");
    v=begin();auto boundary=row(0);boundary["rise_host_ns"]=start-1;v.cycle(boundary);
    check(v.summary(start)["channels"].toArray()[0].toObject()["one_frame"].toInt()==0,"partial start cycle excluded");
    v=begin();pair(v);v.frame(frame(2));s=finish(v);
    check(s["state"]=="pass"&&s["boundary_video_frames"].toInt()==1,"partial terminal period is explicit boundary, not a false missing exposure");
    v=begin();f=frame();f.captureSession=2;v.frame(f);check(v.summary(start)["state"]=="interrupted","capture session change interrupts");
    v=begin();v.frame(frame());s=finish(v);
    check(s["state"]=="link_error"&&s["unverifiable_video_frames"].toInt()==1,"absence of any complete exposure interval is unknown data, not a harmless boundary");
    {
        // Reproduce 0.11.9: serial edges inside the window can pair to video
        // received outside it. Those rows must not inflate counts or latest_pair.
        auto bounded=begin();pair(bounded);bounded.end(start+100000000);
        for(int ch=0;ch<2;++ch) {
            auto before=row(ch,2500,2);before["frame_host_ns"]=start-1;bounded.cycle(before);
            auto after=row(ch,2500,3);after["frame_host_ns"]=start+110000000;bounded.cycle(after);
        }
        auto after=frame(3);after.receivedNs=start+110000000;bounded.frame(after);
        bounded.advance(start+2300000000LL);
        const auto result=bounded.summary(start+2400000000LL);
        check(result["video"].toObject()["received"].toInt()==1&&result["paired_frames"].toInt()==1&&
              result["latest_pair"].toObject()["pa15"].toObject()["first_frame_seq"].toInt()==101,
              "pre-start/post-end associated frames cannot enter successful pair totals or latest pair");
        for(const auto &c:result["channels"].toArray())check(c.toObject()["one_frame"].toInt()==1&&
              c.toObject()["boundary_excluded_cycles"].toInt()==2,"out-of-window cycle evidence explicitly separated from successes");
        auto missing=begin();pair(missing);
        for(int ch=0;ch<2;++ch)missing.cycle(row(ch,2500,2));
        const auto unknown=finish(missing);
        check(unknown["state"]=="link_error"&&unknown["paired_frames"].toInt()==1,
              "cycle row without an accepted in-window video record is unknown, never a fabricated success");
        auto repeated=begin();pair(repeated);repeated.cycle(row(0));
        check(finish(repeated)["channels"].toArray()[0].toObject()["one_frame"].toInt()==1,
              "repeated cycle cannot reuse a successful video index");
        auto actual=begin();auto before=frame();before.receivedNs=start-1;actual.frame(before);
        actual.frame(frame());auto duplicate=frame(2);duplicate.sequence=101;actual.frame(duplicate);
        auto invalid=frame(3);invalid.sequenceValid=false;invalid.sampleValid=false;actual.frame(invalid);
        actual.end(start+100000000);actual.frame(after);actual.advance(start+2300000000LL);
        const auto totals=actual.summary(start+2400000000LL)["verification_interval_counts"].toObject();
        check(totals["pc_received_frames"].toInt()==3&&totals["first_received_frame"].toObject()["receive_index"].toInt()==1&&
              totals["last_received_frame"].toObject()["receive_index"].toInt()==3&&totals["last_received_frame"].toObject()["sequence"].isNull(),
              "actual segment total includes repeated, invalid, unnumbered records and excludes outside records");
    }
    // Independent counters must keep their units/scopes and freeze before late settlement/export.
    const auto readout=[](qint64 ns,qint64 pc,QJsonValue sequence=65136) {
        return QJsonObject{{"observed_host_mono_ns",ns},{"capture_session",1},
            {"serial_connection_id",3},{"serial_epoch",4},{"video_sequence",sequence},
            {"pc_received_frames",pc},{"pa15_exposure_frames",65133},{"pb3_exposure_frames",65132},
            {"video_received_host_mono_ns",ns-8000000},{"status_received_host_mono_ns",ns-42000000},
            {"video_receive_age_ms",8},{"status_receive_age_ms",42}};
    };
    v=begin();auto first=readout(start,0,QJsonValue());
    first["pa15_exposure_frames"]=0;first["pb3_exposure_frames"]=QJsonValue();
    v.counterReadout(first);
    auto latest=readout(start+50000000,63906);v.counterReadout(latest);
    for(const auto &key:{QStringLiteral("capture_session"),QStringLiteral("serial_connection_id"),QStringLiteral("serial_epoch")}) {
        auto other=readout(start+60000000,99999);other[key]=999;v.counterReadout(other);
    }
    v.counterReadout(readout(start-1,99998));v.counterReadout(readout(start+1,99997));
    check(v.summary(start)["frame_counter_snapshots"].toObject()["latest_in_scope"].toObject()==latest,
        "other session, connection, epoch, pre-start and out-of-order snapshots rejected");
    s=finish(v);
    const auto frozen=s["frame_counter_snapshots"].toObject();
    check(frozen["frozen"].toBool()&&frozen["end"].toObject()==latest,"end freezes four actual values and receipt ages");
    check(frozen["start"].toObject()["pc_received_frames"].toInteger(-1)==0&&
          frozen["start"].toObject()["pa15_exposure_frames"].toInteger(-1)==0&&
          frozen["start"].toObject()["video_sequence"].isNull()&&frozen["start"].toObject()["pb3_exposure_frames"].isNull(),
          "valid zero preserved separately from unavailable values");
    v.counterReadout(readout(start+5000000000LL,99996));v.advance(start+9000000000LL);
    check(v.summary(start+10000000000LL)["frame_counter_snapshots"].toObject()==frozen,
        "post-end reception, settlement and later export do not change snapshots");
    auto interrupted=begin();interrupted.counterReadout(latest);interrupted.interrupt(start+60000000,"reconnect");
    interrupted.counterReadout(readout(start+70000000,99995));
    check(interrupted.summary(start)["frame_counter_snapshots"].toObject()["end"].toObject()==latest,
        "interruption retains last in-scope snapshot");
    interrupted.begin(start+1000000000LL,2,5,6,{});
    check(interrupted.summary(start)["frame_counter_snapshots"].toObject()["start"].toObject().isEmpty(),
        "new verification clears snapshots from prior session");
    auto settling=begin();settling.counterReadout(first);settling.end(start+100000000);
    settling.counterReadout(latest);
    check(settling.summary(start)["frame_counter_snapshots"].toObject()["end"].toObject()==first,
        "late snapshot rejected during settling before report completion");
    QTemporaryDir directory;QString error;s["verification_conclusion"]="pass <script>";
    check(directory.isValid()&&writeSyncVerificationReport(directory.filePath("result.json"),s,&error),"save JSON and HTML reports");
    QFile json(directory.filePath("result.json"));check(json.open(QIODevice::ReadOnly),"open exported JSON");
    const auto exported=QJsonDocument::fromJson(json.readAll()).object();check(exported["schema"].toInt()==2&&!exported["exposure_skew_controls_verdict"].toBool(),"report explicitly records new decision basis");
    check(exported["frame_counter_snapshots"].toObject()==frozen,"JSON exports all start/end values without changes");
    QFile html(directory.filePath("result.html"));check(html.open(QIODevice::ReadOnly),"open HTML");
    const auto page=html.readAll();check(page.contains("&lt;script&gt;")&&!page.contains("pass <script>"),"HTML escaping");
    check(page.contains("id='frame-counter-snapshots'")&&page.contains("<td>65136</td><td>63906</td><td>65133</td><td>65132</td>")&&
          page.contains(QStringLiteral("组合视频流帧序列号").toUtf8())&&page.contains(QStringLiteral("本次开流累计").toUtf8()),
          "HTML clearly lists four distinct counters and scopes");
    check(page.contains(QStringLiteral("<td>—</td><td>0</td><td>0</td><td>—</td>").toUtf8()),"HTML preserves zero/null distinction");
    auto scoped=begin();
    auto scopedStart=readout(start,10,10);
    scopedStart["pa15_exposure_frames"]=10;scopedStart["pb3_exposure_frames"]=9;
    scopedStart["pa15_device_cycles"]=9410;scopedStart["pb3_device_cycles"]=9408;
    scopedStart["capture_exposure_baseline"]=QJsonObject{{"ready",true},{"baseline_device_cycles",QJsonArray{9400,9399}},
        {"baseline_after_stream_start",false},{"baseline_received_host_mono_ns",start-100000000}};
    scoped.counterReadout(scopedStart);
    auto scopedEnd=scopedStart;
    scopedEnd["observed_host_mono_ns"]=start+100000000;
    scopedEnd["pa15_exposure_frames"]=16;scopedEnd["pb3_exposure_frames"]=15;
    scopedEnd["pa15_device_cycles"]=9416;scopedEnd["pb3_device_cycles"]=9414;
    scoped.counterReadout(scopedEnd);
    const auto scopedReport=finish(scoped);
    const auto scopedInterval=scopedReport["verification_interval_counts"].toObject();
    check(scopedInterval["pa15_device_cycle_increment"].toInt()==6&&scopedInterval["pa15_capture_exposure_increment"].toInt()==6,
        "export retains independent raw device increments and camera-open exposure increments");
    check(writeSyncVerificationReport(directory.filePath("camera-scope.json"),scopedReport,&error),"save camera-scope JSON and HTML");
    QFile scopedHtml(directory.filePath("camera-scope.html"));check(scopedHtml.open(QIODevice::ReadOnly),"open camera-scope HTML");
    const auto scopedPage=scopedHtml.readAll();
    check(scopedPage.contains("id='exposure-baselines'")&&scopedPage.contains("<td>9416</td><td>9414</td><td>9400</td><td>9399</td>")&&
        scopedPage.contains(QStringLiteral("PA15曝光帧数（本次开流累计）").toUtf8()),
        "HTML includes current-open count, raw GD32 count and independent channel baselines");
    const auto scopedSample=qEnvironmentVariable("WIT_CAMERA_SCOPE_REPORT_SAMPLE");
    if(!scopedSample.isEmpty())check(writeSyncVerificationReport(scopedSample,scopedReport,&error),"save reviewable camera-scope sample");
    auto filteredReport=scopedReport;
    auto filteredStart=scopedStart;auto filteredBaseline=filteredStart["capture_exposure_baseline"].toObject();
    filteredBaseline["startup_excluded_cycles"]=QJsonArray{1,0};
    filteredBaseline["unfiltered_counts"]=QJsonArray{11,9};
    const QJsonObject startupEvent{{"channel",0},{"excluded_cycles",1},{"period_us",3333.375},{"expected_fps",60},
        {"original_status",QJsonObject{{"channels",QJsonArray{QJsonObject{{"cycles",9401}},QJsonObject{{"cycles",9399}}}}}}};
    filteredBaseline["startup_exclusion_evidence"]=QJsonArray{startupEvent};
    filteredStart["capture_exposure_baseline"]=filteredBaseline;
    auto filteredSnapshots=filteredReport["frame_counter_snapshots"].toObject();filteredSnapshots["start"]=filteredStart;
    filteredReport["frame_counter_snapshots"]=filteredSnapshots;
    check(writeSyncVerificationReport(directory.filePath("startup-filter.json"),filteredReport,&error),"save documented startup filter report");
    QFile filteredHtml(directory.filePath("startup-filter.html"));check(filteredHtml.open(QIODevice::ReadOnly),"open startup filter HTML");
    check(filteredHtml.readAll().contains("id='startup-cycle-exclusions'"),"HTML explicitly documents subtraction rather than hiding raw excess");
    QFile filteredJson(directory.filePath("startup-filter.json"));check(filteredJson.open(QIODevice::ReadOnly),"open startup filter JSON");
    check(QJsonDocument::fromJson(filteredJson.readAll()).object()["frame_counter_snapshots"].toObject()["start"].toObject()==filteredStart,
        "export preserves corrected count, unfiltered count, exclusion reason and raw state independently");
    const auto filterSample=qEnvironmentVariable("WIT_STARTUP_FILTER_REPORT_SAMPLE");
    if(!filterSample.isEmpty()) {
        filteredReport["verification_conclusion"]=QStringLiteral("合成示例：仅演示启动短周期排除记录，非设备实测");
        check(writeSyncVerificationReport(filterSample,filteredReport,&error),"save startup filter sample");
    }
    auto example=begin();auto a=readout(start,647,647);a["pa15_exposure_frames"]=642;a["pb3_exposure_frames"]=642;
    example.counterReadout(a);
    for(int i=648;i<=3593;++i) {
        const auto local=quint64(i-647);auto f=frame(local);f.localIndex=quint64(i);f.sequence=quint32(i);example.frame(f);
        edges(example,local);
        for(int ch=0;ch<2;++ch) {auto r=row(ch,2500,local);r["first_receive_index"]=i;
            r["receive_indices"]=QJsonArray{i};r["first_frame_seq"]=i;example.cycle(r);}
        example.advance(f.receivedNs+15000000);
    }
    const auto stop=frame(2946).receivedNs+15000000;
    auto b=readout(stop,3593,3593);b["pa15_exposure_frames"]=3589;b["pb3_exposure_frames"]=3589;
    example.counterReadout(b);const auto exampleReport=finish(example,stop);
    const auto interval=exampleReport["verification_interval_counts"].toObject();
    check(interval["pc_received_frames"].toInt()==2946&&interval["pc_counter_increment"].toInt()==2946&&
          interval["video_sequence_advance"].toInt()==2946&&interval["pa15_device_cycle_increment"].toInt()==2947&&
          interval["pb3_device_cycle_increment"].toInt()==2947,
          "screenshot example: 2946 actual records and PC increment, 2947 separately labelled device increments");
    check(writeSyncVerificationReport(directory.filePath("interval.json"),exampleReport,&error),"save interval HTML and JSON");
    QFile intervalHtml(directory.filePath("interval.html"));check(intervalHtml.open(QIODevice::ReadOnly),"open interval HTML");
    const auto intervalPage=intervalHtml.readAll();
    check(intervalPage.contains(QStringLiteral("验证期间实际收到视频：2946 帧").toUtf8())&&
          intervalPage.contains(QStringLiteral("<td>2946（序号推进）</td><td>2946</td><td>2947</td><td>2947</td>").toUtf8()),
          "report clearly presents actual interval total and four separate snapshot increments");
    const auto intervalSample=qEnvironmentVariable("WIT_INTERVAL_REPORT_SAMPLE");
    if(!intervalSample.isEmpty()) {auto sample=exampleReport;sample["verification_conclusion"]=QStringLiteral("合成示例：复现截图计数与本段匹配规则，非设备实测");
        check(writeSyncVerificationReport(intervalSample,sample,&error),"save interval sample report");}
    const auto samplePath=qEnvironmentVariable("WIT_COUNTER_REPORT_SAMPLE");
    if(!samplePath.isEmpty()) {s["verification_conclusion"]=QStringLiteral("合成测试示例：仅演示四项计数，不代表设备实测");
        check(writeSyncVerificationReport(samplePath,s,&error),"save synthetic sample report");}
    check(writeSyncVerificationReport(directory.filePath("result-again.json"),v.summary(start+20000000000LL),&error),"re-export frozen report");
    QFile again(directory.filePath("result-again.json"));check(again.open(QIODevice::ReadOnly),"open repeated export");
    check(QJsonDocument::fromJson(again.readAll()).object()["frame_counter_snapshots"].toObject()==frozen,"re-export preserves the same four counters");
    v=begin();constexpr int count=5000;
    for(int i=1;i<=count;++i){pair(v,2500,i);v.advance(frame(i).receivedNs+15000000);if(i%100==0)check(v.summary(frame(i).receivedNs)["pending_video_frames"].toInt()<130,"coverage history bounded");}
    s=finish(v,frame(count).receivedNs+40000000);
    check(s["state"]=="pass"&&s["covered_video_frames"].toInt()==count,"continuous segment: every video frame covered, bounded state");
}
}
int main(int argc,char **argv){QCoreApplication app(argc,argv);try{tests();std::cout<<"Video/exposure bidirectional verification PASS\n";return 0;}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
