"""Build lightweight offline ONNX worker; run using tools/yolo/requirements.txt env."""
from pathlib import Path
import os
import tempfile
import hashlib
from importlib import metadata
import json
import shutil
import subprocess
import sys
root=Path(__file__).resolve().parents[1]
work=Path(os.environ.get("WIT_BUILD_ROOT", str(Path(tempfile.gettempdir())/"WITStereoView_workers")))/"yolo";work.mkdir(parents=True,exist_ok=True)
for name in ['yolo11n.onnx','yolo11n-pose.onnx']:
    if not (root/'assets/models'/name).is_file():
        raise SystemExit('Export official models first: tools/export_yolo_models.py')
run=subprocess.run([sys.executable,'-m','PyInstaller','--noconfirm','--onedir','--console','--name','yolo_worker',
    '--distpath',str(work/'dist'),'--workpath',str(work/'work'),'--specpath',str(work),
    '--collect-all','onnxruntime',str(root/'tools/yolo/yolo_worker.py')],capture_output=True,text=True,errors='replace')
(work/'build.log').write_text(run.stdout+run.stderr,encoding='utf-8');print((run.stdout+run.stderr)[-2000:])
if run.returncode:raise SystemExit(run.returncode)
target=root/'dist/algorithms/yolo'
shutil.copytree(work/'dist/yolo_worker',target,dirs_exist_ok=True)
for name in ['yolo11n.onnx','yolo11n-pose.onnx','YOLO_MODELS.json','YOLO-LICENSE.txt']:
    shutil.copy2(root/'assets/models'/name,target/name)
packages={};licenses=target/'licenses';licenses.mkdir(exist_ok=True)
for name in ['numpy','onnxruntime','opencv-python-headless']:
    d=metadata.distribution(name);packages[name]=d.version
    for f in d.files or []:
        if 'license' in str(f).lower() and d.locate_file(f).is_file():shutil.copy2(d.locate_file(f),licenses/(name+'_'+f.name))
(target/'BUILD.json').write_text(json.dumps({'packages':packages,'runtime_network_required':False,'models':{
    name:hashlib.sha256((target/name).read_bytes()).hexdigest() for name in ['yolo11n.onnx','yolo11n-pose.onnx']}},indent=2)+'\n',encoding='utf-8')
print('Built',target/'yolo_worker.exe')
