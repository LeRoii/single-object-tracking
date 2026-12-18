"""Pair FP16 and INT8 hits by proxy target. Never select or apply thresholds."""
import argparse
from collections import Counter
from pathlib import Path
import re

from . import CLASSES, evaluate, metrics, select
from .geometry import iou
from .io_utils import digest, dump
from .report import conversion_name, read, require


def matches(row):
    # Score-ordered greedy matching is prefix-stable. A lower score can never
    # displace a stronger match. Unmatchable ignored boxes can be omitted.
    predictions = metrics.eligible(row["raw"], row["boxes"], row["ignore"])
    return {i: p for p, i in metrics.greedy(row["boxes"], predictions) if i >= 0}


def evidence(target, predictions, weak):
    """Mutually exclusive observations after NMS, not attribution to a network layer."""
    if weak is not None:
        return "score_20_25" if weak[1] >= .20 else "score_under_20"
    overlaps = [(p[0] == target[0], p[1], iou(target[1:], p[2:])) for p in predictions]
    if any(same and overlap >= .5 for same, _, overlap in overlaps):
        return "assigned_elsewhere"
    if any(not same and conf >= .25 and overlap >= .5 for same, conf, overlap in overlaps):
        return "other_class_overlap"
    if any(same and conf >= .25 and overlap >= .4 for same, conf, overlap in overlaps):
        return "iou_40_50"
    return "other"


def transitions(ref, quant):
    counts = {c: {s: Counter() for s in ("all", "under32", "priority", "over160")} for c in CLASSES}
    changed = []
    for f, q in zip(ref, quant, strict=True):
        require(q, **{k: f[k] for k in ("id", "image_sha256", "group", "boxes", "ignore")})
        before, after = matches(f), matches(q)
        for i, target in enumerate(f["boxes"]):
            c = CLASSES[target[0]]
            k = metrics.bucket(target[1:])
            band = "under32" if k == 0 else "over160" if k == 4 else "priority"
            fp = i in before and before[i][1] >= .25
            iq = i in after and after[i][1] >= .25
            state = ("both" if iq else "lost") if fp else ("gained" if iq else "neither")
            event = Counter(gt=1, fp16=int(fp), int8=int(iq))
            event[state] += 1
            if fp != iq:
                p = evidence(target, q["raw"], after.get(i)) if fp else None
                if p:
                    event[p] += 1
                changed.append(dict(id=f["id"], group=f["group"], index=i, target=target,
                                    band=band, state=state, int8_evidence=p,
                                    fp16_match=before.get(i), int8_match=after.get(i)))
            for name in ("all", band):
                counts[c][name].update(event)
    return dict(by_class=counts, changed=changed)


def compare(root, tag, retry):
    if not re.fullmatch(r"[a-zA-Z0-9_]+-(?:512|640)", tag):
        raise ValueError("invalid tag")
    records, index = select.proxy(root/"data-v2", root/"unmasked")
    require(read(root/"audit-v2.json"), unmasked_sha256=index)
    key = conversion_name(tag, "int8", retry)
    path = root/"predictions"/(key+"-plain-sim-v2.json")
    report = read(path)
    require(report, human_truth=False, split="proxy", truth_sha256=index, protocol="road3_v2")
    data = []
    for precision, role in (("fp16", "floating"), ("int8", "candidate")):
        folder = root/"rknn"/conversion_name(tag, precision, retry)/"unmasked"
        rows, meta = evaluate.aligned(records, index, folder, "proxy")
        require(report[role], identity=meta, floors=[.25]*3)
        data.append(rows)
    evaluate.paired(report["candidate"]["identity"], report["floating"]["identity"])
    out = transitions(*data)
    totals = [out["by_class"][c]["all"] for c in CLASSES]
    for role, name in (("floating", "fp16"), ("candidate", "int8")):
        require(report[role], gt=[t["gt"] for t in totals], tp=[t[name] for t in totals])
    return dict(scope="automatic unmasked proxy only", promotion=False, human_truth=False,
                report_sha256=digest(path), truth_sha256=index, tag=tag, retry=retry, **out)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--tag", required=True)
    p.add_argument("--retry", type=int, default=0)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    a = p.parse_args()
    result = compare(a.root.resolve(), a.tag, a.retry)
    if a.check_only:
        if result != read(a.out):
            raise ValueError("changed paired report")
    else:
        a.out.parent.mkdir(exist_ok=True, parents=True)
        dump(a.out, result)
    print(a.out, digest(a.out), result["by_class"]["rider"]["all"])
