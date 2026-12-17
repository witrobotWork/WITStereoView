#include "depthpanel.h"
#include "previewdecoder.h"
#include "jpegdecode.h"
#include <QBuffer>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <thread>
#include <QDir>
#include <QJsonArray>
#include <QApplication>
#include <QFile>
#include <QJsonDocument>
#include <QPushButton>
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QPainter>
#include <QSaveFile>
#include <QThread>
#include <QDialog>
#include "pointcloudview.h"
#include <cstdio>
#include <functional>
#include <stdexcept>
namespace {
int checks=0;
void require(bool condition,const char *label){++checks;if(!condition)throw std::runtime_error(label);}
void pump(int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(3);}}
void until(const std::function<bool()> &f){QElapsedTimer t;t.start();while(!f()&&t.elapsed()<30000)pump(5);require(f(),"timeout");}
}
int main(int argc,char **argv){
    QApplication app(argc,argv);
    try{
        const auto args=app.arguments();
        if(args.size()==7 && args.last()=="--benchmark"){
            DepthPanel panel(nullptr,args[1],{},args[2]); panel.resize(1100,850);panel.show();
            // Replay multiple real full-size stereo pairs as a 30 Hz MJPEG camera.
            const QDir dir(args[3]);QFile manifest(dir.filePath("dataset.json"));
            require(manifest.open(QIODevice::ReadOnly),"read stereo dataset");
            const auto samples=QJsonDocument::fromJson(manifest.readAll()).object()["samples"].toArray();
            QVector<QByteArray> jpeg;
            for(const auto &entry:samples){
                const auto obj=entry.toObject();QImage a(dir.filePath(obj["left_file"].toString())),b(dir.filePath(obj["right_file"].toString()));
                require(a.size()==QSize(1920,1080)&&b.size()==a.size(),"full-resolution test pair");
                QImage pair(3840,1080,QImage::Format_RGB32);
                {QPainter painter(&pair);painter.drawImage(0,0,a);painter.drawImage(a.width(),0,b);}
                QBuffer buffer;buffer.open(QIODevice::WriteOnly);require(pair.save(&buffer,"JPEG",90),"encode fixture");jpeg.append(buffer.data());
                if(jpeg.size()>=32)break;
            }
            require(jpeg.size()>=30,"distinct stereo frames");
            PreviewDecoder decoder;decoder.setDepthPreview(true);Protocol::FrameMetadata meta;meta.captureSession=1;
            panel.start();until([&]{return panel.report()["ready"].toBool();});
            const auto calibration=panel.report()["calibration"].toObject();
            if(args[4]=="compare"){
                QJsonArray rows;
                for(const auto &sample:jpeg){
                    QJsonObject row;
                    for(bool half:{false,true}){
                        const auto image=decodeJpegStrict(sample,{3840,1080},half).image;
                        require(!image.isNull(),"valid stereo JPEG");
                        ++meta.localIndex;
                        panel.submit(QVideoFrame(image),meta,true,calibration["expected_swapped"].toBool(),
                                     calibration["device_id"].toString(),false,QSize(3840,1080));
                        until([&]{return !panel.report()["busy"].toBool();});
                        const auto info=panel.report()["result"].toObject();
                        require(info["frame_index"].toString().toULongLong()==meta.localIndex,"pair identity");
                        QJsonObject stats;
                        for(const auto key:{"valid_fraction","strict_valid_fraction","center_depth_m","depth_p10_m","depth_p90_m"})stats[key]=info[key];
                        row[half?"half":"full"]=stats;
                    }
                    rows.append(row);
                }
                QSaveFile out(args[5]);require(out.open(QIODevice::WriteOnly),"quality output");
                out.write(QJsonDocument(QJsonObject{{"pairs",rows}}).toJson());require(out.commit(),"quality save");return 0;
            }
            if(args[4]=="large")panel.findChild<QPushButton*>("depthEnlargeViews")->click();
            QElapsedTimer clock;clock.start();qint64 start=-1,firstAccepted=0,firstPaint=0,firstDecode=0,firstTick=0;
            auto *cloud=static_cast<PointCloudView*>(panel.findChild<QWidget*>("pointCloudView"));
            auto *left=static_cast<VideoView*>(panel.findChild<QWidget*>("depthRectifiedView"));
            auto *right=static_cast<VideoView*>(panel.findChild<QWidget*>("depthRightView"));
            int firstCloud=0,firstLeft=0,firstRight=0;
            QVector<int> delays;
            quint64 lastDecoded=0,prevResult=0;std::atomic<int> tick{0};const auto device=calibration["device_id"].toString();
            const auto &stream=std::as_const(jpeg);
            const int seconds=qBound(12,qEnvironmentVariableIntValue("WIT_BENCH_SECONDS"),300);
            std::thread producer([&]{
                const auto epoch=std::chrono::steady_clock::now();
                for(int n=0;n<seconds*30;++n){
                    std::this_thread::sleep_until(epoch+std::chrono::microseconds(n*1000000LL/30));
                    meta.localIndex=n+1;decoder.submit(stream[n%stream.size()],meta,"MJPG",3840,1080);++tick;
                }
            });
            QTimer poll;poll.setTimerType(Qt::PreciseTimer);poll.setInterval(8);
            QEventLoop loop;
            QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
                {
                    Protocol::FrameMetadata decoded;quint64 serial=0;QSize nativeSize;const auto frame=decoder.latest(&serial,&decoded,&nativeSize);
                    if(frame.isValid()&&serial!=lastDecoded){require(nativeSize==QSize(3840,1080)&&frame.size()==QSize(1920,540),"depth preview scaling");
                        lastDecoded=serial;panel.submit(frame,decoded,true,calibration["expected_swapped"].toBool(),device,false,nativeSize);}
                    const auto report=panel.report();const auto index=report["result"].toObject()["frame_index"].toString().toULongLong();
                    if(index!=prevResult && start>=0)delays.append(report["result"].toObject()["pipeline_ms"].toInt());
                    require(index>=prevResult && index<=lastDecoded,"in-order frame id");prevResult=index;
                }
                if(start<0 && clock.elapsed()>=2000){start=clock.elapsed();firstAccepted=panel.report()["accepted"].toInt();firstPaint=panel.view()->paintedFrames();firstDecode=decoder.health()["decoded"].toInteger();firstTick=tick;firstCloud=cloud->paintedFrames();firstLeft=left->paintedFrames();firstRight=right->paintedFrames();}
            });
            poll.start();QTimer::singleShot(seconds*1000,Qt::PreciseTimer,&loop,&QEventLoop::quit);loop.exec();poll.stop();producer.join();
            auto result=panel.report();require(result["accepted"].toInt()>firstAccepted,"benchmark received frames");
            const double rate=1000./(clock.elapsed()-start);
            result["offline_gui_fps"]=(result["accepted"].toInt()-firstAccepted)*rate;
            result["paint_fps"]=(panel.view()->paintedFrames()-firstPaint)*rate;
            result["cloud_fps"]=(cloud->paintedFrames()-firstCloud)*rate;
            result["left_fps"]=(left->paintedFrames()-firstLeft)*rate;
            result["right_fps"]=(right->paintedFrames()-firstRight)*rate;
            require(!delays.isEmpty(),"latency samples");std::sort(delays.begin(),delays.end());
            result["pipeline_p50_ms"]=delays[delays.size()/2];result["pipeline_p95_ms"]=delays[delays.size()*95/100];
            result["decoded_fps"]=(decoder.health()["decoded"].toInteger()-firstDecode)*rate;
            result["clock_fps"]=(tick-firstTick)*rate;result["input_frames"]=tick.load();result["seconds"]=seconds;result["decode_ms"]=decoder.decodeMs();
            result["source_pairs"]=int(jpeg.size());result["view_mode"]=args[4];result["hardware_opened"]=false;
            if(auto *dlg=panel.findChild<QDialog*>("depthLargeViews"))dlg->grab().save(args[5]+".png");
            else panel.grab().save(args[5]+".png");
            decoder.setDepthPreview(false);require(!decoder.latest().isValid(),"reduced image discarded on tab switch");
            ++meta.localIndex;decoder.submit(jpeg[0],meta,"MJPG",3840,1080);
            until([&]{return decoder.latest().size()==QSize(3840,1080);});
            QSaveFile out(args[5]);require(out.open(QIODevice::WriteOnly),"benchmark output");out.write(QJsonDocument(result).toJson());require(out.commit(),"benchmark save");return 0;
        }
        if(args.size()!=6)return 3;
        const auto worker=args[1],calibration=args[2],left=args[3],right=args[4],output=args[5];
        DepthPanel panel(nullptr,worker,{},calibration);panel.resize(1100,850);panel.show();
        VideoView compact("compact");panel.attachPreview(&compact);
        require(!panel.active()&&panel.report()["result"].toObject().isEmpty(),"opening depth page does not start computation");
        panel.start();until([&]{return panel.report()["ready"].toBool();});
        require(panel.loadPair(left,right),"load known same-frame pair");
        until([&]{return !panel.report()["result"].toObject().isEmpty();});
        const auto first=panel.report()["result"].toObject();
        require(first["valid_fraction"].toDouble()>.05,"known textured plane has valid depth");
        require(first["min_disparity"].toInt()<0,"positive Tx negative disparity handled");
        require(std::abs(first["center_depth_m"].toDouble()-1)<.04,"metre depth correct through packaged worker and GUI");
        require(!compact.sourceRect().isEmpty(),"depth mirrored into camera workspace");
        require(panel.report()["four_views"].toBool()&&panel.report()["cloud_points"].toInt()>0,"four-view workspace displays real metric point cloud");
        require(first["mode"]=="enhanced","enhanced preview enabled");
        require(first["p2"]==2352 && first["block_size"]==7 && first["disparities"]==64 && first["far_m"]==20,"smooth defaults sent to worker");
        auto *p2=panel.findChild<QComboBox*>("depthP2");
        p2->setCurrentIndex(p2->findData(64));
        until([&]{return panel.report()["result"].toObject()["p2"]==3136;});
        panel.findChild<QPushButton*>("depthNearPreset")->click();
        until([&]{return panel.report()["result"].toObject()["p2"]==800;});
        require(p2->currentText()=="800"&&panel.report()["result"].toObject()["disparities"]==96,"near preset");
        panel.findChild<QPushButton*>("depthSmoothPreset")->click();
        until([&]{return panel.report()["result"].toObject()["p2"]==2352;});
        panel.findChild<QPushButton*>("depthEnlargeViews")->click();
        auto *large=panel.findChild<QDialog*>("depthLargeViews");require(large&&large->isVisible(),"four views expand together");
        pump(100);require(large->grab().save(output+".large.png"),"save enlarged four-view workspace");
        auto *lines=large->findChild<QCheckBox*>("largeEpipolar");
        require(lines&&!lines->isChecked(),"epipolar overlay off by default");
        lines->click();require(panel.findChild<QCheckBox*>("depthEpipolar")->isChecked(),"epipolar overlay linked");
        lines->click();
        auto *compare=large->findChild<QComboBox*>("depthCompareLayout");
        compare->setCurrentIndex(compare->findData(12));
        require(!large->findChild<QWidget*>("depthRightView")->isVisible() && panel.view()->isVisible(),"depth and cloud comparison");
        compare->setCurrentIndex(compare->findData(4));
        require(!large->findChild<QWidget*>("pointCloudView")->isVisible(),"single depth focus");
        const auto original=panel.view()->sourceRect();const auto center=panel.view()->imageRect().center();
        QWheelEvent wheel(center,center,{},QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(panel.view(),&wheel);
        require(panel.view()->sourceRect().width()<original.width(),"wheel inspects a smaller region");
        large->close();pump(50);require(panel.view()->sourceRect()==original,"inspection zoom resets");
        require(static_cast<PointCloudView*>(panel.findChild<QWidget*>("pointCloudView"))->pointCount()>0,"closing large view preserves current cloud");
        panel.findChild<QComboBox*>("depthMode")->setCurrentIndex(1);
        until([&]{return panel.report()["result"].toObject()["mode"]=="strict";});
        require(panel.report()["result"].toObject()["estimated_fraction"].toDouble()==0,"strict mode contains no estimates");
        auto *modes=panel.findChild<QComboBox*>("depthMode");
        require(modes->count()==5,"all five executable depth modes available");
        for(const auto &mode:{"bm_wls","sgbm5_wls","hh_wls"}){
            modes->setCurrentIndex(modes->findData(mode));
            until([&]{return panel.report()["result"].toObject()["mode"]==mode;});
            const auto result=panel.report()["result"].toObject();
            require(std::abs(result["center_depth_m"].toDouble()-1)<.04,"new mode preserves metric scale");
            require(panel.report()["cloud_points"].toInt()>0,"new mode generates real point cloud");
            require(p2->isEnabled()!=(QString(mode)=="bm_wls"),"P2 disabled only for BM");
            if(QString(mode)=="hh_wls")require(panel.report()["live_limit"].toInt()==1,"HH has bounded memory concurrency");
            require(panel.grab().save(output+"."+mode+".png"),"save mode preview");
        }
        panel.findChild<QComboBox*>("depthMode")->setCurrentIndex(0);
        until([&]{return panel.report()["result"].toObject()["mode"]=="enhanced";});
        panel.findChild<QComboBox*>("depthQuality")->setCurrentIndex(0);
        until([&]{return panel.report()["result"].toObject()["width"]==480;});
        require(panel.report()["result"].toObject()["input_payload_bytes"].toInt()==480*270*6,"only independently owned downsampled stereo pixels cross process boundary");
        require(std::abs(panel.report()["result"].toObject()["center_depth_m"].toDouble()-1)<.04,"processing resize preserves metre scale");
        panel.setInputVisible(false);require(panel.report()["result"].toObject().isEmpty(),"hidden page clears stale depth");
        panel.setInputVisible(true);until([&]{return !panel.report()["result"].toObject().isEmpty();});
        require(panel.grab().save(output+".png"),"save UI");panel.stop();
        require(panel.report()["result"].toObject().isEmpty()&&compact.sourceRect().isEmpty(),"stop clears both depth views");
        until([&]{return panel.findChild<QPushButton*>("depthStart")->isEnabled();});
        require(panel.loadCalibration(calibration),"reload calibration");panel.start();until([&]{return panel.report()["ready"].toBool();});
        // File mode is cleared via its native return-to-live control.
        for(auto *b:panel.findChildren<QPushButton*>())if(b->text()==QStringLiteral("返回实时"))b->click();
        // A file request may still own one slot after switching to live input.
        until([&]{return panel.report()["in_flight"].toInt()==0;});
        QImage a(left),b(right);QImage image(a.width()*2,a.height(),QImage::Format_RGB32);{QPainter p(&image);p.drawImage(0,0,a);p.drawImage(a.width(),0,b);}
        Protocol::FrameMetadata metadata;metadata.captureSession=1;metadata.localIndex=1;
        const auto submit=[&](bool stereo=true){panel.submit(QVideoFrame(image),metadata,stereo,false,"fixture");};
        panel.setCameraFps(30.0);
        const int lanes=panel.report()["live_limit"].toInt();
        require(lanes>=1&&lanes<=6,"bounded worker count");
        for(int n=0;n<lanes;++n){++metadata.localIndex;submit();}
        require(panel.report()["in_flight"].toInt()==lanes,"parallel per-frame slots");
        submit();require(panel.report()["overload_skips"].toInt()==0,"duplicate frame skipped");
        ++metadata.localIndex;submit();--metadata.localIndex;
        require(panel.report()["overload_skips"].toInt()==1,"overload limited to available slots");
        until([&]{return !panel.report()["busy"].toBool();});
        require(panel.report()["result"].toObject()["frame_index"].toString().toULongLong()==metadata.localIndex,"published correct input index");
        require(panel.report()["metrics"].toString().contains("30.0 FPS"),"input counter separately displayed");
        for(int n=0;n<lanes;++n){++metadata.localIndex;submit();}
        // Change source during processing: old result must not be accepted.
        panel.invalidate(QStringLiteral("source changed"));pump(1000);
        require(panel.report()["result"].toObject().isEmpty(),"in-flight old generation is rejected");
        ++metadata.localIndex;submit();until([&]{return !panel.report()["result"].toObject().isEmpty();});
        submit(false);require(panel.report()["result"].toObject().isEmpty(),"mono rejects and clears old depth");
        ++metadata.localIndex;submit();until([&]{return !panel.report()["result"].toObject().isEmpty();});
        pump(2500);require(panel.report()["result"].toObject().isEmpty(),"stopped video freshness clears depth");
        QJsonObject summary{{"passed",true},{"checks",checks},{"live_camera_verified",false},{"known_plane_result",first}};
        QSaveFile f(output);if(!f.open(QIODevice::WriteOnly))return 2;f.write(QJsonDocument(summary).toJson());if(!f.commit())return 2;
        std::printf("depth GUI: %d checks passed\n",checks);return 0;
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
