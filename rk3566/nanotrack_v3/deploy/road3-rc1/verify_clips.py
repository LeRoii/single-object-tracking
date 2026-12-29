#!/usr/bin/env python3
"""Fresh inference on the 107 retained, pixel-checked episodes at both standard delays."""
import argparse
import csv
import hashlib
from types import SimpleNamespace
import json
import os
from pathlib import Path
import shlex
import subprocess

from verify_replay import (CONFIG, PINS, VIDEOS, HOST_ONLY, check, difference, index, save,
                           sha, verify_inputs, adapter_output)
from road3 import vehicle_passages as vp

CATALOG = "29b8a46ff706f1f9ff42f566f03c2b5bb7b6851ab1cfccab7063f564fe342a40"
CAPTURED = "ff391fccf92f1ee79cece10512e045bb94a9a571f8898f0f43766c6886d94ad4"


def arguments():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("history", "stage", "segments", "tracker", "detector", "host-manifest",
                "replay", "adapter", "out", "archive"):
        p.add_argument("--"+key, type=Path, required=True)
    p.add_argument("--first", type=int, default=0)
    p.add_argument("--count", type=int, default=214)
    p.add_argument("--verify", action="store_true")
    return p.parse_args()


def jobs(a):
    verify_inputs(a.stage)
    check(sha(a.archive) == CAPTURED and sha(a.history/"v97.conf") == sha(CONFIG) ==
          sha(a.stage/"config/controller.conf"), "V9.7 mismatch")
    for rel, expected in PINS.items():
        check(sha(a.history/rel) == expected, rel)
    for name, digest in HOST_ONLY.items():
        check(sha({"detector.onnx":a.detector, "host-manifest.json":a.host_manifest}.get(
            name, a.tracker/name)) == digest, name)
    record = a.segments/"hashes.sha256"
    catalog = a.segments/"catalog.json"
    check(sha(record) == CATALOG, "segments checksum identity")
    entries = index(record)
    check(sha(catalog) == entries[str(catalog)], "catalog mismatch")
    segments = json.loads(catalog.read_text())
    chosen = {}
    for rel, pin in json.loads(a.archive.read_text()).items():
        path = a.history/rel
        key, delay = path.stem.rsplit("-d", 1)
        check(delay in ("1", "2") and sha(path) == pin["command"], path)
        argv = shlex.split(path.read_text())
        entry = segments[key]
        if int(argv[-1]) != entry["count"]:
            continue  # seven short prefixes with a separately stored extended run
        check(key == entry["key"] and argv[6] == entry["source"] and argv[11] == delay and
              argv[13:15] == ["--camera-off", "--clip30"] and int(argv[-2]) == entry["first"]
              and entries[entry["file"]] == entry["sha256"] and
              VIDEOS[Path(argv[6]).name] == entry["video_sha256"] and
              entry["first"] - entry["prefix"] == entry["local"] and
              entry["last"] - entry["first"] + 1 == len(entry["bgr_sha256"]) == entry["count"]
              and path.stem not in chosen, path)
        chosen[path.stem] = (path, entry, argv, pin)
    check(len(chosen) == 214 and len(segments) == 107, "episode count mismatch")
    return sorted(chosen.items())


def compare(a, name, job):
    old, entry, argv, pin = job
    n = entry["count"]
    dest = a.out/name
    source = Path(entry["file"])
    check(sha(source) == entry["sha256"] and sha(old.with_suffix(".csv")) == pin["csv"] and
          sha(old.with_suffix(".stdout")) == pin["log"], name)
    base = dest/"trace"
    cmd = list(map(str, [a.replay, a.tracker, CONFIG, a.detector, a.host_manifest,
                   a.stage/"models/detector/road3.txt",source,*argv[7:12],base.with_suffix(".csv"),
                   "--camera-off","--clip30",entry["local"],n]))
    if not a.verify:
        dest.mkdir(exist_ok=False, parents=True)
        save(dest/"command.json", dict(command=cmd, source_sha256=entry["sha256"],
             start0=entry["first"], reference=str(old), replay=sha(a.replay), adapter=sha(a.adapter)))
        env = dict(os.environ, OPENBLAS_NUM_THREADS="1", MKL_NUM_THREADS="1", OMP_NUM_THREADS="1")
        with base.with_suffix(".stdout").open("x") as out, base.with_suffix(".stderr").open("x") as err:
            subprocess.run(cmd, check=True, stdout=out, stderr=err, env=env)
    previous = json.loads((dest/"command.json").read_text())
    check(previous == dict(command=cmd, source_sha256=entry["sha256"], start0=entry["first"],
          reference=str(old), replay=sha(a.replay), adapter=sha(a.adapter)), "command changed")
    spec = SimpleNamespace(frames=n, width=3840, height=2160)
    case = dict(start=entry["local"],end=entry["local"]+n-1,xywh=list(map(int,argv[7:11])))
    init, rows, _, active = vp.read_trace(a.adapter, CONFIG, base, case, int(argv[11]))
    with old.with_suffix(".csv").open() as f:
        diffs = difference(list(csv.DictReader(f)), rows)
    abi = adapter_output(a.adapter,base.with_suffix(".stdout"),spec)
    def host(log):
        return [line for line in log.read_text().splitlines()
                if line.startswith("HOST_") and not line.startswith("HOST_CLIP ")]
    api = hashlib.sha256(abi).hexdigest()
    rec = dict(frames=n, reference=pin, difference=diffs, api=api, api_equal=api == pin["api"],
               accepted=sum(row["accepted"]=="1" for row in rows[1:]), available=len(active), init=init,
               host_equal=host(base.with_suffix(".stdout"))==host(old.with_suffix(".stdout")),
               files={p.name:sha(p) for p in sorted(dest.iterdir()) if p.name!="result.json"})
    if not a.verify:
        save(dest/"result.json",rec)
    else:
        check(json.loads((dest/"result.json").read_text()) == json.loads(json.dumps(rec)), name)
    print(name,n,rec["api_equal"],rec["host_equal"],list(diffs),flush=True)


if __name__ == "__main__":
    args = arguments()
    check(0 <= args.first < 214 and 0 < args.count <= 214-args.first, "invalid range")
    for key, inputs in jobs(args)[args.first:args.first+args.count]:
        if not args.verify and (args.out/key/"result.json").is_file():
            continue
        compare(args, key, inputs)
