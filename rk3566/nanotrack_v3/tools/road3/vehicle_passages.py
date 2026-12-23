"""Paired 4K host replay. Sparse review points are diagnostics, not ground truth.

The executable receives only the starting click and the decoded frame interval.
The windows and review boxes are used after inference. Frames are zero-based.
"""
import argparse
import hashlib
import json
import math
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shlex
import subprocess
import sys
from types import SimpleNamespace

from . import replay, vehicle_host_resume as host, vehicle_seq_eval as seq
from .benchmark import fields, single
from .geometry import iou
from .io_utils import digest, dump
from .passage_data import DATA, HEIGHT, WIDTH
from .tracking_boxes import corners, observed
from .vehicle_replay import profile

CONFIGS = {"v86": "1b7c7512bd98cca3a11a9a25029df3e896352e87668543c7e4d21f4ef8712986",
           "v87": "dc6cf112fe9348a91ec27e1ff1d013818cb3a4fc2de4ff5bbdd4d370237a4c35"}
FIT_CONFIG = "74a630d88b2986c408e51331a819d4c8c0d7d39f20baadfec723c3aa216c6de7"
STATIONARY_CONFIG = "ed56ce2bc04d9669c3e4f0595bc0ab6637cc24a8e222961773cf8d7d90ace182"
EXTENT_CONFIG = "6ec6768b948c2b7f2d7d48c64fccb08bb7dc0b3a9b5125e60ecbbf543e278000"
SEED_CONFIG = "a9dcbf1776c9c1634c23c3a8286ef2710a20f1ad2138a90c8819112363c8b6e8"
RETURN_CONFIG = "d7d1a4ee116645278feae52322bc519fc332a99fb3689fb52944236d8b56a37a"
PAIRS = {
    "v86-v87": CONFIGS,
    "v87-v88": {"v87": CONFIGS["v87"],
                "v88": FIT_CONFIG},
    "v88-v89": {"v88": FIT_CONFIG,
                "v89": STATIONARY_CONFIG},
    "v89-v90": {"v89": STATIONARY_CONFIG,
                "v90": EXTENT_CONFIG},
    "v90-v91": {"v90": EXTENT_CONFIG,
                "v91": SEED_CONFIG},
    "v91-v92": {"v91": SEED_CONFIG,
                "v92": RETURN_CONFIG},
    "v95-v96": {"v95": "7c8214569611f12dc42776b51de0cff25428a2854e5a20de4ce666e1b09b8efb",
                "v96": "28c90f9fda066fba057b350cde7f2a84b514a4cc8f3b5f06aba132a670717c2e"},
    "v96-v97": {"v96": "28c90f9fda066fba057b350cde7f2a84b514a4cc8f3b5f06aba132a670717c2e",
                "v97": "64cc7fbaaa51924f3b6903c3faa34a839bf646183d3b4e97513b7ce6a47f06d9"},
    "v94-v95": {"v94": "b2ae5cfc4a9e7572dd75e4d5278e19cb1d641468b233481115bbac98d79038b8",
                "v95": "7c8214569611f12dc42776b51de0cff25428a2854e5a20de4ce666e1b09b8efb"},
    "v93-v94": {"v93": "6443ffd41fc4dc266004f03b8e6a2fc929de5891b34393b8167879790f3d4daf",
                "v94": "b2ae5cfc4a9e7572dd75e4d5278e19cb1d641468b233481115bbac98d79038b8"},
    "v92-v93": {"v92": RETURN_CONFIG,
                "v93": "6443ffd41fc4dc266004f03b8e6a2fc929de5891b34393b8167879790f3d4daf"},
}
GRAPH = "62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac"
MANIFEST = "a744a56245123a4f631b14cb7f96e2b4ab3543a1a344c4f8b0f8d69f6970c68a"
LABELS = "77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2"
PLAN_SHA = DATA["provenance/passages.json"]
BATCH = 12


def valid_box(box):
    x, y, w, h = box
    return (all(type(k) is int for k in box) and min(x, y) >= 0 and min(w, h) > 0 and
            x + w <= WIDTH and y + h <= HEIGHT)


def segment(windows, t):
    for i, (start, end) in enumerate(windows):
        if t < start:
            return i
        if t <= end:
            raise ValueError("review point in an excluded interval")
    return len(windows)


def validate(plan):
    if set(plan["videos"]) != set(map(str, range(8, 13))):
        raise ValueError("expected seq8 through seq12")
    for name, case in plan["cases"].items():
        vid = plan["videos"][str(case["seq"])]
        start, end = case["start"], case["end"]
        if (not re.fullmatch(r"[0-9]+[a-z]+", name) or not valid_box(case["xywh"]) or
                not 0 <= start < end < vid["frames"] or not case["windows"] or
                case["group"] not in ("dev", "hold") or vid["name"] != f"seq{case['seq']}.mov"):
            raise ValueError(f"bad clip {name}")
        previous = start
        for left, right in case["windows"]:
            if not previous < left <= right < end:
                raise ValueError(f"overlapping or incomplete windows {name}")
            previous = right
        counts = [0] * (1 + len(case["windows"]))
        previous = start
        for t, *box in case["sparse"]:
            if not previous < t <= end or not valid_box(box):
                raise ValueError(f"bad review point {name} {t}")
            counts[segment(case["windows"], t)] += 1
            previous = t
        if min(counts[1:]) < 2:
            raise ValueError(f"missing post-occlusion checks {name}")


def read_plan(path):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != PLAN_SHA:
        raise ValueError(f"unexpected plan {path}")
    plan = json.loads(raw)
    validate(plan)
    return plan


def plan_identity(a):
    # The original read-only logs recorded a staging path for the very same
    # plan. Only retain that name when rechecking an archived run. Always
    # hash the actual external plan. New runs record the supplied path.
    archived = a.out/"inputs.json"
    if archived.exists():
        sources = json.loads(archived.read_text())["sources"]
        original = Path(__file__).with_name("passages.json")
        if sources.get(str(original)) == PLAN_SHA:
            return original
    return a.plan


def inputs(a, plan):
    import onnxruntime as ort
    hashes = {a.graph: GRAPH, a.manifest: MANIFEST, a.labels: LABELS,
              a.binary.with_name("onnx_rknn_bridge.py"): replay.BRIDGE, a.plan: PLAN_SHA,
              a.base: replay.CONTROLLER}
    hashes.update({a.tracker/k: v for k, v in replay.TRACKER.items()})
    hashes.update({a.videos/v["name"]: v["sha256"] for v in plan["videos"].values()})
    for path, expected in hashes.items():
        if digest(path) != expected:
            raise ValueError(f"unexpected input {path}")
    if a.plan_key != a.plan:
        hashes[a.plan_key] = hashes.pop(a.plan)
    hashes.update({a.binary: digest(a.binary), a.adapter: digest(a.adapter)})
    return dict(backend="host ONNX Runtime CPU", version=ort.__version__,
                sources={str(k): v for k, v in hashes.items()}, configs=a.configs)


def command(a, mode, name, case, d):
    folder = a.out/mode
    run = folder/f"{name}-d{d}"
    first, count = case["start"], case["end"] - case["start"] + 1
    argv = [a.binary, a.tracker, folder/"controller.conf", a.graph, a.manifest, a.labels,
            a.videos/f"seq{case['seq']}.mov", *case["xywh"], d, run.with_suffix(".csv"),
            "--camera-off", "--clip30", first, count]
    return run, list(map(str, argv))


def run_hashes(run):
    return {k: digest(run.with_suffix("."+k)) for k in ("csv", "command", "stdout", "stderr")}


def launch(a, item):
    run, argv = command(a, *item)
    env = dict(os.environ, PYTHONPATH=str(Path(sys.prefix)/"lib/python3.10/site-packages"),
               OMP_NUM_THREADS="1", MKL_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1")
    with run.with_suffix(".command").open("x") as out:
        out.write(shlex.join(argv) + "\n")
    with run.with_suffix(".stdout").open("x") as out, run.with_suffix(".stderr").open("x") as err:
        subprocess.run(argv, stdout=out, stderr=err, env=env, check=True)
    dump(run.with_suffix(".sha256.json"), run_hashes(run))
    print(run.parent.name, run.name, flush=True)


def setup(a):
    a.configs = PAIRS[getattr(a, "pair", "v86-v87")]
    plan = read_plan(a.plan)
    a.plan_key = plan_identity(a)
    a.graph = a.artifacts/"onnx/yolov8n_refine_r1-640/detector.onnx"
    a.manifest = a.artifacts/"road3-v81/checked-d1/host-manifest.json"
    a.labels = a.artifacts/"road3-v81/payload/v8/road3.txt"
    a.base = a.artifacts/"road3-v5/payload/controller.conf"
    identity = inputs(a, plan)
    create = not (a.batch or a.check_only or a.summarize)
    if create:
        a.out.mkdir(parents=True)
        dump(a.out/"inputs.json", identity)
    if json.loads((a.out/"inputs.json").read_text()) != identity:
        raise ValueError("changed sources")
    for mode, expected in a.configs.items():
        cfg = a.out/mode/"controller.conf"
        if create:
            cfg.parent.mkdir()
            with cfg.open("xb") as out:
                out.write(profile(a.base.read_bytes(), mode))
        if digest(cfg) != expected:
            raise ValueError(f"changed {mode} profile")
    jobs = [(m, n, c, d) for n, c in plan["cases"].items() for d in (1, 2) for m in a.configs]
    if a.batch:
        if not 1 <= a.batch <= math.ceil(len(jobs)/BATCH):
            raise ValueError("batch out of range")
        todo = jobs[(a.batch-1)*BATCH:a.batch*BATCH]
    elif a.check_only or a.summarize or a.prepare_only:
        todo = []
    else:
        todo = jobs
    if todo:
        with ThreadPoolExecutor(a.jobs) as pool:
            list(pool.map(lambda item: launch(a, item), todo))
    return plan, jobs, identity


def review(row, target, rect, active):
    """Score only at visible review points. Never credit a prediction."""
    valid = observed(row)
    box = seq.box(row, "tracking_", True)
    x, y = seq.center(box)
    tx, ty = seq.center(target)
    overlap = iou(corners(box), corners(target))
    error = math.hypot((x - tx) / target[2], (y - ty) / target[3])
    return dict(observed=valid, iou=overlap if valid else None, error=error if valid else None,
                match=valid and overlap >= .5, far=valid and error > .6,
                a8=active, a8_match=valid and active and iou(corners(rect), corners(target)) >= .5)


def counts(rows, t0, first, last, active):
    rr = rows[first-t0:last-t0+1]
    if len(rr) != last-first+1:
        raise ValueError("window outside clip")
    return dict(first=first, last=last, frames=len(rr), observations=sum(map(observed, rr)),
                predicted=sum(r["control_source"] == "MOTION_SEARCH" for r in rr),
                a8=sum(i in active for i in range(first-t0, last-t0+1)),
                reacquired=[i for i, r in enumerate(rr, first) if r["reacquired"] == "1"])


def read_trace(adapter, cfg, run, case, d):
    """Check the A8 replay and start decision before applying any reference labels."""
    log, frames = run.with_suffix(".stdout"), run.with_suffix(".csv")
    lines = log.read_text().splitlines()
    t0 = case["start"]
    spec = SimpleNamespace(frames=case["end"] - t0 + 1, width=WIDTH, height=HEIGHT)
    expected = f"first={t0} count={spec.frames} width={WIDTH} height={HEIGHT}"
    if single(lines, "HOST_CLIP") != expected:
        raise ValueError(f"incorrect input interval {log}")
    rows, _, rects, active = host.read(adapter, cfg, log, frames, spec, str(d), False)
    if (any(int(r["timestamp_ms"]) != i*33333//1000 or int(r["frame_id"]) != i
            for i, r in enumerate(rows)) or
            any(r["reacquired"] == "1" and (not observed(r) or r["control_source"] != "OBSERVATION"
                or r["observation_present"] != "1" or int(r["recovery_confirmation_hits"]) < 2)
                for r in rows[1:])):
        raise ValueError(f"timestamp or recovery verification mismatch {log}")
    init = fields("init " + single(lines, "HOST_INIT"))
    if init.get("adopted") not in ("0", "1") or rows[0]["state_change_reason"] != "INITIALIZED":
        raise ValueError(f"invalid click decision {log}")
    if init["adopted"] == "0" and tuple(case["xywh"]) != seq.box(rows[0], "tracking_", True):
        raise ValueError(f"changed fallback click {log}")
    init.update(status=rows[0]["target_class_status"], class_id=rows[0]["target_class_id"],
                box=seq.box(rows[0], "tracking_", True))
    return init, rows, rects, active


def score(adapter, cfg, run, case, d):
    init, rows, rects, active = read_trace(adapter, cfg, run, case, d)
    t0 = case["start"]
    points = []
    for t, *b in case["sparse"]:
        i = t-t0
        points.append(dict(frame=t, event=segment(case["windows"], t),
                           **review(rows[i], b, rects[i], i in active)))
    windows = [counts(rows, t0, left, right, active) for left, right in case["windows"]]
    summary = dict(init=init, points=points, windows=windows,
                   clip=counts(rows, t0, t0+1, case["end"], active))
    if case["seq"] == 8 and t0 == 375:
        summary["heavy"] = counts(rows, t0, 540, 570, active)
    return summary


def metrics(results):
    all_points = [p for r in results for p in r["points"]]
    post = [p for p in all_points if p["event"]]
    before = [p for p in all_points if not p["event"]]
    events = [[p for p in r["points"] if p["event"] == j+1]
              for r in results for j in range(len(r["windows"]))]
    if any(len(e) < 2 for e in events):
        raise ValueError("two review points required after each interval")

    def tail(e, threshold):
        return all(p["observed"] and p["iou"] >= threshold for p in e[-2:])

    return dict(clips=len(results), observations=sum(r["clip"]["observations"] for r in results),
                events=len(events), pre=len(before), pre_match=sum(p["match"] for p in before),
                post=len(post), matches=sum(p["match"] for p in post),
                gross=sum(p["far"] for p in post), no_observation=sum(not p["observed"] for p in post),
                a8_matches=sum(p["a8_match"] for p in post),
                tail40=sum(tail(e, .4) for e in events), tail50=sum(tail(e, .5) for e in events),
                tail60=sum(tail(e, .6) for e in events),
                all_points=sum(all(p["match"] for p in e) for e in events))


def check_initialization(paired, pair, name, case, mode, init):
    # The CLI, video segment and original selection have already been checked.
    # Allow only the declared alignment changes for their respective pairs.
    # Repeats within a profile must agree across delayed schedules.
    profiles = paired.setdefault(name, {})
    if profiles.setdefault(mode, init) != init:
        raise ValueError(f"different initial conditions {name} {mode}")
    if len(profiles) < 2 or all(v == init for v in profiles.values()):
        return
    if pair == "v95-v96" and set(profiles) == {"v95", "v96"}:
        before, after = profiles["v95"], profiles["v96"]
        x, y, w, h = case["xywh"]
        bx, by, bw, bh = before["box"]
        # Only the measured long vehicle can retain its original extent.
        # Use small tolerances for the rounded coordinates in the trace.
        left, right = bx-x, x+w-bx-bw
        if (w >= 3*h > 0 and before["seed"] == "UNIQUE_SAME_FRAME_CLICK" and
                before["adopted"] == "1" and after["adopted"] == "0" and
                before["class_id"] == after["class_id"] == "2" and
                before["status"] == after["status"] == "ESTABLISHED" and
                after["seed"] == "VEHICLE_SHORT_BODY" and
                tuple(after["box"]) == tuple(case["xywh"]) and
                .62*w-.01 <= bw <= .90*w+.01 and .80*h-.01 <= bh <= 1.34*h+.01 and
                abs(by-y+.5*(bh-h)) <= .17*h+.01 and
                min(abs(left), abs(right)) <= .07*w+.01 and max(left, right) >= .12*w-.01):
            return
    if pair == "v90-v91" and set(profiles) == {"v90", "v91"}:
        _, _, w, h = case["xywh"]
        if w >= 320 and w >= 2*h:
            return
        before, after = profiles["v90"], profiles["v91"]
        if (h > w and before["adopted"] == "1" and after["adopted"] == "0" and
                before["class_id"] == after["class_id"] == "2" and
                before["status"] == after["status"] and
                after["seed"] == "VEHICLE_OFF_CENTER_EXPANSION" and
                tuple(after["box"]) == tuple(case["xywh"])):
            return
    raise ValueError(f"different initial conditions {name}")


def evaluate(a, plan, jobs):
    data, paired = [], {}
    for item in jobs:
        mode, name, case, d = item
        path, argv = command(a, *item)
        if shlex.split(path.with_suffix(".command").read_text()) != argv:
            raise ValueError(f"different CLI {path}")
        result = score(a.adapter, Path(argv[2]), path, case, d)
        check_initialization(paired, a.pair, name, case, mode, result["init"])
        files = run_hashes(path)
        if files != json.loads(path.with_suffix(".sha256.json").read_text()):
            raise ValueError(f"changed output {path}")
        data.append(dict(mode=mode, name=name, group=case["group"], delay=d, files=files, **result))
    summary = {f"{m}-{g}-d{d}": metrics([r for r in data if r["mode"] == m and
               r["delay"] == d and (g == "all" or g == r["group"])])
               for m in a.configs for d in (1, 2) for g in ("dev", "hold", "all")}
    return json.loads(json.dumps(dict(summary=summary, runs=data), allow_nan=False))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("binary", "adapter", "videos", "tracker", "artifacts", "out", "plan"):
        parser.add_argument("--"+key, type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument("--pair", choices=PAIRS, default="v86-v87")
    parser.add_argument("--jobs", type=int, default=2, choices=range(1, 9))
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument("--prepare-only", action="store_true")
    actions.add_argument("--batch", type=int, choices=range(1, 14))
    actions.add_argument("--summarize", action="store_true")
    actions.add_argument("--check-only", action="store_true")
    a = parser.parse_args()
    plan, jobs, identity = setup(a)
    if a.prepare_only or a.batch:
        if inputs(a, plan) != identity:
            raise ValueError("changed inputs during batch")
        print(f"{len(jobs)} runs in {math.ceil(len(jobs)/BATCH)} batches")
        return
    results = evaluate(a, plan, jobs)
    if inputs(a, plan) != identity:
        raise ValueError("input changed during replay")
    report = a.out/"review.json"
    if not a.check_only:
        dump(report, results)
    if results != json.loads(report.read_text()):
        raise ValueError("review results or trace hashes differ")
    print(json.dumps(results["summary"], sort_keys=True))


if __name__ == "__main__":
    main()
