#!/usr/bin/env python3
"""Compare RC1 to the archived V9.7 CPU baseline. No board or pod operations."""
import argparse
from collections import Counter
import csv
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
from types import SimpleNamespace

from offline import ROOT, HOST_ONLY, check, index, sha
from audit import verify_inputs

sys.path.insert(0, str(ROOT.parents[1]/"tools"))
from road3 import vehicle_host_resume as api, vehicle_seq_eval as seq

TIMES = {"runtime_ms", "tracker_ms", "display_runtime_p95_ms", "detector_preprocess_ms",
         "detector_inference_ms", "detector_postprocess_ms", "detector_total_ms"}
PINS = {"regression.json": "e3ef8dd2ef32ae33ea0c8181730c759e98de7e93f58c2cfae9d1ab86dab27de2",
        "debug/test_a8_adapter": "0ab24a610e86d2398c05363e89b31cf1a0397ce75fc5e5e994def520abfc5b85",
        "host/road3_host_replay": "941d1c2724c81d1b7f2277bba4d3d8c746f465bcdd665b5fe1555bfcb45c7cf3"}
VIDEOS = index(ROOT/"offline-videos.sha256")
CONFIG = ROOT/"config/controller.conf"


def save(path, obj):
    with path.open("x") as out:
        json.dump(obj, out, sort_keys=True, indent=2)
        out.write("\n")


def difference(before, after):
    check(len(before) == len(after) and before and before[0].keys() == after[0].keys()
          and TIMES <= before[0].keys(), "different schema or length")
    diffs = {}
    for i, (left, right) in enumerate(zip(before, after)):
        for key in left:
            if key not in TIMES and left[key] != right[key]:
                item = diffs.setdefault(key, {"first": i, "count": 0})
                item.update(last=i, count=item["count"]+1)
    return diffs


def adapter_output(binary, log, spec):
    samples = [s[8:] for s in log.read_text().splitlines() if s.startswith("HOST_A8 ")]
    check(len(samples) == spec.frames-1, log)
    obj = subprocess.run([binary, "--replay-outputs", CONFIG, str(spec.width), str(spec.height)],
                         input=("\n".join(samples)+"\n").encode(), capture_output=True, check=True)
    check(len(obj.stdout.splitlines()) == len(samples), "incomplete adapter replay")
    return obj.stdout


def expected(a):
    hist = json.loads((a.history/"regression.json").read_text())
    for n, spec in seq.SEQUENCES.items():
        video = a.sot / ("seq7.MOV" if n == 7 else f"seq{n}.mov")
        for delay in (["1", "2", "alternate"] if n == 1 else ["1"]):
            name = f"s{n}-d{delay}"
            old = a.history / ("v97-" + name)
            record = hist[old.name]
            yield (name, video, list(map(str, spec.seed)), delay, spec, old.with_suffix(".csv"),
                   old.with_suffix(".stdout"), record["csv"], record["log"], [f"--seq{n}"])
    for delay in ("1", "2"):
        for n in range(1, 11):
            car = f"car_{n:03d}"
            name = f"{car}-d{delay}"
            directory = a.history/f"v97-d{delay}"/car
            record = json.loads((directory/"result.json").read_text())
            cmd = record["command"]
            check(len(cmd) == 14 and cmd[11] == delay and cmd[13] == "--camera-off" and
                  sha(Path(cmd[2])) == sha(CONFIG) and sha(Path(cmd[5])) == sha(a.labels) and
                  sha(Path(cmd[4])) == HOST_ONLY["host-manifest.json"] and
                  hist[name]["after"] == record["files"]["frames.csv"], name)
            yield (name, a.occ/"1.mp4", cmd[7:11], delay, SimpleNamespace(frames=271, width=1920,
                   height=1080), directory/"frames.csv", directory/"stdout.log", hist[name]["after"],
                   record["files"]["stdout.log"], [])


def run(a, name, video, seed, delay, spec, old_csv, old_log, csvsha, logsha, extra):
    sub = a.out/name
    video = video.resolve()
    check(sha(old_csv) == csvsha and sha(old_log) == logsha and
          sha(video) == VIDEOS[video.name], f"input mismatch {name}")
    sub.mkdir(parents=True, exist_ok=False)
    log, frames = sub/"stdout.log", sub/"frames.csv"
    cmd = [a.replay, a.tracker, CONFIG, a.detector, a.host_manifest, a.labels, video,
           *seed, delay, frames, "--camera-off", *extra]
    inputs = {str(p): sha(p) for p in [a.replay, a.adapter, CONFIG, video, a.labels, a.detector,
                                       a.host_manifest, *a.tracker.glob("*.onnx"), old_csv, old_log]}
    save(sub/"command.json", dict(command=list(map(str, cmd)), inputs=inputs))
    env = dict(os.environ, OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="1", MKL_NUM_THREADS="1")
    with log.open("x") as out, (sub/"stderr.log").open("x") as err:
        subprocess.run(cmd, stdout=out, stderr=err, check=True, env=env)
    rows, fits, rects, active = api.read(a.adapter, CONFIG, log, frames, spec, delay, bool(extra))
    if extra == ["--seq1"]:
        api.continuity(rows, fits, rects, active, strict=True, follow=True)
        if delay == "1":
            check(all(rows[i]["tracking_phase"] == "SEARCHING" and i not in active and
                      rows[i]["control_valid"] == rows[i]["accepted"] == "0"
                      for i in range(432,441)), "seq1 432..440 changed")
    with old_csv.open() as stream:
        diffs = difference(list(csv.DictReader(stream)), rows)
    baseline = adapter_output(a.history/"debug/test_a8_adapter", old_log, spec)
    emitted = adapter_output(a.adapter, log, spec)
    changed = sum(x != y for x, y in zip(baseline.splitlines(), emitted.splitlines(), strict=True))
    old_lines = [s for s in old_log.read_text().splitlines() if s.startswith("HOST_")]
    lines = [s for s in log.read_text().splitlines() if s.startswith("HOST_")]
    record = dict(frames=len(rows), accepted=sum(r["accepted"] == "1" for r in rows[1:]),
                  available=len(active), available_not_accepted=[i for i in active if rows[i]["accepted"] != "1"],
                  unavailable_control_valid=[i for i,r in enumerate(rows)
                                             if i and i not in active and r["control_valid"] == "1"],
                  host_records_equal=lines == old_lines, changed_api_rows=changed, difference=diffs,
                  v97_api_sha256=hashlib.sha256(baseline).hexdigest(),
                  rc1_api_sha256=hashlib.sha256(emitted).hexdigest(),
                  files={p.name: sha(p) for p in sorted(sub.iterdir())})
    save(sub/"result.json", record)
    print(name, len(rows), len(active), "api_differences", changed, "other_fields", len(diffs), flush=True)


def archive(a):
    """Audit adapter changes on captured 4K outputs. Never reuses detections for inference."""
    paths = sorted(a.history.glob("*/v97/*-d?.command"))
    check(len(paths) == 228, "incomplete historical 4K set")
    records = {}
    for path in paths:
        cmd = shlex.split(path.read_text())
        hashes = json.loads(path.with_suffix(".sha256.json").read_text())
        check(len(cmd) == 17 and cmd[13:15] == ["--camera-off", "--clip30"]
              and sha(Path(cmd[2])) == sha(CONFIG) and
              hashes == {k: sha(path.with_suffix("."+k)) for k in ("csv", "stdout", "stderr", "command")},
              path)
        spec = SimpleNamespace(frames=int(cmd[-1]), width=3840, height=2160)
        log = path.with_suffix(".stdout")
        expected_clip = f"HOST_CLIP first={cmd[15]} count={cmd[16]} width=3840 height=2160"
        check(expected_clip in log.read_text().splitlines(), path)
        before = adapter_output(a.history/"debug/test_a8_adapter", log, spec)
        after = adapter_output(a.adapter, log, spec)
        check(before == after, f"changed adapter output on {path}")
        records[str(path.relative_to(a.history))] = dict(frames=spec.frames, command=hashes["command"],
                      csv=hashes["csv"], log=hashes["stdout"], api=hashlib.sha256(after).hexdigest())
    check(len({Path(s).stem for s in records}) == 214, "unexpected duplicates")
    a.out.mkdir(exist_ok=True, parents=True)
    save(a.out/"archive.json", records)
    print("4K logfile pairs", len(records), "callbacks", sum(r["frames"]-1 for r in records.values()))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("history", "stage", "tracker", "detector", "host-manifest", "sot", "occ", "replay",
                 "adapter", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--case", default="all", help="s1-d1, car_003-d2, archive or all")
    a = p.parse_args()
    check(all(v.is_absolute() for v in vars(a).values() if isinstance(v, Path)), "use absolute paths")
    a.labels = a.stage/"models/detector/road3.txt"
    verify_inputs(a.stage)
    check(sha(CONFIG) == sha(a.stage/"config/controller.conf") == sha(a.history/"v97.conf"),
          "controller differs from V9.7")
    for key, digest in PINS.items():
        check(sha(a.history/key) == digest, key)
    for key, digest in HOST_ONLY.items():
        check(sha({"host-manifest.json": a.host_manifest, "detector.onnx": a.detector}.get(
            key, a.tracker/key)) == digest, key)
    if a.case in ("all", "archive"):
        archive(a)
        if a.case == "archive":
            return
    jobs = [j for j in expected(a) if a.case in (j[0], "all")]
    check(len(jobs) == (29 if a.case == "all" else 1), "unknown or missing case")
    for job in jobs:
        run(a, *job)


if __name__ == "__main__":
    main()
