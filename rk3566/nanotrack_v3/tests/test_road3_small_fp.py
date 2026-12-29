from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.small_fp import BASE, SMALL, filter_small
from road3.static_fp import measure


def test_small_filter_operates_on_predictions_only_and_keeps_order():
    raw = [[1, .01, 3, 5, 35, 70], [2, .34, 0, 0, 45, 31.99],
           [1, .35, 2, 2, 32, 32], [0, .12, 0, 0, 30, 32],
           [1, .09, 1, 1, 31, 40], [1, .51, 0, 0, 4, 4]]
    sample = dict(id="a", boxes=[], raw=raw, ignore=[])
    result = filter_small([sample], SMALL["small35"])
    assert result == [dict(sample, raw=[raw[i] for i in (0, 2, 3, 5)])]
    assert len(sample["raw"]) == 6
    assert result[0]["raw"] is not sample["raw"]


def test_small_prediction_can_hit_priority_truth_and_vice_versa():
    rows = [dict(id="b", boxes=[[1, 0, 0, 32, 60], [2, 100, 0, 131, 60]], ignore=[],
                 raw=[[1, .3, 0, 0, 31, 60], [2, .3, 100, 0, 132, 60],
                      [1, .2, 190, 0, 221, 60], [1, .07, 250, 0, 300, 60]])]
    assert measure(filter_small(rows, BASE), False, BASE, None) == measure(rows, False, BASE, None)
    for name, hits in (("small25", 1), ("small35", 0)):
        stats = measure(filter_small(rows, SMALL[name]), False, BASE, None)
        assert stats["priority_recall"][1] == hits
        assert stats["under32"]["tp"] == [0, 0, 1]
        assert stats["fp"] == [0, 0, 0]


@pytest.mark.parametrize("floors", [[.25], [.25, .5, .51], [float("nan"), .1, .3]])
def test_invalid_small_floor(floors):
    with pytest.raises(ValueError):
        filter_small([], floors)
