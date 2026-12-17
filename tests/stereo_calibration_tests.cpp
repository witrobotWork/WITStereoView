#include "stereocalibrationpanel.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QWheelEvent>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QTableWidget>
#include <QThread>
#include <cstdio>
#include <functional>
#include <stdexcept>
namespace {
int checks=0;
void require(bool c,const char *s){++checks;if(!c)throw std::runtime_error(s);}
void until(const std::function<bool()> &f){QElapsedTimer t;t.start();while(!f()&&t.elapsed()<30000){QCoreApplication::processEvents();QThread::msleep(3);}require(f(),"timeout");}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    try {
        const auto args=app.arguments();if(args.size()!=4)return 3;
        const auto manifest=args[1],worker=args[2],output=args[3];
        QFile manifestFile(manifest);require(manifestFile.open(QIODevice::ReadOnly),"read fixture manifest");
        const auto fixture=QJsonDocument::fromJson(manifestFile.readAll()).object();
        const bool april=fixture["board"].toObject()["type"]=="aprilgrid";
        const int sampleCount=fixture["samples"].toArray().size();
        const auto source=fixture["source"].toObject();
        StereoCalibrationPanel panel(nullptr,worker);
        panel.setStyleSheet("QSpinBox, QDoubleSpinBox, QLineEdit { border:1px solid #dfe4eb; padding:7px; min-height:17px; }");
        panel.resize(1200,850);panel.show();QCoreApplication::processEvents();
        auto *cols=panel.findChild<QSpinBox*>("stereoBoardColumns"),*rows=panel.findChild<QSpinBox*>("stereoBoardRows");
        for(auto *name:{"stereoBoardColumns","stereoBoardRows","stereoSquareMm"}) {
            auto *input=panel.findChild<QAbstractSpinBox*>(name);
            auto *editor=input->findChild<QLineEdit*>();
            require(editor&&editor->isVisible()&&!editor->text().isEmpty(),"board input text visible");
            require(editor->contentsRect().width()>=editor->fontMetrics().horizontalAdvance(editor->text())+4,"board input text fits with shared application style");
        }
        require(cols->value()==12&&rows->value()==9,"square count defaults 12 by 9");
        cols->setValue(10);rows->setValue(7);
        require(panel.report()["board"].toObject()["columns"]==9&&panel.report()["board"].toObject()["rows"]==6,"squares converted to inner corners");
        cols->setValue(12);rows->setValue(9);
        QWheelEvent wheel(QPointF(20,10),QPointF(20,10),QPoint(),QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(rows,&wheel);require(rows->value()==9,"scroll does not accidentally change target");
        require(panel.report()["board"].toObject()["columns"]==11,"11 inner columns");
        require(panel.report()["board"].toObject()["rows"]==8,"8 inner rows");
        require(panel.report()["board"].toObject()["square_mm"]==20,"20mm squares");
        require(!panel.report()["busy"].toBool()&&panel.report()["result"].toObject().isEmpty(),"no automatic solve on startup");
        auto *boardType=panel.findChild<QComboBox*>("stereoBoardType");
        boardType->setCurrentIndex(1);
        require(cols->value()==5&&rows->value()==5,"AprilGrid preset has 5 by 5 tags");
        require(panel.report()["board"].toObject()["tag_mm"]==60,"AprilGrid 60mm black-border preset");
        require(panel.report()["board"].toObject()["gap_mm"]==18,"AprilGrid 18mm clear-gap preset");
        require(panel.report()["board"].toObject()["family"]=="tag36h11","AprilGrid tag family");
        require(panel.report()["board"].toObject()["marker_border_bits"]==2,"Kalibr two-cell black border preset");
        if(!april)boardType->setCurrentIndex(0);
        QTemporaryDir temp;require(panel.createDataset(temp.path()),"create dataset");
        const QDir dir=QFileInfo(manifest).absoluteDir();
        QImage l(dir.filePath("left/001.png")),r(dir.filePath("right/001.png"));require(!l.isNull()&&!r.isNull(),"fixtures");
        QImage pair(l.width()*2,l.height(),QImage::Format_RGB32);{QPainter p(&pair);p.drawImage(0,0,l);p.drawImage(l.width(),0,r);}
        Protocol::FrameMetadata metadata;metadata.captureSession=1;metadata.localIndex=1;
        const auto submit=[&](bool stereo=true,bool swapped=false){panel.submit(QVideoFrame(pair),metadata,stereo,swapped,source["device_id"].toString(),source["device_name"].toString(),true);};
        QTimer feed;QObject::connect(&feed,&QTimer::timeout,&panel,[&]{++metadata.localIndex;submit();});feed.start(33);
        submit();panel.findChild<QPushButton*>("stereoCapture")->click();
        until([&]{return panel.report()["sample_count"]==1;});
        require(panel.report()["preview_frames"].toInteger()>1,"preview continues while detection is pending");
        require(panel.report()["preview_height"].toInt()>=340,"large preview does not collapse");
        require(panel.report()["sample_count"]==1,"capture saved pair with detected corners");
        require(!panel.findChild<QSpinBox*>("stereoBoardColumns")->isEnabled(),"board locked once sampled");
        require(!boardType->isEnabled(),"cannot mix target types into a sampled dataset");
        const int detections=panel.report()["detections"].toInt();
        panel.findChild<QPushButton*>("stereoCapture")->click();++metadata.localIndex;submit();
        until([&]{return panel.report()["detections"].toInt()>detections;});
        feed.stop();until([&]{return !panel.report()["busy"].toBool();});
        require(panel.report()["sample_count"]==1,"duplicate pose not accepted");
        panel.findChild<QPushButton*>("stereoCapture")->click();++metadata.localIndex;submit(true,true);
        require(panel.report()["sample_count"]==1,"swapping source does not contaminate dataset");
        submit(false);require(!panel.report()["have_input"].toBool(),"mono input disabled");
        until([&]{return !panel.report()["busy"].toBool();});
        const QDir loaded(temp.path()+"/loaded");require(QDir().mkpath(loaded.path()),"temporary dataset copy");
        for(const auto &side:{"left","right"}) {
            require(QDir().mkpath(loaded.filePath(side)),"temporary image directory");
            const QDir images(dir.filePath(side));
            for(const auto &name:images.entryList({"*.png"},QDir::Files))
                require(QFile::copy(images.filePath(name),loaded.filePath(QString(side)+"/"+name)),"copy fixture image");
        }
        const auto loadedManifest=loaded.filePath("dataset.json");require(QFile::copy(manifest,loadedManifest),"copy fixture manifest");
        require(panel.loadDataset(loadedManifest),"load persisted synthetic dataset");
        require(cols->value()==(april?5:12)&&rows->value()==(april?5:9),"dataset restores board counts without changing points");
        if(april) {
            require(boardType->currentIndex()==1,"partial-ID dataset restores AprilGrid mode");
            auto bad=fixture;auto samples=bad["samples"].toArray();auto sample=samples[0].toObject();
            auto ids=sample["point_ids"].toArray();ids[1]=ids[0];sample["point_ids"]=ids;samples[0]=sample;bad["samples"]=samples;
            QFile invalid(loaded.filePath("invalid.json"));require(invalid.open(QIODevice::WriteOnly),"write invalid IDs fixture");
            invalid.write(QJsonDocument(bad).toJson());invalid.close();
            require(!panel.loadDataset(invalid.fileName()),"duplicate point IDs rejected by GUI");
            require(panel.report()["sample_count"]==sampleCount,"bad load leaves existing dataset intact");
            auto legacy=fixture;legacy.remove("detection");
            QFile legacyFile(loaded.filePath("legacy.json"));require(legacyFile.open(QIODevice::WriteOnly),"write legacy fixture");
            legacyFile.write(QJsonDocument(legacy).toJson());legacyFile.close();
            require(panel.loadDataset(legacyFile.fileName()),"legacy dataset can be recovered");
            require(panel.report()["needs_redetection"].toBool(),"legacy corners flagged before solve");
            require(!panel.findChild<QPushButton*>("stereoCapture")->isEnabled(),"legacy and fixed detections cannot mix");
        }
        panel.findChild<QPushButton*>("stereoEnlargePreview")->click();
        require(panel.report()["large_preview"].toBool(),"open large live preview");
        panel.findChild<QDialog*>("stereoLargePreview")->close();
        require(!panel.report()["large_preview"].toBool(),"large preview returns without losing views");
        require(panel.report()["sample_count"]==sampleCount,"all fixture pairs restored");
        ++metadata.localIndex;submit();
        panel.findChild<QPushButton*>("stereoSolve")->click();
        until([&]{return !panel.report()["result"].toObject().isEmpty();});
        const auto result=panel.report()["result"].toObject();
        if(april) {
            require(!panel.report()["needs_redetection"].toBool(),"solve migrates legacy detection");
            require(panel.report()["dataset"].toString()!=loaded.filePath("legacy.json"),"migration creates a separate dataset");
            QFile original(loaded.filePath("legacy.json"));require(original.open(QIODevice::ReadOnly),"read original after migration");
            require(!QJsonDocument::fromJson(original.readAll()).object().contains("detection"),"original manifest untouched");
            require(result["detection"].toObject()["marker_border_bits"]==2,"result records actual detector border");
        }
        require(result["rms_stereo_px"].toDouble()<(april?1.:.8),"actual packaged worker solves calibration");
        require(std::abs(result["baseline_m"].toDouble()-(april?.065:.060))<.001,"baseline units");
        QString depthPath;
        QObject::connect(&panel,&StereoCalibrationPanel::depthCalibrationRequested,&panel,[&](const QString &path){depthPath=path;});
        panel.findChild<QPushButton*>("stereoUseDepth")->click();
        require(QFileInfo::exists(depthPath)&&depthPath.endsWith("/stereo.yaml"),"solved YAML is passed directly to depth preview");
        require(panel.exportResult(temp.path()),"export all YAML and report");
        require(QDir(temp.path()).entryList({"StereoCalibration_Result_*"},QDir::Dirs).size()==1,"unique export folder");
        panel.findChild<QCheckBox*>("stereoRectify")->setChecked(true);
        QThread::msleep(500);++metadata.localIndex;submit();
        until([&]{return !panel.report()["busy"].toBool();});
        require(panel.report()["status"].toString().contains(QStringLiteral("立体校正预览")),"rectification and epipolar preview");
        require(panel.grab().save(output+".rectified.png"),"save calibration preview");
        panel.resize(1080,740);QCoreApplication::processEvents();
        require(panel.report()["horizontal_scroll_maximum"].toInt()==0,"small calibration window has no horizontal overflow");
        require(panel.grab().save(output+".small.png"),"save small calibration preview");
        panel.findChild<QTableWidget*>("stereoSamples")->selectRow(0);
        panel.findChild<QPushButton*>("stereoRemove")->click();
        require(panel.report()["sample_count"]==sampleCount-1,"remove sample persists");
        if(!panel.report()["result"].toObject().isEmpty()||panel.findChild<QPushButton*>("stereoExport")->isEnabled())
            std::fprintf(stderr,"state=%s export=%d\n",QJsonDocument(panel.report()).toJson(QJsonDocument::Compact).constData(),panel.findChild<QPushButton*>("stereoExport")->isEnabled());
        require(panel.report()["result"].toObject().isEmpty()&&!panel.findChild<QPushButton*>("stereoExport")->isEnabled(),"dataset changes invalidate old solution");
        panel.findChild<QPushButton*>("stereoSolve")->click();panel.findChild<QPushButton*>("stereoCancel")->click();
        require(!panel.report()["busy"].toBool()&&panel.report()["sample_count"]==sampleCount-1,"cancel preserves dataset");
        const QJsonObject summary{{"passed",true},{"checks",checks},{"hardware_verified",false},{"synthetic_only",true},{"result",result}};
        QSaveFile f(output);require(f.open(QIODevice::WriteOnly),"report");f.write(QJsonDocument(summary).toJson());require(f.commit(),"save report");
        std::printf("stereo calibration: %d checks passed\n",checks);return 0;
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
