from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import static_fp as fp


def test_small_gt_and_predicted_size_are_distinct():
    row = dict(boxes=[[0, 0, 0, 31, 64], [2, 100, 0, 132, 64]], flags=["parked"],
               ignore=[], raw=[[0, .8, 0, 0, 33, 64], [2, .8, 100, 0, 131, 64],
                               [1, .35, 50, 50, 81, 100], [0, .4, 300, 0, 332, 64]])
    m = fp.measure([row], False, fp.POINTS["conservative"], None)
    assert m["under32"] == dict(gt=[1, 0, 0], tp=[1, 0, 0], fp=[0, 1, 0],
                                recall=[1., None, None])
    assert m["priority_recall"][2] == 1.
    assert m["parked_scene"] == dict(images=1, fp=2, rider_fp=1)
    assert m["cycle_proposals"] is None


def test_proxy_vacant_is_a_diagnostic_before_ignore_filtering():
    box = [0, 10, 25, 50]
    row = dict(id="x", boxes=[], ignore=[box], raw=[[1, .34, 0, 8, 25, 50]])
    entries = {"x": dict(isolated=[box], likely_vacant=[box])}
    for point, counted in (("v3", 1), ("conservative", 0)):
        stats = fp.measure([row], False, fp.POINTS[point], entries)
        assert stats["fp"] == [0, 0, 0]
        assert stats["parked_scene"] is None
        for group in ("isolated", "likely_vacant"):
            assert stats["cycle_proposals"][group] == 1
            assert stats["cycle_proposals"][group+"_with_rider"] == counted


def test_identity_and_precision_checks(monkeypatch, tmp_path):
    rows = [dict(id="a", boxes=[[1, 0, 0, 20, 20]], ignore=[],
                 raw=[[1, .29, 0, 0, 20, 20], [1, .18, 60, 60, 80, 80]])]
    calls = []

    def aligned(records, index, path, split):
        assert split == "calibration"
        calls.append(path)
        return rows, dict(side=640, role=path.parent.name)

    monkeypatch.setattr(fp, "aligned", aligned)
    monkeypatch.setattr(fp, "check_pair", lambda b, c: calls.append((b["role"], c["role"])))
    monkeypatch.setattr(fp, "paired", lambda c, r: calls.append((c["role"], r["role"])))
    result = fp.score("calibration", (rows, "index", "sha", None), tmp_path/"old"/"calibration",
                      tmp_path/"quant", tmp_path/"float")
    assert calls[-2:] == [("old", "quant"), ("quant", "float")]
    points = result["points"]
    assert points["conservative"]["int8_vs_v3"]["under32_tp_lost"] == [0, 1, 0]
    assert points["mixed"]["int8_vs_v3"]["under32_fp_saved"] == [0, 1, 0]
    assert points["uniform"]["quantization_loss"] == [0., 0., 0.]
    with pytest.raises(ValueError):
        fp.delta([1, 2], [1])
