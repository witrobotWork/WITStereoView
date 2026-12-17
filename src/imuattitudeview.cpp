#include "imuattitudeview.h"
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QJsonArray>
#include <algorithm>
#include <cmath>
namespace {
constexpr double pi=3.14159265358979323846;
QJsonArray json(const std::array<double,3> &v) {return {v[0],v[1],v[2]};}
}
ImuAttitudeView::ImuAttitudeView(QWidget *parent):QWidget(parent) {
    setObjectName("imuAttitude3D");setMinimumSize(300,270);
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    setToolTip(QStringLiteral("拖动改变观察视角，滚轮缩放，双击复位视角。只改变观察视角，不改变固件四元数。"));
    clear();
}
bool ImuAttitudeView::decode(const QJsonObject &s,std::array<double,4> &q) {
    const auto a=s["q_wxyz"].toArray();
    if(!s["valid"].toBool()||!s["initialized"].toBool()||a.size()!=4)return false;
    double n=0;for(int i=0;i<4;++i) {if(!a[i].isDouble())return false;q[i]=a[i].toDouble();if(!std::isfinite(q[i]))return false;n+=q[i]*q[i];}
    if(std::abs(n-1)>=.01)return false;
    // Only roundoff on an already validated rotation is removed for rendering.
    const double norm=std::sqrt(n);for(auto &v:q)v/=norm;return true;
}
std::array<double,3> ImuAttitudeView::rotate(const std::array<double,4> &q,const std::array<double,3> &v) {
    const double w=q[0],x=q[1],y=q[2],z=q[3];
    return {(1-2*(y*y+z*z))*v[0]+2*(x*y-w*z)*v[1]+2*(x*z+w*y)*v[2],
        2*(x*y+w*z)*v[0]+(1-2*(x*x+z*z))*v[1]+2*(y*z-w*x)*v[2],
        2*(x*z-w*y)*v[0]+2*(y*z+w*x)*v[1]+(1-2*(x*x+y*y))*v[2]};
}
std::array<double,3> ImuAttitudeView::euler(const std::array<double,4> &q) {
    const double w=q[0],x=q[1],y=q[2],z=q[3],deg=180/pi;
    return {std::atan2(2*(w*x+y*z),1-2*(x*x+y*y))*deg,
        std::asin(std::clamp(2*(w*y-z*x),-1.0,1.0))*deg,
        std::atan2(2*(w*z+x*y),1-2*(y*y+z*z))*deg};
}
void ImuAttitudeView::setAttitude(const QJsonObject &s,const QString &source,bool fresh) {
    if(m_sample["epoch"]!=s["epoch"]||m_sample["serial_connection_id"]!=s["serial_connection_id"])m_havePose=false;
    m_sample=s;m_source=source;std::array<double,4> q{};
    const bool decoded=decode(s,q);m_valid=decoded&&fresh;
    if(m_valid) {m_q=q;m_havePose=true;}
    m_state=s.isEmpty()?QStringLiteral("等待 A5 61 四元数"):!fresh?QStringLiteral("姿态已停更 / 连接已断开"):
        !s["initialized"].toBool()?QStringLiteral("等待重力初始化"):!decoded?QStringLiteral("姿态无效，未驱动模型"):QStringLiteral("姿态有效 · 固件四元数驱动");
    if(isVisible())update();
}
void ImuAttitudeView::clear() {m_sample={};m_q={1,0,0,0};m_valid=false;m_havePose=false;m_state=QStringLiteral("等待 A5 61 四元数");update();}
void ImuAttitudeView::resetView() {m_yaw=-35;m_pitch=25;m_zoom=1;update();}
QJsonObject ImuAttitudeView::report() const {
    QJsonObject r{{"valid",m_valid},{"has_pose",m_havePose},{"state",m_state},{"source",m_source},
        {"received_quaternion_wxyz",m_sample["q_wxyz"]},{"mcu_timestamp_us",m_sample["mcu_timestamp_us"]},
        {"seq",m_sample["seq"]},{"epoch",m_sample["epoch"]},{"axes_visible",m_axes},
        {"position_estimated",false},{"display_quaternion_wxyz",QJsonArray{m_q[0],m_q[1],m_q[2],m_q[3]}}};
    if(m_valid) {r["euler_roll_pitch_yaw_deg"]=json(euler(m_q));r["rotated_body_x"]=json(rotate(m_q,{1,0,0}));}
    return r;
}
std::array<double,3> ImuAttitudeView::camera(const std::array<double,3> &v) const {
    const double y=m_yaw*pi/180,p=m_pitch*pi/180;
    const double x=std::cos(y)*v[0]-std::sin(y)*v[1],d=std::sin(y)*v[0]+std::cos(y)*v[1];
    return {x,-std::sin(p)*d+std::cos(p)*v[2],std::cos(p)*d+std::sin(p)*v[2]};
}
void ImuAttitudeView::paintEvent(QPaintEvent *) {
    QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor("#dae5ee"),1));p.setBrush(QColor("#f5f9fc"));p.drawRoundedRect(rect().adjusted(1,1,-1,-1),12,12);
    QFont font=p.font();font.setPointSize(10);p.setFont(font);
    p.setPen(m_valid?QColor("#218769"):QColor("#9b732d"));
    p.drawText(QRect(15,12,width()-30,40),Qt::AlignLeft|Qt::AlignTop|Qt::TextWordWrap,m_state);
    const double scale=std::min(width()*.23,(height()-110)*.37)*m_zoom;
    const QPointF center(width()*.5,height()*.52+10);
    const auto project=[&](const std::array<double,3> &v){const auto c=camera(v);const double perspective=5/(5+c[2]);return center+QPointF(c[0],-c[1])*scale*perspective;};
    p.save();p.setClipRect(QRect(5,55,width()-10,height()-105));
    p.setPen(QPen(QColor("#e0e9f1"),1));
    for(int i=-4;i<=4;++i) {double t=i*.5;p.drawLine(project({t,-2,-.7}),project({t,2,-.7}));p.drawLine(project({-2,t,-.7}),project({2,t,-.7}));}
    const std::array<std::array<double,3>,8> vertices{{{-1,-.65,-.22},{1,-.65,-.22},{1,.65,-.22},{-1,.65,-.22},{-1,-.65,.22},{1,-.65,.22},{1,.65,.22},{-1,.65,.22}}};
    std::array<std::array<double,3>,8> points;for(int i=0;i<8;++i)points[i]=rotate(m_havePose?m_q:std::array<double,4>{1,0,0,0},vertices[i]);
    struct Face {std::array<int,4> indices;QColor color;double depth=0;};
    std::array<Face,6> faces{{{{0,1,2,3},QColor("#468da8")},{{4,5,6,7},QColor("#6ab5a6")},
        {{0,1,5,4},QColor("#4383ba")},{{1,2,6,5},QColor("#81b6d2")},{{2,3,7,6},QColor("#437b9c")},{{3,0,4,7},QColor("#9acbc7")}}};
    for(auto &f:faces)for(int i:f.indices)f.depth+=camera(points[i])[2];
    std::sort(faces.begin(),faces.end(),[](const Face &a,const Face &b){return a.depth>b.depth;});
    if(!m_valid)p.setOpacity(.36);
    for(const auto &f:faces) {QPolygonF poly;for(int i:f.indices)poly<<project(points[i]);p.setBrush(f.color);p.setPen(QPen(QColor("#2c607e"),1.4));p.drawPolygon(poly);}
    const auto label=rotate(m_q,{0,0,.235});p.setPen(QColor("#12344d"));p.drawText(QRectF(project(label)-QPointF(30,10),QSizeF(60,20)),Qt::AlignCenter,"IMU");
    p.setOpacity(1);
    if(m_axes) {
        const std::array<std::array<double,3>,3> axes{{{1.7,0,0},{0,1.7,0},{0,0,1.7}}};
        const QColor colors[]={QColor("#d45555"),QColor("#2c986b"),QColor("#3989d6")};
        for(int i=0;i<3;++i) {p.setPen(QPen(colors[i],2));const auto end=project(rotate(m_havePose?m_q:std::array<double,4>{1,0,0,0},axes[i]));p.drawLine(project({0,0,0}),end);p.drawText(end+QPointF(4,-5),QString("XYZ")[i]);}
    }
    p.restore();p.setPen(QColor("#6f8193"));
    p.drawText(QRect(15,height()-47,width()-30,40),Qt::AlignLeft|Qt::AlignTop|Qt::TextWordWrap,
        (m_havePose&&!m_valid?QStringLiteral("保留上次有效姿态 · "):QString())+QStringLiteral("B 芯片坐标 → W 世界坐标（+Z 向上）\n拖动观察 · 滚轮缩放 · 双击复位视角"));
}
void ImuAttitudeView::mousePressEvent(QMouseEvent *e) {if(e->button()==Qt::LeftButton){m_dragging=true;m_drag=e->position();e->accept();}}
void ImuAttitudeView::mouseMoveEvent(QMouseEvent *e) {if(!m_dragging)return;auto d=e->position()-m_drag;m_drag=e->position();m_yaw+=d.x()*.5;m_pitch=std::clamp(m_pitch+d.y()*.5,-85.0,85.0);update();}
void ImuAttitudeView::mouseReleaseEvent(QMouseEvent *) {m_dragging=false;}
void ImuAttitudeView::wheelEvent(QWheelEvent *e) {m_zoom=std::clamp(m_zoom*std::pow(1.001,e->angleDelta().y()),.55,1.55);update();e->accept();}
void ImuAttitudeView::mouseDoubleClickEvent(QMouseEvent *) {resetView();}
