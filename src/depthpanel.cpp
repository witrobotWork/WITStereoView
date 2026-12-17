#include "depthpanel.h"
#include "pointcloudview.h"
#include <QCoreApplication>
#include <QDir>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QUuid>
#include <QMouseEvent>
#include <QSplitter>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QPainter>
#include <QEvent>
#include <QCheckBox>
#include <QDialog>
#include <QtEndian>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

DepthPanel::DepthPanel(QWidget *parent,QString worker,QStringList prefix,QString calibration):QWidget(parent),
    m_worker(worker.isEmpty()?QCoreApplication::applicationDirPath()+"/depth_01611/depth_worker.exe":worker),m_prefix(prefix) {
    setObjectName("depthPanel");m_clock.start();
    auto *outer=new QVBoxLayout(this);outer->setContentsMargins(0,0,0,0);
    auto *scroll=new QScrollArea;scroll->setObjectName("depthScroll");scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);outer->addWidget(scroll);
    auto *body=new QWidget;scroll->setWidget(body);
    auto *layout=new QVBoxLayout(body);layout->setContentsMargins(8,6,8,4);layout->setSpacing(7);layout->setSizeConstraint(QLayout::SetMinimumSize);
    auto *files=new QHBoxLayout;
    m_path=new QLineEdit;m_path->setObjectName("depthCalibrationPath");m_path->setReadOnly(true);m_path->setMinimumWidth(80);
    auto *load=new QPushButton(QStringLiteral("载入 YAML"));load->setObjectName("depthLoadCalibration");
    m_start=new QPushButton(QStringLiteral("开始深度"));m_start->setObjectName("depthStart");
    m_stop=new QPushButton(QStringLiteral("停止"));m_stop->setObjectName("depthStop");m_stop->setEnabled(false);
    files->addWidget(new QLabel(QStringLiteral("标定参数")));files->addWidget(m_path,1);files->addWidget(load);files->addWidget(m_start);files->addWidget(m_stop);layout->addLayout(files);
    storageBar=new QWidget;storageBar->hide();layout->addWidget(storageBar);
    m_summary=new QLabel;m_summary->setWordWrap(true);m_summary->setObjectName("depthCalibrationSummary");layout->addWidget(m_summary);
    auto *modes=new QHBoxLayout;
    m_mode=new QComboBox;m_mode->setObjectName("depthMode");m_mode->addItem(QStringLiteral("增强预览 · SGBM + WLS"),"enhanced");m_mode->addItem(QStringLiteral("严格验证 · 原始过滤"),"strict");
    m_mode->addItem(QStringLiteral("轻量对照 · BM + WLS"),"bm_wls");
    m_mode->addItem(QStringLiteral("五路径 · SGBM + WLS"),"sgbm5_wls");
    m_mode->addItem(QStringLiteral("全路径 · SGBM HH + WLS"),"hh_wls");
    m_mode->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);m_mode->setMinimumContentsLength(21);
    m_mode->setToolTip(QStringLiteral("前三个 SGBM 对照使用不同聚合路径。BM 为块匹配算法；效果与性能以当前场景实测为准。"));
    m_visual=new QCheckBox(QStringLiteral("视觉增强"));m_visual->setObjectName("depthVisual");m_visual->setChecked(true);
    m_visual->setToolTip(QStringLiteral("局部补洞仅供显示，不参与读数和点云。实时自动色阶随场景平滑变化。"));
    m_autoColor=new QCheckBox(QStringLiteral("自动色阶"));m_autoColor->setObjectName("depthAutoColor");m_autoColor->setChecked(true);
    m_cloudEstimated=new QCheckBox(QStringLiteral("点云含平滑估计"));m_cloudEstimated->setObjectName("depthCloudEstimated");m_cloudEstimated->setChecked(true);
    modes->addWidget(new QLabel(QStringLiteral("深度模式")));modes->addWidget(m_mode);modes->addWidget(m_visual);modes->addWidget(m_autoColor);modes->addWidget(m_cloudEstimated);
    auto *enlarge=new QPushButton(QStringLiteral("放大四视图"));enlarge->setObjectName("depthEnlargeViews");modes->addWidget(enlarge);
    auto *modeHint=new QLabel(QStringLiteral("补洞仅供显示 · 悬停查看类型"));modeHint->setWordWrap(true);modes->addWidget(modeHint,1);layout->addLayout(modes);
    auto *algorithmHint=new QLabel;algorithmHint->setObjectName("depthAlgorithmHint");algorithmHint->setWordWrap(true);
    algorithmHint->setStyleSheet("color:#526984;font-size:11px;");layout->addWidget(algorithmHint);
    auto *params=new QHBoxLayout;
    m_quality=new QComboBox;m_quality->setObjectName("depthQuality");m_quality->addItem(QStringLiteral("流畅 · 480（1/4 宽高）"),480);m_quality->addItem(QStringLiteral("均衡 · 640"),640);m_quality->addItem(QStringLiteral("细节 · 960（1/2 宽高）"),960);m_quality->setCurrentIndex(0);
    m_quality->setToolTip(QStringLiteral("相对默认每目 1920×1080：480×270 为 1/16 像素，960×540 为 1/4 像素；深度结果独立于相机显示帧率。"));
    m_disparities=new QComboBox;m_disparities->setObjectName("depthDisparities");for(int n:{64,96,128,256})m_disparities->addItem(QString::number(n),n);m_disparities->setCurrentIndex(0);
    m_block=new QComboBox;m_block->setObjectName("depthBlock");for(int n:{3,5,7,9})m_block->addItem(QString::number(n),n);m_block->setCurrentIndex(2);
    m_p2=new QComboBox;m_p2->setObjectName("depthP2");
    m_p2->setToolTip(QStringLiteral("P2 越大，平面越平滑，过大可能模糊物体边界。改变窗口后按面积缩放。"));
    const auto updateP2=[this]{
        const QSignalBlocker guard(m_p2);
        const int factor=m_p2->count()?m_p2->currentData().toInt():48;
        const int b=m_block->currentData().toInt();
        m_p2->clear();
        for(int n:{32,40,48,64})m_p2->addItem(QString::number(n*b*b),n);
        m_p2->setCurrentIndex(m_p2->findData(factor));
    };
    updateP2();connect(m_block,&QComboBox::currentIndexChanged,this,updateP2);
    m_near=new QDoubleSpinBox;m_far=new QDoubleSpinBox;
    for(auto *box:{m_near,m_far}){box->setRange(.05,100);box->setDecimals(2);box->setSuffix(" m");box->setFixedWidth(100);box->setKeyboardTracking(false);box->installEventFilter(this);box->setStyleSheet("QDoubleSpinBox { padding: 3px 6px; } QDoubleSpinBox QLineEdit { padding:0px; }");}
    m_near->setObjectName("depthNear");m_far->setObjectName("depthFar");m_near->setValue(.30);m_far->setValue(20);
    params->addWidget(new QLabel(QStringLiteral("计算宽度")));params->addWidget(m_quality);params->addWidget(new QLabel(QStringLiteral("视差范围")));params->addWidget(m_disparities);params->addWidget(new QLabel(QStringLiteral("窗口")));params->addWidget(m_block);params->addWidget(new QLabel("P2"));params->addWidget(m_p2);
    params->addWidget(new QLabel(QStringLiteral("近")));params->addWidget(m_near);params->addWidget(new QLabel(QStringLiteral("远")));params->addWidget(m_far);params->addStretch();layout->addLayout(params);
    auto *testRow=new QHBoxLayout;auto *pair=new QPushButton(QStringLiteral("测试左右图"));pair->setObjectName("depthTestPair");auto *live=new QPushButton(QStringLiteral("返回实时"));
    testRow->addWidget(pair);testRow->addWidget(live);
    auto *smooth=new QPushButton(QStringLiteral("室内平滑"));smooth->setObjectName("depthSmoothPreset");
    auto *closeUp=new QPushButton(QStringLiteral("近距细节"));closeUp->setObjectName("depthNearPreset");
    smooth->setToolTip(QStringLiteral("480 宽 · 64 视差 · 7×7 · P2 2352 · 0.30–20 m"));
    closeUp->setToolTip(QStringLiteral("原配置：480 宽 · 96 视差 · 5×5 · P2 800 · 0.20–5 m"));
    testRow->addWidget(smooth);testRow->addWidget(closeUp);
    auto *lines=new QCheckBox(QStringLiteral("极线"));lines->setObjectName("depthEpipolar");testRow->addWidget(lines);
    m_colorScale=new QLabel(QStringLiteral("近：红 / 黄 → 绿 → 蓝：远 · 黑色无有效深度"));testRow->addWidget(m_colorScale,1);m_colorScale->setWordWrap(true);layout->addLayout(testRow);
    m_status=new QLabel(QStringLiteral("先连接相机，再点击开始深度；也可选择一对标定原图离线测试。"));m_status->setObjectName("depthStatus");m_status->setWordWrap(true);layout->addWidget(m_status);
    m_view=new VideoView(QStringLiteral("深度图 · 校正左目 Z / m"));m_view->setObjectName("depthDetailView");m_view->setCompactHeader(true);m_view->setMinimumHeight(220);m_view->setPlaceholder(QStringLiteral("加载当前标定参数并开始深度预览"));m_view->setMouseTracking(true);m_view->installEventFilter(this);layout->addWidget(m_view,1);
    m_metrics=new QLabel(QStringLiteral("SGBM · 等待有效输入"));m_metrics->setObjectName("depthMetrics");m_metrics->setWordWrap(true);layout->addWidget(m_metrics);
    m_probe=new QLabel(QStringLiteral("鼠标查看 Z 深度及来源；增强预览的平滑估计不等于严格测量。"));m_probe->setObjectName("depthProbe");m_probe->setWordWrap(true);layout->addWidget(m_probe);
    // Equal-sized views prevent a wide, shallow depth strip when details open.
    layout->removeWidget(m_view);
    auto *grid=new QSplitter(Qt::Vertical);m_grid=grid;grid->setChildrenCollapsible(false);grid->setObjectName("depthFourViews");
    auto *top=new QSplitter(Qt::Horizontal);auto *bottom=new QSplitter(Qt::Horizontal);
    for(auto *row:{top,bottom})row->setChildrenCollapsible(false);
    m_rectified=new VideoView(QStringLiteral("校正左目 · 同帧"));m_rectified->setObjectName("depthRectifiedView");
    m_right=new VideoView(QStringLiteral("校正右目 · 同帧"));m_right->setObjectName("depthRightView");
    for(auto *eye:{m_rectified,m_right}){eye->installEventFilter(this);eye->setCompactHeader(true);eye->setMinimumHeight(180);}
    connect(lines,&QCheckBox::toggled,this,[this](bool enabled){
        m_rectified->setEpipolar(enabled);m_right->setEpipolar(enabled);
    });
    m_cloud=new PointCloudView;
    top->addWidget(m_rectified);top->addWidget(m_right);bottom->addWidget(m_view);bottom->addWidget(m_cloud);
    for(auto *row:{top,bottom}){row->setStretchFactor(0,1);row->setStretchFactor(1,1);row->setSizes({600,600});}
    grid->addWidget(top);grid->addWidget(bottom);grid->setStretchFactor(0,1);grid->setStretchFactor(1,1);grid->setSizes({320,320});
    layout->insertWidget(layout->indexOf(m_metrics),grid,1);
    connect(enlarge,&QPushButton::clicked,this,[this,grid,top,bottom,layout,lines]{
        if(m_large){m_large->raise();m_large->activateWindow();return;}
        auto *dialog=new QDialog(this);m_large=dialog;dialog->setObjectName("depthLargeViews");
        dialog->setWindowTitle(QStringLiteral("双目 · 深度 · 点云"));auto *content=new QVBoxLayout(dialog);
        auto *bar=new QHBoxLayout; auto *selector=new QComboBox; selector->setObjectName("depthCompareLayout");
        selector->addItem(QStringLiteral("四图对比"),15); selector->addItem(QStringLiteral("左目 / 右目"),3);
        selector->addItem(QStringLiteral("深度 / 点云"),12); selector->addItem(QStringLiteral("左目 / 深度"),5);
        selector->addItem(QStringLiteral("右目 / 深度"),6); selector->addItem(QStringLiteral("左目"),1);
        selector->addItem(QStringLiteral("右目"),2); selector->addItem(QStringLiteral("深度"),4); selector->addItem(QStringLiteral("点云"),8);
        auto *back=new QPushButton(QStringLiteral("返回深度设置"));bar->addWidget(selector);bar->addWidget(new QLabel(QStringLiteral("图像滚轮联动放大 · 双击还原")));bar->addStretch();bar->addWidget(back);
        auto *largeLines=new QCheckBox(QStringLiteral("显示极线"));largeLines->setObjectName("largeEpipolar");largeLines->setChecked(lines->isChecked());
        connect(largeLines,&QCheckBox::toggled,lines,&QCheckBox::setChecked);
        connect(lines,&QCheckBox::toggled,largeLines,&QCheckBox::setChecked);
        bar->insertWidget(1,largeLines);
        content->addLayout(bar);content->addWidget(grid,1);content->addWidget(m_metrics);content->addWidget(m_probe);
        const auto showMask=[this,top,bottom](int mask){
            top->setVisible(mask&3);bottom->setVisible(mask&12);
            m_rectified->setVisible(mask&1);m_right->setVisible(mask&2);m_view->setVisible(mask&4);m_cloud->setVisible(mask&8);
        };
        connect(selector,&QComboBox::currentIndexChanged,dialog,[selector,showMask]{showMask(selector->currentData().toInt());});
        connect(back,&QPushButton::clicked,dialog,&QDialog::close);
        connect(dialog,&QDialog::finished,this,[this,grid,layout,dialog,showMask]{
            for(auto *view:{m_rectified,m_right,m_view})view->setInspectionZoom(1.,{.5,.5});
            showMask(15);layout->addWidget(grid,1);layout->addWidget(m_metrics);layout->addWidget(m_probe);
            m_large=nullptr;dialog->deleteLater();
        });dialog->showMaximized();
    });
    connect(load,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("选择 OpenCV 双目标定文件"),{},"Stereo YAML (*.yaml *.yml)");if(!path.isEmpty()&&loadCalibration(path))emit localSelected();});
    connect(m_start,&QPushButton::clicked,this,&DepthPanel::start);connect(m_stop,&QPushButton::clicked,this,&DepthPanel::stop);
    connect(pair,&QPushButton::clicked,this,[this]{const auto l=QFileDialog::getOpenFileName(this,QStringLiteral("选择逻辑左目原图"),{},"Images (*.png *.bmp *.jpg)");if(l.isEmpty())return;const auto r=QFileDialog::getOpenFileName(this,QStringLiteral("选择同一帧的逻辑右目原图"),QFileInfo(l).absolutePath(),"Images (*.png *.bmp *.jpg)");if(!r.isEmpty())loadPair(l,r);});
    connect(live,&QPushButton::clicked,this,[this]{m_fileFrame={};invalidate(QStringLiteral("已返回实时输入，等待同帧双目图像"));emit inputRequested();});
    const auto changed=[this]{invalidate(QStringLiteral("深度配置已更新，等待新结果"));refreshFile();emit inputRequested();};
    const auto updateMode=[this,updateP2,algorithmHint]{
        const auto mode=m_mode->currentData().toString();const bool bm=mode=="bm_wls";
        m_p2->setEnabled(!bm);m_visual->setEnabled(mode!="strict");m_cloudEstimated->setEnabled(mode!="strict");
        m_block->setItemData(0,bm?QVariant(0):QVariant(),Qt::UserRole-1);
        if(bm&&m_block->currentData().toInt()<5){const QSignalBlocker block(m_block);m_block->setCurrentIndex(m_block->findData(5));updateP2();}
        if(mode=="enhanced")algorithmHint->setText(QStringLiteral("原默认 · SGBM 3WAY + WLS，现有参数和视觉增强保持。用测试左右图切换模式可比较同一帧；关闭自动色阶并统一距离范围可比较颜色。"));
        else if(mode=="strict")algorithmHint->setText(QStringLiteral("严格对照 · 原始 SGBM 3WAY，经左右一致性和纹理筛选；不含 WLS 或补洞。"));
        else if(bm)algorithmHint->setText(QStringLiteral("BM 块匹配 + WLS · 轻量算法对照，弱纹理可能出现更多空洞；P2 不适用，窗口至少 5。"));
        else if(mode=="sgbm5_wls")algorithmHint->setText(QStringLiteral("SGBM 五路径 + WLS · 与原 3WAY 比较不同路径的匹配结果；算法帧率以实测为准。"));
        else algorithmHint->setText(QStringLiteral("SGBM HH 全路径 + WLS · 运算量和内存较高，实时限制一帧在途；建议从 480 宽、64 视差开始对比，不保证优于原模式。"));
    };
    updateMode();
    const auto preset=[this,changed,updateP2,updateMode](bool indoor){
        {
            const QSignalBlocker a(m_quality),b(m_disparities),c(m_block),d(m_p2),e(m_near),f(m_far),g(m_mode),h(m_autoColor);
            m_quality->setCurrentIndex(0);m_disparities->setCurrentIndex(indoor?0:1);
            m_block->setCurrentIndex(indoor?2:1);updateP2();m_p2->setCurrentIndex(m_p2->findData(indoor?48:32));
            m_near->setValue(indoor?.3:.2);m_far->setValue(indoor?20:5);m_mode->setCurrentIndex(0);m_visual->setEnabled(true);m_autoColor->setChecked(true);
        }
        updateMode();changed();
    };
    connect(smooth,&QPushButton::clicked,this,[preset]{preset(true);});
    connect(closeUp,&QPushButton::clicked,this,[preset]{preset(false);});
    for(auto *box:{m_quality,m_disparities,m_block,m_p2})connect(box,&QComboBox::currentIndexChanged,this,changed);
    connect(m_mode,&QComboBox::currentIndexChanged,this,[changed,updateMode]{updateMode();changed();});
    connect(m_visual,&QCheckBox::toggled,this,changed);
    for(auto *check:{m_autoColor,m_cloudEstimated})connect(check,&QCheckBox::toggled,this,changed);
    for(auto *box:{m_near,m_far})connect(box,&QDoubleSpinBox::valueChanged,this,changed);
    m_process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a){a->flags|=CREATE_NO_WINDOW;});
    connect(&m_process,&QProcess::readyReadStandardOutput,this,&DepthPanel::readOutput);connect(&m_process,&QProcess::readyReadStandardError,this,[this]{m_process.readAllStandardError();});
    connect(&m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)fail(QStringLiteral("深度组件启动失败：")+m_process.errorString());});
    connect(&m_process,&QProcess::finished,this,[this](int,QProcess::ExitStatus){if(m_active)fail(QStringLiteral("深度组件退出，请重新启动"));else m_start->setEnabled(true);});
    m_presentTimer.setSingleShot(true);m_presentTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_presentTimer,&QTimer::timeout,this,&DepthPanel::presentNext);
    m_timeout.setSingleShot(true);connect(&m_timeout,&QTimer::timeout,this,[this]{fail(QStringLiteral("深度组件响应超时，请重新启动"));});
    connect(&m_freshness,&QTimer::timeout,this,[this]{
        if(m_active&&m_ready&&m_visible&&m_fileFrame.isValid()&&!m_haveInput)refreshFile();
        if(m_haveInput&&!m_inputFile&&m_clock.elapsed()-m_lastInputMs>2000)invalidate(QStringLiteral("实时输入已停更，旧深度已清除"));
    });m_freshness.start(250);
    loadCalibration(calibration.isEmpty()?QCoreApplication::applicationDirPath()+"/depth_01611/default_stereo.yaml":calibration);
}
void DepthPanel::Slot::release(){
    if(bytes) UnmapViewOfFile(bytes);
    if(mapping) CloseHandle(mapping);
    bytes=nullptr;mapping=nullptr;capacity=0;
}
bool DepthPanel::Slot::reserve(qsizetype required){
    if(capacity>=required)return true;
    release();
    name="Local\\WITDepth_"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,DWORD(required),reinterpret_cast<const wchar_t*>(name.utf16()));
    if(mapping)bytes=static_cast<char*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,required));
    if(bytes)capacity=required;
    return bytes!=nullptr;
}
DepthPanel::~DepthPanel(){if(m_large)m_large->close();m_process.disconnect(this);m_process.kill();m_process.waitForFinished(2000);}
void DepthPanel::attachPreview(VideoView *view){m_compact=view;view->setMouseTracking(true);view->installEventFilter(this);view->setPlaceholder(QStringLiteral("在「深度 / 点云」页启动深度预览\n结果同步显示在此"));}
bool DepthPanel::loadCalibration(const QString &path){
    if(!QFileInfo(path).isFile()){m_status->setText(QStringLiteral("缺少标定文件，请载入 stereo.yaml"));return false;}
    stop();m_info={};m_calibration=QFileInfo(path).absoluteFilePath();m_path->setText(QDir::toNativeSeparators(m_calibration));m_path->setCursorPosition(0);m_path->setToolTip(m_calibration);
    m_summary->setText(QStringLiteral("标定文件已选择，启动时校验矩阵、米制单位和输入尺寸；使用固定参数，不重新求解。"));return true;
}
void DepthPanel::clearResult(){m_result={};m_depthData.clear();m_qualityData.clear();m_completions.clear();m_view->clear();m_rectified->clear();m_right->clear();m_cloud->clear();if(m_compact)m_compact->clear();m_probe->setText(QStringLiteral("鼠标移到深度图查看 Z 深度；黑色表示无有效值"));m_metrics->setText(QStringLiteral("等待新深度结果"));}
void DepthPanel::invalidate(const QString &reason){++m_generation;m_haveInput=false;clearResult();m_status->setText(reason);}
void DepthPanel::setInputVisible(bool visible){if(m_visible==visible)return;m_visible=visible;if(!visible)invalidate(QStringLiteral("页面已暂停深度计算"));else{refreshFile();emit inputRequested();}}
void DepthPanel::start(){
    if(m_active||m_process.state()!=QProcess::NotRunning)return;
    if(!QFileInfo::exists(m_worker)||!QFileInfo::exists(m_calibration)||!m_temp.isValid()){m_status->setText(QStringLiteral("缺少 depth_01611/depth_worker.exe 或标定文件，请保留完整发布目录"));return;}
    invalidate(QStringLiteral("正在加载标定和深度组件…"));m_buffer.clear();m_active=true;m_ready=false;m_inFlight=0;m_dropped=0;for(auto &slot:m_slots)slot.id=0;m_start->setEnabled(false);m_stop->setEnabled(true);
    m_process.setWorkingDirectory(QFileInfo(m_worker).absolutePath());auto args=m_prefix;args<<"--calibration"<<m_calibration<<"--output"<<m_temp.path();m_process.start(m_worker,args);m_timeout.start(30000);emit inputRequested();
}
void DepthPanel::stop(){m_active=false;m_ready=false;m_inFlight=0;m_waiting.clear();m_presentTimer.stop();m_timeout.stop();m_process.kill();invalidate(QStringLiteral("深度已停止"));m_start->setEnabled(m_process.state()==QProcess::NotRunning);m_stop->setEnabled(false);}
void DepthPanel::fail(const QString &text){stop();m_status->setText(text);emit message(text);}
bool DepthPanel::loadPair(const QString &left,const QString &right){
    QImage a(left),b(right);if(a.isNull()||b.isNull()||a.size()!=b.size()){m_status->setText(QStringLiteral("左右原图读取失败或尺寸不一致"));return false;}
    QImage pair(a.width()*2,a.height(),QImage::Format_RGB32);{QPainter painter(&pair);painter.drawImage(0,0,a);painter.drawImage(a.width(),0,b);}
    m_fileFrame=QVideoFrame(pair);invalidate(QStringLiteral("离线同帧图像已载入，点击开始深度；不打开相机"));if(!m_active)start();else refreshFile();return true;
}
void DepthPanel::refreshFile(){if(!m_fileFrame.isValid())return;Protocol::FrameMetadata meta;meta.captureSession=99999;meta.localIndex=1;submit(m_fileFrame,meta,true,false,{},true);}
int DepthPanel::liveLimit() const {
    if(m_mode->currentData().toString()=="hh_wls")return 1;
    const int width=m_quality->currentData().toInt();
    if(width>640)return qMin(2,m_parallel);
    if(width==480 && m_sharedInput && m_parallel==4)return int(m_slots.size());
    return m_parallel;
}
void DepthPanel::submit(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool stereo,bool swapped,const QString &deviceId,bool file,QSize nativeSize){
    if(!m_active||!m_ready||!m_visible||!frame.isValid()||(!file&&m_fileFrame.isValid()))return;
    if(m_haveInput&&(m_lastSession!=metadata.captureSession||m_inputFile!=file||m_inputSwapped!=swapped||m_inputDevice!=deviceId||m_inputWidth!=frame.width()||m_inputHeight!=frame.height()))invalidate(QStringLiteral("输入来源已改变，旧深度已清除"));
    const int w=m_info["width"].toInt(),h=m_info["height"].toInt();
    const auto reject=[this](const QString &text){if(!m_result.isEmpty()||m_haveInput)invalidate(text);else m_status->setText(text);};
    if(!nativeSize.isValid())nativeSize=frame.size();
    const bool reduced=!file && nativeSize==QSize(3840,1080) && frame.size()==QSize(1920,540);
    if(!stereo||nativeSize!=QSize(2*w,h)||(!reduced&&nativeSize!=frame.size())){reject(QStringLiteral("标定要求同帧双目拼接 %1 × %2（每目 %3 × %2），请恢复标定时格式").arg(2*w).arg(h).arg(w));return;}
    const auto expected=m_info["expected_swapped"];if(!file&&expected.isBool()&&swapped!=expected.toBool()){reject(QStringLiteral("左右交换状态与标定不符，请恢复标定时的左右顺序"));return;}
    if(!file&&!m_info["device_id"].toString().isEmpty()&&deviceId!=m_info["device_id"].toString()){reject(QStringLiteral("当前相机与标定来源不同，请载入本相机的参数"));return;}
    if(m_haveInput&&metadata.localIndex<=m_lastIndex&&m_lastSession==metadata.captureSession)return;
    m_lastInputMs=m_clock.elapsed();
    // Bound latency under load. Never overwrite a buffer being filled by a worker.
    const int limit=file?1:liveLimit();
    if(m_inFlight>=limit){++m_dropped;return;}
    auto &slot=*std::find_if(m_slots.begin(),m_slots.end(),[](const Slot &s){return !s.id;});
    if(m_near->value()>=m_far->value()){reject(QStringLiteral("近距离必须小于远距离"));return;}
    auto image=frame.toImage();if(image.isNull())return;
    const int processingWidth=m_quality->currentData().toInt();
    const int processingHeight=qRound(double(processingWidth)*h/w);
    QByteArray payload;payload.reserve(processingWidth*processingHeight*6);
    // Own both eyes before releasing the capture frame. Transfer only the
    // requested calculation size; the worker scales the original intrinsics.
    const auto scaledPair=image.scaled(2*processingWidth,processingHeight,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    for(int eye=0;eye<2;++eye){auto rgb=scaledPair.copy(((eye==1)!=swapped)?processingWidth:0,0,processingWidth,processingHeight).convertToFormat(QImage::Format_RGB888);for(int y=0;y<processingHeight;++y)payload.append(reinterpret_cast<const char*>(rgb.constScanLine(y)),processingWidth*3);}
    m_haveInput=true;m_inputFile=file;m_inputSwapped=swapped;m_inputDevice=deviceId;m_inputWidth=frame.width();m_inputHeight=frame.height();m_lastIndex=metadata.localIndex;m_lastSession=metadata.captureSession;
    slot.id=++m_id;slot.generation=m_generation;slot.frame=metadata.localIndex;slot.submitted=m_clock.elapsed();++m_inFlight;
    QJsonObject header{{"id",qint64(m_id)},{"generation",qint64(m_generation)},{"width",w},{"height",h},{"payload_bytes",payload.size()},
        {"payload_width",processingWidth},{"payload_height",processingHeight},
        {"processing_width",m_quality->currentData().toInt()},{"disparities",m_disparities->currentData().toInt()},{"block",m_block->currentData().toInt()},{"p2_factor",m_p2->currentData().toInt()},
        {"near_m",m_near->value()},{"far_m",m_far->value()},{"mode",m_mode->currentData().toString()},
        {"visual",m_visual->isChecked()&&m_mode->currentData().toString()!="strict"},{"live",!file},{"auto_color",m_autoColor->isChecked()},{"cloud_estimated",m_cloudEstimated->isChecked()}};
    const qsizetype required=qsizetype(processingWidth)*processingHeight*14 + 15000*24;
    if(slot.reserve(required))header["output_mapping"]=slot.name;
    else if(m_parallel>1){fail(QStringLiteral("无法分配深度并行缓冲区，请降低计算宽度后重新启动"));return;}
    if(m_sharedInput && slot.bytes){
        std::memcpy(slot.bytes,payload.constData(),size_t(payload.size()));
        header["shared_input"]=true;
        payload.clear();
    }
    auto packet=QJsonDocument(header).toJson(QJsonDocument::Compact)+'\n';packet+=payload;
    if(m_process.write(packet)!=packet.size()){fail(QStringLiteral("深度图像请求提交失败"));return;}if(m_inFlight==1)m_timeout.start(30000);
}
void DepthPanel::readOutput(){
    m_buffer+=m_process.readAllStandardOutput();
    if(m_buffer.size()>1024*1024){fail(QStringLiteral("深度组件输出异常"));return;}
    while(m_buffer.contains('\n')){
        const auto n=m_buffer.indexOf('\n');const auto line=m_buffer.left(n);m_buffer.remove(0,n+1);
        const auto event=QJsonDocument::fromJson(line).object();
        if(event["event"]=="result" && m_active)m_waiting.append(event);
        else accept(event);
    }
    if(!m_presentTimer.isActive())presentNext();
}
void DepthPanel::presentNext(){
    if(!m_active||m_waiting.isEmpty())return;
    // Keep burst completions in separate UI refreshes. Each queued result owns
    // one of the input slots, so the presentation queue cannot grow unbounded.
    const auto now=m_clock.elapsed();
    const int wait=int(12-(now-m_lastPresented));
    if(wait>0){m_presentTimer.start(wait);return;}
    m_lastPresented=now;
    accept(m_waiting.takeFirst());
    if(!m_waiting.isEmpty())m_presentTimer.start(int(qMax<qint64>(0,12-(m_clock.elapsed()-now))));
}
void DepthPanel::accept(const QJsonObject &event){
    if(!m_active)return;
    const auto type=event["event"].toString();
    if(type=="error"){fail(event["error"].toString());return;}
    if(type=="ready"){m_sharedInput=event["shared_input"].toBool();m_parallel=qBound(1,event["parallel_frames"].toInt(1),4);m_ready=true;m_timeout.stop();m_info=event["calibration"].toObject();m_summary->setText(QStringLiteral("每目 %1 × %2 · 基线 %3 mm · 原标定 RMS %4 px%5").arg(m_info["width"].toInt()).arg(m_info["height"].toInt()).arg(m_info["baseline_mm"].toDouble(),0,'f',3).arg(m_info["rms_stereo_px"].toDouble(),0,'f',3).arg(m_info["rms_stereo_px"].toDouble()>1?QStringLiteral(" · 误差偏大，仅作预览验证"):QString()));m_status->setText(QStringLiteral("深度组件就绪，等待双目图像"));refreshFile();emit inputRequested();return;}
    const auto id=quint64(event["id"].toInteger());
    auto it=std::find_if(m_slots.begin(),m_slots.end(),[id](const Slot &s){return id&&s.id==id;});
    if(it==m_slots.end())return;
    Slot &slot=*it;
    slot.id=0;
    if(--m_inFlight==0)m_timeout.stop();else m_timeout.start(30000);
    if(slot.generation!=m_generation){if(!m_haveInput){refreshFile();emit inputRequested();}return;}
    if(id<=m_lastAcceptedId)return;
    m_lastAcceptedId=id;
    if(type=="request_error"){fail(event["error"].toString());return;}if(type!="result")return;
    const int w=event["width"].toInt(),h=event["height"].toInt();const int count=event["cloud_points"].toInt(-1);
    if(w<=0||h<=0||w>960||h>8192||count<0||count>15000){fail(QStringLiteral("深度输出尺寸异常"));return;}
    QImage depth,rectified;QByteArray cloudBytes;const qsizetype pixels=qsizetype(w)*h;
    if(slot.bytes){
        if(14*pixels+24*count>slot.capacity){fail(QStringLiteral("深度输出超过缓冲区"));return;}
        const auto *base=reinterpret_cast<const uchar*>(slot.bytes);
        depth=QImage(base,w,h,w*3,QImage::Format_BGR888).copy();
        rectified=QImage(base+3*pixels,w*2,h,w*6,QImage::Format_BGR888).copy();
        m_depthData=QByteArray(slot.bytes+9*pixels,4*pixels);
        m_qualityData=QByteArray(slot.bytes+13*pixels,pixels);
        cloudBytes=QByteArray(slot.bytes+14*pixels,count*24);
    }else{
        depth.load(m_temp.filePath("depth.bmp"));rectified.load(m_temp.filePath("rectified.bmp"));
        const auto read=[this](const QString &name){QFile file(m_temp.filePath(name));return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray();};
        m_depthData=read("depth.f32");m_qualityData=read("quality.u8");cloudBytes=read("cloud.f32");
    }
    if(depth.size()!=QSize(w,h)||rectified.size()!=QSize(2*w,h)||m_depthData.size()!=pixels*4||m_qualityData.size()!=pixels||cloudBytes.size()!=count*24){fail(QStringLiteral("深度输出不完整"));return;}
    m_result=event;m_result["frame_index"]=QString::number(slot.frame);m_result["pipeline_ms"]=m_clock.elapsed()-slot.submitted;m_result["file_input"]=m_inputFile;++m_accepted;
    const auto now=m_clock.elapsed();m_completions.append(now);while(m_completions.size()>2&&now-m_completions.front()>2000)m_completions.removeFirst();const double fps=m_completions.size()>1?1000.*(m_completions.size()-1)/qMax<qint64>(1,now-m_completions.front()):-1;
    m_result["depth_fps"]=fps;
    depth=depth.convertToFormat(QImage::Format_RGB32);
    rectified=rectified.convertToFormat(QImage::Format_RGB32);
    for(auto *view:{m_view,m_compact.data()})if(view){view->setImage(depth);view->setFps(fps);}
    QVector<PointCloudView::Point> points;points.reserve(count);
    for(int i=0;i<count;++i){float v[6];bool finite=true;for(int j=0;j<6;++j){const auto bits=qFromLittleEndian<quint32>(cloudBytes.constData()+i*24+j*4);std::memcpy(v+j,&bits,4);finite=finite&&std::isfinite(v[j]);}
        if(finite&&v[2]>0)points.push_back({QVector3D(v[0],v[1],v[2]),QColor::fromRgbF(qBound(0.f,v[3],1.f),qBound(0.f,v[4],1.f),qBound(0.f,v[5],1.f))});}
    const auto q=event["Q"].toArray();
    const auto qValue=[&q](int row,int col){return q.at(row).toArray().at(col).toDouble();};
    m_cloud->setCloud(std::move(points),event["cloud_includes_estimated"].toBool(),QSize(w,h),
                      QPointF(-qValue(0,3),-qValue(1,3)),qValue(2,3),event["center_depth_m"].toDouble(event["depth_p10_m"].toDouble(1.0)));
    m_rectified->setImage(rectified.copy(0,0,w,h));
    m_right->setImage(rectified.copy(w,0,w,h));
    m_rectified->setFps(fps);m_right->setFps(fps);
    if(m_grid->isVisible())m_grid->repaint();
    const auto center=event["center_depth_m"];const auto centerText=center.isDouble()?QStringLiteral("中心 11×11 中位 Z %1 m").arg(center.toDouble(),0,'f',3):QStringLiteral("中心区域无足够有效深度");
    const QString input=(!m_inputFile&&m_cameraFps>=0)?QStringLiteral("相机输入 %1 FPS · ").arg(m_cameraFps,0,'f',1):QString();
    const auto tuning=m_mode->currentText()+QStringLiteral(" · %1×%1 · P2 %2 · ").arg(event["block_size"].toInt()).arg(event["p2"].isNull()?QStringLiteral("不适用"):QString::number(event["p2"].toInt()));
    m_metrics->setText(input+tuning+QStringLiteral("%1 × %2 · 同帧深度 %3 FPS · 单帧 %4 ms · 显示 %5%（严格 %6% / 估计 %7% / 补洞 %10%）· %8 · 点云 %9 点")
        .arg(w).arg(h).arg(fps>=0?QString::number(fps,'f',1):QStringLiteral("--")).arg(event["processing_ms"].toDouble(),0,'f',1)
        .arg((event["valid_fraction"].toDouble()+event["filled_fraction"].toDouble())*100,0,'f',1).arg(event["strict_valid_fraction"].toDouble()*100,0,'f',1)
        .arg(event["estimated_fraction"].toDouble()*100,0,'f',1).arg(centerText).arg(m_cloud->pointCount()).arg(event["filled_fraction"].toDouble()*100,0,'f',1));
    m_status->setText((m_inputFile?QStringLiteral("文件帧 / 非实时"):QStringLiteral("实时深度预览"))+QStringLiteral(" · %1视差已按 Q 矩阵处理 · Z 为校正左相机前向距离").arg(event["min_disparity"].toInt()<0?QStringLiteral("负"):QStringLiteral("正")));
    m_colorScale->setText(QStringLiteral("%1色阶 %2～%3 m · 近红远蓝 · 黑色无效 · 搜索最近约 %4 m")
        .arg(m_autoColor->isChecked()?QStringLiteral("自动"):QStringLiteral("固定")).arg(event["color_near_m"].toDouble(),0,'f',2)
        .arg(event["color_far_m"].toDouble(),0,'f',2).arg(event["nearest_search_m"].toDouble(),0,'f',2));
}
bool DepthPanel::eventFilter(QObject *object,QEvent *event){
    if(m_large && (object==m_rectified || object==m_right || object==m_view)){
        auto *view=static_cast<VideoView*>(object);
        if(event->type()==QEvent::MouseButtonDblClick){
            for(auto *eye:{m_rectified,m_right,m_view})eye->setInspectionZoom(1.,{.5,.5});
            return true;
        }
        if(event->type()==QEvent::Wheel && !view->sourceRect().isEmpty()){
            auto *wheel=static_cast<QWheelEvent*>(event);
            const auto image=view->imageRect(),source=view->sourceRect();
            if(!image.contains(wheel->position()))return true;
            const qreal u=(wheel->position().x()-image.x())/image.width();
            const qreal v=(wheel->position().y()-image.y())/image.height();
            const qreal w=m_result["width"].toInt(),h=m_result["height"].toInt();
            const qreal zoom=qBound(1.,w/source.width()*std::pow(1.0015,wheel->angleDelta().y()),8.);
            const QPointF center((source.x()+u*source.width())/w+(.5-u)/zoom,
                                 (source.y()+v*source.height())/h+(.5-v)/zoom);
            for(auto *eye:{m_rectified,m_right,m_view})eye->setInspectionZoom(zoom,center);
            return true;
        }
    }
    if(event->type()==QEvent::Wheel&&(object==m_near||object==m_far)){event->ignore();return true;}
    if(event->type()==QEvent::MouseMove&&(object==m_view||object==m_compact)&&!m_depthData.isEmpty()){
        auto *view=static_cast<VideoView*>(object);const auto point=static_cast<QMouseEvent*>(event)->position();const auto rect=view->imageRect();
        if(object==m_compact&&!rect.contains(point))emit previewProbe(QStringLiteral("移到深度图查看距离"));
        if(rect.contains(point)){const int w=m_result["width"].toInt(),h=m_result["height"].toInt();const auto source=view->sourceRect();const int x=qBound(0,int(source.x()+(point.x()-rect.x())/rect.width()*source.width()),w-1),y=qBound(0,int(source.y()+(point.y()-rect.y())/rect.height()*source.height()),h-1);const auto bits=qFromLittleEndian<quint32>(m_depthData.constData()+4*(y*w+x));float z;std::memcpy(&z,&bits,4);const bool estimate=m_qualityData.size()>y*w+x&&m_qualityData[y*w+x]==2;m_probe->setText(m_qualityData[y*w+x]==3?QStringLiteral("校正像素 (%1, %2) · 视觉补洞，无测距值").arg(x).arg(y):std::isfinite(z)?QStringLiteral("校正像素 (%1, %2) · Z = %3 m（%4 mm）· %5").arg(x).arg(y).arg(z,0,'f',3).arg(z*1000,0,'f',1).arg(estimate?QStringLiteral("WLS 平滑估计"):QStringLiteral("严格匹配值")):QStringLiteral("校正像素 (%1, %2) · 无有效深度（遮挡 / 低纹理 / 范围外）").arg(x).arg(y));
            if(object==m_compact)emit previewProbe(m_probe->text());
        }
    }return QWidget::eventFilter(object,event);
}
QJsonObject DepthPanel::report() const{return {{"active",m_active},{"ready",m_ready},{"busy",m_inFlight>0},{"in_flight",m_inFlight},{"parallel_frames",m_parallel},{"live_limit",liveLimit()},{"camera_input_fps",m_cameraFps},{"overload_skips",qint64(m_dropped)},{"depth_paints",m_view->paintedFrames()},{"visible_input",m_visible},{"accepted",m_accepted},{"calibration_path",m_calibration},{"calibration",m_info},{"result",m_result},{"status",m_status->text()},{"metrics",m_metrics->text()},{"worker_exists",QFileInfo::exists(m_worker)},{"file_input",m_fileFrame.isValid()},{"cloud_points",m_cloud->pointCount()},{"four_views",true}};}
