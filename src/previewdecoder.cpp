#include "previewdecoder.h"
#include "jpegdecode.h"
#include <chrono>
#include <cstring>
#include <algorithm>
#include <cstdlib>

namespace {
int channelDifference(QRgb a,QRgb b) {
    return std::max({std::abs(qRed(a)-qRed(b)),std::abs(qGreen(a)-qGreen(b)),
                     std::abs(qBlue(a)-qBlue(b))});
}

// A corrupt stereo half can consist of almost the same columns
// repeated for hundreds of rows. Demand both strong vertical repetition and
// widespread horizontal changes so a dark field or a few edges stays valid.
int stripedEyesInStereo(const QImage &image) {
    const QSize size=image.size();
    if(size!=QSize(2560,720)&&size!=QSize(3840,1080)) return 0;
    constexpr int rows=16,columns=312,bands=8;
    const int eyeWidth=size.width()/2;
    const int marginY=size.height()/18;
    const int marginX=eyeWidth/80;
    const int usableWidth=eyeWidth-2*marginX;
    const int usableHeight=size.height()-2*marginY-1;
    int stripedEyes=0;
    for(int eye=0;eye<2;++eye) {
        int matchingVertical=0, strongHorizontal=0;
        struct Band {int vertical=0,strong=0,verticalSamples=0,horizontalSamples=0;
            int coloredVertical=0,coloredHorizontal=0;};
        Band band[bands];
        for(int i=0;i<rows/2;++i) {
            const int y=marginY+(2*i)*usableHeight/(rows-1);
            const int nextY=marginY+(2*i+1)*usableHeight/(rows-1);
            const auto *top=reinterpret_cast<const QRgb *>(image.constScanLine(y))+eye*eyeWidth+marginX;
            const auto *bottom=reinterpret_cast<const QRgb *>(image.constScanLine(nextY))+eye*eyeWidth+marginX;
            for(int x=0;x<columns;++x) {
                const int offset=x*usableWidth/columns;
                const int vertical=channelDifference(top[offset],bottom[offset]);
                matchingVertical+=vertical<=7;
                auto &region=band[x*bands/columns];
                region.vertical+=vertical<=20;
                region.coloredVertical+=vertical<=32;
                ++region.verticalSamples;
                if(x+1==columns) continue;
                const int nextOffset=(x+1)*usableWidth/columns;
                const int topChange=channelDifference(top[offset],top[nextOffset]);
                const int bottomChange=channelDifference(bottom[offset],bottom[nextOffset]);
                strongHorizontal+=int(topChange>=14)+int(bottomChange>=14);
                region.strong+=int(topChange>=22)+int(bottomChange>=22);
                region.coloredHorizontal+=int(topChange>=42)+int(bottomChange>=42);
                region.horizontalSamples+=2;
            }
        }
        int heavilyStripedBands=0;
        for(const auto &region:band) {
            const bool repeatedColumns=region.vertical*100>=92*region.verticalSamples&&
                region.strong*100>=45*region.horizontalSamples;
            const bool highContrastColumns=region.coloredVertical*100>=90*region.verticalSamples&&
                region.coloredHorizontal*100>=60*region.horizontalSamples;
            heavilyStripedBands+=repeatedColumns||highContrastColumns;
        }
        // Strong colored lines can coexist with a wide black band. Detect
        // them over at least half the eye without averaging over that band.
        if((matchingVertical*100>=97*(rows/2)*columns&&
            strongHorizontal*100>=18*rows*(columns-1))||heavilyStripedBands>=4)
            stripedEyes|=1<<eye;
    }
    return stripedEyes;
}
}
PreviewDecoder::PreviewDecoder(std::function<void()> firstImage):m_firstImage(std::move(firstImage)) {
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
void PreviewDecoder::clear() {
    std::lock_guard lock(m_mutex); ++m_generation; m_dirty=false;
    m_pending={}; m_image={}; m_metadata={}; m_decodeMs=0; m_error.clear();
    m_decoded=m_decodeErrors=m_replaced=m_stripeRejections=0;
    m_stripedSinceNs=0;m_stripedEyes=0;
    m_rejectedSamples.clear();
}
QVideoFrame PreviewDecoder::latest(quint64 *serial,Protocol::FrameMetadata *metadata) const {
    QImage image;
    {std::lock_guard lock(m_mutex); image=m_image; if(serial) *serial=m_metadata.localIndex; if(metadata) *metadata=m_metadata;}
    return image.isNull()?QVideoFrame():QVideoFrame(image);
}
double PreviewDecoder::decodeMs() const {std::lock_guard lock(m_mutex); return m_decodeMs;}
QString PreviewDecoder::error() const {std::lock_guard lock(m_mutex); return m_error;}
QJsonObject PreviewDecoder::health() const {
    std::lock_guard lock(m_mutex);
    return {{"decoded",qint64(m_decoded)},{"decode_errors",qint64(m_decodeErrors)},
        {"preview_replacements",qint64(m_replaced)},{"enabled",m_enabled},{"latest_decoded_receive_index",qint64(m_metadata.localIndex)},
        {"stripe_rejections",qint64(m_stripeRejections)},{"striped_since_ns",m_stripedSinceNs},{"striped_eyes",m_stripedEyes},
        {"last_decode_error",m_error},{"retained_decode_failures",m_rejectedSamples.size()}};
}
PreviewDecoder::StripeEvidence PreviewDecoder::lastStripeEvidence() const {
    std::lock_guard lock(m_mutex);
    return m_lastStripeEvidence;
}
QJsonArray PreviewDecoder::rejectedSamples() const {
    QVector<RejectedSample> samples;
    {std::lock_guard lock(m_mutex);samples=m_rejectedSamples;}
    QJsonArray rows;
    for(const auto &sample:samples) {
        auto row=sample.metadata.json();row["decode_error"]=sample.error;
        if(sample.stripedEyes) row["striped_eyes"]=sample.stripedEyes;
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
        m_wake.wait(lock,[this]{return m_stop||(m_dirty&&(m_enabled||m_image.isNull()));});
        if(m_stop) break;
        if(!m_image.isNull()&&Clock::now()<next) {
            m_wake.wait_until(lock,next,[this]{return m_stop||!m_enabled||m_image.isNull();});
            continue;
        }
        Input input=std::move(m_pending); m_pending={}; m_dirty=false; const auto generation=m_generation;
        lock.unlock();
        const auto start=Clock::now(); QImage image;QString decodeError;
        if(input.pixel=="MJPG") {
            auto decoded=decodeJpegStrict(input.bytes,QSize(input.width,input.height));
            image=std::move(decoded.image);decodeError=std::move(decoded.error);
        }
        else if(input.width>0&&input.height>0&&input.stride>0&&input.bytes.size()>=qint64(input.stride)*input.height) {
            const int rowBytes=input.width*(input.pixel=="RGB24"?3:4);
            if(rowBytes<=input.stride) {
                image=QImage(input.width,input.height,input.pixel=="RGB24"?QImage::Format_BGR888:QImage::Format_RGB32);
                for(int row=0;row<input.height;++row) std::memcpy(image.scanLine(row),input.bytes.constData()+(input.bottomUp?input.height-1-row:row)*input.stride,rowBytes);
            }
        }
        const int stripedEyes=input.pixel=="MJPG"&&image.size()==QSize(input.width,input.height)?
            stripedEyesInStereo(image):0;
        const auto end=Clock::now(); next=start+std::chrono::milliseconds(33);
        lock.lock();
        if(generation==m_generation) {
            m_decodeMs=std::chrono::duration<double,std::milli>(end-start).count();
            m_stripedEyes=stripedEyes;
            if(!stripedEyes) m_stripedSinceNs=0;
            if(image.isNull()||stripedEyes) {
                if(stripedEyes) {
                    ++m_stripeRejections;
                    if(!m_stripedSinceNs) m_stripedSinceNs=Protocol::monotonicNs();
                    const auto half=stripedEyes==3?QStringLiteral("两半幅"):
                        stripedEyes==1?QStringLiteral("左半幅"):QStringLiteral("右半幅");
                    m_error=QStringLiteral("%1 × %2 输入%3出现大面积竖条，帧 %4")
                        .arg(input.width).arg(input.height).arg(half).arg(input.metadata.localIndex);
                    // Keep one original bad frame in memory across the automatic
                    // reopen. It is exported only when the operator requests it.
                    if(input.bytes.size()<=16*1024*1024)
                        m_lastStripeEvidence={input.bytes,image.size(),input.metadata.captureSession,input.metadata.localIndex};
                } else {
                    ++m_decodeErrors;
                    m_error=QStringLiteral("Preview decode failed: %1, %2 bytes, frame %3: %4")
                        .arg(input.pixel).arg(input.bytes.size()).arg(input.metadata.localIndex).arg(decodeError);
                }
                m_rejectedSamples.append({input.bytes.first(qMin(input.bytes.size(),qsizetype(2*1024*1024))),input.metadata,
                    m_error,input.bytes.size(),stripedEyes});
                if(m_rejectedSamples.size()>3)m_rejectedSamples.removeFirst();
            }
            else {
                const bool first=m_image.isNull();
                ++m_decoded; m_image=std::move(image); m_metadata=input.metadata; m_error.clear();
                if(first&&m_firstImage) {
                    lock.unlock();
                    m_firstImage();
                    lock.lock();
                }
            }
        }
    }
}
