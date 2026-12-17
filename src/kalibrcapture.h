#pragma once
#include "protocols.h"
#include <QSize>
#include <QString>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

// The acquisition callbacks only enqueue owned samples. Disk writes, image
// decoding and dataset inspection never run on either acquisition thread.
class KalibrCapture final {
public:
    ~KalibrCapture();
    bool start(const QString &directory,QJsonObject manifest,QString *error);
    void frame(const QByteArray &jpeg,const Protocol::FrameMetadata &metadata);
    void serial(QByteArrayView bytes,const QVector<QJsonObject> &records);
    void stop(const QJsonObject &transport={},const QString &reason={});
    void wait();
    bool running() const {return m_running.load();}
    bool accepting() const {return m_accept.load();}
    QJsonObject status() const;
private:
    struct Packet {QByteArray bytes;QVector<QJsonObject> records;Protocol::FrameMetadata frame;bool image=false;quint64 cost=0;};
    void enqueue(Packet packet);
    void run();
    mutable std::mutex m_mutex;
    std::condition_variable m_ready;
    std::deque<Packet> m_queue;
    std::thread m_thread;
    std::atomic<bool> m_running{false},m_accept{false};
    quint64 m_queuedBytes=0,m_peakBytes=0,m_dropped=0,m_images=0,m_records=0;
    qint64 m_startNs=0,m_endNs=0;
    QString m_directory,m_error,m_stopReason;
    QJsonObject m_manifest,m_transport;
};

// Read-only inspection unless prepare=true. Exports to a fresh dataset/
// directory only after measurement/transport checks and explicit confirmations.
// Raw data stays in diagnostics/; bagcreater sees only cam0/, cam1/, imu0.csv.
namespace KalibrDataset {
QJsonObject process(const QString &directory,bool prepare=false);
}
