"""Audit split isolation and the exact PTQ inputs for a two-stage Road3 run."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path

import cv2
import numpy as np

from .dataset import distribution, verify_groups
from .inference import preprocess
from .io_utils import digest, dump, read_image, rows
from .ptq import stratify, validate
from .review import COUNTS, latest, locked, read_index
from .select import proxy
from .sources import group, partition, track_zero
from .train import verify_data


def source_identity(item, parts):
    """Reconstruct the parent from the source path, independent of the split index."""
    split, src, path = item["split"], item["source"], Path(item["source_image"])
    if src in ("det", "mot"):
        parent = group(path.parent if src == "mot" else path)
        eligible = split if split in ("train", "proxy") else "review"
        subset = "val" if eligible == "review" else "train"
        name = f"VisDrone2019-{src.upper()}-{subset}"
        if parent not in parts[eligible] or name not in path.parts:
            raise ValueError("source absent from the eligible VisDrone population")
    else:
        if src not in ("lasot", "uavdt", "uav123") or split != "train":
            raise ValueError("supplemental data is training only")
        parent = src+"/"+(path.parents[1] if src == "lasot" else path.parent).name
    if parent != item["group"]:
        raise ValueError("inconsistent source parent")
    return path


def census(splits, parts):
    verify_groups(splits)
    hashes, owners, stats = {}, {}, {}
    for key, records in splits.items():
        ids, windows = set(), set()
        tracks, groups = Counter(), Counter()
        for row in records:
            p = source_identity(row, parts)
            if p not in hashes:
                hashes[p] = digest(p)
            if owners.setdefault(hashes[p], key) != key:
                raise ValueError("identical original frame bytes across splits")
            window = p, tuple(row["roi"])
            if row["split"] != key or row["id"] in ids or window in windows:
                raise ValueError("wrong split, duplicate ID or repeated crop")
            windows.add(window)
            ids.add(row["id"])
            groups[row["group"]] += 1
            if row["source"] == "mot" and row.get("anchor"):
                c, _, track = row["anchor"]
                tracks[p.parent, c, track] += 1
        stats[key] = dict(**distribution(records), frames=len({p for p, _ in windows}),
                          negatives=sum(not v["boxes"] for v in records),
                          max_per_parent=max(groups.values()),
                          mot_anchor_tracks=len(tracks), max_per_mot_anchor=max(tracks.values(), default=0))
    h = hashlib.sha256()
    for p, sha in sorted(hashes.items()):
        h.update(f"{sha}  {p}\n".encode())
    return dict(paths=len(hashes), unique_original_sha256=len(owners),
                source_inventory_sha256=h.hexdigest(), splits=stats)


def check_ptq(directory, train, checksum):
    manifests = {s: validate(directory, s, checksum)[1] for s in (512, 640)}
    pixels = set()
    for row, (category, origin) in zip(rows(directory/"samples.jsonl"), stratify(train), strict=True):
        if (any(row[k] != origin[k] for k in ("id", "split", "group"))
                or row["stratum"] != category):
            raise ValueError("PTQ membership or order changed")
        x, y, r, b = origin["roi"]
        patch = read_image(origin["source_image"])[y:b, x:r]
        if patch.shape != (416, 416, 3) or int(patch.mean()) != row["brightness"]:
            raise ValueError("PTQ raw crop changed")
        pixels.add(hashlib.sha256(patch.tobytes()).hexdigest())
        for s in manifests:
            image = read_image(directory/str(s)/(row["id"]+".png"))
            if not np.array_equal(image[:, :, ::-1], preprocess(patch, s)[0]):
                raise ValueError("PTQ pixels differ from runtime preprocessing")
    return dict(sides=manifests, distinct_raw_patches=len(pixels),
                index_sha256=digest(directory/"calibration.json"))


def audit(root, data):
    original, train = root/"data-v1", root/"data-v2"
    review, plain = root/"review-v1", root/"unmasked"
    checks = {v.name: verify_data(v) for v in (original, train)}
    audit = json.loads((train/"report.json").read_text())
    parts = partition(data)
    teachers = dict(det=digest(root/"weights/yolo11m.pt"),
                    pose=digest(root/"weights/yolo11m-pose.pt"),
                    supplement=digest(root/"supplement/accepted.jsonl"))
    mining = root/"mining-v1/mining.json"
    selection = review/"selection.json"
    if (track_zero(audit) != track_zero(json.loads((original/"report.json").read_text()))
            or audit["teacher"] != teachers or audit["teacher_audit_sha256"] != digest(train/"teacher.jsonl")
            or audit["mining_sha256"] != digest(mining)
            or json.loads(mining.read_text())["training_data"] != checks["data-v1"]
            or str(original) != audit["original"] or audit["original_sha256"] != checks["data-v1"]
            or json.loads(selection.read_text())["source_report"] != checks["data-v1"]
            or digest(train/"groups.json") != audit["groups_sha256"]
            or {k: sorted(v) for k, v in parts.items()} != json.loads((train/"groups.json").read_text())
            or digest(original/"proxy.jsonl") != digest(train/"proxy.jsonl")):
        raise ValueError("unrelated data, teacher or selection")
    training = list(rows(train/"train.jsonl"))
    old = list(rows(original/"train.jsonl"))
    if old != training[:len(old)] or any(v["kind"] != "mined" for v in training[len(old):]):
        raise ValueError("mismatched training prefix or additions")
    sets = dict(train=training, proxy=list(rows(train/"proxy.jsonl")))
    status = {}
    for name in COUNTS:
        items, sha = read_index(review, name, images=True)
        sets[name] = items
        counts = Counter((latest(review, i) or {"status": "pending"})["status"] for i in items)
        checksum = locked(review, name)[2] if (review/("locked-"+name)).exists() else None
        status[name] = dict(states=dict(counts), proposals=sha, locked_truth=checksum)
    info = census(sets, parts)
    paired, paired_sha = proxy(train, plain)
    verify_groups({**sets, "proxy": paired})
    for a, b in zip(paired, sets["proxy"], strict=True):
        if (digest(plain/a["image"]) != a["image_sha256"]
                or a["source_image"] != b["source_image"]):
            raise ValueError("altered unmasked proxy")
    print("verified original frames", info["paths"], "and reviewed status", status, flush=True)
    quant = check_ptq(root/"ptq-v2", training, audit["train"]["sha256"])
    return dict(scope="input identity, not human label verification or scene similarity",
                datasets=checks, review_selection=digest(selection), review=status,
                unmasked_sha256=paired_sha, ptq=quant, **info)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "data", "out"):
        p.add_argument("--"+name, type=lambda v: Path(v).resolve(), required=True)
    args = p.parse_args()
    cv2.setNumThreads(1)
    report = audit(args.root, args.data)
    dump(args.out, report)
    print(report["unique_original_sha256"], report["ptq"]["distinct_raw_patches"], digest(args.out))
