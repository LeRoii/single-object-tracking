"""Compare location and size on the same fully visible, jointly detected cars."""
import argparse
import json
import math
from pathlib import Path
from statistics import mean

from . import vehicle
from .evaluate import check_pair
from .geometry import center, iou, short
from .io_utils import digest, dump, rows


def closest(frame):
    """Choose by largest IoU for a diagnostic ceiling, never for tracker input."""
    truth = frame["truth"]
    if frame["state"] != "visible" or not truth or frame["best_iou"] < .5:
        raise ValueError("requires a fully visible matched car")
    box = max((p[1:] for p in frame["candidates"]), key=lambda b: iou(truth, b))
    overlap = iou(truth, box)
    if overlap != frame["best_iou"]:
        raise ValueError("inconsistent vehicle match")
    x, y = center(truth)
    cx, cy = center(box)
    w, h = truth[2]-truth[0], truth[3]-truth[1]
    a, b = box[2]-box[0], box[3]-box[1]
    return dict(iou=overlap, dx=cx-x, dy=cy-y, center_px=math.hypot(cx-x, cy-y),
                width_ratio=a/w, height_ratio=b/h, area_ratio=a*b/(w*h),
                iou_if_center_exact=iou(truth, (x-a/2, y-b/2, x+a/2, y+b/2)),
                iou_if_size_exact=iou(truth, (cx-w/2, cy-h/2, cx+w/2, cy+h/2)))


def paired(before, after):
    values = []
    lost, gained = [], []
    for a, b in zip(before, after, strict=True):
        if any(a[k] != b[k] for k in ("id", "state", "truth", "roi")):
            raise ValueError("unpaired car frames")
        if a["truth"] is None:
            continue
        old_hit, new_hit = (r["best_iou"] >= .5 for r in (a, b))
        if old_hit and new_hit:
            side = short(a["truth"])
            values.append((side, closest(a), closest(b)))
        elif old_hit != new_hit:
            (lost if old_hit else gained).append(a["id"])

    def stats(observations):
        if not observations:
            return {}
        stats = {k: mean(row[k] for row in observations) for k in observations[0]}
        stats["p95_center_px"] = sorted(v["center_px"] for v in observations)[math.ceil(.95*len(observations))-1]
        return stats

    def summary(group):
        return dict(n=len(group), legacy=stats([a for _, a, _ in group]),
                    candidate=stats([b for _, _, b in group]))
    return dict(lost=lost, gained=gained, common=summary(values),
                under32=summary([v for v in values if v[0] < 32]),
                priority=summary([v for v in values if 32 <= v[0] <= 160]))


def run(a):
    old, new = [vehicle.score(a.root, p, check_only=True) for p in (a.legacy, a.candidate)]
    check_pair(old["identity"], new["identity"])
    result = paired(rows(a.legacy/"detections.jsonl"), rows(a.candidate/"detections.jsonl"))
    if (not result["common"]["n"] or result["common"]["n"]+len(result["lost"]) != old["hits"]
            or result["common"]["n"]+len(result["gained"]) != new["hits"]):
        raise ValueError("missing paired hits")
    result.update(legacy_sha256=digest(a.legacy/"report.json"),
                  candidate_sha256=digest(a.candidate/"report.json"),
                  scope="best overlap on common visible hits only, not tracking or identity",
                  promotion=False)
    if a.check_only:
        if json.loads(a.out.read_text()) != result:
            raise ValueError("changed vehicle geometry report")
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        dump(a.out, result)
    print(a.out.name, digest(a.out), result["common"])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "legacy", "candidate", "out"):
        p.add_argument("--"+key, type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    run(p.parse_args())
