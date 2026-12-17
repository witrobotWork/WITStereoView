#pragma once
#include <QWidget>
#include <QGroupBox>
#include <QComboBox>
#include <QPushButton>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QFile>
#include "dshowcapture.h"
#include "serialreceiver.h"
#include "telemetryplot.h"
#include "exposureanalysis.h"
#include "timestamptimeline.h"
#include "timelineevents.h"
#include "midpointcalibration.h"
#include "syncverification.h"
#include "frameimusync.h"
#include "captureissues.h"
#include "imuattitudeview.h"
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTableView>
#include <QCheckBox>
#include <functional>
#include <QBoxLayout>

class SyncPanel final : public QWidget {
    Q_OBJECT
public:
    explicit SyncPanel(Capture *capture,QWidget *parent=nullptr);
    ~SyncPanel() override;
    bool epoch2000() const;
    SerialReceiver *serialReceiver() {return &m_serial;}
    void setCalibrationCaptureBusy(bool busy) {m_calibrationCaptureBusy=busy;}
    void setPreviewMetadata(const Protocol::FrameMetadata &metadata,bool filePreview=false);
    void cameraDisconnected();
    void cameraStarting();
    QJsonObject snapshotInfo(const Protocol::FrameMetadata &metadata) const;
    void replayFile(const QString &path);
    void showPlots();
    void showExposure();
    bool startSerial();
    bool reserveGd32Maintenance(QString &error);
    bool gd32SerialReleased() const {return !m_serial.isRunning();}
    void releaseGd32Maintenance() {m_gd32Maintenance=false;}
    void toggleRecording();
    void stopRecording(const QString &reason={});
    bool recordingBusy() const {return !m_recordDirectory.isEmpty();}
    bool canRecord() const;
    bool setRecordingBaseDirectory(const QString &directory);
    QString recordingBaseDirectory() const {return m_recordBaseDirectory;}
    qint64 recordingElapsedMs() const;
    QWidget *createImuOverview(QWidget *parent);
    QWidget *serialControls() const {return m_serialControls;}
    QJsonObject imuOverviewInfo() const;
    void cameraTimingChanged(const QString &reason) {m_calibration.invalidate(reason);}
    QJsonObject midpointDisplayCheck(const QVector<QJsonObject> &edges,const QVector<Protocol::FrameMetadata> &frames);
    QJsonObject serialClearDisplayCheck();
    QJsonObject cameraExposureDisplayCheck();
    void setCameraContextProvider(std::function<QJsonObject()> provider) {m_cameraContext=std::move(provider);}
signals:
    void frameImuReady(const QJsonObject &group);
    void message(const QString &text);
    void displayOptionsChanged();
    void jpegImported(const QByteArray &jpeg);
    void recordingChanged(bool active,bool finalizing,const QString &status);
    void recordingDirectoryChanged(const QString &directory);
protected:
    void resizeEvent(QResizeEvent *event) override;
private:
    void refreshPorts();
    void connectSerial();
    void poll();
    void updateEdges(const SerialSnapshot &snapshot);
    void updateFrameInfo();
    void resetPlots();
    void resetExposure();
    void clearSerialData();
    void resetSerialDisplays();
    void clearDisconnectedSerial();
    void serialFinished();
    void collectExposureResults();
    void updateExposure();
    void updateMidpointDisplays();
    void saveMidpointCalibration();
    void finishRecording();
    void importSerial();
    void importJpeg();
    void exportFrame(const Protocol::FrameMetadata &metadata);
    QJsonObject pairInfo(const Protocol::FrameMetadata &metadata) const;
    void updateImuOverview(const SerialSnapshot &serial,qint64 now);
    void updateHealth(const SerialSnapshot &serial,qint64 now);
    void collectCycleResults();
    void updateLatestTimestampDisplays(bool displayCheck=false);
    void updateLatestTimestampDisplays(const SerialSnapshot &serial,qint64 now,bool displayCheck=false);
    void updateStreamStatistics(const SerialSnapshot &serial,qint64 now);
    void updateFrameCounters(const SerialSnapshot &serial,qint64 now);
    QJsonObject frameCounterReadout(const SerialSnapshot &serial,qint64 now) const;
    void updateComparison(const SerialSnapshot &serial,const QVector<Protocol::FrameMetadata> &frames,const QVector<QJsonObject> &edges);
    bool comparisonCurrent(const SerialSnapshot &serial) const;
    void collectFrameImu(qint64 now,bool force=false);
    void updateFrameImuDisplay();
    void toggleVerification();
    void updateVerification(const SerialSnapshot &serial,qint64 now);
    void exportVerification();
    void exportReceiveDiagnostics();
    QJsonObject verificationTransport(const SerialSnapshot &serial) const;
    QJsonObject issueCounters(const SerialSnapshot &serial) const;
    void observeCaptureIssues(const SerialSnapshot &serial,qint64 nowNs,const QJsonArray &pairIssues={});
    Capture *m_capture;
    bool m_calibrationCaptureBusy=false;
    CaptureExposureCounts m_captureExposure;
    bool m_cameraExposureBlocked=false;
    QWidget *m_overview=nullptr;
    QWidget *m_serialControls=nullptr;
    ImuAttitudeView *m_attitudeView=nullptr;
    QLabel *m_attitudeValues=nullptr;
    QLabel *m_overviewText=nullptr;
    TelemetryPlot *m_overviewAccel=nullptr,*m_overviewGyro=nullptr;
    qint64 m_lastOverviewNs=0;
    SerialReceiver m_serial;
    bool m_gd32Maintenance=false;
    CycleAudit m_cycleAudit;
    CycleAudit m_liveCycleAudit;
    VideoFirstStrobe m_videoFirst;
    quint64 m_liveCameraSession=0,m_liveSerialConnection=0;
    std::array<QLabel*,10> m_statistics{};
    QBoxLayout *m_timestampLayout=nullptr;
    bool m_rateReady=false;
    QJsonObject m_statisticsPair;
    SyncVerification m_verification;
    QLabel *m_verificationState=nullptr,*m_verificationMetrics=nullptr,*m_verificationCounts=nullptr,*m_verificationClock=nullptr;
    QLabel *m_verificationHistory=nullptr;
    QString m_verificationAuditConclusion;
    CaptureIssues m_issueLog;
    QLabel *m_acquisitionCounters=nullptr;
    std::array<QLabel*,4> m_frameCounterValue{},m_frameCounterCaption{};
    QLabel *m_frameCounterComparison=nullptr;
    qint64 m_lastFrameCounterNs=0;
    Protocol::FrameMetadata m_counterFrame;
    FrameImuSync m_frameImu,m_recordFrameImu;
    QJsonObject m_latestFrameImu;
    QLabel *m_frameImuInfo=nullptr;
    QFile m_frameImuLog;
    quint64 m_lastFrameImuQueueDropped=0;
    QLabel *m_pairedMetrics=nullptr;
    QPushButton *m_verifyButton=nullptr,*m_verifyExport=nullptr;
    QWidget *m_acquisitionDetails=nullptr;
    QJsonObject m_displayedPair;
    qint64 m_lastVerificationUiNs=0;
    bool m_exportWhenSettled=false;
    bool m_manualPairSelection=false;
    QJsonObject m_verificationImu;
    QJsonObject m_verificationReceiveEvidence;
    bool m_receiveEvidenceFrozen=false;
    QLabel *m_healthInfo=nullptr;
    QLabel *m_healthDetails=nullptr;
    QGroupBox *m_latestTimestampBox=nullptr;
    LatestValidFrame m_latestTimestampFrame;
    bool m_timestampDisplayCheck=false;
    QJsonObject m_timestampCheckImu;
    QFile m_cycleLog,m_healthLog,m_receivedLog;
    qint64 m_healthLastNs=0,m_healthLogNs=0,m_lastPlotPaintNs=0;
    QJsonObject m_healthPrevious,m_healthAtStart;
    std::array<quint64,2> m_previousCycles{};
    double m_receiveFps=0,m_sourceFps=0,m_validFps=0;
    std::array<double,2> m_cycleFps{};
    QComboBox *m_port,*m_baud,*m_epoch;
    QPushButton *m_connect,*m_disconnect,*m_record,*m_replay,*m_clearSerial;
    bool m_autoClearSerialPending=false;
    QLabel *m_serialInfo,*m_imuInfo,*m_cameraInfo,*m_recordInfo,*m_pairInfo,*m_channelInfo;
    QPlainTextEdit *m_raw;
    QTableWidget *m_edges;
    QTabWidget *m_tabs;
    QTimer m_poll;
    Exposure::Analyzer m_exposure;
    Exposure::MidpointCalibration m_calibration;
    std::array<QJsonObject,2> m_latestMidpoints;
    QCheckBox *m_midpointConfirmed;
    QSpinBox *m_midpointSamples;
    QDoubleSpinBox *m_midpointSpread;
    QLabel *m_midpointInfo;
    QFile m_midpointCsv;
    std::function<QJsonObject()> m_cameraContext;
    QWidget *m_exposurePage;
    QLabel *m_exposureInfo;
    QTableWidget *m_exposureTable;
    QVector<QJsonObject> m_exposureRows;
    QFile m_exposureLog;
    QString m_exposureRecordError;
    qint64 m_lastExposureTextNs=0,m_lastExposureTableNs=0;
    TelemetryPlot *m_accelPlot,*m_gyroPlot,*m_edgePlot,*m_framePlot;
    TimestampTimeline *m_timeline;
    QComboBox *m_timelineDomain;
    QLabel *m_timelineInfo,*m_deltaInfo;
    std::array<QLabel*,8> m_latestTimes{},m_latestTimeNames{};
    QLabel *m_cursorInfo,*m_viewState;
    TimelineEvents *m_eventModel;
    QTableView *m_eventTable;
    QCheckBox *m_followEvents;
    QLabel *m_eventInfo;
    quint64 m_eventRevision=0;
    qint64 m_lastEventViewNs=0,m_lastEdgeViewNs=0;
    QWidget *m_plotPage;
    QLabel *m_plotInfo;
    quint32 m_plotEpoch=0;
    bool m_havePlotEpoch=false;
    qint64 m_imuOriginUs=-1,m_frameOriginUs=-1,m_lastFrameUs=-1,m_lastPollNs=0,m_lastTextNs=0;
    quint64 m_frameSession=0;
    double m_uiIntervalMs=0,m_uiWorkMs=0;
    Protocol::FrameMetadata m_preview;
    bool m_filePreview=false,m_hasPreview=false;
    quint64 m_lastEdges=0,m_lastImus=0;
    qint64 m_rateStartNs=0;
    double m_imuRate=0;
    QString m_recordDirectory,m_reportedError,m_recordBaseDirectory;
    QString m_deviceDirectory;
    qint64 m_recordStartNs=0;
    qint64 m_recordEndNs=0;
    qint64 m_recordStatusNs=0;
    bool m_finishingRecording=false;
    QString m_recordStopReason;
    QJsonObject m_recordSummary;
    quint64 m_recordConnection=0,m_recordCameraSession=0,m_recordMetadataDrops=0,m_recordInvalidFrames=0;
    QFile m_cameraCsv,m_headerLog;
    QFile m_discontinuityLog;
    qint64 m_deviceClockLastUs=0,m_diskCheckNs=0,m_diskFreeBytes=-1,m_calibrationRewarmNs=0;
    quint64 m_deviceClockSession=0,m_deviceTimeJumps=0;
    int m_calibrationAutoRestarts=0;
    bool m_calibrationWanted=false;
};
