#include "videoview.h"
#include <QPainter>
#include <QPainterPath>

VideoView::VideoView(const QString &label,QWidget *parent):QWidget(parent),m_label(label) {
    setMinimumSize(220,170);
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    setToolTip(QStringLiteral("等比铺满预览；边缘仅在显示时裁切，原始图像和录制文件保持完整。"));
}
void VideoView::setFrame(const QVideoFrame &frame,int part,bool swapped,bool grid) {
    m_frame=frame; m_image=frame.toImage(); m_part=part; m_swapped=swapped; m_grid=grid; update();
}
void VideoView::clear() { m_frame=QVideoFrame(); m_image={}; m_frameInfo.clear(); m_fps=-1; update(); }
void VideoView::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);p.setBrush(QColor("#202020"));
    p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),12,12);
    const QRectF area=QRectF(rect()).adjusted(1,1,-1,-1);
    if (!m_frame.isValid()) {
        p.setPen(QColor("#939393"));
        p.drawText(area,Qt::AlignCenter,m_placeholder);
    } else {
        const int fullW=m_frame.width(), fullH=m_frame.height();
        int x=0,w=fullW;
        if (m_part>=0) {
            const bool right=(m_part==1) != m_swapped;
            x=right ? fullW/2 : 0;
            w=right ? fullW-fullW/2 : fullW/2;
        }
        if (w<=0 || fullH<=0) return;
        // Cover the whole tile without distorting the image. Only this display
        // source rectangle is cropped; the original image/recording is intact.
        const qreal scale=qMax(area.width()/w,area.height()/fullH);
        const QSizeF visible(area.width()/scale,area.height()/scale);
        const QRectF source(x+(w-visible.width())/2,(fullH-visible.height())/2,visible.width(),visible.height());
        const QRectF target=area;
        QPainterPath clip;clip.addRoundedRect(area,11,11);
        p.save();p.setClipPath(clip);p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target,m_image,source);
        if (m_grid) {
            p.setPen(QPen(QColor(75,225,194,140),1));
            for (int i=1;i<4;++i) {
                p.drawLine(QPointF(target.left()+target.width()*i/4,target.top()),QPointF(target.left()+target.width()*i/4,target.bottom()));
                p.drawLine(QPointF(target.left(),target.top()+target.height()*i/4),QPointF(target.right(),target.top()+target.height()*i/4));
            }
        }
        p.restore();
        // UI-only overlay; original pixels and recorded JPEGs stay untouched.
        p.save();
        const QString fpsText=m_fps>=0?QStringLiteral("FPS: %1").arg(m_fps,0,'f',2):QStringLiteral("FPS: --");
        auto fpsFont=p.font();fpsFont.setPixelSize(14);fpsFont.setBold(true);p.setFont(fpsFont);
        const QRectF badge(target.left()+8,target.bottom()-32,p.fontMetrics().horizontalAdvance(fpsText)+18,24);
        p.setPen(Qt::NoPen);p.setBrush(QColor(0,0,0,170));p.drawRoundedRect(badge,4,4);
        p.setPen(QColor("#79ed9b"));p.drawText(badge,Qt::AlignCenter,fpsText);
        p.restore();
    }
    p.setFont(font());
    const QRect badge(12,10,p.fontMetrics().horizontalAdvance(m_label)+22,26);
    p.setPen(Qt::NoPen);p.setBrush(QColor("#111111"));p.drawRoundedRect(badge,12,12);
    p.setPen(QColor("#eeeeee"));
    p.drawText(badge.adjusted(8,0,-4,0),Qt::AlignVCenter,m_label);
    if(!m_frameInfo.isEmpty()) {
        auto infoFont=p.font();infoFont.setPixelSize(11);p.setFont(infoFont);
        int textWidth=0;for(const auto &line:m_frameInfo.split('\n'))textWidth=qMax(textWidth,p.fontMetrics().horizontalAdvance(line));
        const QRect info(12,42,qMin(width()-24,textWidth+16),p.fontMetrics().lineSpacing()*m_frameInfo.count('\n')+p.fontMetrics().lineSpacing()+8);
        p.setPen(Qt::NoPen);p.setBrush(QColor(0,0,0,165));p.drawRoundedRect(info,6,6);
        p.setPen(QColor("#eeeeee"));p.drawText(info.adjusted(8,4,-6,-4),Qt::AlignLeft|Qt::AlignTop,m_frameInfo);
    }
    p.setPen(QColor("#303030"));p.setBrush(Qt::NoBrush);p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),12,12);
}
