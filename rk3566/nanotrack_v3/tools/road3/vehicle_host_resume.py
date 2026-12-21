"""Check Road3 V8.4/V8.5 host traces through the SDK-facing A8 serializer.

Input frame numbers are zero-based. A host-available SUSPECTED frame is not
proof of a verified observation. Measure it separately from a verified return.
"""
import argparse
import csv
import json
import math
from pathlib import Path
from statistics import mean
import subprocess

from . import replay, tracking_eval as ev, vehicle_device_eval as vd
from . import vehicle_seq_eval as seq, vehicle_seq1_extent as ext
from .benchmark import fields, keyed, single
from .io_utils import digest, dump


WINDOWS = ((1, 2876), (806, 834), (835, 839), (1435, 1475), (1440, 1451), (2790, 2876))
COLUMNS = ("frame_id", "target_class_id", "tracking_phase", "control_source",
           "accepted", "control_valid", "reacquired", "observation_present", "observation_valid")


def schedule(rows, lines, delay, fixed):
    end = fields("END " + single(lines, "HOST_END"))
    if end["camera"] != "0" or end["delay"] != delay or len(rows) != int(end["frames"]):
        raise ValueError("wrong host replay")
    if delay != "alternate":
        replay.requests(rows, {k: int(v) for k, v in end.items()}, fixed=fixed)
        return
    sent, received = {}, set()
    for i, r in enumerate(rows):
        if r["detector_requested"] == "1":
            if not i or r["detector_request_frame_id"] != str(i):
                raise ValueError("wrong detector request")
            sent[i] = i + 1 + len(sent) % 2, r["detector_request_purpose"]
        if r["detector_batch_frame_id"]:
            src = int(r["detector_batch_frame_id"])
            if sent.get(src) != (i, r["detector_batch_purpose"]) or src in received:
                raise ValueError("wrong alternating response")
            received.add(src)
    if (not fixed or len(sent) != int(end["submitted"]) or len(received) != int(end["delivered"])
            or received != {i for i, (due, _) in sent.items() if due < len(rows)}):
        raise ValueError("incomplete alternating schedule")


def verify_frame(row, sample, actual, limit, width, height):
    """Bind the round-trip C++ float trace to CSV and both integer rectangles."""
    tokens = sample.split()
    if (len(tokens) != 22 or tokens[:9] != [row[k] or "-1" for k in COLUMNS] or
            tokens[9] not in ("0", "1") or len(actual) != 14 or
            actual[0] != int(row["frame_id"]) or actual[6:10] != actual[10:] or
            limit["enabled"] != "0" or limit["rect0_eased"] != tokens[9]):
        raise ValueError(f"invalid A8 binding frame {row['frame_id']}")
    if tokens[9] == "1" and tokens[1:9] != "2 TRACKING OBSERVATION 1 1 0 1 1".split():
        raise ValueError("unverified control change")
    for k, prefix in enumerate(("tracking_", "control_", "display_")):
        for j, value in enumerate(seq.box(row, prefix, legacy=True)):
            if not math.isclose(float(tokens[10+4*k+j]), value, abs_tol=.00005):
                raise ValueError("A8 geometry differs from frame record")
    diag = dict(host_available=str(actual[1]), control_eased=tokens[9], rect0_eased=limit["rect0_eased"])
    diag.update({"rect0_"+c: v for c, v in zip("xywh", actual[2:6])})
    diag.update({"control_"+c: v for c, v in zip("xywh", tokens[14:18])})
    frame = dict(phase=tokens[2], **dict(zip("xywh", tokens[10:14])))
    rect = vd.interface_rect(diag, frame, width, height, tight=True)
    vd.interface_rect(dict(diag, control_eased="0", rect0_eased="0",
                           **{"rect0_"+c: v for c, v in zip("xywh", actual[6:10])}),
                      dict(phase=tokens[2], **dict(zip("xywh", tokens[18:22]))), width, height, tight=True)
    return rect


def read(adapter, cfg, log, frames, spec, delay, fixed):
    lines = log.read_text().splitlines()
    with frames.open() as stream:
        rows = list(csv.DictReader(stream))
    samples = [s[8:] for s in lines if s.startswith("HOST_A8 ")]
    fits = keyed(lines, "HOST_FIT", "frame")
    period_us = 41509 if spec == seq.SEQUENCES[7] else 33333
    if len(rows) != spec.frames or len(samples) != spec.frames-1:
        raise ValueError(f"incomplete frames {log}")
    schedule(rows, lines, delay, fixed)
    if fixed and (seq.box(rows[0], "tracking_", True) != spec.seed or
                  single(lines, "HOST_ISOLATION") != "seed=measured class=fixed-car requests=0"):
        raise ValueError("different initial condition")
    proc = subprocess.run([adapter, "--replay-outputs", cfg, str(spec.width), str(spec.height)],
                          input="\n".join(samples)+"\n", capture_output=True, text=True, check=True)
    limits = keyed(proc.stderr.splitlines(), "AI_CONTROL_LIMIT", "frame")
    if set(limits) != set(range(1, spec.frames)) or not fits.keys() <= limits.keys():
        raise ValueError("incomplete A8 output")
    rects, active = {}, {}
    for i, (sample, line) in enumerate(zip(samples, proc.stdout.splitlines(), strict=True), 1):
        actual = tuple(map(int, line.split()))
        if (actual[0] != i or (i in fits and (sample.split()[9] != "1" or
                (fits[i]["resume"], fits[i]["outline"]) not in (("0", "1"), ("1", "0"), ("1", "1")))) or
                (fixed and int(rows[i]["timestamp_ms"]) != i*period_us//1000)):
            raise ValueError(f"wrong timestamp, flags or order at {i}")
        rects[i] = verify_frame(rows[i], sample, actual, limits[i], spec.width, spec.height)
        if actual[1]:
            active[i] = vd.interface_center(rects[i])
    return rows, fits, rects, active


def continuity(rows, fits, rects, active):
    steps, gaps, verified, suspected = {}, [], {}, {}
    last = None
    for i, center in active.items():
        if last is not None:
            distance = math.dist(active[last], center)
            if last == i-1:
                steps[i] = distance
            else:
                accepted = (rows[i]["accepted"] == rows[i]["control_valid"] == rows[i]["observation_valid"] == "1"
                            and rows[i]["control_source"] == "OBSERVATION")
                coast = all(r["state_change_reason"] == seq.TAKEOVER for r in rows[last+1:i])
                if coast:
                    (verified if accepted else suspected)[i] = distance
                gaps.append(dict(previous=last, frame=i, verified=accepted, coast=coast, px=distance,
                                 resume=fits.get(i, {}).get("resume") == "1"))
        last = i
    return dict(callbacks=len(rects), available=len(active), continuous=seq.displacement(steps),
                verified_return=seq.displacement(verified), unconfirmed_return=seq.displacement(suspected),
                accepted=sum(r["accepted"] == "1" for r in rows[1:]), gaps=gaps,
                searching=sum(r["tracking_phase"] == "SEARCHING" and r["state_change_reason"] != seq.TAKEOVER
                              for r in rows[1:]),
                takeover=sum(r["state_change_reason"] == seq.TAKEOVER for r in rows[1:]),
                reacquired=[i for i, r in enumerate(rows) if r["reacquired"] == "1"],
                resume=[i for i, r in fits.items() if r["resume"] == "1"],
                outline=[i for i, r in fits.items() if r["outline"] == "1"])

def extent(rows, rects, references, lo, hi):
    ids = [i for i in range(lo, hi+1) if references[i]["box"] is not None]

    def score(key, selected):
        records = []
        for i in selected:
            b = rects[i] if key == "rect0" else seq.box(rows[i], key+"_", True)
            ref = references[i]["box"]
            records.append(dict(ext.metrics(b, ref), left_miss=max(0., b[0]-ref[0]),
                                top_miss=max(0., b[1]-ref[1])))
        if not records:
            return dict(n=0)
        return dict(n=len(records), **{k: mean(x[k] for x in records) for k in records[0]})

    accepted = [i for i in ids if rows[i]["accepted"] == "1"]
    return dict(tracking=score("tracking", ids), display=score("display", ids),
                accepted=score("tracking", accepted), rect0=score("rect0", accepted))


def measured(trace):
    refs = []
    for r in trace:
        b = r["truth"]
        refs.append(dict(box=[b[0], b[1], b[2]-b[0], b[3]-b[1]] if b and r["state"] == "visible" else None))
    return refs


def analyze(a):
    root = a.run
    adapter = root/"debug/test_a8_adapter"
    proxy, meta = ext.reference(a.reference, *ext.inputs(a))
    targets = ev.truth(a.root, a.vehicle)
    result = dict(scope="x86 host, no limiter or serial output. seq1 uses a detector proxy.",
                  reference=meta, adapter=seq.file_info(adapter),
                  binary=seq.file_info(root/"host/road3_host_replay"), runs={})
    for version, sha in (("v84", vd.V84), ("v85", vd.V85)):
        config = root/f"{version}.conf"
        runs = result["runs"][version] = {}
        seq.file_info(config, sha)

        def evaluate(key, log, frames, spec, delay, fixed, refs=None, windows=()):
            args = read(adapter, config, log, frames, spec, delay, fixed)
            rows, fits, rects, _ = args
            if version == "v84" and fits:
                raise ValueError("unexpected V8.5 correction in baseline")
            runs[key] = dict(continuity(*args), log=digest(log), frames=digest(frames), config=sha,
                             windows={f"{lo}-{hi}": extent(rows, rects, refs, lo, hi)
                                      for lo, hi in windows})

        for n, spec in seq.SEQUENCES.items():
            for d in (("1", "2", "alternate") if n == 1 else ("1",)):
                key = f"s{n}-d{d}"
                path = root / f"{version}-{key}"
                evaluate(key, path.with_suffix(".stdout"), path.with_suffix(".csv"),
                         spec, d, True, proxy, WINDOWS if n == 1 else ())
        for d in ("1", "2"):
            path = root/f"{version}-d{d}"
            identity = json.loads((path/"identity.json").read_text())
            if (identity["binary"] != result["binary"]["sha256"] or identity["controller"] != sha
                    or identity["delay"] != int(d) or digest(path.with_suffix(".conf")) != sha):
                raise ValueError("inconsistent host identity")
            for name, trace in targets.items():
                spec = argparse.Namespace(frames=len(trace), width=1920, height=1080)
                windows = {"car_003": ((141, 155), (146, 148)), "car_006": ((217, 225),)}
                evaluate(f"{name}-d{d}", path/name/"stdout.log", path/name/"frames.csv",
                         spec, d, False, measured(trace), windows.get(name, ()))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("run", "videos", "artifacts", "network", "reference", "root", "vehicle", "out"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    report = analyze(args)
    if args.check_only:
        if report != json.loads(args.out.read_text()):
            raise ValueError("changed host results")
    else:
        dump(args.out, report)
    print(sum(s["callbacks"] for runs in report["runs"].values() for s in runs.values()), "A8 outputs")
