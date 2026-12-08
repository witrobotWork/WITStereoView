#pragma once
#include "protocols.h"
#include <QAbstractTableModel>
#include <deque>

// Typed, bounded history. Cells are formatted only when a view requests them.
// No QTableWidgetItem allocation or whole-table rebuild during acquisition.
class TimelineEvents final : public QAbstractTableModel {
public:
    explicit TimelineEvents(QObject *parent=nullptr):QAbstractTableModel(parent) {}
    static constexpr int Capacity=10000;
    int rowCount(const QModelIndex &parent={}) const override;
    int columnCount(const QModelIndex &parent={}) const override {return parent.isValid()?0:6;}
    QVariant data(const QModelIndex &index,int role=Qt::DisplayRole) const override;
    QVariant headerData(int section,Qt::Orientation orientation,int role=Qt::DisplayRole) const override;
    void append(const QVector<QJsonObject> &edges,const QVector<Protocol::FrameMetadata> &frames);
    void clear();
    void setPaused(bool paused);
    void setEpoch2000(bool enabled);
    bool isPaused() const {return m_paused;}
    quint64 revision() const {return m_revision;}
private:
    struct Row {
        qint64 hostNs=0,utcUs=0;
        quint64 sequence=0,ticks=0;
        quint32 epoch=0;
        int channel=-1;
        bool rising=false,utcValid=false,sequenceValid=false,replay=false,simulated=false;
        Protocol::FrameMetadata frame;
    };
    const std::deque<Row> &rows() const {return m_paused?m_frozen:m_live;}
    std::deque<Row> m_live,m_frozen;
    bool m_paused=false,m_epoch2000=true;
    bool m_haveEpoch=false;
    quint32 m_epoch=0;
    quint64 m_revision=0;
};
