"""Compare identical visible target/frame pairs in three offline RK3588 replays."""
import argparse
import hashlib
import json
from pathlib import Path
from statistics import mean, median

from . import tracking_eval as ev
from .geometry import area
from .io_utils import digest, dump

MANIFESTS = {"old": ev.BASE["manifest"], "flat": ev.FLAT, "v8": ev.STAGED}


def visible_scores(episodes, targets):
    scores = {}
    for name, records in targets.items():
        for ref in records[1:]:
            if ref["truth"] is None:
                continue
            frame = episodes[name][ref["frame"]]
            row = ev.score_frame(frame, ref)
            row["area_ratio"] = float(frame["w"])*float(frame["h"])/area(ref["truth"])
            scores[name, ref["frame"]] = row
    return scores


def load(root, tag, targets, binary):
    identity, thresholds = ev.bundle_identity(root/"payload"/tag)
    if identity["manifest"] != MANIFESTS[tag]:
        raise ValueError("wrong detector for "+tag)
    out, err = [(root/"logs"/(tag+"."+ext)).read_bytes() for ext in ("stdout", "stderr")]
    episodes, meta = ev.parse(out.decode(errors="replace"), err.decode(errors="replace"),
                              dict(identity, binary=binary), targets)
    result = (root/(tag+".json")).read_bytes()
    report = json.loads(result)
    hashes = dict(stdout_sha256=hashlib.sha256(out).hexdigest(),
                  stderr_sha256=hashlib.sha256(err).hexdigest())
    expected = dict(**meta, **hashes, **ev.evaluate(episodes, targets), thresholds=thresholds,
                    vehicle_identity_sha256=ev.CARS, tracker_files=ev.ac.TRACKER,
                    truth_version=ev.vehicle.VERSION, promotion=False)
    if any(report.get(k) != v for k, v in expected.items()) or report["flag_inconsistencies"]:
        raise ValueError("inconsistent replay report for "+tag)
    source = dict(**hashes, report_sha256=hashlib.sha256(result).hexdigest(),
                  identity=meta["identity"], runtime=meta["runtime"], driver=meta["driver"])
    return visible_scores(episodes, targets), source


def summarize(before, after, keys):
    common = [k for k in keys if before[k]["accepted"] and after[k]["accepted"]]
    gained = sum(not before[k]["matched"] and after[k]["matched"] for k in keys)
    lost = sum(before[k]["matched"] and not after[k]["matched"] for k in keys)

    def side(rows):
        result = dict(matched=sum(rows[k]["matched"] for k in keys))
        for field in ("iou", "center_px", "area_ratio"):
            values = [rows[k][field] for k in common]
            result[field] = dict(mean=mean(values), median=median(values)) if values else None
        return result

    return dict(visible=len(keys), common_accepted=len(common), gained=gained, lost=lost,
                net=gained-lost, before=side(before), after=side(after))


def compare(before, after):
    if before.keys() != after.keys() or not before:
        raise ValueError("different visible target/frame pairs")
    tracks = {name: summarize(before, after, [k for k in before if k[0] == name])
              for name in sorted({name for name, _ in before})}
    return dict(**summarize(before, after, list(before)), tracks=tracks)


def run(a):
    targets = ev.truth(a.root, a.vehicle)
    payload = a.run/"payload"
    pinned = {"controller.conf": ev.ac.CONTROLLER, "async-seeds.txt": ev.ac.SEEDS, "1.mp4": ev.VIDEO,
              **{"nano/"+k: v for k, v in ev.ac.TRACKER.items()}}
    if any(digest(payload/k) != v for k, v in pinned.items()):
        raise ValueError("changed replay inputs")
    scores, sources = {}, {}
    binary = digest(payload/"track")
    for tag in MANIFESTS:
        scores[tag], sources[tag] = load(a.run, tag, targets, binary)
    if len({(s["runtime"], s["driver"], s["identity"]["opencv"]) for s in sources.values()}) != 1:
        raise ValueError("runtime versions differ")
    comparisons = {tag+"_vs_v8": compare(scores[tag], scores["v8"]) for tag in ("old", "flat")}
    report = dict(inputs=sources, vehicle_identity_sha256=ev.CARS, comparisons=comparisons,
                  scope="Offline replay, one video, no hardware control or promotion",
                  rules=dict(before="old or flat", after="v8 staged",
                             matched="all non-init fully visible frames, accepted and observed IoU >= 0.45",
                             geometry="only frames accepted by both runs, tracking_bbox area / truth area"))
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("changed paired results")
    else:
        dump(a.out, report)
    for name, result in comparisons.items():
        print(name, {k: v for k, v in result.items() if k != "tracks"})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "vehicle", "run", "out"):
        parser.add_argument("--"+key, type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    run(parser.parse_args())
