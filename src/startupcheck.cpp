#include "startupcheck.h"
#include "mainwindow.h"
#include <QApplication>
#include <QBuffer>
#include <QCloseEvent>
#include <QSaveFile>
#include <QJsonDocument>
#include <QThread>
#include <stdexcept>

namespace {
struct DriverState {std::atomic<int> opens{0}; std::atomic<bool> offGui{true};};
std::shared_ptr<DriverState> driver;
}
Capture::DriverHooks startupCheckHooks() {
    driver=std::make_shared<DriverState>();
    QImage pixels(64,32,QImage::Format_RGB32); pixels.fill(Qt::green);
    QByteArray jpeg; QBuffer buffer(&jpeg); buffer.open(QIODevice::WriteOnly); pixels.save(&buffer,"JPG");
    const auto insufficientEntropy=jpeg.left(jpeg.size()-10)+QByteArray::fromHex("ffd9");
    QByteArray widerJpeg; QBuffer widerBuffer(&widerJpeg); widerBuffer.open(QIODevice::WriteOnly);
    pixels.scaled(96,32).save(&widerBuffer,"JPG");
    return {[state=driver,jpeg,insufficientEntropy,widerJpeg](Capture &capture){
        state->offGui=state->offGui.load()&&QThread::currentThread()!=qApp->thread();
        const int attempt=++state->opens;
        QThread::msleep(attempt==4?50:450);
        if(attempt==2) return false;
        if(attempt==3) {
            // Model an old graph delivering a late callback after restart.
            capture.receive(jpeg.constData(),jpeg.size(),-1,1);
            for(int i=0;i<4;++i)capture.receive(jpeg.constData(),jpeg.size()-2);
        }
        if(attempt==4) capture.receive(insufficientEntropy.constData(),insufficientEntropy.size());
        else if(attempt>=6) capture.receive(widerJpeg.constData(),widerJpeg.size());
        else capture.receive(jpeg.constData(),jpeg.size());
        return true;
    },[state=driver]{
        state->offGui=state->offGui.load()&&QThread::currentThread()!=qApp->thread(); QThread::msleep(80);
    }};
}
void MainWindow::startResponsivenessCheck(const QString &path) {
    QApplication::setQuitOnLastWindowClosed(false);
    struct Check {
        QElapsedTimer all,phase,heartbeat; int state=-2,ticks=0,opens=0,first=0;
        quint64 sessionBeforeSwitch=0;
        double maxGap=0,maxClick=0; QJsonObject report{{"synthetic_only",true},{"hardware_started",false}};
    };
    auto check=std::make_shared<Check>(); check->all.start(); check->phase.start(); check->heartbeat.start();
    auto *timer=new QTimer(this); timer->setInterval(10);
    connect(&m_capture,&Capture::opened,timer,[check]{++check->opens;});
    connect(&m_capture,&Capture::firstFrame,timer,[check]{++check->first;});
    const auto finish=[this,check,timer,path](const QString &error){
        timer->stop(); check->report["passed"]=error.isEmpty(); check->report["error"]=error;
        check->report["ui_heartbeats"]=check->ticks; check->report["max_heartbeat_gap_ms"]=check->maxGap;
        check->report["max_button_return_ms"]=check->maxClick;
        check->report["driver_calls_off_gui_thread"]=driver->offGui.load();
        check->report["application_version"]=QCoreApplication::applicationVersion();
        check->report["window_saved"]=grab().save(path+".window.png");
        QSaveFile file(path); const auto bytes=QJsonDocument(check->report).toJson();
        const bool saved=file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
        QApplication::exit(error.isEmpty()&&saved?0:2);
    };
    connect(timer,&QTimer::timeout,this,[this,check,finish]{
        const auto require=[](bool ok,const char *why){if(!ok) throw std::runtime_error(why);};
        const auto click=[&](QPushButton *button){QElapsedTimer elapsed; elapsed.start(); button->click();
            check->maxClick=qMax(check->maxClick,elapsed.nsecsElapsed()/1e6);};
        const auto advance=[&](int state){check->state=state; check->phase.restart();};
        const bool idle=!m_capture.busy()&&!m_stopping&&!m_opening&&!m_cameraRetryDelay.isActive();
        check->maxGap=qMax(check->maxGap,check->heartbeat.nsecsElapsed()/1e6); check->heartbeat.restart(); ++check->ticks;
        try {
            require(check->all.elapsed()<15000,"startup regression timed out");
            switch(check->state) {
            case -2:
                m_capture.open(selectedDevice(),{{3840,1200},30,60,"MJPG",0,60});
                require(!m_capture.busy()&&driver->opens==0,"disabled mode must be rejected before scheduling the driver");
                advance(-1); break;
            case -1:
                if(!m_errors.isEmpty()) {
                    require(!m_capture.running()&&driver->opens==0,"disabled mode must never touch the driver");
                    check->report["disabled_3840x1200_rejected_before_driver"]=true;
                    advance(0);
                } break;
            case 0:
                click(m_start); require(m_opening&&!m_start->isEnabled()&&m_start->text().contains(QStringLiteral("正在打开")),"click must update state immediately");
                require(m_log->toPlainText().contains(QStringLiteral("已接收连接请求")),"request acknowledgement must be logged immediately"); advance(1); break;
            case 1:
                if(check->phase.elapsed()>80) {click(m_stop); require(m_stopping,"cancel must be acknowledged immediately"); advance(2);} break;
            case 2:
                if(idle) {
                    require(check->opens==0&&check->first==0&&!m_connected,"cancelled start must not publish late connected/first-frame signals");
                    check->report["cancel_suppresses_stale_success"]=true; click(m_start); advance(3);
                } break;
            case 3:
                if(idle) {
                    require(!m_errors.isEmpty()&&m_state->text().contains(QStringLiteral("失败")),"driver failure must be shown and logged");
                    check->report["failure_logged_and_retry_enabled"]=m_start->isEnabled(); click(m_start); advance(4);
                } break;
            case 4:
                if(m_connected&&m_firstFrame) {
                    const auto health=m_capture.health();
                    require(health.value("received").toInteger()==5&&health.value("valid_samples").toInteger()==1&&
                        health.value("invalid_samples").toInteger()==4,"raw receive counters must include rejected JPEGs exactly once");
                    const auto evidence=m_capture.receiveDiagnostics().value("rejected_samples").toArray();
                    require(evidence.size()==3,"rejected raw sample retention must be bounded to three");
                    const auto sample=evidence[0].toObject();const auto raw=QByteArray::fromHex(sample.value("raw_hex").toString().toLatin1());
                    require(sample.value("raw_complete").toBool()&&raw.size()==sample.value("sample_bytes").toInteger()&&
                        sample.value("sample_validation_error")=="missing_terminal_eoi"&&Protocol::mjpgSampleIssue(raw)=="missing_terminal_eoi",
                        "exported rejected sample preserves raw bytes and explicit reason");
                    check->report["rejected_raw_evidence_bounded_and_replayable"]=true;
                    check->report["rejected_sample_still_counted_and_audited"]=true;
                    check->report["late_callback_from_previous_graph_rejected"]=true;
                    Protocol::FrameMetadata rawMetadata;int rawBytes=0;
                    const auto latestRaw=m_capture.latestOriginal(&rawMetadata,&rawBytes);
                    require(!latestRaw.isEmpty()&&latestRaw.size()==rawBytes&&rawMetadata.sampleValid&&
                        rawMetadata.captureSession==m_capture.sessionId()&&Protocol::mjpgSampleComplete(latestRaw),
                        "latest raw snapshot must retain the current session input and its metadata");
                    const auto originalSession=m_capture.sessionId();
                    m_capture.beginSerialFrameCounts();
                    require(m_capture.health(true).value("received").toInteger()==0&&m_capture.count()==5,
                        "opening the serial link zeros the PC count without restarting the camera");
                    m_capture.receive(latestRaw.constData(),latestRaw.size());
                    m_capture.receive(latestRaw.constData(),latestRaw.size()-2);
                    const auto connectionHealth=m_capture.health(true);
                    require(connectionHealth.value("received").toInteger()==2&&connectionHealth.value("valid_samples").toInteger()==1&&
                        connectionHealth.value("invalid_samples").toInteger()==1,"only new video samples belong to the serial connection");
                    m_capture.beginSerialFrameCounts();
                    require(m_capture.health(true).value("received").toInteger()==0&&m_capture.count()==7&&m_capture.sessionId()==originalSession,
                        "reopening the serial link clears the scoped counts again, with the same camera and frame indices");
                    check->report["serial_reconnect_zeros_video_counts_with_camera_running"]=true;
                    check->report["current_session_raw_snapshot_available"]=true;
                    check->report["first_frame_and_open_are_distinct"]=true; click(m_stop); advance(5);
                } break;
            case 5:
                if(idle) {click(m_start); advance(6);} break;
            case 6:
                if(m_connected&&driver->opens==4&&m_log->toPlainText().contains(QStringLiteral("尚未收到首帧"))) {
                    require(m_capture.receiveDiagnostics().value("rejected_samples").toArray().isEmpty(),"new session must not export preceding session rejected samples");
                    require(!m_firstFrame,"a running graph with a damaged image must not claim a first frame");
                    const auto health=m_capture.health();
                    require(health.value("valid_samples").toInteger()==1&&
                        health.value("preview").toObject().value("decode_errors").toInteger()==1,
                        "structure-valid entropy damage must be rejected by the decoder before the first frame");
                    check->report["no_first_frame_wait_logged"]=true;
                }
                if(m_connected&&m_firstFrame&&m_displayCount>0&&driver->opens==5) {
                    require(m_cameraRetryUsed&&check->report.value("no_first_frame_wait_logged").toBool()&&
                        m_log->toPlainText().contains(QStringLiteral("自动重开一次")),"missing first frame retries one closed graph and recovers visible preview");
                    require(m_capture.count()==1,"old graph samples do not leak into the automatically reopened stream");
                    require(m_cameraReleasedAt.elapsed()>=400,"reopen must wait for the release interval");
                    check->report["first_frame_timeout_reopens_and_recovers_preview"]=true;
                    check->report["damaged_first_frame_is_withheld"]=true;
                    check->sessionBeforeSwitch=m_capture.sessionId();
                    m_format->setCurrentIndex(1);
                    click(m_apply);
                    require(m_opening&&!m_connected,"format apply starts a new session asynchronously");
                    advance(10);
                } break;
            case 10:
                if(m_connected&&m_firstFrame&&m_displayCount>0) {
                    require(driver->opens==6&&m_capture.sessionId()!=check->sessionBeforeSwitch&&
                        m_capture.latest().size()==QSize(96,32)&&m_capture.count()==1,
                        "new format must publish a fresh frame and isolate the previous session");
                    check->report["live_format_switch_publishes_new_session_and_size"]=true;
                    click(m_stop);advance(7);
                } break;
            case 7:
                if(idle) {click(m_start); advance(8);} break;
            case 8:
                if(check->phase.elapsed()>80) {QElapsedTimer elapsed; elapsed.start(); close(); check->maxClick=qMax(check->maxClick,elapsed.nsecsElapsed()/1e6); advance(9);} break;
            case 9:
                if(idle&&!isVisible()) {
                    require(check->maxClick<100&&check->maxGap<250&&check->ticks>100,"GUI must remain responsive during delayed driver calls");
                    require(driver->offGui,"driver/COM operations must run off GUI thread");
                    check->report["close_during_start_is_async"]=true; finish({});
                } break;
            }
        } catch(const std::exception &error) {finish(QString::fromUtf8(error.what()));}
    });
    timer->start();
}
