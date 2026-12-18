"""Detector-only regression on the ten verified occ_video_1 vehicle trajectories."""
import argparse
from collections import Counter
from importlib.util import module_from_spec, spec_from_file_location
import json
import math
from pathlib import Path
from statistics import mean

import cv2

from .benchmark import VIDEO
from .geometry import center, iou
from .inference import Onnx
from .io_utils import digest, dump, read_image, rows, write_rows
from .metrics import proposals
from .predict import save

TARGETS = tuple(f"car_{i:03d}" for i in range(1, 11))
VERSION = "full_object_estimates_v1"
OVERLAY = "f6532aecdbcf15ade8b0c3a7fb3a3f8f27b4c77802f0d35830b02bfa8b0b3211"
EVALUATOR = Path(__file__).resolve().parents[4]/"scripts/evaluate_occ_video_1.py"


def corners(box):
    x, y, w, h = box
    return [x, y, x+w, y+h]


def trajectory(target, records):
    """Use the preceding measured center, held during any gap. First frame seeds the trace."""
    last = None
    for i, item in enumerate(records):
        if item["frame_id"] != i:
            raise ValueError("missing or duplicate frame")
        state = item["status"]
        measured = (state == "visible" and item["observable"] and item["bbox"]
                    and not item["estimated"])
        box = corners(item["bbox"]) if measured else None
        if last is None:
            if box is None:
                raise ValueError("first frame requires a measured box")
            last = center(box)
        x, y = [max(0, min(limit-416, math.floor(v-208+.5))) for limit, v in zip((1920, 1080), last)]
        partial = item.get("visible_bbox")
        if state == "partial_occlusion" and item["observable"] and not item["estimated"]:
            partial = item["bbox"]
        if state == "visible" and item.get("estimated_full"):
            state = "partial_occlusion"
        yield dict(id=f"{target}_{i:03d}", target=target, frame=i, roi=[x, y, 416, 416],
                   state=state, truth=box,
                   partial_center=center(corners(partial)) if partial else None,
                   estimate_center=center(corners(item["bbox"])) if item["estimated"] and item["bbox"] else None)
        if measured:
            last = center(box)


def evaluator():
    spec = spec_from_file_location("vehicle_truth", EVALUATOR)
    ev = module_from_spec(spec)
    spec.loader.exec_module(ev)
    return ev


def prepare(root, out):
    ev = evaluator()
    if digest(root/"1.mp4") != VIDEO or digest(ev.FULL_OBJECT_OVERLAY_PATH) != OVERLAY:
        raise ValueError("wrong occ_video_1 video or truth version")
    traces, identities = {}, {}
    for name in TARGETS:
        contract = ev.load_contract(root, name, VERSION)
        identities[name] = contract["identity"]["hashes"]
        traces[name] = list(trajectory(name, ev.load_truth(contract)))
        if len(traces[name]) != 271:
            raise ValueError("unexpected frame count")
    out.mkdir(parents=True, exist_ok=False)
    (out/"images").mkdir()
    capture = cv2.VideoCapture(str(root/"1.mp4"))
    records, images = [], []
    try:
        for i in range(271):
            ok, frame = capture.read()
            if not ok or frame.shape != (1080, 1920, 3):
                raise ValueError("invalid video frame")
            for name in TARGETS:
                record = traces[name][i]
                x, y, w, h = record["roi"]
                path = out/"images"/(record["id"]+".png")
                if not cv2.imwrite(str(path), frame[y:y+h, x:x+w], [cv2.IMWRITE_PNG_COMPRESSION, 1]):
                    raise OSError(path)
                # Keep annotations out of the inputs used by inference.
                images.append(dict(id=record["id"], image=str(path.relative_to(out)),
                                   image_sha256=digest(path)))
                records.append(record)
        if capture.read()[0]:
            raise ValueError("video longer than trace")
    finally:
        capture.release()
    write_rows(out/"vehicle.jsonl", images)
    write_rows(out/"trace.jsonl", records)
    report = dict(evaluator_sha256=digest(EVALUATOR), video=VIDEO, overlay=OVERLAY,
                  truth_version=VERSION, targets=identities, opencv=cv2.__version__,
                  frames=len(images), observable=sum(r["truth"] is not None for r in records),
                  input_sha256=digest(out/"vehicle.jsonl"), trace_sha256=digest(out/"trace.jsonl"))
    dump(out/"identity.json", report)
    print(report["frames"], report["observable"], digest(out/"identity.json"))


def verify(root):
    report = json.loads((root/"identity.json").read_text())
    if (report["video"] != VIDEO or report["truth_version"] != VERSION or report["overlay"] != OVERLAY
            or report["evaluator_sha256"] != digest(EVALUATOR)
            or report["input_sha256"] != digest(root/"vehicle.jsonl")
            or report["trace_sha256"] != digest(root/"trace.jsonl")
            or report["frames"] != 271*len(TARGETS)):
        raise ValueError("vehicle trace identity mismatch")
    return report


def frame_result(record, raw, is_old):
    x, y = record["roi"][:2]
    pred = proposals(raw, is_old, [.25]*3)
    boxes = [[p[1], p[2]+x, p[3]+y, p[4]+x, p[5]+y] for p in pred if p[0] == 2]
    result = dict(**record, candidates=boxes)
    if record["truth"] is not None:
        if record["state"] != "visible":
            raise ValueError("IoU requires a fully visible vehicle")
        overlaps = [iou(record["truth"], box[1:]) for box in boxes]
        result.update(best_iou=max(overlaps, default=0.), first_iou=overlaps[0] if overlaps else 0.,
                      eligible=sum(v >= .50 for v in overlaps))
    elif boxes:
        # Diagnostic distances only. The top-scoring vehicle may be a distractor.
        for field in ("partial_center", "estimate_center"):
            if record[field] is not None:
                result[field+"_top_px"] = math.dist(record[field], center(boxes[0][1:]))
    return result


def summarize(frames):
    visible = [r for r in frames if r["truth"] is not None]
    if not visible:
        raise ValueError("no measured vehicle boxes")
    returns = []
    gap, event = set(), None
    for r in frames:
        if r["truth"] is None:
            gap.add(r["state"])
            event = None
            continue
        if gap:
            event = dict(gap=sorted(gap), visible=r["frame"], first_hit=None, delay=None)
            returns.append(event)
            gap.clear()
        if event is not None and r["best_iou"] >= .50:
            event.update(first_hit=r["frame"], delay=r["frame"]-event["visible"])
            event = None
    hits = [r for r in visible if r["best_iou"] >= .50]
    return dict(frames=len(frames), states=dict(Counter(r["state"] for r in frames)),
                measured=len(visible), hits=len(hits), recall=len(hits)/len(visible),
                mean_best_iou=mean(r["best_iou"] for r in visible),
                top_score_hits=sum(r["first_iou"] >= .50 for r in visible),
                multi_hit=sum(r["eligible"] > 1 for r in visible),
                missed_frames=[r["frame"] for r in visible if r["best_iou"] < .50],
                returns=returns)


def score(root, output, check_only=False):
    from .evaluate import aligned
    identity = verify(root)
    records = list(rows(root/"vehicle.jsonl"))
    predictions, meta = aligned(records, identity["input_sha256"], output, "vehicle")
    trace = list(rows(root/"trace.jsonl"))
    if not len(trace) == len(predictions) == identity["frames"]:
        raise ValueError("incomplete trajectory")
    frames = []
    for r, prediction in zip(trace, predictions):
        if r["id"] != prediction["id"]:
            raise ValueError("detector input order changed")
        frames.append(frame_result(r, prediction["raw"], meta["legacy"]))
    targets = {name: summarize([r for r in frames if r["target"] == name]) for name in TARGETS}
    if check_only:
        if list(rows(output/"detections.jsonl")) != frames:
            raise ValueError("changed per-frame vehicle results")
    else:
        write_rows(output/"detections.jsonl", frames)
    measured = sum(t["measured"] for t in targets.values())
    hits = sum(t["hits"] for t in targets.values())
    returns = [r for t in targets.values() for r in t["returns"]]
    report = dict(trace=digest(root/"identity.json"), identity=meta, targets=targets,
                  measured=measured, hits=hits, recall=hits/measured,
                  mean_best_iou=mean(r["best_iou"] for r in frames if "best_iou" in r),
                  top_score_hits=sum(t["top_score_hits"] for t in targets.values()),
                  returns=len(returns), immediate=sum(r["delay"] == 0 for r in returns),
                  detections_sha256=digest(output/"detections.jsonl"),
                  scope="vehicle detector, held previous measured ROI, no tracking, identity or FP gate")
    if check_only:
        if json.loads((output/"report.json").read_text()) != report:
            raise ValueError("changed vehicle report")
        return report
    dump(output/"report.json", report)
    print("vehicle", hits, measured, report["top_score_hits"], report["immediate"], len(returns),
          digest(output/"report.json"))


def predict(a):
    info = verify(a.root)
    engine = Onnx(a.model, 9 if a.legacy else 3, a.threads)
    a.out.mkdir(parents=True, exist_ok=False)
    outputs = []
    for item in rows(a.root/"vehicle.jsonl"):
        path = a.root/item["image"]
        if digest(path) != item["image_sha256"]:
            raise ValueError("changed vehicle crop")
        outputs.append(dict(id=item["id"], image_sha256=item["image_sha256"],
                            raw=engine.predict(read_image(path))))
    save(a.out, outputs, "vehicle", a.model, info["input_sha256"], a.legacy, engine.side, "onnx")
    score(a.root, a.out)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--model", type=Path)
    p.add_argument("--legacy", action="store_true")
    p.add_argument("--threads", type=int, default=2)
    a = p.parse_args()
    cv2.setNumThreads(1)
    if a.model:
        predict(a)
    else:
        prepare(a.root, a.out)
