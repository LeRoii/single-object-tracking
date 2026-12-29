"""Ten closed-loop host diagnostics on occ_video_1. No device or timing claims."""
import argparse
from collections import Counter
import csv
import json
import math
import os
from pathlib import Path
from statistics import mean
import subprocess
import sys

from . import LEGACY_ONNX
from .benchmark import VIDEO, fields, single, verify_bundle
from .geometry import center, iou
from .io_utils import digest, dump
from .vehicle import EVALUATOR, OVERLAY, TARGETS, VERSION, corners, evaluator, trajectory


TRACKER = {"head.onnx": "72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1",
           "search_backbone.onnx": "2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f",
           "template_backbone.onnx": "3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0"}
CONTROLLER = "838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38"
BRIDGE = "12180fa3940e1de6efbb4f5d697754f9f446e31d3130327584055c6d73fe7f13"
SCOPE = "occ_video_1 host ONNX Runtime closed loop with fixed return delay, host only"
SIM_SCOPE = "occ_video_1 host ONNX tracker and Toolkit in-memory detector, fixed return delay"


def initial_box(box, side):
    x, y, r, b = box
    if not (0 <= x < r <= 1920 and 0 <= y < b <= 1080):
        raise ValueError("invalid first frame truth")
    if side is None:
        return [x, y, r-x, b-y]
    if side not in (64, 128):
        raise ValueError("unsupported initial box size")
    cx, cy = center(box)
    return [min(max(0, round(cx)-side//2), 1920-side),
            min(max(0, round(cy)-side//2), 1080-side), side, side]


def initialization(a):
    mode = getattr(a, "isolate", None)
    if mode is None:
        return (f"frame zero center {a.click}px, automatic class" if a.click
                else "frame zero measured box, automatic class")
    if mode not in ("keep-seed", "fixed-car") or a.click or not a.camera_off or a.delay != 1:
        raise ValueError("isolate initialization only with measured boxes, camera off and delay 1")
    return "frame zero measured box retained, " + (
        "automatic class" if mode == "keep-seed" else "fixed car class 2")


def check_isolated_init(mode, init, row, lines):
    fixed = mode == "fixed-car"
    expected = "seed=measured class=" + ("fixed-car requests=0" if fixed else "automatic requests=1")
    if (single(lines, "HOST_ISOLATION") != expected or init != {"seed": "DISABLED", "adopted": "0"}
            or (fixed and (row["target_class_status"], row["target_class_id"]) != ("FIXED", "2"))
            or (not fixed and row["target_class_status"] not in ("UNKNOWN", "ESTABLISHED"))):
        raise ValueError("unexpected isolated initialization")


def requests(frame_rows, end, fixed=False):
    """Count asynchronous work from the trace, excluding synchronous initialization."""
    sent, received = {}, {}
    purposes = {"DISPLAY_REFRESH", "SUSPECTED_VALIDATION", "SEARCH_RECOVERY", "VISUAL_OCCLUSION"}
    for i, frame in enumerate(frame_rows):
        if int(frame["frame_id"]) != i or frame["detector_requested"] not in ("0", "1"):
            raise ValueError("wrong replay frame or request flag")
        if frame["detector_requested"] == "1":
            purpose = frame["detector_request_purpose"]
            if not i or frame["detector_request_frame_id"] != str(i) or purpose not in purposes:
                raise ValueError("invalid asynchronous detector request")
            sent[i] = purpose
        if frame["detector_batch_frame_id"]:
            src = int(frame["detector_batch_frame_id"])
            if i-src != end["delay"] or src not in sent or frame["detector_batch_purpose"] != sent[src]:
                raise ValueError("wrong returned frame or purpose")
            received[src] = sent[src]
    init = 0 if fixed else 1
    if (len(frame_rows) != end["frames"] or len(sent)+init != end["submitted"]
            or len(received)+init != end["delivered"]
            or any(i+end["delay"] < len(frame_rows) for i in sent.keys()-received.keys())):
        raise ValueError("inconsistent asynchronous detector counts")
    return Counter(sent.values())


def inputs(a):
    import onnxruntime as ort
    tracker = {k: digest(a.tracker/k) for k in TRACKER}
    video = digest(a.root/"1.mp4")
    cfg = digest(a.controller)
    bridge = digest(a.binary.with_name("onnx_rknn_bridge.py"))
    if tracker != TRACKER or cfg != CONTROLLER or video != VIDEO or bridge != BRIDGE:
        raise ValueError("wrong tracker, controller, video or host bridge")
    return dict(tracker=tracker, controller=cfg, video=video, bridge=bridge, truth=VERSION,
                evaluator=digest(EVALUATOR), overlay=OVERLAY, binary=digest(a.binary),
                backend="onnxruntime_cpu", version=ort.__version__, delay=a.delay,
                camera="off" if a.camera_off else "phase",
                initialization=initialization(a))


def host_manifest(bundle, onnx, legacy):
    files, identity = verify_bundle(bundle, legacy)
    model, manifest, labels = files
    data = json.loads(manifest.read_text())
    sha = digest(onnx)
    if (data["conversion"]["quantized"] or data["provenance"]["source_sha256"] != sha
            or legacy != (sha == LEGACY_ONNX) or onnx.suffix != ".onnx"):
        raise ValueError("require source graph of a verified floating-point bundle")
    data["artifact"] = dict(file=onnx.name, sha256=sha, size_bytes=onnx.stat().st_size)
    data["host_execution_backend"] = "ONNX Runtime CPU"
    data["reference_rknn_sha256"] = digest(model)
    return data, identity, labels


def score(rows, trace):
    """Use the actual tracking box. Retain every event and visibility stratum."""
    if len(rows) != 271 or len(trace) != 271:
        raise ValueError("incomplete trace")
    visible, accepted, events, hidden = [], [], [], []
    partial_center, estimate_center = [], []
    for i, (row, ref) in enumerate(zip(rows, trace)):
        if row["frame_id"] != i or ref["frame"] != i:
            raise ValueError("wrong frame order")
        b = corners(row["tracking_bbox"])
        observed = row["accepted"] and row["observation_valid"]
        overlap = None
        if ref["truth"] is not None:
            if ref["state"] != "visible":
                raise ValueError("cannot use IoU for occluded objects")
            overlap = iou(b, ref["truth"])
            visible.append((i, overlap))
            if observed:
                accepted.append((i, overlap))
        elif observed and ref["state"] in ("full_occlusion", "out_of_view"):
            hidden.append(i)
        if ref["partial_center"] is not None:
            partial_center.append(math.dist(center(b), ref["partial_center"]))
        if ref["estimate_center"] is not None:
            estimate_center.append(math.dist(center(b), ref["estimate_center"]))
        if row["reacquired"]:
            events.append(dict(frame=i, state=ref["state"], iou=overlap,
                               observed=observed, source=row["candidate_source"]))
    def distances(v):
        return dict(count=len(v), mean_px=mean(v) if v else None)
    return dict(measured=len(visible), iou_sum=sum(z for _, z in visible),
                visible_iou=mean(z for _, z in visible), visible_observations=len(accepted),
                below_045=[i for i, z in accepted if z < .45],
                hidden_observations=hidden, reacquired=events,
                partial_to_visible_center=distances(partial_center),
                auxiliary_to_estimate_center=distances(estimate_center))


def overview(items):
    all_events = [r for v in items.values() for r in v["reacquired"]]
    n = sum(v["measured"] for v in items.values())
    return dict(targets=len(items), measured=n, visible_iou=sum(v["iou_sum"] for v in items.values())/n,
                visible_observations=sum(v["visible_observations"] for v in items.values()),
                below_045=sum(len(v["below_045"]) for v in items.values()),
                hidden_observations=sum(len(v["hidden_observations"]) for v in items.values()),
                reacquired=len(all_events),
                reacquired_below_045=sum(r["iou"] is not None and r["iou"] < .45 for r in all_events),
                reacquired_no_iou=sum(r["iou"] is None for r in all_events),
                evaluator_pass=sum(v["verdict"] == "PASS" for v in items.values()),
                failures=dict(Counter(k for v in items.values() for k in v["failed_checks"])))


def run_one(a, ev, name, labels, manifest, env, verify=False, simulator=None):
    contract = ev.load_contract(a.root, name, VERSION)
    trace = list(trajectory(name, ev.load_truth(contract)))
    seed = initial_box(trace[0]["truth"], a.click)
    out = a.out/name
    if not verify:
        out.mkdir()
    log = out/"frames.csv"
    model = a.onnx if simulator is None else simulator.model
    cmd = [str(q) for q in (a.binary, a.tracker, a.controller, model, manifest,
                            labels, a.root/"1.mp4", *seed, a.delay, log)]
    if a.camera_off:
        cmd.append("--camera-off")
    mode = getattr(a, "isolate", None)
    if mode:
        if simulator is not None:
            raise ValueError("isolated initialization is an ONNX-only experiment")
        cmd.append("--"+mode)
    if simulator is not None:
        cmd.append("--toolkit")
    if not verify:
        with (out/"stdout.log").open("x") as stdout, (out/"stderr.log").open("x") as stderr:
            if simulator is None:
                subprocess.run(cmd, stdout=stdout, stderr=stderr, timeout=900, check=True, env=env)
            else:
                simulator.run(cmd, out, env, stdout, stderr)
    lines = (out/"stdout.log").read_text().splitlines()
    init = fields("INIT "+single(lines, "HOST_INIT"))
    end = {k: int(v) for k, v in fields("END "+single(lines, "HOST_END")).items()}
    if (end.get("camera", 1) != int(not a.camera_off)
            or end["frames"] != 271 or end["delay"] != a.delay
            or not int(mode != "fixed-car") <= end["delivered"] <= end["submitted"]
            or end["submitted"]-end["delivered"] > 1):
        raise ValueError("wrong replay summary")
    rows = ev.load_tracking_csv(log)
    result = score(rows, trace)
    with log.open() as stream:
        frame_rows = list(csv.DictReader(stream))
    if mode:
        check_isolated_init(mode, init, frame_rows[0], lines)
    requests(frame_rows, end, mode == "fixed-car")
    checks = ev.evaluate(contract, rows, "full")
    if verify:
        if json.loads((out/"evaluator.json").read_text()) != json.loads(json.dumps(checks)):
            raise ValueError("evaluator result changed")
    else:
        dump(out/"evaluator.json", checks)
    result.update(init=init, seed=seed, initial_class=frame_rows[0]["target_class_id"],
                  truth=contract["identity"]["hashes"], end=end, command=cmd,
                  verdict=checks["verdict"], evaluator_reacquisition=checks["reacquisition"],
                  failed_checks=[k for k, v in checks["gates"].items() if not v["passed"]],
                  files={p: digest(out/p) for p in ("stdout.log", "stderr.log", "frames.csv", "evaluator.json")})
    if simulator is not None:
        result["files"]["requests.jsonl"] = simulator.check(out, lines, end, trace[0])
    if verify:
        if json.loads((out/"result.json").read_text()) != result:
            raise ValueError(f"changed replay result for {name}")
        return result
    dump(out/"result.json", result)
    print(name, result["verdict"], round(result["visible_iou"], 4), len(result["below_045"]),
          len(result["hidden_observations"]), [event["frame"] for event in result["reacquired"]],
          flush=True)
    return result


def compare(before, new):
    if (before["identity"] != new["identity"] or before["scope"] not in (SCOPE, SIM_SCOPE)
            or new["scope"] != before["scope"] or before["onnx_sha256"] != LEGACY_ONNX
            or new["onnx_sha256"] == LEGACY_ONNX or set(before["targets"]) != set(TARGETS)
            or set(new["targets"]) != set(TARGETS)):
        raise ValueError("expected a matched baseline and candidate")
    differences = {}
    for key in TARGETS:
        old, cur = before["targets"][key], new["targets"][key]
        if any(old[k] != cur[k] for k in ("truth", "seed", "measured")):
            raise ValueError("different target or initialization")
        differences[key] = dict(visible_iou=cur["visible_iou"]-old["visible_iou"],
                                new_failed_checks=sorted(set(cur["failed_checks"])-set(old["failed_checks"])),
                                resolved_checks=sorted(set(old["failed_checks"])-set(cur["failed_checks"])),
                                reacquired=[old["reacquired"], cur["reacquired"]])
    return differences


def main(a, verify=False, simulator=None):
    ev = evaluator()
    if digest(ev.FULL_OBJECT_OVERLAY_PATH) != OVERLAY:
        raise ValueError("wrong full object revision")
    def model_info():
        if simulator is None:
            return host_manifest(a.bundle, a.onnx, not a.baseline)
        return simulator.manifest(a)

    def input_identity():
        identity = inputs(a)
        if simulator is not None:
            identity.update(backend="onnx_tracker_toolkit_detector", toolkit=simulator.toolkit)
        return identity

    data, bundle, labels = model_info()
    identity = input_identity()
    legacy = None
    if a.baseline:
        legacy = json.loads(a.baseline.read_text())
        if identity != legacy["identity"] or legacy["onnx_sha256"] != LEGACY_ONNX:
            raise ValueError("different baseline, rebuild with the same inputs")
        for target in TARGETS:
            base = a.baseline.parent/target
            result = legacy["targets"][target]
            if (json.loads((base/"result.json").read_text()) != result or
                    any(digest(base/k) != v for k, v in result["files"].items())):
                raise ValueError("changed baseline outputs")
    if sys.version_info[:2] != (3, 10):
        raise ValueError("use the Python 3.10 bridge environment")
    manifest = a.out/"host-manifest.json"
    if verify:
        if json.loads(manifest.read_text()) != data:
            raise ValueError("changed replay manifest")
    else:
        a.out.mkdir(parents=True, exist_ok=False)
        dump(manifest, data)
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1",
               PYTHONPATH=str(Path(sys.prefix)/"lib/python3.10/site-packages"),
               OMP_NUM_THREADS="1", MKL_NUM_THREADS="1",
               OPENBLAS_NUM_THREADS="1")
    results = {key: run_one(a, ev, key, labels, manifest, env, verify, simulator) for key in TARGETS}
    if (input_identity() != identity or model_info() != (data, bundle, labels)
            or digest(a.onnx) != data["provenance"]["source_sha256"]):
        raise ValueError("input identity changed during replay")
    report = dict(scope=SCOPE if simulator is None else SIM_SCOPE,
                  promotion=False, identity=identity, targets=results,
                  manifest_sha256=digest(manifest), onnx_sha256=digest(a.onnx),
                  reference=bundle, summary=overview(results))
    if simulator is not None:
        report["simulated_rknn_sha256"] = data["artifact"]["sha256"]
    if legacy:
        report.update(baseline_sha256=digest(a.baseline), differences=compare(legacy, report))
    if verify:
        if json.loads((a.out/"report.json").read_text()) != report:
            raise ValueError("changed replay report")
        return report
    dump(a.out/"report.json", report)
    print(report["summary"], digest(a.out/"report.json"))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "binary", "tracker", "controller", "bundle", "onnx", "out"):
        p.add_argument("--"+key, type=lambda v: Path(v).resolve(), required=True)
    p.add_argument("--baseline", type=Path, help="required for every three-class run")
    p.add_argument("--delay", type=int, choices=(1, 2), required=True)
    p.add_argument("--camera-off", action="store_true", help="omit camera motion, as in the A8 reference")
    p.add_argument("--isolate", choices=("keep-seed", "fixed-car"),
                   help="retain the measured box with auto class or force vehicle 2, no initial detection")
    p.add_argument("--check-only", action="store_true", help="verify and rescore a saved run without writing")
    clicks = p.add_mutually_exclusive_group()
    for size in (64, 128):
        clicks.add_argument(f"--center{size}", action="store_const", dest="click", const=size,
                            help=f"place a {size}px square at the rounded first-frame target center")
    args = p.parse_args()
    main(args, verify=args.check_only)
