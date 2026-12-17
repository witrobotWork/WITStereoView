"""Rectified SGBM depth preview. No camera/serial access; all lengths in metres."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import threading
import queue
import hashlib
import json
import mmap
import os
from pathlib import Path
import sys
import time

import cv2 as cv
import numpy as np

cv.setNumThreads(2)


def load_calibration(path):
    path = Path(path)
    raw = path.read_bytes()
    if len(raw) > 1024 * 1024:
        raise ValueError("标定文件过大")
    text = raw.decode("utf-8-sig")
    fs = cv.FileStorage(text, cv.FILE_STORAGE_READ | cv.FILE_STORAGE_MEMORY)
    try:
        if not fs.isOpened():
            raise ValueError("无法读取 OpenCV stereo.yaml")
        if fs.getNode("translation_unit").string() != "m":
            raise ValueError("标定平移单位必须为 m")
        w, h = [int(fs.getNode(k).real()) for k in ("image_width", "image_height")]
        if not (32 <= w <= 8192 and 32 <= h <= 8192):
            raise ValueError("标定分辨率无效")
        result = {}
        for name, shape in (("K1", (3, 3)), ("K2", (3, 3)), ("R", (3, 3)), ("T", (3, 1))):
            a = fs.getNode(name).mat()
            if a is None or a.shape != shape or not np.isfinite(a).all():
                raise ValueError("标定矩阵无效：" + name)
            result[name] = a.astype(np.float64)
        for name in ("D1", "D2"):
            a = fs.getNode(name).mat()
            if a is None or a.size != 5 or not np.isfinite(a).all():
                raise ValueError("需要五参数畸变：" + name)
            result[name] = a.astype(np.float64)
        for name in ("K1", "K2"):
            k = result[name]
            if k[0, 0] <= 0 or k[1, 1] <= 0 or not np.allclose(k[2], [0, 0, 1]):
                raise ValueError("内参矩阵无效")
        r = result["R"]
        if not np.allclose(r.T @ r, np.eye(3), atol=1e-4) or abs(np.linalg.det(r)-1) > 1e-4:
            raise ValueError("旋转矩阵无效")
        baseline = float(np.linalg.norm(result["T"]))
        if not 1e-5 < baseline < 10:
            raise ValueError("基线无效")
        info = {"width": w, "height": h, "baseline_mm": baseline*1000,
                "rms_stereo_px": float(fs.getNode("rms_stereo_px").real()),
                "sha256": hashlib.sha256(raw).hexdigest(), "path": str(path),
                "translation_unit": "m", "expected_swapped": None, "device_id": ""}
        sidecar = path.with_name("report.json")
        if sidecar.is_file():
            report = json.loads(sidecar.read_text(encoding="utf-8"))
            # Source identity is optional metadata, never a substitute for YAML matrices.
            source = report.get("source", {})
            info["expected_swapped"] = source.get("swapped")
            info["device_id"] = source.get("device_id", "")
        result["info"] = info
        return result
    finally:
        fs.release()


def bridge_gaps(depth, quality, gray, allowed, baseline, mirrored, disparities):
    # One pass only. Opposing support, similar depth and no sharp image edge.
    mask = (quality != 0).astype(np.uint8)
    display = np.where(mask, depth, np.float32(0))
    kernel = np.ones((9, 9), np.uint8)
    high = cv.dilate(display, kernel)
    low = cv.erode(np.where(mask, display, np.float32(101)), kernel)
    count = cv.boxFilter(mask, -1, (9, 9), normalize=False, borderType=cv.BORDER_CONSTANT)
    def both(k):
        return cv.dilate(mask, k, anchor=(0, 0), borderValue=0) & cv.dilate(mask, k, anchor=(k.shape[1]-1, k.shape[0]-1), borderValue=0)
    line = np.ones((1, 5), np.uint8)
    support = both(line) | both(line.T)
    edge = cv.morphologyEx(gray, cv.MORPH_GRADIENT, np.ones((3, 3), np.uint8))
    fill = (quality == 0) & allowed[0] & (support != 0) & (count >= 24) & (high <= low*1.16) & (edge < 55)
    if mirrored:
        fill[:, -disparities:] = False
    else:
        fill[:, :disparities] = False
    y, x = np.nonzero(fill)
    if len(x):
        summed = cv.boxFilter(display, -1, (9, 9), normalize=False, borderType=cv.BORDER_CONSTANT)
        d = summed[y, x]/count[y, x]
        xr = np.rint(x + (baseline if mirrored else -baseline)/d).astype(int)
        good = (xr >= 0) & (xr < depth.shape[1]) & allowed[1][y, xr.clip(0, depth.shape[1]-1)]
        display[y[good], x[good]] = d[good]
        quality[y[good], x[good]] = 3
    return display


def render(display, near, far):
    scale = 255./(far-near)
    intensity = cv.addWeighted(display, -scale, display, 0., scale*far, dtype=cv.CV_8U)
    color = cv.applyColorMap(intensity, cv.COLORMAP_TURBO)
    color[display == 0] = 0
    return color


class Palette:
    # Only the ordered reply thread holds state. No previous-frame depth is reused.
    previous = None

    def update(self, result):
        key = result['generation']
        lo, hi = result['color_near_m'], result['color_far_m']
        if not result['valid_fraction']:
            self.previous = None
            return lo, hi
        if self.previous and self.previous[0] == key:
            _, a, b = self.previous
            alpha = .55 if max(abs(a-lo), abs(b-hi)) > .45*(b-a) else .16
            lo, hi = a+alpha*(lo-a), b+alpha*(hi-b)
        self.previous = key, lo, hi
        result.update(color_near_m=lo, color_far_m=hi)
        return lo, hi


FILTERED_MODES = ('enhanced', 'bm_wls', 'sgbm5_wls', 'hh_wls')
ALGORITHMS = dict(enhanced='StereoSGBM_WLS_confidence', strict='StereoSGBM_3WAY_LR_texture_mask',
                  bm_wls='StereoBM_WLS_confidence', sgbm5_wls='StereoSGBM_5PATH_WLS_confidence',
                  hh_wls='StereoSGBM_HH_WLS_confidence')


class DepthEngine:
    def __init__(self, calibration):
        self.c = calibration
        self.key = None

    def configure(self, width, disparities, block, mode='strict', p2_factor=32):
        if width not in (480, 640, 960) or disparities not in (64, 96, 128, 256) or block not in (3, 5, 7, 9):
            raise ValueError("深度计算配置无效")
        if mode not in ALGORITHMS:
            raise ValueError("深度模式无效")
        if mode in FILTERED_MODES and not hasattr(cv, 'ximgproc'):
            raise ValueError("增强模式需要随新版上位机提供的 OpenCV contrib 深度组件")
        if p2_factor not in (32, 40, 48, 64):
            raise ValueError("P2 平滑系数无效")
        # StereoBM accepts odd windows >= 5; report the actual window.
        block = max(5, block) if mode == 'bm_wls' else block
        key = (width, disparities, block, mode, p2_factor)
        if key == self.key:
            return
        c = self.c
        height = int(round(width * c["info"]["height"] / c["info"]["width"]))
        self.size = (width, height)
        k1, k2 = c["K1"].copy(), c["K2"].copy()
        # Scale intrinsics with actual rounded dimensions, then rectify again.
        for k in (k1, k2):
            k[0] *= width/c["info"]["width"]
            k[1] *= height/c["info"]["height"]
        r1, r2, p1, p2, self.q, _, _ = cv.stereoRectify(
            k1, c["D1"], k2, c["D2"], self.size, c["R"], c["T"],
            flags=cv.CALIB_ZERO_DISPARITY, alpha=0)
        if abs(p2[1, 3]) >= abs(p2[0, 3]):
            raise ValueError("当前预览仅支持水平双目")
        self.minimum = -disparities if p2[0, 3] > 0 else 0
        self.right_minimum = -self.minimum-disparities+1
        self.focal_baseline = float(abs(p2[0, 3]))
        self.maps = [cv.initUndistortRectifyMap(k, d, r, p, self.size, cv.CV_32FC1)
                     for k, d, r, p in ((k1, c["D1"], r1, p1), (k2, c["D2"], r2, p2))]
        self.remap_valid = [(mx >= 0) & (mx < width-1) & (my >= 0) & (my < height-1)
                            for mx, my in self.maps]
        self.maps = [cv.convertMaps(mx, my, cv.CV_16SC2) for mx, my in self.maps]
        self.rows = np.arange(height, dtype=np.int32)[:, None]
        self.cols = np.arange(width, dtype=np.float32)[None, :]
        self.local_contrast = cv.createCLAHE(clipLimit=1.5, tileGridSize=(8, 6))
        params = dict(numDisparities=disparities, blockSize=block, P1=8*block*block, P2=p2_factor*block*block,
                      disp12MaxDiff=1, preFilterCap=31, uniquenessRatio=10,
                      speckleWindowSize=100, speckleRange=2, mode=cv.STEREO_SGBM_MODE_SGBM_3WAY)
        if mode in FILTERED_MODES:
            # WLS assumes conventional positive left disparity. Mirror BOTH eyes
            # for positive Tx, without swapping eyes; undo mirror and sign before Q.
            # A large block with strong smoothness can otherwise match unrelated textures.
            uniqueness = 9 if block >= 7 and disparities == 64 else 5
            params.update(uniquenessRatio=uniqueness, speckleWindowSize=50)
            if mode == 'bm_wls':
                self.left_matcher = cv.StereoBM_create(disparities, block)
                self.left_matcher.setMinDisparity(0)
                self.right_matcher = cv.StereoBM_create(disparities, block)
                self.right_matcher.setMinDisparity(1-disparities)
            else:
                params['mode'] = (cv.STEREO_SGBM_MODE_HH if mode == 'hh_wls' else
                                  cv.STEREO_SGBM_MODE_SGBM if mode == 'sgbm5_wls' else
                                  cv.STEREO_SGBM_MODE_SGBM_3WAY)
                self.left_matcher = cv.StereoSGBM_create(minDisparity=0, **params)
                self.right_matcher = cv.StereoSGBM_create(minDisparity=1-disparities, **params)
            self.wls = cv.ximgproc.createDisparityWLSFilter(self.left_matcher)
            self.wls.setLambda(8000.)
            self.wls.setSigmaColor(1.2)
            self.wls.setLRCthresh(24)
            self.wls.setDepthDiscontinuityRadius(1)
            # createDisparityWLSFilter mutates the matcher to uniqueness=0,
            # speckle=0, disp12MaxDiff=1000000. Restore evidence checks so an
            # unrelated image pair cannot become a dense, plausible plane.
            for matcher in (self.left_matcher, self.right_matcher):
                matcher.setUniquenessRatio(uniqueness)
                matcher.setSpeckleWindowSize(50)
                matcher.setSpeckleRange(2)
                matcher.setDisp12MaxDiff(1)
                if mode == 'bm_wls':
                    matcher.setTextureThreshold(10)
                    matcher.setPreFilterType(cv.STEREO_BM_PREFILTER_XSOBEL)
                    matcher.setPreFilterCap(31)
        else:
            self.left_matcher = cv.StereoSGBM_create(minDisparity=self.minimum, **params)
            self.right_matcher = cv.StereoSGBM_create(minDisparity=self.right_minimum, **params)
        self.key = key

    def depth_from_disparity(self, disparity):
        # Horizontal stereoRectify Q: Z = Q[2,3] / (Q[3,2] * disparity + Q[3,3]).
        denominator = disparity * np.float32(self.q[3, 2]) + np.float32(self.q[3, 3])
        return np.divide(np.float32(self.q[2, 3]), denominator,
                         out=np.full_like(disparity, np.nan), where=denominator != 0)

    def process(self, images, width=640, disparities=128, block=5, near=.2, far=5., input_scaled=False,
                mode='strict', auto_color=False, cloud_estimated=False, p2_factor=32, visual=False, defer_color=False):
        if not (.05 <= near < far <= 100):
            raise ValueError("深度范围必须满足 0.05 ≤ 近 < 远 ≤ 100 m")
        info = self.c["info"]
        self.configure(width, disparities, block, mode, p2_factor)
        block = self.left_matcher.getBlockSize()
        expected = (self.size[1], self.size[0], 3) if input_scaled else (info["height"], info["width"], 3)
        if len(images) != 2 or any(im.shape != expected for im in images):
            raise ValueError(f"每目需 {info['width']} × {info['height']}，请恢复标定时的分辨率")
        rectified = [cv.remap(im if input_scaled else cv.resize(im, self.size, interpolation=cv.INTER_AREA),
                             *maps, cv.INTER_LINEAR) for im, maps in zip(images, self.maps)]
        gray = [cv.cvtColor(im, cv.COLOR_BGR2GRAY) for im in rectified]
        mirror = mode in FILTERED_MODES and self.minimum < 0
        match = [self.local_contrast.apply(g) for g in gray] if mode in FILTERED_MODES else gray
        if mirror:
            match = [cv.flip(g, 1) for g in match]
        raw = self.left_matcher.compute(*match)
        other_raw = self.right_matcher.compute(match[1], match[0])
        filtered, confidence = None, None
        if mode in FILTERED_MODES:
            filtered = self.wls.filter(raw, match[0], disparity_map_right=other_raw)
            confidence = self.wls.getConfidenceMap().copy()
            if mirror:
                raw, other_raw = -cv.flip(raw, 1), -cv.flip(other_raw, 1)
                filtered, confidence = -cv.flip(filtered, 1), cv.flip(confidence, 1)
        disparity = raw.astype(np.float32)/16.
        other = other_raw.astype(np.float32)/16.
        h, w = disparity.shape
        yy, xx = self.rows, self.cols
        xr = np.rint(xx-disparity).astype(np.int32)
        in_right = (xr >= 0) & (xr < w)
        xr = np.clip(xr, 0, w-1)
        consistent = np.abs(disparity+other[yy, xr]) <= 1.5
        if mode in FILTERED_MODES and mirror:
            # Mirrored matcher invalid values change sign too.
            raw_valid = raw < 16
            other_valid = other_raw < disparities*16
        else:
            raw_valid = raw > (self.minimum-1)*16
            other_valid = other_raw > (self.right_minimum-1)*16
        valid = (raw_valid & in_right & consistent &
                 other_valid[yy, xr] &
                 self.remap_valid[0] & self.remap_valid[1][yy, xr])
        stages = {'sgbm_fraction': float(raw_valid.mean()), 'lr_fraction': float(valid.mean())}
        g = gray[0].astype(np.float32)
        mean = cv.boxFilter(g, -1, (7, 7))
        variance = cv.boxFilter(g*g, -1, (7, 7))-mean*mean
        valid &= variance > 9
        stages['texture_fraction'] = float(valid.mean())
        z = self.depth_from_disparity(disparity)
        valid &= np.isfinite(z) & (z > 0) & (z >= near) & (z <= far)
        self.strict_depth = np.where(valid, z, np.nan).astype("<f4")
        strict = valid.copy()
        if mode in FILTERED_MODES:
            disparity = filtered.astype(np.float32)/16.
            z = self.depth_from_disparity(disparity)
            xr0 = np.rint(xx-disparity).astype(np.int32)
            mapped_x = np.clip(xr0, 0, w-1)
            valid = ((confidence >= 64) & (xr0 >= 0) & (xr0 < w) &
                     self.remap_valid[0] & self.remap_valid[1][yy, mapped_x] &
                     np.isfinite(z) & (z > 0) & (z >= near) & (z <= far))
            # A featureless pair contains no stereo evidence; WLS must not
            # manufacture a plane from an invalid constant disparity.
            if any(float(np.var(g)) < 1 for g in gray):
                valid[:] = False
            # Preserve strict measurements. Smoothed values remain explicitly
            # labelled estimates and do not replace the measurement product.
            z = np.where(strict, self.strict_depth, z)
            valid |= strict
        depth = np.where(valid, z, np.nan).astype("<f4")
        self.quality = np.where(strict, 1, np.where(valid, 2, 0)).astype(np.uint8)
        values = z[valid]
        percentiles = np.percentile(values, [5, 10, 90, 95]) if values.size else None
        color_near, color_far = near, far
        if auto_color and percentiles is not None:
            color_near, color_far = float(percentiles[0]), float(percentiles[3])
            color_far = max(color_far, color_near+.05)
        filled = 0.
        if visual and mode in FILTERED_MODES:
            if cv.countNonZero(strict.view(np.uint8)) >= .12 * strict.size:
                display = bridge_gaps(depth, self.quality, gray[0], self.remap_valid, self.focal_baseline, mirror, disparities)
            else:
                display = np.where(valid, depth, np.float32(0))
            filled = float((self.quality == 3).mean())
            color = display if defer_color else render(display, color_near, color_far)
        else:
            intensity = np.zeros_like(gray[0])
            intensity[valid] = np.rint(np.clip(255*(color_far-z[valid])/(color_far-color_near), 0, 255)).astype(np.uint8)
            color = cv.applyColorMap(intensity, cv.COLORMAP_TURBO)
            color[~valid] = 0
        preview = np.hstack(rectified)
        # Decimate only point rendering. Full metric depth remains available.
        cloud_mask = (valid if cloud_estimated else strict).copy()
        sampled = np.zeros_like(cloud_mask)
        sampled[::3, ::3] = True
        indices = np.flatnonzero(cloud_mask & sampled)
        if len(indices) > 15000:
            indices = indices[np.linspace(0, len(indices)-1, 15000, dtype=int)]
        # Reproject only sampled points, with strict disparities preferred.
        # This avoids allocating two full XYZ images just to draw 15k points.
        rows, cols = np.divmod(indices, w)
        point_z = depth.ravel()[indices]
        # Rectified left-camera coordinates. Q uses the same focal length for X/Y.
        scale = point_z / self.q[2, 3]
        self.cloud = np.empty((len(indices), 6), dtype='<f4')
        self.cloud[:, 0] = (cols + self.q[0, 3]) * scale
        self.cloud[:, 1] = (rows + self.q[1, 3]) * scale
        self.cloud[:, 2] = point_z
        self.cloud[:, 3:] = rectified[0][rows, cols, ::-1] / np.float32(255.)
        # Center region reports only when enough valid pixels exist.
        cy, cx = h//2, w//2
        roi = depth[max(0, cy-5):cy+6, max(0, cx-5):cx+6]
        finite = roi[np.isfinite(roi)]
        stats = {"width": w, "height": h, "min_disparity": self.minimum,
                 "uniqueness": self.left_matcher.getUniquenessRatio(), "block_size": block, "disparities": disparities, "p2_factor": p2_factor,
                 "p1": self.left_matcher.getP1() if mode != 'bm_wls' else None,
                 "p2": self.left_matcher.getP2() if mode != 'bm_wls' else None,
                 "p2_applicable": mode != 'bm_wls',
                 "disparity_direction": "negative" if self.minimum < 0 else "positive",
                 "valid_fraction": float(valid.mean()), "filled_fraction": filled,
                 "strict_valid_fraction": float(strict.mean()),
                 "estimated_fraction": float((valid & ~strict).mean()),
                 "filter_stages": stages, "mode": mode,
                 "color_near_m": color_near, "color_far_m": color_far,
                 "auto_color": auto_color, "cloud_points": len(self.cloud),
                 "cloud_includes_estimated": cloud_estimated,
                 "cloud_format": "little_endian_float32_xyz_rgb_6",
                 "nearest_search_m": self.focal_baseline/max(1, disparities-1),
                 "center_depth_m": float(np.median(finite)) if finite.size >= roi.size/2 else None,
                 "depth_p10_m": float(percentiles[1]) if percentiles is not None else None,
                 "depth_p90_m": float(percentiles[2]) if percentiles is not None else None,
                 "near_m": near, "far_m": far, "Q": self.q.tolist(),
                 "calibration": info, "depth_reference": "rectified_left_camera_Z",
                 "invalid_value": "NaN", "depth_format": "little_endian_float32_metres",
                 "algorithm": ALGORITHMS[mode]}
        return stats, color, preview, depth


def write_image(path, image):
    ok, data = cv.imencode(".bmp", image)
    if not ok:
        raise ValueError("深度预览图像编码失败")
    data.tofile(str(path))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--calibration", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument('--validate', action='store_true')
    args = parser.parse_args()
    if args.validate:
        c = load_calibration(args.calibration)
        DepthEngine(c).configure(480, 64, 7, 'enhanced', 48)
        print(json.dumps(c['info'], ensure_ascii=True, allow_nan=False))
        return 0
    if sys.platform == "win32":
        import msvcrt
        msvcrt.setmode(sys.stdin.fileno(), os.O_BINARY)
        msvcrt.setmode(sys.stdout.fileno(), os.O_BINARY)
    def emit(value):
        sys.stdout.buffer.write((json.dumps(value, ensure_ascii=False, allow_nan=False)+"\n").encode("utf-8"))
        sys.stdout.buffer.flush()
    try:
        calibration = load_calibration(args.calibration)
        args.output.mkdir(parents=True, exist_ok=True)
        workers = min(4, max(1, (os.cpu_count() or 2) // 2))
        emit({"event": "ready", "calibration": calibration["info"], "parallel_frames": workers, "shared_input": True})
    except Exception as exc:
        emit({"event": "error", "error": str(exc)})
        return 2

    # No shared mutable OpenCV matcher/filter or NumPy scratch buffers.
    local = threading.local()

    def compute(request, payload):
        try:
            if not hasattr(local, 'engine'):
                local.engine = DepthEngine(calibration)
            engine = local.engine
            w, h, size = (int(request[k]) for k in ("width", "height", "payload_bytes"))
            pw, ph = int(request.get("payload_width", w)), int(request.get("payload_height", h))
            if (w, h) != (engine.c["info"]["width"], engine.c["info"]["height"]):
                raise ValueError("输入来源尺寸与标定不匹配")
            started = time.perf_counter()
            images = [cv.cvtColor(np.frombuffer(payload, np.uint8, count=pw*ph*3, offset=i*pw*ph*3)
                                 .reshape(ph, pw, 3), cv.COLOR_RGB2BGR) for i in range(2)]
            visual = request.get('visual', False) and request.get('mode') in FILTERED_MODES
            defer = bool(visual and request.get('live') and request.get('auto_color') and request.get('output_mapping'))
            stats, color, preview, depth = engine.process(
                images, int(request["processing_width"]), int(request["disparities"]),
                int(request["block"]), float(request["near_m"]), float(request["far_m"]),
                input_scaled=(pw, ph) != (w, h), mode=request.get("mode", "strict"),
                auto_color=bool(request.get("auto_color", False)),
                cloud_estimated=bool(request.get("cloud_estimated", False)),
                visual=visual, defer_color=defer, p2_factor=int(request.get("p2_factor", 32)))
            if request.get("output_mapping"):
                # Packed BGR images, metric depth, quality bytes, then XYZ/RGB points.
                planes = (preview, depth, engine.quality, engine.cloud) if defer else (color, preview, depth, engine.quality, engine.cloud)
                offset = color.size*3 if defer else 0
                length = offset + sum(plane.nbytes for plane in planes)
                with mmap.mmap(-1, length, tagname=request["output_mapping"]) as mapping:
                    mapping.seek(offset)
                    for plane in planes:
                        mapping.write(memoryview(plane).cast('B') if plane.size else b'')
            else:
                write_image(args.output/"depth.bmp", color)
                write_image(args.output/"rectified.bmp", preview)
                depth.tofile(str(args.output/"depth.f32"))
                engine.strict_depth.tofile(str(args.output/"strict_depth.f32"))
                engine.quality.tofile(str(args.output/"quality.u8"))
                engine.cloud.tofile(str(args.output/"cloud.f32"))
            result = {"event": "result", "id": request["id"], "generation": request["generation"],
                    "processing_ms": (time.perf_counter()-started)*1000,
                    "input_payload_bytes": size, **stats}
            return (result, color, request['output_mapping'], length) if defer else result
        except Exception as exc:
            return {"event": "request_error", "id": request.get("id"), "error": str(exc)}

    # The GUI owns one distinct memory slot per request. Publish in capture
    # order even when a later pair completes first. No FIFO of old camera frames.
    replies = queue.Queue(maxsize=workers)

    def writer():
        palette = Palette()
        while True:
            future = replies.get()
            if future is None:
                return
            reply = future.result()
            if isinstance(reply, tuple):
                reply, display, name, length = reply
                try:
                    start = time.perf_counter()
                    color = render(display, *palette.update(reply))
                    with mmap.mmap(-1, length, tagname=name) as mapping:
                        mapping.write(memoryview(color).cast('B'))
                    reply['processing_ms'] += (time.perf_counter()-start)*1000
                except Exception as exc:
                    reply = dict(event='request_error', id=reply['id'], error=str(exc))
            emit(reply)

    thread = threading.Thread(target=writer, name='stereo-results')
    thread.start()
    stream = sys.stdin.buffer
    with ThreadPoolExecutor(max_workers=workers) as pool:
        try:
            while True:
                line = stream.readline(1024*1024+1)
                if not line:
                    break
                if len(line) > 1024*1024:
                    raise ValueError("深度请求头过大")
                req = json.loads(line.decode("utf-8"))
                size = int(req["payload_bytes"])
                pw = int(req.get("payload_width", req["width"]))
                ph = int(req.get("payload_height", req["height"]))
                if not (1 <= pw <= 8192 and 1 <= ph <= 8192 and size == pw*ph*6 and size <= 64*1024*1024):
                    raise ValueError("深度输入尺寸无效")
                if req.get("shared_input"):
                    # Input and output share one slot; take ownership before computing.
                    with mmap.mmap(-1, size, tagname=req["output_mapping"], access=mmap.ACCESS_READ) as src:
                        payload = src.read(size)
                else:
                    payload = stream.read(size)
                if len(payload) != size:
                    raise ValueError("深度图像输入不完整")
                future = pool.submit(compute, req, payload)
                replies.put(future)
                if not req.get('output_mapping'):
                    future.result()  # legacy file transport has only one output slot
        finally:
            replies.put(None)
            thread.join()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
