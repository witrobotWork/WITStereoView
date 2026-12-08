#include "previewdecoder.h"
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
        m_pending={std::move(bytes),metadata,std::move(pixel),width,height,stride,bottomUp}; m_dirty=true;}
    m_wake.notify_one();
}
void PreviewDecoder::setEnabled(bool enabled) {
    {std::lock_guard lock(m_mutex); m_enabled=enabled;} m_wake.notify_one();
}
void PreviewDecoder::clear() {
    std::lock_guard lock(m_mutex); ++m_generation; m_dirty=false;
    m_pending={}; m_image={}; m_metadata={}; m_decodeMs=0; m_error.clear();
}
QVideoFrame PreviewDecoder::latest(quint64 *serial,Protocol::FrameMetadata *metadata) const {
    QImage image;
    {std::lock_guard lock(m_mutex); image=m_image; if(serial) *serial=m_metadata.localIndex; if(metadata) *metadata=m_metadata;}
    return image.isNull()?QVideoFrame():QVideoFrame(image);
}
double PreviewDecoder::decodeMs() const {std::lock_guard lock(m_mutex); return m_decodeMs;}
QString PreviewDecoder::error() const {std::lock_guard lock(m_mutex); return m_error;}
void PreviewDecoder::run() {
    using Clock=std::chrono::steady_clock;
    auto next=Clock::now();
    std::unique_lock lock(m_mutex);
    while(!m_stop) {
        m_wake.wait(lock,[this]{return m_stop||(m_enabled&&m_dirty);});
        if(m_stop) break;
        if(Clock::now()<next) {m_wake.wait_until(lock,next,[this]{return m_stop||!m_enabled;}); continue;}
        Input input=std::move(m_pending); m_pending={}; m_dirty=false; const auto generation=m_generation;
        lock.unlock();
        const auto start=Clock::now(); QImage image;
        if(input.pixel=="MJPG") image=QImage::fromData(input.bytes,"JPG");
        else if(input.width>0&&input.height>0&&input.stride>0&&input.bytes.size()>=qint64(input.stride)*input.height) {
            const int rowBytes=input.width*(input.pixel=="RGB24"?3:4);
            if(rowBytes<=input.stride) {
                image=QImage(input.width,input.height,input.pixel=="RGB24"?QImage::Format_BGR888:QImage::Format_RGB32);
                for(int row=0;row<input.height;++row) std::memcpy(image.scanLine(row),input.bytes.constData()+(input.bottomUp?input.height-1-row:row)*input.stride,rowBytes);
            }
        }
        const auto end=Clock::now(); next=start+std::chrono::milliseconds(33);
        lock.lock();
        if(generation==m_generation) {
            m_decodeMs=std::chrono::duration<double,std::milli>(end-start).count();
            if(image.isNull()) m_error=QStringLiteral("Preview decode failed: %1, %2 bytes, frame %3")
                .arg(input.pixel).arg(input.bytes.size()).arg(input.metadata.localIndex);
            else {m_image=std::move(image); m_metadata=input.metadata; m_error.clear();}
        }
    }
}
