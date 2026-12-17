# 逐帧 IMU 分组与视频重启加固

版本保持 0.11.3。录制时新增 `frame_imu.jsonl`，每行对应一个视频接收帧，以 `frame.capture_session`、`frame.local_receive_index` 和 `frame.device_frame_seq` 关联原始视频索引。

`imu_samples` 保存设备 UTC 位于 `(interval_start_utc_us, interval_end_utc_us]` 的全部 IMU 记录，不降采样。区间定义为上一视频帧到当前视频帧，1600 Hz / 60 fps 通常包含 26 或 27 个样本。第一帧为 `boundary`，不伪造缺少的前一区间。每条包含 `status`、`data_complete`、`complete`、`missing_samples` 和公共时钟确认状态。

`complete` 只表示在已确认公共时钟的前提下，当前区间的样本覆盖与连续性通过；`physical_sync_verified` 始终为 false。两路 USB 的到达顺序不作为关联依据。原始 AVI、IMU CSV、串口二进制和原始时间戳不变。

缓冲有界，样本缓存、分组队列和输入队列的丢弃均有计数；迟到 IMU 等待最长 2 秒，停止时将未完成组显式输出。视频缺帧时仍保留该较长区间内的全部 IMU，组状态标为 `video_gap`。

视频流回调携带启动代次，旧代次不能进入新的计数或解码。JPEG 结构检查覆盖 SOF、SOS、扫描和 EOI；结构完整仍不等于图像内容正常。“保存快照”同时保存最新原始输入 `_received_latest.jpg` 和它自己的元数据，方便定位右图竖条来自相机输入还是预览。

详细证据与硬件复测步骤：`D:/WitWork/SPCA2688/测试记录/edge_sync_20261208/README.md`。
