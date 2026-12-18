"""Rank finished checkpoints on the unmasked automatic training proxy only."""
import argparse
import json
from pathlib import Path

import numpy as np

from . import CLASSES
from .checkpoint import finished
from .evaluate import aligned, truth
from .inference import postprocess, preprocess
from .io_utils import digest, dump, read_image, rows
from .metrics import compare, evaluate


PROTOCOL = "road3_proxy_selection_v1"
LEGACY_ONNX = "b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8"


def proxy(root, plain):
    report = json.loads((plain/"report.json").read_text())
    original = root/"proxy.jsonl"
    if (report.get("source_sha256") != digest(original)
            or report.get("scope") != "automatic unmasked diagnostic"):
        raise ValueError("require a paired unmasked proxy")
    records, sha, _ = truth(plain, "proxy")
    masked = list(rows(original))
    if len(records) != len(masked) or not records:
        raise ValueError("incomplete proxy")
    for item, old in zip(records, masked):
        if (item["split"] != "proxy" or item["masked"] != 0
                or any(item[k] != old[k] for k in ("id", "group", "roi", "boxes", "masks", "image"))):
            raise ValueError("wrong proxy items, boxes or ignored areas")
    return records, sha


def rank(baseline, candidate):
    """Favor vehicle recall, bounded false positives and useful click seeds."""
    result = compare(baseline, candidate)
    checks = result["checks"]
    correct = candidate["clicks128"].get("seed_correct", 0)
    wrong = candidate["clicks128"].get("seed_wrong", 0)
    useful = (checks["false_positives"] and checks["vehicle"]
              and correct >= baseline["clicks128"].get("seed_correct", 0))
    # With no passing model keep an explicitly unapproved diagnostic candidate.
    # Give equal weight to all-scale and priority-size macro recall in ties.
    priority = sum(candidate["priority_recall"])/3
    focus = .5*(candidate["macro_recall"] + priority)
    return (all(checks.values()) and useful, useful, checks["wrong_centered_seed_proxy"],
            sum(checks.values()), focus, candidate["recall"][0], correct, -wrong,
            -candidate["fp_per100"])


def best(baseline, scores):
    # Deterministic tie breaking. Prefer the default checkpoint when equal.
    return max(scores, key=lambda name: (rank(baseline, scores[name]), name == "best.pt", name))


def check_selection(path, run, root, weights, name):
    result = json.loads(path.read_text())
    scores = result["scores"]
    if (result["protocol"] != PROTOCOL or result["training"] != digest(run/"completed.json")
            or result["human_truth"] is not False or result["promotion"] is not False
            or result["index_sha256"] != result["legacy"]["input_sha256"]
            or result["legacy"]["backend"] != "onnx" or result["legacy"]["split"] != "proxy"
            or result["dataset"] != digest(root/"report.json")
            or result["legacy"]["model_sha256"] != LEGACY_ONNX
            or result["weights"] != weights or set(scores) != set(weights)
            or result["selected"] != name or best(result["baseline"], scores) != name):
        raise ValueError("unverified checkpoint selection")


def inputs(records, plain):
    import cv2
    cv2.setNumThreads(1)
    images, transforms = [], []
    for item in records:
        path = plain/item["image"]
        if digest(path) != item["image_sha256"]:
            raise ValueError("proxy image changed")
        rgb, tr = preprocess(read_image(path), 640)
        images.append(rgb.transpose(2, 0, 1).copy())
        transforms.append(tr)
    return images, transforms


def score(weights, device, batch, records, data):
    import torch
    from ultralytics import YOLO
    images, transforms = data
    model = YOLO(weights).model.float().eval().to(device)
    if tuple(model.names[i] for i in range(len(model.names))) != CLASSES:
        raise ValueError("wrong checkpoint labels")
    samples = []
    with torch.inference_mode():
        for start in range(0, len(records), batch):
            x = torch.from_numpy(np.stack(images[start:start+batch])).to(device).float()/255.
            output = model(x)[0].transpose(1, 2).cpu().numpy()
            if (output.shape != (len(x), 8400, 7) or not np.isfinite(output).all()
                    or output[:, :, 4:].min() < 0 or output[:, :, 4:].max() > 1):
                raise ValueError("unexpected detector output")
            for i, y in enumerate(output, start):
                raw = postprocess(y[:, :4], y[:, 4:], transforms[i], threshold=.25)
                samples.append(dict(records[i], raw=raw))
    return evaluate(samples, False, [.25]*3)


def select(a):
    import torch
    import ultralytics
    if ultralytics.__version__ != "8.3.228":
        raise ValueError("expected pinned ultralytics 8.3.228")
    torch.set_num_threads(2)
    torch.backends.cuda.matmul.allow_tf32 = False
    torch.backends.cudnn.allow_tf32 = False
    run, root = a.run.resolve(), a.dataset.resolve()
    weights = finished(run, root)
    records, index = proxy(root, a.unmasked)
    samples, meta = aligned(records, index, a.legacy, "proxy")
    if meta["backend"] != "onnx" or not meta["legacy"] or meta["model_sha256"] != LEGACY_ONNX:
        raise ValueError("wrong legacy ONNX reference")
    baseline = evaluate(samples, True, [.25]*3)
    if not all(baseline["gt"]):
        raise ValueError("require all three classes")
    data = inputs(records, a.unmasked)
    scores = {}
    for name in sorted(weights):
        s = score(run/"weights"/name, a.device, a.batch, records, data)
        scores[name] = s
        print(name, [round(v, 4) for v in s["recall"]], round(s["fp_per100"], 2),
              s["clicks128"].get("seed_correct", 0), s["clicks128"].get("seed_wrong", 0), flush=True)
    if weights != finished(run, root):
        raise ValueError("training artifacts changed during selection")
    selected = best(baseline, scores)
    result = dict(protocol=PROTOCOL, training=digest(run/"completed.json"),
                  dataset=digest(root/"report.json"), index_sha256=index,
                  legacy=meta, baseline=baseline, weights=weights, scores=scores,
                  selected=selected, checks=compare(baseline, scores[selected])["checks"],
                  engine=dict(torch=torch.__version__, ultralytics=ultralytics.__version__,
                              dtype="float32", device=a.device, batch=a.batch, side=640),
                  human_truth=False, promotion=False)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    dump(a.out, result)
    print("selected", selected, result["checks"], digest(a.out))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("run", "dataset", "unmasked", "legacy", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--device", choices=["cuda:0", "cpu"], default="cpu")
    p.add_argument("--batch", type=int, choices=(1, 2, 4, 8), default=4)
    select(p.parse_args())
