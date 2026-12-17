#pragma once
#include <QObject>
#include <QSize>
#include <QList>
#include <QByteArray>
#include <QString>
#include <QVideoFrame>
#include <QMutex>
#include <QElapsedTimer>
#include <atomic>
#include <memory>
#include <functional>
#include <QThread>
#include <QJsonArray>
#include "uvccontrols.h"
#include "protocols.h"
#include "previewdecoder.h"
#include "videorecorder.h"
#include "streamaudit.h"

class VideoFormat {
public:
    QSize size;
    double minFps=0,maxFps=0;
    QString pixelName;
    int capability=-1;
    double targetFps=60.0;
    bool isNull() const { return capability<0; }
    QSize resolution() const { return size; }
    double minFrameRate() const { return minFps; }
    double maxFrameRate() const { return maxFps; }
    QString pixelFormat() const { return pixelName; }
};
class VideoDevice {
public:
    QByteArray deviceId;
    QString name;
    bool isNull() const { return deviceId.isEmpty(); }
    QByteArray id() const { return deviceId; }
    QString description() const { return name; }
    QList<VideoFormat> videoFormats(QString *error=nullptr) const;
};

// Keep one native sample; count input frames before the slower display/decode.
class Capture final : public QObject {
    Q_OBJECT
public:
    // Explicit dependency injection for delayed/failing driver regression checks.
    // Normal application construction leaves both hooks empty.
    struct DriverHooks {std::function<bool(Capture &)> open; std::function<void()> close;};
    explicit Capture(QObject *parent=nullptr);
    explicit Capture(DriverHooks hooks,QObject *parent=nullptr);
    ~Capture() override;
    static QList<VideoDevice> devices();
    void open(const VideoDevice &device,const VideoFormat &format);
    void close();
    bool busy() const {return m_busy.load();}
    void refreshProperties();
    void setProperty(UvcProperty property,long value,bool automatic);
    void applyProperties(const QJsonArray &properties);
    void showPropertyPages(quintptr parent);
    bool running() const;
    QVideoFrame latest(quint64 *serial=nullptr,Protocol::FrameMetadata *metadata=nullptr,QSize *nativeSize=nullptr) const;
    void setDepthPreview(bool enabled){m_decoder.setDepthPreview(enabled);}
    void setPreviewEnabled(bool enabled) {m_decoder.setEnabled(enabled);}
    double decodeMs() const {return m_decoder.decodeMs();}
    QString previewError() const {return m_decoder.error();}
    QVector<Protocol::FrameMetadata> takeMetadata();
    quint64 metadataDrops() const {return m_metadataDrops.load();}
    quint64 count() const { return m_count.load(); }
    quint64 sessionId() const {return m_captureSession.load();}
    qint64 startedNs() const {return m_startedNs.load();}
    quint64 invalidFrames() const { return m_invalidFrames.load(); }
    QJsonObject health(bool serialConnection=false) const;
    qint64 beginSerialFrameCounts();
    QJsonObject receiveDiagnostics(qint64 firstNs=0,qint64 lastNs=0) const;
    qint64 elapsed() const {const auto start=m_startedNs.load(); return start?(Protocol::monotonicNs()-start)/1000000:0;}
    void receive(const char *data,int bytes,qint64 mediaTime100ns=-1,quint64 sourceGeneration=0);
    QByteArray latestOriginal(Protocol::FrameMetadata *metadata=nullptr,int *actualBytes=nullptr) const;
    VideoRecorder &recorder() {return m_recorder;}
    qint64 startTextRecording(VideoRecorder::Options options,quint64 session,QString *error);
    qint64 stopTextRecording();
    qint64 lastReceiveNs() const {return m_lastReceivedNs.load();}
    using OriginalObserver=std::function<void(const QByteArray &,const Protocol::FrameMetadata &)>;
    void setOriginalObserver(OriginalObserver observer);
signals:
    void error(const QString &message);
    void configured(const QString &message);
    void progress(const QString &stage);
    void opened();
    void stopped();
    void firstFrame();
    void sampleRejected(quint64 count,quint64 bytes);
    void controlsReady(const QVector<UvcProperty> &properties);
private:
    bool openNative(const VideoDevice &device,const VideoFormat &format,quint64 generation,QString &error);
    bool closeNative();
    void post(quint64 generation,std::function<void()> callback);
    void stage(quint64 generation,const QString &message);
    struct Impl;
    std::unique_ptr<Impl> d;
    DriverHooks m_hooks;
    QThread m_nativeThread;
    QObject *m_nativeWorker=nullptr;
    std::atomic<quint64> m_generation{0},m_streamGeneration{0};
    std::atomic<bool> m_busy{false};
    mutable QMutex m_mutex;
    QMutex m_receiveMutex;
    OriginalObserver m_originalObserver;
    QVector<Protocol::FrameMetadata> m_metadataQueue;
    SequenceAudit m_sequenceAudit;
    SequenceAudit m_serialSequenceAudit;
    quint64 m_validSamples=0;
    quint64 m_serialValidSamples=0;
    struct RejectedSample {QByteArray bytes;Protocol::FrameMetadata metadata;int actualBytes=0;};
    QVector<RejectedSample> m_rejectedSamples;
    QByteArray m_latestOriginal;
    Protocol::FrameMetadata m_latestOriginalMetadata;
    int m_latestOriginalBytes=0;
    QJsonObject m_lastStopResult;
    std::atomic<quint64> m_metadataDrops{0};
    std::atomic<quint64> m_captureSession{0};
    PreviewDecoder m_decoder;
    VideoRecorder m_recorder;
    std::atomic<quint64> m_count{0};
    std::atomic<quint64> m_invalidFrames{0};
    std::atomic<bool> m_accept{false};
    std::atomic<qint64> m_startedNs{0};
    std::atomic<qint64> m_lastReceivedNs{0};
};
