# 构建、测试与运行包

## 已验证环境

| 项 | 本次使用 |
|---|---|
| 系统 | Windows x64 |
| Qt | 6.12.0 MinGW 64-bit |
| 编译器 | MinGW GCC 13.1.0，x86_64 |
| 构建系统 | CMake + Ninja，Release，C++17 |
| Qt模块 | Widgets、Multimedia、Qt6BundledLibjpeg；Core/Gui等由依赖引入 |
| 系统接口 | DirectShow/COM、SetupAPI、Windows串口、注册表 |

CMake声明最低3.21和Qt6.8。本次验证不覆盖每种Qt/编译器组合；`Qt6BundledLibjpeg`必须能由当前SDK解析。非Windows直接配置失败。

## 推荐入口

先安装对应Qt和MinGW，确保`cmake.exe`、`ninja.exe`可从PATH找到。工程放到英文路径，避免本机已遇到的moc中文输出路径问题。

```powershell
Set-Location D:\work\WITStereoView
.\scripts\build.ps1 -QtSdk D:\Qt\6.12.0\mingw_64 `
  -CompilerBin D:\Qt\Tools\mingw1310_64\bin -RunTests -Deploy
```

| 参数 | 行为 |
|---|---|
| `-QtSdk` | Qt kit路径，默认`D:\Qt\6.12.0\mingw_64` |
| `-CompilerBin` | MinGW bin目录，默认`D:\Qt\Tools\mingw1310_64\bin` |
| `-BuildDir` | 默认仓库`build/`，可指定外部构建目录 |
| `-ArtifactsDir` | 部署目录，默认仓库`artifacts/`，可指定外部输出 |
| `-Jobs` | 并行编译数，默认6 |
| `-RunTests` | 显式构建全部12个测试可执行文件并运行完整CTest |
| `-Deploy` | 创建带版本名的干净运行目录，用windeployqt部署，并生成ZIP和SHA256 |

输出`build/WITStereoView.exe`。`-Deploy`输出`artifacts/WITStereoView-0.11.14-win64/`和同名ZIP。脚本不覆盖已存在的运行目录/ZIP，应先保留旧产物或换位置。普通构建可重复增量执行。

此处新增脚本只用于构建整理后的工程，没有改动应用源码，也不会替换原工作区发布EXE。现成0.11.14运行包使用的是原先用户指定EXE，不要求重编译位级一致。

## 直接使用CMake

```powershell
$env:PATH = 'D:\Qt\Tools\mingw1310_64\bin;D:\Qt\6.12.0\mingw_64\bin;' + $env:PATH
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON `
  -DCMAKE_PREFIX_PATH=D:/Qt/6.12.0/mingw_64 `
  -DCMAKE_CXX_COMPILER=D:/Qt/Tools/mingw1310_64/bin/g++.exe
cmake --build build --target WITStereoView --parallel 6
```

测试目标在原工程声明为`EXCLUDE_FROM_ALL`，只build默认目标再ctest会缺测试程序。完整目标构建和环境处理建议交给`build.ps1 -RunTests`。

## 回归覆盖

| 目标/测试组 | 覆盖 |
|---|---|
| `protocol_tests` | 混合包、CRC、帧头与回放 |
| `streamaudit_tests` | 四项计数、开流基准、启动排除、周期归属；另有加速四小时审计 |
| `syncverification_tests` | 验证窗口、覆盖、边界、四项快照及报告 |
| `reception_pipeline_tests` | 批量接收与缺失沿诊断 |
| `frameimusync_tests` | 全频率IMU分组与边界/丢失 |
| `jpeg_integrity_tests` | 严格JPEG、错误图像与重连完整性 |
| `samplegrabber_tests` | 优化编译下COM接口回归 |
| `text_capture_tests` | 无视频载荷的文本采集 |
| `recording_tests` | 底层原始MJPG/AVI能力与时间戳（不是当前UI录视频） |
| `event_tests` | 逐事件时间历史 |
| `exposure_tests` | 相位、中点与记录分析 |
| `realtime_tests` | 并发解码、串口回放和绘图负载 |
| 应用CLI测试 | UVC头解析、合成延迟驱动下异步打开/取消/失败 |

自动回归使用合成数据/回放/注入驱动，不证明真实设备60FPS或绝对同步精度。具体通过/失败见`release/VALIDATION.md`，不把历史版本测试结果当成本次结果。

## 打包已有运行目录

整理后的运行目录只保留一个指定版本EXE，旁边保留DLL、Qt插件、许可和使用说明：

```powershell
.\scripts\package-release.ps1 -RuntimeDir D:\staging\WITStereoView-0.11.14-win64 `
  -Version 0.11.14 -OutputDirectory D:\releases
```

脚本检查版本EXE、Windows平台插件、许可目录、旧EXE及logs，生成运行目录内部`SHA256SUMS.json`和ZIP外部`.sha256`。

没有沿用原工程的`make-single-exe.ps1/Launcher.cs`：其默认版本为0.11.5，与当前快照不一致，且不是本次指定0.11.14 EXE的必要入口。本次分发普通运行目录ZIP，保留动态依赖和许可。

## 命令行诊断

以下以构建输出为例。建议在可写目录执行，报告输出路径不得与输入文件相同。

```powershell
# 版本；无硬件连接
.\build\WITStereoView.exe --version

# UART离线解析
.\build\WITStereoView.exe --replay-serial tests\fixtures\synthetic_imu_edges.bin --report replay.json

# 仅APP0元数据检查；样本不是完整照片
.\build\WITStereoView.exe --inspect-jpeg tests\fixtures\captured_pps1_header.jpg --report app0.json

# 用户提供的单个UVC payload header，非USB抓包
.\build\WITStereoView.exe --inspect-uvc 0c8f40e2010006120f00ff07 --report uvc.json

# 合成驱动检查，offscreen无窗口
$env:QT_QPA_PLATFORM = 'offscreen'
.\build\WITStereoView.exe --check-camera-startup startup.json
.\build\WITStereoView.exe --check-display display.json --plots
Remove-Item Env:\QT_QPA_PLATFORM

# 下面会枚举/访问相机；独占采集应与日常应用错开
.\build\WITStereoView.exe --probe inventory.json
.\build\WITStereoView.exe --smoke 30 --device 'PC Camera' --format 3840x1080 --report smoke.json
```

`--probe`读取设备/格式/参数，不自动开流；`--smoke`实际打开相机并额外保存帧和窗口PNG。`--analyze-exposure <directory>`分析已有记录；`--serial-file`GUI回放和`--replay-serial`离线解析不是同一入口。进程退出码应结合报告解读，尤其`smoke passed`不等于60FPS。
