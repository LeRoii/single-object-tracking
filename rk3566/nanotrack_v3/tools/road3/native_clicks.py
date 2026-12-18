"""Compare the physical seed chosen by the C++ initializer with each native label set."""
import argparse
from collections import Counter
import json
from pathlib import Path

from . import CLASSES, recrop
from .clicks import replay
from .evaluate import aligned, check_pair, verify_backend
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
    if a.check_only:
        if json.loads(a.out.read_text()) != result:
            raise ValueError("changed native click report")
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        dump(a.out, result)
    print(a.out.name, digest(a.out), summarize(before), [
        (v["comparison"]["candidate"]["aligned"], v["comparison"]["candidate"]["below_half"])
        for v in result["scenarios"]])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "binary", "legacy", "candidate", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    run(p.parse_args())
