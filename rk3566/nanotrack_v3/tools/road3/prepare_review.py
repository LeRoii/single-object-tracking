"""Freeze image *selection* and unreviewed proposals. Never synthesize human labels."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import random
import shutil

import cv2

from .dataset import distribution, verify_groups
from .geometry import crop_labels, iou
from .io_utils import digest, dump, read_image, rows, save_image, write_rows
from .sources import frames, group, partition, track_zero


def flat(image):
    mean, std = cv2.meanStdDev(image)
    return float(std.mean()) < 4. or float(mean.mean()) < 7. or float(mean.mean()) > 248.


def select(args):
    original, out = args.dataset.resolve(), args.out.resolve()
    report = json.loads((original/"report.json").read_text())
    splits = {}
    for split in ("train", "proxy", "calibration", "frozen"):
        idx = original/f"{split}.jsonl"
        if digest(idx) != report[split]["sha256"]:
            raise ValueError("changed source proposals")
        splits[split] = list(rows(idx))
    verify_groups(splits)
    out.mkdir(parents=True, exist_ok=False)
    (out/"images").mkdir()
    parts = partition(args.data)
    pool = list(frames(args.data, "review", parts["review"], include_track_zero=track_zero(report)))
    seen = {row["image_sha256"] for k in ("train", "proxy") for row in splits[k]}
    rng = random.Random(42)
    occupied = defaultdict(list)
    summary = {}
    for key in ("calibration", "frozen"):
        replacements = []
        for item in splits[key]:
            src = original/item["image"]
            parent = group(Path(item["source_image"]).parent if item["source"] == "mot"
                           else Path(item["source_image"]))
            if (parent != item["group"] or parent not in parts["review"]
                    or item["image_sha256"] != digest(src)):
                raise ValueError(f"inconsistent source {src}")
            item["image"] = f"images/{item['id']}.jpg"
            image = read_image(src)
            if image.shape != (416, 416, 3):
                raise ValueError(f"wrong crop size {src}")
            if item["image_sha256"] in seen or flat(image):
                replacements.append(item)
            else:
                shutil.copyfile(src, out/item["image"])
                seen.add(item["image_sha256"])
                occupied[item["source_image"]].append(item["roi"])
        groups = {v["group"] for v in splits[key]}
        candidates = [f for f in pool if f.group in groups and min(f.width, f.height) >= 416]
        for item in replacements:
            for _ in range(1000):
                f = rng.choice(candidates)
                x, y = rng.randint(0, f.width-416), rng.randint(0, f.height-416)
                roi = x, y, x+416, y+416
                if any(iou(roi, b) > .30 for b in occupied[str(f.path)]):
                    continue
                boxes, masks = crop_labels(f.labels, f.ignored, roi)
                if boxes or masks:
                    continue
                image = read_image(f.path)[y:y+416, x:x+416]
                if flat(image):
                    continue
                path = out/item["image"]
                save_image(path, image)
                checksum = digest(path)
                if checksum in seen or flat(read_image(path)):
                    continue
                item.update(source=f.source, group=f.group, source_image=str(f.path), roi=roi,
                            kind="background", boxes=[], masks=[], anchor=None, cycle=None,
                            image_sha256=checksum)
                occupied[str(f.path)].append(roi)
                seen.add(checksum)
                break
            else:
                raise ValueError("cannot replace duplicate or low-information crop")
        idx = out/f"{key}.jsonl"
        write_rows(idx, splits[key])
        summary[key] = dict(**distribution(splits[key]), sha256=digest(idx),
                            replaced=[r["id"] for r in replacements])
    verify_groups(splits)
    dump(out/"selection.json", dict(source_report=digest(original/"report.json"),
                                    status="requires_human_review", splits=summary))
    print(summary)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("dataset", "data", "out"):
        p.add_argument("--"+arg, type=Path, required=True)
    select(p.parse_args())
