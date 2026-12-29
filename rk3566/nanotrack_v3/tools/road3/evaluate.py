"""Compare aligned detector predictions with proxy or human-locked review truth."""
import argparse
import json
import math
from pathlib import Path

from . import CLASSES, LEGACY_ONNX
from .io_utils import digest, dump, rows
from .metrics import ap_summary, compare, evaluate, tune, tune_confirmation


def truth(root, split):
    if split == "proxy":
        path = root/"proxy.jsonl"
        sha = json.loads((root/"report.json").read_text())["proxy"]["sha256"]
        if digest(path) != sha:
            raise ValueError("changed proxy labels")
        return [dict(v, ignore=v["masks"]) for v in rows(path)], sha, sha
    from .review import locked
    return locked(root, split)


def aligned(records, index, directory, split):
    meta = json.loads((directory/"predictions.json").read_text())
    if meta["split"] != split or meta["input_sha256"] != index:
        raise ValueError("wrong split or image index")
    if meta["score_floor"] != .001 or meta["nms"] != .45 or not isinstance(meta["legacy"], bool):
        raise ValueError("different postprocessing protocol")
    path = directory/"raw.jsonl"
    if digest(path) != meta["raw_sha256"] or digest(meta["model"]) != meta["model_sha256"]:
        raise ValueError("predictions or model changed")
    raw = list(rows(path))
    if len(raw) != len(records) or len(raw) != meta["samples"]:
        raise ValueError("incomplete predictions")
    ans = []
    for item, prediction in zip(records, raw):
        if any(item[k] != prediction[k] for k in ("id", "image_sha256")):
            raise ValueError("prediction/image identity mismatch")
        for det in prediction["raw"]:
            if (len(det) != 6 or not all(math.isfinite(v) for v in det)
                    or type(det[0]) is not int or det[0] not in range(9 if meta["legacy"] else 3)
                    or not 0 <= det[1] <= 1 or not (0 <= det[2] < det[4] <= 416
                                                     and 0 <= det[3] < det[5] <= 416)):
                raise ValueError("invalid detection")
        ans.append(dict(item, raw=prediction["raw"]))
    return ans, meta


def verify_backend(entry):
    """Bind a comparison to the archived graph or a native three-class export."""
    from convert_yolov8_rk3566 import PINNED_TOOLKIT_VERSION
    from verify_detector_manifest import load_and_verify_manifest
    model = Path(entry["model"])
    side = entry["side"]
    if side not in (416, 512, 640) or (entry["legacy"] and side != 640):
        raise ValueError("unexpected network input")
    if entry["backend"] == "onnx":
        if entry["legacy"]:
            if entry["model_sha256"] != LEGACY_ONNX:
                raise ValueError("wrong VisDrone9 graph")
        else:
            labels = model.with_name("labels.txt")
            src = json.loads(model.with_name("export.json").read_text())
            if (src["smoke_only"] is not False or src["onnx_sha256"] != entry["model_sha256"]
                    or src["input_side"] != side or digest(labels) != src["labels_sha256"]
                    or tuple(labels.read_text().splitlines()) != CLASSES):
                raise ValueError("wrong three-class export")
        return
    if entry["backend"] != "toolkit_in_memory":
        raise ValueError("unexpected prediction backend")
    if entry["legacy"]:
        from .benchmark import verify_bundle
        src = json.loads(model.with_name("host-rebuild.json").read_text())
        _, archive = verify_bundle(Path(src["legacy"]), True)
        if (src["source_sha256"] != LEGACY_ONNX or digest(src["source"]) != LEGACY_ONNX
                or src["archived"] != archive or src["toolkit"] != PINNED_TOOLKIT_VERSION
                or src["model_sha256"] != entry["model_sha256"]):
            raise ValueError("wrong VisDrone9 simulator reference")
        return
    info = load_and_verify_manifest(model.with_name("detector-manifest.json"), model_path=model,
                                    expected_target="rk3588")
    if (info["profile"] != "road3_v1" or info["artifact"]["sha256"] != entry["model_sha256"]
            or info["provenance"]["toolkit_version"] != PINNED_TOOLKIT_VERSION
            or info["input"]["shape"] != [1, side, side, 3]):
        raise ValueError("wrong Road3 simulator artifact")
    return info


def check_pair(old, new):
    if not old["legacy"] or new["legacy"] or old["backend"] != new["backend"]:
        raise ValueError("expected legacy and candidate on the same backend")
    verify_backend(old)
    verify_backend(new)


def paired(candidate, reference):
    """Reject unrelated RKNNs, mismatched model revisions or precision swaps."""
    pairs = []
    for entry, quantized in ((candidate, True), (reference, False)):
        if entry["legacy"] or entry["backend"] != "toolkit_in_memory":
            raise ValueError("expected two simulated Road3 bundles")
        info = verify_backend(entry)
        if info["conversion"]["quantized"] is not quantized:
            raise ValueError("expected INT8 candidate and FP16 reference")
        pairs.append(info)
    verify_pair(*pairs)


def verify_pair(candidate, reference):
    for k in ("input", "outputs", "training", "labels", "thresholds"):
        if candidate[k] != reference[k]:
            raise ValueError(f"different FP16 and INT8 {k}")
    for k in ("source_sha256", "toolkit_version"):
        if candidate["provenance"][k] != reference["provenance"][k]:
            raise ValueError(f"different FP16 and INT8 {k}")


def summary(samples, meta, thresholds, confirmation):
    stats = evaluate(samples, meta["legacy"], thresholds, confirmation)
    stats.update(ap_summary(samples, meta["legacy"]))
    stats["identity"] = meta
    return stats


def replay_calibration(root, op):
    """Re-derive all scores and thresholds from locked calibration only."""
    from .dataset import verify_groups
    from .review import read_index
    if (op.get("protocol") != "road3_v2" or op.get("human_truth") is not True
            or op.get("initialization") != "unique_click_no_seed_iou_floor"
            or op.get("split") != "calibration" or "calibration_inputs" not in op):
        raise ValueError("expected a replayable calibration report")
    verify_groups({k: read_index(root, k)[0] for k in ("calibration", "frozen")})
    dirs = op["calibration_inputs"]
    replay = measure(argparse.Namespace(root=root, split="calibration", operating_point=None,
                      legacy=Path(dirs["legacy"]), candidate=Path(dirs["candidate"]),
                      floating=Path(dirs["floating"]) if "floating" in dirs else None))
    if json.dumps(replay, sort_keys=True, allow_nan=False) != json.dumps(op, sort_keys=True):
        raise ValueError("changed calibration report or inputs")
    return replay


def fixed_point(root, path, legacy, candidate, floating):
    """Only consume the result of replaying the same locked calibration."""
    op = replay_calibration(root, json.loads(path.read_text()))
    if ("floating" in op) != (floating is not None):
        raise ValueError("different calibration reference")
    for key, meta in (("baseline", legacy), ("candidate", candidate), ("floating", floating)):
        if meta and any(op[key]["identity"][k] != meta[k] for k in
                        ("model_sha256", "backend", "side", "legacy")):
            raise ValueError("different calibration model")
    return op["candidate"]["floors"], op["candidate"]["confirm"]


def measure(args):
    if args.floating and not args.candidate:
        raise ValueError("a candidate is required for an FP16 comparison")
    if args.operating_point and args.split != "frozen":
        raise ValueError("only use a calibrated operating point on the frozen split")
    records, index, checksum = truth(args.root, args.split)
    base, meta = aligned(records, index, args.legacy, args.split)
    if not meta["legacy"]:
        raise ValueError("baseline must use VisDrone9")
    if not args.candidate:
        verify_backend(meta)
    baseline = summary(base, meta, [.25]*3, [.5]*3)
    report = dict(split=args.split, truth_sha256=checksum, baseline=baseline,
                  human_truth=args.split != "proxy", scope="training_only",
                  protocol="road3_v2", initialization="unique_click_no_seed_iou_floor",
                  recovery="requires_sequence_evidence")
    if args.candidate:
        new, new_meta = aligned(records, index, args.candidate, args.split)
        check_pair(meta, new_meta)
        ref_meta = None
        if args.floating:
            ref, ref_meta = aligned(records, index, args.floating, args.split)
            paired(new_meta, ref_meta)
        floors, confirmation = [.25]*3, [.5]*3
        if args.split == "calibration":
            report["calibration_inputs"] = {k: str(getattr(args, k).resolve())
                                            for k in ("legacy", "candidate", "floating")
                                            if getattr(args, k)}
            floors = tune(new, baseline)
            confirmation = tune_confirmation(new, floors, baseline)
        if args.split == "frozen":
            if not args.operating_point:
                raise ValueError("a fixed operating point from calibration is required")
            floors, confirmation = fixed_point(args.root, args.operating_point,
                                               meta, new_meta, ref_meta)
            report["calibration_report_sha256"] = digest(args.operating_point)
        if (len(floors) != 3 or not all(.001 <= q <= .5 for q in floors)
                or len(confirmation) != 3 or not all(.50 <= q < 1 for q in confirmation)):
            raise ValueError("invalid operating point")
        candidate = summary(new, new_meta, floors, confirmation)
        floating = None
        if args.floating:
            floating = summary(ref, ref_meta, floors, confirmation)
            report["floating"] = floating
            report["int8_recall_loss"] = [f-q for f, q in zip(floating["recall"],
                                                                candidate["recall"])]
        report.update(candidate=candidate, delta=compare(baseline, candidate, floating))
    return report


def run(args):
    report = measure(args)
    dump(args.out, report)
    for role in ("baseline", "candidate", "floating"):
        if role in report:
            print(role, {k: report[role][k] for k in ("gt", "precision", "recall", "priority_recall",
                                                     "fp_per100", "mAP50", "mAP50_95", "clicks128")})
    if "delta" in report:
        print(report["delta"])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--split", choices=("proxy", "calibration", "frozen"), required=True)
    for name in ("root", "legacy", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--candidate", type=Path)
    p.add_argument("--floating", type=Path)
    p.add_argument("--operating-point", type=Path)
    run(p.parse_args())
