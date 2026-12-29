"""Export static DFL and sigmoid maps, verifying against the unmodified detector."""
import argparse
import copy
import json
from pathlib import Path
import random
from types import MethodType

import numpy as np

from . import CLASSES
from .geometry import iou
from .inference import Onnx, STRIDES, decode, expected_outputs, postprocess, preprocess, tensor
from .io_utils import digest, dump, read_image, rows


def split_head(self, x):
    outputs = []
    for i in range(len(STRIDES)):
        outputs.extend((self.cv2[i](x[i]), self.cv3[i](x[i]).sigmoid()))
    return tuple(outputs)


def export(weights, side, out, dataset, count, smoke, selection=None):
    import torch
    import onnx
    from ultralytics import YOLO
    if not smoke:
        from .checkpoint import verified
        verified(weights.resolve(), dataset.resolve(), selection)
    if count < 1 or (smoke and selection):
        raise ValueError("require a nonempty parity test and a valid training selection")
    torch.set_num_threads(2)
    model = YOLO(weights).model.cpu().float().eval()
    labels = [model.names[i] for i in range(len(model.names))]
    if (not smoke and tuple(labels) != CLASSES) or (smoke and len(labels) != 80):
        raise ValueError("checkpoint class identity mismatch")
    head = model.model[-1]
    if (head.reg_max != 16 or tuple(head.stride.tolist()) != STRIDES or
            getattr(head, "end2end", False) or head.nc != len(labels)):
        raise ValueError("expected non-end-to-end DFL16 8/16/32 head")
    out.mkdir(parents=True, exist_ok=False)
    trial = copy.deepcopy(model)
    trial.model[-1].forward = MethodType(split_head, trial.model[-1])
    path = out/"detector.onnx"
    names = expected_outputs(side, len(labels))
    dummy = torch.zeros(1, 3, side, side)
    with torch.inference_mode():
        torch.onnx.export(trial, dummy, str(path), opset_version=12, do_constant_folding=True,
                          input_names=["images"], output_names=list(names), dynamic_axes=None)
    graph = onnx.load(str(path))
    onnx.checker.check_model(graph)
    if [o.name for o in graph.graph.output] != list(names):
        raise ValueError("unexpected ONNX output names")
    (out/"labels.txt").write_text("\n".join(labels)+"\n")
    engine = Onnx(path, len(labels))
    proxy = dataset/"proxy.jsonl"
    if digest(proxy) != json.loads((dataset/"report.json").read_text())["proxy"]["sha256"]:
        raise ValueError("invalid proxy manifest")
    selected = random.Random(42).sample(list(rows(proxy)), count)
    max_xywh, max_score, matched, total, total_onnx = 0., 0., 0, 0, 0
    for item in selected:
        image = dataset/item["image"]
        if digest(image) != item["image_sha256"]:
            raise ValueError("proxy image changed")
        rgb, tr = preprocess(read_image(image), side)
        x = tensor(rgb)
        with torch.inference_mode():
            pt = model(torch.from_numpy(x))[0][0].T.numpy()
        outputs = engine.session.run(None, {engine.name: x})
        b, s = decode(outputs, side, len(labels))
        max_xywh = max(max_xywh, float(np.abs(pt[:, :4]-b).max()))
        max_score = max(max_score, float(np.abs(pt[:, 4:]-s).max()))
        ref = postprocess(pt[:, :4], pt[:, 4:], tr, threshold=.25)
        actual = postprocess(b, s, tr, threshold=.25)
        total += len(ref)
        total_onnx += len(actual)
        for box in ref:
            for j, other in enumerate(actual):
                if (box[0] == other[0] and abs(box[1]-other[1]) <= .001
                        and iou(box[2:], other[2:]) >= .99):
                    matched += 1
                    actual.pop(j)
                    break
    if (max_xywh > .1 or max_score > .001 or
            matched/max(1, total, total_onnx) < .995 or not total):
        raise ValueError(f"PT/ONNX mismatch {max_xywh} {max_score} {matched}/{total}/{total_onnx}")
    meta = dict(checkpoint=str(weights.resolve()), checkpoint_sha256=digest(weights),
                input_side=side, onnx_sha256=digest(path), labels_sha256=digest(out/"labels.txt"),
                smoke_only=smoke, output_shapes=names, opset=12, proxy_sha256=digest(proxy),
                parity=dict(samples=count, seed=42, max_xywh=max_xywh, max_score=max_score,
                            matched=matched, pt=total, onnx=total_onnx))
    if selection:
        meta.update(selection=str(selection.resolve()), selection_sha256=digest(selection))
    dump(out/"export.json", meta)
    print(meta)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("weights", "out", "dataset"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--side", type=int, choices=(416, 512, 640), default=640)
    p.add_argument("--count", type=int, default=64)
    p.add_argument("--selection", type=Path, help="checkpoint report produced by road3.select")
    p.add_argument("--smoke", action="store_true", help="public COCO checkpoint for host conversion only")
    a = p.parse_args()
    export(a.weights, a.side, a.out, a.dataset, a.count, a.smoke, a.selection)
