"""Post-NMS small-box experiment on the original YOLOv8n 640 host caches."""
import argparse
import json
from pathlib import Path

from . import CLASSES
from .evaluate import aligned, paired
from .geometry import short
from .io_utils import digest, dump
from .static_fp import POINTS, SUBGROUPS, delta, inputs, measure

INT8 = "37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0"
FP16 = "c77d868876c63f5e092fad99c495506e352aec2ee0cec06ab58c35782137a8dc"
BASE = POINTS["v3"]
SMALL = {"v3": BASE, "small25": POINTS["mixed"], "small35": POINTS["conservative"]}


def filter_small(samples, floors):
    """Only filter small raw predictions. Apply the regular class floors separately."""
    if len(floors) != len(CLASSES) or not all(.001 <= f <= .50 for f in floors):
        raise ValueError("expect three candidate floors preserving strong contenders")
    return [dict(row, raw=[p for p in row["raw"]
                           if short(p[2:]) >= 32 or p[1] >= floors[p[0]]])
            for row in samples]


def score(split, data, int8, fp16):
    records, idx, sha, entries = data
    folder = {"calibration": "calibration", "proxy": "unmasked"}[split]
    new, quant = aligned(records, idx, int8/folder, split)
    ref, floating = aligned(records, idx, fp16/folder, split)
    if (quant["model_sha256"] != INT8 or floating["model_sha256"] != FP16
            or quant["side"] != 640 or floating["side"] != 640):
        raise ValueError("wrong YOLOv8n 640 model pair")
    paired(quant, floating)
    points = {}
    for name, floors in SMALL.items():
        a = measure(filter_small(new, floors), False, BASE, entries)
        b = measure(filter_small(ref, floors), False, BASE, entries)
        points[name] = dict(small_floors=floors, int8=a, fp16=b,
                            quantization_loss=delta(b["recall"], a["recall"]),
                            priority_quantization_loss=delta(b["priority_recall"], a["priority_recall"]))
    base = points["v3"]["int8"]
    for point in points.values():
        row = point["int8"]
        point["int8_vs_v3"] = dict(
            fp_saved=delta(base["fp"], row["fp"]),
            tp_lost=delta(base["tp"], row["tp"]),
            under32_fp_saved=delta(base["under32"]["fp"], row["under32"]["fp"]),
            under32_tp_lost=delta(base["under32"]["tp"], row["under32"]["tp"]),
            priority_recall_loss=delta(base["priority_recall"], row["priority_recall"]))
    return dict(index_sha256=idx, truth_sha256=sha, human_truth=split == "calibration",
                identities=dict(int8=quant, fp16=floating), points=points)


def run(args):
    data = inputs(args.review, args.proxy)
    result = dict(scope="YOLOv8n 640 Toolkit post-NMS comparison, no tuning or device inference",
                  classes=list(CLASSES), promotion=False, proxy_subgroups_sha256=SUBGROUPS,
                  criterion="Short predicted side <32 in source pixels; 32 and up keep v3 floors",
                  under32="TP by truth size and FP by prediction size; priority truth 32-160",
                  cycles="Automatic proxy candidates before ignored regions; not confirmed FP")
    for split, samples in data.items():
        result[split] = score(split, samples, args.int8, args.fp16)
    if args.check_only:
        if json.loads(args.out.read_text()) != result:
            raise ValueError("small-box diagnostic changed")
    else:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        dump(args.out, result)
    print(args.out, digest(args.out))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("review", "proxy", "int8", "fp16", "out"):
        cli.add_argument("--"+key, type=Path, required=True)
    cli.add_argument("--check-only", action="store_true")
    run(cli.parse_args())
