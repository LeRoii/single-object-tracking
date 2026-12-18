from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.dataset import verify_groups
from road3.geometry import Object, crop_labels, road_labels
from road3.io_utils import mask_uncertain
from road3.prepare_review import flat
from road3.sources import frames, group, track_zero
from road3.supplement import choose


BIKE = Object(3, (10, 20, 60, 65), 9)
PERSON = Object(2, (20, 0, 45, 50), 5)


def test_source_groups_and_leakage():
    assert group(Path("uav0000004_02221_v.txt")) == group(Path("0000004_00008_d_03.txt"))
    record = dict(group="visdrone/4", source_image="abc", image_sha256="b")
    for field in record:
        other = dict(group="different", source_image="e", image_sha256="z")
        other[field] = record[field]
        with pytest.raises(ValueError, match="leakage"):
            verify_groups({"train": [record], "proxy": [other]})


def test_single_envelope_and_empty():
    assert road_labels([BIKE]) == ([], [BIKE.box], [BIKE.box])
    second = Object(2, (29, 3, 55, 52), 6)
    labels, masks, _ = road_labels([BIKE, PERSON, second])
    assert labels == [(1, (10, 0, 60, 65), 9)] and not masks
    assert road_labels([Object(1, PERSON.box, 4), BIKE])[0] == [(0, PERSON.box, 4)]


def test_nearby_cycles_are_ambiguous():
    adjacent = Object(10, (9, 20, 59, 65), 1)
    labels, masks, _ = road_labels([PERSON, BIKE, adjacent])
    assert not labels and len(masks) == 3


def test_temporal_consistency():
    good = {p.track: p for p in (PERSON, BIKE)}
    assert road_labels([PERSON, BIKE], [good, good])[0][0][0] == 1
    other = {**good, 9: Object(3, (0, 0, 9, 9), 9)}
    assert not road_labels([PERSON, BIKE], [good, other])[0]


@pytest.mark.parametrize("person,bike", [(0, 9), (5, 0)])
def test_mot_track_zero_uses_temporal_evidence_with_original_ids(tmp_path, person, bike):
    from PIL import Image
    root = tmp_path/"VisDrone2019-MOT/VisDrone2019-MOT-train"
    seq = root/"sequences/uav0000011_00001_v"
    seq.mkdir(parents=True)
    (root/"annotations").mkdir()
    Image.new("RGB", (416, 416)).save(seq/"0000001.jpg")
    data = "".join(f"{i},{person},20,0,25,50,1,2,0,0\n{i},{bike},10,20,50,45,1,3,0,0\n"
                   for i in (1, 3, 6))
    (root/"annotations"/(seq.name+".txt")).write_text(data)
    args = (tmp_path, "train", {"visdrone/11"})
    current, = frames(*args, trace=True)
    assert current.labels == [(1, (10, 0, 60, 65), bike)]
    assert current.rider_groups == {bike: [person]}
    archived, = frames(*args, trace=True, include_track_zero=track_zero({}))
    assert not archived.labels and len(archived.ignored) == 2
    assert track_zero({"mot_track_zero": True}) is True
    with pytest.raises(ValueError):
        track_zero({"mot_track_zero": "false"})
    invalid = Object(3, BIKE.box, -1)
    near = {PERSON.track: PERSON, -1: invalid}
    assert not road_labels([PERSON, invalid], [near, near])[0]


def test_pedestrian_and_seated_inside_closed_vehicle():
    car = Object(8, (0, 0, 120, 80), 66)
    boxes, _, _ = road_labels([PERSON, car])
    assert boxes == [(2, car.box, 66)]
    assert road_labels([PERSON])[0] == [(0, PERSON.box, 5)]


def test_crop_mask_keeps_positive():
    labels = [(0, (0, 0, 10, 10), 1), (2, (6, 9, 27, 14), 2)]
    boxes, masks = crop_labels(labels, [(3, 0, 8, 20)], (2, 0, 12, 14))
    assert boxes == [[0, 0, 0, 8, 10]] and len(masks) == 2
    image = np.zeros((14, 10, 3), np.uint8)
    assert 0 < mask_uncertain(image, boxes, masks) < 1
    assert not image[:10, :8].any() and image[12, 3, 0] == 114
    assert flat(np.zeros_like(image))


def test_track_needs_confirmation_and_secondary_mask():
    det = [(0, .84, (20, 10, 80, 150)), (7, .91, (200, 200, 360, 390))]
    assert choose("person", det[0][2], det, []) is None
    pose = [(0, .84, det[0][2], 9, True)]
    boxes, masks, _ = choose("person", det[0][2], det, pose)
    assert boxes[0] == 0 and masks == [det[1][2]]
    assert choose("bicycle", det[0][2], det, pose) is None
