"""Build RK3588-only candidate bundles and evaluate the host RKNN simulator."""
import argparse
from contextlib import nullcontext
from importlib.metadata import version
import json
import os
from pathlib import Path
import platform
import re
import shutil
import sys

import cv2
import numpy as np

from convert_yolov8_rk3566 import PINNED_TOOLKIT_VERSION, build_detector_manifest
from verify_detector_manifest import load_and_verify_manifest

from . import CLASSES
from . import live
from .decoder import Decoder
from .inference import decode, postprocess, preprocess
from .io_utils import digest, dump, read_image, rows
from .predict import save
from .ptq import validate


def check(code, stage):
    if code != 0:
        raise RuntimeError(f"RKNN {stage} returned {code}")


def simulate(rknn, dataset, out, side, count, model, classes, probe=None, split="proxy", blind=False):
    idx = dataset/f"{split}.jsonl"
    records = None
    sha = digest(idx)
    if split == "proxy":
        if digest(idx) != json.loads((dataset/"report.json").read_text())["proxy"]["sha256"]:
            raise ValueError("modified proxy set")
    elif split == "vehicle":
        from .vehicle import verify
        if verify(dataset)["frames"] != count:
            raise ValueError("require the complete vehicle trace")
    elif split == "recrop":
        from .recrop import verify
        if verify(dataset)["samples"] != count:
            raise ValueError("require the complete click trace")
    elif split == "mot":
        from .mot import read_identity
        if read_identity(dataset)["samples"] != count:
            raise ValueError("require the complete MOT trace")
    else:
        from .review import inputs, locked
        if not blind:
            locked(dataset, split)
        records, sha = inputs(dataset, split)
        if len(records) != count:
            raise ValueError("incomplete review input")
    if records is None:
        records = list(rows(idx))
    if not 0 < count <= len(records):
        raise ValueError("invalid simulator sample count")
    context = Decoder(probe, side, classes) if probe else nullcontext()
    with context as decoder:
        outputs = forward(rknn, records[:count], dataset, side, classes, decoder)
    if digest(idx) != sha:
        raise ValueError("detector index changed during simulation")
    out.mkdir()
    save(out, outputs, split if len(outputs) == len(records) else "smoke",
         model, sha, classes == 9, side, "toolkit_in_memory")
    if probe:
        dump(out/"cpp.json", dict(**decoder.summary(), model_sha256=digest(model),
                                  input_sha256=sha, backend="toolkit_in_memory"))


def forward(rknn, records, dataset, side, classes, decoder):
    outputs = []
    for i, item in enumerate(records):
        path = dataset/item["image"]
        if digest(path) != item["image_sha256"]:
            raise ValueError("proxy image mismatch")
        rgb, tr = preprocess(read_image(path), side)
        raw = rknn.inference(inputs=[rgb[None]], data_format=["nhwc"])
        if not raw or len(raw) != (9 if classes == 9 else 6):
            raise ValueError("RKNN simulator did not return the expected maps")
        if i == 0:
            print("simulator", [(v.shape, str(v.dtype), float(v.min()), float(v.max())) for v in raw])
        # Tiny arithmetic drift around sigmoid bounds is allowed, not bad scores.
        for scores in raw[1::3 if classes == 9 else 2]:
            if scores.min() < -1e-5 or scores.max() > 1.00001:
                raise ValueError("invalid simulated probabilities")
            np.clip(scores, 0., 1., out=scores)
        predictions = postprocess(*decode(raw, side, classes), tr)
        if decoder:
            decoder.verify(raw, predictions, item["id"])
        outputs.append(dict(id=item["id"], image_sha256=item["image_sha256"], raw=predictions))
        if (i+1) % 50 == 0:
            print("simulator samples", i+1, flush=True)
    return outputs


def run_simulator(rknn, args, out, side, model, classes):
    # init_runtime with no hardware target runs the in-memory Toolkit simulator.
    check(rknn.init_runtime(), "init simulator")
    if args.simulate:
        simulate(rknn, args.dataset, out/"simulator", side, args.simulate, model, classes, args.probe)
    if args.unmasked:
        info = json.loads((args.unmasked/"report.json").read_text())
        if info["source_sha256"] != digest(args.dataset/"proxy.jsonl"):
            raise ValueError("unpaired unmasked proxy")
        simulate(rknn, args.unmasked, out/"unmasked", side, info["proxy"]["samples"], model,
                 classes, args.probe)
    if args.vehicle:
        from .vehicle import score, verify
        simulate(rknn, args.vehicle, out/"vehicle", side, verify(args.vehicle)["frames"], model,
                 classes, args.probe, "vehicle")
        score(args.vehicle, out/"vehicle")
    if live.options(args, classes == 9):
        live.run(rknn, args, out, side, model, classes)
    if args.recrop:
        from .recrop import verify
        count = verify(args.recrop, args.dataset)["samples"]
        simulate(rknn, args.recrop, out/"recrop", side, count, model, classes, args.probe, "recrop")
    if args.mot:
        from .mot import read_identity, score
        count = read_identity(args.mot)["samples"]
        simulate(rknn, args.mot, out/"mot", side, count, model, classes, args.probe, "mot")
        score(args.mot, out/"mot")
    if args.review or args.cache_review:
        from .review import COUNTS
        dataset = args.review or args.cache_review
        for split, size in COUNTS.items():
            if split == "frozen" and getattr(args, "calibration_only", False):
                continue
            simulate(rknn, dataset, out/split, side, size, model, classes, args.probe, split,
                     blind=bool(args.cache_review))


def convert(args):
    from rknn.api import RKNN
    import onnx
    if version("rknn-toolkit2") != PINNED_TOOLKIT_VERSION:
        raise ValueError("wrong Toolkit2 version")
    out, src = args.out.resolve(), args.source.resolve()
    meta = json.loads((src/"export.json").read_text())
    side, quant = meta["input_side"], args.ptq is not None
    labels, onnx_path = src/"labels.txt", src/"detector.onnx"
    smoke = meta["smoke_only"]
    loop = live.options(args, False)
    if smoke and (args.probe or args.unmasked or args.review or args.cache_review or
                  args.vehicle or args.recrop or args.mot or loop):
        raise ValueError("COCO smoke only supports --simulate")
    checkpoint = Path(meta["checkpoint"])
    if (digest(onnx_path) != meta["onnx_sha256"] or digest(labels) != meta["labels_sha256"]
            or digest(checkpoint) != meta["checkpoint_sha256"]):
        raise ValueError("export identity changed")
    names = labels.read_text().splitlines()
    if (not smoke and tuple(names) != CLASSES) or (smoke and len(names) != 80):
        raise ValueError("class identity mismatch")
    graph = onnx.load(str(onnx_path))
    from .inference import expected_outputs
    if [v.name for v in graph.graph.output] != list(expected_outputs(side, len(names))):
        raise ValueError("unsupported ONNX output order")
    if not smoke and not re.fullmatch(r"[a-f0-9]{40}", args.source_commit or ""):
        raise ValueError("source commit required")
    audit = args.dataset/"report.json"
    data = json.loads(audit.read_text())
    if data["proxy"]["sha256"] != meta["proxy_sha256"]:
        raise ValueError("wrong data for model")
    if not smoke:
        from .checkpoint import verified
        if not re.fullmatch(r"[a-f0-9]{40}", args.training_commit or ""):
            raise ValueError("training commit required")
        selection = Path(meta["selection"]) if "selection" in meta else None
        if selection and digest(selection) != meta["selection_sha256"]:
            raise ValueError("training checkpoint selection changed")
        if verified(checkpoint, args.dataset, selection) != meta["checkpoint_sha256"]:
            raise ValueError("wrong training checkpoint")
    out.mkdir(parents=True, exist_ok=False)
    list_path, calibration = None, None
    if quant:
        list_path, calibration = validate(args.ptq, side, data["train"]["sha256"])
    model = out/("detector-rk3588-" + ("int8" if quant else "fp16") + ".rknn")
    cv2.setNumThreads(1)
    # Toolkit temporary files must stay outside the checkout.
    os.chdir(out)
    rknn = RKNN(verbose=False)
    try:
        check(rknn.config(mean_values=[[0., 0., 0.]], std_values=[[255., 255., 255.]],
                          quantized_dtype="w8a8", quantized_method="channel",
                          quant_img_RGB2BGR=False, target_platform="rk3588"), "config")
        check(rknn.load_onnx(model=str(onnx_path)), "load")
        check(rknn.build(do_quantization=quant, dataset=str(list_path) if quant else None), "build")
        check(rknn.export_rknn(str(model)), "export")
        print("exported", model, digest(model), flush=True)
        if smoke:
            dump(out/"smoke.json", dict(sha256=digest(model), ptq=calibration, smoke_only=True,
                                       source=meta, toolkit=PINNED_TOOLKIT_VERSION))
        else:
            bundle(args, model, onnx_path, labels, side, checkpoint, audit, calibration,
                   meta.get("selection_sha256"))
        if (args.simulate or args.unmasked or args.review or args.cache_review
                or args.vehicle or args.recrop or args.mot or loop):
            run_simulator(rknn, args, out, side, model, len(names))
    finally:
        rknn.release()


def bundle(args, model, onnx, labels, side, checkpoint, audit, ptq, selection_sha256=None):
    root = model.parent
    repo = "https://github.com/LeRoii/single-object-tracking"
    local_labels = root/"road3.txt"
    shutil.copyfile(labels, local_labels)
    manifest = build_detector_manifest(
        onnx_path=onnx, rknn_path=model, labels_path=local_labels, source_url=onnx.as_uri(),
        source_repository=repo, source_commit=args.source_commit,
        toolkit_version=PINNED_TOOLKIT_VERSION, python_executable=sys.executable,
        host_os=platform.platform(), output_count=6, target_platform="rk3588", input_size=side,
        training_checkpoint=checkpoint, training_repository=repo,
        training_commit=args.training_commit, training_config=checkpoint.parents[1]/"args.yaml",
        dataset_audit=audit)
    manifest["profile"] = "road3_v1"
    if selection_sha256:
        manifest["training"]["selection_sha256"] = selection_sha256
    manifest["thresholds"] = dict(candidate=[.25]*3, initialization=[.50]*3, recovery=[.25]*3)
    manifest["conversion"]["quantized"] = ptq is not None
    if ptq:
        manifest["conversion"]["ptq"] = ptq
    path = root/"detector-manifest.json"
    dump(path, manifest)
    load_and_verify_manifest(path, expected_target="rk3588")
    print("verified", digest(path))


def simulation_args(p):
    live.flags(p)
    p.add_argument("--calibration-only", action="store_true",
                   help="with --review or --cache-review, exclude frozen images")
    p.add_argument("--mot", type=lambda path: Path(path).resolve(),
                   help="held-out MOT triplets for detector-only training diagnostics")
    p.add_argument("--recrop", type=lambda path: Path(path).resolve(),
                   help="recentered clicks on automatic training proxy targets only")
    p.add_argument("--simulate", type=int, default=0, help="host-only Toolkit inference sample count")
    p.add_argument("--probe", type=lambda path: Path(path).resolve(), help="compiled host C++ decoder")
    p.add_argument("--unmasked", type=lambda path: Path(path).resolve(), help="paired original pixels")
    review = p.add_mutually_exclusive_group()
    review.add_argument("--review", type=lambda path: Path(path).resolve(), help="locked human split root")
    review.add_argument("--cache-review", type=lambda path: Path(path).resolve(),
                        help="save blind predictions for later scoring against human-locked labels")
    p.add_argument("--vehicle", type=lambda path: Path(path).resolve(),
                   help="fixed ten-vehicle crops from verified occ_video_1")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("dataset", "source", "out"):
        p.add_argument("--"+key, required=True, type=Path)
    p.add_argument("--ptq", type=Path, help="1000 training crops for W8A8")
    p.add_argument("--source-commit")
    p.add_argument("--training-commit")
    simulation_args(p)
    a = p.parse_args()
    a.dataset = a.dataset.resolve()
    a.source = a.source.resolve()
    convert(a)
