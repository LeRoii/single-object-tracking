from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.vehicle import frame_result, summarize, trajectory
from road3.vehicle_geometry import closest, paired


def observed(i, x=300):
    return dict(frame_id=i, bbox=[x, 300, 40, 40], status="visible",
                estimated=False, observable=True)


def test_holds_last_measured_center_and_separates_estimates():
    truth = [observed(0), observed(1, 350),
             dict(observed(2, 270), estimated=True, estimated_full=True, observable=False,
                  visible_bbox=[295, 305, 15, 20]),
             dict(observed(3), status="full_occlusion", estimated=True, observable=False),
             observed(4, 360), observed(5, 360),
             dict(observed(6), status="out_of_view", observable=False, bbox=None), observed(7)]
    records = list(trajectory("car", truth))
    assert records[0]["roi"] == records[1]["roi"] == [112, 112, 416, 416]
    assert [r["roi"][0] for r in records[2:5]] == [162, 162, 162]
    assert records[2]["partial_center"] == (302.5, 315.)
    assert records[2]["estimate_center"] == (290., 320.)
    assert records[2]["state"] == "partial_occlusion"
    assert records[3]["state"] == "full_occlusion"
    assert records[6]["state"] == "out_of_view"
    raw = [[2, .9, 10, 50, 55, 80], [2, .6, 188, 188, 228, 228]]
    frames = [frame_result(r, [] if i == 4 else raw, False) for i, r in enumerate(records)]
    assert all("best_iou" not in frames[i] for i in (2, 3, 6))
    assert "partial_center_top_px" in frames[2] and "estimate_center_top_px" in frames[3]
    assert "estimate_center_top_px" not in frames[6]
    result = summarize(frames)
    assert result["hits"] == 2 and result["measured"] == 5
    assert result["top_score_hits"] == 0
    assert result["returns"] == [
        dict(visible=4, first_hit=5, delay=1, gap=["full_occlusion", "partial_occlusion"]),
        dict(visible=7, first_hit=None, delay=None, gap=["out_of_view"])]


def test_legacy_vehicle_mapping_and_edge_crop():
    row = next(trajectory("car", [observed(0, 1880)]))
    assert row["roi"][0] == 1504
    det = [[3, .25, 376, 188, 416, 228]]
    assert frame_result(row, det, True)["best_iou"] == 1
    assert frame_result(row, [[2, .249, 376, 188, 416, 228]], False)["best_iou"] == 0
    with pytest.raises(ValueError, match="first frame"):
        list(trajectory("car", [dict(observed(0), estimated=True)]))
    with pytest.raises(ValueError, match="missing"):
        list(trajectory("car", [observed(0), observed(2)]))


def test_geometry_only_uses_common_visible_hits_and_separates_size_and_center():
    track = next(trajectory("car", [observed(0)]))
    bigger = frame_result(track, [[2, .8, 184, 184, 232, 232]], False)
    offset = frame_result(track, [[2, .7, 191, 192, 231, 232]], False)
    missed = frame_result(track, [], False)
    hidden = dict(track, state="full_occlusion", truth=None)
    out = paired([bigger, dict(missed, id="a"), dict(bigger, id="b"), hidden],
                 [offset, dict(offset, id="a"), dict(missed, id="b"), hidden])
    assert out["gained"] == ["a"] and out["lost"] == ["b"]
    assert out["priority"] == out["common"] and out["common"]["n"] == 1
    assert out["under32"]["n"] == 0
    assert out["common"]["legacy"]["area_ratio"] == pytest.approx(1.44)
    assert out["common"]["legacy"]["iou_if_size_exact"] == 1
    assert out["common"]["candidate"]["iou_if_center_exact"] == 1
    assert out["common"]["candidate"]["p95_center_px"] == 5
    with pytest.raises(ValueError, match="unpaired"):
        paired([offset], [hidden])
    with pytest.raises(ValueError, match="visible"):
        closest(dict(track, state="partial_occlusion"))
    with pytest.raises(ValueError, match="inconsistent"):
        closest(dict(bigger, best_iou=1))
