#pragma once
#include <QWidget>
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
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTableView>
#include <QCheckBox>
#include <functional>

class SyncPanel final : public QWidget {
    Q_OBJECT
public:
    explicit SyncPanel(Capture *capture,QWidget *parent=nullptr);
    ~SyncPanel() override;
    bool epoch2000() const;
    void setPreviewMetadata(const Protocol::FrameMetadata &metadata,bool filePreview=false);
    void cameraDisconnected();
    QJsonObject snapshotInfo(const Protocol::FrameMetadata &metadata) const;
    void replayFile(const QString &path);
    void showPlots();
    void showExposure();
    bool startSerial();
    void toggleRecording();
    void stopRecording(const QString &reason={});
    bool recordingBusy() const {return !m_recordDirectory.isEmpty();}
    bool canRecord() const;
    bool setRecordingBaseDirectory(const QString &directory);
    QString recordingBaseDirectory() const {return m_recordBaseDirectory;}
    qint64 recordingElapsedMs() const;
    QWidget *createImuOverview(QWidget *parent);
    QJsonObject imuOverviewInfo() const;
    void cameraTimingChanged(const QString &reason) {m_calibration.invalidate(reason);}
    QJsonObject midpointDisplayCheck(const QVector<QJsonObject> &edges,const QVector<Protocol::FrameMetadata> &frames);
    void setCameraContextProvider(std::function<QJsonObject()> provider) {m_cameraContext=std::move(provider);}
signals:
    void message(const QString &text);
    void displayOptionsChanged();
    void jpegImported(const QByteArray &jpeg);
    void recordingChanged(bool active,bool finalizing,const QString &status);
    void recordingDirectoryChanged(const QString &directory);
private:
    void refreshPorts();
    void connectSerial();
    void poll();
    void updateEdges(const SerialSnapshot &snapshot);
    void updateFrameInfo();
    void resetPlots();
    void resetExposure();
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
    Capture *m_capture;
    QWidget *m_overview=nullptr;
    QLabel *m_overviewText=nullptr;
    TelemetryPlot *m_overviewAccel=nullptr,*m_overviewGyro=nullptr;
    qint64 m_lastOverviewNs=0;
    SerialReceiver m_serial;
    QComboBox *m_port,*m_baud,*m_epoch;
    QPushButton *m_connect,*m_disconnect,*m_record,*m_replay;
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
    std::array<QLabel*,3> m_latestTimes{};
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
    quint64 m_recordConnection=0,m_recordMetadataDrops=0,m_recordInvalidFrames=0;
    QFile m_cameraCsv,m_headerLog;
    QFile m_discontinuityLog;
    qint64 m_deviceClockLastUs=0,m_diskCheckNs=0,m_diskFreeBytes=-1,m_calibrationRewarmNs=0;
    quint64 m_deviceClockSession=0,m_deviceTimeJumps=0;
    int m_calibrationAutoRestarts=0;
    bool m_calibrationWanted=false;
};
