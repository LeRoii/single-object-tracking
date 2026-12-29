"""Vehicle-only diagnostic on the contracted clip. No training or threshold tuning."""
import argparse
import csv
from pathlib import Path
import math

import cv2

from .geometry import iou
from .inference import Onnx
from .io_utils import digest, dump, write_rows
from .predict import legacy

PINNED = {
    "1.mp4": "eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d",
    "annotation_metadata.json": "5641650435a1980694f982cf1fa6715ba959b1515938cee383c8db8ec4aeb076",
    "annotation_status.csv": "e44fd23514d6871e72d628ad4843fc90bb4246f306322ee297c8a2aa75818036",
    "occlusion_events.json": "a43f016c96b34c8a0ec6125dcb944ba4fa07a79d99a46ce696bbb29841ded256",
    "labels.sha256": "9ec01854884126350f93e1af3a4aee002d38ce7c2d50c71c78de0f1a8dc0a648",
    "checksums.sha256": "872483add3bb9ae3ddc4172b689e224ccf3e65b51bd0ab07268ee02957c3254f",
}


def restore(cx, cy, width, height):
    return [1920*(cx-width/2), 1080*(cy-height/2), 1920*(cx+width/2), 1080*(cy+height/2)]


def trace(root):
    if any(digest(root/name) != sha for name, sha in PINNED.items()):
        raise ValueError("test data identity differs from occ_video_1")
    checks = {s.split()[1]: s.split()[0] for s in (root/"labels.sha256").read_text().splitlines()}
    states = list(csv.DictReader((root/"annotation_status.csv").read_text().splitlines()))
    if len(checks) != 271 or len(states) != 271:
        raise ValueError("expected 271 frames")
    last = None
    for i, state in enumerate(states):
        name = f"labels/frame_{i:06d}.txt"
        if int(state["frame_id"]) != i or digest(root/name) != checks[name]:
            raise ValueError("wrong annotation")
        category, cx, cy, w, h = map(float, (root/name).read_text().split())
        if category != 0 or (state["state"] == "visible") == (169 <= i <= 181):
            raise ValueError("unexpected canonical car_001 state")
        # Freeze the *input* center during the estimated interval. No
        # estimated rectangle contributes to either score or request centers.
        visible = state["state"] == "visible"
        if last is None:
            last = cx, cy
        x = min(max(0, math.floor(last[0]*1920-208+.5)), 1920-416)
        y = min(max(0, math.floor(last[1]*1080-208+.5)), 1080-416)
        yield dict(frame=i, roi=[x, y, 416, 416], state=state["state"],
                   truth=restore(cx, cy, w, h) if visible else None)
        if visible:
            last = cx, cy


def run(args):
    samples = list(trace(args.root))
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    inputs = out/"rois.txt"
    inputs.write_text("".join(f"{s['frame']} {' '.join(map(str, s['roi']))}\n" for s in samples))
    write_rows(out/"frames.jsonl", samples)
    result = dict(identities=PINNED, trace_sha256=digest(inputs), frames_sha256=digest(out/"frames.jsonl"),
                  scope="car_001 previous-visible-center ROI, no tracker, no background FP labels")
    if not args.model:
        dump(out/"report.json", result)
        return
    cv2.setNumThreads(1)
    engine = Onnx(args.model, 9 if args.legacy else 3, args.threads)
    capture = cv2.VideoCapture(str(args.root/"1.mp4"))
    values = []
    try:
        for item in samples:
            ok, frame = capture.read()
            if not ok or frame.shape != (1080, 1920, 3):
                raise ValueError("bad decoded input")
            x, y, w, h = item["roi"]
            raw = engine.predict(frame[y:y+h, x:x+w])
            pred = legacy(raw) if args.legacy else [p for p in raw if p[1] >= .25]
            boxes = [[p[1], p[2]+x, p[3]+y, p[4]+x, p[5]+y] for p in pred if p[0] == 2]
            score = None
            if item["truth"]:
                score = max((iou(b[1:], item["truth"]) for b in boxes), default=0.)
            values.append(dict(**item, detections=boxes, best_vehicle_iou=score))
        if capture.read()[0]:
            raise ValueError("unexpected extra video frames")
    finally:
        capture.release()
    write_rows(out/"detections.jsonl", values)
    valid = [v for v in values if v["truth"]]
    hits = [v for v in valid if v["best_vehicle_iou"] >= .5]
    result.update(model=str(args.model), model_sha256=digest(args.model), legacy=args.legacy,
                  detections_sha256=digest(out/"detections.jsonl"), observable=len(valid),
                  hits=len(hits), recall=len(hits)/len(valid), first_hit_after_181=next(
                     (v["frame"] for v in hits if v["frame"] > 181), None),
                  mean_best_iou=sum(v["best_vehicle_iou"] for v in valid)/len(valid))
    dump(out/"report.json", result)
    print({k: v for k, v in result.items() if k != "identities"})


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--model", type=Path)
    p.add_argument("--threads", type=int, default=2)
    p.add_argument("--legacy", action="store_true")
    run(p.parse_args())
