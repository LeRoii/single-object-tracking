"""Compare cached Toolkit predictions and isolated RK3588 probe output, offline."""
import argparse
import json
from pathlib import Path

import numpy as np

from .evaluate import aligned, verify_backend
from .geometry import iou
from .io_utils import digest, dump, read_image, rows
from .metrics import proposals


MODELS = {"v8": "yolov8n_refine_r1-640-int8", "n11": "yolo11n_refine-640-int8"}
CROPS = 50
FLOORS = [.25] * 3


def parse(text, expected, count=500, *, floor=.25, classes=3):
    """Only the first cycle has BOX lines. Subsequent cycles only expose counts."""
    if classes not in (3, 9) or not 0 <= floor <= 1:
        raise ValueError("invalid probe classes or score floor")
    # The probe prints five decimals. Reject e.g. 0.07999 for a floor of 0.08.
    min_score = round(floor, 5)
    info, frames, sizes = {}, [], []
    for line in text.splitlines():
        if not line:
            continue
        kind, *vals = line.split()
        if kind in ("IDENTITY", "API", "DRIVER", "OpenCV"):
            if kind in info or not vals:
                raise ValueError("invalid probe metadata")
            info[kind] = dict(v.split("=", 1) for v in vals) if kind == "IDENTITY" else " ".join(vals)
        elif kind == "ROW":
            i = len(sizes)
            if (len(vals) != 8 or int(vals[0]) != i or int(vals[1]) != i % CROPS
                    or not 0 <= int(vals[-1]) <= int(vals[-2])):
                raise ValueError("invalid probe row")
            sizes.append(int(vals[-1]))
            if i < CROPS:
                frames.append([])
        elif kind == "BOX":
            if not 0 < len(sizes) <= CROPS or len(vals) != 7 or int(vals[0]) != len(sizes)-1:
                raise ValueError("box outside first cycle")
            c = int(vals[1])
            score, x, y, w, h = map(float, vals[2:])
            if (c not in range(classes) or not min_score <= score <= 1 or not 0 <= x < x+w <= 416.0001
                    or not 0 <= y < y+h <= 416.0001):
                raise ValueError("invalid box")
            frames[-1].append([c, score, x, y, x+w, y+h])
    if set(info) != {"IDENTITY", "API", "DRIVER", "OpenCV"} or info["IDENTITY"] != expected:
        raise ValueError("probe identity mismatch")
    if (len(sizes) != count or len(frames) != CROPS
            or [len(boxes) for boxes in frames] != sizes[:CROPS]):
        raise ValueError("missing probe rows or boxes")
    info["row_count"] = count
    info["changed_repeat_counts"] = sum(n != sizes[i % CROPS] for i, n in enumerate(sizes))
    return frames, info


def match(host, pod):
    """Greedy same-class pairing by decreasing IoU, independent of confidence order."""
    edges = []
    for i, a in enumerate(host):
        for j, b in enumerate(pod):
            if a[0] == b[0]:
                overlap = iou(a[2:], b[2:])
                if overlap >= .5:
                    edges.append((-overlap, i, j))
    h, p, pairs = set(), set(), []
    for neg, i, j in sorted(edges):
        if i not in h and j not in p:
            pairs.append((-neg, host[i], pod[j]))
            h.add(i)
            p.add(j)
    return pairs, [v for i, v in enumerate(host) if i not in h], [v for j, v in enumerate(pod) if j not in p]


def compare(names, host, pod):
    if not names or len(names) != len(host) or len(names) != len(pod):
        raise ValueError("unequal probe and host lengths")
    pairs, frames = [], []
    for name, h, p in zip(names, host, pod):
        matched, h_only, p_only = match(h, p)
        pairs.extend(matched)
        frames.append(dict(id=name, host=len(h), pod=len(p), pairs=len(matched),
                           host_only=h_only, pod_only=p_only))
    result = dict(frames=frames, host=sum(map(len, host)), pod=sum(map(len, pod)), pairs=len(pairs),
                  equal_counts=sum(v["host"] == v["pod"] for v in frames),
                  fully_matched=sum(not v["host_only"] and not v["pod_only"] for v in frames),
                  iou90=sum(o >= .9 for o, _, _ in pairs),
                  score_crossings_050=sum((a[1] > .5) != (b[1] > .5) for _, a, b in pairs))
    for source, batch in (("host", host), ("pod", pod)):
        unmatched = [v for row in frames for v in row[source+"_only"]]
        result[source+"_by_class"] = [sum(v[0] == c for row in batch for v in row) for c in range(3)]
        result[source+"_unmatched"] = dict(count=len(unmatched),
                                          over_050=sum(v[1] > .5 for v in unmatched),
                                          under_035=sum(v[1] < .35 for v in unmatched))
    if pairs:
        for key, values in (("iou", [o for o, _, _ in pairs]),
                            ("absolute_score_delta", [abs(a[1]-b[1]) for _, a, b in pairs]),
                            ("max_corner_delta_px", [max(abs(x-y) for x, y in zip(a[2:], b[2:]))
                                                     for _, a, b in pairs])):
            result[key] = dict(mean=float(np.mean(values)), minimum=min(values),
                               median=float(np.median(values)), maximum=max(values),
                               p95=float(np.percentile(values, 95)))
    return result


def verify_inputs(pod, vehicle):
    selected = list(rows(pod/"selection.jsonl"))
    index = list(rows(vehicle/"vehicle.jsonl"))
    if len(index) != 2710 or selected != [index[53*i] for i in range(CROPS)]:
        raise ValueError("unexpected vehicle selection or sequence")
    with (pod/"payload"/"input.bgr").open("rb") as stream:
        for v in selected:
            path = vehicle/v["image"]
            if digest(path) != v["image_sha256"]:
                raise ValueError("vehicle crop digest mismatch")
            img = read_image(path)
            if img.shape != (416, 416, 3) or stream.read(img.nbytes) != img.tobytes():
                raise ValueError("probe pixels differ from simulator inputs")
        if stream.read(1):
            raise ValueError("extra BGR pixels")
    return selected, index


def run(pod, vehicle, rknn, out, check_only=False):
    selected, index = verify_inputs(pod, vehicle)
    sha = digest(vehicle/"vehicle.jsonl")
    payload = pod/"payload"
    result = dict(scope="first cycle only, fixed 416 BGR crops, no ground truth or controller",
                  pairing="greedy decreasing IoU >= 0.5 within class, XYXY coordinates",
                  crops=CROPS, vehicle_sha256=sha, selection_sha256=digest(pod/"selection.jsonl"))
    for name, tag in MODELS.items():
        cache = rknn/tag/"vehicle"
        samples, meta = aligned(index, sha, cache, "vehicle")
        if meta["legacy"] or meta["backend"] != "toolkit_in_memory" or meta["side"] != 640:
            raise ValueError("expected Road3 Toolkit cache")
        manifest = verify_backend(meta)
        folder = payload/name
        if (not manifest["conversion"]["quantized"] or manifest["thresholds"]["candidate"] != FLOORS
                or json.loads((folder/"detector-manifest.json").read_text()) != manifest
                or digest(folder/"detector-rk3588-int8.rknn") != meta["model_sha256"]
                or digest(folder/"road3.txt") != manifest["labels"]["sha256"]):
            raise ValueError("different host and pod model packages")
        identity = dict(binary=digest(payload/"probe"), input=digest(payload/"input.bgr"),
                        model=meta["model_sha256"], manifest=digest(folder/"detector-manifest.json"),
                        labels=digest(folder/"road3.txt"), core="0", nms="0.45",
                        candidates="0.25000,0.25000,0.25000")
        log = pod/(name+".1.log")
        boxes, info = parse(log.read_text(), identity)
        host = [proposals(samples[i*53]["raw"], False, FLOORS) for i in range(CROPS)]
        stats = compare([v["id"] for v in selected], host, boxes)
        result[name] = dict(probe=info, log_sha256=digest(log), simulator=meta, stats=stats)
        print(name, {k: v for k, v in stats.items() if k != "frames"}, info["changed_repeat_counts"])
    if check_only:
        if json.loads(out.read_text()) != result:
            raise ValueError("pod comparison changed")
    else:
        dump(out, result)
    print(out, digest(out))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("pod", "vehicle", "rknn", "out"):
        p.add_argument("--"+name, required=True, type=Path)
    p.add_argument("--check-only", action="store_true")
    run(**vars(p.parse_args()))
