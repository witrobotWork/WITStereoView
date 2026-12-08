#pragma once
#include "protocols.h"
#include <deque>
#include <array>

// Measures timestamp PHASE against observed STROBE intervals. Neither a
// periodic phase match nor host arrival order proves same-frame association.
namespace Exposure {
class Analyzer {
public:
    explicit Analyzer(int statisticsCapacity=6000):m_statisticsCapacity(statisticsCapacity) {}
    void reset();
    void edge(const QJsonObject &record);
    void frame(const Protocol::FrameMetadata &metadata,bool epoch2000=true);
    void advance(qint64 hostNs,bool finish=false);
    QVector<QJsonObject> takeResults();
    QJsonObject summary() const;
    static QString relationText(const QString &relation);
private:
    struct Pending {Protocol::FrameMetadata frame; bool epoch2000; quint64 generation;};
    QJsonObject compare(const Pending &frame,int channel) const;
    void publish(QJsonObject result);
    std::array<std::deque<QJsonObject>,2> m_edges;
    std::deque<Pending> m_pending;
    QVector<QJsonObject> m_results;
    std::array<std::deque<double>,2> m_riseOffsets,m_fallOffsets,m_widths,m_midpointOffsets;
    QJsonObject m_counts;
    quint64 m_generation=0,m_frames=0,m_edgeCount=0,m_resultCount=0,m_resets=0,m_pendingDrops=0;
    quint64 m_frameSequenceMissing=0,m_frameDuplicates=0,m_frameBackwards=0,m_frameSession=0;
    quint32 m_lastFrameSequence=0;
    bool m_haveFrameSequence=false;
    qint64 m_epoch=-1;
    int m_statisticsCapacity;
};
// Offline analysis uses the two host-monotonic timelines from one Qt session.
// It never substitutes replay-read time for recorded host arrival times.
QJsonObject analyzeSession(const QString &directory);
}
