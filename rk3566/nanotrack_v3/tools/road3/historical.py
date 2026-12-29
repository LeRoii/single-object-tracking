"""Recompute the pinned December 16-17 A8 reference. Never a new acceptance run."""
import argparse
import csv
from collections import Counter, defaultdict
from pathlib import Path
import re

from .benchmark import BASE, fields, keyed, single, stats, write
from .io_utils import digest
from .replay import CONTROLLER

INPUTS = "05a5e0f6e4a292d08975f94fa69113d9b153624780285ade6cd51c8d910017de"
FILES = ("launch.txt", "inputs.sha256", "frames.log", "stderr.log", "debug/events.log")
STALE_MS = 150


def callbacks(events):
    prev = None
    for line in events:
        if not line.startswith("CALL_END "):
            continue
        data = fields(line)
        call, ep, idx, start, end, duration = [int(data[k]) for k in
            ("call", "episode", "index", "begin_us", "mono_us", "callback_us")]
        if end-start != duration or duration <= 0 or idx < 0:
            raise ValueError("bad callback timing")
        if prev and (start < prev[4] or ep < prev[1] or call <= prev[0]):
            raise ValueError("out-of-order callbacks")
        interval = 0
        if prev and prev[1] == ep:
            if call != prev[0]+1 or idx != prev[2]+1:
                raise ValueError("callback gap in an episode")
            if idx > 1:
                interval = start-prev[3]
        elif idx != 0:
            raise ValueError("episode missing initialization")
        prev = call, ep, idx, start, end
        yield ep, idx, start, duration, interval


def collect(root, values):
    hashes = {k: digest(root/k) for k in FILES}
    if hashes["inputs.sha256"] != INPUTS:
        raise ValueError("different input manifest")
    launch = (root/"launch.txt").read_text().split()
    if not {"version=main@5e24d55", "AI_CAMERA_MOTION=0", "AI_CONTROL_LIMIT=0",
            "AI_DEBUG_IMAGES=0"}.issubset(launch):
        raise ValueError("unexpected historical launch")
    lines = (root/"stderr.log").read_text(errors="replace").splitlines()
    worker = fields("ID "+single(lines, "AI_DET_WORKER"))
    if worker["requested_cpus"] != "4" or worker["affinity_error"] != "0":
        raise ValueError("unexpected worker affinity")
    infer = keyed(lines, "AI_DET_INFER", "frame")
    submitted = keyed(lines, "AI_DET_SUBMIT", "frame")
    with (root/"debug/events.log").open() as stream:
        calls = list(callbacks(stream))
    sources, delivered, needed, index = {}, set(), set(), {}
    with (root/"frames.log").open(newline="") as stream:
        for i, (r, call) in enumerate(zip(csv.DictReader(stream), calls, strict=True), 1):
            episode, idx, start, elapsed, interval = call
            ts = int(r["timestamp_ms"])
            init = r["state_change_reason"] == "INITIALIZED"
            if (int(r["frame_id"]) != i or init != (idx == 0) or r["detector_error"]
                    or not 0 <= ts-start//1000 <= 3):
                raise ValueError("inconsistent CSV and callback stream")
            index[i] = episode, idx
            phase = "INIT" if init else r["tracking_phase"]
            values["callback_"+phase+"_ms"].append(elapsed/1000)
            if interval:
                values["in_episode_start_interval_us"].append(interval)
            if init or r["detector_requested"] == "1":
                needed.add(i)
                if i not in submitted or i not in infer or int(submitted[i]["bytes"]) != 416*416*3:
                    raise ValueError("missing detection or different crop")
                if not init:
                    sources[i] = ts
                prefix = "init_" if init else "async_"
                for k in ("wall_ms", "pre_ms", "infer_ms", "post_ms", "thread_cpu_ms"):
                    values[prefix+k].append(float(infer[i][k]))
                values[prefix+"submit_ms"].append(float(submitted[i]["total_ms"]))
            if bool(r["detector_batch_frame_id"]) != bool(r["detector_batch_age_ms"]):
                raise ValueError("partial batch record")
            if r["detector_batch_frame_id"]:
                src, age = int(r["detector_batch_frame_id"]), int(r["detector_batch_age_ms"])
                if (src not in sources or src in delivered or index[src][0] != episode
                        or ts-sources[src] != age or age < 0):
                    raise ValueError("inconsistent detector batch")
                values["returned_age_ms"].append(age)
                values["returned_frame_lag"].append(i-src)
                delivered.add(src)
    if set(infer) != needed or set(submitted) != needed or not calls:
        raise ValueError("extra or missing detection records")
    if any(digest(root/k) != value for k, value in hashes.items()):
        raise ValueError("log changed during measurement")
    missing = {i: ("episode_end" if i == len(calls) or index[i][0] != index[i+1][0]
                   else "within_episode") for i in sorted(set(sources)-delivered)}
    return dict(files=hashes, path=str(root), frames=len(calls), inferences=len(needed),
                not_in_csv_batch=missing)


def run(root, controller, out):
    if (digest(controller) != CONTROLLER or
            re.findall(r"^detector_stale_ms=(\d+)$", controller.read_text(), re.M) != [str(STALE_MS)]):
        raise ValueError("wrong historical controller")
    dirs = sorted(root.resolve().glob("review-2026121[67]/raw/run_2026121[67]_*"))
    if len(dirs) != 12:
        raise ValueError("expected the 12 archived runs")
    values = defaultdict(list)
    logs = [collect(d, values) for d in dirs]
    ages = values["returned_age_ms"]
    intervals = values["in_episode_start_interval_us"]
    summary = {k: stats(v, minimum=1) for k, v in values.items()}
    missing = Counter(v for log in logs for v in log["not_in_csv_batch"].values())
    if (sum(log["frames"] for log in logs) != 56108 or len(values["init_wall_ms"]) != 390
            or len(values["async_wall_ms"]) != 1429 or len(ages)+sum(missing.values()) != 1429):
        raise ValueError("incomplete reference corpus")
    manifest = (dirs[0]/"inputs.sha256").read_text()
    if BASE["model"] not in manifest or CONTROLLER not in manifest:
        raise ValueError("wrong historical model")
    report = dict(scope="historical A8 timing only", promotion=False, inputs_sha256=INPUTS,
                  recorded_inputs={Path(p).name: sha for sha, p in
                                   (line.split() for line in manifest.splitlines())},
                  runs=logs, stats=summary, returned_frame_lag=dict(Counter(values["returned_frame_lag"])),
                  missing_batches=dict(missing), returned_over_150_ms=sum(v > STALE_MS for v in ages),
                  active_start_fps=1.e6*len(intervals)/sum(intervals))
    write(out, report)
    print(digest(out), report["active_start_fps"], report["returned_frame_lag"], dict(missing))
    for k in ("init_wall_ms", "async_wall_ms", "callback_TRACKING_ms", "returned_age_ms"):
        print(k, summary[k])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("root", "controller", "out"):
        p.add_argument("--"+arg, type=Path, required=True)
    args = p.parse_args()
    run(args.root, args.controller, args.out)
