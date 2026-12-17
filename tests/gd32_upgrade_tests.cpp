#include "gd32upgradepanel.h"
#include <QApplication>
#include <QCoreApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QMessageBox>
#include <QAbstractButton>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <QJsonDocument>
#include <cstdio>
#include <stdexcept>

namespace {
void require(bool value,const char *text){if(!value)throw std::runtime_error(text);}
void pump(int ms){QElapsedTimer clock;clock.start();while(clock.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(2);}}
void waitDone(Gd32UpgradePanel &panel){QElapsedTimer clock;clock.start();while(panel.busy()&&clock.elapsed()<10000)pump(5);require(!panel.busy(),"worker did not finish");}
void send(const char *text){std::fputs(text,stdout);std::fflush(stdout);}
int fakeWorker(const QStringList &args){
    QThread::msleep(100);
    if(args.contains("--fake-crash"))return 0;
    if(args.contains("--fake-fail")){send("{\"event\":\"result\",\"data\":{\"passed\":false,\"detail\":{\"error\":\"simulated failure\"}}}\n");return 1;}
    // Separate writes exercise buffering across partial JSON lines.
    send("{\"event\":\"progress\",\"data\":[");
    QThread::msleep(20);
    send("64,128,\"firmware\"]}\n");
    send("{\"event\":\"info\",\"data\":{\"model\":\"0x23008\",\"board\":\"0x403\",\"firmware\":\"0x10200\",\"mode\":\"application\",\"yaml_total_max\":8144}}\n");
    send("{\"event\":\"result\",\"data\":{\"passed\":true,\"detail\":{\"version_text\":\"1.2.0\",\"image_bytes\":257,\"crc32\":\"0x1234\",\"verified\":true}}}\n");
    return 0;
}
}
int main(int argc,char **argv){
    QApplication app(argc,argv);
    if(QFileInfo(app.applicationFilePath()).baseName()=="fake_isp"){
        QThread::msleep(500);return 0;
    }
    if(app.arguments().contains("--fake-worker"))return fakeWorker(app.arguments());
    app.setApplicationName("WITStereoView_GD32_Test");
    try{
        QTemporaryDir temp;require(temp.isValid(),"temporary directory");
        QFile input(temp.path()+"/test.gdu");require(input.open(QIODevice::WriteOnly),"fixture");input.write("offline fixture for fake worker");input.close();
        bool owned=false,ready=false;int reserves=0,releases=0;
        Gd32UpgradePanel panel(nullptr,app.applicationFilePath(),{"--fake-worker"});
        panel.setAcquisitionHooks([&](const QString &,QString &){owned=true;++reserves;return true;},
                                  [&]{return ready;},[&]{owned=false;++releases;});
        panel.findChild<QComboBox*>("gd32Port")->setEditText("COM998");
        panel.findChild<QLineEdit*>("gd32FirmwarePath")->setText(input.fileName());
        require(!panel.busy()&&reserves==0,"opening tab must not open device");
        panel.findChild<QPushButton*>("gd32Inspect")->click();
        require(panel.busy(),"offline task starts");
        waitDone(panel);
        require(reserves==0&&panel.lastResult()["verified"].toBool(),"inspect does not reserve acquisition");
        panel.findChild<QPushButton*>("gd32Query")->click();
        require(owned&&panel.busy(),"reserve acquisition before worker");
        require(!panel.findChild<QPushButton*>("gd32Upgrade")->isEnabled(),"disable concurrent upgrade");
        pump(150);require(panel.busy()&&panel.lastResult().isEmpty(),"wait for reader to release COM");
        ready=true;waitDone(panel);
        require(!owned&&releases==1&&panel.lastResult()["verified"].toBool(),"success releases acquisition");
        require(panel.findChild<QProgressBar*>("gd32Progress")->value()==100,"progress completes");
        // Upgrade uses a modal confirmation and the same mutually exclusive lifecycle.
        QTimer confirmation;confirmation.setInterval(20);
        QObject::connect(&confirmation,&QTimer::timeout,[&]{
            for(auto *w:QApplication::topLevelWidgets())if(auto *b=qobject_cast<QMessageBox*>(w))
                if(b->isVisible()&&b->button(QMessageBox::Yes)){confirmation.stop();b->button(QMessageBox::Yes)->click();break;}
        });confirmation.start();
        panel.findChild<QPushButton*>("gd32Upgrade")->click();waitDone(panel);
        require(reserves==2&&releases==2,"upgrade reserves/releases once");
        for(const QString mode:{"--fake-fail","--fake-crash"}){
            Gd32UpgradePanel failure(nullptr,app.applicationFilePath(),{"--fake-worker",mode});
            failure.setAcquisitionHooks([&](const QString &,QString &){owned=true;return true;},[]{return true;},[&]{owned=false;});
            failure.findChild<QComboBox*>("gd32Port")->setEditText("COM998");
            failure.findChild<QPushButton*>("gd32Query")->click();waitDone(failure);
            require(!owned,"failure releases acquisition");
            require(failure.findChild<QLabel*>("gd32Status")->text().contains(QStringLiteral("失败")),"missing/failed result cannot pass");
        }
        // A separate GUI process stands in for the vendor tool. Never launch the real burner.
        const auto ispExe=temp.path()+"/fake_isp.exe";
        require(QFile::copy(app.applicationFilePath(),ispExe),"copy fake ISP fixture");
        panel.findChild<QLineEdit*>("ispToolPath")->setText(ispExe);
        ready=false;
        panel.findChild<QPushButton*>("ispLaunch")->click();
        require(panel.busy()&&owned,"ISP reserves acquisition");
        require(!panel.findChild<QPushButton*>("gd32Query")->isEnabled(),"ISP excludes GD32");
        pump(100);
        require(panel.findChild<QLabel*>("ispStatus")->text().contains(QStringLiteral("等待")),"ISP waits for camera and serial release");
        ready=true;pump(200);
        require(panel.busy()&&owned,"keep acquisition locked during vendor lifetime");
        waitDone(panel);
        require(!owned&&reserves==3&&releases==3,"vendor exit releases exactly once");
        require(panel.lastResult().isEmpty(),"vendor exit cannot claim firmware verification");
        require(panel.findChild<QLabel*>("ispStatus")->text().contains(QStringLiteral("原厂窗口")),"manual result explained");
        QFile broken(temp.path()+"/broken.exe");require(broken.open(QIODevice::WriteOnly),"broken executable fixture");broken.write("invalid executable");broken.close();
        panel.findChild<QLineEdit*>("ispToolPath")->setText(broken.fileName());
        panel.findChild<QPushButton*>("ispLaunch")->click();waitDone(panel);
        require(!owned&&releases==4,"failed vendor start releases acquisition");
        require(panel.findChild<QLabel*>("ispStatus")->text().contains(QStringLiteral("启动失败")),"failed vendor start reported");
        panel.findChild<QLineEdit*>("ispToolPath")->setText(temp.path()+"/missing.exe");
        panel.findChild<QPushButton*>("ispLaunch")->click();
        require(!panel.busy()&&reserves==4,"missing tool does not reserve devices");
        panel.setAcquisitionHooks([](const QString &,QString &error){error="recording busy";return false;},[]{return true;},[]{});
        panel.findChild<QLineEdit*>("ispToolPath")->setText(ispExe);
        panel.findChild<QPushButton*>("ispLaunch")->click();
        require(!panel.busy()&&panel.findChild<QLabel*>("ispStatus")->text()=="recording busy","recording blocks ISP launch");
        const auto actual=app.arguments().indexOf("--real-worker");
        if(actual>=0){
            require(app.arguments().size()>actual+2,"real worker/package arguments");
            Gd32UpgradePanel real(nullptr,app.arguments().at(actual+1));
            real.findChild<QLineEdit*>("gd32FirmwarePath")->setText(app.arguments().at(actual+2));
            real.findChild<QPushButton*>("gd32Inspect")->click();waitDone(real);
            require(real.lastResult()["version_text"].toString()=="1.2.0","packaged worker end-to-end");
            require(real.findChild<QLabel*>("gd32PackageInfo")->text().contains(QStringLiteral("检查通过")),"real package display");
        }
        std::puts("PASS: GD32 worker and ISP GUI lifetime, delayed resource handoff, mutual exclusion, recording guard, missing/broken tool cleanup, manual ISP result");
        return 0;
    }catch(const std::exception &e){std::fprintf(stderr,"FAIL: %s\n",e.what());return 1;}
}
