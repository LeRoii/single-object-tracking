#!/usr/bin/env python3
"""Check RC1 source membership, immutable model inputs and effective configuration."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from offline import configuration, check, HOST_ONLY, INPUTS, index, sha

BASE = Path(__file__).resolve().parent
NT = BASE.parent.parent
SDK_HEADER = "32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f"
HOST_LIB = "fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040"
EXPORT = "700d3cbe422cd39daf5b61b1fa986a60025c21a650fb9422411060893128073a"
RUNTIME = "c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a"


def files():
    """Enumerate only production translation units and their local include closure."""
    src = re.findall(r"^  ((?:src|adapters/a8)/[\w.-]+\.cpp)$",
                     (BASE/"ai/CMakeLists.txt").read_text(), re.M)
    check(len(src) == len(set(src)) == 24 and src.count("adapters/a8/native-lib_impl.cpp") == 1,
          "unexpected production source set")
    result = set()
    todo = [NT/x for x in src]
    while todo:
        path = todo.pop()
        if path in result:
            continue
        check(path.is_file() and path.parent in {NT/"include", NT/"adapters/a8", NT/"src"}
              and not path.is_symlink(), "unexpected path " + str(path))
        result.add(path)
        for name in re.findall(r'^\s*#\s*include\s+"([^"]+)"', path.read_text(), re.M):
            if name == "native-lib.h":
                continue
            options = {p/name for p in (path.parent, NT/"include", NT/"adapters/a8")}
            choices = [p for p in options if p.exists()]
            check(len(choices) == 1 and Path(name).name == name, "ambiguous or missing header " + name)
            todo.extend(choices)
    return sorted(result)


def export_ai(dest):
    check(not dest.exists(), "use an empty new ai_alg path")
    dest.mkdir(parents=True)
    shutil.copyfile(BASE/"ai/CMakeLists.txt", dest/"CMakeLists.txt")
    for source in files():
        out = dest/"road3"/source.relative_to(NT)
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, out)
        check(sha(source) == sha(out), str(out))


def verify_inputs(stage):
    path = stage/"config/inputs.sha256"
    check(sha(path) == INPUTS and len(index(path)) == 9, "input list changed")
    for rel, digest in index(path).items():
        src = stage/rel
        check(src.resolve() == src and sha(src) == digest, "wrong file " + rel)
    return index(path)


def verify_models(stage, tracker, onnx, host_manifest):
    verify_inputs(stage)
    nt = stage/"models/nanotrack"
    yolo = stage/"models/detector"
    check(sha(tracker/"export_metadata.json") == EXPORT, "NanoTrack ONNX metadata changed")
    meta = json.loads((tracker/"export_metadata.json").read_text())
    model = json.loads((nt/"manifest.json").read_text())
    for key in ("source_commit", "weight_sha256"):
        check(meta[key] == model["provenance"][key], key)
    for name, graph in meta["graphs"].items():
        expected = HOST_ONLY[graph["file"]]
        check(expected == graph["sha256"] == sha(tracker/graph["file"]), name)
        item = model["models"][name]
        check(sha(nt/item["file"]) == item["sha256"], item["file"])
    check(len(meta["graphs"]) == len(model["models"]) == 3 and
          model["provenance"]["target_platform"] == "rk3588" and
          model["provenance"]["quantized"] is False, "NanoTrack identity mismatch")
    export = json.loads((onnx.parent/"export.json").read_text())
    manifest = json.loads((yolo/"detector-manifest.json").read_text())
    host = json.loads(host_manifest.read_text())
    check(sha(onnx) == HOST_ONLY["detector.onnx"] == export["onnx_sha256"] ==
          host["artifact"]["sha256"] == manifest["provenance"]["source_sha256"] and
          sha(host_manifest) == HOST_ONLY["host-manifest.json"], "ONNX identity mismatch")
    check(export["checkpoint_sha256"] == manifest["training"]["checkpoint"]["sha256"] and
          export["input_side"] == 640 and manifest["input"]["shape"] == [1,640,640,3] and
          manifest["conversion"]["quantized"] is True and
          manifest["conversion"]["target_platform"] == "rk3588" and
          manifest["artifact"]["sha256"] == sha(yolo/"detector-rk3588-int8.rknn") and
          manifest["labels"]["sha256"] == export["labels_sha256"] == sha(yolo/"road3.txt") and
          (yolo/"road3.txt").read_text().splitlines() == ["person", "rider", "vehicle"],
          "detector provenance mismatch")
    for key in ("labels", "thresholds", "class_count", "dfl_bins", "outputs"):
        check(manifest[key] == host[key], "host/RKNN mismatch " + key)
    print("PASS NanoTrack and YOLOv8n provenance, RKNN digests, labels, host maps and thresholds")


def check_preflight(stage, binary):
    pins = verify_inputs(stage)
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp).resolve()
        replica = work/"test"
        for rel in list(pins) + ["config/inputs.sha256"]:
            (replica/rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(stage/rel, replica/rel)
        def call(**extra):
            return subprocess.run([binary, replica, work/"probe"], text=True, capture_output=True,
                                  env={**os.environ, **extra})
        first = call()
        check(first.returncode == 0, first.stderr)
        configuration(first.stdout.splitlines(), replica)
        (work/"probe/offline.conf").unlink()
        (work/"probe").rmdir()
        def reject(message, **extra):
            bad = call(**extra)
            check(bad.returncode == 1 and message in bad.stderr and not (work/"probe").exists(),
                  (bad.stderr, message))
        for rel in list(pins) + ["config/inputs.sha256"]:
            target = replica/rel
            with target.open("ab") as out:
                out.write(b"x")
            reject("input mismatch")
            shutil.copyfile(stage/rel, target)
            failures += 1
        target = replica/"config/controller.conf"
        target.unlink()
        reject("input mismatch")
        target.symlink_to(stage/"config/controller.conf")
        reject("input mismatch")
        target.unlink()
        shutil.copyfile(stage/"config/controller.conf", target)
        failures += 2
        for k in ("AI_CONTROL_LIMIT","AI_CAMERA_MOTION","AI_CAMERA_WORKER","AI_CAMERA_FAST_RESIZE",
                  "AI_CAMERA_OVERLAP","AI_CAMERA_FUSED_PREPROCESS","AI_CORNER_CAPTURE",
                  "AI_DEBUG_IMAGES","AI_DETECTOR_TIMING","AI_DEBUG_DIR","AI_DETECTOR_BIG_CORES"):
            reject(k, **{k: "0" if k=="AI_DETECTOR_BIG_CORES" else "1"})
            failures += 1
        check(call().returncode == 0, "positive control after negative checks failed")
    print("PASS 195 explicit fields + 6 inherited values and", failures, "negative tests")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--export-ai", type=Path)
    parser.add_argument("--stage", type=Path)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--onnx", nargs=3, type=Path)
    args = parser.parse_args()
    if args.export_ai:
        export_ai(args.export_ai)
        print("exported", len(files()), "production source files")
    if args.stage:
        verify_inputs(args.stage)
        if args.onnx:
            verify_models(args.stage, *args.onnx)
        if args.binary:
            check_preflight(args.stage, args.binary)
    elif args.binary or args.onnx or not args.export_ai:
        parser.error("supply --stage for input checks or --export-ai for sources")
