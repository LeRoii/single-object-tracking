"""Build a deterministic, source-disjoint Road3 dataset from local files."""
from collections import Counter, defaultdict
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import random

import cv2
import numpy as np
import yaml

from . import CLASSES
from .geometry import area, center, crop_labels, fraction, intersect, iou, short
from .io_utils import digest, dump, mask_uncertain, read_image, rows, save_image, save_sample, write_rows
from .sources import frames, partition


def roi_around(frame, box, rng, jitter=False):
    size = min(frame.width, frame.height, rng.choice((320, 384, 512, 576)) if jitter else 416)
    x, y = center(box)
    offset = .41 if jitter else .18
    dx, dy = [rng.uniform(-offset, offset) * size for _ in range(2)]
    left = min(max(0, round(x - size/2 + dx)), frame.width - size)
    top = min(max(0, round(y - size/2 + dy)), frame.height - size)
    return left, top, left+size, top+size


def split_review(pool):
    """Stratify parent videos using available rider proposals, never predictions."""
    count = Counter()
    for f in pool:
        count[f.group] += sum(c == 1 and 32 <= short(b) <= 160 for c, b, _ in f.labels)
    groups = sorted(count, key=lambda g: (-count[g], g))
    return set(groups[1::3])


def targets(pool, rng):
    proposals = defaultdict(list)
    for index, frame in enumerate(pool):
        for c, box, track in frame.labels:
            if not 14 <= short(box) <= 280:
                continue
            # At most one typical (and one off-center) crop of a given object.
            proposals[c].append((not 32 <= short(box) <= 160, rng.random(), index, box, track))
    for values in proposals.values():
        values.sort(reverse=True)
    # Consider scarce riders before filling a frame with car crops.
    order = (1, 0, 2)
    while any(proposals.values()):
        for c in order:
            if proposals[c]:
                _, _, index, b, t = proposals[c].pop()
                yield index, c, b, t


def negative_windows(frame, rng, size=416):
    """Plausible empty bikes need a second independent check before use."""
    for cycle in frame.cycles:
        if not 16 <= short(cycle) <= 160:
            continue
        roi = roi_around(frame, cycle, rng)
        if any(area(intersect(b, roi)) for _, b, _ in frame.labels):
            continue
        if any(area(intersect(b, roi)) for b in frame.ignored if b != cycle):
            continue
        yield roi, cycle
    if min(frame.width, frame.height) < size:
        return
    boxes = [b for _, b, _ in frame.labels] + frame.ignored
    for _ in range(12):
        x, y = rng.randint(0, frame.width-size), rng.randint(0, frame.height-size)
        roi = x, y, x+size, y+size
        if not any(area(intersect(b, roi)) for b in boxes):
            yield roi, None
            break


def specs(pool, n, split, seed, extra=0, teachers=None):
    rng = random.Random(seed)
    training = split == "train"
    review = split in ("calibration", "frozen")
    remaining = Counter(background=round(n*.15), full=round(n*.15) if training else 0,
                        jitter=round(n*.20) if training else 0)
    remaining["roi"] = n-sum(remaining.values())-extra
    seen, tracks, family = defaultdict(list), Counter(), Counter()
    chosen = []

    def push(f, kind, roi, anchor=None, cycle=None):
        if any(iou(roi, b) >= (.3 if review else .62) for b in seen[f.path]):
            return False
        boxes, masks = crop_labels(f.labels, f.ignored, roi)
        if anchor is not None:
            c, b, track = anchor
            if fraction(b, roi) < .67 or short(intersect(b, roi)) < 8:
                return False
            if f.source == "mot":
                key = str(f.path.parent), c, track
                if tracks[key] >= (2 if review else 4):
                    return False
                tracks[key] += 1
        seen[f.path].append(roi)
        family[f.group] += 1
        chosen.append(dict(source=f.source, source_image=str(f.path), group=f.group, roi=roi,
                           boxes=boxes, masks=masks, kind=kind, anchor=anchor, cycle=cycle))
        remaining[kind] -= 1
        return True

    for kind in ("roi", "jitter"):
        for idx, c, b, track in targets(pool, rng):
            if remaining[kind] <= 0:
                break
            f = pool[idx]
            if (min(f.width, f.height) < 416 or
                    family[f.group] >= max(30, n*(.18 if review else .075))):
                continue
            roi = roi_around(f, b, rng, jitter=kind == "jitter")
            push(f, kind, roi, (c, b, track))
    shuffled = rng.sample(pool, len(pool))
    if remaining["full"]:
        for f in shuffled:
            if f.source == "det" and f.labels:
                push(f, "full", (0, 0, f.width, f.height))
            if remaining["full"] <= 0:
                break
    negatives = []
    for f in shuffled:
        for roi, cycle in negative_windows(f, rng):
            negatives.append((cycle is None, rng.random(), f, roi, cycle))
    ordered = sorted(negatives, key=lambda p: p[:2])
    if training and teachers:
        # Also recheck label-free windows: partial annotation is common in DET.
        ordered = verified_windows(ordered, teachers)
    for _, _, f, roi, cycle in ordered:
        if remaining["background"] <= 0:
            break
        if cycle is not None and not (review or training and teachers):
            continue
        push(f, "background", roi, cycle=cycle)
    if remaining["background"] and review:
        for f in shuffled:
            if min(f.width, f.height) < 416:
                continue
            for _ in range(10):
                x, y = rng.randint(0, f.width-416), rng.randint(0, f.height-416)
                roi = (x, y, x+416, y+416)
                if push(f, "context", roi):
                    remaining["context"] += 1
                    remaining["background"] -= 1
                    break
            if not remaining["background"]:
                break
    if any(remaining.values()):
        raise ValueError(f"{split} cannot meet quotas, remaining={remaining}")
    return chosen


def augment(image, rng, boxes):
    """Deterministic sensor degradations for a subset of displaced train crops."""
    kind = rng.choice(("identity", "blur", "motion", "dark", "jpeg", "occluder"))
    if kind == "blur":
        image = cv2.GaussianBlur(image, (5, 5), 1.1)
    elif kind == "motion":
        image = cv2.filter2D(image, -1, np.ones((1, 7), np.float32)/7)
    elif kind == "dark":
        image = cv2.convertScaleAbs(image, alpha=.53, beta=5)
    elif kind == "jpeg":
        ok, buf = cv2.imencode(".jpg", image, [cv2.IMWRITE_JPEG_QUALITY, 41])
        if not ok:
            raise ValueError("JPEG encode failed")
        image = cv2.imdecode(buf, 1)
    elif kind == "occluder" and boxes:
        _, x, y, r, b = rng.choice(boxes)
        y1 = y+round(.45*(b-y))
        y2 = y+round(.60*(b-y))
        if all(fraction(o[1:], (x, y1, r, y2)) < .24 for o in boxes):
            image[y1:y2, x:r] = rng.randrange(50, 180)
        else:
            kind = "identity"
    return image, kind


def render(out, split, item):
    i, spec = item
    src = read_image(spec["source_image"])
    x, y, right, bottom = spec["roi"]
    image = src[y:bottom, x:right].copy()
    name = f"{split}_{i:05d}"
    boxes = spec["boxes"]
    if split in ("calibration", "frozen"):
        filename = f"review/images/{name}.jpg"
        save_image(out/filename, image)
        return dict(**spec, split=split, id=name, image=filename, image_sha256=digest(out/filename))
    if spec["cycle"] is not None:
        # Only admitted after two independent teacher checks.
        spec["masks"] = []
    masked = mask_uncertain(image, boxes, spec["masks"])
    augmentation = "identity"
    if spec["kind"] == "jitter":
        image, augmentation = augment(image, random.Random(42+i), boxes)
    info = save_sample(out, split, name, image, boxes)
    return {**spec, **info, "split": split, "masked": masked, "augmentation": augmentation,
            "brightness": round(float(image.mean()))}

def verified_windows(ordered, teachers):
    from .supplement import batches, predictions
    detector, pose, device = teachers
    kwargs = dict(imgsz=640, iou=.5, conf=.12, verbose=False, rect=False, device=device,
                  half=device != "cpu")
    for batch in batches(iter(ordered), 4):
        images = []
        for _, _, f, roi, _ in batch:
            x, y, r, b = roi
            images.append(read_image(f.path)[y:b, x:r].copy())
        det = detector.predict(images, classes=[0, 1, 2, 3, 5, 7], **kwargs)
        people = pose.predict(images, **kwargs)
        for item, ds, ps in zip(batch, det, people):
            if len(ps.boxes):
                continue
            objects = predictions(ds)
            if any(c not in (1, 3) for c, _, _ in objects):
                continue
            if item[-1] is not None:
                _, _, _, (x, y, _, _), (l, t, r, b) = item
                if not any(s >= .55 and iou(box, (l-x, t-y, r-x, b-y)) >= .55
                           for _, s, box in objects):
                    continue
            yield item


def add_supplement(out, supplement, records):
    added = []
    for i, row in enumerate(records):
        path = supplement/row["image"]
        if digest(path) != row["image_sha256"]:
            raise ValueError(f"modified offline proposal {path}")
        image = read_image(path)
        saved = save_sample(out, "train", f"extra_{i:05d}", image, row["boxes"])
        added.append({**row, **saved, "kind": "roi", "split": "train",
                      "brightness": round(float(image.mean())), "augmentation": "identity"})
    return added


def verify_groups(splits):
    owners = {}
    for split, values in splits.items():
        for v in values:
            for key in ("group", "source_image", "image_sha256"):
                value = (key, v[key])
                if owners.setdefault(value, split) != split:
                    raise ValueError(f"leakage between {split} and {owners[value]} for {value}")


def distribution(values):
    return dict(samples=len(values), sources=dict(Counter(r["source"] for r in values)),
                parents=len({v["group"] for v in values}),
                kinds=dict(Counter(r["kind"] for r in values)),
                classes=dict(Counter(CLASSES[b[0]] for r in values for b in r["boxes"])),
                priority=dict(Counter(CLASSES[b[0]] for r in values for b in r["boxes"]
                                      if 32 <= short(b[1:]) <= 160)),
                empty_cycle_proposals=sum(bool(r.get("cycle")) for r in values),
                masked=sum(r.get("masked", 0) > 0 for r in values))


def run(args):
    cv2.setNumThreads(1)
    parts = partition(args.data)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    dump(out/"groups.json", {k: sorted(v) for k, v in parts.items()})
    (out/"review/images").mkdir(parents=True)
    track_options = dict(include_track_zero=not args.legacy_positive_tracks)
    review = list(frames(args.data, "review", parts["review"], **track_options))
    calibration = split_review(review)
    splits = {}
    for split, size, seed in (("calibration", 300, 43), ("frozen", 600, 44),
                              ("proxy", args.proxy, 45), ("train", args.train, 42)):
        train = split == "train"
        if split in ("calibration", "frozen"):
            pool = [f for f in review if (f.group in calibration) == (split == "calibration")]
        else:
            pool = list(frames(args.data, split, parts[split], **track_options))
            for kind in ("images", "labels"):
                (out/kind/split).mkdir(parents=True)
        print(f"selecting {split} from {len(pool)} frames", flush=True)
        if train:
            extra = list(rows(args.supplement/"accepted.jsonl"))
            if len(extra) > size // 4:
                raise ValueError("too many incomplete-source proposals for requested size")
            from ultralytics import YOLO
            teachers = (YOLO(args.det), YOLO(args.pose), args.device)
            todo = specs(pool, size, split, seed, len(extra), teachers)
        else:
            todo = specs(pool, size, split, seed)
        with ThreadPoolExecutor(max_workers=args.workers) as workers:
            rendered = list(workers.map(lambda pair: render(out, split, pair), enumerate(todo)))
        if train:
            rendered.extend(add_supplement(out, args.supplement, extra))
        if len(rendered) != size:
            raise ValueError("incorrect sample count")
        splits[split] = rendered
        write_rows(out/f"{split}.jsonl", rendered)
        print(split, distribution(rendered), flush=True)
    verify_groups(splits)
    report = {split: dict(**distribution(records), sha256=digest(out/f"{split}.jsonl"))
              for split, records in splits.items()}
    report["teacher"] = dict(det=digest(args.det), pose=digest(args.pose),
                             supplement=digest(args.supplement/"accepted.jsonl"))
    report["groups_sha256"] = digest(out/"groups.json")
    report["review_status"] = "unreviewed_proposals_only"
    if not args.legacy_positive_tracks:
        report["mot_track_zero"] = True
    (out/"data.yaml").write_text(yaml.safe_dump(dict(path=str(out), train="images/train",
                                                    val="images/proxy", names=list(CLASSES))))
    dump(out/"report.json", report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("data", "out", "supplement", "det", "pose"):
        parser.add_argument("--"+key, type=Path, required=True)
    parser.add_argument("--train", type=int, default=5200)
    parser.add_argument("--proxy", type=int, default=480)
    parser.add_argument("--workers", type=int, default=4)
    parser.add_argument("--device", default="0")
    parser.add_argument("--legacy-positive-tracks", action="store_true",
                        help="reproduce the first training set's positive-ID-only association")
    run(parser.parse_args())


if __name__ == "__main__":
    main()
