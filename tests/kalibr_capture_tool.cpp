#include "kalibrcapture.h"
#include "dshowcapture.h"
#include "serialreceiver.h"
#include <QGuiApplication>
#include <QCommandLineParser>
#include <QTimer>
#include <QDir>
#include <QSaveFile>
#include <QJsonDocument>
#include <iostream>

// Hardware diagnostic uses the same callback/writer/export implementation as
// the UI. No maintenance commands, resets or UVC property writes.
int main(int argc,char **argv) {
    QGuiApplication app(argc,argv);QCommandLineParser args;args.addHelpOption();
    args.addOptions({{"output","New capture directory","path"},{"port","Port","port","COM28"},{"seconds","After first received frame","s","12"},
        {"left-channel","Explicit cam0 STROBE mapping (0/1); default unconfirmed","ch","-1"},
        {"confirm-clock","Confirm common clock and strobe meaning"},{"confirm-frame","Confirm independently verified frame mapping"},
        {"prepare","Prepare full PNG/CSV after recording; requires confirmations"},
        {"imu-only","Record static raw IMU without opening the camera"}});
    args.process(app);
    if(args.value("output").isEmpty()||args.value("seconds").toInt()<5)return 3;
    const bool imuOnly=args.isSet("imu-only");
    Capture capture;capture.setPreviewEnabled(false);SerialReceiver serial;KalibrCapture recorder;
    VideoDevice device;VideoFormat format;
    for(const auto &d:Capture::devices())if(d.name=="PC Camera")for(const auto &f:d.videoFormats())
        if(f.size==QSize(3840,1080)&&f.pixelName=="MJPG"&&f.maxFps>=59){device=d;format=f;}
    if(!imuOnly&&(device.isNull()||format.isNull()))return 4;
    format.targetFps=60;
    QObject::connect(&serial,&SerialReceiver::message,&app,[](const QString &s){std::cout<<s.toUtf8().constData()<<std::endl;});
    QObject::connect(&capture,&Capture::error,&app,[&](const QString &s){std::cerr<<s.toUtf8().constData()<<std::endl;app.exit(5);});
    serial.begin(args.value("port"),1000000);if(!imuOnly)capture.open(device,format);
    bool started=false,stopping=false; qint64 first=0;QJsonObject manifest;
    const auto transport=[&]{
        const auto s=serial.snapshot();return QJsonObject{{"bad_crc",qint64(s.badCrc)},{"driver_overruns",qint64(s.driverOverruns)},
            {"driver_framing",qint64(s.driverFramingErrors)},{"driver_parity",qint64(s.driverParityErrors)},{"driver_breaks",qint64(s.driverBreaks)}};
    };
    QTimer timer;timer.setInterval(100);const auto openedAt=Protocol::monotonicNs();
    QObject::connect(&timer,&QTimer::timeout,&app,[&] {
        const auto s=serial.snapshot();
        if(!started&&Protocol::monotonicNs()-openedAt>10000000000LL&&s.connected&&!s.imu["utc_valid"].toBool()) {
            const QJsonObject diagnostics{{"reason","no_valid_raw_imu"},{"imu_count",qint64(s.imuCount)},
                {"status",s.status},{"gpio_inputs",s.gpioDiag},{"bad_crc",qint64(s.badCrc)},{"bytes",qint64(s.bytes)}};
            std::cout<<QJsonDocument(diagnostics).toJson().constData()<<std::endl;
            app.exit(8);return;
        }
        if(!started&&(imuOnly||capture.running())&&s.connected&&s.imu["utc_valid"].toBool()) {
            manifest={{"capture_session",qint64(capture.sessionId())},{"serial_connection_id",qint64(s.connectionId)},{"serial_epoch",qint64(s.clockEpoch)},
                {"left_strobe_channel",args.value("left-channel").toInt()},{"clock_confirmed",args.isSet("confirm-clock")},{"frame_mapping_confirmed",args.isSet("confirm-frame")},
                {"epoch2000",true},{"width",3840},{"height",1080},{"nominal_fps",60},{"tag_columns",5},{"tag_rows",5},{"tag_size_mm",60},{"tag_gap_mm",18},
                {"transport_start",transport()},{"purpose",imuOnly?"static_noise":"pipeline_diagnostic"}};
            QString error;
            if(!recorder.start(args.value("output"),manifest,&error)){std::cerr<<error.toUtf8().constData();app.exit(6);return;}
            if(!imuOnly)capture.setOriginalObserver([&](const QByteArray &b,const Protocol::FrameMetadata &m){recorder.frame(b,m);});
            serial.setRecordObserver([&](QByteArrayView b,const QVector<QJsonObject> &r){recorder.serial(b,r);});started=true;
            if(imuOnly)first=Protocol::monotonicNs();
        }
        if(capture.count()&&!first)first=Protocol::monotonicNs();
        // Drain GUI telemetry queues as the normal UI does.
        capture.takeMetadata();serial.takeSyncBatch();serial.takePlotSamples();
        if(started&&!stopping&&first&&Protocol::monotonicNs()-first>=args.value("seconds").toLongLong()*1000000000LL) {
            capture.setOriginalObserver({});serial.setRecordObserver({});recorder.stop(transport());stopping=true;
        }
        if(stopping&&!recorder.running()) {
            timer.stop();recorder.wait();capture.close();serial.stop();serial.wait();
            const auto report=KalibrDataset::process(args.value("output"),args.isSet("prepare"));
            std::cout<<QJsonDocument(report).toJson().constData()<<std::endl;
            app.exit(report["data_checks_passed"].toBool()?0:2);
        }
    });
    timer.start();QTimer::singleShot(90000,&app,[&]{app.exit(7);});
    const int result=app.exec();capture.setOriginalObserver({});serial.setRecordObserver({});recorder.stop();recorder.wait();serial.stop();serial.wait();
    return result;
}
