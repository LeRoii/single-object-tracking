"""Harvest *training only* crops from incomplete local annotations.

A track is a proposal, never an exhaustive annotation. Require agreement
with COCO detection plus pose for people. Neutralize all secondary objects,
or discard the crop if a nearby object could change its meaning.
"""
import argparse
from collections import Counter, defaultdict
from itertools import islice
import math
from pathlib import Path
import random
import re

import cv2

from .geometry import area, associate, center, fraction, iou, short, union
from .io_utils import digest, dump, mask_uncertain, read_image, save_image, write_rows


def parse_box(line):
    values = [float(v) for v in line.rstrip().split(",")[:4]]
    if len(values) != 4 or not all(math.isfinite(x) for x in values):
        return None
    x, y, w, h = map(round, values)
    return (x, y, x+w, y+h) if min(w, h) >= 24 and min(w, h) <= 270 else None


def spaced(items, limit, rng, gap=15):
    order = list(items)
    rng.shuffle(order)
    used = []
    for index, value in order:
        if value and all(abs(index - other) >= gap for other in used):
            yield index, value
            used.append(index)
            if len(used) >= limit:
                break


def single_target(data, rng):
    for kind in ("bicycle", "motorcycle", "person", "bus", "truck", "car"):
        for seq in sorted((data/"LaSOT/LaSOTBenchmark"/kind).glob(kind+"-*")):
            lines = (seq/"groundtruth.txt").read_text().splitlines()
            valid = [list(map(int, (seq/f).read_text().strip().rstrip(",").split(",")))
                     for f in ("out_of_view.txt", "full_occlusion.txt")]
            proposals = [(i, parse_box(line)) for i, line in enumerate(lines, 1)
                         if all(i <= len(v) and v[i-1] == 0 for v in valid)]
            n = 35 if kind in ("bicycle", "motorcycle") else 12
            for i, b in spaced(proposals, n, rng, 24):
                yield "lasot", kind, seq.name, seq/"img"/f"{i:08d}.jpg", b
    root = data/"Dataset_UAV123_10fps/UAV123_10fps"
    for anno in sorted((root/"anno/UAV123_10fps").glob("*.txt")):
        match = re.fullmatch(r"(bike|car|person|truck)\d+", anno.stem)
        if not match:
            continue
        seq = root/"data_seq/UAV123_10fps"/anno.stem
        lines = anno.read_text().splitlines()
        if len(list(seq.glob("*.jpg"))) != len(lines):
            continue  # no guessed offsets for split videos
        boxes = ((i, parse_box(line)) for i, line in enumerate(lines, 1))
        for i, b in spaced(boxes, 25 if match[1] == "bike" else 10, rng):
            yield "uav123", match[1], anno.stem, seq/f"{i:06d}.jpg", b
    root = data/"UAVDT"
    for anno in sorted((root/"UAV-benchmark-MOTD_v1.0/GT").glob("*_gt_whole.txt")):
        name = anno.stem.split("_")[0]
        candidates = defaultdict(list)
        for line in anno.read_text().splitlines():
            fields = line.split(",")
            if len(fields) != 9 or fields[6:8] != ["1", "1"]:
                continue
            b = parse_box(",".join(fields[2:6]))
            if b and 32 <= short(b) <= 160:
                candidates[int(fields[0])].append(b)
        for i, boxes in spaced(candidates.items(), 12, rng, 30):
            path = root/"UAV-benchmark-M"/name/f"img{i:06d}.jpg"
            yield "uavdt", "car", name, path, rng.choice(boxes)


def candidates(data, rng):
    for ds, kind, seq, path, b in single_target(data, rng):
        image = read_image(path)
        h, w = image.shape[:2]
        x, y = center(b)
        if min(h, w) < 416:
            continue
        left = min(max(0, round(x)-208+rng.randint(-48, 48)), w-416)
        top = min(max(0, round(y)-208+rng.randint(-48, 48)), h-416)
        roi = left, top, left+416, top+416
        if fraction(b, roi) < .95:
            continue
        anchor = (b[0]-left, b[1]-top, b[2]-left, b[3]-top)
        yield image[top:top+416, left:left+416].copy(), dict(
            source=ds, group=f"{ds}/{seq}", kind=kind, source_image=str(path),
            roi=roi, anchor=anchor)


def choose(kind, anchor, detections, poses):
    """Return positive label, ambiguous masks and confidence evidence, or None."""
    bikes = [d for d in detections if d[0] in (1, 3)]
    people = [d for d in detections if d[0] == 0]
    cars = [d for d in detections if d[0] in (2, 5, 7)]
    if kind in ("bicycle", "motorcycle", "bike"):
        # Some SOT tracks describe just the bicycle, others the entire rider.
        targets = [d for d in bikes if d[1] >= .47 and
                   (iou(d[2], anchor) >= .36 or fraction(d[2], anchor) >= .8)]
    elif kind == "person":
        targets = [d for d in people if d[1] >= .68 and iou(d[2], anchor) >= .54]
    else:
        targets = [d for d in cars if d[1] >= .64 and iou(d[2], anchor) >= .64]
    if len(targets) != 1:
        return None
    target = targets[0]
    box = target[2]
    taken = [target]
    coverage = []
    if target in bikes:
        members = [d for d in people if associate(d[2], box) >= .36]
        if len(members) not in (1, 2):
            return None
        for member in members:
            if member[1] < .50 or any(associate(member[2], b[2]) > .33
                                     for b in bikes if b != target):
                return None
            matches = [p for p in poses if iou(p[2], member[2]) >= .55
                       and p[1] >= .48 and p[3] >= 4 and p[4]]
            if len(matches) != 1:
                return None
            coverage.append(matches[0])
            taken.append(member)
            box = union(box, member[2])
        category = 1
    elif target in people:
        coverage = [p for p in poses if iou(p[2], box) >= .58 and p[1] >= .55 and p[3] >= 4]
        if len(coverage) != 1 or any(associate(box, b[2]) for b in bikes):
            return None
        category = 0
    else:
        category = 2
    if short(box) < 24 or min(*box[:2], 416-box[2], 416-box[3]) <= 1:
        return None
    masks = [d[2] for d in detections if d not in taken]
    masks.extend(p[2] for p in poses if p not in coverage)
    if any(fraction(b, box) > .30 or fraction(box, b) > .20 for b in masks):
        return None
    return [category, *box], masks, dict(detections=taken, poses=coverage)


def predictions(result, pose=False):
    out = []
    for i, (x, y, r, b, score, c) in enumerate(result.boxes.data.cpu().tolist()):
        box = tuple(round(v) for v in (x, y, r, b))
        if area(box) <= 0:
            continue
        if pose:
            keypoints = result.keypoints.data[i].cpu().tolist()
            points = sum(p[2] >= .4 for p in keypoints)
            has_hip = any(p[2] >= .35 for p in keypoints[11:13])
            out.append((int(c), score, box, points, has_hip))
        else:
            out.append((int(c), score, box))
    return out


def batches(it, size):
    while batch := list(islice(it, size)):
        yield batch


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("data", "det", "pose", "out"):
        parser.add_argument("--"+field, type=Path, required=True)
    parser.add_argument("--device", default="0")
    parser.add_argument("--batch", default=4, type=int)
    args = parser.parse_args()
    from ultralytics import YOLO
    det, pose = YOLO(args.det), YOLO(args.pose)
    cv2.setNumThreads(1)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    accepted = []
    stats = Counter()
    params = dict(device=args.device, imgsz=640, half=args.device != "cpu", conf=.12,
                  iou=.55, verbose=False, batch=args.batch, rect=False)
    for i, batch in enumerate(batches(candidates(args.data, random.Random(42)), args.batch)):
        images = [x[0] for x in batch]
        outputs = det.predict(images, classes=[0, 1, 2, 3, 5, 7], **params)
        keypoints = pose.predict(images, **params)
        for (image, meta), objects, humans in zip(batch, outputs, keypoints):
            stats[meta["source"]+"_examined"] += 1
            pick = choose(meta["kind"], meta["anchor"], predictions(objects),
                          predictions(humans, True))
            if not pick:
                continue
            obj, masks, support = pick
            masked = mask_uncertain(image, [obj], masks)
            if masked > .2:
                continue
            filename = f"extra_{len(accepted):05d}.jpg"
            save_image(out/filename, image)
            accepted.append(dict(**meta, support=support, boxes=[obj], image=filename,
                                 image_sha256=digest(out/filename), masked=masked))
            stats[f"{meta['source']}_class{obj[0]}"] += 1
        if i % 60 == 0:
            print(dict(stats), flush=True)
    write_rows(out/"accepted.jsonl", accepted)
    dump(out/"report.json", dict(stats=dict(stats), det=digest(args.det), pose=digest(args.pose),
                                 index=digest(out/"accepted.jsonl")))
    print(dict(stats))


if __name__ == "__main__":
    main()
