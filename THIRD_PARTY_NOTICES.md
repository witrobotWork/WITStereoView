# 第三方组件清单

这是从现有工程和运行包整理出的来源与许可文件索引，不替代原许可文本。
原工程没有项目级 LICENSE，本次未替权利人选择开源许可。

| 组件 | 随包材料 |
| --- | --- |
| Qt / MinGW | Windows 包 licenses/ 下的 Qt 文本、模块 SPDX、GCC/MinGW/winpthreads 原许可 |
| Python 与打包依赖 | 各工作进程 _internal/ 与 licenses/ 下原随包文本 |
| OpenCV / NumPy | 标定、深度、识别组件 licenses/ 和 BUILD.json |
| MediaPipe 手部模型 | assets/models/gesture_recognizer.task；来源及哈希见 config/model-provenance.json |
| ONNX Runtime | algorithms/yolo/licenses/ 和 BUILD.json |
| YOLO11 ONNX 模型 | assets/models/YOLO-LICENSE.txt 与 YOLO_MODELS.json；原元数据标注 AGPL-3.0 / Enterprise |
| FFmpeg、多媒体 DLL | 随 Qt 多媒体部署的库；见 Qt 多媒体 SPDX 和 THIRD_PARTY_INVENTORY.json |
| 相机 ISP 原厂工具 | 仅 Windows 运行包 isp/OkSemiWriteTool.exe；原文件未附单独授权文本，源码包不含该二进制 |

源码包保留模型、来源元数据及现有许可文本。
`third_party/licenses/` 是运行包现有许可文件的副本，便于源码审阅；
`config/THIRD_PARTY_INVENTORY.json` 列出实际包含的组件版本和文件校验。
如果要公开发布或改变分发方式，应由项目权利人明确项目许可，
并确认原厂工具、模型和依赖的分发授权。
