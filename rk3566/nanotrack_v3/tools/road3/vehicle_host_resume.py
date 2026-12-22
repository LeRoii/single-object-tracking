"""Check paired Road3 host traces through the SDK-facing A8 serializer.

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
FOLLOW_WINDOWS = WINDOWS + ((441, 445), (790, 844), (1435, 1439), (1440, 1446), (1452, 1460))
WAITING = "VEHICLE_AWAITING_OBSERVATION"
COLUMNS = ("frame_id", "target_class_id", "tracking_phase", "control_source",
           "accepted", "control_valid", "reacquired", "observation_present", "observation_valid")


def schedule(rows, lines, delay, fixed):
    end = fields("END " + single(lines, "HOST_END"))
    if end["camera"] != "0" or end["delay"] != delay or len(rows) != int(end["frames"]):
        raise ValueError("wrong host replay")
    if not fixed and 1 < len(delay) <= 64 and all(c in "123456" for c in delay):
        # A clip starts with a synchronous seed request. Assign delays only
        # to subsequent requests, exactly once and in submission order.
        if not any(line.startswith("HOST_CLIP ") for line in lines):
            raise ValueError("delay cycle outside clip replay")
        sent, received = {}, set()
        for i, row in enumerate(rows):
            flag = row["detector_requested"]
            if row["frame_id"] != str(i) or flag not in ("0", "1"):
                raise ValueError("wrong clip frame or request flag")
            if flag == "1":
                purpose = row["detector_request_purpose"]
                if not i or row["detector_request_frame_id"] != str(i) or purpose not in {
                        "DISPLAY_REFRESH", "SUSPECTED_VALIDATION", "SEARCH_RECOVERY", "VISUAL_OCCLUSION"}:
                    raise ValueError("wrong clip request")
                sent[i] = i + int(delay[len(sent) % len(delay)]), purpose
            if row["detector_batch_frame_id"]:
                source = int(row["detector_batch_frame_id"])
                if sent.get(source) != (i, row["detector_batch_purpose"]) or source in received:
                    raise ValueError("wrong clip response")
                received.add(source)
        if (len(sent) + 1 != int(end["submitted"]) or len(received) + 1 != int(end["delivered"])
                or received != {i for i, (due, _) in sent.items() if due < len(rows)}):
            raise ValueError("incomplete clip schedule")
        return
    if delay not in ("1", "2", "alternate") and (fixed or delay not in ("3", "4", "5", "6") or
                                                not any(s.startswith("HOST_CLIP ") for s in lines)):
        raise ValueError("invalid replay schedule")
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
            limit["enabled"] != "0" or limit["rect0_eased"] != tokens[9] or
            limit["available"] != str(actual[1])):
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
    centers = keyed(lines, "HOST_CENTER", "frame")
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
    if set(limits) != set(range(1, spec.frames)) or not (fits.keys() | centers.keys()) <= limits.keys():
        raise ValueError("incomplete A8 output")
    rects, active = {}, {}
    for i, (sample, line) in enumerate(zip(samples, proc.stdout.splitlines(), strict=True), 1):
        actual = tuple(map(int, line.split()))
        if (actual[0] != i or (i in centers and (not actual[1] or sample.split()[9] != "1")) or
                (i in fits and (sample.split()[9] != "1" or
                (fits[i]["resume"], fits[i]["outline"]) not in (("0", "1"), ("1", "0"), ("1", "1")))) or
                (fixed and int(rows[i]["timestamp_ms"]) != i*period_us//1000)):
            raise ValueError(f"wrong timestamp, flags or order at {i}")
        rects[i] = verify_frame(rows[i], sample, actual, limits[i], spec.width, spec.height)
        if actual[1]:
            active[i] = vd.interface_center(rects[i])
    return rows, fits, rects, active


def continuity(rows, fits, rects, active, *, follow=False, strict=False):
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
    extra = {}
    if follow:
        if strict and any(i and rows[i-1]["state_change_reason"] in (seq.TAKEOVER, WAITING)
                          and rows[i]["tracking_phase"] == "SUSPECTED"
                          and rows[i]["accepted"] == rows[i]["control_valid"] == "0" for i in active):
            raise ValueError("unconfirmed callback after takeover")
        waiting = [i for i,r in enumerate(rows) if r["state_change_reason"] == WAITING]
        for i in waiting:
            row = rows[i]
            if (not i or rows[i-1]["state_change_reason"] not in (seq.TAKEOVER, WAITING)
                    or i in active or row["tracking_phase"] != "SEARCHING" or row["control_source"] != "NONE"
                    or row["rect0_source"] != "UNCONFIRMED_TRACKING"
                    or any(row[k] != "0" for k in ("control_valid", "accepted", "observation_valid", "observation_present",
                                                   "motion_control_authorized", "reacquired"))):
                raise ValueError("invalid post-takeover wait")
        # Use the same confirmed endpoints for both profiles, including
        # legacy callbacks during an unconfirmed tail. Exclude real search.
        returns, last = {}, None
        for i in active:
            row = rows[i]
            if not (row["tracking_phase"] == "TRACKING" and row["control_source"] == "OBSERVATION"
                    and row["accepted"] == row["control_valid"] == row["observation_valid"] == "1"):
                continue
            if last is not None and last+1 < i and row["reacquired"] == "0":
                interval = rows[last+1:i]
                if interval[0]["state_change_reason"] == seq.TAKEOVER and all(
                        r["state_change_reason"] in (seq.TAKEOVER, WAITING) or
                        (r["tracking_phase"] == "SUSPECTED" and r["control_valid"] == r["accepted"] == "0")
                        for r in interval):
                    returns[i] = math.dist(active[last], active[i])
            last = i
        extra = dict(waiting=waiting, unverified=[i for i in active if rows[i]["control_valid"] != "1"
                                                 or rows[i]["accepted"] != "1"],
                     confirmed_intervals=seq.displacement(returns),
                     return_px={str(i): v for i,v in returns.items()})
    return dict(**extra, callbacks=len(rects), available=len(active), continuous=seq.displacement(steps),
                verified_return=seq.displacement(verified), unconfirmed_return=seq.displacement(suspected),
                accepted=sum(r["accepted"] == "1" for r in rows[1:]), gaps=gaps,
                searching=sum(r["tracking_phase"] == "SEARCHING" and r["state_change_reason"] != seq.TAKEOVER
                              for r in rows[1:]),
                takeover=sum(r["state_change_reason"] == seq.TAKEOVER for r in rows[1:]),
                reacquired=[i for i, r in enumerate(rows) if r["reacquired"] == "1"],
                resume=[i for i, r in fits.items() if r["resume"] == "1"],
                outline=[i for i, r in fits.items() if r["outline"] == "1"])

def extent(rows, rects, references, lo, hi, *, active=None):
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
    result = dict(tracking=score("tracking", ids), display=score("display", ids),
                  accepted=score("tracking", accepted), rect0=score("rect0", accepted))
    if active is not None:
        errors = {i: math.dist(active[i], seq.center(references[i]["box"])) for i in accepted
                  if i in active and rows[i]["control_valid"] == "1"}
        result["integer_error"] = seq.displacement(errors)
    return result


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
    follow = getattr(a, "follow", False)
    profiles = (("v85", vd.V85), ("v86", vd.V86)) if follow else (("v84", vd.V84), ("v85", vd.V85))
    for version, sha in profiles:
        config = root/f"{version}.conf"
        runs = result["runs"][version] = {}
        seq.file_info(config, sha)

        def evaluate(key, log, frames, spec, delay, fixed, refs=None, windows=()):
            args = read(adapter, config, log, frames, spec, delay, fixed)
            rows, fits, rects, active = args
            if version == "v84" and fits:
                raise ValueError("unexpected V8.5 correction in baseline")
            runs[key] = dict(continuity(*args, follow=follow, strict=version == "v86"),
                             log=digest(log), frames=digest(frames), config=sha,
                             windows={f"{lo}-{hi}": extent(rows, rects, refs, lo, hi,
                                                           active=active if follow else None)
                                      for lo, hi in windows})
            if follow:
                lines = log.read_text().splitlines()
                turns = keyed(lines, "HOST_TURN", "frame")
                centers = keyed(lines, "HOST_CENTER", "frame")
                if ((version != "v86" and (turns or centers)) or
                        any(i not in active or fits.get(i, {}).get("outline") != "1" or
                            rows[i]["quality"] != "RELIABLE" for i in turns)):
                    raise ValueError("unverified outline correction")
                runs[key]["turn"] = sorted(turns)
                runs[key]["adjusted"] = sorted(centers)

        for n, spec in seq.SEQUENCES.items():
            for d in (("1", "2", "alternate") if n == 1 else ("1",)):
                key = f"s{n}-d{d}"
                path = root / f"{version}-{key}"
                evaluate(key, path.with_suffix(".stdout"), path.with_suffix(".csv"),
                         spec, d, True, proxy, (FOLLOW_WINDOWS if follow else WINDOWS) if n == 1 else ())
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
    parser.add_argument("--follow", action="store_true", help="Compare V8.5 with V8.6, including delayed confirmation")
    args = parser.parse_args()
    report = analyze(args)
    if args.check_only:
        if report != json.loads(args.out.read_text()):
            raise ValueError("changed host results")
    else:
        dump(args.out, report)
    print(sum(s["callbacks"] for runs in report["runs"].values() for s in runs.values()), "A8 outputs")
