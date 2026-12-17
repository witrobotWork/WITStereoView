# WITStereoView 客户开发资料

上位机用于设备展示、采集验证、标定和固件维护。识别、深度及点云是可选演示，默认关闭，客户可独立开发算法。

## 导出文件

- stereo.yaml：当前所选相机标定的原始字节。是否已通过算法运行校验见 device_context.json。
- imu.yaml：仅在当前相机文件旁存在时提供。calibrated: false 表示占位文件，不可用于联合标定。其名称不证明文件已包含相机–IMU 外参。
- device_context.json：导出当时的设备、配置与统计快照。未连接设备的瞬时帧率为 null，历史计数不能当实时状态。
- manifest.json：导出完整性、文件字节数、SHA-256。complete=false 时导出不完整。
- read_text_capture.py：用 Python 标准库查看已有文本采集的数据列和少量原始记录。

资料导出不包含连续图像、视频、IMU 时序，不会连接设备或操作 Flash。需要时序记录时，先启动相机和 IMU，再使用「开始文本采集」。当前文本采集不保存图像，不能直接作为视觉算法数据集。

## 文本采集

每次采集会创建 WIT_Text_… 目录，根目录包含 session.json、summary.json，设备子目录包含 video_frames.csv、camera_headers.jsonl、imu.csv、attitude.csv、frame_imu.jsonl 及异常日志。具体数据列以文件头及 session.json 为准。

- 原始帧 UTC 和主机单调到达时间应分别使用，不可混为同一时钟。
- IMU 加速度单位 g，角速度单位 deg/s。时间解释以 session.json 的 pps_epoch、相关时间列及协议文件为准。
- frame_imu.jsonl 为帧时间区间与 IMU 记录的关联，不自动证明曝光时刻与惯性采样物理同步。
- 预览替换表示显示支路跳过了旧帧，不等于相机传感器丢帧。查看设备序号、帧头队列、串口 CRC 和异常日志评估完整性。

示例：python read_text_capture.py "D:/captures/WIT_Text_…" --limit 2

## 客户算法建议接口

输入：同一采集帧的左右图像、原始帧序号/时间戳、设备会话标识、相机内外参及需要的 IMU 区间。
输出：保留对应输入帧标识的算法结果、运行耗时、质量/有效性标记。

此为接口约定建议。当前没有通用动态插件 ABI 或客户算法加载器。可以独立读取自己的图像数据和本工具导出的文本。现有演示进程仅供实现方式参考。校正左相机前向 Z 与到相机中心的欧氏距离含义不同。

## 标定存储现状

当前 GD32 仍为 A/B 交替备份：0x0800C000、0x0800E000，每槽 8 KiB。两文件合计最大 8144 字节。独立双目标定和相机–IMU 联合标定分区尚未实施。维护读写会复位设备并中断采集。
