"""Rebuild the default host comparison from an immutable Road3 experiment."""
import argparse
from collections import Counter
import csv
from pathlib import Path

from . import native_clicks, replay, report, subgroups, vehicle_geometry
from .io_utils import digest, dump
from .report import read, require


def workload(calls, frames):
    if min(calls, frames) <= 0:
        raise ValueError("missing asynchronous measurements")
    return calls/frames


def cost_limit(old, new):
    """Upper bound on candidate cost per call if the measured rates persist."""
    return min(1.10, 1.10*old/new)


def playback(directory, simulator):
    """Recount requests from already evaluated traces, excluding sync initialization."""
    info = read(directory/"report.json")
    require(info, promotion=False, scope=replay.SIM_SCOPE if simulator else replay.SCOPE,
            manifest_sha256=digest(directory/"host-manifest.json"))
    require(info["identity"], video=replay.VIDEO, camera="off", delay=1,
            initialization="frame zero measured box, automatic class")
    targets = info["targets"]
    if set(targets) != set(replay.TARGETS):
        raise ValueError("unexpected target set")
    counts = Counter()
    frames = 0
    for target, item in targets.items():
        root = directory/target
        path = root/"frames.csv"
        require(item["files"], **{"frames.csv": digest(path)})
        require(item["end"], frames=271, delay=1, camera=0)
        with path.open() as f:
            counts.update(replay.requests(list(csv.DictReader(f)), item["end"]))
        frames += item["end"]["frames"]-1
    require(info, summary=replay.overview(targets))
    return info, dict(**info["summary"], requests=dict(counts), async_calls=sum(counts.values()),
                      rate=workload(sum(counts.values()), frames), non_init_frames=frames,
                      report_sha256=digest(directory/"report.json"))


def paired_playback(root, tag, name, evidence):
    sim = "staged" in evidence
    old, new = ((root/"rknn/legacy-loop/loop", root/"rknn"/name/"loop") if sim else
                (root/"closed-loop/auto-seed-legacy-d1", root/"closed-loop"/f"auto-seed-{tag}-d1"))
    legacy, before = playback(old, sim)
    candidate, after = playback(new, sim)
    require(candidate, onnx_sha256=evidence["export"]["onnx_sha256"],
            differences=replay.compare(legacy, candidate), baseline_sha256=before["report_sha256"])
    if sim:
        require(candidate, simulated_rknn_sha256=evidence["staged"]["model"])
        require(evidence["staged"], **candidate["reference"])
    return dict(baseline=before, candidate=after,
                conditional_max_cost_ratio=cost_limit(before["rate"], after["rate"]))


def seeds(native, init):
    result = []
    for choice, state in zip(native["scenarios"], init["scenarios"], strict=True):
        require(state, floors=choice["floors"], confirm=choice["confirm"])
        pair = choice["comparison"]
        check = pair["candidate"]
        counts = state["counts"]
        require(choice["probe"], mismatches=[], clicks=check["samples"])
        require(counts, samples=check["samples"], adopted_low=check["below_half"],
                adopted=check["aligned"]+check["below_half"])
        result.append(dict(floors=choice["floors"], confirm=choice["confirm"], physical=check,
                           new_low=len(pair["new_low_iou"]), removed_low=len(pair["removed_low_iou"]),
                           semantic=choice["probe"]["python"], initialization=counts))
    if not result or result[0]["floors"] != [.25]*3 or result[0]["confirm"] != [.50]*3:
        raise ValueError("missing default working point")
    return dict(reference=native["scenarios"][0]["comparison"]["legacy"],
                initial_reference=init["reference"]["counts"], scenarios=result)


def compare(root, tag, precision, retry=0):
    evidence = report.verify(root, tag, precision, retry=retry)
    cache = report.check_cache(root, tag, precision, retry)
    key = report.conversion_name(tag, precision, retry)
    sim = precision != "onnx"
    name = key if sim else tag
    model = evidence["staged"]["model"] if sim else evidence["export"]["onnx_sha256"]
    require(cache, model_sha256=model, scored=False)
    files = {}

    def collect(path, expected):
        if read(path) != expected:
            raise ValueError(f"changed evidence {path}")
        files[str(path.relative_to(root))] = digest(path)

    collect(root/"verified"/(key+".json"), evidence)
    collect(root/"verified"/(key+"-cache.json"), cache)
    ck = root/"rknn"/name
    pred = root/"predictions"/(name+("-plain-sim-v2.json" if sim else "-plain-v2.json"))
    require(evidence["unmasked"], sha256=digest(pred))
    scores = read(pred)
    require(scores, human_truth=False, split="proxy")
    diagnostics = {}
    for folder in ("native-clicks", "initialization", "subgroups", "vehicle-geometry"):
        out = root/folder/(name+".json")
        kwargs = dict(out=out, check_only=True)
        if folder == "native-clicks":
            native_clicks.run(argparse.Namespace(**kwargs, root=root/"recrop-v1", initialization=False,
                binary=root/"host-class-clicks/road3_click_probe",
                legacy=root/("rknn/legacy-recrop/recrop" if sim else "recrops/legacy"),
                candidate=ck/"recrop" if sim else root/"recrops"/tag))
        elif folder == "initialization":
            collect(out, native_clicks.initialization_report(diagnostics["native-clicks"], root/"recrop-v1"))
        elif folder == "subgroups":
            subgroups.score(root, root/"proxy-subgroups.json",
                            root/("rknn/legacy-rebuilt/unmasked" if sim else "predictions/legacy-unmasked"),
                            ck/"unmasked" if sim else root/"predictions"/(tag+"-unmasked"), **kwargs)
        else:
            vehicle_geometry.run(argparse.Namespace(**kwargs, root=root/"vehicle-v1",
                legacy=root/("rknn/legacy-vehicles/vehicle" if sim else "vehicles/legacy"),
                candidate=ck/"vehicle" if sim else root/"vehicles"/tag))
        diagnostics[folder] = read(out)
        files[str(out.relative_to(root))] = digest(out)
        if folder != "vehicle-geometry":
            require(diagnostics[folder]["candidate"], model_sha256=model)
    fleet = read((ck/"vehicle" if sim else root/"vehicles"/tag)/"report.json")
    tracks = read((ck/"mot" if sim else root/"mot"/tag)/"report.json")
    geometry = diagnostics["vehicle-geometry"]
    require(geometry, candidate_sha256=evidence["vehicle_sha256"])
    return dict(tag=tag, precision=precision, model_sha256=model, files=files,
                scope="host diagnostics only", human_truth=False, promotion=False, board=False,
                unmasked=scores, clicks=seeds(diagnostics["native-clicks"], diagnostics["initialization"]),
                groups=diagnostics["subgroups"]["current"]["groups"],
                cycles=diagnostics["subgroups"]["current"]["cycles"], mot=tracks["by_class"],
                vehicle={k: fleet[k] for k in ("hits", "measured", "mean_best_iou", "top_score_hits")},
                common_hits=geometry["common"], loop=paired_playback(root, tag, name, evidence))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True)
    p.add_argument("--tag", required=True)
    p.add_argument("--precision", choices=("onnx", "fp16", "int8"), required=True)
    p.add_argument("--retry", type=int, default=0)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    a = p.parse_args()
    row = compare(a.root.resolve(), a.tag, a.precision, a.retry)
    if a.check_only:
        if read(a.out) != row:
            raise ValueError("changed comparison")
    else:
        a.out.parent.mkdir(exist_ok=True, parents=True)
        dump(a.out, row)
    print(a.out, digest(a.out), row["loop"]["candidate"]["async_calls"])
