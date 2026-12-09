# 视频采集与预览修改说明

更新日期 2026-12-09。分支 `video`，程序窗口版本 `0.11.6+PreviewGraph.5`。

## 源码基线

远端分支从仓库 `main` 的 0.8.4 建立。导入本机可编译的 0.11.6 工程，以及本轮 DirectShow、开关流和双目异常处理。现场 0.11.10 只有发布包，源码在另一台电脑。0.11.10 发布包用于核对日志和行为，分支版本以本机源码构建结果为准。

相比远端 0.8.4，本次导入还包括本机 0.11.6 已有的 IMU、曝光时序、同步验证和文本采集实现。下表主要记录本轮视频改动。

## 修改内容

| 范围 | 实现与行为 | 源码入口 |
| --- | --- | --- |
| DirectShow 构图 | 同一相机采集引脚经 Smart Tee 分成采集和系统预览两路。原始 MJPG 回调在采集支路，使用设备协商的格式并保留媒体时间。使用系统默认参考时钟，回读相机与采集端尺寸和帧间隔。 | [dshowcapture.cpp](../src/dshowcapture.cpp) |
| 切换分辨率 | 停止旧图、停用旧回调并拆图，再切到新格式。一般保留同一相机源。USB VID 1BCF / PID 0B15 切入 1920×1080、1280×720、1280×712 时完整释放旧源并重新绑定。主动断开和退出完整释放。 | [streamsettings.h](../src/streamsettings.h)、[dshowcapture.cpp](../src/dshowcapture.cpp) |
| 首帧与恢复 | 首张通过严格解码和内容检查的当前会话帧就绪后才报告首帧。相机参数在首帧后回读。停流时记录图状态、原生回调、无效缓冲和 DirectShow 事件。预览遇到持续异常时按现有策略最多自动重开一次。 | [mainwindow.cpp](../src/mainwindow.cpp)、[dshowcapture.cpp](../src/dshowcapture.cpp) |
| MJPG 校验 | 按 DirectShow 报告的实际有效长度读取，校验 JPEG 标记、SOF 尺寸和 EOI。允许合法 EOI 后的零填充。严格解码拒绝扫描数据损坏或会触发警告的样本。Windows 驱动负责 UVC 载荷拼帧。 | [protocols.cpp](../src/protocols.cpp)、[jpegdecode.cpp](../src/jpegdecode.cpp) |
| 双目异常与取证 | 在左右裁切和换眼前检查 3840×1080、2560×720 的原始半幅，覆盖整眼竖条和彩色竖条加黑带。异常时保留上一组正常双目画面。右键预览可按需保存一份原始 MJPG 问题帧，内存证据可跨自动重开保留。 | [previewdecoder.cpp](../src/previewdecoder.cpp)、[mainwindow.cpp](../src/mainwindow.cpp) |
| 格式列表 | 按设备公布的 MJPG 模式显示，去重并优先协商 60 FPS。3840×1200 从列表移除，配置、命令行和采集入口均拦截。3840×1080 仍可选择。1280×480 走左右目拆分。 | [streamsettings.h](../src/streamsettings.h)、[mainwindow.cpp](../src/mainwindow.cpp) |
| 回归测试 | 覆盖取消开流、关窗、异步切换、会话隔离、分辨率策略、坏帧恢复、原始坏帧保留和同步采集逻辑。 | [startupcheck.cpp](../src/startupcheck.cpp)、[jpeg_integrity_tests.cpp](../tests/jpeg_integrity_tests.cpp)、[CMakeLists.txt](../CMakeLists.txt) |

## AMCAP 对照和已观察到的结果

- 用户反馈 AMCAP 在这台相机上切换各分辨率都能马上出图，并确认 1920×1080 对照使用 MJPG 60 FPS。当前记录中，AMCAP 的切换时间来自现场体验描述。
- 旧的直接采集图中，1920×1080 可在 DirectShow 图已运行的情况下持续 44 秒没有首帧。Smart Tee 预览对照版两次切入同一模式分别用时 786 毫秒和 794 毫秒。加上原始采集支路后有 822 毫秒出图的记录，同一版本也出现过偶发零回调。
- 修订版曾复现一次 1280×720 在重绑和自动重开后仍无首帧。随后导入分支的 PreviewGraph.5 又完成了一次 1280×720 正常切换。因此仍需多轮往返验证其偶发超时。
- PreviewGraph.5 的一次现场测试中，3840×1080 冷启动首帧为 3.959 秒，切到 2560×720 为 3.925 秒，1920×1200 为 0.841 秒，1920×1192 为 0.869 秒，1920×1080 为 1.408 秒，1280×480 为 3.979 秒，1280×720 为 1.266 秒。数据是连接请求到首张通过当前检查的帧的耗时。
- 三份现场截图重建样本均触发竖条拦截。45 张历史 2560×720 实拍帧和 5 张历史 3840×1080 实拍帧通过新版检查。最新现场花屏的原始 JPEG 尚待采集并进行独立解码。

[交接与复测步骤](VIDEO_HANDOVER.md)
