"""Host-only YOLO11n quantization experiment. Never load frozen labels or predictions."""
import argparse
from collections import Counter
from importlib.metadata import version
import json
import os
from pathlib import Path
import random
import shutil

import cv2

from . import CLASSES, evaluate, metrics, ptq, select
from .geometry import short
from .inference import preprocess
from .io_utils import digest, dump, read_image, rows, write_rows
from .review import read_index

TAG = "yolo11n_refine-640"
TRAIN = "2211c0fddffc5f36b6d9f7f3a835a51be0ee97b8f394456a8e59abf4d03a86e5"
FP16 = "1110530d3c1f78a5f20f37752367a33b2285b2293b6c22add6af08df89b828f7"
INT8 = "e699ca1cdfb83e355a98d6820f357f6ffe5ae9c43ab59a0783cf0e6f72b5c17b"
GRAPH = "b4d166fb48cd933f597843cc82c58c61b8f306752c9f4145d46b00edb9bc7b17"
TRUTH = "bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818"
PROXY = "388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab"
REPORT = "135f4e5cbbf9c399b5bfca2ddf398c9e49009bdede0bc0389712d9762bca9993"


def inputs(a):
    from .dataset import verify_groups
    dataset = a/"data-v2"
    if digest(dataset/"train.jsonl") != TRAIN:
        raise ValueError("changed training index")
    train = list(rows(dataset/"train.jsonl"))
    review = a/"review-metrics-v3/labels-v3"
    original = select.proxy(dataset, a/"unmasked")
    labeled = evaluate.truth(review, "calibration")
    if (original[1] != PROXY or labeled[2] != TRUTH or
            any(digest(a/"unmasked"/r["image"]) != r["image_sha256"] for r in original[0])):
        raise ValueError("wrong unmasked proxy or reviewed calibration")
    index = read_index(review, "calibration")[0]
    verify_groups(dict(train=train, proxy=original[0], calibration=index))
    return train, original, labeled


def small(row):
    return sum(b[0] == 0 and short(b[1:]) < 32 for b in row["boxes"])


def mix(train, old, count=200):
    """Replace a deterministic random fifth with dense crops from new source frames."""
    excluded = {r["source_image"] for r in old}
    pool = [r for r in train if r["split"] == "train" and r["shape"] == [416, 416]
            and r["augmentation"] == "identity" and 12 < r["brightness"] < 245
            and r["source_image"] not in excluded and small(r) >= 3]
    rng = random.Random(42)
    rng.shuffle(pool)
    groups = Counter()
    picked = []
    for r in pool:
        if groups[r["group"]] >= 6 or r["source_image"] in excluded:
            continue
        picked.append(r)
        groups[r["group"]] += 1
        excluded.add(r["source_image"])
        if len(picked) == count:
            break
    if len(picked) != count:
        raise ValueError("not enough distinct dense sources")
    mixed = list(old)
    for i, r in zip(rng.sample(range(len(old)), count), picked, strict=True):
        mixed[i] = r
    return mixed


def prepare(a, out):
    cv2.setNumThreads(1)
    train = inputs(a)[0]
    base = a/"ptq-v2"
    _, ref = ptq.validate(base, 640, TRAIN)
    manifest = json.loads((a/"rknn"/(TAG+"-int8")/"detector-manifest.json").read_text())
    if ref != manifest["conversion"]["ptq"] or manifest["artifact"]["sha256"] != INT8:
        raise ValueError("wrong PTQ baseline")
    original = {x["id"]: x for x in rows(base/"samples.jsonl")}
    lookup = {x["id"]: x for x in train}
    old = [lookup[key] for key in original]
    mixed = mix(train, old)
    out = out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    (out/"640").mkdir()
    records = []
    paths = []
    for r in mixed:
        name = r["id"]
        file = out/"640"/(name+".png")
        if name in original:
            shutil.copyfile(base/"640"/file.name, file)
            if digest(file) != original[name]["640"]:
                raise ValueError("changed original PTQ")
            brightness = original[name]["brightness"]
        else:
            x, y, u, v = r["roi"]
            crop = read_image(r["source_image"])[y:v, x:u]
            if crop.shape != (416, 416, 3):
                raise ValueError("bad crop")
            rgb, _ = preprocess(crop, 640)
            if not cv2.imwrite(str(file), rgb[:, :, ::-1], [cv2.IMWRITE_PNG_COMPRESSION, 1]):
                raise OSError(file)
            brightness = int(crop.mean())
        records.append(dict(id=name, group=r["group"], split="train", brightness=brightness,
                            dense_added=name not in original, **{"640": digest(file)}))
        paths.append(str(file))
    write_rows(out/"samples.jsonl", records)
    (out/"640.txt").write_text("\n".join(paths)+"\n")
    dump(out/"calibration.json", dict(count=len(records), train_sha256=TRAIN, source="train",
         samples_sha256=digest(out/"samples.jsonl"), lists={"640": digest(out/"640.txt")},
         small_before=sum(map(small, old)), small_after=sum(map(small, mixed)),
         new_groups=len({r["group"] for r in records if r["dense_added"]}),
         added=sum(r["dense_added"] for r in records)))
    print(ptq.validate(out, 640, TRAIN))


def verify_dense(a, root):
    """Recheck membership and all resized pixels against the original training frames."""
    import numpy as np
    cv2.setNumThreads(1)
    folder = root/"ptq"
    _, stats = ptq.validate(folder, 640, TRAIN)
    train = inputs(a)[0]
    original = [r for _, r in ptq.stratify(train)]
    selected = mix(train, original)
    for item, row, old in zip(rows(folder/"samples.jsonl"), selected, original, strict=True):
        if (any(item[k] != row[k] for k in ("id", "split", "group"))
                or item["dense_added"] != (row["id"] != old["id"])):
            raise ValueError("changed dense membership")
        x, y, u, v = row["roi"]
        patch = read_image(row["source_image"])[y:v, x:u]
        rgb = read_image(folder/"640"/(row["id"]+".png"))[:, :, ::-1]
        if (patch.shape != (416, 416, 3) or int(patch.mean()) != item["brightness"]
                or not np.array_equal(rgb, preprocess(patch, 640)[0])):
            raise ValueError("changed dense pixels")
    print("verified 1000 training windows", stats)


def build(a, root, commit):
    """Limit in-memory simulation to calibration and untouched proxy pixels."""
    from rknn.api import RKNN
    from . import convert
    from .checkpoint import verified
    from .convert import check
    cv2.setNumThreads(1)
    src = a/"onnx"/TAG
    meta = json.loads((src/"export.json").read_text())
    graph, labels = src/"detector.onnx", src/"labels.txt"
    dataset = a/"data-v2"
    checkpoint, selection = Path(meta["checkpoint"]), Path(meta["selection"])
    probe = a/"host-reviewed-no-iou/road3_decoder_probe"
    if (version("rknn-toolkit2") != convert.PINNED_TOOLKIT_VERSION
            or digest(graph) != GRAPH or meta["onnx_sha256"] != GRAPH
            or digest(labels) != meta["labels_sha256"] or tuple(labels.read_text().splitlines()) != CLASSES
            or digest(selection) != meta["selection_sha256"]
            or verified(checkpoint, dataset, selection) != meta["checkpoint_sha256"]):
        raise ValueError("model or training identity changed")
    listing, stats = ptq.validate(root/"ptq", 640, TRAIN)
    out = root/"candidate"
    out.mkdir(exist_ok=False)
    model = out/"detector-rk3588-int8.rknn"
    os.chdir(out)
    rk = RKNN(verbose=False)
    try:
        check(rk.config(mean_values=[[0., 0., 0.]], std_values=[[255., 255., 255.]],
                        quantized_dtype="w8a8", quantized_method="channel",
                        quant_img_RGB2BGR=False, target_platform="rk3588"), "config")
        check(rk.load_onnx(model=str(graph)), "load")
        check(rk.build(do_quantization=True, dataset=str(listing)), "build")
        check(rk.export_rknn(str(model)), "export")
        args = argparse.Namespace(source_commit=commit,
                                  training_commit="6a6bc752dc78af818d322af64676d1142a027ad3")
        convert.bundle(args, model, graph, labels, 640, checkpoint, dataset/"report.json", stats,
                       meta["selection_sha256"])
        check(rk.init_runtime(), "simulator")
        convert.simulate(rk, a/"review-metrics-v3/labels-v3", out/"calibration", 640, 300,
                         model, 3, probe, "calibration")
        convert.simulate(rk, a/"unmasked", out/"unmasked", 640, 480, model, 3, probe)
    finally:
        rk.release()


def pairing(left, right, floors):
    """One-to-one class matches are prefix-stable within a class by decreasing score."""
    from .quantization import matches
    labels = ("all", "under16", "16_31", "32_160", "over160")
    totals = {label: {band: Counter() for band in labels} for label in CLASSES}
    for f, q in zip(left, right, strict=True):
        if any(f[k] != q[k] for k in ("id", "image_sha256", "boxes", "ignore")):
            raise ValueError("unpaired images")
        a, b = matches(f), matches(q)
        for i, target in enumerate(f["boxes"]):
            c = target[0]
            before, after = a.get(i), b.get(i)
            good = before is not None and before[1] >= floors[c]
            kept = after is not None and after[1] >= floors[c]
            state = ("both" if kept else "lost") if good else ("gained" if kept else "neither")
            side = short(target[1:])
            band = ("under16" if side < 16 else "16_31" if side < 32
                    else "32_160" if side <= 160 else "over160")
            for name in ("all", band):
                counts = totals[CLASSES[c]][name]
                counts["gt"] += 1
                counts[state] += 1
                if good and not kept and after is not None:
                    counts["cross_down"] += 1
                if kept and not good and before is not None:
                    counts["cross_up"] += 1
    return totals


def profile(records, floors):
    scores = metrics.evaluate(records, False, floors)
    fields = ("gt", "tp", "fp", "recall", "priority_recall", "precision",
              "macro_recall", "fp_per100", "clicks128")
    return {k: scores[k] for k in fields}


def compare(left, right, floors):
    ref, quant = [profile(v, floors) for v in (left, right)]
    paired = pairing(left, right, floors)
    for i, c in enumerate(CLASSES):
        events = paired[c]["all"]
        if (events["gt"] != ref["gt"][i] or events["both"]+events["lost"] != ref["tp"][i]
                or events["both"]+events["gained"] != quant["tp"][i]):
            raise ValueError("paired matches inconsistent with detector metrics")
    return dict(floors=floors, fp16=ref, int8=quant, paired=paired,
                recall_loss=[a-b for a, b in zip(ref["recall"], quant["recall"])])


def report(a, root, candidate):
    from .report import decoder
    _, original, labeled = inputs(a)
    registered = a/"review-metrics-v3"/(TAG+"-int8")/"calibration.json"
    if digest(registered) != REPORT:
        raise ValueError("changed calibration report")
    calibration = json.loads(registered.read_text())
    if calibration["truth_sha256"] != TRUTH:
        raise ValueError("changed calibration labels")
    floors = calibration["candidate"]["floors"]
    reference = a/"rknn"/(TAG+"-fp16")
    path = root/"candidate" if candidate else a/"rknn"/(TAG+"-int8")
    quant_id = digest(path/"detector-rk3588-int8.rknn") if candidate else INT8
    ptq_root = root/"ptq" if candidate else a/"ptq-v2"
    _, ptq_id = ptq.validate(ptq_root, 640, TRAIN)
    result = dict(scope="calibration and automatic unmasked proxy only",
                  promotion=False, board_verified=False, calibration_sha256=REPORT,
                  graph_sha256=GRAPH, ptq=ptq_id, fp16_sha256=FP16, int8_sha256=quant_id)
    for split, (records, index) in (("calibration", labeled[:2]), ("proxy", original)):
        part = "calibration" if split == "calibration" else "unmasked"
        samples, bundles = [], []
        for folder, model in ((reference, FP16), (path, quant_id)):
            data, meta = evaluate.aligned(records, index, folder/part, split)
            if meta["model_sha256"] != model or Path(meta["model"]).parent != folder:
                raise ValueError("wrong prediction bundle")
            manifest = evaluate.verify_backend(meta)
            if (not manifest or manifest["provenance"]["source_sha256"] != GRAPH
                    or (folder == path and manifest["conversion"]["ptq"] != ptq_id)):
                raise ValueError("wrong graph or calibration set")
            cpp = folder/part/"cpp.json"
            probe = a/("host-reviewed-no-iou" if candidate and folder == path else "host-debug")
            checked = decoder(cpp, probe/"road3_decoder_probe", 640, model, len(data),
                              sum(p[1] >= .25 for row in data for p in row["raw"]),
                              backend="toolkit_in_memory", input_sha256=index)
            samples.append(data)
            bundles.append(dict(identity=meta, decoder=checked))
        evaluate.paired(bundles[1]["identity"], bundles[0]["identity"])
        op = compare(*samples, floors)
        if split == "calibration" and not candidate:
            for role, key in (("floating", "fp16"), ("candidate", "int8")):
                if any(calibration[role][k] != v for k, v in op[key].items()):
                    raise ValueError("changed registered metric")
        result[part] = dict(samples=len(records), predictions=bundles, registered=op,
                            fixed=compare(*samples, [.25]*3))
    return result


def diagnostics(a, root):
    """Direct INT8 changes, concentration across parent groups, and threshold-free AP."""
    train, _, (records, index, _) = inputs(a)
    original = [r for _, r in ptq.stratify(train)]
    distribution = []
    for cohort in (original, mix(train, original)):
        distribution.append(dict(background=sum(not r["boxes"] for r in cohort),
                                 dark=sum(r["brightness"] < 70 for r in cohort),
                                 small=sum(map(small, cohort))))
    groups = [r["group"] for r in read_index(a/"review-metrics-v3/labels-v3", "calibration")[0]]
    folders = (a/"rknn"/(TAG+"-fp16"), a/"rknn"/(TAG+"-int8"), root/"candidate")
    items = [evaluate.aligned(records, index, folder/"calibration", "calibration")
             for folder in folders]
    fp16, before, after = [v[0] for v in items]
    evidence = []
    for name, item in zip(("original", "dense"), items[1:], strict=True):
        saved = json.loads((root/(name+".json")).read_text())
        reference, candidate = saved["calibration"]["predictions"]
        if (reference["identity"] != items[0][1] or candidate["identity"] != item[1]
                or saved["calibration_sha256"] != REPORT):
            raise ValueError("predictions disagree with quantization report")
        evidence.append(digest(root/(name+".json")))
    floors = [.15, .10, .15]
    changes = {}
    for group in sorted(set(groups)):
        old, new = [profile([r for r, g in zip(data, groups, strict=True) if g == group], floors)
                    for data in (before, after)]
        changes[group] = dict(delta_person_tp=new["tp"][0]-old["tp"][0],
                              delta_fp=sum(new["fp"])-sum(old["fp"]))
    return dict(report_sha256=evidence, ptq_distribution=distribution, floors=floors,
                ap={name: metrics.ap_summary(data, False)
                    for name, data in zip(("fp16", "original", "dense"), (fp16, before, after))},
                changes=changes, paired=pairing(before, after, floors))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--variant", choices=("original", "dense", "diagnostics"), required=True)
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    folder = args.out.resolve()
    source = args.artifacts.resolve()
    scores = (diagnostics(source, folder) if args.variant == "diagnostics"
              else report(source, folder, args.variant == "dense"))
    dst = folder/(args.variant+".json")
    if args.check_only:
        if json.loads(dst.read_text()) != scores:
            raise ValueError("changed quantization report")
    else:
        dump(dst, scores)
    print(dst, digest(dst))
