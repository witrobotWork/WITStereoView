@echo off
cd /d "%~dp0"
start "" "%~dp0WITStereoView.exe" --depth-tab --depth-calibration "%~dp0depth_01611\default_stereo.yaml"
