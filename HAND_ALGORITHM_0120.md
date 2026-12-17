# 手部 21 关键点与手势识别 · 0.12.0

## 页面布局

| 页面 | 内容 |
|---|---|
| 双目 / 深度 | 左右目原始图像，下方独立深度区域；上下可拖动调整 |
| 手部算法 | 选择输入目、启动/停止、21 点骨架、手势与置信度、耗时、原始帧时间、JSON 导出 |
| 深度 / 点云 | 深度及点云两个视图区；当前为待接入状态 |
| 闪光灯 / 帧时序 | 保留原视频–曝光–IMU 对应验证和文本采集 |
| 固件升级 | 保留 GD32 与 ISP 升级 |

深度区域目前不生成伪深度。后续需要双目标定内参、畸变、左右相机外参、基线单位，再接入校正、视差和点云计算。手部模型的 z 和 world landmarks 不能替代双目测距。

## 使用步骤

1. 从完整 `dist` 目录启动 `WITStereoView.exe`，连接相机。
2. 切换到“手部算法”，选择“左目 / 单目”或“右目”，点击“启动识别”。
3. 手掌完整进入画面，适当光照，尽量减少遮挡。支持最多两只手，每只手 21 点。
4. 窗口显示骨架、点号、左右手模型标签、手势置信度、推理与请求往返耗时。
5. 点击“导出当前关键点”保存该次结果，包括输入帧、时间、输入目及原始模型输出。
6. 可点击“测试图片”加载本地 JPG/PNG/BMP 进行离线识别，点击“返回实时”恢复相机输入；停止识别会结束后台进程。

启动上位机或打开算法页不会自动启动模型。算法复用当前相机帧，不二次打开摄像头。单目模式不虚构右目；交换左右目也会同步改变算法裁剪。

## 关键点与手势

| 编号 | 部位 |
|---|---|
| 0 | 手腕 |
| 1–4 | 拇指，由根部到指尖 |
| 5–8 | 食指，由根部到指尖 |
| 9–12 | 中指，由根部到指尖 |
| 13–16 | 无名指，由根部到指尖 |
| 17–20 | 小指，由根部到指尖 |

模型静态手势类别为 `Closed_Fist`、`Open_Palm`、`Pointing_Up`、`Thumb_Down`、`Thumb_Up`、`Victory`、`ILoveYou`。界面显示中文；低于 0.5 置信度或 `None` 显示“未识别手势”。这是静态手势分类，不包含连续手语或挥手轨迹识别。

`landmarks` 的 x/y 归一化到所选输入目，不是双目合成图；z 是模型相对深度。`world_landmarks` 是模型估计值，不是标定双目重建。模型左右手判断保留原样，当前图像不镜像，左右手标签可能受拍摄视角影响。

## 图像与时间链路

```mermaid
flowchart LR
  C[现有 DirectShow 相机] --> D[原 MJPEG 后台解码]
  D --> E[选择单目或裁剪左右目]
  E --> I[等比缩到最长边 640 像素]
  I --> W[独立后台进程 / 离线 CPU 模型]
  W --> H[21 点 / 左右手 / 手势 / 置信度]
  I --> P[保存本次输入画面与原始帧元数据]
  H --> O[在对应输入画面叠加骨架]
  P --> O
  O --> U[算法页 / 关键点 JSON]
```

推理最多约 10 次/秒，一次只允许一个请求，忙时跳过中间帧，避免队列积压。相机采集帧率和原有 IMU/曝光记录不做降采样。算法没有相机、串口和网络访问操作。

算法画面是该次推理的输入图像，骨架不会叠在另一个更新的视频帧上。`source_frame` 保留相机原始帧号、设备 UTC、PC 收包单调时间和会话信息，不把推理完成时刻当采样时刻。图像文件没有设备 UTC 时明确标记无有效 UTC。推理引擎的 VIDEO 时间参数使用单调递增的提交时间，仅供跟踪；不用于替换设备时间或宣称物理同步。

切换输入、交换左右目、相机断开及实时结果停更超过约 2 秒会清除旧结果；推理返回时若输入已改变，则丢弃旧结果。切换到其他页面不提交新相机帧；停止识别才退出后台组件。

## 发布和验证

`dist/algorithms/hand` 包含 `hand_worker.exe`、`_internal` 运行库、`gesture_recognizer.task`、第三方许可证和 `BUILD.json`。运行不需要安装 Python，也无需在线下载模型。移动软件时保留完整 dist 目录。

后台使用 MediaPipe Gesture Recognizer，模型为固定版本 1 float16；来源和 SHA256 在 `BUILD.json`。官方资料：

- https://ai.google.dev/edge/mediapipe/solutions/vision/gesture_recognizer/python
- https://ai.google.dev/edge/mediapipe/solutions/vision/gesture_recognizer
- https://storage.googleapis.com/mediapipe-models/gesture_recognizer/gesture_recognizer/float16/1/gesture_recognizer.task

构建：用独立 Python 环境安装 `tools/hand/requirements.txt`，运行 `tools/build_hand_worker.py`；完整构建入口仍为 `tools/build_gd32_release.ps1`，可通过 `-HandPython` 指定该环境。Qt 工程需在 ASCII 路径构建，脚本会建立源文件副本。

验证覆盖：真实打包模型在官方 `thumb_up.jpg` 样例识别出 21 点及 Thumb_Up；无手图片、损坏 JPEG 恢复、重复时间参数和输入长度限制；Qt 端图像/帧号一致性、左右裁剪/交换、飞行中旧结果丢弃、单目限制和进程停止；小窗口/正常窗口截图及原采集、曝光计数、升级互锁回归。

测试图片只位于 `validation/hand_0120_20261210`，来源 `https://storage.googleapis.com/mediapipe-assets/`。样例验证不代表当前相机的实测精度；当前板卡的实时识别率、延迟及遮挡/光照适应性仍需现场测试。
