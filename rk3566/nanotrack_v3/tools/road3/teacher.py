"""Diagnostic only. Project the training teacher's COCO detections onto the legacy vocabulary."""
import argparse
from pathlib import Path

import numpy as np

from . import metrics, select
from .inference import postprocess
from .io_utils import digest, dump
from .report import read, require

# Source ID -> VisDrone9 channel (the latter is consumed by predict.legacy).
TO_LEGACY = {0: 0, 1: 1, 2: 2, 3: 8, 5: 7, 7: 4}
NAMES = ("person", "bicycle", "car", "motorcycle", "bus", "truck")


def project(y, transform):
    if (y.shape != (8400, 84) or not np.isfinite(y).all()
            or y[:, 4:].min() < 0 or y[:, 4:].max() > 1):
        raise ValueError("unexpected COCO output")
    # Argmax over all 80 classes before filtering. Never reinterpret a train
    # (COCO 6) as a vehicle merely because car scored second.
    keep = np.isin(y[:, 4:].argmax(1), list(TO_LEGACY))
    detections = postprocess(y[keep, :4], y[keep, 4:], transform)
    return [[TO_LEGACY[c], *rest] for c, *rest in detections]


def reference(root):
    import torch
    import ultralytics
    if ultralytics.__version__ != "8.3.228":
        raise ValueError("wrong ultralytics version")
    weights = root/"weights/yolo11m.pt"
    sha = digest(weights)
    require(read(root/"data-v2/report.json")["teacher"], det=sha)
    records, index = select.proxy(root/"data-v2", root/"unmasked")
    require(read(root/"audit-v2.json"), unmasked_sha256=index)
    images, transforms = select.inputs(records, root/"unmasked")
    torch.set_num_threads(1)
    model = ultralytics.YOLO(weights).model.eval().to("cuda:0").half()
    if len(model.names) != 80 or tuple(model.names[k] for k in TO_LEGACY) != NAMES:
        raise ValueError("wrong COCO labels")
    samples = []
    batch = 4
    with torch.inference_mode():
        for start in range(0, len(images), batch):
            x = torch.from_numpy(np.stack(images[start:start+batch])).to("cuda:0").half()/255.
            outputs = model(x)[0].transpose(1, 2).float().cpu().numpy()
            if len(outputs) != len(x):
                raise ValueError("incomplete batch")
            for i, y in enumerate(outputs, start):
                samples.append(dict(records[i], raw=project(y, transforms[i])))
    return dict(scope="unmasked training diagnostic only", human_truth=False, promotion=False,
                weights=str(weights), weights_sha256=sha, proxy_sha256=index,
                torch=str(torch.__version__), ultralytics=ultralytics.__version__,
                device=torch.cuda.get_device_name(0), batch=batch, side=640, dtype="float16",
                mapping={str(k): v for k, v in TO_LEGACY.items()}, nms=.45, score_floor=.001,
                **metrics.evaluate(samples, True, [.25]*3), **metrics.ap_summary(samples, True))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    a = p.parse_args()
    result = reference(a.root.resolve())
    if a.check_only:
        if read(a.out) != result:
            raise ValueError("different offline reference")
    else:
        dump(a.out, result)
    print(a.out, digest(a.out), result["recall"], result["priority_recall"])
