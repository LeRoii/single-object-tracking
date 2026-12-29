from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from road3.metrics import evaluate
from road3.quantization import compare, transitions


def sample(boxes, predictions):
    return dict(id="crop", group="parent", image_sha256="same", ignore=[], boxes=boxes,
                raw=predictions)


def test_low_scores_do_not_displace_matches_and_pairing_counts_both_directions():
    boxes = [[1, 0, 0, 31, 60], [1, 40, 0, 72, 60], [1, 80, 0, 240, 160],
             [1, 241, 0, 416, 170], [0, 200, 300, 270, 400]]
    before = sample(boxes, [[1, .25, *b[1:]] for b in boxes[:3]])
    after = sample(boxes, [[1, s, *b[1:]] for b, s in zip(boxes, [.2, .199, .2, .25])]
                   + [[1, .9, *boxes[2][1:]]])
    out = transitions([before], [after])
    rider = out["by_class"]["rider"]
    assert rider["all"] == dict(gt=4, fp16=3, int8=2, both=1, lost=2, gained=1,
                                score_20_25=1, score_under_20=1)
    assert rider["under32"]["lost"] == 1 and rider["priority"]["gt"] == 2
    assert rider["over160"]["gained"] == 1
    assert out["by_class"]["person"]["all"]["neither"] == 1
    assert [v["index"] for v in out["changed"]] == [0, 1, 3]
    for record, name in ((before, "fp16"), (after, "int8")):
        assert rider["all"][name] == evaluate([record], False, [.25]*3)["tp"][1]


def test_competition_and_other_class_overlap_are_distinct_from_box_movement():
    boxes = [[1, 0, 0, 40, 40], [1, 5, 0, 45, 40], [1, 100, 0, 140, 40],
             [1, 200, 0, 240, 40], [1, 300, 0, 340, 40]]
    before = sample(boxes, [[1, .8, *b[1:]] for b in boxes])
    after = sample(boxes, [[1, .7, 0, 0, 40, 40], [0, .7, 100, 0, 140, 40],
                           [1, .7, 200, 0, 216, 40]])
    for row in (before, after):
        row["ignore"] = [[0, 0, 416, 416]]
    out = transitions([before], [after])
    assert [v["int8_evidence"] for v in out["changed"]] == [
        "assigned_elsewhere", "other_class_overlap", "iou_40_50", "other"]
    assert out["by_class"]["rider"]["all"]["int8"] == 1


def test_no_crossed_inputs_or_review_scoring(tmp_path):
    row = sample([], [])
    with pytest.raises(ValueError, match="image_sha256"):
        transitions([row], [dict(row, image_sha256="other")])
    with pytest.raises(ValueError):
        transitions([row], [])
    with pytest.raises(ValueError, match="invalid tag"):
        compare(tmp_path, "../frozen-640", 0)
