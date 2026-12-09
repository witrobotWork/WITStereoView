# 协议与时间字段

本页描述0.11.14解析器实际支持的格式，源码权威位置为`src/protocols.cpp`。这是上位机接收协议，不包含固件烧录或硬件控制指令。

## 字节序与CRC

JPEG标记段长度使用JPEG规定的大端编码。自定义PPS1字段和串口多字节数值按代码以小端读取。

串口CRC：初始值`0xFFFF`，多项式`0x1021`，按高位迭代，不做末尾异或；覆盖整帧最后2字节之前的内容，线上CRC为小端16位。

解析器维护字节缓存，处理半包、粘包、噪声与CRC失败后的逐字节重同步。CRC失败统计的是候选报文次数，不是确切丢包数。视频号32位、IMU/沿序号16位按模差判断前进、重复或回退。

## JPEG APP0 / AVI1 / PPS1

遍历JPEG标记段，收集APP0；在某个APP0 payload中匹配：

| payload偏移（从0开始） | 内容 |
|---|---|
| 0 | ASCII `AVI1` |
| 18 | ASCII `PPS1` |
| 22 | uint32 PPS秒 |
| 26 | uint32 秒内微秒 |
| 30 | uint32组合流帧号 |

payload至少34字节才解析上述字段；当前实现要求payload至少62字节且秒内微秒小于1000000才标记完整帧时间有效。多候选不会随意选一个。APP0中还支持ASCII `seq=… utc=…`和RMC秒参考的兼容解析；RMC参考不能当作完整曝光时刻。

默认按2000纪元转成Unix微秒：`(pps_seconds + 946684800) * 1000000 + pps_sub_us`。UI可切换纪元；切换必须与设备定义一致。

关键字段：`device_frame_seq`、`device_unix_us`、`frame_time_valid`、`sequence_valid`、`reference_only`、`capture_session`、`local_receive_index`、`host_mono_ns`、`media_time_100ns`、`sample_valid`、`sample_validation_error`、`app0_hex`。

`media_time_100ns`是DirectShow样本时间，不等于设备曝光UTC。`host_mono_ns`是PC单调时钟，起点不作为UTC解释，也不能跨两台电脑直接对齐。

## 串口混合流

| 线上头字节 | 长度 | 支持内容 |
|---|---:|---|
| `AA 56` | 36 | 当前IMU格式，可含有效UTC和采样标志 |
| `AA 55` | 36 | 兼容旧IMU，不能假定具有同等UTC含义 |
| `A5 5A` | 112 | 状态v1～v3 |
| `A5 5A` | 116 | 状态v4 |
| `A5 5A` | 192 | 状态v5扩展诊断 |
| `A5 5B` | 36 | 曝光沿v1 |

状态/沿包第2、3字节为版本和长度。默认串口为1,000,000波特、8N1、无流控。

### IMU关键偏移

`seq`在2，32位100µs tick在4；加速度三个int16在8/10/12，除8192得到g；角速度在14/16/18，除65.5得到deg/s。64位UTC微秒在20，温度原始值在28，标志在30，末2字节CRC。当前`AA56`温度按`raw/128 + 25`处理，旧格式比例跟随状态协议。

有效UTC还受协议/标志和日期范围检查。`epoch`是主机解析器的连续时钟阶段标记，不是PPS的2000/Unix纪元选项。

### 曝光沿关键偏移

| 偏移 | 内容 |
|---|---|
| 4 | uint16沿报文序号 |
| 6 | channel 0/1 |
| 7 | 边沿/有效性标志 |
| 8 | uint64 MCU捕获ticks |
| 16 | uint64 UTC微秒 |
| 24 | uint32 UART丢弃 |
| 28 | uint32 捕获溢出 |
| 34 | CRC16 |

channel 0映射PA15/STROBE2，channel 1映射PB3/STROBE1。导出包含`rising`、`utc_valid`、`simulated`、`mcu_ticks`、`device_time_us_exact`、`sequence_gap`与连接ID。重复沿与序号缺失按通道区分。

### 状态关键字段

从4开始每4字节依次为uptime、捕获tick频率、core频率、PPS数、RMC DMA数、UTC故障、IMU样本数、IMU溢出、IMU发送忙、UART0接收/旧版错误字段。

44起为两路通道，每路32字节，依次8个uint32：`status / period_ticks / high_ticks / edges / cycles / invalid / overruns / level`。有效周期状态时按`capture_tick_hz/period_ticks`计算频率。v4加入`camera_power_status`，v5加入复位原因、DMA、队列、同电平中断、SPI等诊断。

协议解析器可读取不同状态版本，但周期对应检查仍按本系统8MHz tick假设运行，不能据此承诺任意MCU固件通用兼容。

## UVC头与测试样本

`--inspect-uvc`只解析用户提供的一段UVC payload header十六进制，支持FID/EOF/PTS/SCR/ERR字段。程序正常DirectShow链路没有USB包级头抓取，`uvc_payload_header_available=false`。PTS/SCR tick不是UTC，也不是设备32位帧号。

`tests/fixtures`包含真实UART片段、合成混合数据、固件C编码器生成的v5状态回归样本和仅包含APP0的头部样本。v5样本用于检查192字节字段布局和CRC，并非本次硬件抓取。合成样本用于回归，不能当硬件实测；头部JPG没有完整图像扫描，不应当可打开的照片。详细来源见该目录README。
