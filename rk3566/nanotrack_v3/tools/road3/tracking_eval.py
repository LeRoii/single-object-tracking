"""Score one paced RK3588 offline replay. No camera, command output or acceptance gate."""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path

from verify_detector_manifest import load_and_verify_manifest
from . import concurrent as ac, vehicle
from .benchmark import BASE, VIDEO, fields, keyed, single, stats
from .geometry import center, iou
from .io_utils import digest, dump, rows
from .temporal_calibration import CARS

MODEL = "37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0"
LABELS = "77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2"
FLAT = "937925f75a5e7eb41802789fe12359909a2f5b8294bac0b11b5fb37179af7858"
STAGED = "82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254"
MATCH, SEVERE = .45, .10
STATES = ("visible", "partial_occlusion", "full_occlusion", "out_of_view", "unlabeled")


def truth(root, path):
    """Rebuild the canonical trace from the original annotations before using it."""
    if digest(path/"identity.json") != CARS or digest(root/"1.mp4") != VIDEO:
        raise ValueError("wrong vehicle data or video")
    info, ev = vehicle.verify(path), vehicle.evaluator()
    if (digest(ev.FULL_OBJECT_OVERLAY_PATH) != vehicle.OVERLAY
            or ev.MIN_OBSERVATION_VISIBLE_FRAME_IOU != MATCH):
        raise ValueError("different overlay or evaluation rule")
    trace, targets = list(rows(path/"trace.jsonl")), {}
    for name in vehicle.TARGETS:
        contract = ev.load_contract(root, name, vehicle.VERSION)
        expected = list(vehicle.trajectory(name, ev.load_truth(contract)))
        records = [r for r in trace if r["target"] == name]
        if (contract["identity"]["hashes"] != info["targets"][name]
                or records != json.loads(json.dumps(expected)) or len(records) != ac.FRAMES):
            raise ValueError("changed trajectory or label identity")
        targets[name] = records
    return targets


def bundle_identity(path):
    manifest = path/"detector-manifest.json"
    info = load_and_verify_manifest(manifest, expected_target="rk3588")
    hashes = dict(model=info["artifact"]["sha256"], manifest=digest(manifest),
                  labels=info["labels"]["sha256"])
    if hashes != BASE and not (hashes["model"] == MODEL and hashes["labels"] == LABELS
                               and hashes["manifest"] in (FLAT, STAGED)
                               and info["conversion"]["quantized"]):
        raise ValueError("expected original YOLOv8n 640 INT8 or VisDrone9 baseline")
    return dict(hashes, classes=str(info["class_count"])), info.get("thresholds")


def parse(stdout, stderr, expected, targets, *, controller_sha256=ac.CONTROLLER):
    lines, trace = stdout.splitlines(), stderr.splitlines()
    identity = fields("ID "+single(lines, "ASYNC_ID"))
    worker = fields("ID "+single(trace, "AI_DET_WORKER"))
    cores = [fields(line) for line in trace if line.startswith("REPLAY_CORE ")]
    detector_outputs = 9 if expected["classes"] == "9" else 6
    if Counter((int(c["inputs"]), int(c["outputs"]), int(c["core"]), int(c["rc"]))
               for c in cores) != Counter([(1, 1, 1, 0)]*2 + [(2, 2, 1, 0),
                                                              (1, detector_outputs, 0, 0)]):
        raise ValueError("missing or different RKNN core assignments")
    runtime, driver = single(lines, "ASYNC_RUNTIME"), single(lines, "ASYNC_DRIVER")
    required = dict(video=VIDEO, controller=controller_sha256, seeds=ac.SEEDS, host="0", pod="1",
                    tracker=ac.TRACKER["manifest.json"], rounds="1", stale_ms=str(ac.STALE), camera="off")
    if (any(identity.get(k) != v for meta in (required, expected) for k, v in meta.items())
            or not identity.get("opencv") or runtime == "ONNXRuntime" or driver == "x86 CPU"
            or worker["affinity_error"] != "0" or worker["requested_cpus"] != "4"):
        raise ValueError("wrong replay identity, engine or affinity")
    end = fields("END "+single(lines, "ASYNC_END"))
    n = ac.FRAMES * ac.TARGETS
    if int(end["frames"]) != n or int(end["maxrss_kib"]) <= 0:
        raise ValueError("wrong frame count or RSS")
    frames, raw = [keyed(lines, key, "id") for key in ("ASYNC_FRAME", "ASYNC_CALL")]
    ac.frame_intervals(frames, n)
    calls = ac.calls_by_id(trace, raw, frames, False)
    episodes = {}
    for index, name in enumerate(vehicle.TARGETS):
        start = index*ac.FRAMES+1
        if [float(raw[start][k]) for k in ("x", "y")] != targets[name][0]["roi"][:2]:
            raise ValueError("wrong initialization ROI for "+name)
        episode = [frames[i] for i in range(start, start+ac.FRAMES)]
        for j, r in enumerate(episode):
            if j and int(r["begin_us"])-int(episode[j-1]["begin_us"]) < 33333:
                raise ValueError("unexpected burst in paced episode "+name)
            if (r["target"] != name or r["control"] not in ("0", "1")
                    or r["source"] not in ("NONE", "OBSERVATION", "MOTION_SEARCH")
                    or r["hypothesis"] not in ("NONE", "MOTION", "DETECTOR")
                    or r["tier"] not in ("none", "weak", "strong")
                    or (r["tier"] != "none" and expected["manifest"] != STAGED)
                    or r["adopted"] not in (("0",) if j else ("0", "1"))
                    or not -1 <= int(r["class"]) < int(identity["classes"])
                    or min(float(r["w"]), float(r["h"])) <= 0):
                raise ValueError("invalid tracking record at id "+r["id"])
        episodes[name] = episode
    timing = ac.aggregate(frames, calls, 1, n, 1)
    for key, init in (("init_ms", True), ("all_noninit_ms", False)):
        timing[key] = stats([(int(r["end_us"])-int(r["begin_us"]))/1000
                             for r in frames.values() if (r["phase"] == "INIT") == init], 1)
    return episodes, dict(identity=identity, cores=cores, runtime=runtime, driver=driver, worker=worker,
                          maxrss_kib=int(end["maxrss_kib"]), timing=timing)


def score_frame(r, ref):
    box = vehicle.corners([float(r[k]) for k in ("x", "y", "w", "h")])
    state = ref["state"]
    if state == "visible" and ref["truth"] is None:
        state = "unlabeled"
    if state not in STATES or (ref["truth"] is not None) != (state == "visible"):
        raise ValueError("inconsistent truth state")
    result = dict(target=ref["target"], frame=ref["frame"], state=state, phase=r["phase"],
                  accepted=r["accepted"] == "1", observed=r["observed"] == "1",
                  reacquired=r["reacquired"] == "1", control=r["control"] == "1",
                  source=r["source"], hypothesis=r["hypothesis"], tier=r["tier"],
                  iou=None, begin_us=int(r["begin_us"]), end_us=int(r["end_us"]))
    if state == "visible":
        result["iou"] = iou(box, ref["truth"])
        result["center_px"] = math.dist(center(box), center(ref["truth"]))
    elif state == "partial_occlusion" and ref["partial_center"] is not None:
        result["partial_center_px"] = math.dist(center(box), ref["partial_center"])
    elif state in ("full_occlusion", "out_of_view") and ref["estimate_center"] is not None:
        result["estimated_center_px"] = math.dist(center(box), ref["estimate_center"])
    result["matched"] = (result["accepted"] and result["observed"] and
                         result["iou"] is not None and result["iou"] >= MATCH)
    return result


def returns(frames):
    """A partial-only gap, missing label or terminal disappearance is not a return."""
    events = []
    gap = active = None
    for r in frames:
        if r["state"] != "visible":
            active = None
            if r["state"] == "unlabeled":
                gap = None
            elif r["state"] in ("full_occlusion", "out_of_view"):
                if gap is None:
                    gap = dict(target=r["target"], first_hidden=r["frame"])
                gap.update(last_hidden=r["frame"], last_hidden_state=r["state"])
            continue
        if gap:
            active = dict(gap, visible=r["frame"], first_match=None, delay_frames=None,
                          delay_ms=None, within_30_frames=False)
            events.append(active)
            start_us = r["begin_us"]
            gap = None
        if active is not None and r["matched"]:
            delay = r["frame"] - active["visible"]
            active.update(first_match=r["frame"], delay_frames=delay, within_30_frames=delay < 30,
                          delay_ms=(r["end_us"]-start_us)/1000)
            active = None
    return events


def severe_runs(frames):
    """Contiguous severe localization failures, without inferring an identity switch."""
    runs = []
    for r in frames:
        if r["iou"] is None or r["iou"] >= SEVERE or not r["accepted"]:
            continue
        if not runs or runs[-1]["target"] != r["target"] or runs[-1]["last"]+1 != r["frame"]:
            runs.append(dict(target=r["target"], first=r["frame"], frames=0, control=0))
        runs[-1]["last"] = r["frame"]
        runs[-1]["frames"] += 1
        runs[-1]["control"] += int(r["control"])
    return sorted(runs, key=lambda item: -item["frames"])


def summarize(frames):
    summary = {}
    for state in STATES:
        group = [r for r in frames if r["state"] == state]
        counts = {k: sum(r[k] for r in group)
                  for k in ("accepted", "observed", "control", "reacquired")}
        counts["frames"] = len(group)
        for k in ("source", "phase", "tier"):
            counts[k] = dict(Counter(r[k] for r in group))
        for k in ("center_px", "partial_center_px", "estimated_center_px"):
            values = [r[k] for r in group if k in r]
            if values:
                counts[k] = stats(values, 1)
        if state == "visible" and group:
            counts.update(matched=sum(r["matched"] for r in group),
                          match_rate=sum(r["matched"] for r in group)/len(group),
                          iou=stats([r["iou"] for r in group], 1))
            accepted = [r["iou"] for r in group if r["accepted"]]
            counts.update(accepted_iou=stats(accepted, 1) if accepted else None,
                          accepted_below_match=sum(v < MATCH for v in accepted),
                          accepted_severe=sum(v < SEVERE for v in accepted),
                          control_severe=sum(r["control"] and r["iou"] < SEVERE for r in group))
        summary[state] = counts
    return summary


def evaluate(episodes, targets):
    all_frames, events, tracks = [], [], {}
    for name, episode in episodes.items():
        init = episode[0]
        if len(episode) != len(targets[name]):
            raise ValueError("incomplete episode")
        seed, *frames = [score_frame(r, ref) for r, ref in zip(episode, targets[name])]
        tracks[name] = dict(initialization=dict(adopted=init["adopted"] == "1",
                                                class_id=int(init["class"]), iou=seed["iou"]),
                            states=summarize(frames))
        all_frames.extend(frames)
        events.extend(returns(frames))
    tiers = {}
    for tier in ("none", "weak", "strong"):
        group = [r for r in all_frames if r["tier"] == tier]
        tiers[tier] = dict(frames=len(group), matched=sum(r["matched"] for r in group),
                           reacquired=sum(r["reacquired"] for r in group),
                           states=dict(Counter(r["state"] for r in group)),
                           hypotheses=dict(Counter(r["hypothesis"] for r in group)),
                           control=sum(r["control"] for r in group),
                           accepted=sum(r["accepted"] for r in group))
    inconsistencies = [r for r in all_frames if r["control"] != (r["source"] != "NONE")
                       or r["accepted"] != r["observed"]]
    return dict(tracks=tracks, states=summarize(all_frames), returns=events,
                recovered=sum(e["first_match"] is not None for e in events),
                within_30_frames=sum(e["within_30_frames"] for e in events),
                severe_accepted_runs=severe_runs(all_frames), tiers=tiers,
                reacquisitions=[r for r in all_frames if r["reacquired"]],
                hidden_alerts=[r for r in all_frames if r["state"] in ("full_occlusion", "out_of_view")
                               and (r["accepted"] or r["control"] or r["reacquired"])],
                flag_inconsistencies=inconsistencies)


def run(a):
    targets = truth(a.root, a.vehicle)
    identity, thresholds = bundle_identity(a.bundle)
    if a.tracker and any(digest(a.tracker/k) != v for k, v in ac.TRACKER.items()):
        raise ValueError("changed tracker model or manifest")
    stdout, stderr = a.stdout.read_bytes(), a.stderr.read_bytes()
    episodes, run_info = parse(stdout.decode(errors="replace"), stderr.decode(errors="replace"),
                               dict(identity, binary=digest(a.binary)), targets)
    report = dict(**run_info, **evaluate(episodes, targets), thresholds=thresholds,
                  tracker_files=ac.TRACKER if a.tracker else None,
                  stdout_sha256=hashlib.sha256(stdout).hexdigest(),
                  stderr_sha256=hashlib.sha256(stderr).hexdigest(),
                  vehicle_identity_sha256=CARS, truth_version=vehicle.VERSION, promotion=False,
                  scope="RK3588 paced offline video, 10 independent single-target runs, no pod acceptance",
                  rules=dict(frame="zero based per car, initialization excluded from scores",
                             geometry="tracking_bbox only, visible IoU includes predictions, "
                                      "partial visible centers only, estimated errors auxiliary",
                             match="accepted and observed with visible IoU >= 0.45",
                             severe="accepted visible IoU < 0.10, not proof of identity switch",
                             recovery="first match in uninterrupted visible segment after hidden gap, "
                                      "delay_ms from first visible entry to matched callback exit",
                             timing="callback excludes decode and pacing, FPS includes both after init",
                             tiers="verification plan per frame, none includes motion and legacy frames",
                             control="algorithm flag only, no hardware commands"))
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("changed evaluation")
    else:
        dump(a.out, report)
    print(json.dumps({k: report[k] for k in ("states", "within_30_frames", "recovered", "tiers")},
                     sort_keys=True))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for k in ("stdout", "stderr", "root", "vehicle", "bundle", "binary", "out"):
        p.add_argument("--"+k, type=Path, required=True)
    p.add_argument("--tracker", type=Path)
    p.add_argument("--check-only", action="store_true")
    run(p.parse_args())
