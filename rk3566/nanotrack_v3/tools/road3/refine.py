"""Filter mined training windows with independent detectors and build a new dataset."""
import argparse
from collections import Counter
import json
from pathlib import Path
import shutil

import cv2
import yaml

from .dataset import distribution, verify_groups
from .geometry import area, associate, fraction, intersect, iou, union
from .io_utils import digest, dump, mask_uncertain, read_image, rows, save_sample, write_rows
from .mine import fetch, training_groups
from .supplement import batches, predictions
from .train import verify_data
from .sources import track_zero

# These are upper limits. Never fill a quota with unverified examples.
QUOTAS = dict(cycle=330, person=450, person_small=430, rider=350, rider_small=250,
              vehicle=170, background=100)


def occupants(box, humans):
    x, y, r, b = box
    # Include heads and torsos just above the bike. Exclude a nearby pusher too.
    zone = (x-.2*(r-x), y-1.2*(b-y), r+.2*(r-x), b)
    return any(fraction(p[2], zone) >= .15 or fraction(box, p[2]) >= .05 for p in humans)


def evidence(row, det, poses):
    """Return acceptance reason, or None if the original focus needs review."""
    focus = row["focus"]
    people = [d for d in det if d[0] == 0]
    bikes = [d for d in det if d[0] in (1, 3)]
    cars = [d for d in det if d[0] in (2, 5, 7)]
    if row["stratum"] == "background":
        return "empty" if not det and not poses and not row["boxes"] and not row["masks"] else None
    if row["cycle"]:
        if (occupants(focus, people+poses)
                or occupants(focus, [(c, 1., b) for c, *b in row["boxes"] if c != 2])
                or any(fraction(focus, b[1:]) > .1 for b in row["boxes"])):
            return None
        if any(d[1] >= .55 and iou(d[2], focus) >= .55 for d in bikes):
            return "unoccupied_cycle"
        return None
    c = row["anchor"][0]
    if [c, *focus] not in row["boxes"]:
        return None
    if c == 2:
        return "car" if any(s >= .42 and iou(b, focus) >= .5 for _, s, b in cars) else None
    if c == 0:
        if any(associate(focus, b[2]) >= .36 for b in bikes):
            return None
        if (any(p[1] >= .33 and iou(p[2], focus) >= .50 for p in people) or
                any(p[1] >= .33 and p[3] >= 4 and iou(p[2], focus) >= .50 for p in poses)):
            return "person"
        return None
    for bike in bikes:
        if bike[1] < .24 or fraction(bike[2], focus) < .62:
            continue
        for human in people:
            if (human[1] < .28 or associate(human[2], bike[2]) < .36 or
                    iou(union(human[2], bike[2]), focus) < .5):
                continue
            if any(other != bike and associate(human[2], other[2]) >= .36 for other in bikes):
                continue
            if row["source"] == "mot":
                return "rider_motion"
            if any(p[1] >= .25 and p[3] >= 4 and p[4] and iou(p[2], human[2]) >= .45 for p in poses):
                return "rider_pose"
    return None


def extra_masks(row, det, poses):
    # Do not expose an obvious, unlabeled secondary target as background.
    masks = list(row["masks"])
    for c, _, box, *_ in det + poses:
        if c in (1, 3) and row["cycle"] and iou(box, row["focus"]) >= .55:
            continue
        if any(fraction(box, t[1:]) >= .65 or iou(box, t[1:]) >= .45 for t in row["boxes"]):
            continue
        masks.append(list(box))
    return masks


def check_pool(args, root, prior):
    info = json.loads((root/"mining.json").read_text())
    if (info["training_data"] != prior or digest(root/"scores.jsonl") != info["scores_sha256"]
            or digest(info["source"]) != info["source_sha256"]
            or digest(root/"pool.jsonl") != info["pool_sha256"]):
        raise ValueError("wrong mining inputs")
    groups = training_groups(args.data, args.dataset)
    pool = list(rows(root/"scores.jsonl"))
    if len(pool) != info["samples"]:
        raise ValueError("incomplete scores")
    for v, origin in zip(pool, rows(root/"pool.jsonl"), strict=True):
        if (v["group"] not in groups or v["stratum"] not in QUOTAS
                or any(v[k] != origin[k] for k in origin)
                or digest(root/v["image"]) != v["image_sha256"]):
            raise ValueError("unexpected crop in mining index")
    return sorted(pool, key=lambda v: -v["difficulty"])


def filter_pool(args, out, pool):
    from ultralytics import YOLO
    det, pose = YOLO(args.det), YOLO(args.pose)
    options = dict(imgsz=640, conf=.12, iou=.50, half=args.device != "cpu",
                   batch=args.batch, rect=False, verbose=False, device=args.device)
    counts, parents = Counter(), Counter()
    accepted, audit = [], []
    for i, batch in enumerate(batches(iter(pool), args.batch)):
        todo = [v for v in batch if counts[v["stratum"]] < QUOTAS[v["stratum"]]]
        if not todo:
            continue
        crops = [read_image(args.mining/v["image"]) for v in todo]
        objects = det.predict(crops, classes=[0, 1, 2, 3, 5, 7], **options)
        humans = pose.predict(crops, **options)
        for row, ds, ps in zip(todo, objects, humans, strict=True):
            key, g = row["stratum"], row["group"]
            d, p = predictions(ds), predictions(ps, True)
            reason = evidence(row, d, p)
            audit.append(dict(image=row["image"], group=g, evidence=reason, objects=d, poses=p))
            if (not reason or counts[key] >= QUOTAS[key]
                    or parents[key, g] >= max(16, QUOTAS[key]//10)):
                continue
            masks = extra_masks(row, d, p)
            if (row["cycle"] and any(area(intersect(row["focus"], b)) for b in masks)):
                continue
            image = fetch(row)
            masked = mask_uncertain(image, row["boxes"], masks)
            if masked > .22:
                continue
            saved = save_sample(out, "train", f"hard_{len(accepted):05d}", image, row["boxes"])
            accepted.append({**{k: row[k] for k in ("source", "source_image", "group", "roi", "anchor",
                                                    "cycle", "stratum", "difficulty", "focus")},
                             **saved, "split": "train", "kind": "mined", "masks": masks,
                             "mined_image": row["image"], "evidence": reason, "masked": masked,
                             "augmentation": "identity", "brightness": round(float(image.mean()))})
            counts[key] += 1
            parents[key, g] += 1
        if i % 100 == 0:
            print(i, len(audit), dict(counts), flush=True)
    write_rows(out/"teacher.jsonl", audit)
    return accepted


def run(args):
    cv2.setNumThreads(1)
    out = args.out.resolve()
    src = args.dataset.resolve()
    prior = verify_data(src)
    meta = json.loads((src/"report.json").read_text())
    for name in ("det", "pose"):
        if digest(getattr(args, name)) != meta["teacher"][name]:
            raise ValueError("wrong teacher")
    pool = check_pool(args, args.mining, prior)
    out.mkdir(parents=True, exist_ok=False)
    # No hardlinks or inherited Ultralytics caches. Leave v1 immutable.
    for kind in ("images", "labels"):
        for split in ("proxy", "train"):
            shutil.copytree(src/kind/split, out/kind/split)
    for filename in ("proxy.jsonl", "groups.json"):
        shutil.copyfile(src/filename, out/filename)
    cfg = yaml.safe_load((src/"data.yaml").read_text())
    (out/"data.yaml").write_text(yaml.safe_dump(dict(cfg, path=str(out))))
    accepted = filter_pool(args, out, pool)
    if not accepted:
        raise ValueError("no verified new samples")
    train = [*rows(src/"train.jsonl"), *accepted]
    verify_groups(dict(train=train, proxy=rows(out/"proxy.jsonl")))
    write_rows(out/"train.jsonl", train)
    additions = dict(strata=dict(Counter(v["stratum"] for v in accepted)),
                     evidence=dict(Counter(v["evidence"] for v in accepted)),
                     difficulty_ge_05=dict(Counter(v["stratum"] for v in accepted
                                                   if v["difficulty"] >= .50)),
                     **distribution(accepted))
    report = dict(train=dict(**distribution(train), sha256=digest(out/"train.jsonl")),
                  proxy=meta["proxy"], groups_sha256=meta["groups_sha256"], teacher=meta["teacher"],
                  original=str(src), original_sha256=prior, additions=additions,
                  mining=str(args.mining.resolve()), mining_sha256=digest(args.mining/"mining.json"),
                  teacher_audit_sha256=digest(out/"teacher.jsonl"))
    if track_zero(meta):
        report["mot_track_zero"] = True
    dump(out/"report.json", report)
    print("verified", verify_data(out), additions, flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for field in ("det", "pose", "data", "dataset", "mining", "out"):
        p.add_argument("--"+field, type=Path, required=True)
    p.add_argument("--batch", type=int, choices=(1, 2, 4, 8), default=4)
    p.add_argument("--device", default="0")
    run(p.parse_args())
