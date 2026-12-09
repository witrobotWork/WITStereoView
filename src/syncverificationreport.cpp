#include "syncverification.h"
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUrl>

namespace {
QString label(const QJsonObject &o,const char *key) {return o.value(key).toString().toHtmlEscaped();}
QString shownTime(const QString &time) {return time.isEmpty()?QStringLiteral("—"):time;}
QString number(const QJsonObject &o,const char *key) {return QString::number(o.value(key).toInteger());}

QString summaryHtml(const QJsonObject &report) {
    const auto video=report.value("video").toObject();
    const auto pair=report.value("latest_pair").toObject();
    const auto pa=pair.value("pa15").toObject();
    const auto channels=report.value("channels").toArray();
    QString channelRows,pairRows;
    for(int ch=0;ch<2;++ch) {
        const auto pin=ch==0?QStringLiteral("PA15"):QStringLiteral("PB3");
        const auto c=ch<channels.size()?channels[ch].toObject():QJsonObject{};
        channelRows+=QStringLiteral("<tr><th scope='row'>%1</th><td>%2 / %3</td><td>%4</td><td>%5</td><td>%6</td><td>%7</td><td>%8</td></tr>")
            .arg(pin,number(c,"rising_edges"),number(c,"falling_edges"),number(c,"one_frame"),number(c,"no_frame"),number(c,"multiple_frames"),
                number(c,"video_without_exposure"),c.value("signal_timeout").toBool()?QStringLiteral("检测到停更"):QStringLiteral("未检测到停更"));
        const auto edge=pair.value(ch==0?"pa15":"pb3").toObject();
        pairRows+=QStringLiteral("<tr><th scope='row'>%1</th><td>%2</td><td>%3</td><td>%4</td><td>%5</td></tr>")
            .arg(pin,shownTime(label(edge,"rise_utc")),shownTime(label(edge,"fall_utc")),shownTime(label(edge,"midpoint_utc")),
                edge.isEmpty()?QStringLiteral("—"):QString::number(edge.value("frame_minus_midpoint_us").toDouble(),'f',3));
    }
    auto html=QStringLiteral(R"HTML(<h1>视频帧与曝光周期对应验证</h1>
<h2>%1</h2>
<p>主机 UTC 开始 <time>%2</time> · 结束 <time>%3</time> · 时长 %4 秒</p>
<p>收到视频 %5 帧 · 缺帧 %6 · 重复 %7 · 坏帧 %8</p>
<p>已结算覆盖 %9 帧 · 曝光接收记录不足 %10 · 首尾边界 %11 · 待结算 %12</p>
<table><thead><tr><th>通道</th><th>上升 / 下降沿</th><th>一帧周期</th><th>曝光无视频</th><th>多视频周期</th><th>曝光记录不足</th><th>信号状态</th></tr></thead>
<tbody>%13</tbody></table>
<h3>最近对应的视频帧 %14 · 原始 UTC %15</h3>
<table><thead><tr><th>通道</th><th>上升沿</th><th>下降沿</th><th>曝光中点</th><th>视频减中点 µs</th></tr></thead>
<tbody>%16</tbody></table>
<p>逐周期核对使用原始设备 UTC 的 [上升, 下次上升) 区间，预留约 2 秒接受迟到数据。两路曝光中点差是参考值，首尾边界单独列出。</p>
)HTML").arg(label(report,"verification_conclusion"),shownTime(label(report,"started_host_utc")),shownTime(label(report,"ended_host_utc")),
        QString::number(report.value("elapsed_seconds").toDouble(),'f',3),number(video,"received"),number(video,"sequence_missing"),
        number(video,"duplicates"),number(report,"bad_video_frames"),number(report,"covered_video_frames"),number(report,"video_without_exposure"),
        number(report,"boundary_video_frames"),number(report,"pending_video_frames"),channelRows,
        pa.value("first_frame_seq").isDouble()?"#"+number(pa,"first_frame_seq"):QStringLiteral("—"),shownTime(label(pa,"raw_frame_utc")),pairRows);
    return html;
}
QString timelineRow(const QJsonObject &event) {
    const auto device=label(event,"device_utc"),host=label(event,"host_utc_estimated");
    const auto main=QStringLiteral("<time>%1</time><br><small>%2 · +%3 s%4</small>")
        .arg(shownTime(device.isEmpty()?host:device),device.isEmpty()?QStringLiteral("主机 UTC 换算"):QStringLiteral("设备 UTC"),
            QString::number(event.value("seconds_since_start").toDouble(),'f',6),
            device.isEmpty()?QString():QStringLiteral("<br>主机 %1").arg(shownTime(host)));
    return QStringLiteral("<tr data-ns='%1'><td>%2</td><td><time>%3</time></td><td>%4</td><td>%5<br><small>%6</small><details><summary>原始字段</summary><pre>%7</pre></details></td></tr>\n")
        .arg(event.value("host_mono_ns").toInteger()).arg(main,shownTime(label(event,"detected_host_utc_estimated")),
            label(event,"source"),label(event,"message"),label(event,"kind"),
            QString::fromUtf8(QJsonDocument(event.value("evidence").toObject()).toJson()).toHtmlEscaped());
}
}

bool writeSyncVerificationReport(const QString &path,const QJsonObject &snapshot,QString *error,
    const std::shared_ptr<VerificationEventLog> &events) {
    const auto base=path.endsWith(".json",Qt::CaseInsensitive)?path.left(path.size()-5):path;
    const auto eventPath=base+".events.jsonl";
    auto report=snapshot;
    report["timeline_file"]=QFileInfo(eventPath).fileName();
    if(events) {
        report["timeline_event_count"]=events->count;
        report["timeline_capture_error"]=events->error;
    }
    const auto bytes=QJsonDocument(report).toJson();
    const auto fail=[&](const QString &name,const QString &why){if(error)*error=name+": "+why;return false;};
    QSaveFile json(path),html(base+".html"),eventFile(eventPath);
    for(auto *file:{&json,&html,&eventFile})if(!file->open(QIODevice::WriteOnly))return fail(file->fileName(),file->errorString());
    if(json.write(bytes)!=bytes.size())return fail(path,json.errorString());

    const auto put=[&](const QString &text){const auto utf8=text.toUtf8();return html.write(utf8)==utf8.size();};
    if(!put(QStringLiteral(R"HTML(<!doctype html>
<html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>视频帧与曝光周期对应验证</title>
<style>
body{font:16px system-ui,sans-serif;max-width:1300px;margin:30px auto;padding:0 16px;color:#27364a}
table{border-collapse:collapse;width:100%}td,th{border:1px solid #d9e3ee;padding:8px;text-align:left;vertical-align:top}
th{background:#eef4fa}pre{white-space:pre-wrap;overflow-wrap:anywhere;font:13px monospace;background:#f5f7fa;padding:12px}
small{color:#536578}.timeline{overflow:auto;max-height:70vh}.timeline th{position:sticky;top:0}
time{white-space:nowrap;font-family:monospace}.warning{color:#a04420}input{padding:6px;min-width:20ch}
tbody tr:nth-child(even){background:#f8fafc}
</style>
)HTML"))||!put(summaryHtml(report)))return fail(html.fileName(),html.errorString());

    if(!put(QStringLiteral(R"HTML(<h2 id="events">异常时间线</h2>
<p>已记录 %2 条事件 · <a href="%1" download>下载逐条记录 JSONL</a></p>
<p>设备 UTC 来自原始帧或曝光报文。主机时刻以测试开始时的系统 UTC 和单调时钟差换算。缺失数据记录首次发现的时刻以及可核对的起止证据。</p>
)HTML").arg(QString::fromLatin1(QUrl::toPercentEncoding(QFileInfo(eventPath).fileName())),number(report,"timeline_event_count"))))return fail(html.fileName(),html.errorString());
    if(!report.value("timeline_capture_error").toString().isEmpty()&&
        !put(QStringLiteral("<p class='warning'>异常采集发生错误：%1</p>").arg(label(report,"timeline_capture_error"))))
        return fail(html.fileName(),html.errorString());
    if(!put(QStringLiteral(R"HTML(<p><label>筛选记录 <input id="filter" type="search" placeholder="通道、帧号、错误类型或时间"></label> <span id="visible"></span></p>
<div class="timeline"><table><thead><tr><th><button id="sort" type="button" title="按主机接收时序排列">发生时刻 / 相对开始</button></th>
<th>检测时刻（主机 UTC）</th><th>来源</th><th>发生的事情和证据</th></tr></thead><tbody id="timeline">
)HTML")))return fail(html.fileName(),html.errorString());

    qint64 count=0;
    if(events&&events->file.isOpen()) {
        if(!events->file.flush())return fail(eventPath,events->file.errorString());
        QFile source(events->file.fileName());
        if(!source.open(QIODevice::ReadOnly))return fail(eventPath,source.errorString());
        while(!source.atEnd()) {
            const auto line=source.readLine();
            const auto event=QJsonDocument::fromJson(line).object();
            if(event.isEmpty())return fail(eventPath,QStringLiteral("异常日志含无法读取的记录"));
            if(eventFile.write(line)!=line.size())return fail(eventPath,eventFile.errorString());
            if(!put(timelineRow(event)))return fail(html.fileName(),html.errorString());
            ++count;
        }
        if(count!=events->count)return fail(eventPath,QStringLiteral("异常日志条数不一致"));
    }
    if(!count&&!put(QStringLiteral("<tr><td colspan='4'>本报告没有可定位的异常事件。</td></tr>")))
        return fail(html.fileName(),html.errorString());
    if(!put(QStringLiteral(R"HTML(</tbody></table></div>
<details><summary>完整核对摘要（JSON）</summary><pre>%1</pre></details>
<script>
(() => {
  const body = document.getElementById('timeline');
  const input = document.getElementById('filter');
  const out = document.getElementById('visible');
  const rows = Array.from(body.querySelectorAll('tr[data-ns]'));
  function filter() {
    const query = input.value.trim().toLowerCase();
    let n = 0;
    for (const row of rows) {
      row.hidden = Boolean(query) && !row.textContent.toLowerCase().includes(query);
      if (!row.hidden) n++;
    }
    out.textContent = n + ' / ' + rows.length + ' 条';
  }
  let ascending = true;
  document.getElementById('sort').addEventListener('click', () => {
    rows.sort((a,b) => {
      const l = BigInt(a.dataset.ns), r = BigInt(b.dataset.ns);
      return (l < r ? -1 : l > r ? 1 : 0) * (ascending ? 1 : -1);
    });
    const fragment = document.createDocumentFragment();
    for (const row of rows) fragment.append(row);
    body.append(fragment);
    ascending = !ascending;
  });
  input.addEventListener('input', filter);
  filter();
})();
</script></html>
)HTML").arg(QString::fromUtf8(bytes).toHtmlEscaped())))return fail(html.fileName(),html.errorString());
    for(auto *file:{&eventFile,&html,&json})if(!file->commit())return fail(file->fileName(),file->errorString());
    return true;
}
