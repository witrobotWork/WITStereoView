#pragma once
#include "streamaudit.h"
#include <map>
#include <QSet>
bool writeSyncVerificationReport(const QString &jsonPath,const QJsonObject &report,QString *error=nullptr);

// A separately started customer verification segment. Uses received frame and
// settled cycle records, never graph state or a fitted timestamp correction.
class SyncVerification {
public:
    static constexpr qint64 toleranceNs=500000;
    void begin(qint64 hostNs,quint64 session,quint64 connection,quint32 epoch,const QJsonObject &transport);
    void counterReadout(const QJsonObject &readout);
    void end(qint64 hostNs);
    void interrupt(qint64 hostNs,const QString &reason);
    void frame(const Protocol::FrameMetadata &metadata,bool epoch2000=true);
    void edge(const QJsonObject &record);
    void setExposureTimeouts(const std::array<qint64,2> &timeouts) {m_exposureTimeoutNs=timeouts;}
    void cycle(const QJsonObject &row);
    void transport(const QJsonObject &counters,qint64 hostNs=0);
    void faults(const QJsonArray &decoderFaults,const QJsonArray &driverFaults);
    void advance(qint64 hostNs);
    bool started() const {return m_startNs>0;}
    bool active() const {return started()&&!m_endNs;}
    bool settling() const {return m_endNs&&!m_done;}
    QJsonObject summary(qint64 hostNs) const;
private:
    qint64 m_startNs=0,m_endNs=0;
    quint64 m_session=0,m_connection=0;
    quint32 m_epoch=0;
    bool m_done=false;
    QString m_interruptReason;
    SequenceAudit m_video;
    quint64 m_badFrames=0,m_badUtc=0,m_pairCount=0,m_exceeded=0,m_pairErrors=0;
    qint64 m_currentNs=0,m_maxNs=0;
    long double m_absoluteSumNs=0;
    std::array<quint64,2> m_one{},m_zero{},m_multiple{},m_bad{},m_unverified{};
    QJsonObject m_transportStart,m_transportDelta,m_latestPair;
    QJsonObject m_counterStart,m_counterLatest,m_counterEnd,m_firstVideo,m_lastVideo;
    std::array<quint64,2> m_boundaryCycles{};
    std::map<quint64,std::array<QJsonObject,2>> m_pending;
    struct CoverageFrame {quint64 index=0; qint64 host=0,utc=0; unsigned channels=0;};
    std::deque<CoverageFrame> m_coverageFrames;
    std::array<qint64,2> m_firstCycleUs{},m_lastCycleEndUs{},m_lastEdgeNs{};
    std::array<qint64,2> m_exposureTimeoutNs{1000000000LL,1000000000LL};
    std::array<quint64,2> m_rising{},m_falling{},m_orphanByChannel{};
    std::array<bool,2> m_signalTimeout{};
    quint64 m_evaluated=0,m_covered=0,m_orphanVideo=0,m_boundaryFrames=0,m_unverifiableVideo=0;
    qint64 m_lastFaultNs=0,m_lastVideoNs=0,m_lastPairedNs=0,m_observedNs=0;
    QJsonArray m_faultHistory;
    QSet<QString> m_faultKeys;
    QStringList m_faultKeyOrder;
    quint64 m_historyDropped=0;
};
