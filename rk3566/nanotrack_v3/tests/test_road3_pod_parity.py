from pathlib import Path
import sys

import cv2
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import pod_parity as parity
from road3.io_utils import digest, write_rows


def log():
    lines = ["IDENTITY input=abc", "API 1.6", "DRIVER 0.7", "OpenCV 4.5"]
    for i in range(51):
        lines.append(f"ROW {i} {i % 50} 1 2 3 6 7 {int(i == 0)}")
        if i == 0:
            lines.append("BOX 0 2 0.6 1 2 20 40")
    return "\n".join(lines)


def test_cycle_checks_indices_box_counts_and_identity():
    boxes, info = parity.parse(log(), {"input": "abc"}, 51)
    assert boxes[0] == [[2, .6, 1., 2., 21., 42.]]
    assert len(boxes) == 50 and info["changed_repeat_counts"] == 1
    with pytest.raises(ValueError, match="identity"):
        parity.parse(log(), {"input": "changed"}, 51)
    for src, dst in (("ROW 50 0", "ROW 50 1"), ("BOX 0", "BOX 1"), ("0.6", "nan"),
                     ("20 40", "420 40"), ("BOX", "LOST"), ("ROW 50", "LOST")):
        with pytest.raises(ValueError):
            parity.parse(log().replace(src, dst), {"input": "abc"}, 51)


@pytest.mark.parametrize("classes,floor", [(3, .08), (9, .25)])
def test_single_cycle_class_limit_and_printed_floor(classes, floor):
    single = log().split("ROW 50 ")[0]
    info = {"input": "abc"}
    line = single.replace("BOX 0 2 0.6", f"BOX 0 {classes-1} {floor:.5f}")
    frames, meta = parity.parse(line, info, count=50, floor=floor, classes=classes)
    assert frames[0][0][:2] == [classes-1, floor]
    assert meta["changed_repeat_counts"] == 0
    with pytest.raises(ValueError, match="invalid box"):
        parity.parse(line, info, count=50)
    for bad in (line.replace(f"BOX 0 {classes-1}", f"BOX 0 {classes}"),
                line.replace(f"{floor:.5f}", f"{floor-.00001:.5f}")):
        with pytest.raises(ValueError, match="invalid box"):
            parity.parse(bad, info, count=50, floor=floor, classes=classes)


def test_one_to_one_including_exact_iou_cutoff_and_score_crossing():
    h = [[1, .50, 0, 0, 10, 10], [1, .25, 0, 0, 10, 10], [0, .8, 100, 0, 120, 20]]
    p = [[1, .51, 0, 0, 20, 10], [2, .8, 100, 0, 120, 20]]
    result = parity.compare(["one"], [h], [p])
    assert result["pairs"] == result["score_crossings_050"] == 1
    assert result["iou"]["minimum"] == .50
    assert result["host_unmatched"] == dict(count=2, over_050=1, under_035=1)
    assert result["pod_unmatched"]["count"] == 1
    assert result["host_by_class"] == [1, 2, 0]
    assert result["pod_by_class"] == [0, 1, 1]


def test_count_only_agreement_is_insufficient():
    a = [[1, .75, 0, 0, 10, 10]]
    b = [[1, .75, 50, 50, 60, 60]]
    stats = parity.compare(["zero", "one"], [[], a], [[], b])
    assert stats["equal_counts"] == 2 and stats["fully_matched"] == 1
    assert stats["pairs"] == 0 and "iou" not in stats


def test_input_pixels_must_match_vehicle_cache(tmp_path):
    path = tmp_path/"frame.png"
    image = np.zeros((416, 416, 3), dtype=np.uint8)
    assert cv2.imwrite(str(path), image)
    index = [dict(id=str(i), image=path.name, image_sha256=digest(path)) for i in range(2710)]
    write_rows(tmp_path/"vehicle.jsonl", index)
    write_rows(tmp_path/"selection.jsonl", index[:53*50:53])
    (tmp_path/"payload").mkdir()
    (tmp_path/"payload/input.bgr").write_bytes(b"x"+image.tobytes()[1:])
    with pytest.raises(ValueError, match="pixels differ"):
        parity.verify_inputs(tmp_path, tmp_path)
