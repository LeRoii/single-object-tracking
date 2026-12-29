"""Score CSV output from any tracker against the seq8–12 packages.

Export a seed-only plan before inference. Record what the tracker actually
received, bind each CSV by SHA-256, then score. Input identities are declared by
the caller and actual execution needs separate evidence. See docs/road3-occlusion-scoring.md.
"""
import argparse
import csv
import hashlib
import io
import json
from pathlib import Path
import sqlite3
from statistics import mean

from . import passage_annotations as pa
from .io_utils import digest, dump
from .passage_annotations import require
from .tracking_boxes import box, observed

FORMAT = "road3-occlusion-csv-v1"
BOX = ("tracking_x", "tracking_y", "tracking_width", "tracking_height")
FLAGS = {"accepted", "observation_valid", "a8_available", "control_valid", "reacquired"}
TELEMETRY = {"a8": "a8_available", "control": "control_valid", "predicted": "control_source",
             "reacquired": "reacquired"}
BASES = {"local": "local_frame_id", "absolute": "frame_id", "ui": "ui_frame"}


def unique(pairs):
    result = {}
    for k, v in pairs:
        require(k not in result, f"duplicate key {k}")
        result[k] = v
    return result


def read_json(path):
    return json.loads(path.read_text(encoding="utf8"), object_pairs_hook=unique)


def plan(data, package, cases):
    """Export the fixed tracker input, excluding labels, state windows and neighbors."""
    manifest = pa.verified(data/"dataset-manifest.json", package["dataset-manifest.json"])
    videos = read_json(manifest)["videos"]
    clips = {}
    for key, (_, c) in cases.items():
        video = videos[str(c["seq"])]
        clips[key] = dict(video=video["name"], video_sha256=video["sha256"],
                          width=video["width"], height=video["height"], first_frame=c["start"],
                          last_frame=c["end"], init_bbox_xywh=c["xywh"])
    return dict(format=FORMAT, coordinates="source_xywh", dataset_sha256=package["dataset-manifest.json"],
                clips=clips)


def predictions(path, sha, refs, base):
    """Parse a complete ordered episode, including the unscored seed frame."""
    require(base in BASES, "unknown frame base")
    content = path.read_bytes()
    require(hashlib.sha256(content).hexdigest() == sha, f"changed predictions {path}")
    stream = csv.DictReader(io.StringIO(content.decode("utf-8-sig"), newline=""), strict=True)
    columns = set(stream.fieldnames or [])
    require({"frame_id", "accepted", *BOX} <= columns and "" not in columns and
            len(columns) == len(stream.fieldnames), f"missing or duplicate columns {path}")
    flags = FLAGS & columns
    rows = []
    for i, row in enumerate(stream):
        where = f"{path} row {i+2}"
        require(i < len(refs) and None not in row and None not in row.values(), f"bad row {where}")
        ref = refs[i]
        for field, attr in (("frame_id", BASES[base]), ("timestamp_us", "timestamp_us"), ("pts", "pts"),
                            ("ui_frame", "ui_frame"), ("local_frame_id", "local_frame_id")):
            if field in columns:
                require(row[field] == str(ref[attr]), f"{field} mismatch {where}")
        require(all(row[f] in ("0", "1") for f in flags), f"non-binary flag {where}")
        row.setdefault("observation_valid", row["accepted"])
        row.setdefault("control_valid", "0")
        row.setdefault("reacquired", "0")
        row.setdefault("control_source", "NONE")
        require(row["control_source"] in ("NONE", "OBSERVATION", "MOTION_SEARCH"),
                f"unknown control source {where}")
        valid = observed(row)
        if valid or any(row[k] for k in BOX):
            require(pa.valid_box(box(row, "tracking_", True)), f"invalid source box {where}")
        require(not valid or row["control_source"] != "MOTION_SEARCH",
                f"predicted box marked as observation {where}")
        require(row["reacquired"] != "1" or valid, f"return without observation {where}")
        rows.append(row)
    require(len(rows) == len(refs) > 1, f"incomplete predictions {path}")
    return rows, {k: col in columns for k, col in TELEMETRY.items()}


def measures(points, coverage):
    result = pa.stats(points)
    for group in result.values():
        for name, present in coverage.items():
            if not present:
                group[name] = None
    return result


def episode(rows, refs, draft, coverage):
    points = [pa.measurement(row, ref, row.get("a8_available") == "1", draft)
              for i, (row, ref) in enumerate(zip(rows, refs, strict=True)) if i]
    events = pa.events(points)
    for event in events:
        if not coverage["a8"]:
            event["a8"] = None
        if not coverage["reacquired"]:
            event["internal_return"] = None
    return points, events


def score(labels, request, submission, draft, videos=None):
    result = read_json(submission)
    fields = {"plan", "algorithm_id", "config_id", "frame_base", "results"}
    require(isinstance(result, dict) and set(result) == fields, "invalid submission fields")
    require(pa.identity(result["plan"]) == pa.identity(request), "different inputs, seed or video")
    require(isinstance(result["results"], dict) and set(result["results"]) == set(labels),
            "missing or extra predictions")
    for name in ("algorithm_id", "config_id", "frame_base"):
        require(isinstance(result[name], str) and result[name].strip(), f"missing {name}")
    if videos:
        for name, expected in {(c["video"], c["video_sha256"]) for c in request["clips"].values()}:
            pa.verified(videos/name, expected)
    combined, runs, files = [], {}, set()
    coverage = None
    for key, refs in labels.items():
        item = result["results"][key]
        require(isinstance(item, dict) and set(item) == {"csv", "sha256"} and
                isinstance(item["csv"], str) and item["csv"].strip(), f"bad entry {key}")
        path = (submission.parent/item["csv"]).resolve()
        info = path.stat()
        key_id = info.st_dev, info.st_ino
        require(path.is_file() and key_id not in files, f"missing or reused file {path}")
        files.add(key_id)
        rows, fields = predictions(path, item["sha256"], refs, result["frame_base"])
        require(coverage is None or fields == coverage, "inconsistent telemetry across episodes")
        coverage = fields
        points, events = episode(rows, refs, draft, coverage)
        combined.extend(points)
        runs[key] = dict(reference_sha256=pa.identity(refs), stats=measures(points, coverage),
                         events=events, points=points)
    report = dict(submission=result, label_source="candidate" if draft else "reviewed",
                  formal_evaluation_authorized=False, identity_accuracy=None, split="development_only",
                  video_hashes_verified=bool(videos), exclude_initialization=True, telemetry=coverage,
                  summary=measures(combined, coverage), runs=runs)
    for point in combined:
        for name, available in coverage.items():
            if not available:
                point[name] = None
    return report


def paired_points(before, after):
    """Partition observations before comparing geometry on like-for-like frames."""
    groups = {s: [] for s in pa.STATES}
    for a, b in zip(before, after, strict=True):
        require((a["frame"], a["state"]) == (b["frame"], b["state"]), "different reference frames")
        groups[a["state"]].append((a, b))
    out = {}
    for state, pairs in groups.items():
        both = [(a, b) for a, b in pairs if a["accepted"] and b["accepted"]]
        gained = [b for a, b in pairs if not a["accepted"] and b["accepted"]]
        lost = [a for a, b in pairs if a["accepted"] and not b["accepted"]]
        info = dict(common=len(both), gained=len(gained), lost=len(lost),
                    missing_both=len(pairs)-len(both)-len(gained)-len(lost))
        if state in (pa.VISIBLE, pa.PARTIAL):
            field = "iou" if state == pa.VISIBLE else "error_px"
            for key, values in (("common_before", [a for a, _ in both]),
                                ("common_after", [b for _, b in both]),
                                ("gained", gained), ("lost", lost)):
                info[key+"_mean_"+field] = mean(p[field] for p in values) if values else None
        if state == pa.VISIBLE:
            def hit(p):
                return p["iou"] is not None and p["iou"] >= .5

            info.update(gained50=sum(not hit(a) and hit(b) for a, b in pairs),
                        lost50=sum(hit(a) and not hit(b) for a, b in pairs))
        out[state] = info
    return out


def comparison(before, after):
    """Both submissions were re-scored on the same plan and annotation snapshot."""
    pairs, all_a, all_b = {}, [], []
    for name, run in after["runs"].items():
        old = before["runs"][name]
        require(run["reference_sha256"] == old["reference_sha256"], "different annotations")
        a, b = old["points"], run["points"]
        pairs[name] = paired_points(a, b)
        all_a.extend(a)
        all_b.extend(b)
    return dict(baseline=before["submission"], baseline_summary=before["summary"],
                baseline_telemetry=before["telemetry"], summary=paired_points(all_a, all_b),
                runs=pairs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--data", type=Path, required=True)
    p.add_argument("--case", action="append", default=[], help="repeat for a subset, default all")
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--plan", type=Path, help="write tracker inputs without scores or target labels")
    action.add_argument("--report", type=Path, help="write new JSON")
    action.add_argument("--check", type=Path, help="verify existing report")
    ref = p.add_mutually_exclusive_group()
    ref.add_argument("--allow-draft", action="store_true")
    ref.add_argument("--projects", type=Path)
    p.add_argument("--submission", type=Path, help="manifest binding inputs and output CSV files")
    p.add_argument("--baseline", type=Path, help="also rescore a prior submission on identical frames")
    p.add_argument("--videos", type=Path, help="also verify source MOV hashes while scoring")
    args = p.parse_args()
    if args.plan:
        if args.submission or args.projects or args.allow_draft or args.videos or args.baseline:
            p.error("--plan accepts only --data and optional --case")
    elif not args.submission or not (args.projects or args.allow_draft):
        p.error("scoring requires --submission and either --projects or --allow-draft")
    try:
        package = pa.package_for(args.data)
        projects = args.projects.resolve() if args.projects else None
        labels, cases = pa.dataset(args.data, args.case, not projects, projects, package=package)
        request = plan(args.data, package, cases)
        if args.plan:
            dump(args.plan, request)
            print(len(cases), "inputs", digest(args.plan))
            return
        report = score(labels, request, args.submission, args.allow_draft, args.videos)
        if args.baseline:
            # The input plan is checked in both score calls. Video hashes only need one pass.
            old = score(labels, request, args.baseline, args.allow_draft)
            report["comparison"] = comparison(old, report)
        if args.report:
            dump(args.report, report)
        require(pa.identity(read_json(args.report or args.check)) == pa.identity(report), "changed report")
        print(report["label_source"], len(cases), "episodes", json.dumps(report["summary"], sort_keys=True))
        if args.baseline:
            print("paired", json.dumps(report["comparison"]["summary"], sort_keys=True))
    except (ValueError, KeyError, OSError, csv.Error, sqlite3.Error, OverflowError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
