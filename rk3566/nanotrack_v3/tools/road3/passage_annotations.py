"""Validate and evaluate the seq8–12 development clips.

The manifest is bound to raw decoded frame numbers. Historical labels are
read-only. Draft scoring requires explicit opt-in and never consumes edits.
Reviewed mode requires a whole selected episode in the working SQLite copy.
Neither mode certifies target identity or promotes a benchmark to acceptance.
"""
import argparse
from collections import defaultdict
from contextlib import closing
import csv
import hashlib
import itertools
import json
import math
from pathlib import Path
import shlex
import sqlite3
from statistics import mean, median
from types import SimpleNamespace

from . import tracking_boxes as boxes
from .geometry import iou
from .io_utils import digest, dump, rows
from .passage_data import (AUDIT, CHALLENGE, CHECK, DATA, HEIGHT, HOLDBACK,
                           QUEUE, RESERVE, TEMPORAL, VALIDATION, WIDTH)

VISIBLE, PARTIAL, HIDDEN, OUT, UNKNOWN = STATES = (
    "visible", "partial_occlusion", "full_occlusion", "out_of_view", "ambiguous")
CONFIRMED = {VISIBLE: "manual_confirmed_visible", PARTIAL: "manual_confirmed_partial_visible"}
PENDING = "needs_human_review"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verified(path, sha):
    require(digest(path) == sha, f"changed input {path}")
    return path


def valid_box(box):
    if not isinstance(box, (tuple, list)) or len(box) != 4:
        return False
    if any(type(v) not in (int, float) or not math.isfinite(v) for v in box):
        return False
    x, y, w, h = box
    return 0 <= x < x+w <= WIDTH+1e-6 and 0 <= y < y+h <= HEIGHT+1e-6


def reference(row, draft):
    """Select exactly one box semantics. Never fall back to a seed or estimate."""
    state = row["target_state"]
    require(state in STATES and row["annotation_policy_version"] == "1.1" and
            row["ground_truth_schema_version"] == "1.2", "invalid state or label policy")
    complete, part = row["target_bbox_xywh"], row["visible_bbox_xywh"]
    require(row["bbox_valid"] is (complete is not None) and
            row["visible_bbox_valid"] is (part is not None), "inconsistent validity flags")
    if draft:
        require(row["review_status"] == PENDING and row["identity_status"] == "ambiguous" and
                complete is part is row["estimated_bbox_xywh"] is None and
                row["estimate_available"] is False and row["bbox_source"] == "not_available",
                "mixed review status or nonempty truth in draft")
        box = row["candidate_bbox_xywh"]
        require(row["candidate_box_role"] == {VISIBLE: "full_object", PARTIAL: "visible_part"}.get(state)
                and (row["candidate_source"] in ("raw_image_keypoint", "pchip_in_state")
                     if state in CONFIRMED else row["candidate_source"] == "not_available"),
                "invalid candidate role or provenance")
    else:
        require(row["review_status"] == CONFIRMED.get(state, "manual_confirmed_no_bbox") and
                row["identity_status"] == ("ambiguous" if state == UNKNOWN else "certain"),
                f"unreviewed or uncertain reference at {row['episode_id']} F{row['frame_id']}")
        require(row.get("estimate_proposal_bbox_xywh") is None and
                row["estimate_available"] is (row["estimated_bbox_xywh"] is not None) and
                (state not in CONFIRMED or row["estimated_bbox_xywh"] is None),
                "invalid or unresolved estimate")
        require((complete is None or state == VISIBLE) and (part is None or state in CONFIRMED)
                and (state != VISIBLE or part == complete)
                and (state not in CONFIRMED or row["bbox_source"] == "human_confirmed"),
                "incompatible reviewed boxes")
        box = complete if state == VISIBLE else part
    require(valid_box(box) if state in CONFIRMED else box is None, "missing or invalid reference")
    return box


def selected_frames(path, ep, video):
    """Read one consistent SQLite snapshot, including edits still in WAL."""
    with closing(sqlite3.connect(path.as_uri()+"?mode=ro", uri=True)) as db:
        db.execute("BEGIN")
        info = json.loads(db.execute("SELECT info FROM video WHERE id=1").fetchone()[0])
        require(all(info[k] == video[k] for k in ("sha256", "width", "height", "frame_count")),
                "project video mismatch")
        args = (ep["episode_id"],)
        target = db.execute("SELECT target_id, category, target_scope, init_frame, init_box "
                            "FROM episodes WHERE id=?", args).fetchone()
        require(target and target[:4] == (ep["target_id"], "vehicle", "full_object", ep["init_frame"])
                and json.loads(target[4]) == ep["init_bbox_xywh"], "different project episode")
        data = []
        for fid, raw, revision in db.execute(
                "SELECT frame_id, data, revision FROM frames WHERE episode_id=? "
                "AND frame_id BETWEEN ? AND ? ORDER BY frame_id",
                (*args, ep["first_frame"], ep["last_frame"])):
            record = json.loads(raw)
            require(fid == record["frame_id"] and revision > 0,
                    f"{ep['target_id']} F{fid} unreviewed in {path}")
            data.append(dict(record, review_revision=revision))
        return data


def check_rows(records, ep, times, draft):
    require(len(records) == ep["frames"], "incomplete episode")
    for i, row in enumerate(records):
        t = ep["first_frame"] + i
        us, pts, crops = times[t]
        require((row["target_id"], row["episode_id"], row["frame_id"], row["local_frame_id"],
                 row["ui_frame"], row["timestamp_us"], row["pts"], row["raw_crop_sha256"]) ==
                (ep["target_id"], ep["episode_id"], t, i, t+1, us, pts, crops[ep["target_id"]]),
                f"misaligned annotation {ep['target_id']} F{t}")
        reference(row, draft)
        for neighbor in row["candidate_distractors"] if draft else row["distractors"]:
            require(valid_box(neighbor["bbox_xywh"]) and neighbor["distractor_id"] != ep["target_id"],
                    "bad distractor")


def index(data, video):
    times = []
    with verified(data/video["frame_index"], video["frame_index_sha256"]).open() as source:
        for t, row in enumerate(csv.DictReader(source)):
            pts, us = int(row["pts"]), int(row["timestamp_us"])
            require(int(row["frame_id"]) == t and int(row["ui_frame"]) == t+1 and
                    (pts > times[-1][1] if t else pts == 0) and us == round(pts*1e6/15360),
                    "invalid frame/PTS mapping")
            times.append((us, pts, dict(zip(row["cropped_targets"].split(),
                                             row["raw_crops_sha256"].split(), strict=True))))
    require(len(times) == video["frame_count"], "truncated source index")
    return times


def package_for(data):
    sha = digest(data/"dataset-manifest.json")
    for package in (DATA, QUEUE, TEMPORAL, CHECK, RESERVE, VALIDATION, HOLDBACK, AUDIT, CHALLENGE):
        if sha == package["dataset-manifest.json"]:
            return package
    raise ValueError(f"unknown dataset {data}")


def dataset(data, names, draft, projects, *, package=DATA):
    require(draft != bool(projects), "choose --allow-draft or --projects for fully reviewed episodes")
    for name, sha in package.items():
        verified(data/name, sha)
    manifest = json.loads((data/"dataset-manifest.json").read_text())
    episodes = json.loads((data/"annotations/episodes.json").read_text())
    extra = json.loads((data/"provenance/extras6.json").read_text())
    plan = json.loads((data/"provenance/passages.json").read_text())
    require(set(episodes) == set(plan["cases"]) | set(extra) and set(names) <= set(episodes)
            and len(names) == len(set(names)), "invalid or repeated episode selection")
    times = {n: index(data, v) for n, v in manifest["videos"].items()}
    labels, cases = {}, {}
    for k in names or episodes:
        ep = episodes[k]
        seq = str(ep["seq"])
        base = extra[k] if k in extra else plan["cases"][k]
        require((ep["target_id"], ep["first_frame"], ep["seq"], ep["init_bbox_xywh"]) ==
                (k, base["start"], base["seq"], base["xywh"]) and
                ep["frames"] == ep["last_frame"]-ep["first_frame"]+1 and
                base["end"] <= ep["last_frame"] < plan["videos"][seq]["frames"],
                f"inconsistent clip {k}")
        source = verified(data/ep["labels"], ep["frame_sha256"])
        records = list(rows(source)) if draft else selected_frames(
            projects/f"seq{seq}.sqlite", ep, manifest["videos"][seq])
        check_rows(records, ep, times[seq], draft)
        labels[k] = records
        cases[k] = (ep["replay_folder"], dict(base, end=ep["last_frame"]))
    return labels, cases


def measurement(row, ref, enabled, draft):
    state = ref["target_state"]
    box = reference(ref, draft)
    observed = boxes.observed(row)
    point = dict(frame=ref["frame_id"], state=state, accepted=observed, a8=enabled,
                 control=row["control_valid"] == "1", predicted=row["control_source"] == "MOTION_SEARCH",
                 reacquired=row["reacquired"] == "1", iou=None, error_px=None, nearer_neighbor=None,
                 keypoint=ref.get("candidate_source") == "raw_image_keypoint" if draft else None)
    if not observed or state == UNKNOWN:
        return point
    output = boxes.box(row, "tracking_", True)
    center = boxes.center(output)
    if state == VISIBLE:
        point["iou"] = iou(boxes.corners(output), boxes.corners(box))
    elif state == PARTIAL:
        point["error_px"] = math.dist(center, boxes.center(box))
    # A proximity flag for manual inspection only. Do not infer identity.
    limit = math.dist(center, boxes.center(box)) if box else math.inf
    for alt in ref["candidate_distractors"] if draft else ref["distractors"]:
        x, y, w, h = alt["bbox_xywh"]
        dist = math.dist(center, (x+w/2, y+h/2))
        if alt["same_class"] and x <= center[0] < x+w and y <= center[1] < y+h and dist < limit:
            limit, point["nearer_neighbor"] = dist, alt["distractor_id"]
    return point


def stats(points):
    vals = [p["iou"] for p in points if p["iou"] is not None]
    errs = sorted(p["error_px"] for p in points if p["error_px"] is not None)
    by_state = {}
    for state in STATES:
        sub = [p for p in points if p["state"] == state]
        by_state[state] = dict(frames=len(sub), missing=sum(not p["accepted"] for p in sub),
                               **{k: sum(p[k] for p in sub) for k in
                                  ("accepted", "a8", "control", "predicted", "reacquired")},
                               nearer_neighbor=sum(bool(p["nearer_neighbor"]) for p in sub))
    by_state[VISIBLE].update(matches50=sum(v >= .5 for v in vals),
                             mean_iou_observed=mean(vals) if vals else None)
    by_state[PARTIAL].update(median_error_px=median(errs) if errs else None,
                              mean_error_px=mean(errs) if errs else None,
                              p95_error_px=errs[math.ceil(len(errs)*.95)-1] if errs else None)
    return by_state


def events(points):
    """Report geometric recovery separately from internal confirmations."""
    output = []
    for state, group in itertools.groupby(range(len(points)), lambda i: points[i]["state"]):
        if state not in (HIDDEN, OUT):
            continue
        ids = list(group)
        segment = points[ids[0]:ids[-1]+1]
        after = list(itertools.takewhile(lambda p: p["state"] not in (HIDDEN, OUT),
                                         points[ids[-1]+1:]))

        def first(predicate):
            return next((p["frame"] for p in after if predicate(p)), None)

        def match(p):
            return p["iou"] is not None and p["iou"] >= .5

        output.append(dict(state=state, first=segment[0]["frame"], last=segment[-1]["frame"],
                           accepted=sum(p["accepted"] for p in segment),
                           a8=sum(p["a8"] for p in segment),
                           first_visible=first(lambda p: p["state"] in CONFIRMED),
                           first_full=first(lambda p: p["state"] == VISIBLE),
                           internal_return=first(lambda p: p["reacquired"]),
                           first_match50=first(match), first_three_match50=next(
                               (p["frame"] for i, p in enumerate(after[:-2])
                                if all(map(match, after[i:i+3]))), None)))
    return output


def identity(obj):
    return hashlib.sha256(json.dumps(obj, sort_keys=True, ensure_ascii=False,
                                     allow_nan=False).encode()).hexdigest()


def read_run(a, name, case, mode, d):
    from . import vehicle_passages as vp

    run, argv = vp.command(a, mode, name, case, d)
    hashes = vp.run_hashes(run)
    cfg = verified(Path(argv[2]), a.configs[mode])
    require(json.loads(run.with_suffix(".sha256.json").read_text()) == hashes and
            shlex.split(run.with_suffix(".command").read_text()) == argv, f"changed replay {run}")
    init, trace, _, active = vp.read_trace(a.adapter, cfg, run, case, d)
    return hashes, init, trace, active


def extend(a, cases, origin):
    """Launch only supplementary clips after the original suite is prepared."""
    from . import vehicle_passages as vp

    for name, (folder, case) in cases.items():
        if folder == "passages":
            continue
        a.out = a.runs/folder
        for mode, sha in a.configs.items():
            cfg = a.out/mode/"controller.conf"
            if not cfg.exists():
                cfg.parent.mkdir(exist_ok=True, parents=True)
                with cfg.open("xb") as stream:
                    stream.write((a.runs/"passages"/mode/"controller.conf").read_bytes())
            verified(cfg, sha)
            for d in (1, 2):
                job = (mode, name, case, d)
                run, _ = vp.command(a, *job)
                if not run.with_suffix(".sha256.json").exists():
                    vp.launch(a, job)
                read_run(a, name, case, mode, d)
    require(vp.inputs(a, vp.read_plan(a.plan)) == origin, "sources changed during replay")


def evaluate(a, labels, cases, origin):
    from . import vehicle_passages as vp

    paired, results, totals = {}, [], defaultdict(list)
    for name, (folder, case) in cases.items():
        a.out = a.runs/folder
        for d in (1, 2):
            for mode in a.configs:
                hashes, init, trace, active = read_run(a, name, case, mode, d)
                vp.check_initialization(paired, a.pair, name, case, mode, init)
                points = [measurement(r, ref, i in active, a.allow_draft)
                          for i, (r, ref) in enumerate(zip(trace, labels[name], strict=True)) if i]
                results.append(dict(name=name, mode=mode, delay=d, group=case["group"], init=init,
                                    files=hashes, stats=stats(points), events=events(points),
                                    neighbor_checks=[[p["frame"], p["nearer_neighbor"]]
                                                     for p in points if p["nearer_neighbor"]],
                                    reacquired=[p["frame"] for p in points if p["reacquired"]]))
                for subset in ("all", case["group"], f"seq{case['seq']}"):
                    totals[f"{mode}-{subset}-d{d}"].extend(points)
                if a.allow_draft:
                    totals[f"{mode}-keypoints-d{d}"].extend(p for p in points if p["keypoint"])
    return dict(summary={k: stats(points) for k, points in totals.items()}, runs=results,
                label_source="candidate" if a.allow_draft else "reviewed",
                formal_evaluation_authorized=False, identity_accuracy=None, split="development_only",
                exclude_initialization=True, output="accepted tracking_bbox", sources=origin,
                dataset=getattr(a, "package", DATA),
                reference_sha256={k: identity(v) for k, v in labels.items()})


def main():
    from . import vehicle_passages as vp

    p = argparse.ArgumentParser(description=__doc__)
    for key in ("data", "runs", "videos", "tracker", "artifacts"):
        p.add_argument("--"+key, type=lambda x: Path(x).resolve(), required=True)
    extra_data = p.add_mutually_exclusive_group()
    extra_data.add_argument("--queue", type=lambda x: Path(x).resolve(),
                            help="score only the queue clips with --data as the base replay plan")
    extra_data.add_argument("--temporal", type=lambda x: Path(x).resolve(),
                            help="score only the additional time intervals on the same videos")
    extra_data.add_argument("--audit", type=lambda x: Path(x).resolve(),
                            help="score the seven additional v95 audit intervals")
    extra_data.add_argument("--challenge", type=lambda x: Path(x).resolve(),
                            help="score the seven later intervals with overlapping traffic")
    extra_data.add_argument("--holdback", type=lambda x: Path(x).resolve(),
                            help="score the fourteen intervals added during v94")
    extra_data.add_argument("--validation", type=lambda x: Path(x).resolve(),
                            help="score the eight intervals collected after v93")
    extra_data.add_argument("--reserve", type=lambda x: Path(x).resolve(),
                            help="score the seven additional intervals reserved for v92")
    extra_data.add_argument("--postfreeze", type=lambda x: Path(x).resolve(),
                            help="score only the five clips labelled after the v90 freeze")
    ref = p.add_mutually_exclusive_group(required=True)
    ref.add_argument("--allow-draft", action="store_true")
    ref.add_argument("--projects", type=lambda x: Path(x).resolve())
    p.add_argument("--pair", choices=vp.PAIRS, default="v86-v87")
    p.add_argument("--case", action="append", default=[])
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--run-extra", action="store_true")
    action.add_argument("--report", type=Path)
    action.add_argument("--check", type=Path)
    args = p.parse_args()
    supplement, args.package = next(((path, package) for path, package in (
        (args.queue, QUEUE), (args.temporal, TEMPORAL), (args.postfreeze, CHECK),
        (args.reserve, RESERVE), (args.validation, VALIDATION), (args.holdback, HOLDBACK),
        (args.audit, AUDIT), (args.challenge, CHALLENGE)) if path), (None, DATA))
    labels, cases = dataset(supplement or args.data, args.case, args.allow_draft, args.projects,
                            package=args.package)
    a = SimpleNamespace(**vars(args), out=args.runs/"passages", batch=None, check_only=True,
                        plan=args.data/"provenance/passages.json",
                        binary=args.runs/"host/road3_host_replay",
                        adapter=args.runs/"debug/test_a8_adapter")
    plan, _, origin = vp.setup(a)
    if supplement:
        extra = json.loads((supplement/"provenance/passages.json").read_text())
        require(all(v == plan["videos"].get(n) for n, v in extra["videos"].items()),
                "different supplementary videos")
    if args.run_extra:
        extend(a, cases, origin)
        return
    result = evaluate(a, labels, cases, origin)
    require(vp.inputs(a, plan) == origin, "sources changed during evaluation")
    if args.report:
        dump(args.report, result)
    require(json.loads((args.report or args.check).read_text()) == json.loads(json.dumps(result)),
            "report changed")
    print(json.dumps({k: v for k, v in result["summary"].items() if "-all-" in k}, sort_keys=True))


if __name__ == "__main__":
    main()
