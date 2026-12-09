#include "syncverification.h"
#include <cmath>
#include <algorithm>
#include <QJsonDocument>
#include <QSaveFile>

bool writeSyncVerificationReport(const QString &path,const QJsonObject &report,QString *error) {
    const auto bytes=QJsonDocument(report).toJson();
    const auto save=[&](const QString &name,const QByteArray &data) {
        QSaveFile file(name);
        if(file.open(QIODevice::WriteOnly)&&file.write(data)==data.size()&&file.commit())return true;
        if(error)*error=name+": "+file.errorString();
        return false;
    };
    if(!save(path,bytes))return false;
    const auto pair=report.value("latest_pair").toObject();
    QString rows,channelRows;
    for(int ch=0;ch<2;++ch) {
        const auto pin=ch==0?QStringLiteral("PA15"):QStringLiteral("PB3");
        const auto cycle=pair.value(ch==0?"pa15":"pb3").toObject();
        rows+=QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td></tr>")
            .arg(pin,cycle.value("rise_utc").toString().toHtmlEscaped(),cycle.value("fall_utc").toString().toHtmlEscaped(),cycle.value("midpoint_utc").toString().toHtmlEscaped())
            .arg(cycle.value("frame_minus_midpoint_us").toDouble(),0,'f',3);
        const auto c=report.value("channels").toArray()[ch].toObject();
        channelRows+=QStringLiteral("<tr><td>%1</td><td>%2 / %3</td><td>%4</td><td>%5</td><td>%6</td><td>%7</td><td>%8</td><td>%9</td></tr>")
            .arg(pin).arg(c.value("rising_edges").toInteger()).arg(c.value("falling_edges").toInteger()).arg(c.value("one_frame").toInteger())
            .arg(c.value("no_frame").toInteger()).arg(c.value("multiple_frames").toInteger()).arg(c.value("video_without_exposure").toInteger())
            .arg(c.value("signal_timeout").toBool()?QStringLiteral("停更"):QStringLiteral("未检测到停更")).arg(c.value("boundary_excluded_cycles").toInteger());
    }
    const auto video=report.value("video").toObject();
    auto html=QStringLiteral("<!doctype html><html lang='zh-CN'><meta charset='utf-8'><title>视频帧与曝光周期对应验证</title><style>body{font:16px sans-serif;max-width:1200px;margin:40px auto;color:#27364a}td,th{border:1px solid #ddd;padding:8px}table{border-collapse:collapse}pre{white-space:pre-wrap;font:14px monospace;background:#f5f7fa;padding:20px}</style><h1>视频帧与曝光周期对应验证</h1><h2>%1</h2><p>验证时长：%2 秒；收到视频%3帧；缺帧%4；重复%5；坏帧%6。</p><p>已结算覆盖%7帧；曝光接收记录不足、无法核对%8帧；首尾边界%9帧；待结算%10帧。</p><table><tr><th>通道</th><th>上升/下降沿次数</th><th>一帧周期</th><th>曝光无视频</th><th>多视频周期</th><th>曝光接收记录不足</th><th>信号状态</th><th>窗口外视频周期（已排除）</th></tr>%11</table><h3>最近对应的视频帧 #%12 · 原始UTC %13</h3><table><tr><th>通道</th><th>上升沿</th><th>下降沿</th><th>曝光中点</th><th>视频减中点µs</th></tr>%14</table><p>按已确认的同源原始设备UTC核对[上升,下次上升)内的视频帧，预留约2秒结算时间。两路曝光中点差仅作参考，不决定视频是否丢帧或是否对应。固定时间偏移未被扣除；原始视频时间标记与物理曝光事件的映射尚未单独验证。首尾不完整周期单列。</p><details><summary>完整核对结果（JSON）</summary><pre>%15</pre></details></html>")
        .arg(report.value("verification_conclusion").toString().toHtmlEscaped()).arg(report.value("elapsed_seconds").toDouble(),0,'f',3)
        .arg(video.value("received").toInteger()).arg(video.value("sequence_missing").toInteger()).arg(video.value("duplicates").toInteger())
        .arg(report.value("bad_video_frames").toInteger()).arg(report.value("covered_video_frames").toInteger()).arg(report.value("video_without_exposure").toInteger())
        .arg(report.value("boundary_video_frames").toInteger()).arg(report.value("pending_video_frames").toInteger()).arg(channelRows)
        .arg(pair.value("pa15").toObject().value("first_frame_seq").toInteger()).arg(pair.value("pa15").toObject().value("raw_frame_utc").toString().toHtmlEscaped())
        .arg(rows,QString::fromUtf8(bytes).toHtmlEscaped()).toUtf8();
    const auto snapshots=report.value("frame_counter_snapshots").toObject();
    QString counterRows;
    const auto show=[](const QJsonValue &v) {return v.isDouble()?QString::number(v.toInteger()):QStringLiteral("—");};
    for(const auto &key:{QStringLiteral("start"),QStringLiteral("end")}) {
        const auto r=snapshots.value(key).toObject();
        counterRows+=QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td></tr>")
            .arg(key=="start"?QStringLiteral("验证开始读数"):QStringLiteral("验证结束前最后有效读数"),
                show(r.value("video_sequence")),show(r.value("pc_received_frames")),
                show(r.value("pa15_exposure_frames")),show(r.value("pb3_exposure_frames")));
    }
    const auto interval=report.value("verification_interval_counts").toObject();
    counterRows+=QStringLiteral("<tr class='interval-increment'><th>验证期间增量（结束−开始）</th><td>%1（序号推进）</td><td>%2</td><td>%3</td><td>%4</td></tr>")
        .arg(show(interval.value("video_sequence_advance")),show(interval.value("pc_counter_increment")),
             show(interval.value("pa15_device_cycle_increment")),show(interval.value("pb3_device_cycle_increment")));
    const bool captureScope=snapshots.value("end").toObject().contains("capture_exposure_baseline")||
        snapshots.value("start").toObject().contains("capture_exposure_baseline");
    const auto countScope=captureScope?QStringLiteral("本次开流累计"):QStringLiteral("设备累计");
    const auto counterTable=QStringLiteral("<h2>四项计数快照</h2><table id='frame-counter-snapshots'><tr><th>采样位置</th><th>组合视频流帧序列号</th><th>PC实际接收视频帧数（本次开流累计）</th><th>PA15曝光帧数（%2）</th><th>PB3曝光帧数（%2）</th></tr>%1</table><p>开始/结束行为累计快照，增量行为结束减开始。PC累计包含坏帧、重复及无帧号样本；曝光值取最新可用GD32状态包，可能比视频旧。本次开流曝光是设备完整周期计数相对实际状态基准的增量，断开相机后清空；原始设备计数没有复位。结束后冻结，—表示无有效读数，0有效。</p>").arg(counterRows,countScope);
    QString baselineTable;
    if(captureScope) {
        QString baselineRows;
        for(const auto &key:{QStringLiteral("start"),QStringLiteral("end")}) {
            const auto r=snapshots.value(key).toObject(),baseline=r.value("capture_exposure_baseline").toObject();
            const auto values=baseline.value("baseline_device_cycles").toArray();
            const auto coverage=baseline.value("device_counter_reset").toBool()?QStringLiteral("设备计数复位，本次增量无效"):
                baseline.value("baseline_after_stream_start").toBool()?QStringLiteral("基准晚于开流，之前曝光未覆盖"):
                baseline.value("ready").toBool()?QStringLiteral("开流前状态基准，非精确曝光边界"):QStringLiteral("基准未就绪");
            baselineRows+=QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td><td>%6</td></tr>")
                .arg(key,show(r.value("pa15_device_cycles")),show(r.value("pb3_device_cycles")),
                    show(values[0]),show(values[1]),coverage);
        }
        baselineTable=QStringLiteral("<h3>GD32原始累计与开流基准</h3><table id='exposure-baselines'><tr><th>快照</th><th>PA15原始累计</th><th>PB3原始累计</th><th>PA15基准</th><th>PB3基准</th><th>覆盖情况</th></tr>%1</table><p>基准由独立GD32状态包提供，不使用视频序号反算；不会强制两路相等。开流、基准及状态包接收时刻保存在JSON中。状态基准仍含传输延迟，计数差不能代替逐帧配对。</p>").arg(baselineRows);
        QString excludedRows;
        for(const auto &key:{QStringLiteral("start"),QStringLiteral("end")}) {
            const auto baseline=snapshots.value(key).toObject().value("capture_exposure_baseline").toObject();
            for(const auto &value:baseline.value("startup_exclusion_evidence").toArray()) {
                const auto event=value.toObject();
                excludedRows+=QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td></tr>")
                    .arg(key,event.value("channel").toInt()==0?QStringLiteral("PA15"):QStringLiteral("PB3"),
                        show(event.value("excluded_cycles")),
                        QString::number(event.value("period_us").toDouble(),'f',3),
                        QString::number(event.value("expected_fps").toDouble(),'f',2));
            }
        }
        if(!excludedRows.isEmpty())
            baselineTable+=QStringLiteral("<p>本次开流曝光累计已剔除有状态记录支持的初次启动短周期；GD32原始累计及验证期间设备增量保留原值。</p><table id='startup-cycle-exclusions'><tr><th>快照</th><th>通道</th><th>剔除周期</th><th>周期 µs</th><th>设置 FPS</th></tr>%1</table><p>仅在首个视频回调之前、该路首次观察到单个周期增量且周期短于设置帧周期的1/4时剔除一次；不是固定减1。未过滤累计、排除数和原始状态保存在JSON。PC收包时间不是物理曝光边界；该处理是启动噪声排除规则，不是物理曝光鉴定。</p>").arg(excludedRows);
    }
    const auto first=interval.value("first_received_frame").toObject(),last=interval.value("last_received_frame").toObject();
    const auto segment=QStringLiteral("<h2 id='verification-received-count'>验证期间实际收到视频：%1 帧</h2><p>本段首末接收帧序号：#%2 → #%3；接收索引：%4 → %5。实际接收量逐条统计本段PC接收记录，包含坏帧、重复及无帧号样本，首末帧均计入，不按序号差推算。窗口外视频周期单列，不计入本段成功配对。曝光累计增量受状态包采样时间影响。</p>")
        .arg(show(interval.value("pc_received_frames")),show(first.value("sequence")),show(last.value("sequence")),
             show(first.value("receive_index")),show(last.value("receive_index")));
    html.replace(QStringLiteral("<h1>视频帧与曝光周期对应验证</h1>").toUtf8(),
        QStringLiteral("<h1>视频帧与曝光周期对应验证</h1>").toUtf8()+counterTable.toUtf8()+baselineTable.toUtf8()+segment.toUtf8());
    return save(path.endsWith(".json",Qt::CaseInsensitive)?path.left(path.size()-5)+".html":path+".html",html);
}

void SyncVerification::begin(qint64 ns,quint64 session,quint64 connection,quint32 epoch,const QJsonObject &transport) {
    *this={};m_startNs=ns;m_session=session;m_connection=connection;m_epoch=epoch;m_transportStart=transport;
    m_lastEdgeNs={ns,ns};
}
void SyncVerification::counterReadout(const QJsonObject &r) {
    if(!active())return;
    const auto ns=r.value("observed_host_mono_ns").toInteger();
    if(ns<m_startNs||ns<m_counterLatest.value("observed_host_mono_ns").toInteger()||
       r.value("capture_session").toInteger(-1)!=qint64(m_session)||
       r.value("serial_connection_id").toInteger(-1)!=qint64(m_connection)||
       r.value("serial_epoch").toInteger(-1)!=m_epoch)return;
    if(m_counterStart.isEmpty())m_counterStart=r;
    m_counterLatest=r;
}
void SyncVerification::end(qint64 ns) {
    if(active()) {m_endNs=qMax(ns,m_startNs);m_counterEnd=m_counterLatest;}
}
void SyncVerification::interrupt(qint64 ns,const QString &reason) {
    if(!active()&&!settling())return;
    if(active())end(ns);
    m_interruptReason=reason;m_done=true;m_pending.clear();
}
void SyncVerification::frame(const Protocol::FrameMetadata &f,bool epoch2000) {
    if(!started()||m_done||f.receivedNs<m_startNs||(m_endNs&&f.receivedNs>m_endNs))return;
    if(f.captureSession!=m_session) {interrupt(f.receivedNs,QStringLiteral("采集会话已变化"));return;}
    const QJsonObject accepted{{"receive_index",qint64(f.localIndex)},
        {"sequence",f.sequenceValid?QJsonValue(qint64(f.sequence)):QJsonValue()},{"host_mono_ns",f.receivedNs}};
    if(m_firstVideo.isEmpty())m_firstVideo=accepted;
    m_lastVideo=accepted;
    m_lastVideoNs=qMax(m_lastVideoNs,f.receivedNs);m_observedNs=qMax(m_observedNs,f.receivedNs);
    const auto priorIssues=m_video.missing+m_video.duplicates+m_video.backwards+m_video.withoutSequence;
    m_video.observe(f.sequenceValid,f.sequence,f.captureSession);
    if(!f.sampleValid||!f.frameTimeValid||f.referenceOnly||f.unixUs(epoch2000)<=0||
       priorIssues!=m_video.missing+m_video.duplicates+m_video.backwards+m_video.withoutSequence)
        m_lastFaultNs=qMax(m_lastFaultNs,f.receivedNs);
    if(!f.sampleValid)++m_badFrames;
    if(!f.frameTimeValid||f.referenceOnly||f.unixUs(epoch2000)<=0)++m_badUtc;
    else {
        m_coverageFrames.push_back({f.localIndex,f.receivedNs,f.unixUs(epoch2000),0});
        while(m_coverageFrames.size()>1024){m_coverageFrames.pop_front();++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);}
    }
}
void SyncVerification::edge(const QJsonObject &r) {
    if(!started()||m_done)return;
    const auto host=r.value("host_mono_ns").toInteger();
    const int ch=r.value("channel").toInt(-1);
    if(ch<0||ch>1||host<m_startNs||(m_endNs&&host>m_endNs))return;
    if(r.value("serial_connection_id").toInteger()!=qint64(m_connection)||r.value("epoch").toInteger()!=m_epoch) {
        interrupt(host,QStringLiteral("曝光信号连接或时钟阶段变化"));return;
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
    if(rise<=0||next<=rise){++m_unverified[ch];m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);return;}
    const auto state=r.value("state").toString();
    const auto frameHost=r.value("frame_host_ns").toInteger();
    // A serial batch can arrive inside the segment while its associated video
    // arrives before start or after end. Such cycles are boundary evidence,
    // never successful matches belonging to this verification segment.
    if(frameHost>0&&(frameHost<m_startNs||(m_endNs&&frameHost>m_endNs))) {
        ++m_boundaryCycles[ch];return;
    }
    if(state=="one_frame_in_cycle") {
        if(r.value("capture_session").toInteger()!=qint64(m_session)) {
            ++m_unverified[ch];m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);return;
        }
        const auto index=quint64(r.value("first_receive_index").toInteger());
        const auto accepted=std::find_if(m_coverageFrames.begin(),m_coverageFrames.end(),
            [index](const CoverageFrame &f){return f.index==index;});
        if(accepted==m_coverageFrames.end()) {
            ++m_unverified[ch];m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);return;
        }
        if(frameHost!=accepted->host||r.value("raw_frame_unix_us").toInteger()!=accepted->utc||
           (accepted->channels&(1U<<ch))) {
            ++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);return;
        }
    }
    if(!m_firstCycleUs[ch])m_firstCycleUs[ch]=rise;
    m_lastCycleEndUs[ch]=qMax(m_lastCycleEndUs[ch],next);
    auto indices=r.value("receive_indices").toArray();
    if(indices.isEmpty()&&!r.value("first_receive_index").isNull())indices.append(r.value("first_receive_index"));
    for(const auto &index:indices)for(auto &frame:m_coverageFrames)
        if(frame.index==quint64(index.toInteger()))frame.channels|=1U<<ch;
    if(state!="one_frame_in_cycle")m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
    if(state=="no_video_frame"){++m_zero[ch];return;}
    if(state=="multiple_video_frames"){++m_multiple[ch];return;}
    if(state=="invalid_video_sample"){++m_bad[ch];return;}
    if(state!="one_frame_in_cycle"){++m_unverified[ch];return;}
    if(r.value("capture_session").toInteger()!=qint64(m_session)){++m_unverified[ch];m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);return;}
    ++m_one[ch];
    const auto index=quint64(r.value("first_receive_index").toInteger());
    auto &pair=m_pending[index];
    if(!pair[ch].isEmpty()){++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);return;}
    pair[ch]=r;
    if(!pair[0].isEmpty()&&!pair[1].isEmpty()) {
        bool aOk=false,bOk=false;
        const auto a=pair[0].value("midpoint_unix_ns").toString().toLongLong(&aOk);
        const auto b=pair[1].value("midpoint_unix_ns").toString().toLongLong(&bOk);
        if(!aOk||!bOk||a<=0||b<=0||pair[0].value("raw_frame_unix_us")!=pair[1].value("raw_frame_unix_us")||
           pair[0].value("first_frame_seq")!=pair[1].value("first_frame_seq")) {++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);}
        else {
            m_currentNs=a-b;const auto distance=qAbs(m_currentNs);
            m_maxNs=qMax(m_maxNs,distance);m_absoluteSumNs+=distance;++m_pairCount;
            if(distance>toleranceNs)++m_exceeded;
            m_latestPair={{"pa15",pair[0]},{"pb3",pair[1]}};
            m_lastPairedNs=qMax(m_lastPairedNs,qMin(pair[0].value("next_rise_host_ns").toInteger(),pair[1].value("next_rise_host_ns").toInteger()));
        }
        m_pending.erase(index);
    }
    while(m_pending.size()>256){m_pending.erase(m_pending.begin());++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);}
}
void SyncVerification::transport(const QJsonObject &current,qint64 hostNs) {
    if(!started()||m_done||m_endNs)return;
    m_observedNs=qMax(m_observedNs,hostNs);
    for(auto it=m_transportStart.begin();it!=m_transportStart.end();++it) {
        const auto delta=current.value(it.key()).toInteger()-it.value().toInteger();
        if(delta<0){++m_pairErrors;m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);continue;}
        if(delta>m_transportDelta.value(it.key()).toInteger())m_lastFaultNs=qMax(m_lastFaultNs,m_observedNs);
        m_transportDelta[it.key()]=qMax(m_transportDelta.value(it.key()).toInteger(),delta);
    }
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
        m_faultHistory.append(event);
        while(m_faultHistory.size()>256) {m_faultHistory.removeFirst();m_faultKeys.remove(m_faultKeyOrder.takeFirst());++m_historyDropped;}
    };
    for(const auto &event:decoderFaults)append(event.toObject(),false);
    for(const auto &event:driverFaults)append(event.toObject(),true);
}
void SyncVerification::advance(qint64 ns) {
    if(!started()||m_done)return;
    m_observedNs=qMax(m_observedNs,ns);
    if(active())for(int ch=0;ch<2;++ch)
        if(ns-m_lastEdgeNs[ch]>m_exposureTimeoutNs[ch]) {
            m_lastFaultNs=qMax(m_lastFaultNs,ns);
            m_signalTimeout[ch]=true;
        }
    const bool finishing=settling()&&ns-m_endNs>=2200000000LL;
    const auto first=qMax(m_firstCycleUs[0],m_firstCycleUs[1]),last=qMin(m_lastCycleEndUs[0],m_lastCycleEndUs[1]);
    for(auto it=m_coverageFrames.begin();it!=m_coverageFrames.end();) {
        if(!finishing&&ns-it->host<2200000000LL){++it;continue;}
        const bool range=m_firstCycleUs[0]&&m_firstCycleUs[1]&&last>first;
        if(range&&it->utc>=first&&it->utc<last) {
            ++m_evaluated;
            if(it->channels==3)++m_covered;
            else {++m_orphanVideo;m_lastFaultNs=qMax(m_lastFaultNs,ns);for(int ch=0;ch<2;++ch)if(!(it->channels&(1U<<ch)))++m_orphanByChannel[ch];}
            it=m_coverageFrames.erase(it);
        } else if(finishing&&!range){++m_unverifiableVideo;it=m_coverageFrames.erase(it);}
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
    bool signalIssue=m_signalTimeout[0]||m_signalTimeout[1],linkIssue=m_pairErrors>0||m_unverifiableVideo>0,correspondenceIssue=m_orphanVideo>0;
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
            {"video_without_exposure",qint64(m_orphanByChannel[ch])},{"boundary_excluded_cycles",qint64(m_boundaryCycles[ch])}});
        correspondenceIssue=correspondenceIssue||m_zero[ch]||m_multiple[ch]||m_bad[ch];
        linkIssue=linkIssue||m_unverified[ch];
    }
    const bool dataError=videoIssue||signalIssue||correspondenceIssue||linkIssue||!m_interruptReason.isEmpty();
    const QString state=!started()?"idle":!m_interruptReason.isEmpty()?"interrupted":settling()?"settling":
        videoIssue?"video_error":signalIssue?"exposure_error":correspondenceIssue?"correspondence_error":linkIssue?"link_error":
        (!m_pairCount||!m_evaluated)?"waiting":"pass";
    const auto &last=m_endNs?m_counterEnd:m_counterLatest;
    const auto increment=[&](const char *key)->QJsonValue {
        const auto a=m_counterStart.value(key),b=last.value(key);
        if(!a.isDouble()||!b.isDouble()||a.toInteger()<0||b.toInteger()<a.toInteger())return {};
        return b.toInteger()-a.toInteger();
    };
    const QJsonObject interval{{"pc_received_frames",qint64(m_video.received)},
        {"pc_counter_increment",increment("pc_received_frames")},
        {"video_sequence_advance",m_video.backwards?QJsonValue():increment("video_sequence")},
        {"pa15_device_cycle_increment",m_counterStart.contains("pa15_device_cycles")?increment("pa15_device_cycles"):increment("pa15_exposure_frames")},
        {"pb3_device_cycle_increment",m_counterStart.contains("pb3_device_cycles")?increment("pb3_device_cycles"):increment("pb3_exposure_frames")},
        {"pa15_capture_exposure_increment",increment("pa15_exposure_frames")},
        {"pb3_capture_exposure_increment",increment("pb3_exposure_frames")},
        {"first_received_frame",m_firstVideo},{"last_received_frame",m_lastVideo},
        {"complete",m_done},{"interrupted",!m_interruptReason.isEmpty()},
        {"count_basis","PC metadata received within the explicit host start/end window; includes bad, repeated and unnumbered samples; independent of sequence subtraction. Snapshot increments are shown separately and can have older receipt times."}};
    return {{"schema",2},{"state",state},{"verification_interval_counts",interval},{"active",active()},{"completed",m_done},{"started_host_ns",m_startNs},
        {"ended_host_ns",m_endNs},{"elapsed_seconds",started()?qMax(0LL,(m_endNs?m_endNs:now)-m_startNs)/1e9:0},
        {"capture_session",qint64(m_session)},{"serial_connection_id",qint64(m_connection)},{"serial_epoch",qint64(m_epoch)},
        {"frame_counter_snapshots",QJsonObject{{"start",m_counterStart},{"end",m_counterEnd},
            {"latest_in_scope",m_counterLatest},{"frozen",bool(m_endNs)},
            {"definition","Four independent dashboard readouts, sampled at start and last in-scope observation before end. Values are not physically simultaneous; receipt times and ages are retained. The PC open-session count is distinct from video.received (verification segment). No offset compensation."}}},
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
