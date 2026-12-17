#pragma once
#include <QWidget>
#include <QVideoFrame>

class QSplitter;
class QBoxLayout;
class QComboBox;

class VideoView final : public QWidget {
    Q_OBJECT
public:
    explicit VideoView(const QString &label, QWidget *parent=nullptr);
    void setFrame(const QVideoFrame &frame, int part, bool swapped, bool grid);
    void setImage(const QImage &image){
        const bool first=m_image.isNull();
        m_inspection=true;m_frame={};m_image=image;m_part=-1;m_swapped=false;m_grid=false;m_newImage=true;
        if(first&&!m_image.isNull())emit imageAvailable(true);
        update();
    }
    void setEpipolar(bool enabled){m_epipolar=enabled;update();}
    void setPreviewTile(){m_tile=true;setMinimumSize(152,102);}
    bool hasImage() const {return !m_image.isNull();}
    int paintedFrames() const {return m_paintedFrames;}
    void clear();
    void setTitle(const QString &title) { m_label=title; update(); }
    void setPlaceholder(const QString &text) {m_placeholder=text;update();}
    void setFrameInfo(const QString &info) { if(m_frameInfo!=info) {m_frameInfo=info;update();} }
    void setReferenceSize(QSize size);
    void setCompactPlaceholder(bool compact);
    void setCompactHeader(bool compact) {m_compactHeader=compact;update();}
    void setInspectionZoom(qreal zoom, QPointF center) { m_zoom=zoom; m_zoomCenter=center; update(); }
    QRectF sourceRect() const;
    QRectF imageRect() const;
    QRectF viewportRect() const;
    static constexpr int horizontalInset=10;
    static constexpr int headerHeight=86;
    static constexpr int footerHeight=32;
    void setFps(double fps) {m_fps=fps;update();}
    double fps() const {return m_fps;}
signals:
    void imageAvailable(bool available);
protected:
    void paintEvent(QPaintEvent *) override;
private:
    QVideoFrame m_frame;
    QImage m_image;
    QSize m_referenceSize{1920,1080};
    QString m_label,m_frameInfo;
    QString m_placeholder=QStringLiteral("等待相机图像\n连接设备后开始预览");
    int m_part=-1;
    double m_fps=-1;
    bool m_swapped=false, m_grid=false;
    bool m_newImage=false,m_inspection=false,m_tile=false,m_epipolar=false;
    int m_paintedFrames=0;
    bool m_compactPlaceholder=false;
    bool m_compactHeader=false;
    qreal m_zoom=1.;
    QPointF m_zoomCenter{.5,.5};
};

// The preview only reserves space for a depth image once it exists.
class VideoWorkspace final : public QWidget {
public:
    enum Mode { Auto, Originals, Left, Right, Depth };
    VideoWorkspace(VideoView *left,VideoView *right,VideoView *depth);
    void setStereo(bool stereo);
    QComboBox *selector() const {return m_selector;}
protected:
    bool eventFilter(QObject *object,QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
private:
    void arrange();
    VideoView *m_left,*m_right,*m_depth;
    QComboBox *m_selector;
    QBoxLayout *m_eyes;
    QSplitter *m_split;
    bool m_stereo=true;
    int m_restore=Auto;
    int m_lastLayout=-1;
};
