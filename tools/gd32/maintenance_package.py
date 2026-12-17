"""Byte-preserving calibration bundles and versioned GD32 application packages."""
import struct
import zlib

MODEL = 0x023008
BOARD = 0x000403
APP_BASE = 0x08002000
APP_BYTES = 0x9000
STACK_TOP = 0x20001FE0
CAL_MAX_YAML = 8144
FW_MAGIC = 0x31554447
IMAGE_MAGIC = 0x31474D49
IMAGE_COMMITTED = 0xC011F17E
BUNDLE_MAGIC = 0x31424C43


def crc(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def pack_calibration(camera, imu):
    for name, data in (("camera", camera), ("imu", imu)):
        if not data:
            raise ValueError(f"{name} YAML is empty")
        data.decode("utf-8-sig")  # Encoding check only; no normalization/YAML reserialization.
    if len(camera) + len(imu) > CAL_MAX_YAML:
        raise ValueError(f"YAML total {len(camera) + len(imu)} exceeds {CAL_MAX_YAML} bytes")
    return struct.pack("<4I", BUNDLE_MAGIC, 1, len(camera), len(imu)) + camera + imu


def unpack_calibration(data):
    if len(data) < 16:
        raise ValueError("Truncated calibration bundle")
    magic, version, camera, imu = struct.unpack_from("<4I", data)
    if (magic != BUNDLE_MAGIC or version != 1 or not camera or not imu
            or camera + imu > CAL_MAX_YAML or len(data) != 16 + camera + imu):
        raise ValueError("Invalid calibration bundle")
    return data[16:16 + camera], data[16 + camera:]


def check_application(image):
    if not 204 <= len(image) <= APP_BYTES:
        raise ValueError("Application length is outside its partition")
    sp, reset = struct.unpack_from("<2I", image)
    if (not 0x20000000 < sp <= STACK_TOP or sp % 8
            or not reset & 1 or not APP_BASE + 204 <= reset & ~1 < APP_BASE + len(image)):
        raise ValueError("Application vectors do not match relocated application/RAM layout")


def pack_firmware(image, version):
    check_application(image)
    if not 0 < version <= 0xFFFFFFFF:
        raise ValueError("Invalid firmware version")
    h = struct.pack("<7I", FW_MAGIC, MODEL, BOARD, APP_BASE, len(image), crc(image), version)
    return h + struct.pack("<I", crc(h)) + image


def unpack_firmware(package):
    if len(package) < 32:
        raise ValueError("Truncated firmware package")
    magic, model, board, base, length, checksum, version, hcrc = struct.unpack_from("<8I", package)
    image = package[32:]
    if (magic != FW_MAGIC or model != MODEL or board != BOARD or base != APP_BASE
            or not version or length != len(image) or crc(package[:28]) != hcrc
            or crc(image) != checksum):
        raise ValueError("Firmware target, size or CRC mismatch")
    check_application(image)
    return struct.pack("<6I", model, board, base, length, checksum, version), image


def factory_manifest(image, version):
    check_application(image)
    h = struct.pack("<7I", IMAGE_MAGIC, MODEL, BOARD, APP_BASE, len(image), crc(image), version)
    return h + struct.pack("<3I", crc(h), IMAGE_COMMITTED, 0xFFFFFFFF)
