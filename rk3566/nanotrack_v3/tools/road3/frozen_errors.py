"""Describe failures at a registered operating point, without threshold search."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from .clicks import replay
from .dataset import verify_groups
from .evaluate import aligned, check_pair, paired, truth
from .geometry import iou, short
from .io_utils import digest, dump
from .metrics import eligible, evaluate, greedy, proposals
from .review import COUNTS, read_index


def errors(records, groups, legacy, floors):
    """Count false positives on prediction sizes with the scorer's same-class matches."""
    by_scene = defaultdict(Counter)
    by_group = defaultdict(Counter)
    totals = Counter()
    for r in records:
        boxes = r["boxes"]
        proposed = proposals(r["raw"], legacy, floors)
        detections = eligible(proposed, boxes, r["ignore"])
        counts = Counter(images=1, gt=len(boxes), filtered=len(proposed)-len(detections))
        for p, k in greedy(boxes, detections):
            if k >= 0:
                counts["tp"] += 1
                continue
            counts["fp"] += 1
            counts[f"fp_class_{p[0]}"] += 1
            counts["under32" if short(p[2:]) < 32 else "at_least32"] += 1
            counts["above_half" if p[1] > .5 else "at_most_half"] += 1
            same = max((iou(p[2:], t[1:]) for t in boxes if t[0] == p[0]), default=0)
            other = max((iou(p[2:], t[1:]) for t in boxes if t[0] != p[0]), default=0)
            if same >= .5:
                counts["duplicate"] += 1
            elif other >= .5:
                counts["other_class"] += 1
            elif max(same, other) >= .1:
                counts["partial_overlap"] += 1
            else:
                counts["little_overlap"] += 1
        totals.update(counts)
        by_group[groups[r["id"]]].update(counts)
        for flag in r["flags"]:
            by_scene[flag].update(counts)
    return dict(all=totals, scenes=dict(by_scene), parents=dict(by_group))


def frozen_directory(path):
    """Simulator splits use subdirectories. ONNX caches use a suffix."""
    path = Path(path)
    if path.name != "calibration" and not path.name.endswith("-calibration"):
        raise ValueError("expected calibration cache")
    return path.with_name(path.name.removesuffix("calibration")+"frozen")


def run(root, report, binary):
    index = {s: read_index(root, s)[0] for s in COUNTS}
    verify_groups(index)
    records, sha, checksum = truth(root, "frozen")
    groups = {r["id"]: r["group"] for r in index["frozen"]}
    calibration = report.with_name("calibration.json")
    op = json.loads(calibration.read_text())
    result = json.loads(report.read_text())
    if (result["split"] != "frozen" or result["truth_sha256"] != checksum
            or result["calibration_report_sha256"] != digest(calibration)
            or op["split"] != "calibration" or op["truth_sha256"] != truth(root, "calibration")[2]
            or any(v["protocol"] != "road3_v2" or not v["human_truth"]
                   or v["initialization"] != "unique_click_no_seed_iou_floor" for v in (op, result))):
        raise ValueError("wrong frozen or calibration report")
    old, new = result["baseline"]["identity"], result["candidate"]["identity"]
    check_pair(old, new)
    if ("floating" in op) != ("floating" in result):
        raise ValueError("changed quantization reference")
    if "floating" in result:
        paired(new, result["floating"]["identity"])
    out = dict(scope="frozen fixed working point, mapped click batches only",
               truth_sha256=checksum, report_sha256=digest(report))
    for role, key in (("baseline", "legacy"), ("candidate", "candidate")):
        item = result[role]
        directory = frozen_directory(op["calibration_inputs"][key])
        samples, meta = aligned(records, sha, directory, "frozen")
        if (meta != item["identity"] or any(item[k] != op[role][k] for k in ("floors", "confirm"))
                or any(meta[k] != op[role]["identity"][k] for k in
                       ("backend", "legacy", "model_sha256", "side"))):
            raise ValueError("changed operating point")
        args = (samples, meta["legacy"], item["floors"], item["confirm"])
        if any(item[k] != v for k, v in evaluate(*args).items()):
            raise ValueError("frozen metrics disagree")
        checks = replay(*args, binary)
        expected = {k: v for k, v in item["clicks128"].items() if k != "detector_miss"}
        if checks["mismatches"] or checks["python"] != expected:
            raise ValueError("C++ click replay disagrees")
        stats = errors(samples, groups, meta["legacy"], item["floors"])
        if item["fp"] != [stats["all"][f"fp_class_{c}"] for c in range(3)]:
            raise ValueError("false positive accounting disagrees")
        out[role] = dict(clicks=checks, **stats)
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for k in ("root", "report", "binary", "out"):
        parser.add_argument("--"+k, type=Path, required=True)
    args = parser.parse_args()
    dump(args.out, run(args.root, args.report, args.binary))
