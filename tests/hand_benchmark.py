"""Offline roundtrip benchmark; fixed input, warmup discarded, no camera access."""
import argparse,json,statistics,struct,subprocess,time
from pathlib import Path
import cv2,numpy as np
p=argparse.ArgumentParser();p.add_argument('--worker',required=True);p.add_argument('--model',required=True);p.add_argument('--image',required=True);p.add_argument('--output',required=True);a=p.parse_args()
original=cv2.imdecode(np.frombuffer(Path(a.image).read_bytes(),np.uint8),1)
reports=[]
for edge,count in [(640,1),(480,1),(640,2),(480,2)]:
 h,w=original.shape[:2];image=cv2.resize(original,(round(w*edge/max(w,h)),round(h*edge/max(w,h))))
 rgb=cv2.cvtColor(image,cv2.COLOR_BGR2RGB)
 child=subprocess.Popen([str(Path(a.worker).resolve()),'--model',str(Path(a.model).resolve())],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
 start=time.perf_counter();assert json.loads(child.stdout.readline())['event']=='ready';cold=time.perf_counter()-start
 latency=[];infer=[];good=0
 for i in range(65):
  t=time.perf_counter();data=rgb.tobytes()*count;specs=[{'eye':eye,'width':rgb.shape[1],'height':rgb.shape[0]} for eye in (['left','right'] if count==2 else ['mono'])]
  header=json.dumps({'id':i,'timestamp_ms':i*100,'format':'rgb24','images':specs}).encode();child.stdin.write(struct.pack('<II',len(header),len(data))+header+data);child.stdin.flush();e=json.loads(child.stdout.readline());assert e['event']=='result',e
  good+=all(bool(eye['hands']) and eye['hands'][0]['gesture']=='Thumb_Up' for eye in e['eyes'])
  if i>=5:latency.append((time.perf_counter()-t)*1000);infer.append(e['inference_ms'])
 child.stdin.close();child.wait(timeout=20)
 r={'format':'rgb24','edge':edge,'eyes':count,'frames':len(latency),'cold_seconds':cold,'roundtrip_mean_ms':statistics.mean(latency),'roundtrip_p50_ms':statistics.median(latency),'roundtrip_p95_ms':sorted(latency)[int(len(latency)*.95)-1],'worker_mean_ms':statistics.mean(infer),'result_pairs_or_frames_per_second':1000/statistics.mean(latency),'correct_thumb_up_frames':good,'total_frames':65};reports.append(r);print(json.dumps(r),flush=True)
Path(a.output).write_text(json.dumps({'camera_tested':False,'description':'warm repeated official sample, no GUI/capture; stereo duplicates sample, not calibrated stereo','runs':reports},indent=2)+'\n',encoding='utf-8')
