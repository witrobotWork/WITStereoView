#include "samplegrabberinterop.h"
#include "uvccontrols.h"
#include <cstdio>

using namespace DirectShowInterop;

int main()
{
    const HRESULT initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(initialized)) return 1;
    int failures=0;
    for(int attempt=0;attempt<25;++attempt) {
        IBaseFilter *filter=nullptr;
        SampleGrabber *grabber=nullptr;
        HRESULT hr=CoCreateInstance(GrabberClass,nullptr,CLSCTX_INPROC_SERVER,
                                   IID_IBaseFilter,reinterpret_cast<void**>(&filter));
        if(SUCCEEDED(hr)) hr=filter->QueryInterface(GrabberId,reinterpret_cast<void**>(&grabber));
        if(FAILED(hr)||!grabber) {
            std::fprintf(stderr,"Sample Grabber COM creation failed: %08lx\n",static_cast<unsigned long>(hr));
            if(filter) filter->Release();
            ++failures;
            break;
        }
        AM_MEDIA_TYPE media{};
        media.majortype=MEDIATYPE_Video;
        media.subtype=MEDIASUBTYPE_MJPG;
        media.formattype=FORMAT_VideoInfo;
        const auto check=[&](const char *operation,HRESULT result) {
            if(FAILED(result)) {
                std::fprintf(stderr,"%s failed: %08lx\n",operation,static_cast<unsigned long>(result));
                ++failures;
            }
        };
        check("SetMediaType",grabber->SetMediaType(&media));
        check("SetOneShot",grabber->SetOneShot(FALSE));
        check("SetBufferSamples",grabber->SetBufferSamples(FALSE));
        check("SetCallback",grabber->SetCallback(nullptr,0));
        UvcControls controls;QString controlError;
        if(!controls.attachCaptureFilter(filter,&controlError)||!controls.attachCaptureFilter(filter,&controlError)) {
            std::fprintf(stderr,"Attach active capture filter failed\n");++failures;
        }
        // The controls object must keep the exact active filter alive without
        // opening another device, including when the caller releases its refs.
        grabber->Release();filter->Release();
        IBaseFilter *retained=nullptr;
        const auto attached=filter->QueryInterface(IID_IBaseFilter,reinterpret_cast<void **>(&retained));
        if(FAILED(attached)||!retained) {std::fprintf(stderr,"Active filter lifetime was not retained\n");++failures;}
        if(retained)retained->Release();
        controls.close();controls.close();
    }
    CoUninitialize();
    std::printf("Sample Grabber and shared-control COM regression: %s\n",failures?"FAIL":"PASS (25 cycles)");
    return failures?1:0;
}
