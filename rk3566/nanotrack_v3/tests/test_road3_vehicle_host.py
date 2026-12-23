from argparse import Namespace
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import tracking_int8_host, vehicle_comparison, vehicle_replay, vehicle_size_calibration
from road3 import vehicle_host_resume as resume
from road3 import vehicle_passages as vp


def test_clip_return_schedule_and_failures():
    def row(i):
        request, reply = i in (1, 6, 10), {5: "1", 9: "6"}.get(i, "")
        return dict(frame_id=str(i), detector_requested=str(int(request)),
                    detector_request_frame_id=str(i) if request else "",
                    detector_request_purpose="SEARCH_RECOVERY" if request else "",
                    detector_batch_frame_id=reply,
                    detector_batch_purpose="SEARCH_RECOVERY" if reply else "")

    rows = [row(i) for i in range(12)]
    lines = ["HOST_CLIP first=0 count=12 width=3840 height=2160",
             "HOST_END frames=12 delay=43 camera=0 submitted=4 delivered=3"]
    resume.schedule(rows, lines, "43", False)
    for i, changes in [(5, {"detector_batch_frame_id": "6"}),
                       (9, {"detector_batch_purpose": "DISPLAY_REFRESH"}),
                       (1, {"detector_request_frame_id": "3"}),
                       (8, {"frame_id": "0"}), (5, {"detector_batch_frame_id": ""})]:
        wrong = rows.copy()
        wrong[i] = dict(wrong[i], **changes)
        with pytest.raises(ValueError):
            resume.schedule(wrong, lines, "43", False)
    with pytest.raises(ValueError):
        resume.schedule(rows, lines[1:], "43", False)
    for delay in ("40", "7", "1"*65):
        with pytest.raises(ValueError):
            resume.schedule(rows, [s.replace("43", delay) for s in lines], delay, False)


def test_short_detection_may_restore_only_the_measured_vehicle_in_v96():
    case = dict(xywh=[100, 100, 360, 110])
    before = dict(adopted="1", box=(102, 97, 266, 120), class_id="2",
                  status="ESTABLISHED", seed="UNIQUE_SAME_FRAME_CLICK")
    after = dict(before, box=tuple(case["xywh"]), adopted="0", seed="VEHICLE_SHORT_BODY")
    for rejected in [dict(after, class_id="1"), dict(after, status="UNKNOWN"),
                     dict(after, adopted="1"), dict(after, seed="OTHER"),
                     dict(after, box=(100, 100, 361, 110))]:
        paired = {}
        vp.check_initialization(paired, "v95-v96", "sample", case, "v95", before)
        with pytest.raises(ValueError):
            vp.check_initialization(paired, "v95-v96", "sample", case, "v96", rejected)
    for box in [(145, 97, 266, 120), (100, 180, 266, 120), (100, 97, 335, 120)]:
        paired = {}
        vp.check_initialization(paired, "v95-v96", "sample", case, "v96", after)
        with pytest.raises(ValueError):
            vp.check_initialization(paired, "v95-v96", "sample", case, "v95", dict(before, box=box))
    paired = {}
    vp.check_initialization(paired, "v95-v96", "sample", case, "v96", after)
    vp.check_initialization(paired, "v95-v96", "sample", case, "v95", before)
    with pytest.raises(ValueError):
        vp.check_initialization(paired, "v95-v96", "sample", case, "v96", before)
    # The extended lane and exit checks must not change initialization.
    paired = {}
    vp.check_initialization(paired, "v96-v97", "sample", case, "v96", after)
    with pytest.raises(ValueError):
        vp.check_initialization(paired, "v96-v97", "sample", case, "v97", before)


def test_only_measured_vehicle_seeds_can_differ_in_v91_comparison():
    before = dict(adopted="1", box=(4, 10, 90, 50), class_id="2", status="ESTABLISHED",
                  seed="UNIQUE_SAME_FRAME_CLICK")
    narrow = dict(xywh=[75, 15, 16, 30])
    after = dict(before, box=tuple(narrow["xywh"]), adopted="0",
                 seed="VEHICLE_OFF_CENTER_EXPANSION")
    wide = dict(xywh=[0, 0, 320, 150])
    for case, new in [(narrow, after), (wide, dict(before, box=(0, 5, 313, 152)))]:
        paired = {}
        vp.check_initialization(paired, "v90-v91", "example", case, "v91", new)
        vp.check_initialization(paired, "v90-v91", "example", case, "v90", before)
        with pytest.raises(ValueError):
            vp.check_initialization(paired, "v90-v91", "example", case, "v91", before)
    for pair, case, new in [
            ("v89-v90", narrow, after), ("v90-v91", narrow, dict(after, seed="OTHER")),
            ("v90-v91", narrow, dict(after, class_id="1")),
            ("v90-v91", dict(xywh=[0, 0, 319, 150]), after)]:
        paired = {}
        old, version = pair.split("-")
        vp.check_initialization(paired, pair, "example", case, old, before)
        with pytest.raises(ValueError):
            vp.check_initialization(paired, pair, "example", case, version, new)


def test_a8_resume_does_not_count_suspected_or_search_as_verified():
    observed = dict(tracking_phase="TRACKING", state_change_reason="NONE", accepted="1",
                    observation_valid="1", control_valid="1", reacquired="0", control_source="OBSERVATION")
    coast = dict(observed, tracking_phase="SEARCHING", accepted="0", state_change_reason=resume.seq.TAKEOVER)
    lost = dict(coast, state_change_reason="SEARCH")
    suspect = dict(observed, tracking_phase="SUSPECTED", observation_valid="0", accepted="0", control_valid="0")
    rows = [observed, observed, coast, observed, coast, suspect, observed, lost, observed]
    active = {1: (0, 0), 3: (3, 4), 5: (3, 14), 6: (3, 15), 8: (3, 32)}
    report = resume.continuity(rows, {}, active, active)
    assert report["continuous"]["maximum"] == 1
    assert report["verified_return"]["maximum"] == 5
    assert report["unconfirmed_return"]["maximum"] == 10
    assert len(report["gaps"]) == 3


def test_follow_counts_confirmed_endpoints_and_rejects_authorized_wait():
    observed = dict(tracking_phase="TRACKING", state_change_reason="NONE", accepted="1",
                    observation_valid="1", control_valid="1", reacquired="0", control_source="OBSERVATION")
    coast = dict(observed, tracking_phase="SEARCHING", accepted="0", state_change_reason=resume.seq.TAKEOVER)
    wait = dict(coast, control_valid="0", observation_valid="0", motion_control_authorized="0",
                observation_present="0", rect0_source="UNCONFIRMED_TRACKING",
                control_source="NONE", state_change_reason=resume.WAITING)
    rows = [observed, observed, coast, wait, observed, dict(coast, state_change_reason="SEARCH"), observed]
    active = {1: (0, 0), 4: (3, 4), 6: (3, 18)}
    report = resume.continuity(rows, {}, active, active, follow=True)
    assert report["return_px"] == {"4": 5}
    assert report["waiting"] == [3] and not report["unverified"]
    wait["motion_control_authorized"] = "1"
    with pytest.raises(ValueError, match="invalid post-takeover"):
        resume.continuity(rows, {}, active, active, follow=True)
    wait.update(motion_control_authorized="0", observation_present="1")
    with pytest.raises(ValueError, match="invalid post-takeover"):
        resume.continuity(rows, {}, active, active, follow=True)
    rows[3] = dict(wait, tracking_phase="SUSPECTED", state_change_reason="SUSPICION_CONTINUES")
    legacy = {1: (0, 0), 3: (8, 6), 4: (3, 4), 6: (3, 18)}
    old = resume.continuity(rows, {}, legacy, legacy, follow=True)
    assert old["unverified"] == [3] and old["return_px"] == report["return_px"]
    with pytest.raises(ValueError, match="unconfirmed callback"):
        resume.continuity(rows, {}, legacy, legacy, follow=True, strict=True)


def test_a8_resume_checks_source_and_both_display_edges():
    values = "3 2 TRACKING OBSERVATION 1 1 0 1 1"
    row = dict(zip(resume.COLUMNS, values.split()))
    boxes = (10, 15, 20, 25), (12, 14, 20, 25), (12, 17, 19, 23)
    for prefix, b in zip(("tracking_", "control_", "display_"), boxes):
        row.update({prefix+k: str(v) for k, v in zip(("x", "y", "width", "height"), b)})
    sample = values + " 1 " + " ".join(map(str, sum(boxes, ())))
    limit = dict(enabled="0", rect0_eased="1", available="1")
    def check(c, d):
        return resume.verify_frame(row, sample, (3, 1)+c+d+d, limit, 1280, 720)
    assert check(boxes[1], boxes[2]) == boxes[1]
    with pytest.raises(ValueError, match="binding"):
        resume.verify_frame(row, sample, (3, 1)+boxes[1]+boxes[2]*2,
                            dict(limit, available="0"), 1280, 720)
    with pytest.raises(ValueError, match="clipped source"):
        check(boxes[0], boxes[2])
    with pytest.raises(ValueError, match="clipped source"):
        check(boxes[1], (12, 17, 20, 23))
    row["accepted"] = "0"
    sample = sample.replace("OBSERVATION 1", "OBSERVATION 0")
    with pytest.raises(ValueError, match="unverified"):
        check(boxes[1], boxes[2])


def test_calibration_keeps_center_and_click():
    resize = vehicle_size_calibration.resize
    box = (10, 10, 50, 30)
    assert resize(box, box, .95) == (11, 10.5, 49, 29.5)
    # Half-open right edge. Falling outside the calibrated box keeps the original seed.
    assert resize(box, (48, 19, 50, 21), .95) == box
    for excluded in [(0, 10, 50, 30), (380, 10, 416, 30), (10, 10, 20, 20)]:
        assert resize(excluded, excluded, .95) == excluded
    assert resize(box, box, 1.) == box


def test_profile_ablation_is_explicit():
    base = b"recognized_suspect_min_failed_metrics=3\n"
    profile = vehicle_replay.profile
    assert profile(base, "base") == base
    assert profile(base, "two") == base.replace(b"3", b"2")
    assert profile(base, "guard-symmetric") == (
        base+b"road3_vehicle_occlusion_guard=true\nroad3_vehicle_symmetric_size=true\n")
    assert b"occlusion_guard" not in profile(base, "size")
    assert b"size_scale" not in profile(base, "guard")
    options = set()
    for mode in ("candidate", "output"):
        options.update(profile(base, mode)[len(base):].decode().splitlines())
    assert options == tracking_int8_host.ALLOWED
    assert b"vehicle_size_scale" not in profile(base, "output")
    assert profile(base, "output-only") == base+b"road3_vehicle_output_scale=0.95\n"
    assert profile(base, "v7") == profile(base, "output")+b"".join(vehicle_replay.V7_OPTIONS.values())
    for key, option in vehicle_replay.V7_OPTIONS.items():
        assert profile(base, key) == profile(base, "output")+option
    assert profile(base, "v8") == profile(base, "v7")+b"".join(vehicle_replay.V8_OPTIONS.values())
    assert profile(base, "v81") == profile(base, "v8")+vehicle_replay.V81_OPTIONS
    assert profile(base, "v82") == profile(base, "v81")+b"road3_vehicle_shrink_continuity=true\n"
    assert all(b"road3_vehicle_shrink_continuity" not in profile(base, mode)
               for mode in vehicle_replay.MODES if mode not in ("v82", "v83", "v84", "v85", "v86", "v87", "v88", "v89", "v90", "v91", "v92", "v93", "v94", "v95", "v96", "v97"))
    assert profile(base, "v83") == profile(base, "v82")+b"road3_vehicle_scale_transition=true\n"
    assert profile(base, "v84") == profile(base, "v83")+b"road3_vehicle_tight_output=true\n"
    assert profile(base, "v85") == profile(base, "v84")+b"road3_vehicle_resume_fit=true\n"
    assert profile(base, "v86") == profile(base, "v85")+b"road3_vehicle_follow=true\n"
    assert profile(base, "v87") == profile(base, "v86")+b"road3_vehicle_passage=true\n"
    assert all(b"road3_vehicle_passage" not in profile(base, m)
               for m in vehicle_replay.MODES if m not in ("v87", "v88", "v89", "v90", "v91", "v92", "v93", "v94", "v95", "v96", "v97"))
    assert profile(base, "v88") == profile(base, "v87")+b"road3_vehicle_passage_fit=true\n"
    assert all(b"road3_vehicle_passage_fit" not in profile(base, m)
               for m in vehicle_replay.MODES if m not in ("v88", "v89", "v90", "v91", "v92", "v93", "v94", "v95", "v96", "v97"))
    assert profile(base, "v89") == profile(base, "v88")+b"road3_vehicle_stationary_guard=true\n"
    assert all(b"road3_vehicle_stationary_guard" not in profile(base, m)
               for m in vehicle_replay.MODES if m not in ("v89", "v90", "v91", "v92", "v93", "v94", "v95", "v96", "v97"))
    assert profile(base, "v90") == profile(base, "v89")+b"road3_vehicle_extent_motion=true\n"
    assert all(b"road3_vehicle_extent_motion" not in profile(base, m)
               for m in vehicle_replay.MODES if m not in ("v90", "v91", "v92", "v93", "v94", "v95", "v96", "v97"))
    assert profile(base, "v91") == (profile(base, "v90") + b"road3_vehicle_rect_seed=true\n"
                                    b"road3_vehicle_long_body=true\n")
    assert all(b"road3_vehicle_rect_seed" not in profile(base, m) and
               b"road3_vehicle_long_body" not in profile(base, m)
               for m in vehicle_replay.MODES if m not in ("v91", "v92", "v93", "v94", "v95", "v96", "v97"))
    assert profile(base, "v92") == profile(base, "v91")+b"road3_vehicle_return_probe=true\n"
    assert all(b"road3_vehicle_return_probe" not in profile(base, m)
               for m in vehicle_replay.MODES if m not in ("v92", "v93", "v94", "v95", "v96", "v97"))
    options = (b"road3_vehicle_crossing_guard=true\n", b"road3_vehicle_contrast=true\n",
               b"road3_distinct_end_tracking=true\n")
    assert profile(base, "v93") == profile(base, "v92") + b"".join(options)
    assert not any(opt.split(b"=")[0] in profile(base, m)
                   for m in vehicle_replay.MODES if m not in ("v93", "v94", "v95", "v96", "v97") for opt in options)
    options = (b"road3_vehicle_occlusion_trend=true\n",
               b"road3_vehicle_contrast_probe=true\n",
               b"road3_vehicle_end_calibration=true\n")
    assert profile(base, "v94") == profile(base, "v93") + b"".join(options)
    assert not any(opt.split(b"=")[0] in profile(base, m)
                   for m in vehicle_replay.MODES if m not in ("v94", "v95", "v96", "v97") for opt in options)
    options = (b"road3_vehicle_entry_guard=true\n",
               b"road3_vehicle_long_return=true\n",
               b"road3_vehicle_neutral_guide=true\n")
    assert profile(base, "v95") == profile(base, "v94") + b"".join(options)
    assert not any(opt.split(b"=")[0] in profile(base, m)
                   for m in vehicle_replay.MODES if m not in ("v95", "v96", "v97") for opt in options)
    options = (b"road3_vehicle_exit_guard=true\n",
               b"road3_vehicle_body_seed=true\n",
               b"road3_vehicle_neutral_filter=true\n",
               b"road3_vehicle_lane_guard=true\n",
               b"road3_vehicle_contraction_guard=true\n")
    assert profile(base, "v96") == profile(base, "v95") + b"".join(options)
    assert not any(opt.split(b"=")[0] in profile(base, m)
                   for m in vehicle_replay.MODES if m not in ("v96", "v97") for opt in options)
    options = (b"road3_vehicle_overlap_guard=true\n",
               b"road3_vehicle_patch_guard=true\n",
               b"road3_vehicle_exit_margin=true\n")
    assert profile(base, "v97") == profile(base, "v96") + b"".join(options)
    assert not any(opt.split(b"=")[0] in profile(base, m)
                   for m in vehicle_replay.MODES if m != "v97" for opt in options)
    for key, option in vehicle_replay.V8_OPTIONS.items():
        assert profile(base, key) == profile(base, "v7")+option
    with pytest.raises(ValueError):
        profile(b"", "guard")
    with pytest.raises(ValueError):
        profile(base, "tuned-on-truth")


def test_simulator_preserves_verified_base(tmp_path, monkeypatch):
    base = tmp_path/"road3-v5/payload/controller.conf"
    base.parent.mkdir(parents=True)
    base.write_bytes(b"saved=1\n")
    config = tmp_path/"candidate.conf"
    a = Namespace(artifacts=tmp_path, controller=config)

    def verify(args):
        assert args.controller == base
        return {"controller": "original"}

    monkeypatch.setattr(tracking_int8_host.replay, "inputs", verify)
    config.write_bytes(vehicle_replay.profile(base.read_bytes(), "candidate"))
    assert tracking_int8_host.inputs(a)["controller"] != "original"
    for invalid in [b"saved=2\n", config.read_bytes()+b"road3_vehicle_size_scale=0.95\n",
                    config.read_bytes()+b"road3_vehicle_output_scale=0.95\n",
                    base.read_bytes()+b"road3_vehicle_size_scale=0.8\n"]:
        config.write_bytes(invalid)
        with pytest.raises(ValueError):
            tracking_int8_host.inputs(a)


def test_incompatible_host_replays_do_not_mix():
    identity = dict(binary="old", controller="v5", graph="graph", delay=1, backend="onnxruntime_cpu")
    before = dict(identity=identity)
    newer = dict(identity, binary="new", controller="v6")
    vehicle_comparison.paired(before, dict(identity=newer))
    for field, value in [("graph", "other"), ("delay", 2), ("backend", "onnx_tracker_toolkit_detector")]:
        with pytest.raises(ValueError):
            vehicle_comparison.paired(before, dict(identity=dict(newer, **{field: value})))


def test_suspected_control_is_not_acceptance():
    raw = dict(frame_id="15", timestamp_ms="500", tracking_x="1", tracking_y="2",
               tracking_width="3", tracking_height="4", display_width="20",
               tracking_phase="SUSPECTED", accepted="0", observation_valid="0",
               reacquired="0", control_valid="1", control_source="OBSERVATION",
               hypothesis_source="MOTION")
    out = vehicle_comparison.convert(raw)
    assert (out["w"], out["control"], out["accepted"], out["observed"]) == ("3", "1", "0", "0")
    with pytest.raises(ValueError):
        vehicle_comparison.convert(dict(raw, accepted=""))


def test_output_only_requires_every_non_timing_field_to_agree():
    a = dict(frame_id="3", target_class_id="2", accepted="1", reacquired="0",
             selected_template="RECENT", accepted_observation_path="direct",
             tracking_x="20", tracking_y="10", tracking_width="40", tracking_height="20",
             control_valid="1", control_width="40", runtime_ms="32")
    b = dict(a, tracking_x="21", tracking_y="10.5", tracking_width="38",
             tracking_height="19", runtime_ms="15")
    assert vehicle_comparison.check_output_only([a], [b]) == 1
    for key, value in [("tracking_x", "20"), ("control_valid", "0"), ("control_width", "38")]:
        with pytest.raises(ValueError):
            vehicle_comparison.check_output_only([a], [dict(b, **{key: value})])
    with pytest.raises(ValueError):
        vehicle_comparison.check_output_only([a], [])
