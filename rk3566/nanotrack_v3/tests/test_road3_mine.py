from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import json

from road3.io_utils import digest
from road3.mine import score, training_groups
from road3.refine import evidence, extra_masks


def cycle():
    return dict(focus=[100, 150, 160, 220], cycle=[780, 600, 840, 670],
                stratum="cycle", boxes=[], masks=[], anchor=None)


def test_no_hard_negative_from_uncertain_or_occupied_cycle():
    row = cycle()
    bike = (3, .88, row["focus"])
    head = (0, .15, (110, 110, 125, 140))
    assert evidence(row, [], []) is None
    assert evidence(row, [bike], []) == "unoccupied_cycle"
    assert evidence(row, [bike, head], []) is None
    assert evidence(row, [bike], [head]) is None
    assert score(row, [[1, .73, 100, 100, 160, 220]]) == .73
    assert score(row, [[0, .75, 0, 0, 30, 90]]) == 0.
    row["boxes"].append([0, *head[2]])
    assert evidence(row, [bike], []) is None
    assert extra_masks(row, [bike, head, (0, .62, (23, 55, 39, 126))], []) == [[23, 55, 39, 126]]


def test_teacher_required_for_difficult_positive():
    p = [100, 100, 145, 187]
    box = [100, 100, 160, 220]
    rider = dict(source="det", cycle=None, stratum="rider", anchor=[1, box, 2],
                 focus=box, boxes=[[1, *box]])
    det = [(0, .9, p), (1, .89, [100, 150, 160, 220])]
    assert evidence(rider, det, []) is None
    assert evidence(rider, det, [(0, .8, p, 8, True)]) == "rider_pose"
    assert evidence(rider, det + [det[1][:2]+([100, 147, 160, 220],)],
                    [(0, .8, p, 8, True)]) is None
    rider["source"] = "mot"
    assert evidence(rider, det, []) == "rider_motion"
    assert score(rider, [[0, .9, *box]]) == 1
    assert score(rider, [[1, .9, *box]]) == pytest.approx(.1)
    ped = dict(rider, anchor=[0, p, 2], focus=p, boxes=[[0, *p]])
    assert evidence(ped, det, []) is None
    assert evidence(ped, det[:1], []) == "person"


def test_training_only_parents_checked_against_source(tmp_path, monkeypatch):
    parts = dict(train={"a"}, proxy={"b"})
    monkeypatch.setattr("road3.mine.partition", lambda root: parts)
    groups = tmp_path/"groups.json"
    index = tmp_path/"train.jsonl"
    groups.write_text('{"train":["a"],"proxy":["b"]}')
    index.write_text("")
    (tmp_path/"report.json").write_text(json.dumps(dict(groups_sha256=digest(groups),
                                                       train=dict(sha256=digest(index)))))
    assert training_groups(tmp_path, tmp_path) == {"a"}
    parts["train"].add("b")
    with pytest.raises(ValueError, match="membership"):
        training_groups(tmp_path, tmp_path)
