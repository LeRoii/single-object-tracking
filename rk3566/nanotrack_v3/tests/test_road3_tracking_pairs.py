from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import tracking_pairs as pairs


def test_paired_geometry_excludes_nonshared_accepts():
    def row(ok, match, area):
        return dict(accepted=ok, matched=match, area_ratio=area, iou=.8 if match else .1, center_px=2.)

    before = {("a", 1): row(True, True, 1.), ("a", 2): row(True, False, 2.),
              ("b", 1): row(False, False, 80.)}
    after = {("a", 1): row(False, False, 50.), ("a", 2): row(True, True, 1.),
             ("b", 1): row(True, True, 1.)}
    result = pairs.compare(before, after)
    assert result["common_accepted"] == 1
    assert result["before"]["area_ratio"] == {"mean": 2., "median": 2.}
    assert result["after"]["iou"]["mean"] == .8
    assert (result["gained"], result["lost"], result["net"]) == (2, 1, 1)
    assert result["tracks"]["b"]["after"]["iou"] is None
    assert result["tracks"]["a"]["net"] == 0
    del after["b", 1]
    with pytest.raises(ValueError):
        pairs.compare(before, after)


def test_visible_only_excluding_seed():
    records = [dict(frame=0), dict(frame=1, truth=None),
               dict(frame=2, target="a", truth=[0, 0, 10, 10], state="visible")]
    frame = dict(x=0, y=0, w=20, h=10, begin_us=0, end_us=1, control="1",
                 source="OBSERVATION", hypothesis="MOTION", tier="none", observed="1",
                 reacquired="0", accepted="1", phase="TRACKING")
    scores = pairs.visible_scores({"a": [None, None, frame]}, {"a": records})
    assert list(scores) == [("a", 2)]
    assert scores["a", 2]["area_ratio"] == 2.
    assert scores["a", 2]["matched"]
