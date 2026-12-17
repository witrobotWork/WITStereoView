#pragma once
#include <QWidget>
#include <QVector>
#include <QVector3D>
#include <QColor>
#include <QPoint>
#include <QImage>
#include <limits>
#include <cmath>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QMatrix4x4>
#include <algorithm>

// Display only: XYZ comes from Python stereo reprojection in metres.
class PointCloudView final : public QWidget {
public:
    explicit PointCloudView(QWidget *parent=nullptr):QWidget(parent) {
        setAttribute(Qt::WA_OpaquePaintEvent);setObjectName("pointCloudView");setMinimumSize(220,220);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setToolTip(QStringLiteral("左键拖动旋转 · 滚轮缩放 · 双击复位；X 右 / Y 下 / Z 前，单位 m"));
    }
    struct Point {QVector3D xyz;QColor color;};
    void setCloud(QVector<Point> points, bool estimated, QSize imageSize, QPointF principal, float focal, float pivotDepth) {
        m_newCloud=true;m_points=std::move(points); m_estimated=estimated; m_imageSize=imageSize;
        m_principal=principal; m_focal=focal; m_pivotDepth=pivotDepth; update();
    }
    void clear() {m_newCloud=false;m_points.clear();update();}
    int paintedFrames() const {return m_paintedFrames;}
    int pointCount() const {return m_points.size();}
protected:
    void paintEvent(QPaintEvent *) override {
        if(m_newCloud){++m_paintedFrames;m_newCloud=false;}
        QPainter p(this);
        if(m_points.isEmpty()){
            p.fillRect(rect(),QColor("#111820"));
            p.setPen(QColor("#e0e9f4"));
            p.drawText(12,23,QStringLiteral("三维点云 · 0 点"));
            p.drawText(rect(),Qt::AlignCenter,QStringLiteral("等待有效深度点\n拖动旋转 · 滚轮缩放 · 双击复位"));
            return;
        }
        QMatrix4x4 rotation;rotation.rotate(m_pitch,1,0,0);rotation.rotate(m_yaw,0,1,0);
        const float scale=qMin(float(width())/m_imageSize.width(),float(height()-46)/m_imageSize.height());
        const float focalPixels=scale*m_focal*m_zoom;
        // Orbit around the centre ray. At reset points project onto the left image coordinates.
        const QVector3D pivot((m_imageSize.width()*.5f-m_principal.x())*m_pivotDepth/m_focal,
                              (m_imageSize.height()*.5f-m_principal.y())*m_pivotDepth/m_focal,m_pivotDepth);
        const int radius=qBound(1,qRound(scale*m_zoom*1.45f),5);
        if(m_raster.size()!=size()){
            m_raster=QImage(size(),QImage::Format_RGB32);
            m_nearest.resize(width()*height());
        }
        m_raster.fill(qRgb(17,24,32));
        auto *pixelsBase=reinterpret_cast<QRgb*>(m_raster.bits());
        auto *nearest=m_nearest.data();
        std::fill_n(nearest,m_nearest.size(),std::numeric_limits<float>::infinity());
        for(const auto &point:m_points){
            const auto v=rotation.mapVector(point.xyz-pivot)+QVector3D(0,0,m_pivotDepth);
            if(v.z()<.05f)continue;
            // Subtract principal-ray offset before projection at the default camera orientation.
            const float x=(v.x()+pivot.x())/v.z() + (m_principal.x()-m_imageSize.width()*.5f)/m_focal;
            const float y=(v.y()+pivot.y())/v.z() + (m_principal.y()-m_imageSize.height()*.5f)/m_focal;
            const float px=width()*.5f+x*focalPixels, py=height()*.5f+y*focalPixels;
            if(px < -radius || px >= width()+radius || py < -radius || py >= height()+radius)continue;
            const int cx=qRound(px),cy=qRound(py); const auto rgb=point.color.rgb();
            for(int row=qMax(0,cy-radius);row<=qMin(height()-1,cy+radius);++row){
                auto *pixels=pixelsBase+row*width();
                for(int col=qMax(0,cx-radius);col<=qMin(width()-1,cx+radius);++col){
                    auto &z=nearest[row*width()+col];
                    if(v.z()<z){z=v.z();pixels[col]=rgb;}
                }
            }
        }
        p.drawImage(0,0,m_raster);
        p.setPen(QColor("#e0e9f4")); p.drawText(12,23,QStringLiteral("三维点云 · %1 点 · %2").arg(m_points.size()).arg(m_estimated?QStringLiteral("含平滑估计"):QStringLiteral("严格点")));
        const QPointF origin(width()-75,height()-60);
        for(int axis=0;axis<3;++axis){
            QVector3D v;v[axis]=1;v=rotation.mapVector(v)*38;
            const QColor color=axis==0?QColor("#f36c69"):axis==1?QColor("#68d88a"):QColor("#64a8ff");
            p.setPen(QPen(color,2));const QPointF end=origin+QPointF(v.x(),v.y());p.drawLine(origin,end);p.drawText(end+QPointF(3,-3),QString("XYZ")[axis]);
        }
        p.setPen(QColor("#a9b8cb"));p.drawText(12,height()-12,QStringLiteral("左键旋转 · 滚轮缩放 · 双击复位 · m"));
    }
    void mousePressEvent(QMouseEvent *e) override {m_last=e->position().toPoint();}
    void mouseMoveEvent(QMouseEvent *e) override {if(e->buttons()&Qt::LeftButton){const auto delta=e->position().toPoint()-m_last;m_yaw+=delta.x()*.4f;m_pitch=qBound(-85.f,m_pitch+delta.y()*.4f,85.f);m_last=e->position().toPoint();update();}}
    void wheelEvent(QWheelEvent *e) override {m_zoom=qBound(.1f,m_zoom*float(std::pow(1.001,e->angleDelta().y())),15.f);e->accept();update();}
    void mouseDoubleClickEvent(QMouseEvent *) override {m_yaw=0;m_pitch=0;m_zoom=1;update();}
private:
    QVector<Point> m_points;
    QImage m_raster;
    QVector<float> m_nearest;
    int m_paintedFrames=0;
    bool m_newCloud=false;
    QPoint m_last;
    QSize m_imageSize; QPointF m_principal;
    float m_focal=1,m_pivotDepth=1;
    float m_yaw=0,m_pitch=0,m_zoom=1;
    bool m_estimated=false;
};
