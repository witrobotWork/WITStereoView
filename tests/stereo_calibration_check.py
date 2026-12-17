"""Synthetic known-geometry stereo test; never opens a device."""
from pathlib import Path
import importlib.util
import json
import math
import sys
import time
from unittest.mock import patch
import cv2 as cv
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('stereo_worker', ROOT/'tools/calibration/stereo_worker.py')
worker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(worker)


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    (out/'left').mkdir(exist_ok=True)
    (out/'right').mkdir(exist_ok=True)
    rng = np.random.default_rng(1234)
    board = {'columns': 11, 'rows': 8, 'square_mm': 20.}
    pattern, _ = worker.board_spec(board)
    k = np.array([[900., 0, 480.], [0, 910., 360.], [0, 0, 1.]])
    rotation = cv.Rodrigues(np.array([.002, .004, -.001]))[0]
    translation = np.array([-.060, .0005, .0003])
    def render(rv, tv):
        image = np.full((1440, 1920, 3), 238, np.uint8)
        for row in range(-1, 8):
            for col in range(-1, 11):
                square = np.array([[col,row,0],[col+1,row,0],[col+1,row+1,0],[col,row+1,0]],np.float64)*.02
                xy = cv.projectPoints(square, rv, tv, k* np.array([[2,2,2],[2,2,2],[1,1,1]]), np.zeros(5))[0]
                cv.fillConvexPoly(image, np.rint(xy.reshape(-1,2)).astype(np.int32),
                                  (18,18,18) if (row+col)%2==0 else (248,248,248))
        return cv.resize(image,(960,720),interpolation=cv.INTER_AREA)
    samples=[]; previous=[]; start=time.perf_counter()
    for index in range(24):
        rv=rng.uniform([-.48,-.48,-.24],[.48,.48,.24])
        tv=np.array([-.10+rng.uniform(-.06,.08),-.07+rng.uniform(-.07,.07),rng.uniform(.58,.9)])
        rr=cv.Rodrigues(rotation@cv.Rodrigues(rv)[0])[0].ravel()
        rt=rotation@tv+translation
        images=[render(rv,tv),render(rr,rt)]
        names=[f'left/{index+1:03}.png',f'right/{index+1:03}.png']
        for name,image in zip(names,images):worker.write_image(out/name,image)
        result=worker.detect({'board':board,'left':str(out/names[0]),'right':str(out/names[1]),'previous':[]})
        assert result['acceptable'],(index,result['reasons'])
        sample={'left_file':names[0],'right_file':names[1],
                'left_corners':result['left']['corners'],'right_corners':result['right']['corners'],
                'left_coverage':result['left']['coverage'],'right_coverage':result['right']['coverage'],
                'frame_index':str(index+1)}
        samples.append(sample)
    duplicate=worker.detect({'board':board,'left':str(out/'left/001.png'),'right':str(out/'right/001.png'),
                              'previous':[samples[0]]})
    assert not duplicate['acceptable'] and any('接近' in x for x in duplicate['reasons'])
    worker.write_image(out/'blank.png',np.full((720,960,3),127,np.uint8))
    blank=worker.detect({'board':board,'left':str(out/'blank.png'),'right':str(out/'right/001.png')})
    assert not blank['acceptable'] and not blank['left']['found']
    dataset={'schema':'wit.stereo.dataset.v1','board':board,'image_size':[960,720],'samples':samples,
             'synthetic':True,'source':{'device_id':'synthetic','device_name':'Synthetic stereo fixture',
                                      'swapped':False,'file_input':True}}
    manifest=out/'dataset.json';worker.atomic_text(manifest,json.dumps(dataset,ensure_ascii=False,indent=2))
    solved=worker.solve({'manifest':str(manifest),'output':str(out/'known_geometry_result')})
    result=solved['report']
    baseline=float(np.linalg.norm(translation))
    assert abs(result['baseline_m']/baseline-1)<.025,result['baseline_m']
    assert abs(result['K1'][0][0]/k[0,0]-1)<.04,result['K1']
    assert result['rms_stereo_px']<.8,result['rms_stereo_px']
    assert result['epipolar_mean_px']<.5,result['epipolar_mean_px']
    worker.rectify({'report':str(out/'known_geometry_result/report.json'),
       'left':str(out/'left/001.png'),'right':str(out/'right/001.png'),
       'out_left':str(out/'rectified_left.png'),'out_right':str(out/'rectified_right.png')})
    fs=cv.FileStorage((out/'known_geometry_result/stereo.yaml').read_text(encoding='utf-8'),cv.FILE_STORAGE_READ|cv.FILE_STORAGE_MEMORY)
    assert np.allclose(fs.getNode('T').mat(),result['T'])
    assert fs.getNode('translation_unit').string()=='m';fs.release()
    # The five-coefficient distortion test verifies solver units and nonzero
    # radial/tangential terms independently of raster corner finding.
    _,objects=worker.board_spec(board)
    dist=np.array([-.08,.025,.0008,-.0006,.001])
    point_samples=[]
    for i in range(24):
        rv=rng.uniform([-.55,-.55,-.25],[.55,.55,.25]);tv=np.array([-.1,-.07,rng.uniform(.55,.95)])
        rr=cv.Rodrigues(rotation@cv.Rodrigues(rv)[0])[0].ravel();rt=rotation@tv+translation
        a=cv.projectPoints(objects,rv,tv,k,dist)[0].reshape(-1,2)
        b=cv.projectPoints(objects,rr,rt,k,dist)[0].reshape(-1,2)
        point_samples.append({**samples[i],'left_corners':a.tolist(),'right_corners':b.tolist()})
    point_dataset={**dataset,'samples':point_samples,'fixture_note':'Analytic distorted-point test; PNGs are size fixtures only'}
    analytic=out/'analytic.json';worker.atomic_text(analytic,json.dumps(point_dataset))
    analytic_result=worker.solve({'manifest':str(analytic),'output':str(out/'analytic_result')})['report']
    assert abs(analytic_result['baseline_m']/baseline-1)<.001
    assert np.max(np.abs(np.array(analytic_result['D1']).ravel()-dist))<.003
    failures=0
    for label,bad in [('insufficient',{**dataset,'samples':samples[:4]}),
                      ('degenerate',{**dataset,'samples':[samples[0]]*12}),
                      ('bad_coordinates',{**dataset,'samples':[{**samples[0],'left_corners':[[float('nan'),0]]}]+samples[1:]}),
                      ('missing_image',{**dataset,'samples':[{**samples[0],'left_file':'missing.png'}]+samples[1:]})]:
        bad_path=out/(label+'.json');worker.atomic_text(bad_path,json.dumps(bad))
        try:worker.solve({'manifest':str(bad_path),'output':str(out/'should_not_be_created')})
        except (ValueError,FileNotFoundError):failures+=1
        else:raise AssertionError(label+' was accepted')
    assert failures==4
    # Regression for cornerSubPix's native "initial corner is outside" crash.
    gray_fixture=np.zeros((120,160,3),np.uint8)
    for bad_points in [np.full((88,1,2),-1,np.float32),
                       np.full((88,1,2),9999,np.float32),
                       np.full((88,1,2),np.nan,np.float32),
                       np.zeros((33,1,2),np.float32)]:
        with patch.object(cv,'findChessboardCorners',return_value=(True,bad_points)), \
             patch.object(cv,'cornerSubPix',side_effect=AssertionError('invalid corners must not be refined')):
            assert not worker.corners_in(gray_fixture,(11,8),False)['found']
    summary={'passed':True,'synthetic_only':True,'hardware_verified':False,'pairs':24,
        'baseline_true_mm':baseline*1000,'baseline_recovered_mm':result['baseline_m']*1000,
        'rms_stereo_px':result['rms_stereo_px'],'epipolar_mean_px':result['epipolar_mean_px'],
        'nonzero_distortion_verified':True,'rejections_verified':failures+2,'seconds':time.perf_counter()-start}
    worker.atomic_text(out/'backend_validation.json',json.dumps(summary,indent=2))
    print(json.dumps(summary,indent=2))

if __name__=='__main__':main()
