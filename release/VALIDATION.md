# 0.11.14工程整理验证

验证日期：2026-12-09。此文件记录本次整理后的实际检查，不代替硬件验收。

## 源码与选定程序

- 整理后的69个原有源码、构建入口、测试和资源文件，与原工程逐文件SHA256一致；指纹见`source-sha256.json`。
- 没有修改应用逻辑。新增内容是文档、忽略规则、问题模板、构建和打包脚本。
- 运行发布包保留用户选定的原始`WITStereoView_0.11.14.exe`，版本输出为`0.11.14+VideoFirst`。
- 原始EXE SHA256：`41a307b2158a7db7c3ed2880589f90d6347594a1a1c7e2c1d8b2190f001cc9c2`。
- 重编译产物用于检查工程可构建，没有替换选定的发布EXE，也不声称两者位级一致。

## 独立构建与回归

在英文目录映射下，使用Windows x64、Qt 6.12.0 MinGW 64-bit、GCC 13.1.0、CMake和Ninja进行Release构建。应用和全部12个测试程序构建成功，CTest **15/15通过**，测试总耗时187.69秒。

| CTest测试 | 结果 | 耗时/秒 |
|---|---|---:|
| text_only_capture_without_video | 通过 | 8.23 |
| strict_jpeg_and_reopen_integrity | 通过 | 6.44 |
| full_rate_frame_imu_groups | 通过 | 1.53 |
| batched_reception_and_missing_edge_diagnosis | 通过 | 5.60 |
| video_exposure_correspondence_verification | 通过 | 1.05 |
| stream_counts_and_cycle_correspondence | 通过 | 0.54 |
| accelerated_four_hour_cycle_audit | 通过 | 98.88 |
| optimized_samplegrabber_com_interface | 通过 | 1.65 |
| original_video_recording_and_timestamps | 通过 | 29.73 |
| per_event_timestamp_history | 通过 | 4.89 |
| mixed_stream_and_camera_headers | 通过 | 6.37 |
| exposure_phase_and_recording_analysis | 通过 | 1.67 |
| concurrent_decode_serial_and_plots | 通过 | 7.13 |
| uvc_cli_valid_header | 通过 | 1.24 |
| async_camera_startup_cancel_and_failure | 通过 | 10.98 |

加速四小时审计使用合成时间轴，不是持续四小时真实设备测试。并发、相机启动及显示检查使用回放、合成数据或注入驱动。

## 发布运行目录

对选定原始EXE的独立运行目录，移除PATH中的开发Qt路径并清除插件路径覆盖后，使用offscreen平台完成：

- 版本查询：退出码0。
- 合成串口样本离线解析：退出码0。
- 显示与绘图检查：退出码0，结果`passed=true`。
- 异步相机启动/取消/失败检查：退出码0，结果`passed=true`。

结构化结果见`portable-check.json`。这些检查没有打开真实相机视频流。

新增`build.ps1 -Deploy`也已实际执行：增量构建、windeployqt部署、第三方许可复制、运行目录整理、ZIP与SHA256生成均完成。CMake提示缺少可选Vulkan头，windeployqt提示从PATH查找编译器运行库；最终目录包含三项MinGW运行库，以上提示未导致构建或打包失败。

## 检查边界

本次检查确认工程能独立构建，现有自动回归通过，选定程序能在整理后的运行目录执行上述检查。没有在本次整理中重新进行3840×1200/60FPS设备验收、USB抓包、长期硬件稳定性或物理曝光同步实验；已有设备问题及结论边界见[已知问题](../docs/KNOWN_ISSUES.md)。

发布前后源码与运行目录检查汇总见`package-check.json`。原始构建日志和临时诊断图片保留在本地整理输出的“验证”目录，没有混入源码仓库。
