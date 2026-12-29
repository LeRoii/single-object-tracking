import json
from pathlib import Path
from types import SimpleNamespace
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_passages as vp


def test_passage_pairs_are_pinned():
    assert vp.PAIRS["v86-v87"] == vp.CONFIGS
    newer = vp.PAIRS["v87-v88"]
    assert tuple(newer) == ("v87", "v88") and newer["v87"] == vp.CONFIGS["v87"]
    assert len({*newer.values(), *vp.CONFIGS.values()}) == 3
    stopped = vp.PAIRS["v88-v89"]
    assert tuple(stopped) == ("v88", "v89") and stopped["v88"] == newer["v88"]
    assert len({*stopped.values(), *newer.values(), *vp.CONFIGS.values()}) == 4
    extent = vp.PAIRS["v89-v90"]
    assert tuple(extent) == ("v89", "v90") and extent["v89"] == stopped["v89"]
    assert len({*extent.values(), *stopped.values(), *newer.values(), *vp.CONFIGS.values()}) == 5


def sample_plan():
    return {"videos": {str(i): {"name": f"seq{i}.mov", "frames": 120} for i in range(8, 13)},
            "cases": {"8test": dict(seq=8, start=3, end=100, xywh=[12, 8, 24, 18], group="dev",
                                    windows=[[10, 13], [27, 29]],
                                    sparse=[[t, 2*t, 5, 30, 18] for t in (5, 15, 20, 31, 50, 53)])}}


def test_external_plan_hash_is_checked_even_for_old_staging_path(tmp_path, monkeypatch):
    path = tmp_path/"external.json"
    path.write_text(json.dumps(sample_plan()))
    monkeypatch.setattr(vp, "PLAN_SHA", vp.digest(path))
    assert vp.read_plan(path) == sample_plan()
    a = SimpleNamespace(plan=path, out=tmp_path)
    assert vp.plan_identity(a) == path
    orig = Path(vp.__file__).with_name("passages.json")
    (tmp_path/"inputs.json").write_text(json.dumps({"sources": {str(orig): vp.PLAN_SHA}}))
    assert vp.plan_identity(a) == orig
    path.write_text("{}")
    with pytest.raises(ValueError, match="unexpected plan"):
        vp.read_plan(path)


@pytest.mark.parametrize("fault", ["seed", "window", "excluded", "duplicate", "missing", "past_end"])
def test_bad_passages(fault):
    plan = sample_plan()
    case = plan["cases"]["8test"]
    if fault == "seed":
        case["xywh"][0] = -1
    elif fault == "window":
        case["windows"][0][1] = case["windows"][1][0]
    elif fault == "excluded":
        case["sparse"][4][0] = case["windows"][0][0]
    elif fault == "duplicate":
        case["sparse"][1][0] = case["sparse"][0][0]
    elif fault == "missing":
        del case["sparse"][-3:]
    else:
        case["end"] = plan["videos"]["8"]["frames"]
    with pytest.raises(ValueError):
        vp.validate(plan)


def test_no_review_boxes_or_windows_enter_tracker(tmp_path):
    a = SimpleNamespace(out=tmp_path, binary="replay", tracker="model", videos=tmp_path,
                        graph="graph", manifest="manifest", labels="labels")
    case = sample_plan()["cases"]["8test"]
    _, argv = vp.command(a, "v87", "8test", case, 2)
    assert argv[-4:] == ["--camera-off", "--clip30", "3", "98"]
    assert argv[7:12] == ["12", "8", "24", "18", "2"]
    _, other = vp.command(a, "v87", "8test", dict(case, sparse=[], windows=[]), 2)
    assert argv == other


def test_predictions_and_available_unverified_rect_are_never_matches():
    row = dict(accepted="1", observation_valid="1", tracking_x=0, tracking_y=0,
               tracking_width=100, tracking_height=40)
    target = (0, 0, 100, 40)
    ok = vp.review(row, target, target, True)
    assert ok["match"] and ok["a8_match"] and ok["error"] == 0 and not ok["far"]
    bad = vp.review(dict(row, tracking_x=100), target, target, False)
    assert bad["far"] and not bad["match"] and not bad["a8_match"]
    for field in ("accepted", "observation_valid"):
        missing = vp.review({**row, field: "0"}, target, target, True)
        assert not missing["match"] and not missing["a8_match"] and missing["iou"] is None
        pts = [dict(ok, event=0), dict(bad, event=1), dict(ok, event=1), dict(missing, event=1)]
        results = [dict(clip=dict(observations=3), windows=[{}], points=pts)]
        stats = vp.metrics(results)
        assert stats["post"] == 3 and stats["matches"] == stats["gross"] == stats["no_observation"] == 1
        assert not stats["tail50"] and not stats["all_points"]
        pts[-1] = dict(ok, event=1)
        stats = vp.metrics(results)
        assert stats["tail50"] == 1 and stats["all_points"] == 0
