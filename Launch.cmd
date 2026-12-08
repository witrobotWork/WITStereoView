@echo off
setlocal
if exist "%~dp0dist\WITStereoView.exe" (
  start "WIT Stereo View" "%~dp0dist\WITStereoView.exe"
) else (
  set "PATH=D:\Qt\6.12.0\mingw_64\bin;D:\Qt\Tools\mingw1310_64\bin;%PATH%"
  start "WIT Stereo View" "%~dp0build\WITStereoView.exe"
)
