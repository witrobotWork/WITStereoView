#include "previewdecoder.h"
#include "serialreceiver.h"
#include "telemetryplot.h"
#include "timestamptimeline.h"
#include <QApplication>
#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>
#include <atomic>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QHelpEvent>
#include <QToolTip>
#include <limits>

namespace {
void expect(bool ok,const char *why) {if(!ok) throw std::runtime_error(why);}
void put16(QByteArray &b,int at,quint16 n) {qToLittleEndian(n,b.data()+at);}
void put32(QByteArray &b,int at,quint32 n) {qToLittleEndian(n,b.data()+at);}
void put64(QByteArray &b,int at,quint64 n) {qToLittleEndian(n,b.data()+at);}
quint16 referenceCrc(QByteArrayView bytes) {
    quint16 crc=0xffff;
    for(char c:bytes) {crc^=quint16(quint8(c))<<8; for(int i=0;i<8;++i) crc=crc&0x8000?quint16((crc<<1)^0x1021):quint16(crc<<1);}
    return crc;
}
QByteArray stream(int count) {
    QByteArray data; int edgeSeq=0;
    for(int i=0;i<count;++i) {
        QByteArray b(36,0); b[0]=char(0xaa); b[1]=char(0x56); put16(b,2,quint16(i)); put32(b,4,quint32(100000+i*625/100));
        for(int axis=0;axis<6;++axis) put16(b,8+axis*2,quint16(qint16(std::sin(i*.03+axis)*6000)));
        put64(b,20,1796083210000000ULL+quint64(i)*625); put16(b,30,7); put16(b,32,1600);
        put16(b,34,referenceCrc(QByteArrayView(b).first(34))); data+=b;
        if(i==0||i*120/1600!=(i-1)*120/1600) {
            for(int channel=0;channel<2;++channel) {
                QByteArray e(36,0); e[0]=char(0xa5); e[1]=char(0x5b); e[2]=1; e[3]=36;
                put16(e,4,quint16(edgeSeq)); e[6]=char(channel); e[7]=char(6|(edgeSeq%2==0?1:0));
                put64(e,8,80000000ULL+quint64(i)*5000+channel*8); put64(e,16,1796083210000000ULL+quint64(i)*625+channel);
                put16(e,34,referenceCrc(QByteArrayView(e).first(34))); data+=e;
            }
            ++edgeSeq;
        }
    }
    return data;
}
template<class Predicate> bool until(Predicate predicate,int ms=2000) {
    QElapsedTimer clock; clock.start();
    while(clock.elapsed()<ms) {if(predicate()) return true; QThread::msleep(2);}
    return false;
}
QJsonObject timestampTimelineChecks(const QString &reportPath) {
    constexpr qint64 utc=1796083200000000LL;
    TimestampTimeline timeline; timeline.resize(1100,380); timeline.setWindow(.02);
    const auto edge=[&](int channel,int us,bool rising,int epoch=0) {
        return QJsonObject{{"channel",channel},{"seq",rising?0:1},{"utc_valid",true},{"utc_unix_us",utc+us},
            {"host_mono_ns",1000000000LL+qint64(us)*1000},{"rising",rising},{"epoch",epoch},{"receive_source","serial_live"}};
    };
    timeline.addEdge(edge(0,1000,true)); timeline.addEdge(edge(1,1001,true));
    timeline.addEdge(edge(0,7000,false)); timeline.addEdge(edge(1,7001,false));
    Protocol::FrameMetadata frame; frame.localIndex=1; frame.captureSession=1; frame.sequence=42; frame.sequenceValid=true;
    frame.frameTimeValid=true; frame.asciiUnixUs=utc+4000; frame.source="synthetic UTC"; frame.receivedNs=1050000000LL;
    timeline.addFrame(frame);
    expect(timeline.originUs()==utc&&timeline.markerCount()==1,"STROBE and frame use one integer UTC origin");
    timeline.addExposureMidpoint({{"midpoint_available",true},{"channel",0},{"frame_seq",42},{"capture_session",1},{"local_receive_index",1},
        {"exposure_midpoint_unix_ns",QString::number(utc*1000+4000000)},{"frame_host_ns",frame.receivedNs},{"raw_minus_midpoint_ns","0"},
        {"calibrated_frame_unix_ns",QString::number(utc*1000+3998000)}});
    expect(timeline.midpointCount()==1,"paired exposure midpoint kept separately from raw frame markers");
    timeline.addExposureMidpoint({{"midpoint_available",true},{"channel",1},{"frame_seq",42},{"capture_session",1},{"local_receive_index",1},
        {"exposure_midpoint_unix_ns",QString::number(utc*1000+3999500)},{"frame_host_ns",frame.receivedNs},{"raw_minus_midpoint_ns","500"}});
    timeline.addExposureMidpoint({{"midpoint_available",true},{"channel",0},{"frame_seq",42},{"capture_session",99},{"local_receive_index",1},
        {"exposure_midpoint_unix_ns",QString::number(utc*1000+3991000)},{"frame_host_ns",frame.receivedNs},{"raw_minus_midpoint_ns","9000"}});
    expect(std::abs(timeline.viewStart()+timeline.timeWindow()-.007001)<1e-12,"device axis uses frame UTC, not delayed host receipt");
    const auto picture=timeline.grab().toImage(); const double dpr=picture.devicePixelRatio();
    const int x=qRound(66+(.004-timeline.viewStart())*(1100-82)/timeline.timeWindow()); int green=0;
    for(int y=56;y<380-74;++y) for(int xx=x-2;xx<=x+2;++xx) {
        const auto color=picture.pixelColor(qRound(xx*dpr),qRound(y*dpr));
        // Detect a green marker on either a light or dark canvas, including
        // antialiasing, rather than requiring the former theme's brightness.
        if(color.green()>60&&color.green()>color.red()+18&&color.green()>color.blue()+9) ++green;
    }
    expect(green>10,"frame marker drawn at its device timestamp across the two strobe lanes");
    if(!reportPath.isEmpty()) expect(picture.save(reportPath+".timeline.png"),"shared timestamp axis preview saved");
    QString inspected; timeline.setInspectionHandler([&](const QString &text){inspected=text;});
    const QPointF inspectPos(x,56+(380-130)*(1-.35/3.75));
    QMouseEvent hover(QEvent::MouseMove,inspectPos,timeline.mapToGlobal(inspectPos.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(&timeline,&hover);
    expect(inspected.contains("42")&&inspected.contains(".004000Z"),"video lane selects original frame UTC and sends it to fixed inspector");
    expect(inspected.contains(".004000000Z")&&inspected.contains(".003999500Z")&&inspected.contains(".003998000Z"),
        "pointing at original frame also shows both channel midpoints and historical model-corrected UTC");
    expect(!inspected.contains(".003991000Z"),"same frame number from another capture session cannot replace this frame midpoint");
    timeline.setShowExposureMidpoints(false); QApplication::sendEvent(&timeline,&hover);
    expect(inspected.contains(".003999500Z"),"hiding drawn midpoints does not hide the selected frame calculation");
    timeline.setShowExposureMidpoints(true);
    QHelpEvent tooltip(QEvent::ToolTip,inspectPos.toPoint(),timeline.mapToGlobal(inspectPos.toPoint()));
    QApplication::sendEvent(&timeline,&tooltip);
    expect(tooltip.isAccepted()&&timeline.toolTip().isEmpty()&&!QToolTip::isVisible(),"curve tooltip events suppressed");
    QWheelEvent zoom(inspectPos,timeline.mapToGlobal(inspectPos.toPoint()),QPoint(),QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
    QApplication::sendEvent(&timeline,&zoom);
    expect(timeline.followsLatest()&&std::abs(timeline.viewStart()+timeline.timeWindow()-.007001)<1e-12,"live timeline zoom keeps tracking newest events");
    timeline.setWindow(.02);
    timeline.setPaused(true); const auto frozen=timeline.grab().toImage(); frame.sequence=43; frame.localIndex=2; frame.asciiUnixUs=utc+10000; timeline.addFrame(frame);
    timeline.addExposureMidpoint({{"midpoint_available",true},{"channel",1},{"frame_seq",43},{"capture_session",1},{"local_receive_index",2},
        {"exposure_midpoint_unix_ns",QString::number((utc+10000)*1000)},{"frame_host_ns",frame.receivedNs},{"raw_minus_midpoint_ns","0"}});
    expect(timeline.grab().toImage()==frozen,"paused frame markers remain frozen with strobe levels");
    const QPointF frozenPos(66+(.004-timeline.viewStart())*(1100-82)/timeline.timeWindow(),100);
    QMouseEvent frozenHover(QEvent::MouseMove,frozenPos,timeline.mapToGlobal(frozenPos.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(&timeline,&frozenHover);
    expect(inspected.contains("42")&&inspected.contains(".003999500Z")&&!inspected.contains("43"),
        "historical midpoint inspection freezes with the plotted original frame");
    const auto latest=timeline.latestTimestamps();
    expect(latest[0].toObject()["seq"].toInteger()==43&&latest[0].toObject()["utc_us"].toInteger()==utc+10000,
        "pinned latest-frame UTC remains live while graph is paused");
    expect(latest[1].toObject()["utc_us"].toInteger()==utc+1000&&latest[2].toObject()["utc_us"].toInteger()==utc+7000&&
        latest[3].toObject()["utc_us"].toInteger()==utc+1001&&latest[4].toObject()["utc_us"].toInteger()==utc+7001,
        "both latest rising and falling timestamps retained per channel");
    timeline.setHostArrival(true);
    expect(timeline.isPaused()&&timeline.markerCount()==2&&timeline.originUs()==1000000,"clock-domain switch rebuilds a paused view consistently");
    timeline.setPaused(false); timeline.setWindow(.06);
    expect(std::abs(timeline.viewStart()+timeline.timeWindow()-.05)<1e-12,"host axis uses actual callback receipt, not device UTC");
    timeline.clear(); frame.frameTimeValid=false; timeline.setHostArrival(false); timeline.addFrame(frame);
    expect(timeline.markerCount()==0&&!timeline.hasOrigin(),"invalid frame UTC is not invented");
    timeline.setHostArrival(true); expect(timeline.markerCount()==1,"frame lacking UTC is still visible only in host-arrival domain");
    timeline.addEdge(edge(0,1000,true,0)); timeline.addEdge(edge(0,2000,true,1));
    expect(timeline.markerCount()==0,"MCU epoch change removes stale frame markers");
    TimestampTimeline batches;batches.resize(800,320);
    for(int ch=0;ch<2;++ch)for(int cycle=0;cycle<2;++cycle)for(int level=0;level<2;++level) {
        auto r=edge(ch,utc+cycle*10000+(level?2000:1000),level==0);
        r["host_mono_ns"]=1000000000LL+cycle*10000000LL; // Rise/fall in one ReadFile batch.
        batches.addEdge(r);
    }
    batches.setWindow(.05);
    const auto bluePixels=[](const QImage &image) {
        int count=0;const auto dpr=image.devicePixelRatio();
        for(int x=68;x<782;++x)for(int y=56;y<220;++y) {
            const auto c=image.pixelColor(qRound(x*dpr),qRound(y*dpr));
            if(qAbs(c.red()-23)<5&&qAbs(c.green()-132)<5&&qAbs(c.blue()-167)<5)++count;
        }
        return count;
    };
    const auto pwmPixels=bluePixels(batches.grab().toImage());
    batches.setHostArrival(true);const auto arrivalImage=batches.grab().toImage();
    const auto arrivalPixels=bluePixels(arrivalImage);
    expect(arrivalPixels>5&&arrivalPixels*2<pwmPixels,"host batch arrivals are discrete markers, never connected into fake PWM levels");
    expect(batches.status().contains(QStringLiteral("不能用于测PWM")),"host mode explicitly describes its timing limitation");
    if(!reportPath.isEmpty())expect(arrivalImage.save(reportPath+".host-arrivals.png"),"host arrival event rendering saved");
    return {{"passed",true},{"integer_shared_utc_origin",true},{"markers_visible",true},{"separate_host_domain",true},{"pause_and_epoch_reset",true}};
}
QJsonObject fallingDeltaChecks() {
    constexpr qint64 utc=1796083200999999LL; // Cross an integer second boundary.
    TimestampTimeline timeline;
    Protocol::FrameMetadata frame; frame.sequence=73; frame.sequenceValid=true;
    frame.frameTimeValid=true; frame.asciiUnixUs=utc+1; frame.receivedNs=2000000000;
    frame.localIndex=1; frame.captureSession=1;
    const auto edge=[&](int channel,qint64 us) {
        return QJsonObject{{"channel",channel},{"seq",10},{"utc_valid",true},{"utc_unix_us",us},
            {"host_mono_ns",2010000000LL},{"rising",false},{"epoch",0},{"receive_source","serial_live"}};
    };
    const auto row=[&](int channel) {return timeline.comparison().value("channels").toArray()[channel].toObject();};
    timeline.addFrame(frame);
    expect(!row(0).contains("delta_us"),"no falling edge means unmatched, never invented zero");
    timeline.addEdge(edge(0,utc)); timeline.addEdge(edge(1,utc+2));
    expect(row(0)["delta_us"].toInteger()==1&&row(1)["delta_us"].toInteger()==-1,
        "integer UTC subtraction preserves signed one-microsecond differences across seconds");
    timeline.setPaused(true); frame.asciiUnixUs+=100; timeline.addFrame(frame);
    expect(row(0)["delta_us"].toInteger()==1,"pause freezes comparisons with the plotted frame");
    timeline.setPaused(false);
    expect(row(0)["delta_us"].toInteger()==101,"resume compares latest frame");
    auto invalid=edge(0,frame.asciiUnixUs); invalid["utc_valid"]=false; timeline.addEdge(invalid);
    auto replay=edge(0,frame.asciiUnixUs); replay["receive_source"]="file_replay"; timeline.addEdge(replay);
    auto gap=edge(0,frame.asciiUnixUs); gap["sequence_gap"]=1; timeline.addEdge(gap);
    auto rising=edge(0,frame.asciiUnixUs); rising["rising"]=true; timeline.addEdge(rising);
    expect(row(0)["delta_us"].toInteger()==101,"invalid, replay, missing sequence and rising edges excluded");
    timeline.setHostArrival(true);
    expect(row(0)["delta_us"].toInteger()==-10000,"host arrival comparison uses only host clock");
    timeline.setHostArrival(false); timeline.clear(); frame.asciiUnixUs=utc; timeline.addFrame(frame);
    timeline.addEdge(edge(0,utc-10)); timeline.addEdge(edge(0,utc+10));
    expect(row(0)["state"]=="ambiguous"&&!row(0).contains("delta_us"),"equidistant cycles rejected as ambiguous");
    timeline.clear(); timeline.addFrame(frame); timeline.addEdge(edge(0,utc-50001));
    expect(!row(0).contains("delta_us"),"outside matching window remains unmatched");
    timeline.clear(); frame.referenceOnly=true; timeline.addFrame(frame);
    expect(timeline.comparison().isEmpty(),"reference-only timestamp never treated as a frame event");
    return {{"passed",true},{"signed_integer_microseconds",true},{"late_edge_recomputed",true},
        {"pause_freezes_comparison",true},{"invalid_and_replay_excluded",true},{"ambiguous_cycles_rejected",true}};
}
QJsonObject previewStartupChecks() {
    QImage pixels(64,32,QImage::Format_RGB32); pixels.fill(Qt::green);
    QByteArray jpeg; QBuffer buffer(&jpeg); buffer.open(QIODevice::WriteOnly);
    expect(pixels.save(&buffer,"JPG"),"startup regression JPEG generated");
    for(int i=0;i<100;++i) {
        PreviewDecoder preview; Protocol::FrameMetadata frame; frame.localIndex=1;
        preview.submit(jpeg,frame);
        expect(until([&]{return preview.latest().isValid();},500),"fresh decoder always starts and publishes pixels");
    }
    PreviewDecoder preview; Protocol::FrameMetadata frame; frame.localIndex=1;
    preview.submit("not a jpeg",frame);
    expect(until([&]{return !preview.error().isEmpty();}),"decode failure is observable");
    frame.localIndex=2; preview.submit(jpeg,frame);
    expect(until([&]{quint64 id=0; preview.latest(&id); return id==2;}),"decoder recovers after malformed frame");
    expect(preview.error().isEmpty(),"successful decode clears diagnostic");
    return {{"passed",true},{"fresh_worker_starts",100},{"decode_error_recovery",true}};
}
QJsonObject plotInteractionChecks(const QString &reportPath) {
    TelemetryPlot flash("STROBE zoom check","0/1",{"PA15 / STROBE2","PB3 / STROBE1"},true); flash.resize(800,320);
    const double nan=std::numeric_limits<double>::quiet_NaN();
    for(int i=0;i<300;++i) {
        const double t=i/60.0;
        flash.append(t,{1,nan,nan}); flash.append(t+1e-6,{nan,1,nan});
        flash.append(t+.006,{0,nan,nan}); flash.append(t+.006001,{nan,0,nan});
    }
    flash.setWindow(.05); const auto count=flash.sampleCount();
    const QPointF pos(66+(800-82)*.6,110);
    const auto wheel=[&](QPointF at,int delta) {
        QWheelEvent event(at,flash.mapToGlobal(at.toPoint()),QPoint(),QPoint(0,delta),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(&flash,&event);
    };
    const double anchor=flash.viewStart()+.6*flash.timeWindow(); wheel(pos,120);
    expect(std::abs(flash.timeWindow()-.04)<1e-12,"wheel up zooms into waveform");
    expect(std::abs(flash.viewStart()+.6*flash.timeWindow()-anchor)<1e-10,"mouse time remains anchored during zoom");
    expect(!flash.followsLatest()&&flash.sampleCount()==count,"zoom browses history without changing acquired points");
    const double start=flash.viewStart(); wheel({10,10},120);
    expect(flash.viewStart()==start&&std::abs(flash.timeWindow()-.04)<1e-12,"wheel outside plot does not change scale");
    const auto mouse=[&](QEvent::Type type,QPointF point,Qt::MouseButton button,Qt::MouseButtons buttons) {
        QMouseEvent event(type,point,flash.mapToGlobal(point.toPoint()),button,buttons,Qt::NoModifier); QApplication::sendEvent(&flash,&event);
    };
    mouse(QEvent::MouseButtonPress,pos,Qt::LeftButton,Qt::LeftButton);
    mouse(QEvent::MouseMove,pos+QPointF(80,0),Qt::NoButton,Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease,pos+QPointF(80,0),Qt::LeftButton,Qt::NoButton);
    expect(flash.viewStart()<start,"drag right browses older pulses");
    const double held=flash.viewStart(); flash.append(5.1,{1,1,nan});
    expect(std::abs(flash.viewStart()-held)<1e-10,"incoming points do not move a manually zoomed viewport");
    mouse(QEvent::MouseButtonDblClick,pos,Qt::LeftButton,Qt::LeftButton);
    expect(flash.followsLatest()&&std::abs(flash.viewStart()+flash.timeWindow()-5.1)<1e-10,"double click resumes latest-time tracking");
    for(int i=0;i<80;++i) wheel(pos,120);
    expect(std::abs(flash.timeWindow()-20e-6)<1e-12,"zoom has finite microsecond-scale lower bound");
    for(int i=0;i<100;++i) wheel(pos,-120);
    expect(std::abs(flash.timeWindow()-30)<1e-10,"zoom-out respects available history range");
    // A tiny view ending at the falling edges must recover both preceding
    // high levels independently from the interleaved channel records.
    flash.append(5.100001,{nan,1,nan});
    flash.append(5.106,{0,nan,nan}); flash.append(5.106001,{nan,0,nan});
    flash.setWindow(.001); const auto plateau=flash.grab().toImage();
    const auto colors=[&](QColor target) {
        int pixels=0;
        for(int x=qRound(100*plateau.devicePixelRatio());x<qRound(700*plateau.devicePixelRatio());++x)
            for(int y=qRound(56*plateau.devicePixelRatio());y<qRound(210*plateau.devicePixelRatio());++y) {
            const auto color=plateau.pixelColor(x,y);
            if(qAbs(color.red()-target.red())<5&&qAbs(color.green()-target.green())<5&&qAbs(color.blue()-target.blue())<5) ++pixels;
        }
        return pixels;
    };
    expect(colors(QColor("#1784a7"))>300&&colors(QColor("#bb821b"))>300,"both preceding digital levels remain visible between edges");
    flash.clear();
    for(int i=0;i<30;++i) {const double t=i/60.0; flash.append(t,{1,1,nan}); flash.append(t+.006,{0,0,nan});}
    flash.setWindow(.05);
    const bool imageSaved=reportPath.isEmpty()||flash.grab().save(reportPath+".waveform.png");
    expect(imageSaved,"waveform interaction preview saved");
    return {{"passed",true},{"cursor_anchor",true},{"drag_pan",true},{"double_click_follow",true},{"both_plateau_levels",true},{"scale_limits",true},{"preview_saved",imageSaved}};
}
double decoderBench(const QByteArray &data,bool format,QJsonObject &stats) {
    Protocol::SerialDecoder decoder(format); qsizetype count=0; QElapsedTimer time; time.start();
    for(qsizetype at=0;at<data.size();at+=1024) count+=decoder.feed(QByteArrayView(data).sliced(at,qMin(qsizetype(1024),data.size()-at))).size();
    const double ms=time.nsecsElapsed()/1e6;
    stats={{"records",qint64(count)},{"elapsed_ms",ms},{"records_per_second",count*1000.0/ms},{"crc_errors",qint64(decoder.badCrc)},{"imu_gaps",qint64(decoder.imuMissing)},{"edge_gaps",qint64(decoder.edgeMissing)}};
    expect(decoder.badCrc==0&&decoder.imuMissing==0&&decoder.edgeMissing==0&&decoder.pendingBytes()==0,"benchmark continuity");
    return ms;
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv); QJsonObject report{{"synthetic_only",true},{"hardware_verified",false}};
    try {
        if(qEnvironmentVariableIntValue("WIT_SOAK_SECONDS")==0)
            report["preview_startup_regression"]=previewStartupChecks();
        report["frame_minus_falling_edge"]=fallingDeltaChecks();
        report["shared_timestamp_timeline"]=timestampTimelineChecks(argc>1?QString::fromLocal8Bit(argv[1]):QString());
        report["plot_interactions"]=plotInteractionChecks(argc>1?QString::fromLocal8Bit(argv[1]):QString());
        const auto data=stream(16000); // 10 seconds, 1600 Hz + 2 x 120 edges/s.
        for(int n=0;n<300;++n) {
            QByteArray bytes(n,0); for(int i=0;i<n;++i) bytes[i]=char(i*37+n);
            expect(Protocol::crc16(bytes)==referenceCrc(bytes),"table CRC matches bitwise reference");
        }
        Protocol::SerialDecoder full,fast(false);
        auto a=full.feed(data.first(36)),b=fast.feed(data.first(36));
        expect(a[0].contains("utc")&&!b[0].contains("utc"),"fast path defers UTC text");
        a[0].remove("utc"); expect(a==b,"fast path preserves every numeric/raw field");
        QJsonObject formatted,deferred; decoderBench(data,true,formatted); decoderBench(data,false,deferred);
        report["formatted_decoder"]=formatted; report["deferred_utc_decoder"]=deferred;
        QImage source(3840,1080,QImage::Format_RGB32);
        for(int y=0;y<source.height();++y) {auto *row=reinterpret_cast<QRgb*>(source.scanLine(y)); for(int x=0;x<source.width();++x) row[x]=qRgb((x*3+y)%256,(x/7+y*2)%256,(x+y/3)%256);}
        QByteArray jpeg; QBuffer output(&jpeg); output.open(QIODevice::WriteOnly); expect(source.save(&output,"JPG",85),"generate detailed 3840x1080 JPEG");
        PreviewDecoder preview; preview.setEnabled(false);
        for(int i=1;i<=50;++i) {Protocol::FrameMetadata meta; meta.localIndex=i; meta.sequence=i; preview.submit(jpeg,meta);}
        expect(!preview.latest().isValid(),"disabled preview does not decode"); preview.setEnabled(true);
        expect(until([&]{quint64 id=0; preview.latest(&id); return id==50;}),"resume decodes newest pending frame");
        Protocol::FrameMetadata meta; quint64 id=0; const auto image=preview.latest(&id,&meta);
        expect(image.size()==source.size()&&id==50&&meta.sequence==50,"decoded pixels and metadata correspond");
        meta.localIndex=51; preview.submit(jpeg,meta); QThread::msleep(2);
        preview.clear(); preview.setEnabled(false); QThread::msleep(100);
        expect(!preview.latest().isValid(),"clear prevents stale publication"); preview.setEnabled(true);
        QTemporaryDir directory; expect(directory.isValid(),"create temporary workload files");
        const QString input=directory.filePath("stream.bin"); QFile file(input); expect(file.open(QIODevice::WriteOnly),"write synthetic input"); file.write(data); file.close();
        SerialReceiver receiver; receiver.setRecordingPath(directory.path());
        TelemetryPlot acceleration("Acceleration","g",{"X","Y","Z"}); acceleration.resize(650,300);
        std::atomic<bool> stop{false}; std::atomic<int> submitted{0};
        std::thread producer([&]{int i=0; while(!stop) {Protocol::FrameMetadata m; m.localIndex=++i; m.sequence=quint32(i); preview.submit(jpeg,m); ++submitted; std::this_thread::sleep_for(std::chrono::milliseconds(16));}});
        QElapsedTimer elapsed; elapsed.start();
        const bool began=receiver.begin("FILE",0,input); qsizetype plotted=0,groupInput=0; int heartbeats=0; double maxGuiMs=0; quint64 decoded=0;
        while(receiver.isRunning()) {
            QElapsedTimer ui; ui.start();
            const auto batch=receiver.takeSyncBatch();
            for(const auto &r:batch.imus) {
                expect(r.value("kind")=="imu"&&!r.value("raw_hex").toString().isEmpty(),"group queue preserves full decoded IMU record");
                ++groupInput;
            }
            for(const auto &point:receiver.takePlotSamples()) if(point.channel<0) {acceleration.append(point.deviceUs/1e6,{point.values[0],point.values[1],point.values[2]},point.gap); ++plotted;}
            const auto frame=preview.latest(&decoded,&meta);
            app.processEvents(); const auto chart=acceleration.grab(); Q_UNUSED(chart);
            ++heartbeats; maxGuiMs=qMax(maxGuiMs,ui.nsecsElapsed()/1e6); QThread::msleep(10);
        }
        receiver.wait();
        groupInput+=receiver.takeSyncBatch().imus.size();
        for(const auto &point:receiver.takePlotSamples()) if(point.channel<0) {acceleration.append(point.deviceUs/1e6,{point.values[0],point.values[1],point.values[2]},point.gap); ++plotted;}
        const double workloadMs=elapsed.nsecsElapsed()/1e6;
        stop=true; producer.join();
        const auto state=receiver.snapshot();
        report["concurrent_decode_record_plot"] = QJsonObject{{"imu_records",qint64(state.imuCount)},{"edge_records",qint64(state.edgeCount)},
            {"plotted_imu",qint64(plotted)},{"elapsed_ms",workloadMs},{"imu_per_second",state.imuCount*1000.0/workloadMs},
            {"max_batch_parse_ms",state.maxParseMs},{"max_plot_and_ui_poll_ms",maxGuiMs},{"ui_polls",heartbeats},
            {"jpeg_submitted",submitted.load()},{"decoded_frame_id",qint64(decoded)},{"last_decode_ms",preview.decodeMs()},
            {"crc_errors",qint64(state.badCrc)},{"imu_gaps",qint64(state.imuGaps)},{"edge_gaps",qint64(state.edgeGaps)},{"plot_queue_dropped",qint64(state.plotDropped)}};
        expect(began&&state.imuCount==16000&&state.edgeCount==2400&&plotted==16000,"all samples parsed/recorded/plotted under concurrent JPEG workload");
        expect(groupInput==16000&&state.frameImuQueueDropped==0,"full-rate IMU group input survives concurrent workload");
        expect(state.badCrc==0&&state.imuGaps==0&&state.edgeGaps==0&&state.plotDropped==0&&state.recordError.isEmpty(),"concurrent workload continuity");
        QFile raw(directory.filePath("raw.bin")); expect(raw.open(QIODevice::ReadOnly)&&raw.readAll()==data,"concurrent raw recording byte-for-byte");
        QFile csv(directory.filePath("imu.csv")); expect(csv.open(QIODevice::ReadOnly)&&csv.readAll().count('\n')==16001,"every IMU exported during video decoding");
        expect(workloadMs<10000&&decoded>0,"processing exceeds 1600 Hz while video decoding is active");
        const auto before=acceleration.grab().toImage(); acceleration.setPaused(true);
        const auto frozen=acceleration.grab().toImage(); acceleration.append(30,{100,200,300});
        expect(acceleration.grab().toImage()==frozen,"pause freezes graph while ingest continues");
        acceleration.setPaused(false); expect(acceleration.grab().toImage()!=before,"resume follows newest data");
        for(int i=0;i<100000;++i) acceleration.append(i/1600.0,{0,0,0});
        expect(acceleration.sampleCount()<=64000,"plot history bounded during sustained acquisition");
        const int soakSeconds=qBound(0,qEnvironmentVariableIntValue("WIT_SOAK_SECONDS"),300);
        if(soakSeconds>0) {
            // This workload starts its clock at zero; do not insert a second
            // time origin into the preceding bounded-history regression data.
            acceleration.clear();
            std::cerr<<"Starting timed synthetic soak: "<<soakSeconds<<" seconds\n"<<std::flush;
            const auto soakData=stream(soakSeconds*1600);
            Protocol::SerialDecoder decoder(false); TimestampTimeline timeline;
            qsizetype at=0; quint64 imus=0,edges=0,frames=0; QElapsedTimer clock; clock.start(); qint64 nextFrame=0,nextProgress=10000;
            while(clock.elapsed()<soakSeconds*1000||at<soakData.size()) {
                const qint64 now=Protocol::monotonicNs();
                const qsizetype target=qMin(soakData.size(),qsizetype(soakData.size()*qMin(qint64(soakSeconds*1000),clock.elapsed())/(soakSeconds*1000)));
                if(target>at) {
                    for(auto record:decoder.feed(QByteArrayView(soakData).sliced(at,target-at),now)) {
                        if(record["kind"]=="edge") {record["receive_source"]="serial_live"; timeline.addEdge(record); ++edges;}
                        else if(record["kind"]=="imu") {
                            const auto a=record["accel_g"].toArray();
                            acceleration.append(imus/1600.0,{a[0].toDouble(),a[1].toDouble(),a[2].toDouble()}); ++imus;
                        }
                    }
                    at=target;
                }
                if(clock.elapsed()>=nextFrame) {
                    nextFrame=clock.elapsed()+16; Protocol::FrameMetadata f; f.localIndex=++frames;
                    f.sequence=quint32(frames); f.sequenceValid=true; f.frameTimeValid=true;
                    f.asciiUnixUs=1796083210000000LL+clock.elapsed()*1000; f.receivedNs=now;
                    preview.submit(jpeg,f); timeline.addFrame(f);
                    (void)timeline.comparison();
                    const auto chart=timeline.grab(); Q_UNUSED(chart);
                }
                app.processEvents(); QThread::msleep(2);
                if(clock.elapsed()>=nextProgress) {
                    std::cerr<<"Soak "<<clock.elapsed()<<" ms, IMU "<<imus<<", edges "<<edges<<"\n"<<std::flush;
                    nextProgress=clock.elapsed()+10000;
                }
            }
            expect(imus==quint64(soakSeconds*1600)&&edges==quint64(soakSeconds*240),"soak parses all timed IMU/edge records");
            expect(decoder.badCrc==0&&decoder.imuMissing==0&&decoder.edgeMissing==0&&decoder.pendingBytes()==0,"soak continuity");
            expect(acceleration.sampleCount()<=64000&&timeline.markerCount()<=4096,"soak histories remain bounded");
            report["synthetic_soak"]=QJsonObject{{"seconds",soakSeconds},{"elapsed_ms",clock.elapsed()},{"imus",qint64(imus)},{"edges",qint64(edges)},
                {"frames_submitted",qint64(frames)},{"plot_points",acceleration.sampleCount()},{"frame_markers",timeline.markerCount()},
                {"crc_errors",qint64(decoder.badCrc)},{"imu_gaps",qint64(decoder.imuMissing)},{"edge_gaps",qint64(decoder.edgeMissing)},
                {"hardware_driver_tested",false}};
        }
        report["passed"]=true;
    } catch(const std::exception &error) {report["passed"]=false; report["error"]=error.what();}
    if(argc>1) {QFile out(QString::fromLocal8Bit(argv[1])); if(!out.open(QIODevice::WriteOnly)) return 3; out.write(QJsonDocument(report).toJson());}
    std::cout<<QJsonDocument(report).toJson().constData(); return report["passed"].toBool()?0:1;
}
