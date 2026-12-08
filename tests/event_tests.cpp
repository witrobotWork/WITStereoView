#include "timelineevents.h"
#include <QApplication>
#include <QTableView>
#include <QHeaderView>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QFile>
#include <QJsonArray>
#include <iostream>
#include <stdexcept>

namespace {
void expect(bool value,const char *message) {if(!value) throw std::runtime_error(message);}
constexpr qint64 utc=1796083200000000LL;
QJsonObject edge(int channel,bool rising,qint64 time,int sequence,int epoch=0) {
    return {{"channel",channel},{"rising",rising},{"seq",sequence},{"epoch",epoch},{"utc_valid",true},
        {"utc_unix_us",utc+time},{"host_mono_ns",1000000000LL+time*1000},{"mcu_ticks",QString::number(time*8+1)},
        {"receive_source","serial_live"},{"simulated",true}};
}
Protocol::FrameMetadata frame(qint64 time,int sequence) {
    Protocol::FrameMetadata result; result.localIndex=sequence; result.sequence=sequence; result.sequenceValid=true;
    result.frameTimeValid=true; result.asciiUnixUs=utc+time; result.receivedNs=1000000000LL+time*1000;
    result.source="synthetic frame"; return result;
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv); QJsonObject report{{"synthetic_only",true}};
    try {
        TimelineEvents model;
        model.append({edge(0,true,1,1),edge(0,false,1001,2),edge(1,true,2,3),edge(1,false,1002,4)}, {frame(1000,73)});
        expect(model.rowCount()==5,"every rising/falling edge and frame gets its own row");
        expect(model.data(model.index(0,2)).toString()=="2026-12-01 00:00:00.000001Z","full six-digit UTC displayed");
        expect(model.data(model.index(0,4)).toString()=="1.125","MCU submicrosecond ticks preserved");
        expect(model.data(model.index(2,0)).toString()==QStringLiteral("视频帧")&&model.data(model.index(2,1)).toString()=="73","frame row ordered among both edge channels");
        expect(model.data(model.index(3,0)).toString().contains(QStringLiteral("下降沿")),"falling edge explicitly named");
        model.append({edge(0,true,500,5)},{});
        expect(model.data(model.index(2,2)).toString().endsWith(".000500Z"),"late-published batch inserted in receive order");
        auto bad=edge(1,false,1100,6); bad["utc_valid"]=false; model.append({bad},{});
        expect(model.data(model.index(6,3)).toString()==QStringLiteral("—"),"invalid UTC never replaced by zero or host time");
        model.setPaused(true); const int frozen=model.rowCount(); const auto revision=model.revision();
        model.append({edge(0,true,2000,7)},{});
        expect(model.rowCount()==frozen&&model.revision()==revision,"pause freezes visible rows while retaining incoming events");
        model.setPaused(false); expect(model.rowCount()==frozen+1,"resume exposes every retained event");
        model.clear();
        auto pps=frame(0,42); pps.source="JPEG APP0 / AVI1 / PPS1"; pps.ppsSeconds=850000000; pps.subUs=123456;
        model.append({}, {pps}); const auto era=model.data(model.index(0,3)).toString().toLongLong(); model.setEpoch2000(false);
        expect(era-model.data(model.index(0,3)).toString().toLongLong()==946684800000000LL,"epoch switch recomputes frame UTC without altering edges");
        model.clear(); model.setEpoch2000(true);
        QTableView view; view.setModel(&model); view.resize(1200,260); view.show();
        QElapsedTimer workload; workload.start(); double maxMs=0;
        for(int i=0;i<2400;++i) {
            const qint64 t=qint64(i)*16667;
            QElapsedTimer batch; batch.start();
            model.append({edge(0,true,t,i*2),edge(1,true,t+1,i*2),edge(0,false,t+10000,i*2+1),edge(1,false,t+10001,i*2+1)}, {frame(t+10002,i)});
            if(i%6==0) {view.scrollToBottom(); app.processEvents(); const auto image=view.grab(); Q_UNUSED(image);}
            maxMs=qMax(maxMs,batch.nsecsElapsed()/1e6);
        }
        expect(model.rowCount()==TimelineEvents::Capacity,"history capped at 10000 after 12000 complete events");
        expect(model.data(model.index(model.rowCount()-1,1)).toString()=="2399","newest frame remains visible after trimming");
        report["event_history_workload"]=QJsonObject{{"input_events",12000},{"retained",model.rowCount()},
            {"elapsed_ms",workload.elapsed()},{"max_ingest_and_paint_ms",maxMs}};
        model.append({edge(0,true,50000000,0,1)},{});
        expect(model.rowCount()==1,"MCU epoch restart clears prior events");
        model.clear(); expect(model.rowCount()==0,"clear removes both retained and frozen events");
        report["passed"]=true;
    } catch(const std::exception &error) {report["passed"]=false; report["error"]=error.what();}
    const auto json=QJsonDocument(report).toJson(); std::cout<<json.constData();
    if(argc>1) {QFile out(QString::fromLocal8Bit(argv[1])); if(!out.open(QIODevice::WriteOnly)||out.write(json)!=json.size()) return 3;}
    return report["passed"].toBool()?0:1;
}
