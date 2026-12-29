"""Swap only the initial detector pass between ONNX and Toolkit FP16 on one trace.

Use the same C++ worker, tracker, source graph, decoder and return delay in all
four arms. Require both pure modes to reproduce their archived traces. This
diagnostic neither exports an RKNN nor modifies a staged model.
"""
import argparse
import csv
import os
from pathlib import Path
import sys

import cv2

from . import disjoint, live, replay, vehicle
from .benchmark import verify_bundle
from .inference import Onnx, tensor
from .io_utils import digest, dump, rows
from .report import read, require


class Split:
    def __init__(self, fp16, graph, initial, subsequent):
        self.fp16, self.graph = fp16, graph
        self.initial, self.subsequent = initial, subsequent
        self.first = True

    def inference(self, inputs, data_format):
        use = self.initial if self.first else self.subsequent
        self.first = False
        if use == "fp16":
            return self.fp16.inference(inputs=inputs, data_format=data_format)
        if use != "onnx":
            raise ValueError("unexpected detector")
        return self.graph.session.run(None, {self.graph.name: tensor(inputs[0][0])})


FIELDS = ("tracking_x tracking_y tracking_width tracking_height state tracking_phase "
          "accepted observation_valid reacquired detector_requested detector_request_purpose "
          "target_class_id control_valid control_source control_x control_y control_width "
          "control_height").split()


def first_difference(left, right):
    first = {}
    for i, (a, b) in enumerate(zip(left, right, strict=True)):
        if a["frame_id"] != str(i) or b["frame_id"] != str(i):
            raise ValueError("unordered trace")
        for key in FIELDS:
            if a[key] != b[key]:
                first.setdefault(key, i)
    return first


def load_log(path):
    with path.open() as stream:
        return list(csv.DictReader(stream))


def archive(directory, a, backend, bundle, graph, name):
    old = read(directory/"report.json")
    identity = replay.inputs(a)
    if backend == "fp16":
        identity.update(backend="onnx_tracker_toolkit_detector", toolkit=live.Live.toolkit)
    require(old, identity=identity, promotion=False, reference=bundle, onnx_sha256=digest(graph),
            manifest_sha256=digest(directory/"host-manifest.json"),
            scope=replay.SIM_SCOPE if backend == "fp16" else replay.SCOPE)
    row = old["targets"][name]
    if backend == "fp16":
        require(old, simulated_rknn_sha256=bundle["model"])
    for key, sha in row["files"].items():
        if digest(directory/name/key) != sha:
            raise ValueError("changed reference trace")
    return row


def check_requests(arms):
    """Where trajectories request identical bytes, verify which detector responded."""
    for key in ("fp16_onnx", "onnx_fp16"):
        initial, later = key.split("_")
        trial = arms[key]
        if trial[0] != arms[initial+"_"+initial][0]:
            raise ValueError("wrong initial detector output")
        pure = {r["input_sha256"]: r["output_sha256"] for r in arms[later+"_"+later][1:]}
        common = [v for v in trial[1:] if v["input_sha256"] in pure]
        if not common or any(v["output_sha256"] != pure[v["input_sha256"]] for v in common):
            raise ValueError("cannot verify detector switch on shared pixels")
    x, y = arms["fp16_fp16"][0], arms["onnx_onnx"][0]
    if x["input_sha256"] != y["input_sha256"] or x["output_sha256"] == y["output_sha256"]:
        raise ValueError("expected paired initial pixels and distinct detector outputs")


def experiment(a, graph, fp16=None):
    name = a.target
    files, bundle = verify_bundle(a.bundle, False)
    model, manifest, labels = files
    info = read(manifest)
    require(info["provenance"], source_sha256=digest(a.onnx), toolkit_version=live.Live.toolkit)
    require(info["conversion"], quantized=False)
    require(info["input"], shape=[1, graph.side, graph.side, 3])
    identity = vehicle.verify(a.trace)
    ev = vehicle.evaluator()
    if digest(ev.FULL_OBJECT_OVERLAY_PATH) != vehicle.OVERLAY:
        raise ValueError("truth overlay changed")
    refs = {"fp16": a.bundle/"loop", "onnx": a.reference}
    archive_rows = {k: archive(d, a, k, bundle, a.onnx, name) for k, d in refs.items()}
    traces = {k: [] for k in vehicle.TARGETS}
    for r in rows(a.trace/"trace.jsonl"):
        traces[r["target"]].append(r)
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1",
               PYTHONPATH=str(Path(sys.prefix)/"lib/python3.10/site-packages"),
               OMP_NUM_THREADS="1", MKL_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1")
    logs, results, requests = {}, {}, {}
    for init, later in (("onnx", "onnx"), ("fp16", "fp16"), ("onnx", "fp16"), ("fp16", "onnx")):
        key = init+"_"+later
        source = live.Live(Split(fp16, graph, init, later), model, graph.side, 3)
        args = argparse.Namespace(**vars(a))
        args.out = a.out/key
        if not a.check_only:
            args.out.mkdir()
        item = replay.run_one(args, ev, name, labels, manifest, env, a.check_only, source)
        path = args.out/name
        log = logs[key] = load_log(path/"frames.csv")
        ref = archive_rows[init]
        require(item, truth=identity["targets"][name], seed=ref["seed"], init=ref["init"],
                initial_class=ref["initial_class"])
        if init == later:
            if first_difference(log, load_log(refs[init]/name/"frames.csv")):
                raise ValueError("pure detector failed to reproduce its archived tracking trace")
            if init == "fp16" and item["files"]["requests.jsonl"] != ref["files"]["requests.jsonl"]:
                raise ValueError("rebuilt FP16 request pixels or output maps changed")
        requests[key] = list(rows(path/"requests.jsonl"))
        results[key] = dict(initial=requests[key][0], files=item["files"], end=item["end"],
                            visible_iou=item["visible_iou"], events=item["reacquired"],
                            observations=disjoint.inspect(log, traces[name], traces))
        print(key, item["visible_iou"], item["below_045"][:2], flush=True)
    check_requests(requests)
    for key, row in results.items():
        row["first_difference"] = {base: first_difference(logs[base], logs[key])
                                   for base in ("onnx_onnx", "fp16_fp16")}
    return dict(target=name, scope="host crossed initialization only, rebuilt FP16 maps vs ONNX",
                promotion=False, board=False, trace_sha256=identity["trace_sha256"],
                reference_reports={k: digest(p/"report.json") for k, p in refs.items()},
                identity=replay.inputs(a), toolkit=live.Live.toolkit, reference=bundle,
                onnx_sha256=digest(a.onnx), results=results)


def inspect_fp16(a, graph, rknn):
    """Rebuild requested maps, then decode and compare only with visible references."""
    from hashlib import sha256
    from .decoder import Decoder
    from .geometry import iou
    from .inference import preprocess, decode, postprocess

    files, identity = verify_bundle(a.bundle, False)
    require(read(files[1])["conversion"], quantized=False)
    ref = a.bundle/"loop"
    archive(ref, a, "fp16", identity, a.onnx, a.target)
    vehicle.verify(a.trace)
    trace = list(rows(a.trace/"trace.jsonl"))
    path = ref/a.target/"requests.jsonl"
    requests = {r["frame"]: r for r in rows(path) if r["frame"] in a.inspect}
    if not requests or len(requests) != len(a.inspect):
        raise ValueError("require unique frames with actual detector requests")
    results = []
    cap = cv2.VideoCapture(str(a.root/"1.mp4"))
    try:
        with Decoder(a.probe, graph.side, 3) as probe:
            for i in range(max(requests)+1):
                ok, image = cap.read()
                if not ok:
                    raise ValueError("missing frame")
                if i not in requests:
                    continue
                r = requests[i]
                x, y = r["x"], r["y"]
                rgb, tr = preprocess(image[y:y+416, x:x+416], graph.side)
                if sha256(rgb.tobytes()).hexdigest() != r["input_sha256"]:
                    raise ValueError("changed detector input")
                raw = rknn.inference(inputs=[rgb[None]], data_format=["nhwc"])
                if sha256(live.output_bytes(raw, graph.side, 3)).hexdigest() != r["output_sha256"]:
                    raise ValueError("changed detector output")
                det = postprocess(*decode(raw, graph.side, 3), tr, threshold=.25)
                probe.verify(raw, det, str(i))
                refs = {t["target"]: t["truth"] for t in trace if t["frame"] == i
                        and t["state"] == "visible" and t["truth"] is not None}
                cars = []
                for c, score, x1, y1, x2, y2 in det:
                    if c == 2:
                        b = [x+x1, y+y1, x+x2, y+y2]
                        cars.append(dict(score=score, bbox=b,
                                         overlaps={k: iou(b, v) for k, v in refs.items()}))
                results.append(dict(frame=i, request=r, refs=refs, candidates=cars))
            return dict(scope="host inspection of FP16 detector requests only", target=a.target,
                        video_sha256=vehicle.VIDEO, trace_sha256=digest(a.trace/"trace.jsonl"),
                        reference=identity, onnx_sha256=digest(a.onnx), report_sha256=digest(ref/"report.json"),
                        probe=probe.summary(), requests=results, board=False, promotion=False)
    finally:
        cap.release()


def run(a):
    cv2.setNumThreads(1)
    if bool(a.inspect) != bool(a.probe) or (a.inspect and a.check_only):
        raise ValueError("inspect requires both frames and decoder, separate from --check-only")
    if not a.inspect and not a.reference:
        raise ValueError("crossover requires the ONNX reference run")
    a.delay, a.click, a.camera_off = 1, None, True
    graph = Onnx(a.onnx, 3, threads=1)
    path = a.out/"report.json"
    if a.check_only:
        if experiment(a, graph) != read(path):
            raise ValueError("changed crossover results")
    else:
        from importlib.metadata import version
        from rknn.api import RKNN
        from .convert import check
        if version("rknn-toolkit2") != live.Live.toolkit:
            raise ValueError("wrong Toolkit version")
        a.out.mkdir(parents=True, exist_ok=False)
        cwd = Path.cwd()
        os.chdir(a.out)
        rknn = None
        try:
            rknn = RKNN(verbose=False)
            check(rknn.config(mean_values=[[0., 0., 0.]], std_values=[[255., 255., 255.]],
                              quantized_dtype="w8a8", quantized_method="channel",
                              quant_img_RGB2BGR=False, target_platform="rk3588"), "config")
            check(rknn.load_onnx(model=str(a.onnx)), "load")
            check(rknn.build(do_quantization=False), "build")
            check(rknn.init_runtime(), "init simulator")
            dump(path, inspect_fp16(a, graph, rknn) if a.inspect else experiment(a, graph, rknn))
        finally:
            os.chdir(cwd)
            if rknn is not None:
                rknn.release()
    print(path, digest(path))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for k in ("root", "binary", "tracker", "controller", "trace", "onnx", "bundle", "out"):
        p.add_argument("--"+k, type=lambda s: Path(s).resolve(), required=True)
    p.add_argument("--reference", type=lambda s: Path(s).resolve())
    p.add_argument("--probe", type=lambda s: Path(s).resolve())
    p.add_argument("--inspect", nargs="+", type=int, help="rebuild FP16 and recheck selected requests")
    p.add_argument("--target", required=True, choices=vehicle.TARGETS)
    p.add_argument("--check-only", action="store_true")
    run(p.parse_args())
