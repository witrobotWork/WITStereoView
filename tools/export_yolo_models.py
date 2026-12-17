"""Export official YOLO11 nano weights once; development-only PyTorch environment."""
from pathlib import Path
import os
import tempfile
import hashlib
import json
import shutil
import urllib.request
import os
root=Path(__file__).resolve().parents[1]
work=Path(os.environ.get("WIT_BUILD_ROOT", str(Path(tempfile.gettempdir())/"WITStereoView_workers")))/"models";work.mkdir(parents=True,exist_ok=True)
(work/'config').mkdir(exist_ok=True)
os.environ['YOLO_CONFIG_DIR']=str(work/'config')
os.environ['YOLO_AUTOINSTALL']='false'
from ultralytics import YOLO
import ultralytics
models={}
for name in ['yolo11n','yolo11n-pose']:
    source=f'https://github.com/ultralytics/assets/releases/download/v8.3.0/{name}.pt'
    weights=work/(name+'.pt')
    if not weights.exists():urllib.request.urlretrieve(source,weights)
    print('Exporting',name,flush=True)
    model=YOLO(str(weights))
    output=Path(model.export(format='onnx',imgsz=640,dynamic=True,simplify=False,opset=17,device='cpu',nms=False))
    target=root/'assets/models'/output.name;shutil.copy2(output,target)
    models[name]={'source':source,'weights_sha256':hashlib.sha256(weights.read_bytes()).hexdigest(),
        'onnx_sha256':hashlib.sha256(target.read_bytes()).hexdigest(),'dynamic':True,'opset':17,'nms':False}
license_source='https://raw.githubusercontent.com/ultralytics/ultralytics/main/LICENSE'
urllib.request.urlretrieve(license_source,root/'assets/models/YOLO-LICENSE.txt')
(root/'assets/models/YOLO_MODELS.json').write_text(json.dumps({'exporter_version':ultralytics.__version__,
    'model_license':'Ultralytics AGPL-3.0 / Enterprise','license_source':license_source,'models':models},indent=2)+'\n',encoding='utf-8')
