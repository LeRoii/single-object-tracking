"""Split VisDrone by parent video, including the DET/MOT namespace collision."""
from collections import defaultdict
from dataclasses import dataclass
import hashlib
from pathlib import Path

from PIL import Image

from .geometry import Object, area, intersect, road_labels


@dataclass
class Frame:
    path: Path
    group: str
    source: str
    width: int
    height: int
    labels: list
    ignored: list
    cycles: list
    source_objects: tuple = ()
    rider_groups: dict = None


def group(path):
    return "visdrone/" + str(int(path.stem.split("_")[0].removeprefix("uav")))


def directory(data, task, split):
    return data / f"VisDrone2019-{task}" / f"VisDrone2019-{task}-{split}"


def partition(data):
    """DET train prefixes belong to train/proxy or quarantine, never review."""
    groups = {}
    for source in ("DET", "MOT"):
        for split in ("train", "val"):
            key = source, split
            ann = directory(data, *key)/"annotations"
            groups[key] = {group(p) for p in ann.glob("*.txt")}
            if not groups[key]:
                raise ValueError(f"missing annotations at {ann}")
    legacy = groups["DET", "train"]
    evaluation = (groups["DET", "val"] | groups["MOT", "val"]) - legacy
    # Exclude DET-val/MOT-train overlaps from training even when legacy saw them.
    pool = (legacy | groups["MOT", "train"]) - groups["DET", "val"] - groups["MOT", "val"]
    stable = sorted(pool, key=lambda g: hashlib.sha256(("road3-42/"+g).encode()).digest())
    proxy = set(stable[::10])
    return {"train": pool-proxy, "proxy": proxy, "review": evaluation,
            "quarantine": set.union(*groups.values())-pool-evaluation}


def object_row(values, track):
    x, y, w, h, score, category, _, occ = values
    return Object(category if score else 0, (x, y, x+w, y+h), track, occ)


def parse(path):
    for row in path.read_text(encoding="utf-8-sig").splitlines():
        if row.strip():
            yield list(map(int, row.rstrip(", ").split(",")))


def make_frame(path, parent, task, objects, neighbors=(), *, trace=False):
    with Image.open(path) as image:
        w, h = image.size
    kept = [o for o in objects if area(o.box)]
    riders = {} if trace else None
    labels, ignored, empty = road_labels(kept, neighbors, rider_groups=riders)
    bounds = 0, 0, w, h
    labels = [(c, intersect(b, bounds), t) for c, b, t in labels if area(intersect(b, bounds))]
    return Frame(path, parent, task, w, h, labels, ignored, empty,
                 tuple(kept) if trace else (), riders)


def track_zero(report):
    """Unversioned Road3 training sets omitted track 0 from temporal evidence."""
    enable = report.get("mot_track_zero", False)
    if type(enable) is not bool:
        raise ValueError("invalid MOT track-zero setting")
    return enable


def frames(data, partition_name, groups, *, trace=False, include_track_zero=True):
    split = "val" if partition_name == "review" else "train"
    root = directory(data, "DET", split)
    for path in sorted((root/"annotations").glob("*.txt")):
        if group(path) in groups:
            objects = [object_row(v, i) for i, v in enumerate(parse(path))]
            yield make_frame(root/"images"/(path.stem+".jpg"), group(path), "det", objects, trace=trace)

    root = directory(data, "MOT", split)
    for path in sorted((root/"annotations").glob("*.txt")):
        if group(path) not in groups:
            continue
        offsets = defaultdict(list)
        for frame, track, *v in parse(path):
            offsets[frame].append(object_row(v, track))
        for frame in sorted(offsets)[::15]:
            image = root/"sequences"/path.stem/f"{frame:07d}.jpg"
            # Keep original IDs in labels and anchors, including ID 0. Old
            # reports require the same neighbor evidence used to build them.
            near = [{o.track: o for o in offsets[n] if o.cat and (include_track_zero or o.track != 0)}
                    for n in (frame-5, frame-2, frame+2, frame+5) if n in offsets]
            yield make_frame(image, group(path), "mot", offsets[frame], near, trace=trace)
