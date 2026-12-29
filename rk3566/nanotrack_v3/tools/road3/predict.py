"""Generate raw predictions without reading review annotations or using GT to merge."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

from .geometry import associate, fraction, iou, union
from .inference import Onnx
from .io_utils import digest, dump, read_image, rows, write_rows


def legacy(raw, thresholds=(.25, .25, .25)):
    """Fixed VisDrone9 prediction-only mapping. Person, rider and vehicle."""
    people = [p for p in raw if p[0] == 0 and p[1] >= min(thresholds[:2])]
    cycles = [p for p in raw if p[0] in (1, 5, 8) and p[1] >= thresholds[1]]
    cars = [p for p in raw if p[0] in (2, 3, 4, 6, 7) and p[1] >= thresholds[2]]
    result = [[2, *p[1:]] for p in cars]
    members = defaultdict(list)
    for person in people:
        matches = sorted(((associate(person[2:], bike[2:]), i) for i, bike in enumerate(cycles)),
                         reverse=True)
        if (person[1] >= thresholds[1] and matches and matches[0][0] >= .45
                and (len(matches) == 1 or matches[0][0]-matches[1][0] >= .13)):
            members[matches[0][1]].append(person)
        elif person[1] >= thresholds[0] and not any(fraction(person[2:], c[2:]) >= .90 for c in cars):
            result.append(person)
    for i, persons in members.items():
        b, conf = cycles[i][2:], cycles[i][1]
        for p in persons:
            b = union(b, p[2:])
            conf = min(conf, p[1])
        result.append([1, conf, *b])
    # Same-class NMS a second time only after semantic merging of legacy classes.
    picked = []
    for p in sorted(result, key=lambda row: -row[1]):
        if not any(p[0] == q[0] and iou(p[2:], q[2:]) > .45 for q in picked):
            picked.append(p)
    return picked


def predict(root, split, model, out, is_legacy, threads):
    out.mkdir(parents=True, exist_ok=False)
    idx = root/f"{split}.jsonl"
    if split == "proxy":
        wanted = json.loads((root/"report.json").read_text())[split]["sha256"]
        records = rows(idx)
    else:
        from .review import inputs
        records, wanted = inputs(root, split)
    if digest(idx) != wanted:
        raise ValueError("index hash mismatch")
    engine = Onnx(model, 9 if is_legacy else 3, threads)
    outputs = []
    for item in records:
        path = root/item["image"]
        if digest(path) != item["image_sha256"]:
            raise ValueError("image changed")
        outputs.append(dict(id=item["id"], image_sha256=item["image_sha256"],
                            raw=engine.predict(read_image(path))))
    save(out, outputs, split, model, wanted, is_legacy, engine.side, "onnx")


def save(out, outputs, split, model, index, is_legacy, side, backend):
    write_rows(out/"raw.jsonl", outputs)
    report = dict(samples=len(outputs), split=split, input_sha256=index, backend=backend,
                  model=str(model.resolve()), model_sha256=digest(model), legacy=is_legacy,
                  raw_sha256=digest(out/"raw.jsonl"), side=side, score_floor=.001, nms=.45)
    dump(out/"predictions.json", report)
    print(report)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("root", "model", "out"):
        p.add_argument("--"+arg, type=Path, required=True)
    p.add_argument("--split", choices=["proxy", "calibration", "frozen"], required=True)
    p.add_argument("--legacy", action="store_true")
    p.add_argument("--threads", type=int, default=2)
    args = p.parse_args()
    predict(args.root, args.split, args.model, args.out, args.legacy, args.threads)
