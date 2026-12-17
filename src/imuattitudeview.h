#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QPointF>
#include <array>

// Firmware Hamilton q_WB (wxyz). No PC-side attitude estimation or axis remap.
class ImuAttitudeView final : public QWidget {
    Q_OBJECT
public:
    explicit ImuAttitudeView(QWidget *parent=nullptr);
    void setAttitude(const QJsonObject &sample,const QString &source,bool fresh);
    void clear();
    void resetView();
    void setAxesVisible(bool visible) {m_axes=visible;update();}
    QJsonObject report() const;
    static bool decode(const QJsonObject &sample,std::array<double,4> &q);
    static std::array<double,3> rotate(const std::array<double,4> &q,const std::array<double,3> &v);
    static std::array<double,3> euler(const std::array<double,4> &q);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
private:
    std::array<double,3> camera(const std::array<double,3> &v) const;
    QJsonObject m_sample;
    std::array<double,4> m_q{1,0,0,0};
    QString m_source,m_state;
    bool m_valid=false,m_havePose=false,m_axes=true,m_dragging=false;
    QPointF m_drag;
    double m_yaw=-35,m_pitch=25,m_zoom=1;
};
