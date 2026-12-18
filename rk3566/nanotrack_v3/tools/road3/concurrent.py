"""Collect a paired native concurrent development-board run. Never control hardware."""
import argparse
from collections import Counter
from datetime import datetime, timezone
import hashlib
import math
from pathlib import Path
import re
import subprocess

from .benchmark import BASE, VIDEO, fields, keyed, sha256_file, single, stats, verify_bundle, write

FRAMES, TARGETS, STALE = 271, 10, 150
SEEDS = "52fed467a4b9d4bd2a60e6fc285c3b6a255911ed1664fac322c3942f2e4c752b"
CONTROLLER = "838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38"
TRACKER = {"head.rknn": "4da379f54093d79f02775e90bfea33ebee0837c6fc73a324499279b4c57807c5",
           "search_backbone.rknn": "d3cb0e3879df6a1272adb59bf501324f1f8f55b58309d3c4da4a731b600973ee",
           "template_backbone.rknn": "eaf7f80f134d4ba5016b2c33620a631111a4143d5f4fdcea744ddc77bf137d55",
           "manifest.json": "3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261"}
SCOPE = "native RK3588 video replay, async detector and tracker, no pod callbacks"
HOST = "host smoke only"


def seed_file(trace, dest):
    import json
    lines = []
    with trace.open() as stream:
        for i in range(1, TARGETS+1):
            row = json.loads(next(stream))
            if row["target"] != f"car_{i:03d}" or row["frame"] or row["state"] != "visible":
                raise ValueError("wrong first-frame order")
            l, t, r, b = row["truth"]
            lines.append(" ".join(f"{v:.6f}" for v in (l, t, r-l, b-t))+"\n")
    data = "".join(lines).encode()
    if hashlib.sha256(data).hexdigest() != SEEDS:
        raise ValueError("wrong seed boxes or revision")
    with dest.open("xb") as stream:
        stream.write(data)


def frame_intervals(frames, count):
    if set(frames) != set(range(1, count+1)):
        raise ValueError("missing or repeated video frames")
    prev = 0
    for i in range(1, count+1):
        row = frames[i]
        start, end = int(row["begin_us"]), int(row["end_us"])
        phase = row["phase"]
        if (start < prev or end <= start or phase not in ("INIT", "TRACKING", "SUSPECTED", "SEARCHING", "INVALID")
                or (phase == "INIT") != ((i-1) % FRAMES == 0)
                or any(row[k] not in ("0", "1") for k in ("accepted", "observed", "reacquired"))
                or not all(math.isfinite(float(row[k])) for k in ("x", "y", "w", "h"))):
            raise ValueError("inconsistent frame record")
        prev = end


def calls_by_id(trace, calls, frames, host):
    submits, workers = [keyed(trace, name, "frame") for name in ("AI_DET_SUBMIT", "AI_DET_INFER")]
    if (not set(calls) == set(submits) == set(workers) or not set(calls).issubset(frames)
            or any(i not in calls for i, r in frames.items() if r["phase"] == "INIT")):
        raise ValueError("incomplete detector traces")
    ordered, result = sorted(calls), {}
    for k, i in enumerate(ordered):
        w, s, call = workers[i], submits[i], calls[i]
        init = frames[i]["phase"] == "INIT"
        dest, age, purpose = (int(call[p]) for p in ("returned", "age_ms", "purpose"))
        terminal = ((i-1)//FRAMES+1)*FRAMES
        next_call = ordered[k+1] if k+1 < len(ordered) else len(frames)+1
        if (purpose not in range(1, 6) or init != (purpose == 2) or (init and dest != i)
                or not 0 <= float(call["x"]) <= 1504 or not 0 <= float(call["y"]) <= 664
                or int(s["bytes"]) != 416*416*3 or (not host and int(w["cpu"]) not in range(4, 8))):
            raise ValueError("different detector worker or ROI")
        if dest:
            if (not i <= dest <= min(terminal, next_call)
                    or age != int(frames[dest]["begin_us"])//1000 - int(frames[i]["begin_us"])//1000):
                raise ValueError("wrong delivery or batch age")
        elif age != -1 or next_call <= terminal:
            raise ValueError("only the last pending request can be drained")
        times = {key: float(w[key]) for key in ("wall_ms", "pre_ms", "infer_ms", "post_ms", "thread_cpu_ms")}
        times["submit_ms"] = float(s["total_ms"])
        if (not all(math.isfinite(v) and v >= 0 for v in times.values()) or times["wall_ms"] <= 0 or
                sum(times[key] for key in ("pre_ms", "infer_ms", "post_ms")) > times["wall_ms"]+.003):
            raise ValueError("invalid worker timings")
        result[i] = dict(init=init, age_ms=age, purpose=purpose, times=times)
    return result


def aggregate(frames, calls, start, stop, minimum):
    ids = range(start, stop+1)
    async_rows = [row for i, row in calls.items() if i in ids and not row["init"]]
    init = [row["times"]["wall_ms"] for i, row in calls.items() if i in ids and row["init"]]
    ages = [r["age_ms"] for r in async_rows if r["age_ms"] >= 0]
    if not ages or len(async_rows) < minimum:
        raise ValueError(f"need at least {minimum} concurrent detector executions and delivered results")
    phases = Counter()
    runtime, gaps = [], []
    for i in ids:
        row = frames[i]
        phases[row["phase"]] += 1
        if row["phase"] == "TRACKING":
            runtime.append((int(row["end_us"])-int(row["begin_us"]))/1000)
        if (i-1) % FRAMES > 1:
            gaps.append(int(row["begin_us"])-int(frames[i-1]["begin_us"]))
    if not gaps or min(gaps) <= 0:
        raise ValueError("no valid callback intervals")
    stale = sum(t > STALE for t in ages)
    elapsed = sum(r["times"]["wall_ms"] for r in async_rows)
    return dict(frames=len(ids), phases=dict(phases), initialization_wall_ms=stats(init, 1),
                tracking_ms=stats(runtime, minimum), fps=len(gaps)*1e6/sum(gaps),
                async_calls=len(async_rows), per_noninit_frame_ms=elapsed/(len(ids)-len(init)),
                calls_by_purpose=dict(Counter(str(r["purpose"]) for r in async_rows)),
                submitted_rate=len(async_rows)/(len(ids)-len(init)), returned=len(ages),
                drained=len(async_rows)-len(ages), stale=stale, stale_rate=stale/len(ages),
                age_ms=stats(ages, 1),
                **{key: stats([r["times"][key] for r in async_rows], minimum)
                   for key in async_rows[0]["times"]})


def parse(stdout, stderr, expected, rounds, host=False):
    if not (0 if host else 3) <= rounds <= 12:
        raise ValueError("wrong replay length")
    lines, trace = stdout.splitlines(), stderr.splitlines()
    identity = fields("ID "+single(lines, "ASYNC_ID"))
    worker = fields("ID "+single(trace, "AI_DET_WORKER"))
    runtime, driver = single(lines, "ASYNC_RUNTIME"), single(lines, "ASYNC_DRIVER")
    required = dict(video=VIDEO, controller=CONTROLLER, seeds=SEEDS, host=str(int(host)),
                    rounds=str(rounds), stale_ms=str(STALE), camera="off")
    if (any(identity.get(k) != v for values in (required, expected) for k, v in values.items())
            or host != (runtime == "ONNXRuntime" and driver == "x86 CPU")
            or worker["affinity_error"] != "0" or worker["requested_cpus"] != ("0" if host else "4")):
        raise ValueError("wrong async run, engine, or affinity")
    end = fields("ID "+single(lines, "ASYNC_END"))
    n = (rounds*TARGETS+1)*FRAMES
    if int(end["frames"]) != n or int(end["maxrss_kib"]) <= 0:
        raise ValueError("wrong async frame count or RSS")
    frames = keyed(lines, "ASYNC_FRAME", "id")
    frame_intervals(frames, n)
    calls = calls_by_id(trace, keyed(lines, "ASYNC_CALL", "id"), frames, host)
    result = dict(scope=HOST if host else SCOPE, identity=identity, runtime=runtime,
                  driver=driver, maxrss_kib=int(end["maxrss_kib"]),
                  warmup=aggregate(frames, calls, 1, FRAMES, 1), promotion=False)
    if rounds:
        result["measured"] = aggregate(frames, calls, FRAMES+1, n, 1 if host else 1000)
        result["rounds"] = [aggregate(frames, calls, FRAMES*(i*TARGETS+1)+1,
                                      FRAMES*((i+1)*TARGETS+1), 1) for i in range(rounds)]
    return result

def compare(old, new):
    if (any(r["scope"] != SCOPE or r["identity"]["host"] != "0" for r in (old, new))
            or any(old[k] != new[k] for k in ("runtime", "driver"))
            or any(old["identity"][k] != new["identity"][k] for k in
                   ("video", "seeds", "controller", "binary", "opencv", "rounds", "stale_ms", "camera"))
            or any(old["identity"][k] != v for k, v in BASE.items())
            or old["identity"]["classes"] != "9" or new["identity"]["classes"] != "3"):
        raise ValueError("not a matched native concurrent pair")
    a, b = old["measured"], new["measured"]
    if any(v["async_calls"] < 1000 or v["tracking_ms"]["count"] < 1000 for v in (a, b)):
        raise ValueError("insufficient native samples")
    results = {}
    for name, k, field, limit in (
            ("detector_mean", "wall_ms", "mean", 1.10), ("detector_p95", "wall_ms", "p95", 1.10),
            ("initialization_mean", "initialization_wall_ms", "mean", 1.10),
            ("tracking_p95", "tracking_ms", "p95", 1.05),
            ("throughput", "fps", None, .95), ("stale_rate", "stale_rate", None, 1.),
            ("worker_ms_per_noninit_frame", "per_noninit_frame_ms", None, 1.10)):
        before, after = [r[k][field] if field else r[k] for r in (a, b)]
        ok = after >= before*limit if name == "throughput" else after <= before*limit
        results[name] = dict(before=before, after=after, within_limit=ok,
                             ratio=after/before if before else None)
    return dict(metrics=results, promotion=False,
                boundary="worker wall and runtime without video read, FPS with decode and no frame limiter",
                terminal_drains=[a["drained"], b["drained"]])


def run(a):
    if not re.fullmatch("[a-f0-9]{40}", a.commit) or not 3 <= a.rounds <= 12:
        raise ValueError("record the native Debug commit and 3 to 12 measured rounds")
    required = {a.video: VIDEO, a.seeds: SEEDS, a.controller: CONTROLLER,
                **{a.tracker/k: v for k, v in TRACKER.items()}}
    binary = sha256_file(a.binary)
    def check_inputs():
        for path, sha in required.items():
            if sha256_file(path) != sha:
                raise ValueError(f"changed benchmark input {path}")
        if sha256_file(a.binary) != binary:
            raise ValueError("binary changed")
    check_inputs()
    def checked_bundle(i, root):
        return verify_bundle(root, i == 0,
                             reviewed_manifest_sha256=a.reviewed_manifest_sha256 if i else None)
    bundles = [checked_bundle(i, root) for i, root in enumerate((a.legacy, a.candidate))]
    compatible = Path("/proc/device-tree/compatible").read_bytes()
    if b"rockchip,rk3588" not in compatible.split(b"\0"):
        raise RuntimeError("requires native RK3588")
    info = dict(source_commit=a.commit, binary_sha256=binary,
                machine_sha256=hashlib.sha256(Path("/etc/machine-id").read_bytes()).hexdigest(),
                compatible=compatible.decode().replace("\0", " "), tracker=TRACKER, scope=SCOPE)
    a.out.mkdir(parents=True, exist_ok=False)
    runs = []
    for i, (name, root) in enumerate((("legacy", a.legacy), ("candidate", a.candidate))):
        files, meta = bundles[i]
        cmd = [str(p.resolve()) for p in (a.binary, a.video, a.seeds, a.tracker, a.controller, *files)]
        cmd.append(str(a.rounds))
        start = datetime.now(timezone.utc).isoformat()
        write(a.out/(name+"-input.json"), dict(**info, start=start, cmd=cmd, detector=meta))
        stdout, stderr = a.out/(name+".stdout"), a.out/(name+".stderr")
        with stdout.open("x") as output, stderr.open("x") as errors:
            subprocess.run(cmd, stdout=output, stderr=errors, timeout=7200, check=True)
        check_inputs()
        if checked_bundle(i, root) != bundles[i]:
            raise ValueError("detector changed")
        result = parse(stdout.read_text(), stderr.read_text(), dict(meta, binary=binary), a.rounds)
        runs.append(dict(result=result, cmd=cmd, start=start, end=datetime.now(timezone.utc).isoformat(),
                         stdout_sha256=sha256_file(stdout), stderr_sha256=sha256_file(stderr)))
        write(a.out/(name+"-result.json"), runs[-1])
    comparison = compare(*(r["result"] for r in runs))
    write(a.out/"comparison.json", dict(info, runs=runs, comparison=comparison))
    print(comparison)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    seed = sub.add_parser("seeds")
    seed.add_argument("--trace", type=Path, required=True)
    seed.add_argument("--out", type=Path, required=True)
    board = sub.add_parser("board")
    for name in ("video", "seeds", "tracker", "controller", "binary", "legacy", "candidate", "out"):
        board.add_argument("--"+name, type=Path, required=True)
    board.add_argument("--commit", required=True)
    board.add_argument("--reviewed-manifest-sha256",
                       help="pin the candidate manifest from a reviewed stage --check-only run")
    board.add_argument("--rounds", type=int, default=5)
    args = parser.parse_args()
    if args.action == "seeds":
        seed_file(args.trace, args.out)
    else:
        run(args)
