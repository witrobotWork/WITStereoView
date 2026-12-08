#include <windows.h>
#include <dshow.h>
#include <cstdio>
namespace {
struct GrabberCallback : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double,IMediaSample*)=0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double,BYTE*,long)=0;
};
struct SampleGrabber : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL)=0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE*)=0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL)=0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long*,long*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample**)=0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(GrabberCallback*,long)=0;
};

}
int main(){
 CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
 const CLSID cls={0xC1F400A0,0x3F08,0x11D3,{0x9F,0x0B,0x00,0x60,0x08,0x03,0x9E,0x37}};
 const IID iid={0x6B652FFF,0x11FE,0x4FCE,{0x92,0xAD,0x02,0x66,0xB5,0xD7,0xC7,0x8F}};
 SampleGrabber* g=nullptr;
 HRESULT hr=CoCreateInstance(cls,nullptr,CLSCTX_INPROC_SERVER,iid,(void**)&g);
 printf("create=%08lx\n",(unsigned long)hr);fflush(stdout);if(FAILED(hr))return 2;
 AM_MEDIA_TYPE mt{};mt.majortype=MEDIATYPE_Video;mt.subtype=MEDIASUBTYPE_MJPG;mt.formattype=FORMAT_VideoInfo;
 puts("before SetMediaType");fflush(stdout);hr=g->SetMediaType(&mt);
 printf("SetMediaType=%08lx\n",(unsigned long)hr);fflush(stdout);
 hr=g->SetOneShot(FALSE);printf("SetOneShot=%08lx\n",(unsigned long)hr);fflush(stdout);
 hr=g->SetBufferSamples(FALSE);printf("SetBufferSamples=%08lx\n",(unsigned long)hr);fflush(stdout);
 g->SetCallback(nullptr,0);g->Release();CoUninitialize();puts("PASS");return 0;
}
