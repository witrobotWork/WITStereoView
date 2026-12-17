#include "frameimusync.h"
FrameImuSync::FrameImuSync(int samples,int frames,qint64 wait):
    m_sampleCapacity(qMax(2,samples)),m_frameCapacity(qMax(2,frames)),m_waitNs(qMax(qint64(0),wait)) {}

void FrameImuSync::clearTimeline() {
    m_samples.clear();m_haveFrame=false;m_previousSequenceValid=false;
    m_previousUtc=0;m_watermark=0;
}
void FrameImuSync::context(quint64 connection,quint32 epoch,quint64 cameraSession) {
    if(m_haveContext&&connection==m_connection&&epoch==m_epoch&&cameraSession==m_cameraSession)return;
    flush("context_changed");clearTimeline();
    m_connection=connection;m_epoch=epoch;m_cameraSession=cameraSession;m_haveContext=true;
}
void FrameImuSync::flush(const QString &reason) {
    while(!m_pending.empty()) {finish(m_pending.front(),reason);m_pending.pop_front();}
}
void FrameImuSync::noteInputLoss(quint64 count) {
    if(!count)return;
    m_inputDrops+=count;flush("input_queue_overflow");clearTimeline();
}
void FrameImuSync::imu(const QJsonObject &r) {
    if(!m_haveContext||r.value("kind")!="imu"||!r.value("utc_valid").toBool()||
       r.value("serial_connection_id").toInteger()!=qint64(m_connection)||
       r.value("epoch").toInteger()!=m_epoch) {++m_rejected;return;}
    const auto utc=r.value("utc_unix_us").toInteger();
    const auto seq=quint16(r.value("seq").toInt());
    if(utc<=0) {++m_rejected;return;}
    if(!m_samples.empty()) {
        const auto &last=m_samples.back();
        if(seq==last.sequence&&utc==last.utc) {++m_duplicates;return;}
        if(utc<=last.utc||quint16(seq-last.sequence)>=0x8000) {
            flush("imu_discontinuity");clearTimeline();
        }
    }
    m_samples.push_back({r,utc,seq});m_watermark=utc;
    while(int(m_samples.size())>m_sampleCapacity) {m_samples.pop_front();++m_sampleEvictions;}
}
void FrameImuSync::frame(const Protocol::FrameMetadata &f,bool epoch2000) {
    Pending p;p.frame=f.json(epoch2000);p.host=f.receivedNs;p.end=f.unixUs(epoch2000);
    if(!m_haveContext||f.captureSession!=m_cameraSession) {p.issue="wrong_camera_session";}
    else if(!f.sampleValid||!f.frameTimeValid||f.referenceOnly||p.end<=0) {p.issue="invalid_video";}
    else if(m_haveFrame&&p.end==m_previousUtc) {p.issue="duplicate_video";}
    else {
        if(m_haveFrame&&p.end<m_previousUtc) {flush("video_discontinuity");clearTimeline();}
        p.start=m_previousUtc;
        if(!m_haveFrame)p.issue="boundary";
        else if(m_previousSequenceValid&&f.sequenceValid&&quint32(f.sequence-m_previousSequence)!=1U)p.issue="video_gap";
        m_haveFrame=true;m_previousUtc=p.end;m_previousSequence=f.sequence;m_previousSequenceValid=f.sequenceValid;
    }
    m_pending.push_back(p);
    while(int(m_pending.size())>m_frameCapacity) {finish(m_pending.front(),"frame_queue_overflow");m_pending.pop_front();}
}
void FrameImuSync::finish(const Pending &p,const QString &forced) {
    QJsonArray selected;bool haveStart=false,haveEnd=false;quint64 missing=0;qint64 maxGap=0;
    bool invalidData=false,acquisitionGap=false,saturated=false;
    const Sample *previous=nullptr;int odr=0;
    if(p.start>0&&p.end>p.start)for(const auto &s:m_samples) {
        if(s.utc<=p.start)haveStart=true;
        if(previous&&s.utc>p.start&&previous->utc<p.end) {
            const auto delta=quint16(s.sequence-previous->sequence);
            if(delta>1&&delta<0x8000)missing+=delta-1;
            maxGap=qMax(maxGap,s.utc-previous->utc);
        }
        if(s.utc>p.start&&s.utc<=p.end) {
            selected.append(s.record);odr=s.record.value("odr_hz").toInt();
            invalidData|=s.record.contains("data_valid")&&!s.record.value("data_valid").toBool();
            acquisitionGap|=s.record.value("acquisition_gap").toBool();
            saturated|=s.record.value("saturated").toBool();
        }
        if(s.utc>p.end) {haveEnd=true;break;}
        previous=&s;
    }
    QString state=p.issue;
    if(state.isEmpty())state=forced;
    if(state.isEmpty()&&!haveStart)state="missing_start_coverage";
    if(state.isEmpty()&&!haveEnd)state="missing_end_coverage";
    if(state.isEmpty()&&missing)state="imu_gap";
    if(state.isEmpty()&&invalidData)state="imu_invalid_data";
    if(state.isEmpty()&&acquisitionGap)state="imu_acquisition_gap";
    if(state.isEmpty()&&saturated)state="imu_saturated";
    if(state.isEmpty()&&odr>0&&maxGap>2000000LL/odr)state="imu_time_gap";
    if(state.isEmpty()&&selected.isEmpty())state="no_imu_samples";
    const bool dataComplete=state.isEmpty();
    if(dataComplete)state=m_clockConfirmed?"complete":"clock_unconfirmed";
    QJsonObject group{{"schema",1},{"frame",p.frame},{"interval","(previous_frame_utc,current_frame_utc]"},
        {"interval_start_utc_us",p.start},{"interval_end_utc_us",p.end},
        {"serial_connection_id",qint64(m_connection)},{"serial_epoch",qint64(m_epoch)},
        {"sample_count",selected.size()},{"imu_samples",selected},{"missing_samples",qint64(missing)},
        {"imu_invalid_data",invalidData},{"imu_acquisition_gap",acquisitionGap},{"imu_saturated",saturated},
        {"max_sample_gap_us",maxGap},{"data_complete",dataComplete},
        {"common_clock_confirmed",m_clockConfirmed},{"physical_sync_verified",false},
        {"complete",dataComplete&&m_clockConfirmed},{"status",state}};
    ++m_groups;if(dataComplete)++m_dataComplete;if(dataComplete&&m_clockConfirmed)++m_complete;
    m_ready.append(group);
    if(m_ready.size()>m_frameCapacity) {m_ready.removeFirst();++m_groupDrops;}
    // Keep the final sample as the preceding bracket for the next interval.
    if(p.end>0&&(p.issue.isEmpty()||p.issue=="boundary"||p.issue=="video_gap"))
        while(m_samples.size()>1&&m_samples[1].utc<=p.end)m_samples.pop_front();
}
void FrameImuSync::advance(qint64 nowNs,bool force) {
    while(!m_pending.empty()) {
        const auto &p=m_pending.front();
        const bool expired=nowNs>=p.host&&nowNs-p.host>=m_waitNs;
        const bool hasInterval=p.start>0&&p.end>p.start&&(p.issue.isEmpty()||p.issue=="video_gap");
        if(hasInterval&&m_watermark<=p.end&&!force&&!expired)break;
        const QString reason=hasInterval&&m_watermark<=p.end?(force?"stopped_before_imu":"imu_timeout"):QString();
        finish(p,reason);m_pending.pop_front();
    }
}
QVector<QJsonObject> FrameImuSync::takeGroups() {QVector<QJsonObject> out;out.swap(m_ready);return out;}
QJsonObject FrameImuSync::summary() const {
    return {{"groups",qint64(m_groups)},{"complete_groups",qint64(m_complete)},
        {"data_complete_groups",qint64(m_dataComplete)},{"pending_frames",qint64(m_pending.size())},
        {"buffered_samples",qint64(m_samples.size())},{"duplicate_samples",qint64(m_duplicates)},
        {"rejected_samples",qint64(m_rejected)},{"sample_evictions",qint64(m_sampleEvictions)},
        {"undelivered_groups",qint64(m_groupDrops)},{"common_clock_confirmed",m_clockConfirmed},
        {"input_queue_dropped",qint64(m_inputDrops)},
        {"physical_sync_verified",false}};
}
