# 导出文件与统计字段

## 1. 对应验证报告

“导出结果”输出`SyncVerification_*.json`及同名HTML。JSON是完整机器可读结果，HTML展示主要结论、四项计数、周期/曝光表与JSON详情。

| 字段 | 含义 |
|---|---|
| `schema` | 当前验证报告为2 |
| `application_version` | 当前程序版本 |
| `state / completed / interrupt_reason` | 最终或中断状态 |
| `started_host_ns / ended_host_ns` | 显式验证窗口 |
| `capture_session / serial_connection_id / serial_epoch` | 数据范围 |
| `video.received` | 验证期间实际接收样本数 |
| `video.sequence_missing / duplicates / without_sequence / backwards_or_resets` | 帧号完整性 |
| `bad_video_frames / invalid_video_utc` | JPEG结构/视频UTC不合格数 |
| `paired_frames / covered_video_frames / evaluated_video_frames` | 双路配对和已结算覆盖 |
| `pending_video_frames / boundary_video_frames / unverifiable_video_frames` | 未结算、边界、无法评审数 |
| `channels[]` | PA15/PB3周期与沿统计 |
| `transport_delta / fault_history` | 本段传输异常及有界历史 |
| `latest_pair` | 最近双路同一接收帧的证据 |
| `frame_counter_snapshots` | 开始/结束的四项读数、年龄和基准 |
| `verification_interval_counts` | 本段实际接收、快照增量、设备cycles增量 |
| `video_receive_diagnostics / receive_diagnostics` | 文本化异常样本说明及串口异常证据 |

四项快照字段为`video_sequence / pc_received_frames / pa15_exposure_frames / pb3_exposure_frames`。设备原值为`pa15_device_cycles / pb3_device_cycles`。`capture_exposure_baseline`保留`baseline_device_cycles / counts / unfiltered_counts / startup_excluded_cycles / startup_exclusion_evidence`等。

`verification_interval_counts.pc_received_frames`逐条统计本段收到的元数据；`pc_counter_increment`是开流累计快照差。`pa15_device_cycle_increment / pb3_device_cycle_increment`保留设备原始增量；`pa15_capture_exposure_increment / pb3_capture_exposure_increment`是显示口径增量。不可把这些字段混为一个数。

空值表示无有效读数，**0是有效值**。设备计数复位或快照回退时不制造负增量。

## 2. 接收诊断

`ReceiveDiagnostics_*.json`包含本次连接的串口字节/记录统计、序号缺失、CRC候选失败、Windows UART异常、最近固件状态、四项快照、视频健康、IMU分组与验证异常。

解析器最近32个故障、UART最近16个故障和验证段最多256条故障均为有界证据，不承诺保存全部现场字节。

`Capture::receiveDiagnostics()`内部保留每会话前3个结构失败和最多3个解码失败的原始JPEG，每个最多2MiB。当前GUI使用`textOnlyVideoDiagnostics()`去掉JPEG`raw_hex`，再导出文本报告；异常串口/APP0字段仍可能保留其原始十六进制。因此不能仅凭GUI导出文件恢复整幅坏JPEG。直接设备诊断工具属于另外的采集路径。

## 3. 文本采集目录

```text
WIT_Text_时间_随机后缀/
  session.json
  summary.json
  exposure_summary.json
  StereoCam_设备名_时间/
    camera_summary.json
    video_frames.csv
    camera_frames.csv
    camera_headers.jsonl
    received_camera_frames.jsonl
    fps_per_second.csv
    imu.csv
    pwm_edges.csv
    status.jsonl
    frame_imu.jsonl
    cycle_validation.jsonl
    exposure_midpoints.csv
    exposure_comparisons.jsonl
    timeline_discontinuities.csv
    stream_health.jsonl
    events.jsonl
    异常记录.md
```

| 文件 | 内容与重要区别 |
|---|---|
| `session.json` | 开始时版本、配置、连接、时钟确认、起点读数与目录信息 |
| `summary.json` / `exposure_summary.json` | 根目录同内容的收尾汇总、停止原因、周期、IMU分组、基准和写入完整性 |
| `received_camera_frames.jsonl` | 采集窗口内全部收到的样本元数据，包含结构失败样本 |
| `video_frames.csv` / `camera_frames.csv` | 相同的常规帧索引，来自结构检查通过并提交文本写入的样本 |
| `camera_headers.jsonl` | 上述常规帧的APP0和完整元数据 |
| `camera_summary.json` | 写入器收到/写入/索引/丢弃/错误统计 |
| `fps_per_second.csv` | 写入器范围内的host/设备秒桶统计，首尾partial标记 |
| `imu.csv` | 原始频率IMU，加速度g、角速度deg/s、UTC与序列 |
| `pwm_edges.csv` | 两路沿、MCU ticks、UTC和接收异常 |
| `status.jsonl` | 固件原始状态解码值 |
| `frame_imu.jsonl` | 每帧区间内全部IMU及完整性状态 |
| `cycle_validation.jsonl` | 按原始UTC逐周期的一帧/无帧/多帧/坏帧/边界结果 |
| `exposure_midpoints.csv` / `exposure_comparisons.jsonl` | 中点、相位及标定参考，不替代原始UTC |
| `timeline_discontinuities.csv` | 设备时间跳变及处理动作 |
| `stream_health.jsonl` | 周期性接收健康与原始计数快照 |
| `events.jsonl` / `异常记录.md` | 异常事件与可读排查线索 |

“文本采集”不生成视频AVI、连续JPEG或串口`raw.bin`。CSV/JSONL中的APP0是帧头数据，不是图像像素。`video_frames.csv`的名称为兼容保留，不说明本目录有视频。

尤其注意：结构失败样本提前退出正常写入提交，因而`fps_per_second.csv`的received/saved并非包括坏样本的全部原生回调统计。评审全部接收数应结合`received_camera_frames.jsonl`、capture health和验证段计数。

写入器JSON中的`complete`只表达该写入路径已正常收尾、无队列丢弃且有记录，不证明周期对应全部通过或物理同步精度达到要求。

## 4. 单次状态与命令行输出

“保存文本状态”只保存JSON当前帧/关联/接收状态。`--smoke`是另一套诊断：输出样本统计JSON，且会额外保存`.frame.png`和`.window.png`，实际打开硬件。不要将该命令行例外理解成日常文本采集保存图像。

单位：主机时间ns；设备UTC常见为整数µs；DirectShow为100ns。部分64位tick/ns字段以字符串保存，消费程序应按整数解析，避免浮点损失。
