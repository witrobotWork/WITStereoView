# Qt 同步数据集成说明（0.5）

## 使用

1. 停止旧程序，在原 Qt Creator 工程中重新构建并运行，标题版本应为 0.5。
2. 相机仍在顶部选择设备，默认 MJPG / 60 FPS。相机预览每张图的帧号和时间在画面上方显示，左右目使用同一原始 JPEG 的元数据。
3. 打开 **IMU / 闪光灯 / 帧时间** 页，选择 CH340 串口，默认 **1000000、8N1、无流控**，点击连接串口。相机和串口独立连接。关闭占用同一串口的原上位机。
4. 实时页显示 IMU UTC、序号、六轴、温度、ODR、模拟/外部时间来源和 DRDY/轮询标记；下方显示两路上升/下降沿的 UTC、MCU 时间、序号和丢弃计数。
5. **开始记录** 后选择目录，软件新建时间命名子目录；停止记录后可直接读取 CSV / JSONL。记录不按界面刷新频率抽样。
6. **回放串口文件** 读取已保存的 raw.bin / serial.bin，不打开串口；回放明确标为非实时，不参与实时 IMU/视频配对。
7. **打开 JPEG 帧** 读取原始 MJPG/JPEG 文件首帧，显示图像与 APP0 元数据；会先断开实时相机，以免混用实时帧和文件帧。
8. **APP0 / 原始字段** 页查看最新接收帧的 JSON、HEX 与可读字符。**USB UVC 头解析** 页用于输入或载入真实抓到的单个 payload header。

## 集成来源与实现

- 参考 `UVC_IMU_便携可编辑版_20261203/source/uvc_imu_capture/core.py`、`video_headers.py` 和 `docs/协议与时基.md` 的协议布局。
- 逐沿帧还对照了 GD32E230 工程及 `IMU_PWM_Edge_Viewer_20261203/source/PWM_EDGE_PROTOCOL.md`。原便携 UVC 程序本身只支持 IMU / 状态包，Qt 版额外实现了现有固件的 A55B 逐沿包。
- 本版为 C++ 移植，不启动原 Python EXE、不依赖 Python 或 Qt SerialPort。Windows 串口 I/O 在 QThread 后台线程中运行，界面定时读取有界快照。
- 摄像头的原始 MJPG 样本在 DirectShow 回调中先解析头，再供专用后台线程解码。解码线程最多保留一张最新待处理图像，切到同步页暂停解码、继续接收帧头。最新已解码图像和对应元数据在同一个锁内发布，预览不会把新帧时间贴到旧图上。
- 相机元数据队列最多 4096 条，溢出计数写入记录；闪光灯界面仅保留最近 80 条，后台保留最近 200 条用于显示，CSV 保存记录期间的所有有效事件。

实时曲线、开流卡顿优化、诊断指标及压力验证见 [REALTIME_PERFORMANCE.md](REALTIME_PERFORMANCE.md)。同步页以约 33 ms 间隔批量取样，文字/表格约 100 ms 更新；接收、解析与记录不依赖这些显示频率。

0.5 曝光验证和数据交付见 [EXPOSURE_VALIDATION.md](EXPOSURE_VALIDATION.md)。记录额外保存 exposure_comparisons.jsonl 与 exposure_summary.json。

## 串口混合帧

均为小端，CRC16/CCITT-FALSE：poly 0x1021、init 0xFFFF、不反射、xorout 0，CRC 以小端附于末尾。

| 包 | 帧头 | 长度 | 主要内容 |
| --- | --- | ---: | --- |
| IMU v3 | AA 56 | 36 | 序号、100 μs MCU tick、六轴、Unix UTC 微秒、温度、flags、ODR |
| IMU 旧版 | AA 55 | 36 | 兼容旧数据；旧相机 tick/count 不作为 UTC |
| 状态 | A5 5A | 112 | uptime、8 MHz 时钟、PPS/IMU/队列统计、PA15/PB3 周期及高宽 |
| 闪光灯边沿 v1 | A5 5B | 36 | 通道、方向、64 位 MCU ticks、UTC、UART 丢弃和捕获溢出 |

AA56：seq@2/u16，tick@4/u32，accel@8/3×i16，gyro@14/3×i16，utc@20/u64，temperature@28/i16，flags@30/u16，ODR@32/u16，CRC@34/u16。accel/8192=g，gyro/65.5=°/s，temperature/128+25=°C。flags bit0 UTC 有效、bit1 模拟源、bit2 DRDY 时间有效。

A55B：version@2=1、length@3=36，seq@4/u16、channel@6/u8（0=PA15/STROBE2，1=PB3/STROBE1）、flags@7/u8、ticks@8/u64、utc@16/u64、uart_dropped@24/u32、capture_overruns@28/u32、CRC@34/u16。flags bit0 上升沿、bit1 UTC 有效、bit2 模拟源。

边沿 MCU 时间为 ticks/8 μs。原始 ticks 以十进制字符串保存，同时保留精确的 `.000/.125/…/.875` 微秒文本，避免大整数通过浮点数造成精度损失。IMU MCU tick 只有 100 μs 刻度，不等于 1 μs 采样精度。

无效 UTC 不填为 0 日期，也不会从主机时间补成设备 UTC。序号回卷、时钟复位和断流分开处理；序号缺口不能直接解释为物理漏样/漏沿。A55A 周期统计只有状态有效时才换算。

## 原始 JPEG APP0 / AVI1 / PPS1

当前实测字段偏移相对 APP0 内容起始的 `AVI1`，不含 FF E0 和两字节 JPEG 大端段长度：

| APP0 偏移 | 字段 |
| ---: | --- |
| 0 | AVI1 |
| 18 | PPS1 |
| 22 | u32 PPS 秒 |
| 26 | u32 秒内微秒，必须小于 1000000 |
| 30 | u32 设备帧序号（即 PPS1 子块偏移 12） |

帧序号只需至少 34 字节即可独立提取；PPS1 时间按原程序确认的至少 62 字节布局读取。默认起点 2000-01-01，可切换 Unix 1970；记录期间起点锁定。两个以上 PPS1 候选时不擅自选择。未知字段完整保留 HEX，不猜测意义。

兼容 APP0 内明确的 ASCII `seq=… utc=…`；NMEA RMC 需 XOR 校验正确，而且仅作为 PPS 秒参考，不当作逐帧曝光时间。APP1 / COM / 解码像素中的类似字符串不自动当作 APP0。

回归样本：seq=2320，PPS秒=849398481，sub_us=713380，按 2000 起点得到 **2026-12-01 00:01:21.713380 UTC**。此字段对应曝光、读出还是编码时刻，仍待相机方案定义确认。

## 与标准 USB UVC 头的区别

DirectShow 提供的原始 MJPG 样本保留 JPEG APP0，但通常已被 USB 视频驱动去掉传输层 payload header。本版实时相机帧号/设备时间来自 APP0/PPS1，不声称已实时抓到 USB 层 PTS/SCR。

USB UVC 工具页解析真实输入的 bHeaderLength、FID、EOF、PTS、SCR STC/SOF 和扩展字节。FID 只有 1 位，不是相机逐帧序号；PTS/SCR 是设备时钟 tick，未知频率时不换算秒，更不会伪造 UTC。本版没有启动 USBPcap、改变摄像头驱动或进行后台 USB 抓包。

媒体样本时间来自 IMediaSample::GetTime（100ns），主机接收时间来自同一进程 steady_clock。两者均与设备 UTC 分开标记。

## 记录文件

| 文件 | 内容 |
| --- | --- |
| session.json | 版本、记录起点、PPS1 起点和时基说明 |
| raw.bin | 记录期间收到的串口原始字节，含噪声、坏 CRC、半包 |
| imu.csv | 每个 CRC 正确的 IMU，单位换算、UTC、来源、序号缺口 |
| pwm_edges.csv | 每个有效逐沿事件，完整 ticks、精确 MCU 微秒、UTC、丢弃计数 |
| status.jsonl | 每条有效状态帧及原始 HEX |
| camera_frames.csv | 每个接收帧的设备帧号/时间/解析状态及接收配对结果 |
| camera_headers.jsonl | 每个接收帧的完整 APP0 HEX、原始 PPS 值、主机时刻和队列丢弃计数 |

CSV 使用 UTF-8 BOM。Unix 微秒整数大于 Excel 默认 15 位有效数字限制，精确比较请按文本导入或使用 UTC 文本列。相机完整图像不随记录自动保存；“保存快照”保存原图/左右目 PNG，并附 `_metadata.json` 记录对应帧元数据和串口状态。

## 时间配对

对每个有效实时视频帧，查找接收时刻不晚于该帧的最近一条实时 IMU，仅在 UTC 有效且接收龄期不超过 100 ms 时计算。MCU 复位会清空配对历史。文件回放和 RMC 秒参考不参与实时配对。

`IMU − 视频设备时间` 与 `该差值 + 接收龄期` 都包含链路与设备时钟偏差；只有同授时源时才有比较意义，不应作为微秒级曝光同步误差。不存在自动减掉模拟 UTC 与电脑真实 UTC 的逻辑。

## 验证

- 原程序真实串口记录回放对照：4385 字节 → 117 IMU、1 状态、CRC 错误 0、跳过 34 字节、末尾半包 27 字节；最后 UTC **1796083222325352 μs**，与原 Python 解析器一致。
- C++ 协议/记录测试：2389 个断言（0.4 增加批量曲线与耗时检查），覆盖任意分片、混流、坏 CRC 恢复、序号/时钟回卷、旧 AA55、非法通道/flags、精确 0.125 μs、PPS1、ASCII、RMC、UVC 截断和完整文件记录。
- 后台完整记录测试：1600 IMU + 240 边沿 + 10 状态，不依赖 GUI 刷新；raw.bin 字节完全一致，CSV 行数完整。
- 图像检查同时验证同一 JPEG 加入 PPS1 后仍可解码，且提取 seq=2320 和精确 UTC。
- 本会话不将串口回放/协议样本当作新版本在板卡上的实时验收。实时相机+CH340 同时工作仍需运行新版连接设备验证。

运行协议测试：

```powershell
cmake --build <构建目录> --target WITStereoView protocol_tests realtime_tests exposure_tests
ctest --test-dir <构建目录> --output-on-failure
```

命令行离线检查（不会连接硬件）：

```powershell
.\dist\WITStereoView.exe --replay-serial serial.bin --report serial_report.json
.\dist\WITStereoView.exe --inspect-jpeg frame.jpg --report frame_report.json
.\dist\WITStereoView.exe --inspect-uvc 0c8f40e2010006120f00ff07 --report uvc_report.json
.\dist\WITStereoView.exe --sync-tab --serial-file raw.bin
```
