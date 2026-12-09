#pragma once
#include "dshowcapture.h"
#include <algorithm>
#include <cmath>

namespace StreamSettings {
inline bool captureSizeEnabled(QSize size) {
    return size!=QSize(3840,1200);
}
inline bool requiresSourceRestart(const QByteArray &deviceId,QSize size) {
    // SPCA2688 reported a running graph with zero sample callbacks on an
    // in-place switch to these mono sensor modes. Rebinding delivered frames.
    return deviceId.toLower().contains("vid_1bcf&pid_0b15")&&
           (size==QSize(1920,1080)||size==QSize(1280,720)||size==QSize(1280,712));
}
// UVC does not describe the number of lenses. These modes carry two
// horizontally stacked eye images. The manual override remains available.
inline bool stereoSize(QSize size) {
    return size==QSize(3840,1080)||size==QSize(3840,1200)||
           size==QSize(2560,720)||size==QSize(1280,480);
}
inline bool useStereo(int mode,QSize size) {
    return mode==1||(mode==0&&stereoSize(size));
}
inline double preferredFps(const VideoFormat &format) {
    double fps=60.0;
    if(format.maxFrameRate()>0) fps=qMin(fps,format.maxFrameRate());
    if(format.minFrameRate()>0) fps=qMax(fps,format.minFrameRate());
    return fps;
}
inline qint64 frameInterval(const VideoFormat &format,qint64 nativeInterval) {
    if(!std::isfinite(format.targetFps)||format.targetFps<0.01||format.targetFps>10000)
        return nativeInterval;
    const qint64 requested=std::llround(1e7/format.targetFps);
    // UVC modes at 60 FPS commonly advertise exactly 166666 or 166667 ticks.
    if(nativeInterval>0&&qAbs(nativeInterval-requested)<=1) return nativeInterval;
    return requested;
}
inline QList<VideoFormat> formats(const QList<VideoFormat> &native) {
    QList<VideoFormat> result;
    for(auto candidate:native) {
        if(candidate.isNull()||candidate.resolution().isEmpty()||!captureSizeEnabled(candidate.resolution())||
           candidate.pixelFormat().compare("MJPG",Qt::CaseInsensitive)!=0) continue;
        candidate.targetFps=preferredFps(candidate);
        const auto sameSize=[&](const VideoFormat &mode){return mode.size==candidate.size;};
        auto current=std::find_if(result.begin(),result.end(),sameSize);
        if(current==result.end()) {result.append(candidate);continue;}
        const double candidateDistance=qAbs(candidate.targetFps-60.0);
        const double currentDistance=qAbs(current->targetFps-60.0);
        const auto nativeDistance=[](const VideoFormat &mode) {
            return mode.nativeFrameInterval>0 ? qAbs(1e7/mode.nativeFrameInterval-mode.targetFps) : 60.0;
        };
        if(candidateDistance<currentDistance||
           (qFuzzyIsNull(candidateDistance-currentDistance)&&
            (nativeDistance(candidate)<nativeDistance(*current)||
             (qFuzzyIsNull(nativeDistance(candidate)-nativeDistance(*current))&&candidate.capability<current->capability))))
            *current=candidate;
    }
    std::sort(result.begin(),result.end(),[](const VideoFormat &a,const VideoFormat &b) {
        if(a.size.width()!=b.size.width()) return a.size.width()<b.size.width();
        return a.size.height()<b.size.height();
    });
    return result;
}
}
