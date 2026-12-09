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
#include <QFontDatabase>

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
    app.setApplicationName("WITStereoView"); app.setOrganizationName("WITMotion"); app.setApplicationVersion("0.11.14+VideoFirst");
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
            result["stream_health_panel"]=window.findChild<QLabel*>("streamHealthSummary")!=nullptr;
            result["passed"]=displayPassed&&startupControl&&recordingControls&&deltaControl&&!uvcPage&&eventControl&&pinnedControl&&realtimeOnly;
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
                result["serial_clear"]=sync->serialClearDisplayCheck();
                result["passed"]=result["passed"].toBool()&&result["serial_clear"].toObject().value("passed").toBool();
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
