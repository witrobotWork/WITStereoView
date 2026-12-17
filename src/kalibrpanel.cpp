#include "kalibrpanel.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QScrollArea>
#include <QFileDialog>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QDateTime>
#include <QUuid>
#include <QCoreApplication>
#include <QSaveFile>
#include <QFileInfo>

KalibrPanel::KalibrPanel(Capture *capture,SerialReceiver *serial,QWidget *parent):
    QWidget(parent),m_capture(capture),m_serial(serial),m_recorder(std::make_shared<KalibrCapture>()) {
    setObjectName("kalibrPanel");
    auto *outer=new QVBoxLayout(this);outer->setContentsMargins(0,0,0,0);
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);outer->addWidget(scroll);
    auto *body=new QWidget;scroll->setWidget(body);auto *layout=new QVBoxLayout(body);
    auto *intro=new QLabel(QStringLiteral("Kalibr 数据采集 · 第一步\n原始双目图像 → 逐帧曝光中点；连续原始 IMU → DRDY 时间 → 质量检查 → 导出数据集"));
    intro->setWordWrap(true);layout->addWidget(intro);
    m_options=new QGroupBox(QStringLiteral("采集设置与时间依据"));auto *form=new QFormLayout(m_options);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    m_purpose=new QComboBox;m_purpose->addItem(QStringLiteral("A · 双目内外参（固定相机，移动板子）"),"camera_intrinsics");
    m_purpose->addItem(QStringLiteral("B · 相机 / IMU 联合标定（固定板子，移动整机）"),"dynamic_calibration");
    m_purpose->addItem(QStringLiteral("C · 独立验证（固定板子，移动整机）"),"validation");
    m_purpose->addItem(QStringLiteral("D · IMU 静态噪声记录（整机静止）"),"static_noise");
    m_purpose->setCurrentIndex(1);form->addRow(QStringLiteral("数据用途"),m_purpose);
    m_mapping=new QComboBox;m_mapping->setObjectName("kalibrEyeMapping");
    m_mapping->addItem(QStringLiteral("待确认：先保存原始数据，不导出正式数据集"),-1);
    m_mapping->addItem(QStringLiteral("cam0 / 左目 → PA15；cam1 / 右目 → PB3"),0);
    m_mapping->addItem(QStringLiteral("cam0 / 左目 → PB3；cam1 / 右目 → PA15"),1);
    form->addRow(QStringLiteral("曝光通道对应"),m_mapping);
    m_swap=new QCheckBox(QStringLiteral("原始拼接图右半幅作为 cam0（仅改变导出左右定义）"));form->addRow(m_swap);
    m_clock=new QCheckBox(QStringLiteral("已确认同源 PPS/RMC 授时，且 STROBE 高电平表示完整曝光区间"));
    m_frameMapping=new QCheckBox(QStringLiteral("已独立验证视频图像与曝光周期的同帧对应关系"));
    m_clock->setObjectName("kalibrClockConfirmed");m_frameMapping->setObjectName("kalibrFrameMappingConfirmed");
    form->addRow(m_clock);form->addRow(m_frameMapping);
    auto *target=new QWidget;auto *targetLayout=new QHBoxLayout(target);targetLayout->setContentsMargins(0,0,0,0);
    m_columns=new QSpinBox;m_rows=new QSpinBox;for(auto *spin:{m_columns,m_rows}){spin->setRange(2,20);spin->setValue(5);}
    m_tagSize=new QDoubleSpinBox;m_tagSize->setRange(1,500);m_tagSize->setValue(60);m_tagSize->setSuffix(" mm");
    m_gap=new QDoubleSpinBox;m_gap->setRange(.1,300);m_gap->setValue(18);m_gap->setSuffix(" mm");
    targetLayout->addWidget(new QLabel("36h11"));targetLayout->addWidget(m_columns);targetLayout->addWidget(new QLabel("×"));
    targetLayout->addWidget(m_rows);targetLayout->addWidget(new QLabel(QStringLiteral("标签黑边")));
    targetLayout->addWidget(m_tagSize);targetLayout->addWidget(new QLabel(QStringLiteral("间隙")));targetLayout->addWidget(m_gap);
    form->addRow(QStringLiteral("AprilGrid"),target);layout->addWidget(m_options);
    m_guidance=new QLabel;m_guidance->setWordWrap(true);layout->addWidget(m_guidance);
    const auto guidance=[this] {
        const auto purpose=m_purpose->currentData().toString();
        m_guidance->setText(purpose=="camera_intrinsics"?QStringLiteral("建议60～120秒：固定整机，移动板子覆盖画面中心、边缘及不同倾角。"):
            purpose=="static_noise"?QStringLiteral("静态记录只保存原始数据和诊断，不要求视频曝光配对。短记录用于初查；噪声参数另行计算。"):
            QStringLiteral("建议90～180秒：标定板固定，整机做三轴旋转和平移；首尾保持静止，避免冲击及运动模糊。先做10～20秒短采集。"));
    };connect(m_purpose,&QComboBox::currentIndexChanged,this,guidance);guidance();
    auto *previews=new QHBoxLayout;m_left=new VideoView(QStringLiteral("cam0 / 左目预览"));m_right=new VideoView(QStringLiteral("cam1 / 右目预览"));
    for(auto *view:{m_left,m_right}) {view->setPreviewTile();view->setMinimumHeight(180);previews->addWidget(view);}
    layout->addLayout(previews);
    m_directory=new QLineEdit;m_directory->setReadOnly(true);m_directory->setObjectName("kalibrSessionDirectory");
    m_directory->setPlaceholderText(QStringLiteral("采集会建立独立目录，原始图像及串口数据全部保留"));outer->addWidget(m_directory);
    auto *actions=new QHBoxLayout;
    m_start=new QPushButton(QStringLiteral("开始原始采集"));m_start->setObjectName("kalibrStart");
    m_stop=new QPushButton(QStringLiteral("停止并检查"));m_stop->setObjectName("kalibrStop");
    m_prepare=new QPushButton(QStringLiteral("导出 Kalibr 数据集"));m_prepare->setObjectName("kalibrPrepare");
    m_load=new QPushButton(QStringLiteral("检查已有采集"));m_open=new QPushButton(QStringLiteral("打开目录"));
    for(auto *button:{m_start,m_stop,m_prepare,m_load,m_open})actions->addWidget(button);
    outer->addLayout(actions);
    m_confirm=new QPushButton(QStringLiteral("保存当前时间对应确认并重新检查"));
    m_confirm->setToolTip(QStringLiteral("独立核实接线、授时及同帧关系后再填写。单独保存 confirmations.json，原始 session.json 保留。已导出的数据集不可更改。"));
    outer->addWidget(m_confirm);
    m_status=new QLabel(QStringLiteral("先连接相机与实时 IMU 串口。保存不依赖预览刷新率；停止后检查数据。"));
    m_status->setWordWrap(true);m_status->setObjectName("kalibrCaptureStatus");outer->addWidget(m_status);
    m_deviceState=new QLabel;m_deviceState->setWordWrap(true);outer->addWidget(m_deviceState);
    m_qualityText=new QPlainTextEdit;m_qualityText->setReadOnly(true);m_qualityText->setMinimumHeight(145);m_qualityText->setObjectName("kalibrQuality");
    m_qualityText->setPlainText(QStringLiteral("待检查。曝光中点与原始视频时间分别保存；不会把 IMU 样本改成相机时间。\n当前阶段提供数据采集和导出，Kalibr 求解入口后续接入。"));
    layout->addWidget(m_qualityText,1);
    connect(m_start,&QPushButton::clicked,this,[this] {
        const auto parent=QFileDialog::getExistingDirectory(this,QStringLiteral("选择标定采集保存位置"));
        if(parent.isEmpty())return;
        QString error;
        if(!startCapture(parent,&error)){m_status->setText(error);emit message(error);}
    });
    connect(m_stop,&QPushButton::clicked,this,[this]{stopCapture();});
    connect(m_prepare,&QPushButton::clicked,this,[this]{process(true);});
    connect(m_open,&QPushButton::clicked,this,[this]{if(!m_session.isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(m_session));});
    connect(m_load,&QPushButton::clicked,this,[this]{
        const auto dir=QFileDialog::getExistingDirectory(this,QStringLiteral("选择含session.json和diagnostics的采集目录"));
        if(dir.isEmpty())return;
        m_session=dir;m_directory->setText(dir);
        QFile manifest(dir+"/session.json");
        if(manifest.open(QIODevice::ReadOnly)) {
            auto options=QJsonDocument::fromJson(manifest.readAll()).object();
            QFile review(dir+"/confirmations.json");
            if(review.open(QIODevice::ReadOnly)) {
                const auto confirmed=QJsonDocument::fromJson(review.readAll()).object();
                for(const auto &key:{"left_strobe_channel","clock_confirmed","frame_mapping_confirmed","swap_halves"})
                    if(confirmed.contains(key))options[key]=confirmed[key];
            }
            m_mapping->setCurrentIndex(qMax(0,m_mapping->findData(options["left_strobe_channel"].toInt(-1))));
            m_clock->setChecked(options["clock_confirmed"].toBool());m_frameMapping->setChecked(options["frame_mapping_confirmed"].toBool());
            m_swap->setChecked(options["swap_halves"].toBool());
            m_purpose->setCurrentIndex(qMax(0,m_purpose->findData(options["purpose"].toString())));
            m_columns->setValue(options["tag_columns"].toInt(5));m_rows->setValue(options["tag_rows"].toInt(5));
            m_tagSize->setValue(options["tag_size_mm"].toDouble(60));m_gap->setValue(options["tag_gap_mm"].toDouble(18));
        }
        process(false);
    });
    connect(m_confirm,&QPushButton::clicked,this,[this] {
        if(busy()||m_session.isEmpty()||QFileInfo::exists(m_session+"/dataset"))return;
        QJsonObject review{{"reviewed_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"left_strobe_channel",m_mapping->currentData().toInt()},{"clock_confirmed",m_clock->isChecked()},
            {"frame_mapping_confirmed",m_frameMapping->isChecked()},{"swap_halves",m_swap->isChecked()},
            {"provenance","operator_confirmation_in_gui"}};
        QSaveFile file(m_session+"/confirmations.json");const auto bytes=QJsonDocument(review).toJson();
        if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit()) {
            m_status->setText(QStringLiteral("确认信息保存失败"));return;
        }
        process(false);
    });
    m_poll.setInterval(250);connect(&m_poll,&QTimer::timeout,this,&KalibrPanel::poll);m_poll.start();poll();
}
KalibrPanel::~KalibrPanel() {
    m_poll.stop();stopCapture(QStringLiteral("程序退出"));
    m_capture->setOriginalObserver({});m_serial->setRecordObserver({});
    m_recorder->wait();if(m_job){m_job->wait();delete m_job;}
}
bool KalibrPanel::busy() const {return m_recorder->running()||m_job;}
QJsonObject KalibrPanel::transport() const {
    const auto s=m_serial->snapshot();
    return {{"bad_crc",qint64(s.badCrc)},{"driver_overruns",qint64(s.driverOverruns)},{"driver_framing",qint64(s.driverFramingErrors)},
        {"driver_parity",qint64(s.driverParityErrors)},{"driver_breaks",qint64(s.driverBreaks)}};
}
bool KalibrPanel::startCapture(const QString &parentDirectory,QString *error) {
    const auto fail=[&](const QString &text){if(error)*error=text;return false;};
    if(busy())return fail(QStringLiteral("请等待当前任务结束"));
    const auto serial=m_serial->snapshot();Protocol::FrameMetadata frame;m_capture->latestOriginal(&frame);
    const bool staticNoise=m_purpose->currentData()=="static_noise";
    if(!serial.connected||serial.replay||!serial.recordingPath.isEmpty())return fail(QStringLiteral("请连接实时串口，并先停止文本采集"));
    if(!serial.imu["utc_valid"].toBool()||serial.imu["wire_version"].toInt()!=2) {
        const auto diagnostics=serial.status["diagnostics"].toObject();
        return fail(QStringLiteral("缺少有效 UTC 的 A5 60 v2 原始IMU。固件 %1 · 累计IMU样本 %2 · 初始化尝试 %3；请先排查设备输出。")
            .arg(diagnostics["firmware_version"].toString()).arg(serial.status["imu_samples"].toInteger()).arg(diagnostics["imu_init_attempts"].toInteger()));
    }
    if(Protocol::monotonicNs()-serial.imu["host_mono_ns"].toInteger()>2000000000LL)
        return fail(QStringLiteral("原始IMU已停更，请先恢复设备输出"));
    const auto source=m_source?m_source():QJsonObject();
    if(source["acquisition_blocked"].toBool())return fail(QStringLiteral("请先完成固件维护、文本采集或相机切换"));
    if(!staticNoise&&(!m_capture->running()||!frame.sequenceValid))return fail(QStringLiteral("请先连接双目相机并等待视频帧"));
    const auto size=source["requested_format"].toObject();
    if(!staticNoise&&(size["pixel_format"]!="MJPG"||size["width"].toInt()%2||size["width"].toInt()<=0))
        return fail(QStringLiteral("当前仅支持原始左右拼接 MJPG 视频"));
    if(!QDir(parentDirectory).exists())return fail(QStringLiteral("保存位置不存在"));
    QJsonObject manifest{{"application_version",QCoreApplication::applicationVersion()},{"purpose",m_purpose->currentData().toString()},
        {"capture_session",qint64(m_capture->sessionId())},{"serial_connection_id",qint64(serial.connectionId)},{"serial_epoch",qint64(serial.clockEpoch)},
        {"epoch2000",source["epoch2000"].toBool(true)},{"left_strobe_channel",m_mapping->currentData().toInt()},
        {"clock_confirmed",m_clock->isChecked()},{"frame_mapping_confirmed",m_frameMapping->isChecked()},{"swap_halves",m_swap->isChecked()},
        {"width",size["width"]},{"height",size["height"]},{"nominal_fps",size["target_fps"]},
        {"tag_columns",m_columns->value()},{"tag_rows",m_rows->value()},{"tag_size_mm",m_tagSize->value()},{"tag_gap_mm",m_gap->value()},
        {"transport_start",transport()},{"source",source},{"imu_config",serial.imuInfo}};
    const auto directory=QDir(parentDirectory).filePath("KalibrCapture_"+QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")+"_"+QUuid::createUuid().toString(QUuid::Id128).left(6));
    if(!m_recorder->start(directory,manifest,error))return false;
    m_scope=manifest;m_session=directory;m_directory->setText(directory);m_quality={};m_previewIndex=0;
    const std::weak_ptr<KalibrCapture> recorder=m_recorder;
    if(!staticNoise)m_capture->setOriginalObserver([recorder](const QByteArray &bytes,const Protocol::FrameMetadata &metadata){if(auto r=recorder.lock())r->frame(bytes,metadata);});
    m_serial->setRecordObserver([recorder](QByteArrayView bytes,const QVector<QJsonObject> &records){if(auto r=recorder.lock())r->serial(bytes,records);});
    m_wasRunning=true;emit activityChanged(true);emit message(QStringLiteral("已开始 Kalibr 原始采集：")+directory);poll();return true;
}
void KalibrPanel::stopCapture(const QString &reason) {
    if(!m_recorder->accepting())return;
    // Removing observers waits for any in-flight callback to finish enqueuing.
    m_capture->setOriginalObserver({});m_serial->setRecordObserver({});
    m_recorder->stop(transport(),reason);
    m_status->setText(QStringLiteral("正在完成保存并检查数据…"));
}
void KalibrPanel::poll() {
    const auto state=m_recorder->status();const bool recording=m_recorder->accepting();
    const auto live=m_serial->snapshot();
    QString deviceText=QStringLiteral("实时设备：")+(!live.connected?QStringLiteral("串口未连接"):
        QStringLiteral("固件 %1 · IMU %2 条 · 设备累计样本 %3 · 初始化尝试 %4")
            .arg(live.status["diagnostics"].toObject()["firmware_version"].toString()).arg(live.imuCount)
            .arg(live.status["imu_samples"].toInteger()).arg(live.status["diagnostics"].toObject()["imu_init_attempts"].toInteger()));
    if(live.connected&&!live.gpioDiag.isEmpty()) {
        const auto d=live.gpioDiag;
        deviceText+=QStringLiteral("\nPB4[中断] %1 ↑%2 ↓%3 · PA8[轮询] %4 ↑%5 ↓%6 · 最大间隔 %7 μs · 诊断距今 %8 ms")
            .arg(d["pb4_level"].toBool()?1:0).arg(d["pb4_rising"].toInteger()).arg(d["pb4_falling"].toInteger())
            .arg(d["pa8_level"].toBool()?1:0).arg(d["pa8_rising"].toInteger()).arg(d["pa8_falling"].toInteger())
            .arg(d["pa8_max_poll_us"].toInteger()).arg((Protocol::monotonicNs()-d["host_mono_ns"].toInteger())/1000000);
    }
    m_deviceState->setText(deviceText);
    if(recording) {
        const auto serial=m_serial->snapshot();const bool staticNoise=m_scope["purpose"]=="static_noise";
        if(!serial.connected||serial.connectionId!=quint64(m_scope["serial_connection_id"].toInteger())||serial.clockEpoch!=quint32(m_scope["serial_epoch"].toInteger())||
            (!staticNoise&&(!m_capture->running()||m_capture->sessionId()!=quint64(m_scope["capture_session"].toInteger()))))
            stopCapture(QStringLiteral("设备连接或时间会话变化，请重新采集"));
        else if(Protocol::monotonicNs()-serial.lastReceiveNs>2000000000LL||
            (!staticNoise&&Protocol::monotonicNs()-m_capture->lastReceiveNs()>2000000000LL))
            stopCapture(QStringLiteral("采集输入超过2秒未更新"));
        m_status->setText(QStringLiteral("采集中 %1 s · 原始图像 %2 · 串口记录 %3 · 待写 %4 MiB · 队列丢弃 %5")
            .arg(state["elapsed_s"].toDouble(),0,'f',1).arg(state["images"].toInteger()).arg(state["serial_records"].toInteger())
            .arg(state["queue_bytes"].toDouble()/1048576,0,'f',1).arg(state["queue_dropped"].toInteger()));
    }
    if(m_wasRunning&&!m_recorder->running()) {
        m_wasRunning=false;m_capture->setOriginalObserver({});m_serial->setRecordObserver({});m_recorder->wait();
        emit activityChanged(false);process(false);
    }
    const bool active=busy();
    m_start->setEnabled(!active);m_stop->setEnabled(recording);m_load->setEnabled(!active);m_options->setEnabled(!active);
    m_prepare->setEnabled(!active&&m_quality["ready_for_export"].toBool()&&!m_quality["prepared"].toBool());
    m_open->setEnabled(!m_session.isEmpty());
    m_confirm->setEnabled(!active&&!m_session.isEmpty()&&!QFileInfo::exists(m_session+"/dataset"));
    if(isVisible()&&m_capture->running()) {
        Protocol::FrameMetadata meta;const auto frame=m_capture->latest(nullptr,&meta);
        if(frame.isValid()&&meta.localIndex!=m_previewIndex) {
            m_previewIndex=meta.localIndex;m_left->setFrame(frame,0,m_swap->isChecked(),false);m_right->setFrame(frame,1,m_swap->isChecked(),false);
        }
    }else if(!m_capture->running()){m_left->clear();m_right->clear();}
}
void KalibrPanel::process(bool prepare) {
    if(busy()||m_session.isEmpty())return;
    m_status->setText(prepare?QStringLiteral("正在完整解码图像并导出 PNG / IMU，原始数据保留…"):QStringLiteral("正在检查时间、曝光配对、IMU连续性和传输质量…"));
    const auto directory=m_session;auto result=std::make_shared<QJsonObject>();
    m_job=QThread::create([directory,prepare,result]{*result=KalibrDataset::process(directory,prepare);});
    connect(m_job,&QThread::finished,this,[this,result] {
        auto *job=m_job;m_job=nullptr;job->deleteLater();showQuality(*result);emit activityChanged(false);poll();
    });
    emit activityChanged(true);m_job->start();
}
void KalibrPanel::showQuality(const QJsonObject &quality) {
    m_quality=quality;
    const auto errors=quality["errors"].toArray(),pending=quality["pending_confirmations"].toArray();
    QString text=QStringLiteral("完整曝光配对：%1 帧；预热/启动排除：%2 帧\n原始IMU：%3 条；选定区间：%4 条；实测频率：%5 Hz\n缺帧：%6；GAP：%7；削顶：%8；偏置诊断：%9 条\n")
        .arg(quality["paired_frames"].toInteger()).arg(quality["startup_excluded"].toInt()).arg(quality["raw_imu_records"].toInteger())
        .arg(quality["selected_imu_records"].toInteger()).arg(quality["imu_measured_rate_hz"].toDouble(),0,'f',3)
        .arg(quality["imu_missing"].toInteger()).arg(quality["imu_gap_flags"].toInteger()).arg(quality["imu_saturated"].toInteger()).arg(quality["bias_records"].toInteger());
    for(const auto &ch:quality["channels"].toArray()) {
        const auto c=ch.toObject();
        text+=QStringLiteral("%1：帧头−曝光结束中位 %2 μs；帧头−中点中位 %3 μs；P95−P05 %4 μs\n")
            .arg(c["channel"].toInt()==0?"PA15":"PB3").arg(c["frame_minus_fall_us"].toObject()["median"].toDouble(),0,'f',1)
            .arg(c["frame_minus_midpoint_us"].toObject()["median"].toDouble(),0,'f',1).arg(c["frame_minus_midpoint_us"].toObject()["p95_minus_p05"].toDouble(),0,'f',1);
    }
    for(const auto &error:errors)text+=QStringLiteral("需处理：")+error.toString()+'\n';
    for(const auto &confirmation:pending)text+=QStringLiteral("待确认：")+confirmation.toString()+'\n';
    if(quality.contains("processing_error"))text+=QStringLiteral("处理失败：")+quality["processing_error"].toString()+'\n';
    text+=QStringLiteral("配对采用完整曝光周期窗口，尚未独立测得绝对物理同步精度。\n完整诊断见 quality.json；采集设置见 session.json。");
    m_qualityText->setPlainText(text);
    m_status->setText(quality["prepared"].toBool()?(quality["purpose"]=="static_noise"?
        QStringLiteral("静态 IMU 导出完成：dataset/imu0.csv。噪声估计尚未执行。"):
        QStringLiteral("导出完成：dataset/cam0、cam1、imu0.csv；帧时间对应表和target.yaml在会话根目录。")):
        quality["ready_for_export"].toBool()?QStringLiteral("数据检查通过，采集前确认项完整。可导出 Kalibr 数据集；求解入口尚未接入。"):
        quality["data_checks_passed"].toBool()?QStringLiteral("数据检查通过，物理映射/授时确认尚不完整。已保留原始数据与检查结果。"):
        QStringLiteral("检查发现问题，请查看下方报告；原始数据已保留。"));
    emit message(m_status->text());
}
QJsonObject KalibrPanel::report() const {return {{"capture",m_recorder->status()},{"quality",m_quality},{"session",m_session},{"busy",busy()}};}
