#include "videoview.h"
#include <QPainter>

VideoView::VideoView(const QString &label,QWidget *parent):QWidget(parent),m_label(label) {
    setMinimumSize(220,170);
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
}
void VideoView::setFrame(const QVideoFrame &frame,int part,bool swapped,bool grid) {
    m_frame=frame; m_image=frame.toImage(); m_part=part; m_swapped=swapped; m_grid=grid; update();
}
void VideoView::clear() { m_frame=QVideoFrame(); m_image={}; m_frameInfo.clear(); m_fps=-1; update(); }
void VideoView::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(),m_frame.isValid()?QColor("#09121f"):QColor(9,18,31,128));
    const QRectF area=QRectF(rect()).adjusted(12,m_frameInfo.isEmpty()?42:80,-12,-12);
    if (!m_frame.isValid()) {
        p.setPen(QColor("#c2d9ee"));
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
        const qreal scale=qMin(area.width()/w,area.height()/fullH);
        QRectF target(0,0,w*scale,fullH*scale);
        target.moveCenter(area.center());
        p.save(); p.setClipRect(target);
        // Decoded QImages are implicitly shared by both eyes. Paint the source
        // rectangle directly; no QVideoFrame conversion during paintEvent.
        p.drawImage(target,m_image,QRectF(x,0,w,fullH));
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
    p.setPen(QColor("#d9e6f5"));
    p.setFont(font());
    p.drawText(QRect(16,8,width()-32,24),Qt::AlignVCenter,m_label);
    if(!m_frameInfo.isEmpty()) {
        auto font=p.font(); font.setPixelSize(11); p.setFont(font);
        p.drawText(QRect(16,33,width()-32,40),Qt::AlignLeft|Qt::AlignTop,m_frameInfo);
    }
    p.setPen(QColor("#20334a")); p.drawRect(rect().adjusted(0,0,-1,-1));
}
