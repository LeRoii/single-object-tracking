"""Fit Road3 click confirmation on the reviewed calibration split only."""
import argparse
from collections import Counter, defaultdict
from itertools import product
import json
from pathlib import Path

import numpy as np

from .clicks import replay
from .dataset import verify_groups
from .evaluate import aligned, truth, verify_backend
from .geometry import center, fraction
from .io_utils import digest, dump
from .metrics import bucket, click_outcome, evaluate
from .review import read_index


GRID = (.50, .55, .60, .65, .70, .75, .80, .85, .90)
BASE = (.50,) * 3
# Retain at least these percentages of baseline correct adoptions on the fit rows.
PER_CLASS = 95
OVERALL = 97


def table(rows):
    """Correct and wrong counts by confirmation triple and clicked class."""
    counts = np.zeros((len(GRID),) * 3 + (3, 2), dtype=np.int64)
    for row in rows:
        strong = [d for d in row["raw"] if d[1] > .50]
        for t in row["boxes"]:
            if not 1 <= bucket(t[1:]) <= 3:
                continue
            x, y = center(t[1:])
            roi = (x-64, y-64, x+64, y+64)
            # As in metrics.tune_confirmation, broadcast over absent classes.
            # Retain every >.50 contender under the click, including losers.
            relevant = [p for p in strong if
                        (p[2]-1e-6 <= x <= p[4]+1e-6 and p[3]-1e-6 <= y <= p[5]+1e-6)
                        or fraction(roi, p[2:]) >= .50-1e-6]
            active = {d[0] for d in relevant}
            if not active:
                continue
            axes = [range(len(GRID)) if i in active else [None] for i in range(3)]
            for indices in product(*axes):
                levels = [GRID[i] if i is not None else .50 for i in indices]
                result = click_outcome(t, relevant, levels)
                if result in ("seed_correct", "seed_wrong"):
                    key = tuple(slice(None) if i is None else i for i in indices)
                    counts[key + (t[0], int(result == "seed_wrong"))] += 1
    return counts


def fit(counts):
    correct, wrong = counts[..., 0], counts[..., 1].sum(axis=-1)
    base = correct[0, 0, 0]
    if not base.all():
        raise ValueError("missing baseline correct seeds for a class")
    totals = correct.sum(axis=-1)
    feasible = ((correct * 100 >= PER_CLASS * base).all(axis=-1)
                & (totals * 100 >= OVERALL * base.sum()))
    # If tightening fails to reduce errors and costs good seeds, keep the default.
    best = min(zip(*np.nonzero(feasible)),
               key=lambda k: (wrong[k], -totals[k], sum(k), k))
    return [GRID[i] for i in best]


def grouped(rows, items):
    by_group = defaultdict(list)
    sources = defaultdict(list)
    if len(rows) != len(items):
        raise ValueError("different calibration lengths")
    for row, item in zip(rows, items):
        if (row["split"] != "calibration" or item["split"] != "calibration"
                or row["id"] != item["id"] or row["image_sha256"] != item["image_sha256"]
                or not item["group"]):
            raise ValueError("mismatched calibration groups")
        by_group[item["group"]].append(row)
        sources[item["group"]].append(item)
    verify_groups(sources)
    if len(by_group) < 2:
        raise ValueError("need independent calibration groups")
    return by_group


def score(rows, floors, level, binary, expected):
    stats = evaluate(rows, False, floors, level)
    outcomes = {key: n for key, n in stats["clicks128"].items() if key != "detector_miss"}
    actual = [[v.get("seed_correct", 0), v.get("seed_wrong", 0)] for v in stats["clicks_by_target"]]
    if expected is not None and actual != expected[tuple(GRID.index(q) for q in level)].tolist():
        raise ValueError("grid and full replay disagree")
    result = {k: stats[k] for k in ("clicks128", "clicks_by_target", "wrong_click_details")}
    result.update(confirm=list(level), clicks=sum(outcomes.values()), samples=len(rows))
    if outcomes:
        probe = replay(rows, False, floors, level, binary)
        if probe["mismatches"] or probe["python"] != outcomes:
            raise ValueError("C++ and Python click decisions disagree")
        result["cpp"] = probe["cpp"]
    return result


def aggregate(folds):
    out = dict(clicks=sum(v["clicks"] for v in folds), samples=sum(v["samples"] for v in folds))
    for k in ("clicks128", "wrong_click_details", "cpp"):
        out[k] = dict(sum((Counter(v.get(k, {})) for v in folds), Counter()))
    out["clicks_by_target"] = [
        dict(sum((Counter(v["clicks_by_target"][i]) for v in folds), Counter())) for i in range(3)]
    return out


def run(root, predictions, binary, out, v3=None, check_only=False):
    rows, idx, sha = truth(root, "calibration")
    items, checksum = read_index(root, "calibration")
    if checksum != idx:
        raise ValueError("calibration index changed")
    rows, meta = aligned(rows, idx, predictions, "calibration")
    if (meta["legacy"] or meta["backend"] != "toolkit_in_memory" or meta["side"] != 640
            or not verify_backend(meta)["conversion"]["quantized"]):
        raise ValueError("require a Road3 INT8 calibration cache")
    groups = grouped(rows, items)
    binary_sha = digest(binary)
    result = dict(scope="fixed 416 crops, 128 centered simulated clicks, no tracking",
                  split="calibration", truth_sha256=sha, identity=meta,
                  binary=str(binary), binary_sha256=binary_sha, cache=str(predictions),
                  grid=GRID, retain_pct=dict(per_class=PER_CLASS, overall=OVERALL))
    floors = [.25] * 3
    if v3:
        op = json.loads(v3.read_text())
        entry = op["candidate"]
        floors = entry["floors"]
        if (op["split"] != "calibration" or op["truth_sha256"] != sha
                or op["protocol"] != "road3_v2" or op["human_truth"] is not True
                or op["initialization"] != "unique_click_no_seed_iou_floor"
                or entry["identity"] != meta or len(floors) != 3
                or not all(.001 <= x <= .50 for x in floors)):
            raise ValueError("wrong v3 calibration reference")
        ref = score(rows, floors, entry["confirm"], binary, None)
        if any(ref[k] != entry[k] for k in ("clicks128", "clicks_by_target", "wrong_click_details")):
            raise ValueError("v3 click counts changed")
        result.update(v3=ref, v3_sha256=digest(v3))
    tables = {k: table(v) for k, v in groups.items()}
    total = sum(tables.values())
    result.update(floors=floors, baseline=score(rows, floors, BASE, binary, total),
                  fitted=score(rows, floors, fit(total), binary, total))
    folds = {}
    for k, held in groups.items():
        levels = fit(total - tables[k])
        folds[k] = score(held, floors, levels, binary, tables[k])
    pooled = aggregate(list(folds.values()))
    if (pooled["clicks"] != result["baseline"]["clicks"] or pooled["samples"] != len(rows)
            or digest(binary) != binary_sha):
        raise ValueError("incomplete folds or changed probe")
    result.update(held_out=pooled, by_held_out_group=folds)
    if check_only:
        if json.loads(out.read_text()) != json.loads(json.dumps(result)):
            raise ValueError("initialization report changed")
    else:
        out.parent.mkdir(parents=True, exist_ok=True)
        dump(out, result)
    print(out, digest(out), len(groups), result["fitted"]["confirm"])
    for name in ("baseline", "fitted", "held_out"):
        print(name, result[name]["clicks128"], result[name]["wrong_click_details"])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--check-only", action="store_true")
    for name in ("root", "predictions", "binary", "out", "v3"):
        p.add_argument("--" + name, type=Path, required=name != "v3")
    run(**vars(p.parse_args()))
