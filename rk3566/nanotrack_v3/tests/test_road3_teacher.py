from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.predict import legacy
from road3.teacher import project


def test_coco_projection_keeps_original_winner_and_requires_a_rider():
    output = np.zeros((8400, 84), np.float32)
    transform = (1., 0, 0, 416, 416)
    for i, (cls, box) in enumerate(((0, [60, 60, 40, 60]), (3, [60, 80, 60, 40]),
                                    (1, [165, 80, 40, 40]), (6, [260, 80, 40, 40]),
                                    (5, [60, 215, 60, 60]), (7, [210, 215, 80, 60]),
                                    (2, [320, 215, 70, 60]))):
        output[i, :4] = box
        output[i, 4+cls] = .8
    output[3, 4+2] = .7  # train wins over car
    mapped = project(output, transform)
    assert [v[0] for v in mapped] == [0, 8, 1, 7, 4, 2]
    predictions = legacy(mapped)
    assert [v[0] for v in predictions] == [2, 2, 2, 1]
    assert predictions[-1][2:] == [30., 30., 90., 100.]


def test_no_eligible_classes_and_reject_malformed_output():
    output = np.zeros((8400, 84), np.float32)
    transform = (1., 0, 0, 416, 416)
    output[:, 10] = .9
    assert project(output, transform) == []
    with pytest.raises(ValueError):
        project(output[:, :7], transform)
    output[0, 0] = np.nan
    with pytest.raises(ValueError):
        project(output, transform)
