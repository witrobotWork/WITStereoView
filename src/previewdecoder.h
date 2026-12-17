#pragma once
#include "protocols.h"
#include <QImage>
#include <QVideoFrame>
#include <condition_variable>
#include <mutex>
#include <thread>

// One pending compressed frame, one completed image. Capture never waits for
// JPEG decompression, and latest() never decompresses on the UI thread.
class PreviewDecoder final {
public:
    PreviewDecoder();
    ~PreviewDecoder();
    void submit(QByteArray bytes,const Protocol::FrameMetadata &metadata,
                QString pixel="MJPG",int width=0,int height=0,int stride=0,bool bottomUp=false);
    void setEnabled(bool enabled);
    void setDepthPreview(bool enabled);
    void clear();
    QVideoFrame latest(quint64 *serial=nullptr,Protocol::FrameMetadata *metadata=nullptr,QSize *nativeSize=nullptr) const;
    double decodeMs() const;
    QString error() const;
    QJsonObject health() const;
    QJsonArray rejectedSamples() const;
private:
    void run();
    struct Input {
        QByteArray bytes; Protocol::FrameMetadata metadata;
        QString pixel; int width=0,height=0,stride=0; bool bottomUp=false;
    };
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::thread m_worker;
    Input m_pending;
    QImage m_image;
    QSize m_nativeSize;
    Protocol::FrameMetadata m_metadata;
    bool m_stop=false,m_enabled=true,m_dirty=false,m_depthPreview=false;
    quint64 m_generation=0;
    quint64 m_decoded=0,m_decodeErrors=0,m_replaced=0;
    double m_decodeMs=0;
    QString m_error;
    struct RejectedSample {QByteArray bytes;Protocol::FrameMetadata metadata;QString error;qsizetype actualBytes=0;};
    QVector<RejectedSample> m_rejectedSamples;
};
