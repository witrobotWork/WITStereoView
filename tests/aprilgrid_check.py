"""AprilGrid detector, partial-ID correspondence, metric solve and depth handoff."""
from pathlib import Path
import importlib.util
import json
import sys
import cv2 as cv
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('stereo_worker', ROOT/'tools/calibration/stereo_worker.py')
worker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(worker)


def main():
    out = Path(sys.argv[1]).resolve()
    out.mkdir(parents=True,exist_ok=True)
    for side in ('left','right'):
        (out/side).mkdir(exist_ok=True)
    board = dict(type='aprilgrid',family='tag36h11',layout='kalibr_bottom_left',
                 columns=5,rows=5,tag_mm=60.,gap_mm=18.,start_id=0,marker_border_bits=2)
    _,objects = worker.board_spec(board)
    dictionary = cv.aruco.getPredefinedDictionary(cv.aruco.DICT_APRILTAG_36h11)
    k = np.array([[1050.,0,640.],[0,1040.,480.],[0,0,1.]])
    stereo_r = cv.Rodrigues(np.array([.002,.004,-.001]))[0]
    stereo_t = np.array([-.065,.0005,.0002])
    markers = [cv.aruco.generateImageMarker(dictionary,i,160,borderBits=2) for i in range(25)]
    rng = np.random.default_rng(512)

    def render(rv,tv,omit):
        image = np.full((960,1280),245,np.uint8)
        for tag in range(25):
            if tag in omit:
                continue
            # Independent physical corners: bottom-right, bottom-left,
            # top-left, top-right in the photographed (upwards y) board.
            x,y = (tag%5)*.078,(tag//5)*.078
            corners = np.array([[x+.06,y,0],[x,y,0],[x,y+.06,0],[x+.06,y+.06,0]],np.float32)
            dest = cv.projectPoints(corners,rv,tv,k,np.zeros(5))[0].reshape(4,2)
            warp = cv.getPerspectiveTransform(np.array([[0,0],[159,0],[159,159],[0,159]],np.float32),dest)
            tag_image = cv.warpPerspective(markers[tag],warp,(1280,960),borderValue=255)
            image = np.minimum(image,tag_image)
        return cv.cvtColor(image,cv.COLOR_GRAY2BGR)

    samples=[]
    for i in range(22):
        tilt = rng.uniform([-.4,-.4,-.25],[.4,.4,.25])
        rv = cv.Rodrigues(cv.Rodrigues(tilt)[0]@np.diag([1.,-1.,-1.]))[0]
        tv = np.array([rng.uniform(-.24,-.12),rng.uniform(.12,.24),rng.uniform(.95,1.4)])
        rr = cv.Rodrigues(stereo_r@cv.Rodrigues(rv)[0])[0]
        rt = stereo_r@tv+stereo_t
        images=[render(rv,tv,{0,1,5} if i%2 else {24,23}),
                render(rr,rt,{20,21,22} if i%3 else {3,4})]
        result=worker.detect({'board':board,'_images':images})
        assert result['acceptable'],(i,result['reasons'])
        left,right=result['left'],result['right']
        # Verify the physical outer boundary, not just a self-consistent solve.
        observed=np.asarray(left['corners'])
        expected=cv.projectPoints(objects[left['point_ids']],rv,tv,k,np.zeros(5))[0].reshape(-1,2)
        assert np.sqrt(np.mean(np.sum((observed-expected)**2,axis=1)))<1.5
        assert left['point_ids']==right['point_ids'] and len(left['point_ids'])<100
        sample={'point_ids':left['point_ids'],'left_corners':left['corners'],
                'right_corners':right['corners'],'left_coverage':left['coverage'],
                'right_coverage':right['coverage'],'frame_index':str(i+1)}
        for side,image in zip(('left','right'),images):
            name=f'{side}/{i+1:03}.png'
            worker.write_image(out/name,image)
            sample[side+'_file']=name
        if i==0:
            one_layer={**board,'marker_border_bits':1}
            one_markers=[cv.aruco.generateImageMarker(dictionary,j,160,borderBits=1) for j in range(25)]
            two_markers=markers
            markers=one_markers
            one_image=render(rv,tv,{24,23})
            markers=two_markers
            tags,_=worker.april_in(one_image,one_layer)
            actual=np.concatenate([tags[j] for j in sorted(tags)])
            ids=[j*4+c for j in sorted(tags) for c in range(4)]
            expected_one=cv.projectPoints(objects[ids],rv,tv,k,np.zeros(5))[0].reshape(-1,2)
            assert len(tags)>=4 and np.sqrt(np.mean(np.sum((actual-expected_one)**2,axis=1)))<1.5
            duplicate=worker.detect({'board':board,'_images':images,'previous':[sample]})
            assert not duplicate['acceptable'] and any('接近' in s for s in duplicate['reasons'])
        samples.append(sample)
    dataset=dict(schema='wit.stereo.dataset.v1',board=board,samples=samples,image_size=[1280,960],
                 detection=worker.detection_spec(board),
                 synthetic=True,source=dict(device_id='april-fixture',device_name='AprilGrid fixture',swapped=False,file_input=True))
    worker.atomic_text(out/'dataset.json',json.dumps(dataset))
    result=worker.solve(dict(manifest=str(out/'dataset.json'),output=str(out/'result')))['report']
    truth=float(np.linalg.norm(stereo_t))
    assert abs(result['baseline_m']/truth-1)<.03,result['baseline_m']
    assert result['rms_stereo_px']<1.,result['rms_stereo_px']
    assert result['epipolar_mean_px']<.6,result['epipolar_mean_px']
    legacy={**dataset}
    legacy.pop('detection')
    worker.atomic_text(out/'legacy.json',json.dumps(legacy))
    try:
        worker.load_dataset(out/'legacy.json')
        raise AssertionError('legacy corners must not reach solver')
    except ValueError as exc:
        assert '重新检测' in str(exc)
    recovered=worker.redetect({'manifest':str(out/'legacy.json'),
                              'output':str(out.parent/(out.name+'_redetected'))})
    assert recovered['accepted_count']==len(samples)
    assert json.loads((out/'legacy.json').read_text())==legacy
    loaded=worker.load_dataset(recovered['dataset_manifest'])[0]
    assert not worker.needs_redetection(loaded)
    # Point IDs are authoritative; reordering, incomplete tags and wrong family reject.
    rejected=0
    for ids in [samples[0]['point_ids'][::-1],samples[0]['point_ids'][:15],[9999]*20,list(range(16))]:
        try:
            worker.april_sample_objects({'point_ids':ids},board,objects)
        except ValueError:
            rejected+=1
    assert rejected==4
    blank=np.full((960,1280,3),127,np.uint8)
    assert not worker.detect({'board':board,'_images':[blank,blank]})['acceptable']
    row_only=[render(rv,tv,set(range(5,25))),render(rr,rt,set(range(5,25)))]
    assert not worker.detect({'board':board,'_images':row_only})['acceptable']
    photo=Path('C:/Users/86150/AppData/Local/Temp/codex-clipboard-632b63ca-b606-4ded-ac13-c635ba0d2041.jpg')
    photo_ids=[]
    if photo.exists():
        image=worker.read_image(photo)
        photo_result=worker.detect({'board':board,'_images':[image,image]})
        photo_ids=photo_result['left']['tag_ids']
        assert len(photo_ids)>=20 and 0 in photo_ids and 24 in photo_ids
        tags,_=worker.april_in(image,board)
        assert tags[0].mean(axis=0)[1]>tags[20].mean(axis=0)[1]
        assert tags[0][0][0]>tags[0][1][0] and tags[0][0][1]>tags[0][2][1]
        rotated=cv.rotate(image,cv.ROTATE_180)
        rotated_result=worker.detect({'board':board,'_images':[rotated,rotated]})
        assert len(rotated_result['left']['tag_ids'])>=20
    depth_spec=importlib.util.spec_from_file_location('depth',ROOT/'tools/depth/depth_worker.py')
    depth=importlib.util.module_from_spec(depth_spec);depth_spec.loader.exec_module(depth)
    calibration=depth.load_calibration(out/'result/stereo.yaml')
    assert abs(calibration['info']['baseline_mm']-truth*1000)<2.
    worker.atomic_text(out/'checks.json',json.dumps(dict(passed=True,synthetic=True,hardware_verified=False,
        pairs=len(samples),photo_detected_tag_ids=photo_ids,baseline_true_mm=truth*1000,
        baseline_recovered_mm=result['baseline_m']*1000,rms_stereo_px=result['rms_stereo_px'],
        epipolar_mean_px=result['epipolar_mean_px'],id_rejections=rejected,depth_yaml_compatible=True),indent=2))
    print((out/'checks.json').read_text())


if __name__=='__main__':
    main()
