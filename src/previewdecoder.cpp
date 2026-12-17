#include "previewdecoder.h"
#include "jpegdecode.h"
#include <chrono>
#include <cstring>

PreviewDecoder::PreviewDecoder() {
    // Start only after ALL members (including stop/enabled/generation) exist.
    // A thread member initializer can otherwise race later member initializers.
    m_worker=std::thread([this]{run();});
}
PreviewDecoder::~PreviewDecoder() {
    {std::lock_guard lock(m_mutex); m_stop=true;}
    m_wake.notify_one(); m_worker.join();
}
void PreviewDecoder::submit(QByteArray bytes,const Protocol::FrameMetadata &metadata,
                            QString pixel,int width,int height,int stride,bool bottomUp) {
    {std::lock_guard lock(m_mutex);
        if(m_dirty) ++m_replaced;
        m_pending={std::move(bytes),metadata,std::move(pixel),width,height,stride,bottomUp}; m_dirty=true;}
    m_wake.notify_one();
}
void PreviewDecoder::setEnabled(bool enabled) {
    {std::lock_guard lock(m_mutex); m_enabled=enabled;} m_wake.notify_one();
}
void PreviewDecoder::setDepthPreview(bool enabled) {
    std::lock_guard lock(m_mutex);
    if(m_depthPreview==enabled)return;
    // Do not expose a reduced image to calibration or normal preview on tab switch.
    m_depthPreview=enabled;++m_generation;
    m_image={};m_nativeSize={};m_metadata={};
}
void PreviewDecoder::clear() {
    std::lock_guard lock(m_mutex); ++m_generation; m_dirty=false;
    m_pending={}; m_image={};m_nativeSize={}; m_metadata={}; m_decodeMs=0; m_error.clear();
    m_decoded=m_decodeErrors=m_replaced=0;
    m_rejectedSamples.clear();
}
QVideoFrame PreviewDecoder::latest(quint64 *serial,Protocol::FrameMetadata *metadata,QSize *nativeSize) const {
    QImage image;
    {std::lock_guard lock(m_mutex); image=m_image; if(serial) *serial=m_metadata.localIndex; if(metadata) *metadata=m_metadata; if(nativeSize)*nativeSize=m_nativeSize;}
    return image.isNull()?QVideoFrame():QVideoFrame(image);
}
double PreviewDecoder::decodeMs() const {std::lock_guard lock(m_mutex); return m_decodeMs;}
QString PreviewDecoder::error() const {std::lock_guard lock(m_mutex); return m_error;}
QJsonObject PreviewDecoder::health() const {
    std::lock_guard lock(m_mutex);
    return {{"decoded",qint64(m_decoded)},{"decode_errors",qint64(m_decodeErrors)},
        {"preview_replacements",qint64(m_replaced)},{"enabled",m_enabled},{"latest_decoded_receive_index",qint64(m_metadata.localIndex)},
        {"last_decode_error",m_error},{"retained_decode_failures",m_rejectedSamples.size()}};
}
QJsonArray PreviewDecoder::rejectedSamples() const {
    QVector<RejectedSample> samples;
    {std::lock_guard lock(m_mutex);samples=m_rejectedSamples;}
    QJsonArray rows;
    for(const auto &sample:samples) {
        auto row=sample.metadata.json();row["decode_error"]=sample.error;
        row["raw_hex"]=QString::fromLatin1(sample.bytes.toHex());row["sample_bytes"]=sample.actualBytes;
        row["raw_complete"]=sample.actualBytes==sample.bytes.size();rows.append(row);
    }
    return rows;
}
void PreviewDecoder::run() {
    using Clock=std::chrono::steady_clock;
    auto next=Clock::now();
    std::unique_lock lock(m_mutex);
    while(!m_stop) {
        m_wake.wait(lock,[this]{return m_stop||(m_enabled&&m_dirty);});
        if(m_stop) break;
        if(Clock::now()<next) {m_wake.wait_until(lock,next,[this]{return m_stop||!m_enabled;}); continue;}
        Input input=std::move(m_pending); m_pending={}; m_dirty=false; const auto generation=m_generation;
        const bool halfSize=m_depthPreview && input.pixel=="MJPG" && input.width==3840 && input.height==1080;
        lock.unlock();
        const auto start=Clock::now(); QImage image;QString decodeError;
        if(input.pixel=="MJPG") {
            auto decoded=decodeJpegStrict(input.bytes,QSize(input.width,input.height),halfSize);
            image=std::move(decoded.image);decodeError=std::move(decoded.error);
        }
        else if(input.width>0&&input.height>0&&input.stride>0&&input.bytes.size()>=qint64(input.stride)*input.height) {
            const int rowBytes=input.width*(input.pixel=="RGB24"?3:4);
            if(rowBytes<=input.stride) {
                image=QImage(input.width,input.height,input.pixel=="RGB24"?QImage::Format_BGR888:QImage::Format_RGB32);
                for(int row=0;row<input.height;++row) std::memcpy(image.scanLine(row),input.bytes.constData()+(input.bottomUp?input.height-1-row:row)*input.stride,rowBytes);
            }
        }
        const auto end=Clock::now();
        lock.lock();
        // Leave headroom for scheduler jitter when sampling a 30 Hz UVC stream.
        next=start+std::chrono::milliseconds(m_depthPreview?25:33);
        if(generation==m_generation) {
            m_decodeMs=std::chrono::duration<double,std::milli>(end-start).count();
            if(image.isNull()) {
                ++m_decodeErrors;m_error=QStringLiteral("Preview decode failed: %1, %2 bytes, frame %3: %4")
                    .arg(input.pixel).arg(input.bytes.size()).arg(input.metadata.localIndex).arg(decodeError);
                m_rejectedSamples.append({input.bytes.first(qMin(input.bytes.size(),qsizetype(2*1024*1024))),input.metadata,m_error,input.bytes.size()});
                if(m_rejectedSamples.size()>3)m_rejectedSamples.removeFirst();
            }
            else {++m_decoded; m_nativeSize=halfSize?QSize(input.width,input.height):image.size();m_image=std::move(image); m_metadata=input.metadata; m_error.clear();}
        }
    }
}
