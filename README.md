# WITStereoView 0.17.1

Windows 双目相机演示上位机，对应 `0.17.1+TimestampCompare`。
本仓库整理 C++/Qt 主程序、Python 工作进程源码、模型、默认标定和构建配置。

## 功能

- 相机：DirectShow 双目采集、左右目预览、参数控制、原始数据记录。
- IMU：协议解析、四元数姿态展示和实时曲线。
- 标定：棋盘格/AprilGrid 双目标定、GD32 标定文件读写；Kalibr 原始数据采集与导出。
- 同步验证：视频、曝光边沿和原始 IMU 时间戳核对。
- 固件升级：GD32 串口 GDU 升级；调用相机 ISP 原厂工具。
- 演示算法：OpenCV 深度/点云、手部关键点、YOLO11 检测与人体关键点。

**Kalibr 求解器尚未集成；本版本只提供数据采集和预处理。**

## 直接运行

下载配套 `WITStereoView-0.17.1-Windows-x64.zip`，完整解压到可写目录，
双击 `Start.cmd`。无需安装 Qt、Python 或 ROS。
各工作进程及 DLL 必须与 EXE 保持原有相对位置。
源码包不含预编译工作进程和 ISP 原厂 EXE；它们位于运行包。

默认双目标定在 `assets/calibration/default_stereo.yaml`，
运行包对应 `depth_01611/default_stereo.yaml`。这是本板卡现有标定，
不是所有相机通用标定；GD32 自动读取与本地选择的优先级见运行说明。

## 从源码构建

Windows x64，CMake 3.21+、Ninja、Qt 6.8+ MinGW kit 和匹配编译器。
本版本实际验证环境为 Qt 6.12.0 / MinGW 13.1.0 / Python 3.12.10。

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 `
  -QtDir C:\Qt\6.12.0\mingw_64 `
  -CompilerDir C:\Qt\Tools\mingw1310_64\bin `
  -RuntimeTemplate C:\releases\WITStereoView-0.17.1-Windows-x64 `
  -RunTests
```

`RuntimeTemplate` 为可选项，复用解压运行包中的工作进程。
也可通过独立 Python 环境构建全部工作进程，详见 [构建说明](docs/BUILD.md)。

## 文档

- [运行目录、默认配置和数据位置](docs/RUNTIME.md)
- [GitHub 上传步骤](docs/GITHUB_UPLOAD.md)
- [版本说明及已知问题](docs/RELEASE_NOTES_0.17.1.md)
- [第三方组件与许可文件](THIRD_PARTY_NOTICES.md)
- [0.17.1 时间戳对比](TIMESTAMP_COMPARE_0171.md)
- [Kalibr 采集与时间戳](KALIBR_CAPTURE_0170.md)
- [历史开发说明](docs/HISTORY_README.md)

整理过程保持 `src/`、`tests/`、`assets/` 和 CMake/资源文件与原构建快照一致。
仅补齐发布文档、依赖和可移植构建脚本；没有修改本版本的算法或协议行为。
打包校验与来源见 `release.json` 和 `SOURCE_ORIGIN.json`。

## 许可

原工程未指定项目级开源许可证，本次整理没有擅自添加 MIT/GPL 等许可。
第三方组件沿用各自许可，详见 `THIRD_PARTY_NOTICES.md`。
