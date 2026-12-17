#pragma once
#include "protocols.h"
#include <QSize>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

// Receives the original compressed samples, independently of preview decoding
// and the bounded GUI history. No file I/O happens in submit().
class VideoRecorder final {
public:
    struct Options {
        QString directory;
        QSize size;
        double nominalFps=60;
        bool epoch2000=true;
        bool recordVideo=true;
        qint64 startNs=0;
        qint64 segmentBytes=1024LL*1024*1024;
        qint64 queueBytes=128LL*1024*1024;
    };
    struct State {
        bool active=false,finalizing=false,videoEnabled=true;
        QString directory,error;
        quint64 received=0,written=0,indexed=0,dropped=0,sequenceMissing=0,duplicates=0;
        qint64 queuedBytes=0,writtenBytes=0,startNs=0,endNs=0;
        qint64 peakQueuedBytes=0;
        double maxWriteMs=0,maxSegmentCloseMs=0;
        int segments=0;
        QJsonObject json() const;
    };
    ~VideoRecorder();
    bool start(const Options &options,QString *error=nullptr);
    void submit(const QByteArray &jpeg,const Protocol::FrameMetadata &metadata);
    void stop(qint64 endNs=0);
    State state() const;
private:
    struct Sample {QByteArray jpeg;Protocol::FrameMetadata metadata;qint64 queueCost=0;};
    void run(Options options);
    mutable std::mutex m_mutex;
    std::condition_variable m_ready;
    std::thread m_worker;
    std::deque<Sample> m_queue;
    std::map<qint64,quint64> m_receivedSeconds;
    State m_state;
    Options m_options;
    bool m_accept=false,m_finish=false;
};
