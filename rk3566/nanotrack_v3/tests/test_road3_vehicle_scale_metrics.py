"""Frame transitions in the seq1 paired scale report."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_scale_metrics as scale


def test_step_changes_require_three_consecutive_valid_centers():
    from types import SimpleNamespace
    rows = [SimpleNamespace(control=p) for p in [(0, 0), (20, 0), (20, 21), None, (0, 0), (15, 0)]]
    r = scale.control_changes(rows, 2, 5)
    assert (r["over15"], r["over20"]) == (1, 1)
    assert r["step_vector_change_px"]["count"] == 1
    assert r["step_vector_change_px"]["maximum"] == 29


def test_size_steps_include_entry_and_never_bridge_invalid_controls():
    a, b = (0, 0, 20, 30), (0, 0, 24, 15)
    boxes = [a, b, None, a, b]
    stats = scale.size_steps(boxes, 1, 4)
    assert stats["count"] == 2 and stats["peak_frame"] == 1
    assert stats["maximum"] == 50
    assert stats["width_max_px"] == 4 and stats["height_max_px"] == 15
    assert scale.size_steps(boxes, 2, 3) == {"count": 0}
    with pytest.raises(ValueError):
        scale.size_steps(boxes, 0, 1)


def test_host_initialization_and_invalid_controls_are_excluded():
    row = dict(frame_id="0", timestamp_ms="0", tracking_phase="TRACKING", accepted="1",
               control_valid="1", control_source="OBSERVATION", state_change_reason="NONE",
               reacquired="0", tracking_x=590, tracking_y=440, tracking_width=78, tracking_height=86)
    invalid = dict(row, frame_id="1", timestamp_ms="33", control_valid="0", control_source="NONE")
    valid = dict(row, frame_id="2", timestamp_ms="66", control_x=100, control_y=200,
                 control_width=80, control_height=70)
    samples, _, boxes = scale.host_rows([row, invalid, valid])
    assert boxes[:2] == [None, None] and samples[2].control == (140, 235)
    with pytest.raises(ValueError, match="frame 1"):
        scale.host_rows([row, valid])
    with pytest.raises(ValueError, match="frame 1"):
        scale.host_rows([row, dict(invalid, control_source="OBSERVATION")])


def test_device_log_changed(tmp_path):
    f = tmp_path/"log"
    f.write_text("wrong input")
    with pytest.raises(ValueError, match="changed"):
        scale.device_boxes(dict(stdout=dict(path=str(f), sha256="0"*64)), [])
