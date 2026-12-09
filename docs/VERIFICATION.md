# 视频与曝光对应验证

## 验证对象与前提

验证组合视频流中的每个已结算内部帧是否各自落入PA15、PB3的一个完整曝光周期，并检查周期内是否恰好一个视频样本。

必须具备可比较的原始设备UTC、正确的PPS纪元和真实实时串口。系统假定STROBE高电平表示曝光、相机与MCU同源授时。当前代码中确认项**默认勾选**，且保存在报告中；它是操作条件，程序没有自动完成物理接线、共享时钟或图像时间标记定义的验证。

## 完整周期的形成

每通道使用连续的：

```text
上升R → 下降F → 下一上升N
周期区间：[R,N)
高电平区间：[R,F]
曝光中点：(R+F)/2
```

边沿需要同连接/epoch，序号连续，MCU tick递增，UTC与tick间隔一致，UART丢弃/捕获溢出计数没有跨沿改变。`CycleAudit`当前按8MHz tick（每tick0.125µs）检查UTC与tick间隔偏差不超过2µs。

视频原始UTC落入`[R,N)`才归属该周期。每个视频接收索引对每一路最多认领一次，左右两路最终还要指向同一个视频接收索引和会话。坏JPEG不能形成成功的一帧对应。

## 迟到数据与边界

视频与串口的主机到达时刻不同。周期在下一上升沿收到后等约2秒再处理。`SyncVerification`的覆盖判定及停止后的最终收尾等待约2.2秒。

验证窗口按PC主机单调接收时间确定。跨开始/结束边界的周期、窗口外视频和未完成边界单列，不强凑进成功数。这里的等待允许异步到达，并没有补帧、修改帧号或移动设备UTC。

## 操作状态

| `state` | 解释 |
|---|---|
| `idle` | 未开始 |
| `waiting` | 尚无足够已结算覆盖和双路配对 |
| `settling` | 已停止，正在结算尾部 |
| `pass` | 当前已结算范围满足条件且没有记录到相关异常 |
| `video_error` | 视频序列/样本/UTC异常 |
| `exposure_error` | 曝光接收停更、序列或溢出等异常 |
| `correspondence_error` | 周期中无视频、多视频或视频缺少可关联曝光记录 |
| `link_error` | 配对、覆盖或接收链路条件不充分 |
| `interrupted` | 连接、会话或时钟变化等导致验证中断 |

同一段的历史异常不会因为后来恢复而删除。界面“实时接收与配对正常（已恢复）”与整段`state/pass`是两个层次。导出时分别保留`verification_conclusion`和`live_reception_conclusion`。

两路曝光中点差有500µs参考值，`exposure_skew_controls_verdict=false`；它不控制是否丢帧/一一对应的判定。原始视频UTC没有减去标定偏移，`compensation_applied=false`。

## “验证期间实际收到多少帧”

`verification_interval_counts.pc_received_frames`是显式验证窗口内逐条接纳的视频元数据数，首末都算，包括坏帧、重复和无帧号样本。它等于该段`video.received`，不等于本次开流总数，也不是末帧号减首帧号。

报告另保留开流累计的开始/结束快照及差值。由于快照异步读取，`pc_counter_increment`与逐条统计段计数属于不同观测口径，不用它覆盖段内真实接收统计。

## 如何评审报告

1. 确认`completed=true`且不是中断，`pending_video_frames=0`。
2. 查看本段接收数、首末视频、缺号、重复、坏帧、无效UTC。
3. 查看`paired_frames`、`covered_video_frames`、`evaluated_video_frames`和边界数。
4. 查看两路`one_frame/no_frame/multiple_frames/bad_frame/unverified`与`video_without_exposure`。
5. 查看`transport_delta`、`pair_errors`、fault history以及是否有缓冲丢弃。
6. 看四项快照的会话、基准、原始设备累计和状态包年龄，确认没有混入上次连接数据。

`video_without_exposure`在当前报告中表示没有足够完整接收周期可供关联，并不能证明相机物理上未曝光。`sequence_missing`是设备帧号推算，不能代替USB抓包或相机端发送计数。

即使`pass`，可以说明的也是：在已覆盖、已结算范围与声明时钟条件下，接收到的视频时间标记和曝光周期满足此核对规则。报告仍保留`physical_exposure_event_mapping_verified=false`。要证明每幅图像确属该物理曝光，以及绝对时间精度，需要独立的触发/光学/示波器实验。
