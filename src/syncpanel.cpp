#include "syncpanel.h"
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
QString utc(const QJsonObject &record) {return record["utc_valid"].toBool()?Protocol::utcText(record["utc_unix_us"].toInteger()):QStringLiteral("UTC 无效 / 旧协议未提供");}
QString axes(const QJsonArray &values) {
    if(values.size()!=3) return QStringLiteral("—");
    return QStringLiteral("X %1    Y %2    Z %3").arg(values[0].toDouble(),0,'f',4).arg(values[1].toDouble(),0,'f',4).arg(values[2].toDouble(),0,'f',4);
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
    auto *serialRow=new QHBoxLayout;
    m_port=new QComboBox; m_port->setEditable(true); m_port->setMinimumContentsLength(12); m_port->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_baud=new QComboBox; m_baud->setEditable(true); m_baud->setMinimumWidth(120); m_baud->addItems({"115200","460800","921600","1000000","1500000","2000000","3000000"}); m_baud->setCurrentText("1000000");
    auto *refresh=new QPushButton(QStringLiteral("刷新串口")); m_connect=new QPushButton(QStringLiteral("连接串口")); m_disconnect=new QPushButton(QStringLiteral("断开串口")); m_disconnect->setEnabled(false);
    m_replay=new QPushButton(QStringLiteral("回放串口文件"));
    serialRow->addWidget(m_port,1); serialRow->addWidget(m_baud); serialRow->addWidget(refresh); serialRow->addWidget(m_connect); serialRow->addWidget(m_disconnect); serialRow->addWidget(m_replay); root->addLayout(serialRow);
    auto *recordRow=new QHBoxLayout; m_record=new QPushButton(QStringLiteral("开始录制")); m_record->setObjectName("recordSessionButton"); m_recordInfo=infoLabel(); m_recordInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); m_recordInfo->setMinimumWidth(80); m_recordInfo->setText(QStringLiteral("同步录制：原始 MJPG 视频、完整 IMU、时间戳和逐秒帧数"));
    m_epoch=new QComboBox; m_epoch->addItem(QStringLiteral("PPS1 起点：2000-01-01")); m_epoch->addItem(QStringLiteral("PPS1 起点：Unix 1970"));
    auto *readJpeg=new QPushButton(QStringLiteral("打开 JPEG 帧"));
    recordRow->addWidget(m_record); recordRow->addWidget(m_recordInfo,1); recordRow->addWidget(m_epoch); recordRow->addWidget(readJpeg); root->addLayout(recordRow);
    m_serialInfo=infoLabel(); root->addWidget(m_serialInfo);
    m_tabs=new QTabWidget; root->addWidget(m_tabs,1);
    auto *dashboard=new QWidget; auto *dash=new QVBoxLayout(dashboard);
    auto *top=new QHBoxLayout;
    auto *imuBox=new QGroupBox(QStringLiteral("IMU · 带时间戳六轴数据")); auto *imuLayout=new QVBoxLayout(imuBox); m_imuInfo=infoLabel(); imuLayout->addWidget(m_imuInfo); top->addWidget(imuBox,1);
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
    auto *plotShortcut=new QPushButton(QStringLiteral("查看实时曲线 →")); dash->insertWidget(0,plotShortcut);
    auto *pageScroll=new QScrollArea; pageScroll->setWidgetResizable(true); pageScroll->setFrameShape(QFrame::NoFrame); m_plotPage=pageScroll;
    auto *pageContents=new QWidget; pageScroll->setWidget(pageContents);
    auto *pageRoot=new QVBoxLayout(pageContents); pageRoot->setContentsMargins(2,2,2,2); pageRoot->setSizeConstraint(QLayout::SetMinimumSize);
    auto *plotScroll=new QScrollArea; plotScroll->setWidgetResizable(true);
    plotScroll->setMinimumHeight(260);
    auto *plotContents=new QWidget; plotScroll->setWidget(plotContents); auto *plotRoot=new QVBoxLayout(plotContents);
    auto *plotBar=new QHBoxLayout; auto *window=new QComboBox;
    for(int seconds:{1,5,10,30}) window->addItem(QStringLiteral("预设：%1 秒").arg(seconds),seconds);
    window->setCurrentIndex(1);
    auto *pause=new QPushButton(QStringLiteral("暂停绘图")); pause->setCheckable(true); pause->setObjectName("pauseTimelineDrawing");
    auto *clear=new QPushButton(QStringLiteral("清空曲线")); m_plotInfo=infoLabel();
    auto *live=new QPushButton(QStringLiteral("回到实时")); live->setObjectName("resumeLiveTimeline");
    live->setStyleSheet("background:#157bd1; color:white; font-weight:600;");
    m_viewState=infoLabel(); m_viewState->setObjectName("timelineFollowState");
    plotBar->addWidget(window); plotBar->addWidget(pause); plotBar->addWidget(live); plotBar->addWidget(clear);
    plotBar->addWidget(m_viewState); plotBar->addWidget(m_plotInfo,1); pageRoot->addLayout(plotBar);
    auto *grid=new QGridLayout;
    m_accelPlot=new TelemetryPlot(QStringLiteral("加速度"),"g",{"X","Y","Z"});
    m_gyroPlot=new TelemetryPlot(QStringLiteral("角速度"),QStringLiteral("°/s"),{"X","Y","Z"});
    m_timeline=new TimestampTimeline; m_timeline->setObjectName("timestampTimeline"); m_edgePlot=m_timeline;
    m_framePlot=new TelemetryPlot(QStringLiteral("视频帧时间"),"ms",{QStringLiteral("设备帧间隔"),QStringLiteral("IMU − 视频")});
    auto *axisRow=new QHBoxLayout; m_timelineDomain=new QComboBox;
    m_timelineDomain->addItems({QStringLiteral("横轴：设备 UTC"),QStringLiteral("横轴：主机接收时间")});
    m_timelineInfo=infoLabel(); m_timelineInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    axisRow->addWidget(m_timelineDomain); axisRow->addWidget(m_timelineInfo,1); pageRoot->addLayout(axisRow);
    connect(m_timelineDomain,&QComboBox::currentIndexChanged,this,[this](int index){m_timeline->setHostArrival(index==1); m_timelineInfo->setText(m_timeline->status());});
    m_timelineInfo->setText(m_timeline->status());
    auto *showMidpoints=new QCheckBox(QStringLiteral("曝光中点")); showMidpoints->setChecked(true);
    axisRow->insertWidget(1,showMidpoints);
    connect(showMidpoints,&QCheckBox::toggled,this,[this](bool shown){m_timeline->setShowExposureMidpoints(shown);});
    auto *latestBox=new QGroupBox(QStringLiteral("最新接收设备 UTC · 与历史浏览 / 暂停独立"));
    auto *latestLayout=new QHBoxLayout(latestBox);
    const QStringList latestColors={"#79ed9b","#52d6fa","#ffbf69"};
    for(int i=0;i<3;++i) {
        auto *card=new QWidget; auto *cardLayout=new QVBoxLayout(card); cardLayout->setContentsMargins(3,0,3,0);
        m_latestTimes[i]=infoLabel(); m_latestTimes[i]->setObjectName(QStringLiteral("latestTimestamp%1").arg(i));
        m_latestTimes[i]->setStyleSheet(QStringLiteral("color:%1; font-family:Consolas,'Microsoft YaHei UI'; font-size:13px;").arg(latestColors[i]));
        m_latestTimes[i]->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        m_latestTimes[i]->setMinimumHeight(m_latestTimes[i]->fontMetrics().lineSpacing()*3+8);
        m_latestTimes[i]->setText(QStringLiteral("等待数据")); cardLayout->addWidget(m_latestTimes[i]); latestLayout->addWidget(card,1);
    }
    pageRoot->addWidget(latestBox);
    m_deltaInfo=infoLabel(); m_deltaInfo->setObjectName("frameFallDelta");
    m_deltaInfo->setStyleSheet("color:#a7efb6; font-size:14px; padding:6px; background:#10283a;");
    m_deltaInfo->setText(m_timeline->comparisonText().section('\n',0,0)); pageRoot->addWidget(m_deltaInfo);
    m_cursorInfo=infoLabel(); m_cursorInfo->setObjectName("timelineInspection"); m_cursorInfo->setMinimumHeight(44);
    m_cursorInfo->setStyleSheet("background:#102337; padding:4px; color:#c2d9ee;");
    const QString inspectionHint=QStringLiteral("指向沿或帧查看此处详情；滚轮缩放，拖动看历史，点击“回到实时”恢复。时间戳不会再弹窗遮挡。");
    m_cursorInfo->setText(inspectionHint);
    auto *inspectionScroll=new QScrollArea; inspectionScroll->setWidgetResizable(true); inspectionScroll->setFrameShape(QFrame::NoFrame);
    inspectionScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    inspectionScroll->setFixedHeight(m_cursorInfo->fontMetrics().lineSpacing()*6+16); inspectionScroll->setWidget(m_cursorInfo);
    pageRoot->addWidget(inspectionScroll);
    m_timeline->setInspectionHandler([this,inspectionHint](const QString &text){
        const auto value=text.isEmpty()?inspectionHint:text;
        if(m_cursorInfo->text()!=value) m_cursorInfo->setText(value);
        m_cursorInfo->setMinimumHeight(qMax(m_cursorInfo->heightForWidth(qMax(1,m_cursorInfo->width())),
            int(value.count('\n')+1)*m_cursorInfo->fontMetrics().lineSpacing()+12));
    });
    pageRoot->addWidget(plotScroll,1);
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
    grid->addWidget(m_edgePlot,0,0,1,2); grid->addWidget(eventsBox,1,0,1,2);
    grid->addWidget(m_accelPlot,2,0); grid->addWidget(m_gyroPlot,2,1); grid->addWidget(m_framePlot,3,0,1,2); plotRoot->addLayout(grid,1);
    auto *plotNote=new QLabel(QStringLiteral("滚轮缩放、左键拖动、双击恢复最新位置。合并图横轴为所选时钟的时间戳；绿色竖线/帧号为视频事件。其他图仍用相对时间。暂停只冻结图形，采集和记录继续；IMU − 视频含链路延迟，不代表曝光同步精度。"));
    plotNote->setWordWrap(true); plotNote->setObjectName("hint"); plotRoot->addWidget(plotNote);
    m_tabs->addTab(m_plotPage,QStringLiteral("实时曲线"));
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
    connect(m_epoch,&QComboBox::currentIndexChanged,this,[this]{
        m_framePlot->clear(); m_frameOriginUs=-1; m_lastFrameUs=-1; m_frameSession=0;
        resetExposure(); m_calibration.invalidate(QStringLiteral("PPS1纪元改变")); m_timeline->setEpoch2000(epoch2000()); m_eventModel->setEpoch2000(epoch2000()); updateFrameInfo(); emit displayOptionsChanged();
    });
    connect(&m_poll,&QTimer::timeout,this,&SyncPanel::poll); m_poll.setTimerType(Qt::PreciseTimer); m_poll.start(16); refreshPorts();
}
SyncPanel::~SyncPanel() {
    m_poll.stop();stopRecording(QStringLiteral("窗口关闭"));m_serial.stop();m_serial.wait();
    while(m_capture->recorder().state().active) QThread::msleep(5);
    finishRecording();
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
bool SyncPanel::startSerial() {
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
    resetPlots(); resetExposure(); m_calibration.invalidate(QStringLiteral("串口连接变化")); return m_serial.begin(port,baud);
}
void SyncPanel::importSerial() {
    if(recordingBusy()) {emit message(QStringLiteral("录制期间不能回放文件"));return;}
    if(m_serial.isRunning()) {emit message(QStringLiteral("请先断开串口或等待当前回放结束")); return;}
    const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("回放原始串口二进制文件"),{},"Binary (*.bin);;All files (*)"); if(path.isEmpty()) return;
    replayFile(path);
}
void SyncPanel::replayFile(const QString &path) {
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
void SyncPanel::cameraDisconnected() {stopRecording(QStringLiteral("相机断开"));m_hasPreview=false; m_calibration.invalidate(QStringLiteral("相机连接变化")); updateFrameInfo();}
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
    return {{"frame",metadata.json(epoch2000())},{"latest_imu",serial.imu},{"pair",pairInfo(metadata)},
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
void SyncPanel::showExposure() {m_tabs->setCurrentWidget(m_exposurePage);}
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
        if(!m_recordDirectory.isEmpty()&&row.value("frame_host_ns").toInteger()>=m_recordStartNs) {
            for(int i=0;i<fields.size();++i) {
                if(i) midpointBytes+=',';
                const auto value=row.value(fields[i]);
                midpointBytes+=csvCell(value.isString()?value.toString():value.isBool()?(value.toBool()?"1":"0"):value.isDouble()?QString::number(value.toDouble(),'g',17):QString());
            }
            midpointBytes+='\n';
        }
        if(!m_recordDirectory.isEmpty()&&row.value("frame_host_ns").toInteger()>=m_recordStartNs) bytes+=QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n';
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
    auto model=m_calibration.summary(); model["application_version"]="0.8.4";
    model["camera_context"]=m_cameraContext?m_cameraContext():QJsonObject();
    model["saved_at_utc"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QSaveFile output(path); const auto bytes=QJsonDocument(model).toJson();
    emit message(output.open(QIODevice::WriteOnly)&&output.write(bytes)==bytes.size()&&output.commit()?
        QStringLiteral("曝光中点标定结果已保存：")+path:QStringLiteral("标定结果保存失败"));
}
QJsonObject SyncPanel::midpointDisplayCheck(const QVector<QJsonObject> &edges,const QVector<Protocol::FrameMetadata> &frames) {
    resetExposure(); m_midpointSamples->setValue(8); m_calibration.start(8,50,0);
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
    auto sorted=edges; std::stable_sort(sorted.begin(),sorted.end(),[](const QJsonObject &a,const QJsonObject &b){return a.value("host_mono_ns").toInteger()<b.value("host_mono_ns").toInteger();});
    for(const auto &edge:sorted) m_exposure.edge(edge);
    for(const auto &frame:frames) m_exposure.frame(frame,epoch2000());
    m_exposure.advance(frames.isEmpty()?0:frames.back().receivedNs,true); collectExposureResults();
    if(!frames.isEmpty()) {m_preview=frames.back(); m_hasPreview=true; m_filePreview=false;}
    updateMidpointDisplays(); updateExposure();
    m_midpointCsv.close(); m_exposureLog.close(); m_recordDirectory.clear();
    QFile csv(recording.filePath("exposure_midpoints.csv")); QByteArray csvBytes;
    if(csv.open(QIODevice::ReadOnly)) csvBytes=csv.readAll();
    const bool csvPassed=filesOpened&&csvBytes.count('\n')==frames.size()*2+1&&csvBytes.contains("exposure_midpoint_unix_ns")&&csvBytes.contains("calibrated_frame_unix_ns")&&csvBytes.contains("500Z");
    return {{"calibration",m_calibration.summary()},{"midpoint_markers",m_timeline->midpointCount()},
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
void SyncPanel::poll() {
    const qint64 workStart=Protocol::monotonicNs();
    auto serial=m_serial.snapshot(); const bool running=m_serial.isRunning();
    const auto edgeBatch=m_serial.takeExposureEdges();
    for(const auto &edge:edgeBatch) if(edge.value("receive_source")=="serial_live") {
        m_calibration.observeSerialEpoch(quint32(edge.value("epoch").toInteger())); m_exposure.edge(edge);
    }
    const double nan=std::numeric_limits<double>::quiet_NaN();
    for(const auto &sample:m_serial.takePlotSamples()) {
        if(m_havePlotEpoch&&sample.epoch!=m_plotEpoch) resetPlots();
        m_havePlotEpoch=true; m_plotEpoch=sample.epoch;
        if(sample.channel<0) {
            if(m_imuOriginUs<0) m_imuOriginUs=sample.deviceUs;
            const double t=(sample.deviceUs-m_imuOriginUs)/1e6;
            m_accelPlot->append(t,{sample.values[0],sample.values[1],sample.values[2]},sample.gap);
            m_gyroPlot->append(t,{sample.values[3],sample.values[4],sample.values[5]},sample.gap);
            if(m_overviewAccel)m_overviewAccel->append(t,{sample.values[0],sample.values[1],sample.values[2]},sample.gap);
            if(m_overviewGyro)m_overviewGyro->append(t,{sample.values[3],sample.values[4],sample.values[5]},sample.gap);
        }
    }
    for(const auto &edge:edgeBatch) m_timeline->addEdge(edge);
    const auto metadataBatch=m_capture->takeMetadata();
    m_eventModel->append(edgeBatch,metadataBatch);
    for(const auto &metadata:metadataBatch) {
        if(metadata.frameTimeValid&&!metadata.referenceOnly) {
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
        m_calibration.observeFrame(metadata,epoch2000());
        m_timeline->addFrame(metadata);
        m_exposure.frame(metadata,epoch2000());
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
        const auto pair=pairInfo(metadata);
        m_framePlot->append((us-m_frameOriginUs)/1e6,{m_lastFrameUs>=0?(us-m_lastFrameUs)/1000.0:nan,pair["state"]=="receive_paired"?pair["imu_minus_video_ms"].toDouble():nan,nan});
        m_lastFrameUs=us;
    }
    m_exposure.advance(Protocol::monotonicNs()); collectExposureResults();
    if(m_calibrationRewarmNs>0&&!m_finishingRecording&&m_calibrationWanted&&m_midpointConfirmed->isChecked()&&
       Protocol::monotonicNs()-m_calibrationRewarmNs>3000000000LL&&m_calibrationAutoRestarts<20) {
        ++m_calibrationAutoRestarts;m_calibrationRewarmNs=0;
        m_calibration.start(m_midpointSamples->value(),m_midpointSpread->value(),Protocol::monotonicNs());
        updateMidpointDisplays();
        emit message(QStringLiteral("设备时间恢复稳定，已自动重新开始曝光中点标定（第 %1 次）。").arg(m_calibrationAutoRestarts));
    }
    // Follow incoming frame headers even while video decompression is paused.
    if(!metadataBatch.isEmpty()&&m_capture->running()) {m_preview=metadataBatch.back(); m_filePreview=false; m_hasPreview=true;}
    if(isVisible()&&m_tabs->currentWidget()==m_plotPage) for(auto *plot:{m_accelPlot,m_gyroPlot,m_edgePlot,m_framePlot}) plot->update();

    m_connect->setEnabled(!running&&!recordingBusy());m_disconnect->setEnabled(running&&!m_finishingRecording);
    m_replay->setEnabled(!running&&!recordingBusy());m_port->setEnabled(!running&&!recordingBusy());m_baud->setEnabled(!running&&!recordingBusy());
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
    const qint64 now=Protocol::monotonicNs();
    if(m_lastPollNs) m_uiIntervalMs=(now-m_lastPollNs)/1e6;
    m_lastPollNs=now;
    if(m_rateStartNs==0) m_rateStartNs=now;
    if(now-m_rateStartNs>=1000000000LL) {m_imuRate=(serial.imuCount-m_lastImus)*1e9/(now-m_rateStartNs); m_rateStartNs=now; m_lastImus=serial.imuCount;}
    updateImuOverview(serial,now);
    // Camera preview remains responsive when the synchronization tab is hidden:
    // keep receiving/recording, but defer table allocation and label layouts.
    if(isVisible()&&now-m_lastTextNs>=20000000LL) {
    m_lastTextNs=now;
    serial=m_serial.snapshot(); // Latest published values, after analysis work.
    const QString state=serial.replay?running?QStringLiteral("文件回放中"):QStringLiteral("文件回放 / 末次数据"):serial.connected?QStringLiteral("串口已连接"):QStringLiteral("串口未连接 / 末次数据");
    m_serialInfo->setText(QStringLiteral("%1 · 字节 %2 · IMU %3 · 边沿 %4 · 状态 %5 · CRC错误 %6 · IMU缺口 %7 · 边沿缺口 %8 · 待组帧 %9 B")
        .arg(state).arg(serial.bytes).arg(serial.imuCount).arg(serial.edgeCount).arg(serial.statusCount).arg(serial.badCrc).arg(serial.imuGaps).arg(serial.edgeGaps).arg(serial.pending));
    const QString diagnostics=QStringLiteral("解析 %1 ms / 峰值 %2 ms · 处理 %3 ms · 驱动积压 %4 B / 峰值 %5 B · 溢出 %6 · 数据距今 %7 ms · 界面间隔 %8 ms / 耗时 %9 ms")
        .arg(serial.parseMs,0,'f',2).arg(serial.maxParseMs,0,'f',2).arg(serial.processingMs,0,'f',2)
        .arg(serial.driverQueued).arg(serial.maxDriverQueued).arg(serial.driverOverruns)
        .arg(serial.lastReceiveNs?qMax(qint64(0),now-serial.lastReceiveNs)/1e6:0,0,'f',1).arg(m_uiIntervalMs,0,'f',1).arg(m_uiWorkMs,0,'f',1);
    m_serialInfo->setText(m_serialInfo->text()+"\n"+diagnostics);
    m_serialInfo->setText(m_serialInfo->text()+QStringLiteral(" · 读取 %1 ms / %2 B · 发布距今 %3 ms")
        .arg(serial.readMs,0,'f',1).arg(serial.lastBatchBytes)
        .arg(serial.publishedNs?qMax(qint64(0),now-serial.publishedNs)/1e6:0,0,'f',1));
    m_plotInfo->setText(serial.replay?QStringLiteral("文件回放 · 非实时采集"):QStringLiteral("IMU %1 Hz · 曲线缓存丢弃 %2 · 后台解码 %3 ms").arg(m_imuRate,0,'f',1).arg(serial.plotDropped).arg(m_capture->decodeMs(),0,'f',1));
    if(m_tabs->currentWidget()==m_plotPage) {
        m_deltaInfo->setText((m_timeline->isPaused()?QStringLiteral("冻结图表 · "):QStringLiteral("最新接收 · "))+
            m_timeline->comparisonText().section('\n',0,0));
        auto latest=m_timeline->latestTimestampTexts();
        for(int ch=0;ch<2;++ch) if(m_latestMidpoints[ch].value("midpoint_available").toBool())
            latest[ch+1]+=QStringLiteral("\n◇ ")+m_latestMidpoints[ch].value("exposure_midpoint_utc").toString();
        for(int i=0;i<3;++i) if(m_latestTimes[i]->text()!=latest[i]) m_latestTimes[i]->setText(latest[i]);
        QStringList midpointSummary;
        for(int ch=0;ch<2;++ch) if(m_latestMidpoints[ch].value("midpoint_available").toBool())
            midpointSummary.append(QStringLiteral("%1 帧#%2 · 原始−中点 %3 μs").arg(ch==0?"PA15":"PB3")
                .arg(m_latestMidpoints[ch].value("frame_seq").toInteger()).arg(m_latestMidpoints[ch].value("raw_minus_midpoint_us").toDouble(),0,'f',3));
        if(!midpointSummary.isEmpty()) m_deltaInfo->setText(QStringLiteral("◇ 中点对应帧：")+midpointSummary.join(QStringLiteral(" | ")));
        const auto mode=m_timeline->isPaused()?QStringLiteral("图表已暂停（上方仍为最新接收）"):
            m_timeline->followsLatest()?QStringLiteral("正在实时跟随"):QStringLiteral("历史浏览 · 点击回到实时");
        m_viewState->setText(mode+QStringLiteral(" · %1 ms").arg(m_timeline->timeWindow()*1000,0,'g',4));
        m_viewState->setStyleSheet(m_timeline->followsLatest()&&!m_timeline->isPaused()?
            "color:#58d7ba; font-weight:600;":"color:#ffbf69; font-weight:600;");
    }
    m_timelineInfo->setText((!serial.connected&&!serial.replay?QStringLiteral("串口未连接 / 末次数据。 "):QString())+m_timeline->status());
    if(!serial.error.isEmpty()) m_serialInfo->setText(m_serialInfo->text()+"\n"+serial.error);
    if(m_capture->metadataDrops()) m_serialInfo->setText(m_serialInfo->text()+QStringLiteral(" · 帧头队列丢弃 %1").arg(m_capture->metadataDrops()));
    if(serial.imuCount>0&&!serial.imu.isEmpty()) {
        const auto &imu=serial.imu;
        const QString rateText=serial.replay?QStringLiteral("文件回放，不计算实时频率"):serial.connected?QStringLiteral("%1 Hz").arg(m_imuRate,0,'f',1):QStringLiteral("已断开 / 末次数据");
        m_imuInfo->setText(QStringLiteral("UTC：%1\n序号：%2 · MCU %3 μs\n加速度 g：%4\n角速度 °/s：%5\n温度：%6 °C · ODR %7 Hz\n来源：%8 · %9\n接收状态：%10")
            .arg(utc(imu)).arg(imu["seq"].toInt()).arg(imu["device_time_us"].toInteger()).arg(axes(imu["accel_g"].toArray()),axes(imu["gyro_dps"].toArray()))
            .arg(imu["temperature_c"].toDouble(),0,'f',2).arg(imu["odr_hz"].toInt())
            .arg(imu["simulated"].toBool()?QStringLiteral("模拟 UTC"):imu["utc_valid"].toBool()?QStringLiteral("外部/未指定"):QStringLiteral("无有效 UTC"),
                 imu["drdy_timestamp_valid"].toBool()?QStringLiteral("DRDY 中断时间"):QStringLiteral("轮询/未提供"))
            .arg(rateText));
    }
    QStringList channels;
    for(const auto &value:serial.status["channels"].toArray()) {const auto c=value.toObject(); channels<< (c["valid"].toBool()?QStringLiteral("%1：%2 Hz · 高 %3 μs · 占空比 %4 %").arg(c["name"].toString()).arg(c["frequency_hz"].toDouble(),0,'f',2).arg(c["high_us"].toDouble(),0,'f',3).arg(c["duty_percent"].toDouble(),0,'f',2):c["name"].toString()+QStringLiteral("：状态未有效"));}
    m_channelInfo->setText(channels.isEmpty()?(serial.edgeCount?QStringLiteral("已收到逐沿事件；等待 A55A 状态包以显示周期与占空比"):QStringLiteral("等待 A55B 边沿包 / A55A 状态包；旧固件没有逐沿包时不生成事件")):channels.join('\n'));
    // Heavier tables have independent refresh limits; the latest-value labels
    // no longer wait for a 100 ms whole-dashboard refresh.
    if(m_tabs->currentIndex()==0&&now-m_lastEdgeViewNs>=100000000LL) {
        m_lastEdgeViewNs=now; updateEdges(serial);
    }
    if(m_tabs->currentWidget()==m_plotPage&&now-m_lastEventViewNs>=100000000LL&&m_eventRevision!=m_eventModel->revision()) {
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
            if(m_diskFreeBytes>=0&&m_diskFreeBytes<2LL*1024*1024*1024)
                stopRecording(QStringLiteral("磁盘剩余空间不足 2 GiB，已安全停止录制"));
        }
    }
    if(recordingBusy()&&!m_finishingRecording&&now-m_recordStatusNs>=250000000LL) {
        m_recordStatusNs=now;const auto video=m_capture->recorder().state();
        const auto text=QStringLiteral("录制 %1 s · 已保存 %2 帧 · 缓存 %3 MB · 磁盘剩余 %4 GB · %5")
            .arg((now-m_recordStartNs)/1e9,0,'f',1).arg(video.written).arg(video.queuedBytes/1048576.0,0,'f',1)
            .arg(m_diskFreeBytes>=0?QString::number(m_diskFreeBytes/1073741824.0,'f',1):QStringLiteral("—")).arg(m_recordDirectory);
        m_recordInfo->setText(text);emit recordingChanged(true,false,text);
    }
    if(!serial.recordError.isEmpty()&&serial.recordError!=m_reportedError){m_reportedError=serial.recordError;emit message(serial.recordError);stopRecording(serial.recordError);}
}
QWidget *SyncPanel::createImuOverview(QWidget *parent) {
    if(m_overview)return m_overview;
    auto *box=new QGroupBox(QStringLiteral("IMU 实时数据 / 曲线"),parent);box->setObjectName("imuOverview");m_overview=box;
    auto *layout=new QVBoxLayout(box);layout->setContentsMargins(8,18,8,8);layout->setSpacing(6);
    m_overviewText=infoLabel();m_overviewText->setObjectName("imuOverviewValues");
    m_overviewText->setText(QStringLiteral("等待实时 IMU 数据\n加速度 g：X —  Y —  Z —\n角速度 °/s：X —  Y —  Z —\nUTC：—"));
    m_overviewText->setStyleSheet("font-family:Consolas,'Microsoft YaHei UI';font-size:11px;");
    m_overviewText->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);layout->addWidget(m_overviewText);
    auto *tabs=new QTabWidget;tabs->setObjectName("imuOverviewPlots");
    m_overviewAccel=new TelemetryPlot(QStringLiteral("加速度"),"g",{"X","Y","Z"});m_overviewAccel->setObjectName("imuOverviewAccel");
    m_overviewGyro=new TelemetryPlot(QStringLiteral("角速度"),QStringLiteral("°/s"),{"X","Y","Z"});m_overviewGyro->setObjectName("imuOverviewGyro");
    for(auto *plot:{m_overviewAccel,m_overviewGyro}){plot->setMinimumSize(260,145);plot->setWindow(5);}
    tabs->addTab(m_overviewAccel,QStringLiteral("加速度"));tabs->addTab(m_overviewGyro,QStringLiteral("角速度"));
    layout->addWidget(tabs,1);return box;
}
void SyncPanel::updateImuOverview(const SerialSnapshot &serial,qint64 now) {
    if(!m_overview||!m_overview->isVisible()||now-m_lastOverviewNs<50000000LL)return;
    m_lastOverviewNs=now;
    if(serial.imuCount>0&&!serial.imu.isEmpty()) {
        const auto &imu=serial.imu;
        const auto state=serial.replay?QStringLiteral("文件回放 / 末次数据"):
            serial.connected?QStringLiteral("实时 %1 Hz").arg(m_imuRate,0,'f',1):QStringLiteral("已断开 / 末次数据");
        m_overviewText->setText(QStringLiteral("%1 · #%2 · %3 °C\n加速度 g：%4\n角速度 °/s：%5\nUTC：%6\n%7 · 累计 %8 条")
            .arg(state).arg(imu.value("seq").toInt()).arg(imu.value("temperature_c").toDouble(),0,'f',1)
            .arg(axes(imu.value("accel_g").toArray()),axes(imu.value("gyro_dps").toArray()),utc(imu))
            .arg(imu.value("simulated").toBool()?QStringLiteral("模拟 UTC"):QStringLiteral("设备 UTC")).arg(serial.imuCount));
    }
    for(auto *plot:{m_overviewAccel,m_overviewGyro})if(plot->isVisible())plot->update();
}
QJsonObject SyncPanel::imuOverviewInfo() const {
    return {{"available",m_overview!=nullptr},{"accel_samples",m_overviewAccel?qint64(m_overviewAccel->sampleCount()):0},
        {"gyro_samples",m_overviewGyro?qint64(m_overviewGyro->sampleCount()):0},{"text",m_overviewText?m_overviewText->text():QString()}};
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
    const auto serial=m_serial.snapshot();const auto now=Protocol::monotonicNs();
    return !recordingBusy()&&!m_capture->recorder().state().active&&m_capture->running()&&m_capture->count()>0&&
        serial.connected&&!serial.replay&&serial.imuCount>0&&serial.lastReceiveNs>0&&
        now-serial.lastReceiveNs<1000000000LL&&now-m_capture->lastReceiveNs()<1000000000LL;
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
    if(freeBytes>=0&&freeBytes<8LL*1024*1024*1024) {
        emit message(QStringLiteral("录制目录剩余空间不足 8 GiB（当前 %1 GiB），请更换保存位置").arg(freeBytes/1073741824.0,0,'f',1));return;
    }
    const auto nowStamp=QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString name="WIT_Sync_"+QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")+'_'+QUuid::createUuid().toString(QUuid::WithoutBraces).left(6);
    const QString path=QDir(parent).filePath(name);
    const QString deviceFolder=QStringLiteral("StereoCam_%1_%2").arg(deviceFolderTag(camera),nowStamp);
    const QString devicePath=QDir(path).filePath(deviceFolder);
    if(!QDir().mkpath(devicePath)){emit message(QStringLiteral("录制目录创建失败"));return;}
    m_deviceDirectory=devicePath;
    m_midpointCsv.setFileName(QDir(devicePath).filePath("exposure_midpoints.csv"));
    m_exposureLog.setFileName(QDir(devicePath).filePath("exposure_comparisons.jsonl"));
    m_discontinuityLog.setFileName(QDir(devicePath).filePath("timeline_discontinuities.csv"));
    if(!m_discontinuityLog.open(QIODevice::WriteOnly)) {m_discontinuityLog.close();m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();emit message(QStringLiteral("时间跳变日志无法创建"));return;}
    m_discontinuityLog.write("host_mono_ns,local_receive_index,frame_seq,from_utc,to_utc,delta_us,action\n");
    if(!m_midpointCsv.open(QIODevice::WriteOnly)||!m_exposureLog.open(QIODevice::WriteOnly)) {
        m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();emit message(QStringLiteral("曝光记录文件无法创建"));return;
    }
    const auto heading=midpointFields.join(',').toUtf8()+'\n';
    if(m_midpointCsv.write(heading)!=heading.size()){m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();emit message(QStringLiteral("中点CSV初始化失败"));return;}
    const auto calibrationSnapshot=m_calibration.summary();
    bool calibrationAutostart=true;
    for(const auto &value:calibrationSnapshot.value("channels").toArray()) {
        const auto channelState=value.toObject().value("state").toString();
        if(channelState==QStringLiteral("collecting")||channelState==QStringLiteral("ready")) calibrationAutostart=false;
    }
    const auto startNs=Protocol::monotonicNs();
    VideoRecorder::Options options;options.directory=devicePath;options.size={format.value("width").toInt(),format.value("height").toInt()};
    options.nominalFps=format.value("target_fps").toDouble(60);options.epoch2000=epoch2000();options.startNs=startNs;
    QJsonArray deviceFiles{"video_*.avi","video_summary.json","video_frames.csv","camera_frames.csv","camera_headers.jsonl",
        "fps_per_second.csv","imu.csv","pwm_edges.csv","status.jsonl","raw.bin","exposure_midpoints.csv",
        "exposure_comparisons.jsonl","timeline_discontinuities.csv"};
    QJsonObject device{{"role","head_stereo"},{"name",camera.value("device_name").toString()},
        {"device_id",camera.value("device_id").toString()},{"folder",deviceFolder},
        {"video_format",format},{"files",deviceFiles}};
    QJsonObject session{{"application_version","0.8.4"},{"started_host_mono_ns",startNs},{"camera_context_at_start",camera},
        {"session_directory",path},{"device_directory",devicePath},
        {"layout","session root: session.json / summary.json; each device writes its own subfolder (EGOViewer recordings style)"},
        {"devices",QJsonArray{device}},{"disk_free_bytes_at_start",QString::number(freeBytes)},
        {"serial_port",serial.port},{"serial_baud",serial.baud},{"serial_connected",serial.connected},{"serial_replay",false},
        {"serial_connection_id",qint64(serial.connectionId)},{"pps_epoch",epoch2000()?"2000":"unix"},
        {"exposure_and_clock_confirmed",m_midpointConfirmed->isChecked()},{"midpoint_calibration",m_calibration.summary()},
        {"midpoint_calibration_autostart",calibrationAutostart},{"midpoint_calibration_target_samples",m_midpointSamples->value()},
        {"midpoint_calibration_max_p95_minus_p05_us",m_midpointSpread->value()},
        {"clock_alignment_verified",m_midpointConfirmed->isChecked()},{"frame_timestamp_event_confirmed",false},
        {"video_format","AVI MJPG passthrough; automatic 1 GiB segments"},{"video_frame_index_base",0},
        {"timestamp_authority","video_frames.csv / camera_headers.jsonl; AVI playback rate is not sample UTC"},
        {"imu_units","acceleration g; angular velocity deg/s; timestamps integer microseconds"},
        {"note","Shared host start/stop boundaries; serial arrival times describe read batches, not hardware trigger simultaneity"}};
    QSaveFile file(QDir(path).filePath("session.json"));const auto bytes=QJsonDocument(session).toJson();
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit()) {
        m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();emit message(QStringLiteral("录制会话文件初始化失败"));return;
    }
    QString error;if(!m_capture->recorder().start(options,&error)) {
        m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();emit message(error);return;
    }
    resetExposure();m_exposureRecordError.clear();m_serial.takeExposureEdges();m_capture->takeMetadata();
    m_deviceClockLastUs=0;m_deviceClockSession=0;m_deviceTimeJumps=0;m_calibrationAutoRestarts=0;m_calibrationRewarmNs=0;
    m_diskCheckNs=Protocol::monotonicNs();keepAwake(true);
    if(calibrationAutostart) {
        m_calibrationWanted=true;
        m_calibration.start(m_midpointSamples->value(),m_midpointSpread->value(),startNs);updateMidpointDisplays();
        emit message(QStringLiteral("曝光中点标定已随录制自动开始：每路 %1 帧、允许 P95−P05 %2 μs；不满足门限时不会生成固定偏移。")
            .arg(m_midpointSamples->value()).arg(m_midpointSpread->value(),0,'f',1));
    }
    m_recordDirectory=path;m_recordStartNs=startNs;m_recordEndNs=0;m_finishingRecording=false;m_recordStopReason.clear();m_recordSummary={};
    m_recordConnection=serial.connectionId;m_recordMetadataDrops=m_capture->metadataDrops();m_recordInvalidFrames=m_capture->invalidFrames();m_reportedError.clear();
    m_epoch->setEnabled(false);m_serial.setRecordingPath(devicePath,startNs);m_record->setText(QStringLiteral("停止录制"));m_recordInfo->setText(path);
    emit recordingChanged(true,false,QStringLiteral("正在录制：")+path);emit message(QStringLiteral("视频、完整 IMU 与时间戳录制已开始：")+path);
}
void SyncPanel::stopRecording(const QString &reason) {
    if(!recordingBusy()||m_finishingRecording)return;
    m_recordEndNs=Protocol::monotonicNs();m_recordStopReason=reason;
    m_capture->recorder().stop(m_recordEndNs);m_serial.setRecordingPath({},m_recordEndNs);
    for(const auto &edge:m_serial.takeExposureEdges()) if(edge.value("receive_source")=="serial_live") {
        m_calibration.observeSerialEpoch(quint32(edge.value("epoch").toInteger()));m_exposure.edge(edge);
    }
    for(const auto &frame:m_capture->takeMetadata()){m_calibration.observeFrame(frame,epoch2000());m_exposure.frame(frame,epoch2000());}
    m_exposure.advance(m_recordEndNs,true);collectExposureResults();m_recordSummary=m_exposure.summary();
    m_recordSummary["midpoint_calibration"]=m_calibration.summary();m_recordSummary["analysis_log_write_error"]=m_exposureRecordError;
    m_recordSummary["midpoint_calibration_conclusion"]=Exposure::calibrationConclusion(m_recordSummary.value("midpoint_calibration").toObject(),m_recordSummary);
    m_recordSummary["clock_alignment_verified"]=m_midpointConfirmed->isChecked();m_recordSummary["clock_confirmation_basis"]="operator confirmation";
    m_recordSummary["device_directory"]=m_deviceDirectory;m_recordSummary["device_time_jumps"]=qint64(m_deviceTimeJumps);
    m_recordSummary["disk_free_bytes_at_stop"]=QString::number(m_diskFreeBytes);
    m_midpointCsv.close();m_exposureLog.close();m_discontinuityLog.close();keepAwake(false);m_finishingRecording=true;m_record->setEnabled(false);m_record->setText(QStringLiteral("正在保存…"));
    m_recordInfo->setText(QStringLiteral("正在排空视频缓存并完成文件索引，请稍候…"));
    emit recordingChanged(true,true,m_recordInfo->text());emit message(m_recordInfo->text());
}
void SyncPanel::finishRecording() {
    if(!recordingBusy()||!m_finishingRecording)return;
    const auto video=m_capture->recorder().state();const auto serial=m_serial.snapshot();
    if(video.active||(m_serial.isRunning()&&(!serial.recordingPath.isEmpty()||serial.recordingStoppedNs<m_recordEndNs)))return;
    auto summary=m_recordSummary;summary["video"]=video.json();summary["stop_reason"]=m_recordStopReason;
    summary["camera_context_at_stop"]=m_cameraContext?m_cameraContext():QJsonObject();
    summary["serial_crc_errors_connection_total"]=qint64(serial.badCrc);summary["imu_sequence_gaps_connection_total"]=qint64(serial.imuGaps);
    summary["edge_sequence_gaps_connection_total"]=qint64(serial.edgeGaps);summary["driver_overruns_connection_total"]=qint64(serial.driverOverruns);
    summary["exposure_edge_queue_dropped_connection_total"]=qint64(serial.exposureEdgesDropped);
    summary["camera_metadata_queue_dropped"]=qint64(m_capture->metadataDrops()-m_recordMetadataDrops);
    summary["serial_record_error"]=serial.recordError;summary["started_host_mono_ns"]=m_recordStartNs;summary["stopped_host_mono_ns"]=m_recordEndNs;
    summary["invalid_camera_frames"]=qint64(m_capture->invalidFrames()-m_recordInvalidFrames);
    const bool complete=video.json().value("complete").toBool()&&serial.recordError.isEmpty()&&m_exposureRecordError.isEmpty()&&m_recordStopReason.isEmpty();
    summary["recording_completed_normally"]=complete;QString saveError;
    for(const auto &name:{"exposure_summary.json","summary.json"}) {
        QSaveFile output(QDir(m_recordDirectory).filePath(name));const auto bytes=QJsonDocument(summary).toJson();
        if(!output.open(QIODevice::WriteOnly)||output.write(bytes)!=bytes.size()||!output.commit())saveError=QStringLiteral("录制摘要写入失败");
    }
    QString status=complete&&saveError.isEmpty()?QStringLiteral("保存完成"):QStringLiteral("录制已结束，请检查摘要中的异常");
    status+=QStringLiteral(" · %1 帧 · %2").arg(video.written).arg(m_recordDirectory);
    if(!video.error.isEmpty())status+=" · "+video.error;
    if(!saveError.isEmpty())status+=" · "+saveError;
    m_recordDirectory.clear();m_deviceDirectory.clear();m_finishingRecording=false;m_epoch->setEnabled(true);m_record->setText(QStringLiteral("开始录制"));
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
