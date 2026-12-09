#pragma once
#include "telemetryplot.h"
#include "protocols.h"

// Two digital STROBE lanes and frame-event markers in ONE selected clock
// domain. Integer timestamps are subtracted before conversion to seconds.
class TimestampTimeline final : public TelemetryPlot {
public:
    explicit TimestampTimeline(QWidget *parent=nullptr);
    void addEdge(const QJsonObject &edge);
    void addFrame(const Protocol::FrameMetadata &frame);
    void addExposureMidpoint(const QJsonObject &comparison);
    void setShowExposureMidpoints(bool enabled) {m_showMidpoints=enabled; update();}
    qsizetype midpointCount() const {return qsizetype(m_midpoints.size());}
    void setHostArrival(bool host);
    void setEpoch2000(bool enabled);
    void clear() override;
    void setPaused(bool paused) override;
    QJsonObject comparison() const;
    QString comparisonText() const;
    QJsonArray latestTimestamps() const;
    QStringList latestTimestampTexts() const;
    bool isHostArrival() const {return m_host;}
    bool hasOrigin() const {return m_haveOrigin;}
    qint64 originUs() const {return m_originUs;}
    QString status() const;
    void setSelectedPair(const QJsonObject &pair);
    void focusSelectedPair() {m_focusSelection=true;setSelectedPair(m_selectedPair);}
    void showLiveArrival() {m_focusSelection=false;followLatest();}
    bool followsSelectedPair() const {return m_focusSelection&&!m_selectedPair.isEmpty();}
    void setPairSelectionHandler(std::function<void(quint64,quint64)> handler) {m_pairSelectionHandler=std::move(handler);}
protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    QString inspectionText(double seconds,double tolerance) const override;
    QString markerDetails(double seconds,const QString &details) const override;
private:
    struct Event {
        qint64 deviceUs=0,hostUs=0,receivedNs=0;
        quint64 sequence=0;
        int channel=-1;
        bool validUtc=false,validSequence=false,rising=false,gap=false,replay=false;
        Protocol::FrameMetadata frame;
    };
    void add(Event event);
    void draw(const Event &event);
    void rebuild();
    QJsonObject compare(const Event &frame) const;
    QString comparisonText(const QJsonObject &comparison) const;
    QString frameTimingDetails(const Event &frame) const;
    std::deque<Event> m_events;
    std::deque<Event> m_frozenEvents;
    struct Midpoint {
        qint64 ns=0,hostNs=0,offsetNs=0,correctedNs=0;
        quint64 sequence=0,session=0,index=0; int channel=0; bool corrected=false;
    };
    std::deque<Midpoint> m_midpoints,m_frozenMidpoints;
    bool m_showMidpoints=true;
    bool m_inspectVideoLane=false;
    bool m_host=false,m_epoch2000=true,m_haveOrigin=false,m_haveEpoch=false;
    quint32 m_epoch=0;
    qint64 m_originUs=0,m_latestReceiveNs=0,m_lastEdgeUs=0,m_lastFrameUs=0;
    quint64 m_invalidEdges=0,m_invalidFrames=0;
    std::array<bool,2> m_unknownUtcLevel{};
    QJsonObject m_selectedPair,m_frozenSelectedPair;
    bool m_focusSelection=true;
    std::function<void(quint64,quint64)> m_pairSelectionHandler;
};
