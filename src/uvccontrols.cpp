#include "uvccontrols.h"
#ifdef Q_OS_WIN
#include <windows.h>
#include <dshow.h>
#include <ocidl.h>
#endif

struct UvcControls::Impl {
#ifdef Q_OS_WIN
    IBaseFilter *filter=nullptr;
    IAMCameraControl *camera=nullptr;
    IAMVideoProcAmp *amp=nullptr;
    bool com=false;
#endif
};
UvcControls::UvcControls():d(std::make_unique<Impl>()) {
#ifdef Q_OS_WIN
    d->com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
#endif
}
UvcControls::~UvcControls() {
    close();
#ifdef Q_OS_WIN
    if (d->com) CoUninitialize();
#endif
}
void UvcControls::close() {
#ifdef Q_OS_WIN
    if(d->camera) d->camera->Release();
    if(d->amp) d->amp->Release();
    if(d->filter) d->filter->Release();
    d->camera=nullptr; d->amp=nullptr; d->filter=nullptr;
#endif
}
#ifdef Q_OS_WIN
bool UvcControls::attachCaptureFilter(IBaseFilter *filter,QString *error) {
    if(!filter) {if(error)*error=QStringLiteral("采集设备接口为空");return false;}
    // Reuse the live source. A second BindToObject can open the same physical
    // UVC device again while its first filter is already streaming.
    filter->AddRef();close();d->filter=filter;
    d->filter->QueryInterface(IID_IAMCameraControl,reinterpret_cast<void**>(&d->camera));
    d->filter->QueryInterface(IID_IAMVideoProcAmp,reinterpret_cast<void**>(&d->amp));
    if(error)error->clear();
    return true;
}
#endif
bool UvcControls::open(const QByteArray &qtId,const QString &name,QString *error) {
    close();
#ifdef Q_OS_WIN
    ICreateDevEnum *dev=nullptr;
    IEnumMoniker *enumerator=nullptr;
    HRESULT hr=CoCreateInstance(CLSID_SystemDeviceEnum,nullptr,CLSCTX_INPROC_SERVER,IID_ICreateDevEnum,reinterpret_cast<void**>(&dev));
    if(FAILED(hr)) { *error=QStringLiteral("无法枚举 DirectShow 设备"); return false; }
    hr=dev->CreateClassEnumerator(CLSID_VideoInputDeviceCategory,&enumerator,0);
    dev->Release();
    if(hr!=S_OK || !enumerator) { *error=QStringLiteral("没有 DirectShow 摄像头"); return false; }
    IMoniker *moniker=nullptr,*exact=nullptr,*byName=nullptr;
    int nameMatches=0;
    const QString id=QString::fromUtf8(qtId).toLower();
    while(enumerator->Next(1,&moniker,nullptr)==S_OK) {
        IPropertyBag *bag=nullptr;
        if(SUCCEEDED(moniker->BindToStorage(nullptr,nullptr,IID_IPropertyBag,reinterpret_cast<void**>(&bag)))) {
            VARIANT n,path; VariantInit(&n); VariantInit(&path);
            bag->Read(L"FriendlyName",&n,nullptr); bag->Read(L"DevicePath",&path,nullptr);
            QString friendly=n.vt==VT_BSTR ? QString::fromWCharArray(n.bstrVal) : QString();
            QString devicePath=path.vt==VT_BSTR ? QString::fromWCharArray(path.bstrVal).toLower() : QString();
            if(!devicePath.isEmpty() && (id==devicePath || id.contains(devicePath))) {
                if(exact) exact->Release();
                exact=moniker; exact->AddRef();
            }
            if(friendly==name) { ++nameMatches; if(byName) byName->Release(); byName=moniker; byName->AddRef(); }
            VariantClear(&n); VariantClear(&path); bag->Release();
        }
        moniker->Release();
    }
    enumerator->Release();
    IMoniker *selected=exact ? exact : (nameMatches==1 ? byName : nullptr);
    if(selected) hr=selected->BindToObject(nullptr,nullptr,IID_IBaseFilter,reinterpret_cast<void**>(&d->filter));
    if(exact) exact->Release();
    if(byName) byName->Release();
    if(!selected || FAILED(hr) || !d->filter) { *error=QStringLiteral("设备参数接口无法匹配或绑定，HRESULT=0x%1").arg(quint32(hr),8,16,QChar('0')); return false; }
    d->filter->QueryInterface(IID_IAMCameraControl,reinterpret_cast<void**>(&d->camera));
    d->filter->QueryInterface(IID_IAMVideoProcAmp,reinterpret_cast<void**>(&d->amp));
    return true;
#else
    Q_UNUSED(qtId); Q_UNUSED(name); *error=QStringLiteral("此版本的 UVC 参数面板仅支持 Windows"); return false;
#endif
}
QVector<UvcProperty> UvcControls::properties() const {
    QVector<UvcProperty> result;
#ifdef Q_OS_WIN
    const auto add=[&](bool camera,long id,const QString &name,const QString &unit=QStringLiteral("驱动单位")) {
        UvcProperty p; p.name=name; p.unit=unit; p.id=id; p.camera=camera;
        long caps=0,flags=0;
        HRESULT range=camera ? (d->camera ? d->camera->GetRange(id,&p.minimum,&p.maximum,&p.step,&p.defaultValue,&caps) : E_NOINTERFACE)
                             : (d->amp ? d->amp->GetRange(id,&p.minimum,&p.maximum,&p.step,&p.defaultValue,&caps) : E_NOINTERFACE);
        if(FAILED(range) || p.minimum>p.maximum) return;
        HRESULT read=camera ? d->camera->Get(id,&p.value,&flags) : d->amp->Get(id,&p.value,&flags);
        if(FAILED(read)) return;
        p.step=qMax(1L,p.step); p.autoSupported=(caps&1)!=0; p.manualSupported=(caps&2)!=0; p.automatic=(flags&1)!=0;
        result.push_back(p);
    };
    add(true,CameraControl_Exposure,QStringLiteral("曝光时间"),QStringLiteral("log₂ 秒"));
    add(false,VideoProcAmp_Gain,QStringLiteral("增益"));
    add(false,VideoProcAmp_Brightness,QStringLiteral("亮度"));
    add(false,VideoProcAmp_Contrast,QStringLiteral("对比度"));
    add(false,VideoProcAmp_Saturation,QStringLiteral("饱和度"));
    add(false,VideoProcAmp_Sharpness,QStringLiteral("锐度"));
    add(false,VideoProcAmp_Gamma,QStringLiteral("伽马"));
    add(false,VideoProcAmp_WhiteBalance,QStringLiteral("白平衡"),QStringLiteral("K / 驱动单位"));
    add(false,VideoProcAmp_Hue,QStringLiteral("色调"));
    add(false,VideoProcAmp_BacklightCompensation,QStringLiteral("背光补偿"));
    add(true,CameraControl_Focus,QStringLiteral("对焦"));
    add(true,CameraControl_Zoom,QStringLiteral("变焦"));
    add(true,CameraControl_Iris,QStringLiteral("光圈"));
#endif
    return result;
}
bool UvcControls::set(UvcProperty &p,long value,bool automatic,QString *error) {
#ifdef Q_OS_WIN
    if((automatic && !p.autoSupported) || (!automatic && !p.manualSupported)) { *error=QStringLiteral("驱动不支持此控制模式"); return false; }
    value=qBound(p.minimum,value,p.maximum);
    value=p.minimum+((value-p.minimum)/p.step)*p.step;
    const long flags=automatic ? 1L : 2L;
    HRESULT hr=p.camera ? (d->camera ? d->camera->Set(p.id,value,flags) : E_NOINTERFACE)
                        : (d->amp ? d->amp->Set(p.id,value,flags) : E_NOINTERFACE);
    if(FAILED(hr)) { *error=QStringLiteral("驱动拒绝设置 %1，HRESULT=0x%2").arg(p.name).arg(quint32(hr),8,16,QChar('0')); return false; }
    long actual=0,actualFlags=0;
    hr=p.camera ? d->camera->Get(p.id,&actual,&actualFlags) : d->amp->Get(p.id,&actual,&actualFlags);
    if(FAILED(hr)) { *error=QStringLiteral("设置已发送，但驱动回读失败"); return false; }
    p.value=actual; p.automatic=(actualFlags&1)!=0;
    if(p.automatic!=automatic || (!automatic && actual!=value)) { *error=QStringLiteral("驱动回读与请求不一致，已显示实际值"); return false; }
    return true;
#else
    Q_UNUSED(p); Q_UNUSED(value); Q_UNUSED(automatic); *error=QStringLiteral("不支持的平台"); return false;
#endif
}
bool UvcControls::showPropertyPages(quintptr parent,QString *error) {
#ifdef Q_OS_WIN
    ISpecifyPropertyPages *pages=nullptr;
    if(!d->filter || FAILED(d->filter->QueryInterface(IID_ISpecifyPropertyPages,reinterpret_cast<void**>(&pages)))) { *error=QStringLiteral("此驱动未提供原生属性页"); return false; }
    CAUUID ids{}; HRESULT hr=pages->GetPages(&ids);
    if(SUCCEEDED(hr)) { IUnknown *object=d->filter; hr=OleCreatePropertyFrame(reinterpret_cast<HWND>(parent),0,0,L"相机原生属性",1,&object,ids.cElems,ids.pElems,0,0,nullptr); }
    CoTaskMemFree(ids.pElems); pages->Release();
    if(FAILED(hr)) { *error=QStringLiteral("无法打开相机原生属性页"); return false; }
    return true;
#else
    Q_UNUSED(parent); *error=QStringLiteral("不支持的平台"); return false;
#endif
}
