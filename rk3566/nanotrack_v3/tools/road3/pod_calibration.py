"""Score diagnostic RK3588 log batches on the 300 calibration images only."""
import argparse
import json
from pathlib import Path
import re

from .clicks import replay
from .evaluate import truth, verify_pair
from .initialization_calibration import BASE, fit, grouped, score, table
from .io_utils import digest, dump, read_image
from .metrics import compare, evaluate
from .pod_parity import parse
from .review import inputs, read_index
from .small_fp import SMALL, filter_small
from .static_fp import CALIBRATION, POINTS
from .temporal_calibration import calibration_grid, fit_groups

MODELS = {"v8": "fp8", "tune": "fpt", "n11": "fp11", "q11": "fp11"}
INDEX = "4b72f54728bdd1a82d65592a884cae7158b93eaaebbc69e94c8cfbb7f95ac122"
BINARY = "aba304e24c9d28247687ecbc2fc52810637e5588782632ccef22fb6cdef8423a"
RUNTIME = ("1.6.0 (9a7b5d24c@2023-12-13T17:31:11)", "0.7.2", "4.5.1")


def pixels(review, payload, save=False):
    images, idx = inputs(review, "calibration")
    if idx != INDEX or len(images) != 300:
        raise ValueError("wrong calibration set")
    result = {}
    for i in range(6):
        f = payload/"cal"/f"{i}.bgr"
        with f.open("xb" if save else "rb") as stream:
            for item in images[50*i:50*i+50]:
                path = review/item["image"]
                image = read_image(path)
                if digest(path) != item["image_sha256"] or image.shape != (416, 416, 3):
                    raise ValueError("wrong image")
                if save:
                    stream.write(image.tobytes())
                elif stream.read(416*416*3) != image.tobytes():
                    raise ValueError("wrong device pixels")
            if not save and stream.read(1):
                raise ValueError("extra pixels")
        result[i] = digest(f)
    return result


def manifests(payload, name, save=False):
    folder = payload/name
    original = folder/"detector-manifest.json"
    source = json.loads(original.read_text())
    model, = folder.glob("*.rknn")
    labels, = folder.glob("*.txt")
    if source["artifact"]["sha256"] != digest(model) or source["labels"]["sha256"] != digest(labels):
        raise ValueError("incorrect model or labels")
    manifest = original
    if name != "old":
        if source["conversion"]["quantized"] != (name in MODELS):
            raise ValueError("wrong precision")
        manifest = payload/("cal" if name in MODELS else "refs")/(name+".json")
        source["thresholds"]["candidate"] = [.08]*3
        if save:
            dump(manifest, source)
        elif json.loads(manifest.read_text()) != source:
            raise ValueError("unexpected changes to diagnostic manifest")
    return source, dict(model=digest(model), labels=digest(labels), manifest=digest(manifest))


def chunks(text):
    result = {}
    current = None
    for line in text.splitlines():
        if line.startswith("BEGIN "):
            key = line[6:]
            if current or key in result or not re.fullmatch(r"[a-z0-9]+\.[0-5]", key):
                raise ValueError("invalid chunk")
            current = key
            buf = []
        elif line.startswith("END "):
            if not current or line[4:] != current:
                raise ValueError("unexpected end of chunk")
            result[current] = "\n".join(buf)
            current = None
        elif current:
            buf.append(line)
    if current:
        raise ValueError("truncated chunk")
    return result


def read_predictions(blocks, name, ids, hashes, records, batches=6):
    floor = .25 if name == "old" else .08
    classes = 9 if name == "old" else 3
    predictions = []
    for i in range(batches):
        expected = dict(ids, binary=BINARY, input=hashes[i], core="0", nms="0.45",
                        candidates=",".join([f"{floor:.5f}"]*3))
        raw, info = parse(blocks[f"{name}.{i}"], expected, count=50, floor=floor, classes=classes)
        if tuple(info[k] for k in ("API", "DRIVER", "OpenCV")) != RUNTIME:
            raise ValueError("different environment")
        predictions.extend(raw)
    return [dict(r, raw=pred) for r, pred in zip(records, predictions, strict=True)]


def diagnose(samples, items, binary):
    # Refit on device outputs. Only scores and geometric candidates cross devices.
    groups = grouped(samples, items)
    tables = {k: table(v) for k, v in groups.items()}
    total = sum(tables.values())
    fitted = score(samples, [.25]*3, fit(total), binary, total)
    held = [score(groups[k], [.25]*3, fit(total-v), binary, v) for k, v in tables.items()]
    init = dict(fitted=fitted, held_out={
        k: sum(t["clicks128"].get(k, 0) for t in held) for k in ("seed_correct", "seed_wrong")})
    temporal = fit_groups(calibration_grid(items, samples), [.25]*3)
    return dict(initialization=init, temporal=temporal)


def run(review, pod, binary):
    payload = pod/"payload"
    hashes = pixels(review, payload)
    records, idx, sha = truth(review, "calibration")
    items, _ = read_index(review, "calibration")
    if sha != CALIBRATION or idx != INDEX or digest(payload/"probe") != BINARY:
        raise ValueError("different reviewed truth or probe")
    log = pod/"calibration.log"
    blocks = chunks(log.read_text())
    names = sorted(set(MODELS) | set(MODELS.values()) | {"old"})
    if set(blocks) != {f"{name}.{i}" for name in names for i in range(6)}:
        raise ValueError("missing or unexpected probe runs")
    ids, manifests_by_name, samples = {}, {}, {}
    for name in names:
        manifests_by_name[name], ids[name] = manifests(payload, name)
        samples[name] = read_predictions(blocks, name, ids[name], hashes, records)
    stats = {name: evaluate(data, name == "old", [.25]*3) for name, data in samples.items()}
    control = stats["old"]
    click = {name: replay(data, name == "old", [.25]*3, BASE, binary)
             for name, data in samples.items()}
    if any(entry["mismatches"] or entry["clicks"] != 1562 for entry in click.values()):
        raise ValueError("C++ click replay mismatch")
    output = dict(scope="300 reviewed calibration crops, no frozen or end-to-end inference",
                  promotion=False, runtime=RUNTIME, identity=ids, probe=BINARY, input=hashes,
                  index=idx, truth_sha256=sha, log_sha256=digest(log), uniform=stats, cpp=click,
                  analysis={})
    for name, ref in MODELS.items():
        verify_pair(manifests_by_name[name], manifests_by_name[ref])
        points = {}
        variants = dict(POINTS)
        if ref == "fp11":
            variants["v3"] = [.15, .10, .15]
        if name in ("v8", "tune"):
            variants.update({k: POINTS["v3"] for k in SMALL if k != "v3"})
        for tag, floors in variants.items():
            def grade(model):
                data = samples[model]
                if tag.startswith("small"):
                    data = filter_small(data, SMALL[tag])
                return evaluate(data, False, floors)

            a, b = grade(name), grade(ref)
            if a["clicks128"]["seed_correct"] != stats[name]["clicks128"]["seed_correct"] or (
                    a["clicks128"].get("seed_wrong") != stats[name]["clicks128"].get("seed_wrong")):
                raise ValueError("candidate floor changed seed decisions")
            points[tag] = dict(small_floors=SMALL.get(tag), quantized=a, floating=b, comparison=compare(control, a, b),
                               loss=[x-y for x, y in zip(b["recall"], a["recall"])])
        output["analysis"][name] = dict(points=points, **diagnose(samples[name], items, binary))
    return output


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("review", "pod", "binary"):
        p.add_argument("--"+key, type=Path, required=True)
    p.add_argument("--prepare", action="store_true")
    p.add_argument("--check-only", action="store_true")
    args = p.parse_args()
    if args.prepare:
        for folder in ("cal", "refs"):
            (args.pod/"payload"/folder).mkdir()
        pixels(args.review, args.pod/"payload", True)
        for name in sorted(set(MODELS) | set(MODELS.values())):
            manifests(args.pod/"payload", name, True)
    else:
        target = args.pod/"diagnostics.json"
        report = run(args.review, args.pod, args.binary)
        if args.check_only:
            if json.loads(target.read_text()) != json.loads(json.dumps(report)):
                raise ValueError("different results")
        else:
            dump(target, report)
        print(target, digest(target))
