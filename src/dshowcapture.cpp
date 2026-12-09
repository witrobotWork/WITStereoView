#include "dshowcapture.h"
#include <QMutexLocker>
#include <QCoreApplication>
#include <QImage>
#include <windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <cstring>
#include <cmath>
#include <mutex>

#include "samplegrabberinterop.h"
#include "streamsettings.h"

using namespace DirectShowInterop;

namespace {
template<class T> void release(T *&object) { if(object) object->Release(); object=nullptr; }
void freeMedia(AM_MEDIA_TYPE &mt) { if(mt.cbFormat) CoTaskMemFree(mt.pbFormat); if(mt.pUnk) mt.pUnk->Release(); mt={}; }
void deleteMedia(AM_MEDIA_TYPE *mt) { if(mt) {freeMedia(*mt); CoTaskMemFree(mt);} }
QString hexError(HRESULT hr) { return QStringLiteral("0x%1").arg(quint32(hr),8,16,QChar('0')); }
struct ComScope {
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    ~ComScope() { if(SUCCEEDED(hr)) CoUninitialize(); }
};
IBaseFilter *bindDevice(const QByteArray &id,HRESULT *bindingError=nullptr) {
    if(bindingError) *bindingError=E_FAIL;
    ICreateDevEnum *dev=nullptr; IEnumMoniker *items=nullptr; IBaseFilter *filter=nullptr;
    HRESULT hr=CoCreateInstance(CLSID_SystemDeviceEnum,nullptr,CLSCTX_INPROC_SERVER,IID_ICreateDevEnum,reinterpret_cast<void**>(&dev));
    if(FAILED(hr)) return nullptr;
    hr=dev->CreateClassEnumerator(CLSID_VideoInputDeviceCategory,&items,0); release(dev);
    if(hr!=S_OK||!items) return nullptr;
    IMoniker *moniker=nullptr;
    while(items->Next(1,&moniker,nullptr)==S_OK) {
        IPropertyBag *bag=nullptr;
        if(SUCCEEDED(moniker->BindToStorage(nullptr,nullptr,IID_IPropertyBag,reinterpret_cast<void**>(&bag)))) {
            VARIANT path; VariantInit(&path); bag->Read(L"DevicePath",&path,nullptr);
            const QByteArray current=path.vt==VT_BSTR?QString::fromWCharArray(path.bstrVal).toUtf8():QByteArray();
            if(current.compare(id,Qt::CaseInsensitive)==0) {
                const HRESULT bound=moniker->BindToObject(nullptr,nullptr,IID_IBaseFilter,reinterpret_cast<void**>(&filter));
                if(bindingError) *bindingError=bound;
            }
            VariantClear(&path); release(bag);
        }
        release(moniker); if(filter) break;
    }
    release(items); return filter;
}
IPin *capturePin(IBaseFilter *filter,ICaptureGraphBuilder2 *builder) {
    IPin *pin=nullptr;
    builder->FindPin(filter,PINDIR_OUTPUT,&PIN_CATEGORY_CAPTURE,&MEDIATYPE_Video,FALSE,0,&pin);
    return pin;
}
IAMStreamConfig *streamConfig(IPin *pin) {
    IAMStreamConfig *config=nullptr;
    if(pin) pin->QueryInterface(IID_IAMStreamConfig,reinterpret_cast<void**>(&config));
    return config;
}
bool sameInterval(REFERENCE_TIME a,REFERENCE_TIME b) {
    return a>0&&b>0&&std::abs(a-b)<=1;
}
QJsonArray pendingGraphEvents(IGraphBuilder *graph) {
    QJsonArray events;
    IMediaEvent *control=nullptr;
    if(!graph||FAILED(graph->QueryInterface(IID_IMediaEvent,reinterpret_cast<void**>(&control)))) return events;
    long code=0; LONG_PTR first=0,second=0;
    while(events.size()<32&&control->GetEvent(&code,&first,&second,0)==S_OK) {
        QJsonObject event{{"code",qint64(code)}};
        if(code==EC_ERRORABORT||code==EC_STREAM_ERROR_STOPPED||code==EC_STREAM_ERROR_STILLPLAYING)
            event["hresult"]=hexError(HRESULT(first));
        events.append(event);
        control->FreeEventParams(code,first,second);
    }
    release(control);
    return events;
}
const BITMAPINFOHEADER *bitmap(const AM_MEDIA_TYPE &mt,REFERENCE_TIME *interval=nullptr) {
    if(!mt.pbFormat) return nullptr;
    if(mt.formattype==FORMAT_VideoInfo&&mt.cbFormat>=sizeof(VIDEOINFOHEADER)) {
        const auto *v=reinterpret_cast<const VIDEOINFOHEADER*>(mt.pbFormat);
        if(interval) *interval=v->AvgTimePerFrame;
        return &v->bmiHeader;
    }
    if(mt.formattype==FORMAT_VideoInfo2&&mt.cbFormat>=sizeof(VIDEOINFOHEADER2)) {
        const auto *v=reinterpret_cast<const VIDEOINFOHEADER2*>(mt.pbFormat);
        if(interval) *interval=v->AvgTimePerFrame;
        return &v->bmiHeader;
    }
    return nullptr;
}
bool setFrameInterval(AM_MEDIA_TYPE &mt,REFERENCE_TIME interval) {
    if(!mt.pbFormat||interval<=0) return false;
    if(mt.formattype==FORMAT_VideoInfo&&mt.cbFormat>=sizeof(VIDEOINFOHEADER)) {
        reinterpret_cast<VIDEOINFOHEADER*>(mt.pbFormat)->AvgTimePerFrame=interval;
        return true;
    }
    if(mt.formattype==FORMAT_VideoInfo2&&mt.cbFormat>=sizeof(VIDEOINFOHEADER2)) {
        reinterpret_cast<VIDEOINFOHEADER2*>(mt.pbFormat)->AvgTimePerFrame=interval;
        return true;
    }
    return false;
}
QString pixelName(const AM_MEDIA_TYPE &mt) {
    if(mt.subtype==MEDIASUBTYPE_MJPG) return "MJPG";
    if(mt.subtype==MEDIASUBTYPE_YUY2) return "YUY2";
    if(mt.subtype==MEDIASUBTYPE_RGB24) return "RGB24";
    if(mt.subtype==MEDIASUBTYPE_RGB32) return "RGB32";
    const DWORD code=mt.subtype.Data1;
    if((code&255)>=32&&(code&255)<=126) return QString::fromLatin1(reinterpret_cast<const char*>(&code),4);
    return QStringLiteral("0x%1").arg(code,8,16,QChar('0'));
}
class Callback final : public GrabberCallback {
public:
    Callback(Capture *target,quint64 sourceGeneration):owner(target),generation(sourceGeneration) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void **out) override {
        if(!out) return E_POINTER;
        *out=nullptr;
        if(id==IID_IUnknown||id==CallbackId) {*out=static_cast<GrabberCallback*>(this); AddRef(); return S_OK;}
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override {const auto n=--refs; if(!n) delete this; return n;}
    void deactivate() {
        std::lock_guard lock(ownerMutex);
        owner=nullptr;
    }
    QJsonObject counts() const {
        return {{"callbacks",qint64(callbacks.load())},{"invalid_sample_buffers",qint64(invalidBuffers.load())}};
    }
    HRESULT STDMETHODCALLTYPE SampleCB(double,IMediaSample *sample) override {
        AddRef();
        ++callbacks;
        if(sample) {
            BYTE *buffer=nullptr;
            REFERENCE_TIME start=0,end=0;const HRESULT timed=sample->GetTime(&start,&end);
            if(SUCCEEDED(sample->GetPointer(&buffer))) {
                const auto size=sample->GetActualDataLength();
                std::lock_guard lock(ownerMutex);
                if(buffer&&size>0&&size<=sample->GetSize()) {
                    if(owner) owner->receive(reinterpret_cast<const char*>(buffer),size,SUCCEEDED(timed)?start:-1,generation);
                } else ++invalidBuffers;
            } else ++invalidBuffers;
        } else ++invalidBuffers;
        Release(); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE BufferCB(double,BYTE*,long) override {return S_OK;}
private:
    std::atomic<ULONG> refs{1}; std::atomic<quint64> callbacks{0},invalidBuffers{0};
    std::mutex ownerMutex; Capture *owner;const quint64 generation;
};
}
struct Capture::Impl {
    ComScope com;
    UvcControls controls;
    IGraphBuilder *graph=nullptr;
    ICaptureGraphBuilder2 *builder=nullptr;
    IBaseFilter *source=nullptr,*grabFilter=nullptr,*nullRenderer=nullptr,*tee=nullptr;
    QByteArray boundDeviceId;
    IPin *captureOutput=nullptr;
    AM_MEDIA_TYPE *negotiated=nullptr;
    SampleGrabber *grabber=nullptr;
    IMediaControl *control=nullptr;
    Callback *callback=nullptr;
    int width=0,height=0;
    QString pixel;
    bool controlsAttached=false;
};
Capture::Capture(QObject *parent):Capture(DriverHooks{},parent) {}
Capture::Capture(DriverHooks hooks,QObject *parent):QObject(parent),m_hooks(std::move(hooks)),
    m_amcapPreview(qApp->property("amcapPreviewGraph").toBool()),m_decoder([this]{QMetaObject::invokeMethod(this,[this]{announceFirstFrame();},Qt::QueuedConnection);}) {
    m_nativeWorker=new QObject; m_nativeWorker->moveToThread(&m_nativeThread);
    connect(&m_nativeThread,&QThread::finished,m_nativeWorker,&QObject::deleteLater);
    m_nativeThread.setObjectName("DirectShow camera worker"); m_nativeThread.start();
}
Capture::~Capture() {
    ++m_generation; m_accept=false;
    // All COM construction, use, release and CoUninitialize stay on this thread.
    // MainWindow waits asynchronously for stopped before destroying Capture.
    QMetaObject::invokeMethod(m_nativeWorker,[this]{closeNative();},Qt::BlockingQueuedConnection);
    m_nativeThread.quit(); m_nativeThread.wait();
}
void Capture::post(quint64 generation,std::function<void()> callback) {
    QMetaObject::invokeMethod(this,[this,generation,callback=std::move(callback)]{
        if(generation==m_generation.load()) callback();
    },Qt::QueuedConnection);
}
void Capture::stage(quint64 generation,const QString &message) {
    post(generation,[this,message]{emit progress(message);});
}
void Capture::open(const VideoDevice &device,const VideoFormat &format,bool reconfigure) {
    if(!StreamSettings::captureSizeEnabled(format.resolution())) {
        const auto generation=m_generation.load();
        post(generation,[this]{
            const auto message=QStringLiteral("此版本已禁用 3840 × 1200 相机采集");
            if(m_busy.load()||m_accept.load()) emit configured(message);
            else emit error(message);
        });
        return;
    }
    const quint64 generation=++m_generation; m_accept=false; m_busy=true;
    QMetaObject::invokeMethod(m_nativeWorker,[this,device,format,generation,reconfigure]{
        const bool sameSource=reconfigure&&d&&d->source&&d->boundDeviceId==device.id();
        const bool restartSource=sameSource&&StreamSettings::requiresSourceRestart(device.id(),format.size);
        if(!closeNative(sameSource&&!restartSource)) {
            post(generation,[this]{m_busy=false;emit error(QStringLiteral("上一视频流未能确认停止，请退出程序后重新连接"));});return;
        }
        if(generation!=m_generation.load()) return;
        if(restartSource) {
            stage(generation,QStringLiteral("该单目模式切换时完整释放旧相机源，正在重新绑定"));
            QThread::msleep(400);
            if(generation!=m_generation.load()) return;
        }
        if(!d) d=std::make_unique<Impl>();
        stage(generation,d->source?QStringLiteral("正在同一相机源上应用新视频格式"):
            QStringLiteral("正在绑定相机设备（冷启动可能需要等待）"));
        QString failure; bool ok=false;
        if(m_hooks.open) {
            d->pixel="MJPG"; d->width=format.size.width(); d->height=format.size.height();
            ++m_captureSession; m_streamGeneration=generation;
            m_startedNs=Protocol::monotonicNs(); m_accept=true; ok=m_hooks.open(*this);
            if(!ok) failure=QStringLiteral("合成驱动启动失败（回归检查）");
        } else ok=openNative(device,format,generation,failure);
        if(generation!=m_generation.load()) {closeNative(); return;}
        if(!ok) {closeNative(); post(generation,[this,failure]{m_busy=false; emit error(failure);}); return;}
        post(generation,[this]{
            m_busy=false;
            emit opened();
            announceFirstFrame();
        });
    },Qt::QueuedConnection);
}
void Capture::close() {
    m_recorder.stop();
    const quint64 generation=++m_generation; m_accept=false; m_busy=true;
    QMetaObject::invokeMethod(m_nativeWorker,[this,generation]{
        const bool closed=closeNative();
        post(generation,[this,closed]{m_busy=false;
            const auto result=health().value("last_stop_result").toObject();
            if(!result.isEmpty()) {
                const auto events=result.value("graph_events").toArray();
                QStringList codes;
                for(const auto &value:events) {
                    const auto event=value.toObject();
                    codes.append(QString::number(event.value("code").toInt(),16)+QStringLiteral("/")+
                        event.value("hresult").toString());
                }
                emit configured(QStringLiteral("停流前图状态 %1，Stop %2，原生回调 %3，无效缓冲 %4，事件 %5")
                    .arg(result.value("before_stop_state").toInt()).arg(result.value("stop_hresult").toString())
                    .arg(result.value("callbacks").toInteger()).arg(result.value("invalid_sample_buffers").toInteger())
                    .arg(codes.isEmpty()?QStringLiteral("无"):codes.join(QStringLiteral(", "))));
            }
            if(closed)emit stopped();
            else emit error(QStringLiteral("视频驱动未确认停止，请退出程序后重新连接"));});
    },Qt::QueuedConnection);
}
void Capture::announceFirstFrame() {
    const auto session=m_captureSession.load();
    if(m_busy.load()||!m_accept.load()||m_streamGeneration.load()!=m_generation.load()||
       session==m_firstFrameSession) return;
    Protocol::FrameMetadata metadata;
    if(!m_decoder.latest(nullptr,&metadata).isValid()||metadata.captureSession!=session) return;
    m_firstFrameSession=session;
    emit firstFrame();
    refreshProperties();
}
void Capture::refreshProperties() {
    const auto generation=m_generation.load();
    QMetaObject::invokeMethod(m_nativeWorker,[this,generation]{
        if(generation!=m_generation.load()||!m_accept||!d) return;
        if(!m_hooks.open&&!d->controlsAttached) {
            stage(generation,QStringLiteral("首帧已通过解码检查，正在后台回读相机参数"));
            QString error;
            d->controlsAttached=d->controls.attachCaptureFilter(d->source,&error);
            if(!d->controlsAttached)
                post(generation,[this,error]{emit configured(QStringLiteral("参数接口：")+error);});
        }
        const auto properties=d->controls.properties();
        post(generation,[this,properties]{emit controlsReady(properties);});
    },Qt::QueuedConnection);
}
void Capture::setProperty(UvcProperty property,long value,bool automatic) {
    const auto generation=m_generation.load();
    QMetaObject::invokeMethod(m_nativeWorker,[this,generation,property,value,automatic]() mutable {
        if(generation!=m_generation.load()||!m_accept||!d) return;
        QString error; const bool ok=d->controls.set(property,value,automatic,&error);
        const auto properties=d->controls.properties();
        post(generation,[this,property,properties,ok,error]{
            emit configured(ok?QStringLiteral("%1 → %2%3（驱动已回读）").arg(property.name).arg(property.value)
                .arg(property.automatic?QStringLiteral(" / 自动"):QString()):error);
            emit controlsReady(properties);
        });
    },Qt::QueuedConnection);
}
void Capture::applyProperties(const QJsonArray &requested) {
    const auto generation=m_generation.load();
    QMetaObject::invokeMethod(m_nativeWorker,[this,generation,requested]{
        if(generation!=m_generation.load()||!m_accept||!d) return;
        auto properties=d->controls.properties(); int applied=0;
        for(const auto &value:requested) {
            const auto item=value.toObject(); bool found=false;
            for(auto &property:properties) if(property.id==item["id"].toInt()&&property.camera==item["camera"].toBool()) {
                found=true; QString error;
                if(d->controls.set(property,item["value"].toInt(),item["automatic"].toBool(),&error)) ++applied;
                else post(generation,[this,error]{emit configured(error);});
                break;
            }
            if(!found) post(generation,[this]{emit configured(QStringLiteral("配置中的一项参数不受当前驱动支持，未应用"));});
            if(generation!=m_generation.load()) return;
        }
        properties=d->controls.properties();
        post(generation,[this,properties,applied]{emit controlsReady(properties);
            emit configured(QStringLiteral("配置载入完成，已回读确认 %1 项参数").arg(applied));});
    },Qt::QueuedConnection);
}
void Capture::showPropertyPages(quintptr parent) {
    const auto generation=m_generation.load();
    QMetaObject::invokeMethod(m_nativeWorker,[this,generation,parent]{
        if(generation!=m_generation.load()||!m_accept||!d) return;
        QString error; if(!d->controls.showPropertyPages(parent,&error)) post(generation,[this,error]{emit configured(error);});
        const auto properties=d->controls.properties();
        post(generation,[this,properties]{emit controlsReady(properties);});
    },Qt::QueuedConnection);
}
QList<VideoDevice> Capture::devices() {
    ComScope com; QList<VideoDevice> result;
    ICreateDevEnum *dev=nullptr; IEnumMoniker *items=nullptr;
    if(FAILED(CoCreateInstance(CLSID_SystemDeviceEnum,nullptr,CLSCTX_INPROC_SERVER,IID_ICreateDevEnum,reinterpret_cast<void**>(&dev)))) return result;
    const HRESULT hr=dev->CreateClassEnumerator(CLSID_VideoInputDeviceCategory,&items,0); release(dev);
    if(hr!=S_OK||!items) return result;
    IMoniker *moniker=nullptr;
    while(items->Next(1,&moniker,nullptr)==S_OK) {
        IPropertyBag *bag=nullptr;
        if(SUCCEEDED(moniker->BindToStorage(nullptr,nullptr,IID_IPropertyBag,reinterpret_cast<void**>(&bag)))) {
            VARIANT name,path; VariantInit(&name); VariantInit(&path);
            bag->Read(L"FriendlyName",&name,nullptr); bag->Read(L"DevicePath",&path,nullptr);
            if(name.vt==VT_BSTR&&path.vt==VT_BSTR) result.append({QString::fromWCharArray(path.bstrVal).toUtf8(),QString::fromWCharArray(name.bstrVal)});
            VariantClear(&name); VariantClear(&path); release(bag);
        }
        release(moniker);
    }
    release(items); return result;
}
QList<VideoFormat> VideoDevice::videoFormats(QString *error) const {
    ComScope com; QList<VideoFormat> result;
    if(error) error->clear();
    HRESULT binding=E_FAIL;
    IBaseFilter *source=bindDevice(deviceId,&binding);
    if(!source) {
        if(error) *error=binding==E_ACCESSDENIED?
            QStringLiteral("相机访问被系统拒绝（0x80070005）：检查 Windows 相机隐私权限及当前运行环境的设备访问权限。"):
            QStringLiteral("无法打开相机格式接口：%1；检查设备占用或重连相机。").arg(hexError(binding));
        return result;
    }
    IGraphBuilder *graph=nullptr; ICaptureGraphBuilder2 *builder=nullptr;
    CoCreateInstance(CLSID_FilterGraph,nullptr,CLSCTX_INPROC_SERVER,IID_IGraphBuilder,reinterpret_cast<void**>(&graph));
    CoCreateInstance(CLSID_CaptureGraphBuilder2,nullptr,CLSCTX_INPROC_SERVER,IID_ICaptureGraphBuilder2,reinterpret_cast<void**>(&builder));
    if(graph&&builder) {
        builder->SetFiltergraph(graph); graph->AddFilter(source,L"WIT Camera");
        IPin *pin=capturePin(source,builder);
        IAMStreamConfig *config=streamConfig(pin);
        release(pin);
        if(config) {
            int count=0,bytes=0;
            if(SUCCEEDED(config->GetNumberOfCapabilities(&count,&bytes))&&bytes>=int(sizeof(VIDEO_STREAM_CONFIG_CAPS))) {
                QByteArray caps(bytes,0);
                for(int i=0;i<count;++i) {
                    AM_MEDIA_TYPE *mt=nullptr;
                    if(SUCCEEDED(config->GetStreamCaps(i,&mt,reinterpret_cast<BYTE*>(caps.data())))&&mt) {
                        REFERENCE_TIME interval=0; const auto *b=bitmap(*mt,&interval);
                        if(b&&b->biWidth>0&&b->biHeight!=0) {
                            const auto *c=reinterpret_cast<const VIDEO_STREAM_CONFIG_CAPS*>(caps.constData());
                            const double fps=interval>0?1e7/interval:0;
                            result.append({QSize(b->biWidth,std::abs(b->biHeight)),c->MaxFrameInterval>0?1e7/c->MaxFrameInterval:fps,
                                           c->MinFrameInterval>0?1e7/c->MinFrameInterval:fps,pixelName(*mt),i,60.0,interval});
                        }
                    }
                    deleteMedia(mt);
                }
            }
            release(config);
        }
    }
    release(builder); release(graph); release(source); return result;
}
bool Capture::openNative(const VideoDevice &device,const VideoFormat &format,quint64 generation,QString &error) {
    const auto fail=[&error](const QString &stage,HRESULT hr){error=stage+" "+hexError(hr);};
    if(FAILED(d->com.hr)) {fail(QStringLiteral("后台COM初始化失败"),d->com.hr); return false;}
    HRESULT hr=CoCreateInstance(CLSID_FilterGraph,nullptr,CLSCTX_INPROC_SERVER,IID_IGraphBuilder,reinterpret_cast<void**>(&d->graph));
    if(FAILED(hr)) {fail(QStringLiteral("创建视频图失败"),hr); return false;}
    hr=CoCreateInstance(CLSID_CaptureGraphBuilder2,nullptr,CLSCTX_INPROC_SERVER,IID_ICaptureGraphBuilder2,reinterpret_cast<void**>(&d->builder));
    if(FAILED(hr)) {fail(QStringLiteral("创建捕获图失败"),hr); return false;}
    hr=d->builder->SetFiltergraph(d->graph);
    if(FAILED(hr)) {fail(QStringLiteral("挂接捕获图失败"),hr); return false;}
    if(!d->source) {
        d->source=bindDevice(device.id(),&hr);
        if(!d->source) {fail(QStringLiteral("绑定相机失败（检查相机占用及访问权限）"),hr); return false;}
        d->boundDeviceId=device.id();
    }
    hr=d->graph->AddFilter(d->source,L"WIT Camera");
    if(FAILED(hr)) {fail(QStringLiteral("加入相机视频源失败"),hr); return false;}
    if(generation!=m_generation.load()) return false;
    stage(generation,QStringLiteral("设备已绑定，正在配置视频格式"));
    d->captureOutput=capturePin(d->source,d->builder);
    IAMStreamConfig *config=streamConfig(d->captureOutput);
    if(!config||format.isNull()||format.pixelFormat()!="MJPG") {
        release(config); fail(QStringLiteral("未找到此设备可用的 MJPG 分辨率"),E_FAIL); return false;
    }
    {
        int count=0,bytes=0;
        hr=config->GetNumberOfCapabilities(&count,&bytes);
        if(FAILED(hr)||bytes<int(sizeof(VIDEO_STREAM_CONFIG_CAPS))||format.capability>=count) {
            release(config);
            fail(QStringLiteral("所选格式已失效，请刷新相机分辨率"),FAILED(hr)?hr:E_INVALIDARG);
            return false;
        }
        QByteArray caps(bytes,0); AM_MEDIA_TYPE *mt=nullptr;
        hr=config->GetStreamCaps(format.capability,&mt,reinterpret_cast<BYTE*>(caps.data()));
        if(hr==S_OK&&mt) {
            REFERENCE_TIME nativeInterval=0; const auto *original=bitmap(*mt,&nativeInterval);
            if(!original||QSize(original->biWidth,std::abs(original->biHeight))!=format.resolution()||mt->subtype!=MEDIASUBTYPE_MJPG) hr=E_INVALIDARG;
            else {
                const auto requestedInterval=StreamSettings::frameInterval(format,nativeInterval);
                AM_MEDIA_TYPE *current=nullptr;
                REFERENCE_TIME currentInterval=0;
                const HRESULT currentResult=config->GetFormat(&current);
                const auto *currentBitmap=SUCCEEDED(currentResult)&&current?bitmap(*current,&currentInterval):nullptr;
                const bool alreadyConfigured=currentBitmap&&current->subtype==MEDIASUBTYPE_MJPG&&
                    QSize(currentBitmap->biWidth,std::abs(currentBitmap->biHeight))==format.size&&
                    sameInterval(currentInterval,requestedInterval);
                deleteMedia(current);
                if(alreadyConfigured) {
                    hr=S_OK;
                    stage(generation,QStringLiteral("采集引脚已是目标格式，保留驱动当前设置"));
                } else {
                    setFrameInterval(*mt,requestedInterval);
                    hr=config->SetFormat(mt);
                }
                // Some devices advertise a range but accept only discrete
                // rates. If the requested rate is rejected, keep its native
                // MJPG format and explicitly report the fallback.
                if(FAILED(hr)&&nativeInterval>0&&nativeInterval!=requestedInterval) {
                    setFrameInterval(*mt,nativeInterval); hr=config->SetFormat(mt);
                    if(SUCCEEDED(hr)) stage(generation,QStringLiteral("驱动拒绝目标帧率，使用设备原生 MJPG 帧率"));
                }
                if(SUCCEEDED(hr)) {
                    const HRESULT read=config->GetFormat(&d->negotiated);
                    const auto *actual=d->negotiated;
                    REFERENCE_TIME interval=0; const auto *actualBitmap=actual?bitmap(*actual,&interval):nullptr;
                    if(FAILED(read)||!actualBitmap) hr=FAILED(read)?read:E_FAIL;
                    else if(actual->subtype!=MEDIASUBTYPE_MJPG||QSize(actualBitmap->biWidth,std::abs(actualBitmap->biHeight))!=format.resolution()) hr=E_FAIL;
                    else stage(generation,QStringLiteral("驱动格式回读：%1 × %2 · MJPG · %3 FPS").arg(actualBitmap->biWidth).arg(std::abs(actualBitmap->biHeight)).arg(interval>0?1e7/interval:0,0,'f',2));
                }
            }
        } else if(SUCCEEDED(hr)) hr=E_FAIL;
        deleteMedia(mt); release(config);
        if(FAILED(hr)) {fail(QStringLiteral("设置视频格式失败"),hr); return false;}
    }
    hr=CoCreateInstance(GrabberClass,nullptr,CLSCTX_INPROC_SERVER,IID_IBaseFilter,reinterpret_cast<void**>(&d->grabFilter));
    if(FAILED(hr)) {fail(QStringLiteral("Sample Grabber 不可用"),hr); return false;}
    hr=d->grabFilter->QueryInterface(GrabberId,reinterpret_cast<void**>(&d->grabber));
    if(FAILED(hr)) {fail(QStringLiteral("视频接收接口不可用"),hr); return false;}
    hr=d->graph->AddFilter(d->grabFilter,L"WIT Sample Grabber");
    if(FAILED(hr)) {fail(QStringLiteral("加入 Sample Grabber 失败"),hr); return false;}
    AM_MEDIA_TYPE requested{}; requested.majortype=MEDIATYPE_Video;
    requested.subtype=MEDIASUBTYPE_MJPG;
    requested.formattype=GUID_NULL;
    stage(generation,QStringLiteral("正在配置视频接收接口"));
    hr=d->grabber->SetMediaType(&requested);
    if(FAILED(hr)) {fail(QStringLiteral("配置视频接收媒体类型失败"),hr); return false;}
    hr=d->grabber->SetOneShot(FALSE);
    if(FAILED(hr)) {fail(QStringLiteral("配置连续采集失败"),hr); return false;}
    hr=d->grabber->SetBufferSamples(FALSE);
    if(FAILED(hr)) {fail(QStringLiteral("配置视频接收缓冲模式失败"),hr); return false;}
    hr=CoCreateInstance(NullRendererClass,nullptr,CLSCTX_INPROC_SERVER,IID_IBaseFilter,reinterpret_cast<void**>(&d->nullRenderer));
    if(FAILED(hr)) {fail(QStringLiteral("创建接收端失败"),hr); return false;}
    hr=d->graph->AddFilter(d->nullRenderer,L"WIT Null Renderer");
    if(FAILED(hr)) {fail(QStringLiteral("加入视频接收端失败"),hr); return false;}
    if(generation!=m_generation.load()) return false;

    IPin *rawOutput=d->captureOutput;
    rawOutput->AddRef();
    IPin *previewOutput=nullptr;
    if(m_amcapPreview) {
        stage(generation,QStringLiteral("Smart Tee 模式：采集支路保留原始样本，预览支路连接系统渲染器"));
        hr=CoCreateInstance(CLSID_SmartTee,nullptr,CLSCTX_INPROC_SERVER,IID_IBaseFilter,reinterpret_cast<void**>(&d->tee));
        if(SUCCEEDED(hr)) hr=d->graph->AddFilter(d->tee,L"WIT Smart Tee");
        IPin *teeInput=nullptr;
        if(SUCCEEDED(hr)) hr=d->builder->FindPin(d->tee,PINDIR_INPUT,nullptr,nullptr,TRUE,0,&teeInput);
        if(SUCCEEDED(hr)) hr=d->graph->ConnectDirect(d->captureOutput,teeInput,d->negotiated);
        release(teeInput);
        release(rawOutput);
        if(SUCCEEDED(hr)) hr=d->builder->FindPin(d->tee,PINDIR_OUTPUT,nullptr,nullptr,FALSE,0,&rawOutput);
        if(SUCCEEDED(hr)) hr=d->builder->FindPin(d->tee,PINDIR_OUTPUT,nullptr,nullptr,FALSE,1,&previewOutput);
        if(FAILED(hr)) {
            release(rawOutput);release(previewOutput);
            fail(QStringLiteral("建立 Smart Tee 采集与预览分支失败"),hr); return false;
        }
    }
    IPin *grabInput=nullptr,*grabOutput=nullptr,*sinkInput=nullptr;
    hr=d->builder->FindPin(d->grabFilter,PINDIR_INPUT,nullptr,nullptr,TRUE,0,&grabInput);
    if(SUCCEEDED(hr)) hr=d->builder->FindPin(d->grabFilter,PINDIR_OUTPUT,nullptr,nullptr,TRUE,0,&grabOutput);
    if(SUCCEEDED(hr)) hr=d->builder->FindPin(d->nullRenderer,PINDIR_INPUT,nullptr,nullptr,TRUE,0,&sinkInput);
    if(SUCCEEDED(hr)) {
        const HRESULT exact=d->graph->ConnectDirect(rawOutput,grabInput,d->negotiated);
        hr=exact;
        if(FAILED(exact)) {
            stage(generation,QStringLiteral("驱动拒绝按回读格式直连 %1，尝试在同一采集引脚重新协商").arg(hexError(exact)));
            hr=d->graph->ConnectDirect(rawOutput,grabInput,nullptr);
        }
        if(SUCCEEDED(hr)) hr=d->graph->ConnectDirect(grabOutput,sinkInput,nullptr);
    }
    release(sinkInput); release(grabOutput); release(grabInput);release(rawOutput);
    if(SUCCEEDED(hr)&&previewOutput) {
        hr=d->graph->Render(previewOutput);
        IVideoWindow *videoWindow=nullptr;
        if(SUCCEEDED(hr)&&SUCCEEDED(d->graph->QueryInterface(IID_IVideoWindow,reinterpret_cast<void**>(&videoWindow)))) {
            videoWindow->put_AutoShow(OAFALSE);
            videoWindow->put_Visible(OAFALSE);
        }
        release(videoWindow);
    }
    release(previewOutput);
    if(FAILED(hr)) {fail(QStringLiteral("连接 MJPG 采集或预览支路失败"),hr); return false;}
    if(generation!=m_generation.load()) return false;
    AM_MEDIA_TYPE actual{}; hr=d->grabber->GetConnectedMediaType(&actual);
    REFERENCE_TIME connectedInterval=0;
    const auto *b=bitmap(actual,&connectedInterval);
    if(FAILED(hr)||!b) {freeMedia(actual); fail(QStringLiteral("读取实际视频格式失败"),FAILED(hr)?hr:E_FAIL); return false;}
    const QSize connectedSize(b->biWidth,std::abs(b->biHeight));
    const auto connectedPixel=pixelName(actual);
    freeMedia(actual);
    REFERENCE_TIME configuredInterval=0;
    bitmap(*d->negotiated,&configuredInterval);
    if(configuredInterval>0&&connectedInterval>0&&!sameInterval(configuredInterval,connectedInterval)) {
        fail(QStringLiteral("采集端帧周期与驱动回读不同：%1 → %2（100ns）")
            .arg(configuredInterval).arg(connectedInterval),VFW_E_TYPE_NOT_ACCEPTED);
        return false;
    }
    if(connectedPixel!="MJPG"||connectedSize!=format.resolution()) {
        fail(QStringLiteral("采集端连接格式为 %1 × %2 · %3，与所选 MJPG 分辨率不符")
            .arg(connectedSize.width()).arg(connectedSize.height()).arg(connectedPixel),E_FAIL);
        return false;
    }
    d->width=connectedSize.width(); d->height=connectedSize.height(); d->pixel=connectedPixel;
    stage(generation,QStringLiteral("采集端实际连接：%1 × %2 · MJPG · %3 FPS")
        .arg(d->width).arg(d->height).arg(connectedInterval>0?1e7/connectedInterval:0,0,'f',2));
    if(!d->grabber) {fail(QStringLiteral("视频接收接口未就绪"),E_FAIL); return false;}
    d->callback=new Callback(this,generation);
    hr=d->grabber->SetCallback(d->callback,0);
    if(FAILED(hr)) {fail(QStringLiteral("注册视频帧回调失败"),hr);return false;}
    if(!d->graph) {fail(QStringLiteral("视频图不可用"),E_FAIL); return false;}
    hr=d->graph->QueryInterface(IID_IMediaControl,reinterpret_cast<void**>(&d->control));
    if(FAILED(hr)) {fail(QStringLiteral("启动控制接口失败"),hr); return false;}
    hr=d->graph->SetDefaultSyncSource();
    if(FAILED(hr)) {fail(QStringLiteral("选择 DirectShow 默认参考时钟失败"),hr); return false;}
    if(generation!=m_generation.load()) return false;
    stage(generation,QStringLiteral("正在启动视频流，等待驱动返回"));
    if(!d->control) {fail(QStringLiteral("启动控制接口不可用"),E_FAIL); return false;}
    ++m_captureSession; m_streamGeneration=generation; m_startedNs=Protocol::monotonicNs(); m_accept=true; hr=d->control->Run();
    if(FAILED(hr)) {fail(QStringLiteral("启动相机失败"),hr); return false;}
    OAFilterState state=State_Stopped;
    const HRESULT queried=d->control->GetState(0,&state);
    stage(generation,QStringLiteral("DirectShow Run %1 · GetState %2 · 状态 %3（2 为运行）")
        .arg(hexError(hr),hexError(queried)).arg(state));
    return true;
}
bool Capture::closeNative(bool retainSource) {
    m_accept=false;
    if(!d) return true;
    if(m_hooks.open) {if(m_hooks.close) m_hooks.close();}
    QElapsedTimer releaseClock;
    releaseClock.start();
    if(d->callback) d->callback->deactivate();
    bool stopped=true;QJsonObject stopResult;
    if(d->control) {
        OAFilterState preStop=State_Stopped;
        const HRESULT preStopResult=d->control->GetState(0,&preStop);
        const auto events=pendingGraphEvents(d->graph);
        const HRESULT stop=d->control->Stop();OAFilterState state=State_Running;
        const HRESULT queried=d->control->GetState(2000,&state);
        stopped=SUCCEEDED(stop)&&queried==S_OK&&state==State_Stopped;
        stopResult={{"before_stop_state",qint64(preStop)},{"before_stop_hresult",hexError(preStopResult)},{"graph_events",events},
            {"stop_hresult",hexError(stop)},{"state_hresult",hexError(queried)},
            {"state",qint64(state)},{"confirmed_stopped",stopped}};
    }
    if(d->callback&&d->grabber) {
        const HRESULT detached=d->grabber->SetCallback(nullptr,0);
        const auto counts=d->callback->counts();
        stopResult["callbacks"]=counts.value("callbacks");
        stopResult["invalid_sample_buffers"]=counts.value("invalid_sample_buffers");
        stopResult["detach_callback_hresult"]=hexError(detached);
        stopped=stopped&&SUCCEEDED(detached);
    }
    d->controls.close();
    d->controlsAttached=false;
    bool keptSource=false;
    if(stopped&&d->graph) {
        if(d->captureOutput) {
            IPin *peer=nullptr;
            if(SUCCEEDED(d->captureOutput->ConnectedTo(&peer))&&peer) {
                const HRESULT sourceDisconnect=d->graph->Disconnect(d->captureOutput);
                const HRESULT sinkDisconnect=d->graph->Disconnect(peer);
                stopResult["capture_pin_disconnect"]=hexError(sourceDisconnect);
                stopResult["peer_pin_disconnect"]=hexError(sinkDisconnect);
            }
            release(peer);
        }
        if(d->nullRenderer) d->graph->RemoveFilter(d->nullRenderer);
        if(d->grabFilter) d->graph->RemoveFilter(d->grabFilter);
        if(d->tee) d->graph->RemoveFilter(d->tee);
        if(d->source) {
            const HRESULT removed=d->graph->RemoveFilter(d->source);
            stopResult["camera_filter_removed"]=hexError(removed);
            keptSource=retainSource&&removed==S_OK;
        }
    }
    if(!stopResult.isEmpty()) stopResult["source_retained"]=keptSource;
    deleteMedia(d->negotiated);d->negotiated=nullptr;
    release(d->captureOutput);
    release(d->control); release(d->grabber); release(d->builder);
    release(d->nullRenderer); release(d->grabFilter); release(d->tee); release(d->graph); release(d->callback);
    QMutexLocker receiveLock(&m_receiveMutex);
    if(!keptSource) {
        release(d->source);
        d.reset();
    }
    QMutexLocker lock(&m_mutex);
    // Serialize clearing with the final receive/decoder publication. A late
    // callback must not repopulate the decoder after the old graph is gone.
    m_decoder.clear();m_metadataQueue.clear();m_latestOriginal.clear();m_latestOriginalMetadata={};m_latestOriginalBytes=0;
    m_count=0;m_startedNs=0;m_lastReceivedNs=0;m_validSamples=0;m_sequenceAudit={};m_rejectedSamples.clear();
    m_invalidFrames=0;m_metadataDrops=0;m_serialSequenceAudit={};m_serialValidSamples=0;
    if(!stopResult.isEmpty()) {
        stopResult["released_after_ms"]=releaseClock.elapsed();
        m_lastStopResult=stopResult;
    }
    return stopped;
}
bool Capture::running() const {return m_accept.load();}
qint64 Capture::startTextRecording(VideoRecorder::Options options,quint64 session,QString *error) {
    QMutexLocker lock(&m_mutex);
    if(!m_accept.load()||session!=m_captureSession.load())return 0;
    options.startNs=Protocol::monotonicNs();
    return m_recorder.start(options,error)?options.startNs:0;
}
qint64 Capture::stopTextRecording() {
    // Let an in-flight callback publish its pre-stop frame before closing the
    // recorder. The next callback takes its timestamp after the cutoff.
    QMutexLocker lock(&m_receiveMutex);
    const auto boundary=Protocol::monotonicNs();
    m_recorder.stop(boundary);
    return boundary;
}
qint64 Capture::beginSerialFrameCounts() {
    // Finish any callback already in flight before starting the new counters.
    QMutexLocker receiveLock(&m_receiveMutex);
    QMutexLocker lock(&m_mutex);
    m_serialSequenceAudit={};m_serialValidSamples=0;
    return Protocol::monotonicNs();
}
void Capture::receive(const char *data,int bytes,qint64 mediaTime100ns,quint64 sourceGeneration) {
    QMutexLocker receiveLock(&m_receiveMutex);
    const auto generation=m_streamGeneration.load();const auto session=m_captureSession.load();
    if(!m_accept.load()||generation!=m_generation.load()||!data||bytes<=0||(sourceGeneration&&sourceGeneration!=generation))return;
    const qint64 received=Protocol::monotonicNs();
    const QByteArrayView input(data,bytes);
    auto metadata=Protocol::jpegMetadata(input);
    metadata.sampleValidationError=Protocol::mjpgSampleIssue(input,QSize(d->width,d->height));
    metadata.sampleValid=metadata.sampleValidationError.isEmpty();
    metadata.receivedNs=received; metadata.mediaTime100ns=mediaTime100ns;
    QByteArray sample(data,bytes);
    {
        QMutexLocker lock(&m_mutex);
        if(!m_accept.load()||generation!=m_generation.load()||generation!=m_streamGeneration.load()||session!=m_captureSession.load())return;
        m_lastReceivedNs=received;
        metadata.localIndex=++m_count; metadata.captureSession=m_captureSession.load();
        // Reset source counters once per capture session, before its first sample.
        if(metadata.localIndex==1) {m_sequenceAudit={}; m_validSamples=0;m_rejectedSamples.clear();}
        m_sequenceAudit.observe(metadata.sequenceValid,metadata.sequence,metadata.captureSession);
        m_serialSequenceAudit.observe(metadata.sequenceValid,metadata.sequence,metadata.captureSession);
        if(metadata.sampleValid) {++m_validSamples;++m_serialValidSamples;}
        else if(m_rejectedSamples.size()<3) {
            constexpr int maximumEvidenceBytes=2*1024*1024;
            m_rejectedSamples.append({QByteArray(data,qMin(bytes,maximumEvidenceBytes)),metadata,bytes});
        }
        if(m_metadataQueue.size()>=4096) {m_metadataQueue.remove(0); ++m_metadataDrops;}
        m_metadataQueue.append(metadata);
        // Retain the actual current input, including a suspect image that is
        // syntactically valid. Snapshot evidence is separate from the preview.
        constexpr int maximumOriginalBytes=16*1024*1024;
        m_latestOriginal=sample.first(qMin(bytes,maximumOriginalBytes));
        m_latestOriginalMetadata=metadata;m_latestOriginalBytes=bytes;
    }
    // Retain metadata and count every received sample, including rejected JPEGs.
    if(!metadata.sampleValid) {
        const auto rejected=++m_invalidFrames;
        if(rejected<=5||rejected%200==0)
            post(generation,[this,rejected,bytes]{emit sampleRejected(rejected,quint64(bytes));});
        return;
    }
    QMutexLocker lock(&m_mutex);
    if(!m_accept.load()||generation!=m_generation.load()||generation!=m_streamGeneration.load()||session!=m_captureSession.load())return;
    m_recorder.submit(sample,metadata);
    m_decoder.submit(std::move(sample),metadata,d->pixel,d->width,d->height);
}
QByteArray Capture::latestOriginal(Protocol::FrameMetadata *metadata,int *actualBytes) const {
    QMutexLocker lock(&m_mutex);
    if(metadata)*metadata=m_latestOriginalMetadata;
    if(actualBytes)*actualBytes=m_latestOriginalBytes;
    return m_latestOriginal;
}
QJsonObject Capture::health(bool serialConnection) const {
    QMutexLocker lock(&m_mutex);
    const auto &sequence=serialConnection?m_serialSequenceAudit:m_sequenceAudit;
    const auto valid=serialConnection?m_serialValidSamples:m_validSamples;
    auto result=sequence.json();
    result["valid_samples"]=qint64(valid);
    result["invalid_samples"]=qint64(sequence.received-valid);
    result["capture_session"]=qint64(m_captureSession.load());
    result["metadata_queue_dropped"]=qint64(m_metadataDrops.load());
    result["preview"]=m_decoder.health();
    result["last_stop_result"]=m_lastStopResult;
    return result;
}
QJsonObject Capture::receiveDiagnostics(qint64 firstNs,qint64 lastNs) const {
    QVector<RejectedSample> samples;quint64 session;
    {QMutexLocker lock(&m_mutex);samples=m_rejectedSamples;session=m_captureSession.load();}
    QJsonArray rows;
    for(const auto &sample:samples) {
        const auto host=sample.metadata.receivedNs;if(sample.metadata.captureSession!=session||host<firstNs||(lastNs&&host>lastNs))continue;
        auto row=sample.metadata.json();row["sample_bytes"]=sample.actualBytes;row["retained_bytes"]=sample.bytes.size();
        row["raw_complete"]=sample.bytes.size()==sample.actualBytes;row["raw_hex"]=QString::fromLatin1(sample.bytes.toHex());rows.append(row);
    }
    QJsonArray decodeFailures;
    for(const auto &value:m_decoder.rejectedSamples()) {
        const auto row=value.toObject();const auto host=row.value("host_mono_ns").toInteger();
        if(row.value("capture_session").toInteger()==qint64(session)&&host>=firstNs&&(!lastNs||host<=lastNs))decodeFailures.append(row);
    }
    return {{"capture_session",qint64(session)},{"rejected_samples",rows},{"preview_decode_failures",decodeFailures},
        {"retention_note","First 3 rejected samples per capture session, up to 2 MiB each. Filtered by requested host-time range; raw_complete=false means the evidence is truncated."}};
}
QVector<Protocol::FrameMetadata> Capture::takeMetadata() {
    QMutexLocker lock(&m_mutex); QVector<Protocol::FrameMetadata> result; result.swap(m_metadataQueue); return result;
}
QVideoFrame Capture::latest(quint64 *serial,Protocol::FrameMetadata *metadata) const {
    return m_decoder.latest(serial,metadata);
}
