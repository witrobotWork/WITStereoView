#pragma once
#include "dshowcapture.h"
#include <algorithm>

namespace StreamSettings {
inline QList<QSize> resolutions() {
    return {{1920,1080},{3840,1080},{1920,1192},{1920,1200},
            {3840,1200},{1280,712},{1280,720},{2560,720}};
}
// UVC does not describe the number of lenses. For this camera's supported
// modes, these are the known horizontal stereo frame sizes. Manual override
// remains available for cameras with a different packing convention.
inline bool stereoSize(QSize size) {
    return size==QSize(3840,1080)||size==QSize(3840,1200)||size==QSize(2560,720);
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
inline QList<VideoFormat> formats(const QList<VideoFormat> &native) {
    QList<VideoFormat> result;
    for(const auto &size:resolutions()) {
        VideoFormat best;
        for(auto candidate:native) {
            if(candidate.resolution()!=size||candidate.pixelFormat().compare("MJPG",Qt::CaseInsensitive)!=0) continue;
            candidate.targetFps=preferredFps(candidate);
            if(best.isNull()||qAbs(candidate.targetFps-60)<qAbs(best.targetFps-60)||
               (qFuzzyCompare(candidate.targetFps,best.targetFps)&&candidate.capability<best.capability)) best=candidate;
        }
        if(!best.isNull()) result.append(best);
    }
    return result;
}
}
