"""Recenter 416px crops on distinct, fully contained automatic proxy targets."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path

import cv2
import numpy as np

from . import CLASSES
from .clicks import replay
from .evaluate import aligned, check_pair, verify_backend
from .geometry import center, fraction, iou, local_box, short
from .inference import Onnx
from .io_utils import digest, dump, read_image, rows, write_rows
from .metrics import click_outcome, proposals
from .predict import save
from .select import proxy
from .sensitivity import CONFIRM, FLOORS

SCOPE = "automatic unmasked proxy, one centered 128px click per distinct source box"
DEFAULT = (FLOORS[0], (CONFIRM[0],)*3)
SCENARIOS = [DEFAULT] + [(FLOORS[-1], (q,)*3) for q in CONFIRM]


def place(target, width, height):
    """Mirror detector_crop_roi. Rounding at negative values is immaterial after clamping."""
    x, y = center(target)
    if width < 416 or height < 416:
        raise ValueError("source too small")
    if not (64 <= x <= width-64 and 64 <= y <= height-64):
        return None
    left = min(max(0, math.floor(x-208+.5)), width-416)
    top = min(max(0, math.floor(y-208+.5)), height-416)
    roi = [left, top, left+416, top+416]
    return roi if fraction(target, roi) == 1 else None


def targets(records, counts):
    """One trial per frame, class and full box. The source may occur in many windows."""
    seen = set()
    for v in records:
        x, y, right, bottom = v["roi"]
        if right-x != 416 or bottom-y != 416:
            raise ValueError("expected a fixed proxy crop")
        for idx, (c, l, t, r, b) in enumerate(v["boxes"]):
            if not 32 <= short([l, t, r, b]) <= 160:
                continue
            if l <= 0 or t <= 0 or r >= 416 or b >= 416:
                counts["touches_proxy_boundary"] += 1
                continue
            box = (l+x, t+y, r+x, b+y)
            key = (v["source_image"], c, box)
            if key in seen:
                counts["duplicate"] += 1
                continue
            seen.add(key)
            yield v, idx, c, box


def prepare(dataset, plain, out, check_only=False):
    records, sha = proxy(dataset, plain)
    if not check_only:
        out.mkdir(parents=True, exist_ok=False)
        (out/"images").mkdir()
    images, trace, counts = [], [], Counter()
    # Group by file so one decode serves multiple target centers.
    records.sort(key=lambda v: v["source_image"])
    last = None
    for v, idx, c, box in targets(records, counts):
        path = v["source_image"]
        if last != path:
            image = read_image(path)
            height, width = image.shape[:2]
            source_sha = digest(path)
            last = path
        roi = place(box, width, height)
        if roi is None:
            counts["partial_click_or_target"] += 1
            continue
        name = f"click_{len(images):05d}"
        file = out/"images"/(name+".png")
        x, y, r, b = roi
        if check_only:
            if not np.array_equal(read_image(file), image[y:b, x:r]):
                raise ValueError(f"wrong centered input {name}")
        elif not cv2.imwrite(str(file), image[y:b, x:r], [cv2.IMWRITE_PNG_COMPRESSION, 1]):
            raise OSError(file)
        images.append(dict(id=name, image=str(file.relative_to(out)), image_sha256=digest(file)))
        trace.append(dict(id=name, proxy=v["id"], index=idx, source_image=path, source_sha256=source_sha,
                          group=v["group"], frame_size=[width, height], roi=roi,
                          boxes=[[c, *local_box(box, roi)]]))
        counts[CLASSES[c]] += 1
    if not all(counts[k] for k in CLASSES):
        raise ValueError("insufficient class coverage")
    if check_only:
        if list(rows(out/"recrop.jsonl")) != images or list(rows(out/"trace.jsonl")) != trace:
            raise ValueError("changed proxy, trace or centered images")
    else:
        write_rows(out/"recrop.jsonl", images)
        write_rows(out/"trace.jsonl", trace)
    result = dict(scope=SCOPE, proxy_sha256=sha, original_sha256=digest(dataset/"proxy.jsonl"),
                  input_sha256=digest(out/"recrop.jsonl"), trace_sha256=digest(out/"trace.jsonl"),
                  counts=dict(counts), samples=len(images), parents=len({v["group"] for v in trace}))
    if check_only:
        if verify(out, dataset) != result:
            raise ValueError("changed click manifest")
        return result
    dump(out/"identity.json", result)
    print(result, digest(out/"identity.json"))


def verify(root, dataset=None):
    info = json.loads((root/"identity.json").read_text())
    if (info["scope"] != SCOPE or digest(root/"recrop.jsonl") != info["input_sha256"]
            or digest(root/"trace.jsonl") != info["trace_sha256"]
            or info["samples"] != sum(info["counts"][key] for key in CLASSES)
            or (dataset and info["original_sha256"] != digest(dataset/"proxy.jsonl"))):
        raise ValueError("wrong centered click inputs")
    return info


def predict(a):
    identity = verify(a.root)
    engine = Onnx(a.model, 9 if a.legacy else 3, a.threads)
    a.out.mkdir(parents=True, exist_ok=False)
    outputs = []
    for item in rows(a.root/"recrop.jsonl"):
        path = a.root/item["image"]
        if digest(path) != item["image_sha256"]:
            raise ValueError("changed centered crop")
        outputs.append(dict(id=item["id"], image_sha256=item["image_sha256"],
                            raw=engine.predict(read_image(path))))
    save(a.out, outputs, "recrop", a.model, identity["input_sha256"], a.legacy, engine.side, "onnx")

def scenario(samples, legacy, floors, confirmation, binary):
    """Assess just the clicked object. Newly visible neighbors lack exhaustive GT."""
    classes = [Counter() for _ in CLASSES]
    errors = []
    for row in samples:
        target, = row["boxes"]
        c = target[0]
        candidates = proposals(row["raw"], legacy, floors)
        hit = any(p[0] == c and iou(target[1:], p[2:]) >= .50 for p in candidates)
        detail = {}
        outcome = click_outcome(target, candidates, confirmation, detail)
        classes[c]["targets"] += 1
        classes[c]["detected"] += int(hit)
        classes[c][outcome] += 1
        if outcome == "seed_wrong":
            errors.append(dict(id=row["id"], target=c, detected=hit, **detail))
    result = replay(samples, legacy, floors, confirmation, binary, recrop=True)
    if result["mismatches"] or result["clicks"] != len(samples):
        raise ValueError(f"C++ click mismatch {result['mismatches'][:2]}")
    return dict(floors=list(floors), confirm=list(confirmation), classes=list(map(dict, classes)),
                errors=errors, probe=result)


def check_trace(records, trace):
    if len(records) != len(trace):
        raise ValueError("incomplete click trace")
    seen = set()
    samples = []
    for row, ref in zip(records, trace):
        if row["id"] != ref["id"]:
            raise ValueError("wrong click order")
        c, l, t, r, b = ref["boxes"][0]
        x, y = ref["roi"][:2]
        full = (x+l, y+t, x+r, y+b)
        key = (ref["source_image"], c, full)
        if (c not in range(3) or not 32 <= short(full) <= 160 or key in seen
                or place(full, *ref["frame_size"]) != ref["roi"]):
            raise ValueError("wrong click geometry")
        samples.append(dict(**ref, raw=row["raw"]))
        seen.add(key)
    return samples


def score(root, output, binary, baseline=None, check_only=False):
    info = verify(root)
    records = list(rows(root/"recrop.jsonl"))
    predictions, meta = aligned(records, info["input_sha256"], output, "recrop")
    if len(predictions) != info["samples"] or meta["legacy"] == bool(baseline):
        raise ValueError("wrong centered proxy model or length")
    verify_backend(meta)
    samples = check_trace(predictions, list(rows(root/"trace.jsonl")))
    tests = [scenario(samples, meta["legacy"], *params, binary)
             for params in ([DEFAULT] if meta["legacy"] else SCENARIOS)]
    report = dict(scope=SCOPE, promotion=False, human_truth=False, identity=meta,
                  inputs=digest(root/"identity.json"), scenarios=tests)
    if baseline:
        old = json.loads(baseline.read_text())
        check_pair(old["identity"], meta)
        if old["scope"] != SCOPE or old["inputs"] != report["inputs"] or len(old["scenarios"]) != 1:
            raise ValueError("wrong centered comparison")
        ref = old["scenarios"][0]
        if (ref["probe"]["binary_sha256"] != digest(binary) or ref["probe"]["mismatches"]
                or ref["floors"] != list(DEFAULT[0]) or ref["confirm"] != list(DEFAULT[1])
                or digest(baseline.parent/"raw.jsonl") != old["identity"]["raw_sha256"]
                or digest(old["identity"]["model"]) != old["identity"]["model_sha256"]):
            raise ValueError("different baseline or click binary")
        report.update(baseline_sha256=digest(baseline))
        for test in tests:
            before = {v["id"] for v in ref["errors"]}
            after = {v["id"] for v in test["errors"]}
            test.update(new_errors=sorted(after-before), removed_errors=sorted(before-after))
    path = output/"clicks.json"
    if check_only:
        if json.loads(path.read_text()) != report:
            raise ValueError("changed centered click report")
        return report
    dump(path, report)
    print(path, digest(path), [(s["probe"]["python"].get("seed_correct", 0), len(s["errors"])) for s in tests])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    commands = p.add_subparsers(dest="command", required=True)
    prep = commands.add_parser("prepare")
    prep.add_argument("--dataset", type=Path, required=True)
    prep.add_argument("--plain", type=Path, required=True)
    prep.add_argument("--check-only", action="store_true")
    pred = commands.add_parser("predict")
    pred.add_argument("--model", type=Path, required=True)
    pred.add_argument("--legacy", action="store_true")
    pred.add_argument("--threads", type=int, default=2)
    compare = commands.add_parser("score")
    compare.add_argument("--binary", type=Path, required=True)
    compare.add_argument("--baseline", type=Path)
    compare.add_argument("--check-only", action="store_true")
    for sub in (prep, pred, compare):
        sub.add_argument("--out", type=Path, required=True)
        if sub != prep:
            sub.add_argument("--root", type=Path, required=True)
    args = p.parse_args()
    cv2.setNumThreads(1)
    if args.command == "prepare":
        prepare(args.dataset, args.plain, args.out, args.check_only)
    elif args.command == "predict":
        predict(args)
    else:
        score(args.root, args.out, args.binary, args.baseline, args.check_only)
