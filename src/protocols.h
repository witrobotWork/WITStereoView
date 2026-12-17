#pragma once
#include <QByteArray>
#include <QByteArrayView>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>
#include <array>

namespace Protocol {
qint64 monotonicNs();
QString utcText(qint64 unixUs);
QString utcNanosecondsText(qint64 unixNs);
quint16 crc16(QByteArrayView bytes);

// CRC-checked mixed stream: legacy IMU, status/edges and VIO A560..64.
class SerialDecoder {
public:
    explicit SerialDecoder(bool formatUtc=true):m_formatUtc(formatUtc) {}
    QVector<QJsonObject> feed(QByteArrayView bytes,qint64 receivedNs=0);
    quint64 badCrc=0,skipped=0,imuMissing=0,edgeMissing=0,duplicates=0,imuDuplicates=0,edgeDuplicates=0;
    quint64 attitudeMissing=0,infoMissing=0,attitudeDuplicates=0,infoDuplicates=0;
    quint64 biasMissing=0,biasDuplicates=0;
    quint64 gpioDiagMissing=0,gpioDiagDuplicates=0;
    quint32 epoch=0;
    qsizetype pendingBytes() const {return m_buffer.size();}
    quint64 faultEvents=0;
    QJsonArray recentFaults() const {return m_faults;}
private:
    bool m_formatUtc=true;
    void resetClock();
    void rememberFault(QJsonObject event);
    quint64 m_streamOffset=0;
    QJsonArray m_faults;
    QByteArray m_lastValidRaw;
    QByteArray m_buffer;
    bool m_haveImu=false,m_haveUptime=false;
    quint16 m_lastSeq=0;
    quint32 m_lastTick=0,m_lastUptime=0;
    quint64 m_tickWrap=0;
    double m_temperatureScale=128.0;
    struct VioStream {
        bool have=false;
        quint16 seq=0;
        quint64 stamp=0;
        std::array<QByteArray,8> recent;
        unsigned next=0;
    };
    std::array<VioStream,4> m_vio;
    VioStream m_gpioDiag;
    QJsonObject m_vioInfo;
    std::array<bool,256> m_haveEdge{};
    std::array<quint16,256> m_edgeSeq{};
    std::array<quint64,256> m_edgeTicks{};
    // Keep a short per-channel history of accepted wire records. A retransmitted
    // edge can arrive after its partner and would otherwise look like a reboot.
    std::array<std::array<QByteArray,8>,2> m_recentEdges;
    std::array<unsigned,2> m_nextRecentEdge{};
};

struct FrameMetadata {
    quint64 localIndex=0;
    quint64 captureSession=0;
    qint64 receivedNs=0,mediaTime100ns=-1;
    bool sequenceValid=false,frameTimeValid=false,referenceOnly=false;
    bool sampleValid=true;
    quint32 sequence=0,ppsSeconds=0,subUs=0;
    qint64 asciiUnixUs=0;
    int app0Count=0;
    QString source,state,sampleValidationError;
    QVector<QByteArray> app0;
    qint64 unixUs(bool epoch2000=true) const;
    QJsonObject json(bool epoch2000=true) const;
    QString previewText(bool epoch2000=true) const;
};
FrameMetadata jpegMetadata(QByteArrayView jpeg);
// A camera glitch can hand us a partial scan that still decodes into bands or
// garbage. Such samples must never reach the preview or an AVI frame.
bool mjpgSampleComplete(QByteArrayView jpeg);
QString mjpgSampleIssue(QByteArrayView jpeg);
// This accepts one actual UVC payload header, not decoded images or a USB URB.
// PTS/SCR remain device-clock ticks; they are never invented as UTC/frame IDs.
QJsonObject uvcHeader(QByteArrayView packet,double clockHz=0);
QJsonObject serialFileReport(const QString &path);
}
