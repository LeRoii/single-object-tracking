"""Select 1000 raw 416-square training crops, with lossless deployment resizing."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import random

import cv2

from .geometry import short
from .inference import preprocess
from .io_utils import digest, dump, read_image, rows, write_rows


def stratify(records):
    # One assignment per sample, prioritize rider crops over the larger classes.
    pools = defaultdict(list)
    for row in records:
        if (row["split"] != "train" or row["shape"] != [416, 416] or
                not 12 < row["brightness"] < 245):
            continue
        classes = {b[0] for b in row["boxes"] if 32 <= short(b[1:]) <= 160}
        if row["boxes"] and not classes:
            continue
        c = next((c for c in (1, 0, 2) if c in classes), 3)
        pools[c].append(row)
    rng = random.Random(42)
    chosen = []
    for c, n in ((1, 270), (0, 290), (2, 290), (3, 150)):
        candidates = pools[c]
        rng.shuffle(candidates)
        dark = [v for v in candidates if v["brightness"] < 70][:n//7]
        reserved = {v["id"] for v in dark}
        others = [v for v in candidates if v["id"] not in reserved]
        if len(candidates) < n:
            raise ValueError(f"not enough examples for stratum {c}")
        chosen.extend((c, row) for row in dark + others[:n-len(dark)])
    rng.shuffle(chosen)
    return chosen


def prepare(dataset, out, sides=(512, 640), identity_only=False):
    idx = dataset/"train.jsonl"
    if digest(idx) != json.loads((dataset/"report.json").read_text())["train"]["sha256"]:
        raise ValueError("training index changed")
    out = out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    selected = stratify(row for row in rows(idx)
                        if not identity_only or row["augmentation"] == "identity")
    paths = {side: [] for side in sides}
    identities = []
    for side in paths:
        (out/str(side)).mkdir()
    for category, item in selected:
        x, y, r, b = item["roi"]
        crop = read_image(item["source_image"])[y:b, x:r]
        if crop.shape != (416, 416, 3):
            raise ValueError("PTQ requires original square crops")
        record = dict(id=item["id"], group=item["group"], stratum=category,
                      brightness=int(crop.mean()), split="train")
        for side, files in paths.items():
            path = out/str(side)/(item["id"]+".png")
            rgb, _ = preprocess(crop, side)
            if not cv2.imwrite(str(path), rgb[:, :, ::-1], [cv2.IMWRITE_PNG_COMPRESSION, 1]):
                raise OSError(path)
            files.append(str(path))
            record[str(side)] = digest(path)
        identities.append(record)
    write_rows(out/"samples.jsonl", identities)
    for side, files in paths.items():
        (out/f"{side}.txt").write_text("\n".join(files)+"\n")
    summary = dict(count=len(selected), source="train", train_sha256=digest(idx),
                   strata=dict(Counter(v["stratum"] for v in identities)),
                   dark=sum(v["brightness"] < 70 for v in identities),
                   samples_sha256=digest(out/"samples.jsonl"),
                   lists={str(s): digest(out/f"{s}.txt") for s in paths})
    dump(out/"calibration.json", summary)
    print(summary)


def validate(out, side, train_sha):
    summary = json.loads((out/"calibration.json").read_text())
    index, listing = out/"samples.jsonl", out/f"{side}.txt"
    if (summary["source"] != "train" or summary["train_sha256"] != train_sha or
            digest(index) != summary["samples_sha256"] or
            digest(listing) != summary["lists"][str(side)]):
        raise ValueError("wrong PTQ dataset or digest")
    images = listing.read_text().splitlines()
    records = list(rows(index))
    if len(records) != 1000 or len(images) != len(records) or summary["count"] != 1000:
        raise ValueError("expected 1000 PTQ samples")
    seen = set()
    for path, row in zip(images, records):
        if (row["split"] != "train" or row["id"] in seen or
                Path(path) != out.resolve()/str(side)/(row["id"]+".png") or
                digest(path) != row[str(side)]):
            raise ValueError("PTQ sample identity mismatch")
        seen.add(row["id"])
    return listing, dict(count=len(records), source="train", train_sha256=train_sha,
                         samples_sha256=digest(index), list_sha256=digest(listing))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--dataset", required=True, type=Path)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--side", type=int, choices=(416, 512, 640),
                   help="prepare only this side, preserving the same 1000 training samples")
    p.add_argument("--identity-only", action="store_true",
                   help="exclude appearance variants before selecting raw PTQ crops")
    args = p.parse_args()
    cv2.setNumThreads(1)
    prepare(args.dataset, args.out, (args.side,) if args.side else (512, 640),
            args.identity_only)
