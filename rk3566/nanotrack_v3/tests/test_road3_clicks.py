from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from types import SimpleNamespace

from road3 import clicks, native_clicks


def test_compare_selected_instance_as_well_as_adoption(monkeypatch, tmp_path):
    binary = tmp_path/"probe"
    binary.write_text("stand-in")
    samples = [dict(id="one", boxes=[[1, 100, 100, 200, 200]],
                    raw=[[2, .45, 0, 0, 30, 30], [1, .8, 100, 100, 200, 200]])]

    def simulate(*args, **kwargs):
        assert kwargs["input"].splitlines()[1].startswith("2 150.0 150.0 ")
        return SimpleNamespace(returncode=0, stdout="1 1 0 UNIQUE_SAME_FRAME_CLICK\n")
    monkeypatch.setattr(clicks.subprocess, "run", simulate)
    result = clicks.replay(samples, False, [.25]*3, [.5]*3, binary)
    assert result["python"] == {"seed_correct": 1}
    assert result["mismatches"][0]["index"] == 1


def test_reject_empty_or_incomplete_click_probe(monkeypatch, tmp_path):
    binary = tmp_path/"probe"
    binary.write_text("stand-in")
    row = dict(id="one", boxes=[[0, 0, 0, 31, 90]], raw=[])
    with pytest.raises(ValueError, match="no priority"):
        clicks.replay([row], False, [.25]*3, [.5]*3, binary)
    row["boxes"][0][3] = 32
    monkeypatch.setattr(clicks.subprocess, "run", lambda *a, **k:
                        SimpleNamespace(returncode=0, stdout="", stderr=""))
    with pytest.raises(ValueError, match="incomplete"):
        clicks.replay([row], False, [.25]*3, [.5]*3, binary)


def test_native_visdrone_uses_whole_batch_and_no_id_equivalence(monkeypatch, tmp_path):
    binary = tmp_path/"probe"
    binary.write_text("test")
    row = dict(id="one", boxes=[[1, 150, 150, 230, 230]], frame_size=[800, 600],
               roi=[50, 50, 466, 466], raw=[[8, .92, 150, 150, 230, 230], [0, .28, 110, 110, 200, 300]])
    def simulate(cmd, **kwargs):
        assert cmd[-1] == "--recrop-legacy"
        assert kwargs["input"].splitlines()[1].startswith("2 190.0 190.0 800 600 50 50 8 ")
        return SimpleNamespace(returncode=0, stdout="1 1 0 UNIQUE_SAME_FRAME_CLICK\n")
    monkeypatch.setattr(clicks.subprocess, "run", simulate)
    trace = []
    output = clicks.replay([row], True, [.25]*3, [.5]*3, binary, True, trace)
    assert output["python"] == {"adopted": 1} and not output["mismatches"]
    assert trace[0]["label"] == 8 and trace[0]["target"] == 1
    after = [dict(trace[0], label=0, iou=.45)]
    diff = native_clicks.compare(trace, after)
    assert diff["candidate_wrong_class"] == ["one"] and diff["new_low_iou"] == ["one"]
    assert diff["legacy"]["aligned"] == 1
    with pytest.raises(ValueError, match="unpaired"):
        native_clicks.compare(trace, [dict(after[0], id="two")])
    with pytest.raises(ValueError, match="unchanged"):
        clicks.replay([row], True, [.25]*3, [.6]*3, binary, True, trace)


def test_established_class_is_independent_of_tracker_box_adoption():
    targets = [dict(id=str(i), boxes=[[1, 100, 100, 100+w, 100+w]])
               for i, w in enumerate((64, 128, 128, 32))]
    trace = [dict(id=str(i), target=1, label=c, adopted=a, iou=v)
             for i, (c, a, v) in enumerate(((1, True, .5), (2, True, .3),
                                            (0, False, .85), (None, False, None)))]
    result = native_clicks.initialization(trace, targets, False)
    counts = result["counts"]
    assert counts["user_aligned"] == counts["final_aligned"] == 2
    assert counts["class_only"] == counts["unknown"] == 1
    assert counts["final_iou"] == pytest.approx((.5 + .3 + 1 + .0625)/4)
    assert counts["adopted"] == 2 and counts["adopted_low"] == 1
    assert result["changes"] == dict(gained=["0"], lost=["1"],
                                     class_error_without_box=["2"], class_error_with_box=["1"])
    assert result["selected_labels_with_unknown"][1] == [1, 1, 1, 1]
    assert result["by_target"] == [{}, counts, {}]
    trace[0]["label"] = 8
    with pytest.raises(ValueError, match="label"):
        native_clicks.initialization(trace, targets, False)
    legacy = native_clicks.initialization(trace, targets, True)
    assert legacy["selected_labels_with_unknown"][1] == [1, 0, 1, 0, 0, 0, 0, 0, 1, 1]
    assert set(legacy["changes"]) == {"gained", "lost"}
    with pytest.raises(ValueError, match="missing"):
        native_clicks.initialization(trace[1:], targets, True)
    with pytest.raises(ValueError, match="target"):
        native_clicks.initialization(trace[::-1], targets, True)
    trace[-1]["adopted"] = True
    with pytest.raises(ValueError, match="inconsistent"):
        native_clicks.initialization(trace, targets, True)
