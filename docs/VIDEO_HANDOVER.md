# WIT Stereo View 上位机修改交接

更新日期 2026-12-09。交接对象是后续负责 Windows 上位机、UVC 摄像头和同步验证的开发与测试人员。

## 交接状态

- 工程分支 `video`，构建显示版本 `0.11.6+PreviewGraph.5`。CMake 工程版本仍为 0.11.6。
- 设备为 Windows 中的 `PC Camera`，对应 USB 标识 VID `1BCF` / PID `0B15`。同一台设备按 MJPG 60 FPS 做对照。现场反馈 AMCAP 切换分辨率可马上出图，当前上位机仍存在部分模式首帧需约四秒以及 1280×720 偶发零回调的问题。
- **优先未结项**包括 1280×720 偶发开流无样本、3840×1080 和 2560×720 的现场右目花屏来源，以及现场 0.11.10 源码与本分支的功能差异核对。
- 本分支的异常条纹拦截和手动取证已经实现。确认并修复产生异常图像的环节，仍需真正的相机原始问题帧。
- 修改明细与已观察到的首帧耗时见 [视频采集与预览修改说明](VIDEO_CHANGES.md)。

## 构建和运行

验证环境是 Windows x64、Qt 6.12.0 MinGW 64 位、MinGW GCC 13.1、CMake 和 Ninja。Qt 安装应包含 Widgets、Multimedia 和 `Qt6BundledLibjpeg` 的 CMake 配置。以下命令从仓库根目录运行。实际 Qt 安装目录按本机调整。

```powershell
git switch video
$qtRoot = 'D:/Qt'
& ./build.ps1 -QtRoot $qtRoot -Deploy
```

启动 `dist/WITStereoView.exe`，保留同目录的 DLL 和插件。选择 `PC Camera`，先连接并等首帧，再在分辨率下拉菜单选目标格式并点“应用格式”。做视频专项复测时只让一个应用占用相机。若收到 `0x80070005`，先核对测试环境的设备访问权限，区分相机绑定失败和开流后零回调。

## 运行自动回归

`build.ps1` 默认编译应用。测试目标按需编译后再运行 CTest。

```powershell
$qtRoot = 'D:/Qt'
$env:PATH = "$qtRoot/6.12.0/mingw_64/bin;$qtRoot/Tools/mingw1310_64/bin;$env:PATH"
$cmake = "$qtRoot/Tools/CMake_64/bin/cmake.exe"
$ctest = "$qtRoot/Tools/CMake_64/bin/ctest.exe"
$targets = @(
    'text_capture_tests', 'jpeg_integrity_tests', 'frameimusync_tests',
    'reception_pipeline_tests', 'syncverification_tests', 'streamaudit_tests',
    'samplegrabber_tests', 'recording_tests', 'event_tests',
    'protocol_tests', 'exposure_tests', 'realtime_tests'
)
& $cmake --build build --parallel 6 --target $targets
& $ctest --test-dir build --output-on-failure
```

本次从独立 `video` 工作树构建 Release 和便携目录，16 项 CTest 全部通过。便携目录在去掉 Qt 开发环境路径后也通过了合成驱动切换格式和退出检查。

`async_camera_startup_cancel_and_failure` 使用合成驱动做开流、取消、切换、重开和退出回归。`strict_jpeg_and_reopen_integrity` 检查 JPEG 结构、异常图像、坏帧证据和会话隔离。实机分辨率、出图耗时和长时间稳定性需要另行验收。

## 现场复测顺序

| 检查 | 建议记录 |
| --- | --- |
| 开流与切换 | 同一相机、固件、USB 口、MJPG 60 FPS。分别在 AMCAP 和上位机上做 3840×1080 → 1920×1080 → 1920×1072，以及 1280×712 ↔ 1280×720，多做几轮。记录请求时刻、首帧、自动重开、原生回调计数。 |
| 双目画面 | 在 3840×1080 和 2560×720 分别确认两眼。出现竖条时右键任一预览格，选择“保存原始 MJPG 问题帧…”。记录分辨率、换眼开关、帧号和运行日志。 |
| 断开与退出 | 断开后确认日志记录设备释放，关闭后确认进程退出，再验证 AMCAP 能重新连接相机。 |
| 格式限制 | 确认 3840×1200 未出现在可选列表中。旧配置或命令行请求 3840×1200 应在设备采集前被拦截。 |

## 排查入口

1. **没有原生回调**。在日志里比对驱动格式回读、采集端实际连接、`Run`、`GetState` 和停流时的原生回调数。如果运行状态为 2、原生回调为 0，先比对 AMCAP 图、源引脚启动行为以及 UVC Probe/Commit 和首个 USB 视频载荷。用命令行参数 `--capture-graph` 可切到直接采集图做对照，默认图是 Smart Tee 双支路。
2. **收到样本但没出图**。查结构拒绝、严格解码失败、首帧尺寸或条纹状态。端到端定位花屏时，对同一份现场原始 MJPG 用独立解码器查看两个原始半幅，再与应用预览比较。保存问题帧的入口只写操作者选定的位置，原始帧和测试截图留在本地取证目录。
3. **UVC 与时间戳边界**。应用接到 Windows 驱动已组装的 MJPG 样本。逐包 UVC FID、EOF、ERR、PTS/SCR 和 Probe/Commit 需要 USB 层采证。`--inspect-uvc` 用于离线查看已取得的头字节。APP0/PPS1 时间、DirectShow 媒体时间和主机接收时间属于不同时间域，单条设备时间跳变不能用来判定开流失败。
4. **代码位置**。原生图和生命周期在 [dshowcapture.cpp](../src/dshowcapture.cpp)，分辨率策略在 [streamsettings.h](../src/streamsettings.h)，JPEG 结构和元数据在 [protocols.cpp](../src/protocols.cpp)，严格解码和坏帧证据在 [jpegdecode.cpp](../src/jpegdecode.cpp) 与 [previewdecoder.cpp](../src/previewdecoder.cpp)，一键启动、格式应用、预览和导出在 [mainwindow.cpp](../src/mainwindow.cpp)。

运行日志位于程序旁的 `logs/`。提交故障记录时附上软件版本、摄像头固件、测试序列、失败帧或时间点。公开仓库用脱敏的结论与必要协议样本交接，原始画面、完整现场日志和打包产物留在本地。
