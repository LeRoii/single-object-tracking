"""Prespecified stress tests on unmasked automatic proxies, never a calibration."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

import numpy as np

from .evaluate import aligned, check_pair, truth
from .io_utils import digest, dump
from .metrics import evaluate

# Change one gate at a time. No feedback into selection, calibration or runtime.
FLOORS = ((.25, .25, .25), (.20, .25, .25), (.15, .25, .25), (.20, .20, .25))
CONFIRM = (.50, .60, .65, .70)


def group_effect(base, new):
    """Paired recall change if a single parent is removed, weighted by instances."""
    if len(base) != len(new):
        raise ValueError("unpaired samples")
    groups = defaultdict(list)
    for i, (old, candidate) in enumerate(zip(base, new)):
        if any(old[k] != candidate[k] for k in ("id", "group", "boxes", "ignore")):
            raise ValueError("unpaired truth")
        if not old["group"]:
            raise ValueError("missing parent group")
        groups[old["group"]].append(i)
    per_group = {}
    for group, indices in sorted(groups.items()):
        ref, test = [evaluate([samples[i] for i in indices], legacy, FLOORS[0], full=False)
                     for samples, legacy in ((base, True), (new, False))]
        per_group[group] = dict(gt=ref["gt"], legacy_tp=ref["tp"], candidate_tp=test["tp"])
    counts = np.array([v["gt"] for v in per_group.values()], dtype=int)
    delta = np.array([np.subtract(v["candidate_tp"], v["legacy_tp"]) for v in per_group.values()])
    if len(groups) < 2 or not np.all(counts.sum(0)):
        raise ValueError("need multiple parents and positives for each class")
    changes = []
    for c in range(3):
        keys = list(per_group)
        n = counts[:, c]
        d = delta[:, c]
        loo = {k: float((d.sum()-dc)/(n.sum()-nc)) for k, nc, dc in zip(keys, n, d)
               if 0 < nc < n.sum()}
        changes.append(dict(parents=int(np.count_nonzero(n)), largest_parent=keys[n.argmax()],
                            largest_share=float(n.max()/n.sum()), gain=float(d.sum()/n.sum()),
                            gain_without_one_min=min(loo.values(), default=None),
                            gain_without_one_max=max(loo.values(), default=None)))
    return dict(parent_counts=per_group, by_class=changes)


def compact(stats):
    return {k: stats[k] for k in ("floors", "confirm", "recall", "priority_recall", "fp_per100",
                                    "clicks128", "clicks_by_target", "wrong_click_details")}


def run(a, check_only=False):
    if json.loads((a.root/"report.json").read_text()).get("scope") != "automatic unmasked diagnostic":
        raise ValueError("only unmasked proxy inputs are permitted")
    records, index, checksum = truth(a.root, "proxy")
    base, old = aligned(records, index, a.legacy, "proxy")
    new, candidate = aligned(records, index, a.candidate, "proxy")
    check_pair(old, candidate)
    report = json.loads(a.report.read_text())
    if (report.get("protocol") != "road3_v2" or report["split"] != "proxy"
            or report["truth_sha256"] != checksum or report["baseline"]["identity"] != old
            or report[a.role]["identity"] != candidate):
        raise ValueError("report does not match these inputs")
    ref = compact(evaluate(base, True, FLOORS[0]))
    scenarios = [compact(evaluate(new, False, floor)) for floor in FLOORS]
    scenarios.extend(compact(evaluate(new, False, FLOORS[0], (q,)*3)) for q in CONFIRM[1:])
    if ref != compact(report["baseline"]) or scenarios[0] != compact(report[a.role]):
        raise ValueError("default metrics differ")
    out = dict(scope="automatic unmasked diagnostic only", promotion=False,
               report_sha256=digest(a.report), role=a.role, truth_sha256=checksum,
               legacy=old, candidate=candidate, at_default=group_effect(base, new),
               reference=ref, scenarios=scenarios)
    if check_only:
        if json.loads(a.out.read_text()) != out:
            raise ValueError("changed sensitivity report")
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        dump(a.out, out)
        print(a.out.name, digest(a.out))
    return out


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "legacy", "candidate", "report", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--role", choices=("candidate", "floating"), default="candidate")
    run(p.parse_args())
