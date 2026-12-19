"""Fixed threshold diagnostics on Road3 v3 calibration and unmasked proxy only."""
import argparse
from collections import Counter
import json
from pathlib import Path

from . import CLASSES
from .dataset import verify_groups
from .evaluate import aligned, check_pair, paired, truth
from .geometry import fraction, iou, short
from .io_utils import digest, dump
from .metrics import eligible, evaluate, greedy, proposals
from .review import read_index
from .select import proxy as unmasked_proxy

CALIBRATION = "bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818"
PROXY = "388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab"
SUBGROUPS = "8fac89c516c5a81b5c1b4e300684a42e402e33e53826cc53f47513914c54fc14"
POINTS = {"v3": [.12, .08, .18], "conservative": [.12, .35, .35],
          "uniform": [.25]*3, "mixed": [.12, .25, .25]}


def inputs(review, proxy):
    records, idx, sha = truth(review, "calibration")
    plain, proxy_sha = unmasked_proxy(proxy.parent/"data-v2", proxy)
    if (len(records) != 300 or sha != CALIBRATION or len(plain) != 480 or proxy_sha != PROXY
            or any(digest(proxy/r["image"]) != r["image_sha256"] for r in plain)):
        raise ValueError("wrong calibration or unmasked proxy")
    verify_groups({"calibration": read_index(review, "calibration")[0], "proxy": plain})
    source = proxy.parent/"proxy-subgroups.json"
    if digest(source) != SUBGROUPS:
        raise ValueError("changed automatic cycle evidence")
    info = json.loads(source.read_text())
    if (info["proxy_sha256"] != proxy_sha or info["human_truth"] is not False
            or set(info["entries"]) != {r["id"] for r in plain}):
        raise ValueError("wrong proxy subgroups")
    return {"calibration": (records, idx, sha, None),
            "proxy": (plain, proxy_sha, proxy_sha, info["entries"])}


def cycle_hits(entry, proposals_):
    """Same geometry as subgroups.count, before ignored-area filtering."""
    counts = Counter()
    for kind in ("isolated", "likely_vacant"):
        for box in entry.get(kind, []):
            counts[kind] += 1
            if any(p[0] == 1 and fraction(box, p[2:]) >= .5 and iou(box, p[2:]) >= .20
                   for p in proposals_):
                counts[kind+"_with_rider"] += 1
    return counts


def measure(samples, legacy, floors, entries):
    stats = evaluate(samples, legacy, floors, full=False)
    tiny_gt, tiny_tp, tiny_fp, fp = ([0]*3 for _ in range(4))
    scenes, cycles = Counter(), Counter()
    for row in samples:
        candidates = proposals(row["raw"], legacy, floors)
        if entries is not None:
            cycles.update(cycle_hits(entries[row["id"]], candidates))
        parked = "parked" in row.get("flags", [])
        if parked:
            scenes["images"] += 1
        boxes = row["boxes"]
        for c, *box in boxes:
            tiny_gt[c] += short(box) < 32
        for pred, j in greedy(boxes, eligible(candidates, boxes, row["ignore"])):
            c = pred[0]
            if j >= 0:
                tiny_tp[c] += short(boxes[j][1:]) < 32
            else:
                fp[c] += 1
                tiny_fp[c] += short(pred[2:]) < 32
                if parked:
                    scenes["fp"] += 1
                    scenes["rider_fp"] += c == 1
    if stats["fp"] != fp:
        raise ValueError("inconsistent false positive counts")
    # These diagnostics do not exercise the point-selection or recovery rules.
    del stats["confirm"]
    stats["under32"] = dict(gt=tiny_gt, tp=tiny_tp, fp=tiny_fp,
                            recall=[n/d if d else None for n, d in zip(tiny_tp, tiny_gt)])
    stats["parked_scene"] = (dict(images=scenes["images"], fp=scenes["fp"],
                                  rider_fp=scenes["rider_fp"]) if scenes["images"] else None)
    stats["cycle_proposals"] = (None if entries is None else
                                {key: cycles[key] for key in ("isolated", "isolated_with_rider",
                                                            "likely_vacant", "likely_vacant_with_rider")})
    return stats


def delta(left, right):
    return [x-y for x, y in zip(left, right, strict=True)]


def score(split, data, legacy, int8, fp16):
    records, idx, sha, entries = data
    folder = "calibration" if split == "calibration" else "unmasked"
    old, original = aligned(records, idx, legacy, split)
    new, quant = aligned(records, idx, int8/folder, split)
    ref, floating = aligned(records, idx, fp16/folder, split)
    if quant["side"] != 640 or floating["side"] != 640:
        raise ValueError("expected paired 640 models")
    check_pair(original, quant)
    paired(quant, floating)
    baseline = measure(old, True, POINTS["uniform"], entries)
    points = {}
    for name, floors in POINTS.items():
        a = measure(new, False, floors, entries)
        b = measure(ref, False, floors, entries)
        points[name] = dict(int8=a, fp16=b, quantization_loss=delta(b["recall"], a["recall"]),
                            recall_gain_vs_legacy=delta(a["recall"], baseline["recall"]),
                            extra_fp_per100=a["fp_per100"]-baseline["fp_per100"])
    base = points["v3"]["int8"]
    for point in points.values():
        current = point["int8"]
        point["int8_vs_v3"] = {
            "fp_saved": delta(base["fp"], current["fp"]),
            "tp_lost": delta(base["tp"], current["tp"]),
            "under32_fp_saved": delta(base["under32"]["fp"], current["under32"]["fp"]),
            "under32_tp_lost": delta(base["under32"]["tp"], current["under32"]["tp"])}
    return dict(index_sha256=idx, truth_sha256=sha, human_truth=split == "calibration",
                identities=dict(legacy=original, int8=quant, fp16=floating),
                legacy=baseline, points=points)


def run(args):
    data = inputs(args.review, args.proxy)
    out = dict(scope="fixed 640 host diagnostics only, no threshold fitting or deployment approval",
               classes=list(CLASSES), promotion=False, proxy_subgroups_sha256=SUBGROUPS,
               small="GT short side <32 for TP, predicted short side <32 for FP, in source pixels",
               parked="whole scene; null if no human parked flag",
               cycles="automatic proxy only; rider overlap before ignore filtering, not confirmed FP")
    for split, cached in data.items():
        out[split] = score(split, cached, getattr(args, "legacy_"+split), args.int8, args.fp16)
    for role in ("int8", "fp16"):
        if (out["calibration"]["identities"][role]["model_sha256"] !=
                out["proxy"]["identities"][role]["model_sha256"]):
            raise ValueError("candidate differs across splits")
    if args.check_only:
        if json.loads(args.out.read_text()) != out:
            raise ValueError("static FP comparison changed")
    else:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        dump(args.out, out)
    print(args.out, digest(args.out))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("review", "proxy", "legacy-calibration", "legacy-proxy", "int8", "fp16", "out"):
        cli.add_argument("--"+key, required=True, type=Path)
    cli.add_argument("--check-only", action="store_true")
    run(cli.parse_args())
