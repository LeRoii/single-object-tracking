from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from road3.attributes import sequences, visibility, weather
from road3.sources import directory


def test_weather_comes_from_source_metadata_only(tmp_path):
    root = tmp_path/"UAVDT/M_attr"
    (root/"test").mkdir(parents=True)
    (root/"readme.txt").write_text("sequence flags")
    attr = root/"test/M0701 _attr.txt"
    attr.write_text("0,1,0,1,0,0,0,1,0,0\n")
    samples = [dict(id=i, group="uavdt/M0701", source="uavdt", brightness=181,
                    source_image="M0701/img001234.jpg") for i in ("a", "b")]
    stats = sequences(tmp_path, samples, {"b"})
    assert stats["counts"]["train"] == dict(weather={"night": 2}, subset={"test": 2})
    assert stats["counts"]["ptq"]["weather"] == {"night": 1}
    attr.write_text("1,1,0,1,0,0,0,1,0,0")
    with pytest.raises(ValueError, match="attributes"):
        weather(attr)


def test_occlusion_follows_source_indices_and_distinguishes_mot_frames(tmp_path):
    det, mot = [directory(tmp_path, k, "train")/"annotations" for k in ("DET", "MOT")]
    det.mkdir(parents=True)
    mot.mkdir(parents=True)
    (det/"photo.txt").write_text("1,1,30,20,0,0,0,0\n3,4,30,60,1,1,0,2\n")
    (mot/"uav01.txt").write_text("1,7,1,1,50,40,1,10,0,0\n2,7,9,8,50,40,1,10,0,1\n")
    rows = [dict(anchor=[0, [], 1], source="det", source_image="photo.jpg"),
            dict(anchor=[1, [], 7], source="mot", source_image="uav01/0000002.jpg"),
            dict(anchor=None, source="det")]
    actual = visibility(tmp_path, rows)
    assert actual["occlusion_by_anchor"] == {"person": {"2": 1}, "rider": {"1": 1}, "vehicle": {}}
    assert len(actual["source_sha256"]) == 2
    rows[1]["anchor"][0] = 2
    with pytest.raises(ValueError, match="category"):
        visibility(tmp_path, rows)
