#pragma once
#include <QWidget>
#include <QProcess>
#include <QElapsedTimer>
#include <QTimer>
#include <QJsonObject>
#include <functional>

class QComboBox;
class QLineEdit;
class QLabel;
class QPushButton;
class QCheckBox;
class QProgressBar;
class QPlainTextEdit;

class Gd32UpgradePanel final : public QWidget {
    Q_OBJECT
public:
    explicit Gd32UpgradePanel(QWidget *parent=nullptr,QString worker={},QStringList prefix={});
    bool transferCalibration(const QString &com,const QString &yaml={});
    bool busy() const {return m_busy;}
    void setAcquisitionHooks(std::function<bool(const QString &,QString &)> reserve,
                             std::function<bool()> ready,std::function<void()> release);
    QString recordDirectory() const {return m_output;}
    QJsonObject lastResult() const {return m_result;}
signals:
    void calibrationDone(bool ok,const QString &detail,QJsonObject result);
    void busyChanged(bool busy);
    void message(const QString &message);
private:
    void refreshPorts();
    void inspect();
    void begin(const QString &action);
    void launch();
    void awaitRelease();
    void setBusy(bool value);
    void readOutput();
    void append(const QString &text);
    void complete(int exitCode,QProcess::ExitStatus status);
    void finish(bool passed,const QString &detail);
    void beginIsp();
    void finishIsp(const QString &detail);
    QString port() const;
    QProcess m_process;
    QProcess m_ispProcess;
    QTimer m_wait;
    QElapsedTimer m_waitClock;
    QString m_worker,m_output,m_action,m_selectedPort,m_package;
    QString m_calPort,m_calPath;
    QStringList m_prefix,m_arguments;
    QByteArray m_buffer;
    bool m_busy=false,m_reserved=false,m_sawResult=false,m_resultPassed=false;
    QJsonObject m_result;
    std::function<bool(const QString &,QString &)> m_reserve;
    std::function<bool()> m_ready;
    std::function<void()> m_release;
    QComboBox *m_port;
    QLineEdit *m_file;
    QLineEdit *m_ispFile;
    QLabel *m_ispState;
    QLabel *m_device,*m_packageInfo,*m_state;
    QCheckBox *m_recover;
    QProgressBar *m_progress;
    QPlainTextEdit *m_log;
    QList<QWidget*> m_controls;
};
