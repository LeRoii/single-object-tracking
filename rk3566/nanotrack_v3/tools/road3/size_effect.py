"""Paired spatial resolution diagnostics on locked Road3 review images."""
import argparse
import json
from pathlib import Path

import numpy as np

from .dataset import verify_groups
from .evaluate import aligned, truth, verify_backend
from .geometry import short
from .io_utils import digest, dump
from .metrics import eligible, evaluate, greedy, proposals
from .review import COUNTS, read_index

FLOORS = [.25] * 3
BANDS = ("under16", "16_31", "32_63", "64_95", "96_160", "over160")


def model_identity(meta):
    """Permit a resolution change, but not a backend, precision or weights change."""
    if meta["legacy"]:
        raise ValueError("need native three-class predictions")
    manifest = verify_backend(meta)
    path = Path(meta["model"])
    if manifest is None:
        src = json.loads(path.with_name("export.json").read_text())
        if digest(src["checkpoint"]) != src["checkpoint_sha256"]:
            raise ValueError("changed checkpoint")
        return src["checkpoint_sha256"], "onnx"
    return (manifest["training"]["checkpoint"]["sha256"],
            "int8" if manifest["conversion"]["quantized"] else "fp16")


def hits(row):
    preds = eligible(proposals(row["raw"], False, FLOORS), row["boxes"], row["ignore"])
    return {i for _, i in greedy(row["boxes"], preds) if i >= 0}


def paired_counts(groups, original, smaller):
    """Track matched ground-truth instances rather than comparing TP totals alone."""
    if len(groups) != len(original) or len(original) != len(smaller):
        raise ValueError("incomplete paired inputs")
    by_group = {}
    for group, a, b in zip(groups, original, smaller):
        if not group or any(a[key] != b[key] for key in ("id", "image_sha256", "boxes", "ignore")):
            raise ValueError("different inputs in pair")
        counts = by_group.setdefault(group, np.zeros((6, 3, 4), dtype=np.int64))
        before, after = hits(a), hits(b)
        for i, (cls, *box) in enumerate(a["boxes"]):
            band = int(np.searchsorted([16, 32, 64, 96, 161], short(box), side="right"))
            counts[band, cls, 2 * int(i in before) + int(i in after)] += 1
    return np.stack(list(by_group.values()))


def summarize(counts):
    """Resample whole parent videos, preserving within-parent pairings."""
    if len(counts) < 2:
        raise ValueError("need multiple parent groups")
    rng = np.random.default_rng(42)
    weights = rng.multinomial(len(counts), np.full(len(counts), 1/len(counts)), size=2000)
    result = {}
    for name, subset in [("all", slice(None)), ("priority", slice(2, 5)),
                         *[(key, slice(i, i+1)) for i, key in enumerate(BANDS)]]:
        grouped = counts[:, subset].sum(axis=1)
        totals = grouped.sum(axis=0)
        denom = weights @ grouped.sum(axis=2)
        change = weights @ (grouped[:, :, 1] - grouped[:, :, 2])
        intervals = []
        for n, d in zip(denom.T, change.T):
            valid = n > 0
            intervals.append(np.percentile(d[valid]/n[valid], [2.5, 97.5]).tolist()
                             if valid.all() else None)
        result[name] = dict(gt=totals.sum(axis=1).tolist(), neither=totals[:, 0].tolist(),
                            gained=totals[:, 1].tolist(), lost=totals[:, 2].tolist(),
                            both=totals[:, 3].tolist(), recall_change_interval=intervals)
    return result


def run(root, split, reference, candidate):
    index = {key: read_index(root, key)[0] for key in COUNTS}
    verify_groups(index)
    records, sha, truth_hash = truth(root, split)
    a, before = aligned(records, sha, reference, split)
    b, after = aligned(records, sha, candidate, split)
    identity = model_identity(before)
    if identity != model_identity(after) or before["side"] <= after["side"]:
        raise ValueError("require the same checkpoint and precision, larger side first")
    counts = paired_counts([v["group"] for v in index[split]], a, b)
    return dict(scope="offline fixed thresholds, no tuning", split=split, truth_sha256=truth_hash,
                checkpoint_sha256=identity[0], backend=identity[1], parents=len(counts),
                reference=dict(identity=before, metrics=evaluate(a, False, FLOORS)),
                candidate=dict(identity=after, metrics=evaluate(b, False, FLOORS)),
                pairs=summarize(counts))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--split", required=True, choices=COUNTS)
    for field in ("root", "reference", "candidate", "out"):
        parser.add_argument("--"+field, type=Path, required=True)
    args = parser.parse_args()
    dump(args.out, run(args.root, args.split, args.reference, args.candidate))
