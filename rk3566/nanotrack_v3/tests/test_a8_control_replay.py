"""Recheck recorded RK3588 output fields with the SDK-facing A8 serializer."""

import argparse
import math
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_seq_eval as seq, vehicle_device_eval as vd
from road3.benchmark import fields, keyed, single
from road3.io_utils import digest, dump


def callback(adapter, config, width, height, rows):
    out = subprocess.run([adapter, "--replay-outputs", config, str(width), str(height)],
                         input="\n".join(rows)+"\n", capture_output=True, text=True, check=True)
    return (keyed(out.stderr.splitlines(), "AI_CONTROL_LIMIT", "frame"),
            [tuple(map(int, line.split())) for line in out.stdout.splitlines()])


def verify(path, adapter, run):
    lines = path.read_text().splitlines()
    tags = fields("ID " + single(lines, "ASYNC_ID"))
    config = run/"payload"/(vd.PROFILES[tags["controller"]] + ".conf")
    if tags["controller"] not in (vd.V83, vd.V84, vd.V85, vd.V86) or tags["controller"] != digest(config):
        raise ValueError(f"wrong controller for {path}")
    if tags["binary"] != digest(run/"payload/track") or tags["pod"] != "1":
        raise ValueError(f"wrong replay binary for {path}")
    spec = seq.SEQUENCES[int(tags["sequence"])] if "sequence" in tags else None
    width, height = (spec.width, spec.height) if spec else (1920, 1080)
    frames = keyed(lines, "ASYNC_FRAME", "id")
    diag = keyed(lines, "VEHICLE_DIAG", "id")
    count = spec.frames if spec else 2710
    if (int(fields("END " + single(lines, "ASYNC_END"))["frames"]) != count
            or set(frames) != set(range(1, count+1))
            or set(diag) != {i for i, row in frames.items() if row["phase"] != "INIT"}
            or len(diag) != count-(1 if spec else 10)):
        raise ValueError(f"unexpected frame coverage for {path}")

    rows, expected = [], {}
    for i, d in diag.items():
        r = frames[i]
        expected[i] = vd.interface_rect(d, r, width, height, tight=tags["controller"] in (vd.V84, vd.V85, vd.V86))
        values = [str(i), r["class"], r["phase"], r["source"], r["accepted"], r["control"],
                  r["reacquired"], d["observation_present"], d["observation_valid"], d["control_eased"]]
        values.extend(r[k] for k in "xywh")
        values.extend(d[p+k] for p in ("control_", "display_") for k in "xywh")
        rows.append(" ".join(values))
    control, actual = callback(adapter, config, width, height, rows)
    if set(control) != set(diag) or len(actual) != len(diag):
        raise ValueError(f"incomplete A8 callback output for {path}")
    for i, parts in zip(diag, actual):
        d = diag[i]
        if (len(parts) != 14 or parts[:2] != (i, int(d["host_available"])) or
                parts[2:6] != expected[i] or parts[6:10] != parts[10:] or
                control[i]["rect0_eased"] != d["rect0_eased"] or control[i]["enabled"] != "0"):
            raise ValueError(f"A8 interface mismatch in {path.name} id={i}: {parts} vs {expected[i]}")
        display = seq.box(d, "display_")
        for k in (0, 1):
            if (abs(parts[6+k]-display[k]) > .501 or
                    abs(parts[6+k]+parts[8+k]-display[k]-display[2+k]) > .501):
                raise ValueError(f"unexpected display margin in {path.name} id={i}")

    # Replay the identical observations with the old adapter choice. Device
    # runs are asynchronous, so a separate replay alone cannot isolate the
    # effect of just selecting the smoothed center.
    baseline = run/"payload/v83.conf"
    if digest(baseline) != vd.V83:
        raise ValueError("missing V8.3 adapter baseline")
    old = callback(adapter, baseline, width, height, rows)[1] if tags["controller"] != vd.V83 else actual
    if len(old) != len(actual):
        raise ValueError("incomplete baseline adapter replay")
    changed, before, after = [], {}, {}
    last = None
    for i, left, right in zip(diag, old, actual):
        eased = diag[i]["rect0_eased"] == "1"
        if left[:2] != right[:2] or left[6:] != right[6:] or (not eased and left != right):
            raise ValueError(f"side effect outside rect0 in {path.name} id={i}")
        p, q = (vd.interface_center(r[2:6]) for r in (left, right))
        if p != q:
            changed.append(dict(frame=int(diag[i]["frame"]), target=diag[i]["target"],
                                before=list(p), after=list(q)))
        if last and i == last[0]+1 and last[1] and right[1] and (last[2] or eased):
            before[i] = math.dist(p, last[3])
            after[i] = math.dist(q, last[4])
        last = i, right[1], eased, p, q
    return dict(stdout_sha256=digest(path), controller_sha256=digest(config),
                changed_centers=changed, affected_steps_by_id=dict(
                    tracking_only=seq.displacement(before), selected=seq.displacement(after)),
                frames=len(actual), rect0_eased=sum(int(d["rect0_eased"]) for d in diag.values()),
                available=sum(int(d["host_available"]) for d in diag.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", type=Path, required=True)
    parser.add_argument("--adapter", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    results = {p.stem: verify(p, args.adapter.resolve(), args.run)
               for p in sorted((args.run/"logs").glob("*.stdout"))}
    if not results:
        raise ValueError("no RK3588 replay logs")
    report = dict(adapter_sha256=digest(args.adapter), replay_sha256=digest(args.run/"payload/track"),
                  runs=results, frames=sum(r["frames"] for r in results.values()))
    if args.check_only:
        import json
        if report != json.loads(args.out.read_text()):
            raise ValueError("changed A8 replay evidence")
    else:
        dump(args.out, report)
    print(f"{len(results)} logs, {report['frames']} non-init outputs verified")


if __name__ == "__main__":
    main()
