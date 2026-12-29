"""Trace source attributes of the exact Road3 training and PTQ samples, without scoring."""
import argparse
from collections import Counter, defaultdict
from pathlib import Path

from . import CLASSES
from .io_utils import digest, dump, rows
from .metrics import SCALES, bucket
from .ptq import stratify
from .report import read, require
from .sources import directory, parse


def weather(path):
    values = path.read_text().strip().split(",")
    if len(values) != 10 or set(values) - {"0", "1"} or values[:3].count("1") != 1:
        raise ValueError(f"unexpected UAVDT attributes in {path}")
    return ("daylight", "night", "fog")[values[:3].index("1")]


def sequences(data, train, selected):
    base = data/"UAVDT/M_attr"
    paths = {}
    for path in sorted(base.glob("*/*_attr.txt")):
        key = path.stem.removesuffix("_attr").strip()
        if path.parent.name not in ("train", "test") or key in paths:
            raise ValueError("ambiguous UAVDT sequence attributes")
        paths[key] = path
    evidence = {}
    for row in train:
        if row["source"] != "uavdt":
            continue
        seq = Path(row["source_image"]).parent.name
        if seq not in paths or row["group"] != "uavdt/"+seq:
            raise ValueError("unattributed UAVDT frame")
        if seq not in evidence:
            path = paths[seq]
            evidence[seq] = dict(subset=path.parent.name, weather=weather(path),
                                 sha256=digest(path), attr=str(path), train=0, ptq=0)
        evidence[seq]["train"] += 1
        evidence[seq]["ptq"] += int(row["id"] in selected)
    return dict(schema_sha256=digest(base/"readme.txt"), sequences=evidence,
                counts={k: {field: {s: sum(v[k] for v in evidence.values() if v[field] == s)
                                    for s in sorted({item[field] for item in evidence.values()})}
                            for field in ("weather", "subset")} for k in ("train", "ptq")})


def visibility(data, samples):
    # Use the actual DET annotation row or MOT track of the crop anchor.
    # For a rider the source track is the cycle, not its occupants.
    by_file = defaultdict(list)
    for row in samples:
        src = row["source"]
        if src not in ("det", "mot") or row["anchor"] is None:
            continue
        file = Path(row["source_image"])
        base = directory(data, src.upper(), "train")/"annotations"
        path = base/((file.stem if src == "det" else file.parent.name)+".txt")
        by_file[path, src].append(row)
    counts, files = {c: Counter() for c in CLASSES}, {}
    for (path, src), items in sorted(by_file.items()):
        files[str(path)] = digest(path)
        records = {}
        for i, fields in enumerate(parse(path)):
            frame, track, *v = fields if src == "mot" else [0, i, *fields]
            if v[4] and v[5] in range(1, 11):
                if (frame, track) in records:
                    raise ValueError("duplicate VisDrone track")
                records[frame, track] = v
        for row in items:
            c, _, track = row["anchor"]
            frame = int(Path(row["source_image"]).stem) if src == "mot" else 0
            obj = records[frame, track]
            if obj[5] not in ((1, 2), (3, 7, 10), (4, 5, 6, 8, 9))[c] or obj[7] not in range(3):
                raise ValueError("unexpected anchor category or occlusion")
            counts[CLASSES[c]][str(obj[7])] += 1
    return dict(occlusion_by_anchor=counts, source_sha256=files)


def audit(root, data):
    source, ptq = root/"data-v2/train.jsonl", root/"ptq-v2/samples.jsonl"
    record = read(root/"audit-v2.json")
    meta = root/"ptq-v2/calibration.json"
    require(record["ptq"], index_sha256=digest(meta))
    require(read(meta), samples_sha256=digest(ptq), train_sha256=digest(source), count=1000)
    train = list(rows(source))
    samples = []
    for (category, row), q in zip(stratify(train), rows(ptq), strict=True):
        require(q, id=row["id"], group=row["group"], stratum=category, split="train")
        samples.append(row)
    selected = {r["id"] for r in samples}
    if len(selected) != 1000:
        raise ValueError("incomplete PTQ selection")
    size = {c: Counter() for c in CLASSES}
    for v in samples:
        for c, *box in v["boxes"]:
            size[CLASSES[c]][SCALES[bucket(box)]] += 1
    return dict(scope="original metadata only, not human labels or model performance",
                audit_sha256=digest(root/"audit-v2.json"), ptq_sha256=digest(meta),
                sources=Counter(v["source"] for v in samples), boxes=size,
                no_labels=sum(not v["boxes"] for v in samples),
                uavdt=sequences(data, train, selected), visdrone=visibility(data, samples))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for field in ("root", "data", "out"):
        p.add_argument("--"+field, type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    args = p.parse_args()
    result = audit(args.root.resolve(), args.data.resolve())
    if args.check_only:
        if read(args.out) != result:
            raise ValueError("changed sample attributes")
    else:
        dump(args.out, result)
    print(args.out, digest(args.out), result["uavdt"]["counts"],
          result["visdrone"]["occlusion_by_anchor"], result["boxes"])
