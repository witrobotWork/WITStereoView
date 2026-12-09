# 功能与数据逻辑（0.11.14）

本文依据当前代码编写，函数名用于定位实现。旧版说明没有作为当前功能依据。

## 1. 组成与线程

```mermaid
flowchart LR
  UVC[UVC相机 MJPG组合流] --> DS[DirectShow后台打开与原生回调]
  DS --> RAW[APP0解析 样本检查 接收计数]
  RAW --> META[全部样本元数据队列]
  RAW --> PRE[独立预览解码线程 最新样本优先]
  PRE --> VIEW[GUI左右裁剪显示]
  MCU[GD32串口混合数据] --> SERIAL[串口线程 解析与异常统计]
  SERIAL --> POLL[GUI批量轮询]
  META --> POLL
  POLL --> AUDIT[周期核对 验证 IMU分组]
  POLL --> TEXT[文本记录与汇总]
  AUDIT --> REPORT[JSON与HTML结果]
```

`Capture`在专用Qt线程中管理DirectShow/COM，原生样本回调执行`receive()`。`PreviewDecoder`使用独立C++线程解码；`VideoRecorder`使用独立写入线程。`SerialReceiver`在Windows串口线程里接收和解析，不对每条1600Hz IMU向界面发一个信号。

`SyncPanel::poll()`约16ms批量取走视频元数据、IMU和曝光沿，推进核对与记录。GUI预览定时器约33ms，接收FPS统计约1秒更新一次。绘图/历史队列都有上限；队列丢弃单独记录，不被当成设备端不存在数据。

## 2. 视频接收

入口为`Capture::receive()`：检查当前会话→记录主机单调时刻→解析APP0→检查JPEG结构→给样本增加`localIndex`→更新序列审计→将元数据入队。

所有非空、属于当前会话且被接收流程接纳的样本均计数，包括JPEG检查失败的样本。无效JPEG保留异常证据但不提交预览/正常写入队列。结构检查通过的样本才提交严格解码；结构完整也不保证熵编码数据没有损坏。

预览只保留最新待解码帧，处理不过来时替换旧待解码帧。此替换影响预览，不回减PC接收累计。当前严格解码失败会保留上一幅有效画面。

## 3. 四项计数

### 组合流帧序列号

`FrameMetadata.sequence`来自设备APP0，未加减任何曝光偏移。它不是PC收到的帧数。左右预览来自同一压缩样本裁剪，显示相同组合流序号；本工程没有解析出两个独立相机序号。

### PC实际接收累计

`Capture::m_count`是本次开流原生样本累计。`frameCounterReadout()`对外使用最近轮询到的`m_counterFrame.localIndex`，所以快照可能略落后于回调即时计数；两者口径一致，采样时点不同。

重复序号、坏JPEG和无序号样本都计入。`SequenceAudit`另外计算序号连续性。`unique_sequence_frames`是按相邻序号推进规则计数，并非保存所有历史ID后全局去重；发生回退/复位后不能当成严格全局不同ID数。

### PA15/PB3开流曝光累计

`CaptureExposureCounts`从GD32状态包`channels[].cycles`计算增量，不用视频号反推曝光，不强制左右相等。GD32的cycles按本系统固件定义表示完整曝光周期累计；一帧曝光具有上升/下降沿，一条沿报文不是一帧，两种边沿相加也不是曝光帧数。

开流时以DirectShow实际`Run()`边界`startedNs`建立会话。保留最近状态历史，优先使用同串口连接、开流前不超过1秒的真实状态包为基准。没有合适旧状态时用后续首个状态为基准，设置`baseline_after_stream_start=true`，该基准之前的曝光未覆盖。

```text
未过滤开流累计 = 各次有效状态cycles增量之和
界面开流累计 = 未过滤开流累计 − 有证据的启动短周期排除数
```

基准是状态包快照，存在串口延迟，不是精确曝光边界。原始`pa15_device_cycles/pb3_device_cycles`、基准、更新时间、未过滤累计和排除证据同时留在报告中。计数减少/重启使本段基准失效，不能拿旧段继续累加。

### 串口连接范围的计数

`SerialReceiver::exposureFrames`表示本次串口逻辑连接内的状态cycles增量。串口的上升/下降沿统计则是实际解析到的沿报文数。它们起点、采样和完整性规则与相机开流计数不同。核对大数字时先看字段的会话范围，不要把底部原始/连接累计当成同一项。

## 4. 0.11.14启动短周期排除

每个通道独立，最多排除一次，全部满足才执行：

1. 当前开流会话内，该路第一次观察到非零cycles增量。
2. 此次增量恰好为1，且PC还没有收到任何视频样本。
3. 当前状态的接收时刻不早于实际开流时刻。
4. 状态为有效完整周期，捕获时钟、周期和高电平长度有效，高电平小于周期。
5. 配置FPS已知，实际周期短于目标帧周期的1/4。

60FPS时短周期阈值约4166.67µs。普通约16667µs周期不排除；首帧后短周期不排除；一次增加多个周期不推测排除；不是固定减1，也不是把曝光调成视频帧号。

`startup_exclusion_evidence`保存该次原始状态、前后cycles、接收时刻、目标FPS和周期。该规则是主机的启动噪声判据，不证明该脉冲物理上一定不是曝光。

## 5. 连接、清空与重连

| 操作 | 当前行为 |
|---|---|
| 一键启动 | 发起串口/相机软件连接；不是同步触发脉冲 |
| 断开相机 | 清空本次开流曝光显示、视频显示上下文及配对状态；不写GD32计数清零命令 |
| 再次开流 | 新capture session，PC计数重起，重新取GD32独立状态基准 |
| 手动清空串口 | 保持物理串口连接，清空PC历史、建立新的逻辑连接范围 |
| 断开串口 | 串口线程退出后清空曝光、IMU及验证历史显示；忙于采集保存时先结束记录 |
| 固件重启/时钟阶段改变 | 解析器epoch变化，跨段模型/配对不能继续混用 |

设备APP0帧号是否从1开始由相机决定；主机不会伪造设备帧号起点。

## 6. 相位、标定与逐周期验证

`Exposure::Analyzer`和`MidpointCalibration`分析视频时间相对于曝光沿/中点的相位。每路独立收集偏移，达到样本数和分散度门限后才生成参考校正模型。默认目标120个样本、P95−P05门限50µs。时间跳变或会话变化会使模型失效/重新预热。

`CycleAudit`与`SyncVerification`则按未补偿的原始设备UTC核对每个完整周期，**不使用标定偏移把结果对齐**。周期性相位稳定不能独立证明物理图像对应了正确的曝光周期。详细判据见[验证原理](VERIFICATION.md)。

## 7. 视频–IMU分组

`FrameImuSync`按`(上一帧UTC,当前帧UTC]`关联全部原始IMU，不取一个最近点代表整帧。1600Hz和60FPS时每组通常约26或27条，但程序不硬凑固定条数。

等待IMU水位超过当前视频时间，最多等约2秒。检查起止覆盖、序列缺失、时间间隔、视频跳号/重复、会话与时钟条件。首帧单列boundary。`data_complete`表示记录覆盖条件，`complete`还要求公共时钟确认；`physical_sync_verified=false`保留实际物理同步尚未验证的事实。

## 8. 核心源码定位

| 文件 | 主要职责 |
|---|---|
| `mainwindow.*` | 相机配置、后台连接状态、预览及主入口控件 |
| `dshowcapture.*` | DirectShow图、回调计数、元数据、JPEG接收诊断 |
| `previewdecoder.*` / `jpegdecode.*` | 最新帧预览和严格JPEG解码 |
| `protocols.*` / `serialreceiver.*` | 混合协议解析、串口线程与批量快照 |
| `streamaudit.*` | 序号审计、开流曝光基准、VideoFirst与CycleAudit |
| `syncverification.*` | 显式开始/结束的验证段和JSON/HTML报告 |
| `syncpanel.*` | 数据路由、四项读数、验证、记录与界面状态 |
| `frameimusync.*` | 原始IMU按视频区间分组 |
| `exposureanalysis.*` / `midpointcalibration.*` | 相位统计与条件性标定 |
| `videorecorder.*` / `captureissues.*` | 文本/底层视频写入、逐秒统计、异常文档 |
| `telemetryplot.*` / `timestamptimeline.*` / `timelineevents.*` | 曲线、时间轴和事件表 |
| `uvccontrols.*` | 驱动支持的相机参数读写 |
