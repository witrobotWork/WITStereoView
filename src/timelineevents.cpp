#include "timelineevents.h"
#include <QColor>
#include <algorithm>

int TimelineEvents::rowCount(const QModelIndex &parent) const {return parent.isValid()?0:int(rows().size());}
QVariant TimelineEvents::headerData(int section,Qt::Orientation orientation,int role) const {
    if(role!=Qt::DisplayRole) return {};
    if(orientation==Qt::Vertical) return section+1;
    static const QStringList names={QStringLiteral("事件"),QStringLiteral("序号"),
        QStringLiteral("设备 UTC（微秒）"),QStringLiteral("UTC 整数 μs"),
        QStringLiteral("MCU 计时 μs"),QStringLiteral("来源 / 状态")};
    return section>=0&&section<names.size()?QVariant(names[section]):QVariant();
}
QVariant TimelineEvents::data(const QModelIndex &index,int role) const {
    if(!index.isValid()||index.row()<0||index.row()>=rowCount()||index.column()<0||index.column()>=6) return {};
    const auto &row=rows()[index.row()];
    if(role==Qt::ForegroundRole) return QColor(row.channel==0?"#52d6fa":row.channel==1?"#ffbf69":"#79ed9b");
    // Timestamp cells are read directly; floating tooltips obscure nearby rows.
    if(role!=Qt::DisplayRole) return {};
    const qint64 stamp=row.channel<0?row.frame.unixUs(m_epoch2000):row.utcUs;
    switch(index.column()) {
    case 0: return row.channel<0?QStringLiteral("视频帧"):
        QStringLiteral("%1 · %2").arg(row.channel==0?"PA15 / STROBE2":"PB3 / STROBE1",
            row.rising?QStringLiteral("上升沿 ↑"):QStringLiteral("下降沿 ↓"));
    case 1: return row.sequenceValid?QString::number(row.sequence):QStringLiteral("本地 #%1").arg(row.frame.localIndex);
    case 2: return row.utcValid?Protocol::utcText(stamp):QStringLiteral("无有效逐事件 UTC");
    case 3: return row.utcValid?QString::number(stamp):QStringLiteral("—");
    case 4: return row.channel<0?QStringLiteral("—"):
        QStringLiteral("%1.%2").arg(row.ticks/8).arg((row.ticks%8)*125,3,10,QChar('0'));
    case 5: return row.channel<0?(row.frame.source.isEmpty()?QStringLiteral("无帧时间字段"):row.frame.source):
        row.replay?QStringLiteral("文件回放"):row.simulated?QStringLiteral("模拟 UTC"):QStringLiteral("MCU");
    }
    return {};
}
void TimelineEvents::append(const QVector<QJsonObject> &edges,const QVector<Protocol::FrameMetadata> &frames) {
    QVector<Row> batch; batch.reserve(edges.size()+frames.size());
    for(const auto &edge:edges) {
        Row row; row.channel=edge.value("channel").toInt(-1); if(row.channel<0||row.channel>1) continue;
        row.hostNs=edge.value("host_mono_ns").toInteger(); row.utcUs=edge.value("utc_unix_us").toInteger();
        row.utcValid=edge.value("utc_valid").toBool(); row.sequence=quint64(edge.value("seq").toInteger()); row.sequenceValid=true;
        row.ticks=edge.value("mcu_ticks").toString().toULongLong(); row.rising=edge.value("rising").toBool();
        row.epoch=quint32(edge.value("epoch").toInteger());
        row.replay=edge.value("receive_source")=="file_replay"; row.simulated=edge.value("simulated").toBool();
        batch.append(std::move(row));
    }
    for(const auto &frame:frames) {
        Row row; row.frame=frame; row.hostNs=frame.receivedNs; row.utcValid=frame.frameTimeValid&&!frame.referenceOnly;
        row.sequence=frame.sequence; row.sequenceValid=frame.sequenceValid; batch.append(std::move(row));
    }
    std::stable_sort(batch.begin(),batch.end(),[](const Row &a,const Row &b){return a.hostNs<b.hostNs;});
    for(auto &row:batch) {
        if(row.channel>=0) {
            if(m_haveEpoch&&row.epoch!=m_epoch) clear();
            m_haveEpoch=true; m_epoch=row.epoch;
        }
        const auto at=std::upper_bound(m_live.begin(),m_live.end(),row.hostNs,[](qint64 ns,const Row &r){return ns<r.hostNs;});
        const int position=int(std::distance(m_live.begin(),at));
        if(!m_paused) beginInsertRows({},position,position);
        m_live.insert(at,std::move(row));
        if(!m_paused) endInsertRows();
    }
    const int excess=qMax(0,int(m_live.size())-Capacity);
    if(excess) {
        if(!m_paused) beginRemoveRows({},0,excess-1);
        m_live.erase(m_live.begin(),m_live.begin()+excess);
        if(!m_paused) endRemoveRows();
    }
    if(!batch.isEmpty()&&!m_paused) ++m_revision;
}
void TimelineEvents::clear() {beginResetModel(); m_live.clear(); m_frozen.clear(); m_haveEpoch=false; ++m_revision; endResetModel();}
void TimelineEvents::setPaused(bool paused) {
    if(paused==m_paused) return;
    beginResetModel(); if(paused) m_frozen=m_live; else m_frozen.clear(); m_paused=paused; ++m_revision; endResetModel();
}
void TimelineEvents::setEpoch2000(bool enabled) {
    if(enabled==m_epoch2000) return;
    m_epoch2000=enabled; ++m_revision;
    if(rowCount()) emit dataChanged(index(0,2),index(rowCount()-1,3));
}
