"""Offline two-tier vehicle search probes, bound to the verified temporal replay."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from . import temporal_calibration as tc, vehicle
from .evaluate import aligned, verify_backend
from .geometry import iou
from .io_utils import digest, rows

REPORTS = {
    "yolov8n_refine_r1-640-int8": "ef720cd93b0ca7effa583516ab72210557e1098a8cd55458677d6949de542730",
    "yolo11n_refine-640-int8": "9e7ad4c640557f2a071cf0fd6c2c793cf9c4f945ed65f020691e6911dfbedc09",
}


def probe(r, raw, previous, high):
    """Evaluate both bands against one prior. A weak box cannot evict a strong one."""
    box = r["truth"]
    state = r["state"]
    if box is None and r["id"] == "car_004_042":
        state = "unlabeled"
    if (state == "visible") != bool(box):
        raise ValueError("unmatched visibility or missing measurement")
    strong = tc.frame_options(r, raw, [high]*3, previous, True, False)
    weak = tc.frame_options(r, (p for p in raw if p[1] < high), tc.BASE, previous, True, False)
    flat = tc.frame_options(r, raw, tc.BASE, previous, True, False)
    room = weak[:3-len(strong)]

    def details(options):
        return [dict(score=-negative, box=b, iou=iou(b, box) if box else None)
                for _, negative, b in options]

    def hit(options):
        return bool(tc.counts(options, box)[1]) if box else None

    return dict(frame=r["frame"], state=state, strong=details(strong), weak=details(weak),
                unused_weak=len(weak)-len(room), strong_hit=hit(strong), flat_hit=hit(flat),
                weak_hit=hit(weak), combined_hit=hit(strong+room))


def describe(frame):
    strong = len(frame["strong"])
    weak = len(frame["weak"])
    stats = Counter(frames=1, strong=int(bool(strong)), weak_only=int(not strong and weak > 0),
                    none=int(strong+weak == 0), mixed=int(strong > 0 and weak > 0),
                    weak_unique=int(not strong and weak == 1), weak_excluded=frame["unused_weak"])
    if frame["state"] == "visible":
        s, w, joint = (frame[k+"_hit"] for k in ("strong", "weak", "combined"))
        stats.update(strong_hit=int(s), weak_hit=int(w), combined_hit=int(joint),
                     flat_hit=int(frame["flat_hit"]), added=int(joint and not s),
                     added_amid_strong=int(joint and not s and strong > 0),
                     strong_hit_weak_miss=int(s and weak > 0 and not w),
                     weak_only_miss=int(not strong and weak > 0 and not w))
    return stats


def pair_stats(frames, stride):
    """Sliding pairs, same target and uninterrupted same state between endpoints."""
    totals = Counter(pairs=0, both_weak=0, both_weak_only=0, both_unique_weak_only=0)
    examples = []
    for i, a in enumerate(frames[:-stride]):
        window = frames[i:i+stride+1]
        b = window[-1]
        if (b["frame"] != a["frame"]+stride or
                any(x["state"] != a["state"] for x in window)):
            continue
        totals["pairs"] += 1
        if not a["weak"] or not b["weak"]:
            continue
        totals["both_weak"] += 1
        if a["strong"] or b["strong"]:
            continue
        totals["both_weak_only"] += 1
        unique = len(a["weak"]) == len(b["weak"]) == 1
        totals["both_unique_weak_only"] += int(unique)
        kind = "unscored"
        if a["state"] == "visible":
            n = int(a["weak_hit"])+int(b["weak_hit"])
            kind = ("both_miss", "one_hit", "both_hit")[n]
            totals[kind] += 1
            totals["unique_"+kind] += int(unique)
        examples.append(dict(start=a["frame"], end=b["frame"], unique=unique, kind=kind))
    return totals, examples


def event(frames):
    if len(frames) != 3 or any(x["state"] != "visible" or x["frame"] != frames[0]["frame"]+3*i
                               for i, x in enumerate(frames)):
        raise ValueError("expected three measured return probes at 0, +3, +6")
    strong, combined = ([x[key] for x in frames] for key in ("strong_hit", "combined_hit"))
    return dict(probes=frames, added_frames=[x["frame"] for x in frames
                                            if x["combined_hit"] and not x["strong_hit"]],
                strong_two=sum(strong) >= 2, combined_two=sum(combined) >= 2,
                gained_two=sum(strong) < 2 <= sum(combined))


def measure(trace, samples, threshold, baseline, strict):
    grouped = defaultdict(list)
    for r, sample in zip(trace, samples, strict=True):
        if r["id"] != sample["id"]:
            raise ValueError("sample order mismatch")
        grouped[r["target"]].append((r, sample["raw"]))
    states = defaultdict(Counter)
    pairs = {str(k): defaultdict(Counter) for k in (1, 3)}
    examples = {str(k): {} for k in (1, 3)}
    first, all_returns, summary = Counter(), Counter(), Counter()
    events = {}
    mixed = {}
    for target in vehicle.TARGETS:
        track = grouped[target]
        previous = track[0][0]["truth"]
        frames = []
        for n, (r, raw) in enumerate(track[1:], 1):
            if r["frame"] != n:
                raise ValueError("non-consecutive trajectory")
            item = probe(r, raw, previous, threshold)
            states[item["state"]].update(describe(item))
            frames.append(item)
            previous = r["truth"] or previous
        mixed[target] = [x for x in frames if x["strong"] and x["weak"]]
        for stride, by_state in pairs.items():
            cases = {}
            for state in {x["state"] for x in frames}:
                subset = [x for x in frames if x["state"] == state]
                counts, details = pair_stats(subset, int(stride))
                by_state[state].update(counts)
                if details:
                    cases[state] = details
            examples[stride][target] = cases
        base_events = baseline["targets"][target]["returns"]
        strong_events = strict["targets"][target]["returns"]
        for low, high in zip(base_events, strong_events, strict=True):
            if "full_occlusion" not in high["gap"]:
                continue
            f = high["frame"]
            obs = [frames[f-1+offset] for offset in (0, 3, 6)]
            if (low["frame"] != f or [x["flat_hit"] for x in obs] != low["support"]
                    or [x["strong_hit"] for x in obs] != high["support"]):
                raise ValueError("temporal baseline changed")
            result = event(obs)
            events[f"{target}_{f}"] = result
            first.update(describe(obs[0]))
            for x in obs:
                all_returns.update(describe(x))
            summary.update(events=1, strong_two=int(result["strong_two"]),
                           combined_two=int(result["combined_two"]),
                           gained_two=int(result["gained_two"]))
    for state in ("full_occlusion", "partial_occlusion", "out_of_view"):
        stats = states[state]
        if (stats["strong"] != strict["states"][state]["with_candidates"]
                or stats["strong"]+stats["weak_only"] != baseline["states"][state]["with_candidates"]):
            raise ValueError("inconsistent hidden-frame counts")
    return dict(states=states, pairs=pairs, weak_only_pairs=examples, mixed=mixed, events=events,
                first=first, return_observations=all_returns, return_events=summary)


def diagnose(artifacts, tag):
    root = artifacts/"vehicle-v1"
    directory = artifacts/"road3-v4/temporal"/tag
    if digest(directory/"temporal.json") != REPORTS[tag] or digest(root/"identity.json") != tc.CARS:
        raise ValueError("unverified temporal result or sequence")
    old = json.loads((directory/"temporal.json").read_text())
    if old["vehicle_identity"] != tc.CARS or digest(directory/"fit.json") != old["fit_sha256"]:
        raise ValueError("wrong temporal inputs")
    fit = json.loads((directory/"fit.json").read_text())
    info = vehicle.verify(root)
    trace = list(rows(root/"trace.jsonl"))
    images = list(rows(root/"vehicle.jsonl"))
    samples, meta = aligned(images, info["input_sha256"], artifacts/"rknn"/tag/"vehicle", "vehicle")
    prev = old["vehicle"]
    if (meta != prev["identities"]["int8"] or meta["model_sha256"] != fit["model"]["model_sha256"]
            or fit["tag"] != tag or not verify_backend(meta)["conversion"]["quantized"]):
        raise ValueError("different model or inference cache")
    threshold = fit["recovery"][2]
    scores = measure(trace, samples, threshold, prev["default"], prev["selected"])
    return dict(scope="fixed vehicle replay only, no identity or control", promotion=False,
                high=threshold, low=tc.BASE[2], temporal_sha256=REPORTS[tag],
                fit_sha256=old["fit_sha256"], vehicle_identity=tc.CARS, cache=meta, **scores)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    for model in REPORTS:
        tc.save(args.out/(model+".json"), diagnose(args.artifacts, model), args.check_only)
