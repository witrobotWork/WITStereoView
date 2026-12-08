#pragma once
#include "protocols.h"
#include <deque>

namespace Exposure {
// Two independent models, scoped to one camera session and MCU epoch. A stable
// periodic phase is not evidence of which physical image owns that pulse.
class MidpointCalibration {
public:
    void setConditionsConfirmed(bool confirmed);
    void start(int samples=120,double maxSpreadUs=50,qint64 fromHostNs=0);
    void invalidate(const QString &reason);
    void observeSerialEpoch(quint32 epoch);
    void observeFrame(const Protocol::FrameMetadata &frame,bool epoch2000=true);
    QJsonObject consume(QJsonObject comparison);
    QJsonArray corrected(const Protocol::FrameMetadata &frame,bool epoch2000=true) const;
    QJsonObject summary() const;
    static QString stateText(const QString &state);
private:
    struct Channel {
        QString state="not_started",reason;
        std::deque<qint64> offsets;
        qint64 offsetNs=0,spreadNs=0,lastFrameUs=0;
        quint64 captureSession=0,serialEpoch=0,lastIndex=0;
        bool haveScope=false; int outliers=0;
    };
    QJsonObject channelSummary(int channel) const;
    std::array<Channel,2> m_channels;
    bool m_confirmed=false,m_active=false;
    int m_target=120; qint64 m_maxSpreadNs=50000,m_fromHostNs=0;
    quint64 m_generation=0;
};

// Turns a finished recording's calibration model and measured frame phase into a
// machine-readable verdict. A gate that is not met never yields a fixed offset.
QJsonObject calibrationConclusion(const QJsonObject &calibration,const QJsonObject &exposure);
}
