"""Drive the real host tracker from the detector still resident in Toolkit2.

The Python parent accepts only one fixed-size 416px crop resized to the input
resolution, never boxes or frame labels. No inference from exported RKNN bytes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from threading import Timer

import cv2
import numpy as np

from convert_yolov8_rk3566 import PINNED_TOOLKIT_VERSION
from . import LEGACY_ONNX, replay
from .benchmark import fields, single, verify_bundle
from .inference import expected_outputs, preprocess
from .io_utils import digest, rows, write_rows


def parse_request(line, last):
    fields = line.split()
    if len(fields) != 5 or fields[0] != b"SIM_REQUEST":
        raise ValueError("bad simulator request")
    frame, x, y, purpose = map(int, fields[1:])
    if (not last < frame < 271 or not 0 <= x <= 1920-416 or not 0 <= y <= 1080-416
            or purpose not in range(1, 6) or (last < 0) != (frame == 0)
            or (purpose == 2) != (frame == 0)):
        raise ValueError("simulator request order, placement or purpose")
    return dict(frame=frame, x=x, y=y, purpose=purpose)


def output_bytes(raw, side, classes):
    shapes = expected_outputs(side, classes, 9 if classes == 9 else 6)
    if not raw or len(raw) != len(shapes):
        raise ValueError("wrong simulator output count")
    data = bytearray()
    for (name, shape), value in zip(shapes.items(), raw):
        if value.shape != shape or not np.isfinite(value).all():
            raise ValueError("invalid simulated "+name)
        if name.startswith("class_"):
            if value.min() < -1e-5 or value.max() > 1.00001:
                raise ValueError("invalid simulator probabilities")
            value = np.clip(value, 0., 1.)
        data.extend(np.ascontiguousarray(value, dtype="=f4").tobytes())
    return data


def verify_pixels(video, loop, side):
    """Recreate the bytes independently from the video, not the saved tracker boxes."""
    by_frame = {}
    for key in replay.TARGETS:
        for r in rows(loop/key/"requests.jsonl"):
            by_frame.setdefault(r["frame"], []).append((key, r))
    cap = cv2.VideoCapture(str(video))
    count = 0
    try:
        for frame in range(271):
            ok, image = cap.read()
            if not ok or image.shape != (1080, 1920, 3):
                raise ValueError("missing or invalid source frame")
            for key, r in by_frame.pop(frame, []):
                x, y = r["x"], r["y"]
                crop = image[y:y+416, x:x+416]
                rgb, _ = preprocess(crop, side)
                if hashlib.sha256(rgb.tobytes()).hexdigest() != r["input_sha256"]:
                    raise ValueError(f"RGB bytes differ at {key} frame {frame}")
                count += 1
        if by_frame or cap.read()[0]:
            raise ValueError("wrong request or video length")
    finally:
        cap.release()
    return count


class Live:
    toolkit = PINNED_TOOLKIT_VERSION

    def __init__(self, rknn, model, side, classes):
        self.rknn, self.model, self.side, self.classes = rknn, model, side, classes
        self.sha = digest(model)

    def manifest(self, a):
        old = self.classes == 9
        files, reference = verify_bundle(a.bundle, old)
        data = json.loads(files[1].read_text())
        sha = digest(a.onnx)
        if (old != (not a.baseline) or not a.camera_off or a.delay != 1 or a.click is not None
                or data["input"]["shape"] != [1, self.side, self.side, 3]
                or data["class_count"] != self.classes or digest(self.model) != self.sha
                or sha != data["provenance"]["source_sha256"] or old != (sha == LEGACY_ONNX)
                or data["provenance"]["toolkit_version"] != self.toolkit):
            raise ValueError("wrong detector, graph or simulator replay profile")
        if old:
            meta = json.loads((self.model.parent/"host-rebuild.json").read_text())
            if (meta["archived"] != reference or meta["model_sha256"] != self.sha
                    or meta["source_sha256"] != sha or meta["toolkit"] != self.toolkit):
                raise ValueError("wrong rebuilt reference")
        elif self.model != files[0] or reference["model"] != self.sha:
            raise ValueError("wrong simulator candidate")
        data["artifact"] = dict(file=self.model.name, sha256=self.sha, size_bytes=self.model.stat().st_size)
        data["host_execution_backend"] = "Toolkit2 in-memory on CPU, detector only"
        return data, reference, files[2]

    def exchange(self, child, log):
        requests, last = [], -1
        while line := child.stdout.readline(4096):
            if not line.endswith(b"\n"):
                raise ValueError("incomplete simulator header")
            if not line.startswith(b"SIM_REQUEST "):
                log.write(line.decode("utf8"))
                continue
            request = parse_request(line, last)
            last = request["frame"]
            rgb = child.stdout.read(self.side*self.side*3)
            if len(rgb) != self.side*self.side*3:
                raise ValueError("incomplete RGB input")
            image = np.frombuffer(rgb, np.uint8).reshape(1, self.side, self.side, 3).copy()
            raw = self.rknn.inference(inputs=[image], data_format=["nhwc"])
            data = output_bytes(raw, self.side, self.classes)
            child.stdin.write(data)
            child.stdin.flush()
            requests.append(dict(request, input_sha256=hashlib.sha256(rgb).hexdigest(),
                                 output_sha256=hashlib.sha256(data).hexdigest()))
        return requests

    def run(self, cmd, out, env, stdout, stderr):
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              env=env, stderr=stderr) as child:
            watchdog = Timer(900, child.kill)
            watchdog.start()
            try:
                requests = self.exchange(child, stdout)
                if child.wait(timeout=30) != 0:
                    raise RuntimeError(f"replay failed, inspect {out}/stderr.log")
            finally:
                watchdog.cancel()
                if child.poll() is None:
                    child.kill()
        write_rows(out/"requests.jsonl", requests)

    def check(self, out, lines, end, first):
        marker = fields("SIM "+single(lines, "HOST_TOOLKIT"))
        path = out/"requests.jsonl"
        requests = list(rows(path))
        if (marker != dict(in_memory="1", side=str(self.side), classes=str(self.classes))
                or not requests or len(requests) != end["submitted"]
                or [requests[0]["x"], requests[0]["y"]] != first["roi"][:2]):
            raise ValueError("simulator marker, requests or initial crop disagree")
        last = -1
        for r in requests:
            parse_request(f"SIM_REQUEST {r['frame']} {r['x']} {r['y']} {r['purpose']}".encode(), last)
            last = r["frame"]
            if any(not re.fullmatch("[a-f0-9]{64}", r[k]) for k in ("input_sha256", "output_sha256")):
                raise ValueError("missing simulator input or output identity")
        return digest(path)


def flags(p):
    for field in ("binary", "tracker", "controller", "root", "baseline"):
        p.add_argument("--loop-"+field, type=lambda x: Path(x).resolve())


def options(args, legacy):
    fields = [args.loop_binary, args.loop_tracker, args.loop_controller, args.loop_root]
    if getattr(args, "review", None) and getattr(args, "recrop", None):
        raise ValueError("do not mix recropped proxies with human review")
    if not any(fields) and not args.loop_baseline:
        return False
    if not all(fields) or bool(args.loop_baseline) == legacy or getattr(args, "review", None):
        raise ValueError("need all loop inputs, a matched baseline for candidates and no review data")
    return True


def run(rknn, args, out, side, model, classes, verify=False):
    old = classes == 9
    spec = argparse.Namespace(root=args.loop_root, tracker=args.loop_tracker, controller=args.loop_controller,
                              binary=args.loop_binary, camera_off=True, delay=1, click=None,
                              bundle=args.legacy.resolve() if old else out,
                              onnx=args.model.resolve() if old else args.source.resolve()/"detector.onnx",
                              out=out/"loop", baseline=args.loop_baseline)
    result = replay.main(spec, verify=verify, simulator=Live(rknn, model, side, classes))
    if verify:
        count = verify_pixels(spec.root/"1.mp4", spec.out, side)
        if sum(v["end"]["submitted"] for v in result["targets"].values()) != count:
            raise ValueError("wrong number of verified requests")
        return dict(report_sha256=digest(spec.out/"report.json"), requests=count,
                    simulator_model=digest(model), promotion=False)


def verify_loop(args):
    old = bool(args.legacy)
    if not options(args, old) or old != bool(args.model) or old == bool(args.source):
        raise ValueError("use --legacy and --model for the reference, --source for candidates")
    root = args.out
    files, _ = verify_bundle(args.legacy if old else root, old)
    data = json.loads(files[1].read_text())
    model = root/"host-rebuilt-legacy.rknn" if old else files[0]
    return run(None, args, root, data["input"]["shape"][1], model, data["class_count"], verify=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description="Read-only audit of Toolkit in-memory closed-loop results.")
    flags(p)
    for name in ("out", "legacy", "model", "source"):
        p.add_argument("--"+name, type=lambda v: Path(v).resolve(), required=name == "out")
    print(json.dumps(verify_loop(p.parse_args()), sort_keys=True))
