#pragma once
#include "videoview.h"
#include <QApplication>
#include <QJsonObject>
#include <QColor>
#include <QPainter>
#include <QBuffer>
#include "streamsettings.h"
#include "protocols.h"

// A deterministic display check uses generated pixels, never a substitute for
// a hardware capture test. It catches wrong-eye clipping and swap regressions.
inline QJsonObject checkDisplay() {
    QImage source(3840,1080,QImage::Format_RGB32);
    source.fill(QColor(220,35,45));
    {QPainter p(&source); p.fillRect(1920,0,1920,1080,QColor(25,160,220));}
    QVideoFrame frame(source);
    const auto decoded=frame.toImage();
    VideoView view(QStringLiteral("Synthetic display check")); view.resize(640,420);
    const auto sample=[&](int part,bool swapped) {
        view.setFrame(frame,part,swapped,false);
        return view.grab().toImage().pixelColor(320,220);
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
    const auto cleared=empty.pixelColor(20,70);
    const bool clear=!near(cleared,QColor(220,35,45))&&!near(cleared,QColor(25,160,220));
    view.setFrame(frame,-1,false,false); const auto mono=view.grab().toImage();
    const bool monoComplete=near(mono.pixelColor(100,220),QColor(220,35,45))&&near(mono.pixelColor(540,220),QColor(25,160,220));
    const QList<QSize> modesToTest={{2560,720},{1280,7200},{640,472},{640,480},{1280,480},
        {1920,1092},{1920,1072},{1920,1080},{1920,1192},{1920,1200},{1280,712},{1280,720},{3840,1080},{3840,1200}};
    QList<VideoFormat> modes;
    for(const auto &size:modesToTest) modes.append({size,30,60,"MJPG",int(modes.size()),60.0,166666});
    modes.append({{3840,1080},30,60,"MJPG",99,60.0,333333});
    modes.append({{3840,1080},30,30,"MJPG",100,60.0,333333});
    modes.append({{1024,768},2,60,"YUY2",101});
    modes.append({{4096,2160},30,60,"MJPG",102,60.0,166666});
    const auto filtered=StreamSettings::formats(modes);
    const QByteArray spca="USB#VID_1BCF&PID_0B15&MI_00";
    const bool sourceRestartOk=StreamSettings::requiresSourceRestart(spca,{1280,720})&&
        StreamSettings::requiresSourceRestart(spca,{1280,712})&&
        StreamSettings::requiresSourceRestart(spca,{1920,1080})&&
        !StreamSettings::requiresSourceRestart(spca,{1280,480})&&
        !StreamSettings::requiresSourceRestart("USB#VID_1234&PID_5678",{1280,720});
    bool formatsOk=filtered.size()==modesToTest.size()&&!StreamSettings::captureSizeEnabled({3840,1200})&&sourceRestartOk;
    for(const auto &mode:filtered)
        formatsOk=formatsOk&&mode.pixelFormat()=="MJPG"&&qFuzzyCompare(mode.targetFps,60.0)&&
          mode.size!=QSize(3840,1200)&&mode.capability!=99&&mode.capability!=100&&
          StreamSettings::frameInterval(mode,166666)==166666;
    const auto slow=StreamSettings::formats({{{1920,1080},15,30,"MJPG",0}});
    formatsOk=formatsOk&&slow.size()==1&&qFuzzyCompare(slow.first().targetFps,30.0)&&
        slow.first().size==QSize(1920,1080);
    const bool layoutOk=StreamSettings::useStereo(0,{3840,1080})&&StreamSettings::useStereo(0,{3840,1200})&&
        StreamSettings::useStereo(0,{2560,720})&&StreamSettings::useStereo(0,{1280,480})&&
        !StreamSettings::useStereo(0,{1920,1080})&&!StreamSettings::useStereo(0,{1920,1092})&&
        !StreamSettings::useStereo(0,{1280,7200})&&!StreamSettings::useStereo(0,{1280,720})&&
        StreamSettings::useStereo(1,{1920,1080})&&!StreamSettings::useStereo(2,{3840,1080});
    return {{"synthetic_only",true},{"source_width",3840},{"source_height",1080},{"image_conversion",!decoded.isNull()},
            {"left_crop",left},{"right_crop",right},{"swap",swap},{"clear",clear},{"jpeg_codec",jpegOk},
            {"mono_complete_frame",monoComplete},{"resolution_filter_and_dedup",formatsOk},{"automatic_layout",layoutOk},
            {"original_jpeg_metadata_and_decode",metadataAndImage},
            {"passed",left&&right&&swap&&clear&&jpegOk&&monoComplete&&formatsOk&&layoutOk&&metadataAndImage&&!decoded.isNull()}};
}
