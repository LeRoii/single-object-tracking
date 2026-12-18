"""Mine mistakes in the training partition only. No review or proxy image is scored."""
import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import random

import cv2

from .dataset import negative_windows, roi_around
from .geometry import (area, crop_labels, fraction, intersect, iou, local_box, short)
from .inference import Onnx
from .io_utils import digest, dump, read_image, rows, save_image, write_rows
from .sources import frames, partition, track_zero


def training_groups(data, dataset):
    path = dataset/"groups.json"
    report = json.loads((dataset/"report.json").read_text())
    if digest(path) != report["groups_sha256"] or digest(dataset/"train.jsonl") != report["train"]["sha256"]:
        raise ValueError("training provenance changed")
    groups = partition(data)
    if {k: sorted(v) for k, v in groups.items()} != json.loads(path.read_text()):
        raise ValueError("source membership changed")
    return groups["train"]


def candidates(data, dataset):
    groups = training_groups(data, dataset)
    rng = random.Random(3558)
    pool, used, tracks = defaultdict(list), defaultdict(list), Counter()
    for row in rows(dataset/"train.jsonl"):
        if row["split"] != "train":
            raise ValueError("unexpected non-training example")
        used[row["source_image"]].append(row["roi"])
        if row["source"] == "mot" and row.get("anchor"):
            c, _, track = row["anchor"]
            tracks[str(Path(row["source_image"]).parent), c, track] += 1
    include_zero = track_zero(json.loads((dataset/"report.json").read_text()))
    for f in frames(data, "train", groups, include_track_zero=include_zero):
        if f.group not in groups or min(f.width, f.height) < 416:
            continue
        # Limit crowded images to one proposal per stratum before global sampling.
        options = defaultdict(list)
        for c, b, track in f.labels:
            if not 15 <= short(b) <= 160:
                continue
            if f.source == "mot" and tracks[str(f.path.parent), c, track] >= 4:
                continue
            key = ("person", "rider", "vehicle")[c]
            if short(b) < 32:
                key += "_small"
            options[key].append((c, b, track))
        for b in f.cycles:
            if 18 <= short(b) <= 160:
                options["cycle"].append((None, b, None))
        if not options or rng.random() < .38:
            for roi, cycle in negative_windows(f, rng):
                if not cycle:
                    options["background"].append((None, roi, None))
        for key, objects in options.items():
            rng.shuffle(objects)
            for c, box, track in objects[:5]:
                roi = box if key == "background" else roi_around(f, box, rng)
                if fraction(box, roi) < .95 or any(iou(roi, v) >= .55 for v in used[str(f.path)]):
                    continue
                if key == "cycle":
                    # Near a retained person the cycle might be pushed, ridden or occluded.
                    if any(k != 2 and area(intersect(b, box)) for k, b, _ in f.labels):
                        continue
                    masks = [b for b in f.ignored if b != box]
                else:
                    masks = f.ignored
                boxes, masks = crop_labels(f.labels, masks, roi)
                focus = local_box(box, roi)
                if sum(area(m) for m in masks) > .35*416**2:
                    continue
                if key != "background" and any(fraction(focus, m) > .25 for m in masks):
                    continue
                pool[key].append(dict(source=f.source, source_image=str(f.path), group=f.group,
                                      roi=roi, boxes=boxes, masks=masks, focus=focus, stratum=key,
                                      cycle=box if key == "cycle" else None,
                                      anchor=(c, box, track) if c is not None else None))
                break
    count = Counter()
    for key, limit in (("cycle", 1500), ("person", 1100), ("rider", 800),
                       ("person_small", 920), ("rider_small", 620), ("vehicle", 400),
                       ("background", 600)):
        rng.shuffle(pool[key])
        for row in pool[key]:
            path, roi = row["source_image"], row["roi"]
            if any(iou(roi, other) >= .55 for other in used[path]):
                continue
            if count[key, row["group"]] >= max(25, limit//14):
                continue
            if row["source"] == "mot" and row["anchor"]:
                c, _, track = row["anchor"]
                t = str(Path(path).parent), c, track
                if tracks[t] >= 4:
                    continue
                tracks[t] += 1
            used[path].append(roi)
            count[key, row["group"]] += 1
            count[key] += 1
            yield row
            if count[key] >= limit:
                break


def fetch(item):
    x, y, r, b = item["roi"]
    image = read_image(item["source_image"])[y:b, x:r].copy()
    if image.shape != (416, 416, 3):
        raise ValueError("bad input crop")
    return image


def score(item, preds):
    """Use only the detector's errors to rank the original source annotations."""
    focus = item["focus"]
    if item["stratum"] == "background":
        return max((p[1] for p in preds), default=0.)
    if item["cycle"]:
        return max((p[1] for p in preds if p[0] in (0, 1)
                    and fraction(focus, p[2:]) >= .40), default=0.)
    cls = item["anchor"][0]
    best = max((p[1]*min(1., iou(focus, p[2:])/.75) for p in preds
                if p[0] == cls and iou(focus, p[2:]) >= .5), default=0.)
    return 1.-best


def run(args):
    cv2.setNumThreads(1)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    (out/"crops").mkdir()
    engine = Onnx(args.model, 3, args.threads)
    spec = list(candidates(args.data, args.dataset))
    print("pool", Counter(s["stratum"] for s in spec), flush=True)
    write_rows(out/"pool.jsonl", spec)
    results = []
    with ThreadPoolExecutor(max_workers=2) as workers:
        # Bounded prefetch also bounds the number of decoded images.
        for start in range(0, len(spec), 48):
            block = spec[start:start+48]
            for row, image in zip(block, workers.map(fetch, block)):
                path = out/"crops"/f"mine_{len(results):05d}.jpg"
                save_image(path, image)
                preds = [p for p in engine.predict(read_image(path)) if p[1] >= .08]
                results.append(dict(**row, image=str(path.relative_to(out)), image_sha256=digest(path),
                                    raw=preds, difficulty=score(row, preds)))
            if start % 480 == 0:
                print("scored", len(results), flush=True)
    write_rows(out/"scores.jsonl", results)
    info = dict(training_data=digest(args.dataset/"report.json"), source=str(args.model.resolve()),
                source_sha256=digest(args.model), scores_sha256=digest(out/"scores.jsonl"),
                pool_sha256=digest(out/"pool.jsonl"), samples=len(results),
                strata=dict(Counter(r["stratum"] for r in results)))
    dump(out/"mining.json", info)
    print(info)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for field in ("out", "data", "dataset", "model"):
        p.add_argument("--"+field, type=Path, required=True)
    p.add_argument("--threads", type=int, default=2)
    run(p.parse_args())
