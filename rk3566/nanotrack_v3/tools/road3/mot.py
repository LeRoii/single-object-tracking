"""Training-only holdout: three observations per unseen VisDrone MOT track, no tracking."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path

import cv2
import numpy as np

from . import CLASSES
from .evaluate import aligned, verify_backend
from .geometry import center, fraction, iou, local_box, road_labels, short
from .inference import Onnx
from .io_utils import digest, dump, read_image, rows, write_rows
from .metrics import proposals
from .predict import save


def windows(annotations, include_partial=False):
    """Prefer three clear observations. Keep light occlusion in a separate stratum."""
    from PIL import Image
    from .sources import group, object_row, parse
    seq = annotations.parents[1]/"sequences"/annotations.stem
    with Image.open(seq/"0000001.jpg") as image:
        width, height = image.size
    if min(width, height) < 416:
        return
    by_frame, ids, states = defaultdict(list), defaultdict(dict), {}
    for f, track, *v in parse(annotations):
        # This split uses track zero as a real object. Shift to positive IDs for temporal().
        obj = object_row(v, track+1)
        by_frame[f].append(obj)
        if obj.cat in range(1, 11):
            if track < 0 or obj.track in ids[f]:
                raise ValueError("missing or duplicate track")
            ids[f][obj.track] = obj
            if v[6] == 0 and v[7] in (0, 1):
                states[f, obj.track] = v[7]
    options = defaultdict(dict)
    for f in sorted(by_frame)[::1 if include_partial else 3]:
        near = [ids[n] for n in (f-5, f-2, f+2, f+5) if n in ids]
        if len(near) < 2:
            continue
        objects = by_frame[f]
        for c, b, k in road_labels(objects, near)[0]:
            if not 32 <= short(b) <= 160 or fraction(b, (0, 0, width, height)) != 1:
                continue
            members = [k]
            if c == 1:
                members += [o.track for o in objects if o.cat == 2 and fraction(o.box, b) == 1]
            state = max(states.get((f, i), 2) for i in members)
            if state > int(include_partial):
                continue
            options[c, k][f] = b, state
    eligible = Counter(k for (c, k), pos in options.items() if any(f+3 in pos and f+6 in pos for f in pos))
    for (c, k), positions in sorted(options.items()):
        starts = [f for f in positions if f+3 in positions and f+6 in positions]
        if not starts or eligible[k] != 1:
            continue
        clear = [f for f in starts if not any(positions[f+i][1] for i in (0, 3, 6))]
        starts = clear or starts
        triplet = []
        start = starts[len(starts)//2]
        for f in (start, start+3, start+6):
            previous = positions[max(start, f-3)][0]
            x, y = [min(max(math.floor(z-208+.5), 0), length-416)
                    for z, length in zip(center(previous), (width, height))]
            roi = [x, y, x+416, y+416]
            box, state = positions[f]
            if fraction(box, roi) != 1:
                break
            triplet.append(dict(group=group(annotations), sequence=seq.name, track=k-1, frame=f,
                                **(dict(partial=bool(state)) if include_partial else {}),
                                source_image=str(seq/f"{f:07d}.jpg"), roi=roi, target=c,
                                box=local_box(box, roi), width=width, height=height))
        if len(triplet) == 3:
            yield triplet


def independent(root, data):
    from .sources import partition
    audit = json.loads((root/"audit-v2.json").read_text())
    parts = partition(data)
    if {k: sorted(v) for k, v in parts.items()} != json.loads((root/"data-v2/groups.json").read_text()):
        raise ValueError("changed source partition")
    sources, crops = set(), set()
    for name in ("data-v2/train", "data-v2/proxy", "unmasked/proxy",
                 "review-v1/calibration", "review-v1/frozen"):
        for v in rows(root/(name+".jsonl")):
            sources.add(Path(v["source_image"]))
            crops.add(v["image_sha256"])
    hashes = {p: digest(p) for p in sources}
    joined = "".join(f"{sha}  {p}\n" for p, sha in sorted(hashes.items()))
    if hashlib.sha256(joined.encode()).hexdigest() != audit["source_inventory_sha256"]:
        raise ValueError("changed source inventory")
    return set.union(*parts.values()), set(hashes.values()), crops


def prepare(root, data, out, check_only=False, include_partial=False):
    from .sources import directory, group
    exclude, sources, crops = independent(root, data)
    inputs = sorted((directory(data, "MOT", "test-dev")/"annotations").glob("*.txt"))
    selected = [p for p in inputs if group(p) not in exclude]
    if not selected:
        raise ValueError("no independent sequences")
    if not check_only:
        (out/"images").mkdir(parents=True, exist_ok=False)
    records, trace, counts = [], [], Counter()
    for path in selected:
        for trial in windows(path, include_partial):
            for row in trial:
                name = f"mot_{len(trace):05d}"
                frame = read_image(row["source_image"])
                origin = digest(row["source_image"])
                x, y, r, b = row["roi"]
                if frame.shape != (row["height"], row["width"], 3) or origin in sources:
                    raise ValueError("MOT source overlap or dimensions changed")
                patch = frame[y:b, x:r]
                rel = "images/"+name+".png"
                if check_only:
                    if not np.array_equal(read_image(out/rel), patch):
                        raise ValueError("changed MOT crop")
                elif not cv2.imwrite(str(out/rel), patch, [cv2.IMWRITE_PNG_COMPRESSION, 1]):
                    raise OSError(rel)
                sha = digest(out/rel)
                if sha in crops:
                    raise ValueError("MOT crop seen in prior splits")
                trace.append(dict(**row, id=name, source_sha256=origin))
                records.append(dict(id=name, image=rel, image_sha256=sha))
            counts[CLASSES[trial[0]["target"]]] += 1
    if not all(counts[c] for c in CLASSES):
        raise ValueError("insufficient MOT classes")
    for file, values in (("mot.jsonl", records), ("trace.jsonl", trace)):
        if check_only:
            if list(rows(out/file)) != values:
                raise ValueError("changed MOT index or labels")
        else:
            write_rows(out/file, values)
    summary = dict(tracks=dict(counts), samples=len(records), parents=sorted({v["group"] for v in trace}),
                   sources={str(p): digest(p) for p in selected}, skipped=[p.name for p in inputs if p not in selected],
                   input_sha256=digest(out/"mot.jsonl"), trace_sha256=digest(out/"trace.jsonl"),
                   audit_sha256=digest(root/"audit-v2.json"))
    if include_partial:
        summary["partial_samples"] = [sum(v["target"] == c and v["partial"] for v in trace)
                                      for c in range(3)]
    if check_only:
        if read_identity(out) != summary:
            raise ValueError("MOT manifest changed")
    else:
        dump(out/"identity.json", summary)
    print(len(records), counts, digest(out/"identity.json"))


def read_identity(root):
    data = json.loads((root/"identity.json").read_text())
    if (digest(root/"mot.jsonl") != data["input_sha256"] or digest(root/"trace.jsonl") != data["trace_sha256"]
            or data["samples"] != 3*sum(data["tracks"].values())):
        raise ValueError("wrong MOT holdout identity")
    return data


def trials(trace, raw, old):
    if not trace or len(trace) % 3 or len(raw) != len(trace):
        raise ValueError("incomplete MOT triplets")
    seen = set()
    for start in range(0, len(trace), 3):
        first = trace[start]
        key = (first["sequence"], first["track"])
        if key in seen:
            raise ValueError("repeated physical track")
        seen.add(key)
        hits, partial = [], []
        for i in range(3):
            record, pred = trace[start+i], raw[start+i]
            if ((record["sequence"], record["track"]) != key or record["frame"] != first["frame"]+i*3
                    or record["id"] != pred["id"] or record["target"] != first["target"]):
                raise ValueError("MOT order or labels changed")
            dets = proposals(pred["raw"], old, [.25]*3)
            box = record["box"]
            boxes = [p[2:] for p in dets if p[0] == record["target"]]
            if record.get("partial"):
                # Diagnostic nearest same-class visible center. This cannot establish identity.
                diag = math.dist(box[:2], box[2:])
                partial.append(min((math.dist(center(box), center(b))/diag for b in boxes), default=None))
            else:
                hits.append(any(iou(box, b) >= .5 for b in boxes))
        yield dict(group=first["group"], sequence=key[0], track=key[1], first=first["frame"],
                   target=first["target"], hits=hits, partial=partial)


def aggregate(values):
    clear = [row for row in values if len(row["hits"]) == 3]
    histogram = [sum(sum(row["hits"]) == n for row in clear) for n in range(4)]
    partial = [d for row in values for d in row["partial"]]
    return dict(tracks=len(values), clear_triplets=len(clear), histogram=histogram,
                hits=sum(sum(row["hits"]) for row in values), visible=sum(len(row["hits"]) for row in values),
                partial=len(partial), center_within_quarter=sum(d is not None and d <= .25 for d in partial),
                all_three=histogram[3], at_least_two=sum(histogram[2:]))


def score(root, output, check_only=False):
    data = read_identity(root)
    samples, meta = aligned(list(rows(root/"mot.jsonl")), data["input_sha256"], output, "mot")
    verify_backend(meta)
    results = list(trials(list(rows(root/"trace.jsonl")), samples, meta["legacy"]))
    by_class = [aggregate([v for v in results if v["target"] == c]) for c in range(3)]
    if (meta["samples"] != data["samples"] or
            any(r["tracks"] != data["tracks"][k] for r, k in zip(by_class, CLASSES))):
        raise ValueError("unexpected track total")
    by_parent = {g: [aggregate([v for v in results if v["target"] == c and v["group"] == g])
                     for c in range(3)] for g in data["parents"]}
    result = dict(scope="training holdout, three sampled detections per track, no tracker or FP evidence",
                  human_truth=False, promotion=False, inputs=digest(root/"identity.json"), identity=meta,
                  trials=results, by_class=by_class, by_parent=by_parent)
    path = output/"report.json"
    if check_only:
        if json.loads(path.read_text()) != result:
            raise ValueError("changed MOT report")
    else:
        dump(path, result)
    if not check_only:
        print(digest(path), by_class)
    return result


def predict(a):
    info = read_identity(a.root)
    engine = Onnx(a.model, 9 if a.legacy else 3)
    a.out.mkdir(parents=True, exist_ok=False)
    values = []
    for r in rows(a.root/"mot.jsonl"):
        path = a.root/r["image"]
        if digest(path) != r["image_sha256"]:
            raise ValueError("wrong MOT pixels")
        values.append(dict(id=r["id"], image_sha256=r["image_sha256"], raw=engine.predict(read_image(path))))
    save(a.out, values, "mot", a.model, info["input_sha256"], a.legacy, engine.side, "onnx")
    score(a.root, a.out)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    commands = p.add_subparsers(dest="command", required=True)
    for key in ("prepare", "predict", "check"):
        sub = commands.add_parser(key)
        sub.add_argument("--root", type=lambda v: Path(v).resolve(), required=True)
        sub.add_argument("--out", type=lambda v: Path(v).resolve(), required=True)
        if key == "prepare":
            sub.add_argument("--data", type=lambda v: Path(v).resolve(), required=True)
            sub.add_argument("--check-only", action="store_true")
            sub.add_argument("--include-partial", action="store_true")
        elif key == "predict":
            sub.add_argument("--model", type=Path, required=True)
            sub.add_argument("--legacy", action="store_true")
    a = p.parse_args()
    cv2.setNumThreads(1)
    if a.command == "prepare":
        prepare(a.root, a.data, a.out, a.check_only, a.include_partial)
    elif a.command == "predict":
        predict(a)
    else:
        score(a.root, a.out, True)
