#include "telemetryplot.h"
#include <QPainter>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QToolTip>
#include "protocols.h"
#include <algorithm>
#include <cmath>
#include <limits>

TelemetryPlot::TelemetryPlot(QString title,QString unit,QStringList names,bool steps,QWidget *parent)
    :QWidget(parent),m_title(std::move(title)),m_unit(std::move(unit)),m_names(std::move(names)),m_steps(steps) {
    setMinimumSize(280,185); setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    setMouseTracking(true);
}
bool TelemetryPlot::event(QEvent *event) {
    if(event->type()==QEvent::ToolTip) {QToolTip::hideText(); event->accept(); return true;}
    return QWidget::event(event);
}
QString TelemetryPlot::inspectionText(double time,double tolerance) const {
    const auto &markers=m_paused?m_frozenMarkers:m_markers;
    if(markers.empty()) return {};
    auto at=std::lower_bound(markers.begin(),markers.end(),time,[](const Marker &m,double t){return m.time<t;});
    if(at==markers.end()||(at!=markers.begin()&&std::abs(std::prev(at)->time-time)<std::abs(at->time-time))) --at;
    return std::abs(at->time-time)<=tolerance?markerDetails(at->time,at->details):QString();
}
void TelemetryPlot::append(double time,const std::array<double,3> &values,bool gap) {
    // Opposite input-capture channels can be reported a few ticks out of order.
    // Keep the device-time axis ordered without re-sorting the whole history.
    if(!m_points.empty()&&time<m_points.back().time) {
        const auto at=std::upper_bound(m_points.begin(),m_points.end(),time,[](double x,const Point &pt){return x<pt.time;});
        m_points.insert(at,{time,values,gap});
    } else m_points.push_back({time,values,gap});
    while(m_points.size()>64000||(!m_points.empty()&&m_points.back().time-m_points.front().time>31)) m_points.pop_front();
}
void TelemetryPlot::clear() {m_points.clear(); m_frozen.clear(); m_markers.clear(); m_frozenMarkers.clear(); m_followLatest=true; m_dragging=false; unsetCursor(); update();}
void TelemetryPlot::setTimestampAxis(qint64 originUs,bool deviceUtc) {
    m_timestampAxis=true; m_timestampOriginUs=originUs; m_deviceUtc=deviceUtc;
}
void TelemetryPlot::appendFrameMarker(double seconds,quint64 sequence,bool valid,const QString &details) {
    const double nan=std::numeric_limits<double>::quiet_NaN(); append(seconds,{nan,nan,nan});
    Marker marker{seconds,sequence,valid,details};
    const auto at=std::upper_bound(m_markers.begin(),m_markers.end(),seconds,[](double t,const Marker &m){return t<m.time;});
    m_markers.insert(at,std::move(marker));
    while(m_markers.size()>4096||(!m_markers.empty()&&m_markers.back().time-m_markers.front().time>31)) m_markers.pop_front();
}
QRectF TelemetryPlot::plotArea() const {return QRectF(66,56,qMax(1,width()-82),qMax(1,height()-(m_timestampAxis?130:110)));}
double TelemetryPlot::boundedEnd(double end) const {
    const auto &points=displayPoints(); if(points.empty()) return end;
    return qBound(qMin(points.front().time+m_window,points.back().time),end,points.back().time);
}
double TelemetryPlot::viewEnd() const {
    const auto &points=displayPoints(); if(points.empty()) return 0;
    return m_followLatest?points.back().time:boundedEnd(m_viewEnd);
}
double TelemetryPlot::viewStart() const {return viewEnd()-m_window;}
void TelemetryPlot::setWindow(double seconds) {
    if(!std::isfinite(seconds)) return;
    m_window=qBound(20e-6,seconds,30.0); followLatest();
}
void TelemetryPlot::followLatest() {m_followLatest=true; m_dragging=false; unsetCursor(); update();}
void TelemetryPlot::setPaused(bool paused) {
    if(paused&&!m_paused) {m_frozen=m_points; m_frozenMarkers=m_markers;}
    if(!paused) {m_frozen.clear(); m_frozenMarkers.clear();}
    m_paused=paused; if(!paused) followLatest(); else update();
}
void TelemetryPlot::wheelEvent(QWheelEvent *event) {
    const auto area=plotArea();
    if(!area.contains(event->position())||displayPoints().empty()) {event->ignore(); return;}
    const double steps=!event->angleDelta().isNull()?event->angleDelta().y()/120.0:event->pixelDelta().y()/120.0;
    if(steps==0) {event->ignore(); return;}
    const double fraction=qBound(0.0,(event->position().x()-area.left())/area.width(),1.0);
    const double anchor=viewStart()+fraction*m_window;
    const bool keepFollowing=m_keepFollowingOnZoom&&m_followLatest&&!m_paused;
    m_window=qBound(20e-6,m_window*std::pow(.8,qBound(-20.0,steps,20.0)),30.0);
    m_viewEnd=boundedEnd(anchor+(1-fraction)*m_window); m_followLatest=keepFollowing;
    event->accept(); update();
}
void TelemetryPlot::mousePressEvent(QMouseEvent *event) {
    if(event->button()!=Qt::LeftButton||!plotArea().contains(event->position())||displayPoints().empty()) {QWidget::mousePressEvent(event); return;}
    m_dragging=true; m_dragEnd=viewEnd(); m_dragX=event->position().x(); m_viewEnd=m_dragEnd; m_followLatest=false;
    setCursor(Qt::ClosedHandCursor); event->accept();
}
void TelemetryPlot::mouseMoveEvent(QMouseEvent *event) {
    if(!m_dragging) {
        if(m_inspectionHandler&&plotArea().contains(event->position())) {
            const double t=viewStart()+(event->position().x()-plotArea().left())*m_window/plotArea().width();
            m_inspectionHandler(inspectionText(t,7*m_window/plotArea().width()));
        }
        QToolTip::hideText(); QWidget::mouseMoveEvent(event); return;
    }
    m_viewEnd=boundedEnd(m_dragEnd-(event->position().x()-m_dragX)*m_window/plotArea().width());
    event->accept(); update();
}
void TelemetryPlot::mouseReleaseEvent(QMouseEvent *event) {
    if(event->button()==Qt::LeftButton&&m_dragging) {m_dragging=false; unsetCursor(); event->accept(); return;}
    QWidget::mouseReleaseEvent(event);
}
void TelemetryPlot::mouseDoubleClickEvent(QMouseEvent *event) {
    if(event->button()==Qt::LeftButton&&plotArea().contains(event->position())) {followLatest(); event->accept(); return;}
    QWidget::mouseDoubleClickEvent(event);
}
void TelemetryPlot::paintEvent(QPaintEvent *) {
    QPainter p(this); p.fillRect(rect(),m_steps?QColor("#ffffff"):QColor("#f8fafc"));
    p.setPen(QColor("#e4e9ef")); p.drawRect(rect().adjusted(0,0,-1,-1));
    p.setPen(QColor("#27364a")); p.drawText(12,22,m_title+" ("+m_unit+")"+(m_paused?QStringLiteral(" · 已暂停绘图"):QString()));
    const std::array<QColor,3> colors={QColor("#1784a7"),QColor("#bb821b"),QColor("#8060b4")};
    for(int i=0;i<m_names.size()&&i<3;++i) {p.setPen(colors[i]); p.drawText(12+i*120,43,m_names[i]);}
    if(m_timestampAxis) {p.setPen(QColor("#268257")); p.drawText(275,43,m_frameLegend);}
    const QRectF area=plotArea();
    const auto &points=displayPoints();
    if(points.empty()) {p.setPen(QColor("#718095")); p.drawText(area,Qt::AlignCenter,QStringLiteral("等待数据 · 设备时间轴")); return;}
    const double end=viewEnd(),start=end-m_window;
    const double unit=m_window<.002?1e6:m_window<2?1e3:1;
    const QString unitName=unit==1e6?QStringLiteral("μs"):unit==1e3?QStringLiteral("ms"):QStringLiteral("s");
    const int decimals=m_window*unit<1?3:2;
    p.setPen(QColor("#718095"));
    auto footerFont=p.font(); footerFont.setPixelSize(10); p.setFont(footerFont);
    const QString origin=m_timestampAxis?(m_deviceUtc?QStringLiteral("UTC ")+Protocol::utcText(m_timestampOriginUs+qRound64(start*1e6)):
        QStringLiteral("主机单调 %1 s").arg((m_timestampOriginUs+qRound64(start*1e6))/1e6,0,'f',6)):QStringLiteral("t₀=%1 s").arg(start,0,'f',6);
    p.drawText(QRectF(8,height()-22,width()-16,18),Qt::AlignLeft|Qt::AlignVCenter,
        QStringLiteral("%1 · %2 %3 · %4").arg(origin).arg(m_window*unit,0,'g',5).arg(unitName,m_followLatest?QStringLiteral("跟随"):QStringLiteral("浏览 · 双击跟随")));
    double low=std::numeric_limits<double>::infinity(),high=-low;
    auto first=std::lower_bound(points.begin(),points.end(),start,[](const Point &pt,double x){return pt.time<x;});
    auto last=std::upper_bound(points.begin(),points.end(),end,[](double x,const Point &pt){return x<pt.time;});
    if(!m_steps&&last!=points.end()) ++last;
    auto rangeFirst=first; if(rangeFirst!=points.begin()) --rangeFirst;
    for(auto it=rangeFirst;it!=last;++it) for(int c=0;c<m_names.size()&&c<3;++c)
        if(std::isfinite(it->values[c])) {low=qMin(low,it->values[c]); high=qMax(high,it->values[c]);}
    if(!std::isfinite(low)&&!m_steps) return;
    if(m_steps) {low=0; high=1;}
    const double margin=qMax((high-low)*.1,1e-4); low-=margin; high+=margin;
    if(m_steps) {low=m_timestampAxis?-1.05:-.2; high=2.7;}
    const auto y=[&](double v){return area.bottom()-(v-low)*area.height()/(high-low);};
    const int ticks=m_timestampAxis&&area.width()<650?2:4;
    for(int i=0;i<=ticks;++i) {
        if(!m_steps) {
            p.setPen(QColor("#edf0f4")); const double yy=area.top()+area.height()*i/4;
            p.drawLine(QPointF(area.left(),yy),QPointF(area.right(),yy));
            p.setPen(QColor("#718095")); p.drawText(QRectF(2,yy-8,59,18),Qt::AlignRight,QString::number(high-(high-low)*i/4,'g',4));
        }
        const double xx=area.left()+area.width()*i/ticks;
        p.setPen(QColor("#718095"));
        QString tick=QString::number(m_window*unit*i/ticks,'f',decimals)+(i==ticks?unitName:QString());
        if(m_timestampAxis) {
            const qint64 stamp=m_timestampOriginUs+qRound64((start+m_window*i/ticks)*1e6);
            tick=m_deviceUtc?Protocol::utcText(stamp).mid(11,8)+"\n"+Protocol::utcText(stamp).mid(19,7):QString::number(stamp/1e6,'f',6);
        }
        p.drawText(QRectF(qBound(2.0,xx-44,double(width()-90)),area.bottom()+5,88,m_timestampAxis?32:18),Qt::AlignCenter,tick);
    }
    if(m_steps) for(int c=0;c<m_names.size()&&c<2;++c) for(int level=0;level<=1;++level) {
        const double yy=y(level+(c==0?1.5:0)); p.setPen(QColor("#edf0f4"));
        p.drawLine(QPointF(area.left(),yy),QPointF(area.right(),yy)); p.setPen(colors[c]);
        p.drawText(QRectF(2,yy-8,59,18),Qt::AlignRight,m_arrivalEvents?(level?QStringLiteral("↑"):QStringLiteral("↓")):QString::number(level));
    }
    if(m_timestampAxis) {
        p.setPen(QColor("#268257")); p.drawText(QRectF(2,y(-.7)-9,59,18),Qt::AlignRight,QStringLiteral("视频"));
        const auto &markers=m_paused?m_frozenMarkers:m_markers;
        auto marker=std::lower_bound(markers.begin(),markers.end(),start,[](const Marker &m,double t){return m.time<t;});
        p.save(); p.setClipRect(area); int previousPixel=-100,lastLabel=-1000;
        for(;marker!=markers.end()&&marker->time<=end;++marker) {
            const int x=qRound(area.left()+(marker->time-start)*area.width()/m_window);
            if(x==previousPixel) continue;
            previousPixel=x;
            p.setPen(QPen(QColor(38,130,87,90),1,Qt::DashLine)); p.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()));
            p.setPen(QPen(QColor("#268257"),2)); p.drawLine(QPointF(x,y(-.85)),QPointF(x,y(-.5)));
            if(marker->valid&&x-lastLabel>65) {p.drawText(QRectF(x+3,y(-.7)-12,75,18),Qt::AlignLeft,"#"+QString::number(marker->sequence)); lastLabel=x;}
        }
        p.restore();
    }
    p.setClipRect(area);
    // Per-pixel min/max envelopes retain narrow peaks. Drawing work is bounded
    // by widget width; acquisition and the full-resolution log are untouched.
    const int columns=qMax(1,int(area.width())+1);
    for(int c=0;c<m_names.size()&&c<3;++c) {
        p.setPen(QPen(colors[c],1)); bool have=false,bin=false; QPointF previous;
        int bx=0; double minY=0,maxY=0,lastY=0;
        const auto flush=[&]{if(bin) {p.drawLine(QPointF(area.left()+bx,minY),QPointF(area.left()+bx,maxY)); previous={area.left()+bx,lastY}; have=true;}};
        // Recover each channel's preceding level independently. A zoomed view
        // wholly inside a pulse must still show both digital levels.
        auto seriesFirst=first;
        while(seriesFirst!=points.begin()) {--seriesFirst; if(std::isfinite(seriesFirst->values[c])||seriesFirst->gap) break;}
        for(auto it=seriesFirst;it!=last;++it) {
            if(it->gap) {flush(); have=false; bin=false;}
            const double v=it->values[c]; if(!std::isfinite(v)) continue;
            const double column=(it->time-start)*area.width()/m_window;
            const int x=int(qBound(-1.0,column,double(columns)));
            const double yy=y(v+(m_steps&&c==0?1.5:0));
            if(bin&&x==bx) {minY=qMin(minY,yy); maxY=qMax(maxY,yy); lastY=yy; continue;}
            flush();
            const QPointF current(area.left()+x,yy);
            if(have) {
                if(m_steps) {p.drawLine(previous,QPointF(current.x(),previous.y())); p.drawLine(QPointF(current.x(),previous.y()),current);}
                else p.drawLine(previous,current);
            }
            bx=x; minY=maxY=lastY=yy; bin=true;
        }
        flush();
        if(have&&m_steps) p.drawLine(previous,QPointF(area.right(),previous.y()));
    }
}
