import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.pod_events import select


def track(states):
    return [dict(frame=i, target="car", state=s, truth=[i, i, i+40, i+50] if s == "visible" else None)
            for i, s in enumerate(states)]


def test_select_previous_visible_and_separate_terminal_absence():
    states = ["visible", "partial_occlusion", "full_occlusion"] + ["visible"]*7
    seq = track(states + ["full_occlusion", "out_of_view"])
    data = select(seq)
    assert [r["frame"] for r in data] == [2, 3, 6, 9, 10, 11]
    assert [r["offset"] for r in data] == [None, 0, 3, 6, None, None]
    assert [r["previous"][0] for r in data] == [0, 0, 5, 8, 9, 9]
    with pytest.raises(ValueError, match="incomplete"):
        select(seq[:8])
    assert select(track(["visible", "partial_occlusion", "visible"])) == []
