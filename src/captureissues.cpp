#include "captureissues.h"
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>

bool captureReceptionCurrent(qint64 nowNs,bool devicesLive,qint64 serialReceiveNs,qint64 videoReceiveNs) {
    // A source can publish while the GUI compares snapshots taken on different
    // threads. A timestamp newer than the poll time is still fresh.
    return devicesLive&&serialReceiveNs>0&&videoReceiveNs>0&&
        nowNs-serialReceiveNs<1000000000LL&&nowNs-videoReceiveNs<1000000000LL;
}

namespace {
QJsonValue stripImageBytes(QJsonValue value) {
    if(value.isArray()) {QJsonArray out;for(const auto &v:value.toArray())out.append(stripImageBytes(v));return out;}
    if(!value.isObject())return value;
    auto object=value.toObject();object.remove("raw_hex");object.remove("image_base64");
    for(auto it=object.begin();it!=object.end();++it)it.value()=stripImageBytes(it.value());
    return object;
}
}
QJsonObject textOnlyVideoDiagnostics(const QJsonObject &diagnostics) {
    auto out=stripImageBytes(diagnostics).toObject();out["image_payloads_saved"]=false;return out;
}
bool CaptureIssues::start(const QString &directory,qint64 startNs,const QJsonObject &context,const QJsonObject &counters) {
    m_markdown.close();m_events.close();m_error.clear();m_previous=counters;m_seen.clear();m_seenOrder.clear();
    m_startNs=startNs;m_lastIssueNs=0;m_issues=0;m_receiving=true;m_recovering=false;
    m_markdown.setFileName(QDir(directory).filePath(QStringLiteral("异常记录.md")));
    m_events.setFileName(QDir(directory).filePath("events.jsonl"));
    if(!m_markdown.open(QIODevice::WriteOnly)||!m_events.open(QIODevice::WriteOnly)) {
        m_error=QStringLiteral("无法创建异常记录文档");m_markdown.close();m_events.close();return false;
    }
    const auto heading=QStringLiteral("# 文本采集异常记录\n\n仅保存时间、数值、状态和诊断文本；不保存图像内容。历史异常不会因恢复而清零。\n\n## 运行环境\n\n```json\n").toUtf8()+
        QJsonDocument(context).toJson()+"```\n\n## 事件与恢复\n\n";
    if(m_markdown.write(heading)!=heading.size())m_error=QStringLiteral("异常文档初始化失败");
    write("start",QStringLiteral("开始文本采集"),startNs,context);
    if(!m_error.isEmpty()){m_markdown.close();m_events.close();return false;}
    return true;
}
void CaptureIssues::write(const QString &kind,const QString &description,qint64 ns,const QJsonObject &detail,bool issue) {
    if(!m_events.isOpen()||!m_error.isEmpty())return;
    const auto wall=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const QJsonObject event{{"time_utc",wall},{"host_mono_ns",ns},{"elapsed_seconds",(ns-m_startNs)/1e9},
        {"kind",kind},{"description",description},{"detail",detail}};
    const auto json=QJsonDocument(event).toJson(QJsonDocument::Compact)+'\n';
    QString oneLine=description;oneLine.replace('\n',' ');oneLine.replace('\r',' ');
    const auto text=QStringLiteral("- %1 · +%2 s · %3\n").arg(wall).arg((ns-m_startNs)/1e9,0,'f',3).arg(oneLine).toUtf8();
    if(m_events.write(json)!=json.size()||m_markdown.write(text)!=text.size()||!m_events.flush()||!m_markdown.flush())
        m_error=QStringLiteral("异常记录写入失败");
    if(issue) {++m_issues;m_lastIssueNs=qMax(m_lastIssueNs,ns);m_recovering=true;}
}
void CaptureIssues::observe(qint64 now,const QJsonObject &counters,const QJsonArray &events,bool receiving) {
    if(!m_events.isOpen())return;
    for(auto it=counters.begin();it!=counters.end();++it) {
        if(!m_previous.contains(it.key()))continue;
        const auto from=m_previous.value(it.key()).toInteger(),to=it.value().toInteger();
        if(it.key()=="serial_epoch"&&from!=to) {
            write("mcu_clock_epoch_changed",QStringLiteral("MCU 时钟段变化 %1 → %2，等待新的完整视频首帧").arg(from).arg(to),
                now,{{"from",from},{"to",to}},true);
            continue;
        }
        if(from!=to)write(to<from?"counter_reset":"counter_increase",
            to<from?QStringLiteral("%1 计数复位：%2 → %3").arg(it.key()).arg(from).arg(to):
                    QStringLiteral("%1 新增 %2（%3 → %4）").arg(it.key()).arg(to-from).arg(from).arg(to),
            now,{{"counter",it.key()},{"from",from},{"to",to}},true);
    }
    m_previous=counters;
    for(const auto &value:events) {
        const auto e=value.toObject();const auto ns=e.value("host_mono_ns").toInteger();if(ns<m_startNs||ns>now)continue;
        const auto key=QStringLiteral("%1:%2:%3:%4:%5").arg(e.value("kind").toString()).arg(ns)
            .arg(e.value("event_index").toInteger()).arg(e.value("channel").toInt(-1)).arg(e.value("flags").toInteger());
        if(m_seen.contains(key))continue;
        m_seen.insert(key);m_seenOrder.append(key);
        while(m_seenOrder.size()>1024)m_seen.remove(m_seenOrder.takeFirst());
        QString description=e.value("kind").toString();
        if(description=="sequence_gap") {
            const auto who=e.value("record_kind")=="edge"?(e.value("channel").toInt()==0?"PA15":"PB3"):"IMU";
            description=QStringLiteral("%1 缺少 %2 条，序号 %3～%4").arg(who).arg(e.value("sequence_gap").toInt())
                .arg((e.value("sequence_previous").toInt()+1)&65535).arg((e.value("seq").toInt()-1)&65535);
        } else if(description=="crc_candidate_failed")description=QStringLiteral("CRC候选校验失败（不等于视频丢帧数）");
        else if(description.startsWith("strobe_")) {
            const auto reason=description=="strobe_duplicate_edge"?QStringLiteral("重复曝光边沿"):
                description=="strobe_wrong_edge_order"?QStringLiteral("曝光边沿方向异常"):
                description=="strobe_nonconsecutive_edge"?QStringLiteral("曝光边沿序号不连续"):
                description=="strobe_utc_discontinuity"?QStringLiteral("曝光 UTC 间隔与 MCU 计时不一致"):
                QStringLiteral("曝光边沿设备时间未递增");
            description=QStringLiteral("%1 %2，序号 %3").arg(e.value("channel").toInt()==0?"PA15":"PB3",reason).arg(e.value("seq").toInt());
        }
        write(e.value("kind").toString(),description,ns,e,true);
        m_lastIssueNs=qMax(m_lastIssueNs,now);
    }
    if(!receiving) {
        if(m_receiving)write("stream_interrupted",QStringLiteral("实时数据中断或尚未有效"),now,{},true);
        m_lastIssueNs=now;m_recovering=true;
    } else if(m_recovering&&now-m_lastIssueNs>=2500000000LL) {
        write("recovered",QStringLiteral("当前接收已恢复正常；历史异常保留"),now);m_recovering=false;
    }
    m_receiving=receiving;
}
void CaptureIssues::stop(qint64 ns,const QJsonObject &summary) {
    if(m_events.isOpen()) {
        const auto reason=summary.value("stop_reason").toString();
        if(!reason.isEmpty())write("capture_stopped_with_issue",reason,ns,{},true);
        write("stop",QStringLiteral("文本采集结束，记录异常事件 %1 项").arg(m_issues),ns,summary);
        const auto tail=QByteArray("\n## 最终摘要\n\n```json\n")+QJsonDocument(summary).toJson()+"```\n";
        if(m_markdown.write(tail)!=tail.size()||!m_markdown.flush())m_error=QStringLiteral("异常记录摘要写入失败");
    }
    m_markdown.close();m_events.close();
}
