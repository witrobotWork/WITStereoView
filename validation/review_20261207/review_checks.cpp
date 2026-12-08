#include "syncpanel.h"
#include <QApplication>
#include <QFileDialog>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QDir>
#include <QtEndian>
#include <QThread>
#include <QBuffer>
#include <QSettings>
#include <QFileInfo>
#include <QVBoxLayout>
#include <iostream>
#include <functional>
#include <stdexcept>

namespace {
void require(bool ok,const char *why) {if(!ok) throw std::runtime_error(why);}
void pump(int ms=50) {
    QElapsedTimer t;t.start();
    while(t.elapsed()<ms) {QApplication::processEvents();QThread::msleep(1);}
}
QByteArray jpeg(int seq) {
    const QByteArray part="seq="+QByteArray::number(seq)+" utc=2026-12-01 00:00:00.123456";
    QByteArray data=QByteArray::fromHex("ffd8ffe0");
    char length[2];qToBigEndian<quint16>(quint16(part.size()+2),length);
    const auto segment=data.mid(2)+QByteArray(length,2)+part;
    QImage image(64,32,QImage::Format_RGB32);image.fill(Qt::cyan);
    QByteArray encoded;QBuffer output(&encoded);output.open(QIODevice::WriteOnly);image.save(&output,"JPG");encoded.insert(2,segment);return encoded;
}
QString frameLabel(SyncPanel &panel) {
    for(auto *label:panel.findChildren<QLabel*>())
        if(label->text().contains(QStringLiteral("设备帧号："))) return label->text();
    return {};
}
QJsonObject recordWithoutDevices() {
    QTemporaryDir directory;require(directory.isValid(),"temporary record parent");
    Capture capture(Capture::DriverHooks{[](Capture &){return true;},[]{}});
    SyncPanel panel(&capture);panel.resize(1200,800);panel.show();pump();
    QPushButton *record=nullptr;
    for(auto *button:panel.findChildren<QPushButton*>())
        if(button->text()==QStringLiteral("开始录制")) record=button;
    require(record,"production record button exists");
    QTimer dialogCloser;dialogCloser.setInterval(20);
    QObject::connect(&dialogCloser,&QTimer::timeout,[&]{
        for(auto *widget:QApplication::topLevelWidgets()) if(auto *dialog=qobject_cast<QFileDialog*>(widget)) {
            dialog->setDirectory(directory.path());dialog->selectFile(directory.path());
            QMetaObject::invokeMethod(dialog,"accept",Qt::DirectConnection);
        }
    });
    dialogCloser.start();
    QTimer::singleShot(5000,&panel,[]{for(auto *w:QApplication::topLevelWidgets()) if(auto *d=qobject_cast<QFileDialog*>(w))d->reject();});
    record->click();dialogCloser.stop();
    const bool started=record->text()==QStringLiteral("停止记录");
    const auto sessions=QDir(directory.path()).entryList({"WIT_Sync_*"},QDir::Dirs|QDir::NoDotAndDotDot);
    require(!started&&sessions.isEmpty(),"recording is refused without camera or serial");
    return {{"recording_started_without_devices",false},{"empty_session_directories",sessions.size()}};
    /* legacy reproduction below retained for before/after traceability
    const QDir session(QDir(directory.path()).filePath(sessions.first()));
    QFile config(session.filePath("session.json"));require(config.open(QIODevice::ReadOnly),"session JSON exists");
    auto json=QJsonDocument::fromJson(config.readAll()).object();config.close();
    record->click();
    QFile frames(session.filePath("camera_headers.jsonl"));require(frames.open(QIODevice::ReadOnly),"frame metadata exists");
    return {{"recording_started_without_devices",started},{"session_serial_connected",json["serial_connected"]},
        {"camera_frames_written",frames.readAll().count('\n')},{"raw_bin_exists",QFile::exists(session.filePath("raw.bin"))}}; */
}
QJsonObject latestFrameRegression() {
    const auto first=jpeg(41),last=jpeg(42);
    Capture capture(Capture::DriverHooks{[&](Capture &c){c.receive(first.constData(),first.size());c.receive(last.constData(),last.size());return true;},[]{}});
    SyncPanel panel(&capture);panel.resize(1200,800);panel.show();
    capture.open({"synthetic","synthetic"},{QSize(64,32),60,60,"MJPG",0,60});pump(150);
    const auto before=frameLabel(panel);require(before.contains(QStringLiteral("设备帧号：42")),"poll shows newest received header");
    auto previous=Protocol::jpegMetadata(first);previous.localIndex=1;previous.captureSession=1;
    // This public method is called by MainWindow::presentFrame with the decoder's
    // completed preview, which can lag behind the header queue.
    panel.setPreviewMetadata(previous,false);pump(80);
    const auto after=frameLabel(panel);require(after.contains(QStringLiteral("设备帧号：42")),"older preview cannot replace the latest receive header");
    capture.close();pump(30);
    return {{"newest_received_frame",42},{"dashboard_before_preview",before},
        {"dashboard_after_older_preview",after},{"latest_header_regression_fixed",true}};
}
QJsonObject boundedMetadataQueue() {
    const auto bytes=jpeg(1);
    QTemporaryDir directory;require(directory.isValid(),"recording independent of GUI history");
    Capture capture(Capture::DriverHooks{[&](Capture &c){for(int i=0;i<4100;++i)c.receive(bytes.constData(),bytes.size());return true;},[]{}});
    VideoRecorder::Options options;options.directory=directory.path();options.size={64,32};options.startNs=Protocol::monotonicNs();
    require(capture.recorder().start(options),"start callback recording");
    capture.open({"synthetic","synthetic"},{QSize(64,32),60,60,"MJPG",0,60});
    QElapsedTimer t;t.start();while(capture.busy()&&t.elapsed()<3000)pump(1);
    require(!capture.busy(),"synthetic queue workload finishes");
    const auto queue=capture.takeMetadata();const auto drops=capture.metadataDrops();
    require(queue.size()==4096&&drops==4,"bounded metadata queue drops oldest headers without consumer");
    capture.recorder().stop();while(capture.recorder().state().active&&t.elapsed()<10000)pump(1);
    const auto saved=capture.recorder().state();require(saved.written==4100&&saved.indexed==4100&&saved.dropped==0,"GUI history overflow cannot discard recorded frames or timestamps");
    capture.close();pump(30);
    return {{"input_frames",4100},{"retained_gui_headers",queue.size()},{"dropped_gui_headers",qint64(drops)},
        {"recorded_video_frames",qint64(saved.written)},{"recorded_timestamp_rows",qint64(saved.indexed)}};
}
QByteArray imu() {
    QByteArray b(36,0);b[0]=char(0xaa);b[1]=char(0x56);
    qToLittleEndian<quint16>(0,b.data()+2);qToLittleEndian<quint32>(10,b.data()+4);
    qToLittleEndian<quint64>(1796083200000000ULL,b.data()+20);
    qToLittleEndian<quint16>(3,b.data()+30);qToLittleEndian<quint16>(2000,b.data()+32);
    qToLittleEndian<quint16>(Protocol::crc16(QByteArrayView(b).first(34)),b.data()+34);return b;
}
QJsonObject serialConnectionScopes() {
    QTemporaryDir temp;require(temp.isValid(),"temporary serial session");
    const auto input=temp.filePath("input.bin"),output=temp.filePath("record");QDir().mkpath(output);
    QFile file(input);require(file.open(QIODevice::WriteOnly),"write serial fixture");file.write(imu());file.close();
    SerialReceiver serial;serial.setRecordingPath(output);QJsonArray epochs,connections;
    for(int i=0;i<2;++i) {
        require(serial.begin("REPLAY",0,input)&&serial.wait(3000),"serial worker session completes");
        epochs.append(serial.snapshot().imu.value("epoch"));connections.append(qint64(serial.snapshot().connectionId));
    }
    QFile csv(QDir(output).filePath("imu.csv"));require(csv.open(QIODevice::ReadOnly),"read appended serial CSV");
    const auto data=csv.readAll();require(data.count('\n')==3,"two sessions append into one CSV");
    require(connections[0].toInteger()!=connections[1].toInteger(),"connections have distinct persistent identities");
    return {{"test_source","two deterministic file-replay worker runs; the decoder is also constructed per live connection"},
        {"connection_epochs",epochs},{"connection_ids",connections},{"appended_imu_rows",2},{"csv",QString::fromUtf8(data)}};
}
QJsonObject directoryPreselection() {
    QTemporaryDir directory;require(directory.isValid(),"temporary preselected directory");
    Capture capture(Capture::DriverHooks{[](Capture &){return true;},[]{}});
    SyncPanel panel(&capture);int changed=0;
    QObject::connect(&panel,&SyncPanel::recordingDirectoryChanged,[&](const QString &){++changed;});
    require(panel.setRecordingBaseDirectory(directory.path()),"directory can be selected before devices connect");
    require(panel.recordingBaseDirectory()==QDir(directory.path()).absolutePath()&&changed==1,"directory is exposed to the shared recording controls");
    require(!panel.setRecordingBaseDirectory(directory.filePath("missing")),"invalid directory rejected");
    SyncPanel restored(&capture);require(restored.recordingBaseDirectory()==panel.recordingBaseDirectory(),"preselected directory is remembered");
    require(panel.recordingElapsedMs()==0,"idle recording clock starts at zero");
    return {{"preselect_before_connect",true},{"remembered",true},{"invalid_directory_rejected",true},{"idle_clock_ms",panel.recordingElapsedMs()}};
}
QJsonObject sidebarWhilePreviewVisible() {
    Capture capture(Capture::DriverHooks{[](Capture &){return true;},[]{}});SyncPanel panel(&capture);
    QWidget sidebar;auto *layout=new QVBoxLayout(&sidebar);layout->addWidget(panel.createImuOverview(&sidebar));sidebar.resize(380,450);sidebar.show();
    const auto fixture=QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath()).absoluteFilePath("../../tests/fixtures/captured_imu_20261203.bin");
    panel.replayFile(fixture);pump(300);const auto info=panel.imuOverviewInfo();
    require(!panel.isVisible(),"detailed sync tab remains hidden in preview mode");
    require(info["accel_samples"].toInt()==117&&info["gyro_samples"].toInt()==117,"preview sidebar receives all fixture IMU samples without opening sync tab");
    require(info["text"].toString().contains(QStringLiteral("回放")),"sidebar marks replay data explicitly");return info;
}
}
int main(int argc,char **argv) {
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc,argv);app.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());app.setOrganizationName("WITTests");app.setApplicationName("ViewerReview");
    QJsonObject report{{"synthetic_only",true},{"hardware_started",false},{"production_sources_modified",true}};
    try {
        report["empty_recording"]=recordWithoutDevices();
        report["preview_vs_latest_header"]=latestFrameRegression();
        report["metadata_backlog"]=boundedMetadataQueue();
        report["serial_connection_scopes"]=serialConnectionScopes();
        report["recording_directory"]=directoryPreselection();
        report["preview_imu_sidebar"]=sidebarWhilePreviewVisible();
        report["reproductions_completed"]=true;
    } catch(const std::exception &e) {report["error"]=QString::fromUtf8(e.what());report["reproductions_completed"]=false;}
    const auto bytes=QJsonDocument(report).toJson();
    if(argc>1){QFile output(QString::fromLocal8Bit(argv[1]));if(!output.open(QIODevice::WriteOnly)||output.write(bytes)!=bytes.size())return 3;}
    std::cout<<bytes.constData();return report["reproductions_completed"].toBool()?0:2;
}
