"""Break down unmasked automatic proxy results using the original VisDrone classes."""
import argparse
from collections import Counter
import json
from pathlib import Path

from .evaluate import aligned, check_pair
from .geometry import area, crop_labels, fraction, intersect, iou, local_box, short
from .io_utils import digest, dump, read_image
from .metrics import eligible, greedy, proposals
from .refine import evidence, occupants
from .select import proxy
from .sources import frames, partition, track_zero
from .supplement import batches, predictions

# Use the source annotation categories. The released data has no distinct e-bike label.
SOURCE = {1: "pedestrian", 2: "other_person", 3: "bicycle", 4: "car", 5: "van",
          6: "truck", 7: "open_tricycle", 8: "covered_tricycle", 9: "bus", 10: "motor"}


def describe(frame, row):
    """Keep the order, clipping, truncation and ignore rules of the original proxy."""
    boxes, masks = crop_labels(frame.labels, frame.ignored, row["roi"])
    if (boxes != row["boxes"] or masks != row["masks"] or row["group"] != frame.group
            or row["source"] != frame.source):
        raise ValueError("changed source annotations or partition")
    items = {}
    for obj in frame.source_objects:
        if obj.cat in SOURCE:
            if obj.track in items:
                raise ValueError("ambiguous source track")
            items[obj.track] = obj
    out = []
    for c, box, track in frame.labels:
        if not crop_labels([(c, box, track)], [], row["roi"])[0]:
            continue
        item = items[track]
        tags = [SOURCE[item.cat]]
        if c == 1:
            members = frame.rider_groups[track]
            tags.append("multi_rider" if len(members) >= 2 else "single_rider")
        if c == 0 and item.cat == 1 and any(
                v.cat in (3, 7, 10) and area(intersect(v.box, box)) > 0
                for v in frame.source_objects):
            tags.append("pedestrian_touches_cycle")
        out.append(tags)
    return out


def vacant_proposals(frame, row):
    """Restrict the search to isolated bike boxes with room above the seat."""
    people = [(c, 1., b) for c, b, _ in frame.labels if c != 2]
    for b in frame.cycles:
        if not 16 <= short(b) <= 160 or fraction(b, row["roi"]) < 1:
            continue
        box = local_box(b, row["roi"])
        x, y, r, bottom = box
        if y < 1.2*(bottom-y) or x < .2*(r-x) or r+.2*(r-x) > 416:
            continue
        if (occupants(b, people) or any(fraction(b, v) > .10 for _, v, _ in frame.labels)
                or any(fraction(b, v) > .1 for v in frame.ignored if b != v)):
            continue
        yield b, box


def describe_all(root, data, records):
    groups = partition(data)["proxy"]
    if sorted(groups) != json.loads((root/"data-v2/groups.json").read_text())["proxy"]:
        raise ValueError("proxy parents changed")
    wanted = {row["source_image"] for row in records}
    include_zero = track_zero(json.loads((root/"data-v2/report.json").read_text()))
    sources = {str(f.path): f for f in frames(data, "proxy", groups, trace=True,
                                             include_track_zero=include_zero)
               if str(f.path) in wanted}
    if set(sources) != wanted:
        raise ValueError("unexpected proxy sources")
    entries = {}
    seen = set()
    for row in records:
        key = row["id"]
        f = sources[row["source_image"]]
        if key in entries or digest(root/"unmasked"/row["image"]) != row["image_sha256"]:
            raise ValueError("wrong proxy images")
        entry = dict(tags=describe(f, row), isolated=[])
        for b, box in vacant_proposals(f, row):
            source = (f.path, b)
            if source not in seen:
                entry["isolated"].append(box)
                seen.add(source)
        entries[key] = entry
    return entries


def prepare(root, data, out, check_only=False):
    records, sha = proxy(root/"data-v2", root/"unmasked")
    entries = describe_all(root, data, records)
    weights = [root/"weights"/name for name in ("yolo11m.pt", "yolo11m-pose.pt")]
    teacher = json.loads((root/"data-v2/report.json").read_text())["teacher"]
    for path, name in zip(weights, ("det", "pose")):
        if digest(path) != teacher[name]:
            raise ValueError("wrong teacher")
    todo = [r for r in records if entries[r["id"]]["isolated"]]
    if check_only:
        cache = json.loads(out.read_text())["teacher_cache"]
    else:
        from ultralytics import YOLO
        det, pose = (YOLO(w) for w in weights)
        cache = {}
        opts = dict(imgsz=640, conf=.12, iou=.50, half=False, rect=False, verbose=False, device="cpu")
        for group in batches(iter(todo), 2):
            crops = [read_image(root/"unmasked"/r["image"]) for r in group]
            objects = det.predict(crops, classes=[0, 1, 2, 3, 5, 7], **opts)
            humans = pose.predict(crops, **opts)
            for row, ds, ps in zip(group, objects, humans, strict=True):
                cache[row["id"]] = dict(det=predictions(ds), pose=predictions(ps, True))
    if set(cache) != {row["id"] for row in todo}:
        raise ValueError("missing cycle evidence")
    for row in todo:
        key = row["id"]
        entry = entries[key]
        entry["likely_vacant"] = [
            box for box in entry["isolated"] if evidence(
                dict(stratum="cycle", focus=box, boxes=row["boxes"], cycle=True),
                cache[key]["det"], cache[key]["pose"]) == "unoccupied_cycle"]
    result = dict(proxy_sha256=sha, teacher=teacher, teacher_cache=cache, entries=entries,
                  scope="unmasked automatic diagnostic", promotion=False, human_truth=False)
    if check_only:
        if json.loads(out.read_text()) != result:
            raise ValueError("changed subgroup evidence")
    else:
        dump(out, result)
    print(out, digest(out), len(todo), sum(len(v["isolated"]) for v in entries.values()),
          sum(len(v.get("likely_vacant", [])) for v in entries.values()))


def count(records, entries, legacy):
    counts, parents = {}, {}
    cycles = Counter()
    cases = []
    for record in records:
        key = record["id"]
        entry = entries[key]
        boxes = record["boxes"]
        candidates = proposals(record["raw"], legacy, [.25]*3)
        matches = {j: p for p, j in greedy(boxes, eligible(candidates, boxes, record["masks"])) if j >= 0}
        for j, (box, tags) in enumerate(zip(boxes, entry["tags"], strict=True)):
            for tag in tags:
                parents.setdefault(tag, set()).add(record["group"])
                stats = counts.setdefault(tag, Counter())
                priority = 32 <= short(box[1:]) <= 160
                stats.update(gt=1, tp=int(j in matches), priority=int(priority),
                             priority_tp=int(priority and j in matches))
                if box[0] == 1 and j in matches:
                    # Person predictions substantially contained in the predicted rider envelope.
                    stats["person_inside"] += int(any(
                        c == 0 and fraction(b, matches[j][2:]) >= .8 for c, _, *b in candidates))
        for kind in ("isolated", "likely_vacant"):
            for b in entry.get(kind, []):
                cycles[kind] += 1
                # The vehicle may occupy only the bottom of a predicted rider box.
                linked = [p for p in candidates if p[0] == 1 and fraction(b, p[2:]) >= .5
                          and iou(p[2:], b) >= .20]
                if linked:
                    cycles[kind+"_with_rider"] += 1
                    cases.append(dict(id=key, kind=kind, cycle=b, best=max(linked, key=lambda p: p[1])))
    for name, stats in counts.items():
        stats["parents"] = len(parents[name])
    return dict(groups={k: dict(v) for k, v in counts.items()}, cycles=dict(cycles), cases=cases)


def score(root, source, old, candidate, out, check_only=False):
    records, sha = proxy(root/"data-v2", root/"unmasked")
    info = json.loads(source.read_text())
    if (info["proxy_sha256"] != sha or info["scope"] != "unmasked automatic diagnostic"
            or info["human_truth"] is not False or set(info["entries"]) != {r["id"] for r in records}):
        raise ValueError("unexpected subgroup index")
    before, meta = aligned(records, sha, old, "proxy")
    after, model = aligned(records, sha, candidate, "proxy")
    check_pair(meta, model)
    result = dict(index_sha256=digest(source), legacy=meta, candidate=model,
                  reference=count(before, info["entries"], True),
                  current=count(after, info["entries"], False),
                  scope=info["scope"], human_truth=False, promotion=False)
    if check_only:
        if result != json.loads(out.read_text()):
            raise ValueError("changed subgroup report")
    else:
        out.parent.mkdir(parents=True, exist_ok=True)
        dump(out, result)
    print(out.name, digest(out), result["current"]["cycles"])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--data", type=Path, help="build groups from local source annotations")
    mode.add_argument("--index", type=Path, help="score using the previously created subgroup index")
    p.add_argument("--legacy", type=Path)
    p.add_argument("--candidate", type=Path)
    a = p.parse_args()
    if a.data:
        if a.legacy or a.candidate:
            p.error("cannot use model predictions when preparing groups")
        prepare(a.root, a.data, a.out, a.check_only)
    else:
        if not a.legacy or not a.candidate:
            p.error("provide both legacy and candidate predictions")
        score(a.root, a.index, a.legacy, a.candidate, a.out, a.check_only)
