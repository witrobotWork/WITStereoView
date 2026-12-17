#include "kalibrcapture.h"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QPainter>
#include <iostream>
#include <stdexcept>
namespace {
int checks=0;
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
QJsonObject read(const QString &path) {QFile file(path);check(file.open(QIODevice::ReadOnly),"read");return QJsonDocument::fromJson(file.readAll()).object();}
void save(const QString &path,const QJsonObject &value) {QFile file(path);check(file.open(QIODevice::WriteOnly),"write");file.write(QJsonDocument(value).toJson());}
constexpr qint64 base=1796083200000000LL;
void fixture(const QString &path,bool gap=false,bool invalidUtc=false,bool missingEdge=false,QSize size={64,24}) {
    KalibrCapture capture;QString error;
    QJsonObject session{{"left_strobe_channel",0},{"clock_confirmed",true},{"frame_mapping_confirmed",true},
        {"capture_session",1},{"serial_connection_id",7},{"serial_epoch",0},{"epoch2000",true},
        {"width",size.width()},{"height",size.height()},{"nominal_fps",60},{"tag_columns",5},{"tag_rows",5},{"tag_size_mm",60},{"tag_gap_mm",18}};
    check(capture.start(path,session,&error),"start fixture");
    QImage source(size,QImage::Format_RGB32);source.fill(Qt::red);{QPainter painter(&source);painter.fillRect(size.width()/2,0,size.width()/2,size.height(),Qt::blue);}
    QByteArray jpeg;QBuffer encoded(&jpeg);encoded.open(QIODevice::WriteOnly);check(source.save(&encoded,"JPEG",100),"encode");
    QVector<QJsonObject> batch;
    const auto add=[&](QJsonObject r) {
        r["host_mono_ns"]=Protocol::monotonicNs();r["epoch"]=0;r["serial_connection_id"]=7;r["receive_source"]="serial_live";batch.append(r);
        if(batch.size()>=64){capture.serial("raw",batch);batch.clear();}
    };
    add({{"kind","imu_info"},{"config_verified",true},{"accel_range_g",4},{"gyro_range_dps",500},{"odr_hz",1600},{"calibration_version",0}});
    add({{"kind","imu_bias"},{"bias_state",2}});
    for(int i=0;i<7000;++i) {
        const qint64 t=i*625;
        add({{"kind","imu"},{"wire_version",2},{"seq",(65000+i)%65536},{"flags",51},{"utc_valid",!(invalidUtc&&i==6000)},
            {"utc_unix_us",base+t},{"mcu_timestamp_us",QString::number(1000000+t)},
            {"data_valid",true},{"drdy_timestamp_valid",true},{"acquisition_gap",gap&&i==6000},{"saturated",false},
            {"accel_raw",QJsonArray{0,0,8192}},{"gyro_raw",QJsonArray{655,0,0}}});
    }
    for(int i=0;i<261;++i) {
        const qint64 t=i*16666;
        for(int ch=0;ch<2;++ch) {
            for(int falling=0;falling<2;++falling) {
                if(missingEdge&&i==220&&ch==0&&falling)continue;
                const auto delta=t+20-ch*4+(falling?9971:0);
                add({{"kind","edge"},{"seq",i*2+falling},{"channel",ch},{"rising",!falling},
                    {"utc_valid",true},{"utc_unix_us",base+delta},{"mcu_ticks",QString::number((1000000+delta)*8)},
                    {"uart_dropped",0},{"capture_overruns",0}});
            }
        }
        if(i>=260)continue;
        Protocol::FrameMetadata frame;frame.captureSession=1;frame.localIndex=i+1;frame.sequence=i+1;
        frame.sequenceValid=frame.frameTimeValid=true;frame.asciiUnixUs=base+t+10192;frame.receivedNs=Protocol::monotonicNs();
        capture.frame(jpeg,frame);
    }
    if(!batch.isEmpty())capture.serial("tail",batch);
    capture.stop();capture.wait();check(capture.status()["error"].toString().isEmpty(),"writer");
}
void run() {
    QTemporaryDir temp;check(temp.isValid(),"temp");
    const auto valid=temp.filePath("valid");fixture(valid);
    auto quality=KalibrDataset::process(valid);
    if(!quality["ready_for_export"].toBool())std::cerr<<QJsonDocument(quality).toJson().constData();
    check(quality["ready_for_export"].toBool(),"valid complete data");
    check(quality["paired_frames"].toInteger()>50,"warmup retained useful images");
    check(std::abs(quality["imu_measured_rate_hz"].toDouble()-1600)<.01,"measured rate");
    auto manifest=read(valid+"/session.json");manifest["frame_mapping_confirmed"]=false;save(valid+"/session.json",manifest);
    quality=KalibrDataset::process(valid,true);
    check(quality["data_checks_passed"].toBool()&&!quality["ready_for_export"].toBool()&&!QDir(valid+"/dataset").exists(),"unconfirmed physical mapping cannot silently export");
    manifest["frame_mapping_confirmed"]=true;save(valid+"/session.json",manifest);
    quality=KalibrDataset::process(valid,true);
    check(quality["prepared"].toBool(),"PNG and CSV export");
    const auto dirs=QDir(valid+"/dataset").entryList(QDir::NoDotAndDotDot|QDir::AllEntries);
    check(dirs==QStringList{"cam0","cam1","imu0.csv"},"bag creator folder contains only measurements");
    const auto names=QDir(valid+"/dataset/cam0").entryList({"*.png"},QDir::Files,QDir::Name);
    check(!names.isEmpty()&&names.first().endsWith("500.png"),"odd exposure width preserves half microsecond in integer ns");
    const QImage left(valid+"/dataset/cam0/"+names.first());
    const auto rightNames=QDir(valid+"/dataset/cam1").entryList({"*.png"},QDir::Files,QDir::Name);
    const QImage right(valid+"/dataset/cam1/"+rightNames.first());
    check(left.size()==QSize(32,24)&&left.pixelColor(4,4).red()>240&&right.pixelColor(4,4).blue()>240,"full resolution and correct physical image halves");
    check(names.first().chopped(4).toLongLong()-rightNames.first().chopped(4).toLongLong()==4000,"separate per-eye midpoint timestamps");
    QFile csv(valid+"/dataset/imu0.csv");check(csv.open(QIODevice::ReadOnly),"CSV");
    const auto bytes=csv.readAll();
    check(bytes.startsWith("timestamp,omega_x,omega_y,omega_z,alpha_x,alpha_y,alpha_z\n"),"Kalibr schema");
    const auto row=bytes.split('\n').at(1).split(',');
    check(std::abs(row[1].toDouble()-10*3.14159265358979323846/180)<1e-12&&std::abs(row[6].toDouble()-9.80665)<1e-12,"nominal SI conversion; no gravity or bias removal");
    check(KalibrDataset::process(valid,true)["existing_export"].toBool()&&read(valid+"/quality.json")["prepared"].toBool(),"never overwrite exported dataset or successful report");
    const auto staticPath=temp.filePath("static");fixture(staticPath);
    auto staticSession=read(staticPath+"/session.json");staticSession["purpose"]="static_noise";
    staticSession["left_strobe_channel"]=-1;staticSession["clock_confirmed"]=false;staticSession["frame_mapping_confirmed"]=false;
    save(staticPath+"/session.json",staticSession);
    QFile frameLog(staticPath+"/diagnostics/frames.jsonl");check(frameLog.open(QIODevice::WriteOnly|QIODevice::Truncate),"clear frames for IMU-only fixture");frameLog.close();
    quality=KalibrDataset::process(staticPath,true);
    check(quality["prepared"].toBool()&&quality["selected_imu_records"].toInteger()>1600&&!QDir(staticPath+"/dataset/cam0").exists(),"static IMU export needs no camera or exposure confirmations");
    const auto corrupt=temp.filePath("corrupt");fixture(corrupt);
    const auto originals=QDir(corrupt+"/diagnostics/original").entryList({"*.jpg"},QDir::Files,QDir::Name);
    QFile corruptJpeg(corrupt+"/diagnostics/original/"+originals[210]);
    check(corruptJpeg.open(QIODevice::WriteOnly|QIODevice::Truncate),"corrupt JPEG fixture");corruptJpeg.write("invalid JPEG");corruptJpeg.close();
    quality=KalibrDataset::process(corrupt,true);
    check(!quality["prepared"].toBool()&&!QDir(corrupt+"/dataset").exists(),"decode failure never commits dataset");
    const auto gapped=temp.filePath("gapped");fixture(gapped,true);
    quality=KalibrDataset::process(gapped,true);
    check(!quality["ready_for_export"].toBool()&&quality["imu_gap_flags"].toInteger()==1,"GAP rejects dataset");
    const auto invalid=temp.filePath("invalid");fixture(invalid,false,true);
    check(!KalibrDataset::process(invalid)["ready_for_export"].toBool(),"invalid UTC inside stable interval cannot disappear");
    const auto missing=temp.filePath("missing");fixture(missing,false,false,true);
    check(!KalibrDataset::process(missing)["ready_for_export"].toBool(),"missing exposure edge rejects dataset");
}
}
int main(int argc,char **argv) {
    QGuiApplication app(argc,argv);
    try {
        if(app.arguments().contains("--full-resolution")) {
            QTemporaryDir temp;check(temp.isValid(),"large temp");const auto dir=temp.filePath("large");
            fixture(dir,false,false,false,QSize(3840,1080));
            const auto report=KalibrDataset::process(dir,true);
            if(!report["prepared"].toBool())std::cerr<<QJsonDocument(report).toJson().constData();
            check(report["prepared"].toBool()&&report["eye_width"]==1920&&report["eye_height"]==1080,"1920x1080 per eye PNG export");
            const auto files=QDir(dir+"/dataset/cam0").entryList({"*.png"},QDir::Files);
            check(QImage(dir+"/dataset/cam0/"+files.first()).size()==QSize(1920,1080),"PNG dimensions from decoded full resolution source");
            std::cout<<"Full-resolution synthetic export: "<<files.size()<<" stereo pairs, 1920x1080 per eye\n";
        }else run();
        std::cout<<"PASS "<<checks<<" Kalibr capture assertions\n";return 0;
    }
    catch(const std::exception &e){std::cerr<<"FAIL "<<checks<<": "<<e.what()<<'\n';return 1;}
}
