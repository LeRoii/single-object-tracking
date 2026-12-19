"""Pair host vehicle replays by target and frame. Time here is synthetic."""
import argparse
from collections import Counter
import csv
import hashlib
import json
import math
from pathlib import Path
from statistics import median

from . import replay, tracking_eval as ev, tracking_pairs as pairs
from .geometry import area
from .io_utils import digest, dump


TIMING = {"tracker_ms", "runtime_ms", "detector_preprocess_ms", "detector_inference_ms",
          "detector_postprocess_ms", "detector_total_ms", "display_runtime_p95_ms"}
TRACKING = {"tracking_"+k for k in ("x", "y", "width", "height")}


def check_output_only(before, after):
    """Allow only a centered 0.95 correction. All state and control fields must agree."""
    changed = 0
    for a, b in zip(before, after, strict=True):
        if a.keys() != b.keys() or any(a[k] != b[k] for k in a.keys() - TIMING - TRACKING):
            raise ValueError("output scale affected non-geometry data")
        if all(a[k] == b[k] for k in TRACKING):
            continue
        if (a["frame_id"] == "0" or a["accepted"] != "1" or a["reacquired"] != "0"
                or a["target_class_id"] != "2" or a["selected_template"] != "RECENT"
                or a["accepted_observation_path"] != "direct"):
            raise ValueError("unexpected output calibration")
        for pos, extent in (("tracking_x", "tracking_width"), ("tracking_y", "tracking_height")):
            width = float(a[extent])
            if (not math.isclose(float(b[extent]), .95*width, abs_tol=.0002)
                    or not math.isclose(float(b[pos]), float(a[pos]) + .025*width, abs_tol=.0002)):
                raise ValueError("expected centered 0.95 correction")
        changed += 1
    return changed


def verify_inputs(result, identity, name, truth):
    cmd = result["command"]
    keys = ("binary", "controller", "video")
    if (result["truth"] != truth or result["end"]["delay"] != identity["delay"]
            or any(digest(cmd[i]) != identity[k] for i, k in zip((0, 2, 6), keys))
            or digest(cmd[5]) != ev.LABELS or Path(cmd[12]).parent.name != name):
        raise ValueError("changed controller, input or truth")
    manifest = json.loads(Path(cmd[4]).read_text())
    graph = digest(cmd[3])
    if identity["backend"] == "onnxruntime_cpu":
        if graph != manifest["artifact"]["sha256"]:
            raise ValueError("wrong ONNX graph")
    elif identity["backend"] != "onnx_tracker_toolkit_detector" or graph != identity["exported_sha256"]:
        raise ValueError("wrong simulator graph")
    return graph, digest(cmd[4])


def convert(row):
    timestamp = int(row["timestamp_ms"])*1000
    if any(row[k] not in ("0", "1") for k in
           ("accepted", "observation_valid", "control_valid", "reacquired")):
        raise ValueError("invalid observation flag")
    return dict(x=row["tracking_x"], y=row["tracking_y"],
                w=row["tracking_width"], h=row["tracking_height"],
                phase=row["tracking_phase"], accepted=row["accepted"],
                observed=row["observation_valid"], reacquired=row["reacquired"],
                control=row["control_valid"], source=row["control_source"],
                hypothesis=row["hypothesis_source"], tier="none", begin_us=timestamp, end_us=timestamp)


def load(folder, targets, truth):
    identity = json.loads((folder/"identity.json").read_text())
    results, episodes, hashes, guard = {}, {}, {}, Counter()
    hidden, tentative = [], Counter()
    evidence, detector = hashlib.sha256(), set()
    direct = {k: [] for k in ("recent_raw", "tracking", "display")}
    confirmed = 0
    for name, trace in targets.items():
        path = folder/name
        result = results[name] = json.loads((path/"result.json").read_text())
        hashes[name] = digest(path/"result.json")
        detector.add(verify_inputs(result, identity, name, truth[name]))
        if (not {"frames.csv", "evaluator.json"} <= result["files"].keys()
                or any(digest(path/k) != sha for k, sha in result["files"].items())):
            raise ValueError("different replay evidence")
        with (path/"frames.csv").open() as stream:
            rows = list(csv.DictReader(stream))
        replay.requests(rows, result["end"])
        episode = episodes[name] = []
        for row, ref in zip(rows, trace, strict=True):
            # All fields except measured runtimes, including the request schedule.
            stable = {k: v for k, v in row.items() if k not in TIMING}
            evidence.update(json.dumps([name, stable], sort_keys=True).encode())
            r = convert(row)
            episode.append(r)
            if not ref["frame"]:
                r.update(adopted=result["init"]["adopted"], **{"class": result["initial_class"] or -1})
                continue
            state = ref["state"]
            if state == "visible" and ref["truth"] is None:
                state = "unlabeled"
            if (state == "visible" and r["accepted"] == "1" and row["selected_template"] == "RECENT"
                    and row["accepted_observation_path"] == "direct" and row["recent_raw_width"]):
                confirmed += "DETECTOR_TRACKING_SIZE_CONFIRMED" in row["note"]
                for prefix, values in direct.items():
                    values.append(float(row[prefix+"_width"])*float(row[prefix+"_height"])/area(ref["truth"]))
            if row["motion_gate_reason"] == "VEHICLE_EXTENT_RESPONSE_DROP":
                guard[state] += 1
            if r["source"] == "OBSERVATION" and r["control"] == "1" and r["accepted"] == "0":
                tentative[state] += 1
            if state in ("full_occlusion", "out_of_view") and r["accepted"] == "1":
                hidden.append(dict(target=name, frame=ref["frame"], state=state,
                                   hypothesis=r["hypothesis"], path=row["accepted_observation_path"],
                                   quality=row["quality"], reacquired=r["reacquired"] == "1"))
    if len(detector) != 1:
        raise ValueError("different detector within one run")
    graph, manifest = detector.pop()
    scores = ev.evaluate(episodes, targets)
    if scores["flag_inconsistencies"]:
        raise ValueError("inconsistent control or observation flags")
    for event in scores["returns"]:
        del event["delay_ms"]
    report = {k: scores[k] for k in ("states", "tracks", "returns", "recovered", "within_30_frames",
                                      "severe_accepted_runs")}
    report.update(identity=dict(identity, graph=graph, manifest=manifest),
                  results_sha256=hashes, accepted_hidden=hidden, decision_sha256=evidence.hexdigest(),
                  direct_recent=dict(frames=len(direct["tracking"]), fresh_size=confirmed,
                                     area_ratio={k: median(v) if v else None for k, v in direct.items()}),
                  unaccepted_observation_control=dict(tentative), guard_frames=dict(guard),
                  evaluator_including_init=replay.overview(results),
                  submitted=sum(v["end"]["submitted"] for v in results.values()))
    return report, pairs.visible_scores(episodes, targets)


def paired(before, after):
    a, b = before["identity"], after["identity"]
    # Both sides must use an identical backend, delay, detector graph and tracker.
    if {k: v for k, v in a.items() if k not in ("controller", "binary")} != {
            k: v for k, v in b.items() if k not in ("controller", "binary")}:
        raise ValueError("incompatible run identities")


def run(a):
    targets = ev.truth(a.root, a.vehicle)
    truth = json.loads((a.vehicle/"identity.json").read_text())["targets"]
    before, old = load(a.before, targets, truth)
    after, new = load(a.after, targets, truth)
    paired(before, after)
    delta = pairs.compare(old, new)
    report = dict(scope="Host only, fixed delay. Exclude initialization except evaluator.",
                  vehicle_sha256=digest(a.vehicle/"identity.json"),
                  before=before, after=after, paired=delta)
    if a.output_only:
        counts = {}
        for name in targets:
            with (a.before/name/"frames.csv").open() as left, (a.after/name/"frames.csv").open() as right:
                counts[name] = check_output_only(csv.DictReader(left), csv.DictReader(right))
        if not sum(counts.values()):
            raise ValueError("no output correction exercised")
        report["output_only_changed"] = counts
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("comparison changed")
    else:
        dump(a.out, report)
    for side in (before, after):
        states = side["states"]
        print(states["visible"]["matched"], "matches,", states["full_occlusion"]["accepted"],
              "full,", states["out_of_view"]["accepted"], "out,", side["within_30_frames"], "returns")
    print(delta["common_accepted"], "common,", delta["gained"], "gained,", delta["lost"], "lost")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "vehicle", "before", "after", "out"):
        parser.add_argument("--"+key, type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--output-only", action="store_true",
                        help="verify all non-timing fields except the calibrated tracking box")
    run(parser.parse_args())
