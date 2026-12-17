#pragma once
#include "videoview.h"
#include "protocols.h"
#include <QWidget>
#include <QProcess>
#include <QTimer>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QJsonObject>
#include <QPointer>
#include <array>
class QPushButton;
class QLineEdit;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QCheckBox;
class PointCloudView;
class QDialog;

class DepthPanel final : public QWidget {
    Q_OBJECT
public:
    explicit DepthPanel(QWidget *parent=nullptr,QString worker={},QStringList prefix={},QString calibration={});
    ~DepthPanel() override;
    void attachPreview(VideoView *view);
    QWidget *storageBar=nullptr;
    QString calibrationPath() const {return m_calibration;}
    bool loadCalibration(const QString &path);
    bool loadPair(const QString &left,const QString &right);
    void submit(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool stereo,bool swapped,
                const QString &deviceId={},bool file=false,QSize nativeSize={});
    void invalidate(const QString &reason);
    void setInputVisible(bool visible);
    void setCameraFps(double fps) {m_cameraFps=fps;}
    void start();
    void stop();
    bool active() const {return m_active;}
    QJsonObject report() const;
    VideoView *view() const {return m_view;}
signals:
    void message(const QString &text);
    void inputRequested();
    void localSelected();
    void previewProbe(const QString &text);
private:
    bool eventFilter(QObject *object,QEvent *event) override;
    void readOutput();
    void accept(const QJsonObject &event);
    void presentNext();
    void fail(const QString &message);
    void clearResult();
    void refreshFile();
    QProcess m_process;
    struct Slot {
        void *mapping=nullptr;
        char *bytes=nullptr;
        QString name;
        qsizetype capacity=0;
        quint64 id=0, generation=0, frame=0;
        qint64 submitted=0;
        void release();
        bool reserve(qsizetype required);
        ~Slot(){release();}
    };
    // Two handoff slots absorb short bursts while completed results wait for paint.
    std::array<Slot,6> m_slots;
    int liveLimit() const;
    int m_parallel=1,m_inFlight=0;
    quint64 m_lastAcceptedId=0,m_dropped=0;
    double m_cameraFps=-1;
    bool m_sharedInput=false;
    QTimer m_presentTimer;
    QList<QJsonObject> m_waiting;
    qint64 m_lastPresented=-100;
    QTemporaryDir m_temp;
    QTimer m_timeout,m_freshness;
    QElapsedTimer m_clock;
    QByteArray m_buffer,m_depthData,m_qualityData;
    QString m_worker,m_calibration,m_inputDevice;
    QStringList m_prefix;
    bool m_active=false,m_ready=false,m_visible=true,m_haveInput=false,m_inputFile=false,m_inputSwapped=false;
    quint64 m_generation=0,m_id=0,m_lastIndex=0,m_lastSession=0;
    qint64 m_lastInputMs=0;
    int m_inputWidth=0,m_inputHeight=0,m_accepted=0;
    QVideoFrame m_fileFrame;
    QJsonObject m_result,m_info;
    QList<qint64> m_completions;
    VideoView *m_view,*m_rectified,*m_right;
    PointCloudView *m_cloud;
    QWidget *m_grid=nullptr;
    QPointer<VideoView> m_compact;
    QPointer<QDialog> m_large;
    QPushButton *m_start,*m_stop;
    QLineEdit *m_path;
    QComboBox *m_quality,*m_disparities,*m_block,*m_p2,*m_mode;
    QCheckBox *m_visual,*m_autoColor,*m_cloudEstimated;
    QDoubleSpinBox *m_near,*m_far;
    QLabel *m_status,*m_metrics,*m_summary,*m_colorScale,*m_probe;
};
