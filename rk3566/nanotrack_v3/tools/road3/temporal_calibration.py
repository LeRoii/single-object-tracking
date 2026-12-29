"""Class-specific Road3 assist and search candidates. Offline only, no control."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path

import cv2
import numpy as np

from . import mot, vehicle
from .evaluate import aligned, paired, truth, verify_backend
from .geometry import center, iou, short
from .io_utils import digest, dump, rows
from .metrics import proposals
from .review import read_index

GRID = tuple(i/100 for i in range(25, 81, 5))
BASE = [.25]*3
TRUTH = "bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818"
MOT = "bb3dfae0f1f74f89d70e7da9f28a95784d6dd2e57f984990d144639c0cf9723b"
CARS = "03dfd2fa385e1b7dc88736aa43c5e2f8d08300b05227abeaf0ebf30683f0dcd4"


def nearby(dets, point, diagonal, search):
    """Position-first proxy only. No appearance, motion prediction or identity inference."""
    values = []
    for p in dets:
        box = p[2:]
        distance = math.dist(center(box), point)
        limit = diagonal if search else .65 * max(24., math.dist(box[:2], box[2:]))
        if distance <= limit:
            values.append((distance, -p[1], box))
    return sorted(values)[:3 if search else 1]


def counts(options, box):
    hit = any(iou(b, box) >= .5 for _, _, b in options)
    return (1, int(hit), len(options)-int(hit))


def calibration_grid(index, samples):
    """On-track and displaced probes. The image score split is always calibration."""
    result = defaultdict(lambda: np.zeros((2, 3, len(GRID), 3), dtype=np.int64))
    if len(index) != len(samples):
        raise ValueError("incomplete calibration")
    for item, sample in zip(index, samples):
        if item["id"] != sample["id"] or sample["split"] != "calibration":
            raise ValueError("wrong calibration order or split")
        if sample["ignore"]:
            raise ValueError("this protocol requires a calibration set with no ignored areas")
        stats = result[item["group"]]
        by_class = [[p for p in sample["raw"] if p[0] == c and p[1] >= GRID[0]] for c in range(3)]
        for c, *box in sample["boxes"]:
            if not 32 <= short(box) <= 160:
                continue
            diag = math.dist(box[:2], box[2:])
            x, y = center(box)
            for mode, offset in enumerate((.20, .60)):
                delta = offset * diag
                for dx, dy in [(delta, 0), (0, delta), (-delta, 0), (0, -delta)]:
                    point = x + dx, y + dy
                    for i, q in enumerate(GRID):
                        if mode == 0 and q > .50:
                            break
                        options = nearby((p for p in by_class[c] if p[1] >= q), point, diag, mode)
                        stats[mode, c, i] += counts(options, box)
    return result


def metrics(values, mode):
    trials, covered, wrong = map(int, values)
    beta2 = (.25 if mode else 1.)
    denom = beta2*trials + covered + wrong
    return dict(trials=trials, covered=covered, wrong_slots=wrong,
                recall=covered/trials if trials else None,
                f=(1+beta2)*covered/denom if denom else None)


def pick(train, minimum):
    """Maximize F1 / F0.5 under recall budgets relative to the legal minimum."""
    selected = [[], []]
    for mode in range(2):
        for c in range(3):
            floor = minimum[c] if mode == 0 else selected[0][c]
            grid = [q for q in GRID if q >= floor and (mode or q <= .50)]
            vals = {q: metrics(train[mode, c, GRID.index(q)], mode) for q in grid}
            ref = vals[floor]
            if not ref["covered"]:
                raise ValueError("no positive support in training fold")
            chosen = max((q for q, v in vals.items()
                          if v["recall"] >= ref["recall"] - (.03 if mode else .02)
                          and v["wrong_slots"] <= ref["wrong_slots"]),
                         key=lambda q: (vals[q]["f"], vals[q]["covered"], -q))
            selected[mode].append(chosen)
    return selected


def fit_groups(groups, minimum):
    if len(groups) < 2 or len(minimum) != 3 or any(q not in GRID or q > .50 for q in minimum):
        raise ValueError("need multiple parents and three legal grid floors")
    total = sum(groups.values())
    assist, recovery = pick(total, minimum)
    oof = np.zeros((2, 3, 3), dtype=np.int64)
    folds = {}
    for name, test in sorted(groups.items()):
        chosen = pick(total-test, minimum)
        folds[name] = dict(assist=chosen[0], recovery=chosen[1])
        for mode, scores in enumerate(chosen):
            for c, q in enumerate(scores):
                oof[mode, c] += test[mode, c, GRID.index(q)]
    scores = {}
    for m, role in enumerate(("assist", "recovery")):
        scores[role] = dict(
            held_out=[metrics(oof[m, c], m) for c in range(3)],
            grid={str(q): [metrics(total[m, c, i], m) for c in range(3)]
                  for i, q in enumerate(GRID) if m or q <= .50})
    return dict(minimum=minimum, assist=assist, recovery=recovery, folds=folds, scores=scores)


def fit(artifacts, tag, minimum):
    review = artifacts/"review-metrics-v3"
    root = review/"labels-v3"
    op_path = review/tag/"calibration.json"
    op = json.loads(op_path.read_text())
    records, sha, checksum = truth(root, "calibration")
    samples, meta = aligned(records, sha, artifacts/"rknn"/tag/"calibration", "calibration")
    manifest = verify_backend(meta)
    if (checksum != TRUTH or op["truth_sha256"] != checksum or op["split"] != "calibration"
            or op["candidate"]["identity"] != meta or not op["human_truth"]
            or meta["side"] != 640 or not manifest or not manifest["conversion"]["quantized"]):
        raise ValueError("wrong model or calibration identity")
    groups = calibration_grid(read_index(root, "calibration")[0], samples)
    result = fit_groups(groups, minimum)
    result.update(model=meta, truth_sha256=checksum, calibration_sha256=digest(op_path),
                  v3_assist=op["candidate"]["floors"], tag=tag, promotion=False,
                  scope="candidate availability under shifted calibration priors; no tracker")
    return result


def load_sequences(artifacts, video):
    """Require original truth and image identities, including the occlusion overlay."""
    root = artifacts/"vehicle-v1"
    if (digest(root/"identity.json") != CARS or digest(video/"1.mp4") != vehicle.VIDEO
            or digest(artifacts/"mot-v2/identity.json") != MOT):
        raise ValueError("incorrect sequence identity")
    info = vehicle.verify(root)
    ev = vehicle.evaluator()
    if digest(ev.FULL_OBJECT_OVERLAY_PATH) != vehicle.OVERLAY:
        raise ValueError("different occlusion overlay")
    capture = cv2.VideoCapture(str(video/"1.mp4"))
    try:
        if capture.get(cv2.CAP_PROP_FPS) != 30. or capture.get(cv2.CAP_PROP_FRAME_COUNT) != 271:
            raise ValueError("wrong time base")
    finally:
        capture.release()
    trace = list(rows(root/"trace.jsonl"))
    for name in vehicle.TARGETS:
        contract = ev.load_contract(video, name, vehicle.VERSION)
        expected = list(vehicle.trajectory(name, ev.load_truth(contract)))
        actual = [r for r in trace if r["target"] == name]
        if (contract["identity"]["hashes"] != info["targets"][name]
                or actual != json.loads(json.dumps(expected)) or len(actual) != 271):
            raise ValueError("original trajectory or label hashes changed")
    mi = mot.read_identity(artifacts/"mot-v2")
    if any(digest(path) != sha for path, sha in mi["sources"].items()):
        raise ValueError("MOT annotations changed")
    mtrace = list(rows(artifacts/"mot-v2/trace.jsonl"))
    if any(digest(p) != sha for p, sha in {(r["source_image"], r["source_sha256"]) for r in mtrace}):
        raise ValueError("MOT source images changed")
    result = {}
    for key, folder, identity, seq in (("vehicle", root, info, trace),
                                       ("mot", artifacts/"mot-v2", mi, mtrace)):
        images = list(rows(folder/(key+".jsonl")))
        if (len(images) != len(seq) or any(r["id"] != s["id"] or digest(folder/r["image"]) != r["image_sha256"]
                                          for r, s in zip(images, seq))):
            raise ValueError("changed crop or order")
        result[key] = (images, identity["input_sha256"], seq)
    return result


def frame_options(r, raw, floors, previous, search, legacy):
    x, y = r["roi"][:2]
    dets = ([c, conf, l+x, t+y, right+x, bottom+y]
            for c, conf, l, t, right, bottom in proposals(raw, legacy, floors) if c == 2)
    point = center(previous)
    return nearby(dets, point, math.dist(previous[:2], previous[2:]), search)


def score_track(rows_pred, assist, recovery, legacy=False):
    """Compare the same causal crop trace; no model is allowed to update its own track."""
    previous = None
    gap = set()
    states = defaultdict(Counter)
    support, returns = {}, []
    for frame, (r, raw) in enumerate(rows_pred):
        if frame != r["frame"]:
            raise ValueError("frame discontinuity")
        box = r["truth"]
        if frame == 0:
            if not box:
                raise ValueError("need a measured seed")
            previous = box
            continue
        search = frame_options(r, raw, recovery, previous, True, legacy)
        if box is None:
            state = r["state"]
            if state == "visible" and r.get("id") == "car_004_042":
                # The verified contract marks this frame observable=false with no bbox.
                state = "unlabeled"
            elif state not in ("full_occlusion", "out_of_view", "partial_occlusion"):
                raise ValueError("missing truth on visible frame")
            gap.add(state)
            states[state].update(frames=1, with_candidates=int(bool(search)), slots=len(search))
            continue
        if r["state"] != "visible":
            raise ValueError("IoU is only valid under full visibility")
        _, hit, wrong = counts(search, box)
        support[frame] = hit
        if "unlabeled" in gap:
            gap.clear()
        elif gap:
            returns.append(dict(frame=frame, gap=sorted(gap), first_hit=hit, wrong_slots=wrong))
            gap.clear()
        else:
            opts = frame_options(r, raw, assist, previous, False, legacy)
            _, good, bad = counts(opts, box)
            states["assist"].update(frames=1, hits=good, wrong=bad)
        previous = box
    for event in returns:
        # A three-frame stride at 30 fps reflects 100 ms. Last measured centers
        # are refreshed by the trace after reappearance, so this is an upper-bound proxy.
        f = event["frame"]
        values = [support.get(f+i) for i in (0, 3, 6)]
        event["support"] = values
        event["at_least_two"] = None if None in values else sum(values) >= 2
    return dict(states=dict(states), returns=returns)


def cars_score(trace, samples, assist, recovery, legacy):
    grouped = defaultdict(list)
    for r, pred in zip(trace, samples):
        grouped[r["target"]].append((r, pred["raw"]))
    targets = {name: score_track(grouped[name], assist, recovery, legacy) for name in vehicle.TARGETS}
    states = defaultdict(Counter)
    returns = defaultdict(Counter)
    for target in targets.values():
        for state, counts_ in target["states"].items():
            states[state].update(counts_)
        for event in target["returns"]:
            key = "occluded" if "full_occlusion" in event["gap"] else "partial_only"
            returns[key].update(events=1, first_hit=event["first_hit"], wrong_slots=event["wrong_slots"],
                                complete=int(event["at_least_two"] is not None),
                                at_least_two=int(event["at_least_two"] is True))
    return dict(states=dict(states), returns=dict(returns), targets=targets)


def mot_score(trace, samples, floors, legacy):
    """Availability only, including alternate instances. Never infer a recovery here."""
    stats = [Counter() for _ in range(3)]
    for start in range(0, len(trace), 3):
        c = trace[start]["target"]
        hits = []
        for r, pred in zip(trace[start:start+3], samples[start:start+3]):
            if r["partial"]:
                continue
            options = [p for p in proposals(pred["raw"], legacy, floors) if p[0] == c]
            ok = any(iou(p[2:], r["box"]) >= .5 for p in options)
            hits.append(int(ok))
            stats[c].update(visible=1, hits=int(ok), other_slots=len(options)-int(ok))
        if len(hits) == 3:
            stats[c].update(clear_tracks=1, at_least_two=int(sum(hits) >= 2))
    return stats


def validate(artifacts, sequences, fit_report):
    tag = fit_report["tag"]
    old = fit_report["v3_assist"]
    if set(fit_report["folds"]) & {r["group"] for r in sequences["mot"][2]}:
        raise ValueError("MOT parent overlaps calibration")
    output = dict(scope="fixed trace and triplet diagnostics, not tracker acceptance",
                  vehicle_identity=CARS, mot_identity=MOT, promotion=False)
    for key, (images, sha, trace) in sequences.items():
        reference = "legacy-vehicles" if key == "vehicle" else "legacy-mot-r1"
        folder = artifacts/"rknn"
        values = {}
        for name, path in (("int8", tag), ("fp16", tag.replace("-int8", "-fp16")),
                           ("legacy", reference)):
            samples, meta = aligned(images, sha, folder/path/key, key)
            verify_backend(meta)
            if name == "int8" and meta["model_sha256"] != fit_report["model"]["model_sha256"]:
                raise ValueError("calibration and sequence model differ")
            if meta["backend"] != "toolkit_in_memory" or meta["legacy"] != (name == "legacy"):
                raise ValueError("wrong backend or vocabulary")
            if key == "mot":
                list(mot.trials(trace, samples, meta["legacy"]))
            values[name] = (samples, meta)
        paired(values["int8"][1], values["fp16"][1])
        result = dict(identities={k: v[1] for k, v in values.items()})
        for label, backend, assist, recovery in (
                ("legacy", "legacy", BASE, BASE),
                ("v3", "int8", old, [max(.25, v) for v in old]),
                ("default", "int8", BASE, BASE),
                ("selected", "int8", fit_report["assist"], fit_report["recovery"]),
                ("floating", "fp16", fit_report["assist"], fit_report["recovery"])):
            samples, meta = values[backend]
            if key == "vehicle":
                result[label] = cars_score(trace, samples, assist, recovery, meta["legacy"])
            else:
                result[label] = {role: mot_score(trace, samples, floors, meta["legacy"])
                                 for role, floors in (("assist", assist), ("recovery", recovery))}
        output[key] = result
    return output


def save(path, result, check):
    if check:
        if json.loads(path.read_text()) != result:
            raise ValueError("changed report "+str(path))
    else:
        path.parent.mkdir(parents=True, exist_ok=True)
        dump(path, result)
    print(path, digest(path), flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--artifacts", type=Path, required=True)
    p.add_argument("--tag", required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--minimum", nargs=3, type=float, default=BASE)
    p.add_argument("--validate", type=Path, help="check fixed fit against occ_video_1 and isolated MOT")
    p.add_argument("--check-only", action="store_true")
    a = p.parse_args()
    report = fit(a.artifacts, a.tag, a.minimum)
    frozen_fit = a.out/"fit.json"
    save(frozen_fit, report, a.check_only or a.validate is not None)
    print(report["assist"], report["recovery"], flush=True)
    if a.validate:
        diagnostic = validate(a.artifacts, load_sequences(a.artifacts, a.validate), report)
        diagnostic["fit_sha256"] = digest(frozen_fit)
        save(a.out/"temporal.json", diagnostic, a.check_only)
