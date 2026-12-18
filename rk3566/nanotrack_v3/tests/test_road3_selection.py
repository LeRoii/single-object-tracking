from pathlib import Path
import json
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.checkpoint import finished, verified
from road3.io_utils import digest, dump
from road3.select import LEGACY_ONNX, PROTOCOL, best


def result(person=.65, vehicle=.8, fp=55, correct=42, wrong=4):
    recall = [person, .7, vehicle]
    return dict(recall=recall, priority_recall=recall, macro_recall=sum(recall)/3,
                fp_per100=fp, clicks128=dict(seed_correct=correct, seed_wrong=wrong))


BASELINE = dict(result(person=.5, vehicle=.7), recall=[.5, .4, .7])


@pytest.mark.parametrize("change", [dict(vehicle=.69), dict(fp=61), dict(correct=41), dict(wrong=5)])
def test_no_better_person_score_can_override_gates(change):
    candidate = result(person=.9, **change)
    assert best(BASELINE, {"best.pt": candidate, "last.pt": result()}) == "last.pt"


def test_score_prefers_priority_recall_then_best_on_ties():
    scores = {"best.pt": result(), "epoch5.pt": result()}
    assert best(BASELINE, scores) == "best.pt"
    scores["epoch5.pt"]["priority_recall"][0] = .85
    assert best(BASELINE, scores) == "epoch5.pt"


def completed(tmp_path):
    run, root = tmp_path/"training", tmp_path/"data"
    root.mkdir()
    (run/"weights").mkdir(parents=True)
    for name in ["best.pt", "epoch0.pt", "last.pt"]:
        (run/"weights"/name).write_text(name)
    for split in ("train", "proxy"):
        (root/f"{split}.jsonl").write_text(split)
    dump(root/"report.json", {s: dict(sha256=digest(root/f"{s}.jsonl")) for s in ("train", "proxy")})
    initial = tmp_path/"initial.pt"
    initial.write_bytes(b"original")
    params = dict(epochs=2, data=str(root/"data.yaml"), batch=8)
    dump(run/"inputs.json", dict(params=params, model=str(initial), model_sha256=digest(initial),
                                  data_sha256=digest(root/"report.json")))
    dump(run/"args.yaml", dict(params, model=str(initial), save_dir=str(run)))
    (run/"results.csv").write_text("epoch,time\n1,56\n2,119\n")
    hashes = {str(f.relative_to(run)): digest(f) for f in run.rglob("*") if f.is_file()}
    dump(run/"completed.json", dict(sha256=hashes))
    return run, root


@pytest.mark.parametrize("changed", ["training/args.yaml", "training/weights/epoch0.pt",
                                     "data/report.json", "data/proxy.jsonl", "initial.pt"])
def test_artifact_substitution(tmp_path, changed):
    run, root = completed(tmp_path)
    path = run/"weights/best.pt"
    assert verified(path, root) == digest(path)
    (tmp_path/changed).write_bytes(b"changed")
    with pytest.raises(ValueError, match="changed"):
        verified(path, root)


def test_periodic_checkpoint_requires_matching_selection(tmp_path):
    run, root = completed(tmp_path)
    weights = finished(run, root)
    path = run/"weights/epoch0.pt"
    selection = tmp_path/"selection.json"
    with pytest.raises(ValueError, match="explicit"):
        verified(path, root)
    scores = {name: result() for name in weights}
    scores[path.name] = result(person=.75)
    record = dict(protocol=PROTOCOL, training=digest(run/"completed.json"),
                  dataset=digest(root/"report.json"), index_sha256="i", scores=scores,
                  legacy=dict(model_sha256=LEGACY_ONNX, backend="onnx", split="proxy",
                              input_sha256="i"), selected=path.name, weights=weights,
                  baseline=BASELINE, human_truth=False, promotion=False)
    dump(selection, record)
    assert verified(path, root, selection) == digest(path)
    record["selected"] = "last.pt"
    selection.write_text(json.dumps(record))
    with pytest.raises(ValueError, match="unverified"):
        verified(run/"weights/last.pt", root, selection)
