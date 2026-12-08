#include "mainwindow.h"
#include <QApplication>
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

int main(int argc,char **argv) {
    // Native DirectShow capture/controls with Qt Widgets and QVideoFrame display.
    // Camera preview does not open audio devices or request a microphone.
    qputenv("QT_OPENGL", "software");
    qputenv("QT_QUICK_BACKEND", "software");
    QCoreApplication::setAttribute(Qt::AA_UseSoftwareOpenGL);
    QApplication app(argc,argv);
    app.setApplicationName("WITStereoView"); app.setOrganizationName("WITMotion"); app.setApplicationVersion("0.8.4");
    QCommandLineParser parser; parser.setApplicationDescription(QStringLiteral("维特智能全局双目相机上位机")); parser.addHelpOption(); parser.addVersionOption();
    parser.addOptions({{"check-display","Check stereo cropping with generated pixels and save UI/report","path"},{"probe","Write device and format inventory to JSON","path"},{"smoke","Preview for N seconds and write a report","seconds"},
                       {"replay-serial","Parse recorded serial binary to JSON, without connecting hardware","path"},
                       {"inspect-jpeg","Parse original JPEG APP0 metadata to JSON","path"},
                       {"inspect-uvc","Parse one USB UVC payload header, hexadecimal bytes","hex"},
                       {"analyze-exposure","Analyze one Qt recording directory; phase comparison does not prove accuracy","directory"},
                       {"check-camera-startup","Verify asynchronous startup/cancel with a synthetic delayed driver, without hardware","path"},
                       {"exposure-tab","Open the exposure timing validation page"},
                       {"sync-tab","Open the synchronization data page"},{"plots","Open telemetry plots"},{"serial-file","Replay a serial binary file in the GUI","path"},
                       {"device","Device name substring","name"},{"format","Preferred resolution, e.g. 3840x1080","size"},
                       {"report","Smoke report path","path","smoke.json"}}); parser.process(app);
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
    if(parser.isSet("check-display")) {
        QTimer::singleShot(250,&window,[&]{
            auto result=checkDisplay();
            const bool startupControl=window.findChild<QPushButton*>(QStringLiteral("startAllButton"))!=nullptr;
            const bool recordingControls=window.findChild<QPushButton*>(QStringLiteral("recordVideoButton"))&&
                window.findChild<QPushButton*>(QStringLiteral("recordSessionButton"))&&window.findChild<QLabel*>(QStringLiteral("recordingStatus"));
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
            result["unified_video_recording_controls"]=recordingControls;
            result["one_click_start_control"]=startupControl; result["hardware_started_by_check"]=false;
            result["frame_fall_delta_control"]=deltaControl; result["manual_usb_header_page_removed"]=!uvcPage;
            result["per_event_timestamp_table"]=eventControl;
            result["pinned_timestamps_and_live_return"]=pinnedControl;
            result["application_version"]=app.applicationVersion();
            result["passed"]=displayPassed&&startupControl&&recordingControls&&deltaControl&&!uvcPage&&eventControl&&pinnedControl;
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
                            {"host_mono_ns",1000000000LL+edgeUs*1000},{"receive_source","serial_live"},{"simulated",true}});
                    }
                    Protocol::FrameMetadata f; f.sequence=73+i; f.sequenceValid=true; f.localIndex=i+1;
                    f.frameTimeValid=true; f.asciiUnixUs=utc+us+9973; f.receivedNs=1000000000LL+(us+9973)*1000;
                    f.source="SYNTHETIC DISPLAY CHECK"; frames.append(f);
                }
                for(int ch=0;ch<2;++ch) {
                    const qint64 us=100000+12*16667+ch;
                    edges.append(QJsonObject{{"channel",ch},{"rising",true},{"seq",24},{"epoch",0},{"utc_valid",true},
                        {"utc_unix_us",utc+us},{"mcu_ticks",QString::number(us*8)},{"host_mono_ns",1000000000LL+us*1000},
                        {"receive_source","serial_live"},{"simulated",true}});
                }
                if(model) {model->append(edges,frames); result["synthetic_event_rows"]=model->rowCount();}
                if(auto *sync=window.findChild<SyncPanel*>()) {
                    const auto check=sync->midpointDisplayCheck(edges,frames); result["midpoint_check"]=check;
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
                    auto stamps=timeline->latestTimestampTexts();
                    const auto calibrationCheck=result.value("midpoint_check").toObject();
                    const auto corrected=calibrationCheck.value("latest_corrected").toArray();
                    for(const auto &entry:corrected) {
                        const auto value=entry.toObject(); const int channel=value.value("channel").toInt();
                        if(channel>=0&&channel<2) stamps[channel+1]+=QStringLiteral("\n校正 ")+value.value("calibrated_frame_utc").toString();
                    }
                    for(int i=0;i<3;++i) if(auto *label=window.findChild<QLabel*>(QStringLiteral("latestTimestamp%1").arg(i))) label->setText(stamps[i]);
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
            result["small_window_saved"]=window.grab().save(path+".small-window.png");
            // Also verify the normal working size independently of the remote
            // desktop's initial screen-size clamp.
            window.resize(1440,920);
            QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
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
            result["workspace_normal"]=window.workspaceLayoutCheck(previewCheck);
            result["passed"]=result["passed"].toBool()&&result["workspace_normal"].toObject().value("passed").toBool();
            result["window_saved"]=window.grab().save(path+".window.png");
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
