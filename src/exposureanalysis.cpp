#include "exposureanalysis.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>

namespace {
QJsonObject distribution(const std::deque<double> &values) {
    if(values.empty()) return {};
    QVector<double> sorted(values.begin(),values.end()); std::sort(sorted.begin(),sorted.end());
    const auto q=[&](double p){const double at=(sorted.size()-1)*p; const int lo=int(at),hi=qMin(lo+1,int(sorted.size()-1)); return sorted[lo]+(sorted[hi]-sorted[lo])*(at-lo);};
    return {{"samples_in_statistics",qint64(sorted.size())},{"min_us",sorted.first()},{"max_us",sorted.last()},
        {"median_us",q(.5)},{"p05_us",q(.05)},{"p95_us",q(.95)},{"p95_minus_p05_us",q(.95)-q(.05)}};
}
QStringList csvRow(QString line) {
    QStringList cells; QString value; bool quoted=false;
    for(int i=0;i<line.size();++i) {
        const auto ch=line[i];
        if(ch=='"') {if(quoted&&i+1<line.size()&&line[i+1]=='"') {value+='"'; ++i;} else quoted=!quoted;}
        else if(ch==','&&!quoted) {cells<<value; value.clear();} else if(ch!='\r'&&ch!='\n') value+=ch;
    }
    cells<<value; return cells;
}
}
namespace Exposure {
void Analyzer::reset() {
    for(auto &edges:m_edges) edges.clear();
    m_pending.clear(); m_results.clear();
    for(auto *all:{&m_riseOffsets,&m_fallOffsets,&m_widths,&m_midpointOffsets}) for(auto &values:*all) values.clear();
    m_counts={}; m_epoch=-1; m_generation=0; m_frames=m_edgeCount=m_resultCount=m_resets=m_pendingDrops=0;
    m_frameSequenceMissing=m_frameDuplicates=m_frameBackwards=m_frameSession=0; m_haveFrameSequence=false;
}
void Analyzer::edge(const QJsonObject &record) {
    const int channel=record.value("channel").toInt(-1); if(channel<0||channel>1) return;
    const qint64 epoch=record.value("epoch").toInteger();
    if(m_epoch>=0&&epoch!=m_epoch) {
        for(auto &edges:m_edges) edges.clear();
        ++m_generation; ++m_resets;
    }
    m_epoch=epoch; ++m_edgeCount;
    auto &edges=m_edges[channel]; edges.push_back(record);
    while(edges.size()>4096) edges.pop_front();
}
void Analyzer::frame(const Protocol::FrameMetadata &metadata,bool epoch2000) {
    ++m_frames;
    if(metadata.sequenceValid) {
        if(m_haveFrameSequence&&metadata.captureSession==m_frameSession) {
            const quint32 delta=metadata.sequence-m_lastFrameSequence;
            if(delta==0) ++m_frameDuplicates;
            else if(delta<0x80000000U) m_frameSequenceMissing+=delta-1;
            else ++m_frameBackwards;
        }
        m_lastFrameSequence=metadata.sequence; m_frameSession=metadata.captureSession; m_haveFrameSequence=true;
    }
    if(m_pending.size()>=1024) {
        const auto old=m_pending.front(); m_pending.pop_front(); ++m_pendingDrops;
        for(int ch=0;ch<2;++ch) {auto result=compare(old,ch); result["relation"]="analysis_queue_overflow"; publish(result);}
    }
    m_pending.push_back({metadata,epoch2000,m_generation});
}
QJsonObject Analyzer::compare(const Pending &pending,int channel) const {
    const auto &frame=pending.frame;
    QJsonObject result{{"capture_session",qint64(frame.captureSession)},{"local_receive_index",qint64(frame.localIndex)},
        {"frame_seq",frame.sequenceValid?QJsonValue(qint64(frame.sequence)):QJsonValue()},
        {"frame_host_ns",frame.receivedNs},{"channel",channel},{"pin",channel==0?"PA15 / STROBE2":"PB3 / STROBE1"},
        {"relation","waiting_edges"},{"strobe_high_is_exposure_assumed",true},{"clock_alignment_verified",false},
        {"physical_frame_mapping_verified",false},{"frame_timestamp_event_confirmed",false},{"precision_claim_us",QJsonValue()}};
    if(!frame.sampleValid) {result["relation"]="invalid_video_sample"; return result;}
    if(!frame.frameTimeValid||frame.referenceOnly) {result["relation"]="invalid_frame_timestamp"; return result;}
    const qint64 time=frame.unixUs(pending.epoch2000); result["frame_unix_us"]=time; result["raw_frame_utc"]=Protocol::utcText(time);
    if(pending.generation!=m_generation) {result["relation"]="serial_epoch_changed"; return result;}
    const auto &edges=m_edges[channel];
    if(edges.size()<3) return result;
    // Wrong epoch/large clock offsets must not cause a full history scan for
    // every pending frame at 30 UI polls/s.
    const qint64 firstUtc=edges.front().value("utc_unix_us").toInteger(),lastUtc=edges.back().value("utc_unix_us").toInteger();
    if(firstUtc>0&&lastUtc>firstUtc&&(time<firstUtc||time>=lastUtc)) return result;
    // Only a rise/fall/next-rise triple seals both the high and following low
    // interval. Waiting for next rise handles UART arriving after the JPEG.
    for(int i=int(edges.size())-3;i>=0;--i) {
        const auto &r=edges[i],&f=edges[i+1],&n=edges[i+2];
        if(!r.value("rising").toBool()||f.value("rising").toBool()||!n.value("rising").toBool()) continue;
        if(!r.value("utc_valid").toBool()||!f.value("utc_valid").toBool()||!n.value("utc_valid").toBool()) continue;
        const qint64 rise=r.value("utc_unix_us").toInteger(),fall=f.value("utc_unix_us").toInteger(),next=n.value("utc_unix_us").toInteger();
        if(!(rise<=time&&time<next&&rise<fall&&fall<next)) continue;
        result["rise_unix_us"]=rise; result["fall_unix_us"]=fall; result["next_rise_unix_us"]=next;
        result["rise_seq"]=r.value("seq"); result["fall_seq"]=f.value("seq"); result["serial_epoch"]=r.value("epoch");
        result["simulated"]=r.value("simulated");
        const auto consecutive=[](const QJsonObject &a,const QJsonObject &b){return quint16(b.value("seq").toInt()-a.value("seq").toInt())==1;};
        bool ticksOk=false; const quint64 rt=r.value("mcu_ticks").toString().toULongLong(&ticksOk);
        bool ftOk=false,ntOk=false; const quint64 ft=f.value("mcu_ticks").toString().toULongLong(&ftOk),nt=n.value("mcu_ticks").toString().toULongLong(&ntOk);
        if(r.value("receive_source")=="file_replay"||f.value("receive_source")=="file_replay"||n.value("receive_source")=="file_replay"||
           r.value("sequence_gap").toInt()>0||f.value("sequence_gap").toInt()>0||n.value("sequence_gap").toInt()>0||
           !consecutive(r,f)||!consecutive(f,n)||r.value("epoch")!=f.value("epoch")||r.value("epoch")!=n.value("epoch")||
           r.value("simulated")!=f.value("simulated")||r.value("simulated")!=n.value("simulated")||
           r.value("uart_dropped")!=f.value("uart_dropped")||r.value("uart_dropped")!=n.value("uart_dropped")||
           r.value("capture_overruns")!=f.value("capture_overruns")||r.value("capture_overruns")!=n.value("capture_overruns")) {
            result["relation"]="edge_integrity_failure"; return result;
        }
        if(!ticksOk||!ftOk||!ntOk||!(rt<ft&&ft<nt)||std::abs(double(fall-rise)-double(ft-rt)/8)>2||std::abs(double(next-rise)-double(nt-rt)/8)>2) {
            result["relation"]="utc_tick_inconsistent"; return result;
        }
        result["rise_ticks"]=r.value("mcu_ticks"); result["fall_ticks"]=f.value("mcu_ticks");
        result["exposure_high_us"]=double(ft-rt)/8;
        result["period_us"]=double(nt-rt)/8;
        result["timestamp_minus_rise_us"]=time-rise; result["timestamp_minus_fall_us"]=time-fall;
        result["timestamp_minus_next_rise_us"]=time-next;
        // UTC edges arrive as integer microseconds. Keep an odd-width pulse's
        // half microsecond using integer ns, without averaging large doubles.
        if(rise>=946684800000000LL&&fall<4102444800000000LL) {
            const qint64 midpointNs=rise*1000+(fall-rise)*500;
            result["exposure_midpoint_unix_ns"]=QString::number(midpointNs);
            result["exposure_midpoint_unix_us"]=midpointNs/1000;
            result["exposure_midpoint_sub_us_ns"]=int(midpointNs%1000);
            result["exposure_midpoint_utc"]=Protocol::utcNanosecondsText(midpointNs);
            result["raw_frame_utc"]=Protocol::utcText(time);
            result["rise_utc"]=Protocol::utcText(rise); result["fall_utc"]=Protocol::utcText(fall);
            const qint64 offsetNs=(time-rise)*1000-(fall-rise)*500;
            result["raw_minus_midpoint_ns"]=QString::number(offsetNs);
            result["raw_minus_midpoint_us"]=offsetNs/1000.0;
            result["midpoint_matching_method"]="complete rise/fall/next-rise cycle containing original frame UTC";
        }
        const QString relation=time==rise?"at_rise":time==fall?"at_fall":time<fall?"inside_high":"after_fall_before_next_rise";
        result["relation"]=relation; result["comparison_is_conditional_on_same_clock"]=true;
        // These are arrival-order differences between TWO pipelines, never a
        // conversion from PC monotonic time to device UTC or an exposure delay.
        const qint64 fallHost=f.value("host_mono_ns").toInteger();
        if(fallHost>0&&frame.receivedNs>0) result["host_frame_minus_fall_message_ms"]=(frame.receivedNs-fallHost)/1e6;
        result["periodic_cycle_ambiguity"]=true;
        result["note"]="phase window only; timestamp event, shared clock and same-image pulse association require independent verification";
        return result;
    }
    return result;
}
void Analyzer::publish(QJsonObject result) {
    const auto relation=result.value("relation").toString(); ++m_resultCount;
    m_counts[relation]=m_counts.value(relation).toInteger()+1;
    const int channel=result.value("channel").toInt();
    if(result.contains("timestamp_minus_rise_us")) {
        for(auto pair:{qMakePair(&m_riseOffsets[channel],result.value("timestamp_minus_rise_us").toDouble()),
                       qMakePair(&m_fallOffsets[channel],result.value("timestamp_minus_fall_us").toDouble()),
                       qMakePair(&m_widths[channel],result.value("exposure_high_us").toDouble())}) {
            pair.first->push_back(pair.second); if(int(pair.first->size())>m_statisticsCapacity) pair.first->pop_front();
        }
        if(result.contains("raw_minus_midpoint_us")) {
            auto &values=m_midpointOffsets[channel]; values.push_back(result.value("raw_minus_midpoint_us").toDouble());
            if(int(values.size())>m_statisticsCapacity) values.pop_front();
        }
    }
    m_results.append(result);
}
void Analyzer::advance(qint64 now,bool finish) {
    for(auto it=m_pending.begin();it!=m_pending.end();) {
        const bool expired=finish||(now>=it->frame.receivedNs&&now-it->frame.receivedNs>=2000000000LL);
        auto a=compare(*it,0),b=compare(*it,1);
        if(!expired&&(a.value("relation")=="waiting_edges"||b.value("relation")=="waiting_edges")) {++it; continue;}
        for(auto &result:{&a,&b}) {if(result->value("relation")=="waiting_edges") (*result)["relation"]="no_complete_edge_coverage"; publish(*result);}
        it=m_pending.erase(it);
    }
}
QVector<QJsonObject> Analyzer::takeResults() {QVector<QJsonObject> results; results.swap(m_results); return results;}
QJsonObject Analyzer::summary() const {
    QJsonArray channels;
    for(int ch=0;ch<2;++ch) channels.append(QJsonObject{{"channel",ch},{"pin",ch==0?"PA15 / STROBE2":"PB3 / STROBE1"},
        {"timestamp_minus_rise",distribution(m_riseOffsets[ch])},{"timestamp_minus_fall",distribution(m_fallOffsets[ch])},{"high_width",distribution(m_widths[ch])},
        {"raw_minus_exposure_midpoint",distribution(m_midpointOffsets[ch])}});
    return {{"frames_received",qint64(m_frames)},{"edges_received",qint64(m_edgeCount)},{"comparison_rows",qint64(m_resultCount)},
        {"pending_frames",qint64(m_pending.size())},{"pending_queue_dropped",qint64(m_pendingDrops)},{"serial_epoch_changes",qint64(m_resets)},
        {"frame_sequence_missing",qint64(m_frameSequenceMissing)},{"frame_sequence_duplicates",qint64(m_frameDuplicates)},{"frame_sequence_backwards",qint64(m_frameBackwards)},
        {"relation_counts",m_counts},{"channels",channels},{"statistics_capacity_per_channel",m_statisticsCapacity},
        {"clock_alignment_verified",false},{"frame_timestamp_event_confirmed",false},{"physical_frame_mapping_verified",false},
        {"measured_sync_accuracy_us",QJsonValue()},{"note","conditional timestamp phase distributions; periodic phase and receive order do not determine absolute synchronization accuracy"}};
}
QString Analyzer::relationText(const QString &r) {
    if(r=="inside_high") return QStringLiteral("时间戳在高电平内（条件性）");
    if(r=="at_rise") return QStringLiteral("时间戳等于上升沿（μs量化）");
    if(r=="at_fall") return QStringLiteral("时间戳等于下降沿（μs量化）");
    if(r=="after_fall_before_next_rise") return QStringLiteral("时间戳在下降沿后、下一上升沿前");
    if(r=="no_complete_edge_coverage") return QStringLiteral("缺少完整边沿覆盖 / 时钟偏移待查");
    if(r=="invalid_frame_timestamp") return QStringLiteral("无有效逐帧时间戳");
    if(r=="edge_integrity_failure") return QStringLiteral("边沿缺口/来源变化，拒绝比较");
    if(r=="utc_tick_inconsistent") return QStringLiteral("UTC与MCU ticks不一致，拒绝比较");
    if(r=="serial_epoch_changed") return QStringLiteral("MCU复位，拒绝跨会话比较");
    return r;
}
QJsonObject analyzeSession(const QString &directory) {
    const QDir root(directory);
    // 0.8.2 writes every device into its own subfolder; older sessions keep the
    // files at the session root, so both layouts are resolved here.
    QDir dir(root);
    if(!QFile::exists(dir.filePath("camera_headers.jsonl"))) {
        const auto subs=root.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name);
        for(const auto &sub:subs) if(QFile::exists(sub.absoluteFilePath()+QStringLiteral("/camera_headers.jsonl"))) {dir=QDir(sub.absoluteFilePath());break;}
    }
    QFile frames(dir.filePath("camera_headers.jsonl")),edges(dir.filePath("pwm_edges.csv")),session(root.filePath("session.json"));
    if(!session.exists()) session.setFileName(dir.filePath("session.json"));
    if(!frames.open(QIODevice::ReadOnly)||!edges.open(QIODevice::ReadOnly)||!session.open(QIODevice::ReadOnly))
        return {{"passed",false},{"error","Need camera_headers.jsonl, pwm_edges.csv and session.json from one Qt recording"}};
    const auto config=QJsonDocument::fromJson(session.readAll()).object(); const bool epoch2000=config.value("pps_epoch").toString()!="unix";
    struct Event {qint64 host; QJsonObject object; bool isFrame;}; QVector<Event> events;
    QString header=QString::fromUtf8(edges.readLine()); if(header.startsWith(QChar(0xfeff))) header.remove(0,1);
    const auto fields=csvRow(header);
    for(const auto &required:{"host_mono_ns","channel","rising","mcu_ticks","utc_valid","utc_unix_us","seq","epoch","receive_source"})
        if(!fields.contains(required)) return {{"passed",false},{"error","Missing serial CSV columns"}};
    quint64 excludedReplay=0,badLines=0;
    while(!edges.atEnd()) {
        const auto values=csvRow(QString::fromUtf8(edges.readLine())); if(values.size()!=fields.size()) {++badLines; continue;}
        QJsonObject r;
        for(int i=0;i<fields.size();++i) {
            const auto &key=fields[i];
            if(key=="mcu_ticks"||key=="receive_source") r[key]=values[i];
            else if(key=="utc_valid"||key=="rising"||key=="simulated") r[key]=values[i]=="1";
            else {bool ok=false; const qint64 n=values[i].toLongLong(&ok); if(ok) r[key]=n;}
        }
        if(r.value("receive_source")!="serial_live") {++excludedReplay; continue;}
        const qint64 host=r.value("host_mono_ns").toInteger(); if(host<=0) {++badLines; continue;}
        events.append({host,r,false});
    }
    while(!frames.atEnd()) {
        QJsonParseError error; const auto row=QJsonDocument::fromJson(frames.readLine(),&error).object();
        if(error.error!=QJsonParseError::NoError||row.value("host_mono_ns").toInteger()<=0) {++badLines; continue;}
        events.append({row.value("host_mono_ns").toInteger(),row,true});
    }
    std::stable_sort(events.begin(),events.end(),[](const Event &a,const Event &b){return a.host<b.host;});
    Analyzer analyzer(2000000); QJsonArray recent; qint64 last=0; quint64 metadataDrops=0;
    for(const auto &event:events) {
        last=event.host;
        if(event.isFrame) {
            const auto &r=event.object; Protocol::FrameMetadata m;
            m.receivedNs=event.host; m.localIndex=quint64(r.value("local_receive_index").toInteger()); m.captureSession=quint64(r.value("capture_session").toInteger());
            m.sequenceValid=r.value("sequence_valid").toBool(); m.sequence=quint32(r.value("device_frame_seq").toInteger());
            m.frameTimeValid=r.value("frame_time_valid").toBool(); m.referenceOnly=r.value("reference_only").toBool();
            m.asciiUnixUs=r.value("device_unix_us").toInteger(); m.source="offline recorded UTC";
            analyzer.frame(m,epoch2000); metadataDrops=qMax(metadataDrops,quint64(r.value("metadata_queue_dropped").toInteger()));
        } else analyzer.edge(event.object);
        analyzer.advance(last);
        for(const auto &row:analyzer.takeResults()) {recent.append(row); if(recent.size()>40) recent.removeAt(0);}
    }
    analyzer.advance(last,true); for(const auto &row:analyzer.takeResults()) {recent.append(row); if(recent.size()>40) recent.removeAt(0);}
    auto report=analyzer.summary(); report["recent_comparisons"]=recent; report["bad_input_lines"]=qint64(badLines);
    report["clock_alignment_verified"]=config.value("exposure_and_clock_confirmed").toBool();
    report["clock_confirmation_basis"]="recorded operator confirmation";
    report["synthetic_only"]=config.value("synthetic_only").toBool();
    report["excluded_replay_edges"]=qint64(excludedReplay); report["metadata_queue_dropped"]=qint64(metadataDrops);
    const bool complete=badLines==0&&excludedReplay==0&&metadataDrops==0&&report.value("frames_received").toInteger()>0&&report.value("edges_received").toInteger()>0;
    QFile raw(dir.filePath("raw.bin"));
    if(raw.exists()) report["serial_raw_protocol_check"]=Protocol::serialFileReport(raw.fileName());
    report["passed"]=complete; report["passed_means"]="files imported; inspect coverage and raw protocol counters separately; NOT proof of synchronization accuracy";
    return report;
}
}
