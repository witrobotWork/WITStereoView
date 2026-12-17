#include "syncpanel.h"
#include <QTabBar>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QFileDialog>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSaveFile>
#include <QDir>
#include <QUuid>
#include <QSettings>
#include <QRegularExpression>
#include <algorithm>
#include <QGridLayout>
#include <QScrollBar>
#include <limits>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QStorageInfo>
#include <QSysInfo>
#include <QCoreApplication>
#include <cmath>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
// One folder per device keeps a session readable for EGOViewer-style tools while
// the folder name stays filesystem-safe on Windows.
QString deviceFolderTag(const QJsonObject &camera) {
    QString name=camera.value("device_name").toString().trimmed();
    if(name.isEmpty()) name=QStringLiteral("Camera");
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9_-]+"));
    name.replace(unsafe,QStringLiteral("_"));
    while(name.startsWith('_')) name.remove(0,1);
    while(name.endsWith('_')) name.chop(1);
    if(name.isEmpty()) name=QStringLiteral("Camera");
    return name.left(48);
}
void keepAwake(bool on) {
#ifdef Q_OS_WIN
    SetThreadExecutionState(on?(ES_CONTINUOUS|ES_SYSTEM_REQUIRED):ES_CONTINUOUS);
#else
    Q_UNUSED(on)
#endif
}
QLabel *infoLabel() {
    auto *label=new QLabel(QStringLiteral("等待数据")); label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse); label->setAlignment(Qt::AlignLeft|Qt::AlignTop); return label;
}
QString utc(const QJsonObject &record) {
    if(record["utc_valid"].toBool())return Protocol::utcText(record["utc_unix_us"].toInteger());
    if(record["wire_version"]==2&&record["protocol_version"]==4)return QStringLiteral("无效（PPS 映射未建立或授时故障）");
    if(record["time_domain"]=="mcu_monotonic")return QStringLiteral("未提供（MCU 单调时钟，非 UTC）");
    return record["utc_valid"].toBool()?Protocol::utcText(record["utc_unix_us"].toInteger()):QStringLiteral("UTC 无效 / 旧协议未提供");
}
QString temperatureText(const SerialSnapshot &serial) {
    const auto &imu=serial.imu;
    if(imu["protocol_version"].toInt()!=4)
        return imu.contains("temperature_c")?QStringLiteral("%1 °C").arg(imu["temperature_c"].toDouble(),0,'f',2):QStringLiteral("未提供");
    const auto &info=serial.imuInfo;
    if(info.isEmpty())return QStringLiteral("等待 A5 62 温度/配置");
    const QString value=info["temperature_valid"].toBool()?QStringLiteral("%1 °C").arg(info["temperature_c"].toDouble(),0,'f',2):QStringLiteral("温度无效");
    return value+QStringLiteral(" · 温度采样 MCU %1 μs · ODR %2 Hz%3")
        .arg(info["temperature_timestamp_us"].toString()).arg(info["odr_hz"].toInt())
        .arg(info["config_verified"].toBool()?QStringLiteral("（配置已确认）"):QStringLiteral("（配置未确认）"));
}
QString attitudeText(const SerialSnapshot &serial,bool compact=false) {
    const auto &a=serial.attitude;
    if(a.isEmpty())return QStringLiteral("姿态：等待 A5 61");
    QString text=QStringLiteral("姿态 #%1：%2 · MCU %3 μs")
        .arg(a["seq"].toInt()).arg(a["valid"].toBool()?QStringLiteral("有效"):QStringLiteral("无效"))
        .arg(a["mcu_timestamp_us"].toString());
    if(!compact) {
        const auto q=a["q_wxyz"].toArray();QStringList parts;
        for(const auto &v:q)parts.append(v.isNull()?QStringLiteral("非有限数"):QString::number(v.toDouble(),'f',6));
        text+=QStringLiteral("\nwxyz：%1\n重力初始化 %2 · 零偏补偿 %3 · 模长 %4\n六轴相对姿态，yaw 会漂移；不提供位置。")
            .arg(parts.join(" / ")).arg(a["initialized"].toBool()?QStringLiteral("是"):QStringLiteral("否"))
            .arg(a["bias_compensated"].toBool()?QStringLiteral("是"):QStringLiteral("否"))
            .arg(a.contains("quaternion_norm")?QString::number(a["quaternion_norm"].toDouble(),'f',6):QStringLiteral("无效"));
    }
    return text;
}
QString axes(const QJsonArray &values) {
    if(values.size()!=3) return QStringLiteral("—");
    return QStringLiteral("X %1    Y %2    Z %3").arg(values[0].toDouble(),0,'f',4).arg(values[1].toDouble(),0,'f',4).arg(values[2].toDouble(),0,'f',4);
}
QString imuTimestampPending(const SerialSnapshot &serial,qint64 now) {
    if(serial.imuCount==0||serial.imu.isEmpty())return QStringLiteral("当前会话未收到原始IMU");
    if(!serial.imu.value("utc_valid").toBool())return QStringLiteral("IMU UTC无效");
    if(serial.imu.value("host_mono_ns").toInteger()<=0||now-serial.imu.value("host_mono_ns").toInteger()>1000000000LL)
        return QStringLiteral("IMU已停更");
    return QStringLiteral("曝光中点±2 ms内缺少两侧有效IMU样本");
}
QByteArray csvCell(QString value) {value.replace('"',"\"\""); return ('"'+value+'"').toUtf8();}
const QStringList midpointFields={"capture_session","local_receive_index","frame_seq","channel","pin","raw_frame_utc","rise_utc","fall_utc",
    "exposure_midpoint_utc","exposure_midpoint_unix_ns","raw_minus_midpoint_us","calibrated_frame_utc","calibrated_frame_unix_ns",
    "calibration_offset_ns","calibration_residual_us","calibration_state","midpoint_available","frame_pairing_verified",
    "serial_epoch","calibration_generation","exposure_interval_confirmed","clock_alignment_verified"};
}
SyncPanel::SyncPanel(Capture *capture,QWidget *parent):QWidget(parent),m_capture(capture) {
    auto *root=new QVBoxLayout(this); root->setContentsMargins(4,4,4,4);
    const auto savedDirectory=QSettings().value("recording/baseDirectory").toString();
    if(QDir(savedDirectory).exists()&&!savedDirectory.isEmpty())m_recordBaseDirectory=savedDirectory;
    m_serialControls=new QWidget(this);m_serialControls->setObjectName("sharedSerialControls");
    auto *serialRow=new QHBoxLayout(m_serialControls);serialRow->setContentsMargins(0,0,0,0);
    m_port=new QComboBox; m_port->setEditable(true); m_port->setMinimumContentsLength(12); m_port->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_baud=new QComboBox; m_baud->setEditable(true); m_baud->setMinimumWidth(120); m_baud->addItems({"115200","460800","921600","1000000","1500000","2000000","3000000"}); m_baud->setCurrentText("1000000");
    auto *refresh=new QPushButton(QStringLiteral("刷新串口")); m_connect=new QPushButton(QStringLiteral("连接串口")); m_disconnect=new QPushButton(QStringLiteral("断开串口")); m_disconnect->setEnabled(false);
    m_replay=new QPushButton(QStringLiteral("回放串口文件"));
    m_clearSerial=new QPushButton(QStringLiteral("清空串口数据"));m_clearSerial->setObjectName("clearSerialDataButton");
    m_clearSerial->setToolTip(QStringLiteral("清空电脑缓存的曝光、IMU、曲线及验证历史；设备累计计数不归零。文本采集和保存期间不可清空。"));
    m_port->setObjectName("acquisitionSerialPort");m_baud->setObjectName("acquisitionSerialBaud");
    m_connect->setObjectName("acquisitionSerialConnect");m_disconnect->setObjectName("acquisitionSerialDisconnect");
    serialRow->addWidget(new QLabel(QStringLiteral("IMU 串口")));
    serialRow->addWidget(m_port,1); serialRow->addWidget(m_baud); serialRow->addWidget(refresh); serialRow->addWidget(m_connect); serialRow->addWidget(m_disconnect); serialRow->addWidget(m_clearSerial); serialRow->addWidget(m_replay); root->addWidget(m_serialControls);
    auto *recordRow=new QHBoxLayout; m_record=new QPushButton(QStringLiteral("开始文本采集")); m_record->setObjectName("recordSessionButton"); m_recordInfo=infoLabel(); m_recordInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); m_recordInfo->setMinimumWidth(80); m_recordInfo->setText(QStringLiteral("仅文本采集：完整 IMU、曝光边沿、帧时间戳、逐秒统计与异常文档"));
    m_epoch=new QComboBox; m_epoch->addItem(QStringLiteral("PPS1 起点：2000-01-01")); m_epoch->addItem(QStringLiteral("PPS1 起点：Unix 1970"));
    auto *readJpeg=new QPushButton(QStringLiteral("打开 JPEG 帧"));
    recordRow->addWidget(m_record); recordRow->addWidget(m_recordInfo,1); recordRow->addWidget(m_epoch); recordRow->addWidget(readJpeg);recordRow->addStretch();
    m_serialInfo=infoLabel();
    m_healthInfo=infoLabel(); m_healthInfo->setObjectName("streamHealthSummary");
    m_healthInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    m_healthInfo->setText(QStringLiteral("链路核对：等待 IMU、相机设备帧号与两路完整曝光周期"));
    root->addWidget(m_healthInfo);
    m_tabs=new QTabWidget; root->addWidget(m_tabs,1);
    auto *dashboard=new QWidget; auto *dash=new QVBoxLayout(dashboard);
    auto *top=new QHBoxLayout;
    auto *imuBox=new QGroupBox(QStringLiteral("IMU · 带时间戳六轴数据")); auto *imuLayout=new QVBoxLayout(imuBox); m_imuInfo=infoLabel(); m_imuInfo->setObjectName("imuProtocolValues"); imuLayout->addWidget(m_imuInfo); top->addWidget(imuBox,1);
    auto *cameraBox=new QGroupBox(QStringLiteral("最新接收帧 · 设备帧号与时间")); auto *cameraLayout=new QVBoxLayout(cameraBox); m_cameraInfo=infoLabel(); m_pairInfo=infoLabel(); cameraLayout->addWidget(m_cameraInfo); cameraLayout->addWidget(m_pairInfo); top->addWidget(cameraBox,1); dash->addLayout(top);
    auto *edgeBox=new QGroupBox(QStringLiteral("闪光灯上升沿 / 下降沿 · 最近 80 条")); auto *edgeLayout=new QVBoxLayout(edgeBox);
    m_channelInfo=infoLabel(); edgeLayout->addWidget(m_channelInfo);
    m_edges=new QTableWidget(0,9); m_edges->setHorizontalHeaderLabels({QStringLiteral("引脚"),QStringLiteral("边沿"),"UTC",QStringLiteral("MCU μs"),QStringLiteral("序号"),QStringLiteral("缺口"),QStringLiteral("UART丢弃"),QStringLiteral("捕获溢出"),QStringLiteral("时间来源")});
    m_edges->setEditTriggers(QAbstractItemView::NoEditTriggers); m_edges->setSelectionBehavior(QAbstractItemView::SelectRows); m_edges->setAlternatingRowColors(true); m_edges->verticalHeader()->setVisible(false);
    m_edges->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    const int widths[]={150,62,245,145,62,55,85,85,120};
    for(int i=0;i<9;++i) m_edges->setColumnWidth(i,widths[i]);
    m_edges->horizontalHeader()->setStretchLastSection(true); m_edges->setMinimumHeight(200); edgeLayout->addWidget(m_edges,1); dash->addWidget(edgeBox,1);
    auto *note=new QLabel(QStringLiteral("MCU ticks / 设备 UTC / 主机接收时间分别记录。时间差含链路影响，不代表曝光同步精度。回放文件不参与实时配对。")); note->setWordWrap(true); note->setObjectName("hint"); dash->addWidget(note);
    m_tabs->addTab(dashboard,QStringLiteral("实时数据"));
    auto *healthScroll=new QScrollArea;healthScroll->setWidgetResizable(true);
    m_healthDetails=infoLabel();m_healthDetails->setObjectName("streamHealthDetails");
    m_healthDetails->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    m_healthDetails->setMargin(10);auto *healthBody=new QWidget;auto *healthLayout=new QVBoxLayout(healthBody);
    healthLayout->addLayout(recordRow);healthLayout->addWidget(m_serialInfo);healthLayout->addWidget(m_healthDetails);healthLayout->addStretch();
    healthScroll->setWidget(healthBody);
    m_tabs->addTab(healthScroll,QStringLiteral("链路核对"));
    auto *plotShortcut=new QPushButton(QStringLiteral("查看实时曲线 →")); dash->insertWidget(0,plotShortcut);
    auto *pageContents=new QWidget;
    auto *plotScroll=new QScrollArea;plotScroll->setWidgetResizable(true);plotScroll->setFrameShape(QFrame::NoFrame);
    plotScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);plotScroll->setWidget(pageContents);m_plotPage=plotScroll;
    auto *pageRoot=new QVBoxLayout(pageContents); pageRoot->setContentsMargins(2,2,2,2); pageRoot->setSizeConstraint(QLayout::SetMinimumSize);
    m_healthInfo->hide();
    auto *verificationBox=new QGroupBox(QStringLiteral("视频帧 与 曝光周期对应验证"));
    verificationBox->setObjectName("customerVerificationBox");
    verificationBox->setStyleSheet("QGroupBox#customerVerificationBox {padding:6px 10px 6px;margin-top:9px;}");
    auto *verificationLayout=new QVBoxLayout(verificationBox);verificationLayout->setSpacing(4);
    // 四项原始读数：组合流序号、同一帧的PC接收累计数，以及两路设备曝光累计数。
    auto *counterStrip=new QWidget;counterStrip->setObjectName("frameCounterStrip");
    counterStrip->setStyleSheet("QWidget#frameCounterStrip {background:#f4f8fc;border-radius:8px;}");
    auto *counterRow=new QHBoxLayout(counterStrip);counterRow->setContentsMargins(10,4,10,4);counterRow->setSpacing(10);
    const QStringList counterTips{
        QStringLiteral("当前组合 MJPG 流 APP0 中解析到的设备帧序号，左右图像共用。不是电脑接收帧数，不从开流时归零。"),
        QStringLiteral("PC本次开流的实际MJPG接收回调累计数，从0开始，包含重复、坏帧和无有效帧号的样本。取当前显示视频帧的localIndex，与该帧序号来自同一份采集元数据；不是解码或绘图次数，不是验证段帧数。"),
        QStringLiteral("PA15：GD32状态包完整周期数减去本次开流基准；断开相机清空，重开重新累计。设备原始累计和基准保存在报告中；不是上升/下降沿报文数。"),
        QStringLiteral("PB3：GD32状态包完整周期数减去本次开流基准；两路独立统计。设备计数未被复位；基准和状态包接收时刻不同于逐帧曝光配对。")};
    for(int i=0;i<4;++i) {
        auto *card=new QVBoxLayout;card->setSpacing(0);
        m_frameCounterValue[i]=new QLabel(QStringLiteral("—"));
        m_frameCounterValue[i]->setObjectName(QStringLiteral("frameCounterValue%1").arg(i));
        m_frameCounterValue[i]->setStyleSheet("font-size:26px;font-weight:600;color:#8a99a8;");
        m_frameCounterValue[i]->setToolTip(counterTips[i]);
        m_frameCounterCaption[i]=infoLabel();
        m_frameCounterCaption[i]->setObjectName(QStringLiteral("frameCounterCaption%1").arg(i));
        m_frameCounterCaption[i]->setStyleSheet("font-size:11px;color:#6e7d90;");
        m_frameCounterCaption[i]->setToolTip(counterTips[i]);
        QSizePolicy counterPolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);counterPolicy.setHeightForWidth(true);
        m_frameCounterCaption[i]->setSizePolicy(counterPolicy);
        card->addWidget(m_frameCounterValue[i]);card->addWidget(m_frameCounterCaption[i]);
        counterRow->addLayout(card,1);
    }
    verificationLayout->addWidget(counterStrip);
    m_frameCounterComparison=infoLabel();m_frameCounterComparison->setObjectName("frameCounterComparison");
    m_frameCounterComparison->setStyleSheet("font-size:11px;color:#526475;");
    QSizePolicy comparisonPolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);comparisonPolicy.setHeightForWidth(true);
    m_frameCounterComparison->setSizePolicy(comparisonPolicy);
    m_frameCounterComparison->setToolTip(QStringLiteral("曝光卡片显示本次开流基准后的GD32完整周期增量，设备原始累计另存报告。收包距今不含传输延迟，读数差不是丢帧数。\n同帧核对按原始UTC落入[上升,下次上升)配对，约延后2秒；核对周期号由上位机生成。"));
    verificationLayout->addWidget(m_frameCounterComparison);
    m_frameImuInfo=infoLabel();m_frameImuInfo->setObjectName("frameImuGroupStatus");
    m_frameImuInfo->setText(QStringLiteral("视频–IMU 分组：等待视频时间戳与完整 IMU 数据"));
    m_frameImuInfo->setToolTip(QStringLiteral("保留1600Hz采样；每帧关联上一帧时间之后、当前帧时间及之前的全部IMU样本。录制时保存frame_imu.jsonl；只有时间基准已确认且样本连续、两端覆盖完整才标记完整。"));
    verificationLayout->addWidget(m_frameImuInfo);
    auto *verificationBar=new QHBoxLayout;
    m_verificationState=infoLabel();m_verificationState->setObjectName("customerSyncState");
    m_verificationClock=infoLabel();m_verificationClock->setObjectName("customerVerificationElapsed");
    m_verificationClock->setMinimumWidth(160);m_verificationClock->setWordWrap(false);
    m_verificationClock->setStyleSheet("font-size:12px;color:#526475;");
    m_verifyButton=new QPushButton(QStringLiteral("开始对应验证"));m_verifyButton->setObjectName("startSyncVerification");
    m_verifyExport=new QPushButton(QStringLiteral("导出结果"));m_verifyExport->setObjectName("exportSyncVerification");m_verifyExport->setEnabled(false);
    auto *receiveExport=new QPushButton(QStringLiteral("导出接收诊断"));receiveExport->setObjectName("exportReceiveDiagnostics");
    receiveExport->setToolTip(QStringLiteral("保存本次串口连接的错误计数、故障原始字节和MCU状态；无需结束验证或录制视频。"));
    verificationBar->addWidget(m_verificationState,1);
    verificationBar->addWidget(m_verifyButton);verificationBar->addWidget(m_verifyExport);verificationBar->addWidget(receiveExport);verificationLayout->addLayout(verificationBar);
    verificationLayout->addWidget(m_verificationClock);
    m_verificationMetrics=infoLabel();m_verificationMetrics->setObjectName("customerSyncMetrics");
    m_verificationCounts=infoLabel();m_verificationCounts->setObjectName("customerSyncCounts");
    m_verificationHistory=infoLabel();m_verificationHistory->setObjectName("verificationFaultHistory");
    m_verificationHistory->setStyleSheet("font-size:12px;color:#8c681e;");
    m_acquisitionCounters=infoLabel();m_acquisitionCounters->setObjectName("alwaysVisibleAcquisitionCounters");
    m_acquisitionCounters->setStyleSheet("font-size:12px;color:#526475;");
    QSizePolicy countersPolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);countersPolicy.setHeightForWidth(true);m_acquisitionCounters->setSizePolicy(countersPolicy);
    for(auto *label:{m_verificationState,m_verificationMetrics,m_verificationCounts,m_verificationClock}) {
        QSizePolicy policy(QSizePolicy::Ignored,QSizePolicy::Preferred);policy.setHeightForWidth(true);label->setSizePolicy(policy);
    }
    m_verificationState->setMinimumWidth(220);
    verificationLayout->addWidget(m_verificationMetrics);verificationLayout->addWidget(m_verificationCounts);
    verificationLayout->addWidget(m_verificationHistory);
    verificationLayout->addWidget(m_acquisitionCounters);pageRoot->addWidget(verificationBox);
    connect(m_verifyButton,&QPushButton::clicked,this,&SyncPanel::toggleVerification);
    connect(m_verifyExport,&QPushButton::clicked,this,&SyncPanel::exportVerification);
    connect(receiveExport,&QPushButton::clicked,this,&SyncPanel::exportReceiveDiagnostics);
    auto *plotBar=new QHBoxLayout; auto *window=new QComboBox;
    window->addItem(QStringLiteral("窗口：100 ms"),.1);window->addItem(QStringLiteral("窗口：200 ms"),.2);
    for(int seconds:{1,5,10,30}) window->addItem(QStringLiteral("窗口：%1 秒").arg(seconds),seconds);
    window->setCurrentIndex(1);
    auto *pause=new QPushButton(QStringLiteral("暂停绘图")); pause->setCheckable(true); pause->setObjectName("pauseTimelineDrawing");
    auto *clear=new QPushButton(QStringLiteral("清空曲线")); m_plotInfo=infoLabel();
    auto *live=new QPushButton(QStringLiteral("回到实时")); live->setObjectName("resumeLiveTimeline");
    live->setStyleSheet("background:#81afe0; color:white; font-weight:600;");
    m_viewState=infoLabel(); m_viewState->setObjectName("timelineFollowState");m_viewState->setWordWrap(false);
    plotBar->addWidget(window); plotBar->addWidget(pause); plotBar->addWidget(live); plotBar->addWidget(clear);
    plotBar->addWidget(m_viewState); plotBar->addWidget(m_plotInfo,1);plotBar->addStretch();pageRoot->addLayout(plotBar);
    m_accelPlot=new TelemetryPlot(QStringLiteral("加速度"),"g",{"X","Y","Z"},false,this);m_accelPlot->hide();
    m_gyroPlot=new TelemetryPlot(QStringLiteral("角速度"),QStringLiteral("°/s"),{"X","Y","Z"},false,this);m_gyroPlot->hide();
    m_timeline=new TimestampTimeline; m_timeline->setObjectName("timestampTimeline"); m_edgePlot=m_timeline;
    m_framePlot=new TelemetryPlot(QStringLiteral("视频帧时间"),"ms",{QStringLiteral("设备帧间隔"),QStringLiteral("IMU − 视频")},false,this);m_framePlot->hide();
    auto *axisRow=new QHBoxLayout; m_timelineDomain=new QComboBox;
    m_timelineDomain->addItems({QStringLiteral("横轴：设备 UTC"),QStringLiteral("横轴：主机到达事件")});
    m_timelineDomain->setMaximumWidth(240);
    m_timelineInfo=infoLabel(); m_timelineInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    axisRow->addWidget(m_timelineDomain); axisRow->addWidget(m_timelineInfo,1);axisRow->addStretch();pageRoot->addLayout(axisRow);
    connect(m_timelineDomain,&QComboBox::currentIndexChanged,this,[this](int index){
        m_timeline->setHostArrival(index==1);
        m_timelineInfo->setText(QStringLiteral("主机收包事件，不代表PWM脉宽；验证波形请选设备UTC。"));
        m_timelineInfo->setVisible(index==1);
    });
    m_timelineInfo->setText(m_timeline->status());m_timelineInfo->hide();m_plotInfo->hide();
    auto *showMidpoints=new QCheckBox(QStringLiteral("曝光中点")); showMidpoints->setChecked(true);
    axisRow->insertWidget(1,showMidpoints);
    connect(m_timelineDomain,&QComboBox::currentIndexChanged,showMidpoints,[showMidpoints](int index){showMidpoints->setEnabled(index==0);});
    connect(showMidpoints,&QCheckBox::toggled,this,[this](bool shown){m_timeline->setShowExposureMidpoints(shown);});
    auto *pairedView=new QPushButton(QStringLiteral("跟随已配对帧"));pairedView->setObjectName("followPairedFrame");axisRow->addWidget(pairedView);
    connect(pairedView,&QPushButton::clicked,this,[this]{m_manualPairSelection=false;m_timelineDomain->setCurrentIndex(0);updateLatestTimestampDisplays();m_timeline->focusSelectedPair();});
    m_timeline->setPairSelectionHandler([this](quint64 session,quint64 index){
        const auto pair=m_liveCycleAudit.sharedFrame(session,index);
        if(pair.isEmpty()){emit message(QStringLiteral("该帧尚未完成双路周期核对，或已超出显示历史；请选择已核对帧。"));return;}
        m_displayedPair=pair;m_manualPairSelection=true;updateLatestTimestampDisplays();m_timeline->focusSelectedPair();
    });
    auto *latestBox=new QGroupBox(QStringLiteral("同帧时间戳对比 · 原始视频 / 双路曝光中点 / IMU"));m_latestTimestampBox=latestBox;
    latestBox->setObjectName("latestTimestampBox");
    latestBox->setStyleSheet("QGroupBox#latestTimestampBox {padding:6px 10px 6px;margin-top:9px;}");
    auto *timestampAndStats=new QHBoxLayout(latestBox);timestampAndStats->setContentsMargins(4,0,4,0);
    m_timestampLayout=timestampAndStats;
    auto *latestBody=new QWidget;auto *latestLayout=new QGridLayout(latestBody);latestLayout->setContentsMargins(0,0,0,0);
    latestBody->setMinimumWidth(420);timestampAndStats->addWidget(latestBody,0,Qt::AlignTop);
    latestLayout->setHorizontalSpacing(12);latestLayout->setVerticalSpacing(0);latestLayout->setColumnStretch(1,1);
    const QStringList latestColors={"#25815c","#8060b4","#1883a4","#1883a4","#1883a4","#b07822","#b07822","#b07822"};
    for(int i=0;i<8;++i) {
        m_latestTimeNames[i]=infoLabel();m_latestTimeNames[i]->setObjectName(QStringLiteral("timestampName%1").arg(i));
        m_latestTimeNames[i]->setFixedWidth(95);m_latestTimeNames[i]->setWordWrap(false);
        m_latestTimes[i]=infoLabel();m_latestTimes[i]->setObjectName(QStringLiteral("latestTimestamp%1").arg(i));
        const auto style=QStringLiteral("color:%1;font-family:Consolas,'Microsoft YaHei UI';font-size:13px;").arg(latestColors[i]);
        m_latestTimeNames[i]->setStyleSheet(style);m_latestTimes[i]->setStyleSheet(style);
        m_latestTimes[i]->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);m_latestTimes[i]->setWordWrap(false);
        m_latestTimes[i]->clear();m_latestTimeNames[i]->clear();
        latestLayout->addWidget(m_latestTimeNames[i],i,0);latestLayout->addWidget(m_latestTimes[i],i,1);
    }
    latestLayout->setRowStretch(8,1);
    m_pairedMetrics=infoLabel();m_pairedMetrics->setObjectName("pairedFrameEvidence");
    m_pairedMetrics->setStyleSheet("font-size:13px;color:#526475;padding:4px;");
    QSizePolicy pairPolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);pairPolicy.setHeightForWidth(true);m_pairedMetrics->setSizePolicy(pairPolicy);
    timestampAndStats->addWidget(m_pairedMetrics,1,Qt::AlignTop);
    auto *statisticsBody=new QWidget;statisticsBody->setObjectName("streamStatisticsPanel");m_acquisitionDetails=statisticsBody;
    auto *statisticsLayout=new QVBoxLayout(statisticsBody);statisticsLayout->setContentsMargins(12,0,0,0);statisticsLayout->setSpacing(3);
    statisticsBody->setMinimumWidth(260);
    for(int i=0;i<int(m_statistics.size());++i) {
        m_statistics[i]=infoLabel();m_statistics[i]->setObjectName(QStringLiteral("streamStatistic%1").arg(i));
        m_statistics[i]->setStyleSheet("font-size:12px;color:#526475;");
        QSizePolicy policy(QSizePolicy::Ignored,QSizePolicy::Preferred);policy.setHeightForWidth(true);
        m_statistics[i]->setSizePolicy(policy);statisticsLayout->addWidget(m_statistics[i]);
    }
    statisticsLayout->addStretch();
    pageRoot->addWidget(latestBox);
    m_deltaInfo=infoLabel(); m_deltaInfo->setObjectName("frameFallDelta");
    m_deltaInfo->setStyleSheet("color:#25815c; font-size:12px; padding:4px; background:#f5faf7;");
    m_deltaInfo->setText(m_timeline->comparisonText().section('\n',0,0));healthLayout->insertWidget(1,m_deltaInfo);
    m_cursorInfo=infoLabel(); m_cursorInfo->setObjectName("timelineInspection"); m_cursorInfo->setMinimumHeight(44);
    m_cursorInfo->setStyleSheet("background:#f8fafc; padding:6px; color:#6e7d90; border-radius:8px;");
    const QString inspectionHint=QStringLiteral("指向沿或帧查看此处详情；滚轮缩放，拖动看历史，点击“回到实时”恢复。时间戳不会再弹窗遮挡。");
    m_cursorInfo->setText(inspectionHint);
    auto *inspectionScroll=new QScrollArea; inspectionScroll->setWidgetResizable(true); inspectionScroll->setFrameShape(QFrame::NoFrame);
    inspectionScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    inspectionScroll->setFixedHeight(m_cursorInfo->fontMetrics().lineSpacing()*3+14); inspectionScroll->setWidget(m_cursorInfo);
    m_timeline->setInspectionHandler([this,inspectionHint](const QString &text){
        const auto value=text.isEmpty()?inspectionHint:text;
        if(m_cursorInfo->text()!=value) m_cursorInfo->setText(value);
        m_cursorInfo->setMinimumHeight(qMax(m_cursorInfo->heightForWidth(qMax(1,m_cursorInfo->width())),
            int(value.count('\n')+1)*m_cursorInfo->fontMetrics().lineSpacing()+12));
    });
    pageRoot->addWidget(m_timeline,1);
    pageRoot->addWidget(inspectionScroll);
    // Keep the requested timestamp comparison and waveform ahead of the long
    // verification report so they are reachable on smaller desktop windows.
    pageRoot->insertWidget(0,latestBox);
    pageRoot->removeWidget(verificationBox);pageRoot->addWidget(verificationBox);
    auto *detailsButton=new QPushButton(QStringLiteral("展开采集详情（帧率 / 丢包 / 录制 / 主机到达诊断）"));detailsButton->setCheckable(true);
    detailsButton->setObjectName("toggleAcquisitionDetails");pageRoot->addWidget(detailsButton);pageRoot->addWidget(statisticsBody);statisticsBody->hide();
    connect(detailsButton,&QPushButton::toggled,this,[this,detailsButton](bool visible){m_acquisitionDetails->setVisible(visible);
        detailsButton->setText(visible?QStringLiteral("收起采集详情"):QStringLiteral("展开采集详情（帧率 / 丢包 / 录制 / 主机到达诊断）"));});
    // The host-arrival domain is a diagnostic control, not a customer sync clock.
    auto *axisLabel=new QLabel(QStringLiteral("主界面使用设备UTC核对；原始时间差不做偏移补偿。"));axisLabel->setObjectName("hint");pageRoot->insertWidget(2,axisLabel);axisLabel->hide();
    connect(detailsButton,&QPushButton::toggled,m_timelineDomain,&QWidget::setVisible);m_timelineDomain->hide();
    connect(detailsButton,&QPushButton::toggled,showMidpoints,&QWidget::setVisible);showMidpoints->hide();
    axisRow->removeWidget(pairedView);plotBar->insertWidget(4,pairedView);
    connect(detailsButton,&QPushButton::toggled,inspectionScroll,&QWidget::setVisible);inspectionScroll->hide();
    connect(detailsButton,&QPushButton::toggled,this,[this](bool shown){if(!shown)m_timelineDomain->setCurrentIndex(0);});
    auto *eventsBox=new QGroupBox(QStringLiteral("逐事件时间戳 · 两路上升沿 / 下降沿 / 视频帧"));
    auto *eventsLayout=new QVBoxLayout(eventsBox); auto *eventsBar=new QHBoxLayout;
    m_followEvents=new QCheckBox(QStringLiteral("自动跟随最新事件")); m_followEvents->setChecked(true);
    m_eventInfo=infoLabel(); m_eventInfo->setText(QStringLiteral("按主机接收顺序排列；设备UTC保留6位小数。最近10,000条，完整历史请开始记录。"));
    eventsBar->addWidget(m_followEvents); eventsBar->addWidget(m_eventInfo,1); eventsLayout->addLayout(eventsBar);
    m_eventModel=new TimelineEvents(this); m_eventTable=new QTableView; m_eventTable->setObjectName("timelineEventTable");
    m_eventTable->setModel(m_eventModel); m_eventTable->setAlternatingRowColors(true);
    m_eventTable->setSelectionBehavior(QAbstractItemView::SelectRows); m_eventTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_eventTable->setEditTriggers(QAbstractItemView::NoEditTriggers); m_eventTable->verticalHeader()->hide();
    m_eventTable->verticalHeader()->setDefaultSectionSize(24); m_eventTable->setMinimumHeight(240);
    m_eventTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    const int eventWidths[]={190,75,245,180,145,220};
    for(int i=0;i<6;++i) m_eventTable->setColumnWidth(i,eventWidths[i]);
    m_eventTable->horizontalHeader()->setStretchLastSection(true); eventsLayout->addWidget(m_eventTable);
    connect(m_followEvents,&QCheckBox::toggled,this,[this](bool follow){if(follow) m_eventTable->scrollToBottom();});
    // Event history is a separate detail page; the live canvas shows only STROBE/video timing.
    m_tabs->addTab(eventsBox,QStringLiteral("事件明细"));
    m_tabs->addTab(m_plotPage,QStringLiteral("实时曲线"));
    m_tabs->setTabVisible(m_tabs->indexOf(dashboard),false);
    m_tabs->tabBar()->moveTab(m_tabs->indexOf(m_plotPage),0);
    m_tabs->setCurrentWidget(m_plotPage);
    m_record->hide();m_recordInfo->hide();
    connect(plotShortcut,&QPushButton::clicked,this,&SyncPanel::showPlots);
    connect(window,&QComboBox::currentIndexChanged,this,[this,window]{for(auto *plot:{m_accelPlot,m_gyroPlot,m_edgePlot,m_framePlot}) plot->setWindow(window->currentData().toDouble());});
    connect(pause,&QPushButton::toggled,this,[this,pause](bool paused){
        for(auto *plot:{m_accelPlot,m_gyroPlot,m_edgePlot,m_framePlot}) plot->setPaused(paused);
        m_eventModel->setPaused(paused);
        pause->setText(paused?QStringLiteral("继续绘图"):QStringLiteral("暂停绘图"));
    });
    connect(live,&QPushButton::clicked,this,[this,pause]{
        pause->setChecked(false);
        for(auto *plot:{m_accelPlot,m_gyroPlot,m_edgePlot,m_framePlot}) plot->followLatest();
        m_timeline->setWindow(.2); m_followEvents->setChecked(true); m_eventTable->scrollToBottom();
        m_manualPairSelection=false;m_timeline->showLiveArrival();
        m_cursorInfo->setText(QStringLiteral("已回到实时 · 200 ms窗口；上方固定显示最新帧和两路上下沿时间戳。"));
    });
    connect(clear,&QPushButton::clicked,this,&SyncPanel::resetPlots);
    auto *exposureScroll=new QScrollArea; exposureScroll->setWidgetResizable(true); m_exposurePage=exposureScroll;
    auto *exposureContents=new QWidget; exposureScroll->setWidget(exposureContents); auto *exposureLayout=new QVBoxLayout(exposureContents);
    QSizePolicy wrappedInfoPolicy(QSizePolicy::Ignored,QSizePolicy::Minimum); wrappedInfoPolicy.setHeightForWidth(true);
    auto *exposureNote=new QLabel(QStringLiteral("图像代表时刻 = 上升UTC + (下降UTC − 上升UTC) / 2。两路独立计算，不平均；左右目对应待配置。当前按原始帧戳所在完整周期配对，整周期对应关系仍须核对。"));
    exposureNote->setWordWrap(true); exposureNote->setSizePolicy(wrappedInfoPolicy); exposureNote->setObjectName("hint"); exposureLayout->addWidget(exposureNote);
    m_midpointConfirmed=new QCheckBox(QStringLiteral("已确认 STROBE 高电平为曝光区间，且相机与MCU同源授时"));
    m_midpointConfirmed->setChecked(true); m_calibration.setConditionsConfirmed(true);
    exposureLayout->addWidget(m_midpointConfirmed);
    auto *calibrationBar=new QGridLayout;
    m_midpointSamples=new QSpinBox; m_midpointSamples->setRange(8,5000); m_midpointSamples->setValue(120);
    m_midpointSpread=new QDoubleSpinBox; m_midpointSpread->setRange(.5,10000); m_midpointSpread->setValue(50); m_midpointSpread->setSuffix(" μs");
    auto *calibrate=new QPushButton(QStringLiteral("开始 / 重新标定")); calibrate->setObjectName("startMidpointCalibration");
    auto *saveCalibration=new QPushButton(QStringLiteral("保存标定结果"));
    calibrationBar->addWidget(new QLabel(QStringLiteral("每路样本数")),0,0); calibrationBar->addWidget(m_midpointSamples,0,1);
    calibrationBar->addWidget(new QLabel(QStringLiteral("允许 P95−P05")),0,2); calibrationBar->addWidget(m_midpointSpread,0,3);
    auto *calibrationActions=new QHBoxLayout; calibrationActions->addWidget(calibrate); calibrationActions->addWidget(saveCalibration); calibrationActions->addStretch();
    calibrationBar->addLayout(calibrationActions,1,0,1,4); exposureLayout->addLayout(calibrationBar);
    m_midpointInfo=infoLabel(); m_midpointInfo->setSizePolicy(wrappedInfoPolicy); m_midpointInfo->setObjectName("midpointCalibrationInfo"); exposureLayout->addWidget(m_midpointInfo);
    connect(calibrate,&QPushButton::clicked,this,[this]{
        m_calibrationWanted=true;m_calibrationRewarmNs=0;
        m_calibration.start(m_midpointSamples->value(),m_midpointSpread->value(),Protocol::monotonicNs()); updateMidpointDisplays();
        emit message(QStringLiteral("已开始曝光中点偏移标定；稳定后自动提供每路校正时间戳。"));
    });
    connect(saveCalibration,&QPushButton::clicked,this,&SyncPanel::saveMidpointCalibration);
    connect(m_midpointConfirmed,&QCheckBox::toggled,this,[this](bool confirmed){m_calibration.setConditionsConfirmed(confirmed); updateMidpointDisplays();});
    auto *exposureBar=new QHBoxLayout; auto *clearExposure=new QPushButton(QStringLiteral("清空本轮统计"));
    exposureBar->addWidget(clearExposure); auto *recordHint=new QLabel(QStringLiteral("连接串口＋相机 → 开始记录 → 至少60秒 → 停止 → 压缩整个记录目录")); recordHint->setWordWrap(true); exposureBar->addWidget(recordHint,1); exposureLayout->addLayout(exposureBar);
    m_exposureInfo=infoLabel(); m_exposureInfo->setSizePolicy(wrappedInfoPolicy); m_exposureInfo->setMinimumHeight(130); exposureLayout->addWidget(m_exposureInfo);
    m_exposureTable=new QTableWidget(0,15); m_exposureTable->setObjectName("midpointResultsTable");
    m_exposureTable->setHorizontalHeaderLabels({QStringLiteral("帧号"),QStringLiteral("通道"),QStringLiteral("原始帧 UTC"),
        QStringLiteral("曝光中点 UTC"),QStringLiteral("原始−中点 μs"),QStringLiteral("固定偏移校正 UTC"),QStringLiteral("校正残差 μs"),
        QStringLiteral("标定状态"),QStringLiteral("上升 UTC"),QStringLiteral("下降 UTC"),QStringLiteral("曝光高宽 μs"),QStringLiteral("原始−下降 μs"),
        QStringLiteral("上升/下降序号"),QStringLiteral("接收先后差 ms"),QStringLiteral("配对状态")});
    m_exposureTable->setEditTriggers(QAbstractItemView::NoEditTriggers); m_exposureTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_exposureTable->setAlternatingRowColors(true); m_exposureTable->verticalHeader()->hide();
    m_exposureTable->setMinimumHeight(220);
    const int exposureWidths[]={65,135,245,275,120,275,110,105,245,245,105,115,115,110,240};
    for(int i=0;i<15;++i) m_exposureTable->setColumnWidth(i,exposureWidths[i]);
    exposureLayout->addWidget(m_exposureTable,1); m_tabs->addTab(m_exposurePage,QStringLiteral("曝光中点 / 标定"));
    connect(clearExposure,&QPushButton::clicked,this,[this]{
        if(!m_recordDirectory.isEmpty()) {emit message(QStringLiteral("记录期间不清空统计，请先停止记录")); return;}
        resetExposure();
    });
    m_raw=new QPlainTextEdit; m_raw->setReadOnly(true); m_raw->setMaximumBlockCount(400); m_tabs->addTab(m_raw,QStringLiteral("APP0 / 原始字段"));
    connect(refresh,&QPushButton::clicked,this,&SyncPanel::refreshPorts); connect(m_connect,&QPushButton::clicked,this,&SyncPanel::connectSerial);
    connect(m_disconnect,&QPushButton::clicked,this,[this]{
        stopRecording(QStringLiteral("串口断开"));m_calibration.invalidate(QStringLiteral("串口已断开"));m_serial.stop();
    }); connect(m_replay,&QPushButton::clicked,this,&SyncPanel::importSerial);
    connect(m_record,&QPushButton::clicked,this,&SyncPanel::toggleRecording); connect(readJpeg,&QPushButton::clicked,this,&SyncPanel::importJpeg);
    connect(&m_serial,&SerialReceiver::message,this,&SyncPanel::message);
    connect(m_clearSerial,&QPushButton::clicked,this,&SyncPanel::clearSerialData);
    connect(&m_serial,&QThread::finished,this,&SyncPanel::serialFinished);
    connect(m_epoch,&QComboBox::currentIndexChanged,this,[this]{
        m_framePlot->clear(); m_frameOriginUs=-1; m_lastFrameUs=-1; m_frameSession=0;
        resetExposure(); m_calibration.invalidate(QStringLiteral("PPS1纪元改变")); m_timeline->setEpoch2000(epoch2000()); m_eventModel->setEpoch2000(epoch2000()); updateFrameInfo(); emit displayOptionsChanged();
    });
    for(int index=m_tabs->count()-1;index>=0;--index)
        if(m_tabs->widget(index)!=m_plotPage)m_tabs->removeTab(index);
    m_tabs->setCurrentWidget(m_plotPage);
    connect(&m_poll,&QTimer::timeout,this,&SyncPanel::poll); m_poll.setTimerType(Qt::PreciseTimer); m_poll.start(16); refreshPorts();
    updateVerification(m_serial.snapshot(),Protocol::monotonicNs());
}
SyncPanel::~SyncPanel() {
    m_poll.stop();stopRecording(QStringLiteral("窗口关闭"));m_serial.stop();m_serial.wait();
    while(m_capture->recorder().state().active) QThread::msleep(5);
    finishRecording();
}
void SyncPanel::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if(m_timestampLayout)m_timestampLayout->setDirection(width()<850?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
}
bool SyncPanel::epoch2000() const {return m_epoch->currentIndex()==0;}
void SyncPanel::refreshPorts() {
    if(m_serial.isRunning()) return;
    const QString previous=m_port->currentData().toString().isEmpty()?m_port->currentText():m_port->currentData().toString();
    m_port->clear(); int preferred=-1;
    for(const auto &port:SerialReceiver::ports()) {m_port->addItem(port.second,port.first); if(port.first==previous|| (preferred<0&&port.second.contains("CH340",Qt::CaseInsensitive))) preferred=m_port->count()-1;}
    if(preferred>=0) m_port->setCurrentIndex(preferred);
    if(m_port->count()==0) m_port->setEditText(previous.isEmpty()?QStringLiteral("COM13"):previous);
}
void SyncPanel::connectSerial() {startSerial();}
bool SyncPanel::reserveGd32Maintenance(QString &error) {
    if(m_calibrationCaptureBusy){error=QStringLiteral("请先完成 Kalibr 采集和数据处理，再执行固件维护。");return false;}
    if(recordingBusy()){error=QStringLiteral("请先停止文本采集并等待保存完成，再执行 固件维护。");return false;}
    if(m_gd32Maintenance){error=QStringLiteral("固件维护正在进行。");return false;}
    m_gd32Maintenance=true;
    m_calibration.invalidate(QStringLiteral("固件维护，采集串口已释放"));
    m_serial.stop();
    return true;
}
bool SyncPanel::startSerial() {
    if(m_gd32Maintenance){emit message(QStringLiteral("固件维护正在占用串口，请等待操作完成后重新连接。"));return false;}
    if(recordingBusy()) {emit message(QStringLiteral("请先停止录制并等待保存完成，再更换串口连接"));return false;}
    if(m_serial.isRunning()) {
        if(m_serial.snapshot().replay) {emit message(QStringLiteral("请先等待文件回放结束，再启动实时设备")); return false;}
        return true;
    }
    QString port=m_port->currentData().toString();
    if(m_port->currentIndex()<0||m_port->currentText()!=m_port->itemText(m_port->currentIndex())) port=m_port->currentText().trimmed();
    if(port.isEmpty()) port=m_port->currentText().trimmed();
    bool baudOk=false; const int baud=m_baud->currentText().toInt(&baudOk);
    if(!QRegularExpression(QStringLiteral("^COM[1-9][0-9]*$"),QRegularExpression::CaseInsensitiveOption).match(port).hasMatch()||!baudOk||baud<300||baud>12000000) {
        emit message(QStringLiteral("串口设置无效，请在 IMU 页选择 COM 端口和有效波特率")); return false;
    }
    m_lastEdges=0; m_lastImus=0; m_imuRate=0; m_rateStartNs=Protocol::monotonicNs(); m_edges->setRowCount(0);
    m_cycleAudit={}; m_healthLastNs=0; m_healthPrevious={};
    resetPlots(); resetExposure(); m_calibration.invalidate(QStringLiteral("串口连接变化"));
    return m_serial.begin(port,baud,{},[capture=m_capture]{return capture->beginSerialFrameCounts();});
}
void SyncPanel::importSerial() {
    if(recordingBusy()) {emit message(QStringLiteral("录制期间不能回放文件"));return;}
    if(m_serial.isRunning()) {emit message(QStringLiteral("请先断开串口或等待当前回放结束")); return;}
    const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("回放原始串口二进制文件"),{},"Binary (*.bin);;All files (*)"); if(path.isEmpty()) return;
    replayFile(path);
}
void SyncPanel::replayFile(const QString &path) {
    if(m_calibrationCaptureBusy){emit message(QStringLiteral("请先完成 Kalibr 数据采集和处理"));return;}
    if(m_gd32Maintenance){emit message(QStringLiteral("固件维护期间不能回放串口文件"));return;}
    if(recordingBusy()) {emit message(QStringLiteral("录制期间不能回放文件"));return;}
    if(m_serial.isRunning()) return;
    m_lastEdges=0; m_lastImus=0; m_imuRate=0; m_rateStartNs=Protocol::monotonicNs(); m_edges->setRowCount(0);
    resetPlots(); resetExposure(); m_calibration.invalidate(QStringLiteral("文件回放，不应用实时标定")); m_serial.begin(QStringLiteral("文件回放"),0,path);
}
void SyncPanel::setPreviewMetadata(const Protocol::FrameMetadata &metadata,bool filePreview) {
    // A decoded preview can be several frames behind the receive queue.
    // Live dashboard state follows headers; file imports are a separate mode.
    if(!filePreview&&m_hasPreview&&!m_filePreview&&
       (metadata.captureSession<m_preview.captureSession||
        (metadata.captureSession==m_preview.captureSession&&metadata.localIndex<m_preview.localIndex))) return;
    m_preview=metadata; m_filePreview=filePreview; m_hasPreview=true;
}
void SyncPanel::cameraStarting() {
    m_cameraExposureBlocked=false;
    const auto serial=m_serial.snapshot();
    m_captureExposure.context(0,0,serial.connectionId);
    if(serial.connected&&!serial.replay)m_captureExposure.observe(serial.status,serial.connectionId);
}
void SyncPanel::cameraDisconnected() {
    stopRecording(QStringLiteral("相机断开"));
    m_cameraExposureBlocked=true;
    m_counterFrame={};m_lastFrameCounterNs=0;
    m_captureExposure.context(0,0,m_serial.snapshot().connectionId);
    m_frameImu=FrameImuSync{};m_latestFrameImu={};m_liveCycleAudit={};m_displayedPair={};m_manualPairSelection=false;
    m_latestTimestampFrame.clear();updateLatestTimestampDisplays();
    const auto serial=m_serial.snapshot();
    updateFrameCounters(serial,Protocol::monotonicNs());
    m_videoFirst.context(0,serial.connected&&!serial.replay?serial.connectionId:0,serial.clockEpoch,serial.clockEpochStartedNs,
        m_midpointConfirmed->isChecked(),epoch2000());
    m_hasPreview=false;m_calibration.invalidate(QStringLiteral("相机连接变化"));updateFrameInfo();
}
QJsonObject SyncPanel::pairInfo(const Protocol::FrameMetadata &metadata) const {
    if(!metadata.frameTimeValid||metadata.receivedNs<=0) return {{"state","no_live_frame_utc"}};
    const auto imu=m_serial.imuBefore(metadata.receivedNs);
    if(imu.isEmpty()||!imu["utc_valid"].toBool()) return {{"state","no_prior_valid_live_imu"}};
    const double age=(metadata.receivedNs-imu["host_mono_ns"].toInteger())/1e6;
    if(age>100) return {{"state","stale_imu"},{"imu_receive_age_ms",age}};
    const double gap=(imu["utc_unix_us"].toInteger()-metadata.unixUs(epoch2000()))/1000.0;
    return {{"state","receive_paired"},{"imu_seq",imu["seq"]},{"imu_receive_age_ms",age},{"imu_minus_video_ms",gap},
        {"receive_alignment_estimate_ms",gap+age},{"imu_simulated",imu["simulated"]},{"note","includes pipeline delays and possible device-clock offset; not exposure sync accuracy"}};
}
QJsonObject SyncPanel::snapshotInfo(const Protocol::FrameMetadata &metadata) const {
    const auto serial=m_serial.snapshot();
    QJsonArray midpoints;
    for(const auto &row:m_exposureRows) if(row.value("capture_session").toInteger()==qint64(metadata.captureSession)&&
        row.value("local_receive_index").toInteger()==qint64(metadata.localIndex)) midpoints.append(row);
    return {{"frame",metadata.json(epoch2000())},{"latest_imu",serial.imu},{"latest_attitude",serial.attitude},{"latest_imu_info",serial.imuInfo},{"pair",pairInfo(metadata)},
        {"exposure_midpoints",midpoints},{"fixed_offset_estimates",m_calibration.corrected(metadata,epoch2000())},{"midpoint_calibration",m_calibration.summary()},
        {"serial_connected",serial.connected},{"serial_replay",serial.replay},{"pps_epoch",epoch2000()?"2000":"unix"}};
}
void SyncPanel::updateFrameInfo() {
    if(!m_hasPreview) {m_cameraInfo->setText(QStringLiteral("等待相机预览帧 / 已断开")); m_pairInfo->setText(QStringLiteral("时间配对：等待有效逐帧时间和实时 IMU")); return;}
    const auto &frame=m_preview;
    const QString time=frame.frameTimeValid||frame.referenceOnly?Protocol::utcText(frame.unixUs(epoch2000())):QStringLiteral("未提供");
    m_cameraInfo->setText(QStringLiteral("%1\n设备帧号：%2\n设备时间：%3\n来源：%4\n状态：%5\nAPP0 段数：%6\n媒体样本时间：%7（100ns，非 UTC）")
        .arg(m_filePreview?QStringLiteral("文件帧预览（非实时）"):QStringLiteral("最新接收帧元数据（独立于预览刷新）"))
        .arg(frame.sequenceValid?QString::number(frame.sequence):QStringLiteral("未提供"),time,frame.source.isEmpty()?QStringLiteral("无已确认字段"):frame.source,frame.state)
        .arg(frame.app0Count).arg(frame.mediaTime100ns>=0?QString::number(frame.mediaTime100ns):QStringLiteral("未提供")));
    const auto pair=pairInfo(frame);
    const QString pairState=pair["state"].toString()=="stale_imu"?QStringLiteral("配对 IMU 已超过 100ms"):
        pair["state"].toString()=="no_live_frame_utc"?QStringLiteral("没有有效实时帧时间 / 正在查看文件帧"):QStringLiteral("等待先于该帧接收的有效实时 IMU");
    m_pairInfo->setText(pair["state"]=="receive_paired"?
        QStringLiteral("按接收时刻配对 IMU #%1\nIMU − 视频设备时间：%2 ms\nIMU 接收龄期：%3 ms（非曝光同步误差）").arg(pair["imu_seq"].toInt()).arg(pair["imu_minus_video_ms"].toDouble(),0,'f',3).arg(pair["imu_receive_age_ms"].toDouble(),0,'f',3):
        QStringLiteral("时间配对：%1\n需要同授时源、100ms 内的有效实时 IMU；RMC 秒参考不参与逐帧配对。").arg(pairState));
    if(m_tabs->currentWidget()==m_raw) {
        QString text=QString::fromUtf8(QJsonDocument(frame.json(epoch2000())).toJson());
        if(text.size()>12000) text=text.left(12000)+QStringLiteral("\n…显示已截断；完整 APP0 可记录到 camera_headers.jsonl");
        for(int part=0;part<frame.app0.size();++part) {
            const auto raw=frame.app0[part].left(4096); text+=QStringLiteral("\nAPP0[%1] HEX / ASCII\n").arg(part);
            for(int offset=0;offset<raw.size();offset+=16) {const auto line=raw.mid(offset,16); QString ascii; for(char ch:line) ascii+=quint8(ch)>=32&&quint8(ch)<127?QChar::fromLatin1(ch):QChar('.'); text+=QStringLiteral("%1  %2  %3\n").arg(offset,4,16,QChar('0')).arg(QString::fromLatin1(line.toHex(' ')).leftJustified(47,' '),ascii);}
        }
        m_raw->setPlainText(text);
    }
}
void SyncPanel::updateEdges(const SerialSnapshot &snapshot) {
    if(snapshot.edgeCount==m_lastEdges) return;
    m_lastEdges=snapshot.edgeCount;
    auto records=snapshot.edges;
    if(records.size()>80) records=records.sliced(records.size()-80);
    std::stable_sort(records.begin(),records.end(),[](const QJsonObject &a,const QJsonObject &b){
        if(a["epoch"]!=b["epoch"]) return a["epoch"].toInteger()<b["epoch"].toInteger();
        return a["mcu_ticks"].toString().toULongLong()<b["mcu_ticks"].toString().toULongLong();
    });
    const bool follow=m_edges->verticalScrollBar()->value()>=m_edges->verticalScrollBar()->maximum()-2;
    m_edges->setUpdatesEnabled(false); m_edges->setRowCount(records.size());
    for(int row=0;row<records.size();++row) {
        const auto &r=records[row];
        const QStringList cells={r["pin"].toString(),r["rising"].toBool()?QStringLiteral("上升沿"):QStringLiteral("下降沿"),utc(r),
            r["device_time_us_exact"].toString(),QString::number(r["seq"].toInt()),QString::number(r["sequence_gap"].toInt()),
            QString::number(r["uart_dropped"].toInteger()),QString::number(r["capture_overruns"].toInteger()),r["simulated"].toBool()?QStringLiteral("模拟 UTC"):QStringLiteral("外部/未指定")};
        for(int column=0;column<cells.size();++column) {
            auto *item=m_edges->item(row,column);
            if(!item) {item=new QTableWidgetItem; m_edges->setItem(row,column,item);}
            if(item->text()!=cells[column]) item->setText(cells[column]);
        }
    }
    if(follow) m_edges->scrollToBottom();
    m_edges->setUpdatesEnabled(true);
}
void SyncPanel::showExposure() {showPlots();}
void SyncPanel::resetExposure() {m_exposure.reset(); m_exposureRows.clear(); m_latestMidpoints={}; m_exposureTable->setRowCount(0); m_lastExposureTextNs=m_lastExposureTableNs=0;}
void SyncPanel::collectExposureResults() {
    QByteArray bytes;
    QByteArray midpointBytes;
    const auto &fields=midpointFields;
    for(auto row:m_exposure.takeResults()) {
        row=m_calibration.consume(std::move(row));
        const int channel=row.value("channel").toInt(-1);
        if(channel>=0&&channel<2&&row.value("midpoint_available").toBool()&&row.value("frame_host_ns").toInteger()>=m_latestMidpoints[channel].value("frame_host_ns").toInteger()) m_latestMidpoints[channel]=row;
        m_timeline->addExposureMidpoint(row);
        m_exposureRows.append(row);
        if(!m_recordDirectory.isEmpty()&&row.value("frame_host_ns").toInteger()>=m_recordStartNs&&(!m_recordEndNs||row.value("frame_host_ns").toInteger()<=m_recordEndNs)) {
            for(int i=0;i<fields.size();++i) {
                if(i) midpointBytes+=',';
                const auto value=row.value(fields[i]);
                midpointBytes+=csvCell(value.isString()?value.toString():value.isBool()?(value.toBool()?"1":"0"):value.isDouble()?QString::number(value.toDouble(),'g',17):QString());
            }
            midpointBytes+='\n';
        }
        if(!m_recordDirectory.isEmpty()&&row.value("frame_host_ns").toInteger()>=m_recordStartNs&&(!m_recordEndNs||row.value("frame_host_ns").toInteger()<=m_recordEndNs)) bytes+=QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n';
    }
    if(m_exposureRows.size()>120) m_exposureRows.remove(0,m_exposureRows.size()-120);
    if(!midpointBytes.isEmpty()&&m_midpointCsv.isOpen()&&m_midpointCsv.write(midpointBytes)!=midpointBytes.size()) {
        m_exposureRecordError=QStringLiteral("曝光中点CSV写入失败，请检查磁盘空间；原始记录单独保留。"); m_midpointCsv.close(); emit message(m_exposureRecordError);
    }
    if(!bytes.isEmpty()&&m_exposureLog.isOpen()&&m_exposureLog.write(bytes)!=bytes.size()) {
        m_exposureRecordError=QStringLiteral("曝光分析日志写入失败；请检查磁盘，原始记录与此日志分别检查");
        m_exposureLog.close(); m_midpointCsv.close(); emit message(m_exposureRecordError);
    }
}
void SyncPanel::updateExposure() {
    const qint64 now=Protocol::monotonicNs();
    if(now-m_lastExposureTextNs>=1000000000LL) {
        m_lastExposureTextNs=now; const auto summary=m_exposure.summary(); const auto counts=summary.value("relation_counts").toObject();
        QString text=QStringLiteral("帧 %1 · 边沿 %2 · 等待完整周期的帧 %3 · 高电平内 %4 · 下降沿后 %5 · 上升/下降边界 %6/%7\n")
            .arg(summary.value("frames_received").toInteger()).arg(summary.value("edges_received").toInteger()).arg(summary.value("pending_frames").toInteger())
            .arg(counts.value("inside_high").toInteger()).arg(counts.value("after_fall_before_next_rise").toInteger()).arg(counts.value("at_rise").toInteger()).arg(counts.value("at_fall").toInteger());
        for(const auto &v:summary.value("channels").toArray()) {
            const auto ch=v.toObject(),rise=ch.value("timestamp_minus_rise").toObject(),fall=ch.value("timestamp_minus_fall").toObject();
            text+=rise.isEmpty()?ch.value("pin").toString()+QStringLiteral("：等待有效完整周期\n"):
                QStringLiteral("%1：F−上升中位 %2 μs，P95−P05 %3 μs；F−下降中位 %4 μs（最近 %5 个条件性周期相位）\n")
                .arg(ch.value("pin").toString()).arg(rise.value("median_us").toDouble(),0,'f',3).arg(rise.value("p95_minus_p05_us").toDouble(),0,'f',3).arg(fall.value("median_us").toDouble(),0,'f',3).arg(rise.value("samples_in_statistics").toInt());
        }
        const auto serial=m_serial.snapshot();
        text+=QStringLiteral("曝光起止和同源授时按上方确认项记录；物理帧与曝光周期的整周期对应、绝对时间精度仍需独立复核。边沿队列丢弃 %1。").arg(serial.exposureEdgesDropped);
        m_exposureInfo->setText(text);
    }
    if(now-m_lastExposureTableNs<100000000LL) return;
    m_lastExposureTableNs=now;
    const bool follow=m_exposureTable->verticalScrollBar()->value()>=m_exposureTable->verticalScrollBar()->maximum()-2;
    m_exposureTable->setUpdatesEnabled(false); m_exposureTable->setRowCount(m_exposureRows.size());
    const auto number=[](const QJsonObject &r,const char *key){return r.contains(key)?QString::number(r.value(key).toDouble(),'f',3):QStringLiteral("—");};
    for(int row=0;row<m_exposureRows.size();++row) {
        const auto &r=m_exposureRows[row]; const QStringList cells={r.value("frame_seq").isDouble()?QString::number(r.value("frame_seq").toInteger()):QStringLiteral("—"),r.value("pin").toString(),
            r.value("raw_frame_utc").toString(),r.value("midpoint_available").toBool()?r.value("exposure_midpoint_utc").toString():QStringLiteral("等待 / 不可配对"),
            number(r,"raw_minus_midpoint_us"),r.value("calibrated_frame_utc").toString(),number(r,"calibration_residual_us"),Exposure::MidpointCalibration::stateText(r.value("calibration_state").toString()),
            r.value("rise_utc").toString(),r.value("fall_utc").toString(),number(r,"exposure_high_us"),number(r,"timestamp_minus_fall_us"),
            r.contains("rise_seq")?QStringLiteral("%1 / %2").arg(r.value("rise_seq").toInt()).arg(r.value("fall_seq").toInt()):QStringLiteral("—"),number(r,"host_frame_minus_fall_message_ms"),
            Exposure::Analyzer::relationText(r.value("relation").toString())};
        for(int c=0;c<cells.size();++c) {auto *item=m_exposureTable->item(row,c); if(!item) {item=new QTableWidgetItem; m_exposureTable->setItem(row,c,item);} if(item->text()!=cells[c]) item->setText(cells[c]);}
    }
    if(follow) m_exposureTable->scrollToBottom();
    m_exposureTable->setUpdatesEnabled(true);
}
void SyncPanel::showPlots() {m_tabs->setCurrentWidget(m_plotPage);}
void SyncPanel::updateMidpointDisplays() {
    const auto state=m_calibration.summary(); const auto channels=state.value("channels").toArray();
    QString text=m_hasPreview?QStringLiteral("最新原始帧 #%1 · %2\n")
        .arg(m_preview.sequenceValid?QString::number(m_preview.sequence):QStringLiteral("—"),m_preview.frameTimeValid?Protocol::utcText(m_preview.unixUs(epoch2000())):QStringLiteral("无有效逐帧UTC")):
        QStringLiteral("等待有效视频帧。\n");
    const auto corrected=m_hasPreview&&!m_filePreview?m_calibration.corrected(m_preview,epoch2000()):QJsonArray();
    for(int ch=0;ch<2;++ch) {
        const auto row=m_latestMidpoints[ch],model=channels[ch].toObject();
        const QString pin=ch==0?"PA15 / STROBE2":"PB3 / STROBE1";
        text+=QStringLiteral("%1：%2 · %3/%4帧 · 原始−中点中位 %5 μs · P95−P05 %6 μs\n")
            .arg(pin,Exposure::MidpointCalibration::stateText(model.value("state").toString())).arg(model.value("samples").toInt())
            .arg(model.value("target_samples").toInt()).arg(model.value("raw_minus_midpoint_us").toDouble(),0,'f',3)
            .arg(model.value("p95_minus_p05_us").toDouble(),0,'f',3);
        const double calibrationThreshold=state.value("max_p95_minus_p05_us").toDouble();
        const double modelSpread=model.value("p95_minus_p05_us").toDouble();
        if(model.value("state").toString()!=QStringLiteral("ready")&&modelSpread>0)
            text+=QStringLiteral("  实测 P95−P05 %1 μs / 门限 %2 μs：%3\n").arg(modelSpread,0,'f',1).arg(calibrationThreshold,0,'f',1)
                .arg(modelSpread<=calibrationThreshold?QStringLiteral("已满足，继续采集可建立固定偏移"):QStringLiteral("未满足，不生成固定校正"));
        if(row.value("midpoint_available").toBool()) text+=QStringLiteral("  已配对帧 #%1 曝光中点：%2；原始−中点 %3 μs\n")
            .arg(row.value("frame_seq").toInteger()).arg(row.value("exposure_midpoint_utc").toString()).arg(row.value("raw_minus_midpoint_us").toDouble(),0,'f',3);
        else text+=QStringLiteral("  等待完整上升/下降/下一上升沿周期。\n");
        for(const auto &entry:corrected) if(entry.toObject().value("channel").toInt()==ch)
            text+=QStringLiteral("  最新帧固定偏移校正：%1（模型估计）\n").arg(entry.toObject().value("calibrated_frame_utc").toString());
        if(!model.value("reason").toString().isEmpty()) text+=QStringLiteral("  ")+model.value("reason").toString()+'\n';
    }
    text+=QStringLiteral("曝光中点为已配对周期的观测值；固定偏移用于最新帧快速换算。ns字段保留计算小数，不代表ns级硬件精度。");
    if(m_midpointInfo->text()!=text) m_midpointInfo->setText(text);
    const int requiredHeight=qMax(m_midpointInfo->heightForWidth(qMax(1,m_midpointInfo->width())),
        int(text.count('\n')+1)*m_midpointInfo->fontMetrics().lineSpacing());
    if(m_midpointInfo->minimumHeight()!=requiredHeight) m_midpointInfo->setMinimumHeight(requiredHeight);
}
void SyncPanel::saveMidpointCalibration() {
    const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("保存曝光中点标定结果"),"WIT_midpoint_calibration.json","JSON (*.json)");
    if(path.isEmpty()) return;
    auto model=m_calibration.summary(); model["application_version"]=QCoreApplication::applicationVersion();
    model["camera_context"]=m_cameraContext?m_cameraContext():QJsonObject();
    model["saved_at_utc"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QSaveFile output(path); const auto bytes=QJsonDocument(model).toJson();
    emit message(output.open(QIODevice::WriteOnly)&&output.write(bytes)==bytes.size()&&output.commit()?
        QStringLiteral("曝光中点标定结果已保存：")+path:QStringLiteral("标定结果保存失败"));
}
QJsonObject SyncPanel::midpointDisplayCheck(const QVector<QJsonObject> &edges,const QVector<Protocol::FrameMetadata> &frames) {
    m_timestampDisplayCheck=true;
    resetExposure(); m_midpointSamples->setValue(8); m_calibration.start(8,50,0);
    m_cycleAudit={};
    auto sorted=edges; std::stable_sort(sorted.begin(),sorted.end(),[](const QJsonObject &a,const QJsonObject &b){return a.value("host_mono_ns").toInteger()<b.value("host_mono_ns").toInteger();});
    for(const auto &edge:sorted)m_cycleAudit.edge(edge);
    m_latestTimestampFrame.clear();
    for(const auto &frame:frames){m_cycleAudit.frame(frame,epoch2000());m_latestTimestampFrame.observe(frame);}
    m_cycleAudit.advance(Protocol::monotonicNs(),true);const auto verificationRows=m_cycleAudit.takeRows();m_liveCycleAudit=m_cycleAudit;
    if(!frames.isEmpty()) {
        const auto pa=m_liveCycleAudit.latestSharedFrame().value("pa15").toObject();
        m_verification.begin(1000000000LL,frames.first().captureSession,quint64(pa.value("serial_connection_id").toInteger()),quint32(pa.value("serial_epoch").toInteger()),{});
        for(const auto &frame:frames)m_verification.frame(frame,epoch2000());
        for(const auto &edge:sorted)m_verification.edge(edge);
        for(const auto &row:verificationRows)m_verification.cycle(row);
        const auto ending=m_cycleAudit.latestCompleteCycles()[0].toObject().value("next_rise_host_ns").toInteger()+1000;
        m_verification.end(ending);m_verification.advance(ending+2200000000LL);
    }
    for(const auto &edge:edges) m_timeline->addEdge(edge);
    for(const auto &frame:frames) m_timeline->addFrame(frame);
    QTemporaryDir recording; bool filesOpened=recording.isValid();
    if(filesOpened) {
        m_midpointCsv.setFileName(recording.filePath("exposure_midpoints.csv"));
        m_exposureLog.setFileName(recording.filePath("exposure_comparisons.jsonl"));
        filesOpened=m_midpointCsv.open(QIODevice::WriteOnly)&&m_exposureLog.open(QIODevice::WriteOnly);
        if(filesOpened) {
            const auto header=midpointFields.join(',').toUtf8()+'\n';
            filesOpened=m_midpointCsv.write(header)==header.size(); m_recordDirectory=recording.path(); m_recordStartNs=0;
        }
    }
    for(const auto &edge:sorted) m_exposure.edge(edge);
    for(const auto &frame:frames) m_exposure.frame(frame,epoch2000());
    m_exposure.advance(frames.isEmpty()?0:frames.back().receivedNs,true); collectExposureResults();
    if(!frames.isEmpty()) {m_preview=frames.back();m_counterFrame=frames.back(); m_hasPreview=true; m_filePreview=false;}
    updateMidpointDisplays(); updateExposure();
    m_midpointCsv.close(); m_exposureLog.close(); m_recordDirectory.clear();
    const auto fixtureMidpoint=m_liveCycleAudit.latestSharedFrame().value("pa15").toObject().value("midpoint_unix_ns").toString().toLongLong();
    if(!frames.isEmpty())m_timestampCheckImu={{"seq",1200},{"utc_valid",true},{"utc_unix_us",fixtureMidpoint/1000+313}};
    m_healthLastNs=0; updateHealth(m_serial.snapshot(),Protocol::monotonicNs());updateLatestTimestampDisplays(true);
    SerialSnapshot fixtureSerial;fixtureSerial.connected=true;fixtureSerial.imu=m_timestampCheckImu;fixtureSerial.imuCount=1;
    fixtureSerial.risingCount={13,13};fixtureSerial.fallingCount={12,12};
    fixtureSerial.exposureFrames={12,12};
    fixtureSerial.status={{"channels",QJsonArray{QJsonObject{{"cycles",2767}},QJsonObject{{"cycles",5738}}}}, {"diagnostics",QJsonObject{{"firmware_version","1.1.0"},{"reset_flags_raw",134217728},{"reset_causes",QJsonArray{"power reset"}},{"tx_peak_queue_bytes",256}}}};
    const auto fixturePair=m_liveCycleAudit.latestSharedFrame().value("pa15").toObject();
    fixtureSerial.connectionId=quint64(fixturePair.value("serial_connection_id").toInteger());
    fixtureSerial.clockEpoch=quint32(fixturePair.value("serial_epoch").toInteger());
    const qint64 fixtureNow=m_counterFrame.receivedNs+8000000LL;
    fixtureSerial.imu["host_mono_ns"]=fixtureNow;
    const auto savedCheckImu=m_timestampCheckImu;
    m_timestampCheckImu={};
    auto noImu=fixtureSerial;noImu.imu={};noImu.imuCount=0;
    updateLatestTimestampDisplays(noImu,fixtureNow,true);
    QJsonObject timestampChecks{
        {"camera_times_visible_without_imu",!m_latestTimes[0]->text().isEmpty()&&
            !m_latestTimes[2]->text().isEmpty()&&!m_latestTimes[4]->text().isEmpty()&&
            !m_latestTimes[5]->text().isEmpty()&&!m_latestTimes[7]->text().isEmpty()},
        {"missing_imu_reason_explicit",m_pairedMetrics->text().contains(QStringLiteral("当前会话未收到原始IMU"))&&
            m_latestTimes[1]->text()==QStringLiteral("待配对")},
        {"camera_comparison_without_imu",m_pairedMetrics->text().contains(QStringLiteral("4987.500"))&&
            m_pairedMetrics->text().contains(QStringLiteral("视频 − 曝光结束"))},
        {"no_imu_evidence_text",m_pairedMetrics->text()}};
    auto invalidUtc=fixtureSerial;invalidUtc.imu["utc_valid"]=false;
    updateLatestTimestampDisplays(invalidUtc,fixtureNow,true);
    timestampChecks["invalid_imu_utc_keeps_camera"]=m_pairedMetrics->text().contains(QStringLiteral("IMU UTC无效"))&&
        !m_latestTimes[0]->text().isEmpty()&&!m_latestTimes[7]->text().isEmpty();
    updateLatestTimestampDisplays(fixtureSerial,fixtureNow,true);
    timestampChecks["uncovered_midpoint_reason_explicit"]=m_pairedMetrics->text().contains(QStringLiteral("缺少两侧有效IMU样本"));
    m_timestampCheckImu=savedCheckImu;
    updateLatestTimestampDisplays(fixtureSerial,fixtureNow,true);
    timestampChecks["imu_relative_to_exposure_midpoint"]=m_pairedMetrics->text().contains(QStringLiteral("IMU − PA15 / PB3中点"))&&
        m_pairedMetrics->text().contains(QStringLiteral("312.500"))&&m_latestTimes[1]->text().contains("Z");
    bool timestampPassed=true;
    for(const auto &key:{"camera_times_visible_without_imu","missing_imu_reason_explicit","camera_comparison_without_imu",
                        "invalid_imu_utc_keeps_camera","uncovered_midpoint_reason_explicit","imu_relative_to_exposure_midpoint"})
        timestampPassed=timestampPassed&&timestampChecks.value(key).toBool();
    timestampChecks["passed"]=timestampPassed;
    fixtureSerial.status["host_mono_ns"]=fixtureNow-42000000LL;
    m_captureExposure.clear();
    m_captureExposure.context(m_counterFrame.captureSession,fixtureNow-300000000LL,fixtureSerial.connectionId);
    auto baselineStatus=fixtureSerial.status;
    baselineStatus["host_mono_ns"]=fixtureNow-300000000LL;
    baselineStatus["channels"]=QJsonArray{QJsonObject{{"cycles",2755}},QJsonObject{{"cycles",5726}}};
    m_captureExposure.observe(baselineStatus,fixtureSerial.connectionId);
    m_captureExposure.observe(fixtureSerial.status,fixtureSerial.connectionId);
    // A newly received IMU must not make an older status package look current.
    fixtureSerial.lastReceiveNs=fixtureNow;
    const auto readout=frameCounterReadout(fixtureSerial,fixtureNow);
    QJsonObject readoutChecks{
        {"pc_count_is_callback_index_not_sequence",readout.value("pc_received_frames").toInteger()==qint64(m_counterFrame.localIndex)&&m_counterFrame.localIndex!=m_counterFrame.sequence},
        {"independent_receive_ages",readout.value("video_receive_age_ms").toDouble()==8&&readout.value("status_receive_age_ms").toDouble()==42},
        {"same_frame_pair_reused",readout.value("pair_state")=="paired"&&
            readout.value("latest_shared_pair").toObject().value("pa15").toObject().value("first_frame_seq").toInteger()==m_counterFrame.sequence}};
    const auto stale=frameCounterReadout(fixtureSerial,fixtureNow+1100000000LL);
    readoutChecks["status_stale_despite_other_serial_data"]=!stale.value("status_fresh").toBool();
    const auto expired=frameCounterReadout(fixtureSerial,fixtureNow+4000000000LL);
    readoutChecks["expired_pair_hidden"]=expired.value("pair_state")=="stale"&&expired.value("latest_shared_pair").toObject().isEmpty();
    auto changed=fixtureSerial;changed.clockEpoch++;
    readoutChecks["other_clock_epoch_not_reused"]=frameCounterReadout(changed,fixtureNow).value("pair_state")=="waiting";
    changed=fixtureSerial;changed.connectionId++;
    readoutChecks["other_connection_not_reused"]=frameCounterReadout(changed,fixtureNow).value("pair_state")=="waiting";
    changed=fixtureSerial;changed.connected=false;
    readoutChecks["disconnect_pair_hidden"]=frameCounterReadout(changed,fixtureNow).value("latest_shared_pair").toObject().isEmpty();
    changed=fixtureSerial;changed.replay=true;
    const auto replay=frameCounterReadout(changed,fixtureNow);
    readoutChecks["replay_not_compared"]=replay.value("raw_sequence_minus_cycles").toArray()[0].isNull()&&replay.value("pair_state")=="disconnected";
    changed=fixtureSerial;changed.status["channels"]=QJsonArray{QJsonObject{{"cycles",0}},QJsonObject{{"cycles",0}}};
    readoutChecks["zero_is_valid"]=frameCounterReadout(changed,fixtureNow).value("device_cycles").toArray()[0].isDouble();
    const auto savedFrame=m_counterFrame;m_counterFrame.sequenceValid=false;
    readoutChecks["invalid_sequence_still_counts_pc"]=frameCounterReadout(fixtureSerial,fixtureNow).value("pc_received_frames").toInteger()==qint64(m_counterFrame.localIndex);
    readoutChecks["invalid_sequence_no_difference"]=frameCounterReadout(fixtureSerial,fixtureNow).value("raw_sequence_minus_cycles").toArray()[0].isNull();
    m_counterFrame=savedFrame;
    bool readoutPassed=true;for(auto it=readoutChecks.begin();it!=readoutChecks.end();++it)readoutPassed=readoutPassed&&it.value().toBool();
    readoutChecks["passed"]=readoutPassed;
    m_lastFrameCounterNs=0;
    updateStreamStatistics(fixtureSerial,fixtureNow);
    updateVerification(fixtureSerial,frames.isEmpty()?1000000000LL:frames.back().receivedNs);
    QFile csv(recording.filePath("exposure_midpoints.csv")); QByteArray csvBytes;
    if(csv.open(QIODevice::ReadOnly)) csvBytes=csv.readAll();
    const bool csvPassed=filesOpened&&csvBytes.count('\n')==frames.size()*2+1&&csvBytes.contains("exposure_midpoint_unix_ns")&&csvBytes.contains("calibrated_frame_unix_ns")&&csvBytes.contains("500Z");
    return {{"calibration",m_calibration.summary()},{"midpoint_markers",m_timeline->midpointCount()},{"cycle_validation",m_cycleAudit.summary()},{"displayed_complete_cycles",m_cycleAudit.latestCompleteCycles()},
        {"customer_verification",m_verification.summary(frames.isEmpty()?1000000000LL:frames.back().receivedNs)},
        {"raw_counter_readout",readout},{"counter_readout_checks",readoutChecks},{"timestamp_comparison_checks",timestampChecks},
        {"midpoint_csv_verified",csvPassed},{"csv_data_rows",csvBytes.count('\n')-1},
        {"latest_corrected",m_calibration.corrected(m_preview,epoch2000())},{"synthetic_only",true}};
}
void SyncPanel::resetPlots() {
    for(auto *plot:{m_accelPlot,m_gyroPlot,m_edgePlot,m_framePlot}) plot->clear();
    if(m_overviewAccel)m_overviewAccel->clear();
    if(m_overviewGyro)m_overviewGyro->clear();
    m_eventModel->clear(); m_eventRevision=0;
    m_havePlotEpoch=false; m_imuOriginUs=-1;
    m_frameOriginUs=-1; m_lastFrameUs=-1; m_frameSession=0;
}
void SyncPanel::clearSerialData() {
    if(m_calibrationCaptureBusy){emit message(QStringLiteral("请先完成 Kalibr 数据采集和处理"));return;}
    if(recordingBusy()) {emit message(QStringLiteral("请先停止文本采集并等待保存完成，再清空串口数据"));return;}
    if(!m_serial.clearHistory())return;
    m_autoClearSerialPending=false;
    if(m_serial.snapshot().connected&&!m_serial.snapshot().replay)m_capture->beginSerialFrameCounts();
    resetSerialDisplays();
    emit message(QStringLiteral("串口历史已清空；曝光将从新状态基准重新累计，设备原始累计保留在报告中"));
}
void SyncPanel::clearDisconnectedSerial() {
    if(!m_autoClearSerialPending||recordingBusy()||m_serial.isRunning())return;
    if(!m_serial.clearHistory())return;
    m_autoClearSerialPending=false;
    resetSerialDisplays();
    emit message(QStringLiteral("串口已断开，曝光、IMU及验证历史已自动清空"));
}
void SyncPanel::serialFinished() {
    if(m_serial.isRunning()||m_serial.snapshot().replay)return;
    stopRecording(QStringLiteral("串口连接已结束"));
    m_autoClearSerialPending=true;
    finishRecording();
    clearDisconnectedSerial();
}
void SyncPanel::resetSerialDisplays() {
    const auto serial=m_serial.snapshot();const auto now=Protocol::monotonicNs();
    m_captureExposure.clear();
    if(m_capture->running()&&!m_cameraExposureBlocked)
        m_captureExposure.context(m_capture->sessionId(),now,serial.connectionId);
    m_cycleAudit={};m_liveCycleAudit={};m_videoFirst={};
    m_frameImu=FrameImuSync{};m_recordFrameImu=FrameImuSync{};m_latestFrameImu={};m_lastFrameImuQueueDropped=0;
    m_verification={};m_verificationImu={};m_verificationReceiveEvidence={};m_receiveEvidenceFrozen=false;
    m_verificationAuditConclusion.clear();m_exportWhenSettled=false;
    m_manualPairSelection=false;m_displayedPair={};m_statisticsPair={};m_timestampCheckImu={};
    m_liveSerialConnection=serial.connectionId;m_liveCameraSession=m_capture->sessionId();
    m_lastEdges=0;m_lastImus=0;m_imuRate=0;m_rateStartNs=now;
    m_healthLastNs=0;m_healthPrevious={};m_previousCycles={};m_rateReady=false;
    m_receiveFps=0;m_sourceFps=0;m_validFps=0;m_cycleFps={};
    m_lastTextNs=0;m_lastVerificationUiNs=0;m_lastFrameCounterNs=0;m_lastOverviewNs=0;
    m_lastEdgeViewNs=0;m_lastEventViewNs=0;m_lastExposureTextNs=0;m_lastExposureTableNs=0;
    m_edges->setRowCount(0);
    resetPlots();resetExposure();
    m_timeline->setSelectedPair({});
    m_calibration=Exposure::MidpointCalibration{};
    m_calibration.setConditionsConfirmed(m_midpointConfirmed->isChecked());
    m_calibration.invalidate(QStringLiteral("串口数据已清空"));
    m_calibrationWanted=false;m_calibrationRewarmNs=0;
    m_imuInfo->setText(QStringLiteral("等待 IMU 数据"));
    if(m_overviewText)m_overviewText->setText(QStringLiteral("等待 IMU 数据 · 本次串口连接累计 0 条"));
    if(m_attitudeView)m_attitudeView->clear();
    if(m_attitudeValues)m_attitudeValues->setText(QStringLiteral("等待 A5 61 四元数\nw —    x —    y —    z —"));
    m_channelInfo->setText(QStringLiteral("等待新的曝光边沿和状态包"));
    m_eventInfo->setText(QStringLiteral("0条事件 · 历史已清空"));
    m_cursorInfo->setText(QStringLiteral("串口历史已清空，等待新事件。"));
    m_timelineInfo->setText(m_timeline->status());
    m_deltaInfo->setText(m_timeline->comparisonText().section('\n',0,0));
    m_serialInfo->setText(serial.connected?QStringLiteral("串口已连接 · 数据已清空，等待新数据"):QStringLiteral("串口未连接 · 数据已清空"));
    updateFrameImuDisplay();updateLatestTimestampDisplays(serial,now);
    updateStreamStatistics(serial,now);updateVerification(serial,now);updateHealth(serial,now);
    updateMidpointDisplays();updateExposure();
}
QJsonObject SyncPanel::serialClearDisplayCheck() {
    const auto before=frameCounterReadout(m_serial.snapshot(),Protocol::monotonicNs());
    m_clearSerial->click();
    const auto after=frameCounterReadout(m_serial.snapshot(),Protocol::monotonicNs());
    const bool exposureEmpty=after.value("pa15_exposure_frames").isNull()&&after.value("pb3_exposure_frames").isNull()&&
        m_frameCounterValue[2]->text()==QStringLiteral("—")&&m_frameCounterValue[3]->text()==QStringLiteral("—");
    const bool videoPreserved=before.value("video_sequence")==after.value("video_sequence")&&before.value("pc_received_frames")==after.value("pc_received_frames");
    const bool historiesEmpty=!m_verification.started()&&m_eventModel->rowCount()==0&&m_edges->rowCount()==0&&
        m_exposureRows.isEmpty()&&m_timeline->midpointCount()==0&&m_timeline->sampleCount()==0&&m_liveCycleAudit.latestSharedFrame().isEmpty();
    // Exercise the same completion path used by manual disconnect and USB loss.
    m_verification.begin(1000000000LL,1,1,0,{});
    const auto manualScope=m_serial.snapshot().connectionId;
    serialFinished();
    const bool automaticClear=!m_verification.started()&&!m_autoClearSerialPending&&m_serial.snapshot().connectionId!=manualScope;
    return {{"passed",exposureEmpty&&videoPreserved&&historiesEmpty&&automaticClear},{"exposure_counters_empty",exposureEmpty},
        {"video_counters_preserved",videoPreserved},{"serial_histories_empty",historiesEmpty},{"disconnect_completion_clears_history",automaticClear}};
}
QJsonObject SyncPanel::cameraExposureDisplayCheck() {
    const bool savedCheck=m_timestampDisplayCheck;
    const auto before=frameCounterReadout(m_serial.snapshot(),Protocol::monotonicNs());
    cameraDisconnected();
    m_lastFrameCounterNs=0;
    updateFrameCounters(m_serial.snapshot(),Protocol::monotonicNs());
    const bool cleared=m_frameCounterValue[2]->text()==QStringLiteral("—")&&m_frameCounterValue[3]->text()==QStringLiteral("—")&&
        !m_captureExposure.json().value("ready").toBool();
    // Status reception continues while camera is disconnected; old device
    // values must not bring the old capture count back.
    QJsonObject status{{"host_mono_ns",1000000000LL},{"uptime_ms",1000},
        {"channels",QJsonArray{QJsonObject{{"cycles",9400}},QJsonObject{{"cycles",9399}}}}};
    m_captureExposure.observe(status,88);
    const bool staysEmpty=!m_captureExposure.json().value("ready").toBool();
    m_captureExposure.context(99,1100000000LL,88);
    status["host_mono_ns"]=1200000000LL;
    status["channels"]=QJsonArray{QJsonObject{{"cycles",9533}},QJsonObject{{"cycles",9532}}};
    m_captureExposure.observe(status,88);
    const auto reopened=m_captureExposure.json().value("counts").toArray();
    const bool independentRestart=reopened[0].toInteger()==133&&reopened[1].toInteger()==133;
    m_captureExposure.clear();
    const auto now=Protocol::monotonicNs();
    status={{"host_mono_ns",now-300000000LL},{"capture_tick_hz",8000000},
        {"channels",QJsonArray{QJsonObject{{"cycles",0}},QJsonObject{{"cycles",0}}}}};
    m_captureExposure.observe(status,88);m_captureExposure.context(99,now-200000000LL,88,60);
    status["host_mono_ns"]=now-10000000LL;
    status["channels"]=QJsonArray{QJsonObject{{"cycles",1},{"status",2},{"valid",true},
        {"period_ticks",26667},{"high_ticks",1000}},QJsonObject{{"cycles",0}}};
    m_captureExposure.observe(status,88,true);
    SerialSnapshot startupSerial;startupSerial.connected=true;startupSerial.connectionId=88;startupSerial.status=status;
    m_timestampDisplayCheck=true;m_cameraExposureBlocked=false;m_counterFrame={};m_counterFrame.captureSession=99;
    m_lastFrameCounterNs=0;updateFrameCounters(startupSerial,now);
    const auto startupReadout=frameCounterReadout(startupSerial,now);
    const bool startupExcluded=m_frameCounterValue[2]->text()=="0"&&m_frameCounterValue[3]->text()=="0"&&
        startupReadout.value("pa15_device_cycles").toInteger()==1&&
        startupReadout.value("capture_exposure_baseline").toObject().value("startup_excluded_cycles").toArray()==QJsonArray{1,0};
    m_captureExposure.clear();
    status["host_mono_ns"]=now-300000000LL;
    status["channels"]=QJsonArray{QJsonObject{{"cycles",0}},QJsonObject{{"cycles",0}}};
    m_captureExposure.observe(status,88);m_captureExposure.context(99,now-200000000LL,88,60);
    status["host_mono_ns"]=now-10000000LL;
    const QJsonObject longChannel{{"cycles",1},{"status",2},{"valid",true},
        {"period_ticks",18604651},{"high_ticks",9302325}};
    status["channels"]=QJsonArray{longChannel,longChannel};
    m_captureExposure.observe(status,88,true);startupSerial.status=status;
    m_lastFrameCounterNs=0;updateFrameCounters(startupSerial,now);
    const auto longReadout=frameCounterReadout(startupSerial,now);
    const bool longExcluded=m_frameCounterValue[2]->text()=="0"&&m_frameCounterValue[3]->text()=="0"&&
        longReadout.value("pa15_device_cycles").toInteger()==1&&longReadout.value("pb3_device_cycles").toInteger()==1&&
        longReadout.value("capture_exposure_baseline").toObject().value("startup_excluded_cycles").toArray()==QJsonArray{1,1};
    cameraDisconnected();
    m_timestampDisplayCheck=savedCheck;
    return {{"passed",cleared&&staysEmpty&&independentRestart&&startupExcluded&&longExcluded},{"camera_disconnect_clears_cards",cleared},
        {"serial_continuation_does_not_restore_old_capture",staysEmpty},{"reopen_uses_new_baseline",independentRestart},
        {"initial_short_startup_cycle_excluded_but_raw_preserved",startupExcluded},
        {"initial_long_startup_cycles_excluded_but_raw_preserved",longExcluded},
        {"previous_video_sequence",before.value("video_sequence")}};
}
void SyncPanel::poll() {
    const qint64 workStart=Protocol::monotonicNs();
    const auto metadataBatch=m_capture->takeMetadata();
    const auto serialBatch=m_serial.takeSyncBatch();
    auto serial=serialBatch.snapshot;
    const auto &edgeBatch=serialBatch.edges;
    const bool running=m_serial.isRunning();
    const bool saving=recordingBusy()&&!m_finishingRecording;
    const auto insideSaveWindow=[this,saving](qint64 ns){return saving&&ns>=m_recordStartNs&&(!m_recordEndNs||ns<=m_recordEndNs);};
    const auto cameraSession=m_capture->sessionId();
    if(!m_timestampDisplayCheck) {
        const auto cameraContext=m_cameraContext?m_cameraContext():QJsonObject();
        m_captureExposure.context(m_capture->running()&&!m_cameraExposureBlocked?cameraSession:0,
            m_capture->startedNs(),serial.connected&&!serial.replay?serial.connectionId:0,
            cameraContext.value("requested_format").toObject().value("target_fps").toDouble());
        if(serial.connected&&!serial.replay)
            m_captureExposure.observe(serial.status,serial.connectionId,m_capture->count()==0);
    }
    const bool serialChanged=m_liveSerialConnection!=serial.connectionId;
    if(!m_timestampDisplayCheck&&(m_liveCameraSession!=cameraSession||serialChanged)) {
        m_verification.interrupt(workStart,QStringLiteral("设备重新连接，验证段已中断"));
        if(serialChanged&&m_verification.started())m_receiveEvidenceFrozen=true;
        if(!serial.replay) {
            m_frameImu=FrameImuSync{};m_latestFrameImu={};m_lastFrameImuQueueDropped=0;
            if(!m_verification.started()) {
                m_verification={};m_verificationImu={};m_verificationReceiveEvidence={};m_receiveEvidenceFrozen=false;
            }
            m_exportWhenSettled=false;m_lastVerificationUiNs=0;m_lastFrameCounterNs=0;m_lastOverviewNs=0;
        }
        m_manualPairSelection=false;m_displayedPair={};
        m_liveCycleAudit={};m_liveCameraSession=cameraSession;m_liveSerialConnection=serial.connectionId;
        m_healthLastNs=0;m_healthPrevious={};m_previousCycles={};m_rateReady=false;
    }
    if(!m_timestampDisplayCheck)updateComparison(serial,metadataBatch,edgeBatch);
    m_frameImu.context(serial.connectionId,serial.clockEpoch,cameraSession);
    m_frameImu.setClockConfirmed(m_midpointConfirmed->isChecked());
    if(saving) {
        m_recordFrameImu.setClockConfirmed(m_midpointConfirmed->isChecked());
    }
    const auto groupInputDrops=serial.frameImuQueueDropped>=m_lastFrameImuQueueDropped?
        serial.frameImuQueueDropped-m_lastFrameImuQueueDropped:serial.frameImuQueueDropped;
    m_lastFrameImuQueueDropped=serial.frameImuQueueDropped;
    m_frameImu.noteInputLoss(groupInputDrops);
    if(saving)m_recordFrameImu.noteInputLoss(groupInputDrops);
    for(const auto &imu:serialBatch.imus) {
        if(imu.value("receive_source")!="serial_live")continue;
        m_frameImu.imu(imu);
        if(insideSaveWindow(imu.value("host_mono_ns").toInteger())&&quint64(imu.value("serial_connection_id").toInteger())==m_recordConnection) {
            m_recordFrameImu.context(m_recordConnection,quint32(imu.value("epoch").toInteger()),m_recordCameraSession);
            m_recordFrameImu.imu(imu);
        }
    }
    for(const auto &edge:edgeBatch) if(edge.value("receive_source")=="serial_live") {
        if(!m_timestampDisplayCheck){m_liveCycleAudit.edge(edge);m_verification.edge(edge);}
        if(!recordingBusy()||insideSaveWindow(edge.value("host_mono_ns").toInteger())) {
            m_cycleAudit.edge(edge);m_exposure.edge(edge);
            m_calibration.observeSerialEpoch(quint32(edge.value("epoch").toInteger()));
        }
    }
    for(const auto &sample:m_serial.takePlotSamples()) {
        if(m_havePlotEpoch&&sample.epoch!=m_plotEpoch) resetPlots();
        m_havePlotEpoch=true; m_plotEpoch=sample.epoch;
        if(sample.channel<0) {
            if(m_imuOriginUs<0) m_imuOriginUs=sample.deviceUs;
            const double t=(sample.deviceUs-m_imuOriginUs)/1e6;
            if(m_overviewAccel)m_overviewAccel->append(t,{sample.values[0],sample.values[1],sample.values[2]},sample.gap);
            if(m_overviewGyro)m_overviewGyro->append(t,{sample.values[3],sample.values[4],sample.values[5]},sample.gap);
        }
    }
    for(const auto &edge:edgeBatch) m_timeline->addEdge(edge);
    m_eventModel->append(edgeBatch,metadataBatch);
    QByteArray receivedRows;
    for(const auto &metadata:metadataBatch) {
        if(!m_timestampDisplayCheck&&!m_cameraExposureBlocked&&metadata.captureSession==cameraSession)
            m_counterFrame=metadata;
        if(!m_timestampDisplayCheck&&serial.connected&&!serial.replay&&metadata.receivedNs>=serial.connectedNs) {
            m_frameImu.frame(metadata,epoch2000());
            m_liveCycleAudit.frame(metadata,epoch2000());
        }
        if(insideSaveWindow(metadata.receivedNs))
            m_recordFrameImu.frame(metadata,epoch2000());
        if(!m_timestampDisplayCheck)m_verification.frame(metadata,epoch2000());
        m_latestTimestampFrame.observe(metadata);
        const bool useForAnalysis=!recordingBusy()||insideSaveWindow(metadata.receivedNs);
        if(useForAnalysis||(saving&&metadata.receivedNs<m_recordStartNs))m_cycleAudit.frame(metadata,epoch2000());
        if(insideSaveWindow(metadata.receivedNs))
            receivedRows+=QJsonDocument(metadata.json(epoch2000())).toJson(QJsonDocument::Compact)+'\n';
        if(useForAnalysis&&metadata.frameTimeValid&&!metadata.referenceOnly) {
            const qint64 us=metadata.unixUs(epoch2000());
            if(metadata.captureSession==m_deviceClockSession&&m_deviceClockLastUs>0) {
                const qint64 delta=us-m_deviceClockLastUs;
                if(qAbs(delta)>1000000LL) {
                    ++m_deviceTimeJumps;m_calibrationRewarmNs=Protocol::monotonicNs();
                    if(m_discontinuityLog.isOpen()) {
                        const auto row=QStringLiteral("%1,%2,%3,%4,%5,%6,device_time_jump\n")
                            .arg(metadata.receivedNs).arg(qint64(metadata.localIndex))
                            .arg(metadata.sequenceValid?QString::number(metadata.sequence):QStringLiteral(""))
                            .arg(Protocol::utcText(m_deviceClockLastUs),Protocol::utcText(us)).arg(delta).toUtf8();
                        m_discontinuityLog.write(row);
                    }
                    m_calibration.invalidate(QStringLiteral("相机设备时间跳变，需重新标定"));
                    emit message(QStringLiteral("检测到相机设备时间跳变 %1 ms（%2 → %3）；该段标记为不连续，稳定 3 s 后自动重新标定。")
                        .arg(delta/1000.0,0,'f',1).arg(Protocol::utcText(m_deviceClockLastUs)).arg(Protocol::utcText(us)));
                }
            }
            m_deviceClockSession=metadata.captureSession;m_deviceClockLastUs=us;
        }
        if(useForAnalysis){m_calibration.observeFrame(metadata,epoch2000());m_exposure.frame(metadata,epoch2000());}
        m_timeline->addFrame(metadata);
        exportFrame(metadata);
        if(metadata.captureSession!=m_frameSession) {
            m_framePlot->clear(); m_frameOriginUs=-1; m_lastFrameUs=-1; m_frameSession=metadata.captureSession;
        }
        if(!metadata.frameTimeValid) continue;
        const qint64 us=metadata.unixUs(epoch2000());
        if(us<m_lastFrameUs) {
            m_framePlot->clear(); m_frameOriginUs=us; m_lastFrameUs=-1; m_frameSession=metadata.captureSession;
        }
        if(m_frameOriginUs<0) m_frameOriginUs=us;
        m_lastFrameUs=us;
    }
    if(!receivedRows.isEmpty()&&m_receivedLog.isOpen()&&m_receivedLog.write(receivedRows)!=receivedRows.size())
        m_exposureRecordError=QStringLiteral("原始接收帧元数据写入失败");
    const auto pairIssues=m_videoFirst.takeIssues();
    if(saving&&!pairIssues.isEmpty())observeCaptureIssues(serial,Protocol::monotonicNs(),pairIssues);
    const auto analysisNs=Protocol::monotonicNs();
    collectFrameImu(analysisNs);
    m_exposure.advance(analysisNs); collectExposureResults();
    m_cycleAudit.advance(analysisNs); collectCycleResults();
    if(!m_timestampDisplayCheck) {
        m_liveCycleAudit.advance(Protocol::monotonicNs());
        for(const auto &row:m_liveCycleAudit.takeRows())m_verification.cycle(row);
    }
    if(m_calibrationRewarmNs>0&&!m_finishingRecording&&m_calibrationWanted&&m_midpointConfirmed->isChecked()&&
       Protocol::monotonicNs()-m_calibrationRewarmNs>3000000000LL&&m_calibrationAutoRestarts<20) {
        ++m_calibrationAutoRestarts;m_calibrationRewarmNs=0;
        m_calibration.start(m_midpointSamples->value(),m_midpointSpread->value(),Protocol::monotonicNs());
        updateMidpointDisplays();
        emit message(QStringLiteral("设备时间恢复稳定，已自动重新开始曝光中点标定（第 %1 次）。").arg(m_calibrationAutoRestarts));
    }
    // Follow incoming frame headers even while video decompression is paused.
    if(!metadataBatch.isEmpty()&&m_capture->running()) {m_preview=metadataBatch.back(); m_filePreview=false; m_hasPreview=true;}
    if(isVisible()&&m_tabs->currentWidget()==m_plotPage&&workStart-m_lastPlotPaintNs>=50000000LL) {
        m_lastPlotPaintNs=workStart;
        for(auto *plot:{m_accelPlot,m_gyroPlot,m_edgePlot,m_framePlot}) plot->update();
    }

    m_connect->setEnabled(!m_gd32Maintenance&&!running&&!recordingBusy());m_disconnect->setEnabled(!m_gd32Maintenance&&running&&!m_finishingRecording);
    m_clearSerial->setEnabled(!recordingBusy()&&!m_calibrationCaptureBusy);
    m_replay->setEnabled(!m_calibrationCaptureBusy&&!m_gd32Maintenance&&!running&&!recordingBusy());m_port->setEnabled(!m_calibrationCaptureBusy&&!m_gd32Maintenance&&!running&&!recordingBusy());m_baud->setEnabled(!m_calibrationCaptureBusy&&!m_gd32Maintenance&&!running&&!recordingBusy());
    m_record->setEnabled(!m_finishingRecording&&(recordingBusy()||canRecord()));
    if(recordingBusy()&&!m_finishingRecording) {
        const auto video=m_capture->recorder().state();
        if(!serial.recordError.isEmpty()) stopRecording(serial.recordError);
        else if(!video.error.isEmpty()) stopRecording(video.error);
        else if(!m_exposureRecordError.isEmpty()) stopRecording(m_exposureRecordError);
        else if(!m_capture->running()) stopRecording(QStringLiteral("相机采集已停止"));
        else if(!serial.connected||serial.replay||serial.connectionId!=m_recordConnection) stopRecording(QStringLiteral("串口连接会话已结束或变化"));
        else if(Protocol::monotonicNs()-serial.lastReceiveNs>3000000000LL||
                Protocol::monotonicNs()-m_capture->lastReceiveNs()>3000000000LL) stopRecording(QStringLiteral("相机或串口超过3秒未收到数据"));
    }
    finishRecording();
    if(m_autoClearSerialPending&&!recordingBusy()&&!running) {
        clearDisconnectedSerial();
        return; // This poll's batch precedes the clear; never render it again.
    }
    const qint64 now=Protocol::monotonicNs();
    if(m_lastPollNs) m_uiIntervalMs=(now-m_lastPollNs)/1e6;
    m_lastPollNs=now;
    if(m_rateStartNs==0) m_rateStartNs=now;
    if(now-m_rateStartNs>=1000000000LL) {m_imuRate=(serial.imuCount-m_lastImus)*1e9/(now-m_rateStartNs); m_rateStartNs=now; m_lastImus=serial.imuCount;}
    if(m_verification.active()&&m_capture->running()&&serial.connected&&!serial.replay)
        m_verification.counterReadout(frameCounterReadout(serial,now));
    updateImuOverview(serial,now);
    updateHealth(serial,now);
    // Publish all readouts on one GUI tick. Acquisition and analysis above
    // continue at the original 16ms cadence, including full-rate IMU grouping.
    if(now-m_lastVerificationUiNs>=100000000LL) {
        m_lastVerificationUiNs=now;
        if(isVisible()&&!m_timestampDisplayCheck) {
            updateFrameImuDisplay();
            updateLatestTimestampDisplays(serial,now);
            updateStreamStatistics(serial,now);
        }
        updateVerification(serial,now);
    }
    // Camera preview remains responsive when the synchronization tab is hidden:
    // keep receiving/recording, but defer table allocation and label layouts.
    if(isVisible()&&now-m_lastTextNs>=100000000LL) {
    m_lastTextNs=now;
    serial=m_serial.snapshot(); // Latest published values, after analysis work.
    const QString state=serial.replay?running?QStringLiteral("文件回放中"):QStringLiteral("文件回放 / 末次数据"):serial.connected?QStringLiteral("串口已连接"):QStringLiteral("串口未连接");
    m_serialInfo->setText(QStringLiteral("%1 · 字节 %2 · IMU %3 · 边沿 %4 · 状态 %5 · CRC错误 %6 · IMU缺口 %7 · 边沿缺口 %8 · 待组帧 %9 B")
        .arg(state).arg(serial.bytes).arg(serial.imuCount).arg(serial.edgeCount).arg(serial.statusCount).arg(serial.badCrc).arg(serial.imuGaps).arg(serial.edgeGaps).arg(serial.pending));
    const QString diagnostics=QStringLiteral("解析 %1 ms / 峰值 %2 ms · 处理 %3 ms · 驱动积压 %4 B / 峰值 %5 B · 溢出 %6 · 数据距今 %7 ms · 界面间隔 %8 ms / 耗时 %9 ms")
        .arg(serial.parseMs,0,'f',2).arg(serial.maxParseMs,0,'f',2).arg(serial.processingMs,0,'f',2)
        .arg(serial.driverQueued).arg(serial.maxDriverQueued).arg(serial.driverOverruns)
        .arg(serial.lastReceiveNs?qMax(qint64(0),now-serial.lastReceiveNs)/1e6:0,0,'f',1).arg(m_uiIntervalMs,0,'f',1).arg(m_uiWorkMs,0,'f',1);
    m_serialInfo->setText(m_serialInfo->text()+QStringLiteral(" · IMU丢包率 %1% · 重复 %2\n")
        .arg(serial.imuLossPercent(),0,'f',5).arg(serial.imuDuplicates)+diagnostics);
    m_serialInfo->setText(m_serialInfo->text()+QStringLiteral("\n姿态 %1（序号缺口 %2 / 重复 %3） · 配置 %4（序号缺口 %5 / 重复 %6）")
        .arg(serial.attitudeCount).arg(serial.attitudeGaps).arg(serial.attitudeDuplicates)
        .arg(serial.infoCount).arg(serial.infoGaps).arg(serial.infoDuplicates));
    m_serialInfo->setText(m_serialInfo->text()+QStringLiteral(" · 读取 %1 ms / %2 B · 发布距今 %3 ms")
        .arg(serial.readMs,0,'f',1).arg(serial.lastBatchBytes)
        .arg(serial.publishedNs?qMax(qint64(0),now-serial.publishedNs)/1e6:0,0,'f',1));
    m_plotInfo->setText(serial.replay?QStringLiteral("文件回放 · 非实时采集"):QStringLiteral("IMU %1 Hz · 曲线缓存丢弃 %2 · 后台解码 %3 ms").arg(m_imuRate,0,'f',1).arg(serial.plotDropped).arg(m_capture->decodeMs(),0,'f',1));
    if(m_tabs->currentWidget()==m_plotPage) {
        m_deltaInfo->setText((m_timeline->isPaused()?QStringLiteral("冻结图表 · "):QStringLiteral("最新接收 · "))+
            m_timeline->comparisonText().section('\n',0,0));
        QStringList midpointSummary;
        for(int ch=0;ch<2;++ch) if(m_latestMidpoints[ch].value("midpoint_available").toBool())
            midpointSummary.append(QStringLiteral("%1 帧#%2 · 原始−中点 %3 μs").arg(ch==0?"PA15":"PB3")
                .arg(m_latestMidpoints[ch].value("frame_seq").toInteger()).arg(m_latestMidpoints[ch].value("raw_minus_midpoint_us").toDouble(),0,'f',3));
        if(!midpointSummary.isEmpty()) m_deltaInfo->setText(QStringLiteral("◇ 中点对应帧：")+midpointSummary.join(QStringLiteral(" | ")));
        const auto mode=m_timeline->isPaused()?QStringLiteral("图表已暂停（上方仍为最新接收）"):
            m_timeline->followsSelectedPair()?QStringLiteral("跟随已配对帧（核对延后约2秒）"):m_timeline->followsLatest()?QStringLiteral("正在实时跟随"):QStringLiteral("历史浏览 · 点击回到实时");
        m_viewState->setText((m_timeline->followsSelectedPair()&&!m_timeline->isPaused()?QStringLiteral("跟随已配对帧（核对延后约2秒）"):mode)+QStringLiteral(" · %1 ms").arg(m_timeline->timeWindow()*1000,0,'g',4));
        m_viewState->setStyleSheet(m_timeline->followsLatest()&&!m_timeline->isPaused()?
            "color:#218769; font-weight:600;":"color:#b07822; font-weight:600;");
    }
    m_timelineInfo->setText((!serial.connected&&!serial.replay?QStringLiteral("串口未连接。 "):QString())+m_timeline->status());
    if(!serial.error.isEmpty()) m_serialInfo->setText(m_serialInfo->text()+"\n"+serial.error);
    if(m_capture->metadataDrops()) m_serialInfo->setText(m_serialInfo->text()+QStringLiteral(" · 帧头队列丢弃 %1").arg(m_capture->metadataDrops()));
    if(serial.imuCount>0&&!serial.imu.isEmpty()) {
        const auto &imu=serial.imu;
        const QString rateText=serial.replay?QStringLiteral("文件回放，不计算实时频率"):serial.connected?QStringLiteral("%1 Hz").arg(m_imuRate,0,'f',1):QStringLiteral("已断开 / 末次数据");
        const QString sampleTime=imu.contains("mcu_timestamp_us")?imu["mcu_timestamp_us"].toString():QString::number(imu["device_time_us"].toInteger());
        m_imuInfo->setText(QStringLiteral("UTC：%1\n序号：%2 · MCU %3 μs\n加速度 g：%4\n角速度 °/s：%5\n温度：%6\n来源：%7 · %8\n接收状态：%9")
            .arg(utc(imu)).arg(imu["seq"].toInt()).arg(sampleTime).arg(axes(imu["accel_g"].toArray()),axes(imu["gyro_dps"].toArray()))
            .arg(temperatureText(serial))
            .arg(imu["simulated"].toBool()?QStringLiteral("模拟 UTC"):imu["utc_valid"].toBool()?QStringLiteral("外部/未指定"):QStringLiteral("无有效 UTC"),
                 imu["drdy_timestamp_valid"].toBool()?QStringLiteral("DRDY 中断时间"):QStringLiteral("轮询/未提供"))
            .arg(rateText));
        if(imu["protocol_version"].toInt()==4)
            m_imuInfo->setText(m_imuInfo->text()+QStringLiteral("\n原始数据 %1 · 饱和 %2 · 采集链缺口 %3\n%4")
                .arg(imu["data_valid"].toBool()?QStringLiteral("有效"):QStringLiteral("无效"))
                .arg(imu["saturated"].toBool()?QStringLiteral("是"):QStringLiteral("否"))
                .arg(imu["acquisition_gap"].toBool()?QStringLiteral("是"):QStringLiteral("否"))
                .arg(attitudeText(serial)));
    } else m_imuInfo->setText(QStringLiteral("等待 IMU 数据"));
    QStringList channels;
    for(const auto &value:serial.status["channels"].toArray()) {const auto c=value.toObject(); channels<< (c["valid"].toBool()?QStringLiteral("%1：%2 Hz · 高 %3 μs · 占空比 %4 %").arg(c["name"].toString()).arg(c["frequency_hz"].toDouble(),0,'f',2).arg(c["high_us"].toDouble(),0,'f',3).arg(c["duty_percent"].toDouble(),0,'f',2):c["name"].toString()+QStringLiteral("：状态未有效"));}
    m_channelInfo->setText(channels.isEmpty()?(serial.edgeCount?QStringLiteral("已收到逐沿事件；等待 A55A 状态包以显示周期与占空比"):QStringLiteral("等待 A55B 边沿包 / A55A 状态包；旧固件没有逐沿包时不生成事件")):channels.join('\n'));
    // Heavier tables have independent refresh limits; the latest-value labels
    // no longer wait for a 100 ms whole-dashboard refresh.
    if(m_edges->isVisible()&&now-m_lastEdgeViewNs>=100000000LL) {
        m_lastEdgeViewNs=now; updateEdges(serial);
    }
    if(m_eventTable->isVisible()&&now-m_lastEventViewNs>=100000000LL&&m_eventRevision!=m_eventModel->revision()) {
        m_lastEventViewNs=now; m_eventRevision=m_eventModel->revision();
        if(m_followEvents->isChecked()) m_eventTable->scrollToBottom();
        m_eventInfo->setText(QStringLiteral("%1条事件 · %2 · 设备UTC精确显示到μs；无效时间单独标记，完整历史请开始记录。")
            .arg(m_eventModel->rowCount()).arg(m_eventModel->isPaused()?QStringLiteral("已冻结，采集继续"):QStringLiteral("按接收顺序，不抽样")));
    }
    updateFrameInfo();
    if(m_tabs->currentWidget()==m_exposurePage) {updateMidpointDisplays(); updateExposure();}
    }
    m_uiWorkMs=(Protocol::monotonicNs()-workStart)/1e6;
    if(recordingBusy()&&!m_finishingRecording&&now-m_diskCheckNs>=5000000000LL) {
        m_diskCheckNs=now;
        QStorageInfo disk(m_deviceDirectory.isEmpty()?m_recordDirectory:m_deviceDirectory);
        if(disk.isValid()) {
            m_diskFreeBytes=disk.bytesAvailable();
            if(m_diskFreeBytes>=0&&m_diskFreeBytes<256LL*1024*1024)
                stopRecording(QStringLiteral("磁盘剩余空间不足 256 MiB，已安全停止文本采集"));
        }
    }
    if(recordingBusy()&&!m_finishingRecording&&now-m_recordStatusNs>=250000000LL) {
        m_recordStatusNs=now;const auto video=m_capture->recorder().state();
        const auto text=QStringLiteral("文本采集 %1 s · 已记录 %2 帧时间戳 · 缓存 %3 MB · 磁盘剩余 %4 GB · %5")
            .arg((now-m_recordStartNs)/1e9,0,'f',1).arg(video.written).arg(video.queuedBytes/1048576.0,0,'f',1)
            .arg(m_diskFreeBytes>=0?QString::number(m_diskFreeBytes/1073741824.0,'f',1):QStringLiteral("—")).arg(m_recordDirectory);
        m_recordInfo->setText(text);emit recordingChanged(true,false,text);
    }
    if(!serial.recordError.isEmpty()&&serial.recordError!=m_reportedError){m_reportedError=serial.recordError;emit message(serial.recordError);stopRecording(serial.recordError);}
    if(recordingBusy()&&!m_finishingRecording&&!m_issueLog.error().isEmpty())stopRecording(m_issueLog.error());
}
void SyncPanel::updateLatestTimestampDisplays(bool displayCheck) {
    updateLatestTimestampDisplays(m_serial.snapshot(),Protocol::monotonicNs(),displayCheck);
}
void SyncPanel::updateLatestTimestampDisplays(const SerialSnapshot &serial,qint64 now,bool displayCheck) {
    displayCheck=displayCheck||m_timestampDisplayCheck;
    auto shared=m_liveCycleAudit.latestSharedFrame();
    if(m_manualPairSelection)shared=m_displayedPair;
    const auto pa=shared.value("pa15").toObject(),pb=shared.value("pb3").toObject();
    const auto utcUs=pa.value("raw_frame_unix_us").toInteger();
    const auto midpointNs=pa.value("midpoint_unix_ns").toString().toLongLong();
    const bool ready=!pa.isEmpty()&&!pb.isEmpty()&&(displayCheck||
        (m_capture->running()&&serial.connected&&!serial.replay&&
         timestampPairCurrent(shared,m_capture->sessionId(),serial.connectionId,serial.clockEpoch,now,
                              m_manualPairSelection?6000000000LL:3500000000LL)));
    const auto imu=!ready?QJsonObject{}:displayCheck?m_timestampCheckImu:
        m_serial.imuNearestUtc((midpointNs+500)/1000,serial.connectionId,serial.clockEpoch);
    TimestampDisplayRows rows{};
    if(ready) {
        LatestValidFrame frame;Protocol::FrameMetadata f;f.sampleValid=f.frameTimeValid=f.sequenceValid=true;
        f.asciiUnixUs=utcUs;f.sequence=quint32(pa.value("first_frame_seq").toInteger());
        f.captureSession=quint64(pa.value("capture_session").toInteger());f.localIndex=quint64(pa.value("first_receive_index").toInteger());
        frame.observe(f);rows=alignedTimestampRows(frame,imu,QJsonArray{pa,pb},epoch2000());
        m_displayedPair=shared;
        const auto pbMidpointNs=pb.value("midpoint_unix_ns").toString().toLongLong();
        const double skew=(midpointNs-pbMidpointNs)/1000.0;
        QString text=QStringLiteral("%1 #%2 · 约延后2秒核对\n两路曝光中点差：%3 µs（仅参考）\n视频 − 曝光结束 PA15 / PB3：%4 / %5 µs\n视频 − PA15中点：%6 µs\n视频 − PB3中点：%7 µs")
            .arg(m_manualPairSelection?QStringLiteral("选中的已核对帧"):QStringLiteral("最近已完成核对帧")).arg(f.sequence)
            .arg(qAbs(skew),0,'f',3)
            .arg(utcUs-pa.value("fall_unix_us").toInteger()).arg(utcUs-pb.value("fall_unix_us").toInteger())
            .arg(pa.value("frame_minus_midpoint_us").toDouble(),0,'f',3)
            .arg(pb.value("frame_minus_midpoint_us").toDouble(),0,'f',3);
        if(!imu.isEmpty()) {
            const auto imuNs=imu.value("utc_unix_us").toInteger()*1000;
            text+=QStringLiteral("\nIMU #%1（最近 PA15 中点）\nIMU − PA15 / PB3中点：%2 / %3 µs\nIMU − 原始视频：%4 µs")
                .arg(imu.value("seq").toInt()).arg((imuNs-midpointNs)/1000.0,0,'f',3)
                .arg((imuNs-pbMidpointNs)/1000.0,0,'f',3).arg(imu.value("utc_unix_us").toInteger()-utcUs);
        } else {
            rows[1]={QStringLiteral("IMU"),QStringLiteral("待配对")};
            text+=QStringLiteral("\nIMU待配对：")+imuTimestampPending(serial,now);
        }
        text+=QStringLiteral("\n相机标定用曝光中点；IMU保留DRDY原始时间。\n时间差未补偿偏移；不代表绝对同步精度。");
        m_pairedMetrics->setText(text);
        m_latestTimes[1]->setToolTip(imu.isEmpty()?imuTimestampPending(serial,now):
            QStringLiteral("取PA15曝光中点±2 ms内、两侧样本均到齐后的最近IMU；保留IMU原始UTC，不修改采样时间。"));
        m_timeline->setSelectedPair(shared);
    } else {
        m_pairedMetrics->setText(QStringLiteral("等待相机与曝光配对\n需要同一视频帧、两路完整曝光周期及同次连接的有效UTC。\n最近结果约延后2秒；IMU独立配对，不阻挡相机时间显示。"));
        m_latestTimes[1]->setToolTip({});
        m_timeline->setSelectedPair({});
    }
    for(int i=0;i<8;++i) {
        const bool visible=!rows[i].utc.isEmpty();m_latestTimes[i]->setText(rows[i].utc);m_latestTimeNames[i]->setText(rows[i].label);
        m_latestTimes[i]->setVisible(visible);m_latestTimeNames[i]->setVisible(visible);
    }
    m_latestTimestampBox->show();
}
QJsonObject SyncPanel::verificationTransport(const SerialSnapshot &serial) const {
    const auto camera=m_capture->health(),audit=m_liveCycleAudit.summary();
    const auto channels=audit.value("channels").toArray();
    QJsonObject result{{"metadata_dropped",camera.value("metadata_queue_dropped")},{"serial_crc",qint64(serial.badCrc)},
        {"serial_edge_gaps",qint64(serial.edgeGaps)},{"serial_edge_duplicates",qint64(serial.edgeDuplicates)},
        {"serial_imu_gaps",qint64(serial.imuGaps)},{"serial_imu_duplicates",qint64(serial.imuDuplicates)},
        {"driver_overruns",qint64(serial.driverOverruns)},{"serial_edge_queue_dropped",qint64(serial.exposureEdgesDropped)},
        {"driver_framing_errors",qint64(serial.driverFramingErrors)},{"driver_parity_errors",qint64(serial.driverParityErrors)},
        {"driver_break_events",qint64(serial.driverBreaks)},
        {"cycle_queue_dropped",audit.value("queue_drops")},{"cycle_row_dropped",audit.value("row_drops")},
        {"device_time_jumps",qint64(m_deviceTimeJumps)},{"firmware_report_drops",serial.status.value("report_drops")}};
    const auto diagnostic=serial.status.value("diagnostics").toObject();
    for(const auto &name:QStringList{"dma_errors","dma_stalls","dma_discarded_bytes","imu_spi_errors"})
        if(diagnostic.contains(name))result["firmware_"+name]=diagnostic.value(name);
    for(int ch=0;ch<2;++ch) {
        result[QStringLiteral("invalid_edges_%1").arg(ch)]=channels[ch].toObject().value("invalid_edge_transitions");
        const auto field=QStringLiteral("same_level_irqs%1").arg(ch);
        if(diagnostic.contains(field))result["capture_"+field]=diagnostic.value(field);
    }
    for(const auto &edge:serial.edges) {
        const auto ch=edge.value("channel").toInt();
        for(const auto &key:{QStringLiteral("uart_dropped"),QStringLiteral("capture_overruns")})
            result[key+QString::number(ch)]=qMax(result.value(key+QString::number(ch)).toInteger(),edge.value(key).toInteger());
    }
    return result;
}
void SyncPanel::toggleVerification() {
    const bool ending=m_verification.active();
    if(!m_verification.settling())poll();
    const auto now=Protocol::monotonicNs();const auto serial=m_serial.snapshot();
    if(ending) {
        if(m_verification.active()) {
            m_verification.counterReadout(frameCounterReadout(serial,now));
            m_verification.transport(verificationTransport(serial),now);m_verification.end(now);m_exportWhenSettled=true;
        }
    } else if(!m_verification.settling()) {
        if(!m_capture->running()||!serial.connected||serial.replay||!serial.imu.value("utc_valid").toBool()||
           now-serial.lastReceiveNs>1000000000LL||now-m_capture->lastReceiveNs()>1000000000LL||!m_midpointConfirmed->isChecked()) {
            emit message(QStringLiteral("请先一键启动，确认视频与串口时间有效后开始对应验证；不必等待曝光信号已经正常配对。"));return;
        }
        m_verification.begin(now,m_capture->sessionId(),serial.connectionId,quint32(serial.imu.value("epoch").toInteger()),verificationTransport(serial));
        m_verification.counterReadout(frameCounterReadout(serial,now));
        std::array<qint64,2> timeouts{};const auto periods=m_liveCycleAudit.latestCompleteCycles();
        for(int ch=0;ch<2;++ch)timeouts[ch]=qMax(1000000000LL,qint64(periods[ch].toObject().value("period_us").toDouble()*3000));
        m_verification.setExposureTimeouts(timeouts);
        m_verificationImu={};m_verificationReceiveEvidence={};m_receiveEvidenceFrozen=false;
        m_exportWhenSettled=false;m_manualPairSelection=false;m_timelineDomain->setCurrentIndex(0);m_timeline->focusSelectedPair();
        emit message(QStringLiteral("已开始视频与曝光对应验证：每周期一帧、每帧有双路曝光；缺帧和边沿异常单独记录。"));
    }
    updateVerification(serial,now);
}
void SyncPanel::updateVerification(const SerialSnapshot &serial,qint64 now) {
    if(m_timestampDisplayCheck)now=m_liveCycleAudit.latestSharedFrame().value("pa15").toObject().value("frame_host_ns").toInteger();
    if(!m_timestampDisplayCheck&&(m_verification.active()||m_verification.settling())) {
        const auto current=m_verification.summary(now);
        if(!m_capture->running()||!serial.connected||serial.replay||
           current.value("capture_session").toInteger()!=qint64(m_capture->sessionId())||
           current.value("serial_connection_id").toInteger()!=qint64(serial.connectionId)||
           current.value("serial_epoch").toInteger()!=serial.imu.value("epoch").toInteger())
            m_verification.interrupt(now,QStringLiteral("连接或设备时钟发生变化"));
        else if(now-m_capture->lastReceiveNs()>1000000000LL||now-serial.lastReceiveNs>1000000000LL||
            !serial.imu.value("utc_valid").toBool())m_verification.interrupt(now,QStringLiteral("视频/串口超过1秒未更新或UTC无效"));
        else m_verification.transport(verificationTransport(serial),now);
    }
    const bool wasSettling=m_verification.settling();m_verification.advance(now);
    m_verification.faults(serial.receiveFaults,serial.driverFaults);
    const auto report=m_verification.summary(now);const auto state=report.value("state").toString();
    const auto transport=report.value("transport_delta").toObject();
    const auto missingEdges=transport.value("serial_edge_gaps").toInteger();
    if(m_verification.started()&&!m_receiveEvidenceFrozen) {
        const auto select=[&](const QJsonArray &events) {
            QJsonArray result;const auto first=report.value("started_host_ns").toInteger(),last=report.value("ended_host_ns").toInteger();
            for(const auto &event:events){const auto host=event.toObject().value("host_mono_ns").toInteger();if(host>=first&&(!last||host<=last))result.append(event);}
            return result;
        };
        m_verificationReceiveEvidence={{"port",serial.port},{"baud",serial.baud},{"format","8N1"},
            {"serial_connection_id",qint64(serial.connectionId)},{"decoder_faults",select(serial.receiveFaults)},
            {"windows_uart_errors",select(serial.driverFaults)},
            {"retention_note","Last 32 decoder faults and last 16 UART error events; filtered to verification host-time segment"},
            {"interpretation","An exposure-record gap does not prove a missing physical exposure or a missing video frame"}};
        if(report.value("completed").toBool())m_receiveEvidenceFrozen=true;
    }
    QString text,color;
    if(state=="pass"){text=QStringLiteral("已结算视频帧与曝光周期一一对应");color="#218769";}
    else if(state=="video_error"){text=QStringLiteral("视频接收/时间戳异常：缺帧、坏帧或帧号异常");color="#c7473a";}
    else if(state=="exposure_error"){
        text=missingEdges>0?QStringLiteral("曝光边沿报文缺失 %1 条 · 请核查串口接收").arg(missingEdges):QStringLiteral("曝光信号接收异常：停更、序列异常或溢出");
        color="#c7473a";
    }
    else if(state=="correspondence_error"){text=QStringLiteral("视频帧与曝光周期未一一对应");color="#c7473a";}
    else if(state=="link_error"){text=QStringLiteral("采集链路异常，无法确认完整对应");color="#b07822";}
    else if(state=="interrupted"){text=QStringLiteral("验证中断 · ")+report.value("interrupt_reason").toString();color="#b07822";}
    else if(state=="settling"){text=QStringLiteral("正在结算最后约2秒数据");color="#6e7d90";}
    else {text=m_verification.started()?QStringLiteral("等待本段视频与曝光完整核对"):QStringLiteral("待验证 · 请点击开始对应验证");color="#6e7d90";}
    if(report.value("completed").toBool()&&state!="interrupted")text=QStringLiteral("本段已结束 · ")+text;
    m_verificationAuditConclusion=text;
    if(m_verification.active()&&report.value("data_error").toBool()&&
       report.value("live_reception").toObject().value("normal").toBool()) {
        text=QStringLiteral("实时接收与配对正常（已恢复）· 历史异常见下方记录");color="#218769";
    }
    m_verificationState->setText(text);m_verificationState->setStyleSheet(QStringLiteral("font-size:19px;font-weight:600;color:%1;").arg(color));
    const auto video=report.value("video").toObject();const auto channels=report.value("channels").toArray();
    QStringList history;
    if(m_verification.started()) {
        history.append(QStringLiteral("本段历史：边沿报文缺失 %1 条 · CRC失败候选 %2 次 · 视频缺帧 %3 · 曝光记录不足 %4 帧")
            .arg(missingEdges).arg(transport.value("serial_crc").toInteger()).arg(video.value("sequence_missing").toInteger())
            .arg(report.value("video_without_exposure").toInteger()));
        const auto events=report.value("fault_history").toArray();
        if(!events.isEmpty())history.append(QStringLiteral("最近异常（界面最多4条，详细记录见导出）："));
        for(qsizetype i=qMax(qsizetype(0),events.size()-4);i<events.size();++i) {
            const auto event=events[i].toObject();QString details;
            if(event.value("kind")=="sequence_gap") {
                const bool edge=event.value("record_kind")=="edge";
                const QString channel=edge?(event.value("channel").toInt()==0?"PA15":"PB3"):"IMU";
                details=QStringLiteral("%1 缺少 %2 条，序号 %3～%4").arg(channel).arg(event.value("sequence_gap").toInt())
                    .arg(event.value("missing_first_seq").toInt()).arg(event.value("missing_last_seq").toInt());
            } else if(event.value("kind")=="crc_candidate_failed")details=QStringLiteral("报文 CRC 候选校验失败，原始字节已留存");
            else if(event.value("kind")=="driver_error")details=QStringLiteral("串口驱动错误，标志 %1").arg(event.value("flags").toInteger());
            else details=event.value("kind").toString();
            history.append(QStringLiteral("本段 +%1 秒：%2").arg(event.value("seconds_since_start").toDouble(),0,'f',3).arg(details));
        }
    }
    m_verificationHistory->setText(history.join('\n'));
    const bool lossKnown=video.value("unique_sequence_frames").toInteger()>1&&video.value("without_sequence").toInteger()==0&&video.value("backwards_or_resets").toInteger()==0;
    const auto loss=lossKnown?QStringLiteral("%1%（帧号推算）").arg(video.value("loss_percent").toDouble(),0,'f',5):QStringLiteral("未知／样本不足");
    m_verificationMetrics->setText(QStringLiteral("视频：缺帧 %1 · 重复 %2 · 坏帧 %3 · 丢帧率 %4；曝光记录不足、暂不能核对 %5 帧 · 无效时间戳 %6")
        .arg(video.value("sequence_missing").toInteger()).arg(video.value("duplicates").toInteger()).arg(report.value("bad_video_frames").toInteger())
        .arg(loss).arg(report.value("video_without_exposure").toInteger()).arg(report.value("invalid_video_utc").toInteger()));
    QStringList cycleCounts;
    for(int ch=0;ch<2;++ch) {
        const auto c=channels[ch].toObject();
        cycleCounts.append(QStringLiteral("%1：↑%2 / ↓%3 · 一帧周期%4 / 无视频%5 / 多视频%6 · 曝光记录不足%7%8")
            .arg(ch==0?QStringLiteral("PA15"):QStringLiteral("PB3")).arg(c.value("rising_edges").toInteger()).arg(c.value("falling_edges").toInteger())
            .arg(c.value("one_frame").toInteger()).arg(c.value("no_frame").toInteger()).arg(c.value("multiple_frames").toInteger())
            .arg(c.value("video_without_exposure").toInteger()).arg(c.value("signal_timeout").toBool()?QStringLiteral(" · 信号停更"):QString()));
    }
    m_verificationCounts->setText(QStringLiteral("验证期间实际接收 %1 帧 · 双路同帧匹配 %2 帧 · 已结算覆盖 %3 帧 · 待结算 %4 帧 · 首尾边界 %5 帧 · 无法核对 %7 帧\n%6\n按同源原始UTC逐周期核对，预留约2秒迟到数据；首尾不完整周期单列，两路曝光中点差仅作参考。")
        .arg(video.value("received").toInteger()).arg(report.value("paired_frames").toInteger()).arg(report.value("covered_video_frames").toInteger())
        .arg(report.value("pending_video_frames").toInteger()).arg(report.value("boundary_video_frames").toInteger()).arg(cycleCounts.join(QStringLiteral("；"))).arg(report.value("unverifiable_video_frames").toInteger()));
    m_verificationCounts->setText(m_verificationCounts->text()+QStringLiteral("\n接收诊断：CRC失败候选 %1 次 · 边沿序号缺失 %2 条 · 帧格式错误 %3 / 校验错误 %4 / Break %5；曝光记录不足不等于视频丢帧。")
        .arg(transport.value("serial_crc").toInteger()).arg(missingEdges).arg(transport.value("driver_framing_errors").toInteger())
        .arg(transport.value("driver_parity_errors").toInteger()).arg(transport.value("driver_break_events").toInteger()));
    if(m_timestampDisplayCheck)m_verificationCounts->setText(QStringLiteral("合成界面检查，非硬件测试 · ")+m_verificationCounts->text());
    const auto duration=[](double seconds){const auto n=qint64(seconds);return QStringLiteral("%1:%2:%3").arg(n/3600,2,10,QChar('0')).arg(n/60%60,2,10,QChar('0')).arg(n%60,2,10,QChar('0'));};
    m_verificationClock->setText(QStringLiteral("本段验证时长 %1 · 本次开流时长 %2").arg(duration(report.value("elapsed_seconds").toDouble()),duration(m_capture->elapsed()/1000.0)));
    m_verifyButton->setEnabled(!m_verification.settling());m_verifyButton->setText(m_verification.active()?QStringLiteral("结束并导出"):QStringLiteral("开始对应验证"));
    m_verifyExport->setEnabled(report.value("completed").toBool());
    const auto pa=report.value("latest_pair").toObject().value("pa15").toObject();
    if(!pa.isEmpty()) {
        const auto imu=m_timestampDisplayCheck?m_timestampCheckImu:m_serial.imuNearestUtc(pa.value("raw_frame_unix_us").toInteger(),serial.connectionId,quint32(pa.value("serial_epoch").toInteger()));
        if(!imu.isEmpty()) {
            m_verificationImu=imu;m_verificationImu["paired_receive_index"]=pa.value("first_receive_index");m_verificationImu["capture_session"]=pa.value("capture_session");
        } else if(m_verificationImu.value("paired_receive_index")!=pa.value("first_receive_index"))m_verificationImu={};
    }
    if(wasSettling&&!m_verification.settling()&&m_exportWhenSettled){m_exportWhenSettled=false;QTimer::singleShot(0,this,&SyncPanel::exportVerification);}
}
void SyncPanel::exportVerification() {
    auto report=m_verification.summary(Protocol::monotonicNs());
    if(!report.value("completed").toBool())return;
    report["application_version"]=QCoreApplication::applicationVersion();report["nearest_imu_for_latest_pair"]=m_verificationImu;
    report["verification_conclusion"]=m_verificationAuditConclusion;
    report["live_reception_conclusion"]=m_verificationState->text();
    report["receive_diagnostics"]=m_verificationReceiveEvidence;
    if(report.value("capture_session").toInteger()==qint64(m_capture->sessionId()))
        report["video_receive_diagnostics"]=textOnlyVideoDiagnostics(m_capture->receiveDiagnostics(report.value("started_host_ns").toInteger(),report.value("ended_host_ns").toInteger()));
    else report["video_receive_diagnostics"]=QJsonObject{{"available",false},{"reason","Capture session has changed"}};
    const auto defaultDirectory=m_recordBaseDirectory.isEmpty()?QCoreApplication::applicationDirPath():m_recordBaseDirectory;
    const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("保存视频与曝光对应验证结果"),QDir(defaultDirectory).filePath(
        QStringLiteral("SyncVerification_%1.json").arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"))),"JSON (*.json)");
    if(path.isEmpty())return;
    report["exported_at_utc"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QString error;
    const bool saved=writeSyncVerificationReport(path,report,&error);
    emit message(saved?QStringLiteral("同步验证JSON与HTML报告已保存：")+path:QStringLiteral("同步验证报告保存失败：")+error);

}
void SyncPanel::exportReceiveDiagnostics() {
    if(!m_serial.snapshot().bytes){emit message(QStringLiteral("当前连接尚未收到串口数据，暂无接收诊断可导出。"));return;}
    const auto directory=m_recordBaseDirectory.isEmpty()?QCoreApplication::applicationDirPath():m_recordBaseDirectory;
    const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("导出串口接收诊断"),QDir(directory).filePath(
        QStringLiteral("ReceiveDiagnostics_%1.json").arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"))),"JSON (*.json)");
    if(path.isEmpty())return;
    // The save dialog runs a nested event loop. Snapshot both streams after
    // it closes, rather than comparing old serial totals with newer video.
    const auto serial=m_serial.snapshot();
    auto counters=comparisonCurrent(serial)?m_videoFirst.summary():QJsonObject{{"ready",false}};
    counters["definition"]="Exposure cycles use the first complete video's UTC when the clock is shared, using consecutive rise/fall/next-rise edges; host-arrival counts are used when frame UTC is unavailable";
    const QJsonObject report{{"schema",1},{"application_version",QCoreApplication::applicationVersion()},
        {"exported_at_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"source",serial.replay?"file_replay":"serial_live"},{"port",serial.port},{"baud",serial.baud},{"format","8N1"},
        {"serial_connection_id",qint64(serial.connectionId)},{"received_bytes",qint64(serial.bytes)},
        {"imu_received",qint64(serial.imuCount)},{"imu_sequence_missing",qint64(serial.imuGaps)},
        {"attitude_received",qint64(serial.attitudeCount)},{"attitude_sequence_missing",qint64(serial.attitudeGaps)},
        {"imu_info_received",qint64(serial.infoCount)},{"imu_info_sequence_missing",qint64(serial.infoGaps)},
        {"attitude_duplicates",qint64(serial.attitudeDuplicates)},{"imu_info_duplicates",qint64(serial.infoDuplicates)},
        {"edge_received",qint64(serial.edgeCount)},{"edge_sequence_missing",qint64(serial.edgeGaps)},
        {"crc_candidate_failures",qint64(serial.badCrc)},{"skipped_bytes",qint64(serial.skipped)},
        {"driver_overruns",qint64(serial.driverOverruns)},{"driver_framing_errors",qint64(serial.driverFramingErrors)},
        {"driver_parity_errors",qint64(serial.driverParityErrors)},{"driver_break_events",qint64(serial.driverBreaks)},
        {"decoder_faults",serial.receiveFaults},{"windows_uart_errors",serial.driverFaults},
        {"latest_firmware_status",serial.status},{"latest_imu",serial.imu},
        {"latest_attitude",serial.attitude},{"latest_imu_info",serial.imuInfo},
        {"raw_counter_readout_at_export",frameCounterReadout(serial,Protocol::monotonicNs())},
        {"retention_note","Most recent 32 decoder faults and 16 UART error events for this connection. CRC candidate failures are not a lost-packet count."},
        {"frame_counters",counters},{"video_stream_totals",m_capture->health()},
        {"serial_connection_edge_totals",QJsonObject{{"pa15_rising",qint64(serial.risingCount[0])},{"pa15_falling",qint64(serial.fallingCount[0])},
            {"pb3_rising",qint64(serial.risingCount[1])},{"pb3_falling",qint64(serial.fallingCount[1])}}},
        {"frame_imu_groups",m_frameImu.summary()},{"latest_frame_imu_group",m_latestFrameImu},
        {"verification_fault_history",m_verification.summary(Protocol::monotonicNs()).value("fault_history")},
        {"transport_totals",verificationTransport(serial)},{"video_receive_diagnostics",textOnlyVideoDiagnostics(m_capture->receiveDiagnostics())}};
    auto output=report;QJsonArray edges;for(const auto &edge:serial.edges)edges.append(edge);output["latest_edges"]=edges;
    QSaveFile file(path);const auto bytes=QJsonDocument(output).toJson();
    const bool saved=file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
    emit message(saved?QStringLiteral("串口接收诊断已保存：")+path:QStringLiteral("串口接收诊断保存失败：")+file.errorString());
}
void SyncPanel::collectCycleResults() {
    QByteArray bytes;
    for(const auto &row:m_cycleAudit.takeRows())
        if(recordingBusy()&&!m_finishingRecording) bytes+=QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n';
    if(!bytes.isEmpty()&&m_cycleLog.isOpen()&&m_cycleLog.write(bytes)!=bytes.size())
        m_exposureRecordError=QStringLiteral("周期对应核对日志写入失败");
}
void SyncPanel::collectFrameImu(qint64 now,bool force) {
    m_frameImu.advance(now,force);
    for(const auto &group:m_frameImu.takeGroups()) {m_latestFrameImu=group;emit frameImuReady(group);}
    if(!recordingBusy()||m_finishingRecording)return;
    m_recordFrameImu.advance(now,force);
    QByteArray rows;
    for(const auto &group:m_recordFrameImu.takeGroups())rows+=QJsonDocument(group).toJson(QJsonDocument::Compact)+'\n';
    if(!rows.isEmpty()&&m_frameImuLog.isOpen()&&m_frameImuLog.write(rows)!=rows.size())
        m_exposureRecordError=QStringLiteral("视频–IMU 分组文件写入失败");
}
void SyncPanel::updateFrameImuDisplay() {
    const auto summary=m_frameImu.summary();
    const auto state=m_latestFrameImu.value("status").toString();
    const QString stateText=state.isEmpty()?QStringLiteral("等待数据"):state=="boundary"?QStringLiteral("首帧边界"):
        m_latestFrameImu.value("complete").toBool()?QStringLiteral("完整"):
        m_latestFrameImu.value("data_complete").toBool()?QStringLiteral("数据齐全，公共时钟待确认"):QStringLiteral("数据不完整，详见接收诊断");
    m_frameImuInfo->setText(QStringLiteral("视频–IMU 分组：已关联 %1 组 · 数据完整 %2 组 · 等待 %3 帧 · 最新帧 #%4 / %5 个 IMU 样本 · %6")
        .arg(summary.value("groups").toInteger()).arg(summary.value("data_complete_groups").toInteger())
        .arg(summary.value("pending_frames").toInteger()).arg(m_latestFrameImu.value("frame").toObject().value("device_frame_seq").toInteger())
        .arg(m_latestFrameImu.value("sample_count").toInt()).arg(stateText));
}
void SyncPanel::updateComparison(const SerialSnapshot &serial,const QVector<Protocol::FrameMetadata> &frames,const QVector<QJsonObject> &edges) {
    const auto camera=m_capture->running()?m_capture->sessionId():0;
    const auto connection=serial.connected&&!serial.replay?serial.connectionId:0;
    m_videoFirst.context(camera,connection,serial.clockEpoch,serial.clockEpochStartedNs,m_midpointConfirmed->isChecked(),epoch2000());
    for(const auto &frame:frames)m_videoFirst.frame(frame);
    for(const auto &edge:edges)m_videoFirst.edge(edge);
    m_videoFirst.discardFrameHistoryBefore(serial.lastReceiveNs);
}
bool SyncPanel::comparisonCurrent(const SerialSnapshot &serial) const {
    return m_capture->running()&&serial.connected&&!serial.replay&&m_videoFirst.ready()&&
        m_videoFirst.matches(m_capture->sessionId(),serial.connectionId,serial.clockEpoch);
}
QJsonObject SyncPanel::frameCounterReadout(const SerialSnapshot &serial,qint64 now) const {
    const bool haveFrame=m_counterFrame.receivedNs>0&&(m_timestampDisplayCheck||
        (m_capture->running()&&m_counterFrame.captureSession==m_capture->sessionId()));
    const bool sequenceValid=haveFrame&&m_counterFrame.sequenceValid;
    const qint64 statusNs=serial.status.value("host_mono_ns").toInteger();
    const auto age=[now](qint64 received)->QJsonValue {
        return received>0&&received<=now?QJsonValue((now-received)/1e6):QJsonValue();
    };
    const auto videoAge=haveFrame?age(m_counterFrame.receivedNs):QJsonValue();
    const auto statusAge=age(statusNs);
    const bool videoFresh=haveFrame&&videoAge.isDouble()&&videoAge.toDouble()<=1000;
    const bool statusFresh=serial.connected&&!serial.replay&&statusAge.isDouble()&&statusAge.toDouble()<=1000;
    auto exposureAtReadout=m_captureExposure;
    if(serial.connected&&!serial.replay)
        exposureAtReadout.observe(serial.status,serial.connectionId,!m_timestampDisplayCheck&&m_capture->count()==0);
    const auto captureCounts=exposureAtReadout.json();
    const bool captureCountScope=!m_cameraExposureBlocked&&serial.connected&&!serial.replay&&
        (m_timestampDisplayCheck||m_capture->running())&&
        captureCounts.value("capture_session").toInteger()==qint64(m_timestampDisplayCheck?m_counterFrame.captureSession:m_capture->sessionId())&&
        captureCounts.value("serial_connection_id").toInteger()==qint64(serial.connectionId);
    const auto scopedCounts=captureCounts.value("counts").toArray();
    QJsonArray exposures{captureCountScope?scopedCounts[0]:QJsonValue(),captureCountScope?scopedCounts[1]:QJsonValue()};
    QJsonArray cycles,differences,rawDifferences;
    const auto channels=serial.status.value("channels").toArray();
    for(int ch=0;ch<2;++ch) {
        const auto count=channels.at(ch).toObject().value("cycles");
        const bool valid=!serial.replay&&count.isDouble()&&count.toInteger(-1)>=0;
        cycles.append(valid?count:QJsonValue());
        rawDifferences.append(valid&&sequenceValid?QJsonValue(qint64(m_counterFrame.sequence)-count.toInteger()):QJsonValue());
        differences.append(valid&&sequenceValid&&exposures[ch].isDouble()?QJsonValue(qint64(m_counterFrame.sequence)-exposures[ch].toInteger()):QJsonValue());
    }
    const auto shared=m_liveCycleAudit.latestSharedFrame();
    const auto pa=shared.value("pa15").toObject();
    QString pairState;
    if(!serial.connected||serial.replay||(!m_timestampDisplayCheck&&!m_capture->running()))pairState="disconnected";
    else if(!m_midpointConfirmed->isChecked())pairState="clock_unconfirmed";
    else if(pa.isEmpty()||pa.value("capture_session").toInteger()!=qint64(m_timestampDisplayCheck?m_counterFrame.captureSession:m_capture->sessionId())||
        pa.value("serial_connection_id").toInteger()!=qint64(serial.connectionId)||
        pa.value("serial_epoch").toInteger()!=serial.clockEpoch)pairState="waiting";
    else {
        const auto pairAge=age(pa.value("frame_host_ns").toInteger());
        pairState=videoFresh&&pairAge.isDouble()&&pairAge.toDouble()<=3500?"paired":"stale";
    }
    const bool liveCapture=m_timestampDisplayCheck||m_capture->running();
    return {{"observed_host_mono_ns",now},
        {"capture_session",qint64(m_timestampDisplayCheck?m_counterFrame.captureSession:m_capture->sessionId())},
        {"serial_connection_id",qint64(serial.connectionId)},{"serial_epoch",qint64(serial.clockEpoch)},
        {"video_received_host_mono_ns",haveFrame?QJsonValue(m_counterFrame.receivedNs):QJsonValue()},
        {"status_received_host_mono_ns",statusNs>0?QJsonValue(statusNs):QJsonValue()},
        {"video_sequence",sequenceValid?QJsonValue(qint64(m_counterFrame.sequence)):QJsonValue()},
        {"pc_received_frames",haveFrame?QJsonValue(qint64(m_counterFrame.localIndex)):(liveCapture?QJsonValue(0):QJsonValue())},
        {"pa15_exposure_frames",exposures.at(0)},{"pb3_exposure_frames",exposures.at(1)},
        {"pa15_device_cycles",cycles.at(0)},{"pb3_device_cycles",cycles.at(1)},
        {"capture_exposure_baseline",captureCounts},
        {"pc_count_scope","Current capture-session callback count through the displayed video sample; resets on stream open; includes duplicate, invalid and unnumbered samples; independent of serial connection and verification segment"},
        {"exposure_count_scope","Current camera-open status-counter increments with documented first abnormal startup cycle exclusion (period outside 0.25 to 4 configured frame periods); camera disconnect clears display; baseline, unfiltered counts and raw GD32 counters stored separately. Not aligned by a fitted offset."},
        {"video_receive_age_ms",videoAge},{"status_receive_age_ms",statusAge},
        {"video_fresh",videoFresh},{"status_fresh",statusFresh},{"device_cycles",cycles},
        {"raw_sequence_minus_cycles",rawDifferences},{"sequence_minus_capture_exposures",differences},{"raw_difference_is_frame_loss",false},
        {"pair_state",pairState},{"latest_shared_pair",pairState=="paired"?shared:QJsonObject{}},
        {"age_definition","Time since host received this record, excluding device sampling and transport latency"},
        {"pair_method","Original frame UTC in [rise,next-rise), conditional on shared clock; about 2s arrival grace"},
        {"physical_exposure_event_mapping_verified",false}};
}
void SyncPanel::updateFrameCounters(const SerialSnapshot &serial,qint64 now) {
    if(now-m_lastFrameCounterNs<100000000LL) return;
    m_lastFrameCounterNs=now;
    const auto readout=frameCounterReadout(serial,now);
    const auto ageText=[](const QJsonValue &value) {
        return value.isDouble()?QString::number(value.toDouble(),'f',1)+QStringLiteral(" ms"):QStringLiteral("—");
    };
    const auto set=[&](int index,const QString &value,const QString &caption,const QString &color) {
        if(m_frameCounterValue[index]->text()!=value) m_frameCounterValue[index]->setText(value);
        const auto style=QStringLiteral("font-size:26px;font-weight:600;color:%1;").arg(color);
        if(m_frameCounterValue[index]->styleSheet()!=style) m_frameCounterValue[index]->setStyleSheet(style);
        if(m_frameCounterCaption[index]->text()!=caption) m_frameCounterCaption[index]->setText(caption);
    };
    // 直接使用本次采集收到的元数据；不受串口、UTC、解码或逐帧匹配是否就绪影响。
    const bool haveFrame=readout.value("video_receive_age_ms").isDouble();
    const bool sequenceValid=readout.value("video_sequence").isDouble();
    const bool videoFresh=readout.value("video_fresh").toBool();
    QString videoState=QStringLiteral("APP0 原始值 · 左右共用");
    if(!haveFrame) videoState=QStringLiteral("等待视频流");
    else if(!sequenceValid) videoState=QStringLiteral("当前帧无有效 APP0 帧号");
    else if(!videoFresh) videoState=QStringLiteral("数据未更新 · 最后值");
    else if(!m_counterFrame.sampleValid) videoState=QStringLiteral("APP0 原始值 · 帧结构异常");
    set(0,sequenceValid?QString::number(m_counterFrame.sequence):QStringLiteral("—"),
        QStringLiteral("组合视频帧序号\n%1\n收包距今 %2").arg(videoState,ageText(readout.value("video_receive_age_ms"))),
        !sequenceValid||!videoFresh?"#8a99a8":(m_counterFrame.sampleValid?"#22303f":"#b35326"));

    const auto received=readout.value("pc_received_frames");
    set(1,received.isDouble()?QString::number(received.toInteger()):QStringLiteral("—"),
        QStringLiteral("PC实际接收视频帧数\n本次开流累计 · 含坏帧/重复\n收包距今 %1").arg(ageText(readout.value("video_receive_age_ms"))),
        videoFresh?"#22303f":"#8a99a8");
    const bool serialFresh=readout.value("status_fresh").toBool();
    for(int ch=0;ch<2;++ch) {
        const auto cycles=readout.value(ch==0?"pa15_exposure_frames":"pb3_exposure_frames");
        const bool haveCycles=cycles.isDouble()&&cycles.toInteger(-1)>=0;
        QString state=QStringLiteral("本次开流累计（完整周期）");
        if(serial.replay) state=QStringLiteral("串口回放 · 不作实时对比");
        else if(m_cameraExposureBlocked||(!m_timestampDisplayCheck&&!m_capture->running()))state=QStringLiteral("相机已断开 · 已清空");
        else if(!haveCycles) state=readout.value("capture_exposure_baseline").toObject().value("device_counter_reset").toBool()?
            QStringLiteral("设备计数复位 · 请重新开流"):QStringLiteral("等待本次开流状态基准");
        else if(readout.value("capture_exposure_baseline").toObject().value("baseline_after_stream_start").toBool())
            state=QStringLiteral("本次开流累计 · 基准晚于开流");
        else if(!serial.connected) state=QStringLiteral("串口已断开 · 最后值");
        else if(!serialFresh) state=QStringLiteral("状态包未更新 · 最后值");
        set(ch+2,haveCycles?QString::number(cycles.toInteger()):QStringLiteral("—"),
            QStringLiteral("%1 · GD32曝光帧数\n%2\n状态包收包距今 %3").arg(ch==0?QStringLiteral("PA15"):QStringLiteral("PB3"),state,ageText(readout.value("status_receive_age_ms"))),
            haveCycles&&serialFresh?"#22303f":"#8a99a8");
        const auto baseline=readout.value("capture_exposure_baseline").toObject();
        const auto excluded=baseline.value("startup_excluded_cycles").toArray()[ch].toInteger();
        m_frameCounterValue[ch+2]->setToolTip(excluded?
            QStringLiteral("本次开流原始增量 %1，剔除首次启动异常周期 %2；原始状态与排除依据保存在报告。")
                .arg(baseline.value("unfiltered_counts").toArray()[ch].toInteger()).arg(excluded):QString());
    }
    const auto differences=readout.value("sequence_minus_capture_exposures").toArray();
    const auto signedCount=[](const QJsonValue &value) {
        if(!value.isDouble())return QStringLiteral("—");
        const auto number=value.toInteger();
        return (number>0?QStringLiteral("+"):QString())+QString::number(number);
    };
    QString pairText;
    const auto pairState=readout.value("pair_state").toString();
    if(pairState=="paired") {
        const auto pair=readout.value("latest_shared_pair").toObject();
        const auto pa=pair.value("pa15").toObject(),pb=pair.value("pb3").toObject();
        pairText=QStringLiteral("最近同帧核对：视频 #%1 ↔ PA15 核对周期 #%2 / PB3 核对周期 #%3 · 各周期1帧（按设备UTC，约延后2秒）")
            .arg(pa.value("first_frame_seq").toInteger()).arg(pa.value("cycle_index").toInteger()).arg(pb.value("cycle_index").toInteger());
    } else if(pairState=="clock_unconfirmed")pairText=QStringLiteral("同帧核对：尚未确认同源时钟与曝光信号含义");
    else if(pairState=="disconnected")pairText=QStringLiteral("同帧核对：等待相机与实时串口连接");
    else if(pairState=="stale")pairText=QStringLiteral("同帧核对：最近结果已停更，等待新的完整周期");
    else pairText=QStringLiteral("同帧核对：等待两路完整周期及有效帧时间戳，约延后2秒");
    const auto comparison=QStringLiteral("本次开流读数差（视频序号 − 曝光增量）：PA15 %1 / PB3 %2；非同刻读数，差值不是丢帧数。GD32原始累计与基准另存报告。\n%3")
        .arg(signedCount(differences.at(0)),signedCount(differences.at(1)),pairText);
    if(m_frameCounterComparison->text()!=comparison)m_frameCounterComparison->setText(comparison);
}
void SyncPanel::updateStreamStatistics(const SerialSnapshot &serial,qint64 now) {
    const bool fixture=m_timestampDisplayCheck;
    auto camera=m_capture->health();
    const auto scope=QStringLiteral("本次开流");
    const auto audit=m_liveCycleAudit.summary();const auto channels=audit.value("channels").toArray();
    if(fixture)camera={{"received",12},{"valid_samples",12},{"invalid_samples",0},{"unique_sequence_frames",12},
        {"sequence_span_inferred",12},{"sequence_missing",0},{"duplicates",0},{"backwards_or_resets",0},
        {"without_sequence",0},{"loss_percent",0.0},{"last_sequence",84}};
    const bool lossAvailable=camera.value("unique_sequence_frames").toInteger()>1&&camera.value("without_sequence").toInteger()==0&&camera.value("backwards_or_resets").toInteger()==0;
    const auto frameLoss=lossAvailable?QStringLiteral("%1%（设备帧号推算）").arg(camera.value("loss_percent").toDouble(),0,'f',5):QStringLiteral("未知／样本不足");
    const bool videoFresh=fixture||(m_capture->running()&&m_capture->lastReceiveNs()>0&&now-m_capture->lastReceiveNs()<=1000000000LL);
    const auto liveFps=[&](double fps){return fixture?QStringLiteral("60.00"):(videoFresh&&m_rateReady?QString::number(fps,'f',2):QStringLiteral("待统计"));};
    QStringList counterLines{QStringLiteral("实时视频：电脑接收 %1 fps · 完整视频 %2 fps · 源帧率 %3 fps（设备帧号推算）")
        .arg(liveFps(m_receiveFps),liveFps(m_validFps),lossAvailable?liveFps(m_sourceFps):QStringLiteral("未知")),
        QStringLiteral("电脑接收（%1）：%2 帧 · 缺帧 %3 · 丢帧率 %4")
        .arg(scope).arg(camera.value("received").toInteger()).arg(camera.value("sequence_missing").toInteger()).arg(frameLoss)};
    const auto deviceChannels=serial.status.value("channels").toArray();
    const auto latestPeriods=m_liveCycleAudit.latestCompleteCycles();
    for(int ch=0;ch<2;++ch) {
        const auto device=ch<deviceChannels.size()?deviceChannels[ch].toObject():QJsonObject();
        const auto period=latestPeriods[ch].toObject();
        const bool statusFresh=fixture||(serial.connected&&!serial.replay&&now-serial.status.value("host_mono_ns").toInteger()<=2000000000LL);
        const bool periodFresh=fixture||(serial.connected&&!serial.replay&&now-period.value("next_rise_host_ns").toInteger()<=
            qMax(1000000000LL,qint64(period.value("period_us").toDouble()*3000)));
        double frequency=0;
        if(statusFresh&&device.value("valid").toBool()&&device.value("frequency_hz").toDouble()>0)
            frequency=device.value("frequency_hz").toDouble();
        else if(periodFresh&&period.value("period_us").toDouble()>0)frequency=1e6/period.value("period_us").toDouble();
        const QString flashFrequency=frequency>0?QString::number(frequency,'f',2):QStringLiteral("待统计");
        QString deviceFrames=QString::number(serial.exposureFrames[ch]);
        if(!device.value("cycles").isDouble())deviceFrames+=QStringLiteral("（待状态包）");
        else if(!statusFresh)deviceFrames+=QStringLiteral("（末次值/超时）");
        const auto readout=frameCounterReadout(serial,now);
        const auto excluded=readout.value("capture_exposure_baseline").toObject().value("startup_excluded_cycles").toArray()[ch].toInteger();
        if(excluded)deviceFrames+=QStringLiteral("（原始含启动异常周期%1）").arg(excluded);
        const auto openedCount=readout.value(ch==0?"pa15_exposure_frames":"pb3_exposure_frames");
        counterLines.append(QStringLiteral("%1：闪光灯频率 %2 Hz（设备周期）· 本次开流曝光 %3；GD32曝光帧数 %4（本次连接）；串口收到 ↑%5 / ↓%6 次（本次连接）")
            .arg(ch==0?QStringLiteral("PA15"):QStringLiteral("PB3"),flashFrequency,
                openedCount.isDouble()?QString::number(openedCount.toInteger()):QStringLiteral("—"),deviceFrames).arg(serial.risingCount[ch]).arg(serial.fallingCount[ch]));
    }
    const auto firmware=serial.status.value("diagnostics").toObject();
    const auto preview=camera.value("preview").toObject();
    if(preview.value("decode_errors").toInteger()>0)
        counterLines.append(QStringLiteral("预览解码拒绝 %1 帧（仅预览采样）· 请导出接收诊断检查异常 JPEG")
            .arg(preview.value("decode_errors").toInteger()));
    if(!firmware.isEmpty()) {
        QStringList causes;for(const auto &value:firmware.value("reset_causes").toArray())causes.append(value.toString());
        counterLines.append(QStringLiteral("固件 %1 · 启动复位标志 0x%2 (%3) · TX队列 %4 / 峰值%5 B · DMA错误%6 / 停滞%7 / 恢复丢弃%8 B")
            .arg(firmware.value("firmware_version").toString(),QString::number(firmware.value("reset_flags_raw").toInteger(),16),causes.isEmpty()?QStringLiteral("未置位"):causes.join('/'))
            .arg(firmware.value("tx_queue_bytes").toInteger()).arg(firmware.value("tx_peak_queue_bytes").toInteger())
            .arg(firmware.value("dma_errors").toInteger()).arg(firmware.value("dma_stalls").toInteger()).arg(firmware.value("dma_discarded_bytes").toInteger()));
        counterLines.append(QStringLiteral("采集诊断：PA15/PB3 同电平中断 %1/%2 · IMU运行期覆盖%3 / 初始化期忽略%4 · SPI错误%5 · 主循环最大间隔%6 µs")
            .arg(firmware.value("same_level_irqs0").toInteger()).arg(firmware.value("same_level_irqs1").toInteger())
            .arg(serial.status.value("imu_overruns").toInteger()).arg(firmware.value("imu_startup_irqs_ignored").toInteger())
            .arg(firmware.value("imu_spi_errors").toInteger()).arg(firmware.value("main_loop_max_us").toDouble(),0,'f',3));
    }
    m_acquisitionCounters->setText(counterLines.join('\n'));
    updateFrameCounters(serial,now);
    m_acquisitionCounters->setToolTip(QStringLiteral("闪光灯Hz来自GD32捕获周期，优先读取固件频率，否则由最新完整周期换算。\n本区域电脑接收统计从串口打开时起算，GD32 两路曝光帧数分别从本次连接首个状态包起算。\n顶部三项直接显示组合流 APP0 帧序号、PA15 和 PB3 状态包中的设备累计 cycles，起点与本区域不同。视频丢帧率依据设备帧号缺口推算。"));
    const bool videoLive=fixture||(m_capture->running()&&m_capture->lastReceiveNs()>0&&now-m_capture->lastReceiveNs()<=1000000000LL);
    const bool serialLive=fixture||(serial.connected&&!serial.replay&&serial.lastReceiveNs>0&&now-serial.lastReceiveNs<=1000000000LL);
    const auto show=[&](int row,const QString &text,bool warning=false) {
        m_statistics[row]->setText(text);
        m_statistics[row]->setStyleSheet(warning?"font-size:12px;color:#b35326;":"font-size:12px;color:#526475;");
    };
    const auto number=[](double value){return QString::number(value,'f',2);};
    const auto rate=[&](double value){return fixture?QStringLiteral("60.00"):(videoLive&&m_rateReady?number(value):QStringLiteral("待统计"));};
    show(0,QStringLiteral("视频 · PC接收 %1 fps · 完整帧 %2 fps · 源帧率 %3（帧号推算）")
        .arg(rate(m_receiveFps),rate(m_validFps),camera.value("last_sequence").isDouble()?rate(m_sourceFps):QStringLiteral("未知")));
    show(1,QStringLiteral("%1 · 接收 %2 / 完整 %3 / 坏帧 %4")
        .arg(scope).arg(camera.value("received").toInteger()).arg(camera.value("valid_samples").toInteger()).arg(camera.value("invalid_samples").toInteger()),
        camera.value("invalid_samples").toInteger()>0);
    const auto missing=camera.value("sequence_missing").toInteger(),duplicates=camera.value("duplicates").toInteger(),resets=camera.value("backwards_or_resets").toInteger();
    const bool sequenceKnown=camera.value("unique_sequence_frames").toInteger()>1&&camera.value("without_sequence").toInteger()==0&&resets==0;
    const auto loss=sequenceKnown?QStringLiteral("%1%（推算）").arg(camera.value("loss_percent").toDouble(),0,'f',5):QStringLiteral("未知／样本不足");
    show(2,QStringLiteral("缺帧 %1 · 丢帧率 %2 · 重复 %3 · 回退/重置 %4 · %5")
        .arg(missing).arg(loss).arg(duplicates).arg(resets)
        .arg(!sequenceKnown?QStringLiteral("待核对"):missing?QStringLiteral("检测到帧号缺口"):QStringLiteral("未检测到缺帧")),missing||duplicates||resets);
    const bool imuArriving=serialLive&&(fixture||now-serial.imu.value("host_mono_ns").toInteger()<=1000000000LL);
    const bool imuFresh=imuArriving&&(fixture||serial.imu.value("utc_valid").toBool());
    show(3,QStringLiteral("IMU · %1 Hz · 收到 %2 · 缺包 %3 · 丢包率 %4 · 重复 %5")
        .arg(imuArriving?number(m_imuRate):QStringLiteral("待统计")).arg(serial.imuCount).arg(serial.imuGaps)
        .arg(serial.imuCount>serial.imuDuplicates?QStringLiteral("%1%").arg(serial.imuLossPercent(),0,'f',5):QStringLiteral("未知"))
        .arg(serial.imuDuplicates),serial.imuGaps||serial.imuDuplicates);
    const auto complete=m_liveCycleAudit.latestCompleteCycles();
    QStringList correspondence;bool cycleWarning=false;
    for(int ch=0;ch<2;++ch) {
        const auto c=channels[ch].toObject(),last=complete[ch].toObject();
        const auto stale=qMax(1000000000LL,qint64(last.value("period_us").toDouble()*3000));
        const bool ready=serialLive&&(fixture||(!last.isEmpty()&&now-last.value("next_rise_host_ns").toInteger()<=stale));
        const auto pin=ch==0?QStringLiteral("PA15"):QStringLiteral("PB3");
        show(4+ch,QStringLiteral("%1 · %2 Hz · 完整周期 %3 · ↑%4 / ↓%5 · 异常沿 %6")
            .arg(pin,ready?(fixture?QStringLiteral("60.00"):number(m_cycleFps[ch])):QStringLiteral("待统计"))
            .arg(c.value("complete_cycles").toInteger()).arg(c.value("rising_edges").toInteger()).arg(c.value("falling_edges").toInteger())
            .arg(c.value("invalid_edge_transitions").toInteger()),c.value("invalid_edge_transitions").toInteger()>0);
        correspondence.append(QStringLiteral("%1 一帧%2 / 无帧%3 / 多帧%4 / 坏帧%5 / 待核%6")
            .arg(pin).arg(c.value("one_frame_cycles").toInteger()).arg(c.value("no_frame_cycles").toInteger())
            .arg(c.value("multiple_frame_cycles").toInteger()).arg(c.value("bad_video_cycles").toInteger())
            .arg(c.value("pending_cycles").toInteger()+c.value("unverified_cycles").toInteger()));
        cycleWarning=cycleWarning||c.value("no_frame_cycles").toInteger()||c.value("multiple_frame_cycles").toInteger()||c.value("bad_video_cycles").toInteger();
    }
    show(6,QStringLiteral("周期核对（延后2秒结算） · ")+correspondence.join(QStringLiteral("；")),cycleWarning);
    const auto shared=m_liveCycleAudit.latestSharedFrame(),pa=shared.value("pa15").toObject(),pb=shared.value("pb3").toObject();
    const auto frameUtc=pa.value("raw_frame_unix_us").toInteger();
    const bool pairReady=!pa.isEmpty()&&!pb.isEmpty()&&videoLive&&serialLive&&(fixture||
        timestampPairCurrent(shared,m_capture->sessionId(),serial.connectionId,serial.clockEpoch,now));
    if(pairReady) {
        auto imu=fixture?m_timestampCheckImu:m_serial.imuNearestUtc(frameUtc,serial.connectionId,quint32(pa.value("serial_epoch").toInteger()));
        if(fixture)imu["delta_us"]=imu.value("utc_unix_us").toInteger()-frameUtc;
        m_statisticsPair={{"pa15",pa},{"pb3",pb},{"nearest_imu",imu},
            {"delta_definition","video-minus-midpoint and IMU-minus-video; original UTC; no offset compensation"},
            {"physical_exposure_alignment_verified",false}};
        const auto signedNumber=[](double value){return (value>0?QStringLiteral("+"):QString())+QString::number(value,'f',3);};
        const auto imuText=imu.isEmpty()?QStringLiteral("待配对"):QStringLiteral("IMU #%1 − 视频 %2 µs")
            .arg(imu.value("seq").toInt()).arg(signedNumber(imu.value("delta_us").toDouble()));
        show(7,QStringLiteral("最近已配对帧 #%1 · 视频 − PA15中点 %2 µs / PB3中点 %3 µs；%4")
            .arg(pa.value("first_frame_seq").toInteger()).arg(signedNumber(pa.value("frame_minus_midpoint_us").toDouble()),
                signedNumber(pb.value("frame_minus_midpoint_us").toDouble()),imuText));
        m_statistics[7]->setToolTip(QStringLiteral("按原始视频UTC落入[上升,下次上升)配对，要求两路对应同一PC帧；最近IMU须在±2ms内且有两侧有效样本。\n视频UTC：%1\nPA15周期 #%2 中点：%3\nPB3周期 #%4 中点：%5\nIMU UTC：%6\n原始时间差，未消除固定偏移；不据此自动判定曝光同步。")
            .arg(Protocol::utcText(frameUtc)).arg(pa.value("cycle_index").toInteger()).arg(pa.value("midpoint_utc").toString())
            .arg(pb.value("cycle_index").toInteger()).arg(pb.value("midpoint_utc").toString())
            .arg(imu.isEmpty()?QStringLiteral("待配对"):Protocol::utcText(imu.value("utc_unix_us").toInteger())));
    } else {m_statisticsPair={};show(7,QStringLiteral("同帧时间差 · 待配对（完整周期、有效UTC、同次连接）"));m_statistics[7]->setToolTip({});}
    const auto recording=m_capture->recorder().state();
    show(8,recordingBusy()?QStringLiteral("本段文本采集 · 写入 %1 帧时间戳 · 积压 %2 MiB · 丢弃 %3%4")
        .arg(recording.written).arg(recording.queuedBytes/1048576.0,0,'f',1).arg(recording.dropped)
        .arg(recording.error.isEmpty()?QString():QStringLiteral(" · ")+recording.error):QStringLiteral("录制 · 未开始"),recordingBusy()&&(recording.dropped||!recording.error.isEmpty()));
    const auto age=[&](qint64 ns){return ns>0?QStringLiteral("%1 ms").arg(qMax(0LL,now-ns)/1e6,0,'f',0):QStringLiteral("未知");};
    const bool videoUtc=fixture||(m_latestTimestampFrame.available&&m_latestTimestampFrame.value.captureSession==m_capture->sessionId()&&
        now-m_latestTimestampFrame.value.receivedNs<=1000000000LL);
    bool flashUtc=true;
    for(const auto &value:complete) {
        const auto cycle=value.toObject();
        flashUtc=flashUtc&&!cycle.isEmpty()&&(fixture||now-cycle.value("next_rise_host_ns").toInteger()<=
            qMax(1000000000LL,qint64(cycle.value("period_us").toDouble()*3000)));
    }
    const bool queueError=audit.value("queue_drops").toInteger()||audit.value("row_drops").toInteger()||
        camera.value("metadata_queue_dropped").toInteger()||serial.exposureEdgesDropped||serial.driverOverruns||serial.badCrc;
    show(9,fixture?QStringLiteral("合成数据界面检查 · 非硬件测试"):
        QStringLiteral("状态 · 视频%1 / 串口%2 · UTC%3 · CRC %4 · 队列%5")
        .arg(videoLive?age(m_capture->lastReceiveNs()):QStringLiteral("未连接/超时"),serialLive?age(serial.lastReceiveNs):QStringLiteral("未连接/超时"))
        .arg(videoUtc&&imuFresh&&flashUtc?QStringLiteral("有效（原始标记）"):QStringLiteral("待核对"))
        .arg(serial.badCrc).arg(queueError?QStringLiteral("有异常"):QStringLiteral("未检测到溢出")),queueError||!videoLive||!serialLive);
    m_statistics[9]->setToolTip(QStringLiteral("统计独立于绘图。串口重连后开始新的视频、IMU和周期核对统计。\nMCU时间源：%1。\n队列丢弃 核对%2 / 视频元数据%3 / 串口边沿%4；驱动溢出%5。")
        .arg(serial.imu.value("simulated").toBool()?QStringLiteral("模拟UTC"):QStringLiteral("外部/未声明"))
        .arg(audit.value("queue_drops").toInteger()+audit.value("row_drops").toInteger()).arg(camera.value("metadata_queue_dropped").toInteger())
        .arg(serial.exposureEdgesDropped).arg(serial.driverOverruns));
}
void SyncPanel::updateHealth(const SerialSnapshot &serial,qint64 now) {
    const auto cameraCounters=m_capture->health(),audit=m_liveCycleAudit.summary();
    const auto channels=audit.value("channels").toArray();
    const qint64 interval=now-m_healthLastNs;
    if(m_healthLastNs&&interval<1000000000LL) return;
    const auto rate=[&](const QString &key) {
        const auto n=cameraCounters.value(key).toInteger(),p=m_healthPrevious.value(key).toInteger();
        return m_healthLastNs&&n>=p&&cameraCounters.value("capture_session")==m_healthPrevious.value("capture_session")?(n-p)*1e9/interval:0.0;
    };
    m_receiveFps=rate("received"); m_validFps=rate("valid_samples"); m_sourceFps=rate("sequence_span_inferred");
    m_rateReady=m_healthLastNs&&cameraCounters.value("capture_session")==m_healthPrevious.value("capture_session");
    for(int ch=0;ch<2;++ch) {
        const auto n=quint64(channels[ch].toObject().value("complete_cycles").toInteger());
        m_cycleFps[ch]=m_healthLastNs&&n>=m_previousCycles[ch]?(n-m_previousCycles[ch])*1e9/interval:0;
        m_previousCycles[ch]=n;
    }
    m_healthLastNs=now;m_healthPrevious=cameraCounters;
    const auto camera=cameraCounters;
    QString text=QStringLiteral("IMU %1 Hz · 累计 %2 · 序号缺失 %3 · 丢包率 %4%（缺失÷期望包数） · CRC %5 · MCU DRDY覆盖 %6 / UART忙 %7\n")
        .arg(m_imuRate,0,'f',1).arg(serial.imuCount).arg(serial.imuGaps).arg(serial.imuLossPercent(),0,'f',5)
        .arg(serial.badCrc).arg(serial.status.value("imu_overruns").toInteger()).arg(serial.status.value("imu_tx_busy").toInteger());
    text+=QStringLiteral("视频（%1）：设备帧号 #%2 · 帧号推算 %3 fps / %4帧 · PC接收 %5 fps / %6帧 · 结构完整JPEG %7 fps / %8帧 · 坏帧 %9 · 帧号缺失 %10 / 重复 %11 / 回退 %12\n")
        .arg(QStringLiteral("本次开流"))
        .arg(camera.value("last_sequence").isDouble()?QString::number(camera.value("last_sequence").toInteger()):QStringLiteral("未提供"))
        .arg(m_sourceFps,0,'f',2).arg(camera.value("sequence_span_inferred").toInteger()).arg(m_receiveFps,0,'f',2)
        .arg(camera.value("received").toInteger()).arg(m_validFps,0,'f',2).arg(camera.value("valid_samples").toInteger())
        .arg(camera.value("invalid_samples").toInteger()).arg(camera.value("sequence_missing").toInteger())
        .arg(camera.value("duplicates").toInteger()).arg(camera.value("backwards_or_resets").toInteger());
    text+=QStringLiteral("CH340 本次连接：PA15 ↑%1 ↓%2；PB3 ↑%3 ↓%4\n")
        .arg(serial.risingCount[0]).arg(serial.fallingCount[0]).arg(serial.risingCount[1]).arg(serial.fallingCount[1]);
    for(int ch=0;ch<2;++ch) {
        const auto c=channels[ch].toObject(),r=c.value("latest").toObject();
        text+=QStringLiteral("%1 核对本段 %2周期/s · 完整 %3 · ↑%4 / ↓%5 · 1帧周期 %6 / 无帧 %7 / 多帧 %8 / 坏帧 %9 / 异常沿 %10\n")
            .arg(ch==0?QStringLiteral("PA15/STROBE2"):QStringLiteral("PB3/STROBE1")).arg(m_cycleFps[ch],0,'f',2)
            .arg(c.value("complete_cycles").toInteger()).arg(c.value("rising_edges").toInteger()).arg(c.value("falling_edges").toInteger())
            .arg(c.value("one_frame_cycles").toInteger()).arg(c.value("no_frame_cycles").toInteger()).arg(c.value("multiple_frame_cycles").toInteger())
            .arg(c.value("bad_video_cycles").toInteger()).arg(c.value("invalid_edge_transitions").toInteger());
        if(!r.isEmpty()) text+=QStringLiteral("  核对周期 #%1：↑%2 · ↓%3 · 中点 %4 · 视频#%5（PC#%6） · %7\n")
            .arg(r.value("cycle_index").toInteger()).arg(r.value("rise_utc").toString(),r.value("fall_utc").toString(),r.value("midpoint_utc").toString())
            .arg(r.value("first_frame_seq").isNull()?QStringLiteral("—"):QString::number(r.value("first_frame_seq").toInteger()))
            .arg(r.value("first_receive_index").isNull()?QStringLiteral("—"):QString::number(r.value("first_receive_index").toInteger())).arg(r.value("state").toString());
    }
    text+=QStringLiteral("同源时钟条件下按原始帧UTC落入[上升,下一上升)核对，等待2s迟到数据；录制开始时重置核对本段。帧号推算非相机端独立发送计数。绘图保留31s。队列丢弃：核对 %1 / 帧头 %2 / 边沿 %3")
        .arg(audit.value("queue_drops").toInteger()).arg(m_capture->metadataDrops()).arg(serial.exposureEdgesDropped);
    if(!serial.connected||!m_capture->running())text+=QStringLiteral(" · 设备未全部连接，当前为末次数据");
    else if(now-serial.lastReceiveNs>1000000000LL||now-m_capture->lastReceiveNs()>1000000000LL)text+=QStringLiteral(" · 数据已超过1秒未更新");
    m_healthDetails->setText(text);
    QString compact=QStringLiteral("视频 %1 fps · 接收 %2 帧 · 设备帧号 #%3    |    PA15 %4 Hz · PB3 %5 Hz")
        .arg(m_receiveFps,0,'f',2).arg(camera.value("received").toInteger())
        .arg(camera.value("last_sequence").isDouble()?QString::number(camera.value("last_sequence").toInteger()):QStringLiteral("—"))
        .arg(m_cycleFps[0],0,'f',2).arg(m_cycleFps[1],0,'f',2);
    if(!serial.connected||!m_capture->running()) compact+=QStringLiteral("（设备未全部连接 / 末次数据）");
    else if(now-serial.lastReceiveNs>1000000000LL||now-m_capture->lastReceiveNs()>1000000000LL)compact+=QStringLiteral("（超过1秒无新数据）");
    m_healthInfo->setText(compact);
    if(recordingBusy()&&!m_finishingRecording&&m_healthLog.isOpen()&&now-m_healthLogNs>=1000000000LL) {
        m_healthLogNs=now;
        QJsonObject row{{"host_mono_ns",now},{"capture",cameraCounters},{"cycle_validation",audit},{"pc_receive_fps",m_receiveFps},
            {"paired_timing",m_statisticsPair},{"video_first_comparison",m_videoFirst.summary()},
            {"source_sequence_fps_inferred",m_sourceFps},{"valid_jpeg_fps",m_validFps},{"imu_hz",m_imuRate},
            {"imu_received_connection_total",qint64(serial.imuCount)},{"imu_missing_connection_total",qint64(serial.imuGaps)},
            {"imu_loss_percent_connection_total",serial.imuLossPercent()},{"serial_crc_errors",qint64(serial.badCrc)},
            {"pa15_received_rising_connection_total",qint64(serial.risingCount[0])},{"pa15_received_falling_connection_total",qint64(serial.fallingCount[0])},
            {"pb3_received_rising_connection_total",qint64(serial.risingCount[1])},{"pb3_received_falling_connection_total",qint64(serial.fallingCount[1])},
            {"firmware_status",serial.status},{"video_recorder",m_capture->recorder().state().json()}};
        const auto bytes=QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n';
        if(m_healthLog.write(bytes)!=bytes.size())m_exposureRecordError=QStringLiteral("链路逐秒统计写入失败");
        observeCaptureIssues(serial,now);
    }
}
void SyncPanel::observeCaptureIssues(const SerialSnapshot &serial,qint64 nowNs,const QJsonArray &pairIssues) {
    QJsonArray events=serial.receiveFaults;
    for(const auto &e:serial.driverFaults) {auto item=e.toObject();item["kind"]="driver_error";events.append(item);}
    for(const auto &e:pairIssues)events.append(e);
    m_issueLog.observe(nowNs,issueCounters(serial),events,captureReceptionCurrent(nowNs,
        serial.connected&&!serial.replay&&m_capture->running(),serial.lastReceiveNs,m_capture->lastReceiveNs()));
}
QJsonObject SyncPanel::issueCounters(const SerialSnapshot &serial) const {
    auto counters=verificationTransport(serial);const auto camera=m_capture->health();
    counters["video_sequence_missing"]=camera.value("sequence_missing");
    counters["video_invalid_samples"]=camera.value("invalid_samples");
    counters["preview_decode_errors"]=camera.value("preview").toObject().value("decode_errors");
    counters["serial_epoch"]=qint64(serial.clockEpoch);
    return counters;
}
QWidget *SyncPanel::createImuOverview(QWidget *parent) {
    if(m_overview)return m_overview;
    auto *scroll=new QScrollArea(parent);scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    scroll->setObjectName("imuPage");m_overview=scroll;
    auto *body=new QWidget;body->setObjectName("imuOverview");scroll->setWidget(body);
    auto *layout=new QVBoxLayout(body);layout->setContentsMargins(8,6,8,8);layout->setSpacing(8);
    auto *heading=new QLabel(QStringLiteral("IMU · 六轴数据与三维姿态"));heading->setObjectName("sectionTitle");layout->addWidget(heading);
    auto *top=new QHBoxLayout;
    auto *poseBox=new QGroupBox(QStringLiteral("三维姿态 · A5 61 四元数"));auto *poseLayout=new QVBoxLayout(poseBox);
    m_attitudeView=new ImuAttitudeView;poseLayout->addWidget(m_attitudeView,1);
    auto *viewControls=new QHBoxLayout;auto *axes=new QCheckBox(QStringLiteral("显示芯片坐标轴"));axes->setChecked(true);
    axes->setObjectName("imuShowAxes");auto *reset=new QPushButton(QStringLiteral("复位观察视角"));reset->setObjectName("imuResetView");
    viewControls->addWidget(axes);viewControls->addStretch();viewControls->addWidget(reset);poseLayout->addLayout(viewControls);
    connect(axes,&QCheckBox::toggled,m_attitudeView,&ImuAttitudeView::setAxesVisible);
    connect(reset,&QPushButton::clicked,m_attitudeView,&ImuAttitudeView::resetView);top->addWidget(poseBox,3);
    auto *valuesBox=new QGroupBox(QStringLiteral("固件四元数 / 姿态角"));auto *valuesLayout=new QVBoxLayout(valuesBox);
    m_attitudeValues=infoLabel();m_attitudeValues->setObjectName("imuAttitudeValues");
    m_attitudeValues->setStyleSheet("font-family:Consolas,'Microsoft YaHei UI';font-size:13px;");
    m_attitudeValues->setMinimumWidth(260);valuesLayout->addWidget(m_attitudeValues);
    auto *convention=new QLabel(QStringLiteral("Hamilton · wxyz · q_WB\n模型保持原地，仅展示方向。\n六轴姿态的 yaw 会漂移，不提供位置。\nRoll/Pitch/Yaw 由同一四元数换算（ZYX）；俯仰 ±90° 附近欧拉角有奇异性。"));
    convention->setWordWrap(true);convention->setObjectName("hint");valuesLayout->addWidget(convention);valuesLayout->addStretch();top->addWidget(valuesBox,2);layout->addLayout(top,3);
    auto *rawBox=new QGroupBox(QStringLiteral("原始六轴 / 时间 / 接收质量"));auto *rawLayout=new QVBoxLayout(rawBox);
    m_overviewText=infoLabel();m_overviewText->setObjectName("imuOverviewValues");
    m_overviewText->setText(QStringLiteral("等待实时 IMU 数据\n加速度 g：X —  Y —  Z —\n角速度 °/s：X —  Y —  Z —\nUTC：—"));
    m_overviewText->setStyleSheet("font-family:Consolas,'Microsoft YaHei UI';font-size:11px;");
    m_overviewText->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);rawLayout->addWidget(m_overviewText);layout->addWidget(rawBox);
    auto *plotControls=new QHBoxLayout;plotControls->addWidget(new QLabel(QStringLiteral("实时曲线")));
    auto *window=new QComboBox;window->setObjectName("imuCurveWindow");for(int seconds:{2,5,10,30})window->addItem(QStringLiteral("%1 秒").arg(seconds),seconds);window->setCurrentIndex(1);
    auto *pause=new QPushButton(QStringLiteral("暂停曲线"));pause->setObjectName("imuPauseCurves");pause->setCheckable(true);
    auto *live=new QPushButton(QStringLiteral("回到实时"));live->setObjectName("imuLiveCurves");
    plotControls->addWidget(window);plotControls->addWidget(pause);plotControls->addWidget(live);plotControls->addStretch();layout->addLayout(plotControls);
    auto *tabs=new QTabWidget;tabs->setObjectName("imuOverviewPlots");
    m_overviewAccel=new TelemetryPlot(QStringLiteral("加速度"),"g",{"X","Y","Z"});m_overviewAccel->setObjectName("imuOverviewAccel");
    m_overviewGyro=new TelemetryPlot(QStringLiteral("角速度"),QStringLiteral("°/s"),{"X","Y","Z"});m_overviewGyro->setObjectName("imuOverviewGyro");
    for(auto *plot:{m_overviewAccel,m_overviewGyro}){plot->setMinimumSize(260,210);plot->setWindow(5);}
    tabs->addTab(m_overviewAccel,QStringLiteral("加速度"));tabs->addTab(m_overviewGyro,QStringLiteral("角速度"));
    connect(window,&QComboBox::currentIndexChanged,this,[this,window]{for(auto *p:{m_overviewAccel,m_overviewGyro})p->setWindow(window->currentData().toDouble());});
    connect(pause,&QPushButton::toggled,this,[this,pause](bool on){for(auto *p:{m_overviewAccel,m_overviewGyro})p->setPaused(on);pause->setText(on?QStringLiteral("继续曲线"):QStringLiteral("暂停曲线"));});
    connect(live,&QPushButton::clicked,this,[this,pause]{pause->setChecked(false);for(auto *p:{m_overviewAccel,m_overviewGyro})p->followLatest();});
    layout->addWidget(tabs,2);updateImuOverview(m_serial.snapshot(),Protocol::monotonicNs());return scroll;
}
void SyncPanel::updateImuOverview(const SerialSnapshot &serial,qint64 now) {
    if(!m_overview||now-m_lastOverviewNs<(m_overview->isVisible()?50000000LL:250000000LL))return;
    m_lastOverviewNs=now;
    const auto &a=serial.attitude;
    const bool fresh=serial.replay||(serial.connected&&a["host_mono_ns"].toInteger()>0&&now-a["host_mono_ns"].toInteger()<1000000000LL);
    m_attitudeView->setAttitude(a,serial.replay?QStringLiteral("文件回放 / 末次数据"):QStringLiteral("实时串口"),fresh);
    if(a.isEmpty())m_attitudeValues->setText(QStringLiteral("等待 A5 61 姿态帧\nw —    x —    y —    z —\nRoll —    Pitch —    Yaw —"));
    else {
        const auto q=a["q_wxyz"].toArray();QStringList parts;
        for(int i=0;i<4;++i)parts.append(QStringLiteral("%1  %2").arg(QString("wxyz").at(i)).arg(i<q.size()&&q[i].isDouble()?QString::number(q[i].toDouble(),'f',6):QStringLiteral("无效")));
        QString text=parts.join('\n')+QStringLiteral("\n\n序号 #%1 · MCU %2 μs\n%3\n重力初始化 %4 · 零偏补偿 %5\n模长 %6")
            .arg(a["seq"].toInt()).arg(a["mcu_timestamp_us"].toString()).arg(m_attitudeView->report()["state"].toString())
            .arg(a["initialized"].toBool()?QStringLiteral("是"):QStringLiteral("否")).arg(a["bias_compensated"].toBool()?QStringLiteral("是"):QStringLiteral("否"))
            .arg(a.contains("quaternion_norm")?QString::number(a["quaternion_norm"].toDouble(),'f',6):QStringLiteral("—"));
        const auto angles=m_attitudeView->report()["euler_roll_pitch_yaw_deg"].toArray();
        text+=angles.size()==3?QStringLiteral("\n\nRoll   %1°\nPitch  %2°\nYaw    %3°").arg(angles[0].toDouble(),0,'f',2).arg(angles[1].toDouble(),0,'f',2).arg(angles[2].toDouble(),0,'f',2):QStringLiteral("\n\nRoll —    Pitch —    Yaw —");
        m_attitudeValues->setText(text);
    }
    if(serial.imuCount>0&&!serial.imu.isEmpty()) {
        const auto &imu=serial.imu;
        const auto state=serial.replay?QStringLiteral("文件回放 / 末次数据"):
            serial.connected?QStringLiteral("实时 %1 Hz").arg(m_imuRate,0,'f',1):QStringLiteral("已断开 / 末次数据");
        m_overviewText->setText(QStringLiteral("%1 · #%2\n温度：%3\n加速度 g：%4\n角速度 °/s：%5\nUTC：%6\n%7 · 累计 %8 条")
            .arg(state).arg(imu.value("seq").toInt()).arg(temperatureText(serial))
            .arg(axes(imu.value("accel_g").toArray()),axes(imu.value("gyro_dps").toArray()),utc(imu))
            .arg(imu["time_domain"]=="mcu_monotonic"?QStringLiteral("MCU %1 μs · %2").arg(imu["mcu_timestamp_us"].toString(),
                 imu["simulated"].toBool()?QStringLiteral("PPS/RMC 模拟 UTC"):QStringLiteral("设备单调时钟")):
                 imu.value("simulated").toBool()?QStringLiteral("模拟 UTC"):QStringLiteral("设备 UTC")).arg(serial.imuCount)+
            QStringLiteral("\n丢包率 %1% · 缺失 %2 · 重复 %3").arg(serial.imuLossPercent(),0,'f',5).arg(serial.imuGaps).arg(serial.imuDuplicates));
        if(imu["protocol_version"].toInt()==4)m_overviewText->setText(m_overviewText->text()+"\n"+attitudeText(serial,true));
    } else m_overviewText->setText(QStringLiteral("等待 IMU 数据 · 本次串口连接累计 0 条"));
    for(auto *plot:{m_overviewAccel,m_overviewGyro})if(plot->isVisible())plot->update();
}
QJsonObject SyncPanel::imuOverviewInfo() const {
    return {{"available",m_overview!=nullptr},{"accel_samples",m_overviewAccel?qint64(m_overviewAccel->sampleCount()):0},
        {"gyro_samples",m_overviewGyro?qint64(m_overviewGyro->sampleCount()):0},{"text",m_overviewText?m_overviewText->text():QString()},
        {"attitude",m_attitudeView?m_attitudeView->report():QJsonObject()},
        {"attitude_text",m_attitudeValues?m_attitudeValues->text():QString()}};
}
bool SyncPanel::setRecordingBaseDirectory(const QString &directory) {
    if(recordingBusy()){emit message(QStringLiteral("请先停止录制并等待保存完成，再更换目录"));return false;}
    if(directory.trimmed().isEmpty()||!QDir(directory).exists()){emit message(QStringLiteral("请选择已存在的录制文件夹"));return false;}
    m_recordBaseDirectory=QDir(directory).absolutePath();QSettings().setValue("recording/baseDirectory",m_recordBaseDirectory);
    emit recordingDirectoryChanged(m_recordBaseDirectory);return true;
}
qint64 SyncPanel::recordingElapsedMs() const {
    if(m_recordStartNs<=0)return 0;
    const auto end=m_recordEndNs>0?m_recordEndNs:Protocol::monotonicNs();
    return qMax(qint64(0),(end-m_recordStartNs)/1000000);
}
bool SyncPanel::canRecord() const {
    if(m_gd32Maintenance||m_calibrationCaptureBusy)return false;
    const auto serial=m_serial.snapshot();const auto now=Protocol::monotonicNs();
    return !recordingBusy()&&!m_capture->recorder().state().active&&serial.imuCount>0&&
        captureReceptionCurrent(now,comparisonCurrent(serial),serial.lastReceiveNs,m_capture->lastReceiveNs());
}
void SyncPanel::toggleRecording() {
    if(recordingBusy()) {stopRecording();return;}
    if(!canRecord()) {emit message(QStringLiteral("请先启动相机和实时串口，确认已收到视频帧及 IMU 数据，再开始录制"));return;}
    QString parent=m_recordBaseDirectory;
    if(parent.isEmpty()||!QDir(parent).exists()) {
        parent=QFileDialog::getExistingDirectory(this,QStringLiteral("选择视频与 IMU 同步录制目录"));
        if(parent.isEmpty()||!setRecordingBaseDirectory(parent))return;
    }
    if(!canRecord()) {emit message(QStringLiteral("设备数据已停止，请恢复相机与 IMU 后重试"));return;}
    const auto camera=m_cameraContext?m_cameraContext():QJsonObject(),format=camera.value("requested_format").toObject();
    const auto serial=m_serial.snapshot();
    QStorageInfo storage(parent);
    const qint64 freeBytes=storage.isValid()?storage.bytesAvailable():-1;
    if(freeBytes>=0&&freeBytes<512LL*1024*1024) {
        emit message(QStringLiteral("文本采集目录剩余空间不足 512 MiB（当前 %1 MiB），请更换保存位置").arg(freeBytes/1048576.0,0,'f',1));return;
    }
    const auto nowStamp=QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString name="WIT_Text_"+QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")+'_'+QUuid::createUuid().toString(QUuid::WithoutBraces).left(6);
    const QString path=QDir(parent).filePath(name);
    const QString deviceFolder=QStringLiteral("StereoCam_%1_%2").arg(deviceFolderTag(camera),nowStamp);
    const QString devicePath=QDir(path).filePath(deviceFolder);
    if(!QDir().mkpath(devicePath)){emit message(QStringLiteral("录制目录创建失败"));return;}
    m_deviceDirectory=devicePath;
    m_midpointCsv.setFileName(QDir(devicePath).filePath("exposure_midpoints.csv"));
    m_exposureLog.setFileName(QDir(devicePath).filePath("exposure_comparisons.jsonl"));
    m_discontinuityLog.setFileName(QDir(devicePath).filePath("timeline_discontinuities.csv"));
    m_cycleLog.setFileName(QDir(devicePath).filePath("cycle_validation.jsonl"));
    m_healthLog.setFileName(QDir(devicePath).filePath("stream_health.jsonl"));
    m_receivedLog.setFileName(QDir(devicePath).filePath("received_camera_frames.jsonl"));
    m_frameImuLog.setFileName(QDir(devicePath).filePath("frame_imu.jsonl"));
    if(!m_discontinuityLog.open(QIODevice::WriteOnly)) {m_discontinuityLog.close();m_cycleLog.close();m_healthLog.close();m_receivedLog.close();m_frameImuLog.close();m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();m_cycleLog.close();m_healthLog.close();m_receivedLog.close();m_frameImuLog.close();emit message(QStringLiteral("时间跳变日志无法创建"));return;}
    m_discontinuityLog.write("host_mono_ns,local_receive_index,frame_seq,from_utc,to_utc,delta_us,action\n");
    if(!m_midpointCsv.open(QIODevice::WriteOnly)||!m_exposureLog.open(QIODevice::WriteOnly)||
       !m_cycleLog.open(QIODevice::WriteOnly)||!m_healthLog.open(QIODevice::WriteOnly)||!m_receivedLog.open(QIODevice::WriteOnly)||
       !m_frameImuLog.open(QIODevice::WriteOnly)) {
        m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();m_cycleLog.close();m_healthLog.close();m_receivedLog.close();m_frameImuLog.close();emit message(QStringLiteral("曝光记录文件无法创建"));return;
    }
    const auto heading=midpointFields.join(',').toUtf8()+'\n';
    if(m_midpointCsv.write(heading)!=heading.size()){m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();m_cycleLog.close();m_healthLog.close();m_receivedLog.close();m_frameImuLog.close();emit message(QStringLiteral("中点CSV初始化失败"));return;}
    const auto calibrationSnapshot=m_calibration.summary();
    bool calibrationAutostart=true;
    for(const auto &value:calibrationSnapshot.value("channels").toArray()) {
        const auto channelState=value.toObject().value("state").toString();
        if(channelState==QStringLiteral("collecting")||channelState==QStringLiteral("ready")) calibrationAutostart=false;
    }
    VideoRecorder::Options options;options.directory=devicePath;options.size={format.value("width").toInt(),format.value("height").toInt()};
    options.nominalFps=format.value("target_fps").toDouble(60);options.epoch2000=epoch2000();
    options.recordVideo=false;
    const auto comparison=m_videoFirst.summary();
    const auto captureSession=quint64(comparison.value("capture_session").toInteger());
    qint64 startNs=0;
    QString error;
    const auto closeLogs=[this] {
        for(auto *file:{&m_midpointCsv,&m_exposureLog,&m_discontinuityLog,&m_cycleLog,&m_healthLog,&m_receivedLog,&m_frameImuLog})file->close();
    };
    if(!comparisonCurrent(serial)||!m_serial.startTextRecording(devicePath,serial.connectionId,serial.clockEpoch,[&]{
        startNs=m_capture->startTextRecording(options,captureSession,&error);
        return startNs;
    })) {
        closeLogs();emit message(error.isEmpty()?QStringLiteral("设备会话已变化，请等待本段首帧和 IMU 后重试"):error);return;
    }
    const auto abortStart=[&] {m_serial.stopTextRecording([this]{return m_capture->stopTextRecording();});closeLogs();};
    QJsonArray deviceFiles{"camera_summary.json","video_frames.csv","camera_frames.csv","camera_headers.jsonl",
        "fps_per_second.csv","imu.csv","attitude.csv","imu_info.csv","pwm_edges.csv","status.jsonl","异常记录.md","events.jsonl","exposure_midpoints.csv",
        "exposure_comparisons.jsonl","timeline_discontinuities.csv","cycle_validation.jsonl","stream_health.jsonl","received_camera_frames.jsonl","frame_imu.jsonl"};
    QJsonObject device{{"role","head_stereo"},{"name",camera.value("device_name").toString()},
        {"device_id",camera.value("device_id").toString()},{"folder",deviceFolder},
        {"video_format",format},{"files",deviceFiles}};
    QJsonObject session{{"application_version",QCoreApplication::applicationVersion()},{"started_host_mono_ns",startNs},
        {"save_start_host_mono_ns",startNs},{"video_first_comparison_at_save_start",comparison},{"camera_context_at_start",camera},
        {"frame_counter_readout_at_start",frameCounterReadout(serial,startNs)},
        {"session_directory",path},{"device_directory",devicePath},
        {"layout","session root: session.json / summary.json; each device writes its own subfolder (EGOViewer recordings style)"},
        {"devices",QJsonArray{device}},{"disk_free_bytes_at_start",QString::number(freeBytes)},
        {"serial_port",serial.port},{"serial_baud",serial.baud},{"serial_connected",serial.connected},{"serial_replay",false},
        {"serial_connection_id",qint64(serial.connectionId)},{"pps_epoch",epoch2000()?"2000":"unix"},
        {"exposure_and_clock_confirmed",m_midpointConfirmed->isChecked()},{"midpoint_calibration",m_calibration.summary()},
        {"cycle_validation_method","original frame UTC in [rise,next-rise); 2s arrival grace; counts are conditional on shared clock, not proof of physical image association"},
        {"midpoint_calibration_autostart",calibrationAutostart},{"midpoint_calibration_target_samples",m_midpointSamples->value()},
        {"midpoint_calibration_max_p95_minus_p05_us",m_midpointSpread->value()},
        {"clock_alignment_verified",m_midpointConfirmed->isChecked()},{"frame_timestamp_event_confirmed",false},
        {"recording_mode","text_only"},{"video_recording_enabled",false},{"raw_binary_recording_enabled",false},
        {"computer",QJsonObject{{"host_name",QSysInfo::machineHostName()},{"os",QSysInfo::prettyProductName()},
            {"architecture",QSysInfo::currentCpuArchitecture()},{"qt_version",qVersion()}}},
        {"timestamp_authority","video_frames.csv / camera_headers.jsonl; original frame UTC; no image payload saved"},
        {"frame_imu_method","All original 1600Hz IMU records in (previous video UTC,current video UTC]; wait for IMU watermark; first frame is boundary; missing data explicit"},
        {"imu_units","acceleration g; angular velocity deg/s; timestamps integer microseconds"},
        {"note","Shared host start/stop boundaries; serial arrival times describe read batches, not hardware trigger simultaneity"}};
    QSaveFile file(QDir(path).filePath("session.json"));const auto bytes=QJsonDocument(session).toJson();
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit()) {
        abortStart();emit message(QStringLiteral("录制会话文件初始化失败"));return;
    }
    resetExposure();m_cycleAudit.beginRecordingWindow(startNs,captureSession,serial.clockEpoch,m_liveCycleAudit);m_exposureRecordError.clear();
    m_deviceClockLastUs=0;m_deviceClockSession=0;m_deviceTimeJumps=0;m_calibrationAutoRestarts=0;m_calibrationRewarmNs=0;
    if(!m_issueLog.start(devicePath,startNs,session,issueCounters(serial))) {
        abortStart();m_exposureRecordError=m_issueLog.error();
        emit message(m_exposureRecordError);return;
    }
    // Keep queued samples: the next poll filters them by the shared boundary.
    m_healthAtStart=m_capture->health(); m_healthLogNs=0;m_healthLastNs=0;m_previousCycles={};
    m_diskCheckNs=Protocol::monotonicNs();keepAwake(true);
    if(calibrationAutostart) {
        m_calibrationWanted=true;
        m_calibration.start(m_midpointSamples->value(),m_midpointSpread->value(),startNs);updateMidpointDisplays();
        emit message(QStringLiteral("曝光中点标定已随录制自动开始：每路 %1 帧、允许 P95−P05 %2 μs；不满足门限时不会生成固定偏移。")
            .arg(m_midpointSamples->value()).arg(m_midpointSpread->value(),0,'f',1));
    }
    m_recordDirectory=path;m_recordStartNs=startNs;m_recordEndNs=0;m_finishingRecording=false;m_recordStopReason.clear();m_recordSummary={};
    m_recordFrameImu=FrameImuSync();
    m_recordFrameImu.context(serial.connectionId,serial.clockEpoch,captureSession);
    m_recordFrameImu.setClockConfirmed(m_midpointConfirmed->isChecked());
    m_recordConnection=serial.connectionId;m_recordCameraSession=captureSession;
    m_recordMetadataDrops=m_capture->metadataDrops();m_recordInvalidFrames=m_capture->invalidFrames();m_reportedError.clear();
    m_epoch->setEnabled(false);m_record->setText(QStringLiteral("停止文本采集"));m_recordInfo->setText(path);
    emit recordingChanged(true,false,QStringLiteral("正在采集文本：")+path);emit message(QStringLiteral("文本采集已开始：IMU、曝光边沿、帧时间戳与异常文档，不保存视频：")+path);
}
void SyncPanel::stopRecording(const QString &reason) {
    if(!recordingBusy()||m_finishingRecording)return;
    m_recordEndNs=m_serial.stopTextRecording([this]{return m_capture->stopTextRecording();});m_recordStopReason=reason;
    const auto serialBatch=m_serial.takeSyncBatch();
    const auto &endingSerial=serialBatch.snapshot;
    const auto &edges=serialBatch.edges;
    const auto frames=m_capture->takeMetadata();
    if(!m_timestampDisplayCheck)updateComparison(endingSerial,frames,edges);
    observeCaptureIssues(endingSerial,m_recordEndNs,m_videoFirst.takeIssues());
    for(const auto &imu:serialBatch.imus) {
        if(imu.value("receive_source")!="serial_live")continue;
        m_frameImu.imu(imu);
        const auto ns=imu.value("host_mono_ns").toInteger();
        if(ns>=m_recordStartNs&&ns<=m_recordEndNs)m_recordFrameImu.imu(imu);
    }
    for(const auto &edge:edges) if(edge.value("receive_source")=="serial_live") {
        const auto host=edge.value("host_mono_ns").toInteger();
        if(host>=m_recordStartNs&&host<=m_recordEndNs) {
            m_calibration.observeSerialEpoch(quint32(edge.value("epoch").toInteger()));m_exposure.edge(edge);m_cycleAudit.edge(edge);
        }
    }
    for(const auto &frame:frames){
        m_frameImu.frame(frame,epoch2000());
        if(frame.receivedNs<=m_recordEndNs)m_cycleAudit.frame(frame,epoch2000());
        if(frame.receivedNs>=m_recordStartNs&&frame.receivedNs<=m_recordEndNs) {
            m_recordFrameImu.frame(frame,epoch2000());m_calibration.observeFrame(frame,epoch2000());
            m_exposure.frame(frame,epoch2000());
            if(m_receivedLog.isOpen()) {
                const auto row=QJsonDocument(frame.json(epoch2000())).toJson(QJsonDocument::Compact)+'\n';
                if(m_receivedLog.write(row)!=row.size())m_exposureRecordError=QStringLiteral("接收帧日志写入失败");
            }
        }
    }
    m_cycleAudit.advance(m_recordEndNs,true);collectCycleResults();
    collectFrameImu(m_recordEndNs,true);
    m_exposure.advance(m_recordEndNs,true);collectExposureResults();
    for(auto *file:{&m_midpointCsv,&m_exposureLog,&m_discontinuityLog,&m_cycleLog,&m_healthLog,&m_receivedLog,&m_frameImuLog})
        if(file->isOpen()&&!file->flush())m_exposureRecordError=QStringLiteral("记录文件刷新失败：")+file->fileName()+" "+file->errorString();
    m_recordSummary=m_exposure.summary();
    m_recordSummary["cycle_validation"]=m_cycleAudit.summary();
    m_recordSummary["frame_imu"]=m_recordFrameImu.summary();
    m_recordSummary["capture_health_at_start"]=m_healthAtStart;
    m_recordSummary["capture_health_at_stop"]=m_capture->health();
    m_recordSummary["video_first_comparison_at_stop"]=m_videoFirst.summary();
    m_recordSummary["frame_counter_readout_at_stop"]=frameCounterReadout(endingSerial,m_recordEndNs);
    m_recordSummary["midpoint_calibration"]=m_calibration.summary();m_recordSummary["analysis_log_write_error"]=m_exposureRecordError;
    m_recordSummary["midpoint_calibration_conclusion"]=Exposure::calibrationConclusion(m_recordSummary.value("midpoint_calibration").toObject(),m_recordSummary);
    m_recordSummary["clock_alignment_verified"]=m_midpointConfirmed->isChecked();m_recordSummary["clock_confirmation_basis"]="operator confirmation";
    m_recordSummary["device_directory"]=m_deviceDirectory;m_recordSummary["device_time_jumps"]=qint64(m_deviceTimeJumps);
    m_recordSummary["disk_free_bytes_at_stop"]=QString::number(m_diskFreeBytes);
    m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();m_cycleLog.close();m_healthLog.close();m_receivedLog.close();m_frameImuLog.close();keepAwake(false);m_finishingRecording=true;m_record->setEnabled(false);m_record->setText(QStringLiteral("正在保存…"));
    m_recordInfo->setText(QStringLiteral("正在排空视频缓存并完成文件索引，请稍候…"));
    emit recordingChanged(true,true,m_recordInfo->text());emit message(m_recordInfo->text());
}
void SyncPanel::finishRecording() {
    if(!recordingBusy()||!m_finishingRecording)return;
    const auto video=m_capture->recorder().state();const auto serial=m_serial.snapshot();
    if(video.active||(m_serial.isRunning()&&(!serial.recordingPath.isEmpty()||serial.recordingStoppedNs<m_recordEndNs)))return;
    auto summary=m_recordSummary;summary["video"]=video.json();summary["stop_reason"]=m_recordStopReason;
    summary["recording_mode"]="text_only";summary["video_recording_enabled"]=false;
    summary["camera_context_at_stop"]=m_cameraContext?m_cameraContext():QJsonObject();
    summary["serial_crc_errors_connection_total"]=qint64(serial.badCrc);summary["imu_sequence_gaps_connection_total"]=qint64(serial.imuGaps);
    summary["edge_sequence_gaps_connection_total"]=qint64(serial.edgeGaps);summary["driver_overruns_connection_total"]=qint64(serial.driverOverruns);
    summary["exposure_edge_queue_dropped_connection_total"]=qint64(serial.exposureEdgesDropped);
    summary["camera_metadata_queue_dropped"]=qint64(m_capture->metadataDrops()-m_recordMetadataDrops);
    summary["imu_loss_percent_connection_total"]=serial.imuLossPercent();
    summary["imu_received_connection_total"]=qint64(serial.imuCount);
    summary["imu_duplicates_connection_total"]=qint64(serial.imuDuplicates);
    summary["serial_record_error"]=serial.recordError;summary["started_host_mono_ns"]=m_recordStartNs;summary["stopped_host_mono_ns"]=m_recordEndNs;
    summary["invalid_camera_frames"]=qint64(m_capture->invalidFrames()-m_recordInvalidFrames);
    const auto cycles=summary.value("cycle_validation").toObject(); bool cycleCheck=cycles.value("queue_drops").toInteger()==0&&cycles.value("row_drops").toInteger()==0;
    for(const auto &entry:cycles.value("channels").toArray()) {
        const auto c=entry.toObject();
        const auto settled=c.value("complete_cycles").toInteger()-c.value("boundary_cycles").toInteger();
        cycleCheck=cycleCheck&&settled>0&&c.value("one_frame_cycles").toInteger()==settled&&
            c.value("invalid_edge_transitions").toInteger()==0;
    }
    summary["one_frame_per_complete_cycle_check_passed"]=cycleCheck;
    summary["cycle_check_is_conditional_on_shared_clock"]=true;
    bool complete=video.json().value("complete").toBool()&&serial.recordError.isEmpty()&&m_exposureRecordError.isEmpty()&&m_recordStopReason.isEmpty();
    summary["recording_completed_normally"]=complete;QString saveError;
    m_issueLog.stop(m_recordEndNs,summary);
    if(!m_issueLog.error().isEmpty()) {saveError=m_issueLog.error();complete=false;summary["recording_completed_normally"]=false;summary["issue_log_error"]=saveError;}
    for(const auto &name:{"exposure_summary.json","summary.json"}) {
        QSaveFile output(QDir(m_recordDirectory).filePath(name));const auto bytes=QJsonDocument(summary).toJson();
        if(!output.open(QIODevice::WriteOnly)||output.write(bytes)!=bytes.size()||!output.commit())saveError=QStringLiteral("录制摘要写入失败");
    }
    QString status=complete&&saveError.isEmpty()?QStringLiteral("保存完成"):QStringLiteral("录制已结束，请检查摘要中的异常");
    status+=QStringLiteral(" · %1 帧 · %2").arg(video.written).arg(m_recordDirectory);
    if(!m_recordStopReason.isEmpty())status+=QStringLiteral(" · 停止原因：")+m_recordStopReason;
    status+=cycleCheck?QStringLiteral(" · 完整周期均对应1帧（同源条件）"):QStringLiteral(" · 周期对应存在异常或覆盖不足，请查 cycle_validation.jsonl");
    if(!video.error.isEmpty())status+=" · "+video.error;
    if(!saveError.isEmpty())status+=" · "+saveError;
    m_recordDirectory.clear();m_deviceDirectory.clear();m_finishingRecording=false;m_epoch->setEnabled(true);m_record->setText(QStringLiteral("开始文本采集"));
    m_record->setEnabled(canRecord());m_recordInfo->setText(status);emit recordingChanged(false,false,status);emit message(status);
}
void SyncPanel::exportFrame(const Protocol::FrameMetadata &) {
    // Full-rate original samples and their headers are recorded together by
    // VideoRecorder, before either the preview or GUI history can drop frames.
}
void SyncPanel::importJpeg() {
    if(recordingBusy()){emit message(QStringLiteral("请先停止录制再导入图片"));return;}
    const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("打开单个原始 JPEG / MJPG 首帧"),{},"JPEG / MJPG (*.jpg *.jpeg *.mjpg *.mjpeg *.bin);;All files (*)"); if(path.isEmpty()) return;
    QFile file(path); if(!file.open(QIODevice::ReadOnly)) {emit message(file.errorString()); return;}
    auto bytes=file.read(32*1024*1024); const int start=bytes.indexOf(QByteArray::fromHex("ffd8"));
    if(start<0||start>65536) {emit message(QStringLiteral("文件起始部分未找到 JPEG SOI")); return;}
    bytes.remove(0,start); emit jpegImported(bytes);
}
