"""Single-device training with reproducible manifests. No reviewed labels are read."""
import argparse
from contextlib import redirect_stdout, redirect_stderr
from datetime import datetime, timezone
import json
from pathlib import Path
import sys

import yaml

from . import CLASSES
from .io_utils import digest, dump, rows


def verify_data(root):
    report = json.loads((root/"report.json").read_text())
    config = yaml.safe_load((root/"data.yaml").read_text())
    if config != dict(path=str(root), train="images/train", val="images/proxy", names=list(CLASSES)):
        raise ValueError("training must use train and proxy only")
    groups, hashes = {}, set()
    for split in ("train", "proxy"):
        idx = root/f"{split}.jsonl"
        if digest(idx) != report[split]["sha256"]:
            raise ValueError(f"changed index {idx}")
        paths = set()
        for v in rows(idx):
            path = root/"images"/split/(v["id"]+".jpg")
            label = root/"labels"/split/(v["id"]+".txt")
            if (v["split"] != split or groups.setdefault(v["group"], split) != split
                    or path != root/v["image"] or v["image_sha256"] in hashes
                    or digest(path) != v["image_sha256"] or digest(label) != v["label_sha256"]):
                raise ValueError(f"duplicate, modified or leaked data {v['id']}")
            hashes.add(v["image_sha256"])
            paths.add(path)
        if paths != set((root/"images"/split).iterdir()) or len(paths) != report[split]["samples"]:
            raise ValueError(f"unexpected files in {split}")
    return digest(root/"report.json")


def utc():
    return datetime.now(timezone.utc).isoformat()


def train(args, run):
    import torch
    import ultralytics
    from ultralytics import YOLO
    if ultralytics.__version__ != "8.3.228":
        raise ValueError("use pinned ultralytics 8.3.228")
    if not args.model.is_file() or not Path("yolo11n.pt").is_file():
        raise ValueError("provide the checkpoint and run from the local weights directory for AMP check")
    root = args.data.resolve()
    report_hash = verify_data(root)
    params = dict(data=str(root/"data.yaml"), project=str(run.parent), name=run.name,
                  exist_ok=True, seed=42, epochs=args.epochs, imgsz=640, batch=args.batch,
                  nbs=16, amp=True, workers=args.workers, device=args.device, plots=False,
                  optimizer="AdamW", lr0=args.lr, lrf=.05, warmup_epochs=min(2., args.epochs/10),
                  cos_lr=True, weight_decay=.0005, patience=args.patience,
                  close_mosaic=min(15, args.epochs), mosaic=.42, mixup=0., scale=.32,
                  translate=.1, degrees=3., fliplr=.5, hsv_v=.35, hsv_s=.5,
                  save_period=5, deterministic=True, cache=False, verbose=False)
    dump(run/"inputs.json", dict(start=utc(), model=str(args.model.resolve()),
                                model_sha256=digest(args.model), data_sha256=report_hash,
                                ultralytics=ultralytics.__version__, torch=torch.__version__,
                                gpu=torch.cuda.get_device_name(int(args.device)), params=params))
    yolo = YOLO(args.model)

    def report(trainer):
        metrics = {k: round(float(v), 6) for k, v in trainer.metrics.items()}
        print(f"{utc()} epoch={trainer.epoch+1} best={trainer.best_fitness:.5f} "
              f"amp={bool(trainer.amp)} {metrics}", file=sys.__stdout__, flush=True)

    yolo.add_callback("on_model_save", report)
    yolo.train(**params)
    files = {name: digest(run/name) for name in ("weights/best.pt", "weights/last.pt",
                                                   "results.csv", "inputs.json", "args.yaml")}
    dump(run/"completed.json", dict(end=utc(), sha256=files, validation="automatic proxy only"))
    print(files, file=sys.__stdout__, flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for field in ("data", "out", "model"):
        p.add_argument("--"+field, type=Path, required=True)
    p.add_argument("--epochs", type=int, default=30)
    p.add_argument("--lr", type=float, default=.001)
    p.add_argument("--device", default="0")
    p.add_argument("--workers", type=int, default=3)
    p.add_argument("--batch", type=int, choices=(2, 4, 8), default=8)
    p.add_argument("--patience", type=int, default=30)
    args = p.parse_args()
    run = args.out.resolve()
    run.mkdir(parents=True, exist_ok=False)
    with (run/"train.log").open("x", buffering=1) as log, redirect_stdout(log), redirect_stderr(log):
        train(args, run)


if __name__ == "__main__":
    main()
