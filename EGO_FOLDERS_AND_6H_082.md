# WITStereoView 0.8.2：按设备分文件夹、磁盘守卫与长测保护

## 目录结构（EGOViewer 风格）

从 0.8.2 起，一次录制 = 一个会话根目录 + 每个设备一个子目录：

    <保存位置>/
      WIT_Sync_20261207_112109_407_xxxxxx/        # 会话根
        session.json                               # 会话清单：devices[]、目录、磁盘剩余
        summary.json, exposure_summary.json        # 会话级摘要
        StereoCam_PC_Camera_20261207_112109/      # 设备子目录（一类设备一个文件夹）
          video_0001.avi ... video_summary.json
          video_frames.csv camera_frames.csv camera_headers.jsonl fps_per_second.csv
          imu.csv pwm_edges.csv status.jsonl raw.bin
          exposure_midpoints.csv exposure_comparisons.jsonl timeline_discontinuities.csv

- 设备文件夹名 = `StereoCam_<相机名>_<开始时间>`，名称中的非法字符会替换为 `_`。
- 根 `session.json` 的 `devices` 数组是该会话的设备索引（角色、名称、device_id、文件夹、文件清单）；以后接左右手腕相机会各占一个子目录，不会互相覆盖。
- 离线复核 `--analyze-exposure <会话根>` 会自动进入唯一的设备子目录；旧的平铺目录仍然可用。

## 6 小时长测保护

1. **开始前**：录制目录剩余空间不足 8 GiB 时直接拒绝开始并提示。
2. **录制中**：每 5 s 检查磁盘，低于 2 GiB 时安全停止，原因写入 `summary.json` 的 `stop_reason`，不会把磁盘写满。
3. **阻止睡眠**：录制期间调用 Windows `SetThreadExecutionState`，避免空闲睡眠打断采集。
4. **相机设备时间跳变**（相邻帧设备时间差 > 1 s）：
   - 写入设备目录 `timeline_discontinuities.csv`（主机时刻、接收索引、帧号、跳变前后 UTC、差值）；
   - 计入 `summary.json` 的 `device_time_jumps`；
   - 暂停当前标定，时间稳定 3 s 后自动重新标定（最多 20 次，防止抖动区间反复重启）。
5. **状态栏**：录制中显示已保存帧数、视频缓存 MB、磁盘剩余 GB 和会话目录。

## 容量估算

本次 2 分钟实机数据：视频 1.20 GB + 元数据约 0.10 GB（≈10.0 MB/s 视频 + 0.84 MB/s 元数据）。

| 时长 | 视频 | 元数据 | 合计 |
|---|---|---|---|
| 1 h | ≈36 GB | ≈3 GB | ≈39 GB |
| 6 h | ≈215 GB | ≈18 GB | ≈233 GB |

6 h 会产生约 216 个 1 GiB AVI 分段，属正常。建议保存到 D:（当前约 664 GB 可用）或外置 SSD，不要在系统盘只剩两三百 GB 时长时间录。

## 本次 2 分钟数据发现的相机侧问题

该组数据（0.8.1 录制）第 5635 帧（接收索引 7337）处相机 PPS1 秒字段从 `849401744` 跳到 `849398400`（2026-12-01 00:00:00，正好是纪元当天零点），持续 180 帧约 3 s，随后跳回正确时间：

- 这 3 s 内 364 条比较被记为 `no_complete_edge_coverage`（无法与 MCU 边沿配对）；
- 0.8.1 的标定在该跳变处被永久置为 invalidated，此后不再采样（`calibrated_frame_utc` 全空）。

0.8.2 会记录并自动恢复；但**相机侧秒字段归零本身属模组/固件问题**，上位机只能标记，不能修复。若 6 h 内频繁出现，需要方案方排查 PPS/RMC 授时或模组复位。

## 已知限制

- 视频仍为 1 GiB 分段 AVI；6 h 会话有 200 多个文件，属预期。
- 标定门限仍默认 50 μs；本机实测帧戳抖动 69–84 μs，不满足时结论会明确写“不成立”，不会伪造校正时间。
