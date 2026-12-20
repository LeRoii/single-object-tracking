"""Same-binary seq1 trajectory comparisons without identity ground truth."""
import argparse
import csv
import json
import math
from pathlib import Path

from . import vehicle_seq_eval as seq
from .io_utils import dump


WINDOWS = ((760, 918), (809, 917), (1435, 1475), (2790, 2876), (1, 2876))
PROXY = "217a60e6d9700b7bb759b8118c95af90d4f4aeeef2342a450b83868cb113af30"
PROFILES = ("v81", "v82")


def interface_motion(samples, proxy, first, last):
    """Separate consecutive available steps from the first projection after a gap."""
    if any(r.rect0 is None or r.host_available is None for r in samples[1:]):
        raise ValueError("expected a complete rect0 trace for both profiles")
    centers = {i: seq.vd.interface_center(samples[i].rect0) for i in range(1, last+1)}
    steps = {i: math.dist(centers[i], centers[i-1]) for i in range(max(2, first), last+1)}
    available = [i for i in centers if samples[i].host_available]
    restore = []
    previous = None
    for i in available:
        if i >= max(2, first) and not samples[i-1].host_available:
            restore.append(dict(frame=i, rect0_center=list(centers[i]), previous_projection_px=steps[i],
                                last_available_frame=previous,
                                from_last_available_px=math.dist(centers[i], centers[previous])
                                if previous is not None else None))
        previous = i
    return dict(
        rect0_step_px=seq.displacement(steps),
        rect0_host_step_px=seq.displacement({i: d for i, d in steps.items()
                                            if samples[i-1].host_available and samples[i].host_available}),
        rect0_host_restore=restore,
        host_available=sum(i >= first for i in available),
        rect0_to_tracking_px=seq.displacement({i: math.dist(centers[i], samples[i].center)
                                                for i in range(first, last+1)}),
        rect0_to_proxy_px=seq.displacement({i: math.dist(centers[i], proxy[i])
                                           for i in range(first, last+1)}))


INTERFACE_RULES = ("A8 rect0 before host limiting, x + floor(w/2), y + floor(h/2). "
                   "Includes all non-init projections, even during search. Host steps use consecutive "
                   "available frames only. Restores list the previous projection and the offset across "
                   "the gap from the last available frame separately. No host consumption or servo evidence.")


def window(samples, history, proxy, first, last):
    if not (len(samples) == len(history) == len(proxy) and 1 <= first <= last < len(samples)):
        raise ValueError("invalid seq1 window or frame count")
    ids = range(first, last+1)
    steps = {i: math.dist(samples[i-1].center, samples[i].center) for i in ids}
    transitions = [i for i in ids if i > 1 and samples[i].accepted and not samples[i-1].accepted]
    reacquired = [i for i in ids if samples[i].reacquired]
    searching = [i for i in ids if samples[i].searching]
    takeover = [i for i in ids if samples[i].takeover]
    return dict(
        frames=len(ids), accepted=sum(samples[i].accepted for i in ids),
        control=sum(samples[i].control is not None for i in ids),
        searching=len(searching), search_spans=seq.spans(searching),
        takeover=len(takeover), takeover_spans=seq.spans(takeover),
        history_center_px=seq.displacement({i: math.dist(samples[i].center, history[i].center) for i in ids}),
        proxy_center_px=seq.displacement({i: math.dist(samples[i].center, proxy[i]) for i in ids}),
        control_to_proxy_px=seq.displacement({i: math.dist(samples[i].control, proxy[i])
                                              for i in ids if samples[i].control is not None}),
        control_to_tracking_px=seq.displacement({i: math.dist(samples[i].control, samples[i].center)
                                                 for i in ids if samples[i].control is not None}),
        tracking_step_px=seq.displacement(steps),
        control_step_px=seq.displacement({
            i: math.dist(samples[i-1].control, samples[i].control) for i in ids
            if samples[i-1].control is not None and samples[i].control is not None}),
        reaccepted=transitions, reaccepted_step_px=seq.displacement({i: steps[i] for i in transitions}),
        reacquired=reacquired, reacquired_step_px=seq.displacement({i: steps[i] for i in reacquired}))


def paired_replays(run, profiles=PROFILES, *, delay_id=None):
    # Use one validated input bundle for both profiles. seq.device binds each
    # log to the same binary, tracker, detector, video, seed file and pacing.
    payload = run/"payload"
    detector, _ = seq.ev.bundle_identity(payload/"v8")
    if detector["manifest"] != seq.ev.STAGED:
        raise ValueError("expected staged Road3 INT8")
    files = {"track": seq.file_info(payload/"track"),
             "seq-seeds.txt": seq.file_info(payload/"seq-seeds.txt", seq.SEEDS)}
    for name, sha in seq.ac.TRACKER.items():
        files["nano/"+name] = seq.file_info(payload/"nano"/name, sha)
    for key, name in (("model", "detector-rk3588-int8.rknn"), ("labels", "road3.txt"),
                      ("manifest", "detector-manifest.json")):
        files["v8/"+name] = seq.file_info(payload/"v8"/name, detector[key])
    common = dict(detector, binary=files["track"]["sha256"], seeds=seq.SEEDS,
                  tracker=seq.ac.TRACKER["manifest.json"])
    trajectories, logs = {}, {}
    for profile in profiles:
        files[profile] = seq.file_info(payload/(profile+".conf"), seq.controller_hash(profile))
        kwargs = {} if delay_id is None else {"delay_id": delay_id}
        trajectories[profile], logs[profile] = seq.device(run, 1, profile, common, **kwargs)
    if len({(v["runtime"], v["driver"], v["identity"]["opencv"]) for v in logs.values()}) != 1:
        raise ValueError("different RKNN, driver or OpenCV versions across seq1 replays")
    return trajectories, dict(files=files, logs=logs)


def evaluate(a):
    spec = seq.SEQUENCES[1]
    video = seq.file_info(a.videos/"seq1.mov", spec.video)
    history, source = seq.history(a.artifacts, 1)
    path = a.artifacts/"seq1-nanotrackv3-20261211/bboxes.csv"
    reference = seq.file_info(path, PROXY)
    with path.open() as stream:
        proxy = [seq.center(tuple(map(float, row))) for row in csv.reader(stream)]
    if len(proxy) != spec.frames or proxy[0] != history[0].center:
        raise ValueError("different seq1 reference frame count or seed")
    tight = getattr(a, "compare_tight", False)
    scale = getattr(a, "compare_scale", False) or tight
    profiles = ("v83", "v84") if tight else ("v82", "v83")
    delay = getattr(a, "delay_frame", None)
    if delay is not None and (not scale or not 1 <= delay < spec.frames-2):
        raise ValueError("invalid injection or missing --compare-scale or --compare-tight")
    if delay is not None:
        trajectories, identities = paired_replays(a.run, profiles, delay_id=delay+1)
    else:
        trajectories, identities = paired_replays(a.run, profiles) if scale else paired_replays(a.run)
    windows = {}
    for first, last in WINDOWS + (((370, 400), (1435, 1490)) if scale else ()):
        windows[f"{first}-{last}"] = {
            v: window(samples, history, proxy, first, last) for v, samples in trajectories.items()}
        if tight:
            for v, samples in trajectories.items():
                windows[f"{first}-{last}"][v].update(interface_motion(samples, proxy, first, last))
    report = dict(
        scope="Paired offline seq1 RK3588 replays. No accuracy or identity ground truth.",
        promotion=False, video=video, seed=list(spec.seed), history=source,
        position_reference=reference, **identities, windows=windows,
        rules=dict(
            frames="Zero-based inclusive decoded indices. No frame zero in counts.",
            center="Tracking centers in native pixels vs historical x86 ONNX replay and independent "
                   "NanoTrack centers. Both references are algorithm outputs.",
            step="Frame i is the step from i-1 to i, including entry into the window. Control steps "
                 "require two consecutive valid controls. Algorithm output only, no servo measurement.",
            search="Searching excludes temporary prediction takeovers. Counts are frames.",
            reaccepted="Accepted after an unaccepted frame, excluding initialization to frame 1. "
                       "Reacquired is the separate internal flag. Neither confirms target identity.",
            statistics="P95 is nearest-rank. Ties use the first maximum. A zero count has no peak. "
                       "Over 10 px is a review threshold only. Asynchronous arrival times may differ."))
    if tight:
        report["rules"]["rect0"] = INTERFACE_RULES
    return report


def run(a):
    report = evaluate(a)
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("changed seq1 window report")
    else:
        dump(a.out, report)
    for interval, versions in report["windows"].items():
        for profile, row in versions.items():
            step = row["tracking_step_px"]
            print(interval, profile, f"history_mean={row['history_center_px']['mean']:.2f}",
                  f"proxy_mean={row['proxy_center_px']['mean']:.2f}",
                  f"step_max={step['maximum']:.2f}@{step['peak_frame']}",
                  f"searching={row['searching']} takeover={row['takeover']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("run", "videos", "artifacts", "out"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--compare-scale", action="store_true", help="compare V8.2 with V8.3")
    profiles.add_argument("--compare-tight", action="store_true", help="compare V8.3 with V8.4")
    parser.add_argument("--delay-frame", type=int, help="verify an injected two-frame delivery at this index")
    run(parser.parse_args())
