#include "gd32upgradepanel.h"
#include "serialreceiver.h"
#include <QCoreApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QProgressBar>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QStandardPaths>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDesktopServices>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTabWidget>
#include <windows.h>

Gd32UpgradePanel::Gd32UpgradePanel(QWidget *parent,QString worker,QStringList prefix):QWidget(parent),
    m_worker(worker.isEmpty()?QCoreApplication::applicationDirPath()+"/gd32_0168/gd32_worker.exe":std::move(worker)),
    m_prefix(std::move(prefix)) {
    setObjectName("gd32UpgradePanel");
    m_output=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/GD32Upgrade";
    auto *outer=new QVBoxLayout(this);outer->setContentsMargins(0,0,0,0);
    auto *tabs=new QTabWidget;tabs->setObjectName("firmwareTabs");outer->addWidget(tabs);
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    auto *content=new QWidget;scroll->setWidget(content);tabs->addTab(scroll,QStringLiteral("GD32 / IMU"));
    auto *layout=new QVBoxLayout(content);layout->setSpacing(12);
    auto *heading=new QLabel(QStringLiteral("GD32 固件升级"));heading->setStyleSheet("font-size:19px;font-weight:600;");layout->addWidget(heading);
    auto *hint=new QLabel(QStringLiteral("USB-C → USB Hub → CH340 → GD32 USART1（PA2 / PA3） · 1,000,000 baud / 8N1"));
    hint->setWordWrap(true);layout->addWidget(hint);
    auto *deviceBox=new QGroupBox(QStringLiteral("1. 设备与连接"));auto *devices=new QVBoxLayout(deviceBox);auto *ports=new QHBoxLayout;
    m_port=new QComboBox;m_port->setObjectName("gd32Port");m_port->setEditable(true);m_port->setMinimumContentsLength(15);
    m_port->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);ports->addWidget(m_port,1);m_controls<<m_port;
    auto button=[this](const QString &text,const QString &name) {auto *b=new QPushButton(text);b->setObjectName(name);m_controls<<b;return b;};
    auto *refresh=button(QStringLiteral("刷新串口"),"gd32Refresh");
    auto *query=button(QStringLiteral("查询设备"),"gd32Query");
    auto *reboot=button(QStringLiteral("复位回应用"),"gd32Reboot");
    ports->addWidget(refresh);ports->addWidget(query);ports->addWidget(reboot);devices->addLayout(ports);
    m_device=new QLabel(QStringLiteral("尚未查询；请选择板卡 CH340，勿选 DAP-Link 虚拟串口。"));m_device->setWordWrap(true);m_device->setObjectName("gd32DeviceInfo");devices->addWidget(m_device);layout->addWidget(deviceBox);
    auto *firmwareBox=new QGroupBox(QStringLiteral("2. 升级包"));auto *firmware=new QVBoxLayout(firmwareBox);auto *files=new QHBoxLayout;
    m_file=new QLineEdit;m_file->setObjectName("gd32FirmwarePath");m_file->setPlaceholderText(QStringLiteral("选择 application.gdu（不接受 factory.hex / 原始 BIN）"));m_controls<<m_file;files->addWidget(m_file,1);
    auto *choose=button(QStringLiteral("选择 GDU"),"gd32Choose");auto *check=button(QStringLiteral("检查升级包"),"gd32Inspect");files->addWidget(choose);files->addWidget(check);firmware->addLayout(files);
    m_packageInfo=new QLabel(QStringLiteral("应用起始 0x08002000，最大 36 KiB。版本应与程序内部编译版本一致。"));m_packageInfo->setWordWrap(true);m_packageInfo->setObjectName("gd32PackageInfo");firmware->addWidget(m_packageInfo);
    m_recover=new QCheckBox(QStringLiteral("恢复升级：启动后等待重新上电，最长轮询约 30 秒"));m_recover->setObjectName("gd32Recovery");m_controls<<m_recover;firmware->addWidget(m_recover);
    auto *actions=new QHBoxLayout;auto *upgrade=button(QStringLiteral("开始固件升级"),"gd32Upgrade");upgrade->setStyleSheet("background:#1764d8;color:white;font-weight:600;");actions->addWidget(upgrade);actions->addStretch();firmware->addLayout(actions);layout->addWidget(firmwareBox);
    auto *notice=new QLabel(QStringLiteral("操作前自动释放本程序采集串口；升级 / 复位会先断开相机，录制期间禁止设备操作。\n"
        "升级前备份标定，升级后核对应用版本及标定保持。结束后请手动重新连接采集。\n"
        "擦除开始后保持供电；单应用槽无自动回滚。失败后使用恢复升级重新下载完整 GDU。"));
    notice->setWordWrap(true);notice->setStyleSheet("color:#52667b;");layout->addWidget(notice);
    auto *stateRow=new QHBoxLayout;m_state=new QLabel(QStringLiteral("就绪 · 未连接设备"));m_state->setObjectName("gd32Status");m_state->setWordWrap(true);stateRow->addWidget(m_state,1);
    m_progress=new QProgressBar;m_progress->setRange(0,100);m_progress->setValue(0);m_progress->setMaximumWidth(300);m_progress->setObjectName("gd32Progress");stateRow->addWidget(m_progress);layout->addLayout(stateRow);
    m_log=new QPlainTextEdit;m_log->setReadOnly(true);m_log->setMaximumBlockCount(2000);m_log->setMinimumHeight(100);m_log->setObjectName("gd32Log");layout->addWidget(m_log,1);
    auto *footer=new QHBoxLayout;auto *open=new QPushButton(QStringLiteral("打开备份与升级记录"));auto *exportLog=new QPushButton(QStringLiteral("导出当前日志"));footer->addWidget(open);footer->addWidget(exportLog);footer->addStretch();layout->addLayout(footer);
    auto *isp=new QWidget;auto *ispLayout=new QVBoxLayout(isp);ispLayout->setSpacing(16);
    tabs->addTab(isp,QStringLiteral("相机 ISP"));
    auto *ispHeading=new QLabel(QStringLiteral("相机 ISP 固件升级"));
    ispHeading->setStyleSheet("font-size:19px;font-weight:600;");ispLayout->addWidget(ispHeading);
    auto *ispHint=new QLabel(QStringLiteral("USB-C → USB Hub → 相机 ISP（SPCA2688）→ 原厂 OkSemiWriteTool\n\n"
        "1. 停止文本采集并等待保存完成。\n"
        "2. 点击“打开 ISP 烧录工具”，本程序会先断开相机并释放采集串口。\n"
        "3. 在原厂工具中选择对应相机的 ISP BIN 固件，按原厂流程烧录。\n"
        "4. 在原厂工具内确认烧录结果，完成后关闭工具，再重新连接相机。\n\n"
        "相机 ISP 使用 BIN；GD32 / IMU 使用 GDU。请按对应板块选择固件。"));
    ispHint->setWordWrap(true);ispLayout->addWidget(ispHint);
    auto *ispPaths=new QHBoxLayout;
    m_ispFile=new QLineEdit(QCoreApplication::applicationDirPath()+"/isp/OkSemiWriteTool.exe");
    m_ispFile->setObjectName("ispToolPath");m_ispFile->setReadOnly(true);
    ispPaths->addWidget(m_ispFile,1);
    auto *ispFolder=new QPushButton(QStringLiteral("打开工具文件夹"));
    ispPaths->addWidget(ispFolder);ispLayout->addLayout(ispPaths);
    auto *ispLaunch=button(QStringLiteral("打开 ISP 烧录工具"),"ispLaunch");
    ispLaunch->setStyleSheet("background:#1764d8;color:white;font-weight:600;");
    ispLayout->addWidget(ispLaunch,0,Qt::AlignLeft);
    m_ispState=new QLabel(QStringLiteral("就绪 · 尚未启动原厂工具"));m_ispState->setObjectName("ispStatus");m_ispState->setWordWrap(true);ispLayout->addWidget(m_ispState);
    auto *ispNotice=new QLabel(QStringLiteral("工具运行期间锁定本程序的相机、串口和 GD32 升级操作。烧录时保持供电，完成后再关闭原厂工具。\n"
        "烧录进度与成功结果以原厂窗口为准，本程序仅记录工具启动和退出。"));
    ispNotice->setWordWrap(true);ispLayout->addWidget(ispNotice);ispLayout->addStretch();
    connect(ispFolder,&QPushButton::clicked,this,[this]{QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_ispFile->text()).absolutePath()));});
    connect(ispLaunch,&QPushButton::clicked,this,&Gd32UpgradePanel::beginIsp);
    connect(&m_ispProcess,&QProcess::started,this,[this]{
        m_ispState->setText(QStringLiteral("原厂工具运行中 · 请在原厂窗口烧录并确认结果，完成后关闭工具"));
        append(QStringLiteral("ISP 原厂工具已启动；相机 / 串口保持释放。"));
    });
    connect(&m_ispProcess,&QProcess::finished,this,[this](int code,QProcess::ExitStatus status){
        finishIsp(QStringLiteral("工具已退出（退出码 %1%2）。烧录结果请以原厂窗口为准；可手动重新连接相机。")
            .arg(code).arg(status==QProcess::CrashExit?QStringLiteral("，异常退出"):QString()));
    });
    connect(&m_ispProcess,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)finishIsp(QStringLiteral("工具启动失败：")+m_ispProcess.errorString());
    });
    connect(refresh,&QPushButton::clicked,this,&Gd32UpgradePanel::refreshPorts);
    connect(query,&QPushButton::clicked,this,[this]{begin("info");});
    connect(reboot,&QPushButton::clicked,this,[this]{
        if(QMessageBox::question(this,QStringLiteral("复位 GD32"),QStringLiteral("将断开当前相机与采集串口并复位 MCU，是否继续？"))==QMessageBox::Yes)begin("reboot");
    });
    connect(check,&QPushButton::clicked,this,&Gd32UpgradePanel::inspect);
    connect(choose,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("选择串口升级包"),m_file->text(),"GD32 (*.gdu)");if(!path.isEmpty()){m_file->setText(path);m_packageInfo->setText(QStringLiteral("尚未检查所选文件，请点击“检查升级包”。"));}});
    connect(m_file,&QLineEdit::textEdited,this,[this]{m_packageInfo->setText(QStringLiteral("路径已修改，尚未检查。"));});
    connect(upgrade,&QPushButton::clicked,this,[this]{
        if(QMessageBox::question(this,QStringLiteral("确认升级"),QStringLiteral("将断开相机和采集串口，备份标定后擦除并更新 GD32 应用。\n"
            "请保持供电；升级后检查版本及标定。包头版本必须与 BIN 内部版本一致。\n\n开始升级？"))==QMessageBox::Yes)begin("upgrade");
    });
    connect(open,&QPushButton::clicked,this,[this]{QDir().mkpath(m_output);QDesktopServices::openUrl(QUrl::fromLocalFile(m_output));});
    connect(exportLog,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("导出升级日志"),"GD32_upgrade.log","Log (*.log)");if(path.isEmpty())return;QFile f(path);if(!f.open(QIODevice::WriteOnly)||f.write(m_log->toPlainText().toUtf8())<0)QMessageBox::warning(this,QStringLiteral("导出失败"),f.errorString());});
    m_wait.setInterval(50);connect(&m_wait,&QTimer::timeout,this,&Gd32UpgradePanel::awaitRelease);
    m_process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args){args->flags|=CREATE_NO_WINDOW;});
    connect(&m_process,&QProcess::readyReadStandardOutput,this,&Gd32UpgradePanel::readOutput);
    connect(&m_process,&QProcess::readyReadStandardError,this,[this]{append(QString::fromUtf8(m_process.readAllStandardError()).trimmed());});
    connect(&m_process,&QProcess::finished,this,&Gd32UpgradePanel::complete);
    connect(&m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){if(e==QProcess::FailedToStart)finish(false,QStringLiteral("升级后台无法启动：")+m_process.errorString());});
    refreshPorts();
    append(QStringLiteral("页面就绪。打开此标签不会连接或写入设备。记录目录：")+m_output);
}

void Gd32UpgradePanel::setAcquisitionHooks(std::function<bool(const QString &,QString &)> reserve,
    std::function<bool()> ready,std::function<void()> release) {m_reserve=std::move(reserve);m_ready=std::move(ready);m_release=std::move(release);}

void Gd32UpgradePanel::refreshPorts() {
    const auto previous=port();m_port->clear();int preferred=-1;
    for(const auto &p:SerialReceiver::ports()){m_port->addItem(p.second,p.first);if(p.first==previous||(preferred<0&&p.second.contains("CH340",Qt::CaseInsensitive)))preferred=m_port->count()-1;}
    if(preferred>=0)m_port->setCurrentIndex(preferred);
}
QString Gd32UpgradePanel::port() const {
    const auto i=m_port->currentIndex();
    return i>=0&&m_port->currentText()==m_port->itemText(i)?m_port->currentData().toString():m_port->currentText().trimmed();
}
bool Gd32UpgradePanel::transferCalibration(const QString &com,const QString &yaml){
    if(m_busy || com.isEmpty())return false;
    m_calPort=com;m_calPath=yaml;
    begin(yaml.isEmpty()?"read-cal":"write-cal");
    return m_busy;
}
void Gd32UpgradePanel::inspect(){begin("inspect");}
void Gd32UpgradePanel::begin(const QString &action) {
    if(m_busy)return;
    if(!QFileInfo::exists(m_worker)){QMessageBox::warning(this,QStringLiteral("缺少组件"),QStringLiteral("未找到 gd32_0168/gd32_worker.exe，请使用完整发布目录。"));return;}
    const bool calibration=action=="read-cal"||action=="write-cal";
    m_action=action;m_package=calibration?m_calPath:m_file->text().trimmed();m_selectedPort=calibration?m_calPort:port();
    if(action=="inspect"||action=="upgrade"){
        if(!QFileInfo(m_package).isFile()||QFileInfo(m_package).suffix().compare("gdu",Qt::CaseInsensitive)!=0){
            QMessageBox::warning(this,QStringLiteral("升级包"),QStringLiteral("请选择存在的 application.gdu 文件。"));return;
        }
    }
    if(action!="inspect"){
        if(!QRegularExpression("^COM[1-9][0-9]*$",QRegularExpression::CaseInsensitiveOption).match(m_selectedPort).hasMatch()||
            (!calibration&&m_port->currentText().contains("DAP",Qt::CaseInsensitive))){
            QMessageBox::warning(this,QStringLiteral("串口"),QStringLiteral("请选择 CH340 的 COM 端口，勿选 DAP-Link。"));return;
        }
    }
    m_arguments=m_prefix+QStringList{"--action",action,"--output",m_output};
    if(action=="inspect"||action=="upgrade"||action=="write-cal")m_arguments<< "--package"<<m_package;
    if(action!="inspect")m_arguments<<"--port"<<m_selectedPort;
    if(action=="upgrade"&&m_recover->isChecked())m_arguments<<"--recover";
    m_sawResult=false;m_resultPassed=false;m_result={};m_buffer.clear();m_progress->setValue(0);
    if(action!="inspect"&&m_reserve){
        QString error;
        if(!m_reserve(action,error)){QMessageBox::warning(this,QStringLiteral("设备正在使用"),error);return;}
        m_reserved=true;
    }
    setBusy(true);
    append(QStringLiteral("开始 %1 · %2").arg(action,action=="inspect"?m_package:m_selectedPort));
    m_state->setText(QStringLiteral("正在等待采集资源释放…"));
    m_waitClock.start();awaitRelease();
}
void Gd32UpgradePanel::awaitRelease() {
    if(!m_reserved||!m_ready||m_ready()){m_wait.stop();launch();return;}
    if(m_waitClock.elapsed()>15000){m_wait.stop();
        if(m_action=="isp")finishIsp(QStringLiteral("相机或采集串口尚未释放，未启动原厂工具，请稍后重试。"));
        else finish(false,QStringLiteral("相机或采集串口尚未释放，未连接升级串口。请等待设备关闭后重试。"));
        return;}
    if(!m_wait.isActive())m_wait.start();
}
void Gd32UpgradePanel::launch(){
    if(m_action=="isp"){
        m_ispProcess.setWorkingDirectory(QFileInfo(m_ispFile->text()).absolutePath());
        m_ispProcess.start(m_ispFile->text(),QStringList{});return;
    }
    m_state->setText(m_action=="inspect"?QStringLiteral("正在检查升级包…"):QStringLiteral("正在执行设备操作…"));m_process.start(m_worker,m_arguments);
}
void Gd32UpgradePanel::beginIsp(){
    if(m_busy)return;
    if(!QFileInfo(m_ispFile->text()).isFile()){
        m_ispState->setText(QStringLiteral("未找到 isp/OkSemiWriteTool.exe，请使用完整发布目录。"));return;
    }
    if(m_reserve){
        QString error;if(!m_reserve("isp",error)){m_ispState->setText(error);return;}
        m_reserved=true;
    }
    m_action="isp";m_result={};setBusy(true);
    m_ispState->setText(QStringLiteral("正在等待相机和串口释放…"));
    append(QStringLiteral("准备启动 ISP 原厂工具：")+m_ispFile->text());
    m_waitClock.start();awaitRelease();
}
void Gd32UpgradePanel::finishIsp(const QString &detail){
    if(!m_busy||m_action!="isp")return;
    m_wait.stop();if(m_reserved&&m_release)m_release();
    m_reserved=false;setBusy(false);m_ispState->setText(detail);
    append(QStringLiteral("ISP：")+detail);emit message(QStringLiteral("ISP：")+detail);
}
void Gd32UpgradePanel::setBusy(bool value){m_busy=value;for(auto *w:m_controls)w->setEnabled(!value);emit busyChanged(value);}
void Gd32UpgradePanel::append(const QString &text){
    if(text.isEmpty())return;
    const auto line=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz")+"  "+text;
    m_log->appendPlainText(line);
    QDir().mkpath(m_output);QFile f(m_output+"/session_"+QDate::currentDate().toString("yyyyMMdd")+".log");
    if(f.open(QIODevice::WriteOnly|QIODevice::Append))f.write(line.toUtf8()+'\n');
}
void Gd32UpgradePanel::readOutput(){
    m_buffer+=m_process.readAllStandardOutput();
    while(m_buffer.contains('\n')){
        const auto end=m_buffer.indexOf('\n');const auto line=m_buffer.left(end);m_buffer.remove(0,end+1);
        QJsonParseError error;const auto doc=QJsonDocument::fromJson(line,&error);
        if(error.error!=QJsonParseError::NoError){append(QString::fromUtf8(line));continue;}
        const auto obj=doc.object();const auto event=obj["event"].toString();const auto data=obj["data"];
        if(event=="progress"){
            const auto a=data.toArray();const auto total=a.at(1).toDouble();
            m_progress->setValue(total>0?int(a.at(0).toDouble()*100/total):0);
            m_state->setText(QStringLiteral("%1：%2 / %3 B").arg(a.at(2).toString()).arg(a.at(0).toInteger()).arg(a.at(1).toInteger()));
        }else if(event=="info"){
            const auto d=data.toObject();m_device->setText(QStringLiteral("型号 %1 · 板卡 %2 · 版本 %3 · 模式 %4 · 标定上限 %5 B")
                .arg(d["model"].toString(),d["board"].toString(),d["firmware"].toString(),d["mode"].toString()).arg(d["yaml_total_max"].toInt()));
            append(QString::fromUtf8(QJsonDocument(d).toJson(QJsonDocument::Compact)));
        }else if(event=="package") {
            const auto d=data.toObject();m_packageInfo->setText(QStringLiteral("检查通过：版本 %1 · 应用 %2 B · CRC32 %3")
                .arg(d["version_text"].toString()).arg(d["image_bytes"].toInt()).arg(d["crc32"].toString()));
        }else if(event=="result"){
            m_sawResult=true;m_resultPassed=data.toObject()["passed"].toBool();m_result=data.toObject()["detail"].toObject();
            if(m_action=="inspect"&&m_resultPassed)m_packageInfo->setText(QStringLiteral("检查通过：版本 %1 · 应用 %2 B · CRC32 %3")
                .arg(m_result["version_text"].toString()).arg(m_result["image_bytes"].toInt()).arg(m_result["crc32"].toString()));
            append(QString::fromUtf8(QJsonDocument(data.toObject()).toJson(QJsonDocument::Indented)));
        }else if(event=="log")append(data.toString());
    }
}
void Gd32UpgradePanel::complete(int code,QProcess::ExitStatus status){
    readOutput();
    const bool passed=status==QProcess::NormalExit&&code==0&&m_sawResult&&m_resultPassed;
    finish(passed,passed?QStringLiteral("操作完成"):m_result.value("error").toString(QStringLiteral("后台异常退出或未返回验证结果")));
}
void Gd32UpgradePanel::finish(bool passed,const QString &detail){
    if(!m_busy)return;
    m_wait.stop();
    if(m_reserved&&m_release)m_release();
    m_reserved=false;setBusy(false);m_progress->setValue(passed?100:0);
    m_state->setText((passed?QStringLiteral("完成："):QStringLiteral("失败："))+detail);
    append((passed?QStringLiteral("成功："):QStringLiteral("失败："))+detail);
    if(m_action!="inspect"){
        m_device->setText(m_device->text()+QStringLiteral("（上次查询；需要时重新查询）"));
        append(QStringLiteral("COM 已释放。完成复位后约 3 秒再查询或手动重新连接相机 / 采集串口。"));
    }
    if(m_action=="read-cal"||m_action=="write-cal")emit calibrationDone(passed,detail,m_result);
    emit message(QStringLiteral("GD32 %1：%2").arg(m_action,detail));
}
