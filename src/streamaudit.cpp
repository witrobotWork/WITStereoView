#include "streamaudit.h"
#include <algorithm>
#include <cmath>

void CaptureExposureCounts::context(quint64 camera,qint64 startedNs,quint64 connection,double expectedFps) {
    if(camera==m_camera&&connection==m_connection)return;
    m_camera=camera;m_connection=connection;m_startNs=startedNs;
    m_baselineNs=0;m_lastNs=0;m_uptime=-1;m_baseline={};m_previous={};m_counts={};
    m_ready=false;m_lateBaseline=false;m_reset=false;
    m_expectedFps=std::isfinite(expectedFps)&&expectedFps>0?expectedFps:0;
    m_initialIncrementSeen={};m_startupExcluded={};m_startupEvidence={};
    if(!camera||!connection)return;
    // Select a real status received before the actual driver Run boundary.
    // Never infer a baseline from the video frame number.
    for(auto it=m_history.rbegin();it!=m_history.rend();++it)
        if(it->connection==connection&&it->value.value("host_mono_ns").toInteger()<=startedNs&&
           startedNs-it->value.value("host_mono_ns").toInteger()<=1000000000LL) {
            const auto status=it->value;
            observe(status,connection);break;
        }
}
void CaptureExposureCounts::observe(const QJsonObject &status,quint64 connection,bool beforeFirstVideo) {
    const qint64 ns=status.value("host_mono_ns").toInteger();
    const auto channels=status.value("channels").toArray();
    if(ns<=0||channels.size()!=2)return;
    std::array<quint32,2> raw{};
    for(int ch=0;ch<2;++ch) {
        const auto value=channels[ch].toObject().value("cycles");
        if(!value.isDouble()||value.toInteger(-1)<0||value.toInteger()>0xffffffffLL)return;
        raw[ch]=quint32(value.toInteger());
    }
    if(m_history.empty()||m_history.back().connection!=connection||
       ns>m_history.back().value.value("host_mono_ns").toInteger())
        m_history.push_back({status,connection});
    while(m_history.size()>256)m_history.pop_front();
    if(!m_camera||connection!=m_connection||ns<=m_lastNs||m_reset)return;
    const auto uptime=status.value("uptime_ms").toInteger(-1);
    if(!m_ready) {
        m_baseline=raw;m_previous=raw;m_baselineNs=ns;m_lastNs=ns;m_uptime=uptime;
        m_ready=true;m_lateBaseline=ns>m_startNs;
        return;
    }
    bool reboot=uptime>=0&&m_uptime>=0&&uptime<m_uptime&&m_uptime-uptime<0x80000000LL;
    for(int ch=0;ch<2;++ch)if(quint32(raw[ch]-m_previous[ch])>=0x80000000U)reboot=true;
    if(reboot){m_reset=true;m_ready=false;return;}
    for(int ch=0;ch<2;++ch) {
        const auto delta=quint32(raw[ch]-m_previous[ch]);
        m_counts[ch]+=delta;
        if(!delta||m_initialIncrementSeen[ch])continue;
        m_initialIncrementSeen[ch]=true;
        const auto channel=channels[ch].toObject();
        const double tickHz=status.value("capture_tick_hz").toDouble();
        const auto period=channel.value("period_ticks").toInteger();
        const auto high=channel.value("high_ticks").toInteger();
        // Only the very first independently observed single increment, before
        // any video callback, can qualify. Never fit an offset to the video or
        // to the other channel, or filter normal/running-stream cycles.
        if(!beforeFirstVideo||ns<m_startNs||delta!=1||!m_expectedFps||
           channel.value("status").toInt()!=2||!channel.value("valid").toBool()||
           !std::isfinite(tickHz)||tickHz<=0||period<=0||high<=0||high>=period)continue;
        const double periodRatio=double(period)*m_expectedFps/tickHz;
        const bool shortCycle=periodRatio<0.25;
        const bool longCycle=periodRatio>4.0;
        if(!shortCycle&&!longCycle)continue;
        m_startupExcluded[ch]=1;
        m_startupEvidence.append(QJsonObject{
            {"channel",ch},{"excluded_cycles",1},{"previous_device_cycles",qint64(m_previous[ch])},
            {"device_cycles",qint64(raw[ch])},{"previous_status_host_mono_ns",m_lastNs},
            {"status_host_mono_ns",ns},{"expected_fps",m_expectedFps},
            {"period_us",double(period)*1e6/tickHz},{"frequency_hz",tickHz/double(period)},
            {"classification",longCycle?"long_startup_cycle":"short_startup_cycle"},
            {"period_to_expected_ratio",periodRatio},
            {"minimum_period_fraction",0.25},{"maximum_period_multiple",4.0},
            {"before_first_video_callback",true},{"original_status",status},
            {"reason","First single counter increment before video; electrical period outside [0.25,4] times configured frame period. Host startup-noise exclusion, not a physical exposure classification."}});
    }
    m_previous=raw;m_lastNs=ns;m_uptime=uptime;
}
QJsonObject CaptureExposureCounts::json() const {
    QJsonArray counts,baseline,unfiltered,excluded;
    for(int ch=0;ch<2;++ch) {
        counts.append(m_ready?QJsonValue(qint64(m_counts[ch]-m_startupExcluded[ch])):QJsonValue());
        unfiltered.append(m_ready?QJsonValue(qint64(m_counts[ch])):QJsonValue());
        excluded.append(qint64(m_startupExcluded[ch]));
        baseline.append(m_baselineNs?QJsonValue(qint64(m_baseline[ch])):QJsonValue());
    }
    return {{"capture_session",qint64(m_camera)},{"serial_connection_id",qint64(m_connection)},
        {"counts",counts},{"baseline_device_cycles",baseline},{"started_host_mono_ns",m_startNs},
        {"baseline_received_host_mono_ns",m_baselineNs},{"last_status_host_mono_ns",m_lastNs},
        {"ready",m_ready},{"baseline_after_stream_start",m_lateBaseline},{"device_counter_reset",m_reset},
        {"unfiltered_counts",unfiltered},{"startup_excluded_cycles",excluded},
        {"startup_exclusion_evidence",m_startupEvidence},
        {"startup_filter_expected_fps",m_expectedFps},{"startup_filter_period_fraction",0.25},
        {"startup_filter_max_period_multiple",4.0},
        {"definition","GD32 complete-cycle increments from a real status baseline, excluding only a documented first single startup cycle outside [0.25,4] configured frame periods before any video callback. Raw device counters and baseline remain unchanged. A late baseline omits earlier cycles."}};
}

void LatestValidFrame::observe(const Protocol::FrameMetadata &frame) {
    if(haveSession&&frame.captureSession<session) return;
    if(!haveSession||frame.captureSession!=session) {
        session=frame.captureSession;haveSession=true;lastIndex=0;available=false;value={};
    }
    if(frame.localIndex<lastIndex) return;
    lastIndex=frame.localIndex;
    if(frame.sampleValid&&frame.frameTimeValid&&!frame.referenceOnly) {value=frame;available=true;}
}
QStringList completeTimestampTexts(const LatestValidFrame &frame,const QJsonArray &cycles,bool epoch2000) {
    QStringList texts{QString(),QString(),QString()};
    if(frame.available) texts[0]=QStringLiteral("视频帧%1\n%2")
        .arg(frame.value.sequenceValid?QStringLiteral(" #%1").arg(frame.value.sequence):QString(),Protocol::utcText(frame.value.unixUs(epoch2000)));
    for(int ch=0;ch<2&&ch<cycles.size();++ch) {
        const auto cycle=cycles[ch].toObject();
        const auto rise=cycle.value("rise_unix_us").toInteger(),fall=cycle.value("fall_unix_us").toInteger(),next=cycle.value("next_rise_unix_us").toInteger();
        if(cycle.isEmpty()||!(rise>0&&rise<fall&&fall<next)||cycle.value("midpoint_utc").toString().isEmpty()) continue;
        const auto pin=ch==0?QStringLiteral("PA15"):QStringLiteral("PB3");
        texts[ch+1]=QStringLiteral("%1 上升 %2\n%1 下降 %3\n%1 中点 %4")
            .arg(pin,cycle.value("rise_utc").toString(),cycle.value("fall_utc").toString(),cycle.value("midpoint_utc").toString());
    }
    return texts;
}

TimestampDisplayRows alignedTimestampRows(const LatestValidFrame &frame,const QJsonObject &imu,const QJsonArray &cycles,bool epoch2000) {
    TimestampDisplayRows rows{};
    if(frame.available)rows[0]={QStringLiteral("视频帧%1").arg(frame.value.sequenceValid?QStringLiteral(" #%1").arg(frame.value.sequence):QString()),
        Protocol::utcNanosecondsText(frame.value.unixUs(epoch2000)*1000)};
    if(imu.value("utc_valid").toBool()&&imu.value("utc_unix_us").toInteger()>0)
        rows[1]={QStringLiteral("IMU #%1").arg(imu.value("seq").toInt()),Protocol::utcNanosecondsText(imu.value("utc_unix_us").toInteger()*1000)};
    for(int ch=0;ch<2&&ch<cycles.size();++ch) {
        const auto c=cycles[ch].toObject();
        const auto rise=c.value("rise_unix_us").toInteger(),fall=c.value("fall_unix_us").toInteger(),next=c.value("next_rise_unix_us").toInteger();
        bool ok=false;const auto midpoint=c.value("midpoint_unix_ns").toString().toLongLong(&ok);
        if(!(rise>0&&rise<fall&&fall<next&&ok&&midpoint>=rise*1000&&midpoint<=fall*1000))continue;
        const auto pin=ch==0?QStringLiteral("PA15"):QStringLiteral("PB3");const int slot=2+ch*3;
        rows[slot]={pin+QStringLiteral(" 上升"),Protocol::utcNanosecondsText(rise*1000)};
        rows[slot+1]={pin+QStringLiteral(" 下降"),Protocol::utcNanosecondsText(fall*1000)};
        rows[slot+2]={pin+QStringLiteral(" 中点"),Protocol::utcNanosecondsText(midpoint)};
    }
    return rows;
}
bool timestampPairCurrent(const QJsonObject &pair,quint64 camera,quint64 connection,quint32 epoch,qint64 nowNs,qint64 maxAgeNs) {
    const auto pa=pair.value("pa15").toObject(),pb=pair.value("pb3").toObject();
    if(pa.isEmpty()||pb.isEmpty()||!camera||!connection||maxAgeNs<0)return false;
    for(const auto &row:{pa,pb}) {
        if(row.value("capture_session").toInteger()!=qint64(camera)||
           row.value("serial_connection_id").toInteger()!=qint64(connection)||
           row.value("serial_epoch").toInteger()!=epoch||
           row.value("frame_host_ns").toInteger()<=0||
           nowNs-row.value("frame_host_ns").toInteger()>maxAgeNs||
           row.value("raw_frame_unix_us").toInteger()<=0)return false;
    }
    for(const auto &field:{"first_receive_index","raw_frame_unix_us","frame_host_ns"})
        if(pa.value(field)!=pb.value(field))return false;
    return true;
}
QJsonObject nearestImuUtc(const std::deque<ImuUtcStamp> &history,qint64 targetUs,quint32 epoch,qint64 toleranceUs) {
    if(targetUs<=0||toleranceUs<0)return {};
    const ImuUtcStamp *best=nullptr;bool before=false,after=false;
    qint64 distance=toleranceUs+1;
    for(const auto &sample:history) {
        if(!sample.valid||sample.epoch!=epoch||sample.utcUs<=0)continue;
        const auto delta=sample.utcUs-targetUs;
        if(qAbs(delta)>toleranceUs)continue;
        before=before||delta<=0;after=after||delta>=0;
        if(qAbs(delta)<distance||(qAbs(delta)==distance&&best&&sample.utcUs<best->utcUs)) {
            best=&sample;distance=qAbs(delta);
        }
    }
    // Do not publish an old nearest sample before the other side has arrived.
    if(!best||!before||!after)return {};
    return {{"seq",best->seq},{"epoch",qint64(epoch)},{"utc_valid",true},{"utc_unix_us",best->utcUs},
        {"host_mono_ns",best->receivedNs},{"simulated",best->simulated},{"delta_us",best->utcUs-targetUs}};
}
void SequenceAudit::observe(bool valid,quint32 seq,quint64 session) {
    ++received;
    if(!valid) {++withoutSequence; return;}
    if(!have||scope!=session) {++unique; have=true; scope=session; last=seq; return;}
    const quint32 delta=seq-last;
    if(!delta) {++duplicates; return;}
    if(delta<0x80000000U) {++unique; missing+=delta-1;}
    else {++backwards; ++unique;}
    last=seq;
}
QJsonObject SequenceAudit::json() const {
    return {{"received",qint64(received)},{"unique_sequence_frames",qint64(unique)},
        {"sequence_span_inferred",qint64(unique+missing)},{"sequence_missing",qint64(missing)},
        {"duplicates",qint64(duplicates)},{"backwards_or_resets",qint64(backwards)},
        {"without_sequence",qint64(withoutSequence)},{"last_sequence",have?QJsonValue(qint64(last)):QJsonValue()},
        {"loss_percent",unique+missing?QJsonValue(100.0*missing/(unique+missing)):QJsonValue()},
        {"source_count_is_inferred",true}};
}
bool VideoFirstStrobe::matches(quint64 camera,quint64 connection,quint32 epoch) const {
    return m_camera==camera&&m_connection==connection&&m_epoch==epoch;
}
void VideoFirstStrobe::context(quint64 camera,quint64 connection,quint32 epoch,qint64 scopeStartNs,bool sharedUtc,bool epoch2000) {
    if(matches(camera,connection,epoch)&&m_sharedUtc==sharedUtc&&m_epoch2000==epoch2000)return;
    if(camera!=m_camera||m_epoch2000!=epoch2000)m_frames.clear();
    if(connection!=m_connection||epoch!=m_epoch)m_recentEdges.clear();
    m_camera=camera;m_connection=connection;m_epoch=epoch;m_scopeStartNs=scopeStartNs;
    m_sharedUtc=sharedUtc;m_epoch2000=epoch2000;
    m_startNs=0;m_startUtc=0;m_parsed=0;m_complete=0;m_queueDrops=0;m_channels={};
    // A video sample may have been polled while the serial thread was still
    // publishing the reset that arrived before it.
    if(m_connection&&scopeStartNs>0)for(const auto &sample:m_frames)countFrame(sample);
}
void VideoFirstStrobe::discardFrameHistoryBefore(qint64 serialReceivedNs) {
    while(!m_frames.empty()&&m_frames.front().ns<serialReceivedNs)m_frames.pop_front();
}
void VideoFirstStrobe::frame(const Protocol::FrameMetadata &sample) {
    if(!m_camera||sample.captureSession!=m_camera||sample.receivedNs<=0)return;
    const auto utc=sample.frameTimeValid&&!sample.referenceOnly?sample.unixUs(m_epoch2000):0;
    const Frame frame{sample.receivedNs,utc,sample.sampleValid};
    if(m_frames.size()==4096)m_frames.pop_front();
    m_frames.push_back(frame);
    if(m_connection)countFrame(frame);
}
void VideoFirstStrobe::countFrame(Frame sample) {
    if(sample.ns<m_scopeStartNs)return;
    if(!ready()) {
        if(!sample.valid)return;
        m_startNs=sample.ns;
        m_startUtc=m_sharedUtc&&sample.utc>0?sample.utc:0;
        for(const auto &edge:m_recentEdges)countWindowEdge(edge);
    }
    ++m_parsed;
    if(sample.valid)++m_complete;
}
bool VideoFirstStrobe::edge(const QJsonObject &sample) {
    const auto ns=sample.value("host_mono_ns").toInteger();
    if(!m_connection||sample.value("receive_source")=="file_replay"||
        !matches(m_camera,quint64(sample.value("serial_connection_id").toInteger()),quint32(sample.value("epoch").toInteger()))||
        ns<=0||ns<m_scopeStartNs)return false;
    // Keep pre-roll from this serial scope, including while the camera is closed.
    while(!m_recentEdges.empty()&&ns-m_recentEdges.front().value("host_mono_ns").toInteger()>2000000000LL)
        m_recentEdges.pop_front();
    if(m_recentEdges.size()==8192){m_recentEdges.pop_front();++m_queueDrops;}
    m_recentEdges.push_back(sample);
    return ready()&&countWindowEdge(sample);
}
bool VideoFirstStrobe::countWindowEdge(const QJsonObject &sample) {
    const auto ns=sample.value("host_mono_ns").toInteger();
    if(ns<(m_startUtc?m_startNs-2000000000LL:m_startNs))return false;
    countEdge(sample);
    return true;
}
void VideoFirstStrobe::issue(const QString &kind,const QJsonObject &sample) {
    if(m_issues.size()==8192)m_issues.removeFirst();
    auto event=sample;
    event["kind"]=kind;event["event_index"]=qint64(++m_eventIndex);
    m_issues.append(event);
}
void VideoFirstStrobe::countEdge(const QJsonObject &sample) {
    const int channel=sample.value("channel").toInt(-1);
    if(channel<0||channel>=int(m_channels.size()))return;
    auto &state=m_channels[channel];
    const bool rising=sample.value("rising").toBool();
    const auto seq=quint16(sample.value("seq").toInt());
    bool haveTicks=false;
    const auto ticks=sample.value("mcu_ticks").toString().toULongLong(&haveTicks);
    const auto ns=sample.value("host_mono_ns").toInteger();
    const auto utc=sample.value("utc_unix_us").toInteger();
    const bool inWindow=m_startUtc?utc>=m_startUtc:ns>=m_startNs;
    if(inWindow) {if(rising)++state.rising;else ++state.falling;}
    const auto report=[&](const char *kind){if(inWindow)issue(QString::fromLatin1(kind),sample);};
    if(sample.value("duplicate").toBool()||(state.have&&seq==state.seq&&ticks==state.ticks&&rising==state.lastRising)) {
        ++state.duplicates;
        report("strobe_duplicate_edge");
        return;
    }
    if(!haveTicks||(state.have&&ticks<=state.ticks)) {
        ++state.invalid;state.pendingRise=false;state.completePulse=false;
        report("strobe_non_increasing_device_time");
        return;
    }
    const bool consecutive=!state.have||quint16(seq-state.seq)==1;
    const bool ordered=consecutive&&(!state.have||rising!=state.lastRising);
    if(!ordered) {
        ++state.invalid;
        report(consecutive?"strobe_wrong_edge_order":"strobe_nonconsecutive_edge");
    }
    if(m_startUtc) {
        const bool comparable=sample.value("utc_valid").toBool()&&utc>0&&
            std::abs(double(utc-m_startUtc)*1000-double(ns-m_startNs))<=2000000000.0;
        const bool follows=ordered&&comparable&&state.lastUtc>0&&utc>state.lastUtc&&
            std::abs(double(utc-state.lastUtc)-double(ticks-state.ticks)/8)<=2;
        if(rising) {
            if(follows&&state.completePulse&&utc>m_startUtc) {
                ++state.pairs;
                if(state.riseUtc<=m_startUtc)state.firstFrameCycle=true;
            }
            state.riseUtc=comparable?utc:0;state.completePulse=false;
        } else state.completePulse=follows&&state.riseUtc>0&&state.lastRising;
        state.lastUtc=comparable?utc:0;
    } else if(ordered&&!rising&&state.pendingRise) ++state.pairs;
    state.have=true;state.lastRising=rising;state.pendingRise=rising;state.seq=seq;state.ticks=ticks;
}
QJsonArray VideoFirstStrobe::takeIssues() {
    QJsonArray out;out.swap(m_issues);return out;
}
QJsonObject VideoFirstStrobe::summary() const {
    QJsonArray channels;
    for(const auto &c:m_channels)channels.append(QJsonObject{{"rising",qint64(c.rising)},{"falling",qint64(c.falling)},
        {"pairs",qint64(c.pairs)},{"duplicates",qint64(c.duplicates)},{"invalid_transitions",qint64(c.invalid)},
        {"first_video_cycle_confirmed",c.firstFrameCycle}});
    return {{"ready",ready()},{"first_complete_video_host_mono_ns",m_startNs},{"capture_session",qint64(m_camera)},
        {"first_complete_video_unix_us",m_startUtc},{"exposure_count_basis",m_startUtc?"shared_device_utc":"host_arrival"},
        {"serial_connection_id",qint64(m_connection)},{"serial_epoch",qint64(m_epoch)},
        {"video_parsed",qint64(m_parsed)},{"video_complete",qint64(m_complete)},{"video_bad",qint64(m_parsed-m_complete)},
        {"strobe_pairs_pa15",qint64(m_channels[0].pairs)},{"strobe_pairs_pb3",qint64(m_channels[1].pairs)},
        {"strobe_frames",qint64(qMin(m_channels[0].pairs,m_channels[1].pairs))},{"channels",channels},
        {"edge_backlog_dropped",qint64(m_queueDrops)}};
}
void CycleAudit::edge(const QJsonObject &r) {
    const int ch=r.value("channel").toInt(-1);
    if(ch<0||ch>1||r.value("receive_source")=="file_replay") return;
    const auto connection=quint64(r.value("serial_connection_id").toInteger());
    const auto epoch=quint32(r.value("epoch").toInteger());
    if(m_haveScope&&(connection!=m_connection||epoch!=m_epoch)) {
        for(auto &matched:m_matched)matched.clear();
        for(auto &channel:m_channels) {
            if(!channel.edges.empty())++channel.invalid;
            channel.edges.clear();channel.latestComplete={};
            for(auto &pending:channel.pending)pending.scopeInvalid=true;
        }
    }
    m_haveScope=true;m_connection=connection;m_epoch=epoch;
    auto &c=m_channels[ch];
    Edge e; e.utc=r.value("utc_unix_us").toInteger(); e.host=r.value("host_mono_ns").toInteger();
    bool ticksOk=false; e.ticks=r.value("mcu_ticks").toString().toULongLong(&ticksOk);
    e.seq=quint16(r.value("seq").toInt()); e.epoch=quint32(r.value("epoch").toInteger());
    e.connection=quint64(r.value("serial_connection_id").toInteger());
    e.uart=quint32(r.value("uart_dropped").toInteger()); e.overruns=quint32(r.value("capture_overruns").toInteger());
    e.rise=r.value("rising").toBool(); e.simulated=r.value("simulated").toBool();
    e.valid=r.value("utc_valid").toBool()&&ticksOk;
    if(e.rise) ++c.rising; else ++c.falling;
    if(!c.edges.empty()) {
        const auto &p=c.edges.back();
        if(e.epoch!=p.epoch||e.connection!=p.connection)
            for(auto &pending:c.pending) pending.scopeInvalid=true;
        if(e.epoch!=p.epoch||e.connection!=p.connection||e.ticks<=p.ticks||quint16(e.seq-p.seq)!=1||
           e.uart!=p.uart||e.overruns!=p.overruns||e.simulated!=p.simulated||e.rise==p.rise||!e.valid||!p.valid) {
            ++c.invalid; c.edges.clear();c.latestComplete={};
        }
    }
    c.edges.push_back(e);
    if(c.edges.size()==3) {
        const auto a=c.edges[0],b=c.edges[1];
        if(a.rise&&!b.rise&&e.rise) {
            if(a.valid&&b.valid&&e.valid&&a.utc<b.utc&&b.utc<e.utc&&
               std::abs(double(b.utc-a.utc)-double(b.ticks-a.ticks)/8.0)<=2&&
               std::abs(double(e.utc-a.utc)-double(e.ticks-a.ticks)/8.0)<=2) {
                c.pending.push_back({a,b,e,++c.complete});
                const qint64 middle=a.utc*1000+(b.utc-a.utc)*500;
                c.latestComplete={{"channel",ch},{"cycle_index",qint64(c.complete)},
                    {"serial_epoch",qint64(a.epoch)},{"serial_connection_id",qint64(a.connection)},
                    {"rise_unix_us",a.utc},{"fall_unix_us",b.utc},{"next_rise_unix_us",e.utc},
                    {"next_rise_host_ns",e.host},{"period_us",double(e.ticks-a.ticks)/8},
                    {"rise_utc",Protocol::utcText(a.utc)},{"fall_utc",Protocol::utcText(b.utc)},
                    {"midpoint_unix_ns",QString::number(middle)},{"midpoint_utc",Protocol::utcNanosecondsText(middle)}};
                if(c.pending.size()>512) {c.pending.pop_front(); ++m_queueDrops;}
            } else {++c.invalid;c.latestComplete={};}
        }
        c.edges.pop_front();
    }
}
void CycleAudit::beginRecordingWindow(qint64 startNs,quint64 cameraSession,quint32 serialEpoch,const CycleAudit &live) {
    *this={};
    m_saveStartNs=startNs;m_saveCameraSession=cameraSession;m_saveSerialEpoch=serialEpoch;
    for(const auto &f:live.m_frames) {
        if(f.session==cameraSession&&f.valid&&f.sampleValid&&f.host<startNs&&startNs-f.host<=3000000000LL)
            m_preSaveFrames.push_back(f);
    }
}
void CycleAudit::frame(const Protocol::FrameMetadata &m,bool epoch2000) {
    const Frame frame{m.unixUs(epoch2000),m.receivedNs,m.localIndex,m.captureSession,m.sequence,
        m.frameTimeValid&&!m.referenceOnly,m.sequenceValid,m.sampleValid,0};
    if(m_saveStartNs) {
        if(frame.session!=m_saveCameraSession)return;
        if(frame.host<m_saveStartNs) {
            if(frame.valid&&frame.sampleValid&&m_saveStartNs-frame.host<=3000000000LL) {
                if(m_preSaveFrames.size()==2048)m_preSaveFrames.pop_front();
                m_preSaveFrames.push_back(frame);
            }
            return;
        }
    }
    ++m_framesReceived;
    m_frames.push_back(frame);
    if(m_frames.size()>2048) {m_frames.pop_front(); ++m_queueDrops;}
}
void CycleAudit::advance(qint64 now,bool finish) {
    for(int ch=0;ch<2;++ch) {
        auto &c=m_channels[ch];
        while(!c.pending.empty()&&(finish||now-c.pending.front().next.host>=2000000000LL)) {
            const auto cycle=c.pending.front(); c.pending.pop_front();
            int count=0,bad=0; const Frame *first=nullptr;QJsonArray receiveIndices;
            for(auto &f:m_frames) if(!cycle.scopeInvalid&&!(f.matched&(1U<<ch))&&f.valid&&f.utc>=cycle.rise.utc&&f.utc<cycle.next.utc&&
                std::abs(double(f.host-cycle.next.host))<3000000000.0) {
                ++count; if(!f.sampleValid) ++bad; if(!first) first=&f; f.matched|=1U<<ch;
                receiveIndices.append(qint64(f.index));
            }
            QString state;
            if(cycle.scopeInvalid) {state="serial_scope_changed"; ++c.unverified;}
            else if(count==0&&cycle.rise.epoch==m_saveSerialEpoch&&std::any_of(m_preSaveFrames.begin(),m_preSaveFrames.end(),[&cycle](const Frame &f){
                return f.utc>=cycle.rise.utc&&f.utc<cycle.next.utc&&std::abs(double(f.host-cycle.next.host))<3000000000.0;
            })) {state="video_before_recording_start"; ++c.boundary;++c.unverified;}
            else if(count==0&&finish&&now-cycle.next.host<2000000000LL) {state="boundary_unsettled"; ++c.boundary;++c.unverified;}
            else if(count==0) {state="no_video_frame"; ++c.zero;}
            else if(count>1) {state="multiple_video_frames"; ++c.multiple;}
            else if(bad) {state="invalid_video_sample"; ++c.badVideo;}
            else if(!first->sequenceValid) {state="single_frame_without_sequence"; ++c.unverified;}
            else {state="one_frame_in_cycle"; ++c.one;}
            const qint64 midpoint=cycle.rise.utc*1000+(cycle.fall.utc-cycle.rise.utc)*500;
            QJsonObject row{{"channel",ch},{"cycle_index",qint64(cycle.id)},{"state",state},
                {"serial_epoch",qint64(cycle.rise.epoch)},{"serial_connection_id",qint64(cycle.rise.connection)},
                {"rise_seq",cycle.rise.seq},{"fall_seq",cycle.fall.seq},{"next_rise_seq",cycle.next.seq},
                {"rise_ticks",QString::number(cycle.rise.ticks)},{"fall_ticks",QString::number(cycle.fall.ticks)},
                {"rise_host_ns",cycle.rise.host},{"fall_host_ns",cycle.fall.host},{"next_rise_host_ns",cycle.next.host},
                {"rise_utc",Protocol::utcText(cycle.rise.utc)},{"fall_utc",Protocol::utcText(cycle.fall.utc)},
                {"rise_unix_us",cycle.rise.utc},{"fall_unix_us",cycle.fall.utc},{"next_rise_unix_us",cycle.next.utc},
                {"next_rise_utc",Protocol::utcText(cycle.next.utc)},{"midpoint_utc",Protocol::utcNanosecondsText(midpoint)},
                {"midpoint_unix_ns",QString::number(midpoint)},{"period_us",double(cycle.next.ticks-cycle.rise.ticks)/8},
                {"high_us",double(cycle.fall.ticks-cycle.rise.ticks)/8},{"received_video_samples",count},{"invalid_video_samples",bad},
                {"receive_indices",receiveIndices},
                {"first_frame_seq",first&&first->sequenceValid?QJsonValue(qint64(first->seq)):QJsonValue()},
                {"first_receive_index",first?QJsonValue(qint64(first->index)):QJsonValue()},
                {"capture_session",first?QJsonValue(qint64(first->session)):QJsonValue()},
                {"raw_frame_utc",first?QJsonValue(Protocol::utcText(first->utc)):QJsonValue()},
                {"raw_frame_unix_us",first?QJsonValue(first->utc):QJsonValue()},
                {"frame_host_ns",first?QJsonValue(first->host):QJsonValue()},
                {"frame_minus_midpoint_us",first?QJsonValue((first->utc-cycle.rise.utc)-(cycle.fall.utc-cycle.rise.utc)/2.0):QJsonValue()},
                {"physical_frame_mapping_verified",false},{"method","original frame UTC in [rise,next-rise); 2s arrival grace; conditional on shared clock"}};
            c.latest=row; m_rows.append(row);
            if(state=="one_frame_in_cycle") {
                m_matched[ch].push_back(row);
                while(m_matched[ch].size()>128)m_matched[ch].pop_front();
            }
            if(m_rows.size()>4096) {m_rows.remove(0,m_rows.size()-4096); ++m_rowDrops;}
        }
    }
    while(!m_frames.empty()&&(finish||now-m_frames.front().host>5000000000LL)) {
        if(m_frames.front().matched!=3) ++m_unmatchedFrames;
        m_frames.pop_front();
    }
}
QVector<QJsonObject> CycleAudit::takeRows() {QVector<QJsonObject> r; r.swap(m_rows); return r;}
QJsonArray CycleAudit::latestCompleteCycles() const {
    QJsonArray result;
    for(const auto &channel:m_channels) result.append(channel.latestComplete);
    return result;
}
QJsonObject CycleAudit::latestSharedFrame() const {
    for(auto a=m_matched[0].rbegin();a!=m_matched[0].rend();++a)
        for(auto b=m_matched[1].rbegin();b!=m_matched[1].rend();++b)
            if(a->value("capture_session")==b->value("capture_session")&&
               a->value("first_receive_index")==b->value("first_receive_index")&&
               a->value("serial_epoch")==b->value("serial_epoch")&&
               a->value("serial_connection_id")==b->value("serial_connection_id")&&
               a->value("raw_frame_unix_us")==b->value("raw_frame_unix_us"))
                return {{"pa15",*a},{"pb3",*b}};
    return {};
}
QJsonObject CycleAudit::sharedFrame(quint64 session,quint64 index) const {
    for(const auto &a:m_matched[0])if(a.value("capture_session").toInteger()==qint64(session)&&a.value("first_receive_index").toInteger()==qint64(index))
        for(const auto &b:m_matched[1])if(b.value("capture_session")==a.value("capture_session")&&b.value("first_receive_index")==a.value("first_receive_index")&&
            b.value("serial_connection_id")==a.value("serial_connection_id")&&b.value("serial_epoch")==a.value("serial_epoch")&&b.value("raw_frame_unix_us")==a.value("raw_frame_unix_us"))
            return {{"pa15",a},{"pb3",b}};
    return {};
}
QJsonObject CycleAudit::summary() const {
    QJsonArray channels;
    for(const auto &c:m_channels) channels.append(QJsonObject{{"rising_edges",qint64(c.rising)},{"falling_edges",qint64(c.falling)},
        {"complete_cycles",qint64(c.complete)},{"invalid_edge_transitions",qint64(c.invalid)},
        {"one_frame_cycles",qint64(c.one)},{"no_frame_cycles",qint64(c.zero)},{"multiple_frame_cycles",qint64(c.multiple)},
        {"bad_video_cycles",qint64(c.badVideo)},{"unverified_cycles",qint64(c.unverified)},{"boundary_cycles",qint64(c.boundary)},
        {"pending_cycles",qint64(c.pending.size())},{"latest",c.latest}});
    return {{"channels",channels},{"received_frames",qint64(m_framesReceived)},
        {"unmatched_frames",qint64(m_unmatchedFrames)},{"queue_drops",qint64(m_queueDrops)},{"row_drops",qint64(m_rowDrops)},
        {"retained_frames",qint64(m_frames.size())},{"arrival_grace_ms",2000},
        {"physical_frame_mapping_verified",false}};
}
