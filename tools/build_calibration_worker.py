"""Build using a Python env with numpy, opencv-python-headless, pyinstaller."""
from pathlib import Path
import os
import tempfile
from importlib import metadata
import json
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WIT_BUILD_ROOT", str(Path(tempfile.gettempdir())/"WITStereoView_workers")))/"calibration"
work.mkdir(parents=True, exist_ok=True)
result = subprocess.run([sys.executable, '-m', 'PyInstaller', '--noconfirm', '--clean',
    '--onedir', '--console', '--name', 'stereo_worker', '--distpath', str(work/'dist'),
    '--workpath', str(work/'work'), '--specpath', str(work),
    '--exclude-module', 'matplotlib', '--exclude-module', 'onnxruntime',
    '--exclude-module', 'torch', '--exclude-module', 'scipy',
    str(root/'tools/calibration/stereo_worker.py')], capture_output=True, text=True, errors='replace')
(work/'build.log').write_text(result.stdout+result.stderr, encoding='utf-8')
print((result.stdout+result.stderr)[-2000:])
if result.returncode:
    raise SystemExit(result.returncode)
target = root/'dist/calibration_0162'
shutil.copytree(work/'dist/stereo_worker', target, dirs_exist_ok=True)
licenses = target/'licenses'
licenses.mkdir(exist_ok=True)
packages = {}
for name in ['numpy', 'opencv-python-headless']:
    dist = metadata.distribution(name)
    packages[name] = dist.version
    for f in dist.files or []:
        if 'license' in str(f).lower() and dist.locate_file(f).is_file():
            shutil.copy2(dist.locate_file(f), licenses/(name+'_'+f.name))
(target/'BUILD.json').write_text(json.dumps({'packages': packages,
    'runtime_network_required': False, 'model': 'pinhole-radtan5',
    'board_types': ['checkerboard', 'aprilgrid'],
    'aprilgrid_family': 'tag36h11', 'aprilgrid_layout': 'kalibr_bottom_left',
    'aprilgrid_detection_revision': 'aprilgrid_outer_border_v2',
    'aprilgrid_default_border_bits': 2, 'legacy_dataset_recovery': True,
    'opencv_reference': 'https://docs.opencv.org/4.x/d9/d0c/group__calib3d.html'}, indent=2)+'\n', encoding='utf-8')
print('Built', target/'stereo_worker.exe')
