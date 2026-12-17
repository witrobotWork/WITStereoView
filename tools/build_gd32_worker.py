"""Build the internal offline/serial worker. Qt is the only user interface."""
from pathlib import Path
import os
import tempfile
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WIT_BUILD_ROOT", str(Path(tempfile.gettempdir())/"WITStereoView_workers")))/"gd32"
work.mkdir(parents=True, exist_ok=True)
run = subprocess.run([
    sys.executable, "-m", "PyInstaller", "--noconfirm", "--onefile", "--console",
    "--name", "gd32_worker", "--distpath", str(root/"dist/gd32_0168"),
    "--workpath", str(work/"work"), "--specpath", str(work),
    "--paths", str(root/"tools/gd32"), "--hidden-import", "serial.tools.list_ports_windows",
    str(root/"tools/gd32/worker.py"),
], capture_output=True, text=True, errors="replace")
(work/"build.log").write_text(run.stdout+run.stderr, encoding="utf-8")
print((run.stdout+run.stderr)[-1000:])
raise SystemExit(run.returncode)
