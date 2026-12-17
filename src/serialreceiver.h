#pragma once
#include <QThread>
#include <QMutex>
#include <QJsonObject>
#include <QVector>
#include <QStringList>
#include <atomic>
#include <deque>
#include <functional>
#include "protocols.h"
#include "streamaudit.h"

struct TelemetrySample {
    qint64 deviceUs=0;
    quint64 ticks=0;
    std::array<double,6> values{};
    quint32 epoch=0;
    int channel=-1; // -1: IMU, 0/1: flash edge
    bool rising=false,gap=false;
};
struct SerialSnapshot {
    bool connected=false,replay=false;
    QString port,error,recordError;
    int baud=1000000;
    quint64 bytes=0,imuCount=0,edgeCount=0,statusCount=0,badCrc=0,skipped=0,imuGaps=0,edgeGaps=0,duplicates=0;
    qint64 elapsedMs=0,lastReceiveNs=0;
    qsizetype pending=0;
    double parseMs=0,maxParseMs=0,processingMs=0;
    double readMs=0;
    int lastBatchBytes=0;
    quint32 driverQueued=0,maxDriverQueued=0;
    quint64 driverOverruns=0,plotDropped=0;
    quint64 driverFramingErrors=0,driverParityErrors=0,driverBreaks=0;
    QJsonArray receiveFaults,driverFaults;
    quint64 exposureEdgesDropped=0;
    quint64 imuDuplicates=0,edgeDuplicates=0;
    quint64 attitudeCount=0,infoCount=0,attitudeGaps=0,infoGaps=0,attitudeDuplicates=0,infoDuplicates=0;
    quint64 biasCount=0,gpioDiagCount=0;
    quint64 frameImuQueueDropped=0;
    std::array<quint64,2> risingCount{},fallingCount{};
    std::array<quint64,2> exposureFrames{};
    double imuLossPercent() const {const auto expected=imuCount-imuDuplicates+imuGaps; return expected?100.0*imuGaps/expected:0;}
    qint64 publishedNs=0;
    quint64 connectionId=0;
    quint32 clockEpoch=0;
    qint64 connectedNs=0;
    qint64 clockEpochStartedNs=0;
    QString recordingPath;
    qint64 recordingStoppedNs=0;
    QJsonObject imu,status,attitude,imuInfo,imuBias,gpioDiag;
    QVector<QJsonObject> edges;
};
struct SerialSyncBatch {
    SerialSnapshot snapshot;
    QVector<QJsonObject> edges,imus;
};

// No Qt SerialPort dependency: native Windows serial I/O runs off the GUI
// thread. The GUI polls bounded snapshots instead of receiving 1600 signals/s.
class SerialReceiver final : public QThread {
    Q_OBJECT
public:
    explicit SerialReceiver(QObject *parent=nullptr):QThread(parent) {}
    ~SerialReceiver() override;
    static QVector<QPair<QString,QString>> ports();
    bool begin(const QString &port,int baud,const QString &replayPath={},std::function<qint64()> startFrameCounts={});
    void stop();
    // Clear host history without reopening the port or resetting the device.
    // A new logical scope prevents an in-flight batch restoring old values.
    bool clearHistory();
    SerialSnapshot snapshot() const;
    QVector<TelemetrySample> takePlotSamples();
    SerialSyncBatch takeSyncBatch();
    QJsonObject imuBefore(qint64 monoNs) const;
    QJsonObject imuNearestUtc(qint64 utcUs,quint64 connection,quint32 epoch) const;
    void setRecordingPath(const QString &directory,qint64 boundaryNs=0,bool rawBinary=true);
    bool startTextRecording(const QString &directory,quint64 connection,quint32 epoch,const std::function<qint64()> &startVideo);
    qint64 stopTextRecording(const std::function<qint64()> &stopVideo);
    using RecordObserver=std::function<void(QByteArrayView,const QVector<QJsonObject> &)>;
    void setRecordObserver(RecordObserver observer);
signals:
    void message(const QString &text);
protected:
    void run() override;
private:
    mutable QMutex m_mutex;
    QMutex m_observerMutex;
    RecordObserver m_recordObserver;
    SerialSnapshot m_state;
    QString m_replayPath,m_recordPath;
    std::function<qint64()> m_startFrameCounts;
    qint64 m_recordBoundaryNs=0;
    bool m_recordRawBinary=true;
    std::atomic<bool> m_stop{false};
    using ImuStamp=ImuUtcStamp;
    std::deque<ImuStamp> m_history;
    QVector<TelemetrySample> m_plotSamples;
    QVector<QJsonObject> m_exposureEdges;
    QVector<QJsonObject> m_imuRecords;
};
