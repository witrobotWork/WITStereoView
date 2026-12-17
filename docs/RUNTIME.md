# 运行与配置

完整解压 Windows x64 运行包到可写目录，双击 `Start.cmd`。
主程序以及工作进程均随包部署，不需要另装 Qt/Python/ROS。
厂商驱动和设备识别仍由 Windows/实际设备决定。

| 路径 | 用途 |
| --- | --- |
| WITStereoView.exe | 原始 0.17.1 主程序 |
| *.dll、platforms 等目录 | Qt、MinGW 和多媒体依赖 |
| calibration_0162/ | 棋盘格和 AprilGrid 标定进程 |
| depth_01611/ | 深度进程及默认 stereo YAML |
| algorithms/hand/ | 手部识别进程、task 模型和依赖 |
| algorithms/yolo/ | YOLO 检测/姿态进程、ONNX 模型和依赖 |
| gd32_0168/ | 串口升级和标定存储进程 |
| isp/OkSemiWriteTool.exe | 相机 ISP 原厂工具 |
| developer/ | 文本采集格式说明和读取示例 |
| licenses/、各组件 licenses/ | 原始第三方许可文件 |
| config/runtime-profile.json | 发布目录说明，供人或检查工具读取 |
| release.json | 发布版本、EXE 哈希及验证信息 |

`config/runtime-profile.json` **不是主程序自动读取的配置文件**。
0.17.1 的实际设置入口为页面控件、命令行和 Qt QSettings；
打包没有添加新的配置加载逻辑。

## 默认标定

源码：`assets/calibration/default_stereo.yaml`。
运行时：`depth_01611/default_stereo.yaml`。
来自 `StereoCalibration_20261214_140915_620/result_20261214_141515_324/stereo.yaml`，
1920×1080 每目、基线约 65.053 mm、AprilGrid 5×5、标签 60 mm/间距 18 mm。
附带 report.json，原标定结果未经重新计算。

深度页初始化加载包内默认 YAML。启用 GD32 自动读取并成功连接对应串口时，
上位机还会按原有逻辑读取板载标定；用户手动选择本地标定也可能替换当前参数。
使用前以界面显示的实际标定来源为准。
不同板卡需要自己的标定，打包不改变板载 Flash 内容。

## 用户设置与输出

Qt QSettings 原生 Windows 位置：
`HKEY_CURRENT_USER\Software\WITMotion\WITStereoView`。
已保存设置含 `stereo/autoRead`（默认 true）、`stereo/flashPort`、
`stereo/flashDevice`、`recording/baseDirectory`。
这些属于每个 Windows 用户的本地设置，本次未导出或移植原电脑注册表。
串口号和相机设备请在目标电脑重新选择；未固定 COM29。

日志默认写入 EXE 旁的 `logs/`，采集默认写到运行目录或用户指定目录。
源码和发布包不包含历史采集、现场照片、旧日志或缓存；
`tests/fixtures/` 的几个小型协议回归样本除外，来源见其 README。

## 快速入口

- `Start.cmd`：主界面。
- `TimestampCompare.cmd`：同步验证与实时曲线。
- `KalibrCapture.cmd`：Kalibr 采集页。
- `DepthPreview.cmd`：深度页，明确使用包内默认 YAML。
- `FirmwareUpgrade.cmd`：固件升级页。

打开入口不会自动执行烧录或升级操作。
