"""Offline pinhole stereo calibration. UTF-8 JSON lines over stdin/stdout.

Object coordinates and all translations use metres; OpenCV x-right/y-down/z-forward.
Only images explicitly submitted by the GUI are read; no camera/serial is opened.
"""
import json
import math
import os
import shutil
from pathlib import Path
import sys
import time
from datetime import datetime, timezone

import cv2 as cv
import numpy as np

cv.setNumThreads(2)

APRIL_DETECTION_REVISION = 'aprilgrid_outer_border_v2'


def detection_spec(board):
    return {'revision': APRIL_DETECTION_REVISION, 'marker_border_bits': board.get('marker_border_bits', 2),
            'resolution': 'original', 'refinement': 'APRILTAG_SUBPIX_FALLBACK'}


def needs_redetection(data):
    return (data['board'].get('type') == 'aprilgrid'
            and data.get('detection') != detection_spec(data['board']))


def read_image(path):
    image = cv.imdecode(np.fromfile(str(path), dtype=np.uint8), cv.IMREAD_COLOR)
    if image is None:
        raise ValueError('无法读取图像：' + str(path))
    return image


def write_image(path, image):
    path = Path(path)
    ok, data = cv.imencode(path.suffix, image)
    if not ok:
        raise ValueError('无法编码图像')
    data.tofile(str(path))


def atomic_text(path, text):
    path = Path(path)
    temp = path.with_name(path.name + '.tmp')
    temp.write_text(text, encoding='utf-8')
    os.replace(temp, path)


def board_spec(board):
    if board.get('type', 'checkerboard') not in ('checkerboard', 'aprilgrid'):
        raise ValueError('不支持的标定板类型')
    if board.get('type') == 'aprilgrid':
        cols, rows = int(board['columns']), int(board['rows'])
        mm, gap = float(board['tag_mm']), float(board['gap_mm'])
        start = int(board.get('start_id', 0))
        border = board.get('marker_border_bits', 2)
        if (board.get('family') != 'tag36h11' or not 2 <= cols <= 10 or not 2 <= rows <= 10
                or not math.isfinite(mm) or not .1 <= mm <= 1000
                or not math.isfinite(gap) or not 0 <= gap <= mm*2
                or type(border) is not int or border not in (1, 2)
                or not 0 <= start <= 587-cols*rows
                or board.get('layout', 'kalibr_bottom_left') != 'kalibr_bottom_left'):
            raise ValueError('AprilGrid 参数无效；支持 tag36h11、Kalibr 左下起编号布局')
        # The photographed Kalibr grid has canonical marker corner 0 at the
        # physical bottom right. x points right, y up; each ID increases right
        # then upwards. Four corners retain detector canonical order.
        points = []
        for index in range(cols*rows):
            x, y = (index % cols)*(mm+gap), (index//cols)*(mm+gap)
            points.extend([(x+mm,y,0),(x,y,0),(x,y+mm,0),(x+mm,y+mm,0)])
        return (cols, rows), np.asarray(points, np.float32)/1000.
    cols, rows, mm = int(board['columns']), int(board['rows']), float(board['square_mm'])
    if not (3 <= cols <= 30 and 3 <= rows <= 30 and math.isfinite(mm) and .1 <= mm <= 1000):
        raise ValueError('棋盘参数超出范围')
    points = np.zeros((cols * rows, 3), np.float32)
    points[:, :2] = np.mgrid[0:cols, 0:rows].T.reshape(-1, 2) * (mm / 1000.)
    return (cols, rows), points


def april_in(image, board):
    pattern, _ = board_spec(board)
    gray = cv.cvtColor(image, cv.COLOR_BGR2GRAY)
    params = cv.aruco.DetectorParameters()
    # Kalibr boards use two black cells around the 6x6 code. A one-cell
    # detector can decode an interior quad, which is not the physical tag edge.
    params.markerBorderBits = board.get('marker_border_bits', 2)
    params.cornerRefinementMethod = cv.aruco.CORNER_REFINE_APRILTAG
    params.aprilTagQuadDecimate = 1.
    detector = cv.aruco.ArucoDetector(cv.aruco.getPredefinedDictionary(cv.aruco.DICT_APRILTAG_36h11), params)
    corners, ids, _ = detector.detectMarkers(gray)
    start = int(board.get('start_id', 0))
    def usable(found_ids):
        return sum(start <= int(i) < start+pattern[0]*pattern[1]
                   for i in ([] if found_ids is None else found_ids.ravel()))
    # Perfect digital artwork can defeat the AprilTag quad segmentation.
    # Fall back to the contour detector with the SAME physical black border.
    if usable(ids) < 4:
        params.cornerRefinementMethod = cv.aruco.CORNER_REFINE_SUBPIX
        params.cornerRefinementWinSize = 5
        fallback = cv.aruco.ArucoDetector(cv.aruco.getPredefinedDictionary(cv.aruco.DICT_APRILTAG_36h11), params)
        other_corners, other_ids, _ = fallback.detectMarkers(gray)
        if usable(other_ids) > usable(ids):
            corners, ids = other_corners, other_ids
    tags = {}
    duplicate = False
    for raw_id, c in zip([] if ids is None else ids.ravel(), corners):
        tag_id = int(raw_id)
        if not start <= tag_id < start+pattern[0]*pattern[1]:
            continue
        if tag_id in tags:
            duplicate = True
        xy = c.reshape(4,2).astype(np.float32)
        if not np.isfinite(xy).all() or np.any(xy < 0) or np.any(xy >= np.array(gray.shape[::-1])):
            continue
        tags[tag_id] = xy
    return tags, duplicate


def april_eye(image, tags, common):
    xy = np.concatenate([tags[tag] for tag in common]).astype(np.float32) if common else np.empty((0,2),np.float32)
    if len(xy) == 0:
        return {'found':False,'corners':[],'point_ids':[],'tag_ids':[],'coverage':0.,'sharpness':0.,'margin':0.}
    gray = cv.cvtColor(image,cv.COLOR_BGR2GRAY)
    x,y,w,h = cv.boundingRect(xy)
    roi = gray[max(0,y):min(gray.shape[0],y+h),max(0,x):min(gray.shape[1],x+w)]
    return {'found':True,'corners':xy.tolist(),'tag_ids':common,
            'point_ids':[tag*4+i for tag in common for i in range(4)],
            'coverage':float(cv.contourArea(cv.convexHull(xy))/(gray.shape[0]*gray.shape[1])),
            'sharpness':float(cv.Laplacian(roi,cv.CV_64F).var()) if roi.size else 0.,
            'margin':float(min(xy[:,0].min(),xy[:,1].min(),gray.shape[1]-1-xy[:,0].max(),gray.shape[0]-1-xy[:,1].max()))}


def april_sample_objects(sample, board, objects):
    ids = sample.get('point_ids', [])
    start = int(board.get('start_id',0))
    if (len(ids)<16 or len(ids)%4 or any(type(i) is not int for i in ids)
            or ids != sorted(set(ids)) or any(i<start*4 or i>=start*4+len(objects) for i in ids)):
        raise ValueError('AprilGrid 点 ID 无效或少于 4 个共同标签')
    tags = [i//4 for i in ids[::4]]
    if ids != [t*4+c for t in tags for c in range(4)]:
        raise ValueError('AprilGrid 标签四角不完整')
    cols = int(board['columns'])
    if len({(t-start)%cols for t in tags})<2 or len({(t-start)//cols for t in tags})<2:
        raise ValueError('共同标签需跨越至少两行两列')
    return objects[np.array(ids)-start*4]


def corners_in(image, pattern, thorough=True):
    gray = cv.cvtColor(image, cv.COLOR_BGR2GRAY)
    scale = min(1., 1280 / max(gray.shape))
    small = cv.resize(gray, None, fx=scale, fy=scale, interpolation=cv.INTER_AREA) if scale < 1 else gray
    flags = cv.CALIB_CB_ADAPTIVE_THRESH | cv.CALIB_CB_NORMALIZE_IMAGE | cv.CALIB_CB_FAST_CHECK
    found, corners = cv.findChessboardCorners(small, pattern, flags)
    if not found and thorough:
        found, corners = cv.findChessboardCornersSB(small, pattern, cv.CALIB_CB_NORMALIZE_IMAGE)
    if not found or corners is None or len(corners) != pattern[0]*pattern[1]:
        return {'found': False, 'corners': [], 'coverage': 0., 'sharpness': 0.}
    # Use the actual rounded resize dimensions on each axis. Validate before AND
    # after subpixel refinement; never refine partial/invalid detector output.
    corners = np.asarray(corners, np.float32).reshape(-1, 1, 2)
    corners *= np.array([gray.shape[1]/small.shape[1], gray.shape[0]/small.shape[0]], np.float32)
    def valid(points):
        xy = points.reshape(-1, 2)
        return (np.isfinite(xy).all() and np.all(xy >= 0)
                and np.all(xy < np.array([gray.shape[1], gray.shape[0]])))
    if not valid(corners):
        return {'found': False, 'corners': [], 'coverage': 0., 'sharpness': 0.}
    try:
        cv.cornerSubPix(gray, corners, (5, 5), (-1, -1),
                        (cv.TERM_CRITERIA_EPS | cv.TERM_CRITERIA_COUNT, 25, .02))
    except cv.error:
        return {'found': False, 'corners': [], 'coverage': 0., 'sharpness': 0.}
    if not valid(corners):
        return {'found': False, 'corners': [], 'coverage': 0., 'sharpness': 0.}
    xy = corners.reshape(-1, 2)
    hull = cv.convexHull(xy)
    coverage = float(cv.contourArea(hull) / (gray.shape[0] * gray.shape[1]))
    x, y, w, h = cv.boundingRect(xy)
    roi = gray[max(0, y):min(gray.shape[0], y+h), max(0, x):min(gray.shape[1], x+w)]
    sharp = float(cv.Laplacian(roi, cv.CV_64F).var())
    margin = float(min(xy[:, 0].min(), xy[:, 1].min(),
                       gray.shape[1]-1-xy[:, 0].max(), gray.shape[0]-1-xy[:, 1].max()))
    return {'found': True, 'corners': xy.tolist(), 'coverage': coverage,
            'sharpness': sharp, 'margin': margin}


def align_pair(left, right, pattern):
    a = np.array(left['corners'], np.float32)
    b = np.array(right['corners'], np.float32)
    # A rectangular checkerboard has a 180-degree indexing ambiguity. Resolve it
    # using the common image orientation of this side-by-side stereo camera.
    if np.dot(a[-1]-a[0], b[-1]-b[0]) < 0:
        b = b[::-1].copy()
    cols, _ = pattern
    for delta in [cols-1, -cols]:
        if np.dot(a[delta]-a[0], b[delta]-b[0]) <= 0:
            raise ValueError('左右角点方向不一致；请保持两目正向、同一棋盘完整可见')
    right['corners'] = b.tolist()


def input_images(request):
    if '_images' in request:
        return request['_images']
    return [read_image(request[key]) for key in ('left', 'right')]


def detect(request):
    pattern, _ = board_spec(request['board'])
    april = request['board'].get('type') == 'aprilgrid'
    images = input_images(request)
    if images[0].shape != images[1].shape:
        raise ValueError('左右图像尺寸必须一致')
    if april:
        tags = [april_in(image,request['board']) for image in images]
        common = sorted(set(tags[0][0]) & set(tags[1][0]))
        left,right = [april_eye(im,tag[0],common) for im,tag in zip(images,tags)]
        for eye,tag in zip((left,right),tags):
            eye['detected_tag_ids'] = sorted(tag[0])
    else:
        left, right = [corners_in(image, pattern, request.get('thorough', True)) for image in images]
    reasons = []
    if april:
        try:
            april_sample_objects({'point_ids':left['point_ids']},request['board'],board_spec(request['board'])[1])
        except ValueError as exc:
            reasons.append(str(exc))
        if any(t[1] for t in tags):
            reasons.append('检测到重复标签 ID，请检查板面与反射')
    if not left['found'] or not right['found']:
        reasons.append('两目没有共同的有效标签' if april else '两目必须同时完整检测到全部内角点')
    else:
        if not april:
            align_pair(left, right, pattern)
        for label, item in [('左目', left), ('右目', right)]:
            if item['coverage'] < .015:
                reasons.append(label+'标定板有效区域太小，请靠近一些')
            if item['sharpness'] < 15:
                reasons.append(label+'图像模糊，请稳定标定板并检查曝光')
            if item['margin'] < 6:
                reasons.append(label+'有效角点太靠近边缘')
        size = np.array([images[0].shape[1], images[0].shape[0]], np.float32)
        for prior in request.get('previous', []):
            distances = []
            for key, item in [('left_corners', left), ('right_corners', right)]:
                old = np.array(prior.get(key, []), np.float32)
                new = np.array(item['corners'], np.float32)
                if april:
                    old_ids = prior.get('point_ids',[])
                    new_ids = item['point_ids']
                    shared = sorted(set(old_ids)&set(new_ids))
                    if len(shared)<16:
                        distances.append(1.)
                        continue
                    old = old[[old_ids.index(i) for i in shared]]
                    new = new[[new_ids.index(i) for i in shared]]
                if old.shape != new.shape:
                    raise ValueError('已有样本与棋盘参数不一致')
                direct = np.sqrt(np.mean(np.sum(((old-new)/size)**2, axis=1)))
                reverse = np.sqrt(np.mean(np.sum(((old[::-1]-new)/size)**2, axis=1)))
                distances.append(float(direct if april else min(direct, reverse)))
            if max(distances) < .025:
                reasons.append('与已有样本姿态太接近，请移动、倾斜或改变棋盘距离')
                break
    saved = False
    if not reasons and request.get('save_left') and request.get('save_right'):
        for side, image in zip(('left', 'right'), images):
            write_image(request['save_'+side], image)
        saved = True
    return {'left': left, 'right': right, 'acceptable': not reasons, 'reasons': reasons, 'saved': saved,
            'detection': detection_spec(request['board']) if april else {},
            'image_size': [images[0].shape[1], images[0].shape[0]]}


def redetect(request):
    """Recover old AprilGrid captures from original images into a new dataset."""
    manifest = Path(request['manifest']).resolve()
    data = json.loads(manifest.read_text(encoding='utf-8-sig'))
    if data.get('schema') != 'wit.stereo.dataset.v1' or data['board'].get('type') != 'aprilgrid':
        raise ValueError('原图重检测仅用于 AprilGrid 数据集')
    board = dict(data['board'])
    board['marker_border_bits'] = request.get('marker_border_bits', board.get('marker_border_bits', 2))
    board_spec(board)
    samples = data['samples']
    if not 1 <= len(samples) <= 200:
        raise ValueError('重检测需要 1～200 对原图')
    out = Path(request['output']).resolve()
    if out.exists() or out.is_relative_to(manifest.parent) or manifest.parent.is_relative_to(out):
        raise ValueError('重检测需使用数据集之外尚不存在的新目录')
    accepted, rejected, sources = [], [], []
    for index, sample in enumerate(samples):
        paths, images = [], []
        for side in ('left', 'right'):
            path = (manifest.parent/sample[side+'_file']).resolve()
            if not path.is_relative_to(manifest.parent):
                raise ValueError('样本路径不能离开数据集目录')
            image = read_image(path)
            if list(image.shape[1::-1]) != data['image_size']:
                raise ValueError('数据集中混入不同分辨率图像')
            paths.append(path)
            images.append(image)
        result = detect({'board': board, '_images': images})
        if not result['acceptable']:
            rejected.append({'source_sample': index+1, 'reasons': result['reasons']})
            continue
        updated = dict(sample)
        for side in ('left', 'right'):
            eye = result[side]
            for key in ('corners', 'coverage', 'sharpness'):
                updated[side+'_'+key] = eye[key]
            updated[side+'_file'] = f'{side}/{index+1:03d}.png'
        updated.update(point_ids=result['left']['point_ids'], tag_ids=result['left']['tag_ids'],
                       source_sample=index+1)
        accepted.append(updated)
        sources.append(paths)
    if not accepted:
        raise ValueError('原图未通过重检测；请核对黑边层数、板面尺寸和清晰度')
    # No source file is changed, even when the operation fails or is cancelled.
    out.mkdir(parents=True)
    for side in ('left', 'right'):
        (out/side).mkdir()
    for sample, paths in zip(accepted, sources):
        for side, path in zip(('left', 'right'), paths):
            shutil.copy2(path, out/sample[side+'_file'])
    revised = {**data, 'board': board, 'samples': accepted, 'detection': detection_spec(board),
               'created_utc': datetime.now(timezone.utc).isoformat(),
               'redetection': {'source_manifest': str(manifest), 'source_count': len(samples),
                               'accepted_count': len(accepted), 'rejected': rejected}}
    atomic_text(out/'dataset.json', json.dumps(revised, ensure_ascii=False, indent=2))
    return {'dataset_manifest': str(out/'dataset.json'), 'accepted_count': len(accepted),
            'rejected_count': len(rejected), 'rejected': rejected}


def load_dataset(path):
    path = Path(path).resolve()
    data = json.loads(path.read_text(encoding='utf-8-sig'))
    if data.get('schema') != 'wit.stereo.dataset.v1':
        raise ValueError('不是 WIT 双目标定数据集')
    pattern, obj = board_spec(data['board'])
    if needs_redetection(data):
        raise ValueError('此 AprilGrid 数据集使用旧检测角点，请先重新检测原图，再开始标定')
    size = tuple(map(int, data['image_size']))
    if len(size) != 2 or min(size) < 32 or max(size) > 16384:
        raise ValueError('图像尺寸无效')
    samples = data['samples']
    if not 12 <= len(samples) <= 200:
        raise ValueError('需要 12～200 对有效图像，建议采集 20～30 对')
    points = [[], []]
    april = data['board'].get('type') == 'aprilgrid'
    objects = []
    for sample in samples:
        sample_obj = april_sample_objects(sample,data['board'],obj) if april else obj.copy()
        objects.append(sample_obj)
        for n, side in enumerate(('left', 'right')):
            image_path = (path.parent / sample[side+'_file']).resolve()
            if not image_path.is_relative_to(path.parent):
                raise ValueError('样本路径不能离开数据集目录')
            image = read_image(image_path)
            if image.shape[1::-1] != size:
                raise ValueError('数据集中混入不同分辨率图像')
            xy = np.array(sample[side+'_corners'], np.float32)
            if xy.shape != (len(sample_obj), 2) or not np.isfinite(xy).all():
                raise ValueError('角点数量或坐标无效')
            if np.any(xy < 0) or np.any(xy >= np.array(size)):
                raise ValueError('角点越出图像')
            points[n].append(xy.reshape(-1, 1, 2))
    # Reject collections with no observable board tilt/depth change, rather than
    # returning a deceptively small RMS from a degenerate frontoparallel dataset.
    all_quads = []
    for xy in points[0]:
        if april:
            all_quads.append(cv.boxPoints(cv.minAreaRect(xy.reshape(-1,2))))
        else:
            a = xy.reshape(pattern[1], pattern[0], 2)
            all_quads.append(a[[0, 0, -1, -1], [0, -1, -1, 0]])
    descriptors = np.array(all_quads).reshape(len(samples), -1)
    if np.max(np.std(descriptors, axis=0)) < 5:
        raise ValueError('样本几乎重复，请增加位置、距离和倾斜角度变化')
    return data, objects if april else obj, size, points


def rms_views(objects, image_points, rvecs, tvecs, k, d):
    errors = []
    for obj, xy, r, t in zip(objects, image_points, rvecs, tvecs):
        projected = cv.projectPoints(obj, r, t, k, d)[0]
        errors.append(float(np.sqrt(np.mean(np.sum((xy-projected)**2, axis=2)))))
    return errors


def ros_yaml(name, size, k, d, r, p):
    text = f'image_width: {size[0]}\nimage_height: {size[1]}\ncamera_name: {name}\ndistortion_model: plumb_bob\n'
    for key, value in [('camera_matrix', k), ('distortion_coefficients', d.reshape(1, -1)),
                       ('rectification_matrix', r), ('projection_matrix', p)]:
        a = np.asarray(value)
        values = ', '.join(f'{v:.15g}' for v in a.ravel())
        text += f'{key}:\n  rows: {a.shape[0]}\n  cols: {a.shape[1]}\n  data: [{values}]\n'
    return text


def solve(request):
    data, obj, size, (left, right) = load_dataset(request['manifest'])
    objects = obj if isinstance(obj,list) else [obj.copy() for _ in left]
    criteria = (cv.TERM_CRITERIA_EPS | cv.TERM_CRITERIA_COUNT, 100, 1e-8)
    rms_l, k1, d1, rv1, tv1 = cv.calibrateCamera(objects, left, size, None, None, criteria=criteria)
    rms_r, k2, d2, rv2, tv2 = cv.calibrateCamera(objects, right, size, None, None, criteria=criteria)
    rms_s, k1, d1, k2, d2, r, t, e, f = cv.stereoCalibrate(
        objects, left, right, k1, d1, k2, d2, size, flags=cv.CALIB_FIX_INTRINSIC, criteria=criteria)
    baseline = float(np.linalg.norm(t))
    if not all(np.isfinite(a).all() for a in [k1, d1, k2, d2, r, t, e, f]) or not (1e-5 < baseline < 10):
        raise ValueError('求解无效，请检查角点顺序、格长和拍摄姿态')
    for k in (k1, k2):
        if not (.1*size[0] < k[0, 0] < 20*size[0] and .1*size[1] < k[1, 1] < 20*size[1]):
            raise ValueError('求解焦距不合理；请增加倾斜和距离变化，确认内角点行列数')
    r1, r2, p1, p2, q, roi1, roi2 = cv.stereoRectify(k1, d1, k2, d2, size, r, t,
        flags=cv.CALIB_ZERO_DISPARITY, alpha=0)
    axis = 'horizontal' if abs(p2[0, 3]) >= abs(p2[1, 3]) else 'vertical'
    vertical = []
    per_view = []
    errors_l = rms_views(objects, left, rv1, tv1, k1, d1)
    errors_r = rms_views(objects, right, rv2, tv2, k2, d2)
    cross_axis = 1 if axis == 'horizontal' else 0
    for i, (a, b) in enumerate(zip(left, right)):
        ca = cv.undistortPoints(a, k1, d1, R=r1, P=p1).reshape(-1, 2)
        cb = cv.undistortPoints(b, k2, d2, R=r2, P=p2).reshape(-1, 2)
        delta = np.abs(ca[:, cross_axis]-cb[:, cross_axis])
        vertical.extend(delta.tolist())
        per_view.append({'sample': i+1, 'left_rms_px': errors_l[i], 'right_rms_px': errors_r[i],
                         'epipolar_mean_px': float(delta.mean())})
    warnings = []
    if rms_s > 1.:
        warnings.append('双目 RMS 大于 1 px，建议复查误差高的样本、运动模糊与相机同步')
    if np.mean(vertical) > 1.:
        warnings.append('校正后极线偏差大于 1 px，请复查棋盘顺序和异常样本')
    if len(left) < 20:
        warnings.append('少于 20 对样本，建议增加不同距离、位置和倾斜角度的样本')
    if max(np.max(errors_l), np.max(errors_r)) > 2.:
        warnings.append('存在单目 RMS 超过 2 px 的样本；请在列表中检查后移除并重新求解')
    out = Path(request['output']).resolve()
    out.mkdir(parents=True, exist_ok=True)
    report = {'schema': 'wit.stereo.calibration.v1', 'model': 'pinhole-radtan5',
              'translation_unit': 'm', 'transform': 'X_right = R * X_left + T',
              'created_utc': datetime.now(timezone.utc).isoformat(), 'board': data['board'],
              'image_size': list(size), 'sample_count': len(left), 'baseline_m': baseline,
              'rms_left_px': float(rms_l), 'rms_right_px': float(rms_r), 'rms_stereo_px': float(rms_s),
              'epipolar_mean_px': float(np.mean(vertical)), 'epipolar_p95_px': float(np.percentile(vertical, 95)),
              'epipolar_axis': axis, 'per_view': per_view, 'warnings': warnings,
              'source': data.get('source', {}), 'valid_roi_left': list(roi1), 'valid_roi_right': list(roi2)}
    if data['board'].get('type') == 'aprilgrid':
        report['detection'] = data['detection']
        report['redetection'] = data.get('redetection', {})
    matrices = dict(K1=k1, D1=d1, K2=k2, D2=d2, R=r, T=t, E=e, F=f, R1=r1, R2=r2, P1=p1, P2=p2, Q=q)
    report.update({name: a.tolist() for name, a in matrices.items()})
    # MEMORY mode avoids Windows narrow-path limitations for FileStorage.
    fs = cv.FileStorage('calibration.yaml', cv.FILE_STORAGE_WRITE | cv.FILE_STORAGE_MEMORY | cv.FILE_STORAGE_FORMAT_YAML)
    for key in ['schema', 'model', 'translation_unit', 'transform', 'created_utc']:
        fs.write(key, report[key])
    board = data['board']
    fs.write('board_type',board.get('type','checkerboard'))
    if board.get('type') == 'aprilgrid':
        fs.write('tag_family',board['family'])
        fs.write('tag_gap_m',board['gap_mm']/1000.)
        fs.write('tag_start_id',int(board.get('start_id',0)))
        fs.write('tag_layout',board.get('layout','kalibr_bottom_left'))
        fs.write('tag_border_bits',board.get('marker_border_bits',2))
        fs.write('detection_revision',APRIL_DETECTION_REVISION)
    for key, value in {'image_width': size[0], 'image_height': size[1], 'board_columns': board['columns'],
                       'board_rows': board['rows'], 'square_size_m': board.get('tag_mm',board.get('square_mm'))/1000.,
                       'sample_count': len(left), 'baseline_m': baseline, 'rms_left_px': rms_l,
                       'rms_right_px': rms_r, 'rms_stereo_px': rms_s,
                       'epipolar_mean_px': report['epipolar_mean_px']}.items():
        fs.write(key, value)
    for key, a in matrices.items():
        fs.write(key, a)
    atomic_text(out/'stereo.yaml', fs.releaseAndGetString())
    atomic_text(out/'left.yaml', ros_yaml('left', size, k1, d1, r1, p1))
    atomic_text(out/'right.yaml', ros_yaml('right', size, k2, d2, r2, p2))
    atomic_text(out/'report.json', json.dumps(report, ensure_ascii=False, indent=2))
    return {'report': report, 'result_directory': str(out)}


_maps = {}


def rectify(request):
    report_path = Path(request['report']).resolve()
    report = json.loads(report_path.read_text(encoding='utf-8'))
    images = input_images(request)
    size = tuple(report['image_size'])
    if any(image.shape[1::-1] != size for image in images):
        raise ValueError('当前分辨率与标定结果不一致，请恢复采样分辨率')
    key = (str(report_path), report_path.stat().st_mtime_ns)
    if key not in _maps:
        _maps.clear()
        _maps[key] = [cv.initUndistortRectifyMap(np.array(report[k]), np.array(report[d]),
             np.array(report[r]), np.array(report[p]), size, cv.CV_32FC1)
             for k, d, r, p in [('K1','D1','R1','P1'),('K2','D2','R2','P2')]]
    for n, image in enumerate(images):
        corrected = cv.remap(image, *_maps[key][n], cv.INTER_LINEAR)
        write_image(request['out_'+('left' if n == 0 else 'right')], corrected)
    return {'rectified': True, 'axis': report['epipolar_axis']}


def main():
    if sys.platform == 'win32':
        import msvcrt
        msvcrt.setmode(sys.stdin.fileno(), os.O_BINARY)
        msvcrt.setmode(sys.stdout.fileno(), os.O_BINARY)
    stream = sys.stdin.buffer
    while True:
        line = stream.readline(4_000_002)
        if not line:
            break
        request = {}
        started = time.perf_counter()
        try:
            if len(line) > 4_000_000:
                raise ValueError('请求过大')
            request = json.loads(line.decode('utf-8'))
            size = int(request.get('payload_bytes', 0))
            if size:
                w, h = int(request['width']), int(request['height'])
                if not (1 <= w <= 8192 and 1 <= h <= 8192 and size == w*h*3*2 and size <= 64*1024*1024):
                    raise ValueError('图像输入尺寸无效')
                payload = stream.read(size)
                if len(payload) != size:
                    raise ValueError('图像输入不完整')
                request['_images'] = [cv.cvtColor(np.frombuffer(payload, np.uint8,
                    count=w*h*3, offset=i*w*h*3).reshape(h,w,3), cv.COLOR_RGB2BGR) for i in range(2)]
            op = request['op']
            result = {'detect': detect, 'solve': solve, 'rectify': rectify, 'redetect': redetect}[op](request)
            response = {'ok': True, 'id': request.get('id'), 'op': op,
                        'processing_ms': (time.perf_counter()-started)*1000, **result}
        except Exception as exc:
            response = {'ok': False, 'id': request.get('id'), 'error': str(exc)}
        sys.stdout.buffer.write((json.dumps(response, ensure_ascii=False, allow_nan=False)+'\n').encode('utf-8'))
        sys.stdout.buffer.flush()


if __name__ == '__main__':
    main()
