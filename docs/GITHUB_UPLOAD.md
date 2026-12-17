# GitHub 上传步骤

本次只整理本地文件，没有创建远端仓库或执行上传。

## 1. 仓库内容

解压 `WITStereoView-0.17.1-source.zip`。
以解压后包含 CMakeLists.txt 的目录作为仓库根目录，不把 ZIP 本身当源码。
已提供 `.gitignore`、`.gitattributes`、README、构建脚本、源码、依赖和文档。
不包含 .git 历史、dist、build、venv、日志或采集目录。

可以先在 GitHub 建一个空仓库，然后在源码目录执行：

```powershell
git init
git add .
git commit -m "Prepare WITStereoView 0.17.1 source release"
git branch -M main
# 将以下地址替换为自己的仓库地址：
git remote add origin https://github.com/YOUR_ACCOUNT/WITStereoView.git
git push -u origin main
```

GitHub 网页上传单文件上限为 25 MiB，Git 提交中单文件超过 100 MiB 会被阻止。
本次源码中的最大文件低于这两个限制，但整体源码更适合通过 Git 推送。

## 2. 完整运行包

在仓库 Releases 页面创建 `v0.17.1`，上传：

- `WITStereoView-0.17.1-Windows-x64.zip`
- `SHA256SUMS.txt`
- 可选：源码 ZIP（GitHub 也会按 tag 自动提供源码归档）。

运行包包含较大的原生库，不要解压后提交到 Git 仓库。
GitHub Release 单个附件必须小于 2 GiB；本次运行 ZIP 的实际大小见同目录 PACKAGE_SUMMARY.json。
`SHA256SUMS.txt` 对本次两个 ZIP 校验。

## 3. 版本说明和许可

Release 说明可直接使用 `docs/RELEASE_NOTES_0.17.1.md`。
原工程未指定项目级开源许可证，本次没有代为选择；
公开发布时需明确项目授权范围，现有第三方许可见 THIRD_PARTY_NOTICES.md。
尤其保留 YOLO 模型的原许可文件和相机 ISP 原厂工具的来源说明。

参考：

- https://docs.github.com/en/repositories/working-with-files/managing-large-files/about-large-files-on-github
- https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases
