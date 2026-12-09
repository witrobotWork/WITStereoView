#pragma once
#include "protocols.h"
#include <QImage>
#include <QVideoFrame>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <functional>

// One pending compressed frame, one completed image. Capture never waits for
// JPEG decompression, and latest() never decompresses on the UI thread.
class PreviewDecoder final {
public:
    explicit PreviewDecoder(std::function<void()> firstImage={});
    ~PreviewDecoder();
    void submit(QByteArray bytes,const Protocol::FrameMetadata &metadata,
                QString pixel="MJPG",int width=0,int height=0,int stride=0,bool bottomUp=false);
    void setEnabled(bool enabled);
    void clear();
    QVideoFrame latest(quint64 *serial=nullptr,Protocol::FrameMetadata *metadata=nullptr) const;
    double decodeMs() const;
    QString error() const;
    QJsonObject health() const;
    QJsonArray rejectedSamples() const;
    struct StripeEvidence {
        QByteArray jpeg;
        QSize size;
        quint64 session=0,index=0;
    };
    StripeEvidence lastStripeEvidence() const;
private:
    void run();
    struct Input {
        QByteArray bytes; Protocol::FrameMetadata metadata;
        QString pixel; int width=0,height=0,stride=0; bool bottomUp=false;
    };
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    const std::function<void()> m_firstImage;
    std::thread m_worker;
    Input m_pending;
    QImage m_image;
    Protocol::FrameMetadata m_metadata;
    bool m_stop=false,m_enabled=true,m_dirty=false;
    quint64 m_generation=0;
    quint64 m_decoded=0,m_decodeErrors=0,m_replaced=0,m_stripeRejections=0;
    qint64 m_stripedSinceNs=0;
    int m_stripedEyes=0;
    double m_decodeMs=0;
    QString m_error;
    struct RejectedSample {QByteArray bytes;Protocol::FrameMetadata metadata;QString error;qsizetype actualBytes=0;int stripedEyes=0;};
    QVector<RejectedSample> m_rejectedSamples;
    StripeEvidence m_lastStripeEvidence;
};
