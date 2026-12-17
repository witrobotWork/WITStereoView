"""Known-depth tests covering both stereo orders and processing scale."""
import importlib.util
import json
from pathlib import Path
import sys
import cv2 as cv
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('depth_worker', ROOT/'tools/depth/depth_worker.py')
worker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(worker)


def fixture(out, sign):
    w, h = 640, 360
    k = np.array([[400., 0, 319.5], [0, 400., 179.5], [0, 0, 1]])
    fs = cv.FileStorage('fixture.yaml', cv.FILE_STORAGE_WRITE | cv.FILE_STORAGE_MEMORY | cv.FILE_STORAGE_FORMAT_YAML)
    for key, value in dict(image_width=w, image_height=h, translation_unit='m',
                           model='pinhole-radtan5', rms_stereo_px=0.).items():
        fs.write(key, value)
    for key, value in dict(K1=k, K2=k, D1=np.zeros((1,5)), D2=np.zeros((1,5)),
                           R=np.eye(3), T=np.array([[sign*.065], [0.], [0.]])).items():
        fs.write(key, value)
    yaml = out/('negative_disparity.yaml' if sign > 0 else 'positive_disparity.yaml')
    yaml.write_text(fs.releaseAndGetString(), encoding='utf-8')
    rng = np.random.default_rng(42)
    left = rng.integers(0,256,(h,w,3),dtype=np.uint8)
    left = cv.GaussianBlur(left,(3,3),.5)
    right = rng.integers(0,256,(h,w,3),dtype=np.uint8)
    # f*B/Z = 400*.065/1 = 26 px. T positive gives right-u larger.
    if sign > 0:
        right[:,26:] = left[:,:-26]
    else:
        right[:,:-26] = left[:,26:]
    for label, image in [('left', left),('right', right)]:
        cv.imencode('.png',image)[1].tofile(str(out/f'{label}_{sign}.png'))
    return yaml, [left,right]


def main():
    out = Path(sys.argv[1]).resolve();out.mkdir(parents=True, exist_ok=True)
    cases=[]
    for sign in (1,-1):
        yaml, images = fixture(out,sign)
        engine=worker.DepthEngine(worker.load_calibration(yaml))
        for width in (480,640,960):
            stats,color,_,depth=engine.process(images,width=width,near=.2,far=5)
            valid=depth[np.isfinite(depth)]
            assert valid.size > depth.size*.25,(sign,width,stats)
            measured=float(np.median(valid));assert abs(measured-1)<.03,(sign,width,measured)
            assert stats['disparity_direction']==('negative' if sign>0 else 'positive')
            assert np.all(color[~np.isfinite(depth)]==0)
            cases.append(dict(translation_sign=sign,processing_width=width,truth_m=1.,
                              median_m=measured,valid_fraction=stats['valid_fraction']))
            scaled = [cv.resize(im, engine.size, interpolation=cv.INTER_AREA) for im in images]
            _,_,_,scaled_depth = engine.process(scaled,width=width,input_scaled=True)
            assert abs(float(np.nanmedian(scaled_depth))-1)<.03
            assert np.allclose(depth,scaled_depth,equal_nan=True)
        stats,_,_,depth=engine.process([np.full_like(images[0],120)]*2)
        assert stats['valid_fraction']==0 and np.isnan(depth).all()
        assert stats['center_depth_m'] is None
        try:engine.process([im[:100] for im in images])
        except ValueError:pass
        else:raise AssertionError('wrong source resolution accepted')
        _,_,_,depth=engine.process(images,near=2.,far=5.)
        assert np.isfinite(depth).sum() < depth.size*.01
        for width in (480,640,960):
            stats,color,_,depth=engine.process(images,width=width,mode='enhanced',auto_color=True)
            assert stats['valid_fraction']>.3 and abs(float(np.nanmedian(depth))-1)<.03
            assert stats['estimated_fraction']>=0 and np.all(color[~np.isfinite(depth)]==0)
            assert np.array_equal(np.isfinite(engine.strict_depth),engine.quality==1)
            assert np.allclose(depth[engine.quality==1],engine.strict_depth[engine.quality==1])
            assert len(engine.cloud)>0 and np.isfinite(engine.cloud).all()
            assert abs(float(np.median(engine.cloud[:,2]))-1)<.03
            assert np.all((engine.cloud[:,3:]>=0)&(engine.cloud[:,3:]<=1))
            stats,_,_,depth=engine.process([np.full_like(images[0],120)]*2,width=width,mode='enhanced')
            assert stats['valid_fraction']==0 and np.isnan(depth).all() and len(engine.cloud)==0
        # Two textured but unrelated eyes must not acquire a dense smooth plane.
        rng=np.random.default_rng(418)
        unrelated=[rng.integers(0,256,images[0].shape,dtype=np.uint8) for _ in range(2)]
        stats,_,_,_=engine.process(unrelated,mode='enhanced')
        assert stats['valid_fraction']<.12,stats['valid_fraction']
        # Default preview preset and live P2 changes must update both matchers.
        for factor in (48,32,64,48):
            cfg=dict(width=480,disparities=64,block=7,near=.30,far=20.,mode='enhanced',auto_color=True,p2_factor=factor)
            stats,_,_,depth=engine.process(images,**cfg)
            assert stats['p2']==49*factor and engine.right_matcher.getP2()==49*factor
            assert stats['p1']==392 and abs(np.nanmedian(depth)-1)<.03
            assert np.allclose(depth[engine.quality==1],engine.strict_depth[engine.quality==1])
        stats,_,_,depth=engine.process([np.full_like(images[0],120)]*2,**cfg)
        assert stats['valid_fraction']==0 and np.isnan(depth).all()
        stats,_,_,_=engine.process(unrelated,**cfg)
        print('unrelated',sign,stats['valid_fraction'])
        assert stats['valid_fraction']<.12
    source=ROOT/'assets/calibration/default_stereo.yaml'
    calibration=worker.load_calibration(source)
    assert abs(calibration['info']['baseline_mm']-65.4083985693)<1e-7
    bad=out/'wrong_unit.yaml';bad.write_text(source.read_text(encoding='utf-8').replace('translation_unit: m','translation_unit: mm'),encoding='utf-8')
    try:worker.load_calibration(bad)
    except ValueError:pass
    else:raise AssertionError('mm wrongly accepted as metre')
    real=ROOT/'dist/StereoCalibration_20261211_174041_776'
    dataset=json.loads((real/'dataset.json').read_text(encoding='utf-8'))
    sample=dataset['samples'][31]
    images=[cv.imdecode(np.fromfile(str(real/sample[side+'_file']),np.uint8),cv.IMREAD_COLOR)
            for side in ('left','right')]
    engine=worker.DepthEngine(calibration)
    stats,color,rect,depth=engine.process(images)
    assert stats['min_disparity']<0 and stats['valid_fraction']>.02
    assert np.isfinite(depth).any() and float(np.nanmedian(depth))>0
    cv.imencode('.png',color)[1].tofile(str(out/'actual_sample32_depth.png'))
    cv.imencode('.png',rect)[1].tofile(str(out/'actual_sample32_rectified.png'))
    result=dict(passed=True,synthetic_cases=cases,actual_pair=stats,hardware_opened=False,
                known_depth_synthetic_only=True,live_camera_verified=False)
    (out/'backend.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
    print(json.dumps(dict(passed=True,cases=cases,actual_valid_fraction=stats['valid_fraction']),indent=2))


if __name__=='__main__':main()
