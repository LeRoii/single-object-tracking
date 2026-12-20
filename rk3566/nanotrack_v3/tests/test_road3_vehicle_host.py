from argparse import Namespace
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import tracking_int8_host, vehicle_comparison, vehicle_replay, vehicle_size_calibration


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
               for mode in vehicle_replay.MODES if mode not in ("v82", "v83", "v84"))
    assert profile(base, "v83") == profile(base, "v82")+b"road3_vehicle_scale_transition=true\n"
    assert profile(base, "v84") == profile(base, "v83")+b"road3_vehicle_tight_output=true\n"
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
