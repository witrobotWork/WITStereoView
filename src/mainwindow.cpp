#include "mainwindow.h"
#include "streamsettings.h"
#include <QApplication>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGroupBox>
#include <QScrollArea>
#include <QSplitter>
#include <QSpinBox>
#include <QSlider>
#include <QSignalBlocker>
#include <QDateTime>
#include <QFileDialog>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMessageBox>
#include <QVideoFrameFormat>
#include <QSettings>
#include <QAction>
#include <QSaveFile>
#include <QTabWidget>
#include <QCloseEvent>
#include <QStatusBar>
#include <QGridLayout>
#include <QDialogButtonBox>
#include <QDesktopServices>
#include <QUrl>
#include <QPainter>
#include <cmath>
#include <algorithm>

namespace {
QString formatName(const VideoFormat &f) {
    return QStringLiteral("%1 × %2 · MJPG · %3 FPS").arg(f.resolution().width()).arg(f.resolution().height()).arg(f.targetFps,0,'f',0);
}
QJsonObject formatJson(const VideoFormat &f) {
    return {{"width",f.resolution().width()},{"height",f.resolution().height()},
            {"min_fps",f.minFrameRate()},{"max_fps",f.maxFrameRate()},
            {"pixel_format",f.pixelFormat()},{"target_fps",f.targetFps}};
}

}

MainWindow::MainWindow(QWidget *parent,Capture::DriverHooks hooks):QMainWindow(parent),m_capture(hooks),m_syntheticCapture(bool(hooks.open)) {
    setWindowTitle(QStringLiteral("维特智能 · 全局双目相机  |  WIT Stereo View"));
    setWindowIcon(QIcon(":/brand/icon.ico")); resize(1440,920); setMinimumSize(1080,740);
    auto *central=new QWidget; central->setObjectName("workspaceRoot"); auto *root=new QVBoxLayout(central); root->setContentsMargins(18,14,18,0); root->setSpacing(10); setCentralWidget(central);
    auto *header=new QHBoxLayout;
    auto *logo=new QLabel; const QPixmap brand(":/brand/logo.png");
    // The provided image has generous transparent margins. Crop only for the
    // header presentation, retaining the original asset unchanged in resources.
    logo->setPixmap(brand.copy(118,195,550,365).scaled(100,50,Qt::KeepAspectRatio,Qt::SmoothTransformation)); logo->setMinimumWidth(116);
    auto *title=new QLabel(QStringLiteral("全局双目相机 · 文本采集\nWIT STEREO VIEW  /  %1").arg(QCoreApplication::applicationVersion())); title->setObjectName("title");
    m_state=new QLabel(QStringLiteral("●  未连接")); m_state->setObjectName("state");
    header->addWidget(logo); header->addWidget(title); header->addStretch(); header->addWidget(m_state); root->addLayout(header);
    auto *bar=new QHBoxLayout;
    m_device=new QComboBox; m_device->setMinimumWidth(230); m_device->setObjectName("deviceCombo");
    auto *refresh=m_refresh=new QPushButton(QStringLiteral("刷新设备")); m_start=new QPushButton(QStringLiteral("连接相机")); m_start->setObjectName("primary");
    m_startBoth=new QPushButton(QStringLiteral("一键启动")); m_startBoth->setObjectName("startAllButton");
    m_startBoth->setToolTip(QStringLiteral("启动当前相机及 IMU 页选中的串口/波特率；已连接的设备保持连接。这是软件发起连接，不是硬件同步触发。"));
    m_stop=new QPushButton(QStringLiteral("断开")); m_snapshot=new QPushButton(QStringLiteral("保存文本状态"));
    m_recordVideo=new QPushButton(QStringLiteral("开始文本采集"));m_recordVideo->setObjectName("recordVideoButton");
    m_recordVideo->setToolTip(QStringLiteral("保存完整IMU、曝光边沿、帧时间戳、逐秒统计和异常文档；不保存视频和图像"));
    bar->addWidget(new QLabel(QStringLiteral("相机"))); bar->addWidget(m_device,1); bar->addWidget(refresh); bar->addWidget(m_startBoth); bar->addWidget(m_start); bar->addWidget(m_stop); bar->addWidget(m_snapshot);
    m_cameraParameters=new QPushButton(QStringLiteral("相机参数"));m_cameraParameters->setObjectName("cameraParametersButton");bar->addWidget(m_cameraParameters);root->addLayout(bar);
    m_recordBar=new QWidget;m_recordBar->setObjectName("recordingBar");auto *recordLayout=new QVBoxLayout(m_recordBar);recordLayout->setContentsMargins(0,0,0,0);recordLayout->setSpacing(3);
    auto *recordActions=new QHBoxLayout;recordActions->setSpacing(8);
    m_recordDirectoryEdit=new QLineEdit;m_recordDirectoryEdit->setObjectName("recordingDirectory");m_recordDirectoryEdit->setReadOnly(true);
    m_recordDirectoryEdit->setPlaceholderText(QStringLiteral("先选择文本采集和异常报告的保存位置"));m_recordDirectoryEdit->setMinimumWidth(100);
    m_chooseDirectory=new QPushButton(QStringLiteral("选择目录"));m_chooseDirectory->setObjectName("chooseRecordingDirectory");
    auto *openDirectory=new QPushButton(QStringLiteral("打开目录"));openDirectory->setEnabled(false);
    m_recordClock=new QLabel(QStringLiteral("录制时间  00:00:00.0"));m_recordClock->setObjectName("recordingClock");m_recordClock->setMinimumWidth(190);
    m_recordClock->setStyleSheet("color:#218769;font-family:Consolas,'Microsoft YaHei UI';font-size:15px;font-weight:600;padding:4px 6px;");
    recordActions->addWidget(new QLabel(QStringLiteral("保存位置")));recordActions->addWidget(m_recordDirectoryEdit,1);recordActions->addWidget(m_chooseDirectory);recordActions->addWidget(openDirectory);
    recordActions->addWidget(m_recordVideo);recordActions->addWidget(m_recordClock);recordLayout->addLayout(recordActions);
    m_recordingInfo=new QLabel(QStringLiteral("仅保存文本 · 实时预览保留 · 完整 IMU / 曝光边沿 / 帧时间戳 / 逐秒统计 / 异常文档"));
    m_recordingInfo->setObjectName("recordingStatus");m_recordingInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);m_recordingInfo->setMinimumWidth(0);
    m_recordingInfo->setStyleSheet("color:#85909e;font-size:11px;");recordLayout->addWidget(m_recordingInfo);root->addWidget(m_recordBar);
    auto *splitter=new QSplitter; root->addWidget(splitter,1);
    auto *sidebar=new QWidget; sidebar->setMinimumWidth(300); auto *side=new QVBoxLayout(sidebar); side->setContentsMargins(0,0,5,0); side->setSizeConstraint(QLayout::SetMinimumSize);
    auto *streamBox=new QGroupBox(QStringLiteral("视频流配置"));auto *stream=new QGridLayout(streamBox);stream->setHorizontalSpacing(6);stream->setVerticalSpacing(6);
    m_format=new QComboBox;m_format->setObjectName("formatCombo");m_format->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);m_format->setMinimumContentsLength(14);
    stream->addWidget(new QLabel(QStringLiteral("分辨率")),0,0);stream->addWidget(m_format,0,1,1,2);
    auto *encoding=new QLabel(QStringLiteral("MJPG / 60 FPS"));encoding->setObjectName("hint");stream->addWidget(encoding,1,0,1,2);
    auto *apply=m_apply=new QPushButton(QStringLiteral("应用格式"));stream->addWidget(apply,1,2);
    m_layout=new QComboBox;m_layout->addItems({QStringLiteral("自动"),QStringLiteral("双目画面"),QStringLiteral("单目画面")});
    stream->addWidget(new QLabel(QStringLiteral("图像布局")),2,0);stream->addWidget(m_layout,2,1,1,2);
    auto *flags=new QWidget;auto *flagLayout=new QHBoxLayout(flags);flagLayout->setContentsMargins(0,0,0,0);flagLayout->setSpacing(6);
    m_swap=new QCheckBox(QStringLiteral("交换左右目"));m_grid=new QCheckBox(QStringLiteral("对齐参考线"));flagLayout->addWidget(m_swap);flagLayout->addWidget(m_grid);flagLayout->addStretch();stream->addWidget(flags,3,0,1,3);
    auto *formatHint=new QLabel(QStringLiteral("修改分辨率后点击应用"));formatHint->setObjectName("hint");stream->addWidget(formatHint,4,0,1,3);stream->setColumnStretch(1,1);side->addWidget(streamBox);
    m_parameterDialog=new QDialog(this);m_parameterDialog->setObjectName("cameraParametersDialog");m_parameterDialog->setWindowTitle(QStringLiteral("相机参数 · UVC"));
    m_parameterDialog->resize(500,620);m_parameterDialog->setMinimumSize(380,380);m_parameterDialog->setModal(false);
    auto *dialogLayout=new QVBoxLayout(m_parameterDialog);
    auto *params=new QGroupBox(QStringLiteral("相机参数 · UVC")); auto *paramsLayout=new QVBoxLayout(params);
    auto *actions=new QHBoxLayout; auto *read=new QPushButton(QStringLiteral("回读")); auto *native=new QPushButton(QStringLiteral("原生属性页")); actions->addWidget(read); actions->addWidget(native); paramsLayout->addLayout(actions);
    auto *profiles=new QHBoxLayout; auto *save=new QPushButton(QStringLiteral("保存参数")); auto *load=new QPushButton(QStringLiteral("载入参数")); profiles->addWidget(save); profiles->addWidget(load); paramsLayout->addLayout(profiles);
    auto *scroll=new QScrollArea; scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame); scroll->setMinimumHeight(180);
    m_controlBody=new QWidget; m_controlLayout=new QVBoxLayout(m_controlBody); m_controlLayout->setContentsMargins(3,3,9,3); scroll->setWidget(m_controlBody); paramsLayout->addWidget(scroll,1);dialogLayout->addWidget(params,1);
    auto *parameterClose=new QDialogButtonBox(QDialogButtonBox::Close);dialogLayout->addWidget(parameterClose);
    connect(parameterClose,&QDialogButtonBox::rejected,m_parameterDialog,&QDialog::hide);
    auto *sideScroll=new QScrollArea; sideScroll->setWidgetResizable(true); sideScroll->setFrameShape(QFrame::NoFrame);
    sideScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); sideScroll->setMinimumWidth(330); sideScroll->setMaximumWidth(420); sideScroll->setWidget(sidebar);
    splitter->addWidget(sideScroll);
    auto *preview=new QWidget; auto *previewLayout=new QVBoxLayout(preview); previewLayout->setContentsMargins(0,0,0,0);
    m_previewTitle=new QLabel(QStringLiteral("实时预览")); m_previewTitle->setObjectName("sectionTitle"); previewLayout->addWidget(m_previewTitle);
    auto *views=new QGridLayout;views->setSpacing(8);views->setContentsMargins(0,0,0,0);
    m_left=new VideoView(QStringLiteral("左目 · 原始图像"));m_left->setObjectName("rawLeftView");
    m_right=new VideoView(QStringLiteral("右目 · 原始图像"));m_right->setObjectName("rawRightView");
    m_algorithm=new VideoView(QStringLiteral("算法画面"));m_algorithm->setObjectName("algorithmView");
    m_algorithm->setPlaceholder(QStringLiteral("算法画面预留\n等待接入算法输出"));
    m_depth=new VideoView(QStringLiteral("深度图"));m_depth->setObjectName("depthView");
    m_depth->setPlaceholder(QStringLiteral("深度图预留\n等待接入双目标定与深度计算"));
    views->addWidget(m_left,0,0);views->addWidget(m_right,0,1);views->addWidget(m_algorithm,1,0);views->addWidget(m_depth,1,1);
    views->setColumnStretch(0,1);views->setColumnStretch(1,1);views->setRowStretch(0,1);views->setRowStretch(1,1);previewLayout->addLayout(views,1);
    m_modeHint=new QLabel; m_modeHint->setWordWrap(true); m_modeHint->setObjectName("hint"); previewLayout->addWidget(m_modeHint);
    m_log=new QPlainTextEdit; m_log->setReadOnly(true); m_log->setMaximumBlockCount(400); m_log->setFixedHeight(80); m_log->setObjectName("runtimeLog");
    m_mainTabs=new QTabWidget; m_mainTabs->addTab(preview,QStringLiteral("摄像头预览"));
    m_syncPanel=new SyncPanel(&m_capture);side->addWidget(m_syncPanel->createImuOverview(sidebar),1);
    m_mainTabs->addTab(m_syncPanel,QStringLiteral("闪光灯 / 帧时序")); splitter->addWidget(m_mainTabs); splitter->setStretchFactor(1,1);
    m_syncPanel->setCameraContextProvider([this] {
        QJsonArray properties;
        if(m_connected) for(const auto &p:m_properties) properties.append(QJsonObject{{"name",p.name},{"unit",p.unit},{"camera_control",p.camera},
            {"id",int(p.id)},{"value",int(p.value)},{"automatic",p.automatic},{"minimum",int(p.minimum)},{"maximum",int(p.maximum)},{"step",int(p.step)}});
        return QJsonObject{{"device_name",selectedDevice().description()},{"device_id",QString::fromUtf8(selectedDevice().id())},
            {"requested_format",formatJson(selectedFormat())},{"measured_input_fps_last_second",m_lastFps},{"input_frame_count",qint64(m_capture.count())},
            {"preview_display_count",qint64(m_displayCount)},{"capture_health",m_capture.health()},
            {"connected",m_capture.running()},{"properties_readback",properties},{"properties_readback_ready",m_controlsReadbackReady},
            {"properties_readback_utc",m_controlsReadbackUtc},{"properties_readback_source","last background driver readback"},{"qt_version",qVersion()}};
    });
    m_log->hide();root->addWidget(m_log);
    auto *logToggle=new QPushButton(QStringLiteral("展开运行日志"));logToggle->setCheckable(true);logToggle->setObjectName("toggleRuntimeLog");
    logToggle->setStyleSheet("padding:2px 8px;font-size:11px;min-height:18px;");
    connect(logToggle,&QPushButton::toggled,this,[this,logToggle](bool shown){m_log->setVisible(shown);logToggle->setText(shown?QStringLiteral("收起运行日志"):QStringLiteral("展开运行日志"));});
    statusBar()->setSizeGripEnabled(false);statusBar()->setContentsMargins(0,0,0,0);
    statusBar()->setStyleSheet("QStatusBar {margin:0;padding:0;background:#f6f7f9; color:#687586;} QStatusBar::item {border:0;}");
    statusBar()->addPermanentWidget(logToggle);
    setStyleSheet(QStringLiteral(R"(
        QWidget { color:#27313e; font-family:'Microsoft YaHei UI'; font-size:12px; background:transparent; }
        QMainWindow, QWidget#workspaceRoot { background:#f5f6f8; }
        QDialog { background:#f5f6f8; }
        QLabel#title { font-size:19px; font-weight:600; color:#202b38; }
        QLabel#state { color:#218769; padding:9px 14px; background:#e9f4ef; border-radius:10px; }
        QLabel#sectionTitle { font-size:14px; font-weight:600; color:#465466; padding:4px; }
        QLabel#hint, QLabel#streamHealthSummary { color:#7b8795; font-size:11px; padding:3px; }
        QGroupBox { background:white; border:1px solid #e9ecf1; border-radius:14px; margin-top:13px; padding:16px 12px 12px; font-weight:600; }
        QGroupBox::title { subcontrol-origin:margin; left:15px; padding:0 6px; color:#425267; }
        QPushButton { background:#edf0f4; border:1px solid transparent; border-radius:8px; padding:8px 13px; color:#4b5869; }
        QPushButton:hover { background:#e3eaf3; border-color:#d3dfed; }
        QPushButton:pressed { background:#d9e5f3; }
        QPushButton#primary, QPushButton#startAllButton, QPushButton#recordVideoButton { background:#81afe0; color:white; font-weight:600; }
        QPushButton#primary:hover, QPushButton#startAllButton:hover, QPushButton#recordVideoButton:hover { background:#679bd4; }
        QPushButton:disabled, QPushButton#primary:disabled, QPushButton#recordVideoButton:disabled,
        QPushButton#startAllButton:disabled, QComboBox:disabled, QSpinBox:disabled { color:#a4adb8; background:#f0f1f4; border-color:#e8ebef; }
        QComboBox, QSpinBox, QDoubleSpinBox, QLineEdit { background:white; border:1px solid #dfe4eb; border-radius:8px; padding:7px; min-height:17px; selection-background-color:#d7e8fa; selection-color:#253c5a; }
        QComboBox::drop-down { subcontrol-origin:padding; subcontrol-position:top right; width:24px; border:0; }
        QComboBox::down-arrow { image:url(:/ui/chevron.svg); width:12px; height:8px; }
        QComboBox QAbstractItemView { background:white; color:#334155; selection-background-color:#e4eef9; selection-color:#244b75; border:1px solid #dfe4eb; }
        QPlainTextEdit { background:#fafbfc; border:1px solid #e4e8ef; border-radius:8px; color:#5c697b; padding:6px; font-family:Consolas,'Microsoft YaHei UI'; font-size:11px; }
        QScrollArea { background:transparent; border:0; }
        QScrollBar:vertical { background:transparent; width:8px; margin:2px; }
        QScrollBar::handle:vertical { background:#d1d7df; border-radius:3px; min-height:24px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
        QSlider::groove:horizontal { height:4px; background:#e4e9f0; border-radius:2px; }
        QSlider::handle:horizontal { width:12px; margin:-5px 0; background:#81afe0; border-radius:5px; }
        QCheckBox { spacing:7px; padding:3px 0; }
        QCheckBox::indicator { width:14px; height:14px; border:1px solid #cdd6e2; border-radius:4px; background:white; }
        QCheckBox::indicator:checked { image:url(:/ui/check.svg); border-color:#81afe0; background:#81afe0; }
        QCheckBox::indicator:disabled { border-color:#e0e5eb; background:#f0f2f5; }
        QSplitter::handle { background:transparent; width:14px; }
        QTabWidget::pane { border:1px solid #e9ecf1; background:white; border-radius:12px; padding:8px; }
        QTabBar::tab { background:#eceff4; color:#758192; padding:8px 15px; margin-right:3px; border-top-left-radius:8px; border-top-right-radius:8px; }
        QTabBar::tab:selected { background:white; color:#365b86; font-weight:600; }
        QTableWidget, QTableView { background:white; alternate-background-color:#f7f9fc; gridline-color:#edf0f4; color:#405066; selection-background-color:#e5effb; selection-color:#243d5b; border:1px solid #e8ecf2; }
        QHeaderView::section { background:#f3f5f8; color:#627084; padding:7px; border:0; border-bottom:1px solid #e4e9f0; }
    )"));
    connect(refresh,&QPushButton::clicked,this,&MainWindow::refreshDevices);
    connect(m_device,&QComboBox::currentIndexChanged,this,[this]{ if(m_connected) stop(); refreshFormats(); });
    connect(m_start,&QPushButton::clicked,this,&MainWindow::start); connect(m_stop,&QPushButton::clicked,this,&MainWindow::stop);
    connect(m_startBoth,&QPushButton::clicked,this,&MainWindow::startTogether);
    connect(apply,&QPushButton::clicked,this,[this]{ if(m_connected) start(); else log(QStringLiteral("视频格式已选择，连接时生效")); });
    connect(read,&QPushButton::clicked,this,[this]{if(m_capture.running()) {log(QStringLiteral("已请求后台回读相机参数")); m_capture.refreshProperties();} else log(QStringLiteral("相机尚未启动，无法回读参数"));});
    connect(native,&QPushButton::clicked,this,[this]{if(m_syncPanel->recordingBusy()){log(QStringLiteral("录制期间不能修改原生相机参数"));return;} if(!m_capture.running()) {log(QStringLiteral("请先连接相机")); return;} log(QStringLiteral("已请求打开原生属性页，关闭该窗口后继续参数操作")); m_capture.showPropertyPages(winId()); m_syncPanel->cameraTimingChanged(QStringLiteral("已打开相机原生属性页，请复核曝光后重新标定"));});
    connect(save,&QPushButton::clicked,this,&MainWindow::saveProfile); connect(load,&QPushButton::clicked,this,&MainWindow::loadProfile);
    connect(m_snapshot,&QPushButton::clicked,this,&MainWindow::snapshot);
    auto *saveEvidence=new QAction(QStringLiteral("保存原始 MJPG 问题帧…"),this);
    for(auto *view:{m_left,m_right}) {
        view->addAction(saveEvidence);
        view->setContextMenuPolicy(Qt::ActionsContextMenu);
    }
    connect(saveEvidence,&QAction::triggered,this,&MainWindow::saveOriginalEvidence);
    connect(m_recordVideo,&QPushButton::clicked,m_syncPanel,&SyncPanel::toggleRecording);
    connect(m_cameraParameters,&QPushButton::clicked,this,[this]{m_parameterDialog->show();m_parameterDialog->raise();m_parameterDialog->activateWindow();});
    connect(m_chooseDirectory,&QPushButton::clicked,this,[this]{
        const auto path=QFileDialog::getExistingDirectory(this,QStringLiteral("预先选择录制保存位置"),m_syncPanel->recordingBaseDirectory());
        if(!path.isEmpty())m_syncPanel->setRecordingBaseDirectory(path);
    });
    const auto showDirectory=[this,openDirectory](const QString &path){m_recordDirectoryEdit->setText(QDir::toNativeSeparators(path));m_recordDirectoryEdit->setCursorPosition(0);m_recordDirectoryEdit->setToolTip(path);openDirectory->setEnabled(!path.isEmpty());};
    connect(m_syncPanel,&SyncPanel::recordingDirectoryChanged,this,showDirectory);showDirectory(m_syncPanel->recordingBaseDirectory());
    connect(openDirectory,&QPushButton::clicked,this,[this]{QDesktopServices::openUrl(QUrl::fromLocalFile(m_syncPanel->recordingBaseDirectory()));});
    connect(&m_recordClockTimer,&QTimer::timeout,this,&MainWindow::updateRecordingTime);m_recordClockTimer.start(100);
    connect(m_syncPanel,&SyncPanel::recordingChanged,this,[this](bool active,bool finalizing,const QString &status){
        m_recordVideo->setText(finalizing?QStringLiteral("正在保存…"):active?QStringLiteral("停止文本采集"):QStringLiteral("开始文本采集"));
        m_recordingInfo->setText(status);m_recordingInfo->setToolTip(status);updateRecordingTime();updateCameraButtons();
        if(m_closing&&!active&&!m_capture.running()&&!m_capture.busy())QTimer::singleShot(0,this,&QWidget::close);
    });
    connect(m_layout,&QComboBox::currentIndexChanged,this,[this]{ const auto frame=m_importedFrame.isValid()?m_importedFrame:m_capture.latest(); updateViewLayout(frame.isValid()?frame.size():selectedFormat().resolution()); m_lastRendered=0; render(); });
    connect(m_format,&QComboBox::currentIndexChanged,this,[this]{ if(!m_connected) updateViewLayout(m_importedFrame.isValid()?m_importedFrame.size():selectedFormat().resolution()); });
    connect(m_swap,&QCheckBox::toggled,this,[this]{ m_lastRendered=0; render(); }); connect(m_grid,&QCheckBox::toggled,this,[this]{ m_lastRendered=0; render(); });
    connect(&m_devicePoll,&QTimer::timeout,this,[this]{ if(m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive()) return; const auto now=Capture::devices(); if(now.size()!=m_devices.size()) {refreshDevices(); return;} for(int i=0;i<now.size();++i) if(now[i].id()!=m_devices[i].id()) {refreshDevices(); break;} }); m_devicePoll.start(3000);
    connect(&m_capture,&Capture::error,this,[this](const QString &s){
        m_errors<<s; m_startupWatchdog.stop(); m_opening=false; m_stopping=false; m_retryAfterStop=false;m_pendingProperties={};
        m_properties.clear(); setConnectedUi(false); rebuildControls();
        m_state->setText(QStringLiteral("●  相机启动失败")); log(QStringLiteral("相机启动失败：")+s);
        if(m_closing) QTimer::singleShot(0,this,&QWidget::close);
    });
    connect(&m_capture,&Capture::progress,this,[this](const QString &stage){
        m_startupStage=stage; log(stage);
    });
    connect(&m_capture,&Capture::opened,this,[this]{
        m_openedAtMs=m_startupClock.elapsed();
        m_opening=false; setConnectedUi(true);
        m_state->setText(m_firstFrame?QStringLiteral("●  已收到视频帧"):QStringLiteral("●  等待相机首帧"));
        log(QStringLiteral("视频图启动完成（%1 ms）；%2").arg(m_startupClock.elapsed())
            .arg(m_firstFrame?QStringLiteral("首帧已到达"):QStringLiteral("等待相机输出首帧")));
    });
    connect(&m_capture,&Capture::firstFrame,this,[this]{
        m_firstFrame=true; updateCameraButtons();
        m_state->setText(QStringLiteral("●  首帧已解码"));
        log(QStringLiteral("首个完整视频帧已解码，距连接请求 %1 ms").arg(m_startupClock.elapsed()));
        render();
    });
    connect(&m_capture,&Capture::sampleRejected,this,[this](quint64 rejected,quint64 bytes){
        log(QStringLiteral("JPEG完整性检查未通过（%1 字节）：未显示该样本，保留上一画面；累计 %2 帧。可导出接收诊断查看原始字节。").arg(bytes).arg(rejected));
    });
    connect(&m_capture,&Capture::stopped,this,[this]{
        m_cameraReleasedAt.start();
        m_stopping=false; setConnectedUi(false); log(QStringLiteral("相机已关闭，设备资源已释放"));
        if(m_closing) QTimer::singleShot(0,this,&QWidget::close);
        else if(m_retryAfterStop) {m_retryAfterStop=false;startCamera(true);}
    });
    connect(&m_capture,&Capture::controlsReady,this,[this](const QVector<UvcProperty> &properties){
        m_properties=properties; m_controlsReadbackReady=true; m_controlsReadbackUtc=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if(!m_pendingProperties.isEmpty()) {
            const auto pending=m_pendingProperties; m_pendingProperties={};
            m_capture.applyProperties(pending); return;
        }
        rebuildControls(); log(QStringLiteral("相机参数后台回读完成：%1 项").arg(properties.size()));
    });
    connect(&m_startupWatchdog,&QTimer::timeout,this,&MainWindow::cameraWatchdog);
    m_startupWatchdog.setInterval(1000); m_startupWatchdog.setTimerType(Qt::PreciseTimer);
    m_cameraRetryDelay.setSingleShot(true);m_cameraRetryDelay.setTimerType(Qt::PreciseTimer);
    connect(&m_cameraRetryDelay,&QTimer::timeout,this,[this]{startCamera(m_cameraRetryUsed);});
    connect(&m_capture,&Capture::configured,this,&MainWindow::log);
    connect(m_syncPanel,&SyncPanel::message,this,&MainWindow::log);
    connect(m_syncPanel,&SyncPanel::displayOptionsChanged,this,[this]{m_lastRendered=0; render();});
    connect(m_syncPanel,&SyncPanel::jpegImported,this,[this](const QByteArray &jpeg){
        const auto image=QImage::fromData(jpeg,"JPG");
        if(image.isNull()) {log(QStringLiteral("文件 JPEG 无法解码，未切换预览")); return;}
        stop(); m_importedFrame=QVideoFrame(image); m_importedMetadata=Protocol::jpegMetadata(jpeg);
        m_snapshot->setEnabled(true); m_stop->setEnabled(true); render();
        log(QStringLiteral("已打开文件帧，非实时视频；元数据来自该 JPEG 原始 APP0"));
    });
    connect(m_mainTabs,&QTabWidget::currentChanged,this,[this](int index){
        m_capture.setPreviewEnabled(index==0);
        if(index==0) {m_previewProgressMs=m_startupClock.isValid()?m_startupClock.elapsed():0;render();}
    });
    connect(&m_renderTimer,&QTimer::timeout,this,&MainWindow::render); m_renderTimer.start(33);
    connect(&m_statsTimer,&QTimer::timeout,this,&MainWindow::statistics); m_statsTimer.start(1000);
    if(m_syntheticCapture) {
        m_devicePoll.stop(); QSignalBlocker deviceSignals(m_device),formatSignals(m_format);
        m_devices={{"synthetic-check-device",QStringLiteral("合成冷启动检查（不访问硬件）")}};
        m_formats={{QSize(64,32),60,60,"MJPG",0,60},{QSize(96,32),60,60,"MJPG",1,60}};
        m_device->addItem(m_devices[0].description()); m_format->addItem("64 × 32");m_format->addItem("96 × 32");
    } else refreshDevices();
    setConnectedUi(false); rebuildControls();
    // Account for the user's DPI/font scaling. The entire sidebar can scroll
    // rather than compress buttons and labels into overlapping rows.
    streamBox->ensurePolished(); stream->activate();
    streamBox->setMinimumHeight(streamBox->minimumSizeHint().height());
    log(QStringLiteral("Qt %1 · MJPG / 60 FPS · 2×2 视频工作区").arg(qVersion()));
}
MainWindow::~MainWindow() {
    m_renderTimer.stop(); m_statsTimer.stop(); m_recordClockTimer.stop(); m_devicePoll.stop(); m_capture.close();
    // SyncPanel drains the capture metadata queue on shutdown and must be
    // destroyed before the Capture member, rather than by QWidget's base dtor.
    delete m_syncPanel; m_syncPanel=nullptr;
}
void MainWindow::showSyncPage(const QString &serialFile) {
    m_mainTabs->setCurrentWidget(m_syncPanel);
    if(!serialFile.isEmpty()) m_syncPanel->replayFile(serialFile);
}

VideoDevice MainWindow::selectedDevice() const { const int i=m_device->currentIndex(); return i>=0&&i<m_devices.size()?m_devices.at(i):VideoDevice(); }
VideoFormat MainWindow::selectedFormat() const { const int i=m_format->currentIndex(); return i>=0&&i<m_formats.size()?m_formats.at(i):VideoFormat(); }
void MainWindow::log(const QString &message) {
    const auto line=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz")+"  "+message;
    m_log->appendPlainText(line); statusBar()->showMessage(message);
    const auto directory=QCoreApplication::applicationDirPath()+"/logs";
    if(QDir().mkpath(directory)) {
        QFile output(directory+"/WIT_"+QDate::currentDate().toString("yyyyMMdd")+".log");
        if(output.open(QIODevice::WriteOnly|QIODevice::Append)) output.write((line+'\n').toUtf8());
        QFile markdown(directory+"/运行记录_"+QDate::currentDate().toString("yyyyMMdd")+".md");
        if(markdown.open(QIODevice::WriteOnly|QIODevice::Append)) {
            if(markdown.size()==0)markdown.write(QStringLiteral("# 上位机运行与连接事件\n\n").toUtf8());
            markdown.write(("- "+line+'\n').toUtf8());
        }
    }
}
void MainWindow::refreshDevices() {
    if(m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive())return;
    const QByteArray old=selectedDevice().id(); const bool was=m_connected;
    const auto devices=Capture::devices();
    bool retained=false; for(const auto &d:devices) if(d.id()==old) retained=true;
    if(was && !retained) { log(QStringLiteral("设备已移除，已断开视频流")); stop(); }
    QSignalBlocker block(m_device); m_devices=devices; m_device->clear(); int index=0;
    for(int i=0;i<m_devices.size();++i) { m_device->addItem(m_devices[i].description()); if(m_devices[i].id()==old) index=i; }
    m_device->setCurrentIndex(m_devices.isEmpty()?-1:index);
    if(!(was&&retained)) refreshFormats();
    updateCameraButtons();
    log(QStringLiteral("发现 %1 个视频输入设备").arg(m_devices.size()));
}
void MainWindow::refreshFormats() {
    QSignalBlocker blocker(m_format);
    QString formatError;
    const auto previous=selectedFormat().size;
    m_format->clear(); m_formats=StreamSettings::formats(selectedDevice().videoFormats(&formatError));
    int initial=0, retained=-1;
    for(int i=0;i<m_formats.size();++i) {
        const auto size=m_formats[i].resolution();
        m_format->addItem(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
        m_format->setItemData(i,formatName(m_formats[i]),Qt::ToolTipRole);
        if(size==QSize(3840,1080)) initial=i;
        if(size==previous) retained=i;
    }
    if(m_formats.isEmpty()) {
        m_format->addItem(QStringLiteral("未读取到可用 MJPG 分辨率"));
        if(!selectedDevice().isNull()) log(formatError.isEmpty()?QStringLiteral("未读取到可用 MJPG 分辨率；请检查相机格式和设备状态。"):formatError);
    } else m_format->setCurrentIndex(retained>=0?retained:initial);
    updateViewLayout(selectedFormat().resolution());
}
void MainWindow::updateViewLayout(QSize frameSize) {
    const bool stereo=StreamSettings::useStereo(m_layout->currentIndex(),frameSize);
    if(m_viewInitialized&&stereo==m_stereoActive)return;
    m_viewInitialized=true;m_stereoActive=stereo;m_right->setVisible(true);m_swap->setEnabled(stereo);
    m_left->setTitle(stereo?QStringLiteral("左目 · 原始图像"):QStringLiteral("RAW / 单目原始图像"));
    m_right->setPlaceholder(stereo?QStringLiteral("等待原始右目图像"):QStringLiteral("当前为单目输入\n右目原图位置保留"));
    if(!stereo)m_right->clear();
    m_previewTitle->setText(QStringLiteral("视频工作区 · 2 × 2"));
    m_modeHint->setText(stereo?QStringLiteral("上排：原始左右目 · 下排：算法画面 / 深度图（预留）"):
        QStringLiteral("上排：单目原图 / 右目预留 · 下排：算法画面 / 深度图（预留）"));
}
void MainWindow::updateRecordingTime() {
    const auto ms=m_syncPanel->recordingElapsedMs();
    const auto text=QStringLiteral("录制时间  %1:%2:%3.%4").arg(ms/3600000,2,10,QChar('0'))
        .arg(ms/60000%60,2,10,QChar('0')).arg(ms/1000%60,2,10,QChar('0')).arg(ms/100%10);
    if(m_recordClock->text()!=text)m_recordClock->setText(text);
}
QJsonObject MainWindow::workspaceLayoutCheck(bool syntheticPreview) {
    if(syntheticPreview&&m_mainTabs->currentIndex()==0&&!m_capture.running()) {
        QImage pixels(3840,1080,QImage::Format_RGB32);pixels.fill(QColor("#255b80"));
        {QPainter painter(&pixels);painter.fillRect(1920,0,1920,1080,QColor("#357d65"));
            painter.setPen(QPen(QColor(210,230,250,75),3));for(int x=0;x<3840;x+=160)painter.drawLine(x,0,x,1080);
            for(int y=0;y<1080;y+=120)painter.drawLine(0,y,3840,y);}
        Protocol::FrameMetadata metadata;metadata.sequenceValid=true;metadata.sequence=73;metadata.localIndex=1;
        metadata.frameTimeValid=true;metadata.asciiUnixUs=1796083200123456LL;metadata.source="SYNTHETIC LAYOUT CHECK";
        presentFrame(QVideoFrame(pixels),metadata,true);m_left->setFps(60);m_right->setFps(60);
        m_state->setText(QStringLiteral("● 合成布局检查"));
    }
    QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QJsonObject result;
    const bool preview=m_mainTabs->currentIndex()==0;
    const bool grid=m_left->x()<m_right->x()&&m_algorithm->x()<m_depth->x()&&m_left->y()<m_algorithm->y()&&m_right->y()<m_depth->y();
    const bool recordingBelow=m_recordBar->mapTo(this,QPoint()).y()>=m_start->mapTo(this,QPoint()).y()+m_start->height();
    m_cameraParameters->click();const bool dialogOpened=m_parameterDialog->isVisible();m_parameterDialog->hide();
    const bool footer=height()-(statusBar()->mapTo(this,QPoint()).y()+statusBar()->height())<=2;
    result["preview_visible"]=preview;result["grid_2x2"]=grid;result["recording_below_connection"]=recordingBelow;
    result["parameters_dialog_opens"]=dialogOpened;result["footer_attached_to_bottom"]=footer;
    result["recording_directory_control"]=m_recordDirectoryEdit->isReadOnly();result["recording_clock"]=m_recordClock->text();
    result["imu_overview"]=m_syncPanel->imuOverviewInfo();
    result["algorithm_depth_placeholders"]=!m_algorithm->isHidden()&&!m_depth->isHidden();
    result["passed"]=(!preview||grid)&&recordingBelow&&dialogOpened&&footer&&result["imu_overview"].toObject().value("available").toBool();
    return result;
}
void MainWindow::updateCameraButtons() {
    const bool pending=m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive();
    const bool recording=m_syncPanel&&m_syncPanel->recordingBusy();
    m_start->setEnabled(!pending&&!recording&&!m_connected&&!m_devices.isEmpty());
    m_start->setText(m_stopping?QStringLiteral("正在关闭…"):m_opening?QStringLiteral("正在打开…"):QStringLiteral("连接相机"));
    m_startBoth->setEnabled(!pending&&!recording); m_startBoth->setText(m_opening?QStringLiteral("正在启动…"):QStringLiteral("一键启动"));
    m_stop->setEnabled(!m_stopping&&!m_closing&&(m_connected||m_opening||m_capture.busy()||m_importedFrame.isValid()||m_cameraRetryDelay.isActive()));
    m_stop->setText(m_opening?QStringLiteral("取消打开"):QStringLiteral("断开"));
    m_device->setEnabled(!pending&&!m_connected&&!recording); m_refresh->setEnabled(!pending);
    m_format->setEnabled(!pending&&!recording);m_apply->setEnabled(!pending&&!recording);
    m_controlBody->setEnabled(!recording);m_chooseDirectory->setEnabled(!recording);
    m_recordVideo->setEnabled(!pending&&((recording&&m_recordVideo->text()!=QStringLiteral("正在保存…"))||m_syncPanel->canRecord()));
    m_snapshot->setEnabled(!pending&&(m_firstFrame||m_importedFrame.isValid()));
}
void MainWindow::setConnectedUi(bool connected) {
    m_connected=connected; updateCameraButtons();
    if(!connected) m_state->setText(QStringLiteral("●  未连接"));
}
void MainWindow::start() {
    startCamera(false);
}
void MainWindow::startCamera(bool recovering) {
    if(m_syncPanel->recordingBusy()){log(QStringLiteral("请先停止录制并等待保存完成"));return;}
    if(m_opening||m_stopping||m_closing) {log(QStringLiteral("相机操作正在进行，请等待日志结果")); return;}
    const auto device=selectedDevice(); const auto format=selectedFormat();
    if(device.isNull()||format.isNull()) {log(QStringLiteral("没有可连接的相机 / MJPG 格式")); return;}
    const bool reconfigure=m_connected;
    if(!recovering) {m_cameraRetryDelay.stop();m_cameraRetryUsed=false;}
    constexpr int reopenDelayMs=400;
    if(!reconfigure&&m_cameraReleasedAt.isValid()&&m_cameraReleasedAt.elapsed()<reopenDelayMs) {
        m_cameraRetryDelay.start(qMax(1,reopenDelayMs-int(m_cameraReleasedAt.elapsed())));
        m_state->setText(QStringLiteral("●  设备已释放，准备开流"));
        updateCameraButtons();
        return;
    }
    if(reconfigure) {
        m_connected=false;
        m_pendingProperties={};
        m_left->clear();m_right->clear();m_algorithm->clear();m_depth->clear();
        m_syncPanel->cameraDisconnected();
        updateViewLayout(format.size);
        log(QStringLiteral("正在停止旧流并在同一相机上切换格式"));
    }
    m_importedFrame=QVideoFrame(); m_lastCount=0; m_lastRendered=0; m_displayCount=0; m_lastDisplayCount=0;
    m_lastFps=0; m_statsClock.start(); m_samples=QJsonArray(); m_errors.clear();
    m_reportedDecodeErrors=0;
    m_properties.clear(); m_controlsReadbackReady=false; m_controlsReadbackUtc.clear(); m_firstFrame=false; m_opening=true; m_previewWarning=false;
    m_startupClock.start();m_lastWaitingLog=0;m_openedAtMs=0;m_previewProgressMs=0;m_startupStage=QStringLiteral("等待后台设备绑定");
    updateCameraButtons(); m_state->setText(QStringLiteral("●  正在打开相机"));
    log(QStringLiteral("已接收连接请求：%1 · %2；相机正在后台打开，界面可继续操作")
        .arg(device.description(),formatName(format))); rebuildControls();
    m_capture.setPreviewEnabled(m_mainTabs->currentIndex()==0);
    m_capture.open(device,format,reconfigure); m_startupWatchdog.start();
}
void MainWindow::startTogether() {
    if(m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive()) {log(QStringLiteral("一键启动已发起，请等待后台相机结果")); return;}
    if(!m_capture.running()&&(selectedDevice().isNull()||selectedFormat().isNull())) {
        log(QStringLiteral("一键启动：请先选择相机与可用 MJPG 格式")); return;
    }
    log(QStringLiteral("已接收一键启动请求，正在发起串口与相机连接"));
    if(!m_syncPanel->startSerial()) return;
    if(!m_capture.running()) start();
    log(QStringLiteral("一键启动已发起；相机启动阶段和首帧到达会继续写入日志。软件连接不作为曝光同步触发。"));
}
void MainWindow::stop() {
    m_cameraRetryDelay.stop();m_retryAfterStop=false;
    if(m_syncPanel)m_syncPanel->stopRecording(QStringLiteral("相机断开"));
    m_startupWatchdog.stop(); m_opening=false; m_firstFrame=false; m_pendingProperties={}; m_properties.clear();
    m_controlsReadbackReady=false; m_controlsReadbackUtc.clear();
    const bool pending=m_capture.running()||m_capture.busy();
    const bool requestStop=pending&&!m_stopping;
    m_stopping=pending; setConnectedUi(false);
    if(requestStop) {log(QStringLiteral("已接收取消 / 断开请求，等待后台驱动返回并释放设备")); m_state->setText(QStringLiteral("●  正在关闭相机")); m_capture.close();}
    m_left->clear(); m_right->clear();m_algorithm->clear();m_depth->clear(); m_importedFrame=QVideoFrame();
    if(m_syncPanel) m_syncPanel->cameraDisconnected();
    updateViewLayout(selectedFormat().resolution()); rebuildControls(); updateCameraButtons();
}
void MainWindow::cameraWatchdog() {
    if(!m_opening&&!m_connected) {m_startupWatchdog.stop();return;}
    const auto elapsed=m_startupClock.elapsed();
    if(m_connected&&!m_closing&&!m_cameraRetryUsed&&!m_syncPanel->recordingBusy()) {
        QString reason;
        const auto sinceOpen=elapsed-m_openedAtMs;
        const auto lastReceive=m_capture.lastReceiveNs();
        const auto preview=m_capture.health().value("preview").toObject();
        const auto stripedSince=preview.value("striped_since_ns").toInteger();
        const auto nowNs=Protocol::monotonicNs();
        if(m_mainTabs->currentIndex()==0&&stripedSince>0&&lastReceive>0&&nowNs-lastReceive<500000000LL&&
           nowNs-stripedSince>=1500000000LL&&elapsed-m_previewProgressMs>=1500) {
            reason=preview.value("last_decode_error").toString()+QStringLiteral("，竖条持续出现");
        } else if(!m_firstFrame&&sinceOpen>=6000)
            reason=m_capture.count()?QStringLiteral("启动后 6 秒内没有样本通过完整帧解码"):QStringLiteral("启动后 6 秒内未收到视频数据");
        else if(m_firstFrame&&lastReceive>0&&Protocol::monotonicNs()-lastReceive>=5000000000LL)
            reason=QStringLiteral("视频接收已停更 5 秒");
        else if(m_firstFrame&&m_mainTabs->currentIndex()==0&&elapsed-qMax(m_openedAtMs,m_previewProgressMs)>=6000)
            reason=QStringLiteral("已接收视频，预览连续 6 秒未产出可显示帧");
        if(!reason.isEmpty()) {
            m_cameraRetryUsed=true;
            log(reason+QStringLiteral("。释放当前视频图后自动重开一次，串口继续接收。"));
            stop();m_retryAfterStop=m_stopping;
            return;
        }
    }
    if(m_firstFrame)return;
    const bool due=elapsed>=3000&&(m_lastWaitingLog==0||elapsed-m_lastWaitingLog>=5000);
    if(due) {
        m_lastWaitingLog=elapsed;
        log(QStringLiteral("相机请求已等待 %1 s：%2；尚未收到首帧，界面与串口继续运行。可点击取消 / 断开；驱动调用返回后释放设备。")
            .arg(elapsed/1000.0,0,'f',1).arg(m_startupStage));
        if(!m_previewWarning)
            m_state->setText(m_opening?QStringLiteral("●  相机仍在打开"):m_stopping?QStringLiteral("●  等待驱动关闭"):QStringLiteral("●  等待相机首帧"));
    }
}
void MainWindow::closeEvent(QCloseEvent *event) {
    m_cameraRetryDelay.stop();
    if(m_capture.running()||m_capture.busy()||m_syncPanel->recordingBusy()) {
        event->ignore(); if(!m_closing) {m_closing=true; stop(); log(QStringLiteral("正在后台关闭相机，资源释放后退出"));} return;
    }
    m_parameterDialog->hide();
    QMainWindow::closeEvent(event);
}
void MainWindow::rebuildControls() {
    while(auto *item=m_controlLayout->takeAt(0)) { if(item->widget()) item->widget()->deleteLater(); delete item; }
    auto properties=m_properties;
    if(properties.isEmpty()) { auto *hint=new QLabel(m_connected?QStringLiteral("驱动未提供可调参数。可尝试原生属性页。"):QStringLiteral("连接相机后读取支持的参数与范围。")); hint->setWordWrap(true); m_controlLayout->addWidget(hint); }
    for(auto p:properties) {
        auto state=std::make_shared<UvcProperty>(p);
        auto *row=new QWidget; auto *layout=new QVBoxLayout(row); layout->setContentsMargins(0,4,0,5); layout->setSpacing(4);
        auto *top=new QHBoxLayout; auto *name=new QLabel(p.name); name->setToolTip(QStringLiteral("范围 %1…%2，步长 %3；%4").arg(p.minimum).arg(p.maximum).arg(p.step).arg(p.unit));
        auto *automatic=new QCheckBox(QStringLiteral("自动")); automatic->setEnabled(p.autoSupported&&p.manualSupported); automatic->setChecked(p.automatic);
        auto *spin=new QSpinBox; spin->setRange(p.minimum,p.maximum); spin->setSingleStep(p.step); spin->setValue(p.value); spin->setEnabled(!p.automatic&&p.manualSupported); spin->setMinimumWidth(85);
        top->addWidget(name); top->addStretch(); top->addWidget(automatic); top->addWidget(spin); layout->addLayout(top);
        auto *slider=new QSlider(Qt::Horizontal); slider->setRange(p.minimum,p.maximum); slider->setSingleStep(p.step); slider->setPageStep(p.step*5); slider->setValue(p.value); slider->setEnabled(!p.automatic&&p.manualSupported); slider->setTracking(false); layout->addWidget(slider);
        auto *readback=new QLabel; readback->setObjectName("hint");
        const auto describe=[readback](const UvcProperty &v){
            QString text=QStringLiteral("%1…%2 · 步长 %3").arg(v.minimum).arg(v.maximum).arg(v.step);
            if(v.camera&&v.id==4) text+=QStringLiteral(" · ≈ %1 ms").arg(std::pow(2.0,v.value)*1000,0,'g',4);
            readback->setText(text);
        }; describe(p); layout->addWidget(readback);
        const auto apply=[this,state,row](long value,bool autoMode){
            if(!m_connected||m_stopping) return;
            if(state->camera&&state->id==4) m_syncPanel->cameraTimingChanged(QStringLiteral("曝光参数修改已发起，请重新标定"));
            row->setEnabled(false); log(QStringLiteral("已请求设置 %1，等待后台驱动回读").arg(state->name));
            m_capture.setProperty(*state,value,autoMode);
        };
        connect(spin,&QSpinBox::editingFinished,this,[spin,automatic,apply]{apply(spin->value(),automatic->isChecked());});
        connect(slider,&QSlider::valueChanged,this,[automatic,apply](int v){apply(v,automatic->isChecked());});
        connect(automatic,&QCheckBox::toggled,this,[spin,apply](bool a){apply(spin->value(),a);});
        m_controlLayout->addWidget(row);
    }
    m_controlLayout->addStretch();
}
void MainWindow::render() {
    if(m_mainTabs->currentIndex()!=0) return;
    if(m_importedFrame.isValid()) {presentFrame(m_importedFrame,m_importedMetadata,true); return;}
    if(!m_connected) return;
    quint64 serial=0; Protocol::FrameMetadata metadata; const auto frame=m_capture.latest(&serial,&metadata);
    if(!frame.isValid()||serial==m_lastRendered) return;
    m_lastRendered=serial;++m_displayCount;m_previewProgressMs=m_startupClock.elapsed();
    presentFrame(frame,metadata);
}
void MainWindow::presentFrame(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool filePreview) {
    if(filePreview){m_left->setFps(-1);m_right->setFps(-1);}
    updateViewLayout(frame.size());
    const auto info=metadata.previewText(m_syncPanel->epoch2000()); m_left->setFrameInfo(info); m_right->setFrameInfo(info);
    m_left->setFrame(frame,m_stereoActive?0:-1,m_swap->isChecked(),m_grid->isChecked());
    if(m_stereoActive) m_right->setFrame(frame,1,m_swap->isChecked(),m_grid->isChecked());
    m_syncPanel->setPreviewMetadata(metadata,filePreview);
    m_state->setText(filePreview?QStringLiteral("●  文件帧预览"):QStringLiteral("●  正在预览"));
}
void MainWindow::statistics() {
    updateCameraButtons();
    if(!m_connected) return;
    const auto decode=m_capture.health().value("preview").toObject();
    const auto failures=quint64(decode.value("decode_errors").toInteger());
    if(failures>m_reportedDecodeErrors) {
        m_reportedDecodeErrors=failures;
        log(QStringLiteral("预览解码拒绝 %1 帧：%2。请导出接收诊断，其中保留异常JPEG原始字节。")
            .arg(failures).arg(decode.value("last_decode_error").toString()));
    }
    const auto elapsed=m_statsClock.restart(); if(elapsed<=0) return;
    const auto count=m_capture.count(); m_lastFps=(count-m_lastCount)*1000.0/elapsed; m_lastCount=count;
    const double display=(m_displayCount-m_lastDisplayCount)*1000.0/elapsed; m_lastDisplayCount=m_displayCount;
    if(m_mainTabs->currentIndex()==0&&m_lastFps>0&&display==0&&m_capture.elapsed()>3000) {
        const bool stripes=decode.value("striped_eyes").toInt()!=0;
        m_state->setText(stripes?QStringLiteral("●  检测到竖条，等待正常双目帧"):
            QStringLiteral("●  收到视频样本，预览未更新"));
        if(!m_previewWarning) {
            m_previewWarning=true;
            log(QStringLiteral("收到视频样本但预览未更新：输入 %1 FPS，解码 %2 ms。%3")
                .arg(m_lastFps,0,'f',2).arg(m_capture.decodeMs(),0,'f',2)
                .arg(m_capture.previewError().isEmpty()?QStringLiteral("请重新连接相机；此状态不会显示为正常预览。"):m_capture.previewError()));
        }
    } else if(display>0) m_previewWarning=false;
    m_left->setFps(m_lastFps);m_right->setFps(m_lastFps);
    if(m_lastFps==0&&count>0) m_state->setText(QStringLiteral("●  等待视频帧"));
    if(!m_smokeReport.isEmpty()) m_samples.append(QJsonObject{{"elapsed_ms",m_capture.elapsed()},{"count",qint64(count)},{"input_fps",m_lastFps},{"preview_fps",display}});
}
void MainWindow::snapshot() {
    Protocol::FrameMetadata metadata; auto frame=m_capture.latest(nullptr,&metadata);
    if(m_importedFrame.isValid()) {frame=m_importedFrame; metadata=m_importedMetadata;}
    const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("保存当前文本状态"),
        "WIT_State_"+QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")+".json","JSON (*.json)");
    if(path.isEmpty())return;
    auto report=m_syncPanel->snapshotInfo(metadata);report["capture_health"]=m_capture.health();
    report["video_receive_diagnostics"]=textOnlyVideoDiagnostics(m_capture.receiveDiagnostics());
    report["image_payloads_saved"]=false;
    QSaveFile file(path);const auto bytes=QJsonDocument(report).toJson();
    const bool ok=file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
    log(ok?QStringLiteral("文本状态已保存：")+path:QStringLiteral("文本状态保存失败，请检查目录权限与磁盘空间"));
}
void MainWindow::saveOriginalEvidence() {
    const auto evidence=m_capture.lastStripeEvidence();
    if(evidence.jpeg.isEmpty()) {
        log(QStringLiteral("本次运行尚未捕获可保存的竖条原始帧"));
        return;
    }
    const auto suggested=QStringLiteral("WIT_Stripe_%1x%2_S%3_F%4.jpg")
        .arg(evidence.size.width()).arg(evidence.size.height()).arg(evidence.session).arg(evidence.index);
    const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("保存原始 MJPG 问题帧"),
        suggested,QStringLiteral("JPEG (*.jpg *.jpeg)"));
    if(path.isEmpty()) return;
    QSaveFile file(path);
    const bool saved=file.open(QIODevice::WriteOnly)&&file.write(evidence.jpeg)==evidence.jpeg.size()&&file.commit();
    log(saved?QStringLiteral("已保存相机原始 MJPG 问题帧：")+path:QStringLiteral("保存原始问题帧失败"));
}
void MainWindow::saveProfile() {
    if(!m_connected||!m_controlsReadbackReady) {log(QStringLiteral("请先连接相机并等待参数回读完成")); return;}
    const QString path=QFileDialog::getSaveFileName(this,QStringLiteral("保存相机参数"),"WIT_camera.json","JSON (*.json)"); if(path.isEmpty()) return;
    QJsonArray params; for(const auto &p:m_properties) params.append(QJsonObject{{"id",int(p.id)},{"camera",p.camera},{"value",int(p.value)},{"automatic",p.automatic}});
    QJsonObject root{{"schema",2},{"device_id",QString::fromUtf8(selectedDevice().id())},{"device_name",selectedDevice().description()},
                     {"format",formatJson(selectedFormat())},{"layout",m_layout->currentIndex()},{"swap",m_swap->isChecked()},{"grid",m_grid->isChecked()},{"properties",params}};
    QSaveFile file(path); const auto bytes=QJsonDocument(root).toJson();
    const bool ok=file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
    log(ok?QStringLiteral("参数配置已保存；可载入重新应用（不写入相机固件）"):QStringLiteral("参数文件保存失败"));
}
void MainWindow::loadProfile() {
    if(m_syncPanel->recordingBusy()){log(QStringLiteral("请先停止录制再载入相机参数"));return;}
    if(!m_connected) {log(QStringLiteral("请先连接目标相机")); return;}
    const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("载入相机参数"),{},"JSON (*.json)"); if(path.isEmpty()) return;
    QFile file(path); if(!file.open(QIODevice::ReadOnly)) {log(QStringLiteral("参数文件读取失败")); return;}
    QJsonParseError parse; const auto doc=QJsonDocument::fromJson(file.readAll(),&parse); const auto root=doc.object();
    const int schema=root["schema"].toInt();
    if(parse.error!=QJsonParseError::NoError||(schema!=1&&schema!=2)) {log(QStringLiteral("参数文件格式无效")); return;}
    if(root["device_id"].toString()!=QString::fromUtf8(selectedDevice().id())) {log(QStringLiteral("参数文件属于其他设备，未应用")); return;}
    const auto requested=root["format"].toObject(); int index=-1;
    if(!StreamSettings::captureSizeEnabled({requested["width"].toInt(),requested["height"].toInt()})) {
        log(QStringLiteral("此版本已禁用 3840 × 1200 相机采集")); return;
    }
    for(int i=0;i<m_formats.size();++i) {
        const auto &candidate=m_formats[i];
        if(candidate.resolution()==QSize(requested["width"].toInt(),requested["height"].toInt())&&
           candidate.pixelFormat()==requested["pixel_format"].toString()) {index=i; break;}
    }
    if(index<0) {log(QStringLiteral("设备当前不支持配置中的视频格式，未应用")); return;}
    m_format->setCurrentIndex(index); start();
    const int mode=schema==1?(root["layout"].toInt()==0?1:2):qBound(0,root["layout"].toInt(),2);
    m_layout->setCurrentIndex(mode); m_swap->setChecked(root["swap"].toBool()); m_grid->setChecked(root["grid"].toBool());
    m_pendingProperties=root["properties"].toArray();
    log(QStringLiteral("配置载入请求已发起，等待相机重启后在后台应用并回读参数"));
}
QJsonObject MainWindow::inventory() const {
    QJsonArray devices;
    for(const auto &d:Capture::devices()) {
        QJsonArray formats;
        for(const auto &f:d.videoFormats()) if(StreamSettings::captureSizeEnabled(f.size)) formats.append(formatJson(f));
        UvcControls controls; QString error; QJsonArray properties;
        if(controls.open(d.id(),d.description(),&error)) for(const auto &p:controls.properties()) properties.append(QJsonObject{{"name",p.name},{"camera",p.camera},{"id",int(p.id)},
            {"min",int(p.minimum)},{"max",int(p.maximum)},{"step",int(p.step)},{"value",int(p.value)},{"automatic",p.automatic},{"auto_supported",p.autoSupported},{"manual_supported",p.manualSupported}});
        devices.append(QJsonObject{{"name",d.description()},{"id",QString::fromUtf8(d.id())},{"formats",formats},{"controls",properties},{"controls_error",error}});
    }
    return {{"application","WITStereoView"},{"qt_version",qVersion()},{"devices",devices}};
}
void MainWindow::startSmoke(int seconds,const QString &deviceHint,const QString &resolution,const QString &report) {
    m_smokeReport=report;
    QString selectionError;
    if(!deviceHint.isEmpty()) {
        QList<int> matches;
        for(int i=0;i<m_devices.size();++i) if(m_devices[i].description().contains(deviceHint,Qt::CaseInsensitive)) matches.append(i);
        if(matches.size()==1) m_device->setCurrentIndex(matches.first());
        else selectionError=QStringLiteral("设备名称匹配数为 %1，需要唯一匹配").arg(matches.size());
    }
    if(!resolution.isEmpty()) {
        const auto size=resolution.split('x',Qt::KeepEmptyParts,Qt::CaseInsensitive);
        const QSize requestedSize=size.size()==2?QSize(size[0].toInt(),size[1].toInt()):QSize();
        if(!StreamSettings::captureSizeEnabled(requestedSize))
            selectionError=QStringLiteral("此版本已禁用 3840 × 1200 相机采集");
        else {
            const auto found=std::find_if(m_formats.cbegin(),m_formats.cend(),[requestedSize](const VideoFormat &mode){
                return mode.size==requestedSize;
            });
            if(found==m_formats.cend()) selectionError=QStringLiteral("未找到请求的视频分辨率：")+resolution;
            else m_format->setCurrentIndex(int(found-m_formats.cbegin()));
        }
    }
    if(selectionError.isEmpty()) start(); else {m_errors<<selectionError; log(selectionError);}
    QTimer::singleShot(seconds*1000,this,[this]{
        const auto frame=m_capture.latest();
        QJsonObject report{{"device",selectedDevice().description()},{"requested_format",formatJson(selectedFormat())},{"frames",qint64(m_capture.count())},
            {"elapsed_ms",m_capture.elapsed()},{"frame_width",frame.width()},{"frame_height",frame.height()},{"samples",m_samples},{"errors",QJsonArray::fromStringList(m_errors)}};
        report["capture_health"]=m_capture.health();
        const QImage image=frame.toImage(); report["image_conversion_ok"]=!image.isNull();
        if(!image.isNull()) { const QString path=m_smokeReport+".frame.png"; report["frame_saved"]=image.save(path); }
        report["window_saved"]=grab().save(m_smokeReport+".window.png");
        const bool passed=m_capture.count()>0&&!image.isNull()&&m_errors.isEmpty(); report["passed"]=passed;
        QSaveFile file(m_smokeReport); auto data=QJsonDocument(report).toJson(); const bool saved=file.open(QIODevice::WriteOnly)&&file.write(data)==data.size()&&file.commit();
        stop(); QApplication::exit(passed&&saved?0:2);
    });
}
