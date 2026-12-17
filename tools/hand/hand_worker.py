"""Offline hand inference; one bounded JSON + RGB/JPEG request at a time.

No camera, serial, audio or network access. stdout is reserved for JSON events.
"""
import argparse
import json
import math
import os
import struct
import sys
import time
from pathlib import Path

os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "2")


def emit(event, **data):
    print(json.dumps({"event": event, **data}, ensure_ascii=True, allow_nan=False), flush=True)


def read_exact(stream, size):
    data = bytearray()
    while len(data) < size:
        part = stream.read(size - len(data))
        if not part:
            if not data:
                return None
            raise EOFError("truncated request")
        data.extend(part)
    return bytes(data)


def points(landmarks):
    result = [[float(p.x), float(p.y), float(p.z)] for p in landmarks]
    if len(result) != 21 or not all(math.isfinite(v) for p in result for v in p):
        raise ValueError("invalid landmarks")
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", required=True)
    args = parser.parse_args()
    import cv2
    import mediapipe as mp
    import numpy as np
    from mediapipe.tasks import python
    from mediapipe.tasks.python import vision

    options = vision.GestureRecognizerOptions(
        base_options=python.BaseOptions(model_asset_buffer=Path(args.model).read_bytes()),
        running_mode=vision.RunningMode.VIDEO,
        num_hands=2,
        min_hand_detection_confidence=0.5,
        min_hand_presence_confidence=0.5,
        min_tracking_confidence=0.5,
    )
    from concurrent.futures import ThreadPoolExecutor
    from contextlib import ExitStack
    previous_ms = [-1, -1]
    with ExitStack() as stack:
        tracker_lifetime = stack.enter_context(ExitStack())
        recognizers = [tracker_lifetime.enter_context(vision.GestureRecognizer.create_from_options(options)) for _ in range(2)]
        stream_generation = None
        pool = stack.enter_context(ThreadPoolExecutor(max_workers=2))

        def infer(index, rgb, timestamp):
            timestamp = max(previous_ms[index] + 1, timestamp)
            previous_ms[index] = timestamp
            started = time.perf_counter()
            image = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
            result = recognizers[index].recognize_for_video(image, timestamp)
            hands = []
            for i, landmarks in enumerate(result.hand_landmarks):
                handed = result.handedness[i][0] if result.handedness[i] else None
                gesture = result.gestures[i][0] if result.gestures[i] else None
                hands.append({
                    "landmarks": points(landmarks),
                    "world_landmarks": points(result.hand_world_landmarks[i]),
                    "handedness": handed.category_name if handed else "Unknown",
                    "handedness_score": float(handed.score) if handed else 0.0,
                    "gesture": gesture.category_name if gesture else "None",
                    "gesture_score": float(gesture.score) if gesture else 0.0,
                })
            return {"hands": hands, "inference_ms": (time.perf_counter()-started)*1000}

        emit("ready", backend="MediaPipe", version=mp.__version__, protocol=2, independent_eye_trackers=2)
        while True:
            prefix = read_exact(sys.stdin.buffer, 8)
            if prefix is None:
                break
            header_size, image_size = struct.unpack("<II", prefix)
            if not 1 <= header_size <= 16384 or not 1 <= image_size <= 4 * 1024 * 1024:
                raise ValueError("request exceeds limits")
            header = read_exact(sys.stdin.buffer, header_size)
            image_bytes = read_exact(sys.stdin.buffer, image_size)
            if header is None or image_bytes is None:
                raise EOFError("missing request")
            request = json.loads(header)
            try:
                started = time.perf_counter()
                inputs = []
                if request.get("format") == "rgb24":
                    specs = request["images"]
                    if not isinstance(specs, list) or not 1 <= len(specs) <= 2:
                        raise ValueError("invalid eye count")
                    offset = 0
                    seen = set()
                    for spec in specs:
                        eye = spec["eye"]
                        if eye not in ("left", "right", "mono") or eye in seen:
                            raise ValueError("invalid eye identity")
                        seen.add(eye)
                        w, h = spec["width"], spec["height"]
                        if type(w) is not int or type(h) is not int or not 1 <= w <= 640 or not 1 <= h <= 640:
                            raise ValueError("invalid RGB dimensions")
                        size = w*h*3
                        if offset+size > len(image_bytes):
                            raise ValueError("truncated RGB image")
                        rgb = np.frombuffer(image_bytes, np.uint8, count=size, offset=offset).reshape(h,w,3)
                        inputs.append((eye, np.ascontiguousarray(rgb)))
                        offset += size
                    if offset != len(image_bytes) or (len(specs)==2 and seen != {"left", "right"}):
                        raise ValueError("invalid RGB pair")
                else:
                    bgr = cv2.imdecode(np.frombuffer(image_bytes, dtype=np.uint8), cv2.IMREAD_COLOR)
                    if bgr is None or max(bgr.shape[:2]) > 1280:
                        raise ValueError("invalid JPEG")
                    inputs.append(("mono", cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)))
                generation = request.get("stream_generation")
                if generation != stream_generation:
                    if stream_generation is not None:
                        tracker_lifetime.close()
                        recognizers = [tracker_lifetime.enter_context(vision.GestureRecognizer.create_from_options(options)) for _ in range(2)]
                        previous_ms[:] = [-1, -1]
                    stream_generation = generation
                timestamp = int(request["timestamp_ms"])
                futures = [(eye, pool.submit(infer, 1 if eye=="right" else 0, rgb, timestamp)) for eye,rgb in inputs]
                eyes = [{"eye": eye, **future.result()} for eye,future in futures]
                emit("result", id=request["id"], eyes=eyes, hands=eyes[0]["hands"],
                     inference_ms=(time.perf_counter()-started)*1000)
            except Exception as error:
                emit("request_error", id=request.get("id"), error=str(error))


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        emit("error", error=str(error))
        sys.exit(1)
