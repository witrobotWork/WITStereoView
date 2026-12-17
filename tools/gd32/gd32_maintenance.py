"""GD32 serial maintenance CLI. No serial port is opened for offline commands."""
import argparse
import hashlib
import json
from pathlib import Path
import secrets
import struct
import time
from maintenance_package import (
    MODEL, BOARD, APP_BASE, APP_BYTES, CAL_MAX_YAML, crc,
    pack_calibration, unpack_calibration, unpack_firmware,
)

INFO, ENTER, REBOOT, BOOT = 1, 2, 3, 4
CAL_INFO, CAL_BEGIN, CAL_WRITE, CAL_COMMIT, CAL_READ, ABORT = range(16, 22)
FW_BEGIN, FW_WRITE, FW_COMMIT = 32, 33, 34
ERRORS = {1: "invalid argument", 2: "maintenance/session state required", 3: "CRC mismatch",
          4: "Flash failure", 5: "not configured", 6: "offset/content mismatch", 7: "wrong target"}


class DeviceError(RuntimeError):
    def __init__(self, status):
        self.status = status
        super().__init__(ERRORS.get(status, f"device error {status}"))


def frame(command, sequence, payload=b""):
    if len(payload) > 80:
        raise ValueError("Frame too long")
    data = b"\xd3\x91" + struct.pack("<BBIH", 1, command, sequence, len(payload)) + payload
    return data + struct.pack("<I", crc(data))


class FrameReader:
    def __init__(self):
        self.buffer = bytearray()

    def feed(self, data):
        self.buffer.extend(data)
        frames = []
        while len(self.buffer) >= 2:
            if self.buffer[:2] != b"\xd3\x91":
                del self.buffer[0]
                continue
            if len(self.buffer) < 10:
                break
            version, command, seq, n = struct.unpack_from("<BBIH", self.buffer, 2)
            if version != 1 or n > 80:
                del self.buffer[0]
                continue
            total = n + 14
            if len(self.buffer) < total:
                break
            if crc(self.buffer[:total-4]) != struct.unpack_from("<I", self.buffer, total-4)[0]:
                del self.buffer[0]
                continue
            frames.append((command, seq, bytes(self.buffer[10:10+n])))
            del self.buffer[:total]
        return frames


class Client:
    def __init__(self, serial_port):
        self.port = serial_port
        self.seq = secrets.randbits(32)
        self.reader = FrameReader()

    def request(self, command, payload=b"", timeout=4.0):
        self.seq = (self.seq + 1) & 0xFFFFFFFF
        packet = frame(command, self.seq, payload)
        for _ in range(3):
            self.port.write(packet)
            self.port.flush()
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                for cmd, seq, response in self.reader.feed(self.port.read(256)):
                    if cmd == command | 0x80 and seq == self.seq and response:
                        if response[0]:
                            error = DeviceError(response[0])
                            error.command = command
                            raise error
                        return response[1:]
        raise TimeoutError(f"No response to command 0x{command:02x}; check COM ownership/power/cabling")

    def info(self):
        data = self.request(INFO)
        if len(data) != 26:
            raise RuntimeError("Unexpected INFO length")
        model, board, version, base, capacity, yaml_capacity = struct.unpack_from("<6I", data)
        if (model, board, base, capacity, yaml_capacity) != (MODEL, BOARD, APP_BASE, APP_BYTES, CAL_MAX_YAML):
            raise RuntimeError("Device target/layout does not match this tool")
        return dict(model=hex(model), board=hex(board), firmware=hex(version),
                    mode="bootloader" if data[24] else "application", maintenance=bool(data[25]),
                    application_bytes=capacity, yaml_total_max=yaml_capacity)

    def download_calibration(self):
        details = self.request(CAL_INFO)
        if len(details) != 16:
            raise RuntimeError("Unexpected calibration information")
        sequence, n, expected_crc, address = struct.unpack("<4I", details)
        if not 16 < n <= CAL_MAX_YAML + 16:
            raise RuntimeError("Device returned invalid calibration length")
        data = bytearray()
        for offset in range(0, n, 64):
            count = min(64, n-offset)
            chunk = self.request(CAL_READ, struct.pack("<IH", offset, count))
            if len(chunk) != count:
                raise RuntimeError("Short calibration read")
            data.extend(chunk)
        if crc(data) != expected_crc:
            raise RuntimeError("Calibration readback CRC mismatch")
        unpack_calibration(data)
        return bytes(data), dict(sequence=sequence, slot=hex(address), bytes=n, crc32=hex(expected_crc))


def open_port(name):
    import serial
    port = serial.Serial(port=None, baudrate=1000000, timeout=0.05, write_timeout=3,
                         bytesize=8, parity="N", stopbits=1, rtscts=False, dsrdtr=False)
    port.dtr = False
    port.rts = False
    port.port = name
    port.open()
    return port


def connect_recovery(name):
    import serial
    deadline = time.monotonic()+30
    print("Waiting up to 30 seconds for Bootloader. Reconnect board power if application is unresponsive.", flush=True)
    while True:
        port = None
        try:
            port = open_port(name)
            client = Client(port)
            client.request(INFO, timeout=0.12)
            return port, client, client.info()
        except (TimeoutError, serial.SerialException, OSError):
            if port is not None:
                port.close()
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.1)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", help="CH340 COM port; close other viewers first")
    sub = ap.add_subparsers(dest="command", required=True)
    pack = sub.add_parser("pack-cal", help="Offline: package two YAML files")
    pack.add_argument("--camera", type=Path, required=True)
    pack.add_argument("--imu", type=Path, required=True)
    pack.add_argument("--out", type=Path, required=True)
    inspect = sub.add_parser("inspect", help="Offline: inspect .cal or .gdu")
    inspect.add_argument("file", type=Path)
    sub.add_parser("info")
    write = sub.add_parser("write-cal")
    write.add_argument("file", type=Path, help=".cal bundle from pack-cal")
    read = sub.add_parser("read-cal")
    read.add_argument("--out", type=Path, required=True)
    upgrade = sub.add_parser("upgrade")
    upgrade.add_argument("file", type=Path, help="Versioned .gdu package from build_iap.py")
    upgrade.add_argument("--recover", action="store_true",
                         help="Poll for up to 30s; reconnect board power to catch boot recovery window")
    sub.add_parser("reboot")
    args = ap.parse_args()
    if args.command == "pack-cal":
        data = pack_calibration(args.camera.read_bytes(), args.imu.read_bytes())
        args.out.write_bytes(data)
        print(json.dumps(dict(bundle_bytes=len(data), yaml_bytes=len(data)-16,
                              yaml_max=CAL_MAX_YAML, sha256=hashlib.sha256(data).hexdigest()), indent=2))
        return
    if args.command == "inspect":
        data = args.file.read_bytes()
        if data[:4] == b"GDU1":
            manifest, image = unpack_firmware(data)
            result = dict(type="firmware", image_bytes=len(image), version=hex(struct.unpack("<6I", manifest)[5]))
        else:
            camera, imu = unpack_calibration(data)
            result = dict(type="calibration", camera_bytes=len(camera), imu_bytes=len(imu), yaml_max=CAL_MAX_YAML)
        result["sha256"] = hashlib.sha256(data).hexdigest()
        print(json.dumps(result, indent=2))
        return
    if not args.port:
        ap.error("--port is required for device commands")
    # Validate every input before opening/altering the device.
    data = None
    if args.command == "write-cal":
        data = args.file.read_bytes()
        unpack_calibration(data)
    elif args.command == "upgrade":
        manifest, image = unpack_firmware(args.file.read_bytes())
    recovering = args.command == "upgrade" and args.recover
    if recovering:
        port, client, info = connect_recovery(args.port)
    else:
        port = open_port(args.port)
    with port:
        if not recovering:
            client = Client(port)
            info = client.info()
        print(json.dumps(info, indent=2))
        if args.command == "info":
            return
        if args.command == "write-cal":
            client.request(ENTER)
            client.request(CAL_BEGIN, struct.pack("<2I", len(data), crc(data)))
            for offset in range(0, len(data), 64):
                client.request(CAL_WRITE, struct.pack("<I", offset) + data[offset:offset+64])
            client.request(CAL_COMMIT)
            back, details = client.download_calibration()
            if back != data:
                raise RuntimeError("Calibration readback differs from input")
            print("PASS: calibration committed and byte-for-byte readback verified", details)
            client.request(REBOOT)
        elif args.command == "read-cal":
            client.request(ENTER)
            data, details = client.download_calibration()
            camera, imu = unpack_calibration(data)
            args.out.mkdir(parents=True, exist_ok=True)
            (args.out/"camera.yaml").write_bytes(camera)
            (args.out/"imu.yaml").write_bytes(imu)
            (args.out/"calibration.cal").write_bytes(data)
            print(json.dumps(details, indent=2))
            if info["mode"] == "application":
                client.request(REBOOT)
        elif args.command == "upgrade":
            if info["mode"] != "bootloader":
                client.request(ENTER)
                client.request(BOOT)
                time.sleep(0.3)
                if client.info()["mode"] != "bootloader":
                    raise RuntimeError("Bootloader transition failed")
            client.request(FW_BEGIN, manifest, timeout=8.0)
            for offset in range(0, len(image), 64):
                client.request(FW_WRITE, struct.pack("<I", offset) + image[offset:offset+64])
            client.request(FW_COMMIT)
            client.request(REBOOT)
            # Stay silent during the 1.5s boot window: INFO would claim recovery.
            time.sleep(2.0)
            new_info = client.info()
            expected_version = struct.unpack("<6I", manifest)[5]
            if new_info["mode"] != "application" or int(new_info["firmware"], 16) != expected_version:
                raise RuntimeError("New application did not report the expected version")
            print("PASS: firmware committed and new application version verified")
        elif args.command == "reboot":
            client.request(REBOOT)


if __name__ == "__main__":
    main()
