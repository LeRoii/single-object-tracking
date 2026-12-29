"""Build a short hard-negative fine-tune from existing training windows only."""
import argparse
from collections import Counter
import json
from pathlib import Path
import shutil

import cv2
import yaml

from .dataset import distribution, verify_groups
from .io_utils import digest, dump, read_image, rows, save_sample, write_rows
from .ptq import validate
from .train import verify_data


def crowd(row):
    return row["brightness"] < 85 and sum(b[0] == 0 for b in row["boxes"]) >= 3


def include(row, anchors, exclude):
    return (row["split"] == "train" and row["shape"] == [416, 416]
            and row["augmentation"] == "identity" and row["id"] not in exclude
            and (row["id"] in anchors or crowd(row)
                 or row.get("evidence") in ("empty", "unoccupied_cycle", "rider_motion", "rider_pose")
                 or (not row.get("masked") and bool(row["boxes"]))))


def variants(row, image):
    # Geometry stays fixed. Preserve every secondary object in the original window.
    if row.get("evidence") == "unoccupied_cycle":
        yield "cycle_dim", cv2.convertScaleAbs(image, alpha=.66)
        yield "cycle_bright", cv2.convertScaleAbs(image, alpha=1.16, beta=8)
        yield "cycle_blur", cv2.GaussianBlur(image, (5, 5), 1.2)
        yield "cycle_jpeg", cv2.imdecode(cv2.imencode(".jpg", image, [
            cv2.IMWRITE_JPEG_QUALITY, 45])[1], cv2.IMREAD_COLOR)
    elif crowd(row):
        yield "crowd_blur", cv2.GaussianBlur(image, (3, 3), .85)


def build(src, ptq, corrections, out):
    initial = verify_data(src)
    meta = json.loads((src/"report.json").read_text())
    if initial != "ca2b2a78322dae0eb43f626381490c663b478388bf1de63b58b6b319c6859ddd":
        raise ValueError("expected pinned data-v2")
    if digest(corrections) != "2d71b128a9f095935c2a867235bac15c28d579c322eeb5e6bf6505da3fcf503b":
        raise ValueError("expected MOT track-zero audit")
    audit = json.loads(corrections.read_text())["train"]
    if audit["index_sha256"] != meta["train"]["sha256"]:
        raise ValueError("wrong training index")
    exclude = {v["id"] for v in audit["changes"]}
    validate(ptq, 640, meta["train"]["sha256"])
    anchors = {v["id"] for v in rows(ptq/"samples.jsonl")}
    out.mkdir(parents=True, exist_ok=False)
    for folder in ("images", "labels"):
        shutil.copytree(src/folder/"proxy", out/folder/"proxy")
        (out/folder/"train").mkdir()
    shutil.copyfile(src/"proxy.jsonl", out/"proxy.jsonl")
    cfg = yaml.safe_load((src/"data.yaml").read_text())
    (out/"data.yaml").write_text(yaml.safe_dump(dict(cfg, path=str(out))))
    kept, extras = [], []
    for row in rows(src/"train.jsonl"):
        if not include(row, anchors, exclude):
            continue
        kept.append(row)
        shutil.copyfile(src/row["image"], out/row["image"])
        label = Path("labels/train")/(row["id"]+".txt")
        shutil.copyfile(src/label, out/label)
        if row.get("evidence") != "unoccupied_cycle" and not crowd(row):
            continue
        for name, image in variants(row, read_image(src/row["image"])):
            saved = save_sample(out, "train", f"v4_{len(extras):05d}", image, row["boxes"])
            extras.append(dict(row, **saved, origin=row["id"], augmentation=name,
                               brightness=round(float(image.mean()))))
    train = kept + extras
    verify_groups(dict(train=train, proxy=rows(out/"proxy.jsonl")))
    write_rows(out/"train.jsonl", train)
    report = dict(original=str(src), original_sha256=initial, excluded=sorted(exclude),
                  retained=len(kept), cycles=sum(v.get("evidence") == "unoccupied_cycle" for v in kept),
                  crowded=sum(crowd(v) for v in kept), ptq_sample_index=digest(ptq/"samples.jsonl"),
                  augmentations=dict(Counter(v["augmentation"] for v in extras)),
                  train=dict(**distribution(train), sha256=digest(out/"train.jsonl")), proxy=meta["proxy"])
    dump(out/"report.json", report)
    print(verify_data(out), report)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("src", "ptq", "corrections", "out"):
        p.add_argument("--"+key, type=Path, required=True)
    cv2.setNumThreads(1)
    build(**vars(p.parse_args()))
