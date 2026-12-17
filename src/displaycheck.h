#pragma once
#include "videoview.h"
#include <QApplication>
#include <QJsonObject>
#include <QColor>
#include <QPainter>
#include <QBuffer>
#include <QJsonArray>
#include <cmath>
#include "streamsettings.h"
#include "protocols.h"

inline QJsonObject checkAspectFit() {
    QJsonArray cases;
    bool passed=true;
    const auto near=[](QColor a,QColor b) {return qAbs(a.red()-b.red())<12&&qAbs(a.green()-b.green())<12&&qAbs(a.blue()-b.blue())<12;};
    // Large corner patches expose source cropping; the central circle exposes
    // distortion. Probe rendered pixels, including the unused letterbox area.
    const QColor corners[2][4]={
        {QColor("#ff4040"),QColor("#40ff40"),QColor("#4040ff"),QColor("#ffff40")},
        {QColor("#ff40ff"),QColor("#40ffff"),QColor("#ff8040"),QColor("#8040ff")}};
    for(const QSize sourceSize:{QSize(3840,1200),QSize(3840,1080),QSize(2560,720),QSize(1920,1080),QSize(1281,720)}) {
        const bool stereo=sourceSize.width()>2000||sourceSize.width()==1281;
        QImage pixels(sourceSize,QImage::Format_RGB32);pixels.fill(QColor("#343434"));
        {
            QPainter painter(&pixels);
            for(int eye=0;eye<(stereo?2:1);++eye) {
                const int x=eye?sourceSize.width()/2:0;
                const int w=stereo?(eye?sourceSize.width()-x:sourceSize.width()/2):sourceSize.width();
                const int h=sourceSize.height();
                const QRect patches[4]={{x,0,w/5,h/5},{x+w-w/5,0,w/5,h/5},
                    {x,h-h/5,w/5,h/5},{x+w-w/5,h-h/5,w/5,h/5}};
                for(int i=0;i<4;++i)painter.fillRect(patches[i],corners[eye][i]);
                painter.setPen(Qt::NoPen);painter.setBrush(Qt::white);
                painter.drawEllipse(QPointF(x+w/2.0,h/2.0),h*.15,h*.15);
            }
        }
        VideoView view(QStringLiteral("适配检查"));view.setFrameInfo("Frame 123\n2026-12-09T12:34:56.123456Z");view.setFps(60);
        const QVideoFrame frame(pixels);
        for(const QSize tile:{QSize(220,170),QSize(640,420),QSize(960,540),QSize(640,920)}) {
            view.resize(tile);
            for(int sample=0;sample<(stereo?4:1);++sample) {
                const int part=stereo?sample%2:-1;
                const bool swapped=sample>=2;
                const int eye=stereo?int((part==1)!=swapped):0;
                view.setFrame(frame,part,swapped,false);
                const auto screenshot=view.grab().toImage();
                const auto at=[&](QPointF point){return screenshot.pixelColor(
                    qBound(0,int(point.x()*screenshot.devicePixelRatio()),screenshot.width()-1),
                    qBound(0,int(point.y()*screenshot.devicePixelRatio()),screenshot.height()-1));};
                const auto target=view.imageRect(),viewport=view.viewportRect();
                const int eyeW=stereo?(eye?sourceSize.width()-sourceSize.width()/2:sourceSize.width()/2):sourceSize.width();
                bool ok=qAbs(target.width()/target.height()-double(eyeW)/sourceSize.height())<1e-6&&
                    viewport.adjusted(-.01,-.01,.01,.01).contains(target);
                for(int corner=0;corner<4;++corner) {
                    const QPointF point(target.left()+target.width()*(corner%2?.95:.05),
                                        target.top()+target.height()*(corner/2?.95:.05));
                    ok=ok&&near(at(point),corners[eye][corner]);
                }
                const double radius=target.height()*.15;
                for(const QPointF offset:{QPointF(radius*.7,0),QPointF(0,radius*.7),
                                         QPointF(-radius*.7,0),QPointF(0,-radius*.7)})
                    ok=ok&&near(at(target.center()+offset),Qt::white);
                for(const QPointF offset:{QPointF(radius*1.3,0),QPointF(0,radius*1.3)})
                    ok=ok&&!near(at(target.center()+offset),Qt::white);
                const auto letterbox=target.top()-viewport.top()>4?
                    QPointF(viewport.center().x(),viewport.top()+2):
                    target.left()-viewport.left()>4?QPointF(viewport.left()+2,viewport.center().y()):QPointF(-1,-1);
                view.setFrame(frame,part,swapped,true);
                const auto gridScreenshot=view.grab().toImage();
                if(letterbox.x()>=0) {
                    const auto color=gridScreenshot.pixelColor(int(letterbox.x()*gridScreenshot.devicePixelRatio()),
                                                              int(letterbox.y()*gridScreenshot.devicePixelRatio()));
                    ok=ok&&near(color,QColor("#151515"));
                }
                passed=passed&&ok;
                cases.append(QJsonObject{{"source_width",sourceSize.width()},{"source_height",sourceSize.height()},
                    {"tile_width",tile.width()},{"tile_height",tile.height()},{"eye",eye},{"swapped",swapped},{"passed",ok}});
            }
        }
    }
    VideoView left("L"),right("R"),depth("Depth");
    VideoWorkspace workspace(&left,&right,&depth);
    workspace.resize(1300,1100);workspace.show();
    bool workspaceOk=true;
    for(const QSize eyeSize:{QSize(1920,1200),QSize(1920,1080),QSize(1280,720),QSize(1920,1200)}) {
        workspace.setStereo(true);
        for(auto *view:{&left,&right,&depth})view->setReferenceSize(eyeSize);
        QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        const auto visible=left.imageRect();
        workspaceOk=workspaceOk&&left.mapTo(&workspace,QPoint()).x()<right.mapTo(&workspace,QPoint()).x()&&
            !depth.isVisible()&&
            qAbs(visible.width()/visible.height()-double(eyeSize.width())/eyeSize.height())<1e-6&&
            left.width()+right.width()+8>=workspace.width()-2&&
            left.height()>=workspace.height()-2;
        QImage test(eyeSize/4,QImage::Format_RGB32);test.fill(Qt::blue);depth.setImage(test);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        workspaceOk=workspaceOk&&depth.isVisible()&&depth.imageRect().height()>300&&
            left.mapTo(&workspace,QPoint()).y()<depth.mapTo(&workspace,QPoint()).y();
        depth.clear();
    }
    workspace.resize(1440,540);
    QImage test(480,270,QImage::Format_RGB32);test.fill(Qt::blue);depth.setImage(test);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    workspaceOk=workspaceOk&&left.y()<right.y()&&depth.imageRect().height()>400;
    workspace.selector()->setCurrentIndex(VideoWorkspace::Depth);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    workspaceOk=workspaceOk&&!left.isVisible()&&depth.isVisible();
    depth.clear();workspace.setStereo(false);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    workspaceOk=workspaceOk&&left.isVisible()&&!right.isVisible()&&!depth.isVisible()&&left.width()>=workspace.width()-2;
    // Child views were stack-allocated; release their parent before workspace
    // teardown, while still exercising the production layout.
    for(auto *view:{&left,&right,&depth})view->setParent(nullptr);
    return {{"cases",cases},{"workspace_resolution_switch",workspaceOk},{"passed",passed&&workspaceOk}};
}

// A deterministic display check uses generated pixels, never a substitute for
// a hardware capture test. It catches wrong-eye clipping and swap regressions.
inline QJsonObject checkDisplay() {
    QImage source(3840,1080,QImage::Format_RGB32);
    source.fill(QColor(220,35,45));
    {QPainter p(&source); p.fillRect(1920,0,1920,1080,QColor(25,160,220));}
    QVideoFrame frame(source);
    const auto decoded=frame.toImage();
    VideoView view(QStringLiteral("Synthetic display check")); view.resize(640,420);
    const auto logicalPixel=[](const QImage &image,int x,int y) {
        return image.pixelColor(int(x*image.devicePixelRatio()),int(y*image.devicePixelRatio()));
    };
    const auto sample=[&](int part,bool swapped) {
        view.setFrame(frame,part,swapped,false);
        return logicalPixel(view.grab().toImage(),320,220);
    };
    const auto near=[](QColor a,QColor b) {return qAbs(a.red()-b.red())<10&&qAbs(a.green()-b.green())<10&&qAbs(a.blue()-b.blue())<10;};
    const bool left=near(sample(0,false),QColor(220,35,45));
    const bool right=near(sample(1,false),QColor(25,160,220));
    const bool swap=near(sample(0,true),QColor(25,160,220))&&near(sample(1,true),QColor(220,35,45));
    QByteArray jpeg; QBuffer output(&jpeg); output.open(QIODevice::WriteOnly);
    const bool encoded=source.save(&output,"JPG"); const auto fromJpeg=QImage::fromData(jpeg,"JPG");
    const bool jpegOk=encoded&&fromJpeg.size()==source.size()&&near(fromJpeg.pixelColor(500,500),QColor(220,35,45));
    const auto ppsBlob=QByteArray::fromHex("41564931000101010078007800000000000050505331d1caa032a4e20a00100900004c004a001f847c00110003064a7db1004a7db100dc02dc020e0e1306");
    QByteArray segment=QByteArray::fromHex("ffe0"); const int segmentLength=ppsBlob.size()+2; segment.append(char(segmentLength>>8)); segment.append(char(segmentLength&255)); segment+=ppsBlob;
    auto taggedJpeg=jpeg; taggedJpeg.insert(2,segment);
    const auto taggedImage=QImage::fromData(taggedJpeg,"JPG"); const auto taggedMetadata=Protocol::jpegMetadata(taggedJpeg);
    const bool metadataAndImage=!taggedImage.isNull()&&taggedImage.size()==source.size()&&taggedMetadata.sequenceValid&&taggedMetadata.sequence==2320&&taggedMetadata.unixUs()==1796083281713380LL;
    view.clear(); const auto empty=view.grab().toImage();
    const auto cleared=logicalPixel(empty,20,70);
    const bool clear=!near(cleared,QColor(220,35,45))&&!near(cleared,QColor(25,160,220));
    view.setFrame(frame,-1,false,false); const auto mono=view.grab().toImage();
    const bool monoComplete=near(logicalPixel(mono,100,220),QColor(220,35,45))&&near(logicalPixel(mono,540,220),QColor(25,160,220));
    QList<VideoFormat> modes;
    for(const auto &size:StreamSettings::resolutions()) modes.append({size,30,60,"MJPG",int(modes.size())});
    modes.append({{3840,1080},30,60,"MJPG",99});
    modes.append({{3840,1080},30,30,"MJPG",100});
    modes.append({{3840,1080},2,60,"YUY2",101});
    modes.append({{4096,2160},30,60,"MJPG",102});
    const auto filtered=StreamSettings::formats(modes);
    bool formatsOk=filtered.size()==8;
    for(const auto &mode:filtered) formatsOk=formatsOk&&mode.pixelFormat()=="MJPG"&&qFuzzyCompare(mode.targetFps,60.0)&&mode.capability<99;
    const auto slow=StreamSettings::formats({{{1920,1080},15,30,"MJPG",0}});
    formatsOk=formatsOk&&slow.size()==1&&qFuzzyCompare(slow.first().targetFps,30.0);
    const bool layoutOk=StreamSettings::useStereo(0,{3840,1080})&&StreamSettings::useStereo(0,{3840,1200})&&
        StreamSettings::useStereo(0,{2560,720})&&!StreamSettings::useStereo(0,{1920,1080})&&
        !StreamSettings::useStereo(0,{1280,720})&&StreamSettings::useStereo(1,{1920,1080})&&!StreamSettings::useStereo(2,{3840,1080});
    const auto aspectFit=checkAspectFit();
    return {{"synthetic_only",true},{"source_width",3840},{"source_height",1080},{"image_conversion",!decoded.isNull()},
            {"left_crop",left},{"right_crop",right},{"swap",swap},{"clear",clear},{"jpeg_codec",jpegOk},
            {"mono_complete_frame",monoComplete},{"resolution_filter_and_dedup",formatsOk},{"automatic_layout",layoutOk},
            {"original_jpeg_metadata_and_decode",metadataAndImage},
            {"aspect_fit",aspectFit},
            {"passed",left&&right&&swap&&clear&&jpegOk&&monoComplete&&formatsOk&&layoutOk&&metadataAndImage&&!decoded.isNull()&&aspectFit["passed"].toBool()}};
}
