"""Rebuild the archived VisDrone9 graph for a host-only FP16 simulator baseline."""
import argparse
from importlib.metadata import version
import os
from pathlib import Path

import cv2

from convert_yolov8_rk3566 import PINNED_TOOLKIT_VERSION
from verify_detector_manifest import load_and_verify_manifest
from .benchmark import verify_bundle
from .convert import check, run_simulator, simulation_args
from .io_utils import digest, dump
from .live import options


def main(a):
    from rknn.api import RKNN
    if version("rknn-toolkit2") != PINNED_TOOLKIT_VERSION:
        raise ValueError("wrong Toolkit2 version")
    root, src, out = a.legacy.resolve(), a.model.resolve(), a.out.resolve()
    files, identity = verify_bundle(root, True)
    manifest = load_and_verify_manifest(files[1], expected_target="rk3588")
    prov = manifest["provenance"]
    if prov["toolkit_version"] != PINNED_TOOLKIT_VERSION or prov["source_sha256"] != digest(src):
        raise ValueError("wrong archived model")
    loop = options(a, True)
    if not (a.simulate or a.unmasked or a.review or a.cache_review or a.vehicle or a.recrop
            or a.mot or loop):
        raise ValueError("a simulator evaluation is required")
    out.mkdir(parents=True, exist_ok=False)
    os.chdir(out)
    cv2.setNumThreads(1)
    model = out/"host-rebuilt-legacy.rknn"
    rknn = RKNN(verbose=False)
    try:
        check(rknn.config(mean_values=[[0., 0., 0.]], std_values=[[255., 255., 255.]],
                          target_platform="rk3588"), "config")
        check(rknn.load_onnx(model=str(src)), "load")
        check(rknn.build(do_quantization=False), "build")
        check(rknn.export_rknn(str(model)), "export")
        data = dict(source=str(src), source_sha256=digest(src), legacy=str(root),
                    archived=identity, model=str(model), model_sha256=digest(model),
                    same_binary=digest(model) == identity["model"], toolkit=PINNED_TOOLKIT_VERSION,
                    scope="host rebuild of archived graph, in-memory Toolkit only")
        dump(out/"host-rebuild.json", data)
        print(data)
        run_simulator(rknn, a, out, 640, model, 9)
    finally:
        rknn.release()


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("dataset", "legacy", "model", "out"):
        p.add_argument("--"+key, type=Path, required=True)
    simulation_args(p)
    args = p.parse_args()
    args.dataset = args.dataset.resolve()
    args.legacy = args.legacy.resolve()
    args.model = args.model.resolve()
    main(args)
