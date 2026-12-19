"""Rebuild the staged RK3588 INT8 graph and replay with Toolkit2's CPU simulator."""
import argparse
from importlib.metadata import version
import json
import os
import shutil
from pathlib import Path
import sys

import cv2

from . import live, replay, tracking_eval
from .convert import check
from .io_utils import digest, dump
from .ptq import validate
from .stage import embedded


ALLOWED = {"road3_vehicle_size_scale=0.95", "road3_vehicle_output_scale=0.95",
           "road3_vehicle_occlusion_guard=true",
           "road3_vehicle_symmetric_size=true"}


def inputs(a):
    base = a.artifacts/"road3-v5/payload/controller.conf"
    params = replay.inputs(argparse.Namespace(**dict(vars(a), controller=base)))
    original = base.read_bytes()
    config = a.controller.read_bytes()
    extra = config[len(original):].decode("ascii").strip().splitlines()
    if (not config.startswith(original) or not set(extra) <= ALLOWED
            or len(extra) != len(set(extra)) or sum(k.endswith("_scale=0.95") for k in extra) > 1):
        raise ValueError("expected original controller with only allowed Road3 overrides")
    params["controller"] = digest(a.controller)
    return params


def run(a, resident=None):
    bundle = a.artifacts/"road3-v5/payload/v8"
    identity, thresholds = tracking_eval.bundle_identity(bundle)
    manifest = bundle/"detector-manifest.json"
    info = json.loads(manifest.read_text())
    if (identity["manifest"] != tracking_eval.STAGED or not thresholds
            or version("rknn-toolkit2") != info["provenance"]["toolkit_version"]
            or version("rknn-toolkit2") != live.PINNED_TOOLKIT_VERSION):
        raise ValueError("expected the V5 staged original INT8 graph and matching Toolkit2")
    source = a.artifacts/"onnx/yolov8n_refine_r1-640/detector.onnx"
    ptq = info["conversion"]["ptq"]
    listing, calibration = validate(a.artifacts/"ptq-v2", 640, ptq["train_sha256"])
    if digest(source) != info["provenance"]["source_sha256"] or calibration != ptq:
        raise ValueError("wrong ONNX or PTQ calibration identity")
    a.delay, a.click, a.camera_off = 1, None, True
    model = a.out/info["artifact"]["file"]
    simulator = resident
    cv2.setNumThreads(1)
    try:
        if not a.check_only and simulator is None:
            from rknn.api import RKNN
            a.out.mkdir(parents=True, exist_ok=False)
            os.chdir(a.out)
            simulator = RKNN(verbose=False)
            check(simulator.config(mean_values=[[0., 0., 0.]], std_values=[[255., 255., 255.]],
                                   quantized_dtype="w8a8", quantized_method="channel",
                                   quant_img_RGB2BGR=False, target_platform="rk3588"), "config")
            check(simulator.load_onnx(model=str(source)), "load")
            check(simulator.build(do_quantization=True, dataset=str(listing)), "build")
            check(simulator.export_rknn(str(model)), "export")
            print("rebuilt", digest(model), "reference", identity["model"], flush=True)
            check(simulator.init_runtime(), "init simulator")
        params = inputs(a)
        params.update(backend="onnx_tracker_toolkit_detector", toolkit=live.PINNED_TOOLKIT_VERSION,
                      detector=identity, onnx_sha256=digest(source), ptq=ptq, thresholds=thresholds)
        if a.baseline_binary:
            baseline = argparse.Namespace(**vars(a))
            baseline.out, baseline.binary = a.baseline_out, a.baseline_binary
            baseline.controller = a.artifacts/"road3-v5/payload/controller.conf"
            baseline.baseline_binary = baseline.baseline_out = None
            if not a.check_only:
                baseline.out.mkdir(parents=True, exist_ok=False)
                shutil.copyfile(model, baseline.out/model.name)
            if digest(baseline.out/model.name) != digest(model):
                raise ValueError("comparison requires identical reconstructed models")
            run(baseline, resident=simulator)

        engine = live.Live(simulator, model, 640, 3)
        params.update(exported_sha256=engine.sha, same_export=engine.sha == identity["model"])
        embedded(model, info)
        if not params["same_export"]:
            # Toolkit exports can differ between rebuilds. Keep the pinned V5 manifest
            # untouched, with the rebuilt artifact and its host manifest bound separately.
            info["artifact"].update(sha256=engine.sha, size_bytes=model.stat().st_size)
            info.update(reference_rknn_sha256=identity["model"], host_execution_backend=replay.SIM_SCOPE)
            manifest = a.out/"host-manifest.json"
            if not a.check_only:
                dump(manifest, info)
            if json.loads(manifest.read_text()) != info:
                raise ValueError("changed host manifest")
            params["host_manifest_sha256"] = digest(manifest)
        if a.check_only:
            if json.loads((a.out/"identity.json").read_text()) != params:
                raise ValueError("changed simulator identity")
        else:
            dump(a.out/"identity.json", params)
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", OMP_NUM_THREADS="1",
                   MKL_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1",
                   PYTHONPATH=str(Path(sys.prefix)/"lib/python3.10/site-packages"))
        ev = replay.evaluator()
        if digest(ev.FULL_OBJECT_OVERLAY_PATH) != replay.OVERLAY:
            raise ValueError("wrong full object revision")
        results = {name: replay.run_one(a, ev, name, bundle/"road3.txt", manifest, env,
                                        verify=a.check_only, simulator=engine)
                   for name in replay.TARGETS}
        summary = replay.overview(results)
        count = live.verify_pixels(a.root/"1.mp4", a.out, 640)
        if count != sum(v["end"]["submitted"] for v in results.values()):
            raise ValueError("wrong number of simulator requests")
        current = inputs(a)
        if (any(current[k] != params[k] for k in current if k != "backend")
                or digest(model) != engine.sha or digest(source) != params["onnx_sha256"]
                or tracking_eval.bundle_identity(bundle) != (identity, thresholds)):
            raise ValueError("changed input during replay")
        report = dict(scope=replay.SIM_SCOPE, promotion=False, requests=count,
                      summary=summary, targets=results, identity=params)
        if a.check_only:
            if json.loads((a.out/"report.json").read_text()) != report:
                raise ValueError("changed simulator results")
        else:
            dump(a.out/"report.json", report)
        print("verified", count, "requests", summary, flush=True)
    finally:
        if simulator is not None and resident is None:
            simulator.release()


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for field in ("root", "binary", "tracker", "controller", "artifacts", "out"):
        p.add_argument("--"+field, type=lambda v: Path(v).resolve(), required=True)
    p.add_argument("--check-only", action="store_true")
    p.add_argument("--baseline-binary", type=lambda v: Path(v).resolve())
    p.add_argument("--baseline-out", type=lambda v: Path(v).resolve())
    args = p.parse_args()
    if bool(args.baseline_binary) != bool(args.baseline_out):
        p.error("paired replay needs both --baseline-binary and --baseline-out")
    run(args)
