#include <QComboBox>
#include <QTabBar>
#include "mainwindow.h"
#include <QApplication>
#include <QTabWidget>
#include <QCommandLineParser>
#include <QFile>
#include <QJsonDocument>
#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QSaveFile>
#include <QRegularExpression>
#include <QGroupBox>
#include <QScrollArea>
#include <QScrollBar>
#include "displaycheck.h"
#include "startupcheck.h"
#include <QMouseEvent>
#include <QFontDatabase>
#include <memory>

int main(int argc,char **argv) {
    // Native DirectShow capture/controls with Qt Widgets and QVideoFrame display.
    // Camera preview does not open audio devices or request a microphone.
    qputenv("QT_OPENGL", "software");
    qputenv("QT_QUICK_BACKEND", "software");
    QCoreApplication::setAttribute(Qt::AA_UseSoftwareOpenGL);
    QApplication app(argc,argv);
    // The headless Windows plugin has no system-font enumeration. Make its UI
    // checks render readable glyphs; normal desktop font selection is unchanged.
    if(qEnvironmentVariable("QT_QPA_PLATFORM")=="offscreen") {
        const int font=QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
        if(font>=0)app.setFont(QFont(QFontDatabase::applicationFontFamilies(font).first()));
    }
    app.setApplicationName("WITStereoView"); app.setOrganizationName("WITMotion"); app.setApplicationVersion("0.17.1+TimestampCompare");
    QCommandLineParser parser; parser.setApplicationDescription(QStringLiteral("维特智能全局双目相机上位机")); parser.addHelpOption(); parser.addVersionOption();
    parser.addOptions({{"check-display","Check stereo cropping with generated pixels and save UI/report","path"},{"probe","Write device and format inventory to JSON","path"},{"smoke","Preview for N seconds and write a report","seconds"},
                       {"replay-serial","Parse recorded serial binary to JSON, without connecting hardware","path"},
                       {"inspect-jpeg","Parse original JPEG APP0 metadata to JSON","path"},
                       {"inspect-uvc","Parse one USB UVC payload header, hexadecimal bytes","hex"},
                       {"analyze-exposure","Analyze one Qt recording directory; phase comparison does not prove accuracy","directory"},
                       {"check-camera-startup","Verify asynchronous startup/cancel with a synthetic delayed driver, without hardware","path"},
                       {"exposure-tab","Open the exposure timing validation page"},
                       {"gd32-tab","Open the GD32 firmware upgrade page (no automatic device operation)"},
                       {"imu-tab","Open the IMU attitude and curves page"},
                       {"calibration-tab","Open the stereo calibration workspace"},
                       {"kalibr-tab","Open the Kalibr raw capture workspace"},
                       {"kalibr-inspect","Inspect a saved Kalibr raw session without hardware","directory"},
                       {"kalibr-prepare","Prepare a confirmed saved Kalibr session without hardware","directory"},
                       {"depth-tab","Open depth preview without opening hardware"},
                       {"depth-calibration","OpenCV stereo.yaml for depth preview","path"},
                       {"depth-left","Offline logical left image","path"},
                       {"depth-right","Offline matching logical right image","path"},
                       {"check-depth","Run offline depth and save screenshots/report without opening hardware","path"},
                       {"stereo-dataset","Load a saved stereo calibration dataset.json","path"},
                       {"check-calibration","Solve and preview --stereo-dataset without hardware; save JSON/screenshots","path"},
                       {"check-modules","Check five workspaces and save screenshots without opening hardware","path"},
                       {"hand-tab","Open hand recognition page without starting inference"},
                       {"hand-benchmark","With --check-hand, measure 60 warm synthetic stereo results"},
                       {"algorithm","Offline check model: hand/detect/pose","name","hand"},
                       {"algorithm-size","Offline inference maximum edge: 480/640","pixels","480"},
                       {"hand-image","Image used by the offline hand integration check","path"},
                       {"check-hand","Run hand inference on --hand-image and save JSON/screenshots without hardware","path"},
                       {"check-gd32","Check GD32 tab layout without hardware and save JSON/screenshots","path"},
                       {"sync-tab","Open the synchronization data page"},{"plots","Open telemetry plots"},{"serial-file","Replay a serial binary file in the GUI","path"},
                       {"device","Device name substring","name"},{"format","Preferred resolution, e.g. 3840x1080","size"},
                       {"report","Smoke report path","path","smoke.json"}}); parser.process(app);
    if(parser.isSet("kalibr-inspect")||parser.isSet("kalibr-prepare")) {
        const bool prepare=parser.isSet("kalibr-prepare");
        const auto directory=parser.value(prepare?"kalibr-prepare":"kalibr-inspect");
        const auto result=KalibrDataset::process(QFileInfo(directory).absoluteFilePath(),prepare);
        return result[prepare?"prepared":"data_checks_passed"].toBool()?0:2;
    }
    if(parser.isSet("replay-serial")||parser.isSet("inspect-jpeg")||parser.isSet("inspect-uvc")||parser.isSet("analyze-exposure")) {
        QJsonObject report; QString input;
        if(parser.isSet("analyze-exposure")) {input=parser.value("analyze-exposure"); report=Exposure::analyzeSession(input);}
        else if(parser.isSet("replay-serial")) {input=parser.value("replay-serial"); report=Protocol::serialFileReport(input);}
        else if(parser.isSet("inspect-jpeg")) {
            input=parser.value("inspect-jpeg"); QFile file(input);
            if(!file.open(QIODevice::ReadOnly)) report={{"passed",false},{"error",file.errorString()}};
            else {const auto meta=Protocol::jpegMetadata(file.read(32*1024*1024)); report=meta.json(); report["passed"]=meta.sequenceValid||meta.frameTimeValid||meta.referenceOnly;}
        } else {
            auto hex=parser.value("inspect-uvc"); hex.remove(QRegularExpression(QStringLiteral("\\s+")));
            if(hex.size()%2||hex.size()>131072||!QRegularExpression(QStringLiteral("^[0-9a-fA-F]*$")).match(hex).hasMatch()) report={{"passed",false},{"error","Invalid hexadecimal bytes"}};
            else {report=Protocol::uvcHeader(QByteArray::fromHex(hex.toLatin1())); const bool valid=report.value("valid").toBool(); report["passed"]=valid;}
        }
        if(!input.isEmpty()&&QFileInfo(input).absoluteFilePath()==QFileInfo(parser.value("report")).absoluteFilePath()) return 3;
        QSaveFile output(parser.value("report")); const auto data=QJsonDocument(report).toJson();
        if(!output.open(QIODevice::WriteOnly)||output.write(data)!=data.size()||!output.commit()) return 3;
        return report["passed"].toBool()?0:2;
    }
    MainWindow window(nullptr,parser.isSet("check-camera-startup")?startupCheckHooks():Capture::DriverHooks{});
    if(parser.isSet("probe")) {
        QFile file(parser.value("probe")); if(!file.open(QIODevice::WriteOnly)) return 3;
        const auto data=QJsonDocument(window.inventory()).toJson(); return file.write(data)==data.size()?0:3;
    }
    window.show();
    if(parser.isSet("check-camera-startup")) {
        QTimer::singleShot(250,&window,[&]{window.startResponsivenessCheck(QFileInfo(parser.value("check-camera-startup")).absoluteFilePath());});
    }
    if(parser.isSet("sync-tab")||parser.isSet("serial-file")) window.showSyncPage(parser.value("serial-file"));
    if(parser.isSet("plots")) window.showPlotPage();
    if(parser.isSet("exposure-tab")) window.showExposurePage();
    if(parser.isSet("gd32-tab")) window.showGd32Page();
    if(parser.isSet("hand-tab"))window.showHandPage();
    if(parser.isSet("imu-tab"))window.showImuPage();
    if(parser.isSet("calibration-tab"))window.showCalibrationPage();
    if(parser.isSet("kalibr-tab")) {
        window.showCalibrationPage();
        if(auto *tabs=window.findChild<QTabWidget*>("calibrationTabs"))tabs->setCurrentIndex(1);
    }
    if(parser.isSet("depth-tab")||parser.isSet("check-depth"))window.showDepthPage();
    auto *depth=window.findChild<DepthPanel*>();
    if(parser.isSet("depth-calibration")&&!depth->loadCalibration(parser.value("depth-calibration")))return 3;
    if(parser.isSet("depth-left")) {
        if(!parser.isSet("depth-right")||!depth->loadPair(parser.value("depth-left"),parser.value("depth-right")))return 3;
    }
    if(parser.isSet("check-depth")) {
        if(!parser.isSet("depth-left"))return 3;
        const auto path=QFileInfo(parser.value("check-depth")).absoluteFilePath();
        window.resize(1440,1000);auto *timer=new QTimer(&window);auto clock=std::make_shared<QElapsedTimer>();clock->start();
        QObject::connect(timer,&QTimer::timeout,&window,[&,depth,timer,clock,path]{
            auto result=depth->report();const bool done=!result["result"].toObject().isEmpty();
            if(!done&&clock->elapsed()<45000)return;
            timer->stop();
            QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            bool saved=window.grab().save(path+".window.png");saved=depth->view()->grab().save(path+".depth.png")&&saved;
            window.resize(1080,740);QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);saved=window.grab().save(path+".small.png")&&saved;
            result["small_window_width"]=window.width();result["small_panel_width"]=depth->width();result["hardware_opened_by_check"]=false;result["version"]=app.applicationVersion();
            const auto scroll=depth->findChild<QScrollArea*>("depthScroll");
            result["horizontal_scroll_maximum"]=scroll?scroll->horizontalScrollBar()->maximum():-1;
            result["depth_view_height"]=depth->view()->height();
            result["passed"]=done&&saved&&window.width()==1080&&depth->width()<=window.width()&&scroll&&scroll->horizontalScrollBar()->maximum()==0&&depth->view()->height()>=220&&result["four_views"].toBool()&&result["cloud_points"].toInt()>0;
            result["stereo_preview_check"]=done&&window.checkStereoPreview(path,parser.value("depth-left"),parser.value("depth-right"));
            result["passed"]=result["passed"].toBool()&&result["stereo_preview_check"].toBool();
            QSaveFile f(path);const auto bytes=QJsonDocument(result).toJson();const bool written=f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit();QApplication::exit(written&&result["passed"].toBool()?0:2);
        });timer->start(100);
    }
    if(parser.isSet("stereo-dataset")) {
        window.showCalibrationPage();
        if(!window.findChild<StereoCalibrationPanel*>()->loadDataset(parser.value("stereo-dataset")))return 3;
    }
    if(parser.isSet("check-calibration")) {
        if(!parser.isSet("stereo-dataset"))return 3;
        auto *panel=window.findChild<StereoCalibrationPanel*>();
        QFile file(parser.value("stereo-dataset"));if(!file.open(QIODevice::ReadOnly))return 3;
        const auto dataset=QJsonDocument::fromJson(file.readAll()).object();
        const auto samples=dataset["samples"].toArray();if(samples.isEmpty())return 3;
        const auto sample=samples[0].toObject(),source=dataset["source"].toObject();
        const QDir dir=QFileInfo(file).absoluteDir();
        const QImage left(dir.filePath(sample["left_file"].toString())),right(dir.filePath(sample["right_file"].toString()));
        if(left.isNull()||right.size()!=left.size())return 3;
        QImage pair(left.width()*2,left.height(),QImage::Format_RGB32);
        {QPainter p(&pair);const bool swap=source["swapped"].toBool();p.drawImage(0,0,swap?right:left);p.drawImage(left.width(),0,swap?left:right);}
        const auto path=QFileInfo(parser.value("check-calibration")).absoluteFilePath();
        window.resize(1440,1000);
        auto *timer=new QTimer(&window);auto clock=std::make_shared<QElapsedTimer>();clock->start();
        auto state=std::make_shared<int>(0);auto frameIndex=std::make_shared<quint64>(0);
        QObject::connect(timer,&QTimer::timeout,&window,[&,panel,timer,clock,state,frameIndex,pair,source,path,dataset]{
            // Observe the last completed response before submitting another
            // preview frame, which may immediately make the worker busy again.
            auto result=panel->report();
            Protocol::FrameMetadata metadata;metadata.captureSession=9999;metadata.localIndex=++*frameIndex;
            panel->submit(QVideoFrame(pair),metadata,true,source["swapped"].toBool(),source["device_id"].toString(),source["device_name"].toString(),source["file_input"].toBool());
            if(*state==0){panel->findChild<QPushButton*>("stereoSolve")->click();*state=1;}
            if(*state==1&&!result["result"].toObject().isEmpty()){panel->findChild<QCheckBox*>("stereoRectify")->setChecked(true);*state=2;}
            const bool completed=*state==2&&result["status"].toString().contains(QStringLiteral("立体校正预览"))&&!result["busy"].toBool();
            if(!completed&&clock->elapsed()<45000)return;
            timer->stop();
            QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            bool saved=window.grab().save(path+".window.png");
            window.resize(1080,740);QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            saved=window.grab().save(path+".small.png")&&saved;
            const auto small=panel->report();result["small_layout"]=small;
            result["small_window_width"]=window.width();
            result["synthetic_only"]=dataset["synthetic"].toBool();result["hardware_opened_by_check"]=false;
            panel->findChild<QPushButton*>("stereoUseDepth")->click();
            auto *depthPanel=window.findChild<DepthPanel*>();
            result["depth_handoff"]=depthPanel->report()["calibration_path"].toString()==QFileInfo(result["result_directory"].toString()+"/stereo.yaml").absoluteFilePath();
            result["depth_handoff_active"]=depthPanel->active();
            saved=window.grab().save(path+".depth-handoff.png")&&saved;
            result["version"]=app.applicationVersion();result["passed"]=completed&&saved&&small["horizontal_scroll_maximum"].toInt()==0&&window.width()==1080&&result["depth_handoff"].toBool()&&!depthPanel->active();
            QSaveFile output(path);const auto bytes=QJsonDocument(result).toJson();
            const bool written=output.open(QIODevice::WriteOnly)&&output.write(bytes)==bytes.size()&&output.commit();
            QApplication::exit(written&&result["passed"].toBool()?0:2);
        });timer->start(33);
    }
    if(parser.isSet("check-modules")) {
        QTimer::singleShot(1200,&window,[&]{
            const auto path=QFileInfo(parser.value("check-modules")).absoluteFilePath();
            auto result=window.modulesDisplayCheck(path);result["version"]=app.applicationVersion();
            QSaveFile file(path);const auto bytes=QJsonDocument(result).toJson();
            const bool saved=file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
            QApplication::exit(saved&&result["passed"].toBool()?0:2);
        });
    }
    if(parser.isSet("check-hand")){
        window.showHandPage();
        auto *panel=window.findChild<HandPanel*>();
        const auto original=QImage(parser.value("hand-image"));
        QImage image(original.width()*2,original.height(),QImage::Format_RGB32);
        {QPainter painter(&image);painter.drawImage(0,0,original);painter.drawImage(original.width(),0,original);}
        const auto reportPath=QFileInfo(parser.value("check-hand")).absoluteFilePath();
        if(!panel||image.isNull())return 3;
        const bool benchmark=parser.isSet("hand-benchmark");
        auto *timer=new QTimer(&window);timer->setInterval(benchmark?1:100);
        auto completed=std::make_shared<QList<qint64>>();auto lastId=std::make_shared<qint64>(-1);
        auto elapsed=std::make_shared<QElapsedTimer>();elapsed->start();
        Protocol::FrameMetadata metadata;metadata.localIndex=1;metadata.source="OFFLINE HAND CHECK";
        metadata.receivedNs=Protocol::monotonicNs();
        const auto algorithmName=parser.value("algorithm");
        const int algorithmIndex=algorithmName=="detect"?1:algorithmName=="pose"?2:0;
        if(algorithmName!="hand"&&algorithmName!="detect"&&algorithmName!="pose")return 3;
        panel->findChild<QTabBar*>("algorithmModel")->setCurrentIndex(algorithmIndex);
        if(parser.value("algorithm-size")!="480"&&parser.value("algorithm-size")!="640")return 3;
        panel->findChild<QComboBox*>("handQuality")->setCurrentIndex(parser.value("algorithm-size")=="640"?1:0);
        panel->findChild<QPushButton*>("handStart")->click();
        QObject::connect(timer,&QTimer::timeout,&window,[&,panel,timer,elapsed,image,metadata,reportPath,benchmark,completed,lastId,algorithmIndex]() mutable {
            if(benchmark&&!panel->result().isEmpty()){
                const auto id=panel->result()["id"].toInteger();
                if(id!=*lastId){*lastId=id;completed->append(elapsed->elapsed());}
            }
            const bool done=benchmark&&completed->size()>=65;
            if(!done){
                if(benchmark)++metadata.localIndex;
                panel->submit(QVideoFrame(image),metadata,true,false,!benchmark);
                if(elapsed->elapsed()<45000&&panel->active()&&(benchmark||panel->result().isEmpty()))return;
            }
            timer->stop();
            const auto inference=panel->result();
            const auto eyes=inference["eyes"].toArray();
            bool landmarks=eyes.size()==2;
            for(const auto &eyeValue:eyes){
                const auto eye=eyeValue.toObject();
                const auto entries=eye[algorithmIndex==0?"hands":"detections"].toArray();
                landmarks=landmarks&&!entries.isEmpty();
                for(const auto &entry:entries){
                    if(algorithmIndex==0)landmarks=landmarks&&entry.toObject()["landmarks"].toArray().size()==21;
                    if(algorithmIndex==2)landmarks=landmarks&&entry.toObject()["keypoints"].toArray().size()==17;
                }
            }
            QJsonObject result{{"version",app.applicationVersion()},{"hardware_started",false},{"inference",inference},
                {"landmarks_present",landmarks},{"source_file",QFileInfo(parser.value("hand-image")).fileName()},
                {"status",panel->findChild<QLabel*>("handStatus")->text()}};
            if(benchmark){
                result["synthetic_stereo_benchmark"]=true;result["completed_results"]=completed->size();
                result["warm_result_pairs_fps"]=completed->size()>=65?59000.0/(completed->last()-completed->at(5)):0;
                result["warmup_discarded"]=5;
            }
            window.resize(1440,920);QApplication::processEvents();
            result["normal_saved"]=window.grab().save(reportPath+".hand.png");
            window.resize(1080,740);QApplication::processEvents();
            result["small_saved"]=window.grab().save(reportPath+".hand-small.png");
            auto *models=panel->findChild<QTabBar*>("algorithmModel");
            models->setCurrentIndex((algorithmIndex+1)%3);QApplication::processEvents();
            result["model_switch_cleared_result"]=panel->result().isEmpty()&&!panel->active();
            result["model_switch_saved"]=window.grab().save(reportPath+".switch.png");
            window.showDepthPage();QApplication::processEvents();
            result["depth_page_saved"]=window.grab().save(reportPath+".depth.png");
            result["passed"]=landmarks&&result["model_switch_cleared_result"].toBool()&&result["normal_saved"].toBool()&&result["small_saved"].toBool()&&result["depth_page_saved"].toBool();
            QSaveFile output(reportPath);const auto bytes=QJsonDocument(result).toJson();
            const bool saved=output.open(QIODevice::WriteOnly)&&output.write(bytes)==bytes.size()&&output.commit();
            panel->stop();QApplication::exit(saved&&result["passed"].toBool()?0:2);
        });timer->start();
    }
    if(parser.isSet("check-gd32")) {
        window.showGd32Page();
        QTimer::singleShot(250,&window,[&]{
            const auto path=QFileInfo(parser.value("check-gd32")).absoluteFilePath();
            auto *panel=window.findChild<Gd32UpgradePanel*>();
            QJsonObject result{{"version",app.applicationVersion()},{"hardware_started",false},
                {"panel_present",panel!=nullptr},{"idle",panel&&!panel->busy()},
                {"worker_present",QFileInfo::exists(QCoreApplication::applicationDirPath()+"/gd32_0168/gd32_worker.exe")}};
            bool controls=true;
            for(const auto &name:{"gd32Query","gd32Upgrade","gd32Inspect","gd32Reboot"})
                controls=controls&&window.findChild<QPushButton*>(name);
            result["controls_present"]=controls;
            if(auto *sync=window.findChild<SyncPanel*>()){
                QString error;const bool reserved=sync->reserveGd32Maintenance(error);
                result["acquisition_guard"]=reserved&&!sync->startSerial()&&!sync->canRecord()&&sync->gd32SerialReleased();
                if(reserved)sync->releaseGd32Maintenance();
            }
            result["normal_saved"]=window.grab().save(path+".window.png");
            window.resize(1080,740);QApplication::processEvents();
            result["small_saved"]=window.grab().save(path+".small.png");
            auto *firmwareTabs=window.findChild<QTabWidget*>("firmwareTabs");
            result["isp_controls_present"]=window.findChild<QPushButton*>("ispLaunch")&&window.findChild<QLabel*>("ispStatus");
            result["isp_tool_present"]=QFileInfo::exists(QCoreApplication::applicationDirPath()+"/isp/OkSemiWriteTool.exe");
            if(firmwareTabs){firmwareTabs->setCurrentIndex(1);QApplication::processEvents();}
            result["isp_saved"]=window.grab().save(path+".isp.png");
            result["passed"]=panel&&!panel->busy()&&controls&&result["acquisition_guard"].toBool()&&result["worker_present"].toBool()&&
                result["normal_saved"].toBool()&&result["small_saved"].toBool()&&result["isp_controls_present"].toBool()&&result["isp_tool_present"].toBool()&&result["isp_saved"].toBool();
            QSaveFile file(path);const auto bytes=QJsonDocument(result).toJson();
            const bool saved=file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
            QApplication::exit(saved&&result["passed"].toBool()?0:2);
        });
    }
    if(parser.isSet("check-display")) {
        QTimer::singleShot(250,&window,[&]{
            auto result=checkDisplay();
            const bool startupControl=window.findChild<QPushButton*>(QStringLiteral("startAllButton"))!=nullptr;
            const bool recordingControls=window.findChild<QPushButton*>(QStringLiteral("recordVideoButton"))&&
                window.findChild<QPushButton*>(QStringLiteral("recordSessionButton"))&&window.findChild<QLabel*>(QStringLiteral("recordingStatus"));
            const auto *textCapture=window.findChild<QPushButton*>(QStringLiteral("recordVideoButton"));
            result["text_only_capture_controls"]=textCapture&&textCapture->text()==QStringLiteral("开始文本采集");
            result["passed"]=result["passed"].toBool()&&result["text_only_capture_controls"].toBool();
            const bool deltaControl=window.findChild<QLabel*>(QStringLiteral("frameFallDelta"))!=nullptr;
            auto *eventTable=window.findChild<QTableView*>(QStringLiteral("timelineEventTable"));
            const bool eventControl=eventTable&&eventTable->model()&&eventTable->model()->columnCount()==6;
            const bool pinnedControl=window.findChild<QLabel*>("latestTimestamp0")&&window.findChild<QLabel*>("latestTimestamp1")&&
                window.findChild<QLabel*>("latestTimestamp2")&&window.findChild<QLabel*>("timelineInspection")&&
                window.findChild<QPushButton*>("resumeLiveTimeline");
            bool uvcPage=false;
            for(auto *tabs:window.findChildren<QTabWidget*>()) for(int i=0;i<tabs->count();++i)
                uvcPage=uvcPage||tabs->tabText(i).contains(QStringLiteral("USB UVC"));
            const bool displayPassed=result.value("passed").toBool();
            bool realtimeOnly=false;
            if(auto *sync=window.findChild<SyncPanel*>())for(auto *tabs:sync->findChildren<QTabWidget*>())
                if(tabs->count()==1&&tabs->tabText(0)==QStringLiteral("实时曲线"))realtimeOnly=true;
            result["only_realtime_curve_page"]=realtimeOnly;
            result["unified_video_recording_controls"]=recordingControls;
            result["one_click_start_control"]=startupControl; result["hardware_started_by_check"]=false;
            result["frame_fall_delta_control"]=deltaControl; result["manual_usb_header_page_removed"]=!uvcPage;
            result["per_event_timestamp_table"]=eventControl;
            result["pinned_timestamps_and_live_return"]=pinnedControl;
            result["application_version"]=app.applicationVersion();
            if(parser.isSet("serial-file")) if(auto *sync=window.findChild<SyncPanel*>()) {
                result["serial_replay_snapshot"]=sync->snapshotInfo({});
                if(auto *label=window.findChild<QLabel*>("imuProtocolValues")) {
                    result["imu_protocol_text"]=label->text();
                    result["imu_protocol_text_not_clipped"]=label->height()>=label->heightForWidth(label->width());
                }
            }
            result["stream_health_panel"]=window.findChild<QLabel*>("streamHealthSummary")!=nullptr;
            result["passed"]=displayPassed&&startupControl&&recordingControls&&deltaControl&&!uvcPage&&eventControl&&pinnedControl&&realtimeOnly;
            if(parser.isSet("serial-file"))
                result["passed"]=result["passed"].toBool()&&result["imu_protocol_text_not_clipped"].toBool();
            // Explicit display-check mode only: render known events in the real
            // production widget, never substitute these for hardware capture.
            if(parser.isSet("plots")&&eventControl) {
                auto *model=dynamic_cast<TimelineEvents*>(eventTable->model());
                TimestampTimeline *timeline=nullptr;
                for(auto *widget:window.findChildren<QWidget*>()) if(auto *candidate=dynamic_cast<TimestampTimeline*>(widget)) {timeline=candidate; break;}
                QVector<QJsonObject> edges; QVector<Protocol::FrameMetadata> frames;
                constexpr qint64 utc=1796083200000000LL;
                for(int i=0;i<12;++i) {
                    const qint64 us=100000+i*16667;
                    for(int ch=0;ch<2;++ch) for(int rise=0;rise<2;++rise) {
                        const qint64 edgeUs=us+ch+(rise?0:9971);
                        edges.append(QJsonObject{{"channel",ch},{"rising",bool(rise)},{"seq",2*i+(rise?0:1)},{"epoch",0},
                            {"utc_valid",true},{"utc_unix_us",utc+edgeUs},{"mcu_ticks",QString::number(edgeUs*8)},
                            {"host_mono_ns",1000000000LL+edgeUs*1000},{"receive_source","serial_live"},{"serial_connection_id",1},{"simulated",true}});
                    }
                    Protocol::FrameMetadata f; f.sequence=73+i; f.sequenceValid=true; f.localIndex=i+1;
                    f.captureSession=1;f.frameTimeValid=true; f.asciiUnixUs=utc+us+9973; f.receivedNs=1000000000LL+(us+9973)*1000;
                    f.source="SYNTHETIC DISPLAY CHECK"; frames.append(f);
                }
                for(int ch=0;ch<2;++ch) {
                    const qint64 us=100000+12*16667+ch;
                    edges.append(QJsonObject{{"channel",ch},{"rising",true},{"seq",24},{"epoch",0},{"utc_valid",true},
                        {"utc_unix_us",utc+us},{"mcu_ticks",QString::number(us*8)},{"host_mono_ns",1000000000LL+us*1000},
                        {"receive_source","serial_live"},{"serial_connection_id",1},{"simulated",true}});
                }
                if(model) {model->append(edges,frames); result["synthetic_event_rows"]=model->rowCount();}
                if(auto *sync=window.findChild<SyncPanel*>()) {
                    const auto check=sync->midpointDisplayCheck(edges,frames); result["midpoint_check"]=check;
                    result["timestamp_comparison_independent_of_imu"]=check.value("timestamp_comparison_checks").toObject().value("passed");
                    result["passed"]=result["passed"].toBool()&&result["timestamp_comparison_independent_of_imu"].toBool();
                    const auto completed=check.value("displayed_complete_cycles").toArray();bool coherent=completed.size()==2;
                    for(int ch=0;ch<2&&coherent;++ch) {
                        const auto cycle=completed[ch].toObject();
                        const QStringList expected={Protocol::utcNanosecondsText(cycle.value("rise_unix_us").toInteger()*1000),
                            Protocol::utcNanosecondsText(cycle.value("fall_unix_us").toInteger()*1000),cycle.value("midpoint_utc").toString()};
                        for(int j=0;j<3&&coherent;++j) {
                            const auto *label=window.findChild<QLabel*>(QStringLiteral("latestTimestamp%1").arg(2+ch*3+j));
                            coherent=label&&!cycle.isEmpty()&&label->text()==expected[j];
                        }
                    }
                    result["same_completed_cycle_timestamp_display"]=coherent;
                    result["passed"]=result["passed"].toBool()&&coherent;
                    const auto audited=check.value("cycle_validation").toObject().value("channels").toArray();
                    const bool cyclePassed=audited.size()==2&&audited[0].toObject().value("one_frame_cycles").toInteger()==12&&
                        audited[1].toObject().value("one_frame_cycles").toInteger()==12;
                    result["cycle_correspondence_check"]=cyclePassed;
                    result["passed"]=result["passed"].toBool()&&cyclePassed;
                    const auto calibration=check.value("calibration").toObject().value("channels").toArray();
                    const bool midpointPassed=check.value("midpoint_markers").toInteger()>0&&check.value("midpoint_csv_verified").toBool()&&check.value("latest_corrected").toArray().size()==2&&
                        calibration.size()==2&&calibration[0].toObject().value("state")=="ready"&&calibration[1].toObject().value("state")=="ready";
                    result["midpoint_calibration_and_markers"]=midpointPassed;
                    result["passed"]=result["passed"].toBool()&&midpointPassed;
                }
                if(timeline) {
                    timeline->setWindow(.16);
                    if(auto *pause=window.findChild<QPushButton*>("pauseTimelineDrawing")) {
                        pause->setChecked(true);
                        timeline->setWindow(.005);
                        window.findChild<QPushButton*>("resumeLiveTimeline")->click();
                        const bool restored=!timeline->isPaused()&&timeline->followsLatest()&&qAbs(timeline->timeWindow()-.2)<1e-9&&model&&!model->isPaused();
                        result["live_return_restores_follow_and_unpauses"]=restored;
                        result["passed"]=result["passed"].toBool()&&restored;
                    }
                    if(auto *label=window.findChild<QLabel*>(QStringLiteral("frameFallDelta"))) label->setText(QStringLiteral("最新接收 · ")+timeline->comparisonText().section('\n',0,0));
                    result["curve_popup_tooltip_disabled"]=timeline->toolTip().isEmpty();
                }
                if(auto *box=qobject_cast<QGroupBox*>(eventTable->parentWidget())) box->setTitle(QStringLiteral("逐事件时间戳 · 合成显示检查（未连接硬件）"));
                eventTable->scrollToTop();
                for(auto *parent=eventTable->parentWidget();parent;parent=parent->parentWidget())
                    if(auto *scroll=qobject_cast<QScrollArea*>(parent)) {scroll->verticalScrollBar()->setValue(0); break;}
            }
            const QString path=QFileInfo(parser.value("check-display")).absoluteFilePath();
            window.resize(1080,740);
            QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            const bool previewCheck=!parser.isSet("plots")&&!parser.isSet("sync-tab")&&!parser.isSet("serial-file")&&!parser.isSet("exposure-tab");
            result["workspace_small"]=window.workspaceLayoutCheck(previewCheck);
            result["passed"]=result["passed"].toBool()&&result["workspace_small"].toObject().value("passed").toBool();
            if(parser.isSet("plots")) {
                const auto *box=window.findChild<QGroupBox*>("latestTimestampBox");
                const auto *metrics=window.findChild<QLabel*>("pairedFrameEvidence");
                const bool visible=box&&metrics&&box->mapTo(&window,QPoint()).y()>=0&&
                    box->mapTo(&window,QPoint(0,box->height())).y()<window.height()-20&&
                    metrics->height()>=metrics->heightForWidth(metrics->width());
                result["timestamp_comparison_visible_without_scroll_small"]=visible;
                result["passed"]=result["passed"].toBool()&&visible;
            }
            result["small_window_saved"]=window.grab().save(path+".small-window.png");
            // Also verify the normal working size independently of the remote
            // desktop's initial screen-size clamp.
            window.resize(1440,920);
            QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            if(previewCheck) {
                result["workspace_1200p"]=window.workspaceLayoutCheck(true,QSize(3840,1200));
                result["passed"]=result["passed"].toBool()&&result["workspace_1200p"].toObject().value("passed").toBool();
                result["preview_1200p_saved"]=window.grab().save(path+".1200p-window.png");
                window.resize(1706,912);
                result["workspace_wide"]=window.workspaceLayoutCheck(true,QSize(3840,1200));
                result["passed"]=result["passed"].toBool()&&result["workspace_wide"].toObject().value("passed").toBool();
                result["wide_preview_saved"]=window.grab().save(path+".wide-window.png");
                window.resize(1440,920);
            }
            if(parser.isSet("plots")&&!parser.isSet("exposure-tab")) {
                for(auto *widget:window.findChildren<QWidget*>()) if(auto *timeline=dynamic_cast<TimestampTimeline*>(widget)) {
                    const auto latest=timeline->latestTimestamps()[0].toObject();
                    const double time=(latest.value("utc_us").toInteger()-timeline->originUs())/1e6;
                    const QPointF position(66+(time-timeline->viewStart())*(timeline->width()-82)/timeline->timeWindow(),
                        56+(timeline->height()-130)*(1-.35/3.75));
                    QMouseEvent hover(QEvent::MouseMove,position,timeline->mapToGlobal(position.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier);
                    QApplication::sendEvent(timeline,&hover);
                    if(auto *inspector=window.findChild<QLabel*>("timelineInspection")) {
                        const bool complete=inspector->text().contains(".293310Z")&&inspector->text().contains(".288322500Z")&&inspector->text().contains(".288323500Z");
                        result["raw_frame_hover_includes_both_calculated_timestamps"]=complete;
                        result["passed"]=result["passed"].toBool()&&complete;
                    }
                }
            }
            if(parser.isSet("exposure-tab")) if(auto *info=window.findChild<QLabel*>("midpointCalibrationInfo")) {
                const bool readable=info->height()>=info->heightForWidth(info->width());
                result["midpoint_info_not_clipped"]=readable;
                result["passed"]=result["passed"].toBool()&&readable;
            }
            if(parser.isSet("plots")) {
                int column=-1,lastY=-1;bool aligned=true;
                for(int i=0;i<8;++i) {
                    const auto *value=window.findChild<QLabel*>(QStringLiteral("latestTimestamp%1").arg(i));
                    if(!value||value->text().isEmpty()){aligned=false;break;}
                    const auto position=value->mapTo(&window,QPoint());
                    if(column<0)column=position.x();
                    aligned=aligned&&position.x()==column&&position.y()>lastY;lastY=position.y();
                }
                result["video_imu_flash_times_in_one_column"]=aligned;
                result["passed"]=result["passed"].toBool()&&aligned;
                const auto *panel=window.findChild<QWidget*>("streamStatisticsPanel");
                const auto *evidence=window.findChild<QLabel*>("pairedFrameEvidence");
                const auto *state=window.findChild<QLabel*>("customerSyncState");
                const auto *metrics=window.findChild<QLabel*>("customerSyncMetrics");
                const auto *timestamps=window.findChild<QLabel*>("latestTimestamp0");
                const bool customer=panel&&!panel->isVisible()&&evidence&&evidence->isVisible()&&state&&metrics&&timestamps&&
                    evidence->mapTo(&window,QPoint()).x()>timestamps->mapTo(&window,QPoint()).x()&&
                    evidence->text().contains("#84")&&evidence->text().contains("#1200")&&evidence->text().contains("4987.500")&&
                    state->text().contains(QStringLiteral("已结算视频帧与曝光周期一一对应"))&&metrics->text().contains(QStringLiteral("曝光记录不足"));
                result["video_exposure_dashboard_and_same_frame_evidence"]=customer;
                result["passed"]=result["passed"].toBool()&&customer;
                const auto *clock=window.findChild<QLabel*>("customerVerificationElapsed");
                const auto *button=window.findChild<QPushButton*>("startSyncVerification");
                const bool clockClear=clock&&button&&clock->text().contains(QStringLiteral("本段验证时长"))&&
                    clock->mapTo(&window,QPoint()).y()>=button->mapTo(&window,QPoint()).y()+button->height();
                result["verification_clock_separate_from_buttons"]=clockClear;
                result["passed"]=result["passed"].toBool()&&clockClear;
                const auto *counters=window.findChild<QLabel*>("alwaysVisibleAcquisitionCounters");
                const bool countersVisible=counters&&counters->isVisible()&&counters->text().contains(QStringLiteral("丢帧率"))&&
                    counters->text().contains(QStringLiteral("电脑接收（本次开流）：12"))&&
                    counters->text().count(QStringLiteral("GD32曝光帧数 12（本次连接）"))==2&&
                    counters->text().contains(QStringLiteral("↑13 / ↓12"))&&counters->text().contains("PB3");
                result["video_loss_pc_count_and_both_gd32_edge_counts_always_visible"]=countersVisible;
                result["passed"]=result["passed"].toBool()&&countersVisible;
                const auto *counterValue0=window.findChild<QLabel*>(QStringLiteral("frameCounterValue0"));
                const auto *counterValue1=window.findChild<QLabel*>(QStringLiteral("frameCounterValue1"));
                const auto *counterValue2=window.findChild<QLabel*>(QStringLiteral("frameCounterValue2"));
                const auto *counterValue3=window.findChild<QLabel*>(QStringLiteral("frameCounterValue3"));
                const bool frameCounters=window.findChild<QWidget*>(QStringLiteral("frameCounterStrip"))&&counterValue0&&counterValue1&&counterValue2&&counterValue3&&
                    counterValue0->text()==QStringLiteral("84")&&counterValue1->text()==QStringLiteral("12")&&counterValue2->text()==QStringLiteral("12")&&counterValue3->text()==QStringLiteral("12");
                result["four_frame_counters_visible"]=frameCounters;
                result["combined_app0_sequence_and_raw_gd32_cycles"]=frameCounters;
                result["passed"]=result["passed"].toBool()&&frameCounters;
                const auto *caption0=window.findChild<QLabel*>(QStringLiteral("frameCounterCaption0"));
                const auto *caption1=window.findChild<QLabel*>(QStringLiteral("frameCounterCaption2"));
                const auto *comparison=window.findChild<QLabel*>(QStringLiteral("frameCounterComparison"));
                const bool comparisonVisible=caption0&&caption1&&comparison&&comparison->isVisible()&&
                    caption0->text().contains("8.0 ms")&&caption1->text().contains("42.0 ms")&&
                    comparison->text().contains(QStringLiteral("差值不是丢帧数"))&&comparison->text().contains(QStringLiteral("视频 #84"))&&
                    comparison->text().contains(QStringLiteral("PA15 核对周期"))&&comparison->text().contains(QStringLiteral("PB3 核对周期"));
                const auto checks=result.value("midpoint_check").toObject().value("counter_readout_checks").toObject();
                result["counter_receive_ages_and_same_frame_pair_visible"]=comparisonVisible;
                result["counter_readout_context_checks"]=checks;
                result["passed"]=result["passed"].toBool()&&comparisonVisible&&checks.value("passed").toBool();
                const auto *frameImu=window.findChild<QLabel*>(QStringLiteral("frameImuGroupStatus"));
                result["frame_imu_group_status_visible"]=frameImu&&frameImu->isVisible();
                result["passed"]=result["passed"].toBool()&&result["frame_imu_group_status_visible"].toBool();
                const bool ratesVisible=countersVisible&&counters->text().contains(QStringLiteral("电脑接收 60.00 fps"))&&
                    counters->text().contains(QStringLiteral("完整视频 60.00 fps"))&&counters->text().contains(QStringLiteral("源帧率 60.00 fps"))&&
                    counters->text().count(QStringLiteral("闪光灯频率 60.00 Hz"))==2;
                result["video_fps_and_both_flash_hz_always_visible"]=ratesVisible;
                result["passed"]=result["passed"].toBool()&&ratesVisible;
            }
            result["workspace_normal"]=window.workspaceLayoutCheck(previewCheck);
            result["passed"]=result["passed"].toBool()&&result["workspace_normal"].toObject().value("passed").toBool();
            result["window_saved"]=window.grab().save(path+".window.png");
            if(auto *sync=window.findChild<SyncPanel*>()) {
                result["camera_exposure_reset"]=sync->cameraExposureDisplayCheck();
                result["passed"]=result["passed"].toBool()&&result["camera_exposure_reset"].toObject().value("passed").toBool();
                result["camera_disconnected_window_saved"]=window.grab().save(path+".camera-disconnected.png");
            }
            if(auto *sync=window.findChild<SyncPanel*>()) {
                if(!parser.isSet("serial-file")) {
                    result["serial_clear"]=sync->serialClearDisplayCheck();
                    result["passed"]=result["passed"].toBool()&&result["serial_clear"].toObject().value("passed").toBool();
                }
                result["serial_clear_window_saved"]=window.grab().save(path+".serial-cleared.png");
            }
            QFile file(path); const auto data=QJsonDocument(result).toJson();
            const bool saved=file.open(QIODevice::WriteOnly)&&file.write(data)==data.size(); file.close();
            QApplication::exit(result["passed"].toBool()&&saved?0:2);
        });
    }
    if(parser.isSet("smoke")) {
        bool valid=false; const int seconds=parser.value("smoke").toInt(&valid);
        if(!valid||seconds<2||seconds>3600) return 4;
        QTimer::singleShot(200,&window,[&]{window.startSmoke(seconds,parser.value("device"),parser.value("format"),QFileInfo(parser.value("report")).absoluteFilePath());});
    }
    return app.exec();
}
