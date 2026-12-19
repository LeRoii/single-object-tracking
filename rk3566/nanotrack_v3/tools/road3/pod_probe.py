"""Prepare or verify the isolated 50-window detector microbenchmark."""
import argparse
from collections import Counter
from pathlib import Path

import numpy as np

from .io_utils import digest, dump, read_image, rows, write_rows
from .vehicle import verify


def prepare(root, out):
    identity = verify(root)
    if identity["input_sha256"] != "e50d9fc0b2ce356fbad24750ccb3f5c9a36ccc406d7b129f27e5ed8e17deae2a":
        raise ValueError("wrong vehicle index")
    records = list(rows(root/"vehicle.jsonl"))
    selected = [records[(j*53) % 2710] for j in range(50)]
    payload = out/"payload"
    payload.mkdir(parents=True, exist_ok=True)
    with (payload/"input.bgr").open("xb") as stream:
        for row in selected:
            path = root/row["image"]
            if digest(path) != row["image_sha256"]:
                raise ValueError("wrong input pixels")
            image = read_image(path)
            if image.shape != (416, 416, 3) or image.dtype != np.uint8:
                raise ValueError("bad image")
            stream.write(image.tobytes())
    write_rows(out/"selection.jsonl", selected)
    print(digest(payload/"input.bgr"))


def summarize(logs, payload, name, count):
    model = payload/name
    identities = {k: digest(v) for k, v in dict(binary=payload/"probe", input=payload/"input.bgr",
                  model=next(model.glob("*.rknn")), labels=next(model.glob("*.txt")),
                  manifest=model/"detector-manifest.json").items()}
    times = []
    signatures = []
    runtime = None
    for path in logs:
        lines = path.read_text().splitlines()
        current = [s for s in lines if s.startswith(("API ", "DRIVER ", "OpenCV "))]
        if len(current) != 3 or (runtime and current != runtime):
            raise ValueError("runtime missing or changed")
        runtime = current
        ident, = [s for s in lines if s.startswith("IDENTITY ")]
        levels = "0.12000,0.12000,0.25000" if name == "balanced" else "0.25000,0.25000,0.25000"
        expected = dict(identities, core="0", nms="0.45", candidates=levels)
        if dict(token.split("=") for token in ident.split()[1:]) != expected:
            raise ValueError("identity mismatch")
        data = np.array([s.split()[1:] for s in lines if s.startswith("ROW ")], dtype=float)
        if (data.shape != (count, 8) or not np.isfinite(data).all()
                or not np.array_equal(data[:, 0], np.arange(count))
                or not np.array_equal(data[:, 1], np.arange(count) % 50)
                or (data[:, 2:6] < 0).any() or (data[:, 5] <= 0).any()
                or not np.allclose(data[:, 2:5].sum(axis=1), data[:, 5], atol=.0001)):
            raise ValueError("invalid samples")
        boxes = [s for s in lines if s.startswith("BOX ")]
        counts = Counter(int(s.split()[1]) for s in boxes)
        if any(counts[int(r[1])] != r[7] for r in data[:50]):
            raise ValueError("missing outputs")
        signatures.append(boxes)
        times.append(data)
    if not all(s == signatures[0] for s in signatures):
        raise ValueError("unstable boxes across runs")
    combined = np.concatenate(times)
    ms = {label: dict(mean=float(col.mean()), p50=float(np.median(col)),
                      p95=float(np.percentile(col, 95)), p99=float(np.percentile(col, 99)))
          for label, col in zip(("pre", "infer", "post", "total"), combined[:, 2:6].T)}
    return dict(**identities, runtime=runtime, n=len(combined), ms=ms,
                per_run_mean=[float(a[:, 5].mean()) for a in times],
                kept=int(combined[:, 7].sum()), logs={str(p): digest(p) for p in logs})


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--prepare", type=Path)
    mode.add_argument("--name")
    p.add_argument("--count", type=int, default=500)
    p.add_argument("logs", nargs="*", type=Path)
    a = p.parse_args()
    if a.prepare:
        prepare(a.prepare, a.out)
    else:
        if len(a.logs) < 2 or len(set(a.logs)) != len(a.logs):
            p.error("require separate runs")
        result = summarize(a.logs, a.out/"payload", a.name, a.count)
        dump(a.out/(a.name+".json"), result)
        print(a.name, result["ms"]["total"], result["per_run_mean"])
