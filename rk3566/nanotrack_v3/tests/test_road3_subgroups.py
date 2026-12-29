from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.geometry import Object, crop_labels, road_labels
from road3.sources import Frame
from road3.subgroups import count, describe, vacant_proposals


def proxy_row(objects):
    groups = {}
    labels, masks, cycles = road_labels(objects, rider_groups=groups)
    frame = Frame(Path("source.jpg"), "parent", "det", 416, 416,
                  labels, masks, cycles, tuple(objects), groups)
    roi = [0, 0, 416, 416]
    boxes, ignored = crop_labels(labels, masks, roi)
    row = dict(id="image", group="parent", source="det", roi=roi, boxes=boxes, masks=ignored)
    return frame, row


def test_riding_groups_keep_raw_categories_and_dont_assume_a_pusher():
    bike = Object(3, (100, 150, 160, 194), 1)
    person = Object(2, (110, 125, 135, 178), 2)
    second = Object(2, (124, 125, 150, 182), 3)
    tricycle = Object(8, (200, 50, 300, 190), 4)
    frame, row = proxy_row([bike, person, second, tricycle])
    assert describe(frame, row) == [["covered_tricycle"], ["bicycle", "multi_rider"]]
    assert not list(vacant_proposals(frame, row))
    frame, row = proxy_row([bike, Object(1, person.box, 2)])
    assert describe(frame, row) == [["pedestrian", "pedestrian_touches_cycle"]]
    assert not list(vacant_proposals(frame, row))
    row["boxes"] = []
    with pytest.raises(ValueError, match="changed"):
        describe(frame, row)


def test_isolated_cycle_is_not_a_confirmed_negative_and_needs_headroom():
    bike = Object(10, (100, 150, 160, 194), 2)
    frame, row = proxy_row([bike])
    assert list(vacant_proposals(frame, row)) == [(bike.box, list(bike.box))]
    group = {"image": dict(tags=[], isolated=[list(bike.box)])}
    row["raw"] = [[1, .75, 90, 120, 166, 194]]
    result = count([row], group, False)
    assert result["cycles"] == {"isolated": 1, "isolated_with_rider": 1}
    assert len(result["cases"]) == 1 and not result["groups"]
    for objects in ([Object(3, (150, 12, 210, 65), 1)],
                    [bike, Object(1, (110, 106, 150, 149), 1)]):
        frame, row = proxy_row(objects)
        assert not list(vacant_proposals(frame, row))


def test_one_to_one_and_person_near_matched_rider():
    box = [100, 100, 150, 200]
    row = dict(id="image", group="one", masks=[], boxes=[[1, *box], [1, *box]],
               raw=[[1, .8, *box], [0, .8, 101, 105, 130, 150]])
    z = count([row], {"image": dict(tags=[["motor"], ["motor"]])}, False)
    assert z["groups"]["motor"] == dict(gt=2, tp=1, priority=2, priority_tp=1,
                                        person_inside=1, parents=1)
    with pytest.raises(ValueError):
        count([row], {"image": dict(tags=[["motor"]])}, False)
