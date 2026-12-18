"""Compare the physical seed chosen by the C++ initializer with each native label set."""
import argparse
from collections import Counter
import json
from pathlib import Path

from . import CLASSES, recrop
from .clicks import replay
from .evaluate import aligned, check_pair, verify_backend
from .geometry import center, iou
from .io_utils import digest, dump, rows


def measure(root, output, binary, legacy, floors, confirmation):
    info = recrop.verify(root)
    records, meta = aligned(list(rows(root/"recrop.jsonl")), info["input_sha256"], output, "recrop")
    if meta["legacy"] != legacy or len(records) != info["samples"]:
        raise ValueError("unexpected click comparison model or count")
    verify_backend(meta)
    samples = recrop.check_trace(records, list(rows(root/"trace.jsonl")))
    trace = []
    probe = replay(samples, legacy, floors, confirmation, binary, recrop=True, native_trace=trace)
    if probe["mismatches"] or len(trace) != len(samples) or len({r["id"] for r in trace}) != len(trace):
        raise ValueError("incomplete C++ click parity")
    return meta, probe, trace


def summarize(trace):
    return dict(samples=len(trace),
                no_seed=sum(not r["adopted"] for r in trace),
                aligned=sum(r["adopted"] and r["iou"] >= .5 for r in trace),
                below_half=sum(r["adopted"] and r["iou"] < .5 for r in trace),
                labels=dict(Counter(str(r["label"]) for r in trace if r["adopted"])))


def compare(before, after):
    if not before or [(r["id"], r["target"]) for r in before] != [(r["id"], r["target"]) for r in after]:
        raise ValueError("unpaired click sets")
    def misses(trace):
        return {r["id"] for r in trace if r["adopted"] and r["iou"] < .5}
    old, new = misses(before), misses(after)
    return dict(legacy=summarize(before), candidate=summarize(after),
                new_low_iou=sorted(new-old), removed_low_iou=sorted(old-new),
                legacy_by_target=[summarize([r for r in before if r["target"] == c]) for c in range(3)],
                candidate_by_target=[summarize([r for r in after if r["target"] == c]) for c in range(3)],
                candidate_wrong_class=[r["id"] for r in after if r["adopted"] and r["target"] != r["label"]])


def initialization(trace, targets, legacy):
    """Separate class establishment from the box handed to the short tracker.

    Each trial has a fully contained, centered 128px user box. If the runtime
    declines the proposed box, initialization keeps this unmodified user box.
    IoU uses the source-coordinate proposals passed to the C++ probe.
    """
    if not trace or len(trace) != len(targets):
        raise ValueError("missing click targets")
    totals = Counter()
    by_class = [Counter() for _ in CLASSES]
    # Columns are the actual class vocabulary plus a final UNKNOWN column.
    width = 9 if legacy else 3
    matrix = [[0]*(width+1) for _ in CLASSES]
    changes = {"gained": [], "lost": [], "class_error_without_box": [], "class_error_with_box": []}
    for row, target in zip(trace, targets):
        (c, *box), = target["boxes"]
        if (row["id"] != target["id"] or row["target"] != c
                or c not in range(3) or (row["label"] is not None and row["label"] not in range(width))):
            raise ValueError("wrong click target or label")
        label, adopted = row["label"], row["adopted"]
        if ((label is None) != (row["iou"] is None) or (adopted and label is None)
                or (label is not None and not 0 <= row["iou"] <= 1)):
            raise ValueError("inconsistent selected detection")
        x, y = center(box)
        initial = iou(box, (x-64, y-64, x+64, y+64))
        actual = row["iou"] if adopted else initial
        matrix[c][width if label is None else label] += 1
        counts = Counter(samples=1, user_iou=initial, final_iou=actual,
                         user_aligned=int(initial >= .5), final_aligned=int(actual >= .5),
                         adopted=int(adopted), adopted_low=int(adopted and actual < .5),
                         unknown=int(label is None),
                         class_only=int(not adopted and label is not None))
        if actual >= .5 > initial or initial >= .5 > actual:
            key = "gained" if actual >= .5 else "lost"
            counts[key] += 1
            changes[key].append(row["id"])
        if not legacy and label is not None and label != c:
            key = "class_error_with_box" if adopted else "class_error_without_box"
            counts[key] += 1
            changes[key].append(row["id"])
        for counter in (totals, by_class[c]):
            counter.update(counts)
    for counts in (totals, *by_class):
        if counts:
            for key in ("user_iou", "final_iou"):
                counts[key] /= counts["samples"]
    if legacy:
        del changes["class_error_with_box"], changes["class_error_without_box"]
    return dict(counts=dict(totals), by_target=list(map(dict, by_class)), changes=changes,
                selected_labels_with_unknown=matrix)


def initialization_report(result, root):
    targets = list(rows(root/"trace.jsonl"))
    return dict(scope="automatic centered click proxy, measured decisions and reconstructed seed geometry",
                inputs=result["inputs"], classes=result["classes"], human_truth=False, promotion=False,
                binary_sha256=result["legacy_probe"]["binary_sha256"],
                legacy=result["legacy"], candidate=result["candidate"],
                reference=initialization(result["legacy_trace"], targets, True),
                scenarios=[dict(floors=s["floors"], confirm=s["confirm"],
                                **initialization(s["trace"], targets, False))
                           for s in result["scenarios"]])


def run(a):
    old, probe, before = measure(a.root, a.legacy, a.binary, True, *recrop.DEFAULT)
    result = dict(inputs=digest(a.root/"identity.json"), legacy=old, legacy_probe=probe, legacy_trace=before,
                  scope="automatic proxy, native batches, physical seed IoU only, no identity or tracking",
                  human_truth=False, promotion=False, classes=list(CLASSES), scenarios=[])
    for floors, confirm in recrop.SCENARIOS:
        meta, current, after = measure(a.root, a.candidate, a.binary, False, floors, confirm)
        check_pair(old, meta)
        if result.setdefault("candidate", meta) != meta or current["binary_sha256"] != probe["binary_sha256"]:
            raise ValueError("changed model or probe")
        result["scenarios"].append(dict(floors=list(floors), confirm=list(confirm), trace=after,
                                        probe=current, comparison=compare(before, after)))
    summary = [(v["comparison"]["candidate"]["aligned"], v["comparison"]["candidate"]["below_half"])
               for v in result["scenarios"]]
    if a.initialization:
        result = initialization_report(result, a.root)
    if a.check_only:
        if json.loads(a.out.read_text()) != result:
            raise ValueError("changed native click report")
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        dump(a.out, result)
    print(a.out.name, digest(a.out), summarize(before), summary)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "binary", "legacy", "candidate", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    p.add_argument("--initialization", action="store_true",
                   help="also account for class selection when keeping the 128px user box")
    run(p.parse_args())
