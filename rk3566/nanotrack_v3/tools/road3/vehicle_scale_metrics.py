"""Compare consecutive seq1 box sizes and centers, without bridging invalid controls."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path

from . import vehicle_seq1_window as win, vehicle_seq_eval as seq
from .io_utils import dump


def control_changes(samples, first, last):
    velocity = {i: tuple(x-y for x, y in zip(samples[i].control, samples[i-1].control))
                for i in range(max(1, first-1), last+1)
                if samples[i].control is not None and samples[i-1].control is not None}
    lengths = [math.hypot(*v) for i, v in velocity.items() if i >= first]
    return dict(over15=sum(x > 15 for x in lengths), over20=sum(x > 20 for x in lengths),
                step_vector_change_px=seq.displacement({
                    i: math.dist(v, velocity[i-1]) for i, v in velocity.items()
                    if i >= first and i-1 in velocity}))


def size_steps(boxes, first, last):
    if not 1 <= first <= last < len(boxes):
        raise ValueError("invalid scale interval")
    pairs = {i: (boxes[i-1], boxes[i]) for i in range(first, last+1)
             if boxes[i-1] is not None and boxes[i] is not None}
    if not pairs:
        return dict(count=0)
    rates = {i: 100*max(abs(b[j]/a[j]-1) for j in (2, 3)) for i, (a, b) in pairs.items()}
    return dict(**seq.stats(rates.values(), 1), peak_frame=max(rates, key=rates.get),
                width_max_px=max(abs(b[2]-a[2]) for a, b in pairs.values()),
                height_max_px=max(abs(b[3]-a[3]) for a, b in pairs.values()))


def device_boxes(meta, samples):
    identity = meta["stdout"]
    data = Path(identity["path"]).read_bytes()
    if hashlib.sha256(data).hexdigest() != identity["sha256"]:
        raise ValueError("device log changed during analysis")
    lines = data.decode(errors="replace").splitlines()
    frames = seq.keyed(lines, "ASYNC_FRAME", "id")
    diag = seq.keyed(lines, "VEHICLE_DIAG", "id")
    tracking = [seq.box(frames[i+1]) for i in range(len(samples))]
    control = [seq.box(diag[i+1], "control_") if s.control is not None else None
               for i, s in enumerate(samples)]
    return tracking, control


def host_rows(rows):
    samples, tracking, control = [], [], []
    for i, r in enumerate(rows):
        if (int(r["frame_id"]) != i or int(r["timestamp_ms"]) != i*33333//1000
                or any(r[k] not in ("0", "1") for k in ("control_valid", "accepted", "reacquired"))
                or (r["control_valid"] == "0") != (r["control_source"] == "NONE")):
            raise ValueError(f"invalid host frame {i}")
        b = seq.box(r, "tracking_", True)
        if not i and b != seq.SEQUENCES[1].seed:
            raise ValueError("wrong host seed")
        # Match the device boundary. Initialization does not issue a control here.
        c = seq.box(r, "control_", True) if i and r["control_valid"] == "1" else None
        samples.append(seq.Sample(int(r["timestamp_ms"]), r["tracking_phase"], r["accepted"] == "1",
                                  r["control_source"], r["reacquired"] == "1", seq.center(b),
                                  seq.center(c) if c else None, r["state_change_reason"] == seq.TAKEOVER))
        tracking.append(b)
        control.append(c)
    return samples, tracking, control


def host_run(root, profile, delay):
    stem = root/f"{profile}-d{delay}"
    files = {ext: seq.file_info(stem.with_suffix("."+ext)) for ext in ("stdout", "stderr", "csv")}
    lines = stem.with_suffix(".stdout").read_text().splitlines()
    end = seq.fields("END "+seq.single(lines, "HOST_END"))
    if (seq.single(lines, "HOST_INIT") != "seed=DISABLED adopted=0"
            or end["delay"] != delay or end["camera"] != "0" or int(end["frames"]) != seq.SEQUENCES[1].frames
            or not 0 < int(end["delivered"]) <= int(end["submitted"]) <= int(end["delivered"])+1):
        raise ValueError("wrong host replay")
    with stem.with_suffix(".csv").open() as f:
        samples, tracking, control = host_rows(csv.DictReader(f))
    if len(samples) != int(end["frames"]):
        raise ValueError("truncated host CSV")
    return samples, tracking, control, files


def evaluate(a):
    tight = getattr(a, "compare_tight", False)
    profiles = ("v83", "v84") if tight else ("v82", "v83")
    video = seq.file_info(a.videos/"seq1.mov", seq.SEQUENCES[1].video)
    ref = a.artifacts/"seq1-nanotrackv3-20261211/bboxes.csv"
    reference = seq.file_info(ref, win.PROXY)
    with ref.open() as f:
        proxy = [seq.center(tuple(map(float, row))) for row in csv.reader(f)]
    history, source = seq.history(a.artifacts, 1)
    device, sources = win.paired_replays(a.run, profiles)
    inputs = dict(host=seq.file_info(a.run/"checked/road3_host_replay"))
    results = {}
    for profile in profiles:
        for delay in ("device", "1", "2", "alternate"):
            name = profile+"-"+delay
            if delay == "device":
                samples = device[profile]
                tracking, control = device_boxes(sources["logs"][profile], samples)
            else:
                samples, tracking, control, inputs[name] = host_run(a.run, profile, delay)
            windows = results[name] = {}
            intervals = win.WINDOWS + ((835, 835), (1435, 1490))
            if tight:
                intervals += ((835, 840),)
            for first, last in intervals:
                row = win.window(samples, history, proxy, first, last)
                row.update(control_changes(samples, first, last))
                if tight:
                    row["tracking_width_px"] = seq.stats((b[2] for b in tracking[first:last+1]), 1)
                    row["tracking_height_px"] = seq.stats((b[3] for b in tracking[first:last+1]), 1)
                    if delay == "device":
                        row.update(win.interface_motion(samples, proxy, first, last))
                        row["rect0_size_pct"] = size_steps([s.rect0 for s in samples], first, last)
                row.update(tracking_size_pct=size_steps(tracking, first, last),
                           control_size_pct=size_steps(control, first, last),
                           control_invalid=seq.spans([i for i in range(first, last+1) if control[i] is None]))
                windows[f"{first}-{last}"] = row
    report = dict(video=video, reference=reference, history=source, device=sources, host_files=inputs,
                  results=results, promotion=False,
                  rules="Inclusive zero-based frames. Size step = larger absolute relative change of width "
                        "and height in percent. Entry step included. Two valid controls required. "
                        "Host delivery delays are fixed 1, 2 or alternate 1/2 per request. "
                        "References are other trajectories, not labels or actuator measurements.")
    if tight:
        report["rules"] += " Device only. " + win.INTERFACE_RULES
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("run", "videos", "artifacts", "out"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--compare-tight", action="store_true", help="compare V8.3 with V8.4")
    args = parser.parse_args()
    report = evaluate(args)
    if args.check_only:
        if json.loads(args.out.read_text()) != report:
            raise ValueError("changed scale report")
    else:
        dump(args.out, report)
