#include "syncverification.h"
#include <cmath>
#include <QDateTime>
#include <QJsonDocument>

namespace {
QString channelName(int channel) {return channel==0?QStringLiteral("PA15"):channel==1?QStringLiteral("PB3"):QStringLiteral("串口");}
QString observedUtc(qint64 startUtcUs,qint64 startNs,qint64 eventNs) {
    return startUtcUs>0&&eventNs>0?Protocol::utcText(startUtcUs+(eventNs-startNs)/1000):QString();
}
QString cycleProblem(const QString &state) {
    if(state=="no_video_frame")return QStringLiteral("曝光周期内没有收到可用视频帧");
    if(state=="multiple_video_frames")return QStringLiteral("一个曝光周期内收到多帧视频");
    if(state=="invalid_video_sample")return QStringLiteral("曝光周期内的视频样本结构无效");
    if(state=="single_frame_without_sequence")return QStringLiteral("周期内收到一帧视频，设备帧号不可用");
    return QStringLiteral("曝光周期无法核对（%1）").arg(state);
}
}

void SyncVerification::begin(qint64 ns,quint64 session,quint64 connection,quint32 epoch,const QJsonObject &transport) {
    *this={};m_startNs=ns;m_session=session;m_connection=connection;m_epoch=epoch;m_transportStart=transport;m_lastTransport=transport;m_lastTransportNs=ns;
    m_lastEdgeNs={ns,ns};
    m_events=std::make_shared<VerificationEventLog>();
    m_events->startUtcUs=QDateTime::currentMSecsSinceEpoch()*1000-(Protocol::monotonicNs()-ns)/1000;
    if(!m_events->file.open())m_events->error=m_events->file.errorString();
}
void SyncVerification::anomaly(const QString &kind,const QString &source,const QString &message,qint64 hostNs,qint64 utcUs,
    const QJsonObject &evidence,qint64 detectedNs) {
    if(!m_events||!m_events->error.isEmpty()||hostNs<m_startNs)return;
    if(!detectedNs)detectedNs=hostNs;
    const QJsonObject event{{"event_number",m_events->count+1},{"kind",kind},{"source",source},{"message",message},
        {"host_mono_ns",hostNs},{"seconds_since_start",(hostNs-m_startNs)/1e9},
        {"host_utc_estimated",observedUtc(m_events->startUtcUs,m_startNs,hostNs)},
        {"detected_host_mono_ns",detectedNs},{"detected_host_utc_estimated",observedUtc(m_events->startUtcUs,m_startNs,detectedNs)},
        {"device_utc_us",utcUs>0?QJsonValue(utcUs):QJsonValue()},{"device_utc",utcUs>0?QJsonValue(Protocol::utcText(utcUs)):QJsonValue()},
        {"time_basis",utcUs>0?"device_utc":"host_estimated_utc"},{"capture_session",qint64(m_session)},
        {"serial_connection_id",qint64(m_connection)},{"serial_epoch",qint64(m_epoch)},{"evidence",evidence}};
    const auto line=QJsonDocument(event).toJson(QJsonDocument::Compact)+'\n';
    const auto position=m_events->file.pos();
    if(m_events->file.write(line)!=line.size()) {
        m_events->error=m_events->file.errorString();m_events->file.resize(position);
    } else ++m_events->count;
}
void SyncVerification::end(qint64 ns) {if(active())m_endNs=qMax(ns,m_startNs);}
void SyncVerification::interrupt(qint64 ns,const QString &reason) {
    if(!active()&&!settling())return;
    if(active())end(ns);
    anomaly("verification_interrupted",QStringLiteral("验证"),reason,ns,0,
        {{"last_video_host_mono_ns",m_lastVideoNs},{"last_pa15_host_mono_ns",m_lastEdgeNs[0]},
         {"last_pb3_host_mono_ns",m_lastEdgeNs[1]},{"pending_video_frames",qint64(m_coverageFrames.size())}});
    m_interruptReason=reason;m_done=true;m_pending.clear();
}
void SyncVerification::frame(const Protocol::FrameMetadata &f,bool epoch2000) {
    if(!started()||m_done||f.receivedNs<m_startNs||(m_endNs&&f.receivedNs>m_endNs))return;
    if(f.captureSession!=m_session) {interrupt(f.receivedNs,QStringLiteral("采集会话已变化"));return;}
    m_lastVideoNs=qMax(m_lastVideoNs,f.receivedNs);m_observedNs=qMax(m_observedNs,f.receivedNs);
    const auto previous=m_video;
    const auto priorIssues=previous.missing+previous.duplicates+previous.backwards+previous.withoutSequence;
    m_video.observe(f.sequenceValid,f.sequence,f.captureSession);
    const qint64 utc=f.frameTimeValid&&!f.referenceOnly?f.unixUs(epoch2000):0;
    if(!f.sampleValid||utc<=0||
       priorIssues!=m_video.missing+m_video.duplicates+m_video.backwards+m_video.withoutSequence)
        m_lastFaultNs=qMax(m_lastFaultNs,f.receivedNs);
    const auto videoEvent=[&](const char *kind,const QString &message,const QJsonObject &extra={}) {
        auto evidence=f.json(epoch2000);
        for(auto field=extra.begin();field!=extra.end();++field)evidence[field.key()]=field.value();
        anomaly(QString::fromLatin1(kind),QStringLiteral("视频"),message,f.receivedNs,utc,evidence);
    };
    if(!f.sampleValid) {
        ++m_badFrames;videoEvent("video_invalid_sample",QStringLiteral("视频样本结构检查失败 · 接收 #%1").arg(f.localIndex));
    }
    if(!f.sequenceValid)videoEvent("video_sequence_unavailable",QStringLiteral("设备帧号不可用 · 接收 #%1").arg(f.localIndex));
    else if(previous.have) {
        const QJsonObject origin{{"previous_device_frame_seq",qint64(previous.last)},
            {"previous_device_utc",m_previousVideoUtc>0?QJsonValue(Protocol::utcText(m_previousVideoUtc)):QJsonValue()},
            {"previous_host_mono_ns",m_previousVideoHost}};
        if(m_video.missing>previous.missing) {
            const auto missed=m_video.missing-previous.missing;
            auto gap=origin;gap["missing_count"]=qint64(missed);gap["first_missing_sequence"]=qint64(previous.last+1U);gap["last_missing_sequence"]=qint64(f.sequence-1U);
            videoEvent("video_sequence_gap",QStringLiteral("在设备帧 #%1 后发现缺失 %2 帧 · 当前帧 #%3").arg(previous.last).arg(missed).arg(f.sequence),gap);
        } else if(m_video.duplicates>previous.duplicates)
            videoEvent("video_sequence_duplicate",QStringLiteral("设备帧号 #%1 重复").arg(f.sequence),origin);
        else if(m_video.backwards>previous.backwards)
            videoEvent("video_sequence_backwards",QStringLiteral("设备帧号回退或重置 · #%1 到 #%2").arg(previous.last).arg(f.sequence),origin);
    }
    if(f.sequenceValid) {m_previousVideoUtc=utc;m_previousVideoHost=f.receivedNs;}
    if(utc<=0) {
        ++m_badUtc;videoEvent("video_invalid_timestamp",QStringLiteral("视频原始 UTC 无效或只有参考秒 · 接收 #%1").arg(f.localIndex));
    }
    else {
        m_coverageFrames.push_back({f.localIndex,f.receivedNs,utc,f.sequenceValid?QJsonValue(qint64(f.sequence)):QJsonValue()});
        while(m_coverageFrames.size()>1024) {
            const auto &old=m_coverageFrames.front();
            anomaly("coverage_queue_overflow",QStringLiteral("视频"),QStringLiteral("核对等待队列已满，视频接收 #%1 尚未完成核对").arg(old.index),
                old.host,old.utc,{{"receive_index",qint64(old.index)},{"device_frame_seq",old.sequence}},m_observedNs);
            m_coverageFrames.pop_front();++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        }
    }
}
void SyncVerification::videoClockJump(const Protocol::FrameMetadata &f,qint64 previousUtcUs,bool epoch2000) {
    if(!started()||m_done||f.captureSession!=m_session||f.receivedNs<m_startNs||(m_endNs&&f.receivedNs>m_endNs))return;
    auto evidence=f.json(epoch2000);
    const auto utc=f.unixUs(epoch2000),difference=utc-previousUtcUs;
    evidence["previous_device_utc_us"]=previousUtcUs;evidence["previous_device_utc"]=Protocol::utcText(previousUtcUs);
    evidence["clock_difference_us"]=difference;
    anomaly("video_device_clock_jump",QStringLiteral("视频"),QStringLiteral("设备 UTC 跳变 %1 µs · 接收 #%2").arg(difference).arg(f.localIndex),f.receivedNs,utc,evidence);
}
void SyncVerification::edge(const QJsonObject &r) {
    if(!started()||m_done)return;
    const auto host=r.value("host_mono_ns").toInteger();
    const int ch=r.value("channel").toInt(-1);
    if(ch<0||ch>1||host<m_startNs||(m_endNs&&host>m_endNs))return;
    if(r.value("serial_connection_id").toInteger()!=qint64(m_connection)||r.value("epoch").toInteger()!=m_epoch) {
        interrupt(host,QStringLiteral("曝光信号连接或时钟阶段变化"));return;
    }
    const auto utc=r.value("utc_valid").toBool()?r.value("utc_unix_us").toInteger():0;
    if(utc<=0)anomaly("exposure_invalid_timestamp",channelName(ch),QStringLiteral("曝光边沿 UTC 无效 · 序号 %1").arg(r.value("seq").toInt()),host,0,r);
    if(m_signalCurrentlyStalled[ch]) {
        anomaly("exposure_recovered",channelName(ch),QStringLiteral("重新收到曝光边沿 · 序号 %1").arg(r.value("seq").toInt()),host,utc,r);
        m_signalCurrentlyStalled[ch]=false;
    }
    if(r.value("rising").toBool())++m_rising[ch];else ++m_falling[ch];
    m_lastEdgeNs[ch]=qMax(m_lastEdgeNs[ch],host);
    m_observedNs=qMax(m_observedNs,host);
}
void SyncVerification::cycle(const QJsonObject &r) {
    if(!started()||m_done)return;
    const int ch=r.value("channel").toInt(-1);if(ch<0||ch>1)return;
    // Exclude partial periods crossing the explicit start/end boundary.
    if(r.value("rise_host_ns").toInteger()<m_startNs||
       (m_endNs&&r.value("next_rise_host_ns").toInteger()>m_endNs))return;
    if(r.value("serial_connection_id").toInteger()!=qint64(m_connection)||r.value("serial_epoch").toInteger()!=m_epoch) {
        interrupt(r.value("next_rise_host_ns").toInteger(),QStringLiteral("串口连接或设备时钟已变化"));return;
    }
    const auto rise=r.value("rise_unix_us").toInteger(),next=r.value("next_rise_unix_us").toInteger();
    const auto markCycle=[&](const QString &kind,const QString &message) {
        anomaly(kind,channelName(ch),QStringLiteral("周期 #%1 · %2").arg(r.value("cycle_index").toInteger()).arg(message),
            r.value("rise_host_ns").toInteger(),rise,r,qMax(m_observedNs,Protocol::monotonicNs()));
    };
    if(rise<=0||next<=rise) {
        ++m_unverified[ch];m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        markCycle("invalid_exposure_interval",QStringLiteral("曝光周期的时间范围无效"));return;
    }
    if(!m_firstCycleUs[ch])m_firstCycleUs[ch]=rise;
    m_lastCycleEndUs[ch]=qMax(m_lastCycleEndUs[ch],next);
    auto indices=r.value("receive_indices").toArray();
    if(indices.isEmpty()&&!r.value("first_receive_index").isNull())indices.append(r.value("first_receive_index"));
    for(const auto &index:indices)for(auto &frame:m_coverageFrames)
        if(frame.index==quint64(index.toInteger()))frame.channels|=1U<<ch;
    const auto state=r.value("state").toString();
    if(state!="one_frame_in_cycle") {
        m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        markCycle(state,cycleProblem(state));
    }
    if(state=="no_video_frame"){++m_zero[ch];return;}
    if(state=="multiple_video_frames"){++m_multiple[ch];return;}
    if(state=="invalid_video_sample"){++m_bad[ch];return;}
    if(state!="one_frame_in_cycle"){++m_unverified[ch];return;}
    if(r.value("capture_session").toInteger()!=qint64(m_session)) {
        ++m_unverified[ch];m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        markCycle("unexpected_video_session",QStringLiteral("周期包含其他相机会话中的视频样本"));return;
    }
    ++m_one[ch];
    const auto index=quint64(r.value("first_receive_index").toInteger());
    auto &pair=m_pending[index];
    if(!pair[ch].isEmpty()) {
        ++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        markCycle("duplicate_cycle_for_video",QStringLiteral("同一路已有周期关联到此视频样本"));return;
    }
    pair[ch]=r;
    if(!pair[0].isEmpty()&&!pair[1].isEmpty()) {
        bool aOk=false,bOk=false;
        const auto a=pair[0].value("midpoint_unix_ns").toString().toLongLong(&aOk);
        const auto b=pair[1].value("midpoint_unix_ns").toString().toLongLong(&bOk);
        if(!aOk||!bOk||a<=0||b<=0||pair[0].value("raw_frame_unix_us")!=pair[1].value("raw_frame_unix_us")||
           pair[0].value("first_frame_seq")!=pair[1].value("first_frame_seq")) {
            ++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
            anomaly("dual_channel_pair_conflict",QStringLiteral("视频 / PA15 / PB3"),QStringLiteral("接收帧 #%1 的双路曝光证据不一致").arg(index),
                r.value("rise_host_ns").toInteger(),r.value("raw_frame_unix_us").toInteger(),{{"PA15",pair[0]},{"PB3",pair[1]}},Protocol::monotonicNs());
        }
        else {
            m_currentNs=a-b;const auto distance=qAbs(m_currentNs);
            m_maxNs=qMax(m_maxNs,distance);m_absoluteSumNs+=distance;++m_pairCount;
            if(distance>toleranceNs)++m_exceeded;
            m_latestPair={{"pa15",pair[0]},{"pb3",pair[1]}};
            m_lastPairedNs=qMax(m_lastPairedNs,qMin(pair[0].value("next_rise_host_ns").toInteger(),pair[1].value("next_rise_host_ns").toInteger()));
        }
        m_pending.erase(index);
    }
    while(m_pending.size()>256) {
        auto stale=m_pending.begin();
        const auto &evidence=stale->second[0].isEmpty()?stale->second[1]:stale->second[0];
        anomaly("dual_channel_queue_overflow",QStringLiteral("双路核对"),QStringLiteral("等待双路配对的队列已满 · 接收 #%1").arg(stale->first),
            evidence.value("rise_host_ns").toInteger(),evidence.value("raw_frame_unix_us").toInteger(),evidence,Protocol::monotonicNs());
        m_pending.erase(stale);++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
    }
}
void SyncVerification::transport(const QJsonObject &current,qint64 hostNs) {
    if(!started()||m_done||m_endNs)return;
    if(!hostNs)hostNs=qMax(m_observedNs,m_startNs);
    m_observedNs=qMax(m_observedNs,hostNs);
    for(auto it=current.begin();it!=current.end();++it)
        if(it.value().isDouble()&&!m_transportStart.value(it.key()).isDouble())m_transportStart[it.key()]=it.value();
    for(auto it=m_transportStart.begin();it!=m_transportStart.end();++it) {
        const auto raw=current.value(it.key());
        if(!raw.isDouble())continue;
        const auto before=m_lastTransport.value(it.key());
        if(before.isDouble()&&raw.toInteger()<before.toInteger())
            anomaly("transport_counter_reset",QStringLiteral("链路诊断"),QStringLiteral("发现 %1 计数回退").arg(it.key()),hostNs,0,
                {{"counter",it.key()},{"previous",before},{"current",raw},{"last_counter_sample_host_ns",m_lastTransportNs}});
        m_lastTransport[it.key()]=raw;
        const auto delta=raw.toInteger()-it.value().toInteger();
        const auto previous=m_transportDelta.value(it.key()).toInteger();
        if(before.isDouble()&&raw.toInteger()>before.toInteger())
            anomaly("transport_counter_changed",QStringLiteral("链路诊断"),QStringLiteral("发现 %1 增加 %2").arg(it.key()).arg(raw.toInteger()-before.toInteger()),
                hostNs,0,{{"counter",it.key()},{"previous",before},{"current",raw},{"segment_after",delta},
                    {"last_counter_sample_host_ns",m_lastTransportNs}});
        if(delta<0) {
            ++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
            continue;
        }
        if(delta>previous)m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        m_transportDelta[it.key()]=qMax(previous,delta);
    }
    m_lastTransportNs=hostNs;
}
void SyncVerification::faults(const QJsonArray &decoderFaults,const QJsonArray &driverFaults) {
    if(!started())return;
    const auto append=[&](QJsonObject event,bool driver) {
        const auto host=event.value("host_mono_ns").toInteger();
        if(host<m_startNs||(m_endNs&&host>m_endNs))return;
        const auto key=QStringLiteral("%1:%2:%3:%4").arg(driver?1:0).arg(host)
            .arg(event.value("event_index").toInteger()).arg(event.value("flags").toInteger());
        if(m_faultKeys.contains(key))return;
        m_faultKeys.insert(key);m_faultKeyOrder.append(key);
        event["seconds_since_start"]=(host-m_startNs)/1e9;
        if(driver)event["kind"]="driver_error";
        if(event.value("kind")=="sequence_gap") {
            event["missing_first_seq"]=(event.value("sequence_previous").toInt()+1)&65535;
            event["missing_last_seq"]=(event.value("seq").toInt()-1)&65535;
        }
        const auto kind=event.value("kind").toString();
        const auto source=driver?QStringLiteral("Windows 串口驱动"):event.value("record_kind")=="edge"?channelName(event.value("channel").toInt(-1)):
            event.value("record_kind")=="imu"?QStringLiteral("IMU"):QStringLiteral("串口解码");
        QString message;
        if(kind=="sequence_gap")message=QStringLiteral("缺少 %1 条报文 · 序号 %2 至 %3 · 当前序号 %4")
            .arg(event.value("sequence_gap").toInt()).arg(event.value("missing_first_seq").toInt()).arg(event.value("missing_last_seq").toInt()).arg(event.value("seq").toInt());
        else if(driver)message=QStringLiteral("串口驱动错误 · 标志 0x%1").arg(QString::number(event.value("flags").toInteger(),16));
        else if(kind=="crc_candidate_failed")message=QStringLiteral("收到的串口候选报文 CRC 校验失败 · 字节偏移 %1").arg(event.value("stream_offset").toInteger());
        else message=kind;
        anomaly(kind,source,message,host,event.value("utc_valid").toBool()?event.value("utc_unix_us").toInteger():0,event);
        m_faultHistory.append(event);
        while(m_faultHistory.size()>256) {m_faultHistory.removeFirst();m_faultKeys.remove(m_faultKeyOrder.takeFirst());++m_historyDropped;}
    };
    for(const auto &event:decoderFaults)append(event.toObject(),false);
    for(const auto &event:driverFaults)append(event.toObject(),true);
}
void SyncVerification::strobeFaults(const QJsonArray &events) {
    for(const auto &value:events) {
        const auto event=value.toObject();const auto host=event.value("host_mono_ns").toInteger();
        if(!started()||host<m_startNs||(m_endNs&&host>m_endNs)||
            event.value("serial_connection_id").toInteger()!=qint64(m_connection)||event.value("epoch").toInteger()!=m_epoch)continue;
        const auto kind=event.value("kind").toString();
        const auto description=kind=="strobe_duplicate_edge"?QStringLiteral("重复曝光边沿"):
            kind=="strobe_wrong_edge_order"?QStringLiteral("曝光边沿方向异常"):
            kind=="strobe_nonconsecutive_edge"?QStringLiteral("曝光边沿序号不连续"):
            kind=="strobe_utc_discontinuity"?QStringLiteral("曝光 UTC 间隔与 MCU 计时不一致"):QStringLiteral("曝光边沿设备时间未递增");
        anomaly(kind,channelName(event.value("channel").toInt(-1)),QStringLiteral("%1 · 序号 %2").arg(description).arg(event.value("seq").toInt()),
            host,event.value("utc_valid").toBool()?event.value("utc_unix_us").toInteger():0,event);
    }
}
void SyncVerification::advance(qint64 ns) {
    if(!started()||m_done)return;
    m_observedNs=qMax(m_observedNs,ns);
    if(active())for(int ch=0;ch<2;++ch)
        if(ns-m_lastEdgeNs[ch]>m_exposureTimeoutNs[ch]) {
            m_lastFaultNs=qMax(m_lastFaultNs,ns);
            m_signalTimeout[ch]=true;
            if(!m_signalCurrentlyStalled[ch]) {
                m_signalCurrentlyStalled[ch]=true;
                anomaly("exposure_stream_timeout",channelName(ch),QStringLiteral("曝光边沿超过 %1 ms 未更新").arg(m_exposureTimeoutNs[ch]/1000000),
                    ns,0,{{"last_edge_host_mono_ns",m_lastEdgeNs[ch]},{"timeout_ns",m_exposureTimeoutNs[ch]}});
            }
        }
    const bool finishing=settling()&&ns-m_endNs>=2200000000LL;
    const auto first=qMax(m_firstCycleUs[0],m_firstCycleUs[1]),last=qMin(m_lastCycleEndUs[0],m_lastCycleEndUs[1]);
    for(auto it=m_coverageFrames.begin();it!=m_coverageFrames.end();) {
        if(!finishing&&ns-it->host<2200000000LL){++it;continue;}
        const bool range=m_firstCycleUs[0]&&m_firstCycleUs[1]&&last>first;
        const auto frameEvent=[&](const char *kind,const QString &message,const QJsonArray &missing) {
            anomaly(QString::fromLatin1(kind),QStringLiteral("视频 / 曝光"),QStringLiteral("接收帧 #%1 · %2").arg(it->index).arg(message),
                it->host,it->utc,{{"receive_index",qint64(it->index)},{"device_frame_seq",it->sequence},{"missing_channels",missing},
                    {"first_covered_utc_us",first},{"last_covered_utc_us_exclusive",last}},ns);
        };
        if(range&&it->utc>=first&&it->utc<last) {
            ++m_evaluated;
            if(it->channels==3)++m_covered;
            else {
                ++m_orphanVideo;m_lastFaultNs=qMax(m_lastFaultNs,ns);
                QJsonArray missing;QStringList sources;
                for(int ch=0;ch<2;++ch)if(!(it->channels&(1U<<ch))) {++m_orphanByChannel[ch];missing.append(channelName(ch));sources.append(channelName(ch));}
                frameEvent("video_without_exposure",QStringLiteral("缺少 %1 完整曝光记录，无法完成双路核对").arg(sources.join(" / ")),missing);
            }
            it=m_coverageFrames.erase(it);
        } else if(finishing&&!range) {
            ++m_unverifiableVideo;
            frameEvent("video_coverage_unavailable",QStringLiteral("本段缺少可共同覆盖的曝光周期，无法核对此帧"),{});
            it=m_coverageFrames.erase(it);
        }
        else if(finishing||(range&&it->utc<first)) {++m_boundaryFrames;it=m_coverageFrames.erase(it);}
        else ++it;
    }
    if(finishing){m_done=true;m_pending.clear();}
}
QJsonObject SyncVerification::summary(qint64 now) const {
    const bool fresh=active()&&m_lastVideoNs>0&&now-m_lastVideoNs<=1000000000LL&&
        now-m_lastEdgeNs[0]<=m_exposureTimeoutNs[0]&&now-m_lastEdgeNs[1]<=m_exposureTimeoutNs[1];
    const bool liveNormal=fresh&&m_lastPairedNs>m_lastFaultNs&&now-m_lastPairedNs<=3000000000LL&&
        (!m_lastFaultNs||now-m_lastFaultNs>=2500000000LL);
    const bool videoIssue=m_badFrames||m_badUtc||m_video.missing||m_video.duplicates||m_video.backwards||m_video.withoutSequence;
    const auto timelineError=m_events?m_events->error:QString();
    const auto startUtcUs=m_events?m_events->startUtcUs:0;
    bool signalIssue=m_signalTimeout[0]||m_signalTimeout[1],linkIssue=m_pairErrors>0||m_unverifiableVideo>0||!timelineError.isEmpty(),correspondenceIssue=m_orphanVideo>0;
    for(auto it=m_transportDelta.begin();it!=m_transportDelta.end();++it)if(it.value().toInteger()>0&&!it.key().startsWith("serial_imu")) {
        if(it.key().startsWith("invalid_edges")||it.key().startsWith("uart_dropped")||it.key().startsWith("capture_overruns")||
            it.key().startsWith("serial_edge")||it.key().startsWith("capture_same_level"))signalIssue=true;
        else linkIssue=true;
    }
    QJsonArray channels;
    for(int ch=0;ch<2;++ch) {
        channels.append(QJsonObject{{"one_frame",qint64(m_one[ch])},{"no_frame",qint64(m_zero[ch])},
            {"multiple_frames",qint64(m_multiple[ch])},{"bad_frame",qint64(m_bad[ch])},{"unverified",qint64(m_unverified[ch])},
            {"rising_edges",qint64(m_rising[ch])},{"falling_edges",qint64(m_falling[ch])},{"signal_timeout",m_signalTimeout[ch]},
            {"video_without_exposure",qint64(m_orphanByChannel[ch])}});
        correspondenceIssue=correspondenceIssue||m_zero[ch]||m_multiple[ch]||m_bad[ch];
        linkIssue=linkIssue||m_unverified[ch];
    }
    const bool dataError=videoIssue||signalIssue||correspondenceIssue||linkIssue||!m_interruptReason.isEmpty();
    const QString state=!started()?"idle":!m_interruptReason.isEmpty()?"interrupted":settling()?"settling":
        videoIssue?"video_error":signalIssue?"exposure_error":correspondenceIssue?"correspondence_error":linkIssue?"link_error":
        (!m_pairCount||!m_evaluated)?"waiting":"pass";
    return {{"schema",3},{"state",state},{"active",active()},{"completed",m_done},{"started_host_ns",m_startNs},
        {"ended_host_ns",m_endNs},{"elapsed_seconds",started()?qMax(0LL,(m_endNs?m_endNs:now)-m_startNs)/1e9:0},
        {"started_host_utc",observedUtc(startUtcUs,m_startNs,m_startNs)},{"ended_host_utc",observedUtc(startUtcUs,m_startNs,m_endNs)},
        {"timeline_event_count",m_events?m_events->count:0},{"timeline_capture_error",timelineError},
        {"capture_session",qint64(m_session)},{"serial_connection_id",qint64(m_connection)},{"serial_epoch",qint64(m_epoch)},
        {"exposure_skew_reference_us",500},{"comparison","Exactly one complete video frame per exposure cycle on both channels; every settled interior video frame has both exposures; frame and edge continuity; shared device UTC"},
        {"exposure_skew_controls_verdict",false},{"physical_exposure_event_mapping_verified",false},
        {"compensation_applied",false},{"shared_clock_and_exposure_signals_confirmed",true},
        {"paired_frames",qint64(m_pairCount)},{"exposure_skew_over_reference_frames",qint64(m_exceeded)},
        {"evaluated_video_frames",qint64(m_evaluated)},{"covered_video_frames",qint64(m_covered)},
        {"video_without_exposure",qint64(m_orphanVideo)},{"boundary_video_frames",qint64(m_boundaryFrames)},
        {"exposure_record_gap_interpretation","No complete received exposure cycle available for association; not proof of absent physical exposure or missing video"},
        {"unverifiable_video_frames",qint64(m_unverifiableVideo)},
        {"pending_video_frames",qint64(m_coverageFrames.size())},{"video_issue",videoIssue},{"exposure_issue",signalIssue},
        {"correspondence_issue",correspondenceIssue},{"link_issue",linkIssue},
        {"exposure_skew_signed_us",m_pairCount?QJsonValue(m_currentNs/1000.0):QJsonValue()},
        {"exposure_skew_mean_absolute_us",m_pairCount?QJsonValue(double(m_absoluteSumNs/m_pairCount/1000)):QJsonValue()},
        {"exposure_skew_max_absolute_us",m_pairCount?QJsonValue(m_maxNs/1000.0):QJsonValue()},
        {"video",m_video.json()},{"bad_video_frames",qint64(m_badFrames)},{"invalid_video_utc",qint64(m_badUtc)},
        {"channels",channels},{"transport_delta",m_transportDelta},{"pair_errors",qint64(m_pairErrors)},
        {"data_error",dataError},{"interrupt_reason",m_interruptReason},{"latest_pair",m_latestPair},
        {"live_reception",QJsonObject{{"normal",liveNormal},{"fresh",fresh},{"last_fault_host_ns",m_lastFaultNs},
            {"last_good_pair_host_ns",m_lastPairedNs},{"recovery_holdoff_ms",2500},
            {"historical_errors_preserved",dataError}}},
        {"fault_history",m_faultHistory},{"fault_history_dropped",qint64(m_historyDropped)}};
}
