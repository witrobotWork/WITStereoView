#include "mainwindow.h"
#include "streamsettings.h"
#include <QApplication>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGroupBox>
#include <QScrollArea>
#include <QScrollBar>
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
#include <QCryptographicHash>
#include <QUuid>
#include <QSaveFile>
#include <QTabWidget>
#include <QCloseEvent>
#include <QStatusBar>
#include <QGridLayout>
#include <QDialogButtonBox>
#include <QDesktopServices>
#include <QUrl>
#include <QPainter>
#include <QMouseEvent>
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
    auto *title=new QLabel(QStringLiteral("双目相机 · IMU 工作台\nWIT STEREO VIEW  /  %1").arg(QCoreApplication::applicationVersion())); title->setObjectName("title");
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
    auto *sidebar=new QWidget; sidebar->setMinimumWidth(252); auto *side=new QVBoxLayout(sidebar); side->setContentsMargins(0,0,5,0); side->setSizeConstraint(QLayout::SetMinimumSize);
    auto *streamBox=new QGroupBox(QStringLiteral("视频流配置"));auto *stream=new QGridLayout(streamBox);stream->setHorizontalSpacing(6);stream->setVerticalSpacing(6);
    m_format=new QComboBox;m_format->setObjectName("formatCombo");m_format->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);m_format->setMinimumContentsLength(14);
    stream->addWidget(new QLabel(QStringLiteral("分辨率")),0,0);stream->addWidget(m_format,0,1,1,2);
    auto *encoding=m_streamFormat=new QLabel;encoding->setObjectName("hint");stream->addWidget(encoding,1,0,1,2);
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
    sideScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); sideScroll->setMinimumWidth(276); sideScroll->setMaximumWidth(360); sideScroll->setWidget(sidebar);
    splitter->addWidget(sideScroll);
    auto *preview=new QWidget; auto *previewLayout=new QVBoxLayout(preview); previewLayout->setContentsMargins(0,0,0,0);
    auto *productTools=new QHBoxLayout;
    m_demoMode=new QCheckBox(QStringLiteral("启用算法演示"));m_demoMode->setObjectName("demoMode");
    m_demoMode->setToolTip(QStringLiteral("显示现有识别、深度和点云示例。关闭后停止相关进程；相机、IMU、同步和标定可独立使用。"));
    auto *developerExport=new QPushButton(QStringLiteral("导出开发资料"));developerExport->setObjectName("exportDeveloperBundle");
    auto *role=new QLabel(QStringLiteral("设备展示与数据验证 · 客户算法独立接入"));role->setWordWrap(true);
    productTools->addWidget(role,1);productTools->addWidget(developerExport);productTools->addWidget(m_demoMode);previewLayout->addLayout(productTools);
    connect(developerExport,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getExistingDirectory(this,QStringLiteral("选择开发资料输出目录"));if(!path.isEmpty())exportDeveloperBundle(path);});
    connect(m_demoMode,&QCheckBox::toggled,this,&MainWindow::setDemoMode);
    m_performance=new QLabel(QStringLiteral("输入 -- FPS · 预览提交 -- FPS · 解码 -- ms"));m_performance->setObjectName("capturePerformance");m_performance->setWordWrap(true);
    m_performance->setToolTip(QStringLiteral("输入为接收计数；预览提交为交给界面的不同帧数，不是屏幕实际刷新率。预览替换不等于传感器丢帧。"));previewLayout->addWidget(m_performance);
    auto *previewTools=new QHBoxLayout;previewTools->setSpacing(10);previewLayout->addLayout(previewTools);
    m_previewTitle=new QLabel;m_previewTitle->setObjectName("sectionTitle");previewTools->addWidget(m_previewTitle);
    m_modeHint=new QLabel;m_modeHint->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    m_modeHint->setStyleSheet("color:#50647b;font-size:12px;");previewTools->addWidget(m_modeHint,1);
    m_left=new VideoView(QStringLiteral("左目 · 原始图像"));m_left->setObjectName("rawLeftView");
    m_right=new VideoView(QStringLiteral("右目 · 原始图像"));m_right->setObjectName("rawRightView");
    m_handPanel=new HandPanel;
    m_algorithm=m_handPanel->view();
    m_depth=new VideoView(QStringLiteral("深度图"));m_depth->setObjectName("depthView");
    m_depth->setPlaceholder(QStringLiteral("在「深度 / 点云」页启动深度预览"));
    m_videoWorkspace=new VideoWorkspace(m_left,m_right,m_depth);
    m_videoWorkspace->setObjectName("videoWorkspace");previewLayout->addWidget(m_videoWorkspace,1);
    auto *selector=m_videoWorkspace->selector();selector->setMinimumWidth(112);
    selector->setToolTip(QStringLiteral("自动布局在深度结果就绪后显示三幅图。双击任一画面可单独放大。"));
    previewTools->addWidget(selector);selector->show();
    auto *expand=new QPushButton(QStringLiteral("全屏预览"));expand->setObjectName("expandPreview");previewTools->addWidget(expand);
    auto *full=new QDialog(this);full->setObjectName("fullCameraPreview");full->setWindowTitle(QStringLiteral("双目 / 深度"));
    full->setWindowModality(Qt::WindowModal);
    auto *fullLayout=new QVBoxLayout(full);fullLayout->setContentsMargins(12,10,12,12);
    connect(expand,&QPushButton::clicked,this,[preview,expand,full,fullLayout]{
        if(full->isVisible()){full->close();return;}
        fullLayout->addWidget(preview);expand->setText(QStringLiteral("退出全屏  Esc"));
        preview->show();full->showFullScreen();
    });
    connect(full,&QDialog::finished,this,[preview,splitter,expand]{
        splitter->addWidget(preview);splitter->setStretchFactor(1,1);
        expand->setText(QStringLiteral("全屏预览"));preview->show();
    });
    auto *probe=new QLabel(QStringLiteral("双击画面放大，再次双击还原"));probe->setObjectName("previewProbe");
    probe->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);probe->setStyleSheet("color:#49647e;padding:1px 4px;");
    previewLayout->addWidget(probe);
    m_log=new QPlainTextEdit; m_log->setReadOnly(true); m_log->setMaximumBlockCount(400); m_log->setFixedHeight(80); m_log->setObjectName("runtimeLog");
    m_mainTabs=new QTabWidget;m_mainTabs->setObjectName("mainPages");
    m_cameraTabs=new QTabWidget;m_cameraTabs->setObjectName("cameraPages");
    splitter->addWidget(preview);splitter->setStretchFactor(1,1);splitter->setChildrenCollapsible(false);splitter->setSizes({276,1200});m_previewPage=splitter;
    m_cameraTabs->addTab(splitter,QStringLiteral("双目预览"));
    m_cameraTabs->addTab(m_handPanel,QStringLiteral("识别演示"));
    m_depthPanel=new DepthPanel;m_depthPage=m_depthPanel;m_depthPanel->setObjectName("depthCloudPage");m_depthPanel->attachPreview(m_depth);
    m_cameraTabs->addTab(m_depthPage,QStringLiteral("深度 / 点云演示"));
    auto *depthBox=m_depthBox=new QGroupBox(QStringLiteral("深度演示 · 可选"));side->addWidget(depthBox);
    auto *depthLayout=new QVBoxLayout(depthBox);depthLayout->setSpacing(9);
    auto *depthActions=new QHBoxLayout;auto *startDepth=new QPushButton(QStringLiteral("开启深度"));auto *depthSettings=new QPushButton(QStringLiteral("深度设置"));
    startDepth->setObjectName("previewToggleDepth");
    depthActions->addWidget(startDepth);depthActions->addWidget(depthSettings);depthLayout->addLayout(depthActions);
    auto *depthStatus=new QLabel;depthStatus->setObjectName("previewDepthStatus");depthStatus->setWordWrap(true);
    depthStatus->setStyleSheet("color:#526984;font-size:12px;");depthLayout->addWidget(depthStatus);
    auto *legend=new QWidget;auto *scale=new QVBoxLayout(legend);scale->setContentsMargins(0,0,0,0);scale->setSpacing(4);
    auto *ramp=new QWidget;ramp->setFixedHeight(8);
    ramp->setStyleSheet("background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #7a0403,stop:0.16 #e6450a,stop:0.35 #f6c83a,stop:0.52 #8fff56,stop:0.7 #19d5cd,stop:0.84 #4683fb,stop:1 #30123b);border-radius:4px;");
    scale->addWidget(ramp);auto *labels=new QHBoxLayout;auto *nearZ=new QLabel;auto *farZ=new QLabel;
    labels->addWidget(nearZ);labels->addStretch();labels->addWidget(farZ);scale->addLayout(labels);
    depthLayout->addWidget(legend);legend->hide();
    connect(startDepth,&QPushButton::clicked,this,[this]{
        if(m_depthPanel->active())m_depthPanel->stop();else m_depthPanel->start();
        refreshPreviewControls();
    });
    const auto updatePreview=[this,startDepth,depthStatus,legend,nearZ,farZ,probe]{
        const auto report=m_depthPanel->report();const auto result=report["result"].toObject();
        const bool active=m_depthPanel->active(),ready=!result.isEmpty();
        startDepth->setText(active?QStringLiteral("停止深度"):QStringLiteral("开启深度"));
        startDepth->setEnabled(active||m_stereoActive);
        const auto format=selectedFormat();m_streamFormat->setText(format.isNull()?QStringLiteral("无可用格式"):QStringLiteral("MJPG  /  %1 FPS").arg(format.targetFps,0,'f',0));
        legend->setVisible(ready);
        if(ready){
            const auto z=result["center_depth_m"];
            depthStatus->setText(QStringLiteral("%1 × %2   ·   %3\n中心深度    %4\n显示占比    %5%    严格 %6%")
                .arg(result["width"].toInt()).arg(result["height"].toInt())
                .arg(result["file_input"].toBool()?QStringLiteral("离线图像"):QStringLiteral("实时深度"))
                .arg(z.isDouble()?QString::number(z.toDouble(),'f',3)+" m":QStringLiteral("无有效值"))
                .arg(result["valid_fraction"].toDouble()*100,0,'f',1).arg(result["strict_valid_fraction"].toDouble()*100,0,'f',1));
            nearZ->setText(QStringLiteral("近  %1 m").arg(result["color_near_m"].toDouble(),0,'f',2));
            farZ->setText(QStringLiteral("%1 m  远").arg(result["color_far_m"].toDouble(),0,'f',2));
        }else if(active)depthStatus->setText(report["status"].toString());
        else depthStatus->setText(m_stereoActive?QStringLiteral("开启后自动显示左右原图和深度图。"):QStringLiteral("当前为单目模式。请选择双目视频格式以启用深度。"));
        if(!ready || !m_depth->isVisible() || !m_depth->underMouse())
            probe->setText(ready?QStringLiteral("双击画面放大或还原    ·    移到深度图查看距离    ·    黑色表示无有效深度"):QStringLiteral("双击画面放大，再次双击还原"));
    };
    connect(this,&MainWindow::refreshPreviewControls,this,updatePreview);
    connect(m_depthPanel,&DepthPanel::previewProbe,probe,&QLabel::setText);
    auto *summaryTimer=new QTimer(this);summaryTimer->setInterval(250);
    connect(summaryTimer,&QTimer::timeout,this,[this]{if(previewPageVisible())refreshPreviewControls();});summaryTimer->start();
    connect(depthSettings,&QPushButton::clicked,this,&MainWindow::showDepthPage);
    connect(m_depthPanel,&DepthPanel::message,this,&MainWindow::log);
    connect(m_depthPanel,&DepthPanel::inputRequested,this,[this]{QTimer::singleShot(0,this,[this]{if(previewPageVisible()||depthPageVisible()){m_lastRendered=0;render();}});});
    m_mainTabs->addTab(m_cameraTabs,QStringLiteral("相机"));
    m_syncPanel=new SyncPanel(&m_capture);
    root->addWidget(m_syncPanel->serialControls());
    m_imuPage=m_syncPanel->createImuOverview(m_mainTabs);m_mainTabs->addTab(m_imuPage,QStringLiteral("IMU"));
    m_calibrationPage=new QWidget;m_calibrationPage->setObjectName("calibrationPage");
    auto *calibrationLayout=new QVBoxLayout(m_calibrationPage);
    calibrationLayout->setContentsMargins(8,4,8,4);calibrationLayout->setSpacing(3);
    auto *calibrationHint=new QLabel(QStringLiteral("双目棋盘格：采样 → 检测角点 → 求解内外参 → 校正检查 → 导出 YAML。相机 / IMU 联合标定仍预留。"));
    calibrationHint->hide();
    auto *calibrationTabs=m_calibrationTabs=new QTabWidget;calibrationTabs->setObjectName("calibrationTabs");
    m_stereoCalibration=new StereoCalibrationPanel;
    calibrationTabs->addTab(m_stereoCalibration,QStringLiteral("双目标定"));
    connect(m_stereoCalibration,&StereoCalibrationPanel::message,this,&MainWindow::log);
    connect(m_stereoCalibration,&StereoCalibrationPanel::depthCalibrationRequested,this,[this](const QString &path){
        if(m_depthPanel->loadCalibration(path)){emit m_depthPanel->localSelected();showDepthPage();log(QStringLiteral("已载入新标定参数，请点击开始深度并验证已知距离：")+path);}
    });
    connect(calibrationTabs,&QTabWidget::currentChanged,this,[this]{updateActivePage();});
    m_kalibrPanel=new KalibrPanel(&m_capture,m_syncPanel->serialReceiver());
    m_kalibrPanel->setSourceProvider([this] {
        QJsonArray props;for(const auto &p:m_properties)props.append(QJsonObject{{"name",p.name},{"id",int(p.id)},{"camera_control",p.camera},{"value",int(p.value)},{"automatic",p.automatic}});
        return QJsonObject{{"device",selectedDevice().description()},{"requested_format",formatJson(selectedFormat())},
            {"epoch2000",m_syncPanel->epoch2000()},{"properties_readback",props},{"properties_ready",m_controlsReadbackReady},
            {"acquisition_blocked",m_syncPanel->recordingBusy()||(m_gd32Panel&&m_gd32Panel->busy())||m_opening||m_stopping||m_closing}};
    });
    connect(m_kalibrPanel,&KalibrPanel::message,this,&MainWindow::log);
    connect(m_kalibrPanel,&KalibrPanel::activityChanged,this,[this](bool active) {
        m_syncPanel->setCalibrationCaptureBusy(active);updateCameraButtons();
        if(!active&&m_closing)QTimer::singleShot(0,this,[this]{close();});
    });
    calibrationTabs->addTab(m_kalibrPanel,QStringLiteral("相机 / IMU 标定"));
    calibrationLayout->addWidget(calibrationTabs,1);m_mainTabs->addTab(m_calibrationPage,QStringLiteral("标定"));
    m_mainTabs->addTab(m_syncPanel,QStringLiteral("同步验证"));
    m_gd32Panel=new Gd32UpgradePanel;
    m_mainTabs->addTab(m_gd32Panel,QStringLiteral("固件升级"));
    root->addWidget(m_mainTabs,1);
    side->addStretch();
    connect(m_handPanel,&HandPanel::message,this,&MainWindow::log);
    connect(m_handPanel,&HandPanel::activityChanged,this,[this]{
        m_capture.setPreviewEnabled(videoPageVisible());
        m_lastRendered=0;
    });
    connect(m_handPanel,&HandPanel::inputRequested,this,[this]{
        QTimer::singleShot(0,this,[this]{
            if(!algorithmPageVisible())return;
            if(m_importedFrame.isValid()){render();return;}
            if(!m_connected)return;
            Protocol::FrameMetadata metadata;const auto frame=m_capture.latest(nullptr,&metadata);
            if(!frame.isValid())return;
            updateViewLayout(frame.size());
            m_handPanel->submit(frame,metadata,m_stereoActive,m_swap->isChecked(),false,m_syncPanel->epoch2000());
        });
    });
    m_gd32Panel->setAcquisitionHooks([this](const QString &action,QString &error){
        if(m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive()){
            error=QStringLiteral("相机正在打开或关闭，请等待完成后操作。");return false;
        }
        if(!m_syncPanel->reserveGd32Maintenance(error))return false;
        if(action!="info")stop();
        return true;
    },[this]{return m_syncPanel->gd32SerialReleased()&&!m_stopping;},
    [this]{m_syncPanel->releaseGd32Maintenance();});
    setupFlash();
    connect(m_gd32Panel,&Gd32UpgradePanel::busyChanged,this,[this](bool){updateCameraButtons();});
    connect(m_gd32Panel,&Gd32UpgradePanel::message,this,&MainWindow::log);
    m_syncPanel->setCameraContextProvider([this] {
        QJsonArray properties;
        if(m_connected) for(const auto &p:m_properties) properties.append(QJsonObject{{"name",p.name},{"unit",p.unit},{"camera_control",p.camera},
            {"id",int(p.id)},{"value",int(p.value)},{"automatic",p.automatic},{"minimum",int(p.minimum)},{"maximum",int(p.maximum)},{"step",int(p.step)}});
        return QJsonObject{{"device_name",selectedDevice().description()},{"device_id",QString::fromUtf8(selectedDevice().id())},
            {"requested_format",formatJson(selectedFormat())},{"measured_input_fps_last_second",m_lastFps},{"input_frame_count",qint64(m_capture.count())},
            {"preview_display_count",qint64(m_displayCount)},{"preview_submission_fps",m_displayFps},{"algorithm_demo_enabled",m_demoEnabled},{"stereo_calibration_path",m_depthPanel->calibrationPath()},{"capture_health",m_capture.health()},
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
        QPushButton#previewToggleDepth:enabled, QPushButton#expandPreview { background:#1769b8;color:white;font-weight:600; }
        QPushButton#previewToggleDepth:hover, QPushButton#expandPreview:hover { background:#125594; }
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
    connect(native,&QPushButton::clicked,this,[this]{if(m_syncPanel->recordingBusy()||m_kalibrPanel->busy()){log(QStringLiteral("采集期间不能修改原生相机参数"));return;} if(!m_capture.running()) {log(QStringLiteral("请先连接相机")); return;} log(QStringLiteral("已请求打开原生属性页，关闭该窗口后继续参数操作")); m_capture.showPropertyPages(winId()); m_syncPanel->cameraTimingChanged(QStringLiteral("已打开相机原生属性页，请复核曝光后重新标定"));});
    connect(save,&QPushButton::clicked,this,&MainWindow::saveProfile); connect(load,&QPushButton::clicked,this,&MainWindow::loadProfile);
    connect(m_snapshot,&QPushButton::clicked,this,&MainWindow::snapshot);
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
    connect(m_layout,&QComboBox::currentIndexChanged,this,[this]{
        updateViewLayout(m_importedFrame.isValid()?m_importedFrame.size():m_connected?m_viewFrameSize:selectedFormat().resolution());
        m_lastRendered=0;render();
    });
    connect(m_format,&QComboBox::currentIndexChanged,this,[this]{ if(!m_connected) updateViewLayout(m_importedFrame.isValid()?m_importedFrame.size():selectedFormat().resolution()); });
    connect(m_swap,&QCheckBox::toggled,this,[this]{ m_depthPanel->invalidate(QStringLiteral("左右交换已改变，等待核对标定顺序"));m_lastRendered=0; render(); }); connect(m_grid,&QCheckBox::toggled,this,[this]{ m_lastRendered=0; render(); });
    connect(&m_devicePoll,&QTimer::timeout,this,[this]{ if(m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive()) return; const auto now=Capture::devices(); if(now.size()!=m_devices.size()) {refreshDevices(); return;} for(int i=0;i<now.size();++i) if(now[i].id()!=m_devices[i].id()) {refreshDevices(); break;} }); m_devicePoll.start(3000);
    connect(&m_capture,&Capture::error,this,[this](const QString &s){
        m_errors<<s; m_startupWatchdog.stop(); m_opening=false; m_stopping=false; m_restart=false;m_retryAfterStop=false;m_pendingProperties={};
        m_properties.clear(); setConnectedUi(false); rebuildControls();
        m_state->setText(QStringLiteral("●  相机启动失败")); log(QStringLiteral("相机启动失败：")+s);
        if(m_syncPanel)m_syncPanel->cameraDisconnected();
        m_handPanel->invalidate(QStringLiteral("相机启动失败 · 等待新输入"));
        m_depthPanel->invalidate(QStringLiteral("相机启动失败，深度已清除"));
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
        m_firstFrame=true; m_snapshot->setEnabled(true);
        m_state->setText(QStringLiteral("●  已收到视频帧"));
        log(QStringLiteral("已收到首个视频帧，距连接请求 %1 ms").arg(m_startupClock.elapsed()));
    });
    connect(&m_capture,&Capture::sampleRejected,this,[this](quint64 rejected,quint64 bytes){
        log(QStringLiteral("JPEG完整性检查未通过（%1 字节）：未显示该样本，保留上一画面；累计 %2 帧。可导出接收诊断查看原始字节。").arg(bytes).arg(rejected));
    });
    connect(&m_capture,&Capture::stopped,this,[this]{
        m_stopping=false; setConnectedUi(false); log(QStringLiteral("相机已关闭，设备资源已释放"));
        m_handPanel->invalidate(QStringLiteral("相机已关闭 · 等待新输入"));
        m_depthPanel->invalidate(QStringLiteral("相机已关闭，深度已清除"));
        if(m_syncPanel)m_syncPanel->cameraDisconnected();
        if(m_closing) QTimer::singleShot(0,this,&QWidget::close);
        else if(m_restart) {m_restart=false; QTimer::singleShot(0,this,&MainWindow::start);}
        else if(m_retryAfterStop) {
            m_retryAfterStop=false;m_cameraRetryDelay.start();
            m_state->setText(QStringLiteral("●  设备已释放，准备自动重开"));updateCameraButtons();
        }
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
    m_cameraRetryDelay.setSingleShot(true);m_cameraRetryDelay.setInterval(400);
    connect(&m_cameraRetryDelay,&QTimer::timeout,this,[this]{startCamera(true);});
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
    connect(m_mainTabs,&QTabWidget::currentChanged,this,[this]{updateActivePage();});
    connect(m_cameraTabs,&QTabWidget::currentChanged,this,[this]{updateActivePage();});
    connect(&m_renderTimer,&QTimer::timeout,this,&MainWindow::render); m_renderTimer.setTimerType(Qt::PreciseTimer); m_renderTimer.start(33);
    connect(&m_statsTimer,&QTimer::timeout,this,&MainWindow::statistics); m_statsTimer.start(1000);
    if(m_syntheticCapture) {
        m_devicePoll.stop(); QSignalBlocker deviceSignals(m_device),formatSignals(m_format);
        m_devices={{"synthetic-check-device",QStringLiteral("合成冷启动检查（不访问硬件）")}};
        m_formats={{QSize(64,32),60,60,"MJPG",0,60}};
        m_device->addItem(m_devices[0].description()); m_format->addItem("64 × 32");
    } else refreshDevices();
    setDemoMode(false);
    setConnectedUi(false); rebuildControls();emit refreshPreviewControls();
    // Account for the user's DPI/font scaling. The entire sidebar can scroll
    // rather than compress buttons and labels into overlapping rows.
    streamBox->ensurePolished(); stream->activate();
    streamBox->setMinimumHeight(streamBox->minimumSizeHint().height());
    log(QStringLiteral("Qt %1 · 相机 / IMU / 标定 / 同步验证 / 固件升级").arg(qVersion()));
}
MainWindow::~MainWindow() {
    // Removing the selected page emits currentChanged while its members are
    // already destroyed. Stop page callbacks before deleting child panels.
    m_mainTabs->blockSignals(true);m_cameraTabs->blockSignals(true);m_calibrationTabs->blockSignals(true);
    m_renderTimer.stop();m_statsTimer.stop();m_recordClockTimer.stop();m_devicePoll.stop();
    disconnect(m_kalibrPanel,nullptr,this,nullptr);delete m_kalibrPanel;m_kalibrPanel=nullptr;
    disconnect(m_depthPanel,nullptr,this,nullptr);delete m_depthPanel;m_depthPanel=nullptr;
    disconnect(m_handPanel,nullptr,this,nullptr);
    delete m_handPanel;m_handPanel=nullptr;
    m_capture.close();
    // SyncPanel drains the capture metadata queue on shutdown and must be
    // destroyed before the Capture member, rather than by QWidget's base dtor.
    delete m_syncPanel; m_syncPanel=nullptr;
}
void MainWindow::showSyncPage(const QString &serialFile) {
    m_mainTabs->setCurrentWidget(m_syncPanel);
    if(!serialFile.isEmpty()) m_syncPanel->replayFile(serialFile);
}
bool MainWindow::previewPageVisible() const {
    return m_mainTabs->currentWidget()==m_cameraTabs&&m_cameraTabs->currentWidget()==m_previewPage;
}
bool MainWindow::algorithmPageVisible() const {
    return m_mainTabs->currentWidget()==m_cameraTabs&&m_cameraTabs->currentWidget()==m_handPanel;
}
bool MainWindow::calibrationPageVisible() const {
    return m_mainTabs->currentWidget()==m_calibrationPage&&m_calibrationTabs->currentWidget()==m_stereoCalibration;
}
void MainWindow::updateActivePage() {
    if(!calibrationPageVisible()&&m_stereoCalibration)m_stereoCalibration->invalidateInput();
    if(m_depthPanel)m_depthPanel->setInputVisible(m_demoEnabled&&(previewPageVisible()||depthPageVisible()));
    m_capture.setDepthPreview(depthPageVisible());
    m_renderTimer.setInterval((depthPageVisible()||previewPageVisible())?8:33);
    m_capture.setPreviewEnabled(videoPageVisible());
    if(videoPageVisible()) {m_lastRendered=0;m_previewProgressMs=m_startupClock.isValid()?m_startupClock.elapsed():0;render();}
}
QJsonObject MainWindow::modulesDisplayCheck(const QString &path) {
    const bool basic=!m_demoEnabled&&!m_cameraTabs->isTabVisible(1)&&!m_cameraTabs->isTabVisible(2)&&!m_handPanel->active()&&!m_depthPanel->active();
    QJsonArray names;for(int i=0;i<m_mainTabs->count();++i)names.append(m_mainTabs->tabText(i));
    bool passed=names==QJsonArray{QStringLiteral("相机"),"IMU",QStringLiteral("标定"),QStringLiteral("同步验证"),QStringLiteral("固件升级")};
    QJsonObject result{{"basic_mode_default",basic},{"main_sections",names},{"camera_subpages",m_cameraTabs->count()},
        {"shared_serial_controls",findChildren<QComboBox*>("acquisitionSerialPort").size()==1},
        {"attitude_before_page_switch",m_syncPanel->imuOverviewInfo()},
        {"hardware_opened_by_check",false}};
    const auto save=[&](const QString &suffix) {QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);return grab().save(path+suffix+".png");};
    resize(1440,1000);
    m_mainTabs->setCurrentWidget(m_cameraTabs);m_cameraTabs->setCurrentIndex(0);
    passed=save(".camera")&&passed;
    showImuPage();QApplication::processEvents();
    auto *pose=findChild<ImuAttitudeView*>("imuAttitude3D");auto *values=findChild<QLabel*>("imuAttitudeValues");
    result["imu_3d_visible"]=pose&&pose->isVisible();result["quaternion_values_visible"]=values&&values->isVisible();
    result["pose_report"]=pose?pose->report():QJsonObject();
    passed=save(".imu")&&passed;
    resize(1080,740);passed=save(".imu-small")&&passed;
    result["imu_small_actual_width"]=width();
    result["quaternion_text_not_clipped"]=values&&values->height()>=values->heightForWidth(values->width());
    resize(1440,1000);showCalibrationPage();
    auto *cal=findChild<QTabWidget*>("calibrationTabs");result["calibration_subpages"]=cal?cal->count():0;
    result["kalibr_capture_available"]=m_kalibrPanel!=nullptr;
    result["kalibr_capture"]=m_kalibrPanel->report();
    result["stereo_calibration_available"]=m_stereoCalibration!=nullptr;
    result["stereo_calibration"]=m_stereoCalibration->report();
    if(cal) {
        cal->setCurrentIndex(0);passed=save(".calibration-stereo")&&passed;
        cal->setCurrentIndex(1);passed=save(".calibration-imu")&&passed;
        resize(1080,740);passed=save(".kalibr-small")&&passed;
        result["kalibr_small_actual_width"]=width();
        result["kalibr_no_horizontal_overflow"]=true;
        for(auto *scroll:m_kalibrPanel->findChildren<QScrollArea*>())
            if(scroll->horizontalScrollBar()->maximum()>0)result["kalibr_no_horizontal_overflow"]=false;
        passed=result["kalibr_no_horizontal_overflow"].toBool()&&passed;resize(1440,1000);
    }
    showSyncPage();passed=save(".sync")&&passed;
    showGd32Page();auto *firmware=findChild<QTabWidget*>("firmwareTabs");
    QJsonArray fw;if(firmware)for(int i=0;i<firmware->count();++i)fw.append(firmware->tabText(i));
    result["firmware_sections"]=fw;
    if(firmware) {firmware->setCurrentIndex(1);passed=save(".firmware-spca2688")&&passed;}
    const auto before=result["attitude_before_page_switch"].toObject()["attitude"].toObject();
    const auto after=m_syncPanel->imuOverviewInfo()["attitude"].toObject();
    result["page_switch_keeps_sample"]=before["seq"]==after["seq"]&&before["epoch"]==after["epoch"];
    setDemoMode(true);
    const bool demos=m_cameraTabs->isTabVisible(1)&&m_cameraTabs->isTabVisible(2);
    setDemoMode(false);
    QString bundle;const bool exported=exportDeveloperBundle(QFileInfo(path).absolutePath(),&bundle);
    result["developer_bundle"]=bundle;result["demo_toggle_works"]=demos;result["developer_export_passed"]=exported;
    result["passed"]=passed&&basic&&demos&&exported&&result["shared_serial_controls"].toBool()&&result["imu_3d_visible"].toBool()&&result["quaternion_values_visible"].toBool()&&
        result["quaternion_text_not_clipped"].toBool()&&result["page_switch_keeps_sample"].toBool()&&m_kalibrPanel&&cal&&cal->count()==2&&m_cameraTabs->count()==3&&fw==QJsonArray{QStringLiteral("GD32 / IMU"),QStringLiteral("相机 ISP")};
    return result;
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
    m_format->clear(); m_formats=StreamSettings::formats(selectedDevice().videoFormats(&formatError));
    int initial=0;
    for(int i=0;i<m_formats.size();++i) {
        const auto size=m_formats[i].resolution();
        m_format->addItem(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
        m_format->setItemData(i,formatName(m_formats[i]),Qt::ToolTipRole);
        if(size==QSize(3840,1080)) initial=i;
    }
    if(m_formats.isEmpty()) {
        m_format->addItem(QStringLiteral("未读取到可用 MJPG 分辨率"));
        if(!selectedDevice().isNull()) log(formatError.isEmpty()?QStringLiteral("未读取到可用 MJPG 分辨率；请检查相机格式和设备状态。"):formatError);
    } else m_format->setCurrentIndex(initial);
    updateViewLayout(selectedFormat().resolution());
}
void MainWindow::updateViewLayout(QSize frameSize) {
    if(!frameSize.isValid())frameSize=QSize(3840,1080);
    const bool stereo=StreamSettings::useStereo(m_layout->currentIndex(),frameSize);
    if(m_viewInitialized&&stereo==m_stereoActive&&frameSize==m_viewFrameSize)return;
    if(m_depthPanel)m_depthPanel->invalidate(QStringLiteral("图像尺寸或单双目布局改变，等待新输入"));
    m_viewFrameSize=frameSize;
    const QSize eyeSize(stereo?frameSize.width()/2:frameSize.width(),frameSize.height());
    m_left->setReferenceSize(eyeSize);m_right->setReferenceSize(eyeSize);
    m_algorithm->setReferenceSize(eyeSize);m_depth->setReferenceSize(eyeSize);
    m_videoWorkspace->setStereo(stereo);
    m_viewInitialized=true;m_stereoActive=stereo;m_swap->setEnabled(stereo);
    m_left->setTitle(stereo?QStringLiteral("左目原图"):QStringLiteral("单目原图"));
    m_right->setTitle(QStringLiteral("右目原图"));
    m_left->setPlaceholder(QStringLiteral("等待相机图像\n选择设备后点击「连接相机」"));
    m_right->setPlaceholder(QStringLiteral("等待右目图像"));
    if(!stereo)m_right->clear();
    m_previewTitle->setText(QStringLiteral("%1  %2 × %3").arg(stereo?QStringLiteral("每目"):QStringLiteral("单目")).arg(eyeSize.width()).arg(eyeSize.height()));
    m_modeHint->clear();emit refreshPreviewControls();
}
void MainWindow::updateRecordingTime() {
    const auto ms=m_syncPanel->recordingElapsedMs();
    const auto text=QStringLiteral("录制时间  %1:%2:%3.%4").arg(ms/3600000,2,10,QChar('0'))
        .arg(ms/60000%60,2,10,QChar('0')).arg(ms/1000%60,2,10,QChar('0')).arg(ms/100%10);
    if(m_recordClock->text()!=text)m_recordClock->setText(text);
}
bool MainWindow::checkStereoPreview(const QString &path,const QString &left,const QString &right) {
    if(m_capture.running()||!m_depth->hasImage())return false;
    // Only used by --check-depth. Reuse the already calculated file pair without opening a device.
    QImage a(left),b(right);
    if(a.isNull()||b.size()!=a.size())return false;
    const auto eye=a.size();
    m_cameraTabs->setCurrentWidget(m_previewPage);
    m_videoWorkspace->setStereo(true);
    m_left->setTitle(QStringLiteral("左目原图"));m_right->setTitle(QStringLiteral("右目原图"));
    m_previewTitle->setText(QStringLiteral("每目  %1 × %2").arg(eye.width()).arg(eye.height()));
    m_modeHint->setText(QStringLiteral("离线测试 · 同一对左右原图"));
    m_left->setFrame(QVideoFrame(a),-1,false,false);m_right->setFrame(QVideoFrame(b),-1,false,false);
    const auto settle=[] {QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);};
    resize(1440,920);emit refreshPreviewControls();settle();
    bool ok=grab().save(path+".preview.png");
    auto *expand=findChild<QPushButton*>("expandPreview");auto *full=findChild<QDialog*>("fullCameraPreview");
    expand->click();settle();
    ok=full->isVisible()&&m_left->isVisible()&&m_right->isVisible()&&m_depth->isVisible()&&full->grab().save(path+".full.png")&&ok;
    const auto doubleClick=[&]{
        const auto point=m_depth->imageRect().center();
        QMouseEvent ev(QEvent::MouseButtonDblClick,point,m_depth->mapToGlobal(point),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(m_depth,&ev);settle();
    };
    doubleClick();ok=ok&&!m_left->isVisible()&&!m_right->isVisible()&&m_depth->isVisible();
    doubleClick();ok=ok&&m_left->isVisible()&&m_right->isVisible()&&m_depth->isVisible();
    full->reject();settle();
    const auto point=m_depth->imageRect().center();
    QMouseEvent move(QEvent::MouseMove,point,m_depth->mapToGlobal(point),Qt::NoButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(m_depth,&move);
    const auto text=findChild<QLabel*>("previewProbe")->text();
    return ok&&!full->isVisible()&&m_previewPage->isAncestorOf(m_depth)&&text.contains(QStringLiteral("校正像素"));
}
QJsonObject MainWindow::workspaceLayoutCheck(bool syntheticPreview,QSize sourceSize) {
    if(syntheticPreview&&previewPageVisible()&&!m_capture.running()) {
        setDemoMode(true);
        QImage pixels(sourceSize,QImage::Format_RGB32);pixels.fill(QColor("#255b80"));
        {QPainter painter(&pixels);const int w=sourceSize.width()/2,h=sourceSize.height();
            painter.fillRect(w,0,sourceSize.width()-w,h,QColor("#357d65"));
            painter.setPen(QPen(QColor(210,230,250,75),3));for(int x=0;x<sourceSize.width();x+=160)painter.drawLine(x,0,x,h);
            for(int y=0;y<h;y+=120)painter.drawLine(0,y,sourceSize.width(),y);
            for(int eye=0;eye<2;++eye) {
                const int x=eye*w;
                painter.setPen(QPen(QColor("#ffe477"),12));
                painter.drawRect(QRect(x+6,6,w-12,h-12));
                painter.drawEllipse(QPointF(x+w/2.0,h/2.0),h*.24,h*.24);
                for(const QPoint point:{QPoint(x,0),QPoint(x+w-100,0),QPoint(x,h-100),QPoint(x+w-100,h-100)})
                    painter.fillRect(QRect(point,QSize(100,100)),QColor("#ffe477"));
            }}
        Protocol::FrameMetadata metadata;metadata.sequenceValid=true;metadata.sequence=73;metadata.localIndex=1;
        metadata.frameTimeValid=true;metadata.asciiUnixUs=1796083200123456LL;metadata.source="SYNTHETIC LAYOUT CHECK";
        presentFrame(QVideoFrame(pixels),metadata,true);m_left->setFps(60);m_right->setFps(60);
        QImage map(sourceSize.width()/8,sourceSize.height()/4,QImage::Format_RGB32);
        map.fill(QColor("#274564"));m_depth->setImage(map);m_depth->setFps(30);
        m_state->setText(QStringLiteral("● 合成布局检查"));
    }
    QApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QJsonObject result;
    const bool preview=previewPageVisible();
    const auto leftPos=m_left->mapTo(m_videoWorkspace,QPoint()),rightPos=m_right->mapTo(m_videoWorkspace,QPoint());
    const auto depthPos=m_depth->mapTo(m_videoWorkspace,QPoint());
    const bool stacked=leftPos.y()<rightPos.y()&&leftPos.x()<depthPos.x();
    const bool grid=leftPos.x()<rightPos.x()&&leftPos.y()<depthPos.y()&&rightPos.y()<depthPos.y();
    const bool recordingBelow=m_recordBar->mapTo(this,QPoint()).y()>=m_start->mapTo(this,QPoint()).y()+m_start->height();
    m_cameraParameters->click();const bool dialogOpened=m_parameterDialog->isVisible();m_parameterDialog->hide();
    const bool footer=height()-(statusBar()->mapTo(this,QPoint()).y()+statusBar()->height())<=2;
    result["preview_visible"]=preview;result["stereo_above_depth"]=grid;result["recording_below_connection"]=recordingBelow;
    result["parameters_dialog_opens"]=dialogOpened;result["footer_attached_to_bottom"]=footer;
    result["recording_directory_control"]=m_recordDirectoryEdit->isReadOnly();result["recording_clock"]=m_recordClock->text();
    result["imu_overview"]=m_syncPanel->imuOverviewInfo();
    result["algorithm_separate_page"]=m_cameraTabs->indexOf(m_handPanel)>=0&&!m_videoWorkspace->isAncestorOf(m_algorithm);
    result["depth_cloud_separate_page"]=m_cameraTabs->indexOf(m_depthPage)>=0;
    result["input_width"]=m_viewFrameSize.width();result["input_height"]=m_viewFrameSize.height();
    bool aspectFit=true;
    if(preview)for(auto *view:{m_left,m_right,m_depth}) {
        const auto image=view->imageRect();
        const double ratio=double(m_stereoActive?m_viewFrameSize.width()/2:m_viewFrameSize.width())/m_viewFrameSize.height();
        aspectFit=aspectFit&&!image.isEmpty()&&qAbs(image.width()/image.height()-ratio)<1e-6&&
            view->viewportRect().adjusted(-.01,-.01,.01,.01).contains(image);
    }
    result["complete_image_aspect_fit"]=aspectFit;
    const bool fullWidth=m_left->width()+(stacked?m_depth:m_right)->width()+16>=m_videoWorkspace->width()-2;
    const bool usable=m_depth->isVisible()&&m_depth->imageRect().height()>=m_left->imageRect().height()*.95&&m_depth->imageRect().height()>145;
    result["preview_uses_full_workspace_width"]=fullWidth;
    result["eyes_beside_depth"]=stacked;
    result["depth_image_height"]=m_depth->imageRect().height();
    result["left_image_width"]=m_left->imageRect().width();result["left_image_height"]=m_left->imageRect().height();
    result["passed"]=(!preview||((grid||stacked)&&fullWidth&&usable))&&aspectFit&&recordingBelow&&dialogOpened&&footer&&result["imu_overview"].toObject().value("available").toBool();
    return result;
}
void MainWindow::updateCameraButtons() {
    const bool pending=m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive()||(m_gd32Panel&&m_gd32Panel->busy());
    const bool recording=m_syncPanel&&(m_syncPanel->recordingBusy()||(m_kalibrPanel&&m_kalibrPanel->busy()));
    m_start->setEnabled(!pending&&!recording&&!m_connected&&!m_devices.isEmpty());
    m_start->setText(m_stopping?QStringLiteral("正在关闭…"):m_opening?QStringLiteral("正在打开…"):QStringLiteral("连接相机"));
    m_startBoth->setEnabled(!pending&&!recording); m_startBoth->setText(m_opening?QStringLiteral("正在启动…"):QStringLiteral("一键启动"));
    m_stop->setEnabled(!m_stopping&&!m_closing&&(m_connected||m_opening||m_capture.busy()||m_importedFrame.isValid()||m_cameraRetryDelay.isActive()));
    m_stop->setText(m_opening?QStringLiteral("取消打开"):QStringLiteral("断开"));
    m_device->setEnabled(!pending&&!m_connected&&!recording); m_refresh->setEnabled(!pending);
    m_format->setEnabled(!pending&&!recording);m_apply->setEnabled(!pending&&!recording);
    m_controlBody->setEnabled(!recording);m_chooseDirectory->setEnabled(!recording);
    m_recordVideo->setEnabled(!pending&&!(m_kalibrPanel&&m_kalibrPanel->busy())&&((recording&&m_recordVideo->text()!=QStringLiteral("正在保存…"))||m_syncPanel->canRecord()));
    m_snapshot->setEnabled(!pending&&(m_firstFrame||m_importedFrame.isValid()));
}
void MainWindow::setConnectedUi(bool connected) {
    m_connected=connected; updateCameraButtons();
    if(!connected&&m_performance)m_performance->setText(QStringLiteral("未连接 · 实时帧率 -- · 算法演示%1").arg(m_demoEnabled?QStringLiteral("可选"):QStringLiteral("已关闭")));
    if(!connected) m_state->setText(QStringLiteral("●  未连接"));
}
void MainWindow::setDemoMode(bool enabled){
    m_demoEnabled=enabled;
    {const QSignalBlocker block(m_demoMode);m_demoMode->setChecked(enabled);}
    if(!enabled){
        m_cameraTabs->setCurrentWidget(m_previewPage);
        m_handPanel->stop();m_depthPanel->stop();
        m_videoWorkspace->selector()->setCurrentIndex(VideoWorkspace::Originals);
    }else m_videoWorkspace->selector()->setCurrentIndex(VideoWorkspace::Auto);
    m_cameraTabs->setTabVisible(1,enabled);m_cameraTabs->setTabVisible(2,enabled);
    m_depthBox->setVisible(enabled);
    m_videoWorkspace->selector()->setItemData(VideoWorkspace::Depth,enabled?QVariant():QVariant(0),Qt::UserRole-1);
    updateActivePage();emit refreshPreviewControls();
}

bool MainWindow::exportDeveloperBundle(const QString &parent,QString *saved){
    const auto target=QDir(parent).filePath("WIT_Developer_"+QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")+"_"+QUuid::createUuid().toString(QUuid::WithoutBraces).left(6));
    if(!QDir().mkpath(target)){log(QStringLiteral("开发资料目录创建失败"));return false;}
    QJsonObject files;QString failure;
    const auto write=[&](const QString &name,const QByteArray &bytes){
        QSaveFile file(QDir(target).filePath(name));
        if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit()){failure=name+": "+file.errorString();return false;}
        files[name]=QJsonObject{{"bytes",bytes.size()},{"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())}};
        return true;
    };
    const auto copy=[&](const QString &from,const QString &name){QFile file(from);if(!file.open(QIODevice::ReadOnly)){failure=from+": "+file.errorString();return false;}const auto bytes=file.readAll();if(file.error()!=QFileDevice::NoError){failure=file.errorString();return false;}return write(name,bytes);};
    const auto calibration=m_depthPanel->calibrationPath();
    bool ok=copy(calibration,"stereo.yaml");
    const auto dir=QFileInfo(calibration).absoluteDir();
    // Only include IMU bytes that accompany the selected camera bundle.
    // No external or previous-session IMU file is substituted.
    if(ok&&dir.exists("imu.yaml"))ok=copy(dir.filePath("imu.yaml"),"imu.yaml");
    if(ok&&dir.exists("metadata.json"))ok=copy(dir.filePath("metadata.json"),"board_calibration_metadata.json");
    if(ok&&dir.exists("report.json"))ok=copy(dir.filePath("report.json"),"calibration_report.json");
    Protocol::FrameMetadata metadata;m_capture.latest(nullptr,&metadata);
    auto context=m_syncPanel->snapshotInfo(metadata);context["capture_health"]=m_capture.health();
    context["device_name"]=selectedDevice().description();context["device_id"]=QString::fromUtf8(selectedDevice().id());
    context["requested_format"]=formatJson(selectedFormat());context["connected"]=m_connected;
    context["input_fps"]=m_connected?QJsonValue(m_lastFps):QJsonValue();
    context["preview_submission_fps"]=m_connected?QJsonValue(m_displayFps):QJsonValue();
    context["algorithm_demo_enabled"]=m_demoEnabled;context["source_calibration"]=calibration;
    context["calibration_runtime_validation"]=m_depthPanel->report()["calibration"];
    QJsonArray props;for(const auto &p:m_properties)props.append(QJsonObject{{"name",p.name},{"id",int(p.id)},{"camera_control",p.camera},{"value",int(p.value)},{"automatic",p.automatic}});
    context["properties_readback"]=props;context["properties_readback_ready"]=m_controlsReadbackReady;
    context["properties_readback_utc"]=m_controlsReadbackUtc;
    if(ok)ok=write("device_context.json",QJsonDocument(context).toJson());
    const auto guide=QCoreApplication::applicationDirPath()+"/developer";
    for(const auto &name:{"README.md","read_text_capture.py"})if(ok)ok=copy(guide+"/"+name,name);
    QJsonObject manifest{{"schema","wit.developer.bundle.v1"},{"complete",ok},{"application_version",QCoreApplication::applicationVersion()},
        {"created_local",QDateTime::currentDateTime().toString(Qt::ISODateWithMs)},{"files",files},
        {"image_payloads_saved",false},{"time_series_saved",false},{"hardware_access",false},
        {"calibration_source",calibration},{"failure",failure}};
    const bool manifestOk=write("manifest.json",QJsonDocument(manifest).toJson());
    ok=ok&&manifestOk;
    if(saved)*saved=target;
    log(ok?QStringLiteral("开发资料已导出（标定 / 状态 / 说明，不含图像或时序采集）：")+target:QStringLiteral("开发资料导出未完成，检查 manifest.json：")+target+" · "+failure);
    return ok;
}

void MainWindow::setupFlash(){
    m_defaultYaml=m_depthPanel->calibrationPath();
    auto *bar=m_depthPanel->storageBar;bar->show();auto *column=new QVBoxLayout(bar);column->setContentsMargins(0,0,0,0);auto *row=new QHBoxLayout;column->addLayout(row);
    auto *paths=new QHBoxLayout;auto *current=new QLineEdit(m_depthPanel->calibrationPath());current->setReadOnly(true);current->setObjectName("selectedStereoCalibration");
    auto *choose=new QPushButton(QStringLiteral("选择双目标定 YAML"));paths->addWidget(current,1);paths->addWidget(choose);column->addLayout(paths);
    connect(choose,&QPushButton::clicked,this,[this,current]{const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("选择双目标定"),current->text(),"Stereo YAML (*.yaml *.yml)");if(!path.isEmpty()&&m_depthPanel->loadCalibration(path))emit m_depthPanel->localSelected();});
    connect(this,&MainWindow::refreshPreviewControls,current,[this,current]{if(current->text()!=m_depthPanel->calibrationPath()){current->setText(m_depthPanel->calibrationPath());current->setToolTip(current->text());}});
    m_flashPort=new QComboBox;m_flashPort->setObjectName("flashPort");m_flashPort->setMinimumWidth(100);
    auto *refresh=new QPushButton(QStringLiteral("刷新"));
    auto *read=new QPushButton(QStringLiteral("读取 GD32"));read->setObjectName("flashRead");
    auto *save=new QPushButton(QStringLiteral("保存到 GD32"));save->setObjectName("flashSave");
    m_autoFlash=new QCheckBox(QStringLiteral("连接前自动读"));m_autoFlash->setObjectName("flashAuto");
    m_autoFlash->setChecked(QSettings().value("stereo/autoRead",true).toBool());
    m_autoFlash->setToolTip(QStringLiteral("仅在已选串口空闲时读取。进入维护会复位 GD32，手动载入 YAML 优先。"));
    m_flashStatus=new QLabel(QStringLiteral("本地默认 · 等待指定 CH340"));m_flashStatus->setObjectName("flashStatus");m_flashStatus->setWordWrap(true);m_flashStatus->setMinimumWidth(130);
    row->addWidget(m_flashPort);row->addWidget(refresh);row->addWidget(read);row->addWidget(save);row->addWidget(m_autoFlash);row->addWidget(m_flashStatus,1);
    const auto populate=[this]{
        const QSignalBlocker block(m_flashPort);m_flashPort->clear();m_flashPort->addItem(QStringLiteral("选择串口"),QString());
        const auto saved=QSettings().value("stereo/flashPort").toString();
        for(const auto &p:SerialReceiver::ports()){
            if(p.second.contains("DAP",Qt::CaseInsensitive))continue;
            m_flashPort->addItem(p.first,p.first);m_flashPort->setItemData(m_flashPort->count()-1,p.second,Qt::ToolTipRole);
            if(p.first==saved&&p.second==QSettings().value("stereo/flashDevice").toString())m_flashPort->setCurrentIndex(m_flashPort->count()-1);
        }
        if(!m_localYaml)m_flashStatus->setText(m_flashPort->currentIndex()?QStringLiteral("本地默认 · 已选择串口"):QStringLiteral("本地默认 · 等待指定 CH340"));
    };
    populate();
    connect(refresh,&QPushButton::clicked,this,[this,populate]{populate();if(!m_localYaml)m_depthPanel->loadCalibration(m_defaultYaml);});
    connect(m_flashPort,&QComboBox::currentIndexChanged,this,[this]{
        QSettings settings;settings.setValue("stereo/flashPort",m_flashPort->currentData());settings.setValue("stereo/flashDevice",m_flashPort->currentData(Qt::ToolTipRole));
        if(!m_localYaml){m_depthPanel->loadCalibration(m_defaultYaml);m_flashStatus->setText(QStringLiteral("本地默认 · 尚未读板"));}
    });
    connect(m_autoFlash,&QCheckBox::toggled,this,[this](bool checked){QSettings().setValue("stereo/autoRead",checked);if(checked)m_localYaml=false;});
    connect(m_depthPanel,&DepthPanel::localSelected,this,[this]{m_localYaml=true;m_flashStatus->setText(QStringLiteral("手选 YAML 优先 · 读取 GD32 可切换"));});
    connect(m_gd32Panel,&Gd32UpgradePanel::busyChanged,bar,[this,bar](bool busy){bar->setEnabled(!busy);if(busy&&m_afterFlash)m_flashStatus->setText(QStringLiteral("读取 GD32 中…"));});
    const auto transfer=[this](bool write){
        const auto port=m_flashPort->currentData().toString();
        if(port.isEmpty()){m_flashStatus->setText(QStringLiteral("请先选择板卡 CH340 串口"));return;}
        const auto path=m_depthPanel->calibrationPath();
        const auto prompt=write?QStringLiteral("将当前相机标定保存到 %1，保留已有 IMU。空槽将写入未标定占位。\n%2\n%3 字节").arg(port,path).arg(QFileInfo(path).size()):QStringLiteral("从 %1 读取并应用相机标定").arg(port);
        if(QMessageBox::question(this,QStringLiteral("GD32 标定"),prompt+QStringLiteral("\n将断开采集并复位 GD32，请保持供电。继续吗？"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        if(m_gd32Panel->transferCalibration(port,write?path:QString()))m_flashStatus->setText(write?QStringLiteral("正在保存并读回校验…"):QStringLiteral("正在读取…"));
    };
    connect(read,&QPushButton::clicked,this,[transfer]{transfer(false);});connect(save,&QPushButton::clicked,this,[transfer]{transfer(true);});
    connect(m_gd32Panel,&Gd32UpgradePanel::calibrationDone,this,[this](bool ok,const QString &detail,QJsonObject r){
        const int pending=m_afterFlash;m_afterFlash=0;
        QString message=ok?QStringLiteral("板上无标定"):detail;
        const auto path=r["camera"].toString();QFile f(path);
        bool valid=ok&&r["configured"].toBool()&&r["verified"].toBool();
        if(valid){
            valid=f.open(QIODevice::ReadOnly)&&QCryptographicHash::hash(f.readAll(),QCryptographicHash::Sha256).toHex()==r["camera_sha256"].toString().toLatin1()&&m_depthPanel->loadCalibration(path);
            message=valid?QStringLiteral("GD32 槽 %1 · 版本 %2 · %3 B · 已校验%4").arg(r["slot"].toString().toUInt(nullptr,16)==0x0800C000?"A":"B").arg(r["sequence"].toInteger()).arg(r["camera_bytes"].toInt()).arg(r["imu_placeholder"].toBool()?QStringLiteral(" · IMU 未标定"):QString()):QStringLiteral("读回文件校验失败");
            if(valid)m_localYaml=false;
        }
        if(!valid&&pending){m_depthPanel->loadCalibration(m_defaultYaml);message+=QStringLiteral(" · 使用本地默认");}
        if(!valid&&!pending)message+=QStringLiteral(" · 保留当前文件");
        m_flashStatus->setText(message);log(message);
        if(pending&&!m_closing){
            if(pending==2&&!m_syncPanel->startSerial())return;
            startCamera(false);
        }
    });
}

bool MainWindow::readBeforeConnect(bool together){
    // Synthetic lifecycle checks must never start a board maintenance worker,
    // even when a real CH340 is connected and automatic flash loading is on.
    if(m_syntheticCapture)return false;
    if(!m_autoFlash->isChecked()||m_localYaml||m_connected||m_opening||m_stopping||m_closing||m_gd32Panel->busy()||m_syncPanel->recordingBusy()||selectedDevice().isNull()||selectedFormat().isNull())return false;
    const auto port=m_flashPort->currentData().toString();if(port.isEmpty())return false;
    if(!m_syncPanel->gd32SerialReleased()){
        m_depthPanel->loadCalibration(m_defaultYaml);m_flashStatus->setText(QStringLiteral("采集串口在用 · 使用本地默认"));return false;
    }
    m_afterFlash=together?2:1;
    if(m_gd32Panel->transferCalibration(port))return true;
    m_afterFlash=0;m_depthPanel->loadCalibration(m_defaultYaml);m_flashStatus->setText(QStringLiteral("未能读板 · 使用本地默认"));return false;
}
void MainWindow::start() {
    if(!readBeforeConnect(false))startCamera(false);
}
void MainWindow::startCamera(bool recovering) {
    if(m_gd32Panel&&m_gd32Panel->busy()){log(QStringLiteral("固件维护进行中，请等待完成后连接相机。"));return;}
    if(m_syncPanel->recordingBusy()){log(QStringLiteral("请先停止录制并等待保存完成"));return;}
    if(m_opening||m_stopping||m_closing) {log(QStringLiteral("相机操作正在进行，请等待日志结果")); return;}
    const auto device=selectedDevice(); const auto format=selectedFormat();
    if(device.isNull()||format.isNull()) {log(QStringLiteral("没有可连接的相机 / MJPG 格式")); return;}
    if(m_connected) {m_restart=true; stop(); return;}
    if(!recovering) {m_cameraRetryDelay.stop();m_cameraRetryUsed=false;}
    m_importedFrame=QVideoFrame(); m_lastCount=0; m_lastRendered=0; m_displayCount=0; m_lastDisplayCount=0;
    m_lastFps=0;m_displayFps=0;m_lastDecoded=0; m_depthPanel->setCameraFps(-1);m_statsClock.start(); m_samples=QJsonArray(); m_errors.clear();
    m_reportedDecodeErrors=0;
    m_properties.clear(); m_controlsReadbackReady=false; m_controlsReadbackUtc.clear(); m_firstFrame=false; m_opening=true; m_previewWarning=false;
    m_startupClock.start();m_lastWaitingLog=0;m_openedAtMs=0;m_previewProgressMs=0;m_startupStage=QStringLiteral("等待后台设备绑定");
    updateCameraButtons(); m_state->setText(QStringLiteral("●  正在打开相机"));
    log(QStringLiteral("已接收连接请求：%1 · %2；相机正在后台打开，界面可继续操作")
        .arg(device.description(),formatName(format))); rebuildControls();
    m_capture.setDepthPreview(depthPageVisible());
    m_renderTimer.setInterval((depthPageVisible()||previewPageVisible())?8:33);
    m_capture.setPreviewEnabled(videoPageVisible());
    m_syncPanel->cameraStarting();
    m_capture.open(device,format); m_startupWatchdog.start();
}
void MainWindow::startTogether() {
    if(m_gd32Panel&&m_gd32Panel->busy()){log(QStringLiteral("固件维护进行中，请等待完成后启动采集。"));return;}
    if(m_opening||m_stopping||m_closing||m_cameraRetryDelay.isActive()) {log(QStringLiteral("一键启动已发起，请等待后台相机结果")); return;}
    if(!m_capture.running()&&(selectedDevice().isNull()||selectedFormat().isNull())) {
        log(QStringLiteral("一键启动：请先选择相机与可用 MJPG 格式")); return;
    }
    log(QStringLiteral("已接收一键启动请求，正在发起串口与相机连接"));
    if(!m_capture.running()&&readBeforeConnect(true))return;
    if(!m_syncPanel->startSerial()) return;
    if(!m_capture.running()) startCamera(false);
    log(QStringLiteral("一键启动已发起；相机启动阶段和首帧到达会继续写入日志。软件连接不作为曝光同步触发。"));
}
void MainWindow::stop() {
    if(m_kalibrPanel)m_kalibrPanel->stopCapture(QStringLiteral("相机断开"));
    if(m_stereoCalibration)m_stereoCalibration->invalidateInput();
    if(m_depthPanel)m_depthPanel->invalidate(QStringLiteral("相机断开，旧深度已清除"));
    m_cameraRetryDelay.stop();m_retryAfterStop=false;
    if(m_syncPanel)m_syncPanel->stopRecording(QStringLiteral("相机断开"));
    m_startupWatchdog.stop(); m_opening=false; m_firstFrame=false; m_pendingProperties={}; m_properties.clear();
    m_controlsReadbackReady=false; m_controlsReadbackUtc.clear();
    const bool pending=m_capture.running()||m_capture.busy();
    m_stopping=pending; setConnectedUi(false);
    if(pending) {log(QStringLiteral("已接收取消 / 断开请求，等待后台驱动返回并释放设备")); m_state->setText(QStringLiteral("●  正在关闭相机")); m_capture.close();}
    m_modeHint->clear();m_left->clear(); m_right->clear();m_depth->clear();m_handPanel->invalidate(QStringLiteral("相机已断开 · 等待新输入"));m_importedFrame=QVideoFrame();
    if(m_syncPanel) m_syncPanel->cameraDisconnected();
    updateViewLayout(selectedFormat().resolution()); rebuildControls(); updateCameraButtons();
}
void MainWindow::cameraWatchdog() {
    if(m_gd32Panel&&m_gd32Panel->busy())return;
    if(!m_opening&&!m_connected) {m_startupWatchdog.stop();return;}
    const auto elapsed=m_startupClock.elapsed();
    if(m_connected&&!m_closing&&!m_cameraRetryUsed&&!m_syncPanel->recordingBusy()) {
        QString reason;
        const auto sinceOpen=elapsed-m_openedAtMs;
        const auto lastReceive=m_capture.lastReceiveNs();
        if(!m_firstFrame&&sinceOpen>=6000)
            reason=m_capture.count()?QStringLiteral("启动后 6 秒内未收到完整视频帧"):QStringLiteral("启动后 6 秒内未收到视频数据");
        else if(m_firstFrame&&lastReceive>0&&Protocol::monotonicNs()-lastReceive>=5000000000LL)
            reason=QStringLiteral("视频接收已停更 5 秒");
        else if(m_firstFrame&&(videoPageVisible())&&elapsed-qMax(m_openedAtMs,m_previewProgressMs)>=6000)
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
        m_state->setText(m_opening?QStringLiteral("●  相机仍在打开"):m_stopping?QStringLiteral("●  等待驱动关闭"):QStringLiteral("●  等待相机首帧"));
    }
}
void MainWindow::closeEvent(QCloseEvent *event) {
    if(m_gd32Panel&&m_gd32Panel->busy()){
        event->ignore();QMessageBox::information(this,QStringLiteral("固件操作进行中"),QStringLiteral("请等待查询 / 升级结束；ISP 原厂工具请先确认烧录完成并关闭，再关闭上位机，避免中断固件擦写。"));return;
    }
    m_cameraRetryDelay.stop();
    if(m_kalibrPanel&&m_kalibrPanel->busy()) {
        event->ignore();
        if(!m_closing) {m_closing=true;stop();log(QStringLiteral("正在后台完成 Kalibr 数据保存和检查，完成后退出"));}
        return;
    }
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
    if(!videoPageVisible()) return;
    if(m_importedFrame.isValid()) {presentFrame(m_importedFrame,m_importedMetadata,true); return;}
    if(!m_connected) return;
    quint64 serial=0; Protocol::FrameMetadata metadata; QSize nativeSize; const auto frame=m_capture.latest(&serial,&metadata,&nativeSize);
    if(!frame.isValid()||serial==m_lastRendered) return;
    if(m_lastRendered==0&&!selectedFormat().isNull()&&nativeSize!=selectedFormat().resolution())
        log(QStringLiteral("实际帧尺寸 %1×%2 与请求 %3×%4 不同，以底部实际输入为准").arg(nativeSize.width()).arg(nativeSize.height()).arg(selectedFormat().resolution().width()).arg(selectedFormat().resolution().height()));
    m_lastRendered=serial;++m_displayCount;m_previewProgressMs=m_startupClock.elapsed();
    presentFrame(frame,metadata,false,nativeSize);
}
void MainWindow::presentFrame(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool filePreview,QSize nativeSize) {
    if(filePreview){m_left->setFps(-1);m_right->setFps(-1);}
    updateViewLayout(nativeSize.isValid()?nativeSize:frame.size());
    if(previewPageVisible()){
        const auto info=metadata.previewText(m_syncPanel->epoch2000()).replace('\n',QStringLiteral("     "));
        m_modeHint->setText(filePreview?QStringLiteral("文件帧    ")+info:info);
        m_left->setFrame(frame,m_stereoActive?0:-1,m_swap->isChecked(),m_grid->isChecked());
        if(m_stereoActive) m_right->setFrame(frame,1,m_swap->isChecked(),m_grid->isChecked());
    }
    if(algorithmPageVisible())
        m_handPanel->submit(frame,metadata,m_stereoActive,m_swap->isChecked(),filePreview,m_syncPanel->epoch2000());
    if(calibrationPageVisible())
        m_stereoCalibration->submit(frame,metadata,m_stereoActive,m_swap->isChecked(),QString::fromUtf8(selectedDevice().id()),selectedDevice().description(),filePreview);
    if(m_demoEnabled&&(previewPageVisible()||depthPageVisible()))
        m_depthPanel->submit(frame,metadata,m_stereoActive,m_swap->isChecked(),QString::fromUtf8(selectedDevice().id()),filePreview,nativeSize);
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
    const double display=(m_displayCount-m_lastDisplayCount)*1000.0/elapsed; m_lastDisplayCount=m_displayCount;m_displayFps=display;
    const auto decoded=quint64(decode["decoded"].toInteger());
    const double decodedFps=decoded>=m_lastDecoded?(decoded-m_lastDecoded)*1000.0/elapsed:0;m_lastDecoded=decoded;
    m_performance->setText(QStringLiteral("输入 %1 FPS · 解码 %2 FPS · 预览提交 %3 FPS · 解码 %4 ms\n预览替换 %5 · 解码拒绝 %6 · 帧头队列丢弃 %7 · %8")
        .arg(m_lastFps,0,'f',1).arg(decodedFps,0,'f',1).arg(display,0,'f',1).arg(m_capture.decodeMs(),0,'f',1)
        .arg(decode["preview_replacements"].toInteger()).arg(failures).arg(m_capture.metadataDrops())
        .arg(m_demoEnabled?QStringLiteral("算法帧率见演示页"):QStringLiteral("算法演示已关闭")));
    if((videoPageVisible())&&m_lastFps>0&&display==0&&m_capture.elapsed()>3000) {
        m_state->setText(QStringLiteral("●  已收到视频帧，预览未更新"));
        if(!m_previewWarning) {
            m_previewWarning=true;
            log(QStringLiteral("采集正常但预览未更新：输入 %1 FPS，解码 %2 ms。%3")
                .arg(m_lastFps,0,'f',2).arg(m_capture.decodeMs(),0,'f',2)
                .arg(m_capture.previewError().isEmpty()?QStringLiteral("请重新连接相机；此状态不会显示为正常预览。"):m_capture.previewError()));
        }
    } else if(display>0) m_previewWarning=false;
    m_depthPanel->setCameraFps(m_lastFps);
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
    if(m_syncPanel->recordingBusy()||m_kalibrPanel->busy()){log(QStringLiteral("请先完成采集再载入相机参数"));return;}
    if(!m_connected) {log(QStringLiteral("请先连接目标相机")); return;}
    const QString path=QFileDialog::getOpenFileName(this,QStringLiteral("载入相机参数"),{},"JSON (*.json)"); if(path.isEmpty()) return;
    QFile file(path); if(!file.open(QIODevice::ReadOnly)) {log(QStringLiteral("参数文件读取失败")); return;}
    QJsonParseError parse; const auto doc=QJsonDocument::fromJson(file.readAll(),&parse); const auto root=doc.object();
    const int schema=root["schema"].toInt();
    if(parse.error!=QJsonParseError::NoError||(schema!=1&&schema!=2)) {log(QStringLiteral("参数文件格式无效")); return;}
    if(root["device_id"].toString()!=QString::fromUtf8(selectedDevice().id())) {log(QStringLiteral("参数文件属于其他设备，未应用")); return;}
    const auto requested=root["format"].toObject(); int index=-1;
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
        QJsonArray formats; for(const auto &f:d.videoFormats()) formats.append(formatJson(f));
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
        const auto size=resolution.split('x'); bool found=false;
        if(size.size()==2) for(int i=0;i<m_formats.size();++i)
            if(m_formats[i].resolution()==QSize(size[0].toInt(),size[1].toInt())) {m_format->setCurrentIndex(i); found=true; break;}
        if(!found) selectionError=QStringLiteral("未找到请求的视频分辨率：")+resolution;
    }
    if(selectionError.isEmpty()) start(); else {m_errors<<selectionError; log(selectionError);}
    QTimer::singleShot(seconds*1000,this,[this]{
        const auto frame=m_capture.latest();
        QJsonObject report{{"device",selectedDevice().description()},{"requested_format",formatJson(selectedFormat())},{"frames",qint64(m_capture.count())},
            {"elapsed_ms",m_capture.elapsed()},{"frame_width",frame.width()},{"frame_height",frame.height()},{"samples",m_samples},{"errors",QJsonArray::fromStringList(m_errors)}};
        const QImage image=frame.toImage(); report["image_conversion_ok"]=!image.isNull();
        if(!image.isNull()) { const QString path=m_smokeReport+".frame.png"; report["frame_saved"]=image.save(path); }
        report["window_saved"]=grab().save(m_smokeReport+".window.png");
        const bool passed=m_capture.count()>0&&!image.isNull()&&m_errors.isEmpty(); report["passed"]=passed;
        QSaveFile file(m_smokeReport); auto data=QJsonDocument(report).toJson(); const bool saved=file.open(QIODevice::WriteOnly)&&file.write(data)==data.size()&&file.commit();
        stop(); QApplication::exit(passed&&saved?0:2);
    });
}
