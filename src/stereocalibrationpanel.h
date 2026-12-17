#pragma once
#include <QWidget>
#include <QProcess>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QTimer>
#include <QJsonObject>
#include <QJsonArray>
#include <QVideoFrame>
#include "protocols.h"

class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QLineEdit;
class QLabel;
class QPushButton;
class QTableWidget;
class VideoView;
class QComboBox;
class QVBoxLayout;
class QDialog;

class StereoCalibrationPanel final : public QWidget {
    Q_OBJECT
public:
    explicit StereoCalibrationPanel(QWidget *parent=nullptr,QString worker={},QStringList prefix={});
    ~StereoCalibrationPanel() override;
    void submit(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,
                bool stereo,bool swapped,const QString &deviceId,const QString &deviceName,bool file=false);
    void invalidateInput();
    bool createDataset(const QString &parentDirectory);
    bool loadDataset(const QString &manifest);
    bool exportResult(const QString &parentDirectory);
    QJsonObject report() const;
protected:
    bool eventFilter(QObject *object,QEvent *event) override;
signals:
    void message(const QString &text);
    void depthCalibrationRequested(const QString &path);
private:
    QJsonObject board() const;
    void updateControls();
    void refreshSamples();
    bool saveManifest(const QJsonObject &data);
    void removeSample();
    void solve();
    void redetect(bool solveAfter=false);
    bool needsRedetection() const;
    bool datasetBusy() const;
    bool request(QJsonObject data,const QString &operation);
    void readOutput();
    void accept(const QJsonObject &response);
    void fail(const QString &text);
    void clearResult();
    void displayPair(const QImage &left,const QImage &right,const QJsonObject &detection={});
    void enlargePreview();
    void updateBoardHint();
    QProcess m_process;
    QTemporaryDir m_temp;
    QTimer m_timeout,m_freshness;
    QElapsedTimer m_clock;
    QString m_worker;
    QStringList m_prefix;
    QByteArray m_buffer;
    QSpinBox *m_columns,*m_rows,*m_startId;
    QDoubleSpinBox *m_square,*m_gap;
    QComboBox *m_boardType,*m_border;
    QLabel *m_countLabel,*m_sizeLabel;
    QWidget *m_aprilOptions;
    QCheckBox *m_detect,*m_auto,*m_rectify,*m_cornerFrames;
    QComboBox *m_eyeMode;
    QWidget *m_previewHost;
    QVBoxLayout *m_previewLayout;
    QDialog *m_previewDialog=nullptr;
    QLineEdit *m_directory;
    QPushButton *m_new,*m_load,*m_capture,*m_remove,*m_solve,*m_export,*m_cancel,*m_useDepth,*m_redetect;
    QLabel *m_status,*m_metrics,*m_quality,*m_pairInfo,*m_boardHint;
    QTableWidget *m_samples;
    VideoView *m_left,*m_right;
    QJsonObject m_dataset,m_result,m_pendingContext,m_liveContext;
    QSize m_liveSize;
    QString m_manifest,m_resultDirectory,m_operation,m_pendingLeftFile,m_pendingRightFile;
    QImage m_pendingLeft,m_pendingRight;
    Protocol::FrameMetadata m_pendingMetadata;
    bool m_pending=false,m_captureNext=false,m_savePending=false,m_cancelled=false,m_solveNext=false;
    bool m_pendingSwapped=false,m_pendingFile=false,m_haveInput=false;
    bool m_solveAfterRedetect=false;
    quint64 m_id=0,m_generation=0,m_pendingGeneration=0;
    qint64 m_lastSubmitted=-1000,m_lastFrame=-10000,m_lastSaved=-10000;
    quint64 m_lastSession=0,m_lastIndex=0,m_liveSession=0;
    int m_accepted=0;
    quint64 m_previewFrames=0;
    double m_processingMs=0;
    qint64 m_lastPreviewInfo=-1000;
};
