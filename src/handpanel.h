#pragma once
#include "videoview.h"
#include "protocols.h"
#include <QWidget>
#include <QProcess>
#include <QElapsedTimer>
#include <QTimer>
#include <QJsonObject>
#include <QJsonArray>
class QPushButton;
class QComboBox;
class QTabBar;
class QLabel;
class QDoubleSpinBox;
class QPlainTextEdit;

class HandPanel final : public QWidget {
    Q_OBJECT
public:
    explicit HandPanel(QWidget *parent=nullptr,QString worker={},QStringList prefix={},QString model={});
    ~HandPanel() override;
    bool active() const {return m_active;}
    void submit(const QVideoFrame &frame,const Protocol::FrameMetadata &metadata,bool stereo,bool swapped,bool file=false,bool epoch2000=true);
    void invalidate(const QString &reason);
    QJsonObject result() const {return m_result;}
    VideoView *view() const {return m_view;}
    void stop();
signals:
    void activityChanged();
    void inputRequested();
    void message(const QString &text);
private:
    void start();
    void readOutput();
    void fail(const QString &error);
    void accept(const QJsonObject &event);
    void clearResult();
    QProcess m_process;
    QTimer m_timeout,m_freshness;
    QElapsedTimer m_clock,m_requestClock,m_resultClock;
    QString m_worker,m_model;
    QStringList m_prefix;
    QByteArray m_buffer;
    bool m_active=false,m_ready=false,m_pending=false;
    quint64 m_generation=0,m_nextId=0,m_requestId=0,m_requestGeneration=0,m_lastIndex=0,m_lastSession=0;
    bool m_haveFrame=false,m_stereo=false,m_swapped=false,m_file=false;
    bool m_epoch2000=true;
    qint64 m_lastSubmitMs=-1000;
    QList<QImage> m_pendingImages;
    QJsonArray m_pendingSpecs;
    QList<qint64> m_completionTimes;
    Protocol::FrameMetadata m_metadata;
    QVideoFrame m_fileFrame;
    Protocol::FrameMetadata m_fileMetadata;
    QJsonObject m_result;
    VideoView *m_view,*m_rightView;
    QWidget *m_content;
    QLabel *m_heading,*m_hint;
    QDoubleSpinBox *m_confidence;
    QPushButton *m_start,*m_stop,*m_export;
    QComboBox *m_eye,*m_quality;
    QTabBar *m_algorithm;
    QLabel *m_state,*m_metrics;
    QPlainTextEdit *m_details;
};
