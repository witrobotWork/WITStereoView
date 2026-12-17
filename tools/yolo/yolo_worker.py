"""Offline YOLO11 ONNX detection/COCO pose over the bounded RGB protocol."""
import argparse
import ast
import json
import math
import struct
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def emit(event, **data):
    print(json.dumps(dict(event=event, **data), allow_nan=False), flush=True)


def read_exact(stream, size):
    data = bytearray()
    while len(data) < size:
        part = stream.read(size-len(data))
        if not part:
            if not data:
                return None
            raise EOFError("truncated request")
        data.extend(part)
    return bytes(data)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--model',required=True)
    parser.add_argument('--task',choices=['detect','pose'],required=True)
    args=parser.parse_args()
    import cv2
    import numpy as np
    import onnxruntime as ort
    cv2.setNumThreads(1)
    options=ort.SessionOptions()
    options.intra_op_num_threads=2
    options.inter_op_num_threads=1
    options.execution_mode=ort.ExecutionMode.ORT_SEQUENTIAL
    # Bytes avoid native path encoding issues on Chinese Windows paths.
    session=ort.InferenceSession(Path(args.model).read_bytes(),sess_options=options,providers=['CPUExecutionProvider'])
    names=ast.literal_eval(session.get_modelmeta().custom_metadata_map['names'])
    if not isinstance(names,dict) or len(names)!=(1 if args.task=='pose' else 80):
        raise ValueError('unexpected model class metadata')
    input_name=session.get_inputs()[0].name

    def infer(rgb, edge, confidence, iou_threshold):
        started=time.perf_counter()
        h,w=rgb.shape[:2]
        scale=min(edge/w,edge/h)
        nw,nh=round(w*scale),round(h*scale)
        left,top=(edge-nw)//2,(edge-nh)//2
        canvas=np.full((edge,edge,3),114,np.uint8)
        canvas[top:top+nh,left:left+nw]=cv2.resize(rgb,(nw,nh),interpolation=cv2.INTER_LINEAR)
        tensor=np.ascontiguousarray(canvas.transpose(2,0,1)[None],dtype=np.float32)/255.0
        output=session.run(None,{input_name:tensor})[0]
        expected=56 if args.task=='pose' else 84
        if output.ndim!=3 or output.shape[0]!=1 or output.shape[1]!=expected or not np.isfinite(output).all():
            raise ValueError('unexpected model output')
        rows=output[0].T
        classes=rows[:,4:4+len(names)].argmax(axis=1)
        scores=rows[np.arange(len(rows)),4+classes]
        valid=scores>=confidence
        rows,classes,scores=rows[valid],classes[valid],scores[valid]
        order=np.argsort(-scores)[:3000]
        rows,classes,scores=rows[order],classes[order],scores[order]
        boxes=np.empty((len(rows),4),np.float32)
        boxes[:,:2]=rows[:,:2]-rows[:,2:4]/2
        boxes[:,2:]=rows[:,:2]+rows[:,2:4]/2
        # Class-aware NMS, independently for each eye.
        keep=[]
        remaining=np.arange(len(rows))
        while len(remaining) and len(keep)<100:
            current=remaining[0];keep.append(int(current));rest=remaining[1:]
            tl=np.maximum(boxes[current,:2],boxes[rest,:2]);br=np.minimum(boxes[current,2:],boxes[rest,2:])
            wh=np.maximum(0,br-tl);intersection=wh[:,0]*wh[:,1]
            areas=np.maximum(0,boxes[:,2]-boxes[:,0])*np.maximum(0,boxes[:,3]-boxes[:,1])
            overlap=intersection/np.maximum(areas[current]+areas[rest]-intersection,1e-9)
            remaining=rest[(overlap<=iou_threshold)|(classes[rest]!=classes[current])]
        detections=[]
        for i in keep:
            box=boxes[i].copy()
            box[[0,2]]=(box[[0,2]]-left)/scale/w
            box[[1,3]]=(box[[1,3]]-top)/scale/h
            box=np.clip(box,0,1)
            if box[2]<=box[0] or box[3]<=box[1]:
                continue
            detection={'class_id':int(classes[i]),'label':str(names[int(classes[i])]),'score':float(scores[i]),'bbox':box.tolist()}
            if args.task=='pose':
                points=rows[i,5:].reshape(17,3).copy()
                points[:,0]=(points[:,0]-left)/scale/w
                points[:,1]=(points[:,1]-top)/scale/h
                points[:,:2]=np.clip(points[:,:2],0,1)
                points[:,2]=np.clip(points[:,2],0,1)
                detection['keypoints']=points.tolist()
            detections.append(detection)
        return {'detections':detections,'inference_ms':(time.perf_counter()-started)*1000}

    # Warm dynamic size before GUI starts submitting frames.
    infer(np.zeros((480,480,3),np.uint8),480,.35,.45)
    emit('ready',backend='ONNX Runtime CPU',version=ort.__version__,model=Path(args.model).name,task=args.task,protocol=2)
    with ThreadPoolExecutor(max_workers=2) as pool:
        while True:
            prefix=read_exact(sys.stdin.buffer,8)
            if prefix is None:
                break
            hs,size=struct.unpack('<II',prefix)
            if not 1<=hs<=16384 or not 1<=size<=4*1024*1024:
                raise ValueError('request exceeds limits')
            raw_header=read_exact(sys.stdin.buffer,hs);data=read_exact(sys.stdin.buffer,size)
            if raw_header is None or data is None:
                raise EOFError('missing request')
            request=json.loads(raw_header)
            try:
                started=time.perf_counter()
                if request.get('format')!='rgb24':
                    raise ValueError('expected rgb24')
                specs=request['images']
                if not isinstance(specs,list) or not 1<=len(specs)<=2:
                    raise ValueError('invalid eye count')
                edge=request.get('inference_size',480)
                confidence=float(request.get('confidence',.35));iou=float(request.get('iou',.45))
                if edge not in (480,640) or not math.isfinite(confidence) or not .05<=confidence<=.95 or not math.isfinite(iou) or not .05<=iou<=.95:
                    raise ValueError('invalid inference settings')
                inputs=[];offset=0;seen=set()
                for spec in specs:
                    eye=spec['eye'];w,h=spec['width'],spec['height']
                    if eye not in ('left','right','mono') or eye in seen:
                        raise ValueError('invalid eye identity')
                    seen.add(eye)
                    if type(w) is not int or type(h) is not int or not 1<=w<=640 or not 1<=h<=640 or offset+w*h*3>len(data):
                        raise ValueError('invalid RGB dimensions')
                    rgb=np.frombuffer(data,np.uint8,count=w*h*3,offset=offset).reshape(h,w,3)
                    inputs.append((eye,rgb));offset+=w*h*3
                if offset!=len(data) or (len(specs)==2 and seen!={'left','right'}):
                    raise ValueError('invalid RGB pair')
                futures=[(eye,pool.submit(infer,rgb,edge,confidence,iou)) for eye,rgb in inputs]
                eyes=[{'eye':eye,**f.result()} for eye,f in futures]
                emit('result',id=request['id'],task=args.task,model=Path(args.model).name,eyes=eyes,
                     inference_size=edge,confidence=confidence,inference_ms=(time.perf_counter()-started)*1000)
            except Exception as error:
                emit('request_error',id=request.get('id'),error=str(error))


if __name__=='__main__':
    try:
        main()
    except Exception as error:
        emit('error',error=str(error))
        sys.exit(1)
