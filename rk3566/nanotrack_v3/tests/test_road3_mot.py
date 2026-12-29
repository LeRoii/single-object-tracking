from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from PIL import Image

from road3 import mot


def test_complete_three_frame_windows_keep_track_zero_and_use_previous_center(tmp_path):
    seq = tmp_path/"sequences/uav000161_00000_v"
    seq.mkdir(parents=True)
    (tmp_path/"annotations").mkdir()
    path = tmp_path/"annotations"/(seq.name+".txt")
    Image.new("RGB", (800, 480)).save(seq/"0000001.jpg")
    lines = [f"{f},0,{240+10*f},120,70,80,1,4,0,0" for f in range(1, 11)]
    path.write_text("\n".join(lines))
    first, = mot.windows(path)
    assert [r["frame"] for r in first] == [4, 7, 10]
    assert {r["target"] for r in first} == {2}
    assert {r["track"] for r in first} == {0}
    assert first[0]["roi"] == first[1]["roi"]
    assert first[2]["roi"][0] == first[0]["roi"][0]+30
    lines[6] = lines[6][:-1]+"1"
    path.write_text("\n".join(lines))
    assert not list(mot.windows(path))
    path.write_text("\n".join(lines+[lines[4]]))
    with pytest.raises(ValueError, match="duplicate"):
        list(mot.windows(path))


def test_mot_requires_equal_class_iou_and_one_trial_per_track():
    trace = [dict(id=i, frame=7+3*i, sequence="a", track=7, group="g", target=1,
                  box=[120, 190, 220, 240]) for i in range(3)]
    raw = [dict(id=i, raw=[[int(i > 0), .8 if i < 2 else .20, 120, 190, 220, 240]]) for i in range(3)]
    results = list(mot.trials(trace, raw, False))
    assert results[0]["hits"] == [False, True, False]
    stats = mot.aggregate(results)
    assert stats["histogram"] == [0, 1, 0, 0] and stats["hits"] == 1
    partial = list(mot.trials([dict(v, partial=True) for v in trace], raw, False))
    assert partial[0]["partial"] == [None, 0., None]
    other = mot.aggregate(partial)
    assert other["visible"] == 0 and other["hits"] == 0
    assert other["center_within_quarter"] == 1 and other["partial"] == 3
    for left, right in ((trace*2, raw*2), (trace, raw[::-1]), (trace[:2], raw),
                        (trace[:2]+[dict(trace[2], frame=9)], raw)):
        with pytest.raises(ValueError):
            list(mot.trials(left, right, False))
