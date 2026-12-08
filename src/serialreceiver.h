#pragma once
#include <QThread>
#include <QMutex>
#include <QJsonObject>
#include <QVector>
#include <QStringList>
#include <atomic>
#include <deque>
#include "protocols.h"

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
    quint64 exposureEdgesDropped=0;
    qint64 publishedNs=0;
    quint64 connectionId=0;
    QString recordingPath;
    qint64 recordingStoppedNs=0;
    QJsonObject imu,status;
    QVector<QJsonObject> edges;
};

// No Qt SerialPort dependency: native Windows serial I/O runs off the GUI
// thread. The GUI polls bounded snapshots instead of receiving 1600 signals/s.
class SerialReceiver final : public QThread {
    Q_OBJECT
public:
    explicit SerialReceiver(QObject *parent=nullptr):QThread(parent) {}
    ~SerialReceiver() override;
    static QVector<QPair<QString,QString>> ports();
    bool begin(const QString &port,int baud,const QString &replayPath={});
    void stop();
    SerialSnapshot snapshot() const;
    QVector<TelemetrySample> takePlotSamples();
    QVector<QJsonObject> takeExposureEdges();
    QJsonObject imuBefore(qint64 monoNs) const;
    void setRecordingPath(const QString &directory,qint64 boundaryNs=0);
signals:
    void message(const QString &text);
protected:
    void run() override;
private:
    mutable QMutex m_mutex;
    SerialSnapshot m_state;
    QString m_replayPath,m_recordPath;
    qint64 m_recordBoundaryNs=0;
    std::atomic<bool> m_stop{false};
    struct ImuStamp {
        qint64 receivedNs=0,utcUs=0;
        quint32 epoch=0; int seq=0; bool valid=false,simulated=false;
    };
    std::deque<ImuStamp> m_history;
    QVector<TelemetrySample> m_plotSamples;
    QVector<QJsonObject> m_exposureEdges;
};
