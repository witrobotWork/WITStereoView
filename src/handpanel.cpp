#include "handpanel.h"
#include <QCoreApplication>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QComboBox>
#include <QTabBar>
#include <QLabel>
#include <QDoubleSpinBox>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFileInfo>
#include <QFileDialog>
#include <QSaveFile>
#include <QPainter>
#include <QMap>
#include <QtEndian>
#include <windows.h>
#include <cmath>

namespace {
const int bones[][2]={{0,1},{1,2},{2,3},{3,4},{0,5},{5,6},{6,7},{7,8},
    {5,9},{9,10},{10,11},{11,12},{9,13},{13,14},{14,15},{15,16},
    {13,17},{0,17},{17,18},{18,19},{19,20}};
QString gestureName(const QString &name) {
    static const QMap<QString,QString> names{{"Closed_Fist",QStringLiteral("握拳")},
        {"Open_Palm",QStringLiteral("张开手掌")},{"Pointing_Up",QStringLiteral("食指向上")},
        {"Thumb_Down",QStringLiteral("拇指向下")},{"Thumb_Up",QStringLiteral("拇指向上")},
        {"Victory",QStringLiteral("胜利 / V")},{"ILoveYou",QStringLiteral("我爱你")},
        {"None",QStringLiteral("未识别手势")}};
    return names.value(name,name);
}
}
HandPanel::HandPanel(QWidget *parent,QString worker,QStringList prefix,QString model):QWidget(parent),
    m_worker(worker.isEmpty()?QCoreApplication::applicationDirPath()+"/algorithms/hand/hand_worker.exe":worker),
    m_model(model.isEmpty()?QCoreApplication::applicationDirPath()+"/algorithms/hand/gesture_recognizer.task":model),
    m_prefix(prefix) {
    setObjectName("handPanel");m_clock.start();
    auto *outer=new QVBoxLayout(this);
    auto *models=new QHBoxLayout;
    models->addWidget(new QLabel(QStringLiteral("算法模型")));
    m_algorithm=new QTabBar;m_algorithm->setObjectName("algorithmModel");
    m_algorithm->addTab(QStringLiteral("手部 21 点 / 手势"));m_algorithm->addTab(QStringLiteral("YOLO11 目标检测"));m_algorithm->addTab(QStringLiteral("人体 17 关键点"));
    models->addWidget(m_algorithm);models->addStretch();outer->addLayout(models);
    m_content=new QWidget;outer->addWidget(m_content,1);
    auto *layout=new QVBoxLayout(m_content);layout->setContentsMargins(0,0,0,0);
    m_heading=new QLabel(QStringLiteral("手部 21 关键点 · 静态手势识别"));
    m_heading->setStyleSheet("font-size:17px;font-weight:600;");layout->addWidget(m_heading);
    auto *actions=new QHBoxLayout;
    m_eye=new QComboBox;m_eye->setObjectName("handEye");m_eye->addItems({QStringLiteral("左目 / 单目"),QStringLiteral("右目"),QStringLiteral("双目同时识别")});m_eye->setCurrentIndex(2);
    m_quality=new QComboBox;m_quality->setObjectName("handQuality");m_quality->addItems({QStringLiteral("流畅 · 480"),QStringLiteral("清晰 · 640")});
    m_start=new QPushButton(QStringLiteral("启动识别"));m_start->setObjectName("handStart");
    m_stop=new QPushButton(QStringLiteral("停止识别"));m_stop->setObjectName("handStop");m_stop->setEnabled(false);
    m_export=new QPushButton(QStringLiteral("导出识别结果"));m_export->setObjectName("handExport");m_export->setEnabled(false);
    auto *load=new QPushButton(QStringLiteral("测试图片"));load->setObjectName("handLoad");
    auto *live=new QPushButton(QStringLiteral("返回实时"));live->setObjectName("handLive");
    actions->addWidget(new QLabel(QStringLiteral("输入")));actions->addWidget(m_eye);actions->addWidget(m_quality);actions->addWidget(m_start);actions->addWidget(m_stop);
    actions->addStretch();layout->addLayout(actions);
    auto *fileActions=new QHBoxLayout;fileActions->addWidget(load);fileActions->addWidget(live);fileActions->addWidget(m_export);
    m_confidence=new QDoubleSpinBox;m_confidence->setObjectName("algorithmConfidence");m_confidence->setRange(.05,.95);m_confidence->setSingleStep(.05);m_confidence->setValue(.35);m_confidence->setDecimals(2);m_confidence->setToolTip(QStringLiteral("目标/人体检测置信度阈值，越高越严格"));
    fileActions->addWidget(new QLabel(QStringLiteral("检测阈值")));fileActions->addWidget(m_confidence);m_confidence->setEnabled(false);fileActions->addStretch();layout->addLayout(fileActions);
    m_state=new QLabel(QStringLiteral("未启动 · 先连接相机，再启动识别；也可使用文件帧预览"));
    m_state->setObjectName("handStatus");m_state->setWordWrap(true);layout->addWidget(m_state);
    m_view=new VideoView(QStringLiteral("手部检测 · 等待输入"));m_view->setObjectName("algorithmView");
    m_view->setCompactHeader(true);
    m_view->setPlaceholder(QStringLiteral("在这里显示 21 个关键点与手势\n启动识别后，将手掌置于画面内"));
    auto *views=new QSplitter(Qt::Horizontal);views->setChildrenCollapsible(false);views->addWidget(m_view);
    m_rightView=new VideoView(QStringLiteral("右目 · 等待双目输入"));m_rightView->setObjectName("algorithmRightView");m_rightView->setCompactHeader(true);
    m_rightView->setPlaceholder(QStringLiteral("双目识别时显示右目关键点"));views->addWidget(m_rightView);layout->addWidget(views,1);
    m_metrics=new QLabel(QStringLiteral("每目最多两只手 · 双目独立跟踪 · 按实际处理能力运行"));
    m_metrics->setObjectName("handMetrics");m_metrics->setWordWrap(true);layout->addWidget(m_metrics);
    m_details=new QPlainTextEdit;m_details->setObjectName("handDetails");m_details->setReadOnly(true);m_details->setFixedHeight(48);layout->addWidget(m_details);
    m_hint=new QLabel(QStringLiteral("支持握拳、张掌、指向、拇指、V、我爱你。左右手为模型判断，画面不镜像。双目模式需要选择左右拼接输入。\n关键点 z 为模型相对深度，不代表双目测距。画面与关键点来自同一输入帧。"));
    m_hint->setWordWrap(true);m_hint->setStyleSheet("color:#7b8795;font-size:11px;");layout->addWidget(m_hint);
    connect(m_algorithm,&QTabBar::currentChanged,this,[this](int index){
        stop();m_confidence->setEnabled(index!=0);
        m_heading->setText(index==0?QStringLiteral("手部 21 关键点 · 静态手势识别"):index==1?QStringLiteral("YOLO11n · 通用目标检测"):QStringLiteral("YOLO11n-pose · 人体 17 关键点"));
        m_hint->setText(index==0?QStringLiteral("每目最多两只手；模型相对 z 不代表双目测距。画面与关键点来自同一输入帧。"):
            index==1?QStringLiteral("COCO 80 类目标检测；显示类别、边框与置信度。双目分别检测，不进行跨目目标匹配。"):
            QStringLiteral("人体 17 点二维骨架；仅绘制置信度 ≥ 0.5 的关节点与连线。双目分别识别，不代表三维测量。"));
        m_view->setPlaceholder(QStringLiteral("选择输入并点击启动识别"));
        m_state->setText(QStringLiteral("模型已切换 · 点击启动识别"));
    });
    connect(m_confidence,&QDoubleSpinBox::valueChanged,this,[this]{invalidate(QStringLiteral("检测阈值已更新"));emit inputRequested();});
    connect(m_quality,&QComboBox::currentIndexChanged,this,[this]{invalidate(QStringLiteral("分辨率已切换，等待新图像"));emit inputRequested();});
    connect(m_start,&QPushButton::clicked,this,&HandPanel::start);
    connect(m_stop,&QPushButton::clicked,this,&HandPanel::stop);
    connect(m_eye,&QComboBox::currentIndexChanged,this,[this]{invalidate(QStringLiteral("输入目已切换，等待新图像"));emit inputRequested();});
    connect(load,&QPushButton::clicked,this,[this]{
        const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("加载算法测试图片"),{},"Images (*.jpg *.jpeg *.png *.bmp)");
        if(path.isEmpty())return;
        QImage image(path);if(image.isNull()){m_state->setText(QStringLiteral("测试图片无法读取"));return;}
        m_fileFrame=QVideoFrame(image);m_fileMetadata={};m_fileMetadata.localIndex=++m_nextId;
        m_fileMetadata.source="FILE IMAGE / "+QFileInfo(path).fileName();
        m_fileMetadata.receivedNs=Protocol::monotonicNs();
        invalidate(QStringLiteral("已加载测试图片 · 非实时"));
        if(!m_active)start();
        if(m_ready){m_eye->setCurrentIndex(0);submit(m_fileFrame,m_fileMetadata,false,false,true);}
    });
    connect(live,&QPushButton::clicked,this,[this]{m_fileFrame={};invalidate(QStringLiteral("已切回实时 · 等待相机图像"));emit activityChanged();});
    connect(m_export,&QPushButton::clicked,this,[this]{
        const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("导出算法结果"),"algorithm_result.json","JSON (*.json)");
        if(path.isEmpty())return;
        QSaveFile f(path);const auto data=QJsonDocument(m_result).toJson();
        if(!f.open(QIODevice::WriteOnly)||f.write(data)!=data.size()||!f.commit())m_state->setText(QStringLiteral("导出失败：")+f.errorString());
    });
    m_process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args){args->flags|=CREATE_NO_WINDOW;});
    connect(&m_process,&QProcess::readyReadStandardOutput,this,&HandPanel::readOutput);
    // Drain stderr to avoid pipe backpressure.
    connect(&m_process,&QProcess::readyReadStandardError,this,[this]{m_process.readAllStandardError();});
    connect(&m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)fail(QStringLiteral("算法组件启动失败：")+m_process.errorString());
    });
    connect(&m_process,&QProcess::finished,this,[this](int,QProcess::ExitStatus){
        if(m_active)fail(QStringLiteral("算法组件退出，请重新启动识别"));
        else m_start->setEnabled(true);
    });
    m_timeout.setSingleShot(true);connect(&m_timeout,&QTimer::timeout,this,[this]{fail(QStringLiteral("算法响应超时，请重新启动识别"));});
    m_freshness.setInterval(500);connect(&m_freshness,&QTimer::timeout,this,[this]{
        if(m_active&&m_ready&&!m_pending&&m_fileFrame.isValid()&&!m_haveFrame){
            m_eye->setCurrentIndex(0);submit(m_fileFrame,m_fileMetadata,false,false,true);
        }
        if(!m_result.isEmpty()&&!m_file&&m_resultClock.isValid()&&m_resultClock.elapsed()>2000)
            invalidate(QStringLiteral("输入或推理已停更，等待新结果"));
    });m_freshness.start();
}
HandPanel::~HandPanel(){stop();if(m_process.state()!=QProcess::NotRunning)m_process.waitForFinished(1500);}
void HandPanel::clearResult(){
    m_result={};m_completionTimes.clear();m_export->setEnabled(false);m_view->clear();m_rightView->clear();m_rightView->setTitle(QStringLiteral("右目 · 等待输入"));m_rightView->setVisible(m_eye->currentIndex()==2);m_view->setTitle(QStringLiteral("算法识别 · 等待输入"));
    m_metrics->setText(QStringLiteral("等待新的输入与识别结果"));m_details->clear();
}
void HandPanel::invalidate(const QString &reason){
    ++m_generation;m_haveFrame=false;clearResult();m_state->setText(reason);
}
void HandPanel::start(){
    if(m_active||m_process.state()!=QProcess::NotRunning)return;
    const int algorithm=m_algorithm->currentIndex();
    const auto base=QCoreApplication::applicationDirPath()+"/algorithms/yolo/";
    const auto worker=algorithm==0?m_worker:base+"yolo_worker.exe";
    const auto model=algorithm==0?m_model:base+(algorithm==1?"yolo11n.onnx":"yolo11n-pose.onnx");
    if(!QFileInfo(worker).isFile()||!QFileInfo(model).isFile()){
        m_state->setText(QStringLiteral("缺少所选算法组件或模型，请使用完整发布目录"));return;
    }
    invalidate(QStringLiteral("正在加载所选模型…"));m_buffer.clear();m_ready=false;m_pending=false;m_active=true;
    m_start->setEnabled(false);m_stop->setEnabled(true);
    m_process.setWorkingDirectory(QFileInfo(worker).absolutePath());
    auto arguments=algorithm==0?m_prefix:QStringList{};
    arguments<<"--model"<<model;
    if(algorithm!=0)arguments<<"--task"<<(algorithm==1?"detect":"pose");
    m_process.start(worker,arguments);m_timeout.start(30000);emit activityChanged();
}
void HandPanel::stop(){
    m_active=false;m_ready=false;m_pending=false;m_timeout.stop();m_pendingImages.clear();m_pendingSpecs={};
    if(m_process.state()!=QProcess::NotRunning)m_process.kill();
    m_fileFrame={};invalidate(QStringLiteral("识别已停止"));m_start->setEnabled(m_process.state()==QProcess::NotRunning);m_stop->setEnabled(false);emit activityChanged();
}
void HandPanel::fail(const QString &error){stop();m_state->setText(error);emit message(error);}
void HandPanel::submit(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool stereo,bool swapped,bool file,bool epoch2000){
    if(!m_active||!m_ready||!frame.isValid())return;
    if(!file&&m_fileFrame.isValid())return;
    if(m_haveFrame&&(m_lastSession!=metadata.captureSession||m_stereo!=stereo||m_swapped!=swapped||m_file!=file||m_epoch2000!=epoch2000))
        invalidate(QStringLiteral("输入已改变，等待识别"));
    if(m_pending)return;
    if(m_haveFrame&&m_lastIndex==metadata.localIndex&&m_lastSession==metadata.captureSession)return;
    if(!stereo&&m_eye->currentIndex()==1){
        clearResult();m_state->setText(QStringLiteral("单目输入没有右目，请选择“左目 / 单目”"));return;
    }
    auto image=frame.toImage();if(image.isNull())return;
    QList<QImage> images;QJsonArray specs;QByteArray payload;
    const int edge=m_quality->currentIndex()==0?480:640;
    const int count=stereo&&m_eye->currentIndex()==2?2:1;
    for(int i=0;i<count;++i){
        const bool logicalRight=count==2?i==1:m_eye->currentIndex()==1;
        const bool physicalRight=logicalRight!=swapped;
        auto eye=image;
        if(stereo){const int x=physicalRight?image.width()/2:0;eye=image.copy(x,0,physicalRight?image.width()-x:image.width()/2,image.height());}
        if(qMax(eye.width(),eye.height())>edge)eye=eye.scaled(QSize(edge,edge),Qt::KeepAspectRatio,Qt::SmoothTransformation);
        eye=eye.convertToFormat(QImage::Format_RGB888);
        for(int row=0;row<eye.height();++row)payload.append(reinterpret_cast<const char*>(eye.constScanLine(row)),eye.width()*3);
        images.append(eye);
        specs.append(QJsonObject{{"eye",stereo?(logicalRight?"right":"left"):"mono"},
            {"source_half",stereo?(physicalRight?"right_half":"left_half"):"full"},{"width",eye.width()},{"height",eye.height()}});
    }
    m_lastIndex=metadata.localIndex;m_lastSession=metadata.captureSession;m_haveFrame=true;
    m_stereo=stereo;m_swapped=swapped;m_file=file;m_metadata=metadata;m_epoch2000=epoch2000;
    if(!file)m_fileFrame={};
    m_pendingImages=images;m_pendingSpecs=specs;m_pending=true;m_requestId=++m_nextId;m_requestGeneration=m_generation;
    m_lastSubmitMs=m_clock.elapsed();m_requestClock.start();
    const auto header=QJsonDocument(QJsonObject{{"id",qint64(m_requestId)},{"timestamp_ms",m_lastSubmitMs},{"format","rgb24"},{"stream_generation",qint64(m_generation)},{"images",specs},{"inference_size",edge},{"confidence",m_confidence->value()}}).toJson(QJsonDocument::Compact);
    QByteArray packet(8,Qt::Uninitialized);qToLittleEndian<quint32>(quint32(header.size()),packet.data());qToLittleEndian<quint32>(quint32(payload.size()),packet.data()+4);
    packet+=header;packet+=payload;
    if(m_process.write(packet)!=packet.size()){fail(QStringLiteral("无法向算法组件提交图像"));return;}
    m_timeout.start(15000);
}
void HandPanel::readOutput(){
    m_buffer+=m_process.readAllStandardOutput();
    if(m_buffer.size()>1024*1024){fail(QStringLiteral("算法输出超出限制"));return;}
    while(m_buffer.contains('\n')){
        const auto end=m_buffer.indexOf('\n');const auto line=m_buffer.left(end);m_buffer.remove(0,end+1);
        const auto doc=QJsonDocument::fromJson(line);if(doc.isObject())accept(doc.object());
    }
}
void HandPanel::accept(const QJsonObject &event){
    if(!m_active)return;
    const auto kind=event["event"].toString();
    if(kind=="ready"){m_ready=true;m_timeout.stop();m_state->setText(QStringLiteral("模型就绪 · 等待图像"));emit inputRequested();return;}
    if(kind=="error"){fail(event["error"].toString());return;}
    if((kind!="result"&&kind!="request_error")||!m_pending||event["id"].toInteger()!=qint64(m_requestId))return;
    m_pending=false;m_timeout.stop();
    if(m_requestGeneration!=m_generation){m_pendingImages.clear();m_pendingSpecs={};emit inputRequested();return;}
    if(kind=="request_error"){fail(event["error"].toString());return;}
    auto eyes=event["eyes"].toArray();
    if(eyes.size()!=m_pendingImages.size()){fail(QStringLiteral("算法双目结果数量异常"));return;}
    QStringList details;QJsonArray exportedEyes;int totalHands=0;
    const auto now=m_clock.elapsed();m_completionTimes.append(now);
    while(m_completionTimes.size()>2&&now-m_completionTimes.front()>2000)m_completionTimes.removeFirst();
    const double fps=m_completionTimes.size()>1?1000.0*(m_completionTimes.size()-1)/qMax<qint64>(1,now-m_completionTimes.front()):-1;
    for(int e=0;e<eyes.size();++e){
        auto eye=eyes[e].toObject();const auto spec=m_pendingSpecs[e].toObject();
        if(eye["eye"]!=spec["eye"]){fail(QStringLiteral("算法返回的输入目不匹配"));return;}
        const auto hands=eye["hands"].toArray();
        if(hands.size()>2){fail(QStringLiteral("算法返回了无效手部数据"));return;}
        for(const auto &entry:hands){
            const auto landmarks=entry.toObject()["landmarks"].toArray();
            if(landmarks.size()!=21){fail(QStringLiteral("算法关键点数量异常"));return;}
            for(const auto &value:landmarks){
                const auto p=value.toArray();
                if(p.size()!=3||!p[0].isDouble()||!p[1].isDouble()||!p[2].isDouble()||
                   !std::isfinite(p[0].toDouble())||!std::isfinite(p[1].toDouble())||!std::isfinite(p[2].toDouble())||
                   std::abs(p[0].toDouble())>10||std::abs(p[1].toDouble())>10){fail(QStringLiteral("算法关键点坐标无效"));return;}
            }
        }
        auto image=m_pendingImages[e];
        const auto label=eye["eye"].toString()=="right"?QStringLiteral("右目"):eye["eye"].toString()=="left"?QStringLiteral("左目"):QStringLiteral("单目");
        {QPainter painter(&image);painter.setRenderHint(QPainter::Antialiasing);
            for(int h=0;h<hands.size();++h){
                const auto hand=hands[h].toObject();const auto landmarks=hand["landmarks"].toArray();
                const auto position=[&](int i){const auto p=landmarks[i].toArray();return QPointF(p[0].toDouble()*image.width(),p[1].toDouble()*image.height());};
                const QColor color=h?QColor("#ffcf57"):QColor("#48efc2");painter.setPen(QPen(color,2));
                for(const auto &bone:bones)painter.drawLine(position(bone[0]),position(bone[1]));
                for(int i=0;i<21;++i){painter.setBrush(color);painter.drawEllipse(position(i),3,3);}
                const double score=hand["gesture_score"].toDouble();
                details<<QStringLiteral("%1 · %2：%3 · %4%")
                    .arg(label,hand["handedness"].toString()=="Left"?QStringLiteral("左手"):QStringLiteral("右手"),
                         score>=.5?gestureName(hand["gesture"].toString()):QStringLiteral("未识别手势")).arg(score*100,0,'f',1);
            }
        }
        const auto detections=eye["detections"].toArray();
        if(detections.size()>100){fail(QStringLiteral("检测目标数量超限"));return;}
        if(m_algorithm->currentIndex()!=0){
            QPainter painter(&image);painter.setRenderHint(QPainter::Antialiasing);
            static const int skeleton[][2]={{0,1},{0,2},{1,3},{2,4},{5,6},{5,7},{7,9},{6,8},{8,10},{5,11},{6,12},{11,12},{11,13},{13,15},{12,14},{14,16}};
            for(const auto &value:detections){
                const auto d=value.toObject();const auto box=d["bbox"].toArray();const double score=d["score"].toDouble(-1);
                const auto validPoint=[](const QJsonArray &p,int size){
                    if(p.size()!=size)return false;
                    for(const auto &v:p)if(!v.isDouble()||!std::isfinite(v.toDouble())||v.toDouble()<0||v.toDouble()>1)return false;
                    return true;
                };
                if(!validPoint(box,4)||box[2].toDouble()<=box[0].toDouble()||box[3].toDouble()<=box[1].toDouble()||
                   !std::isfinite(score)||score<0||score>1||d["label"].toString().isEmpty()){
                    fail(QStringLiteral("目标检测数据无效"));return;
                }
                const QColor color=m_algorithm->currentIndex()==2?QColor("#ffcf57"):QColor("#48efc2");painter.setPen(QPen(color,2));
                QRectF rect(QPointF(box[0].toDouble()*image.width(),box[1].toDouble()*image.height()),QPointF(box[2].toDouble()*image.width(),box[3].toDouble()*image.height()));
                painter.setBrush(Qt::NoBrush);painter.drawRect(rect);
                const auto text=QStringLiteral("%1 %2%").arg(d["label"].toString()).arg(score*100,0,'f',0);
                const QRectF textBox(rect.left(),qMax(0.,rect.top()-19),qMin(double(image.width())-rect.left(),double(painter.fontMetrics().horizontalAdvance(text)+8)),19);
                painter.fillRect(textBox,QColor(0,0,0,170));painter.drawText(textBox.adjusted(3,0,0,0),Qt::AlignVCenter,text);
                if(m_algorithm->currentIndex()==2){
                    const auto points=d["keypoints"].toArray();
                    if(points.size()!=17){fail(QStringLiteral("人体关键点数量异常"));return;}
                    for(const auto &p:points)if(!validPoint(p.toArray(),3)){fail(QStringLiteral("人体关键点坐标无效"));return;}
                    const auto position=[&](int i){const auto p=points[i].toArray();return QPointF(p[0].toDouble()*image.width(),p[1].toDouble()*image.height());};
                    const auto visible=[&](int i){return points[i].toArray()[2].toDouble()>=.5;};
                    for(const auto &bone:skeleton)if(visible(bone[0])&&visible(bone[1]))painter.drawLine(position(bone[0]),position(bone[1]));
                    painter.setBrush(color);for(int i=0;i<17;++i)if(visible(i))painter.drawEllipse(position(i),3,3);
                }
                if(details.size()<12)details<<QStringLiteral("%1 · %2").arg(label,text);
            }
        }
        auto *view=e==0?m_view:m_rightView;view->setFrame(QVideoFrame(image),-1,false,false);
        view->setTitle(m_algorithm->currentIndex()==0?QStringLiteral("%1 · 21 点 · %2 只手").arg(label).arg(hands.size()):
            QStringLiteral("%1 · %2 · %3 个目标").arg(label,m_algorithm->currentIndex()==1?QStringLiteral("YOLO11"):QStringLiteral("人体17点")).arg(detections.size()));
        view->setFrameInfo(QStringLiteral("原始帧 #%1 · %2").arg(m_metadata.sequenceValid?QString::number(m_metadata.sequence):QStringLiteral("—"),label));
        view->setFps(m_file?-1:fps);
        eye["source_half"]=spec["source_half"];eye["input_width"]=image.width();eye["input_height"]=image.height();
        exportedEyes.append(eye);totalHands+=m_algorithm->currentIndex()==0?hands.size():detections.size();
    }
    m_rightView->setVisible(eyes.size()==2);
    m_result=event;m_result["eyes"]=exportedEyes;m_result["source_frame"]=m_metadata.json(m_epoch2000);
    m_result["source_eye"]=eyes.size()==2?"both":eyes[0].toObject()["eye"].toString();
    m_result["algorithm"]=m_algorithm->currentIndex()==0?"hand":m_algorithm->currentIndex()==1?"yolo11_detect":"yolo11_pose";
    m_result["source_half"]=m_pendingSpecs[0].toObject()["source_half"];
    m_result["file_preview"]=m_file;m_result["result_fps"]=m_file?-1:fps;
    m_result["coordinate_note"]=m_algorithm->currentIndex()==0?
        "Per-eye normalized x/y and model-relative z. Independent 2D detection, not calibrated stereo triangulation.":
        "Per-eye normalized bbox [x1,y1,x2,y2]; pose keypoints [x,y,confidence], COCO 17 order. Independent 2D detection; no calibrated stereo depth or cross-eye matching.";
    m_metrics->setText(QStringLiteral("%1 · %2 个目标 · 推理 %3 ms · 往返 %4 ms · 实测结果 %5 FPS\n帧 #%6 · %7")
        .arg(eyes.size()==2?QStringLiteral("双目同步输入 / 并行推理"):QStringLiteral("单目输入")).arg(totalHands)
        .arg(event["inference_ms"].toDouble(),0,'f',1).arg(m_requestClock.elapsed())
        .arg(m_file?QStringLiteral("—"):fps<0?QStringLiteral("统计中"):QString::number(fps,'f',1))
        .arg(m_metadata.sequenceValid?QString::number(m_metadata.sequence):QStringLiteral("—"),
             m_metadata.frameTimeValid?Protocol::utcText(m_metadata.unixUs(m_epoch2000)):QStringLiteral("无有效设备 UTC")));
    m_details->setPlainText(details.isEmpty()?QStringLiteral("未检测到目标；请检查画面、光照或调整检测阈值。"):details.join('\n'));
    m_state->setText(m_file?QStringLiteral("文件帧识别结果 · 非实时"):QStringLiteral("识别中 · 画面与识别结果来自同一输入帧"));
    m_pendingImages.clear();m_pendingSpecs={};m_export->setEnabled(true);m_resultClock.start();
    emit inputRequested();
}
