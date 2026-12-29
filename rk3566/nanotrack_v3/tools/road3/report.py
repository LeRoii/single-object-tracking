"""Recheck a selected detector and its default-threshold host evidence, offline."""
import argparse
import json
from pathlib import Path
import re

from . import CLASSES, checkpoint, clicks, evaluate, mot, ptq, recrop, review, select, sensitivity, vehicle
from .inference import expected_outputs
from .io_utils import digest, dump, rows
from .stage import stage


def read(path):
    return json.loads(path.read_text())


def require(actual, **expected):
    for k, value in expected.items():
        if k not in actual or actual[k] != value or type(actual[k]) is not type(value):
            raise ValueError(f"mismatched {k} in report")


def parity(data):
    require(data, samples=64, seed=42)
    if not (0 < data["matched"] <= min(data["pt"], data["onnx"])
            and data["matched"] >= .995 * max(data["pt"], data["onnx"])
            and 0 <= data["max_xywh"] <= .1 and 0 <= data["max_score"] <= .001):
        raise ValueError("invalid PyTorch and ONNX parity")


def decoder(path, binary, side, model_hash, samples, matches, **source):
    data = read(path)
    require(data, binary=str(binary), binary_sha256=digest(binary), score=.25, nms=.45,
            side=side, classes=3, samples=samples, matches=matches, model_sha256=model_hash, **source)
    if not (matches and 0 <= data["max_pixels"] <= .01 and 0 <= data["max_score"] <= 1.e-5):
        raise ValueError("invalid C++ decoder comparison")
    return dict(sha256=digest(path), matches=matches, samples=samples)


def selection(root, data, run, weights):
    choice = root/"selection"/(run.name+".json")
    sha = checkpoint.verified(weights, data, choice)
    result = read(choice)
    require(result, index_sha256=digest(root/"unmasked/proxy.jsonl"),
            legacy=read(root/"predictions/legacy-unmasked/predictions.json"))
    return dict(checkpoint=str(weights), checkpoint_sha256=sha,
                selection=str(choice), selection_sha256=digest(choice))


def exported(root, tag, data, audit):
    run_name, size = tag.rsplit("-", 1)
    graph, run = root/"onnx"/tag, root/"runs"/run_name
    result = read(graph/"export.json")
    side = int(size)
    path = Path(result["checkpoint"])
    if path.parent != run/"weights" or tuple((graph/"labels.txt").read_text().splitlines()) != CLASSES:
        raise ValueError("wrong training run or labels")
    require(audit["datasets"], **{data.name: digest(data/"report.json")})
    select.proxy(data, root/"unmasked")
    require(audit, unmasked_sha256=digest(root/"unmasked/proxy.jsonl"))
    require(result, **selection(root, data, run, path), opset=12, input_side=side,
            onnx_sha256=digest(graph/"detector.onnx"), labels_sha256=digest(graph/"labels.txt"),
            smoke_only=False, proxy_sha256=digest(data/"proxy.jsonl"),
            output_shapes={k: list(v) for k, v in expected_outputs(side, 3).items()})
    parity(result["parity"])
    evidence = dict(export_sha256=digest(graph/"export.json"), export=result,
                    dataset_sha256=audit["datasets"][data.name], training_sha256=digest(run/"completed.json"))
    if data.name == "data-v2":
        inputs = read(run/"inputs.json")
        seen = set()
        while inputs["resume"]:
            previous = Path(inputs["resume"]["source"])
            if previous.parent != root/"runs" or previous in seen:
                raise ValueError("wrong resume parent")
            seen.add(previous)
            require(inputs["resume"], inputs_sha256=digest(previous/"inputs.json"))
            inputs = read(previous/"inputs.json")
        base = Path(inputs["model"])
        if base.parents[2] != root/"runs" or not base.parents[1].name.startswith(run_name.split("_")[0]+"_screen"):
            raise ValueError("wrong screening run")
        evidence["initial"] = selection(root, root/"data-v1", base.parents[1], base)
        require(inputs, model_sha256=evidence["initial"]["checkpoint_sha256"])
    return evidence


def conversion_name(tag, precision, retry):
    """Keep interrupted conversions intact and pair only the requested retry."""
    if (type(retry) is not int or retry < 0 or retry > 999
            or retry and (tag == "legacy" or precision not in ("int8", "fp16"))):
        raise ValueError("invalid RKNN conversion retry")
    return tag+"-"+precision+(f"-r{retry}" if retry else "")


def converted(root, data, audit, tag, precision, export, retry):
    name = conversion_name(tag, precision, retry)
    src = root/"rknn"/name
    bundle = stage(src, root/"staged"/name, check_only=True)
    info = read(src/"detector-manifest.json")
    quantized = precision == "int8"
    require(info["conversion"], quantized=quantized)
    require(bundle, labels=export["labels_sha256"])
    path = root/"onnx"/tag/"detector.onnx"
    require(info["provenance"], source_sha256=export["onnx_sha256"],
            source_url=path.as_uri(), source_size_bytes=path.stat().st_size)
    training = info["training"]
    require(training, selection_sha256=export["selection_sha256"])
    checkpoint_path = Path(export["checkpoint"])
    for key, file in (("checkpoint", checkpoint_path), ("config", checkpoint_path.parents[1]/"args.yaml"),
                      ("dataset_audit", data/"report.json")):
        require(training[key], file=file.name, sha256=digest(file), size_bytes=file.stat().st_size)
    if quantized:
        side = export["input_side"]
        manifest = ptq.validate(root/"ptq-v2", side, digest(data/"train.jsonl"))[1]
        require(info["conversion"], ptq=manifest)
        if audit["ptq"]["sides"][str(side)] != manifest:
            raise ValueError("PTQ differs from source audit")
    return dict(staged=bundle, training_commit=training["repository"]["commit"],
                conversion_commit=info["provenance"]["source_commit"])


def proxy_scores(root, tag, precision, plain, retry):
    predictions = root/"predictions"
    name = tag if precision == "onnx" else conversion_name(tag, precision, retry)
    floating = None
    if precision == "onnx":
        candidate = predictions/(tag+("-unmasked" if plain else ""))
        legacy = predictions/("legacy-unmasked" if plain else "legacy-proxy")
        path = predictions/(name+("-plain-v2.json" if plain else "-new-v2.json"))
    else:
        directory = "unmasked" if plain else "simulator"
        candidate = root/"rknn"/name/directory
        legacy = root/"rknn/legacy-rebuilt"/directory
        if precision == "int8":
            floating = root/"rknn"/conversion_name(tag, "fp16", retry)/directory
        path = predictions/(name+("-plain" if plain else "")+"-sim-v2.json")
    dataset = root/("unmasked" if plain else "data-v1")
    args = argparse.Namespace(root=dataset, legacy=legacy, candidate=candidate, floating=floating,
                              split="proxy", operating_point=None)
    report = evaluate.measure(args)
    if read(path) != report:
        raise ValueError(f"changed proxy scores in {path}")
    if precision == "onnx" and plain:
        selected = read(root/"selection"/(tag.rsplit("-", 1)[0]+".json"))
        require(report["baseline"], **selected["baseline"])
    evidence = dict(sha256=digest(path), delta=report["delta"])
    if plain:
        for tool, out in ((clicks, "clicks"), (sensitivity, "sensitivity")):
            args.out = root/out/(name+".json")
            args.binary = root/"host-debug/road3_click_probe"
            args.predictions, args.report, args.role = candidate, path, "candidate"
            tool.run(args, check_only=True)
            evidence[out+"_sha256"] = digest(args.out)
    return evidence, report


def verify(root, tag, precision, dataset="data-v2", retry=0):
    if not re.fullmatch(r"[a-zA-Z0-9_]+-(?:512|640)", tag):
        raise ValueError("expected run name followed by input side")
    if precision not in ("onnx", "fp16", "int8") or (dataset != "data-v2" and precision != "onnx"):
        raise ValueError("unsupported host verification")
    name = conversion_name(tag, precision, retry)
    data = root/dataset
    audit = read(root/"audit-v2.json")
    result = exported(root, tag, data, audit)
    result.update(audit_sha256=digest(root/"audit-v2.json"), scope="host automatic diagnostics only",
                  tag=tag, precision=precision, human_truth=False, board=False, promotion=False)
    export = result["export"]
    side = export["input_side"]
    binary = root/"host-debug/road3_decoder_probe"
    sim = precision != "onnx"
    if sim:
        result.update(converted(root, data, audit, tag, precision, export, retry))
        if retry:
            result["conversion_retry"] = retry
        model = result["staged"]["model"]
        src = root/"rknn"/name
        cars, crops = src/"vehicle", src/"recrop"
        base = root/"rknn/legacy-recrop/recrop"
    else:
        model = export["onnx_sha256"]
        cars, crops, base = root/"vehicles"/tag, root/"recrops"/tag, root/"recrops/legacy"
    dec = result["decoders"] = {}
    dec["onnx"] = decoder(root/"predictions"/(tag+"-cpp.json"), binary, side, export["onnx_sha256"],
                          64, export["parity"]["onnx"], seed=42, proxy_sha256=export["proxy_sha256"],
                          model=str(root/"onnx"/tag/"detector.onnx"), backend="onnx_cpp_host")
    outputs = {}
    for key in ("simulator", "unmasked"):
        evidence, report = proxy_scores(root, tag, precision, key == "unmasked", retry)
        result[key] = evidence
        outputs[key] = report["candidate"]["identity"]
        if precision == "int8":
            fp = root/"rknn"/conversion_name(tag, "fp16", retry)
            require(report["floating"], identity=read(fp/key/"predictions.json"))
    vehicle_report = vehicle.score(root/"vehicle-v1", cars, check_only=True)
    result["vehicle_sha256"] = digest(cars/"report.json")
    outputs["vehicle"] = vehicle_report["identity"]
    click = root/"host-recrop/road3_click_probe"
    original = recrop.score(root/"recrop-v1", base, click, check_only=True)
    current = recrop.score(root/"recrop-v1", crops, click, base/"clicks.json", check_only=True)
    outputs["recrop"] = current["identity"]
    result["recrop_sha256"] = digest(crops/"clicks.json")
    result["recrop_reference"] = original["identity"]
    sizes = dict(simulator=480, unmasked=480, vehicle=2710, recrop=1482)
    if data.name == "data-v2":
        holdout = src/"mot" if sim else root/"mot"/tag
        identity = mot.read_identity(root/"mot-v2")
        require(identity, audit_sha256=result["audit_sha256"])
        mot.score(root/"mot-v2", holdout, check_only=True)
        result["mot_sha256"] = digest(holdout/"report.json")
        outputs["mot"] = read(holdout/"report.json")["identity"]
        sizes["mot"] = identity["samples"]
    for key, count in sizes.items():
        meta = outputs[key]
        backend = "toolkit_in_memory" if sim else "onnx"
        require(meta, backend=backend, model_sha256=model, samples=count, side=side, legacy=False)
        if sim:
            matches = sum(p[1] >= .25 for row in rows(src/key/"raw.jsonl") for p in row["raw"])
            dec[key] = decoder(src/key/"cpp.json", binary, side, model, count, matches,
                               input_sha256=meta["input_sha256"], backend=backend)
    return result


def check_cache(root, tag, precision, retry=0):
    """Check only model, image and prediction identities. Never measure withheld examples."""
    if not re.fullmatch(r"[a-zA-Z0-9_]+-(?:512|640)|legacy", tag):
        raise ValueError("invalid cache name")
    sim, old = precision != "onnx", tag == "legacy"
    if old and precision == "int8":
        raise ValueError("expected the floating VisDrone reference")
    name = conversion_name(tag, precision, retry)
    src = root/"rknn"/("legacy-cache" if old else name)
    if sim and not old:
        identity = stage(src, root/"staged"/src.name, check_only=True)
        model = identity["model"]
        require(read(src/"detector-manifest.json")["conversion"], quantized=precision == "int8")
    elif sim:
        model = digest(src/"host-rebuilt-legacy.rknn")
    elif not old:
        model = digest(root/"onnx"/tag/"detector.onnx")
    else:
        from . import LEGACY_ONNX
        model = LEGACY_ONNX
    audit = read(root/"audit-v2.json")
    dataset = root/"review-v1"
    require(audit, review_selection=digest(dataset/"selection.json"))
    results = dict(model_sha256=model, inputs=audit["review_selection"], precision=precision,
                   tag=tag, scored=False, promotion=False)
    if retry:
        results["conversion_retry"] = retry
    for split in review.COUNTS:
        records, sha = review.inputs(dataset, split)
        directory = src/split if sim else root/"predictions"/(tag+"-"+split)
        if any(digest(dataset/r["image"]) != r["image_sha256"] for r in records):
            raise ValueError("changed review image")
        _, meta = evaluate.aligned(records, sha, directory, split)
        require(meta, model_sha256=model, legacy=old, backend="toolkit_in_memory" if sim else "onnx")
        evaluate.verify_backend(meta)
        results[split] = dict(samples=len(records), input_sha256=sha,
                              metadata_sha256=digest(directory/"predictions.json"),
                              raw_sha256=meta["raw_sha256"])
        if sim:
            cpp = read(directory/"cpp.json")
            require(cpp, model_sha256=model, samples=len(records), input_sha256=sha,
                    classes=9 if old else 3, side=meta["side"], score=.25, nms=.45,
                    binary_sha256=digest(root/"host-debug/road3_decoder_probe"),
                    backend="toolkit_in_memory")
            if not (0 <= cpp["max_pixels"] <= .01 and 0 <= cpp["max_score"] <= 1.e-5):
                raise ValueError("decoder disagreement")
            results[split]["cpp_sha256"] = digest(directory/"cpp.json")
    return results


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--tag", required=True)
    p.add_argument("--precision", choices=("onnx", "fp16", "int8"), required=True)
    p.add_argument("--dataset", choices=("data-v1", "data-v2"), default="data-v2")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    p.add_argument("--retry", type=int, default=0,
                   help="read matching RKNN -rN conversion and paired reference, never fall back")
    p.add_argument("--cache-only", action="store_true",
                   help="only bind blind predictions to their inputs and models, no scoring")
    a = p.parse_args()
    result = (check_cache(a.root.resolve(), a.tag, a.precision, a.retry) if a.cache_only
              else verify(a.root.resolve(), a.tag, a.precision, a.dataset, a.retry))
    if a.check_only:
        if read(a.out) != result:
            raise ValueError("changed host evidence")
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        dump(a.out, result)
    print(a.out, digest(a.out), "unscored" if a.cache_only else result["unmasked"]["delta"]["checks"])
