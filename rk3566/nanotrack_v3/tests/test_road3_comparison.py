from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from copy import deepcopy

from road3 import comparison


def test_per_call_limit_respects_both_execution_and_per_frame_budgets():
    old = comparison.workload(350, 2700)
    assert comparison.cost_limit(old, old) == pytest.approx(1.10)
    assert comparison.cost_limit(old, comparison.workload(100, 2700)) == pytest.approx(1.10)
    assert comparison.cost_limit(old, comparison.workload(510, 2700)) == pytest.approx(385/510)
    with pytest.raises(ValueError, match="missing asynchronous"):
        comparison.workload(300, 0)


def test_default_seeds_separate_alignment_and_class_and_reject_changed_replay():
    point = dict(confirm=[.50]*3, floors=[.25]*3)
    boxes = dict(samples=10, aligned=4, below_half=2, no_seed=4)
    candidate = dict(candidate=boxes, legacy={}, new_low_iou=["a"], removed_low_iou=[])
    trace = dict(**point, comparison=candidate, probe=dict(clicks=10, mismatches=[],
                 python=dict(seed_correct=3, seed_wrong=3)))
    metrics = dict(samples=10, adopted=6, adopted_low=2, final_aligned=5)
    init = dict(reference=dict(counts={}), scenarios=[dict(**point, counts=metrics)])
    report = comparison.seeds(dict(scenarios=[trace]), init)["scenarios"][0]
    assert report["physical"]["aligned"] == 4
    assert report["semantic"]["seed_correct"] == 3
    assert report["initialization"]["final_aligned"] == 5
    for field, obj in (("confirm", [.6]*3), ("floors", [.3]*3),
                       ("counts", dict(metrics, adopted_low=3))):
        changed = deepcopy(init)
        changed["scenarios"][0][field] = obj
        with pytest.raises(ValueError, match="mismatched"):
            comparison.seeds(dict(scenarios=[trace]), changed)
    trace["probe"]["mismatches"] = ["x"]
    with pytest.raises(ValueError, match="mismatched"):
        comparison.seeds(dict(scenarios=[trace]), init)


def test_wrong_replay_scope_fails_before_reading_frame_rows(tmp_path):
    from road3.io_utils import dump, digest
    manifest = tmp_path/"host-manifest.json"
    dump(manifest, {})
    dump(tmp_path/"report.json", dict(promotion=False, scope=comparison.replay.SCOPE,
                                      manifest_sha256=digest(manifest)))
    with pytest.raises(ValueError, match="scope"):
        comparison.playback(tmp_path, True)
