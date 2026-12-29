from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.quant_watch import compare, mix, pairing


def example(i, group="a", n=3):
    return dict(source_image=f"frame-{i}", split="train", shape=[416, 416], group=group,
                augmentation="identity", brightness=127, boxes=[[0, 0, 0, 31, 48]] * n)


def test_mix_is_deterministic_and_rejects_duplicate_and_nontraining_sources():
    old = [example(i) for i in range(10)]
    train = old + [example(i) for i in range(10, 17)]
    bad = [example(17, n=2), example(18) | dict(split="proxy"), example(19) | dict(shape=[512, 512])]
    with pytest.raises(ValueError, match="dense"):
        mix(train+bad, old, 7)
    extra = example(20, "b")
    train.extend([extra, extra])
    result = mix(train+bad, old, 7)
    assert result == mix(train+bad, old, 7)
    assert sum(r in old for r in result) == 3 and result.count(extra) == 1
    assert len({r["source_image"] for r in result}) == len(old)
    assert len(old) == 10 and extra not in old
    with pytest.raises(ValueError, match="dense"):
        mix(train+bad, old, 8)


def test_pairing_is_class_specific_and_rejects_an_identity_mismatch():
    def row(i, side, cls, score):
        box = [0, 0, side, side]
        return dict(id=str(i), image_sha256=f"hash{i}", boxes=[[cls, *box]], ignore=[],
                    raw=[[cls, score, *box]] if score is not None else [])
    thresholds = [.15, .10, .15]
    ref = [row(i, s, c, .15) for i, (s, c) in enumerate([(15, 0), (16, 0), (31, 1), (32, 1),
                                                          (160, 2), (161, 2)])]
    quant = [row(i, s, c, .12) for i, (s, c) in enumerate([(15, 0), (16, 0), (31, 1), (32, 1),
                                                           (160, 2), (161, 2)])]
    ref[1], quant[1] = quant[1], ref[1]
    quant[4]["raw"].clear()
    counts = compare(ref, quant, thresholds)["paired"]
    assert counts["person"]["all"]["lost"] == counts["person"]["all"]["gained"] == 1
    assert counts["person"]["under16"]["cross_down"] == counts["person"]["16_31"]["cross_up"] == 1
    assert counts["rider"]["all"]["both"] == 2
    assert counts["vehicle"]["32_160"]["lost"] == counts["vehicle"]["over160"]["lost"] == 1
    assert counts["vehicle"]["all"]["cross_down"] == 1
    with pytest.raises(ValueError, match="unpaired"):
        pairing(ref, quant[::-1], thresholds)
    with pytest.raises(ValueError):
        pairing(ref, quant[:-1], thresholds)


def test_competing_detections_do_not_count_as_separate_targets():
    record = dict(id="i", image_sha256="h", boxes=[[1, 0, 0, 25, 41]], ignore=[],
                  raw=[[1, .22, 0, 0, 25, 41], [1, .09, 0, 0, 25, 41]])
    weak = record | dict(raw=record["raw"][1:])
    score = compare([record], [weak], [.15, .10, .15])
    assert score["paired"]["rider"]["all"]["lost"] == 1
    assert score["paired"]["rider"]["all"]["cross_down"] == 1
    assert score["fp16"]["fp"] == score["int8"]["fp"] == [0, 0, 0]
