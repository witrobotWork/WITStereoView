"""Real model regression: positive/blank stereo eyes, malformed RGB and recovery."""
import argparse,json,struct,subprocess,statistics
from pathlib import Path
import cv2,numpy as np
p=argparse.ArgumentParser();p.add_argument('--worker',required=True);p.add_argument('--model-dir',required=True);p.add_argument('--image',required=True);p.add_argument('--output',required=True);a=p.parse_args()
image=cv2.imdecode(np.frombuffer(Path(a.image).read_bytes(),np.uint8),1)
h,w=image.shape[:2];rgb=cv2.cvtColor(cv2.resize(image,(round(w*480/max(w,h)),round(h*480/max(w,h)))),cv2.COLOR_BGR2RGB)
blank=np.zeros_like(rgb)
def packet(index,frames,edge=480,specs=None,**settings):
 specs=specs or [{'eye':eye,'width':im.shape[1],'height':im.shape[0]} for eye,im in frames]
 header=json.dumps({'id':index,'timestamp_ms':index,'format':'rgb24','images':specs,'inference_size':edge,**settings}).encode()
 data=b''.join(im.tobytes() for _,im in frames)
 return struct.pack('<II',len(header),len(data))+header+data
summary={}
for task,model in [('detect','yolo11n.onnx'),('pose','yolo11n-pose.onnx')]:
 payload=(packet(1,[('left',rgb),('right',blank)])+packet(2,[('mono',rgb)],specs=[{'eye':'mono','width':0,'height':1}])+
  packet(3,[('left',blank),('right',rgb)])+packet(4,[('mono',rgb)],edge=640)+
  packet(5,[('mono',rgb)],confidence=float('nan'))+packet(6,[('mono',blank)]))
 payload+=b''.join(packet(100+i,[('left',rgb),('right',rgb)]) for i in range(25))
 process=subprocess.run([str(Path(a.worker).resolve()),'--model',str(Path(a.model_dir).resolve()/model),'--task',task],input=payload,capture_output=True,timeout=90)
 events=[json.loads(line) for line in process.stdout.decode().splitlines()]
 assert process.returncode==0,(events,process.stderr.decode(errors='replace'))
 assert events[0]['event']=='ready'
 r={e['id']:e for e in events if 'id' in e}
 assert r[1]['eyes'][0]['detections'] and not r[1]['eyes'][1]['detections'],r[1]
 assert r[2]['event']=='request_error' and r[5]['event']=='request_error'
 assert not r[3]['eyes'][0]['detections'] and r[3]['eyes'][1]['detections'],r[3]
 assert not r[6]['eyes'][0]['detections'],r[6]
 assert r[4]['eyes'][0]['detections'],r[4]
 if task=='detect':assert any(d['label']=='bus' for d in r[1]['eyes'][0]['detections'])
 for e in events:
  for eye in e.get('eyes',[]):
   for d in eye['detections']:
    assert 0<=d['score']<=1 and len(d['bbox'])==4 and all(0<=v<=1 for v in d['bbox'])
    if task=='pose':assert len(d['keypoints'])==17 and all(len(p)==3 and all(0<=v<=1 for v in p) for p in d['keypoints'])
 invalid=subprocess.run([str(Path(a.worker).resolve()),'--model',str(Path(a.model_dir).resolve()/model),'--task',task],input=struct.pack('<II',1000000,1),capture_output=True,timeout=30)
 assert invalid.returncode!=0 and json.loads(invalid.stdout.decode().splitlines()[-1])['event']=='error'
 times=[r[100+i]['inference_ms'] for i in range(5,25)]
 summary[task]={'passed':True,'empty_eye_independent':True,'invalid_request_recovered':True,'invalid_prefix_rejected':True,'640_input_tested':True,'positive_count':len(r[1]['eyes'][0]['detections']),'warm_stereo_worker_mean_ms':statistics.mean(times),'warm_stereo_worker_pairs_fps':1000/statistics.mean(times),'events':events}
 print(task,'PASS',summary[task]['positive_count'],'mean pair ms',statistics.mean(times),flush=True)
Path(a.output).write_text(json.dumps({'passed':True,'hardware_started':False,'checks':summary},indent=2)+'\n',encoding='utf-8')
