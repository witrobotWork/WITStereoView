#include "handpanel.h"
#include <QApplication>
#include <QPushButton>
#include <QComboBox>
#include <QTabBar>
#include <QLabel>
#include <QTemporaryDir>
#include <QFile>
#include <QThread>
#include <QJsonDocument>
#include <QJsonArray>
#include <QPainter>
#include <QtEndian>
#include <cstdio>
#include <stdexcept>
#include <functional>
#include <fcntl.h>
#include <io.h>

namespace {
void require(bool condition,const char *text){if(!condition)throw std::runtime_error(text);}
void pump(int ms){QElapsedTimer c;c.start();while(c.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(2);}}
void until(const std::function<bool()> &condition){QElapsedTimer c;c.start();while(!condition()&&c.elapsed()<10000)pump(5);require(condition(),"timeout");}
void emitJson(QJsonObject o){const auto b=QJsonDocument(o).toJson(QJsonDocument::Compact)+'\n';std::fwrite(b.data(),1,b.size(),stdout);std::fflush(stdout);}
int fakeWorker(){
    _setmode(_fileno(stdin),_O_BINARY);_setmode(_fileno(stdout),_O_BINARY);
    emitJson({{"event","ready"}});
    char prefix[8];
    while(std::fread(prefix,1,8,stdin)==8){
        const auto hs=qFromLittleEndian<quint32>(prefix),js=qFromLittleEndian<quint32>(prefix+4);
        QByteArray header(int(hs),Qt::Uninitialized),jpeg(int(js),Qt::Uninitialized);
        if(std::fread(header.data(),1,hs,stdin)!=hs||std::fread(jpeg.data(),1,js,stdin)!=js)return 2;
        const auto request=QJsonDocument::fromJson(header).object();
        QThread::msleep(180);
        QJsonArray points;for(int i=0;i<21;++i)points.append(QJsonArray{.3+i*.01,.4,0});
        QJsonObject hand{{"landmarks",points},{"gesture","Thumb_Up"},{"gesture_score",.9},{"handedness","Left"}};
        QJsonArray eyes;int offset=0;
        for(const auto &v:request["images"].toArray()){
            const auto spec=v.toObject();const int w=spec["width"].toInt(),h=spec["height"].toInt();
            const QImage image(reinterpret_cast<const uchar*>(jpeg.constData()+offset),w,h,w*3,QImage::Format_RGB888);
            const auto color=image.pixelColor(w/2,h/2);offset+=w*h*3;
            eyes.append(QJsonObject{{"eye",spec["eye"]},{"hands",QJsonArray{hand}},
                {"input_red",color.red()},{"input_blue",color.blue()}});
        }
        emitJson({{"event","result"},{"id",request["id"]},{"hands",QJsonArray{hand}},{"eyes",eyes},{"inference_ms",180},
            {"input_red",eyes[0].toObject()["input_red"]},{"input_blue",eyes[0].toObject()["input_blue"]}});
    }
    return 0;
}
}
int main(int argc,char **argv){
    QApplication app(argc,argv);
    if(app.arguments().contains("--fake-hand"))return fakeWorker();
    try{
        QTemporaryDir temp;QFile model(temp.path()+"/fixture.task");require(model.open(QIODevice::WriteOnly),"fixture");model.write("fake model");model.close();
        HandPanel panel(nullptr,app.applicationFilePath(),{"--fake-hand"},model.fileName());
        require(!panel.active()&&panel.result().isEmpty(),"opening page must not start inference");
        QImage pixels(402,201,QImage::Format_RGB32);pixels.fill(Qt::red);{QPainter p(&pixels);p.fillRect(201,0,201,201,Qt::blue);}
        Protocol::FrameMetadata metadata;metadata.captureSession=10;metadata.localIndex=1;metadata.sequenceValid=true;metadata.sequence=42;
        metadata.frameTimeValid=true;metadata.asciiUnixUs=1796083200000000LL;
        panel.findChild<QPushButton*>("handStart")->click();
        until([&]{return panel.findChild<QLabel*>("handStatus")->text().contains(QStringLiteral("模型就绪"));});
        panel.submit(QVideoFrame(pixels),metadata,true,false,true);
        until([&]{return !panel.result().isEmpty();});
        auto pair=panel.result()["eyes"].toArray();
        require(pair.size()==2&&pair[0].toObject()["input_red"].toInt()>200&&pair[1].toObject()["input_blue"].toInt()>200,"both eyes from same stereo frame");
        require(panel.result()["source_eye"]=="both","stereo source label");
        panel.invalidate("mono fallback");panel.submit(QVideoFrame(pixels),metadata,false,false,true);
        until([&]{return !panel.result().isEmpty();});
        require(panel.result()["eyes"].toArray().size()==1&&panel.result()["source_eye"]=="mono","both mode gracefully falls back for mono camera");
        panel.invalidate("test pending");panel.submit(QVideoFrame(pixels),metadata,true,false,true);
        // Changing the source while inference is in flight invalidates that result.
        panel.findChild<QComboBox*>("handEye")->setCurrentIndex(1);pump(350);
        require(panel.result().isEmpty(),"old-eye result must not appear after switching input");
        panel.submit(QVideoFrame(pixels),metadata,true,false,true);
        until([&]{return !panel.result().isEmpty();});
        auto result=panel.result();
        require(result["input_blue"].toInt()>200&&result["input_red"].toInt()<30,"crop physical right half");
        require(result["source_frame"].toObject()["device_frame_seq"].toInteger()==42,"keep exact input metadata");
        require(result["hands"].toArray()[0].toObject()["landmarks"].toArray().size()==21,"21 landmark overlay");
        panel.invalidate("swap");panel.submit(QVideoFrame(pixels),metadata,true,true,true);
        until([&]{return !panel.result().isEmpty();});
        require(panel.result()["input_red"].toInt()>200&&panel.result()["source_half"]=="left_half","swap applies consistently to algorithm input");
        panel.invalidate("mono");pump(110);panel.submit(QVideoFrame(pixels),metadata,false,false,true);
        require(panel.result().isEmpty()&&panel.findChild<QLabel*>("handStatus")->text().contains(QStringLiteral("单目")),"no invented right eye for mono input");
        panel.findChild<QComboBox*>("handEye")->setCurrentIndex(0);pump(110);
        panel.submit(QVideoFrame(pixels),metadata,false,false,false);
        auto newer=metadata;newer.localIndex=2;newer.sequence=99;
        panel.submit(QVideoFrame(pixels),newer,false,false,false);
        until([&]{return !panel.result().isEmpty();});
        require(panel.result()["source_frame"].toObject()["device_frame_seq"].toInteger()==42,"busy inference keeps original frame identity");
        panel.submit(QVideoFrame(pixels),newer,false,false,false);
        until([&]{return panel.result()["source_frame"].toObject()["device_frame_seq"].toInteger()==99;});
        require(panel.result()["result_fps"].toDouble()>0,"FPS measured from distinct completed results");
        ++newer.localIndex;panel.submit(QVideoFrame(pixels),newer,false,false,false);
        auto *algorithm=panel.findChild<QTabBar*>("algorithmModel");
        algorithm->setCurrentIndex(1);
        require(!panel.active()&&panel.result().isEmpty()&&panel.findChild<QLabel*>("handStatus")->text().contains(QStringLiteral("模型已切换")),"YOLO model switch stops hand inference");
        algorithm->setCurrentIndex(2);
        require(!panel.active()&&panel.findChild<QLabel*>("handStatus")->text().contains(QStringLiteral("模型已切换")),"pose switch waits for manual start");
        algorithm->setCurrentIndex(0);
        panel.invalidate("disconnect");require(panel.result().isEmpty(),"disconnect clears stale skeleton");
        panel.stop();until([&]{return panel.findChild<QPushButton*>("handStart")->isEnabled();});
        require(!panel.active(),"stop worker");
        HandPanel missing(nullptr,temp.path()+"/missing.exe",{},model.fileName());
        missing.findChild<QPushButton*>("handStart")->click();
        require(!missing.active(),"missing worker does not activate");
        std::puts("PASS: hand worker lifecycle, no auto start, exact image/metadata, eye crop/swap, in-flight stale suppression, mono guard, bounded requests, disconnect cleanup");
        return 0;
    }catch(const std::exception &e){std::fprintf(stderr,"FAIL: %s\n",e.what());return 1;}
}
