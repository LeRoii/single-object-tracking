"""Check centered-seed adoption against C++ LongTermRuntime on the same candidate batches."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess

from .evaluate import aligned, truth
from .geometry import center, iou
from .io_utils import digest, dump
from .metrics import bucket, click_outcome, proposals


def replay(samples, legacy, floors, confirmation, binary, recrop=False, native_trace=None):
    native_old = legacy and native_trace is not None
    if native_trace is not None and (not recrop or (native_old and (
            tuple(floors) != (.25,)*3 or tuple(confirmation) != (.50,)*3))):
        raise ValueError("native trace requires recrops and unchanged legacy thresholds")
    inputs = [" ".join(map(str, confirmation))]
    expected = []
    for row in samples:
        candidates = ([p for p in row["raw"] if p[1] >= .25] if native_old
                      else proposals(row["raw"], legacy, floors))
        boxes = " ".join(" ".join(map(str, p)) for p in candidates)
        for j, target in enumerate(row["boxes"]):
            if not 1 <= bucket(target[1:]) <= 3:
                continue
            x, y = center(target[1:])
            source = ""
            if recrop:
                source = " ".join(map(str, [*row["frame_size"], *row["roi"][:2]])) + " "
            inputs.append(f"{len(candidates)} {x} {y} {source}{boxes}")
            detail = {}
            outcome = click_outcome(target, candidates, [.50]*9 if native_old else confirmation, detail)
            index = candidates.index(detail["best"]) if "best" in detail else -1
            expected.append((row["id"], j, outcome, index, target, candidates))
    if not expected:
        raise ValueError("no priority click candidates")
    ref = digest(binary)
    mode = "--recrop-legacy" if native_old else "--recrop"
    cmd = [str(binary.resolve())] + ([mode] if recrop else [])
    run = subprocess.run(cmd, input="\n".join(inputs)+"\n",
                         text=True, capture_output=True, timeout=180)
    lines = run.stdout.splitlines()
    if run.returncode != 0 or len(lines) != len(expected) or digest(binary) != ref:
        raise ValueError("incomplete click probe "+run.stderr[-300:])
    reasons, outcomes, mismatches = Counter(), Counter(), []
    for i, ((name, target, outcome, index, box, candidates), line) in enumerate(zip(expected, lines), 1):
        number, accepted, winner, reason = line.split()
        if int(number) != i or accepted not in ("0", "1"):
            raise ValueError("unexpected probe order")
        actual = accepted == "1"
        if actual != (outcome in ("seed_correct", "seed_wrong")) or int(winner) != index:
            mismatches.append(dict(sample=name, target=target, outcome=outcome,
                                   index=index, cpp=line))
        if native_trace is not None:
            chosen = int(winner)
            if not -1 <= chosen < len(candidates) or (actual and chosen < 0):
                raise ValueError("bad chosen box index")
            best = candidates[chosen] if chosen >= 0 else None
            native_trace.append(dict(id=name, target=box[0], adopted=actual, reason=reason,
                                     label=best[0] if best else None,
                                     iou=iou(box[1:], best[2:]) if best else None))
            # Legacy labels are independent of Road3. Never score their IDs as if equivalent.
            if native_old and outcome in ("seed_correct", "seed_wrong"):
                outcome = "adopted"
        outcomes[outcome] += 1
        reasons[reason] += 1
    return dict(samples=len(samples), clicks=len(expected), cpp=dict(reasons),
                python=dict(outcomes), mismatches=mismatches, binary_sha256=ref)


def run(a, check_only=False):
    records, index, checksum = truth(a.root, "proxy")
    samples, meta = aligned(records, index, a.predictions, "proxy")
    report = json.loads(a.report.read_text())
    item = report[a.role]
    if (report["split"] != "proxy" or report["truth_sha256"] != checksum
            or report["protocol"] != "road3_v2" or item["identity"] != meta
            or item["floors"] != [.25]*3 or item["confirm"] != [.50]*3):
        raise ValueError("require matching uncalibrated proxy report")
    results = replay(samples, meta["legacy"], item["floors"], item["confirm"], a.binary)
    if results["python"] != {k: n for k, n in item["clicks128"].items() if k != "detector_miss"}:
        raise ValueError("changed click decisions since evaluation")
    results.update(identity=meta, report_sha256=digest(a.report), role=a.role,
                   scope="128px centered counterfactual, fixed mapped detections, no actual tracking")
    if check_only:
        if json.loads(a.out.read_text()) != results:
            raise ValueError("changed click report")
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        dump(a.out, results)
        print(results["clicks"], results["cpp"], digest(a.out))
    if results["mismatches"]:
        raise ValueError(f"{len(results['mismatches'])} mismatches, inspect {a.out}")
    return results


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "predictions", "report", "binary", "out"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--role", choices=["baseline", "candidate", "floating"], default="candidate")
    run(p.parse_args())
