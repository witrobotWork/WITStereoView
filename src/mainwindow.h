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

class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent=nullptr,Capture::DriverHooks hooks={});
    ~MainWindow() override;
    QJsonObject inventory() const;
    void startSmoke(int seconds,const QString &deviceHint,const QString &resolution,const QString &report);
    void showSyncPage(const QString &serialFile={});
    void showPlotPage() {showSyncPage(); m_syncPanel->showPlots();}
    void showExposurePage() {showSyncPage(); m_syncPanel->showExposure();}
    void startResponsivenessCheck(const QString &report);
    QJsonObject workspaceLayoutCheck(bool syntheticPreview=false);
protected:
    void closeEvent(QCloseEvent *event) override;
private:
    void refreshDevices();
    void refreshFormats();
    void start();
    void startCamera(bool recovering);
    void startTogether();
    void stop();
    void rebuildControls();
    void render();
    void statistics();
    void snapshot();
    void saveOriginalEvidence();
    void log(const QString &message);
    void saveProfile();
    void loadProfile();
    void updateViewLayout(QSize frameSize);
    void presentFrame(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool filePreview=false);
    void setConnectedUi(bool connected);
    void updateCameraButtons();
    void cameraWatchdog();
    void updateRecordingTime();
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
    QLabel *m_recordingInfo,*m_state,*m_previewTitle,*m_modeHint;
    VideoView *m_left,*m_right,*m_algorithm,*m_depth;
    SyncPanel *m_syncPanel=nullptr;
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
    QElapsedTimer m_startupClock,m_cameraReleasedAt;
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
    bool m_opening=false,m_stopping=false,m_firstFrame=false,m_closing=false,m_syntheticCapture=false;
    QString m_smokeReport;
    QJsonArray m_samples;
    QStringList m_errors;
};
