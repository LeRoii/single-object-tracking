from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import temporal_calibration as tc


def test_nearby_ranks_by_distance_then_confidence_and_caps_slots():
    dets = [[2, .9, 20, 0, 30, 10], [2, .6, 0, 0, 10, 10],
            [2, .7, 0, 0, 10, 10], [2, .5, 0, 0, 12, 12]]
    assert tc.nearby(dets, (5, 5), 30, False) == [(0., -.7, [0, 0, 10, 10])]
    options = tc.nearby(dets, (5, 5), 30, True)
    assert len(options) == 3
    assert tc.counts(options, [0, 0, 10, 10]) == (1, 1, 2)
    assert tc.counts(options, [100, 100, 110, 110]) == (1, 0, 3)


def test_fit_leaves_the_entire_parent_out_and_recovery_cannot_weaken_assist():
    counts = np.zeros((2, 3, len(tc.GRID), 3), dtype=int)
    counts[:] = [100, 100, 0]
    harder = counts.copy()
    harder[:, :, 0, 2] = 5
    harder[1, :, 1, 2] = 1
    result = tc.fit_groups({"A": counts, "B": harder}, tc.BASE)
    assert result["folds"]["A"] == {"assist": [.30]*3, "recovery": [.35]*3}
    assert result["folds"]["B"] == {"assist": tc.BASE, "recovery": tc.BASE}
    assert result["scores"]["assist"]["held_out"][0]["wrong_slots"] == 5
    for invalid in ([.51]*3, [.2]*3, [.25]*2, [.255]*3):
        with pytest.raises(ValueError):
            tc.fit_groups({"A": counts, "B": harder}, invalid)
    counts[0, :, 0, 2] = 20
    counts[0, :, 1, 2] = 10
    assert tc.pick(counts, tc.BASE) == [[.35]*3, [.35]*3]


def test_accept_only_calibration_probes_of_priority_size():
    index = [dict(group="x", id="1")]
    sample = dict(id="1", split="calibration", ignore=[], raw=[],
                  boxes=[[0, 0, 0, n, n] for n in (31, 32, 160, 161)])
    counts = tc.calibration_grid(index, [sample])["x"]
    assert list(counts[0, 0, 0]) == [8, 0, 0]
    assert list(counts[1, 0, -1]) == [8, 0, 0]
    for bad in [dict(sample, split="proxy"), dict(sample, id="2"),
                dict(sample, ignore=[[50, 50, 90, 90]])]:
        with pytest.raises(ValueError):
            tc.calibration_grid(index, [bad])


def test_partial_and_hidden_frames_are_not_positives_or_false_hits():
    def entry(i, state="visible", confidence=.6):
        measured = [40, 30, 80, 70] if state == "visible" else None
        row = dict(state=state, frame=i, truth=measured, roi=[20, 30, 416, 416])
        return row, [[2, confidence, 20, 0, 60, 40], [1, .99, 10, 0, 50, 40]]

    records = [entry(0), entry(1, "partial_occlusion"), entry(2, "full_occlusion"),
               entry(3, confidence=.4)] + [entry(i) for i in range(4, 10)]
    result = tc.score_track(records, tc.BASE, [.55]*3)
    event, = result["returns"]
    assert event["frame"] == 3 and event["support"] == [0, 1, 1] and event["at_least_two"]
    assert result["states"]["assist"] == {"frames": 6, "hits": 6, "wrong": 0}
    for key in ("partial_occlusion", "full_occlusion"):
        assert result["states"][key] == {"frames": 1, "with_candidates": 1, "slots": 1}
    assert tc.score_track(records[:-1], tc.BASE, tc.BASE)["returns"][0]["at_least_two"] is None
    with pytest.raises(ValueError, match="discontinuity"):
        tc.score_track(records[1:], tc.BASE, tc.BASE)
    records = [entry(i) for i in range(44)]
    records[42][0].update(id="car_004_042", truth=None)
    result = tc.score_track(records, tc.BASE, tc.BASE)
    assert result["states"]["unlabeled"]["frames"] == 1
    assert result["returns"] == [] and result["states"]["assist"]["frames"] == 41


def test_partial_mot_tracks_do_not_count_toward_complete_triplets():
    rows = [dict(target=1, box=[0, 0, 40, 40], partial=i == 2) for i in range(6)]
    samples = [dict(raw=[[1, .55, 0, 0, 40, 40]]) for _ in rows]
    stats = tc.mot_score(rows, samples, tc.BASE, False)[1]
    assert stats["hits"] == stats["visible"] == 5
    assert stats["clear_tracks"] == stats["at_least_two"] == 1
