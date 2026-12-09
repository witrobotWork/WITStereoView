# WIT Stereo View 视频采集分支

`video` 分支维护 SPCA2688 摄像头的 DirectShow 开关流、多分辨率预览、双目异常检测与取证。目前程序版本为 `0.11.6+PreviewGraph.5`。

- [视频采集与预览修改说明](docs/VIDEO_CHANGES.md)
- [上位机修改交接](docs/VIDEO_HANDOVER.md)

## 维特智能全局双目相机上位机 · WIT Stereo View 0.8.4 · 历史资料

0.8.4 修复 Debug 正常、Release 无法取流的问题：将 Windows Sample Grabber COM 接口声明改为具备外部链接的共享声明，保留 Release 的 `-O3` 优化；增加真实 COM 接口回归检查和接收端配置错误日志。详见 [Release 取流修复说明](RELEASE_CAPTURE_FIX_084.md)。

当前版本 **0.8.3**：新增无效 JPEG 帧保护——结构不完整的相机样本不再进入预览和 AVI，预览保持上一幅正常画面，坏帧计数写入 `summary.json` 并在日志提示；用 3628 帧实机数据回放校验 0 误杀。详见 [0.8.3 说明](PREVIEW_JPEG_GUARD_083.md)。

上一版 **0.8.2**：录制改为“会话根目录 + 每设备一个子目录”的 EGOViewer 风格布局，根 `session.json` 提供 `devices` 索引；新增录制前 8 GiB / 录制中 2 GiB 磁盘守卫、录制期间阻止系统睡眠、相机设备时间跳变检测与稳定后自动重标定，状态栏显示缓存与磁盘剩余。详见 [0.8.2 说明](EGO_FOLDERS_AND_6H_082.md)。

上一版 **0.8.1**：录制开始会自动启动曝光中点标定（已有采集/就绪模型不覆盖），并在 `summary.json` / `exposure_summary.json` 新增 `midpoint_calibration_conclusion`，直接给出每路实测原始−中点中位、P95−P05、门限对比、是否成立固定偏移和帧时间戳相对曝光下降沿的落点。门限不满足时仍不生成校正时间，只给出可执行建议。详见 [0.8.1 说明](CALIBRATION_AUTOSTART_081.md)。

上一版 **0.8.0**：视频工作区调整为 2×2，上排为左右目原始图像，下排预留算法画面与深度图；左下显示 IMU 实时数值和三轴折线，相机参数通过按钮打开独立窗口。录制区位于相机连接栏下一行，可预选并记住保存目录，直接开始录制并独立显示时间；日志移到窗口底边。详见 [界面与操作说明](WORKSPACE_080.md)。原始视频、完整 IMU、时间戳及逐秒帧数的文件格式见 [录制说明](RECORDING_070.md)。

修复了未连接设备也能开始空记录、较旧预览帧覆盖最新接收元数据的问题；为串口连接增加独立编号，并限制录制期间的设备切换和文件回放。下方保留历史版本说明。

Windows 桌面程序，C++17 + Qt Widgets + DirectShow 取流，Qt Multimedia 用于图像显示。使用用户提供的 WIT 品牌图片及图标。

0.6.5 在绿色视频帧的指向详情中同时显示两路曝光中点和该帧当时的标定校正值；用会话与接收索引关联，暂停时同步冻结。相机开流和 UVC 参数操作移到专用线程，连接按钮立即反馈，日志记录启动阶段、首帧耗时、等待及失败；支持异步取消、断开和关闭窗口。运行日志可在所有页展开查看，并保存在程序目录的 `logs` 文件夹；小窗口下曲线页允许滚动，避免控件挤压重叠。详见 [0.6.5说明](ASYNC_START_065.md)。

0.6.4 新增**曝光中点时间戳与固定偏移标定**。按已确认的曝光上下沿和同源UTC，逐通道计算 `中点 = 上升 + (下降−上升)/2`，保留原始帧戳，并在图中用紫/粉色 M 标记中点。“曝光中点 / 标定”页可采集120帧，以中位偏移换算最新帧，并显示稳定性和残差；曝光、会话或时钟变化会使旧模型失效。记录时新增 `exposure_midpoints.csv`；两路仍以PA15/STROBE2、PB3/STROBE1标识，左右目映射待确认。见 [曝光中点标定说明](MIDPOINT_CALIBRATION.md)。

0.6.3 移除曲线与事件单元格的遮挡式浮动提示。最新视频帧和两路闪光灯上下沿UTC固定显示在图表上方，图表/事件列表滚动时仍可读；鼠标指向事件时，历史详情显示到固定信息栏。合并时间轴实时缩放保持跟随，拖动才进入历史浏览；新增蓝色“回到实时”按钮，恢复200 ms实时窗口并继续绘图。详见 [0.6.3说明](TIMESTAMPS_063.md)。

0.6.2 改善实时数据的新鲜度：5 ms串口读取超时、实时批次最大4096字节、最新值先发布后写盘；界面采集轮询16 ms，文字更新节流20 ms，较重的明细刷新独立限速。合并时序图下新增**逐事件时间戳**列表，两路每个上升沿、下降沿及每帧均单独列出，直接查看完整微秒UTC和MCU计时。列表保留最近10,000条，暂停绘图时一同冻结，采集和完整记录继续。详见 [0.6.2使用与验证](REALTIME_062.md)。

0.3 已集成串口时间戳 IMU、PA15/PB3 闪光灯逐沿事件、摄像头原始 JPEG APP0/PPS1 帧序号与时间。详细协议、使用步骤和记录格式见 [SYNC_PROTOCOL.md](SYNC_PROTOCOL.md)。所有解析均为 C++，不依赖 Python 或 Qt SerialPort。

0.4 优先优化相机开流时的串口实时解析与数据更新：JPEG 后台解码、暂停隐藏预览的解码、逐帧头独立更新、串口 CRC 查表与延后 UTC 文本格式化、短锁批量发布、表格复用；新增六轴 IMU、两路闪光灯和帧时间曲线。使用与性能指标见 [REALTIME_PERFORMANCE.md](REALTIME_PERFORMANCE.md)。

0.5 新增 **曝光时序验证**，逐帧比较 PPS1 与两路曝光上下沿、保存完整比较和摘要、支持同会话离线复核。采集步骤及精度判定范围见 [EXPOSURE_VALIDATION.md](EXPOSURE_VALIDATION.md)。当前没有实机共采数据，软件不把周期相位波动当作绝对同步精度。

0.5.1 恢复最初的深色界面；曲线支持鼠标滚轮缩放、左键平移、双击恢复最新位置及 s/ms/μs 自适应刻度，采集和记录继续。使用见 [WAVEFORM_VIEW.md](WAVEFORM_VIEW.md)。

0.6 新增顶部 **一键启动**，并将两路闪光灯与视频帧标记合并到同一个时间戳轴；可切换设备 UTC / 主机接收轴。使用见 [COMBINED_TIMELINE.md](COMBINED_TIMELINE.md)。

0.6.1 修复后台解码线程启动时的成员初始化竞态，增加“有采集帧但预览未更新”的诊断；串口改为20毫秒批量读取、250毫秒采样一次驱动队列，正常断开等待读取超时后由接收线程关闭句柄。实时曲线新增两路“视频帧 − 最近下降沿”有符号微秒差值，悬停历史帧线可查看对应差值，暂停时一起冻结。移除 USB UVC 头手动解析页，保留相机参数控制和 JPEG APP0/PPS1 帧时间戳解析。排查与验证范围见 [STABILITY_061.md](STABILITY_061.md)。

## 直接运行

双击 `Launch.cmd`，或运行 `dist/WITStereoView.exe`。请保持 `dist` 内 DLL 和插件目录完整。

仅下载源码包时，先通过 Qt Creator 构建，或运行 `build.ps1 -Deploy` 生成 dist。

1. 关闭占用同一相机的 AMCap、CyperStereo 或其他取流软件。
2. 选择摄像头、分辨率，点击“连接相机”。没有列出设备时点击“刷新设备”。默认请求 MJPG、60 FPS。
3. 默认自动显示：3840×1080、3840×1200、2560×720 按左右拼接双目显示，其余尺寸显示单目完整画面。可手动选择“双目画面 / 单目画面”，也可交换左右目、开启参考线。
4. 修改分辨率后点击“应用视频格式”，软件会短暂停止并重新开启视频流。
5. 参数栏仅展示驱动支持的项目，可改曝光、增益、亮度、对比度、白平衡、对焦等；支持自动的项目有自动开关。每次修改后回读驱动实际值。更多参数可打开“原生属性页”。
6. “保存快照”可保存原始 PNG 和拆分的左右目 PNG；“保存参数 / 载入参数”使用 JSON 文件保存和重新应用视频格式与参数。
7. 在 **IMU / 闪光灯 / 帧时间** 页连接 CH340，默认 1000000 / 8N1 / 无流控；支持原始串口文件回放、完整 CSV/JSONL 记录、APP0 原始字段查看及单个 USB UVC 头解析。相机与串口可分别连接。

## 分辨率与画面

下拉列表只保留当前设备支持的 MJPG 项，并按尺寸去重：1920×1080、3840×1080、1920×1192、1920×1200、3840×1200、1280×712、1280×720、2560×720。默认优先选择 3840×1080。未被驱动枚举为 MJPG 的尺寸不会伪造为可用项。

软件恢复最初的深蓝色背景与控制面板，保留维特 Logo，不再使用照片背景；实时视频保持原始图像。

自动单双目模式依据本相机的已知拼接尺寸选择。标准 UVC 格式没有镜头数量标记，特殊尺寸或其他拼接方式请手动切换。

## 实时帧率

- 底部只显示 **实时帧率 FPS**：DirectShow 接收回调收到的样本帧数，除以单调时钟统计区间，约每秒刷新。
- 平均帧率、累计帧数、预览刷新率和实际分辨率卡片已移除。
- 双目分屏是将同一帧水平等分；左右目使用同一个帧率。不能据此证明两个传感器曝光同步，也不支持两个独立 USB 设备的同步采集。
- 通过 DirectShow 的 `AvgTimePerFrame` 请求 60 FPS，设置后回读驱动格式。设备最高帧率低于 60 时选择其最高可用帧率；驱动若拒绝目标间隔，尝试其原生 MJPG 间隔并在日志中提示。实际到帧率仍受曝光与带宽影响，以实时帧率显示为准。

## 相机参数的限制

参数接口为 Windows DirectShow `IAMCameraControl` / `IAMVideoProcAmp`；视频取流也使用 DirectShow，与 AMCap 一致。MJPG 保留压缩采集，在后台仅解码用于界面显示的最新帧；同步页不等待图像解码。

- 调节范围、步长、自动支持情况均由当前设备驱动提供；不可调参数不会伪造为可用控制项。
- Windows 标准曝光值通常为 log₂(秒)，界面同时给出估算毫秒数。厂商私有曝光寄存器、左右目独立寄存器以及 UVC Extension Unit 不在本版范围内。
- 相机固件拒绝的设置会显示错误；驱动回读成功只能证明接口返回该值，仍需用真实画面验证效果。
- 参数文件绑定当前设备 ID；不会自动向不同设备应用，也不会把参数写入相机非易失存储。相机掉电后的保持能力由固件决定。
- 本版通过 UVC 接收全局快门相机图像；全局快门由传感器决定。软件不会将滚动快门相机变为全局快门。
- 本版不包含录像、标定、深度计算或外触发配置。实时帧时间来自 JPEG APP0/PPS1；USB payload 的 PTS/SCR 仅解析用户输入/导入的原始头，不声称 DirectShow 已提供 USB 层头。

## 本机 Qt 环境检查（2026-12-03）

| 组件 | 检查结果 |
| --- | --- |
| Qt | `D:/Qt/6.12.0/mingw_64`，qmake 报告 6.12.0 |
| 编译器 | Qt 配套 MinGW-w64 GCC 13.1.0，64 位 |
| Qt Creator | 20.0.2，已配置 Desktop Qt MinGW 64-bit，且为默认 Kit |
| CMake / Ninja / GDB | 已找到，CMake 为 3.30.5 |
| Qt 模块 | Core、Gui、Widgets、Multimedia、MultimediaWidgets、Concurrent 已找到；本版使用 Widgets 与 Multimedia |
| 多媒体插件 | `windowsmediaplugin.dll`、`ffmpegmediaplugin.dll` 已找到 |
| 平台及图像插件 | qwindows、JPEG、PNG 内置支持、ICO、SVG 可用 |
| Creator 插件 | Designer、CMakeProjectManager、ClangCodeModel、ClangFormat、ClangTools 已找到 |
| Vulkan SDK | 未找到。此程序不依赖 Vulkan，已成功编译 |
| SerialPort 模块 | 此安装中未找到；串口接收使用原生 Win32 API，不依赖该模块 |

对当前版本而言，必要的 Qt 组件与工具已安装齐全，无需安装额外编译器或 OpenCV。

## 在 Qt Creator 中打开

打开 `CMakeLists.txt`，选择 **Desktop Qt 6.12.0 MinGW 64-bit** Kit，调试时选择 Debug，发布时选择 Release。代码工程使用 CMake，无需 `.pro` 文件。避免改用 PATH 上其他版本的 MinGW。

更新后先停止正在运行的旧程序，再按 Ctrl+B 编译；Ctrl+R 普通运行，F5 断点调试。

命令行构建：

```powershell
.\build.ps1 -Deploy
```

构建脚本默认 Qt 根目录 `D:\Qt`。通过 `-QtRoot` 可以替换根目录；若 Qt 或编译器版本改变，也需相应修改脚本中的版本子目录。

## 放入 D 盘

预期工程位置：`D:\WitWork\Qt\WITStereoView`。

当前会话创建该目录被权限拒绝，因此实际工程先放在交付目录。解压工程包到可写位置后，在普通本机 PowerShell 中运行：

```powershell
.\Copy-To-D.ps1
```

脚本复制源码、素材、验证结果与可运行程序，保留原始文件，不覆盖已有目标目录，不复制包含绝对路径的 `build` 缓存。若目标目录已存在，可传入 `-Destination 'D:\WitWork\Qt\WITStereoView_新版本'`。

## 验证情况

0.3 的协议/记录测试、真实串口样本对照及同步页检查见 `SYNC_PROTOCOL.md` 和 `validation/v0.3`。旧版记录保留供追溯，不视作新版实时联调结论。

- 0.2 的 Debug / Release 配置和 MinGW 编译成功，启用了 `-Wall -Wextra -Wpedantic`。
- `--check-display` 使用生成的 3840×1080 红蓝图验证 JPEG 解码、左右裁切、左右交换、单目完整显示、8 种尺寸筛选去重及自动布局规则；结果见 `validation/v0.2/display-check.json`。
- 检查并保存了新版程序的背景与精简界面：`validation/v0.2/display-check.json.window.png`。
- DirectShow 已列出 **Integrated Camera** 与 **PC Camera** 两个实体设备。两者绑定摄像头驱动时均返回 **0x80070005（拒绝访问）**，未取得视频帧或参数范围，因此本会话未完成真实取流、分辨率切换、FPS 或调参效果验证。详见 `validation/devices.json` 与 `validation/hardware-access-check.json`。本结果是访问失败报告，不能当作硬件通过报告。
- 桌面控制接口失败，未能读取 CyperStereo / AMCap 的实际窗口。界面使用通用相机工作台布局，并非已逐项复刻 CyperStereo。

诊断命令（运行完成自动退出）：

```powershell
.\dist\WITStereoView.exe --probe devices.json
.\dist\WITStereoView.exe --check-display display-check.json
.\dist\WITStereoView.exe --smoke 15 --device "PC Camera" --format 3840x1080 --report camera-test.json
```

`--smoke` 保存真实到帧统计、帧尺寸、错误、最后一帧和界面图；没有有效帧或图像转换失败则退出码为 2。诊断文件由用户指定目录保存，不会发送到外部。

## 代码结构

| 文件 | 功能 |
| --- | --- |
| `src/mainwindow.*` | 中文界面、设备枚举、格式切换、参数配置、FPS、快照 |
| `src/dshowcapture.*` | DirectShow 设备/格式枚举、原生视频采集、最新样本缓存与独立帧计数 |
| `src/videoview.*` | 保持比例显示、同帧左右裁切、参考线 |
| `src/uvccontrols.*` | DirectShow 控制、范围查询、读写回读、驱动属性页 |
| `src/displaycheck.h` | 生成图像的显示验证 |
| `src/streamsettings.h` | 分辨率白名单、MJPG 去重、60 FPS 目标与单双目规则 |
| `src/protocols.*` | 串口混流、CRC、APP0/PPS1、ASCII/RMC、原始 UVC 头解析 |
| `src/serialreceiver.*` | 后台原生串口接收、文件回放、逐记录 CSV/原始字节保存 |
| `src/syncpanel.*` | IMU/边沿/帧时间界面、时基选择、接收配对、记录与检查工具 |
| `tests/protocol_tests.cpp` | 协议、分片、连续性、时基与完整记录测试 |
| `build.ps1` | 编译与 windeployqt 运行依赖打包 |
| `Copy-To-D.ps1` | 复制到用户指定的 D 盘项目目录 |

Qt / 第三方运行库许可证见 `dist/licenses`；发布程序时保留这些文件。

接口参考：

- [Qt QCamera](https://doc.qt.io/qt-6/qcamera.html)
- [Qt QVideoFrame](https://doc.qt.io/qt-6/qvideoframe.html)
- [Microsoft 相机参数接口](https://learn.microsoft.com/en-us/windows/win32/directshow/configure-the-video-quality)
