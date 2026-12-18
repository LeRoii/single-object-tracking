"""Compare aligned detector predictions with proxy or human-locked review truth."""
import argparse
import json
import math
from pathlib import Path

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


def paired(candidate, reference):
    """Reject unrelated RKNNs, mismatched model revisions or precision swaps."""
    from verify_detector_manifest import load_and_verify_manifest
    pairs = []
    for entry, quantized in ((candidate, True), (reference, False)):
        if entry["legacy"] or entry["backend"] != "toolkit_in_memory":
            raise ValueError("expected two simulated Road3 bundles")
        model = Path(entry["model"])
        path = model.parent/"detector-manifest.json"
        info = load_and_verify_manifest(path, model_path=model, expected_target="rk3588")
        if (info["profile"] != "road3_v1" or info["conversion"]["quantized"] is not quantized
                or info["artifact"]["sha256"] != entry["model_sha256"]
                or info["input"]["shape"] != [1, entry["side"], entry["side"], 3]):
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


def run(args):
    if args.floating and not args.candidate:
        raise ValueError("a candidate is required for an FP16 comparison")
    if args.operating_point and args.split != "frozen":
        raise ValueError("only use a calibrated operating point on the frozen split")
    records, index, checksum = truth(args.root, args.split)
    base, meta = aligned(records, index, args.legacy, args.split)
    if not meta["legacy"]:
        raise ValueError("baseline must use VisDrone9")
    baseline = summary(base, meta, [.25]*3, [.5]*3)
    report = dict(split=args.split, truth_sha256=checksum, baseline=baseline,
                  human_truth=args.split != "proxy", scope="training_only",
                  protocol="road3_v2", recovery="requires_sequence_evidence")
    if args.candidate:
        new, new_meta = aligned(records, index, args.candidate, args.split)
        if new_meta["legacy"]:
            raise ValueError("expected native three-class candidate")
        floors, confirmation = [.25]*3, [.5]*3
        if args.split == "calibration":
            floors = tune(new, baseline)
            confirmation = tune_confirmation(new, floors, baseline)
        if args.split == "frozen":
            if not args.operating_point:
                raise ValueError("a fixed operating point from calibration is required")
            op = json.loads(args.operating_point.read_text())
            _, _, cal_sha = truth(args.root, "calibration")
            if (op.get("protocol") != "road3_v2" or not op["human_truth"] or
                    op["split"] != "calibration" or op["truth_sha256"] != cal_sha or
                    op["candidate"]["identity"]["model_sha256"] != new_meta["model_sha256"] or
                    op["baseline"]["identity"]["model_sha256"] != meta["model_sha256"]):
                raise ValueError("different calibration run")
            floors, confirmation = op["candidate"]["floors"], op["candidate"]["confirm"]
            report["calibration_report_sha256"] = digest(args.operating_point)
        if (len(floors) != 3 or not all(.001 <= q <= .5 for q in floors)
                or len(confirmation) != 3 or not all(.50 <= q < 1 for q in confirmation)):
            raise ValueError("invalid operating point")
        candidate = summary(new, new_meta, floors, confirmation)
        floating = None
        if args.floating:
            ref, ref_meta = aligned(records, index, args.floating, args.split)
            paired(new_meta, ref_meta)
            floating = summary(ref, ref_meta, floors, confirmation)
            report["floating"] = floating
            report["int8_recall_loss"] = [f-q for f, q in zip(floating["recall"],
                                                                candidate["recall"])]
        report.update(candidate=candidate, delta=compare(baseline, candidate, floating))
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
