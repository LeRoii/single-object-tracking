"""Cross-check real split-head tensor values against the same C++ decoder used by RKNN."""
import argparse
import json
import math
from pathlib import Path
import random
import subprocess

import numpy as np

from .inference import Onnx, decode, postprocess, preprocess, tensor
from .io_utils import digest, dump, read_image, rows


class Decoder:
    def __init__(self, binary, side, classes):
        self.binary = Path(binary).resolve()
        self.checksum = digest(binary)
        self.side, self.classes = side, classes
        self.start = [str(self.binary), str(side), str(classes)]
        self.samples = self.matched = 0
        self.max_px = self.max_score = 0.

    def __enter__(self):
        self.process = subprocess.Popen(self.start, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        return self

    def __exit__(self, error, *exc):
        if error is not None:
            self.process.kill()
        self.process.stdin.close()
        self.process.stdout.close()
        if self.process.wait(timeout=10) and error is None:
            raise RuntimeError("decoder failed")

    def verify(self, maps, proposals, sample_id):
        for array in maps:
            self.process.stdin.write(np.asarray(array, dtype="=f4", order="C").tobytes())
        self.process.stdin.flush()
        line = self.process.stdout.readline().decode().split()
        ref = [p for p in proposals if p[1] >= .25]
        if not line or int(line[0]) != len(ref) or len(line) != 1+6*len(ref):
            raise ValueError(f"decoder count mismatch on {sample_id}, python={len(ref)}, cpp={line[:1]}")
        for previous, i in zip(ref, range(1, len(line), 6)):
            decoded = list(map(float, line[i:i+6]))
            if not all(math.isfinite(x) for x in decoded) or decoded[0] != previous[0]:
                raise ValueError(f"invalid prediction or class mismatch on {sample_id}")
            err = max(abs(u-v) for u, v in zip(decoded[2:], previous[2:]))
            diff = abs(decoded[1]-previous[1])
            if err > .01 or diff > 1e-5:
                raise ValueError(f"decoder discrepancy on {sample_id}: {err} px, {diff} confidence")
            self.matched += 1
            self.max_px = max(self.max_px, err)
            self.max_score = max(self.max_score, diff)
        self.samples += 1

    def summary(self):
        if not self.samples or not self.matched or digest(self.binary) != self.checksum:
            raise ValueError("no parity evidence or changed binary")
        return dict(binary=str(self.binary), binary_sha256=self.checksum, matches=self.matched,
                    samples=self.samples, max_pixels=self.max_px, max_score=self.max_score,
                    side=self.side, classes=self.classes, score=.25, nms=.45)


def run(a):
    path = a.dataset/"proxy.jsonl"
    if digest(path) != json.loads((a.dataset/"report.json").read_text())["proxy"]["sha256"]:
        raise ValueError("wrong proxy")
    engine = Onnx(a.model, 9 if a.legacy else 3, a.threads)
    selected = random.Random(42).sample(list(rows(path)), a.samples)
    with Decoder(a.binary, engine.side, engine.classes) as decoder:
        for item in selected:
            image = a.dataset/item["image"]
            if digest(image) != item["image_sha256"]:
                raise ValueError("wrong image")
            rgb, tr = preprocess(read_image(image), engine.side)
            raw = engine.session.run(None, {engine.name: tensor(rgb)})
            detections = postprocess(*decode(raw, engine.side, engine.classes), tr)
            decoder.verify(raw, detections, item["id"])
    report = dict(**decoder.summary(), model=str(a.model.resolve()), model_sha256=digest(a.model),
                  seed=42, proxy_sha256=digest(path), backend="onnx_cpp_host")
    dump(a.out, report)
    print(report)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("binary", "model", "dataset", "out"):
        p.add_argument("--"+arg, required=True, type=Path)
    p.add_argument("--threads", type=int, default=2)
    p.add_argument("--samples", type=int, default=64)
    p.add_argument("--legacy", action="store_true")
    run(p.parse_args())
