"""Single-device training with reproducible manifests. No reviewed labels are read."""
import argparse
from contextlib import redirect_stdout, redirect_stderr
import csv
from datetime import datetime, timezone
import json
from pathlib import Path
import shutil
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


def check_epochs(csv_path, expected):
    with csv_path.open(newline="") as stream:
        epochs = [int(row["epoch"]) for row in csv.DictReader(stream)]
    if epochs != list(range(1, expected+1)) or not epochs:
        raise ValueError("missing, duplicate or unexpected training epoch")


def prepare_resume(run, checkpoint, state, params, data_sha):
    source = checkpoint.parents[1]
    if ((source/"completed.json").exists() or checkpoint != source/"weights/last.pt"
            or state["version"] != "8.3.228" or state["ema"] is None
            or not (state.get("optimizer") or {}).get("state")):
        raise ValueError("require an interrupted run's resumable last.pt")
    old = json.loads((source/"inputs.json").read_text())
    saved = state["train_args"]
    epoch = state["epoch"]+1
    if (old["data_sha256"] != data_sha or saved["model"] != old["model"]
            or digest(old["model"]) != old["model_sha256"]
            or saved["save_dir"] != str(source) or not 0 < epoch < params["epochs"]
            or state["train_results"]["epoch"] != list(range(1, epoch+1))
            or any(saved[k] != v for k, v in old["params"].items())
            or any(saved[k] != v for k, v in params.items() if k not in ("name", "project"))):
        raise ValueError("resume arguments, source model, epoch or dataset changed")
    check_epochs(source/"results.csv", epoch)
    (run/"weights").mkdir()
    copies = [source/"results.csv", source/"weights/best.pt", *sorted((source/"weights").glob("epoch*.pt"))]
    for path in copies:
        shutil.copyfile(path, run/path.relative_to(source))
    return dict(source=str(source), epoch=epoch, inputs_sha256=digest(source/"inputs.json"),
                inherited={str(p.relative_to(source)): digest(p) for p in copies})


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
    yolo = YOLO(args.model)
    if args.warmup_bias_lr is not None:
        params["warmup_bias_lr"] = args.warmup_bias_lr
    resume = None
    if args.resume:
        from ultralytics.models.yolo.detect import DetectionTrainer
        resume = prepare_resume(run, args.model.resolve(), yolo.ckpt, params, report_hash)

        class ContinueInNewDirectory(DetectionTrainer):
            def check_resume(self, overrides):
                super().check_resume(overrides)
                if not self.resume or self.args.resume != str(args.model.resolve()):
                    raise ValueError("wrong resume checkpoint")
                self.args.project, self.args.name = str(run.parent), run.name
                self.args.save_dir = str(run)

    dump(run/"inputs.json", dict(start=utc(), model=str(args.model.resolve()), resume=resume,
                                model_sha256=digest(args.model), data_sha256=report_hash,
                                ultralytics=ultralytics.__version__, torch=torch.__version__,
                                gpu=torch.cuda.get_device_name(int(args.device)), params=params))

    def report(trainer):
        metrics = {k: round(float(v), 6) for k, v in trainer.metrics.items()}
        print(f"{utc()} epoch={trainer.epoch+1} best={trainer.best_fitness:.5f} "
              f"amp={bool(trainer.amp)} {metrics}", file=sys.__stdout__, flush=True)

    yolo.add_callback("on_model_save", report)
    if args.resume:
        yolo.train(trainer=ContinueInNewDirectory, resume=True, **params)
    else:
        yolo.train(**params)
    check_epochs(run/"results.csv", args.epochs)
    files = {name: digest(run/name) for name in ("weights/best.pt", "weights/last.pt",
                                                 "results.csv", "inputs.json", "args.yaml")}
    files.update({str(p.relative_to(run)): digest(p) for p in sorted((run/"weights").glob("epoch*.pt"))})
    dump(run/"completed.json", dict(end=utc(), sha256=files, validation="automatic proxy only"))
    print(files, file=sys.__stdout__, flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for field in ("data", "out", "model"):
        p.add_argument("--"+field, type=Path, required=True)
    p.add_argument("--epochs", type=int, default=30)
    p.add_argument("--lr", type=float, default=.001)
    p.add_argument("--warmup-bias-lr", type=float,
                   help="use a small bias LR on a trained head instead of a fresh-head warmup")
    p.add_argument("--device", default="0")
    p.add_argument("--workers", type=int, default=3)
    p.add_argument("--batch", type=int, choices=(2, 4, 8), default=8)
    p.add_argument("--patience", type=int, default=30)
    p.add_argument("--resume", action="store_true",
                   help="resume --model <interrupted>/weights/last.pt under a new --out")
    args = p.parse_args()
    args.model = args.model.resolve()
    run = args.out.resolve()
    run.mkdir(parents=True, exist_ok=False)
    with (run/"train.log").open("x", buffering=1) as log, redirect_stdout(log), redirect_stderr(log):
        train(args, run)


if __name__ == "__main__":
    main()
