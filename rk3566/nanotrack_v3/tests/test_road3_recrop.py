from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from collections import Counter
from hashlib import sha256
from types import SimpleNamespace

import cv2

from road3 import clicks, live, recrop


def test_recrop_rounds_half_away_from_zero_and_clamps():
    assert recrop.place([222, 222, 255, 255], 900, 600) == [31, 31, 447, 447]
    assert recrop.place([68, 506, 100, 546], 800, 600) == [0, 184, 416, 600]
    assert recrop.place([55, 506, 100, 586], 800, 600) is None
    assert recrop.place([0, 10, 490, 50], 800, 600) is None
    assert recrop.place([0, 170, 490, 220], 800, 600) is None
    with pytest.raises(ValueError):
        recrop.place([65, 75, 145, 145], 512, 410)


def test_distinct_targets_and_boundary_exclusion():
    first = dict(roi=[15, 30, 431, 446], source_image="x", boxes=[
        [1, 50, 51, 90, 86], [1, 2, 1, 33, 39], [0, 0, 1, 57, 96]])
    second = dict(roi=[25, 40, 441, 456], source_image="x", boxes=[[1, 40, 41, 80, 76]])
    third = dict(second, source_image="y")
    counts = Counter()
    kept = list(recrop.targets([first, second, third], counts))
    assert kept == [(first, 0, 1, (65, 81, 105, 116)), (third, 0, 1, (65, 81, 105, 116))]
    assert counts == {"duplicate": 1, "touches_proxy_boundary": 1}


def test_crop_identity_and_actual_source_pixels(monkeypatch, tmp_path):
    path, root = tmp_path/"image.png", tmp_path/"recrop"
    image = np.random.default_rng(0).integers(0, 256, (600, 800, 3), dtype=np.uint8)
    assert cv2.imwrite(str(path), image)
    item = dict(roi=[100, 100, 516, 516], source_image=str(path), id="proxy", group="val",
                boxes=[[0, 11, 25, 55, 90], [1, 105, 75, 156, 109], [2, 284, 140, 324, 200]])
    (tmp_path/"proxy.jsonl").write_text("fake")
    monkeypatch.setattr(recrop, "proxy", lambda *args: ([item], "a"*64))
    recrop.prepare(tmp_path, tmp_path, root)
    info = recrop.verify(root, tmp_path)
    assert recrop.prepare(tmp_path, tmp_path, root, check_only=True) == info
    assert info["samples"] == 3 and info["parents"] == 1
    trace = list(recrop.rows(root/"trace.jsonl"))
    records = list(recrop.rows(root/"recrop.jsonl"))
    for ref, record in zip(trace, records):
        x, y, r, b = ref["roi"]
        np.testing.assert_array_equal(cv2.imread(str(root/record["image"])), image[y:b, x:r])
        assert ref["source_sha256"] == sha256(path.read_bytes()).hexdigest()
    predictions = [dict(row, raw=[]) for row in records]
    assert len(recrop.check_trace(predictions, trace)) == 3
    with pytest.raises(ValueError, match="geometry"):
        recrop.check_trace(predictions, [trace[0], dict(trace[0], id=trace[1]["id"]), trace[2]])
    with pytest.raises(ValueError, match="order"):
        recrop.check_trace(predictions, trace[::-1])
    assert cv2.imwrite(str(path), image[:, ::-1])
    with pytest.raises(ValueError, match="wrong centered input"):
        recrop.prepare(tmp_path, tmp_path, root, check_only=True)
    (root/"trace.jsonl").write_text("changed")
    with pytest.raises(ValueError, match="inputs"):
        recrop.verify(root)


def test_replay_rechecks_crop_coordinates_and_success(tmp_path, monkeypatch):
    row = dict(frame_size=[720, 520], id="one", boxes=[[1, 150, 150, 266, 266]],
               roi=[12, 100, 428, 516], raw=[[1, .75, 150, 150, 266, 266]])
    binary = tmp_path/"probe"
    binary.write_text("stand-in")
    def simulate(cmd, **kwargs):
        assert cmd[-1] == "--recrop"
        assert kwargs["input"].splitlines()[1].startswith("1 208.0 208.0 720 520 12 100 ")
        return SimpleNamespace(returncode=0, stdout="1 1 0 UNIQUE_SAME_FRAME_CLICK\n")
    monkeypatch.setattr(clicks.subprocess, "run", simulate)
    result = recrop.scenario([row], False, [.20, .20, .25], [.70]*3, binary)
    assert not result["errors"] and result["classes"][1]["detected"] == 1
    assert result["classes"][1]["seed_correct"] == 1
    with pytest.raises(ValueError, match=r"C\+\+ click mismatch"):
        recrop.scenario([row], False, [.20, .20, .25], [.80]*3, binary)


def test_recrop_cannot_share_review_invocation():
    args = SimpleNamespace(review="review", recrop="recrop", loop_binary=None, loop_tracker=None,
                           loop_root=None, loop_controller=None, loop_baseline=None)
    with pytest.raises(ValueError, match="human review"):
        live.options(args, True)
