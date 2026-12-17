@echo off
setlocal
set "appdir=%~dp0"
if not exist "%appdir%WITStereoView.exe" set "appdir=%~dp0..\dist\"
if not exist "%appdir%WITStereoView.exe" set "appdir=%~dp0..\"
if not exist "%appdir%WITStereoView.exe" (
    echo WITStereoView.exe not found. Run build.ps1 first.
    pause
    exit /b 1
)
cd /d "%appdir%" || exit /b 1
start "" "%CD%\WITStereoView.exe"
