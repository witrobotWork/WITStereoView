"""Compare packaged ONNX preprocessing/decoding to official Ultralytics inference."""
import argparse,json,struct,subprocess,os
from pathlib import Path
Path('D:/Qt/workspaces/wit_yolo_models/config').mkdir(parents=True,exist_ok=True)
os.environ['YOLO_CONFIG_DIR']='D:/Qt/workspaces/wit_yolo_models/config'
os.environ['YOLO_AUTOINSTALL']='false'
import cv2,numpy as np
from ultralytics import YOLO
p=argparse.ArgumentParser();p.add_argument('--root',default='.');a=p.parse_args();root=Path(a.root).resolve()
image=cv2.imdecode(np.frombuffer((root/'validation/yolo_0130_20261210/bus.jpg').read_bytes(),np.uint8),1)
h,w=image.shape[:2];image=cv2.resize(image,(round(w*480/max(w,h)),round(h*480/max(w,h))));h,w=image.shape[:2]
rgb=cv2.cvtColor(image,cv2.COLOR_BGR2RGB)
results=[]
for task,name in [('detect','yolo11n'),('pose','yolo11n-pose')]:
 for edge in [480,640]:
  model=YOLO(str(root/'assets/models'/(name+'.onnx')),task=task)
  official=model.predict(image,imgsz=edge,rect=False,conf=.35,iou=.45,max_det=100,device='cpu',verbose=False)[0]
  header=json.dumps({'id':1,'format':'rgb24','timestamp_ms':1,'images':[{'eye':'mono','width':w,'height':h}],'inference_size':edge}).encode();raw=rgb.tobytes()
  process=subprocess.run([str(root/'dist/algorithms/yolo/yolo_worker.exe'),'--model',str(root/'assets/models'/(name+'.onnx')),'--task',task],input=struct.pack('<II',len(header),len(raw))+header+raw,capture_output=True,timeout=30)
  events=[json.loads(x) for x in process.stdout.decode().splitlines()];assert process.returncode==0,events
  actual=events[-1]['eyes'][0]['detections']
  assert len(actual)==len(official.boxes), (task,edge,len(actual),len(official.boxes))
  max_error=0.;max_keypoint_error=0.
  for i,d in enumerate(actual):
   match=np.where((official.boxes.cls.numpy()==d['class_id']) & (np.abs(official.boxes.conf.numpy()-d['score'])<.005))[0]
   assert len(match)>0,(task,d)
   distances=[np.max(np.abs(official.boxes.xyxyn.numpy()[j]-d['bbox'])) for j in match]
   j=match[np.argmin(distances)];error=min(distances);max_error=max(max_error,float(error));assert error<.005,(task,edge,error)
   if task=='pose':
    expected=np.concatenate([official.keypoints.xyn.numpy()[j],official.keypoints.conf.numpy()[j,:,None]],axis=1)
    # Ultralytics sets coordinates to zero for extremely uncertain points in older versions.
    confident=expected[:,2]>=.5
    error=np.max(np.abs(expected[confident]-np.array(d['keypoints'])[confident])) if confident.any() else 0.;max_keypoint_error=max(max_keypoint_error,float(error));assert error<.005,(task,edge,error)
  results.append({'task':task,'edge':edge,'detections':len(actual),'max_normalized_box_error':max_error,'max_visible_keypoint_error':max_keypoint_error})
  print(results[-1],flush=True)
(root/'validation/yolo_0130_20261210/official_comparison.json').write_text(json.dumps({'passed':True,'results':results},indent=2)+'\n',encoding='utf-8')
