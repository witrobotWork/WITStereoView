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
    return {[state=driver,jpeg](Capture &capture){
        state->offGui=state->offGui.load()&&QThread::currentThread()!=qApp->thread();
        const int attempt=++state->opens;
        QThread::msleep(attempt==4?50:450);
        if(attempt==2) return false;
        if(attempt!=4) capture.receive(jpeg.constData(),jpeg.size());
        return true;
    },[state=driver]{
        state->offGui=state->offGui.load()&&QThread::currentThread()!=qApp->thread(); QThread::msleep(80);
    }};
}
void MainWindow::startResponsivenessCheck(const QString &path) {
    QApplication::setQuitOnLastWindowClosed(false);
    struct Check {
        QElapsedTimer all,phase,heartbeat; int state=0,ticks=0,opens=0,first=0;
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
        const bool idle=!m_capture.busy()&&!m_stopping&&!m_opening;
        check->maxGap=qMax(check->maxGap,check->heartbeat.nsecsElapsed()/1e6); check->heartbeat.restart(); ++check->ticks;
        try {
            require(check->all.elapsed()<15000,"startup regression timed out");
            switch(check->state) {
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
                if(m_connected&&m_firstFrame) {check->report["first_frame_and_open_are_distinct"]=true; click(m_stop); advance(5);} break;
            case 5:
                if(idle) {click(m_start); advance(6);} break;
            case 6:
                if(m_connected&&(check->phase.elapsed()>4500||m_log->toPlainText().contains(QStringLiteral("尚未收到首帧")))) {
                    require(!m_firstFrame&&m_log->toPlainText().contains(QStringLiteral("尚未收到首帧")),"slow/no first frame must be recorded while UI keeps running");
                    check->report["no_first_frame_wait_logged"]=true; click(m_stop); advance(7);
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
