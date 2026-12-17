"""Run with the isolated Python interpreter containing tools/hand/requirements.txt."""
from pathlib import Path
import os
import tempfile
import hashlib
import json
import shutil
import subprocess
import sys
import urllib.request
from importlib import metadata

root = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WIT_BUILD_ROOT", str(Path(tempfile.gettempdir())/"WITStereoView_workers")))/"hand"
work.mkdir(parents=True, exist_ok=True)
model = root / "assets/models/gesture_recognizer.task"
url = "https://storage.googleapis.com/mediapipe-models/gesture_recognizer/gesture_recognizer/float16/1/gesture_recognizer.task"
if not model.exists():
    model.parent.mkdir(parents=True, exist_ok=True)
    urllib.request.urlretrieve(url, model)
run = subprocess.run([
    sys.executable, "-m", "PyInstaller", "--noconfirm", "--onedir", "--console",
    "--name", "hand_worker", "--distpath", str(work / "dist"),
    "--workpath", str(work / "work"), "--specpath", str(work),
    "--collect-all", "mediapipe", "--copy-metadata", "mediapipe",
    str(root / "tools/hand/hand_worker.py"),
], capture_output=True, text=True, errors="replace")
(work / "build.log").write_text(run.stdout + run.stderr, encoding="utf-8")
print((run.stdout + run.stderr)[-2500:])
if run.returncode:
    raise SystemExit(run.returncode)
target = root / "dist/algorithms/hand"
shutil.copytree(work / "dist/hand_worker", target, dirs_exist_ok=True)
shutil.copy2(model, target / model.name)
licenses = target / "licenses"
licenses.mkdir(exist_ok=True)
packages = {}
for name in ["mediapipe", "opencv-contrib-python", "numpy", "pillow"]:
    distribution = metadata.distribution(name)
    packages[name] = distribution.version
    for file in distribution.files or []:
        if "license" in str(file).lower() and distribution.locate_file(file).is_file():
            source = distribution.locate_file(file)
            shutil.copy2(source, licenses / (name + "_" + source.name))
(target / "BUILD.json").write_text(json.dumps({
    "packages": packages, "model_source": url,
    "model_sha256": hashlib.sha256(model.read_bytes()).hexdigest(),
    "runtime_network_required": False,
}, indent=2) + "\n", encoding="utf-8")
print("Built", target / "hand_worker.exe")
