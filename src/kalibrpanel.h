#pragma once
#include "kalibrcapture.h"
#include "dshowcapture.h"
#include "serialreceiver.h"
#include "videoview.h"
#include <QWidget>
#include <QComboBox>
#include <QCheckBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QThread>
#include <QTimer>
#include <memory>

class KalibrPanel final : public QWidget {
    Q_OBJECT
public:
    KalibrPanel(Capture *capture,SerialReceiver *serial,QWidget *parent=nullptr);
    ~KalibrPanel() override;
    bool busy() const;
    bool startCapture(const QString &parentDirectory,QString *error=nullptr);
    void stopCapture(const QString &reason={});
    void setSourceProvider(std::function<QJsonObject()> provider) {m_source=std::move(provider);}
    QJsonObject report() const;
signals:
    void message(const QString &text);
    void activityChanged(bool active);
private:
    void poll();
    void process(bool prepare);
    void showQuality(const QJsonObject &quality);
    QJsonObject transport() const;
    Capture *m_capture;
    SerialReceiver *m_serial;
    std::function<QJsonObject()> m_source;
    std::shared_ptr<KalibrCapture> m_recorder;
    QThread *m_job=nullptr;
    QTimer m_poll;
    QComboBox *m_purpose,*m_mapping;
    QCheckBox *m_clock,*m_frameMapping,*m_swap;
    QSpinBox *m_rows,*m_columns;
    QDoubleSpinBox *m_tagSize,*m_gap;
    QLineEdit *m_directory;
    QLabel *m_status,*m_guidance,*m_deviceState;
    QPushButton *m_start,*m_stop,*m_prepare,*m_open,*m_load,*m_confirm;
    QPlainTextEdit *m_qualityText;
    VideoView *m_left,*m_right;
    QWidget *m_options;
    QJsonObject m_quality,m_scope;
    QString m_session;
    bool m_wasRunning=false;
    quint64 m_previewIndex=0;
};
