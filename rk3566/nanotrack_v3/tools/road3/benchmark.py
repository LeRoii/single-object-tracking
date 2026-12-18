"""Collect two fixed-ROI native Debug runs on an RK3588 development board."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import re
import statistics
import subprocess

from verify_detector_manifest import load_and_verify_manifest, sha256_file

VIDEO = "eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d"
TRACE = "e553bb20513f750471fcbddf160b6910727d446d6eeb29dd01296491036a9718"
BASE = {"model": "8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c",
        "manifest": "ac2b536c3a46761138ecc67a2be865890b8bc0bbe2fb7195c2bb8b12d34049c9",
        "labels": "41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992"}


def write(path, data):
    with path.open("x", encoding="utf-8") as output:
        json.dump(data, output, indent=2, allow_nan=False, sort_keys=True)
        output.write("\n")


def fields(line):
    items = line.split()[1:]
    found = dict(item.split("=", 1) for item in items)
    if len(found) != len(items):
        raise ValueError("duplicate field")
    return found


def single(lines, name):
    matches = [s[len(name)+1:] for s in lines if s.startswith(name+" ")]
    if len(matches) != 1 or not matches[0].strip():
        raise ValueError(f"expected exactly one {name}")
    return matches[0].strip()


def keyed(lines, name, field):
    out = {}
    for line in lines:
        if not line.startswith(name+" "):
            continue
        row = fields(line)
        key = int(row[field])
        if key in out:
            raise ValueError(f"duplicate {name} for {key}")
        out[key] = row
    return out


def stats(samples, minimum=1000):
    values = sorted(samples)
    if (minimum < 1 or len(values) < minimum or
            not all(math.isfinite(v) and v >= 0 for v in values)):
        raise ValueError(f"expected {minimum} or more valid observations")
    return dict(count=len(values), mean=statistics.mean(values),
                p50=statistics.median(values), p95=values[math.ceil(.95*len(values))-1],
                p99=values[math.ceil(.99*len(values))-1], maximum=max(values))


def parse(stdout, stderr, expected):
    lines = stdout.splitlines()
    trace = stderr.splitlines()
    identity = fields("ID "+single(lines, "ROAD3_ID"))
    if any(identity.get(key) != value for key, value in expected.items()):
        raise ValueError("model, binary or fixed inputs changed")
    if (identity["confidence"], identity["nms"], identity["video"], identity["trace"]) != (
            "0.25", "0.45", VIDEO, TRACE):
        raise ValueError("unexpected benchmark configuration")
    worker = fields("WORKER "+single(trace, "AI_DET_WORKER"))
    if worker["affinity_error"] != "0" or worker["requested_cpus"] != "4":
        raise ValueError("missing CPU affinity")
    end = fields("END "+single(lines, "ROAD3_END"))
    n = 2*271*5
    ids = set(range(1, n+1))
    rows = keyed(lines, "ROAD3_ROW", "id")
    submit = keyed(trace, "AI_DET_SUBMIT", "frame")
    infer = keyed(trace, "AI_DET_INFER", "frame")
    if (int(end["requests"]) != n or set(rows) != ids or set(infer) != ids or set(submit) != ids
            or int(end["maxrss_kib"]) <= 0):
        raise ValueError("incomplete trace")
    timings = dict(init=[], async_worker=[])
    for i in range(1, n+1):
        r, t, s = rows[i], infer[i], submit[i]
        index, slot = divmod(i-1, 2)
        rep, frame = divmod(index, 271)
        init = (frame+rep+slot) % 2 != 0
        if (int(r["pass"]) != rep or int(r["frame"]) != frame or r["mode"] != ("init" if init else "async")
                or int(t["cpu"]) not in range(4, 8) or int(s["bytes"]) != 416*416*3
                or not 0 <= int(r["kept"]) <= int(r["raw"])):
            raise ValueError("unexpected request identity or crop size")
        vals = {k: float(t[k]) for k in ("pre_ms", "infer_ms", "post_ms", "wall_ms", "thread_cpu_ms")}
        vals.update(response_ms=float(r["response_ms"]), submit_ms=float(s["total_ms"]),
                    total_ms=float(r["total_ms"]))
        if (any(not math.isfinite(v) or v < 0 for v in vals.values()) or vals["wall_ms"] <= 0
                or abs(sum(vals[k] for k in ("pre_ms", "infer_ms", "post_ms"))-vals["total_ms"]) > .004
                or vals["wall_ms"]+.002 < vals["total_ms"] or vals["response_ms"]+.002 < vals["wall_ms"]):
            raise ValueError("inconsistent timings")
        if rep:
            timings["init" if init else "async_worker"].append(vals)
    return dict(identity=identity, runtime=single(lines, "ROAD3_RUNTIME"),
                driver=single(lines, "ROAD3_DRIVER"), maxrss_kib=int(end["maxrss_kib"]),
                **{mode: {k: stats(v[k] for v in records) for k in records[0]}
                   for mode, records in timings.items()})


def comparison(before, after):
    for field in ("binary", "opencv", "video", "trace", "confidence", "nms"):
        if before["identity"][field] != after["identity"][field]:
            raise ValueError(f"mismatched {field}")
    if before["runtime"] != after["runtime"] or before["driver"] != after["driver"]:
        raise ValueError("runtime or driver changed")
    if (any(before["identity"][key] != value for key, value in BASE.items())
            or before["identity"]["classes"] != "9" or after["identity"]["classes"] != "3"):
        raise ValueError("not the legacy and new Road3 pair")
    relative, historical = {}, {}
    for mode, stat, limit in (("async_worker", "mean", 55.73), ("async_worker", "p95", 58.76),
                              ("init", "mean", 50.97)):
        key = f"{mode}_{stat}_ms"
        ref, obs = [item[mode]["wall_ms"][stat] for item in (before, after)]
        relative[key] = dict(before=ref, after=obs, ratio=obs/ref, within_10pct=obs <= ref*1.10)
        historical[key] = dict(target=limit, within_target=obs <= limit)
    return dict(paired=relative, historical_reference=historical, tracking_fps=None,
                tracking_callback_p95=None, stale_rate=None, promotion=False,
                boundary="AI_DET_INFER.wall_ms only, no concurrent tracker or pod acceptance")


def verify_bundle(root, baseline, *, reviewed_manifest_sha256=None):
    manifest = root/"detector-manifest.json"
    info = load_and_verify_manifest(manifest, expected_target="rk3588")
    files = [root/info["artifact"]["file"], manifest, root/info["labels"]["file"]]
    hashes = dict(zip(("model", "manifest", "labels"), [sha256_file(p) for p in files]))
    if baseline:
        if hashes != BASE or reviewed_manifest_sha256 is not None:
            raise ValueError("wrong VisDrone9 baseline")
    elif info.get("profile") != "road3_v1":
        raise ValueError("expected a Road3 candidate")
    elif reviewed_manifest_sha256 is not None:
        evidence = info.get("reviewed_operating_point")
        if (hashes["manifest"] != reviewed_manifest_sha256 or not isinstance(evidence, dict)
                or info["thresholds"]["recovery"] != [.25]*3
                or evidence.get("split") != "calibration" or evidence.get("samples") != 300
                or type(evidence.get("clicks")) is not int or evidence["clicks"] <= 0
                or any(not re.fullmatch("[a-f0-9]{64}", str(evidence.get(key))) for key in
                       ("source_manifest_sha256", "truth_sha256", "report_sha256",
                        "click_probe_sha256"))):
            raise ValueError("wrong reviewed Road3 manifest or calibration evidence")
    elif ("reviewed_operating_point" in info or info["thresholds"] !=
          dict(candidate=[.25]*3, initialization=[.50]*3, recovery=[.25]*3)):
        raise ValueError("require a Road3 candidate with default floors")
    return files, dict(hashes, classes=str(info["class_count"]))


def run(a):
    if not re.fullmatch("[0-9a-f]{40}", a.commit):
        raise ValueError("record the clean native Debug build's full source commit")
    if sha256_file(a.video) != VIDEO or sha256_file(a.trace) != TRACE:
        raise ValueError("wrong canonical video or trace")
    binary_sha = sha256_file(a.binary)
    bundles = [verify_bundle(root, idx == 0) for idx, root in enumerate([a.legacy, a.candidate])]
    compatible = Path("/proc/device-tree/compatible").read_bytes()
    if b"rockchip,rk3588" not in compatible.split(b"\0"):
        raise RuntimeError("requires a native RK3588 development board")
    a.out.mkdir(parents=True, exist_ok=False)
    info = dict(source_commit=a.commit, binary=str(a.binary), binary_sha256=binary_sha,
                machine_sha256=hashlib.sha256(Path("/etc/machine-id").read_bytes()).hexdigest(),
                compatible=compatible.decode().replace("\0", " "), runs=[])
    for name, (paths, hashes) in zip(("legacy", "candidate"), bundles):
        cmd = [str(path.resolve()) for path in [a.binary, a.video, a.trace, *paths]]
        log, trace = a.out/(name+".stdout"), a.out/(name+".stderr")
        inputs = dict(cmd=cmd, start=datetime.now(timezone.utc).isoformat(), **hashes)
        write(a.out/(name+"-input.json"), {**inputs, **{k: v for k, v in info.items() if k != "runs"}})
        with log.open("x") as out, trace.open("x") as err:
            subprocess.run(cmd, stdout=out, stderr=err, check=True, timeout=1200)
        data = parse(log.read_text(), trace.read_text(), dict(hashes, binary=binary_sha))
        info["runs"].append(dict(inputs=inputs, stdout_sha256=sha256_file(log),
                                 stderr_sha256=sha256_file(trace), result=data,
                                 end=datetime.now(timezone.utc).isoformat()))
    info["comparison"] = comparison(*(run["result"] for run in info["runs"]))
    write(a.out/"comparison.json", info)
    print(info["comparison"])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for k in ("binary", "video", "trace", "legacy", "candidate", "out"):
        p.add_argument("--"+k, type=Path, required=True)
    p.add_argument("--commit", required=True)
    run(p.parse_args())
