# 构建说明

## 1. 主程序

仅支持 Windows x64。Qt Widgets/Multimedia 和 QtBundledLibjpeg 由 CMake 查找，
使用与 Qt kit 匹配的 MinGW，不能混用 MSVC kit。

准备 Qt 6（本次 6.12.0）、MinGW（13.1.0）、CMake（3.21+）、Ninja。
`build.ps1` 参数指定 Qt/编译器，CMake 与 Ninja 默认从 PATH 查找，
也可用 `-CMake <exe>`、`-Ninja <exe>` 明确指定。
不要依赖原开发电脑的 D 盘路径。

```powershell
.\build.ps1 -QtDir C:\Qt\6.12.0\mingw_64 `
  -CompilerDir C:\Qt\Tools\mingw1310_64\bin -RunTests
```

脚本将源码复制到全新临时目录，再执行 CMake/Ninja 和 windeployqt。
如系统临时目录含中文，指定一个新的英文目录 `-StageRoot C:\build\wit0171_01`。
构建完成保留目录，便于排错；不会删除现有构建目录。
默认输出 `dist/`。`-RunTests` 构建并运行协议、流计数、JPEG 完整性和 Kalibr 数据集四项回归。
其他测试目标由 CMake 提供，默认 EXCLUDE_FROM_ALL，按需显式构建。

只构建主程序时，独立算法/串口工作进程不会自动出现。
最快方式为提供已经解压的完整运行包：

```powershell
.\build.ps1 -QtDir C:\Qt\6.12.0\mingw_64 `
  -CompilerDir C:\Qt\Tools\mingw1310_64\bin `
  -RuntimeTemplate C:\releases\WITStereoView-0.17.1-Windows-x64
```

## 2. Python 工作进程

原构建 Python 为 3.12.10 x64，PyInstaller 6.22.3。
`requirements.txt` 按本机实际构建环境记录直接依赖版本；
`config/build-environment.json` 同时保留环境信息。
它们不是传递依赖完整锁文件，重新安装时可能出现不同的传递依赖。
准备源码和模型后，运行期无需联网。手部模型缺失时原构建脚本会下载模型。

分别创建环境，避免多个 OpenCV 发行包争用 `cv2`：

```powershell
py -3.12 -m venv .venv-gd32
py -3.12 -m venv .venv-hand
py -3.12 -m venv .venv-yolo
py -3.12 -m venv .venv-calibration
py -3.12 -m venv .venv-depth
.\.venv-gd32\Scripts\python.exe -m pip install -r tools\gd32\requirements.txt
.\.venv-hand\Scripts\python.exe -m pip install -r tools\hand\requirements.txt
.\.venv-yolo\Scripts\python.exe -m pip install -r tools\yolo\requirements.txt
.\.venv-calibration\Scripts\python.exe -m pip install -r tools\calibration\requirements.txt
.\.venv-depth\Scripts\python.exe -m pip install -r tools\depth\requirements.txt
```

然后执行：

```powershell
.\build.ps1 -QtDir C:\Qt\6.12.0\mingw_64 `
  -CompilerDir C:\Qt\Tools\mingw1310_64\bin -BuildWorkers `
  -Gd32Python .\.venv-gd32\Scripts\python.exe `
  -HandPython .\.venv-hand\Scripts\python.exe `
  -YoloPython .\.venv-yolo\Scripts\python.exe `
  -CalibrationPython .\.venv-calibration\Scripts\python.exe `
  -DepthPython .\.venv-depth\Scripts\python.exe
```

也可分别运行 `tools/build_*_worker.py`。
中间目录默认为 `%TEMP%\WITStereoView_workers\<组件>`，
可通过 `WIT_BUILD_ROOT` 环境变量指定英文路径。
输出子目录名称由 0.17.1 主程序固定使用：

| 源码 | 输出目录 |
| --- | --- |
| tools/gd32/worker.py | dist/gd32_0168 |
| tools/calibration/stereo_worker.py | dist/calibration_0162 |
| tools/depth/depth_worker.py | dist/depth_01611 |
| tools/hand/hand_worker.py | dist/algorithms/hand |
| tools/yolo/yolo_worker.py | dist/algorithms/yolo |

手部依赖中加入了原构建环境使用的 Pillow 版本。
YOLO 的两个 ONNX 和手部 task 已保存在 `assets/models/`，
正常构建无需重新导出。`tools/export_yolo_models.py` 是可选的开发工具，
需要另行准备 Ultralytics/PyTorch/ONNX 环境，不是运行依赖。

## 3. 相机 ISP 工具

原厂 `OkSemiWriteTool.exe` 为外部程序，没有源码。
可从配套运行包复用，或者通过 `-IspTool <原厂exe路径>` 复制到输出的 `isp/`。
缺少它不影响主程序编译和其他功能；相机 ISP 页面会提示缺少工具。

## 4. 构建结果与原始 EXE

发布包内的 `WITStereoView.exe` 直接复制自指定的 0.17.1，
SHA256 为 `3c7ab5ff48337642c61fd46f4226ca343a4a365f99cfcfd09f00b89851718b5d`。
源码与原构建暂存区逐文件一致。不同工具链、链接器和时间戳可能使重编 EXE 哈希不同，
这里不声称二进制可重现。
`local-build.json` 记录重编 EXE 的来源；原发布的 `release.json` 只对应原始发布 EXE。

## 历史 Python 对照测试

`tests/*_check.py` 中部分历史对照测试依赖未分发的现场图片、validation 数据或原开发目录。
这些脚本作为版本源码保留，不包含在默认 `-RunTests` 的四项测试内；需自行提供数据并调整路径。
