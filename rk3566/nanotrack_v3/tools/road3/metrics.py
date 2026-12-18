"""Training-time measurements. Predictions are [class, score, x1, y1, x2, y2]."""
from collections import Counter
from math import hypot
import numpy as np

from . import CLASSES
from .geometry import area, center, fraction, iou, short
from .predict import legacy

SCALES = ("under32", "32_63", "64_95", "96_160", "over160")
BINS = np.arange(10)*.05+.5


def bucket(b):
    side = short(b)
    return 0 if side < 32 else 1 if side < 64 else 2 if side < 96 else 3 if side <= 160 else 4


def proposals(raw, is_old, floors):
    if is_old:
        return legacy(raw, floors)
    return [d for d in raw if d[1] >= floors[d[0]]]


def greedy(targets, predictions, same_class=True, minimum=.5):
    """Score-ordered one-to-one matching. Return (prediction, truth index or -1)."""
    used = set()
    for p in sorted(predictions, key=lambda v: -v[1]):
        candidates = ((iou(t[1:], p[2:]), -j) for j, t in enumerate(targets)
                      if j not in used and (not same_class or t[0] == p[0]))
        best, neg_idx = max(candidates, default=(0., 0))
        if best >= minimum:
            used.add(-neg_idx)
            yield p, -neg_idx
        else:
            yield p, -1


def eligible(preds, truth, ignored):
    # A true object in front of an ignored area remains matchable.
    return [p for p in preds if not any(fraction(p[2:], b) >= .5 for b in ignored)
            or any(iou(p[2:], t[1:]) >= .5 for t in truth)]


def equal_iou_matrix(truth, predictions):
    boxes = np.array([p[2:] for p in predictions], dtype=float).reshape(-1, 4)
    targets = np.array([t[1:] for t in truth], dtype=float).reshape(-1, 4)
    a = boxes[:, None, :]
    b = targets[None, :, :]
    size = np.maximum(0, np.minimum(a[:, :, 2:], b[:, :, 2:])-np.maximum(a[:, :, :2], b[:, :, :2]))
    intersection = np.prod(size, axis=2)
    total = (np.prod(a[:, :, 2:]-a[:, :, :2], axis=2)
             + np.prod(b[:, :, 2:]-b[:, :, :2], axis=2)-intersection)
    return intersection/np.maximum(total, 1.e-12)


def ap_summary(samples, is_old):
    counts = Counter()
    output = [[], [], []]
    for row in samples:
        truth = row["boxes"]
        counts.update(t[0] for t in truth)
        # Merge *once* at the same raw floor for the legacy AP curve.
        preds = eligible(proposals(row["raw"], is_old, [.001]*3), truth, row["ignore"])
        for c in range(3):
            ref = [t for t in truth if t[0] == c]
            det = sorted([p for p in preds if p[0] == c], key=lambda p: -p[1])
            matrix = equal_iou_matrix(ref, det)
            hit = np.zeros((len(det), 10), dtype=bool)
            if len(ref):
                for k, threshold in enumerate(BINS):
                    used = np.zeros(len(ref), dtype=bool)
                    for j in np.where(matrix.max(axis=1, initial=0) >= threshold)[0]:
                        scores = np.where(used, -1., matrix[j])
                        idx = int(scores.argmax())
                        if scores[idx] >= threshold:
                            hit[j, k] = True
                            used[idx] = True
            output[c].extend((p[1], match) for p, match in zip(det, hit))
    aps = np.zeros((3, 10))
    for c in range(3):
        if counts[c] == 0:
            raise ValueError(f"no positives for {CLASSES[c]}")
        if not output[c]:
            continue
        output[c].sort(key=lambda s: -s[0])
        tp = np.cumsum([v for _, v in output[c]], axis=0)
        precision = tp/np.arange(1, len(tp)+1)[:, None]
        recall = tp/counts[c]
        for k in range(10):
            envelope = np.maximum.accumulate(precision[::-1, k])[::-1]
            indices = np.searchsorted(recall[:, k], np.linspace(0, 1, 101), side="left")
            aps[c, k] = np.r_[envelope, 0][indices].mean()
    return dict(mAP50=float(aps[:, 0].mean()), mAP50_95=float(aps.mean()),
                AP50=aps[:, 0].tolist(), AP50_95=aps.mean(axis=1).tolist())


def click_outcome(target, candidates, confirm):
    """Counterfactual 128px centered seed, never actual board recovery evidence."""
    cx, cy = center(target[1:])
    roi = (cx-64, cy-64, cx+64, cy+64)
    winners = {}
    instances = 0
    for p in candidates:
        c, conf = p[:2]
        if conf <= confirm[c]:
            continue
        b = p[2:]
        inside = b[0] <= cx < b[2] and b[1] <= cy < b[3]
        if inside and conf > .5:
            instances += 1
        x, y = center(b)
        ratio = hypot(cx-x, cy-y)/hypot(b[2]-b[0], b[3]-b[1])
        coverage = fraction(roi, b)
        if not (inside and ratio <= .60 or coverage >= .50):
            continue
        score = .55*coverage + .20*max(0., 1.-ratio/.60) + .10*iou(roi, b) + .15*conf
        key = score, conf, area(b)
        if c not in winners or key > winners[c][0]:
            winners[c] = key, p, inside
    if not winners:
        return "class_unconfirmed"
    ordered = sorted(winners.values(), key=lambda v: -v[0][0])
    if len(ordered) > 1 and ordered[0][0][0] - ordered[1][0][0] + 1.e-6 < .1:
        return "class_ambiguous"
    _, best, inside = ordered[0]
    if not inside or best[1] <= .5:
        return "off_click_or_weak"
    if iou(roi, best[2:]) < .2:
        return "seed_iou_rejected"
    if instances != 1:
        return "instances_ambiguous"
    return ("seed_correct" if best[0] == target[0] and iou(target[1:], best[2:]) >= .5
            else "seed_wrong")


def evaluate(samples, is_old, floors, confirm=(.5, .5, .5), full=True):
    if not samples:
        raise ValueError("empty sample set")
    confusion = np.zeros((5, 4, 4), dtype=int)
    counts = np.zeros((5, 3), dtype=int)
    hits = np.zeros_like(counts)
    fps = np.zeros(3, dtype=int)
    coverage, clicks = Counter(), Counter()
    for row in samples:
        truth = row["boxes"]
        predictions = eligible(proposals(row["raw"], is_old, floors), truth, row["ignore"])
        matched = set()
        for t in truth:
            counts[bucket(t[1:]), t[0]] += 1
        for p, idx in greedy(truth, predictions):
            if idx == -1:
                fps[p[0]] += 1
                continue
            matched.add(idx)
            t = truth[idx]
            hits[bucket(t[1:]), t[0]] += 1
            if fraction(t[1:], p[2:]) >= .9:
                coverage[p[0]] += 1
        if not full:
            continue
        for j, t in enumerate(truth):
            if 1 <= bucket(t[1:]) <= 3:
                outcome = click_outcome(t, predictions, confirm)
                clicks[outcome] += 1
                if j not in matched:
                    clicks["detector_miss"] += 1
        assigned = set()
        for p, j in greedy(truth, predictions, False):
            if j == -1:
                confusion[bucket(p[2:]), 3, p[0]] += 1
            else:
                t = truth[j]
                confusion[bucket(t[1:]), t[0], p[0]] += 1
                assigned.add(j)
        for j, t in enumerate(truth):
            if j not in assigned:
                confusion[bucket(t[1:]), t[0], 3] += 1
    tp, total = hits.sum(0), counts.sum(0)
    recall = tp / np.maximum(total, 1)
    priority = hits[1:4].sum(0) / np.maximum(counts[1:4].sum(0), 1)
    stats = dict(frames=len(samples), floors=list(floors), confirm=list(confirm),
                 tp=tp.tolist(), gt=total.tolist(), fp=fps.tolist(),
                 precision=(tp/np.maximum(tp+fps, 1)).tolist(), recall=recall.tolist(),
                 priority_recall=priority.tolist(), macro_recall=float(recall.mean()),
                 fp_per100=float(fps.sum()*100/len(samples)),
                 coverage90=[float(coverage[c]/max(total[c], 1)) for c in range(3)])
    if full:
        stats.update(clicks128=dict(clicks), scales={s: dict(gt=counts[i].tolist(),
                     tp=hits[i].tolist(), confusion=confusion[i].tolist()) for i, s in enumerate(SCALES)})
    return stats


def compare(baseline, candidate, floating=None):
    delta = np.subtract(candidate["recall"], baseline["recall"])
    macro = float(delta.mean())
    extra = candidate["fp_per100"] - baseline["fp_per100"]
    gates = {"person": bool(delta[0] >= .10), "rider": bool(delta[1] >= .15),
             "vehicle": bool(delta[2] >= 0), "macro": macro >= .08,
             "false_positives": extra <= 5. + 1.e-8,
             "wrong_centered_seed_proxy": (candidate["clicks128"].get("seed_wrong", 0)
                                            <= baseline["clicks128"].get("seed_wrong", 0))}
    if floating is not None:
        gates["quantized"] = bool(np.all(np.subtract(floating["recall"],
                                                      candidate["recall"]) <= .02+1.e-8))
    return dict(recall_gain=delta.tolist(), macro_gain=macro, extra_fp_per100=extra,
                checks=gates, board_recovery="not_measured", promotion=False)


def tune(samples, baseline):
    """Select per-class thresholds only on reviewed calibration, never on test.

    The class-specific NMS outcomes are independent for the native three-class
    model. Maximize macro recall under a *global* integer FP budget.
    """
    from itertools import product
    grid = [.08, .10, .12, .15, .18, .20, .22, .25, .28, .30, .35, .40, .45,
            .50, .55, .60, .65, .70, .75, .80, .85, .90, .95, .99]
    scores = [evaluate(samples, False, [q]*3, full=False) for q in grid]
    if not all(scores[0]["gt"]):
        raise ValueError("calibration requires all classes")
    limit = sum(baseline["fp"]) + len(samples)*5//100
    options = []
    for indices in product(range(len(grid)), repeat=3):
        fps = sum(scores[i]["fp"][c] for c, i in enumerate(indices))
        if fps > limit:
            continue
        recall = [scores[i]["recall"][c] for c, i in enumerate(indices)]
        priority = [scores[i]["priority_recall"][c] for c, i in enumerate(indices)]
        if recall[2]+1.e-8 < baseline["recall"][2]:
            continue
        options.append(((sum(recall), sum(priority), -fps), [grid[i] for i in indices]))
    if not options:
        raise ValueError("no operating point respects vehicle recall and the false-positive budget")
    return max(options)[1]
