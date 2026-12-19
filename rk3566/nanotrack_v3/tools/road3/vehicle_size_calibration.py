"""Calibrate on 300 RK3588 crops, or check one fixed scale on the cached V3 holdout."""
import argparse
import json
from pathlib import Path
from statistics import mean, median

from . import pod_calibration as pod
from .evaluate import aligned, verify_backend
from .geometry import area, center, iou, short
from .io_utils import digest, dump
from .metrics import click_outcome, proposals

REFERENCE = "b43a4f6ef716839d57e890a9cc4dc2dedf06b933d8991528d8643062f35cd5a7"
FROZEN_V3 = "ea3628ff2dcb74d555062b499c17a052f501b3d16cb9e21e6efaebd16f31b562"
GRID = (.90, .93, .95, .97, 1.)
SCALE = .95


def interior(b):
    return b[0] > 0 and b[1] > 0 and b[2] < 416 and b[3] < 416


def resize(box, truth, scale, guarded=True):
    if scale == 1 or guarded and (not interior(box) or scale * short(box) < 10):
        return box
    x, y = center(box)
    w, h = (box[2]-box[0])*scale/2, (box[3]-box[1])*scale/2
    cx, cy = center(truth)  # Fixed simulated click, also used by click_outcome.
    if guarded and not (x-w <= cx < x+w and y-h <= cy < y+h):
        return box
    return (x-w, y-h, x+w, y+h)


def adoptions(items, rows, legacy):
    result = {}
    for item, row in zip(items, rows, strict=True):
        if item["id"] != row["id"]:
            raise ValueError("misaligned reviewed labels")
        det = proposals(row["raw"], legacy, [.25]*3)
        for i, target in enumerate(row["boxes"]):
            if target[0] != 2:
                continue
            detail = {}
            status = click_outcome(target, det, pod.BASE, detail)
            if status in ("seed_correct", "seed_wrong") and detail["best"][0] == 2:
                result[item["id"], i] = item["group"], target[1:], detail["best"][2:]
    return result


def score(rows, scale=SCALE, guarded=True):
    before, after, ratios, adjusted = [], [], [], []
    for _, target, box in rows:
        new = resize(box, target, scale, guarded)
        before.append(iou(target, box))
        after.append(iou(target, new))
        ratios.append(area(box)/area(target))
        adjusted.append(area(new)/area(target))
    return dict(n=len(rows), mean_iou=mean(before), adjusted_iou=mean(after),
                median_ratio=median(ratios), adjusted_ratio=median(adjusted),
                original_correct=sum(v >= .5 for v in before),
                gained=sum(a < .5 <= b for a, b in zip(before, after)),
                lost=sum(a >= .5 > b for a, b in zip(before, after)),
                iou_decreased=sum(a-b > 1e-8 for a, b in zip(before, after)),
                unchanged=sum(abs(a-b) < 1e-8 for a, b in zip(ratios, adjusted)))


def leave_one_out(rows):
    groups = sorted({r[0] for r in rows})
    if len(groups) != 15:
        raise ValueError("unexpected number of vehicle parent groups")
    folds = {}
    for key in groups:
        train = [r for r in rows if r[0] != key]
        held = [r for r in rows if r[0] == key]
        scale = max(GRID, key=lambda f: (mean(iou(t, resize(b, t, f)) for _, t, b in train), f))
        folds[key] = dict(scale=scale, **score(held, scale))
    return folds


def calibrate(artifacts):
    review = artifacts/"review-metrics-v3/labels-v3"
    device = artifacts/"road3-v4/pod"
    payload = device/"payload"
    reference, log = device/"diagnostics.json", device/"calibration.log"
    if digest(reference) != REFERENCE:
        raise ValueError("expected the original V4 calibration evidence")
    ref = json.loads(reference.read_text())
    records, index, sha = pod.truth(review, "calibration")
    items, _ = pod.read_index(review, "calibration")
    pixels = pod.pixels(review, payload)
    if (index != ref["index"] or sha != ref["truth_sha256"] or digest(log) != ref["log_sha256"]
            or digest(payload/"probe") != ref["probe"] or {str(k): v for k, v in pixels.items()} != ref["input"]):
        raise ValueError("calibration input, probe or log changed")
    blocks = pod.chunks(log.read_text())
    models, ids, samples = {}, {}, {}
    for name in ("old", "fp8", "v8"):
        models[name], ids[name] = pod.manifests(payload, name)
        if ids[name] != ref["identity"][name]:
            raise ValueError("unexpected detector identity")
        rows = pod.read_predictions(blocks, name, ids[name], pixels, records)
        samples[name] = adoptions(items, rows, name == "old")
    pod.verify_pair(models["v8"], models["fp8"])
    common = sorted(set.intersection(*(set(v) for v in samples.values())))
    vehicle = list(samples["v8"].values())
    return dict(scope="Static V4 device predictions on 300 human-reviewed calibration crops only",
                promotion=False, reference=REFERENCE, log_sha256=ref["log_sha256"], probe=ref["probe"],
                index=index, truth_sha256=sha, identity=ids, scale=SCALE, grid=list(GRID),
                rules=dict(sample="centered 128 click, vehicle truth and vehicle adoption, including wrong seeds",
                           shift="preserve center, skip crop edge, adjusted short side <10 or click outside",
                           edge="416 crop edges are a conservative proxy and need not be full-frame edges",
                           folds="V8 INT8, maximize mean guarded IoU over other parents, ties favor larger scale",
                           common="same image and truth index adopted by all three, including mismatches",
                           unguarded="sensitivity only, applies scale without any size, edge or click checks"),
                all_adopted={k: score(list(v.values())) for k, v in samples.items()},
                common={k: score([v[i] for i in common]) for k, v in samples.items()},
                interior=score([r for r in vehicle if interior(r[2])]),
                unguarded=score(vehicle, guarded=False), folds=leave_one_out(vehicle))


def frozen_check(artifacts):
    """No new inference, candidate search, or use of holdout data for fitting."""
    tag = "yolov8n_refine_r1-640-int8"
    metrics = artifacts/"review-metrics-v3"
    review, reference = metrics/"labels-v3", metrics/tag/"frozen.json"
    cache = artifacts/"rknn"/tag/"frozen"
    if digest(reference) != FROZEN_V3 or SCALE != .95:
        raise ValueError("expected the original V3 cached evaluation and locked 0.95 scale")
    ref = json.loads(reference.read_text())
    records, index, sha = pod.truth(review, "frozen")
    items, _ = pod.read_index(review, "frozen")
    rows, meta = aligned(records, index, cache, "frozen")
    if sha != ref["truth_sha256"] or meta != ref["candidate"]["identity"]:
        raise ValueError("unexpected holdout model, truth or predictions")
    verify_backend(meta)
    vehicle = list(adoptions(items, rows, False).values())
    parents = sorted({r[0] for r in vehicle})
    return dict(scope="Archived V3 host Toolkit predictions for 600 reviewed frozen crops",
                promotion=False, reference=FROZEN_V3, truth_sha256=sha, identity=meta,
                scale=SCALE, rules=dict(
                    sample="centered 128 click, vehicle truth and vehicle adoption, including wrong seeds",
                    shift="preserve center, skip crop edge, adjusted short side <10 or click outside",
                    edge="416 crop edges are a conservative proxy and need not be full-frame edges",
                    selection="fixed 0.95 from calibration only, no new fit or tracking evaluation"),
                all_adopted={"v8": score(vehicle)},
                interior=score([r for r in vehicle if interior(r[2])]),
                groups={key: score([r for r in vehicle if r[0] == key]) for key in parents})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--frozen", action="store_true", help="only verify the fixed 0.95 scale on V3")
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    report = frozen_check(args.artifacts) if args.frozen else calibrate(args.artifacts)
    if args.check_only:
        if json.loads(args.out.read_text()) != report:
            raise ValueError("size calibration changed")
    else:
        dump(args.out, report)
    print(report["all_adopted"]["v8"], digest(args.out))
