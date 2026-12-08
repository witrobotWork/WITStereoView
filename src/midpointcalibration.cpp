#include "midpointcalibration.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <QStringList>

namespace Exposure {
void MidpointCalibration::setConditionsConfirmed(bool confirmed) {
    if(confirmed!=m_confirmed&&m_active) invalidate(QStringLiteral("曝光起止 / 同源授时条件改变"));
    m_confirmed=confirmed;
}
void MidpointCalibration::start(int samples,double maxSpreadUs,qint64 fromHostNs) {
    m_channels={}; m_target=qBound(8,samples,5000); m_maxSpreadNs=qMax(qint64(500),qRound64(maxSpreadUs*1000));
    m_fromHostNs=fromHostNs; ++m_generation; m_active=m_confirmed;
    for(auto &channel:m_channels) channel.state=m_active?"collecting":"conditions_unconfirmed";
}
void MidpointCalibration::invalidate(const QString &reason) {
    for(auto &channel:m_channels) {channel.state="invalidated"; channel.reason=reason; channel.offsets.clear(); channel.haveScope=false;}
    m_active=false;
}
void MidpointCalibration::observeSerialEpoch(quint32 epoch) {
    for(const auto &channel:m_channels) if(channel.haveScope&&channel.serialEpoch!=epoch) {
        invalidate(QStringLiteral("MCU授时会话变化，请重新标定")); return;
    }
}
void MidpointCalibration::observeFrame(const Protocol::FrameMetadata &frame,bool epoch2000) {
    for(const auto &channel:m_channels) if(channel.haveScope&&
        (channel.captureSession!=frame.captureSession||(frame.frameTimeValid&&frame.localIndex>channel.lastIndex&&frame.unixUs(epoch2000)<channel.lastFrameUs))) {
        invalidate(QStringLiteral("相机会话变化 / 帧时间回退，请重新标定")); return;
    }
}
QJsonObject MidpointCalibration::consume(QJsonObject row) {
    const int ch=row.value("channel").toInt(-1); if(ch<0||ch>1) return row;
    auto &c=m_channels[ch];
    const auto relation=row.value("relation").toString();
    const bool usable=row.contains("exposure_midpoint_unix_ns")&&
        (relation=="inside_high"||relation=="at_rise"||relation=="at_fall"||relation=="after_fall_before_next_rise");
    row["midpoint_available"]=usable;
    row["exposure_interval_confirmed"]=m_confirmed; row["clock_alignment_verified"]=m_confirmed;
    row["calibration_generation"]=qint64(m_generation);
    row["frame_pairing_verified"]=false;
    row["midpoint_definition"]="arithmetic exposure midpoint; independent PA15/PB3 channels, no eye assignment";
    if(relation=="serial_epoch_changed"&&row.value("frame_host_ns").toInteger()>=m_fromHostNs) invalidate(QStringLiteral("MCU重启 / 授时会话变化"));
    if(usable&&m_active&&row.value("frame_host_ns").toInteger()>=m_fromHostNs) {
        const quint64 session=quint64(row.value("capture_session").toInteger());
        const quint64 epoch=quint64(row.value("serial_epoch").toInteger());
        if(c.haveScope&&(c.captureSession!=session||c.serialEpoch!=epoch)) invalidate(QStringLiteral("相机或MCU会话变化，请重新标定"));
        if(m_active) {
            c.haveScope=true; c.captureSession=session; c.serialEpoch=epoch;
            const quint64 index=quint64(row.value("local_receive_index").toInteger());
            const qint64 original=row.value("frame_unix_us").toInteger();
            bool exact=false; const auto offset=row.value("raw_minus_midpoint_ns").toString().toLongLong(&exact);
            if(exact&&index>c.lastIndex&&original>c.lastFrameUs) {
                c.lastIndex=index; c.lastFrameUs=original;
                if(c.state=="ready") {
                    if(qAbs(offset-c.offsetNs)>qMax(qint64(1000),m_maxSpreadNs*3)) {
                        if(++c.outliers>=3) {c.state="invalidated"; c.reason=QStringLiteral("曝光 / 时间偏移已变化，请重新标定");}
                    } else c.outliers=0;
                } else if(c.state=="collecting"||c.state=="unstable") {
                    c.offsets.push_back(offset); while(int(c.offsets.size())>m_target) c.offsets.pop_front();
                    if(int(c.offsets.size())==m_target) {
                        QVector<qint64> sorted(c.offsets.begin(),c.offsets.end()); std::sort(sorted.begin(),sorted.end());
                        const int n=sorted.size();
                        c.offsetNs=sorted[(n-1)/2]+(sorted[n/2]-sorted[(n-1)/2])/2;
                        c.spreadNs=sorted[qRound((n-1)*.95)]-sorted[qRound((n-1)*.05)];
                        c.state=c.spreadNs<=m_maxSpreadNs?"ready":"unstable";
                    }
                }
            }
        }
    }
    row["calibration_state"]=c.state; row["calibration_offset_ns"]=QString::number(c.offsetNs);
    // Suppress a suspect row immediately; three consecutive deviations retire
    // the fixed model. The direct midpoint remains available for this frame.
    if(usable&&m_confirmed&&c.state=="ready"&&c.outliers==0&&c.haveScope&&
        row.value("frame_host_ns").toInteger()>=m_fromHostNs&&
        quint64(row.value("capture_session").toInteger())==c.captureSession&&
        quint64(row.value("serial_epoch").toInteger())==c.serialEpoch) {
        const qint64 rawUs=row.value("frame_unix_us").toInteger();
        if(rawUs>=0&&rawUs<=std::numeric_limits<qint64>::max()/1000) {
            const qint64 correctedNs=rawUs*1000-c.offsetNs;
            const qint64 midpointNs=row.value("exposure_midpoint_unix_ns").toString().toLongLong();
            row["calibrated_frame_unix_ns"]=QString::number(correctedNs);
            row["calibrated_frame_utc"]=Protocol::utcNanosecondsText(correctedNs);
            row["calibration_residual_us"]=(correctedNs-midpointNs)/1000.0;
        }
    }
    return row;
}
QJsonArray MidpointCalibration::corrected(const Protocol::FrameMetadata &frame,bool epoch2000) const {
    QJsonArray rows;
    if(!m_confirmed||!frame.frameTimeValid||frame.referenceOnly||frame.receivedNs<m_fromHostNs) return rows;
    const qint64 raw=frame.unixUs(epoch2000); if(raw<0||raw>std::numeric_limits<qint64>::max()/1000) return rows;
    for(int ch=0;ch<2;++ch) {
        const auto &c=m_channels[ch];
        if(c.state!="ready"||c.outliers||!c.haveScope||c.captureSession!=frame.captureSession) continue;
        const qint64 ns=raw*1000-c.offsetNs;
        rows.append(QJsonObject{{"channel",ch},{"pin",ch==0?"PA15 / STROBE2":"PB3 / STROBE1"},
            {"frame_seq",qint64(frame.sequence)},{"local_receive_index",qint64(frame.localIndex)},
            {"raw_frame_utc",Protocol::utcText(raw)},{"calibrated_frame_unix_ns",QString::number(ns)},
            {"calibrated_frame_utc",Protocol::utcNanosecondsText(ns)},{"offset_ns",QString::number(c.offsetNs)},
            {"state","fixed_offset_estimate"},{"frame_pairing_verified",false},{"calibration_generation",qint64(m_generation)}});
    }
    return rows;
}
QJsonObject MidpointCalibration::channelSummary(int ch) const {
    const auto &c=m_channels[ch];
    return {{"channel",ch},{"pin",ch==0?"PA15 / STROBE2":"PB3 / STROBE1"},{"state",c.state},{"reason",c.reason},
        {"samples",int(c.offsets.size())},{"target_samples",m_target},{"offset_ns",QString::number(c.offsetNs)},
        {"raw_minus_midpoint_us",c.offsetNs/1000.0},{"p95_minus_p05_us",c.spreadNs/1000.0},
        {"capture_session",qint64(c.captureSession)},{"serial_epoch",qint64(c.serialEpoch)}};
}
QJsonObject MidpointCalibration::summary() const {
    return {{"schema",1},{"generation",qint64(m_generation)},{"conditions_confirmed",m_confirmed},
        {"max_p95_minus_p05_us",m_maxSpreadNs/1000.0},{"channels",QJsonArray{channelSummary(0),channelSummary(1)}},
        {"formula","midpoint = rise + (fall-rise)/2; corrected = original - median(original-midpoint)"},
        {"pairing_method","complete exposure cycle containing original frame UTC"},{"frame_pairing_verified",false},
        {"absolute_timing_accuracy_verified",false},{"eye_mapping","PA15/STROBE2 and PB3/STROBE1; not yet assigned to left/right"}};
}
QString MidpointCalibration::stateText(const QString &state) {
    if(state=="ready") return QStringLiteral("已标定");
    if(state=="collecting") return QStringLiteral("采集中");
    if(state=="unstable") return QStringLiteral("偏移不稳定");
    if(state=="invalidated") return QStringLiteral("需重新标定");
    if(state=="conditions_unconfirmed") return QStringLiteral("曝光 / 授时未确认");
    return QStringLiteral("未标定");
}
QJsonObject calibrationConclusion(const QJsonObject &calibration,const QJsonObject &exposure) {
    const auto models=calibration.value("channels").toArray();
    const auto observations=exposure.value("channels").toArray();
    const auto counts=exposure.value("relation_counts").toObject();
    const double threshold=calibration.value("max_p95_minus_p05_us").toDouble(50);
    QJsonArray channels;QStringList lines;
    int evaluated=0,ready=0,unstable=0;
    for(int ch=0;ch<2;++ch) {
        const auto model=ch<models.size()?models[ch].toObject():QJsonObject();
        const auto values=ch<observations.size()?observations[ch].toObject():QJsonObject();
        const auto offsets=values.value("raw_minus_exposure_midpoint").toObject();
        const auto fall=values.value("timestamp_minus_fall").toObject();
        const QString pin=model.value("pin").toString(ch==0?QStringLiteral("PA15 / STROBE2"):QStringLiteral("PB3 / STROBE1"));
        const QString state=model.value("state").toString(QStringLiteral("not_started"));
        const bool haveSpread=offsets.contains("p95_minus_p05_us");
        const double spread=haveSpread?offsets.value("p95_minus_p05_us").toDouble():model.value("p95_minus_p05_us").toDouble();
        const double median=haveSpread?offsets.value("median_us").toDouble():model.value("raw_minus_midpoint_us").toDouble();
        const int samples=offsets.value("samples_in_statistics").toInt();
        const bool meets=haveSpread&&spread<=threshold;
        const bool fixed=state==QStringLiteral("ready");
        QString text;
        if(!haveSpread) text=QStringLiteral("本轮没有可比较的完整曝光周期，无法评估固定偏移。");
        else if(fixed) {++ready;text=QStringLiteral("固定偏移已建立：原始−曝光中点中位 %1 μs，P95−P05 %2 μs ≤ 门限 %3 μs。")
            .arg(median,0,'f',1).arg(spread,0,'f',1).arg(threshold,0,'f',1);}
        else if(meets) text=QStringLiteral("实测 P95−P05 %1 μs 已在 %2 μs 门限内，但模型未就绪（状态：%3，样本 %4）。")
            .arg(spread,0,'f',1).arg(threshold,0,'f',1).arg(MidpointCalibration::stateText(state)).arg(samples);
        else {++unstable;text=QStringLiteral("固定偏移未成立：实测 P95−P05 %1 μs 超过门限 %2 μs（本轮 %3 个比较）。确认该抖动可接受时，把允许 P95−P05 调到不低于 %4 μs 再重新标定。")
            .arg(spread,0,'f',1).arg(threshold,0,'f',1).arg(samples).arg(int(std::ceil(spread)));}
        if(haveSpread) ++evaluated;
        channels.append(QJsonObject{{"channel",ch},{"pin",pin},{"state",state},
            {"samples",model.value("samples").toInt()},{"target_samples",model.value("target_samples").toInt()},
            {"offset_us",median},{"p95_minus_p05_us",spread},{"threshold_us",threshold},
            {"meets_threshold",meets},{"fixed_offset_ready",fixed},{"observations",samples},
            {"frame_minus_fall_median_us",fall.value("median_us").toDouble()},
            {"frame_minus_fall_p95_minus_p05_us",fall.value("p95_minus_p05_us").toDouble()},
            {"conclusion",text}});
        lines<<pin+QStringLiteral("：")+text;
    }
    return {{"schema",1},{"threshold_us",threshold},{"channels",channels},
        {"evaluated_channels",evaluated},{"ready_channels",ready},{"unstable_channels",unstable},
        {"fixed_offset_ready",ready==2&&evaluated==2},
        {"frames_inside_high",counts.value("inside_high").toInteger()},
        {"frames_after_fall_before_next_rise",counts.value("after_fall_before_next_rise").toInteger()},
        {"conclusion",lines.join('\n')},
        {"note",QStringLiteral("相位分布只说明本会话的条件性周期相位；固定偏移未成立时不写校正时间，也不把中位偏移当作已验证的绝对偏差。")}};
}
}
