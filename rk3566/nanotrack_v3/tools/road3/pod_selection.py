"""Direct on-device replay of the exploratory 8n operating point, not a release."""
import argparse
import json
from pathlib import Path

from .clicks import replay
from .evaluate import aligned, paired, truth
from .io_utils import digest, dump
from .metrics import compare, evaluate, proposals
from .pod_calibration import BINARY, INDEX, RUNTIME, chunks, manifests, pixels, read_predictions
from .pod_parity import parse
from .static_fp import CALIBRATION, POINTS, inputs

BALANCED = [.12, .12, .25]
GRID = [POINTS["v3"], [.12, .10, .25], BALANCED, [.12, .15, .25],
        [.12, .18, .25], [.12, .20, .30], POINTS["mixed"]]
LEVELS = [POINTS["v3"], BALANCED, POINTS["mixed"]]


def direct_runs(text):
    start = "BEGIN direct.0\n"
    if text.count(start) != 1:
        raise ValueError("missing or repeated direct pass")
    runs = chunks(start + text.split(start, 1)[1])
    if set(runs) != {f"direct.{i}" for i in range(6)}:
        raise ValueError("expected six distinct batches")
    return runs


def direct_frames(pod, hashes):
    payload = pod/"payload"
    source = payload/"v8"
    chosen = payload/"balanced"
    ids = manifests(payload, "v8")[1]
    meta = json.loads((source/"detector-manifest.json").read_text())
    meta["thresholds"]["candidate"] = BALANCED
    manifest = chosen/"detector-manifest.json"
    if (meta != json.loads(manifest.read_text())
            or digest(chosen/meta["artifact"]["file"]) != ids["model"]
            or digest(chosen/"road3.txt") != ids["labels"]):
        raise ValueError("only candidate floors may change")
    ids.update(manifest=digest(manifest))
    raw = []
    data = (pod/"balanced.log").read_text()
    runs = direct_runs(data)
    for i in range(6):
        expected = dict(ids, binary=BINARY, input=hashes[i], core="0", nms="0.45",
                        candidates="0.12000,0.12000,0.25000")
        frames, info = parse(runs[f"direct.{i}"], expected, count=50, floor=.12)
        if tuple(info[k] for k in ("API", "DRIVER", "OpenCV")) != RUNTIME:
            raise ValueError("incorrect runtime")
        if any(d[1] < BALANCED[d[0]] for frame in frames for d in frame):
            raise ValueError("frame violates selected candidate floor")
        raw += frames
    return raw, ids


def score(samples, floating, levels):
    quant = evaluate(samples, False, levels)
    ref = evaluate(floating, False, levels, full=False)
    return dict(quantized=quant, fp16=ref,
                loss=[x-y for x, y in zip(ref["recall"], quant["recall"])])


def run(pod, review, binary, a):
    records, idx, sha = truth(review, "calibration")
    hashes = pixels(review, pod/"payload")
    diag = json.loads((pod/"diagnostics.json").read_text())
    if (idx != INDEX or sha != CALIBRATION or diag["truth_sha256"] != sha
            or diag["log_sha256"] != digest(pod/"calibration.log")):
        raise ValueError("wrong diagnostics")
    blocks = chunks((pod/"calibration.log").read_text())
    v8, fp = [read_predictions(blocks, k, diag["identity"][k], hashes, records)
              for k in ("v8", "fp8")]
    actual, identity = direct_frames(pod, hashes)
    changed = [item["id"] for item, batch in zip(v8, actual, strict=True)
               if proposals(item["raw"], False, BALANCED) != batch]
    device = [dict(item, raw=batch) for item, batch in zip(records, actual, strict=True)]
    point = score(device, fp, BALANCED)
    point["comparison"] = compare(diag["uniform"]["old"], point["quantized"], point["fp16"])
    click = replay(device, False, BALANCED, [.50]*3, binary)
    if click["mismatches"] or click["clicks"] != 1562:
        raise ValueError("click replay failed")
    observed = [score(v8, fp, q) for q in GRID]
    simulator = {}
    for key, (rec, index, _, _) in inputs(review, a/"unmasked").items():
        sub = "calibration" if key == "calibration" else "unmasked"
        (quant, qmeta), (ref, fmeta) = [
            aligned(rec, index, a/"rknn"/f"yolov8n_refine_r1-640-{t}"/sub, key)
            for t in ("int8", "fp16")]
        paired(qmeta, fmeta)
        if (identity["model"] != qmeta["model_sha256"]
                or diag["identity"]["fp8"]["model"] != fmeta["model_sha256"]):
            raise ValueError("identity changed")
        simulator[key] = dict(int8=qmeta, fp16=fmeta, results=[score(quant, ref, q) for q in LEVELS])
    return dict(scope="exploratory tuning on calibration and repeatability only", promotion=False,
                model=identity, binary=BINARY, runtime=RUNTIME, input=hashes, truth=sha,
                observed=observed, direct=point, click=click, changed=changed,
                simulator=simulator, log=digest(pod/"balanced.log"),
                diagnostics=digest(pod/"diagnostics.json"))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--artifacts", type=Path, required=True)
    p.add_argument("--binary", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    args = p.parse_args()
    a = args.artifacts
    pod = a/"road3-v4/pod"
    report = run(pod, a/"review-metrics-v3/labels-v3", args.binary, a)
    target = pod/"selected.json"
    if args.check_only:
        if json.loads(target.read_text()) != json.loads(json.dumps(report)):
            raise ValueError("changed comparison")
    else:
        dump(target, report)
    print(target, digest(target), "different windows", len(report["changed"]))
