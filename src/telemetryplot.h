#pragma once
#include <QWidget>
#include <QStringList>
#include <array>
#include <deque>
#include <functional>

class TelemetryPlot : public QWidget {
public:
    TelemetryPlot(QString title,QString unit,QStringList names,bool steps=false,QWidget *parent=nullptr);
    void append(double seconds,const std::array<double,3> &values,bool gap=false);
    virtual void clear();
    void setWindow(double seconds);
    virtual void setPaused(bool paused);
    void followLatest();
    void showTime(double seconds) {m_followLatest=false;m_viewEnd=seconds+m_window*.5;update();}
    void setKeepFollowingOnZoom(bool enabled) {m_keepFollowingOnZoom=enabled;}
    void setInspectionHandler(std::function<void(const QString &)> handler) {m_inspectionHandler=std::move(handler);}
    double timeWindow() const {return m_window;}
    double viewStart() const;
    bool followsLatest() const {return m_followLatest;}
    bool isPaused() const {return m_paused;}
    qsizetype sampleCount() const {return qsizetype(m_points.size());}
    void setTimestampAxis(qint64 originUs,bool deviceUtc);
    void setFrameLegend(const QString &legend) {m_frameLegend=legend;}
    void setPlotTitle(const QString &title) {m_title=title;update();}
    void setArrivalEvents(bool enabled) {m_arrivalEvents=enabled;update();}
    void appendFrameMarker(double seconds,quint64 sequence,bool sequenceValid,const QString &details);
    qsizetype markerCount() const {return qsizetype(m_markers.size());}
protected:
    QRectF plotArea() const;
    bool event(QEvent *event) override;
    virtual QString inspectionText(double seconds,double tolerance) const;
    virtual QString markerDetails(double, const QString &details) const {return details;}
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
private:
    struct Point {double time; std::array<double,3> values; bool gap;};
    struct Marker {double time; quint64 sequence; bool valid; QString details;};
    QString m_title,m_unit;
    QStringList m_names;
    std::deque<Point> m_points,m_frozen;
    std::deque<Marker> m_markers,m_frozenMarkers;
    bool m_timestampAxis=false,m_deviceUtc=true;
    qint64 m_timestampOriginUs=0;
    QString m_frameLegend;
    const std::deque<Point> &displayPoints() const {return m_paused?m_frozen:m_points;}
    double viewEnd() const;
    double boundedEnd(double end) const;
    double m_window=5;
    bool m_steps=false,m_paused=false;
    bool m_arrivalEvents=false;
    bool m_followLatest=true,m_dragging=false;
    bool m_keepFollowingOnZoom=false;
    std::function<void(const QString &)> m_inspectionHandler;
    double m_viewEnd=0,m_dragEnd=0,m_dragX=0;
};
