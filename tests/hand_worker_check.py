"""Run real-model positive, empty-image and damaged-input checks offline."""
import argparse
import json
import struct
import subprocess
from pathlib import Path
import cv2
import numpy as np

parser = argparse.ArgumentParser()
parser.add_argument("--worker", required=True)
parser.add_argument("--model", required=True)
parser.add_argument("--image", required=True)
parser.add_argument("--output", required=True)
args = parser.parse_args()


def packet(index, data):
    header = json.dumps({"id": index, "timestamp_ms": 100}).encode()
    return struct.pack("<II", len(header), len(data)) + header + data


def run(data):
    process = subprocess.run([args.worker, "--model", args.model], input=data,
                             capture_output=True, timeout=60)
    events = [json.loads(line) for line in process.stdout.decode().splitlines()]
    return process, events


image = cv2.imdecode(np.frombuffer(Path(args.image).read_bytes(), np.uint8), cv2.IMREAD_COLOR)
h, w = image.shape[:2]
scale = min(640 / w, 640 / h)
positive = cv2.imencode(".jpg", cv2.resize(image, (round(w * scale), round(h * scale))))[1].tobytes()
empty = cv2.imencode(".jpg", np.zeros((360, 640, 3), np.uint8))[1].tobytes()
process, events = run(packet(1, positive) + packet(2, b"invalid JPEG") + packet(3, empty) + packet(4, positive))
assert process.returncode == 0, process.stderr.decode(errors="replace")
assert events[0]["event"] == "ready"
results = {e["id"]: e for e in events if "id" in e}
assert results[1]["event"] == "result" and results[1]["hands"]
assert all(len(h["landmarks"]) == 21 and len(h["world_landmarks"]) == 21 for h in results[1]["hands"])
assert results[1]["hands"][0]["gesture"] == "Thumb_Up", results[1]
assert results[2]["event"] == "request_error"
assert results[3]["hands"] == [], results[3]
assert results[4]["hands"], "worker must recover from damaged image"
invalid, invalid_events = run(struct.pack("<II", 1000000, 1))
assert invalid.returncode != 0 and invalid_events[-1]["event"] == "error"
# RGB path: both independent eye trackers, empty right eye, malformed dimensions, recovery.
rgb=cv2.cvtColor(cv2.resize(image,(320,340)),cv2.COLOR_BGR2RGB)
blank=np.zeros_like(rgb)
def raw(index, frames, specs=None):
    specs=specs or [{"eye":eye,"width":frame.shape[1],"height":frame.shape[0]} for eye,frame in frames]
    header=json.dumps({"id":index,"timestamp_ms":100,"format":"rgb24","images":specs}).encode()
    data=b"".join(frame.tobytes() for _,frame in frames)
    return struct.pack("<II",len(header),len(data))+header+data
stereo, stereo_events=run(raw(10,[("left",rgb),("right",blank)])+
    raw(11,[("left",rgb)], [{"eye":"left","width":99999,"height":1}])+
    raw(12,[("left",blank),("right",rgb)]))
assert stereo.returncode==0, stereo.stderr.decode(errors="replace")
sr={e["id"]:e for e in stereo_events if "id" in e}
assert sr[10]["eyes"][0]["hands"] and not sr[10]["eyes"][1]["hands"], sr[10]
assert sr[11]["event"]=="request_error"
assert not sr[12]["eyes"][0]["hands"] and sr[12]["eyes"][1]["hands"], sr[12]
summary = {
    "passed": True, "stereo_rgb_independent_results": True, "rgb_dimension_error_recovered": True, "stereo_events":stereo_events, "packaged_worker": args.worker, "positive_gesture": results[1]["hands"][0]["gesture"],
    "landmarks_per_hand": 21, "empty_image_has_no_hands": True,
    "damaged_image_recovered": True, "repeated_timestamps_handled": True,
    "oversized_request_rejected": True, "hardware_started": False, "events": events,
}
Path(args.output).write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
print("PASS: packaged real model, Thumb_Up / 21 points, no-hand image, damaged input recovery, monotonic timestamps, request limits")
