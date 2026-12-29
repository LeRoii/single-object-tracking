"""Locate accepted disjoint tracking boxes, including runs with no reacquisition event."""
import argparse
from collections import Counter
import csv
import math
from pathlib import Path
from statistics import mean

from . import replay, vehicle
from .geometry import center, iou
from .io_utils import digest, dump, rows
from .report import read, require


def box(row, prefix):
    x, y, w, h = [float(row[prefix+"_"+k]) for k in ("x", "y", "width", "height")]
    if not all(math.isfinite(v) for v in (x, y, w, h)) or w <= 0 or h <= 0:
        raise ValueError("invalid "+prefix+" box")
    return vehicle.corners((x, y, w, h))


def describe(frames):
    distances = [r["control_center_error_px"] for r in frames if r["control_center_error_px"] is not None]
    neighbors = {}
    for frame in frames:
        for name, overlap in frame["other_hits"].items():
            neighbors.setdefault(name, []).append(overlap)
    other = {name: dict(count=len(values), min_iou=min(values), mean_iou=mean(values))
             for name, values in neighbors.items()}
    return dict(start=frames[0]["frame"], end=frames[-1]["frame"], count=len(frames),
                control_valid=len(distances), control_sources=dict(Counter(r["source"] for r in frames)),
                other_visible_iou_ge_half=other,
                reacquired=[r["frame"] for r in frames if r["reacquired"]],
                mean_control_error_px=mean(distances) if distances else None,
                max_control_error_px=max(distances, default=None))


def inspect(records, trace, others=None):
    """Use measured visible frames. A disjoint result is a diagnostic, not proof of identity."""
    windows = []
    low, hidden = [], {"full_occlusion": [], "out_of_view": []}
    for i, (record, ref) in enumerate(zip(records, trace, strict=True)):
        if (ref["frame"] != i or record["frame_id"] != str(i) or record["schema_version"] != "17"
                or any(record[k] not in ("0", "1") for k in
                       ("accepted", "observation_valid", "control_valid", "reacquired"))):
            raise ValueError("invalid frame order, schema or flag")
        valid = record["control_valid"] == "1"
        source = record["control_source"]
        if not source or valid == (source == "NONE"):
            raise ValueError("control validity disagrees with source")
        if record["accepted"] != "1" or record["observation_valid"] != "1":
            continue
        state, target = ref["state"], ref["truth"]
        if target is None:
            if state in hidden:
                hidden[state].append(i)
            continue
        if state != "visible":
            raise ValueError("only use IoU on measured visible frames")
        tracking = box(record, "tracking")
        overlap = iou(tracking, target)
        if overlap < .45:
            low.append(i)
        if overlap > 0:
            continue
        distance = math.dist(center(target), center(box(record, "control"))) if valid else None
        if not windows or windows[-1][-1]["frame"] != i-1:
            windows.append([])
        other = {}
        for name, refs in (others or {}).items():
            if name == ref["target"]:
                continue
            neighbor = refs[i]
            if neighbor["state"] == "visible" and neighbor["truth"] is not None:
                match = iou(tracking, neighbor["truth"])
                if match >= .5:
                    other[name] = match
        windows[-1].append(dict(frame=i, source=source, control_center_error_px=distance,
                                reacquired=record["reacquired"] == "1", other_hits=other))
    return dict(below_045=low, hidden=hidden, disjoint=[describe(w) for w in windows])


def audit(root, directory):
    identity = vehicle.verify(root)
    report = read(directory/"report.json")
    require(report, promotion=False, manifest_sha256=digest(directory/"host-manifest.json"))
    require(report["identity"], video=identity["video"], truth=identity["truth_version"],
            evaluator=identity["evaluator_sha256"], overlay=identity["overlay"])
    if (report["scope"] not in (replay.SCOPE, replay.SIM_SCOPE)
            or set(report["targets"]) != set(vehicle.TARGETS)):
        raise ValueError("expected a ten-car host replay")
    trace = list(rows(root/"trace.jsonl"))
    grouped = {k: [r for r in trace if r["target"] == k] for k in vehicle.TARGETS}
    if any([r["frame"] for r in group] != list(range(271)) for group in grouped.values()):
        raise ValueError("incomplete or unordered truth")
    details = {}
    for name, item in report["targets"].items():
        path = directory/name/"frames.csv"
        require(item, truth=identity["targets"][name])
        require(item["files"], **{"frames.csv": digest(path)})
        with path.open() as stream:
            result = inspect(csv.DictReader(stream), grouped[name], grouped)
        hidden = sorted(i for group in result["hidden"].values() for i in group)
        require(item, below_045=result["below_045"], hidden_observations=hidden)
        details[name] = dict(result, frames_sha256=digest(path))
    windows = [w for data in details.values() for w in data["disjoint"]]
    return dict(scope="host replay, accepted observations only, no control output to hardware",
                board=False, promotion=False, report_sha256=digest(directory/"report.json"),
                trace_sha256=identity["trace_sha256"], onnx=report["onnx_sha256"],
                simulator=report.get("simulated_rknn_sha256"), targets=details,
                disjoint=sum(w["count"] for w in windows), longest=max((w["count"] for w in windows), default=0),
                disjoint_control_valid=sum(w["control_valid"] for w in windows),
                disjoint_reacquired=sum(len(w["reacquired"]) for w in windows))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "replay", "out"):
        p.add_argument("--"+key, type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    a = p.parse_args()
    result = audit(a.root, a.replay)
    if a.check_only:
        if read(a.out) != result:
            raise ValueError("changed disjoint observation analysis")
    else:
        a.out.parent.mkdir(exist_ok=True, parents=True)
        dump(a.out, result)
    print(a.out.name, digest(a.out), result["disjoint"], result["longest"],
          result["disjoint_control_valid"], result["disjoint_reacquired"])
