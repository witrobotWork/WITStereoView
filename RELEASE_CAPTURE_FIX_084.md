# 0.8.4 Release 取流修复（2026-12-07）

已定位并修复 Debug 能预览、Release 停在视频格式回读后的问题。保留现有 0.8.1～0.8.3 的自动标定、录制目录及 JPEG 完整性检查功能。

## 原因与证据

`src/dshowcapture.cpp` 原先将 SampleGrabber、GrabberCallback 两个 COM 接口声明在匿名命名空间中。Windows 在外部 COM 组件里实现这些接口，但匿名类型让 GCC 的 Release 优化按本翻译单元内的继承关系推断虚调用，导致 `SetMediaType` 处异常控制流。

原日志中 Debug 能走到“正在连接视频流与接收端”和首帧，Release 停在“驱动格式回读”。独立复现不访问摄像头，只调用 Windows 真正的 Sample Grabber COM 组件：

| 接口声明 | 编译选项 | 结果 |
|---|---|---|
| 原匿名命名空间 | -O0 | 正常返回 PASS |
| 原匿名命名空间 | -O3 | 创建 COM 成功，在 SetMediaType 前打印后超时（5 秒） |
| 外部可见声明 | -O3 | 所有调用正常返回 PASS |

复现源码与结果保存在 `validation/release_capture_fix/`。这将编译优化与接口声明之间的关系直接复现，修复不需要关闭 Release 优化或安装额外运行库。

## 修改

- 新增 `src/samplegrabberinterop.h`，在具备外部链接的 `DirectShowInterop` 命名空间中统一定义 COM ABI，并由生产代码与测试共同使用。
- 配置接收接口时增加阶段日志和 HRESULT 检查，失败时提供明确错误信息。
- 增加 `optimized_samplegrabber_com_interface` 回归检查，调用真实 Windows COM 接口 25 轮，并在 Debug 构建时也以 -O3 编译该检查。
- 应用版本更新为 0.8.4，Release 仍使用 -O3 -DNDEBUG。

## 验证与范围

- Release 全部 8 组 CTest 通过，耗时 54.91 秒，涵盖 COM、原始视频录制及时间戳、逐事件历史、协议、曝光分析、并发解码/串口/曲线、异步启动取消。
- Qt Creator 的 Debug 和 Release 目录均重新编译成功，两者的优化 COM 检查分别通过。
- 已更新 `dist/WITStereoView.exe`，生成 `WITStereoView_0.8.4_single.exe`；已校验单文件包内主程序与 dist 主程序 SHA256 一致。
- 实机 smoke 未通过：本次执行环境访问相机返回 0x80070005，未能取得外接 PC Camera 的格式列表。因此尚未确认真实双目预览帧率。该限制与原日志中已经完成设备绑定、格式回读后的 Release 卡点分属不同阶段。

## 使用

通过 `Launch.cmd` 或 `dist/WITStereoView.exe` 启动新版 Release；需要复制到其他目录时使用 `WITStereoView_0.8.4_single.exe`。标题应显示 0.8.4。旧的 0.8.3 单文件包仍然是旧程序。

源码修改前的备份位于 `D:\WitWork\WITStereoView_before_release_fix_20261207`。
