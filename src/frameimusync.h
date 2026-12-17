#pragma once
#include "protocols.h"
#include <deque>

// Groups original IMU samples in (previous video UTC, current video UTC].
// Device UTC defines membership; host time is used only for the wait deadline.
class FrameImuSync {
public:
    explicit FrameImuSync(int sampleCapacity=6400,int frameCapacity=256,qint64 waitNs=2000000000LL);
    void context(quint64 connection,quint32 epoch,quint64 cameraSession);
    void setClockConfirmed(bool confirmed) {m_clockConfirmed=confirmed;}
    void imu(const QJsonObject &record);
    void frame(const Protocol::FrameMetadata &metadata,bool epoch2000);
    void advance(qint64 nowNs,bool force=false);
    void noteInputLoss(quint64 count);
    QVector<QJsonObject> takeGroups();
    QJsonObject summary() const;
private:
    struct Sample {QJsonObject record;qint64 utc=0;quint16 sequence=0;};
    struct Pending {QJsonObject frame;qint64 start=0,end=0,host=0;QString issue;};
    void clearTimeline();
    void flush(const QString &reason);
    void finish(const Pending &frame,const QString &forcedReason={});
    int m_sampleCapacity,m_frameCapacity;
    qint64 m_waitNs;
    bool m_haveContext=false,m_clockConfirmed=false,m_haveFrame=false;
    bool m_previousSequenceValid=false;
    quint64 m_connection=0,m_cameraSession=0,m_groups=0,m_complete=0,m_dataComplete=0;
    quint64 m_duplicates=0,m_rejected=0,m_sampleEvictions=0,m_groupDrops=0,m_inputDrops=0;
    quint32 m_epoch=0,m_previousSequence=0;
    qint64 m_previousUtc=0,m_watermark=0;
    std::deque<Sample> m_samples;
    std::deque<Pending> m_pending;
    QVector<QJsonObject> m_ready;
};
