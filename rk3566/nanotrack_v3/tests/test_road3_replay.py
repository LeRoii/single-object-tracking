from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from road3.replay import LEGACY_ONNX, SCOPE, SIM_SCOPE, TARGETS, compare, score, overview, initial_box


def test_separate_the_measured_seed_and_initial_class_on_host():
    from argparse import Namespace
    from road3.replay import initialization, check_isolated_init
    a = Namespace(isolate="fixed-car", click=None, delay=1, camera_off=True)
    known = initialization(a)
    a.isolate = "keep-seed"
    auto = initialization(a)
    a.isolate = None
    assert len({known, auto, initialization(a)}) == 3
    for opts in (dict(click=128), dict(delay=2), dict(camera_off=False)):
        with pytest.raises(ValueError, match="isolate"):
            initialization(Namespace(**{**vars(a), "isolate": "keep-seed", **opts}))
    kept = dict(seed="DISABLED", adopted="0")
    fixed = dict(target_class_status="FIXED", target_class_id="2")
    lines = ["HOST_ISOLATION seed=measured class=fixed-car requests=0"]
    check_isolated_init("fixed-car", kept, fixed, lines)
    with pytest.raises(ValueError, match="isolated"):
        check_isolated_init("fixed-car", kept, dict(fixed, target_class_id="1"), lines)
    with pytest.raises(ValueError, match="isolated"):
        check_isolated_init("keep-seed", kept, fixed, lines)
    rows = ["HOST_ISOLATION seed=measured class=automatic requests=1"]
    unknown = dict(target_class_status="UNKNOWN")
    check_isolated_init("keep-seed", kept, unknown, rows)
    with pytest.raises(ValueError, match="isolated"):
        check_isolated_init("keep-seed", dict(kept, adopted="1"), unknown, rows)


def test_centered_squares_are_explicit_alternatives_to_the_measured_box():
    box = [110.25, 160, 150, 200]
    assert initial_box(box, None) == [110.25, 160, 39.75, 40]
    assert initial_box(box, 128) == [66, 116, 128, 128]
    assert initial_box(box, 64) == [98, 148, 64, 64]
    assert initial_box([0, 1050, 30, 1080], 128) == [0, 952, 128, 128]
    with pytest.raises(ValueError, match="unsupported"):
        initial_box(box, 63)
    with pytest.raises(ValueError, match="first frame"):
        initial_box([0, 0, 30, 1920], 64)


def test_request_rate_excludes_initialization_and_counts_pending_terminal_call():
    from road3.replay import requests
    frames = [dict(frame_id=str(i), detector_requested="0", detector_batch_frame_id="") for i in range(4)]
    for i in (1, 3):
        frames[i].update(detector_requested="1", detector_request_frame_id=str(i),
                         detector_request_purpose="SEARCH_RECOVERY")
    frames[2].update(detector_batch_frame_id="1", detector_batch_purpose="SEARCH_RECOVERY")
    end = dict(delay=1, frames=4, submitted=3, delivered=2)
    assert requests(frames, end) == {"SEARCH_RECOVERY": 2}
    assert requests(frames, dict(end, submitted=2, delivered=1), fixed=True) == {"SEARCH_RECOVERY": 2}
    with pytest.raises(ValueError, match="counts"):
        requests(frames, end, fixed=True)
    frames[2]["detector_batch_purpose"] = "DISPLAY_REFRESH"
    with pytest.raises(ValueError, match="purpose"):
        requests(frames, end)
    frames[2]["detector_batch_frame_id"] = ""
    with pytest.raises(ValueError, match="counts"):
        requests(frames, dict(end, delivered=1))


def sequence():
    rows = [dict(frame_id=i, tracking_bbox=[0, 0, 20, 30], accepted=True,
                 observation_valid=True, reacquired=False, candidate_source="detector")
            for i in range(271)]
    trace = [dict(frame=i, state="visible", truth=[0, 0, 20, 30],
                  partial_center=None, estimate_center=None) for i in range(271)]
    return rows, trace


def test_separate_observation_hidden_and_estimated_centers():
    rows, trace = sequence()
    rows[3]["reacquired"] = True
    rows[5]["reacquired"] = True
    rows[5]["tracking_bbox"] = [40, 40, 20, 30]
    rows[6]["accepted"] = False
    trace[2].update(state="partial_occlusion", truth=None, partial_center=[8, 15])
    trace[3].update(state="full_occlusion", truth=None, estimate_center=[15, 15])
    trace[4].update(state="out_of_view", truth=None)
    a = score(rows, trace)
    assert a["measured"] == 268
    assert a["visible_observations"] == 267
    assert a["visible_iou"] == pytest.approx(267/268)
    assert a["below_045"] == [5]
    assert a["hidden_observations"] == [3, 4]
    assert a["partial_to_visible_center"] == dict(count=1, mean_px=2.)
    assert a["auxiliary_to_estimate_center"] == dict(count=1, mean_px=5.)
    assert a["reacquired"][0]["iou"] is None
    result = overview({"t": dict(a, verdict="FAIL", failed_checks=["visible_boxes"])})
    assert result["reacquired_no_iou"] == 1
    assert result["reacquired_below_045"] == 1


def test_closed_loop_requires_aligned_trace():
    rows, trace = sequence()
    with pytest.raises(ValueError, match="incomplete"):
        score(rows, trace[:-1])
    with pytest.raises(ValueError, match="frame order"):
        score(rows, trace[::-1])
    trace[21]["state"] = "out_of_view"
    with pytest.raises(ValueError, match="cannot use IoU"):
        score(rows, trace)


def test_compare_closed_loop_requires_matched_inputs():
    item = dict(truth={}, seed=[1, 2, 3, 4], measured=25,
                visible_iou=.5, failed_checks=["continuity"], reacquired=[])
    before = dict(scope=SCOPE, identity=dict(delay=1), onnx_sha256=LEGACY_ONNX,
                  targets={key: item for key in TARGETS})
    after = dict(before, onnx_sha256="1"*64,
                 targets={key: dict(item, failed_checks=["other"]) for key in TARGETS})
    result = compare(before, after)["car_001"]
    assert result["new_failed_checks"] == ["other"]
    assert result["resolved_checks"] == ["continuity"]
    with pytest.raises(ValueError, match="matched"):
        compare(before, dict(after, scope=SIM_SCOPE))
    for change in (dict(delay=2), dict(camera="off"), dict(initialization="center128")):
        with pytest.raises(ValueError, match="matched"):
            compare(before, dict(after, identity={**after["identity"], **change}))
    after["targets"]["car_001"]["seed"] = [1, 2, 4, 4]
    with pytest.raises(ValueError, match="initialization"):
        compare(before, after)
