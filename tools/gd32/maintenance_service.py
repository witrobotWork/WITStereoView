"""GUI operations, independent of Tk. Each operation owns and releases its COM port."""
from contextlib import contextmanager
from datetime import datetime
import hashlib
import json
from pathlib import Path
import struct
import time

from gd32_maintenance import (
    Client, DeviceError, open_port, connect_recovery, ENTER, REBOOT, BOOT,
    CAL_INFO, CAL_BEGIN, CAL_WRITE, CAL_COMMIT, FW_BEGIN, FW_WRITE, FW_COMMIT,
)
from maintenance_package import (
    CAL_MAX_YAML, crc, pack_calibration, unpack_calibration, unpack_firmware,
)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_pair(camera, imu):
    camera, imu = Path(camera), Path(imu)
    if camera.resolve() == imu.resolve():
        raise ValueError("相机和 IMU 应选择不同文件")
    a, b = camera.read_bytes(), imu.read_bytes()
    bundle = pack_calibration(a, b)
    return bundle, dict(camera_bytes=len(a), imu_bytes=len(b), total_bytes=len(a)+len(b),
                        max_bytes=CAL_MAX_YAML, sha256=digest(bundle))


def classify_port(port):
    if port.vid == 0x1A86:
        return "CH340/沁恒"
    if port.vid == 0x0D28:
        return "DAP-Link 调试器串口"
    return port.description


def save_bundle(folder, data, details):
    camera, imu = unpack_calibration(data)
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    (folder/"camera.yaml").write_bytes(camera)
    (folder/"imu.yaml").write_bytes(imu)
    (folder/"calibration.cal").write_bytes(data)
    (folder/"metadata.json").write_text(
        json.dumps(dict(details, sha256=digest(data)), ensure_ascii=False, indent=2), encoding="utf-8")
    return str(folder)


class MaintenanceService:
    def __init__(self, root, emit, opener=open_port, client_factory=Client,
                 recovery=connect_recovery, sleeper=time.sleep):
        self.root = Path(root)
        self.emit = emit
        self.opener = opener
        self.client_factory = client_factory
        self.recovery = recovery
        self.sleep = sleeper

    def log(self, text):
        self.emit("log", text)

    def progress(self, done, total, text):
        self.emit("progress", (done, total, text))

    @contextmanager
    def session(self, port, recover=False):
        if recover:
            self.log("恢复等待最长 30 秒：请重新给板卡上电；USB 断开后会尝试重新打开串口。")
            handle, client, info = self.recovery(port)
        else:
            handle = self.opener(port)
            try:
                client = self.client_factory(handle)
                info = client.info()
            except Exception:
                handle.close()
                raise
        try:
            self.emit("info", info)
            yield client, info
        finally:
            handle.close()

    def finish(self, client, info):
        if info["mode"] == "application":
            client.request(REBOOT)
            self.log("已请求复位退出维护；约 3 秒后可重新查询或连接采集上位机。")

    def read_optional(self, client):
        try:
            return client.download_calibration()
        except DeviceError as exc:
            if exc.status == 5:
                return None, {"configured": False}
            raise

    def backup(self, data, details, label):
        folder = self.root/"backups"/(datetime.now().strftime("%Y%m%d_%H%M%S_%f")+"_"+label)
        saved = save_bundle(folder, data, details)
        self.log("原标定已备份："+saved)
        return saved

    def query(self, port):
        with self.session(port) as (_, info):
            return info

    def read(self, port):
        with self.session(port) as (client, info):
            client.request(ENTER)
            try:
                data, details = self.read_optional(client)
                if data is None:
                    self.log("设备尚未存放标定文件。")
                    return {"configured": False}
                folder = self.backup(data, details, "read")
                self.emit("baseline", data)
                camera, imu = unpack_calibration(data)
                return dict(details, configured=True, backup=folder, sha256=digest(data),
                            camera_bytes=len(camera), imu_bytes=len(imu))
            finally:
                self.finish(client, info)

    def write(self, port, camera_path, imu_path):
        data, summary = read_pair(camera_path, imu_path)
        with self.session(port) as (client, info):
            client.request(ENTER)
            old, details = self.read_optional(client)
            if old is not None:
                self.backup(old, details, "before_write")
            client.request(CAL_BEGIN, struct.pack("<2I", len(data), crc(data)))
            for offset in range(0, len(data), 64):
                client.request(CAL_WRITE, struct.pack("<I", offset)+data[offset:offset+64])
                self.progress(min(offset+64, len(data)), len(data), "写入标定")
            client.request(CAL_COMMIT)
            self.log("提交完成，正在完整读回并逐字节比较。")
            back, details = client.download_calibration()
            if back != data:
                raise RuntimeError("读回内容与所选文件不一致")
            folder = self.backup(back, details, "verified")
            self.emit("baseline", data)
            self.finish(client, info)
            return dict(summary, **details, backup=folder, verified=True)

    def stereo(self, port, validate, path=None):
        """Change only the camera part of the active A/B bundle, or read it."""
        camera = None
        if path is not None:
            path = Path(path)
            if not 0 < path.stat().st_size < CAL_MAX_YAML:
                raise ValueError('相机 YAML 为空或过大，两个文件合计最多 8144 字节')
            camera = path.read_bytes()
            validate(path, camera)
        with self.session(port) as (client, info):
            if info['mode'] != 'application' or info['maintenance']:
                raise RuntimeError('请先将 GD32 复位至正常应用模式后重试')
            try:
                client.request(ENTER)
                try:
                    data, details = client.download_calibration()
                except DeviceError as exc:
                    # Only CAL_INFO may signal an empty device. Never treat a
                    # failed partial CAL_READ as permission to replace the IMU.
                    if exc.status != 5 or getattr(exc, 'command', None) != CAL_INFO:
                        raise
                    data, details = None, {}
                if data is not None:
                    if int(details['slot'], 16) not in (0x0800C000, 0x0800E000):
                        raise ValueError('标定槽地址无效')
                    _, imu = unpack_calibration(data)
                else:
                    if camera is None:
                        return dict(configured=False)
                    imu = b'calibrated: false\n'
                changed = False
                if camera is not None:
                    if len(camera)+len(imu)>CAL_MAX_YAML:
                        raise ValueError(f'相机 {len(camera)} + IMU {len(imu)} 超过 8144 字节，未写入')
                    bundle = pack_calibration(camera, imu)
                    if bundle != data:
                        if data is not None:
                            self.backup(data, details, 'before_camera_write')
                        client.request(CAL_BEGIN, struct.pack('<2I', len(bundle), crc(bundle)))
                        for pos in range(0, len(bundle), 64):
                            client.request(CAL_WRITE, struct.pack('<I', pos)+bundle[pos:pos+64])
                            self.progress(min(pos+64, len(bundle)), len(bundle), '写入标定')
                        client.request(CAL_COMMIT)
                        data, details = client.download_calibration()
                        if data != bundle or int(details['slot'],16) not in (0x0800C000, 0x0800E000):
                            raise RuntimeError('提交后完整读回比对失败，请重新读取确认')
                        changed = True
                folder = self.backup(data, details, 'stereo_verified' if camera else 'stereo_read')
            finally:
                self.finish(client, info)
        saved = Path(folder)/'camera.yaml'
        actual, imu = unpack_calibration(data)
        validate(saved, actual)
        return dict(details, configured=True, camera=str(saved), camera_bytes=len(actual),
                    camera_sha256=digest(actual), imu_bytes=len(imu), verified=True,
                    imu_placeholder=imu == b'calibrated: false\n', changed=changed)

    def compare(self, port, expected):
        # No write occurs. Capture expected bytes before entering this worker.
        unpack_calibration(expected)
        with self.session(port) as (client, info):
            client.request(ENTER)
            try:
                data, details = client.download_calibration()
                if data != expected:
                    raise RuntimeError("设备标定与对照文件不一致；未执行任何标定写入")
                return dict(details, sha256=digest(data), byte_identical=True)
            finally:
                self.finish(client, info)

    def boot(self, port):
        with self.session(port) as (client, info):
            if info["mode"] == "application":
                client.request(ENTER)
                client.request(BOOT)
                self.sleep(0.4)
            boot_info = client.info()
            self.emit("info", boot_info)
            if boot_info["mode"] != "bootloader":
                raise RuntimeError("未收到 Bootloader 模式确认")
            return boot_info

    def reboot(self, port):
        with self.session(port) as (client, _):
            client.request(REBOOT)
            self.sleep(2.5)  # Do not claim the Bootloader's 1.5s recovery window.
            info = client.info()
            self.emit("info", info)
            if info["mode"] != "application":
                raise RuntimeError("复位后仍停留在 Bootloader；应用或镜像清单可能无效")
            return info

    def upgrade(self, port, path, recover=False):
        raw = Path(path).read_bytes()
        manifest, image = unpack_firmware(raw)  # Reject input before opening COM.
        expected_version = struct.unpack("<6I", manifest)[5]
        with self.session(port, recover) as (client, info):
            client.request(ENTER)
            previous, previous_details = self.read_optional(client)
            if previous is not None:
                self.backup(previous, previous_details, "before_upgrade")
            if info["mode"] == "application":
                client.request(BOOT)
                self.sleep(0.4)
                if client.info()["mode"] != "bootloader":
                    raise RuntimeError("进入 Bootloader 失败；尚未擦除应用")
            self.log("已进入 Bootloader，开始擦除应用；此后保持供电，失败后使用恢复升级。")
            client.request(FW_BEGIN, manifest, timeout=8.0)
            for offset in range(0, len(image), 64):
                client.request(FW_WRITE, struct.pack("<I", offset)+image[offset:offset+64])
                self.progress(min(offset+64, len(image)), len(image), "升级固件")
            client.request(FW_COMMIT)
            client.request(REBOOT)
            self.sleep(2.5)
            new_info = client.info()
            self.emit("info", new_info)
            if new_info["mode"] != "application" or int(new_info["firmware"], 16) != expected_version:
                raise RuntimeError("升级提交完成，但新应用模式/版本验证失败")
            client.request(ENTER)
            try:
                after, details = self.read_optional(client)
                if after != previous:
                    raise RuntimeError("应用启动正常，但升级前后标定不一致；请检查已保存备份")
            finally:
                self.finish(client, new_info)
            return dict(version=hex(expected_version), image_bytes=len(image), package_sha256=digest(raw),
                        calibration_preserved=True, calibration_present=previous is not None)


def offline_checks():
    """Exercise upload guards without sending malformed firmware to the board."""
    results = []
    def rejects(name, action):
        try:
            action()
        except (ValueError, UnicodeError):
            results.append({"name": name, "passed": True})
        else:
            raise AssertionError(name+" 未被拒绝")
    rejects("空相机 YAML", lambda: pack_calibration(b"", b"imu: 1"))
    rejects("空 IMU YAML", lambda: pack_calibration(b"cam: 1", b""))
    rejects("超出 8144 字节", lambda: pack_calibration(b"x"*CAL_MAX_YAML, b"x"))
    rejects("损坏固件包", lambda: unpack_firmware(b"bad image"))
    rejects("不完整标定包", lambda: unpack_calibration(b"bad bundle"))
    original = (b"%YAML:1.0\r\ncam: !!opencv-matrix\r\n", b"imu: 1.234567890123e-4\n")
    assert unpack_calibration(pack_calibration(*original)) == original
    results.append({"name": "YAML 原始字节保持", "passed": True})
    return results
