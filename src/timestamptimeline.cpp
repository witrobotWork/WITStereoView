#include "timestamptimeline.h"
#include <cmath>
#include <limits>
#include <QJsonArray>
#include <QPainter>
#include <QPolygonF>
#include <QMouseEvent>
#include <algorithm>

TimestampTimeline::TimestampTimeline(QWidget *parent)
    :TelemetryPlot(QStringLiteral("闪光灯边沿 ＋ 视频帧事件"),QStringLiteral("共同时间戳轴"),{"PA15 / STROBE2","PB3 / STROBE1"},true,parent) {
    setMinimumHeight(220); setFrameLegend(QStringLiteral("绿=原始帧戳 · 紫/粉 M=曝光中点"));
    setTimestampAxis(0,true); setWindow(.2); setKeepFollowingOnZoom(true);
}
void TimestampTimeline::clear() {
    TelemetryPlot::clear(); m_events.clear(); m_frozenEvents.clear(); m_haveOrigin=false; m_haveEpoch=false;
    m_midpoints.clear(); m_frozenMidpoints.clear();
    m_selectedPair={};m_frozenSelectedPair={};
    m_latestReceiveNs=0; m_lastEdgeUs=m_lastFrameUs=0; m_invalidEdges=m_invalidFrames=0;
    m_unknownUtcLevel.fill(false);
}
void TimestampTimeline::addEdge(const QJsonObject &record) {
    const int channel=record.value("channel").toInt(-1); if(channel<0||channel>1) return;
    const quint32 epoch=quint32(record.value("epoch").toInteger());
    if(m_haveEpoch&&epoch!=m_epoch) clear();
    m_haveEpoch=true; m_epoch=epoch;
    Event event; event.channel=channel; event.sequence=quint64(record.value("seq").toInteger()); event.validSequence=true;
    event.validUtc=record.value("utc_valid").toBool(); event.deviceUs=record.value("utc_unix_us").toInteger();
    event.receivedNs=record.value("host_mono_ns").toInteger(); event.hostUs=event.receivedNs/1000;
    event.replay=record.value("receive_source")=="file_replay";
    event.rising=record.value("rising").toBool(); event.gap=record.value("sequence_gap").toInt()>0;
    if(!event.validUtc) ++m_invalidEdges; else m_lastEdgeUs=event.deviceUs;
    add(std::move(event));
}
void TimestampTimeline::addFrame(const Protocol::FrameMetadata &frame) {
    Event event; event.frame=frame; event.validUtc=frame.frameTimeValid&&!frame.referenceOnly;
    event.deviceUs=frame.unixUs(m_epoch2000); event.hostUs=frame.receivedNs/1000; event.receivedNs=frame.receivedNs;
    event.sequence=frame.sequence; event.validSequence=frame.sequenceValid;
    if(!event.validUtc) ++m_invalidFrames; else m_lastFrameUs=event.deviceUs;
    add(std::move(event));
}
void TimestampTimeline::add(Event event) {
    m_latestReceiveNs=qMax(m_latestReceiveNs,event.receivedNs); m_events.push_back(event);
    while(m_events.size()>16000||(!m_events.empty()&&m_latestReceiveNs-m_events.front().receivedNs>31000000000LL)) m_events.pop_front();
    draw(event);
}
void TimestampTimeline::draw(const Event &event) {
    if(m_host?(event.hostUs<=0||event.replay):!event.validUtc) {
        if(!m_host&&event.channel>=0) m_unknownUtcLevel[event.channel]=true;
        return;
    }
    const qint64 stamp=m_host?event.hostUs:event.deviceUs;
    if(!m_haveOrigin) {m_originUs=(stamp/1000000)*1000000; m_haveOrigin=true; setTimestampAxis(m_originUs,!m_host);}
    const double seconds=(stamp-m_originUs)/1e6;
    if(event.channel>=0) {
        const double nan=std::numeric_limits<double>::quiet_NaN(); std::array<double,3> values{nan,nan,nan};
        // Host timestamps belong to a received batch, not to the electrical
        // edge. Keep only an axis point here; draw discrete arrivals below.
        if(!m_host)values[event.channel]=event.rising?1:0;
        append(seconds,values,event.gap||(!m_host&&m_unknownUtcLevel[event.channel])); m_unknownUtcLevel[event.channel]=false;
    } else {
        const QString details=QStringLiteral("帧号：%1\n设备 UTC：%2\n主机接收单调时刻：%3 ns\n相机会话：%4\n当前轴：%5\nPPS1 取时事件尚未确认为曝光事件")
            .arg(event.validSequence?QString::number(event.sequence):QStringLiteral("未提供"),event.validUtc?Protocol::utcText(event.deviceUs):QStringLiteral("无效/未提供"))
            .arg(event.receivedNs).arg(event.frame.captureSession).arg(m_host?QStringLiteral("主机接收，仅比较到达先后"):QStringLiteral("设备UTC，须同源"));
        appendFrameMarker(seconds,event.sequence,event.validSequence,details);
    }
}
void TimestampTimeline::rebuild() {
    const bool paused=isPaused(); setPaused(false);
    TelemetryPlot::clear(); m_haveOrigin=false; m_lastFrameUs=0; m_unknownUtcLevel.fill(false);
    for(auto &event:m_events) {
        if(event.channel<0) {event.deviceUs=event.frame.unixUs(m_epoch2000); if(event.validUtc) m_lastFrameUs=event.deviceUs;}
        draw(event);
    }
    if(paused) setPaused(true);
    update();
}
void TimestampTimeline::setHostArrival(bool host) {
    if(host==m_host) return;
    m_host=host;setArrivalEvents(host);
    setPlotTitle(host?QStringLiteral("主机到达事件 · 批量收包，非PWM波形"):QStringLiteral("闪光灯边沿 ＋ 视频帧事件"));
    setFrameLegend(host?QStringLiteral("↑↓=串口消息到达 · 绿=视频到达"):QStringLiteral("绿=原始帧戳 · 紫/粉 M=曝光中点"));
    setTimestampAxis(m_originUs,!m_host); rebuild();
}
void TimestampTimeline::setEpoch2000(bool enabled) {if(enabled!=m_epoch2000) {m_epoch2000=enabled; m_midpoints.clear(); m_frozenMidpoints.clear(); rebuild();}}
QString TimestampTimeline::status() const {
    if(m_host)return QStringLiteral("主机到达事件：同批串口报文共用读取时刻，不能用于测PWM脉宽或曝光对齐；验证波形请选择设备UTC。");
    QString text=m_host?QStringLiteral("主机接收轴：比较串口消息与完整帧的到达先后，不是曝光误差。"):
        QStringLiteral("设备UTC轴：两路边沿与PPS1帧标记共用时间轴，须先确认同源。无效UTC不绘制。");
    if(!m_host&&m_lastEdgeUs&&m_lastFrameUs&&std::abs(double(m_lastEdgeUs-m_lastFrameUs))>2000000)
        text+=QStringLiteral(" 两类设备时间相差超过2秒，请检查授时、PPS1起点或是否已停流。");
    return text+QStringLiteral(" 排除无效UTC：边沿 %1 / 帧 %2。缩放/平移不影响采集。").arg(m_invalidEdges).arg(m_invalidFrames);
}

void TimestampTimeline::setPaused(bool paused) {
    if(paused&&!isPaused())m_frozenSelectedPair=m_selectedPair;
    if(paused&&!isPaused()) m_frozenEvents=m_events;
    if(paused&&!isPaused()) m_frozenMidpoints=m_midpoints;
    if(!paused) m_frozenEvents.clear();
    if(!paused) m_frozenMidpoints.clear();
    TelemetryPlot::setPaused(paused);
}
void TimestampTimeline::setSelectedPair(const QJsonObject &pair) {
    m_selectedPair=pair;
    if(!m_host&&m_focusSelection&&!isPaused()&&!pair.isEmpty()&&m_haveOrigin)
        showTime((pair.value("pa15").toObject().value("raw_frame_unix_us").toInteger()-m_originUs)/1e6);
    update();
}
void TimestampTimeline::wheelEvent(QWheelEvent *event) {m_focusSelection=false;TelemetryPlot::wheelEvent(event);}
void TimestampTimeline::mousePressEvent(QMouseEvent *event) {
    m_focusSelection=false;
    const auto area=plotArea();
    if(event->button()==Qt::LeftButton&&!m_host&&area.contains(event->position())&&
       event->position().y()>area.bottom()-area.height()*.2&&m_pairSelectionHandler) {
        const auto target=m_originUs+qRound64((viewStart()+(event->position().x()-area.left())/area.width()*timeWindow())*1e6);
        const Event *best=nullptr;qint64 distance=qRound64(timeWindow()*1e6*10/area.width());
        for(const auto &frame:isPaused()?m_frozenEvents:m_events)if(frame.channel<0&&frame.validUtc&&qAbs(frame.deviceUs-target)<distance) {
            best=&frame;distance=qAbs(frame.deviceUs-target);
        }
        if(best)m_pairSelectionHandler(best->frame.captureSession,best->frame.localIndex);
    }
    TelemetryPlot::mousePressEvent(event);
}
QJsonObject TimestampTimeline::compare(const Event &frame) const {
    const auto &events=isPaused()?m_frozenEvents:m_events;
    const qint64 stamp=m_host?frame.hostUs:frame.deviceUs;
    QJsonObject result{{"frame_seq",qint64(frame.sequence)},{"sequence_valid",frame.validSequence},
        {"frame_local_index",qint64(frame.frame.localIndex)},{"capture_session",qint64(frame.frame.captureSession)},
        {"frame_us",stamp},{"clock",m_host?"host_arrival":"device_utc"},{"match_limit_us",50000},
        {"method","nearest falling edge within 50 ms; timestamp difference, not verified exposure synchronization"}};
    QJsonArray channels;
    for(int ch=0;ch<2;++ch) {
        const Event *best=nullptr; qint64 distance=50001; bool ambiguous=false;
        for(const auto &edge:events) {
            // Replayed serial timestamps must never be paired with live video.
            if(edge.channel!=ch||edge.rising||edge.gap||edge.replay||
                (m_host?edge.hostUs<=0:!edge.validUtc)) continue;
            const qint64 edgeUs=m_host?edge.hostUs:edge.deviceUs;
            const qint64 absolute=qAbs(stamp-edgeUs);
            if(absolute<distance) {best=&edge; distance=absolute; ambiguous=false;}
            else if(best&&absolute==distance&&edgeUs!=(m_host?best->hostUs:best->deviceUs)) ambiguous=true;
        }
        QJsonObject item{{"channel",ch},{"pin",ch==0?"PA15 / STROBE2":"PB3 / STROBE1"},
            {"state",ambiguous?"ambiguous":best?"nearest":"unmatched"}};
        if(best&&!ambiguous) {
            const qint64 edgeUs=m_host?best->hostUs:best->deviceUs;
            item["fall_us"]=edgeUs; item["delta_us"]=stamp-edgeUs; item["edge_seq"]=qint64(best->sequence);
        }
        channels.append(item);
    }
    result["channels"]=channels; return result;
}
QJsonObject TimestampTimeline::comparison() const {
    const auto &events=isPaused()?m_frozenEvents:m_events;
    for(auto at=events.rbegin();at!=events.rend();++at)
        if(at->channel<0&&(m_host?at->hostUs>0:at->validUtc)) return compare(*at);
    return {};
}
QString TimestampTimeline::comparisonText(const QJsonObject &result) const {
    if(result.isEmpty()) return QStringLiteral("帧 − 下降沿：等待有效视频帧时间戳和闪光灯数据");
    QStringList values;
    for(const auto &value:result.value("channels").toArray()) {
        const auto row=value.toObject(); QString delta=QStringLiteral("未匹配（±50 ms）");
        if(row.contains("delta_us")) {
            const qint64 us=row.value("delta_us").toInteger();
            delta=(us>0?"+":"")+QString::number(us)+QStringLiteral(" μs");
        } else if(row.value("state")=="ambiguous") delta=QStringLiteral("两侧等距，配对不唯一");
        values.append(row.value("pin").toString()+QStringLiteral("：")+delta);
    }
    const QString id=result.value("sequence_valid").toBool()?QString::number(result.value("frame_seq").toInteger()):
        QStringLiteral("本地%1").arg(result.value("frame_local_index").toInteger());
    return QStringLiteral("帧 #%1 − 最近下降沿    %2\n%3；正值=帧时间戳晚于下降沿，负值=早于。%4")
        .arg(id,values.join(QStringLiteral("    ")),m_host?QStringLiteral("主机到达差"):QStringLiteral("设备时间戳差（须同源授时）"),
            m_host?QStringLiteral("包含USB/串口传输延迟。"):
                QStringLiteral("最近邻候选，非已确认的同帧配对/曝光精度；指向事件可在固定栏查看历史详情。"));
}
QString TimestampTimeline::comparisonText() const {return comparisonText(comparison());}
QString TimestampTimeline::markerDetails(double seconds,const QString &details) const {
    const auto &events=isPaused()?m_frozenEvents:m_events;
    const qint64 stamp=m_originUs+qRound64(seconds*1e6);
    for(auto at=events.rbegin();at!=events.rend();++at) {
        if(at->channel>=0||(m_host?at->hostUs<=0:!at->validUtc)) continue;
        if((m_host?at->hostUs:at->deviceUs)==stamp) return details+frameTimingDetails(*at)+"\n\n"+comparisonText(compare(*at));
    }
    return details;
}

QJsonArray TimestampTimeline::latestTimestamps() const {
    std::array<QJsonObject,5> rows;
    std::array<bool,5> found{}; int remaining=5;
    // Always inspect the live history, even when the plot is browsing/frozen.
    for(auto it=m_events.rbegin();it!=m_events.rend()&&remaining;++it) {
        const int slot=it->channel<0?0:1+it->channel*2+(it->rising?0:1);
        if(found[slot]) continue;
        found[slot]=true; --remaining;
        rows[slot]={{"seen",true},{"valid_utc",it->validUtc},{"seq",qint64(it->sequence)},
            {"sequence_valid",it->validSequence},{"replay",it->replay},{"host_ns",it->receivedNs}};
        if(it->validUtc) rows[slot]["utc_us"]=it->channel<0?it->frame.unixUs(m_epoch2000):it->deviceUs;
    }
    QJsonArray result; for(auto &row:rows) result.append(row); return result;
}
QStringList TimestampTimeline::latestTimestampTexts() const {
    const auto rows=latestTimestamps();
    const auto stamp=[&](int slot) {
        const auto row=rows[slot].toObject();
        if(!row.value("seen").toBool()) return QStringLiteral("等待数据");
        const auto text=row.value("valid_utc").toBool()?Protocol::utcText(row.value("utc_us").toInteger()):QStringLiteral("无有效逐事件 UTC");
        return text+(row.value("replay").toBool()?QStringLiteral("（回放）"):QString());
    };
    const auto frame=rows[0].toObject();
    return {QStringLiteral("原始帧戳 #%1\n%2").arg(frame.value("sequence_valid").toBool()?QString::number(frame.value("seq").toInteger()):QStringLiteral("—"),stamp(0)),
        QStringLiteral("PA15 ↑ %1\nPA15 ↓ %2").arg(stamp(1),stamp(2)),
        QStringLiteral("PB3 ↑ %1\nPB3 ↓ %2").arg(stamp(3),stamp(4))};
}
QString TimestampTimeline::frameTimingDetails(const Event &frame) const {
    const auto &points=isPaused()?m_frozenMidpoints:m_midpoints;
    QString text;
    for(int channel=0;channel<2;++channel) {
        const Midpoint *paired=nullptr;
        for(auto at=points.rbegin();at!=points.rend();++at)
            if(at->channel==channel&&at->session==frame.frame.captureSession&&at->index==frame.frame.localIndex) {paired=&*at; break;}
        const QString pin=channel==0?"PA15 / STROBE2":"PB3 / STROBE1";
        if(!paired) {text+=QStringLiteral("\n%1 · 计算时间戳：未配对 / 尚无完整曝光区间").arg(pin); continue;}
        text+=QStringLiteral("\n%1 · 曝光中点（计算）：%2 · 原始−中点 %3 μs")
            .arg(pin,Protocol::utcNanosecondsText(paired->ns)).arg(paired->offsetNs/1000.0,0,'f',3);
        if(paired->corrected) text+=QStringLiteral("\n  固定偏移校正（该帧当时的模型估计）：%1").arg(Protocol::utcNanosecondsText(paired->correctedNs));
    }
    return text;
}
QString TimestampTimeline::inspectionText(double seconds,double tolerance) const {
    const auto &events=isPaused()?m_frozenEvents:m_events;
    const qint64 stamp=m_originUs+qRound64(seconds*1e6);
    const Event *best=nullptr; qint64 distance=qRound64(tolerance*1e6)+1;
    for(auto at=events.rbegin();at!=events.rend();++at) {
        if(m_inspectVideoLane&&at->channel>=0) continue;
        if(m_host?(at->hostUs<=0||at->replay):!at->validUtc) continue;
        const qint64 delta=qAbs((m_host?at->hostUs:at->deviceUs)-stamp);
        if(delta<distance) {distance=delta; best=&*at;}
    }
    if(!m_host&&m_showMidpoints&&!m_inspectVideoLane) {
        const auto &points=isPaused()?m_frozenMidpoints:m_midpoints;
        const qint64 cursorNs=m_originUs*1000+qRound64(seconds*1e9);
        const Midpoint *middle=nullptr; qint64 distanceNs=best?qAbs(best->deviceUs*1000-cursorNs):qRound64(tolerance*1e9)+1;
        for(const auto &point:points) {
            const qint64 delta=qAbs(point.ns-cursorNs);
            if(delta<distanceNs) {distanceNs=delta; middle=&point;}
        }
        if(middle) {
            for(auto at=events.rbegin();at!=events.rend();++at) if(at->channel<0&&
                at->frame.captureSession==middle->session&&at->frame.localIndex==middle->index)
                return QStringLiteral("指向计算中点 · 视频帧 #%1 · 原始 UTC %2").arg(middle->sequence)
                    .arg(Protocol::utcText(at->frame.unixUs(m_epoch2000)))+frameTimingDetails(*at);
            return QStringLiteral("%1 · 帧 #%2 曝光中点（计算）UTC %3\n原始帧戳 − 中点：%4 μs（完整周期配对）")
                .arg(middle->channel==0?"PA15 / STROBE2":"PB3 / STROBE1").arg(middle->sequence)
                .arg(Protocol::utcNanosecondsText(middle->ns)).arg(middle->offsetNs/1000.0,0,'f',3);
        }
    }
    if(!best) return {};
    const auto time=best->validUtc?Protocol::utcText(best->channel<0?best->frame.unixUs(m_epoch2000):best->deviceUs):QStringLiteral("无有效 UTC");
    if(best->channel<0) return QStringLiteral("指向视频帧 #%1 · 原始 UTC %2").arg(best->validSequence?QString::number(best->sequence):QStringLiteral("—"),time)
        +frameTimingDetails(*best)+"\n"+comparisonText(compare(*best)).section('\n',0,0);
    return QStringLiteral("指向 %1 · %2 #%3\nUTC %4 · 主机单调接收 %5 ns")
        .arg(best->channel==0?"PA15 / STROBE2":"PB3 / STROBE1",best->rising?QStringLiteral("上升沿 ↑"):QStringLiteral("下降沿 ↓"))
        .arg(best->sequence).arg(time).arg(best->receivedNs);
}

void TimestampTimeline::mouseMoveEvent(QMouseEvent *event) {
    const auto area=plotArea();
    // The green frame lane has its own hit target. A falling edge a few us
    // away can occupy the same screen pixel and must not steal this target.
    m_inspectVideoLane=event->position().y()>area.bottom()-area.height()*.2;
    TelemetryPlot::mouseMoveEvent(event);
}

void TimestampTimeline::addExposureMidpoint(const QJsonObject &row) {
    if(!row.value("midpoint_available").toBool()) return;
    const int channel=row.value("channel").toInt(-1); if(channel<0||channel>1) return;
    bool valid=false; const auto ns=row.value("exposure_midpoint_unix_ns").toString().toLongLong(&valid); if(!valid) return;
    Midpoint point; point.ns=ns; point.hostNs=row.value("frame_host_ns").toInteger();
    point.offsetNs=row.value("raw_minus_midpoint_ns").toString().toLongLong();
    point.sequence=quint64(row.value("frame_seq").toInteger()); point.channel=channel;
    point.session=quint64(row.value("capture_session").toInteger()); point.index=quint64(row.value("local_receive_index").toInteger());
    const bool knownFrame=std::any_of(m_events.rbegin(),m_events.rend(),[&](const Event &event){
        return event.channel<0&&event.frame.captureSession==point.session&&event.frame.localIndex==point.index;
    });
    if(!knownFrame) return;
    point.correctedNs=row.value("calibrated_frame_unix_ns").toString().toLongLong(&point.corrected);
    m_midpoints.push_back(point);
    while(m_midpoints.size()>8192||(!m_midpoints.empty()&&m_latestReceiveNs-m_midpoints.front().hostNs>31000000000LL)) m_midpoints.pop_front();
}
void TimestampTimeline::paintEvent(QPaintEvent *event) {
    TelemetryPlot::paintEvent(event);
    if(!m_haveOrigin)return;
    if(m_host) {
        QPainter p(this);const auto area=plotArea();p.setClipRect(area);
        const auto y=[&](double level){return area.bottom()-(level+1.05)*area.height()/3.75;};
        std::array<int,4> previous{-1000,-1000,-1000,-1000};
        for(const auto &arrival:isPaused()?m_frozenEvents:m_events) {
            if(arrival.channel<0||arrival.replay||arrival.hostUs<=0)continue;
            const double t=(arrival.hostUs-m_originUs)/1e6;
            if(t<viewStart()||t>viewStart()+timeWindow())continue;
            const int x=qRound(area.left()+(t-viewStart())*area.width()/timeWindow());
            const int key=arrival.channel*2+(arrival.rising?1:0);if(previous[key]==x)continue;previous[key]=x;
            const double yy=y((arrival.channel==0?1.5:0)+(arrival.rising?1:0));
            const QColor color(arrival.channel==0?"#1784a7":"#bb821b");p.setPen(QPen(color,1.5));p.setBrush(color);
            const int direction=arrival.rising?-1:1;
            p.drawLine(QPointF(x,yy-5),QPointF(x,yy+5));
            QPolygonF arrow;arrow<<QPointF(x,yy+direction*5)<<QPointF(x-3,yy-direction)<<QPointF(x+3,yy-direction);p.drawPolygon(arrow);
        }
        return;
    }
    const auto selected=isPaused()?m_frozenSelectedPair:m_selectedPair;
    if(!selected.isEmpty()) {
        QPainter painter(this);const auto area=plotArea();painter.setClipRect(area);
        const auto x=[&](qint64 ns){return area.left()+((ns-m_originUs*1000)/1e9-viewStart())*area.width()/timeWindow();};
        const auto y=[&](double level){return area.bottom()-(level+1.05)*area.height()/3.75;};
        const auto pa=selected.value("pa15").toObject(),pb=selected.value("pb3").toObject();
        for(int ch=0;ch<2;++ch) {
            const auto r=selected.value(ch==0?"pa15":"pb3").toObject();
            QColor color(ch==0?"#1784a7":"#bb821b");color.setAlpha(38);
            const double base=ch==0?1.5:0;
            painter.fillRect(QRectF(QPointF(x(r.value("rise_unix_us").toInteger()*1000),y(base+1.08)),
                QPointF(x(r.value("fall_unix_us").toInteger()*1000),y(base-.08))),color);
            painter.setPen(QPen(ch==0?QColor("#1784a7"):QColor("#bb821b"),2));
            const auto middle=x(r.value("midpoint_unix_ns").toString().toLongLong());
            painter.drawLine(QPointF(middle,y(base-.1)),QPointF(middle,y(base+1.1)));
        }
        const auto delta=qAbs(pa.value("midpoint_unix_ns").toString().toLongLong()-pb.value("midpoint_unix_ns").toString().toLongLong())/1000.0;
        painter.setClipping(false);painter.setPen(QColor("#218769"));
        painter.drawText(QRectF(12,5,width()-24,24),Qt::AlignTop|Qt::AlignRight,
            QStringLiteral("帧 #%1 与 双路曝光 · 中点差%2 µs（参考）").arg(pa.value("first_frame_seq").toInteger()).arg(delta,0,'f',3));
    }
    if(!m_showMidpoints)return;
    const auto &points=isPaused()?m_frozenMidpoints:m_midpoints;
    QPainter painter(this); const auto area=plotArea(); painter.setClipRect(area);
    const auto y=[&](double level){return area.bottom()-(level+1.05)*area.height()/3.75;};
    std::array<int,2> previous{-1000,-1000},label{-1000,-1000};
    auto font=painter.font(); font.setPixelSize(10); painter.setFont(font);
    for(const auto &point:points) {
        const double t=(point.ns-m_originUs*1000)/1e9;
        if(t<viewStart()||t>viewStart()+timeWindow()) continue;
        const int x=qRound(area.left()+(t-viewStart())*area.width()/timeWindow());
        const int ch=point.channel; if(previous[ch]==x) continue; previous[ch]=x;
        const double base=ch==0?1.5:0; const QColor color(ch==0?"#8754bd":"#c35687");
        painter.setPen(QPen(color,1,Qt::DashLine)); painter.drawLine(QPointF(x,y(base-.12)),QPointF(x,y(base+1.12)));
        painter.setBrush(color); painter.drawEllipse(QPointF(x,y(base+.5)),3,3);
        if(x-label[ch]>80) {painter.drawText(QPointF(x+4,y(base+.5)-5),"M#"+QString::number(point.sequence)); label[ch]=x;}
    }
}
