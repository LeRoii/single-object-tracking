from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.frozen_errors import errors, frozen_directory


def test_cache_names():
    assert frozen_directory("rknn/640/calibration") == Path("rknn/640/frozen")
    assert frozen_directory("predictions/model-640-calibration") == Path("predictions/model-640-frozen")


def test_false_positives_are_scored_per_prediction_and_scenes_overlap():
    row = dict(id="a", flags=["background", "parked"], boxes=[[0, 0, 0, 40, 40]],
               ignore=[[0, 0, 40, 40], [110, 110, 160, 160]],
               raw=[[0, .99, 0, 0, 40, 40], [0, .9, 0, 0, 39, 39],
                    [1, .8, 0, 0, 40, 40], [0, .75, 110, 110, 160, 160],
                    [2, .5, 180, 180, 212, 212], [1, .4, 29, 0, 54, 35],
                    [1, .05, 180, 0, 200, 20]])
    stats = errors([row], {"a": "parent"}, False, [.1]*3)
    total = stats["all"]
    assert total == stats["scenes"]["parked"] == stats["scenes"]["background"]
    assert total == stats["parents"]["parent"]
    assert total["filtered"] == total["tp"] == 1
    assert total["fp"] == 4
    assert total["above_half"] == total["at_most_half"] == 2
    assert total["under32"] == 1 and total["at_least32"] == 3
    assert total["other_class"] == total["duplicate"] == 1
    assert total["little_overlap"] == total["partial_overlap"] == 1


def test_legacy_scores_use_merged_vehicle_predictions():
    row = dict(id="b", flags=[], boxes=[], ignore=[],
               raw=[[2, .8, 0, 0, 35, 35], [4, .7, 0, 0, 35, 35]])
    result = errors([row], {"b": "p"}, True, [.25]*3)
    assert result["all"]["fp"] == result["all"]["fp_class_2"] == 1
    assert result["scenes"] == {}
