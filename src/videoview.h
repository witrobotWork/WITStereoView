#pragma once
#include <QWidget>
#include <QVideoFrame>

class VideoView final : public QWidget {
public:
    explicit VideoView(const QString &label, QWidget *parent=nullptr);
    void setFrame(const QVideoFrame &frame, int part, bool swapped, bool grid);
    void clear();
    void setTitle(const QString &title) { m_label=title; update(); }
    void setPlaceholder(const QString &text) {m_placeholder=text;update();}
    void setFrameInfo(const QString &info) { m_frameInfo=info; }
    void setFps(double fps) {m_fps=fps;update();}
    double fps() const {return m_fps;}
protected:
    void paintEvent(QPaintEvent *) override;
private:
    QVideoFrame m_frame;
    QImage m_image;
    QString m_label,m_frameInfo;
    QString m_placeholder=QStringLiteral("等待相机图像\n连接设备后开始预览");
    int m_part=-1;
    double m_fps=-1;
    bool m_swapped=false, m_grid=false;
};
