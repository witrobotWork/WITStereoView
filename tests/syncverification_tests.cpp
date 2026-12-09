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
        {"serial_connection_id",3},{"epoch",4},{"utc_valid",true},{"utc_unix_us",base+1000+qint64(index-1)*20000+i*10000}});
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
        for(int ch=0;ch<2;++ch){auto r=row(ch,2500,2);r["rise_host_ns"]=start+5000000000LL;r["next_rise_host_ns"]=start+5020000000LL;outage.cycle(r);}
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
    QTemporaryDir directory;QString error;s["verification_conclusion"]="pass <script>";
    check(directory.isValid()&&writeSyncVerificationReport(directory.filePath("result.json"),s,&error,v.events()),"save JSON, HTML and timeline reports");
    QFile json(directory.filePath("result.json"));check(json.open(QIODevice::ReadOnly),"open exported JSON");
    const auto exported=QJsonDocument::fromJson(json.readAll()).object();check(exported["schema"].toInt()==3&&exported["timeline_file"]=="result.events.jsonl"&&
        !exported["exposure_skew_controls_verdict"].toBool(),"report explicitly names its structured evidence file and decision basis");
    QFile html(directory.filePath("result.html"));check(html.open(QIODevice::ReadOnly),"open HTML");
    const auto page=html.readAll();check(page.contains("&lt;script&gt;")&&!page.contains("pass <script>"),"HTML escaping");
    v=begin();constexpr int count=5000;
    for(int i=1;i<=count;++i){pair(v,2500,i);v.advance(frame(i).receivedNs+15000000);if(i%100==0)check(v.summary(frame(i).receivedNs)["pending_video_frames"].toInt()<130,"coverage history bounded");}
    s=finish(v,frame(count).receivedNs+40000000);
    check(s["state"]=="pass"&&s["covered_video_frames"].toInt()==count,"continuous segment: every video frame covered, bounded state");
}
void detailedTimeline() {
    auto v=begin({{"serial_crc",0}});
    pair(v);
    auto f=frame(2);f.sequence=106;f.sampleValid=false;f.sampleValidationError="missing_terminal_eoi";v.frame(f);
    v.videoClockJump(f,f.asciiUnixUs-1500000,true);
    auto none=row(0,0,2);none["state"]="no_video_frame";none["cycle_index"]=19;none["rise_seq"]=33;none["fall_seq"]=34;none["next_rise_seq"]=35;
    none["receive_indices"]=QJsonArray{};none["received_video_samples"]=0;v.cycle(none);
    auto multi=row(1,0,2);multi["state"]="multiple_video_frames";multi["cycle_index"]=20;
    multi["video_evidence"]=QJsonArray{QJsonObject{{"device_frame_seq",106}},QJsonObject{{"device_frame_seq",107}}};v.cycle(multi);
    QJsonArray faults;
    for(int i=1;i<=320;++i)faults.append(QJsonObject{{"kind","crc_candidate_failed"},{"event_index",i},
        {"host_mono_ns",start+50000000+i},{"stream_offset",i*36},{"crc_calculated",7},{"crc_received",8}});
    v.faults(faults,{});
    v.faults(QJsonArray{faults.last()},{});
    v.transport({{"serial_crc",320}},start+80000000);
    v.transport({{"serial_crc",5}},start+81000000);
    v.transport({{"serial_crc",7}},start+82000000);
    v.transport({{"serial_crc",2}},start+83000000);
    const auto summary=finish(v);
    check(summary["fault_history"].toArray().size()==256&&summary["fault_history_dropped"].toInt()==64,
        "the on-screen recent-fault summary is still bounded");
    QTemporaryDir directory;QString error;
    check(writeSyncVerificationReport(directory.filePath("detailed.json"),summary,&error,v.events()),"stream detailed reports to disk");
    QFile timeline(directory.filePath("detailed.events.jsonl"));check(timeline.open(QIODevice::ReadOnly),"open timeline JSONL");
    int rows=0,crcRows=0,resets=0;bool gap=false,bad=false,cycle=false,multiple=false,transport=false,clockJump=false,incrementAfterReset=false;
    while(!timeline.atEnd()) {
        const auto event=QJsonDocument::fromJson(timeline.readLine()).object();
        const auto detail=event.value("evidence").toObject();const auto kind=event.value("kind").toString();
        check(event.value("event_number").toInt()==++rows&&!event.value("host_utc_estimated").toString().isEmpty()&&
            !event.value("detected_host_utc_estimated").toString().isEmpty(),"all rows have stable indices and timestamps");
        if(kind=="crc_candidate_failed") {++crcRows;check(event.value("device_utc").isNull()&&detail.value("crc_received").toInt()==8,"CRC only has observed host time and raw reason");}
        if(kind=="video_sequence_gap")gap=detail.value("first_missing_sequence").toInt()==102&&detail.value("last_missing_sequence").toInt()==105&&
            event.value("device_utc").toString()==Protocol::utcText(f.asciiUnixUs)&&detail.value("previous_device_frame_seq").toInt()==101;
        if(kind=="video_invalid_sample")bad=detail.value("sample_validation_error")=="missing_terminal_eoi";
        if(kind=="video_device_clock_jump")clockJump=detail.value("clock_difference_us").toInteger()==1500000&&
            detail.value("previous_device_utc").toString()==Protocol::utcText(f.asciiUnixUs-1500000);
        if(kind=="no_video_frame")cycle=event.value("source")=="PA15"&&detail.value("rise_seq").toInt()==33&&detail.value("next_rise_seq").toInt()==35;
        if(kind=="multiple_video_frames")multiple=event.value("source")=="PB3"&&detail.value("video_evidence").toArray().size()==2;
        if(kind=="transport_counter_changed") {
            transport=transport||(event.value("device_utc").isNull()&&detail.value("segment_after").toInt()==320);
            incrementAfterReset=incrementAfterReset||(detail.value("previous").toInt()==5&&detail.value("current").toInt()==7);
        }
        if(kind=="transport_counter_reset")++resets;
    }
    check(rows==summary["timeline_event_count"].toInt()&&crcRows==320&&gap&&bad&&cycle&&multiple&&transport&&clockJump&&resets==2&&incrementAfterReset,
        "full timeline retains old anomalies with exact available video, edge, and counter evidence");
    QFile html(directory.filePath("detailed.html"));check(html.open(QIODevice::ReadOnly),"open detailed HTML");
    const auto page=html.readAll();
    check(page.contains("detailed.events.jsonl")&&page.contains("video_sequence_gap")&&page.contains("missing_terminal_eoi")&&
        page.contains("multiple_video_frames")&&page.count("<tr data-ns=")==rows,"HTML renders every structured event and links its JSONL");
}
}
int main(int argc,char **argv){QCoreApplication app(argc,argv);try{tests();detailedTimeline();std::cout<<"Video/exposure bidirectional verification and full report timeline PASS\n";return 0;}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
