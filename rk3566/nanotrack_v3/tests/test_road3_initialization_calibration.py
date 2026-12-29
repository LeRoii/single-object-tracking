from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import initialization_calibration as init
from road3.metrics import evaluate


def test_tradeoff_requires_both_class_and_total_retention():
    a = np.zeros((len(init.GRID),)*3 + (3, 2), dtype=int)
    a[0, 0, 0] = [[100, 9], [100, 6], [100, 3]]
    a[1, 0, 0] = [[95, 7], [100, 6], [100, 3]]
    a[2, 0, 0] = [[94, 0], [100, 6], [100, 3]]
    a[1, 1, 0] = [[95, 1], [95, 1], [100, 3]]
    assert init.fit(a) == [.55, .50, .50]
    a[1, 0, 0, 0, 1] = 9
    assert init.fit(a) == [.50] * 3
    a[0, 0, 0, 1, 0] = 0
    with pytest.raises(ValueError, match="missing baseline"):
        init.fit(a)


def test_keep_all_contenders_and_do_not_use_click_roi_iou_as_a_veto():
    target = [0, 50, 50, 82, 82]
    row = dict(raw=[[0, .80, *target[1:]], [1, .55, *target[1:]]], boxes=[target], ignore=[])
    solitary = dict(row, raw=row["raw"][:1])
    assert init.table([row])[0, 2, 2].sum() == 0
    assert init.table([solitary])[0, 2, 2, 0, 0] == 1
    assert init.table([solitary])[6, 2, 2].sum() == 0


def test_partial_grid_matches_full_decisions():
    row = dict(boxes=[[1, 10, 10, 100, 145], [2, 245, 155, 345, 212]], ignore=[],
               raw=[[0, .55, 5, 5, 99, 138], [1, .72, 252, 152, 345, 212],
                    [2, .64, 235, 154, 295, 189], [1, .50, 8, 8, 90, 147]])
    counts = init.table([row])
    for key in ((0, 0, 0), (0, 3, 3), (0, 6, 4), (2, 8, 1)):
        level = [init.GRID[k] for k in key]
        stats = evaluate([row], False, [.25]*3, level)["clicks_by_target"]
        assert counts[key].tolist() == [
            [v.get("seed_correct", 0), v.get("seed_wrong", 0)] for v in stats]


def test_folds_reject_leakage_and_non_calibration_rows():
    items = [dict(group=g, id=g, image_sha256=g, source_image=g, split="calibration")
             for g in ("a", "b", "c")]
    assert list(init.grouped(items, items)) == ["a", "b", "c"]
    with pytest.raises(ValueError, match="independent"):
        init.grouped(items[:1], items[:1])
    with pytest.raises(ValueError, match="mismatched"):
        init.grouped(items[::-1], items)
    with pytest.raises(ValueError, match="mismatched"):
        init.grouped(items, [dict(r, split="frozen") for r in items])
    with pytest.raises(ValueError, match="leakage"):
        init.grouped(items, [dict(r, source_image="same") for r in items])


def test_reject_probe_mismatch(monkeypatch):
    row = dict(boxes=[[0, 10, 10, 100, 145]], raw=[], ignore=[])
    monkeypatch.setattr(init, "replay", lambda *args: dict(mismatches=[1]))
    with pytest.raises(ValueError, match="disagree"):
        init.score([row], [.25]*3, init.BASE, None, init.table([row]))
