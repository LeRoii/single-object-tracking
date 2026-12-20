"""Compare paired V8.3/V8.4 seq1 replays with a fixed full-frame detector size proxy.

Use --extract to regenerate the proxy independently, or --run and --reference
to score device traces. Neither operation measures target identity or servo motion.
"""
import argparse
from collections import Counter
import csv
import hashlib
import json
import math
from pathlib import Path
import sys

import cv2

from . import inference, vehicle_seq1_window as win, vehicle_seq_eval as seq
from .geometry import area, intersect
from .io_utils import digest, dump
from .vehicle import corners


PROFILES = ("v83", "v84")
SPEC = seq.SEQUENCES[1]
WINDOWS = ((1, SPEC.frames-1), (760, 940), (809, 917), (806, 834), (835, 839),
           (1435, 1475), (2790, 2876))
NETWORK = "62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac"
ARCHIVE = "b59153a6a7e0de412121ad4cc7ee1ac386e6f7a40ecf8f93805e797e44ecb2d9"
# Pin the full candidate lists too. Absolute input paths and tool versions may
# differ on regeneration, but never silently change the comparison population.
ROWS = "ff12058ae43ec515234c9363b726bde092da61740ba64d5a39da7b8541405bf7"
SCHEMA = "seq1-640-full-proxy-v1"
RULES = ("One post-NMS vehicle (score >= 0.30) covering independent NanoTrack center; "
         "score >= 0.75, >1 px from boundaries, center distance <= 0.35 times detection "
         "diagonal. xywh in original 1280x720. Vehicles as [score,x1,y1,x2,y2]. "
         "No tracker under test used. Not ground truth.")


def select(vehicles, center):
    hits = [v for v in vehicles if v[1] <= center[0] <= v[3] and v[2] <= center[1] <= v[4]]
    if not hits:
        return "no_match", None
    if len(hits) != 1:
        return "ambiguous", None
    score, x, y, r, b = hits[0]
    if score < .75:
        return "low_confidence", None
    if min(x, y, SPEC.width-r, SPEC.height-b) <= 1:
        return "clipped", None
    box = [x, y, r-x, b-y]
    if math.dist(center, seq.center(box)) > .35*math.hypot(r-x, b-y):
        return "off_center", None
    return "eligible", box


def inputs(a):
    files = dict(video=seq.file_info(a.videos/"seq1.mov", SPEC.video),
                 centers=seq.file_info(a.artifacts/"seq1-nanotrackv3-20261211/bboxes.csv", win.PROXY),
                 network=seq.file_info(a.network, NETWORK),
                 infer=seq.file_info(Path(inference.__file__)))
    with open(files["centers"]["path"]) as stream:
        boxes = [tuple(map(float, row)) for row in csv.reader(stream)]
    if len(boxes) != SPEC.frames or boxes[0] != SPEC.seed:
        raise ValueError("different seq1 proxy count or seed")
    return files, [list(seq.center(b)) for b in boxes]


def extract(files, centers):
    import numpy as np
    import onnxruntime as ort

    cv2.setNumThreads(1)
    detector = inference.Onnx(files["network"]["path"], 3, threads=1)
    if detector.side != 640:
        raise ValueError("expected Road3 640")
    cap = cv2.VideoCapture(files["video"]["path"], cv2.CAP_FFMPEG, [cv2.CAP_PROP_N_THREADS, 1])
    rows = []
    try:
        for i, center in enumerate(centers):
            ok, frame = cap.read()
            if not ok or frame.shape != (SPEC.height, SPEC.width, 3):
                raise ValueError(f"unexpected seq1 frame {i}")
            vehicles = [v[1:] for v in detector.predict(frame) if v[0] == 2 and v[1] >= .30]
            status, box = select(vehicles, center)
            rows.append(dict(i=i, center=center, vehicles=vehicles, status=status, box=box))
        if cap.read()[0]:
            raise ValueError("unexpected trailing frames")
    finally:
        cap.release()
    return dict(schema=SCHEMA, inputs={k: [v["path"], v["sha256"]] for k, v in files.items()},
                source_sha256=digest(__file__), rules=RULES, rows=rows,
                tools=dict(python=sys.version, numpy=np.__version__, cv2=cv2.__version__, ort=ort.__version__))


def reference(path, files, centers):
    data = path.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    doc = json.loads(data)
    rows = doc["rows"]
    canonical = json.dumps(rows, sort_keys=True, allow_nan=False, separators=(",", ":")).encode()
    if (doc["schema"] != SCHEMA or doc["rules"] != RULES or len(rows) != len(centers)
            or {k: v[1] for k, v in doc["inputs"].items()} != {k: v["sha256"] for k, v in files.items()}
            or (sha != ARCHIVE and doc["source_sha256"] != digest(__file__))
            or hashlib.sha256(canonical).hexdigest() != ROWS):
        raise ValueError("changed seq1 reference or inputs")
    for i, (r, center) in enumerate(zip(rows, centers)):
        if (r["i"] != i or r["center"] != center
                or (r["status"], r["box"]) != select(r["vehicles"], center)):
            raise ValueError(f"inconsistent seq1 reference frame {i}")
    return rows, dict(path=str(path.resolve()), sha256=sha, rows_sha256=ROWS, rules=RULES,
                      source_sha256=doc["source_sha256"], tools=doc["tools"])


def device_boxes(log, samples):
    # paired_replays already verified observations, identities and rect0.
    # Reopen only for widths, heights and the floating-point display rectangle.
    data = Path(log["path"]).read_bytes()
    if hashlib.sha256(data).hexdigest() != log["sha256"]:
        raise ValueError("device log changed during analysis")
    lines = data.decode(errors="replace").splitlines()
    frames = seq.keyed(lines, "ASYNC_FRAME", "id")
    diag = seq.keyed(lines, "VEHICLE_DIAG", "id")
    boxes = {}
    for i, s in enumerate(samples[1:], 1):
        d = diag[i+1]
        if s.rect0 is None or s.host_available is None or not all("display_"+k in d for k in "xywh"):
            raise ValueError("expected a complete A8 display and rect0 trace")
        boxes[i] = dict(tracking=seq.box(frames[i+1]), display=seq.box(d, "display_"), rect0=s.rect0,
                        control=seq.box(d, "control_") if s.control is not None else None)
    return boxes


def metrics(box, ref):
    pred, expected = corners(box), corners(ref)
    overlap = area(intersect(pred, expected))
    p, r = box[2]*box[3], ref[2]*ref[3]
    if min(p, r) <= 0:
        raise ValueError("invalid box area")
    return dict(width_ratio=box[2]/ref[2], height_ratio=box[3]/ref[3], area_ratio=p/r,
                iou=overlap/(p+r-overlap), fill=overlap/p, coverage=overlap/r,
                edge_mae_px=sum(abs(x-y) for x, y in zip(pred, expected))/4,
                center_distance_px=math.dist(seq.center(box), seq.center(ref)))


def summarize(values):
    if not values:
        return dict(n=0)
    return dict(n=len(values), large=sum(v["area_ratio"] > 1.25 for v in values),
                small=sum(v["area_ratio"] < .8 for v in values),
                **{k: seq.stats((v[k] for v in values), 1) for k in values[0]})


def window(rows, samples, boxes, first, last):
    if not 1 <= first <= last < len(rows):
        raise ValueError("invalid seq1 extent interval")
    frames = range(first, last+1)
    ids = [i for i in frames if rows[i]["box"] is not None]
    host = [i for i in ids if all(s[i].host_available for s in samples.values())]
    accepted = [i for i in ids if all(s[i].accepted for s in samples.values())]
    runs = {}
    for name, trajectory in samples.items():
        def score(key, indices):
            return summarize([metrics(boxes[name][i][key], rows[i]["box"]) for i in indices
                              if boxes[name][i][key] is not None])
        runs[name] = dict(host_available=sum(trajectory[i].host_available for i in frames),
                          tracking=score("tracking", ids), control=score("control", ids),
                          tracking_accepted=score("tracking", accepted), tracking_host=score("tracking", host),
                          display_paired=score("display", ids), display_host=score("display", host),
                          rect0_host=score("rect0", host))
    counts = Counter(rows[i]["status"] for i in frames)
    return dict(frames=len(frames), eligible=len(ids), filter_counts=dict(counts),
                excluded={k: seq.spans(i for i in frames if rows[i]["status"] == k)
                          for k in counts if k != "eligible"},
                accepted_both=len(accepted), host_both=len(host), runs=runs)


def evaluate(a):
    files, centers = inputs(a)
    rows, proxy = reference(a.reference, files, centers)
    delay = a.delay_frame
    if delay is not None and not 1 <= delay < SPEC.frames-2:
        raise ValueError("invalid delay frame")
    samples, device = win.paired_replays(a.run, PROFILES, delay_id=None if delay is None else delay+1)
    boxes = {k: device_boxes(device["logs"][k]["stdout"], s) for k, s in samples.items()}
    return dict(
        promotion=False, inputs=files, proxy=proxy, device=device, source_sha256=digest(__file__),
        scope="Same-family FP32 full-frame proxy. No identity, ground truth, host consumption or servo claim.",
        rules=("Zero-based inclusive frames, excluding init. Tracking and display_paired include predictions. "
               "Control uses each run's valid frames. Suffixes _accepted and _host require both runs. "
               "host_available counts all frames in the interval, including missing references. "
               "rect0 is before host limiting. Ratios are output / proxy. Fill and coverage divide intersection "
               "by output and proxy area respectively. Edge MAE averages four sides in original pixels. "
               "Large and small count area ratios >1.25 and <0.80."),
        windows={f"{lo}-{hi}": window(rows, samples, boxes, lo, hi) for lo, hi in WINDOWS})


def run(a):
    if a.extract:
        report = extract(*inputs(a))
    else:
        report = evaluate(a)
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("changed seq1 extent report")
    else:
        dump(a.out, report)
    print(digest(a.out), a.out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("videos", "artifacts", "network", "out"):
        parser.add_argument("--"+key, type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--run", type=Path)
    mode.add_argument("--extract", action="store_true")
    parser.add_argument("--reference", type=Path)
    parser.add_argument("--delay-frame", type=int)
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    if args.extract and (args.reference or args.delay_frame is not None):
        parser.error("--extract cannot use device or reference arguments")
    if args.run and not args.reference:
        parser.error("--run requires --reference")
    run(args)
