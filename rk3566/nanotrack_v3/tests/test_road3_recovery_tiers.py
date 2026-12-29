from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import recovery_tiers as rt


TRUTH = [40, 30, 80, 70]


def observation(frame, weak=(), strong=(), state="visible"):
    row = dict(id=str(frame), frame=frame, state=state, roi=[20, 30, 416, 416],
               truth=TRUTH if state == "visible" else None)
    raw = [[2, score, 20+dx, 0, 60+dx, 40] for score, dx in (*weak, *strong)]
    raw.extend([[1, .99, 20, 0, 60, 40], [2, .249, 20, 0, 60, 40],
                [2, .99, 210, 0, 250, 40]])
    return rt.probe(row, raw, TRUTH, .60)


def test_shared_prior_and_score_boundaries():
    item = observation(2, [(.25, 0)], [(.60, 40)])
    assert len(item["weak"]) == len(item["strong"]) == 1
    assert item["weak"][0] == dict(score=.25, box=TRUTH, iou=1.)
    assert item["strong"][0]["score"] == .60
    stats = rt.describe(item)
    assert stats["added_amid_strong"] == stats["mixed"] == stats["strong"] == 1
    assert stats["weak_only"] == stats["strong_hit"] == 0
    assert rt.describe(observation(3))["none"] == 1


def test_strong_reserves_slots_even_if_weak_is_closer():
    item = observation(3, [(.55, 0)], [(.60, 20), (.61, 30), (.62, 40)])
    assert item["flat_hit"] and item["weak_hit"] and not item["combined_hit"]
    assert item["unused_weak"] == 1
    assert not rt.describe(item)["added"]


def test_hidden_unique_candidates_are_exposure_only():
    frames = [observation(i, [(.30, 0)], state="full_occlusion") for i in range(5)]
    stats, examples = rt.pair_stats(frames, 3)
    assert stats["pairs"] == stats["both_unique_weak_only"] == 2
    assert [x["kind"] for x in examples] == ["unscored"]*2
    assert frames[0]["weak"][0]["iou"] is None
    assert "weak_only_miss" not in rt.describe(frames[0])
    frames[2] = observation(2, [(.30, 0)], state="out_of_view")
    assert rt.pair_stats(frames, 3)[0]["pairs"] == 0
    assert rt.pair_stats(frames[:2]+frames[3:], 3)[0]["pairs"] == 0


def test_weak_candidate_pairs_can_miss_twice_and_mixed_is_not_unique():
    frames = [observation(i, [(.5, 40)]) for i in range(2)]
    frames.append(observation(2, [(.3, 0)], [(.6, 40)]))
    stats, details = rt.pair_stats(frames, 1)
    assert stats["both_weak"] == 2 and stats["both_weak_only"] == 1
    assert stats["unique_both_miss"] == len(details) == 1


def test_return_requires_three_measured_observations_and_reports_incremental_hits():
    probes = [observation(1, strong=[(.7, 0)]),
              observation(4, [(.40, 12), (.41, 40)]), observation(7)]
    event = rt.event(probes)
    assert not event["strong_two"] and event["combined_two"] and event["gained_two"]
    assert event["added_frames"] == [4]
    for bad in (probes[:-1], probes[:2]+[observation(6)],
                probes[:2]+[observation(7, state="partial_occlusion")]):
        with pytest.raises(ValueError):
            rt.event(bad)
