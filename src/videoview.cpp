#include "videoview.h"
#include <QPainter>
#include <QComboBox>
#include <QMouseEvent>
#include <QStandardItemModel>
#include <QResizeEvent>
#include <QSplitter>
#include <QVBoxLayout>

VideoView::VideoView(const QString &label,QWidget *parent):QWidget(parent),m_label(label) {
    setMinimumSize(220,170);
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    setToolTip(QStringLiteral("按实际图像尺寸等比完整显示；空余区域留边。帧信息与FPS位于图像外。"));
}
void VideoView::setFrame(const QVideoFrame &frame,int part,bool swapped,bool grid) {
    const bool first=m_image.isNull();
    m_frame=frame; m_image=frame.toImage(); m_part=part; m_swapped=swapped; m_grid=grid; update();
    if(first&&!m_image.isNull())emit imageAvailable(true);
}
void VideoView::clear() {
    const bool hadImage=hasImage();
    m_newImage=false;m_frame={};m_image={};m_frameInfo.clear();m_fps=-1;update();
    if(hadImage)emit imageAvailable(false);
}
void VideoView::setReferenceSize(QSize size) {
    if(size.isValid()&&size!=m_referenceSize) {m_referenceSize=size;update();}
}
void VideoView::setCompactPlaceholder(bool compact) {
    m_compactPlaceholder=compact;
    setMinimumHeight(compact&&m_image.isNull()?90:170);update();
}
QRectF VideoView::sourceRect() const {
    if(m_image.isNull())return {};
    const int fullW=m_image.width(),fullH=m_image.height();
    if(m_part<0){
        const qreal w=fullW/m_zoom,h=fullH/m_zoom;
        return {qBound(0.,fullW*m_zoomCenter.x()-w/2,fullW-w),
                qBound(0.,fullH*m_zoomCenter.y()-h/2,fullH-h),w,h};
    }
    const bool right=(m_part==1)!=m_swapped;
    const int x=right?fullW/2:0;
    return QRectF(x,0,right?fullW-x:fullW/2,fullH);
}
QRectF VideoView::viewportRect() const {
    if(m_tile)return QRectF(6,32,qMax(0,width()-12),qMax(0,height()-38));
    const bool compact=m_compactPlaceholder&&m_image.isNull();
    const int top=compact||m_compactHeader?40:headerHeight,bottom=compact?10:footerHeight;
    return QRectF(horizontalInset,top,qMax(0,width()-2*horizontalInset),qMax(0,height()-top-bottom));
}
QRectF VideoView::imageRect() const {
    const auto area=viewportRect();
    const auto source=m_image.isNull()?QSizeF(m_referenceSize):sourceRect().size();
    if(area.isEmpty()||source.isEmpty())return {};
    const qreal scale=qMin(area.width()/source.width(),area.height()/source.height());
    const QSizeF size(source.width()*scale,source.height()*scale);
    return QRectF(area.center().x()-size.width()/2,area.center().y()-size.height()/2,size.width(),size.height());
}
void VideoView::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);p.setBrush(m_tile?QColor("#162131"):QColor("#202020"));
    p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),12,12);
    const auto target=imageRect();
    if(m_tile){
        p.save();
        auto title=font();title.setPixelSize(13);title.setWeight(QFont::DemiBold);p.setFont(title);
        const auto fps=m_fps>0 && hasImage()?QStringLiteral("%1 %2 FPS").arg(m_inspection?QStringLiteral("深度"):QStringLiteral("输入")).arg(m_fps,0,'f',1):QString();
        const int used=fps.isEmpty()?0:p.fontMetrics().horizontalAdvance(fps)+10;
        p.setPen(QColor("#e8f1ff"));
        p.drawText(QRect(12,0,width()-24,32),Qt::AlignVCenter,p.fontMetrics().elidedText(m_label,Qt::ElideRight,qMax(0,width()-24-used)));
        p.setPen(QColor("#62e2b5"));p.drawText(QRect(12,0,width()-24,32),Qt::AlignRight|Qt::AlignVCenter,fps);
        p.restore();
    }
    p.fillRect(viewportRect(),m_tile?QColor("#0d1520"):QColor("#151515"));
    if (m_image.isNull()) {
        p.setPen(m_tile?QColor("#9fb2c8"):QColor("#939393"));
        // A future output placeholder need not occupy the image's aspect
        // ratio; use its whole compact body so the hint stays readable.
        const auto textArea=(m_tile||m_compactPlaceholder)?viewportRect():target;
        p.drawText(textArea.adjusted(8,4,-8,-4),Qt::AlignCenter|Qt::TextWordWrap,m_placeholder);
    } else {
        // Draw the full eye, without any display-only source cropping.
        p.save();p.setClipRect(target);p.setRenderHint(QPainter::SmoothPixmapTransform,!m_inspection || target.width()<sourceRect().width());
        p.drawImage(target,m_image,sourceRect());
        if(m_newImage){++m_paintedFrames;m_newImage=false;}
        if (m_grid) {
            p.setPen(QPen(QColor(75,225,194,140),1));
            for (int i=1;i<4;++i) {
                p.drawLine(QPointF(target.left()+target.width()*i/4,target.top()),QPointF(target.left()+target.width()*i/4,target.bottom()));
                p.drawLine(QPointF(target.left(),target.top()+target.height()*i/4),QPointF(target.right(),target.top()+target.height()*i/4));
            }
        }
        p.restore();
        if(m_tile)return;
        // Keep FPS outside the image so all four image corners stay visible.
        p.save();
        const QString fpsLabel=m_inspection?QStringLiteral("结果 FPS"):QStringLiteral("输入 FPS");
        const QString fpsText=fpsLabel+(m_fps>=0?QStringLiteral(": %1").arg(m_fps,0,'f',2):QStringLiteral(": --"));
        auto fpsFont=p.font();fpsFont.setPixelSize(14);fpsFont.setBold(true);p.setFont(fpsFont);
        const QRectF badge(10,height()-29,qMin(qreal(width()-20),qreal(p.fontMetrics().horizontalAdvance(fpsText)+18)),24);
        p.setPen(Qt::NoPen);p.setBrush(QColor(0,0,0,170));p.drawRoundedRect(badge,4,4);
        p.setPen(QColor("#79ed9b"));p.drawText(badge,Qt::AlignCenter,p.fontMetrics().elidedText(fpsText,Qt::ElideRight,int(badge.width())-8));
        p.restore();
    }
    if(m_tile)return;
    p.setFont(font());
    const QRect badge(12,10,qMin(width()-24,p.fontMetrics().horizontalAdvance(m_label)+22),26);
    p.setPen(Qt::NoPen);p.setBrush(QColor("#111111"));p.drawRoundedRect(badge,12,12);
    p.setPen(QColor("#eeeeee"));
    p.drawText(badge.adjusted(8,0,-4,0),Qt::AlignVCenter,p.fontMetrics().elidedText(m_label,Qt::ElideRight,badge.width()-12));
    if(!m_frameInfo.isEmpty()&&!m_compactHeader) {
        auto infoFont=p.font();infoFont.setPixelSize(11);p.setFont(infoFont);
        const QRect info(12,40,width()-24,42);
        p.setPen(Qt::NoPen);p.setBrush(QColor(0,0,0,165));p.drawRoundedRect(info,6,6);
        p.setPen(QColor("#eeeeee"));p.save();p.setClipRect(info);
        const auto lines=m_frameInfo.split('\n');
        for(int i=0;i<qMin(2,int(lines.size()));++i)
            p.drawText(QRect(info.x()+8,info.y()+3+i*18,info.width()-16,18),Qt::AlignVCenter|Qt::AlignLeft,
                       p.fontMetrics().elidedText(lines[i],Qt::ElideRight,info.width()-16));
        p.restore();
    }
    p.setPen(QColor("#303030"));p.setBrush(Qt::NoBrush);p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),12,12);
}

VideoWorkspace::VideoWorkspace(VideoView *left,VideoView *right,VideoView *depth)
    :m_left(left),m_right(right),m_depth(depth),m_selector(new QComboBox(this)) {
    setMinimumSize(380,216);
    m_selector->setObjectName("previewMode");
    m_selector->addItems({QStringLiteral("自动布局"),QStringLiteral("仅原图"),QStringLiteral("仅左目"),QStringLiteral("仅右目"),QStringLiteral("仅深度")});
    m_selector->hide(); // The host places this control in the preview toolbar.
    auto *layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);
    m_split=new QSplitter(Qt::Horizontal);m_split->setObjectName("previewSplitter");
    m_split->setChildrenCollapsible(false);m_split->setHandleWidth(8);
    auto *eyes=new QWidget;
    m_eyes=new QBoxLayout(QBoxLayout::LeftToRight,eyes);
    m_eyes->setContentsMargins(0,0,0,0);m_eyes->setSpacing(8);
    m_eyes->addWidget(left,1);m_eyes->addWidget(right,1);
    m_split->addWidget(eyes);m_split->addWidget(depth);layout->addWidget(m_split);
    m_split->handle(1)->setToolTip(QStringLiteral("拖动调整原图和深度图的比例"));
    m_split->setStyleSheet("QSplitter::handle {background:#e3eaf2;border-radius:3px;} QSplitter::handle:hover {background:#6dabea;}");
    for(auto *view:{left,right,depth}){
        view->setPreviewTile();view->installEventFilter(this);
        view->setToolTip(QStringLiteral("双击单独放大，再次双击还原。画面等比显示。"));
    }
    connect(depth,&VideoView::imageAvailable,this,[this](bool available){
        if(!available && m_selector->currentIndex()==Depth)m_selector->setCurrentIndex(Auto);
        arrange();
    });
    connect(m_selector,&QComboBox::currentIndexChanged,this,[this](int mode){
        if(mode==Auto || mode==Originals)m_restore=mode;
        arrange();
    });
    arrange();
}
void VideoWorkspace::setStereo(bool stereo){
    if(m_stereo==stereo)return;
    m_stereo=stereo;m_selector->setCurrentIndex(Auto);arrange();
}
bool VideoWorkspace::eventFilter(QObject *object,QEvent *event){
    if(event->type()==QEvent::MouseButtonDblClick && static_cast<QMouseEvent*>(event)->button()==Qt::LeftButton){
        const int target=object==m_left?Left:object==m_right?Right:Depth;
        if(target==Depth && !m_depth->hasImage())return false;
        m_selector->setCurrentIndex(m_selector->currentIndex()==target?m_restore:target);
        return true;
    }
    return QWidget::eventFilter(object,event);
}
void VideoWorkspace::resizeEvent(QResizeEvent *event){QWidget::resizeEvent(event);arrange();}
void VideoWorkspace::arrange(){
    const int mode=m_selector->currentIndex();
    const bool showDepth=m_depth->hasImage()&&(mode==Auto||mode==Depth);
    const bool eyes=mode!=Depth;
    const bool wide=width()>1.65*height();
    const int layoutKey=mode+8*int(m_stereo)+16*int(m_depth->hasImage())+32*int(wide);
    if(layoutKey==m_lastLayout)return;
    m_lastLayout=layoutKey;
    if(auto *model=qobject_cast<QStandardItemModel*>(m_selector->model())){
        model->item(Right)->setEnabled(m_stereo);
        model->item(Depth)->setEnabled(m_depth->hasImage());
        model->item(Left)->setText(m_stereo?QStringLiteral("仅左目"):QStringLiteral("单目"));
    }
    m_eyes->setDirection(showDepth&&wide&&m_stereo?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
    m_split->setOrientation(wide?Qt::Horizontal:Qt::Vertical);
    m_split->widget(0)->setVisible(eyes);
    m_left->setVisible(eyes&&mode!=Right);m_right->setVisible(eyes&&m_stereo&&mode!=Left);
    m_depth->setVisible(showDepth);
    if(showDepth&&eyes){
        const int span=(wide?width():height())-m_split->handleWidth();
        const int raw=wide&&m_stereo?span/3:span*2/5;
        m_split->setSizes({raw,span-raw});
    }
}
