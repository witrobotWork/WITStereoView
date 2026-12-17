#include "stereocalibrationpanel.h"
#include "videoview.h"
#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QWheelEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QUuid>
#include <QSet>
#include <cmath>
#include <QDialogButtonBox>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
QString stamp(){return QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz");}
bool writeJson(const QString &path,const QJsonObject &data) {
    QSaveFile file(path);const auto bytes=QJsonDocument(data).toJson();
    return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
}
QImage annotated(QImage image,const QJsonObject &eye,int columns) {
    const auto points=eye["corners"].toArray();if(points.isEmpty())return image;
    QPainter p(&image);const double scale=qMax(1.,image.width()/900.);
    QPen pen(QColor("#30ee90"),2*scale);p.setPen(pen);
    const auto ids=eye["point_ids"].toArray();
    if(!ids.isEmpty()) {
        auto font=p.font();font.setPixelSize(qMax(16,int(18*scale)));p.setFont(font);
        for(int i=0;i+3<points.size();i+=4) {
            QPolygonF polygon;
            for(int j=0;j<4;++j){const auto xy=points[i+j].toArray();polygon<<QPointF(xy[0].toDouble(),xy[1].toDouble());}
            p.drawPolygon(polygon);p.drawText(polygon[2],QString::number(ids[i].toInt()/4));
        }
        return image;
    }
    for(int i=0;i<points.size();++i) {
        const auto a=points[i].toArray();const QPointF pt(a[0].toDouble(),a[1].toDouble());
        if(i%columns) {const auto b=points[i-1].toArray();p.drawLine(pt,QPointF(b[0].toDouble(),b[1].toDouble()));}
        if(i>=columns) {const auto b=points[i-columns].toArray();p.drawLine(pt,QPointF(b[0].toDouble(),b[1].toDouble()));}
        p.drawEllipse(pt,3*scale,3*scale);
        if(i==0){p.setBrush(QColor("#ff6655"));p.drawEllipse(pt,6*scale,6*scale);p.setBrush(Qt::NoBrush);}
    }
    return image;
}
}

StereoCalibrationPanel::StereoCalibrationPanel(QWidget *parent,QString worker,QStringList prefix)
    :QWidget(parent),m_worker(std::move(worker)),m_prefix(std::move(prefix)) {
    setObjectName("stereoCalibrationPanel");m_clock.start();
    setMinimumWidth(0);
    if(m_worker.isEmpty())m_worker=QCoreApplication::applicationDirPath()+"/calibration_0162/stereo_worker.exe";
    auto *outer=new QVBoxLayout(this);outer->setContentsMargins(0,0,0,0);
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    auto *body=new QWidget;auto *root=new QVBoxLayout(body);root->setSpacing(7);scroll->setWidget(body);outer->addWidget(scroll);
    auto *params=new QHBoxLayout;
    m_boardType=new QComboBox;m_boardType->setObjectName("stereoBoardType");
    m_boardType->addItems({QStringLiteral("棋盘格"),QStringLiteral("AprilGrid · 36h11")});
    params->addWidget(m_boardType);
    m_columns=new QSpinBox;m_columns->setObjectName("stereoBoardColumns");m_columns->setRange(4,31);m_columns->setValue(12);m_columns->setButtonSymbols(QAbstractSpinBox::UpDownArrows);m_columns->setFixedWidth(86);m_columns->setStyleSheet("QSpinBox { padding: 3px 6px; min-height: 17px; } QSpinBox QLineEdit { padding: 0px; }");m_columns->installEventFilter(this);m_columns->setKeyboardTracking(false);
    m_rows=new QSpinBox;m_rows->setObjectName("stereoBoardRows");m_rows->setRange(4,31);m_rows->setValue(9);m_rows->setButtonSymbols(QAbstractSpinBox::UpDownArrows);m_rows->setFixedWidth(86);m_rows->setStyleSheet("QSpinBox { padding: 3px 6px; min-height: 17px; } QSpinBox QLineEdit { padding: 0px; }");m_rows->installEventFilter(this);m_rows->setKeyboardTracking(false);
    m_square=new QDoubleSpinBox;m_square->setObjectName("stereoSquareMm");m_square->setRange(.1,1000);m_square->setDecimals(3);m_square->setValue(20);m_square->setSuffix(" mm");m_square->setButtonSymbols(QAbstractSpinBox::UpDownArrows);m_square->setFixedWidth(132);m_square->setStyleSheet("QDoubleSpinBox { padding: 3px 6px; min-height: 17px; } QDoubleSpinBox QLineEdit { padding: 0px; }");m_square->installEventFilter(this);m_square->setKeyboardTracking(false);
    m_countLabel=new QLabel(QStringLiteral("方格数（横 × 纵）"));params->addWidget(m_countLabel);params->addWidget(m_columns);params->addWidget(new QLabel(QStringLiteral("×")));params->addWidget(m_rows);
    m_sizeLabel=new QLabel(QStringLiteral("单格边长"));params->addWidget(m_sizeLabel);params->addWidget(m_square);params->addStretch();root->addLayout(params);
    m_aprilOptions=new QWidget;auto *aprilRow=new QHBoxLayout(m_aprilOptions);aprilRow->setContentsMargins(0,0,0,0);
    m_gap=new QDoubleSpinBox;m_gap->setObjectName("stereoTagGapMm");m_gap->setRange(0,1000);m_gap->setDecimals(3);m_gap->setValue(18);m_gap->setSuffix(" mm");m_gap->setFixedWidth(132);m_gap->setKeyboardTracking(false);m_gap->installEventFilter(this);
    m_startId=new QSpinBox;m_startId->setObjectName("stereoTagStartId");m_startId->setRange(0,586);m_startId->setValue(0);m_startId->setKeyboardTracking(false);m_startId->installEventFilter(this);
    m_border=new QComboBox;m_border->setObjectName("stereoTagBorderBits");
    m_border->addItem(QStringLiteral("2 层 · Kalibr 板"),2);m_border->addItem(QStringLiteral("1 层 · 标准标签"),1);
    aprilRow->addWidget(new QLabel(QStringLiteral("标签间净距")));aprilRow->addWidget(m_gap);aprilRow->addWidget(new QLabel(QStringLiteral("起始 ID")));aprilRow->addWidget(m_startId);
    aprilRow->addWidget(new QLabel(QStringLiteral("黑边层数")));aprilRow->addWidget(m_border);
    aprilRow->addWidget(new QLabel(QStringLiteral("ID 左下起，向右再向上")));aprilRow->addStretch();m_aprilOptions->hide();root->addWidget(m_aprilOptions);
    m_boardHint=new QLabel;m_boardHint->setObjectName("stereoBoardHint");m_boardHint->setWordWrap(true);root->addWidget(m_boardHint);
    auto *dataset=new QHBoxLayout;
    m_directory=new QLineEdit;m_directory->setObjectName("stereoDatasetDirectory");m_directory->setReadOnly(true);m_directory->setPlaceholderText(QStringLiteral("先新建数据集，原始左右 PNG、角点和元数据会逐对落盘"));
    m_new=new QPushButton(QStringLiteral("新建数据集"));m_new->setObjectName("stereoNewDataset");
    m_load=new QPushButton(QStringLiteral("载入数据集"));m_load->setObjectName("stereoLoadDataset");
    m_redetect=new QPushButton(QStringLiteral("重新检测原图"));m_redetect->setObjectName("stereoRedetect");
    m_redetect->setToolTip(QStringLiteral("从保存的原图重新提取完整黑块外边界，生成新数据集；原图与原标定结果保留。"));
    auto *open=new QPushButton(QStringLiteral("打开目录"));
    dataset->addWidget(m_directory,1);dataset->addWidget(m_new);dataset->addWidget(m_load);dataset->addWidget(m_redetect);dataset->addWidget(open);root->addLayout(dataset);
    auto *actions=new QHBoxLayout;
    m_detect=new QCheckBox(QStringLiteral("实时角点检测"));m_detect->setObjectName("stereoDetect");m_detect->setChecked(true);
    m_auto=new QCheckBox(QStringLiteral("自动采样（≥ 2 秒）"));m_auto->setObjectName("stereoAutoCapture");
    m_capture=new QPushButton(QStringLiteral("采集一对"));m_capture->setObjectName("stereoCapture");m_capture->setStyleSheet("background:#1767dc;color:white;padding:6px 16px;");
    m_rectify=new QCheckBox(QStringLiteral("校正预览 / 极线"));m_rectify->setObjectName("stereoRectify");
    m_solve=new QPushButton(QStringLiteral("开始标定"));m_solve->setObjectName("stereoSolve");
    m_cancel=new QPushButton(QStringLiteral("取消计算"));m_cancel->setObjectName("stereoCancel");
    m_export=new QPushButton(QStringLiteral("导出 YAML"));m_export->setObjectName("stereoExport");
    m_useDepth=new QPushButton(QStringLiteral("用于深度预览"));m_useDepth->setObjectName("stereoUseDepth");
    actions->addWidget(m_detect);actions->addWidget(m_auto);actions->addWidget(m_capture);
    m_cornerFrames=new QCheckBox(QStringLiteral("看角点帧"));m_cornerFrames->setToolTip(QStringLiteral("开启后显示检测完成的精确图像；关闭时实时画面独立刷新"));actions->addWidget(m_cornerFrames);actions->addStretch();
    actions->addWidget(m_rectify);actions->addWidget(m_solve);actions->addWidget(m_cancel);actions->addWidget(m_export);root->addLayout(actions);
    auto *depthRow=new QHBoxLayout;depthRow->addWidget(m_useDepth);depthRow->addWidget(new QLabel(QStringLiteral("求解后先检查校正极线，再用已知距离验证；旧深度参数保留。")),1);root->addLayout(depthRow);
    m_status=new QLabel(QStringLiteral("连接相机后在此预览；使用同一拼接视频帧的左右半幅，不使用异步截图。"));m_status->setObjectName("stereoStatus");m_status->setWordWrap(true);root->addWidget(m_status);
    auto *previewTools=new QHBoxLayout;
    m_eyeMode=new QComboBox;m_eyeMode->setObjectName("stereoEyeMode");m_eyeMode->addItems({QStringLiteral("双目并排"),QStringLiteral("只看左目"),QStringLiteral("只看右目")});
    auto *enlarge=new QPushButton(QStringLiteral("放大预览"));enlarge->setObjectName("stereoEnlargePreview");
    previewTools->addWidget(m_eyeMode);previewTools->addWidget(enlarge);previewTools->addStretch();
    auto *previewHint=new QLabel(QStringLiteral("移动后停稳再采样 · 建议 20～30 对"));previewTools->addWidget(previewHint);root->addLayout(previewTools);
    m_previewHost=new QWidget;m_previewHost->setObjectName("stereoPreviewHost");m_previewHost->setMinimumHeight(380);
    m_previewLayout=new QVBoxLayout(m_previewHost);m_previewLayout->setContentsMargins(0,0,0,0);
    auto *views=new QSplitter(Qt::Horizontal);views->setChildrenCollapsible(false);
    m_left=new VideoView(QStringLiteral("左目 · 实时预览"));m_right=new VideoView(QStringLiteral("右目 · 实时预览"));
    for(auto *view:{m_left,m_right}) {view->setCompactHeader(true);view->setCompactPlaceholder(false);view->setMinimumHeight(340);view->setPlaceholder(QStringLiteral("等待双目图像"));}
    m_left->setObjectName("stereoCalibrationLeft");m_right->setObjectName("stereoCalibrationRight");
    views->addWidget(m_left);views->addWidget(m_right);m_previewLayout->addWidget(views);root->addWidget(m_previewHost,1);
    connect(enlarge,&QPushButton::clicked,this,&StereoCalibrationPanel::enlargePreview);
    connect(m_eyeMode,&QComboBox::currentIndexChanged,this,[this]{m_left->setVisible(m_eyeMode->currentIndex()!=2);m_right->setVisible(m_eyeMode->currentIndex()!=1);});
    m_pairInfo=new QLabel(QStringLiteral("尚无图像"));m_pairInfo->setWordWrap(true);m_pairInfo->setObjectName("stereoPairInfo");root->addWidget(m_pairInfo);
    m_metrics=new QLabel(QStringLiteral("已采集 0 对 · 至少 12 对，建议 20～30 对"));m_metrics->setObjectName("stereoMetrics");m_metrics->setWordWrap(true);root->addWidget(m_metrics);
    m_quality=new QLabel(QStringLiteral("采样会过滤未检出、模糊、棋盘过小和近似重复姿态；校正预览可检查左右对应点是否落在同一极线上。"));
    m_quality->setObjectName("stereoQuality");m_quality->setWordWrap(true);root->addWidget(m_quality);
    auto *detailsToggle=new QPushButton(QStringLiteral("样本列表与质量详情 ▸"));detailsToggle->setCheckable(true);detailsToggle->setObjectName("stereoDetailsToggle");root->addWidget(detailsToggle);
    auto *details=new QWidget;auto *detailsLayout=new QVBoxLayout(details);detailsLayout->setContentsMargins(0,0,0,0);details->hide();
    root->removeWidget(m_quality);detailsLayout->addWidget(m_quality);
    connect(detailsToggle,&QPushButton::toggled,details,&QWidget::setVisible);
    auto *tableRow=new QHBoxLayout;
    m_samples=new QTableWidget(0,5);m_samples->setObjectName("stereoSamples");
    m_samples->setHorizontalHeaderLabels({QStringLiteral("样本"),QStringLiteral("源帧"),QStringLiteral("棋盘占比 L / R"),QStringLiteral("单目 RMS L / R"),QStringLiteral("极线偏差")});
    m_samples->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);m_samples->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_samples->setSelectionMode(QAbstractItemView::SingleSelection);m_samples->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_samples->setMinimumHeight(130);m_samples->setMaximumHeight(185);
    tableRow->addWidget(m_samples,1);
    auto *sampleActions=new QVBoxLayout;m_remove=new QPushButton(QStringLiteral("移除所选样本"));m_remove->setObjectName("stereoRemove");
    sampleActions->addWidget(m_remove);sampleActions->addStretch();tableRow->addLayout(sampleActions);detailsLayout->addLayout(tableRow);root->addWidget(details);
    connect(m_new,&QPushButton::clicked,this,[this]{const auto p=QFileDialog::getExistingDirectory(this,QStringLiteral("选择新数据集的保存位置"));if(!p.isEmpty())createDataset(p);});
    connect(m_load,&QPushButton::clicked,this,[this]{const auto p=QFileDialog::getOpenFileName(this,QStringLiteral("载入标定数据集"),{},QStringLiteral("标定数据集 (dataset.json)"));if(!p.isEmpty())loadDataset(p);});
    connect(m_redetect,&QPushButton::clicked,this,[this]{redetect();});
    connect(open,&QPushButton::clicked,this,[this]{if(!m_manifest.isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_manifest).absolutePath()));});
    connect(m_capture,&QPushButton::clicked,this,[this]{m_captureNext=true;m_status->setText(QStringLiteral("等待下一帧检测并采样…"));});
    connect(m_auto,&QCheckBox::toggled,this,[this](bool on){if(on)m_detect->setChecked(true);updateControls();});
    connect(m_cornerFrames,&QCheckBox::toggled,this,[this](bool on){
        if(on){m_detect->setChecked(true);m_rectify->setChecked(false);}
        m_left->setTitle(on?QStringLiteral("左目 · 角点检测帧"):QStringLiteral("左目 · 实时预览"));
        m_right->setTitle(on?QStringLiteral("右目 · 角点检测帧"):QStringLiteral("右目 · 实时预览"));
    });
    connect(m_detect,&QCheckBox::toggled,this,[this](bool on){if(!on)m_cornerFrames->setChecked(false);});
    connect(m_rectify,&QCheckBox::toggled,this,[this](bool on){if(on)m_cornerFrames->setChecked(false);++m_generation;m_captureNext=false;m_auto->setChecked(false);updateControls();});
    connect(m_remove,&QPushButton::clicked,this,&StereoCalibrationPanel::removeSample);
    connect(m_samples,&QTableWidget::itemSelectionChanged,this,&StereoCalibrationPanel::updateControls);
    connect(m_solve,&QPushButton::clicked,this,&StereoCalibrationPanel::solve);
    connect(m_cancel,&QPushButton::clicked,this,[this]{m_cancelled=true;m_process.kill();m_pending=false;m_operation.clear();m_solveNext=false;m_solveAfterRedetect=false;m_timeout.stop();m_captureNext=false;m_auto->setChecked(false);m_status->setText(QStringLiteral("计算已取消，已保存的采样不受影响"));updateControls();});
    connect(m_export,&QPushButton::clicked,this,[this]{const auto p=QFileDialog::getExistingDirectory(this,QStringLiteral("导出到文件夹（自动创建结果子目录）"));if(!p.isEmpty())exportResult(p);});
    connect(m_columns,&QSpinBox::valueChanged,this,[this]{++m_generation;clearResult();updateBoardHint();});
    connect(m_rows,&QSpinBox::valueChanged,this,[this]{++m_generation;clearResult();updateBoardHint();});
    connect(m_square,&QDoubleSpinBox::valueChanged,this,[this]{++m_generation;clearResult();updateBoardHint();});
    connect(m_gap,&QDoubleSpinBox::valueChanged,this,[this]{++m_generation;clearResult();updateBoardHint();});
    connect(m_startId,&QSpinBox::valueChanged,this,[this]{++m_generation;clearResult();updateBoardHint();});
    connect(m_border,&QComboBox::currentIndexChanged,this,[this]{++m_generation;clearResult();updateBoardHint();});
    connect(m_boardType,&QComboBox::currentIndexChanged,this,[this](int index){
        const QSignalBlocker a(m_columns),b(m_rows),c(m_square);
        m_columns->setRange(index?2:4,index?10:31);m_rows->setRange(index?2:4,index?10:31);
        m_columns->setValue(index?5:12);m_rows->setValue(index?5:9);m_square->setValue(index?60:20);
        ++m_generation;m_captureNext=false;clearResult();updateBoardHint();
    });
    connect(m_useDepth,&QPushButton::clicked,this,[this]{if(!m_result.isEmpty())emit depthCalibrationRequested(m_resultDirectory+"/stereo.yaml");});
    m_timeout.setSingleShot(true);connect(&m_timeout,&QTimer::timeout,this,[this]{m_process.kill();fail(QStringLiteral("标定组件响应超时，采样文件已保留；可重试"));});
#ifdef Q_OS_WIN
    m_process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a){a->flags|=CREATE_NO_WINDOW;});
#endif
    connect(&m_process,&QProcess::readyReadStandardOutput,this,&StereoCalibrationPanel::readOutput);
    connect(&m_process,&QProcess::readyReadStandardError,this,[this]{m_process.readAllStandardError();});
    connect(&m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)fail(QStringLiteral("无法启动标定组件：")+m_process.errorString());});
    connect(&m_process,&QProcess::finished,this,[this](int,QProcess::ExitStatus){if(m_pending&&!m_cancelled)fail(QStringLiteral("标定组件意外退出；数据集已保留"));m_cancelled=false;updateControls();});
    connect(&m_freshness,&QTimer::timeout,this,[this]{
        if(m_haveInput&&m_clock.elapsed()-m_lastFrame>1800)invalidateInput();
    });m_freshness.start(400);updateBoardHint();updateControls();
}

StereoCalibrationPanel::~StereoCalibrationPanel() {
    if(m_previewDialog)m_previewDialog->close();
    m_process.disconnect(this);m_process.kill();m_process.waitForFinished(2000);
}
QJsonObject StereoCalibrationPanel::board() const {
    if(m_boardType->currentIndex()==1)return {{"type","aprilgrid"},{"family","tag36h11"},{"layout","kalibr_bottom_left"},{"columns",m_columns->value()},{"rows",m_rows->value()},{"tag_mm",m_square->value()},{"gap_mm",m_gap->value()},{"start_id",m_startId->value()},{"marker_border_bits",m_border->currentData().toInt()}};
    return {{"columns",m_columns->value()-1},{"rows",m_rows->value()-1},{"square_mm",m_square->value()}};
}
bool StereoCalibrationPanel::eventFilter(QObject *object,QEvent *event) {
    if(event->type()==QEvent::Wheel&&(object==m_columns||object==m_rows||object==m_square||object==m_gap||object==m_startId)) {
        event->ignore();return true;
    }
    return QWidget::eventFilter(object,event);
}
void StereoCalibrationPanel::updateBoardHint() {
    const bool april=m_boardType->currentIndex()==1;m_aprilOptions->setVisible(april);
    m_countLabel->setText(april?QStringLiteral("标签数（横 × 纵）"):QStringLiteral("方格数（横 × 纵）"));
    m_sizeLabel->setText(april?QStringLiteral("完整黑块边长"):QStringLiteral("单格边长"));
    if(april) {
        m_boardHint->setText(QStringLiteral("尺寸量到完整黑块外边界，勿量内部编码；外围小黑块不计入。当前黑边 %1 层；Kalibr tagSize=%2 m、tagSpacing=%3。ID %4～%5，至少 4 个共同标签跨两行两列。")
            .arg(m_border->currentData().toInt()).arg(m_square->value()/1000.,0,'g',6).arg(m_gap->value()/m_square->value(),0,'g',6)
            .arg(m_startId->value()).arg(m_startId->value()+m_columns->value()*m_rows->value()-1));
        return;
    }
    m_boardHint->setText(QStringLiteral("自动检测 %1 × %2 内角点（共 %3 个）")
        .arg(m_columns->value()-1).arg(m_rows->value()-1).arg((m_columns->value()-1)*(m_rows->value()-1)));
}
void StereoCalibrationPanel::enlargePreview() {
    if(m_previewDialog){m_previewDialog->raise();m_previewDialog->activateWindow();return;}
    auto *views=m_left->parentWidget();
    auto *dialog=m_previewDialog=new QDialog(this);dialog->setObjectName("stereoLargePreview");
    dialog->setWindowTitle(QStringLiteral("双目标定 · 大画面预览"));dialog->resize(1600,900);
    auto *layout=new QVBoxLayout(dialog);
    auto *bar=new QHBoxLayout;auto *back=new QPushButton(QStringLiteral("返回标定"));
    auto *capture=new QPushButton(QStringLiteral("采集一对 · Space"));
    auto *eye=new QComboBox;eye->addItems({QStringLiteral("双目并排"),QStringLiteral("只看左目"),QStringLiteral("只看右目")});eye->setCurrentIndex(m_eyeMode->currentIndex());
    auto *status=new QLabel;status->setWordWrap(true);bar->addWidget(back);bar->addWidget(capture);bar->addWidget(eye);bar->addWidget(status,1);layout->addLayout(bar);
    m_previewLayout->removeWidget(views);layout->addWidget(views,1);
    capture->setShortcut(QKeySequence(Qt::Key_Space));
    connect(capture,&QPushButton::clicked,m_capture,&QPushButton::click);
    connect(eye,&QComboBox::currentIndexChanged,m_eyeMode,&QComboBox::setCurrentIndex);
    connect(back,&QPushButton::clicked,dialog,&QDialog::close);
    auto *timer=new QTimer(dialog);connect(timer,&QTimer::timeout,dialog,[this,status,capture]{status->setText(m_status->text());capture->setEnabled(m_capture->isEnabled());});timer->start(100);
    connect(dialog,&QDialog::finished,this,[this,dialog,views]{
        m_previewLayout->addWidget(views);m_previewDialog=nullptr;dialog->deleteLater();
    });dialog->showMaximized();
}
void StereoCalibrationPanel::invalidateInput() {
    ++m_generation;m_haveInput=false;m_captureNext=false;m_auto->setChecked(false);
    m_left->clear();m_right->clear();m_lastSession=0;m_lastIndex=0;
    m_pairInfo->setText(QStringLiteral("输入已停更或改变，等待新的双目帧"));updateControls();
}
void StereoCalibrationPanel::clearResult() {
    m_result={};m_resultDirectory.clear();m_rectify->setChecked(false);
    m_quality->setText(QStringLiteral("等待求解；需要多种位置、距离和倾角的棋盘图像。"));
    updateControls();
}
void StereoCalibrationPanel::updateControls() {
    const bool samples=!m_dataset["samples"].toArray().isEmpty();
    const bool busy=datasetBusy(),legacy=needsRedetection();
    for(QWidget *w:QList<QWidget*>{m_columns,m_rows,m_square,m_boardType,m_gap,m_startId,m_border})w->setEnabled(!samples&&!busy);
    m_new->setEnabled(!busy);m_load->setEnabled(!busy);
    m_redetect->setEnabled(!m_pending&&samples&&m_boardType->currentIndex()==1);
    m_capture->setEnabled(!busy&&!legacy&&m_haveInput&&!m_manifest.isEmpty()&&!m_rectify->isChecked());
    m_auto->setEnabled(!m_manifest.isEmpty()&&!m_rectify->isChecked()&&!busy&&!legacy);
    m_solve->setEnabled(!busy&&m_dataset["samples"].toArray().size()>=12);
    m_remove->setEnabled(!busy&&m_samples->currentRow()>=0);
    m_export->setEnabled(!busy&&!m_result.isEmpty());
    m_useDepth->setEnabled(!busy&&!m_result.isEmpty());
    m_rectify->setEnabled(!m_result.isEmpty()&&!busy);
    m_cancel->setEnabled(m_pending);
}
bool StereoCalibrationPanel::createDataset(const QString &parentDirectory) {
    if(datasetBusy())return false;
    ++m_generation;m_captureNext=false;m_solveNext=false;
    const auto dir=QDir(parentDirectory).filePath("StereoCalibration_"+stamp());
    if(!QDir().mkpath(dir+"/left")||!QDir().mkpath(dir+"/right")){fail(QStringLiteral("无法创建数据集目录"));return false;}
    const auto old=m_manifest;m_manifest=dir+"/dataset.json";
    QJsonObject data{{"schema","wit.stereo.dataset.v1"},{"board",board()},{"samples",QJsonArray{}},
                     {"created_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    if(!saveManifest(data)){m_manifest=old;return false;}
    m_dataset=data;clearResult();m_auto->setChecked(false);m_directory->setText(dir);refreshSamples();
    m_status->setText(QStringLiteral("新数据集已创建；可以采集一对或开启自动采样。"));return true;
}
bool StereoCalibrationPanel::saveManifest(const QJsonObject &data) {
    if(!writeJson(m_manifest,data)){fail(QStringLiteral("保存 dataset.json 失败，请检查磁盘空间与写入权限"));return false;}
    return true;
}
bool StereoCalibrationPanel::loadDataset(const QString &manifest) {
    if(datasetBusy())return false;
    QFile f(manifest);if(!f.open(QIODevice::ReadOnly)||f.size()>8*1024*1024){fail(QStringLiteral("无法读取数据集或文件过大"));return false;}
    const auto data=QJsonDocument::fromJson(f.readAll()).object();const auto b=data["board"].toObject();
    const bool april=b["type"]=="aprilgrid";
    const auto samples=data["samples"].toArray();const auto size=data["image_size"].toArray();
    const int cols=b["columns"].toInt(),rows=b["rows"].toInt();const double square=b[april?"tag_mm":"square_mm"].toDouble();
    if(data["schema"]!="wit.stereo.dataset.v1"||(!b["type"].isUndefined()&&b["type"]!="checkerboard"&&!april)||cols<(april?2:3)||cols>(april?10:30)||rows<(april?2:3)||rows>(april?10:30)||!std::isfinite(square)||square<.1||square>1000||
       (april&&(b["family"]!="tag36h11"||b["layout"]!="kalibr_bottom_left"||!b["gap_mm"].isDouble()||b["gap_mm"].toDouble()<0||b["gap_mm"].toDouble()>2*square||b["start_id"].toInt(-1)<0||b["start_id"].toInt()+cols*rows>587||
                (!b["marker_border_bits"].isUndefined()&&(b["marker_border_bits"]!=1&&b["marker_border_bits"]!=2))))||
       samples.size()>200||(!samples.isEmpty()&&(size.size()!=2||size[0].toInt()<32||size[1].toInt()<32))) {
        fail(QStringLiteral("数据集格式或棋盘参数无效"));return false;
    }
    const QDir dir=QFileInfo(manifest).absoluteDir();const auto root=dir.canonicalPath()+"/";
    for(const auto &v:samples)for(const auto &side:{"left","right"}) {
        const auto s=v.toObject();const auto key=QString::fromLatin1(side);
        const QFileInfo image(dir.filePath(s[key+"_file"].toString()));
        const auto points=s[key+"_corners"].toArray();
        const auto ids=s["point_ids"].toArray();
        bool validIds=ids.size()==points.size()&&ids.size()>=16&&ids.size()%4==0;
        QSet<int> tagRows,tagCols;
        if(april)for(int j=0;j<ids.size();++j) {
            const int id=ids[j].toInt(-1),offset=id/4-b["start_id"].toInt();
            validIds=validIds&&ids[j].isDouble()&&ids[j].toDouble()==id&&id>=4*b["start_id"].toInt()&&id<4*(b["start_id"].toInt()+rows*cols)&&id%4==j%4&&(j==0||id>ids[j-1].toInt());
            tagRows.insert(offset/cols);tagCols.insert(offset%cols);
        }
        validIds=validIds&&tagRows.size()>=2&&tagCols.size()>=2;
        if(!image.isFile()||!image.canonicalFilePath().startsWith(root,Qt::CaseInsensitive)||(april?!validIds:points.size()!=rows*cols)) {
            fail(QStringLiteral("样本图像缺失或角点数据不完整"));return false;
        }
        for(const auto &p:points) {
            const auto xy=p.toArray();
            if(xy.size()!=2||!xy[0].isDouble()||!xy[1].isDouble()||!std::isfinite(xy[0].toDouble())||!std::isfinite(xy[1].toDouble())||
               xy[0].toDouble()<0||xy[1].toDouble()<0||xy[0].toDouble()>=size[0].toInt()||xy[1].toDouble()>=size[1].toInt()) {
                fail(QStringLiteral("样本角点坐标无效"));return false;
            }
        }
    }
    const QSignalBlocker a(m_columns),b2(m_rows),c(m_square),d(m_boardType),e(m_gap),f2(m_startId),g(m_border);
    ++m_generation;m_captureNext=false;m_solveNext=false;
    m_boardType->setCurrentIndex(april?1:0);m_columns->setRange(april?2:4,april?10:31);m_rows->setRange(april?2:4,april?10:31);
    m_columns->setValue(cols+(april?0:1));m_rows->setValue(rows+(april?0:1));m_square->setValue(square);
    m_gap->setValue(april?b["gap_mm"].toDouble():18);m_startId->setValue(april?b["start_id"].toInt():0);
    m_border->setCurrentIndex(m_border->findData(b["marker_border_bits"].toInt(2)));updateBoardHint();
    m_manifest=QFileInfo(manifest).absoluteFilePath();m_dataset=data;m_directory->setText(dir.absolutePath());
    clearResult();m_auto->setChecked(false);refreshSamples();
    m_status->setText(needsRedetection()?QStringLiteral("旧 AprilGrid 角点需重新检测。点击“开始标定”将先从原图生成修正版数据集，保留原数据。"):QStringLiteral("数据集已载入；参数已恢复，可继续采样或求解。"));return true;
}
void StereoCalibrationPanel::refreshSamples() {
    const auto samples=m_dataset["samples"].toArray();m_samples->setRowCount(samples.size());
    const auto errors=m_result.value("per_view").toArray();
    for(int i=0;i<samples.size();++i) {
        const auto s=samples[i].toObject(),error=i<errors.size()?errors[i].toObject():QJsonObject{};
        const QStringList cells{QString::number(i+1),s["frame_index"].toString(),
            QStringLiteral("%1% / %2%").arg(s["left_coverage"].toDouble()*100,0,'f',1).arg(s["right_coverage"].toDouble()*100,0,'f',1),
            error.isEmpty()?QStringLiteral("待求解"):QStringLiteral("%1 / %2 px").arg(error["left_rms_px"].toDouble(),0,'f',3).arg(error["right_rms_px"].toDouble(),0,'f',3),
            error.isEmpty()?QStringLiteral("待求解"):QStringLiteral("%1 px").arg(error["epipolar_mean_px"].toDouble(),0,'f',3)};
        for(int j=0;j<cells.size();++j)m_samples->setItem(i,j,new QTableWidgetItem(cells[j]));
    }
    m_metrics->setText(QStringLiteral("已采集 %1 对 · 至少 12 对，建议 20～30 对 · 原图与角点已保存").arg(samples.size()));updateControls();
}
void StereoCalibrationPanel::removeSample() {
    if(datasetBusy())return;
    const int row=m_samples->currentRow();auto samples=m_dataset["samples"].toArray();
    if(row<0||row>=samples.size())return;
    samples.removeAt(row);auto data=m_dataset;data["samples"]=samples;
    if(!saveManifest(data))return;
    ++m_generation;m_captureNext=false;m_solveNext=false;m_dataset=data;clearResult();refreshSamples();
    m_status->setText(QStringLiteral("已移除所选样本并清除旧求解结果；磁盘原图保留。"));
}
void StereoCalibrationPanel::submit(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,
        bool stereo,bool swapped,const QString &deviceId,const QString &deviceName,bool file) {
    if(!frame.isValid())return;
    const QJsonObject context{{"device_id",deviceId},{"device_name",deviceName},{"swapped",swapped},{"file_input",file}};
    if(m_haveInput&&(context!=m_liveContext||frame.size()!=m_liveSize||metadata.captureSession!=m_liveSession))invalidateInput();
    m_liveContext=context;m_liveSize=frame.size();m_liveSession=metadata.captureSession;
    m_lastFrame=m_clock.elapsed();
    if(!stereo||frame.width()%2) {
        if(m_haveInput)invalidateInput();
        m_status->setText(QStringLiteral("需要左右拼接的双目视频；请在相机参数中选择双目布局。"));return;
    }
    if(!m_haveInput){m_haveInput=true;updateControls();}
    // Live preview never waits for corner detection, disk I/O or calibration.
    if(!m_rectify->isChecked()&&!m_cornerFrames->isChecked()) {
        m_left->setFrame(frame,0,swapped,false);m_right->setFrame(frame,1,swapped,false);
        ++m_previewFrames;
    }
    const int half=frame.width()/2;
    if(!m_cornerFrames->isChecked()&&!m_rectify->isChecked()&&m_clock.elapsed()-m_lastPreviewInfo>=250) {
        m_pairInfo->setText(QStringLiteral("%1 × %2 / 目 · 实时帧 #%3 · 检测 %4 ms · %5")
            .arg(half).arg(frame.height()).arg(metadata.localIndex).arg(m_processingMs,0,'f',0)
            .arg(swapped?QStringLiteral("左右已交换"):QStringLiteral("原始左右顺序")));
        m_lastPreviewInfo=m_clock.elapsed();
    }
    if(m_pending||m_clock.elapsed()-m_lastSubmitted<(m_captureNext?0:(m_rectify->isChecked()?80:250)))return;
    if(m_lastSession==metadata.captureSession&&m_lastIndex==metadata.localIndex)return;
    m_lastSession=metadata.captureSession;m_lastIndex=metadata.localIndex;m_lastSubmitted=m_clock.elapsed();
    const auto pixels=frame.toImage();if(pixels.isNull())return;
    m_pendingLeft=pixels.copy(swapped?half:0,0,half,pixels.height());
    m_pendingRight=pixels.copy(swapped?0:half,0,half,pixels.height());
    m_pendingMetadata=metadata;m_pendingSwapped=swapped;m_pendingFile=file;
    m_pendingContext=context;
    if(m_rectify->isChecked()&&!m_result.isEmpty()) {
        if(m_dataset["source"].toObject()!=m_pendingContext) {
            m_status->setText(QStringLiteral("当前相机或左右顺序与标定数据集不同，已停止校正预览"));m_rectify->setChecked(false);return;
        }
        request({{"report",m_resultDirectory+"/report.json"},
                 {"out_left",m_temp.filePath("rectified_left.bmp")},{"out_right",m_temp.filePath("rectified_right.bmp")}},"rectify");return;
    }
    const bool save=!needsRedetection()&&(m_captureNext||(m_auto->isChecked()&&m_clock.elapsed()-m_lastSaved>=2000));
    m_captureNext=false;m_savePending=save;
    if(!m_detect->isChecked()&&!save)return;
    if(save) {
        const auto samples=m_dataset["samples"].toArray(),size=m_dataset["image_size"].toArray();
        if(m_manifest.isEmpty()){fail(QStringLiteral("请先新建数据集"));return;}
        if(samples.size()>=200){m_auto->setChecked(false);fail(QStringLiteral("已达到 200 对上限"));return;}
        if(!samples.isEmpty()&&(size[0].toInt()!=half||size[1].toInt()!=pixels.height())) {
            m_auto->setChecked(false);fail(QStringLiteral("分辨率与已有样本不同，请恢复原格式或新建数据集"));return;
        }
        if(!samples.isEmpty()&&m_dataset["source"].toObject()!=m_pendingContext) {
            m_auto->setChecked(false);fail(QStringLiteral("相机、文件来源或左右顺序改变，请新建数据集，避免混合标定"));return;
        }
    }
    QJsonArray previous;for(const auto &v:m_dataset["samples"].toArray()) {
        const auto s=v.toObject();previous.append(QJsonObject{{"left_corners",s["left_corners"]},{"right_corners",s["right_corners"]},{"point_ids",s["point_ids"]}});
    }
    QJsonObject data{{"board",board()},{"previous",previous},{"thorough",save}};
    if(save) {
        const auto name=QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_pendingLeftFile="left/"+name+".png";m_pendingRightFile="right/"+name+".png";
        const QDir dir=QFileInfo(m_manifest).absoluteDir();
        data["save_left"]=dir.filePath(m_pendingLeftFile);data["save_right"]=dir.filePath(m_pendingRightFile);
    }
    request(data,"detect");
}
void StereoCalibrationPanel::displayPair(const QImage &left,const QImage &right,const QJsonObject &detection) {
    m_left->setFrame(QVideoFrame(annotated(left,detection["left"].toObject(),m_columns->value()-1)),-1,false,false);
    m_right->setFrame(QVideoFrame(annotated(right,detection["right"].toObject(),m_columns->value()-1)),-1,false,false);
}
bool StereoCalibrationPanel::request(QJsonObject data,const QString &operation) {
    if(m_pending)return false;
    if(!QFileInfo::exists(m_worker)){fail(QStringLiteral("缺少 calibration_0162/stereo_worker.exe，请使用完整发布目录"));return false;}
    if(m_process.state()==QProcess::NotRunning) {
        m_buffer.clear();m_cancelled=false;m_process.setWorkingDirectory(QFileInfo(m_worker).absolutePath());m_process.start(m_worker,m_prefix);
    }
    data["id"]=qint64(++m_id);data["op"]=operation;m_pending=true;m_operation=operation;m_pendingGeneration=m_generation;
    QByteArray payload;
    if(operation=="detect"||operation=="rectify") {
        // RGB is sent once through the process pipe; PNG compression and file I/O
        // happen only for accepted samples inside the background worker.
        for(auto image:{m_pendingLeft,m_pendingRight}) {
            image=image.convertToFormat(QImage::Format_RGB888);
            for(int y=0;y<image.height();++y)payload.append(reinterpret_cast<const char*>(image.constScanLine(y)),image.width()*3);
        }
        data["width"]=m_pendingLeft.width();data["height"]=m_pendingLeft.height();data["payload_bytes"]=payload.size();
    }
    auto bytes=QJsonDocument(data).toJson(QJsonDocument::Compact)+'\n';bytes+=payload;
    if(m_process.write(bytes)!=bytes.size()){fail(QStringLiteral("无法提交标定请求"));return false;}
    m_timeout.start((operation=="solve"||operation=="redetect")?180000:30000);updateControls();return true;
}
void StereoCalibrationPanel::readOutput() {
    m_buffer+=m_process.readAllStandardOutput();
    if(m_buffer.size()>4*1024*1024){m_process.kill();fail(QStringLiteral("标定组件输出超出限制"));return;}
    while(m_buffer.contains('\n')) {
        const auto n=m_buffer.indexOf('\n');const auto line=m_buffer.left(n);m_buffer.remove(0,n+1);
        const auto data=QJsonDocument::fromJson(line).object();
        if(m_pending&&data["id"].toInteger()==qint64(m_id))accept(data);
    }
}
void StereoCalibrationPanel::fail(const QString &text) {
    m_pending=false;m_operation.clear();m_solveNext=false;m_solveAfterRedetect=false;m_timeout.stop();m_status->setText(text);emit message(text);updateControls();
}
bool StereoCalibrationPanel::datasetBusy() const {
    return m_operation=="solve"||m_operation=="redetect";
}
bool StereoCalibrationPanel::needsRedetection() const {
    if(m_dataset["board"].toObject()["type"]!="aprilgrid"||m_dataset["samples"].toArray().isEmpty())return false;
    const auto detection=m_dataset["detection"].toObject();
    return detection["revision"]!="aprilgrid_outer_border_v2"||detection["marker_border_bits"].toInt()!=m_border->currentData().toInt()
        ||detection["resolution"]!="original"||detection["refinement"]!="APRILTAG_SUBPIX_FALLBACK";
}
void StereoCalibrationPanel::redetect(bool solveAfter) {
    if(m_pending||m_manifest.isEmpty()||m_boardType->currentIndex()!=1)return;
    m_auto->setChecked(false);m_captureNext=false;clearResult();
    const auto source=QFileInfo(m_manifest).absoluteDir();
    const auto output=source.absolutePath()+"_redetected_"+stamp();
    m_solveAfterRedetect=solveAfter;
    m_status->setText(QStringLiteral("正在后台重新检测原图完整黑块外边界，完成后载入新数据集；原数据保留…"));
    request({{"manifest",m_manifest},{"output",output},{"marker_border_bits",m_border->currentData().toInt()}},"redetect");
}
void StereoCalibrationPanel::solve() {
    if(m_dataset["samples"].toArray().size()<12){m_solveNext=false;updateControls();return;}
    m_auto->setChecked(false);m_captureNext=false;
    if(m_pending) {
        if(!datasetBusy()){m_solveNext=true;m_status->setText(QStringLiteral("等待当前检测结束后开始标定…"));}
        return;
    }
    m_solveNext=false;
    if(needsRedetection()){redetect(true);return;}
    clearResult();m_resultDirectory=QFileInfo(m_manifest).absoluteDir().filePath("result_"+stamp());
    m_status->setText(QStringLiteral("正在后台求解左右内参、双目 R / T 和立体校正；可取消，采样文件保留…"));
    request({{"manifest",m_manifest},{"output",m_resultDirectory}},"solve");
}
void StereoCalibrationPanel::accept(const QJsonObject &response) {
    const auto op=m_operation;m_pending=false;m_operation.clear();m_timeout.stop();
    if(op!="solve"&&op!="redetect"&&m_pendingGeneration!=m_generation){if(m_solveNext)solve();else updateControls();return;}
    if(!response["ok"].toBool()){fail(response["error"].toString(QStringLiteral("标定处理失败")));return;}
    m_processingMs=response["processing_ms"].toDouble();
    if(op=="redetect") {
        const bool solveAfter=m_solveAfterRedetect;m_solveAfterRedetect=false;
        if(!loadDataset(response["dataset_manifest"].toString()))return;
        m_status->setText(QStringLiteral("重检测完成：保留 %1 对，排除 %2 对。已载入新数据集，原数据保留。")
            .arg(response["accepted_count"].toInt()).arg(response["rejected_count"].toInt()));
        emit message(m_status->text());
        if(solveAfter&&response["accepted_count"].toInt()>=12)solve();
        else updateControls();
        return;
    }
    if(op=="detect") {
        ++m_accepted;
        if(m_cornerFrames->isChecked()) {
            displayPair(m_pendingLeft,m_pendingRight,response);
            m_pairInfo->setText(QStringLiteral("角点检测帧 #%1 · 处理 %2 ms · 关闭“看角点帧”返回流畅实时画面").arg(m_pendingMetadata.localIndex).arg(m_processingMs,0,'f',0));
        }
        const auto l=response["left"].toObject(),r=response["right"].toObject();
        QStringList reasons;for(const auto &v:response["reasons"].toArray())reasons<<v.toString();
        m_status->setText((m_boardType->currentIndex()==1?
            QStringLiteral("标签：左 %1 / 右 %2 · 共同 %3 个（%4 角点） · ").arg(l["detected_tag_ids"].toArray().size()).arg(r["detected_tag_ids"].toArray().size()).arg(l["tag_ids"].toArray().size()).arg(l["corners"].toArray().size()):
            QStringLiteral("角点：左 %1 / 右 %2 · ").arg(l["corners"].toArray().size()).arg(r["corners"].toArray().size()))+QStringLiteral("%1")
            .arg(response["acceptable"].toBool()?QStringLiteral("检测通过，可采样"):reasons.join("；")));
        if(m_savePending&&response["acceptable"].toBool()&&!m_manifest.isEmpty()) {
            auto data=m_dataset;auto samples=data["samples"].toArray();
            const auto lf=m_pendingLeftFile,rf=m_pendingRightFile;const QDir dir=QFileInfo(m_manifest).absoluteDir();
            if(!response["saved"].toBool()||!QFileInfo::exists(dir.filePath(lf))||!QFileInfo::exists(dir.filePath(rf))) {
                fail(QStringLiteral("原图保存失败，本对未加入数据集"));return;
            }
            const auto meta=m_pendingMetadata.json();
            QJsonObject sample{{"left_file",lf},{"right_file",rf},{"left_corners",l["corners"]},{"right_corners",r["corners"]},
                {"left_coverage",l["coverage"]},{"right_coverage",r["coverage"]},{"left_sharpness",l["sharpness"]},{"right_sharpness",r["sharpness"]},
                {"frame_index",QString::number(m_pendingMetadata.localIndex)},{"capture_session",QString::number(m_pendingMetadata.captureSession)},
                {"metadata",meta},{"saved_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
            if(m_boardType->currentIndex()==1){sample["point_ids"]=l["point_ids"];sample["tag_ids"]=l["tag_ids"];}
            samples.append(sample);
            data["samples"]=samples;data["board"]=board();data["image_size"]=response["image_size"];data["source"]=m_pendingContext;
            if(m_boardType->currentIndex()==1)data["detection"]=response["detection"];
            if(!saveManifest(data))return;
            m_dataset=data;clearResult();refreshSamples();m_lastSaved=m_clock.elapsed();
            m_status->setText(QStringLiteral("已保存第 %1 对；请继续移动、倾斜标定板并改变距离。").arg(samples.size()));
        }
        m_savePending=false;
    } else if(op=="solve") {
        m_result=response["report"].toObject();m_resultDirectory=response["result_directory"].toString();refreshSamples();
        m_metrics->setText(QStringLiteral("样本 %1 对 · 左 RMS %2 px · 右 RMS %3 px · 双目 RMS %4 px · 基线 %5 mm")
            .arg(m_result.value("sample_count").toInt()).arg(m_result.value("rms_left_px").toDouble(),0,'f',3).arg(m_result.value("rms_right_px").toDouble(),0,'f',3)
            .arg(m_result.value("rms_stereo_px").toDouble(),0,'f',3).arg(m_result.value("baseline_m").toDouble()*1000,0,'f',3));
        QStringList warnings;for(const auto &v:m_result.value("warnings").toArray())warnings<<v.toString();
        m_quality->setText(QStringLiteral("校正极线偏差：均值 %1 px / P95 %2 px · T 单位 m\n%3")
            .arg(m_result.value("epipolar_mean_px").toDouble(),0,'f',3).arg(m_result.value("epipolar_p95_px").toDouble(),0,'f',3)
            .arg(warnings.isEmpty()?QStringLiteral("已完成求解，请开启校正预览检查，并核对实测基线。"):warnings.join("\n")));
        m_status->setText(QStringLiteral("标定完成，结果已存入数据集 result 子目录；可校正预览或导出 YAML。"));
        emit message(QStringLiteral("双目标定完成：")+m_resultDirectory);
    } else if(op=="rectify") {
        auto l=QImage(m_temp.filePath("rectified_left.bmp")),r=QImage(m_temp.filePath("rectified_right.bmp"));
        if(l.isNull()||r.isNull()){fail(QStringLiteral("读取校正图失败"));return;}
        const bool vertical=response["axis"]=="vertical";
        for(auto *im:{&l,&r}) {
            QPainter p(im);p.setPen(QPen(QColor("#25e5b4"),qMax(1,im->width()/800)));
            if(vertical)for(int x=0;x<im->width();x+=qMax(1,im->width()/12))p.drawLine(x,0,x,im->height());
            else for(int y=0;y<im->height();y+=qMax(1,im->height()/9))p.drawLine(0,y,im->width(),y);
        }
        displayPair(l,r);m_status->setText(QStringLiteral("立体校正预览 · 对应点应落在同一条极线上 · 当前仅验证校正，尚未计算深度"));
        m_pairInfo->setText(QStringLiteral("校正帧 #%1 · 处理 %2 ms").arg(m_pendingMetadata.localIndex).arg(m_processingMs,0,'f',0));
    }
    if(m_solveNext)solve();else updateControls();
}
bool StereoCalibrationPanel::exportResult(const QString &parentDirectory) {
    if(datasetBusy()||m_result.isEmpty())return false;
    const auto dest=QDir(parentDirectory).filePath("StereoCalibration_Result_"+stamp());if(!QDir().mkpath(dest)){fail(QStringLiteral("无法创建导出目录"));return false;}
    for(const auto &name:{"stereo.yaml","left.yaml","right.yaml","report.json"}) {
        if(!QFile::copy(m_resultDirectory+"/"+name,dest+"/"+name)){fail(QStringLiteral("导出失败：")+name);return false;}
    }
    m_status->setText(QStringLiteral("已导出 stereo.yaml、left.yaml、right.yaml、report.json 到：")+dest);emit message(m_status->text());return true;
}
QJsonObject StereoCalibrationPanel::report() const {
    const auto *scroll=findChild<QScrollArea*>();
    return {{"board",board()},{"sample_count",m_dataset["samples"].toArray().size()},{"dataset",m_manifest},{"busy",m_pending},
        {"operation",m_operation},{"detections",m_accepted},{"status",m_status->text()},{"have_input",m_haveInput},
        {"needs_redetection",needsRedetection()},
        {"horizontal_scroll_maximum",scroll?scroll->horizontalScrollBar()->maximum():-1},
        {"square_columns",m_columns->value()},{"square_rows",m_rows->value()},
        {"preview_frames",qint64(m_previewFrames)},{"preview_height",m_left->height()},
        {"processing_ms",m_processingMs},{"large_preview",m_previewDialog!=nullptr},
        {"width",width()},{"height",height()},
        {"result",m_result},{"result_directory",m_resultDirectory},{"worker_exists",QFileInfo::exists(m_worker)}};
}
