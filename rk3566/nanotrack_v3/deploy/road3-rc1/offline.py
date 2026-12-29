#!/usr/bin/env python3
"""SDK callback checks on recorded video. Never opens a camera or loads a host app."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parent
INPUTS = "c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636"
DEFAULTS = dict(recovery_dual_template_max_motion_diagonals="1", road3_vehicle_size_scale="1",
                template_bridge_min_stable_frames="0", template_bridge_max_duration_ms="0",
                recovery_motion_audit_enabled="false", search_reacquisition_requires_detector="false")
PROFILE = ["CLASS person 0.12 0.5 0.25 0.25 0.4", "CLASS rider 0.12 0.5 0.25 0.25 0.5",
           "CLASS vehicle 0.25 0.5 0.3 0.25 0.6"]
HOST_ONLY = {
    "template_backbone.onnx": "3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0",
    "search_backbone.onnx": "2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f",
    "head.onnx": "72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1",
    "detector.onnx": "62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac",
    "host-manifest.json": "a744a56245123a4f631b14cb7f96e2b4ab3543a1a344c4f8b0f8d69f6970c68a",
}


def check(ok, message):
    if not ok:
        raise ValueError(message)


def sha(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for part in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(part)
    return value.hexdigest()


def index(path):
    return {name: digest for digest, name in
            (line.split("  ") for line in path.read_text().splitlines())}


def configuration(stdout, stage):
    check(f"PREFLIGHT inputs_sha256={INPUTS} rk3588=1 quantized=1 size=640 NMS=0.45" in stdout,
          "missing preflight or wrong detector")
    check([s for s in stdout if s.startswith("CLASS ")] == PROFILE, "class/threshold mismatch")
    lines = [s.split()[1:] for s in stdout if s.startswith("FIELD ")]
    fields = dict(lines)
    pairs = [s.split("=", 1) for s in (stage / "config/controller.conf").read_text().splitlines()
             if s and not s.startswith("#")]
    expected = dict(pairs)
    check(len(lines) == len(fields) == 201 and len(expected) == len(pairs) == 195 and
          fields.keys() - expected.keys() == DEFAULTS.keys(), "unexpected controller fields")
    for name, value in {**expected, **DEFAULTS}.items():
        actual = fields[name].lower()
        if actual != value:
            check(math.isclose(float(value), float(actual), rel_tol=1e-6), name)
    return fields


def stats(values):
    if not values:
        return None
    a = sorted(values)
    return {"n": len(a), "p50": a[(len(a)-1)//2],
            "p95": a[math.ceil(len(a)*.95)-1], "max": a[-1]}


def keyed(lines, prefix):
    rows = [dict(re.findall(r"(\w+)=(\S+)", line)) for line in lines if line.startswith(prefix+" ")]
    check(len(rows) == len({row["frame"] for row in rows}), "duplicate diagnostic")
    return {int(r["frame"]): r for r in rows}


def rect(values):
    return "(" + ",".join(map(str, values)) + ")"


def verify_runtime(stdout, command, host):
    """Separate C++ RKNN input preflight from the actual loaded backend."""
    stage = Path(command[1])
    tracker = Path(command[10]) if host else stage/"models/nanotrack"
    detector = Path(command[11]) if host else stage/"models/detector/detector-rk3588-int8.rknn"
    manifest = Path(command[12]) if host else stage/"models/detector/detector-manifest.json"
    labels = stage/"models/detector/road3.txt"
    ext = ".onnx" if host else ".rknn"
    lines = [s for s in stdout if s.startswith(("RKNN_MODEL ", "YOLO_RKNN_MODEL "))]
    paths = [f"RKNN_MODEL path={tracker/(name+ext)} api="
             for name in ("template_backbone","search_backbone","head")]
    paths.append(f"YOLO_RKNN_MODEL path={detector} manifest={manifest} labels={labels} api=")
    trailer = f" target=rk3588 quantized={int(not host)} outputs=6"
    check(len(lines)==4 and lines[-1].endswith(trailer), "wrong graph count or detector backend")
    versions = []
    for i,(line,prefix) in enumerate(zip(lines,paths)):
        check(line.startswith(prefix), "unexpected graph "+line)
        version = line[len(prefix):]
        if i==3:
            version = version[:-len(trailer)]
        check(re.fullmatch(r".+ driver=.+",version) and
              (version=="ONNXRuntime driver=x86 CPU" if host else
               not any(marker in version for marker in ("ONNX","HOST_FIXTURE","NO_DRIVER"))),
              "wrong API or driver "+version)
        versions.append(version)
    check(len(set(versions))==1,"runtime versions differ")
    return versions[0]


def analyze(work, stdout, stderr, case, host):
    count, first = int(case["frames"]), int(case["start0"])
    with (work / "frames.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    calls = [list(map(int, s.split()[1:])) for s in stdout if s.startswith("CALL ")]
    diag = keyed(stderr, "AI_TRACK_DIAG")
    cam = keyed(stderr, "AI_CAMERA")
    limit = keyed(stderr, "AI_CONTROL_LIMIT")
    check(len(calls) == len(rows) == len(diag) == count and len(limit) == len(cam) == count-1 and
          f"OFFLINE_END frames={count} cancel=1" in stdout, "incomplete run")
    backend = "ONNXRuntimeCPU" if host else "RKNN"
    check(f"OFFLINE backend={backend} production_init=0" in stdout, "unexpected backend")
    init = diag[1]
    check(init["state"] == "INIT" and init["measured_roi"] == "0" and init["detector_error"] == "0"
          and init["init_ack"] == "1" and calls[0][1] == 1, "incorrect INIT acknowledgement")
    check(calls[0][3:7] == [int(case[k]) for k in ("x","y","w","h")], "INIT ROI changed")
    authorized, pending, suspected, hidden_control, eased = [], [], [], [], []
    ages, gaps, batches = [], [], []
    for i, (a, r) in enumerate(zip(calls, rows)):
        f = i+1
        check(len(a) == 15 and a[0] == first+i and int(r["frame_id"]) == f and
              a[7:11] == a[11:15] and diag[f]["control"] == rect(a[3:7]), f"ABI frame {f}")
        if not i:
            continue  # INIT is handshake only, including the synthetic initial CSV row.
        d, c, l = diag[f], cam[f], limit[f]
        available = int(r["tracking_phase"] in ("TRACKING", "SUSPECTED"))
        check(d["phase"] == r["tracking_phase"] and d["state"] == "DO_TRACK" and
              d["control_valid"] == r["control_valid"] and d["accepted"] == r["accepted"] and
              available == a[1] == int(d["api_return"]) == int(c["api_return"]) == int(l["available"])
              and d["final"] == rect(a[7:11]), f"status/geometry frame {f}")
        check(l["enabled"] == l["limited"] == c["enabled"] == c["valid"] == c["worker"] ==
              c["guide_applied"] == c["guide_prefetched"] == c["fused_used"] == "0" and
              l["real_err"] == l["output_err"], f"environment frame {f}")
        check(not r["detector_error"], f"detector failure frame {f}")
        if l["rect0_eased"] == "1":
            check(r["target_class_id"] == "2" and r["control_valid"] == r["accepted"] ==
                  r["observation_valid"] == r["observation_present"] == "1" and r["reacquired"] == "0"
                  and r["tracking_phase"] == "TRACKING" and r["control_source"] == "OBSERVATION",
                  f"unverified smoothing frame {f}")
            eased.append(a[0])
        if available and r["control_valid"] != "1":
            pending.append(a[0])
        if available and r["accepted"] != "1":
            suspected.append(a[0])
        if r["control_valid"] == "1":
            authorized.append(a[0])
            if not available:
                hidden_control.append(a[0])
        if r["detector_batch_frame_id"]:
            batch = int(r["detector_batch_frame_id"])
            check(0 < batch <= f, "invalid asynchronous source frame")
            ages.append(int(r["detector_batch_age_ms"]))
            batches.append(f-batch)
        gaps.append(int(r["timestamp_ms"])-int(rows[i-1]["timestamp_ms"]))
    return dict(backend=backend, frames=count, init_us=calls[0][2], init_seed=init["seed"],
                seed_reason=init["seed_reason"], init_class=rows[0]["target_class_id"],
                frames_after_init=count-1, accepted=sum(r["accepted"]=="1" for r in rows[1:]),
                available=sum(a[1] for a in calls[1:]), control_valid=len(authorized), eased=len(eased),
                available_not_accepted=suspected, available_control_invalid=pending,
                unavailable_control_valid=hidden_control,
                reacquired=[a[0] for a,r in zip(calls[1:], rows[1:]) if r["reacquired"]=="1"],
                do_track_us=stats([a[2] for a in calls[1:]]), gap_ms=stats(gaps),
                over_33333us=sum(a[2] > 33333 for a in calls[1:]), batch_age_ms=stats(ages),
                batch_frames=stats(batches), batches_over_150ms=sum(x>150 for x in ages),
                worker=[s for s in stderr if s.startswith("AI_DET_WORKER ")])


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binary", type=Path)
    ap.add_argument("stage", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--case", choices=["preflight", "all"] + [
        c["name"] for c in csv.DictReader((ROOT/"offline-cases.plan").read_text().splitlines())],
        default="preflight")
    ap.add_argument("--occ", type=Path, help="directory containing 1.mp4")
    ap.add_argument("--sot", type=Path)
    ap.add_argument("--onnx", type=Path, nargs=3, metavar=("TRACKER_DIR","DETECTOR","HOST_MANIFEST"))
    a = ap.parse_args()
    check(a.stage.is_absolute() and a.stage == a.stage.resolve() and
          sha(a.stage / "config/inputs.sha256") == INPUTS, "use the absolute staged input root")
    check(not any(ch in str(a.stage) for ch in "#\n="), "invalid path in key/value config")
    host = {}
    if a.onnx:
        directory, detector, manifest = a.onnx
        for name, expected in HOST_ONLY.items():
            path = {"detector.onnx": detector, "host-manifest.json": manifest}.get(name, directory/name)
            check(sha(path) == expected, "wrong CPU input " + name)
            host[str(path)] = expected
    videos = index(ROOT / "offline-videos.sha256")
    selected = [None] if a.case == "preflight" else [
        c for c in csv.DictReader((ROOT/"offline-cases.plan").read_text().splitlines())
        if a.case in ("all", c["name"])]
    for case in selected:
        name = "preflight" if case is None else case["name"]
        root = a.out / name
        root.mkdir(exist_ok=False, parents=True)
        cmd = [a.binary.resolve(), a.stage, root.resolve()/"run"]
        inputs = {str(cmd[0]): sha(cmd[0]), **host}
        if case:
            video = case["video"]
            base = a.occ if video == "1.mp4" else a.sot
            check(base is not None, "missing --occ or --sot")
            path = (base/video).resolve()
            check(sha(path) == videos[video], "wrong video " + str(path))
            inputs[str(path)] = videos[video]
            cmd.extend([path]+[case[k] for k in ("start0","frames","x","y","w","h")])
            if a.onnx:
                cmd.extend(a.onnx)
        cmd = list(map(str,cmd))
        meta = dict(command=cmd, inputs=inputs, stage_sha256=INPUTS, case=case)
        (root/"command.json").write_text(json.dumps(meta, indent=2)+"\n")
        with (root/"out.log").open("x") as out, (root/"err.log").open("x") as err:
            subprocess.run(cmd, stdout=out, stderr=err, check=True)
        stdout = (root/"out.log").read_text().splitlines()
        stderr = (root/"err.log").read_text().splitlines()
        fields = configuration(stdout, a.stage)
        if case:
            print(name, "loaded", verify_runtime(stdout,cmd,bool(a.onnx)))
        result = analyze(root/"run", stdout, stderr, case, bool(a.onnx)) if case else {}
        (root/"effective.json").write_text(json.dumps(fields, sort_keys=True, indent=2)+"\n")
        result["sha256"] = {str(p.relative_to(root)):sha(p) for p in sorted(root.rglob("*")) if p.is_file()}
        (root/"result.json").write_text(json.dumps(result, indent=2)+"\n")
        print(name, "OK", len(fields), "fields", result.get("accepted"), result.get("do_track_us"), flush=True)


if __name__ == "__main__":
    main()
