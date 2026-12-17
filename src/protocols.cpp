#include "protocols.h"
#include <QtEndian>
#include <QDateTime>
#include <QTimeZone>
#include <QFile>
#include <QRegularExpression>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace {
quint8 u8(QByteArrayView b,qsizetype at) {return quint8(b[at]);}
quint16 u16(QByteArrayView b,qsizetype at) {return qFromLittleEndian<quint16>(b.data()+at);}
quint32 u32(QByteArrayView b,qsizetype at) {return qFromLittleEndian<quint32>(b.data()+at);}
quint64 u64(QByteArrayView b,qsizetype at) {return qFromLittleEndian<quint64>(b.data()+at);}
qint16 i16(QByteArrayView b,qsizetype at) {return qint16(u16(b,at));}
double f32(QByteArrayView b,qsizetype at) {
    const quint32 bits=u32(b,at); float value; std::memcpy(&value,&bits,sizeof(value)); return value;
}
bool validUtc(quint64 utc) {return utc>=946684800000000ULL&&utc<4102444800000000ULL;}
QJsonArray triple(QByteArrayView b,int at,double scale) {return {i16(b,at)/scale,i16(b,at+2)/scale,i16(b,at+4)/scale};}
QString channelName(int ch) {return ch==0?QStringLiteral("PA15 / STROBE2"):ch==1?QStringLiteral("PB3 / STROBE1"):QStringLiteral("CH%1").arg(ch);}
qint64 dateUs(int year,int month,int day,int hour,int minute,int second,const QString &fraction) {
    const QDate date(year,month,day); const QTime time(hour,minute,second);
    if(!date.isValid()||!time.isValid()) return -1;
    return QDateTime(date,time,QTimeZone::UTC).toSecsSinceEpoch()*1000000+fraction.leftJustified(6,'0').toLongLong();
}
}
namespace Protocol {
qint64 monotonicNs() {return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
QString utcText(qint64 us) {
    if(us<0) return QStringLiteral("无效");
    return QDateTime::fromSecsSinceEpoch(us/1000000,QTimeZone::UTC).toString("yyyy-MM-dd HH:mm:ss")+
        QStringLiteral(".%1Z").arg(us%1000000,6,10,QChar('0'));
}
QString utcNanosecondsText(qint64 ns) {
    if(ns<0) return QStringLiteral("无效");
    return utcText(ns/1000).chopped(1)+QStringLiteral("%1Z").arg(ns%1000,3,10,QChar('0'));
}
quint16 crc16(QByteArrayView bytes) {
    static const auto table=[] {
        std::array<quint16,256> values{};
        for(int value=0;value<256;++value) {
            quint16 crc=quint16(value<<8);
            for(int bit=0;bit<8;++bit) crc=crc&0x8000?quint16((crc<<1)^0x1021):quint16(crc<<1);
            values[value]=crc;
        }
        return values;
    }();
    quint16 crc=0xffff;
    for(char c:bytes) crc=quint16((crc<<8)^table[quint8((crc>>8)^quint8(c))]);
    return crc;
}
void SerialDecoder::resetClock() {
    ++epoch; m_haveImu=false; m_haveUptime=false; m_tickWrap=0; m_haveEdge.fill(false);
    m_recentEdges={};m_nextRecentEdge={};
    m_vio={};m_vioInfo={};m_gpioDiag={};
}
void SerialDecoder::rememberFault(QJsonObject event) {
    event["event_index"]=qint64(++faultEvents);m_faults.append(event);
    while(m_faults.size()>32)m_faults.removeAt(0);
}
QVector<QJsonObject> SerialDecoder::feed(QByteArrayView bytes,qint64 receivedNs) {
    m_buffer.append(bytes.data(),bytes.size());
    QVector<QJsonObject> out;
    if(m_buffer.size()>2*1024*1024) {
        const auto drop=m_buffer.size()-1024*1024;skipped+=drop;
        rememberFault({{"kind","decoder_buffer_drop"},{"host_mono_ns",receivedNs},{"stream_offset",qint64(m_streamOffset)},{"bytes",qint64(drop)}});
        m_buffer.remove(0,drop);m_streamOffset+=quint64(drop);
    }
    qsizetype cursor=0;
    while(m_buffer.size()-cursor>=2) {
        const QByteArrayView view(m_buffer.constData()+cursor,m_buffer.size()-cursor);
        const auto header=u16(view,0); int size=0;
        if(header==0x56aa||header==0x55aa) size=36;
        else if(header==0x5aa5||header==0x5ba5||header==0x60a5||header==0x61a5||header==0x62a5||header==0x63a5||header==0x64a5) {
            if(view.size()<4) break;
            if(header==0x5aa5&&u8(view,2)>=1&&u8(view,2)<=3&&u8(view,3)==112) size=112;
            if(header==0x5aa5&&u8(view,2)==4&&u8(view,3)==116) size=116;
            if(header==0x5aa5&&u8(view,2)==5&&u8(view,3)==192) size=192;
            if(header==0x5aa5&&u8(view,2)==6&&u8(view,3)==216) size=216;
            if(header==0x5ba5&&u8(view,2)==1&&u8(view,3)==36) size=36;
            if(header==0x60a5&&u8(view,2)==1&&u8(view,3)==30) size=30;
            if(header==0x60a5&&u8(view,2)==2&&u8(view,3)==38) size=38;
            if((header==0x61a5||header==0x62a5)&&u8(view,2)==1&&u8(view,3)==34) size=34;
            if(header==0x63a5&&u8(view,2)==1&&u8(view,3)==66) size=66;
            if(header==0x64a5&&u8(view,2)==1&&u8(view,3)==44) size=44;
            if(!size) {++cursor; ++skipped; continue;}
        } else {++cursor; ++skipped; continue;}
        if(view.size()<size) break;
        const auto raw=view.first(size);
        const auto calculated=crc16(raw.first(size-2)),received=u16(raw,size-2);
        if(calculated!=received) {
            ++badCrc;
            rememberFault({{"kind","crc_candidate_failed"},{"host_mono_ns",receivedNs},{"stream_offset",qint64(m_streamOffset+quint64(cursor))},
                {"candidate_size",size},{"crc_calculated",calculated},{"crc_received",received},
                {"previous_valid_hex",QString::fromLatin1(m_lastValidRaw.toHex())},
                {"received_window_hex",QString::fromLatin1(view.first(qMin(view.size(),qsizetype(1024))).toByteArray().toHex())},
                {"note","CRC failures count candidates during resynchronization, not confirmed missing video frames"}});
            ++cursor;continue;
        }
        cursor+=size;
        const auto rawBytes=raw.toByteArray();
        QJsonObject r{{"host_mono_ns",receivedNs},{"raw_hex",QString::fromLatin1(rawBytes.toHex())},{"crc_valid",true}};
        if(header==0x5aa5) {
            const quint32 uptime=u32(raw,4);
            if(m_haveUptime&&uptime<m_lastUptime&&m_lastUptime-uptime<0x80000000U) resetClock();
            m_haveUptime=true; m_lastUptime=uptime;
            m_temperatureScale=u8(raw,2)>=2?128.0:132.48;
            r["kind"]="status"; r["version"]=u8(raw,2);
            const char *names[]={"uptime_ms","capture_tick_hz","core_hz","pps_count","rmc_dma_count","utc_fault","imu_samples","imu_overruns","imu_tx_busy","uart0_rx_bytes_or_v1_clock_error"};
            for(int i=0;i<10;++i) r[names[i]]=qint64(u32(raw,4+i*4));
            r["report_drops"]=u16(raw,size>=192?188:size==116?112:108);
            if(size>=116) r["camera_power_status"]=qint64(u32(raw,108));
            if(size>=192) {
                const char *names[]={"firmware_build","reset_flags_raw","tx_queue_packed","dma_errors","dma_stalls",
                    "dma_discarded_bytes","tx_enqueued_bytes","dma_handed_bytes","tx_busy_records","capture_queue0_packed",
                    "capture_queue1_packed","same_level_irqs0","same_level_irqs1","repending_irqs0","repending_irqs1",
                    "imu_startup_irqs_ignored","main_loop_max_ticks","imu_spi_errors","imu_init_attempts"};
                QJsonObject diagnostic;for(int i=0;i<19;++i)diagnostic[names[i]]=qint64(u32(raw,112+i*4));
                const auto version=u32(raw,112),reset=u32(raw,116),queue=u32(raw,120);
                diagnostic["firmware_version"]=QStringLiteral("%1.%2.%3").arg((version>>16)&255).arg((version>>8)&255).arg(version&255);
                diagnostic["tx_queue_bytes"]=int(queue&65535);diagnostic["tx_peak_queue_bytes"]=int(queue>>16);
                QJsonArray causes;const char *labels[]={"V12 domain power","option-byte loader","NRST pin","power reset","software reset","free watchdog","window watchdog","low-power reset"};
                const int bits[]={23,25,26,27,28,29,30,31};
                for(int i=0;i<8;++i)if(reset&(quint32(1)<<bits[i]))causes.append(QString::fromLatin1(labels[i]));
                diagnostic["reset_causes"]=causes;diagnostic["main_loop_max_us"]=u32(raw,176)/8.0;
                if(size==216) {
                    const char *extra[]={"fusion_max_ticks","imu_read_max_ticks","fusion_timing_rejects","fusion_updates","imu_gap_events"};
                    for(int i=0;i<5;++i)diagnostic[extra[i]]=qint64(u32(raw,192+i*4));
                }
                r["diagnostics"]=diagnostic;
            }
            QJsonArray channels; const double hz=u32(raw,8);
            const char *fields[]={"status","period_ticks","high_ticks","edges","cycles","invalid","overruns","level"};
            for(int ch=0;ch<2;++ch) {
                QJsonObject c{{"name",channelName(ch)}};
                for(int i=0;i<8;++i) c[fields[i]]=qint64(u32(raw,44+ch*32+i*4));
                const double period=c["period_ticks"].toDouble(),high=c["high_ticks"].toDouble();
                const bool valid=c["status"].toInt()==2&&hz>0&&period>0;
                c["valid"]=valid;
                if(valid) {c["frequency_hz"]=hz/period; c["period_us"]=period*1e6/hz; c["high_us"]=high*1e6/hz; c["duty_percent"]=high*100/period;}
                channels.append(c);
            }
            r["channels"]=channels;
        } else if(header==0x5ba5) {
            const int ch=u8(raw,6),flags=u8(raw,7); const quint16 seq=u16(raw,4); const quint64 ticks=u64(raw,8),utc=u64(raw,16);
            if(ch>1||(flags&~7)) {skipped+=size; continue;}
            bool repeated=false;
            for(const auto &previous:m_recentEdges[ch])if(previous==rawBytes){repeated=true;break;}
            int gap=0;
            if(repeated) {
                ++duplicates;++edgeDuplicates;r["duplicate"]=true;
            } else {
                if(m_haveEdge[ch]&&ticks<m_edgeTicks[ch])resetClock();
                if(m_haveEdge[ch]) {r["sequence_previous"]=m_edgeSeq[ch];const quint16 delta=quint16(seq-m_edgeSeq[ch]); if(!delta) {++duplicates; ++edgeDuplicates;} else if(delta<0x8000) {gap=delta-1; edgeMissing+=gap;} else resetClock();}
                m_haveEdge[ch]=true; m_edgeSeq[ch]=seq; m_edgeTicks[ch]=ticks;
                auto &recent=m_recentEdges[ch];auto &next=m_nextRecentEdge[ch];
                recent[next]=rawBytes;next=(next+1)%recent.size();
            }
            const bool valid=(flags&2)&&validUtc(utc);
            r["kind"]="edge"; r["seq"]=seq; r["channel"]=ch; r["pin"]=channelName(ch); r["flags"]=flags;
            r["rising"]=(flags&1)!=0; r["mcu_ticks"]=QString::number(ticks); r["device_time_us"]=double(ticks)/8.0;
            r["device_time_us_exact"]=QStringLiteral("%1.%2").arg(ticks/8).arg((ticks%8)*125,3,10,QChar('0'));
            r["utc_valid"]=valid; r["utc_unix_us_raw"]=QString::number(utc);
            if(valid) {r["utc_unix_us"]=qint64(utc); if(m_formatUtc) r["utc"]=utcText(qint64(utc));}
            r["simulated"]=(flags&4)!=0; r["sequence_gap"]=gap;
            r["uart_dropped"]=qint64(u32(raw,24)); r["capture_overruns"]=qint64(u32(raw,28));
        } else if(header==0x60a5||header==0x61a5||header==0x62a5||header==0x63a5) {
            const int type=(header>>8)-0x60;
            const quint16 seq=u16(raw,4),flags=u16(raw,6);
            const quint64 stamp=u64(raw,8);
            bool repeated=false;
            for(const auto &previous:m_vio[type].recent)if(previous==rawBytes){repeated=true;break;}
            // Compare within a type: temperature and decimated attitude can
            // legitimately arrive with an older sample time than raw IMU.
            if(!repeated&&m_vio[type].have&&stamp<m_vio[type].stamp)resetClock();
            auto &stream=m_vio[type];
            auto &missing=type==0?imuMissing:type==1?attitudeMissing:type==2?infoMissing:biasMissing;
            auto &dups=type==0?imuDuplicates:type==1?attitudeDuplicates:type==2?infoDuplicates:biasDuplicates;
            int gap=0;
            if(repeated) {++duplicates;++dups;r["duplicate"]=true;}
            else {
                if(stream.have) {
                    r["sequence_previous"]=stream.seq;
                    const quint16 delta=quint16(seq-stream.seq);
                    if(!delta) {++duplicates;++dups;r["duplicate"]=true;}
                    else if(delta<0x8000) {gap=delta-1;missing+=gap;}
                    else r["sequence_discontinuity"]=true; // ambiguous > half a sequence wrap, not proof of reboot
                    if(stamp==stream.stamp)r["timestamp_nonincreasing"]=true;
                }
                stream.have=true;stream.seq=seq;stream.stamp=stamp;
                stream.recent[stream.next]=rawBytes;stream.next=(stream.next+1)%stream.recent.size();
            }
            r["kind"]=type==0?"imu":type==1?"attitude":type==2?"imu_info":"imu_bias";
            const int wireVersion=u8(raw,2);
            r["protocol_version"]=type==0?4:1;r["wire_version"]=wireVersion;
            r["seq"]=seq;r["flags"]=flags;r["sequence_gap"]=gap;
            r["time_domain"]="mcu_monotonic";r["mcu_timestamp_us"]=QString::number(stamp);
            // Exact decimal text covers all u64 values; the legacy plotting
            // API uses signed qint64, never a floating-point Unix conversion.
            if(stamp<=quint64(std::numeric_limits<qint64>::max()))r["device_time_us"]=qint64(stamp);
            r["utc_valid"]=false;r["simulated"]=false;
            if(type==0) {
                r["flags_valid"]=(flags&~(wireVersion==2?63:15))==0;
                r["data_valid"]=bool(flags&1)&&r["flags_valid"].toBool();
                r["drdy_timestamp_valid"]=bool(flags&2);r["saturated"]=bool(flags&4);r["acquisition_gap"]=bool(flags&8);
                if(wireVersion==2) {
                    const quint64 sampleUtc=u64(raw,28);
                    const bool utcValid=(flags&16)&&r["flags_valid"].toBool()&&validUtc(sampleUtc);
                    r["utc_unix_us_raw"]=QString::number(sampleUtc);
                    r["utc_valid"]=utcValid;r["simulated"]=bool(flags&32);
                    r["utc_source"]=(flags&32)?"gd32_pps_rmc_simulated":"external_or_unspecified";
                    if(utcValid) {
                        r["utc_unix_us"]=qint64(sampleUtc);
                        if(m_formatUtc)r["utc"]=utcText(qint64(sampleUtc));
                    }
                }
                r["accel_raw"]=triple(raw,16,1);r["gyro_raw"]=triple(raw,22,1);
                r["accel_g"]=triple(raw,16,8192);r["gyro_dps"]=triple(raw,22,65.5);
                r["accel_mps2"]=triple(raw,16,8192.0/9.80665);
                r["gyro_radps"]=triple(raw,22,65.5*180.0/3.14159265358979323846);
                if(!m_vioInfo.isEmpty()&&m_vioInfo["mcu_timestamp_us"].toString().toULongLong()<=stamp) {
                    for(const auto &key:{"temperature_c","temperature_valid","temperature_timestamp_us","config_verified","odr_hz",
                                         "accel_range_g","gyro_range_dps","raw_output_hz","attitude_output_hz","calibration_version","algorithm_id"})
                        if(m_vioInfo.contains(key))r[key]=m_vioInfo[key];
                    r["info_seq"]=m_vioInfo["seq"];
                }
            } else if(type==1) {
                QJsonArray q;bool finite=true;double norm2=0;
                for(int i=0;i<4;++i) {
                    const double value=f32(raw,16+i*4);
                    // JSON has no NaN/Inf: null plus raw_hex retains evidence.
                    q.append(std::isfinite(value)?QJsonValue(value):QJsonValue(QJsonValue::Null));
                    finite&=std::isfinite(value);norm2+=value*value;
                }
                r["q_wxyz"]=q;r["quaternion_finite"]=finite;
                if(finite)r["quaternion_norm"]=std::sqrt(norm2);
                r["flags_valid"]=(flags&~7)==0;r["initialized"]=bool(flags&2);r["bias_compensated"]=bool(flags&4);
                const bool normValid=finite&&std::abs(norm2-1)<0.01;
                r["quaternion_norm_valid"]=normValid;
                r["valid"]=bool(flags&1)&&bool(flags&2)&&r["flags_valid"].toBool()&&normValid;
                r["rotation_convention"]="Hamilton wxyz; v_W=R(q_WB)v_B; W +Z up; yaw unreferenced";
            } else if(type==3) {
                r["flags_valid"]=(flags&~7)==0;
                QJsonArray bias,mean,variance;
                for(int i=0;i<3;++i) {
                    bias.append(qint64(qint32(u32(raw,16+i*4))));
                    mean.append(qint64(qint32(u32(raw,28+i*4))));
                    variance.append(qint64(u32(raw,40+i*4)));
                    r[QString("bias_%1_dps").arg(QString("xyz")[i])]=qint32(u32(raw,16+i*4))/128.0/65.5;
                }
                r["bias_raw_q7"]=bias;r["mean_raw_q7"]=mean;r["variance_raw"]=variance;
                r["bias_state"]=u8(raw,52);r["reject_reason"]=u8(raw,53);
                r["manual_calibration"]=u8(raw,54);r["axis_mask"]=u8(raw,55);
                r["bias_updates"]=qint64(u32(raw,56));r["temperature_c"]=i16(raw,60)/100.0;
                r["quiet_windows"]=u16(raw,62);
            } else {
                r["flags_valid"]=(flags&~3)==0;
                r["temperature_valid"]=bool(flags&1)&&r["flags_valid"].toBool();
                r["temperature_raw_centidegrees"]=i16(raw,16);
                if(r["temperature_valid"].toBool())r["temperature_c"]=i16(raw,16)/100.0;
                r["temperature_timestamp_us"]=QString::number(stamp);
                r["config_verified"]=bool(flags&2)&&r["flags_valid"].toBool();
                const char *keys[]={"accel_range_g","gyro_range_dps","odr_hz","raw_output_hz","attitude_output_hz","calibration_version","algorithm_id"};
                for(int i=0;i<7;++i)r[keys[i]]=u16(raw,18+i*2);
                if(!repeated)m_vioInfo=r;
            }
        } else if(header==0x64a5) {
            const quint16 seq=u16(raw,4),flags=u16(raw,6);const quint64 stamp=u64(raw,8);
            bool repeated=false;
            for(const auto &old:m_gpioDiag.recent)if(old==rawBytes){repeated=true;break;}
            // GPIO snapshots have their own cadence; never compare them with
            // raw IMU to infer a clock reset.
            if(!repeated&&m_gpioDiag.have&&stamp<m_gpioDiag.stamp)resetClock();
            int gap=0;
            if(repeated) {++duplicates;++gpioDiagDuplicates;r["duplicate"]=true;}
            else {
                if(m_gpioDiag.have) {
                    const auto delta=quint16(seq-m_gpioDiag.seq);
                    if(delta>0&&delta<0x8000){gap=delta-1;gpioDiagMissing+=gap;}
                    else if(delta==0){++duplicates;++gpioDiagDuplicates;r["duplicate"]=true;}
                    else r["sequence_discontinuity"]=true;
                }
                m_gpioDiag.have=true;m_gpioDiag.seq=seq;m_gpioDiag.stamp=stamp;
                m_gpioDiag.recent[m_gpioDiag.next]=rawBytes;m_gpioDiag.next=(m_gpioDiag.next+1)%m_gpioDiag.recent.size();
            }
            r["kind"]="gpio_input_diag";r["wire_version"]=1;r["seq"]=seq;r["flags"]=flags;r["sequence_gap"]=gap;
            r["time_domain"]="mcu_monotonic";r["mcu_timestamp_us"]=QString::number(stamp);
            r["utc_valid"]=false;r["valid"]=bool(flags&1)&&(flags&~1)==0;
            r["pb4_rising"]=qint64(u32(raw,16));r["pb4_falling"]=qint64(u32(raw,20));
            r["pa8_rising"]=qint64(u32(raw,24));r["pa8_falling"]=qint64(u32(raw,28));
            r["pa8_max_poll_us"]=qint64(u32(raw,32));r["pb4_level"]=bool(u8(raw,36)&1);r["pa8_level"]=bool(u8(raw,36)&2);
            r["mode"]=u8(raw,37);r["pb4_same_level_irqs"]=qint64(u32(raw,38));
        } else {
            const quint16 seq=u16(raw,2); const quint32 tick=u32(raw,4);
            if(m_haveImu&&tick<m_lastTick) {if(m_lastTick-tick>0x80000000U) m_tickWrap+=quint64(1)<<32; else resetClock();}
            int gap=0;
            if(m_haveImu) {r["sequence_previous"]=m_lastSeq;const quint16 delta=quint16(seq-m_lastSeq); if(!delta) {++duplicates; ++imuDuplicates;} else if(delta<0x8000) {gap=delta-1; imuMissing+=gap;} else resetClock();}
            m_haveImu=true; m_lastSeq=seq; m_lastTick=tick;
            r["kind"]="imu"; r["seq"]=seq; r["device_tick_100us"]=qint64(tick); r["device_time_us"]=qint64((m_tickWrap+tick)*100);
            r["sequence_gap"]=gap; r["accel_g"]=triple(raw,8,8192.0); r["gyro_dps"]=triple(raw,14,65.5);
            r["temperature_c"]=i16(raw,28)/(header==0x56aa?128.0:m_temperatureScale)+25;
            const quint64 utc=u64(raw,20); const int flags=u16(raw,30);
            const bool valid=header==0x56aa&&(flags&1)&&validUtc(utc);
            r["utc_valid"]=valid; r["protocol_version"]=header==0x56aa?3:2;
            if(header==0x56aa) {
                r["utc_unix_us_raw"]=QString::number(utc); r["flags"]=flags; r["odr_hz"]=u16(raw,32);
                r["simulated"]=(flags&2)!=0; r["drdy_timestamp_valid"]=(flags&4)!=0;
                if(valid) {r["utc_unix_us"]=qint64(utc); if(m_formatUtc) r["utc"]=utcText(qint64(utc));}
            } else {r["legacy_camera_ticks"]=QJsonArray{qint64(u32(raw,20)),qint64(u32(raw,24))}; r["legacy_camera_counts"]=QJsonArray{u16(raw,30),u16(raw,32)};}
        }
        r["epoch"]=qint64(epoch);
        if(r.value("sequence_gap").toInt()>0) {
            auto fault=r;fault["kind"]="sequence_gap";fault["record_kind"]=r.value("kind");
            fault["previous_valid_hex"]=QString::fromLatin1(m_lastValidRaw.toHex());
            fault["stream_offset"]=qint64(m_streamOffset+quint64(cursor)-quint64(size));rememberFault(fault);
        }
        m_lastValidRaw=rawBytes;out.append(r);
    }
    if(cursor){m_buffer.remove(0,cursor);m_streamOffset+=quint64(cursor);}
    return out;
}

qint64 FrameMetadata::unixUs(bool epoch2000) const {
    if(source=="JPEG APP0 / AVI1 / PPS1") return (qint64(ppsSeconds)+(epoch2000?946684800LL:0LL))*1000000+subUs;
    return asciiUnixUs;
}
QJsonObject FrameMetadata::json(bool epoch2000) const {
    QJsonObject r{{"host_mono_ns",receivedNs},{"local_receive_index",qint64(localIndex)},{"capture_session",qint64(captureSession)},{"source",source},{"parse_state",state},
        {"sequence_valid",sequenceValid},{"frame_time_valid",frameTimeValid},{"reference_only",referenceOnly},{"sample_valid",sampleValid},
        {"sample_validation_error",sampleValidationError},
        {"app0_count",app0Count},{"uvc_payload_header_available",false},{"media_time_100ns",mediaTime100ns}};
    if(sequenceValid) r["device_frame_seq"]=qint64(sequence);
    if(frameTimeValid||referenceOnly) {r["device_unix_us"]=unixUs(epoch2000); r["device_utc"]=utcText(unixUs(epoch2000));}
    if(source=="JPEG APP0 / AVI1 / PPS1") {r["pps_seconds"]=qint64(ppsSeconds); r["pps_sub_us"]=qint64(subUs); r["pps_epoch"]=epoch2000?"2000":"unix"; r["exposure_event_confirmed"]=false;}
    QJsonArray parts; for(const auto &b:app0) parts.append(QString::fromLatin1(b.toHex())); r["app0_hex"]=parts;
    return r;
}
QString FrameMetadata::previewText(bool epoch2000) const {
    return QStringLiteral("帧号：%1\n%2").arg(sequenceValid?QString::number(sequence):QStringLiteral("未提供"),
        frameTimeValid?utcText(unixUs(epoch2000)):referenceOnly?QStringLiteral("仅 PPS 秒参考"):QStringLiteral("设备时间：未提供"));
}
bool mjpgSampleComplete(QByteArrayView jpeg) {
    return mjpgSampleIssue(jpeg).isEmpty();
}
QString mjpgSampleIssue(QByteArrayView jpeg) {
    if(jpeg.size()<256) return QStringLiteral("sample_too_short");
    const auto *p=reinterpret_cast<const uchar*>(jpeg.data());
    if(p[0]!=0xff||p[1]!=0xd8) return QStringLiteral("missing_soi");
    if(p[jpeg.size()-2]!=0xff||p[jpeg.size()-1]!=0xd9) return QStringLiteral("missing_terminal_eoi");
    // APP/DQT/DHT/COM payloads are length-delimited binary data. Never scan
    // inside them for markers: a PPS1 timestamp can legitimately contain FFDA.
    qsizetype at=2;
    bool haveSof=false,haveScan=false,inScan=false;
    qsizetype scanBytes=0;
    while(at+1<jpeg.size()) {
        if(inScan) {
            while(at<jpeg.size()&&p[at]!=0xff) {++at;++scanBytes;}
            if(at+1>=jpeg.size())return QStringLiteral("truncated_scan");
            const auto start=at;
            while(at<jpeg.size()&&p[at]==0xff)++at;
            if(at>=jpeg.size())return QStringLiteral("truncated_scan_marker");
            const auto marker=p[at];
            if(marker==0||(marker>=0xd0&&marker<=0xd7)) {++at;++scanBytes;continue;}
            if(!scanBytes)return QStringLiteral("empty_scan");
            inScan=false;at=start;
        }
        if(p[at]!=0xff)return QStringLiteral("invalid_header_marker");
        while(at<jpeg.size()&&p[at]==0xff)++at;
        if(at>=jpeg.size())return QStringLiteral("truncated_header_marker");
        const uchar marker=p[at++];
        if(marker==0xda&&!haveSof)return QStringLiteral("scan_before_sof");
        if(marker==0xd9) {
            if(!haveSof)return QStringLiteral("missing_sof");
            if(!haveScan)return QStringLiteral("missing_scan");
            return at==jpeg.size()?QString():QStringLiteral("data_after_eoi");
        }
        if(marker==0||marker==0xd8||(marker>=0xd0&&marker<=0xd7))return QStringLiteral("unexpected_header_marker");
        if(marker==1)continue;
        if(at+2>jpeg.size())return QStringLiteral("truncated_segment_length");
        const qsizetype length=(qsizetype(p[at])<<8)|p[at+1];
        if(length<2)return QStringLiteral("invalid_segment_length");
        if(length>jpeg.size()-at)return QStringLiteral("truncated_header_segment");
        if(marker==0xc0||marker==0xc1||marker==0xc2) {
            if(haveSof)return QStringLiteral("multiple_sof");
            if(length<8||p[at+7]==0||length!=8+3*p[at+7]||
               (p[at+3]==0&&p[at+4]==0)||(p[at+5]==0&&p[at+6]==0))
                return QStringLiteral("invalid_sof");
            haveSof=true;
        }
        if(marker==0xda) {
            if(length<6||p[at+2]==0||length!=6+2*p[at+2])return QStringLiteral("invalid_sos");
            haveScan=true;inScan=true;scanBytes=0;
        }
        at+=length;
    }
    return haveSof?QStringLiteral("missing_scan_or_eoi"):QStringLiteral("missing_sof");
}
FrameMetadata jpegMetadata(QByteArrayView jpeg) {
    FrameMetadata result; result.state=QStringLiteral("APP0 未提供");
    if(jpeg.size()<2||u8(jpeg,0)!=0xff||u8(jpeg,1)!=0xd8) {result.state=QStringLiteral("不是原始 JPEG"); return result;}
    qsizetype at=2;
    while(at<jpeg.size()) {
        if(at>1024*1024||u8(jpeg,at)!=0xff) {result.state=QStringLiteral("JPEG 头无效"); return result;}
        while(at<jpeg.size()&&u8(jpeg,at)==0xff) ++at;
        if(at>=jpeg.size()) {result.state=QStringLiteral("JPEG 头截断"); return result;}
        const int marker=u8(jpeg,at++);
        if(marker==0xda||marker==0xd9) break;
        if(marker==1||(marker>=0xd0&&marker<=0xd7)) continue;
        if(at+2>jpeg.size()) {result.state=QStringLiteral("JPEG 长度截断"); return result;}
        const qsizetype length=qFromBigEndian<quint16>(jpeg.data()+at);
        if(length<2||at+length>jpeg.size()) {result.state=QStringLiteral("JPEG 段长度无效"); return result;}
        if(marker==0xe0) {++result.app0Count; result.app0.append(jpeg.sliced(at+2,length-2).toByteArray());}
        at+=length;
    }
    int ppsMatches=0;
    for(const auto &part:result.app0) {
        if(part.size()>=34&&part.startsWith("AVI1")&&part.mid(18,4)=="PPS1") {
            ++ppsMatches; result.sequence=u32(part,30); result.sequenceValid=true;
            result.ppsSeconds=u32(part,22); result.subUs=u32(part,26); result.source="JPEG APP0 / AVI1 / PPS1";
            result.frameTimeValid=part.size()>=62&&result.subUs<1000000;
        }
    }
    if(ppsMatches>1) {result.sequenceValid=false; result.frameTimeValid=false; result.state=QStringLiteral("PPS1 多候选，未选择"); return result;}
    if(ppsMatches==1) {result.state=result.frameTimeValid?QStringLiteral("PPS1 已解析，曝光事件定义待确认"):QStringLiteral("已解析帧号，PPS1 时间不完整或无效"); return result;}
    static const QRegularExpression ascii(QStringLiteral("seq\\s*=\\s*(\\d+)\\s+utc\\s*=\\s*(\\d{4})-(\\d{2})-(\\d{2})[ T](\\d{2}):(\\d{2}):(\\d{2})\\.(\\d{1,6})(?!\\d)"));
    static const QRegularExpression rmc(QStringLiteral("\\$([A-Z]{2}RMC,[^\\r\\n\\x00$]*?)\\*([0-9A-Fa-f]{2})"));
    int matches=0; FrameMetadata candidate=result;
    for(const auto &part:result.app0) {
        auto iterator=ascii.globalMatch(QString::fromLatin1(part));
        while(iterator.hasNext()) {
            auto m=iterator.next(); const qint64 us=dateUs(m.captured(2).toInt(),m.captured(3).toInt(),m.captured(4).toInt(),m.captured(5).toInt(),m.captured(6).toInt(),m.captured(7).toInt(),m.captured(8));
            bool seqOk=false; const auto seq=m.captured(1).toULongLong(&seqOk);
            if(us<0||!seqOk||seq>0xffffffffULL) continue;
            ++matches; candidate.sequenceValid=true; candidate.sequence=quint32(seq); candidate.frameTimeValid=true;
            candidate.asciiUnixUs=us; candidate.source="JPEG APP0 / ASCII seq+utc";
        }
    }
    if(matches==1) {candidate.state=QStringLiteral("ASCII 帧时间已解析"); return candidate;}
    if(matches>1) {result.state=QStringLiteral("ASCII 多候选，未选择"); return result;}
    for(const auto &part:result.app0) {
        auto iterator=rmc.globalMatch(QString::fromLatin1(part));
        while(iterator.hasNext()) {
            const auto m=iterator.next(); const auto body=m.captured(1).toLatin1(); int checksum=0; for(char ch:body) checksum^=quint8(ch);
            if(checksum!=m.captured(2).toInt(nullptr,16)) continue;
            const auto fields=body.split(','); if(fields.size()<10) continue;
            const auto clock=fields[1].split('.'); const auto time=clock[0],day=fields[9];
            static const QRegularExpression digits(QStringLiteral("^\\d{6}$"));
            if(!digits.match(QString::fromLatin1(time)).hasMatch()||!digits.match(QString::fromLatin1(day)).hasMatch()) continue;
            const QString fraction=clock.size()==2?QString::fromLatin1(clock[1]):QString();
            if(fraction.size()>6||!QRegularExpression(QStringLiteral("^\\d*$")).match(fraction).hasMatch()) continue;
            const qint64 us=dateUs(2000+day.mid(4,2).toInt(),day.mid(2,2).toInt(),day.left(2).toInt(),time.left(2).toInt(),time.mid(2,2).toInt(),time.mid(4,2).toInt(),fraction);
            if(us<0) continue;
            ++matches; candidate.referenceOnly=true; candidate.asciiUnixUs=us; candidate.source="JPEG APP0 / NMEA RMC";
        }
    }
    if(matches==1) {candidate.state=QStringLiteral("仅 PPS 秒参考，不是逐帧时间"); return candidate;}
    result.state=matches>1?QStringLiteral("RMC 多候选，未选择"):result.app0Count?QStringLiteral("APP0 无已确认时间字段"):QStringLiteral("APP0 未提供");
    return result;
}
QJsonObject uvcHeader(QByteArrayView data,double clockHz) {
    const auto fail=[](const QString &why){return QJsonObject{{"valid",false},{"error",why}};};
    if(data.size()<2) return fail(QStringLiteral("UVC 头至少需要 2 字节"));
    const int length=u8(data,0),flags=u8(data,1);
    if(length<2||length>data.size()) return fail(QStringLiteral("bHeaderLength 超出数据长度"));
    int at=2;
    QJsonObject result{{"valid",true},{"header_length",length},{"fid",flags&1},{"eof",bool(flags&2)},{"pts_present",bool(flags&4)},
        {"scr_present",bool(flags&8)},{"error_flag",bool(flags&0x40)},{"end_of_header",bool(flags&0x80)},
        {"time_domain","uvc_device_clock"},{"utc",QJsonValue::Null},{"header_hex",QString::fromLatin1(data.first(length).toByteArray().toHex())}};
    if(flags&4) {if(at+4>length) return fail(QStringLiteral("PTS 标志与头长度不符")); const auto ticks=u32(data,at); result["pts_ticks"]=qint64(ticks); if(clockHz>0) result["pts_seconds"]=ticks/clockHz; at+=4;}
    if(flags&8) {if(at+6>length) return fail(QStringLiteral("SCR 标志与头长度不符")); result["scr_stc_ticks"]=qint64(u32(data,at)); result["scr_usb_sof"]=u16(data,at+4)&0x7ff; at+=6;}
    result["extension_hex"]=QString::fromLatin1(data.sliced(at,length-at).toByteArray().toHex());
    result["note"]=QStringLiteral("FID 为 1 位翻转标记；PTS/SCR 不是 UTC，也不提供设备逐帧序号");
    return result;
}
QJsonObject serialFileReport(const QString &path) {
    QFile file(path); if(!file.open(QIODevice::ReadOnly)) return {{"passed",false},{"error",file.errorString()}};
    SerialDecoder decoder; quint64 imus=0,edges=0,statuses=0,attitudes=0,infos=0,biases=0,gpios=0,bytes=0;
    QJsonObject lastImu,lastStatus,lastAttitude,lastInfo,lastBias,lastGpio; QJsonArray recentEdges; quint32 reportEpoch=0;
    while(!file.atEnd()) {
        const auto chunk=file.read(65536); if(chunk.isEmpty()&&file.error()!=QFile::NoError) return {{"passed",false},{"error",file.errorString()}};
        bytes+=chunk.size();
        for(const auto &record:decoder.feed(chunk)) {
            const auto recordEpoch=quint32(record["epoch"].toInteger());
            if(recordEpoch!=reportEpoch) {
                lastImu={};lastStatus={};lastAttitude={};lastInfo={};lastBias={};lastGpio={};recentEdges={};reportEpoch=recordEpoch;
            }
            const auto kind=record["kind"].toString();
            if(kind=="imu") {++imus; lastImu=record;}
            else if(kind=="edge") {++edges; recentEdges.append(record); if(recentEdges.size()>80) recentEdges.removeFirst();}
            else if(kind=="attitude") {++attitudes;lastAttitude=record;}
            else if(kind=="imu_info") {++infos;lastInfo=record;}
            else if(kind=="imu_bias") {++biases;lastBias=record;}
            else if(kind=="gpio_input_diag") {++gpios;lastGpio=record;}
            else if(kind=="status") {++statuses; lastStatus=record;}
        }
    }
    return {{"passed",imus+edges+statuses+attitudes+infos+biases+gpios>0},{"mode","file_replay_not_live"},{"bytes",qint64(bytes)},
        {"imu_count",qint64(imus)},{"edge_count",qint64(edges)},{"status_count",qint64(statuses)},
        {"attitude_count",qint64(attitudes)},{"imu_info_count",qint64(infos)},
        {"bias_count",qint64(biases)},{"gpio_input_count",qint64(gpios)},{"last_bias",lastBias},{"last_gpio_inputs",lastGpio},
        {"attitude_sequence_gaps",qint64(decoder.attitudeMissing)},{"imu_info_sequence_gaps",qint64(decoder.infoMissing)},
        {"attitude_duplicates",qint64(decoder.attitudeDuplicates)},{"imu_info_duplicates",qint64(decoder.infoDuplicates)},
        {"crc_errors",qint64(decoder.badCrc)},{"skipped_bytes",qint64(decoder.skipped)},{"pending_bytes",qint64(decoder.pendingBytes())},
        {"imu_sequence_gaps",qint64(decoder.imuMissing)},{"edge_sequence_gaps",qint64(decoder.edgeMissing)},
        {"imu_duplicates",qint64(decoder.imuDuplicates)},{"edge_duplicates",qint64(decoder.edgeDuplicates)},
        {"imu_loss_percent",imus-decoder.imuDuplicates+decoder.imuMissing?100.0*decoder.imuMissing/(imus-decoder.imuDuplicates+decoder.imuMissing):0.0},
        {"last_imu",lastImu},{"last_status",lastStatus},{"last_attitude",lastAttitude},{"last_imu_info",lastInfo},{"recent_edges",recentEdges},
        {"decoder_faults",decoder.recentFaults()},{"decoder_fault_events",qint64(decoder.faultEvents)}};
}
}
