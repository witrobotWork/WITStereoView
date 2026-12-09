#pragma once

#include <QtGlobal>

// Both sources must be live and have delivered data within the last second.
bool captureReceptionCurrent(qint64 nowNs,bool devicesLive,qint64 serialReceiveNs,qint64 videoReceiveNs);
#include <QFile>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>

QJsonObject textOnlyVideoDiagnostics(const QJsonObject &diagnostics);

// Writes human-readable issue/recovery notes plus structured events. No image
// payloads or binary files are produced by this logger.
class CaptureIssues {
public:
    bool start(const QString &directory,qint64 startNs,const QJsonObject &context,const QJsonObject &counters);
    void observe(qint64 nowNs,const QJsonObject &counters,const QJsonArray &events,bool receiving);
    void stop(qint64 endNs,const QJsonObject &summary);
    QString error() const {return m_error;}
    quint64 issueCount() const {return m_issues;}
private:
    void write(const QString &kind,const QString &description,qint64 ns,const QJsonObject &detail={},bool issue=false);
    QFile m_markdown,m_events;
    QJsonObject m_previous;
    QSet<QString> m_seen;
    QStringList m_seenOrder;
    QString m_error;
    qint64 m_startNs=0,m_lastIssueNs=0;
    quint64 m_issues=0;
    bool m_receiving=true,m_recovering=false;
};
