#pragma once
#include "protocols.h"
#include <deque>
#include <QStringList>

// Counts are independent of preview, drawing and recording. The source span is
// inferred from sequence numbers; it is not USB packet telemetry.
struct SequenceAudit {
    quint64 received=0,unique=0,missing=0,duplicates=0,backwards=0,withoutSequence=0;
    quint64 scope=0; quint32 last=0; bool have=false;
    void observe(bool valid,quint32 sequence,quint64 session);
    QJsonObject json() const;
};

// Host display scope only. The GD32 wire counters remain untouched.
class CaptureExposureCounts {
public:
    void context(quint64 camera,qint64 startedNs,quint64 connection,double expectedFps=0);
    void observe(const QJsonObject &status,quint64 connection,bool beforeFirstVideo=false);
    QJsonObject json() const;
    void clear() {*this=CaptureExposureCounts{};}
private:
    struct Status {QJsonObject value;quint64 connection=0;};
    std::deque<Status> m_history;
    quint64 m_camera=0,m_connection=0;
    qint64 m_startNs=0,m_baselineNs=0,m_lastNs=0,m_uptime=-1;
    std::array<quint32,2> m_baseline{},m_previous{};
    std::array<quint64,2> m_counts{};
    bool m_ready=false,m_lateBaseline=false,m_reset=false;
    double m_expectedFps=0;
    std::array<bool,2> m_initialIncrementSeen{};
    std::array<quint64,2> m_startupExcluded{};
    QJsonArray m_startupEvidence;
};

// A rejected/incomplete frame never replaces the last completed display value.
// A new capture session invalidates the old value even if its first frame is bad.
struct LatestValidFrame {
    Protocol::FrameMetadata value;
    quint64 session=0,lastIndex=0; bool haveSession=false,available=false;
    void observe(const Protocol::FrameMetadata &frame);
    void clear() {*this={};}
};
QStringList completeTimestampTexts(const LatestValidFrame &frame,const QJsonArray &cycles,bool epoch2000=true);
struct TimestampDisplayRow {QString label,utc;};
using TimestampDisplayRows=std::array<TimestampDisplayRow,8>;
TimestampDisplayRows alignedTimestampRows(const LatestValidFrame &frame,const QJsonObject &imu,const QJsonArray &cycles,bool epoch2000=true);
// Camera/exposure evidence remains usable independently of IMU availability.
bool timestampPairCurrent(const QJsonObject &pair,quint64 camera,quint64 connection,quint32 epoch,
                          qint64 nowNs,qint64 maxAgeNs=3500000000LL);

struct ImuUtcStamp {
    qint64 receivedNs=0,utcUs=0;
    quint32 epoch=0; int seq=0; bool valid=false,simulated=false;
};
QJsonObject nearestImuUtc(const std::deque<ImuUtcStamp> &history,qint64 targetUs,quint32 epoch,qint64 toleranceUs=2000);

// Use the first complete video frame to anchor both exposure channels.
class VideoFirstStrobe {
public:
    void context(quint64 camera,quint64 connection,quint32 epoch,qint64 scopeStartNs=0,bool sharedUtc=false,bool epoch2000=true);
    void frame(const Protocol::FrameMetadata &sample);
    bool edge(const QJsonObject &sample);
    void discardFrameHistoryBefore(qint64 serialReceivedNs);
    bool ready() const {return m_startNs>0;}
    qint64 startNs() const {return m_startNs;}
    bool matches(quint64 camera,quint64 connection,quint32 epoch) const;
    QJsonObject summary() const;
    QJsonArray takeIssues();
private:
    struct Frame {qint64 ns,utc;bool valid;};
    struct Channel {
        quint64 rising=0,falling=0,pairs=0,duplicates=0,invalid=0,ticks=0;
        quint16 seq=0;
        qint64 lastUtc=0,riseUtc=0;
        bool have=false,lastRising=false,pendingRise=false,completePulse=false,firstFrameCycle=false;
    };
    void countFrame(Frame sample);
    bool countWindowEdge(const QJsonObject &sample);
    void countEdge(const QJsonObject &sample);
    void issue(const QString &kind,const QJsonObject &sample);
    quint64 m_camera=0,m_connection=0,m_parsed=0,m_complete=0,m_eventIndex=0,m_queueDrops=0;
    quint32 m_epoch=0;
    qint64 m_scopeStartNs=0,m_startNs=0,m_startUtc=0;
    bool m_sharedUtc=false,m_epoch2000=true;
    std::array<Channel,2> m_channels;
    std::deque<Frame> m_frames;
    std::deque<QJsonObject> m_recentEdges;
    QJsonArray m_issues;
};

// Audits complete rise/fall/next-rise intervals against original frame UTC.
// All histories have fixed limits. Nothing here depends on the graph window.
class CycleAudit {
public:
    void beginRecordingWindow(qint64 startNs,quint64 cameraSession,quint32 serialEpoch,const CycleAudit &live);
    void edge(const QJsonObject &edge);
    void frame(const Protocol::FrameMetadata &frame,bool epoch2000);
    void advance(qint64 now,bool finish=false);
    QJsonObject summary() const;
    QJsonArray latestCompleteCycles() const;
    QJsonObject latestSharedFrame() const;
    QJsonObject sharedFrame(quint64 session,quint64 index) const;
    QVector<QJsonObject> takeRows();
private:
    struct Edge {qint64 utc=0,host=0; quint64 ticks=0,connection=0; quint32 epoch=0,uart=0,overruns=0; quint16 seq=0; bool rise=false,valid=false,simulated=false;};
    struct Cycle {Edge rise,fall,next; quint64 id=0; bool scopeInvalid=false;};
    struct Frame {qint64 utc=0,host=0; quint64 index=0,session=0; quint32 seq=0; bool valid=false,sequenceValid=false,sampleValid=true; unsigned matched=0;};
    struct Channel {
        std::deque<Edge> edges; std::deque<Cycle> pending;
        quint64 rising=0,falling=0,complete=0,invalid=0,one=0,zero=0,multiple=0,badVideo=0,unverified=0,boundary=0;
        QJsonObject latest,latestComplete;
    };
    std::array<Channel,2> m_channels;
    std::array<std::deque<QJsonObject>,2> m_matched;
    std::deque<Frame> m_frames;
    std::deque<Frame> m_preSaveFrames;
    QVector<QJsonObject> m_rows;
    quint64 m_framesReceived=0,m_unmatchedFrames=0,m_queueDrops=0,m_rowDrops=0;
    quint64 m_connection=0;quint32 m_epoch=0;bool m_haveScope=false;
    qint64 m_saveStartNs=0;
    quint64 m_saveCameraSession=0;
    quint32 m_saveSerialEpoch=0;
};
