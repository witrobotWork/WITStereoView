#pragma once
#include <QMainWindow>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QPlainTextEdit>
#include <QFormLayout>
#include <QTimer>
#include <QJsonObject>
#include <QJsonArray>
#include <QVBoxLayout>
#include <QDialog>
#include <QLineEdit>
#include "dshowcapture.h"
#include "uvccontrols.h"
#include "videoview.h"
#include "syncpanel.h"
#include "gd32upgradepanel.h"
#include "handpanel.h"
#include "stereocalibrationpanel.h"
#include "depthpanel.h"
#include "kalibrpanel.h"

class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent=nullptr,Capture::DriverHooks hooks={});
    ~MainWindow() override;
    QJsonObject inventory() const;
    void startSmoke(int seconds,const QString &deviceHint,const QString &resolution,const QString &report);
    void showSyncPage(const QString &serialFile={});
    void showGd32Page() {m_mainTabs->setCurrentWidget(m_gd32Panel);}
    void showHandPage() {setDemoMode(true);m_mainTabs->setCurrentWidget(m_cameraTabs);m_cameraTabs->setCurrentWidget(m_handPanel);}
    void showImuPage() {m_mainTabs->setCurrentWidget(m_imuPage);}
    void showCalibrationPage() {m_mainTabs->setCurrentWidget(m_calibrationPage);}
    void showDepthPage() {setDemoMode(true);m_mainTabs->setCurrentWidget(m_cameraTabs);m_cameraTabs->setCurrentWidget(m_depthPage);}
    bool checkStereoPreview(const QString &path,const QString &left,const QString &right);
    QJsonObject modulesDisplayCheck(const QString &path);
    void showPlotPage() {showSyncPage(); m_syncPanel->showPlots();}
    void showExposurePage() {showSyncPage(); m_syncPanel->showExposure();}
    void startResponsivenessCheck(const QString &report);
    QJsonObject workspaceLayoutCheck(bool syntheticPreview=false,QSize sourceSize=QSize(3840,1080));
signals:
    void refreshPreviewControls();
protected:
    void closeEvent(QCloseEvent *event) override;
private:
    void refreshDevices();
    void refreshFormats();
    void start();
    void startCamera(bool recovering);
    void setupFlash();
    void setDemoMode(bool enabled);
    bool exportDeveloperBundle(const QString &parent,QString *saved=nullptr);
    QCheckBox *m_demoMode=nullptr;
    QLabel *m_performance=nullptr;
    quint64 m_lastDecoded=0;
    double m_displayFps=0;
    bool m_demoEnabled=false;
    QWidget *m_depthBox=nullptr;
    bool readBeforeConnect(bool together);
    QComboBox *m_flashPort=nullptr;
    QCheckBox *m_autoFlash=nullptr;
    QLabel *m_flashStatus=nullptr;
    QString m_defaultYaml;
    int m_afterFlash=0;
    bool m_localYaml=false;
    void startTogether();
    void stop();
    void rebuildControls();
    void render();
    void statistics();
    void snapshot();
    void log(const QString &message);
    void saveProfile();
    void loadProfile();
    void updateViewLayout(QSize frameSize);
    void presentFrame(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool filePreview=false,QSize nativeSize={});
    void setConnectedUi(bool connected);
    void updateCameraButtons();
    void cameraWatchdog();
    void updateRecordingTime();
    bool previewPageVisible() const;
    bool algorithmPageVisible() const;
    bool calibrationPageVisible() const;
    bool depthPageVisible() const {return m_mainTabs->currentWidget()==m_cameraTabs&&m_cameraTabs->currentWidget()==m_depthPage;}
    bool videoPageVisible() const {return previewPageVisible()||algorithmPageVisible()||calibrationPageVisible()||depthPageVisible()||
        (m_mainTabs->currentWidget()==m_calibrationPage&&m_calibrationTabs->currentWidget()==m_kalibrPanel);}
    void updateActivePage();
    VideoDevice selectedDevice() const;
    VideoFormat selectedFormat() const;
    QTimer m_devicePoll;
    Capture m_capture;
    QVector<UvcProperty> m_properties;
    QJsonArray m_pendingProperties;
    bool m_controlsReadbackReady=false;
    QString m_controlsReadbackUtc;
    QList<VideoDevice> m_devices;
    QList<VideoFormat> m_formats;
    QComboBox *m_device,*m_format,*m_layout;
    QPushButton *m_start,*m_startBoth,*m_stop,*m_snapshot,*m_refresh,*m_apply,*m_recordVideo;
    QPushButton *m_chooseDirectory,*m_cameraParameters;
    QLineEdit *m_recordDirectoryEdit;
    QLabel *m_recordClock;
    QDialog *m_parameterDialog;
    QWidget *m_recordBar;
    QCheckBox *m_swap,*m_grid;
    QLabel *m_streamFormat,*m_recordingInfo,*m_state,*m_previewTitle,*m_modeHint;
    VideoView *m_left,*m_right,*m_algorithm,*m_depth;
    VideoWorkspace *m_videoWorkspace=nullptr;
    QSize m_viewFrameSize;
    SyncPanel *m_syncPanel=nullptr;
    Gd32UpgradePanel *m_gd32Panel=nullptr;
    HandPanel *m_handPanel=nullptr;
    StereoCalibrationPanel *m_stereoCalibration=nullptr;
    DepthPanel *m_depthPanel=nullptr;
    KalibrPanel *m_kalibrPanel=nullptr;
    QTabWidget *m_calibrationTabs=nullptr;
    QWidget *m_depthPage=nullptr;
    QWidget *m_imuPage=nullptr,*m_calibrationPage=nullptr,*m_previewPage=nullptr;
    QTabWidget *m_cameraTabs=nullptr;
    QTabWidget *m_mainTabs=nullptr;
    QVideoFrame m_importedFrame;
    Protocol::FrameMetadata m_importedMetadata;
    QPlainTextEdit *m_log;
    QWidget *m_controlBody;
    QVBoxLayout *m_controlLayout;
    QTimer m_renderTimer,m_statsTimer;
    QTimer m_recordClockTimer;
    QTimer m_startupWatchdog;
    QTimer m_cameraRetryDelay;
    QElapsedTimer m_startupClock;
    QString m_startupStage;
    qint64 m_lastWaitingLog=0;
    qint64 m_openedAtMs=0,m_previewProgressMs=0;
    bool m_cameraRetryUsed=false,m_retryAfterStop=false;
    QElapsedTimer m_statsClock;
    quint64 m_lastCount=0,m_lastRendered=0,m_displayCount=0,m_lastDisplayCount=0;
    quint64 m_reportedDecodeErrors=0;
    double m_lastFps=0;
    bool m_connected=false,m_stereoActive=false,m_viewInitialized=false;
    bool m_previewWarning=false;
    bool m_opening=false,m_stopping=false,m_firstFrame=false,m_closing=false,m_restart=false,m_syntheticCapture=false;
    QString m_smokeReport;
    QJsonArray m_samples;
    QStringList m_errors;
};
