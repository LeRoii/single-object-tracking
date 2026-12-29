import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.pod_selection import BALANCED, direct_runs, score


def test_validate_direct_pass():
    text = "BEGIN balanced.1\nX\nEND balanced.1\n"
    steps = [f"BEGIN direct.{i}\nY\nEND direct.{i}\n" for i in range(6)]
    assert direct_runs(text+"".join(steps)) == {f"direct.{i}": "Y" for i in range(6)}
    for bad in (steps[1:], steps+[steps[0]], [steps[0]]*2+steps[2:]):
        with pytest.raises(ValueError):
            direct_runs(text+"".join(bad))


def test_balanced_keeps_rider_at_boundary_and_compares_equal_floors():
    row = dict(boxes=[[1, 5, 5, 40, 40]], ignore=[],
               raw=[[1, .12, 5, 5, 40, 40], [2, .24, 40, 60, 70, 90]])
    result = score([row], [row], BALANCED)
    assert result["quantized"]["tp"] == [0, 1, 0]
    assert result["quantized"]["fp"] == [0, 0, 0]
    assert result["loss"] == [0.0]*3
