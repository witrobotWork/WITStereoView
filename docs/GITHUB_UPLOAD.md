# GitHub上传说明

## 准备好的两份内容

1. **源码仓库**：`WITStereoView-0.11.14/`，包含源码、资源、测试、文档与脚本，没有旧`.git`、构建缓存、SDK、旧EXE、现场图像和实测日志。
2. **运行发布附件**：`WITStereoView-0.11.14-win64.zip`，包含指定0.11.14 EXE、运行依赖、插件和现有第三方许可。应放到Release附件，不混进源码历史。

源码ZIP供存档或解压上传，ZIP内部仅一层工程根目录。不要将外层“GitHub发布”整个目录作为源码仓库提交，因为其中还包含单独运行包、构建验证产物和归档。

本次只做本地整理，没有创建远程仓库、上传、提交或推送。原工作目录里的Git历史也未被复制或改写。

## 初始化新的本地仓库

先在GitHub建立自己名下的仓库，再在**整理后的源码目录**执行：

```powershell
git init -b main
git add .
git status --short
git commit -m "Import WIT Stereo View 0.11.14"
```

确认待提交内容后，用你自己的仓库地址添加`origin`并推送；本说明不预填仓库所有者。若已有仓库，建议在单独分支导入并评审，不覆盖已有历史。

根目录`.gitignore`排除build、artifacts、dist、EXE、DLL、ZIP与采集日志。`tests/fixtures`中的小型协议回归样本需要保留，不要用忽略全部bin/jpg的方式把测试删掉。

## Release内容

建议版本标签`v0.11.14`，附运行ZIP及其SHA256，也可附源码快照ZIP。说明中应保留：

- 四项计数、逐周期验证、IMU分组与文本采集用途。
- 当前采集不保存视频图像，算法/深度为占位。
- 1200p60未稳定、预览约30FPS调度的已知限制。
- 0.11.14启动短周期排除条件，原始计数和证据保留。

`release/RELEASE_NOTES.md`可直接作为Release说明起稿，`release/VALIDATION.md`记录本次整理后的构建检查结果。

## 许可和样本

项目许可证尚未指定，本次没有代替所有者选择开源授权。确定后补正式LICENSE，并复核Logo和第三方分发材料。仓库中的协议样本按`tests/fixtures/README.md`区分真实UART片段和合成样本，未加入现场相机照片。
