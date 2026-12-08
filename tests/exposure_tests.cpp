#include "exposureanalysis.h"
#include "midpointcalibration.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <iostream>
#include <stdexcept>
namespace {
int checks=0;
void expect(bool condition,const char *why) {++checks; if(!condition) throw std::runtime_error(why);}
constexpr qint64 base=1796083200000000LL;
QJsonObject edge(int seq,int ch,qint64 us,bool rising,qint64 host=1000000000LL,int epoch=0) {
    return {{"seq",seq&0xffff},{"channel",ch},{"rising",rising},{"mcu_ticks",QString::number(quint64(us)*8)},
        {"utc_valid",true},{"utc_unix_us",base+us},{"host_mono_ns",host},{"simulated",true},{"epoch",epoch},
        {"uart_dropped",0},{"capture_overruns",0},{"receive_source","serial_live"}};
}
Protocol::FrameMetadata frame(qint64 us,qint64 host=1100000000LL) {
    Protocol::FrameMetadata f; f.localIndex=1; f.captureSession=1; f.sequence=10; f.sequenceValid=true;
    f.frameTimeValid=true; f.asciiUnixUs=base+us; f.source="synthetic test UTC"; f.receivedNs=host; return f;
}
void cycle(Exposure::Analyzer &a,int ch=0,int seq=0,qint64 start=10000) {
    a.edge(edge(seq,ch,start,true)); a.edge(edge(seq+1,ch,start+6000,false)); a.edge(edge(seq+2,ch,start+16667,true));
}
QJsonObject row(Exposure::Analyzer &a,const Protocol::FrameMetadata &f) {
    a.frame(f); a.advance(f.receivedNs,true); const auto rows=a.takeResults(); expect(rows.size()==2,"one comparison per channel"); return rows.first();
}
void tests() {
    Exposure::Analyzer a; cycle(a);
    auto inside=row(a,frame(14000)); expect(inside["relation"]=="inside_high","inside high classified");
    expect(inside["timestamp_minus_rise_us"].toInteger()==4000&&inside["timestamp_minus_fall_us"].toInteger()==-2000,"signed offsets");
    expect(inside["exposure_high_us"].toDouble()==6000&&inside["period_us"].toDouble()==16667,"width and period from exact tick differences");
    expect(inside["periodic_cycle_ambiguity"].toBool()&&!inside["frame_timestamp_event_confirmed"].toBool(),"periodic phase is never asserted as physical frame association");
    expect(row(a,frame(17000))["relation"]=="after_fall_before_next_rise","after fall classified within next rising boundary");
    expect(row(a,frame(10000))["relation"]=="at_rise"&&row(a,frame(16000))["relation"]=="at_fall","microsecond boundary equality preserved");
    expect(row(a,frame(9000))["relation"]=="no_complete_edge_coverage","before history is not assigned a fabricated pulse");
    expect(row(a,frame(9000000))["relation"]=="no_complete_edge_coverage","large clock offsets not paired with nearest unrelated pulse");
    expect(a.summary()["measured_sync_accuracy_us"].isNull(),"phase scatter not mislabeled as sync accuracy");
    Exposure::Analyzer late; auto f=frame(14000); late.frame(f); late.advance(f.receivedNs+10000000);
    expect(late.takeResults().isEmpty(),"wait for delayed serial edges");
    for(int ch=0;ch<2;++ch) cycle(late,ch);
    late.advance(f.receivedNs+50000000);
    expect(late.takeResults().size()==2,"late edges complete both channel comparisons");
    Exposure::Analyzer invalid; auto r=edge(0,0,10000,true),fall=edge(2,0,16000,false),n=edge(3,0,26667,true);
    invalid.edge(r); invalid.edge(fall); invalid.edge(n);
    expect(row(invalid,frame(14000))["relation"]=="edge_integrity_failure","sequence gap rejected");
    Exposure::Analyzer ticks; fall=edge(1,0,16000,false); fall["mcu_ticks"]="128200";
    ticks.edge(r); ticks.edge(fall); ticks.edge(edge(2,0,26667,true));
    expect(row(ticks,frame(14000))["relation"]=="utc_tick_inconsistent","UTC/ticks mismatch rejected");
    Exposure::Analyzer reset; reset.frame(frame(14000)); reset.edge(r); auto newEpoch=edge(0,0,1,true,1200000000,1); reset.edge(newEpoch);
    reset.advance(1500000000,true); expect(reset.takeResults().first()["relation"]=="serial_epoch_changed","MCU reset invalidates pending frames");
    Exposure::Analyzer wrap; cycle(wrap,0,65535); // Explicit wrapped sequence values.
    expect(row(wrap,frame(14000))["relation"]=="inside_high","16-bit edge sequence wrap");
    Exposure::Analyzer invalidUtc; auto bad=frame(14000); bad.frameTimeValid=false;
    expect(row(invalidUtc,bad)["relation"]=="invalid_frame_timestamp","missing frame UTC rejected");
    Exposure::Analyzer replay; // Offline replay read time must never be used as live timing.
    auto reference=frame(14000); reference.referenceOnly=true;
    expect(row(replay,reference)["relation"]=="invalid_frame_timestamp","RMC reference is not a frame timestamp");
    Exposure::Analyzer continuity; auto first=frame(14000); first.sequence=0xffffffffU; continuity.frame(first);
    first.sequence=0; continuity.frame(first); first.sequence=3; continuity.frame(first); continuity.frame(first);
    expect(continuity.summary()["frame_sequence_missing"].toInt()==2&&continuity.summary()["frame_sequence_duplicates"].toInt()==1,"frame wrap, missing and duplicates tracked separately");
}
void offline() {
    QTemporaryDir directory; expect(directory.isValid(),"temporary session directory");
    QFile session(directory.filePath("session.json")); expect(session.open(QIODevice::WriteOnly),"session write");
    session.write("{\"pps_epoch\":\"2000\",\"synthetic_only\":true}"); session.close();
    QFile csv(directory.filePath("pwm_edges.csv")); expect(csv.open(QIODevice::WriteOnly),"edge CSV write");
    csv.write(QByteArray::fromHex("efbbbf")); csv.write("host_mono_ns,receive_source,seq,epoch,channel,rising,mcu_ticks,utc_valid,utc_unix_us,simulated,uart_dropped,capture_overruns\n");
    for(int ch=0;ch<2;++ch) for(int i=0;i<3;++i) {
        const qint64 us=i==0?10000:i==1?16000:26667;
        const auto values=QStringLiteral("%1,\"serial_live\",%2,0,%3,%4,\"%5\",1,%6,1,0,0\n")
            .arg(1000000000LL+i*10000000).arg(i).arg(ch).arg(i==1?0:1).arg(us*8).arg(base+us).toUtf8(); csv.write(values);
    }
    csv.close(); QFile frames(directory.filePath("camera_headers.jsonl")); expect(frames.open(QIODevice::WriteOnly),"frame JSONL write");
    frames.write(QJsonDocument(frame(14000).json()).toJson(QJsonDocument::Compact)+'\n'); frames.close();
    const auto result=Exposure::analyzeSession(directory.path());
    expect(result["passed"].toBool()&&result["synthetic_only"].toBool(),"BOM/quoted CSV + recorded frame JSON imported");
    expect(result["relation_counts"].toObject()["inside_high"].toInteger()==2,"offline phase equals live analyzer");
    expect(result["measured_sync_accuracy_us"].isNull(),"offline import success is not accuracy proof");
    const QString nested=directory.filePath("StereoCam_Test_20261207_000000");
    expect(QDir().mkpath(nested),"device subfolder created");
    for(const auto &name:{"camera_headers.jsonl","pwm_edges.csv"})
        expect(QFile::rename(directory.filePath(name),QDir(nested).filePath(name)),"recorded file moved into device folder");
    const auto nestedResult=Exposure::analyzeSession(directory.path());
    expect(nestedResult["passed"].toBool()&&nestedResult["relation_counts"].toObject()["inside_high"].toInteger()==2,
        "session root resolves the device subfolder of a 0.8.2 recording");
    for(const auto &name:{"camera_headers.jsonl","pwm_edges.csv"})
        expect(QFile::rename(QDir(nested).filePath(name),directory.filePath(name)),"recorded file restored to session root");
    QFile missing(directory.filePath("pwm_edges.csv")); missing.remove();
    expect(!Exposure::analyzeSession(directory.path())["passed"].toBool(),"missing evidence rejected");
}
QJsonObject calibratedRow(int index,int channel=0,qint64 offsetNs=5000500) {
    const qint64 raw=base+index*16667+16000;
    return {{"relation",offsetNs<0?"inside_high":"after_fall_before_next_rise"},{"channel",channel},{"capture_session",1},{"serial_epoch",0},
        {"local_receive_index",index+1},{"frame_seq",index+10},{"frame_host_ns",1000000000LL+index*16667000LL},
        {"frame_unix_us",raw},{"exposure_midpoint_unix_ns",QString::number(raw*1000-offsetNs)},
        {"raw_minus_midpoint_ns",QString::number(offsetNs)},{"raw_minus_midpoint_us",offsetNs/1000.0}};
}
void midpointTests() {
    Exposure::Analyzer odd; odd.edge(edge(0,0,10000,true)); odd.edge(edge(1,0,16001,false)); odd.edge(edge(2,0,26667,true));
    const auto r=row(odd,frame(17000));
    expect(r["exposure_midpoint_unix_ns"].toString()==QString::number(base*1000+13000500),"odd-microsecond exposure preserves exact half-microsecond midpoint");
    expect(r["exposure_midpoint_utc"]=="2026-12-01 00:00:00.013000500Z","midpoint UTC retains computational fraction");
    expect(r["raw_minus_midpoint_us"].toDouble()==3999.5,"raw-minus-midpoint sign and half microsecond preserved");
    Exposure::Analyzer crossing; crossing.edge(edge(0,0,999999,true)); crossing.edge(edge(1,0,1000002,false)); crossing.edge(edge(2,0,1016666,true));
    expect(row(crossing,frame(1000003))["exposure_midpoint_utc"]=="2026-12-01 00:00:01.000000500Z","midpoint across second boundary");
    Exposure::MidpointCalibration model; model.start(8,1);
    for(int i=0;i<8;++i) model.consume(calibratedRow(i));
    expect(model.summary()["channels"].toArray()[0].toObject()["state"]=="conditions_unconfirmed","unconfirmed conditions cannot calibrate");
    model.setConditionsConfirmed(true); model.start(8,1,1000000000LL);
    for(int i=0;i<8;++i) {
        for(int ch=0;ch<2;++ch) {
            const auto accepted=model.consume(calibratedRow(i,ch,ch==0?5000500:5001500));
            if(i==7) expect(accepted["calibration_residual_us"].toDouble()==0&&accepted["calibration_state"]=="ready","each channel calibrated independently");
        }
    }
    const auto state=model.summary()["channels"].toArray();
    expect(state[0].toObject()["offset_ns"]=="5000500"&&state[1].toObject()["offset_ns"]=="5001500","no averaging between sensor channels");
    auto current=frame(10*16667+16000,2000000000); current.localIndex=11;
    const auto fixed=model.corrected(current);
    expect(fixed.size()==2&&fixed[0].toObject()["calibrated_frame_unix_ns"].toString()==QString::number(current.unixUs()*1000-5000500),"latest frame corrected with frozen median");
    expect(!fixed[0].toObject()["frame_pairing_verified"].toBool(),"stable phase cannot assert physical same-frame pairing");
    auto stale=calibratedRow(0); stale["frame_host_ns"]=999999999LL; stale["capture_session"]=999;
    expect(!model.consume(stale).contains("calibrated_frame_utc"),"queued data from before calibration cannot inherit a new model");
    model.consume(calibratedRow(7));
    expect(model.summary()["channels"].toArray()[0].toObject()["samples"].toInt()==8,"duplicate observation not counted twice");
    for(int i=8;i<11;++i) model.consume(calibratedRow(i,0,6000500));
    expect(model.summary()["channels"].toArray()[0].toObject()["state"]=="invalidated"&&model.corrected(current).size()==1,"exposure/offset change invalidates only affected model");
    auto reset=calibratedRow(11,1); reset["serial_epoch"]=1; model.consume(reset);
    expect(model.corrected(current).isEmpty(),"MCU epoch change retires old calibration");
    model.start(8,.5);
    for(int i=0;i<8;++i) model.consume(calibratedRow(i,0,i%2?5000000:5100000));
    expect(model.summary()["channels"].toArray()[0].toObject()["state"]=="unstable","unstable phase does not produce fixed timestamp");
    model.start(8,1);
    for(int i=0;i<8;++i) model.consume(calibratedRow(i,0,-500));
    expect(model.summary()["channels"].toArray()[0].toObject()["offset_ns"]=="-500","negative correction supported");
    auto another=calibratedRow(10); another["capture_session"]=2; model.consume(another);
    expect(model.corrected(current).isEmpty(),"camera restart retires calibration");
}
void conclusionTests() {
    const auto model=[](const char *state,double spread,double median){return QJsonObject{{"state",state},{"samples",120},{"target_samples",120},
        {"raw_minus_midpoint_us",median},{"p95_minus_p05_us",spread}};};
    const auto observation=[](double spread,double median){return QJsonObject{
        {"raw_minus_exposure_midpoint",QJsonObject{{"median_us",median},{"p95_minus_p05_us",spread},{"samples_in_statistics",6000}}},
        {"timestamp_minus_fall",QJsonObject{{"median_us",184.0},{"p95_minus_p05_us",spread}}}};};
    const QJsonObject calibration{{"max_p95_minus_p05_us",50.0},
        {"channels",QJsonArray{model("ready",20,5172),model("ready",20,5174)}}};
    const QJsonObject exposure{{"relation_counts",QJsonObject{{"inside_high",136},{"after_fall_before_next_rise",25370}}},
        {"channels",QJsonArray{observation(20,5172),observation(20,5174)}}};
    const auto passed=Exposure::calibrationConclusion(calibration,exposure);
    expect(passed["fixed_offset_ready"].toBool()&&passed["channels"].toArray()[0].toObject()["meets_threshold"].toBool(),
        "ready model within the gate reports a usable fixed offset");
    expect(passed["channels"].toArray()[0].toObject()["frame_minus_fall_median_us"].toDouble()==184.0,
        "conclusion carries where the frame timestamp lands relative to the fall edge");
    const QJsonObject wide{{"max_p95_minus_p05_us",50.0},
        {"channels",QJsonArray{model("unstable",84,5169),model("unstable",84,5171)}}};
    const QJsonObject wideExposure{{"relation_counts",QJsonObject{{"inside_high",136},{"after_fall_before_next_rise",25370}}},
        {"channels",QJsonArray{observation(84,5169),observation(84,5171)}}};
    const auto failed=Exposure::calibrationConclusion(wide,wideExposure);
    expect(!failed["fixed_offset_ready"].toBool()&&failed["unstable_channels"].toInt()==2,
        "spread above the gate never claims a fixed offset");
    expect(!failed["channels"].toArray()[0].toObject()["meets_threshold"].toBool(),"gate comparison exposed per channel");
    expect(failed["conclusion"].toString().contains("超过门限"),"operator-readable reason names the gate");
    const auto empty=Exposure::calibrationConclusion(wide,QJsonObject{});
    expect(empty["conclusion"].toString().contains("无法评估"),"missing observations are reported instead of assumed");
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {tests(); midpointTests(); conclusionTests(); offline(); std::cout<<"PASS "<<checks<<" exposure timing assertions\n"; return 0;}
    catch(const std::exception &error) {std::cerr<<"FAIL "<<error.what()<<'\n'; return 1;}
}
