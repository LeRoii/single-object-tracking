from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.disjoint import inspect


def record(i, **fields):
    data = dict(schema_version="17", frame_id=str(i), accepted="1", observation_valid="1",
                reacquired="0", control_valid="1", control_source="OBSERVATION",
                tracking_x="0", tracking_y="0", tracking_width="4", tracking_height="4",
                control_x="5", control_y="0", control_width="4", control_height="4")
    data.update(fields)
    return data


def test_separate_continuous_bad_observations_from_reacquisitions_and_dropped_control():
    trace = [dict(frame=i, truth=[10, 0, 14, 4], state="visible") for i in range(7)]
    log = [record(0), record(1, control_valid="0", control_source="NONE"),
           record(2, tracking_x="7"), record(3, reacquired="1"), record(4, accepted="0"),
           record(5, observation_valid="0"), record(6, tracking_x="10")]
    result = inspect(log, trace)
    assert result["below_045"] == [0, 1, 2, 3]
    first, second = result["disjoint"]
    assert (first["start"], first["end"], first["count"], first["control_valid"]) == (0, 1, 2, 1)
    assert first["mean_control_error_px"] == 5
    assert first["reacquired"] == [] and second["reacquired"] == [3]


def test_do_not_score_nonvisible_ground_truth_or_merge_hidden_states():
    trace = [dict(frame=i, truth=None, state=state) for i, state in
             enumerate(("full_occlusion", "partial_occlusion", "out_of_view"))]
    log = [record(i) for i in range(3)]
    result = inspect(log, trace)
    assert result["disjoint"] == [] and result["below_045"] == []
    assert result["hidden"] == {"full_occlusion": [0], "out_of_view": [2]}
    trace[1]["truth"] = [0, 0, 4, 4]
    with pytest.raises(ValueError, match="visible"):
        inspect(log, trace)


def test_same_frame_neighbors_must_be_visible_and_have_a_measured_box():
    target = [dict(target="a", frame=i, truth=[10, 0, 14, 4], state="visible") for i in range(2)]
    other = [dict(target="b", frame=i, truth=[0, 0, 4, 4], state="visible") for i in range(2)]
    other[1]["state"] = "partial_occlusion"
    res = inspect([record(0), record(1)], target, {"a": target, "b": other})
    assert res["disjoint"][0]["other_visible_iou_ge_half"] == {
        "b": dict(count=1, min_iou=1., mean_iou=1.)}


@pytest.mark.parametrize("fields", [dict(control_valid="0"), dict(observation_valid=""),
                                    dict(schema_version="16"), dict(frame_id="1"),
                                    dict(control_x="nan"), dict(tracking_height="0")])
def test_reject_changed_controls_or_boxes(fields):
    with pytest.raises(ValueError):
        inspect([record(0, **fields)], [dict(frame=0, truth=[10, 0, 14, 4], state="visible")])
