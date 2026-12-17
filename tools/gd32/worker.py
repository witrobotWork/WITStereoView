"""JSON-lines process bridge for the Qt GD32 tab. Hardware opens only on explicit actions."""
import argparse
from contextlib import redirect_stdout
from datetime import datetime
import hashlib
import json
from pathlib import Path
import struct
import sys
import traceback
import subprocess

from maintenance_package import unpack_firmware
from maintenance_service import MaintenanceService


def emit(kind, data):
    # Calibration baselines stay in backups, never send raw binary through JSON.
    if kind == "baseline":
        return
    print(json.dumps({"event": kind, "data": data}, ensure_ascii=True), flush=True)


def inspect_package(path):
    raw = Path(path).read_bytes()
    manifest, image = unpack_firmware(raw)
    model, board, base, length, checksum, version = struct.unpack("<6I", manifest)
    return dict(model=hex(model), board=hex(board), application_base=hex(base),
                image_bytes=length, crc32=hex(checksum), version=hex(version),
                package_sha256=hashlib.sha256(raw).hexdigest(),
                version_text=f"{version >> 16}.{(version >> 8) & 255}.{version & 255}")


def execute(args):
    if args.action == "inspect":
        return inspect_package(args.package)
    if not args.port:
        raise ValueError("未选择 CH340 COM 端口")
    if args.action == "upgrade":
        emit("package", inspect_package(args.package))
    service = MaintenanceService(args.output, emit)
    if args.action in ('read-cal', 'write-cal'):
        def validate(path, raw):
            exe = Path(sys.executable).parent.parent/'depth_0168/depth_worker.exe'
            result = subprocess.run([str(exe), '--validate', '--calibration', str(path),
                                     '--output', str(args.output)], capture_output=True,
                                    creationflags=subprocess.CREATE_NO_WINDOW, timeout=25)
            if result.returncode or json.loads(result.stdout)['sha256'] != hashlib.sha256(raw).hexdigest():
                raise ValueError('双目标定无效，请检查 stereo.yaml 矩阵、尺寸和米制单位')
        return service.stereo(args.port, validate, args.package if args.action == 'write-cal' else None)
    if args.action == "info":
        return service.query(args.port)
    if args.action == "reboot":
        return service.reboot(args.port)
    if args.action == "upgrade":
        # CLI recovery diagnostics print plain text; keep stdout strictly JSON.
        with redirect_stdout(sys.stderr):
            # emit must still write to the original protocol stdout in this scope.
            service.emit = emit_protocol
            return service.upgrade(args.port, args.package, args.recover)
    raise ValueError("未知操作")


PROTOCOL_STDOUT = sys.stdout


def emit_protocol(kind, data):
    if kind != "baseline":
        print(json.dumps({"event": kind, "data": data}, ensure_ascii=True),
              file=PROTOCOL_STDOUT, flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--action", choices=["inspect", "info", "reboot", "upgrade", "read-cal", "write-cal"], required=True)
    parser.add_argument("--port", default="")
    parser.add_argument("--package", default="")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--recover", action="store_true")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    started = datetime.now().isoformat(timespec="seconds")
    passed = False
    try:
        detail = execute(args)
        passed = True
    except Exception as exc:
        detail = {"error": str(exc)}
        traceback.print_exc(file=sys.stderr)
    record = dict(time=started, action=args.action, port=args.port, package=args.package,
                  recovery=args.recover, passed=passed, detail=detail)
    try:
        report = args.output/("result_"+datetime.now().strftime("%Y%m%d_%H%M%S_%f")+".json")
        report.write_text(json.dumps(record, ensure_ascii=False, indent=2), encoding="utf-8")
        detail["report"] = str(report)
    except OSError as exc:
        detail["report_error"] = str(exc)
    emit("result", {"passed": passed, "detail": detail})
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
