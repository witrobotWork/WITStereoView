#include "syncverification.h"
#include <QCoreApplication>
#include <algorithm>
#include <iostream>
#include <stdexcept>
namespace {
constexpr qint64 utcBase=1796083201000000LL,hostBase=1000000000LL;
struct Event {qint64 host=0;bool isVideo=false;Protocol::FrameMetadata video;QJsonObject edge;};
void check(bool value,const char *reason){if(!value)throw std::runtime_error(reason);}
QJsonObject simulate(int seed,bool loseRising) {
    QVector<Event> events;
    for(int i=0;i<650;++i) {
        const qint64 tick=qint64(i)*16660;
        if(i<649) {
            Event e;e.isVideo=true;e.video.sequenceValid=e.video.frameTimeValid=e.video.sampleValid=true;
            e.video.captureSession=1;e.video.localIndex=quint64(i+1);e.video.sequence=quint32(i+1);
            e.video.asciiUnixUs=utcBase+tick+10170;
            e.host=hostBase+(tick+10170+8000+(i*17+seed)%10000)*1000;e.video.receivedNs=e.host;events.append(e);
        }
        for(int ch=0;ch<2;++ch)for(int direction=0;direction<2;++direction) {
            if(loseRising&&i==100&&direction==0)continue;
            const qint64 us=tick+(direction?9971:0)+ch*2;
            Event e;e.host=hostBase+((us+49999)/50000*50000+7000+seed%4000)*1000;
            e.edge={{"channel",ch},{"rising",direction==0},{"seq",int(quint16(i*2+direction))},{"epoch",0},
                {"utc_valid",true},{"utc_unix_us",utcBase+us},{"mcu_ticks",QString::number(us*8)},
                {"host_mono_ns",e.host},{"receive_source","serial_live"},{"serial_connection_id",1},
                {"uart_dropped",0},{"capture_overruns",0},{"simulated",true}};events.append(e);
        }
    }
    std::stable_sort(events.begin(),events.end(),[](const Event &a,const Event &b){return a.host<b.host;});
    CycleAudit audit;SyncVerification verify;bool started=false,ended=false;int at=0;
    const qint64 begin=hostBase+(300000+(seed*719)%200000)*1000,end=begin+4000000000LL+(seed%17)*1000000;
    for(qint64 now=hostBase;now<end+2600000000LL;now+=16000000) {
        if(started&&!ended&&now>=end){verify.end(end);ended=true;}
        while(at<events.size()&&events[at].host<=now) {
            const auto &e=events[at++];
            if(e.isVideo){audit.frame(e.video,true);verify.frame(e.video,true);}
            else {audit.edge(e.edge);verify.edge(e.edge);}
        }
        audit.advance(now);
        for(const auto &r:audit.takeRows())verify.cycle(r);
        const auto channels=audit.summary()["channels"].toArray();
        QJsonObject counters{{"invalid_edges_0",channels[0].toObject()["invalid_edge_transitions"]},
            {"invalid_edges_1",channels[1].toObject()["invalid_edge_transitions"]}};
        if(!started&&now>=begin){verify.begin(now,1,1,0,counters);started=true;}
        verify.transport(counters);verify.advance(now);
    }
    return verify.summary(end+2600000000LL);
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {
        for(int seed=0;seed<80;++seed) {
            const auto r=simulate(seed,false);
            if(r["state"]!="pass")std::cerr<<"seed="<<seed<<" state="<<r["state"].toString().toStdString()<<" orphan="<<r["video_without_exposure"].toInt()<<'\n';
            check(r["state"]=="pass"&&r["video_without_exposure"].toInt()==0,"clean 50ms serial batches and independent video arrival must not create false missing exposures");
        }
        const auto bad=simulate(1,true);
        check(bad["video"].toObject()["sequence_missing"].toInt()==0,"video remains intact when exposure record is dropped");
        check(bad["state"]=="exposure_error"&&bad["video_without_exposure"].toInt()==2,
            "one rising record missing on each channel makes two adjacent periods unverifiable, not two missing video frames");
        std::cout<<"80 clean batched-start/stop cases PASS; lost one rising/channel -> video missing 0, unverifiable video 2 PASS\n";return 0;
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
