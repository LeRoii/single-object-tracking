"""Sequence evidence must retain both detector scheduling and frame identity."""
from dataclasses import replace
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_seq_eval as seq


@pytest.fixture
def replay(monkeypatch, tmp_path):
    spec = seq.Sequence(4, 1280, 720, (30, 20, 42, 50), "video", "csv")
    monkeypatch.setitem(seq.SEQUENCES, 1, spec)
    log = tmp_path/"logs"
    log.mkdir()
    lines = [f"ASYNC_ID binary=exe video=video sequence=1 pace_us=33333 controller={seq.vd.V7} "
             "host=0 pod=1 rounds=1 camera=off stale_ms=150 opencv=4.5.1",
             "ASYNC_RUNTIME 1.6.0", "ASYNC_DRIVER 0.7.2", "ASYNC_END frames=4 maxrss_kib=30",
             "ASYNC_CALL id=2 purpose=3 x=0 y=0 returned=3 age_ms=34"]
    for i, phase in enumerate(("INIT", "TRACKING", "SEARCHING", "SEARCHING"), 1):
        source = "NONE" if i == 1 else "OBSERVATION" if i == 2 else "MOTION_SEARCH"
        lines.append(f"ASYNC_FRAME id={i} begin_us={i*34000} end_us={i*34000+1000} phase={phase} "
                     f"source={source} accepted={int(i == 2)} observed={int(i == 2)} control={int(i > 1)} "
                     "reacquired=0 x=30 y=20 w=42 h=50 class=2 adopted=0 target=seq1 hypothesis=NONE tier=none")
        if i == 1:
            continue
        lines.append(f"VEHICLE_DIAG id={i} frame={i-1} target=seq1 motion_gate_reason=NONE "
                     f"state_change_reason={seq.TAKEOVER if i == 3 else 'NONE'} recovery_reason=NONE "
                     "template_transition_reason=NONE template_action=NONE template_transition_result=NONE "
                     f"selected_template=RECENT observation_present={int(i == 2)} observation_valid={int(i == 2)} "
                     f"motion_control_authorized={int(i > 2)} safe_reused_recent=0 template_transaction=0 "
                     "coast_retained=0 trail_trimmed=0 control_x=30 control_y=20 control_w=42 control_h=50 "
                     "prediction_x=30 prediction_y=20 prediction_w=42 prediction_h=50")
    (log/"s1v7.stdout").write_text("\n".join(lines))
    (log/"s1v7.stderr").write_text(
        "REPLAY_CORE inputs=1 outputs=1 core=1 rc=0\n"*2 +
        "REPLAY_CORE inputs=2 outputs=2 core=1 rc=0\nREPLAY_CORE inputs=1 outputs=6 core=0 rc=0\n"
        "AI_DET_WORKER requested_cpus=4 affinity_error=0\n"
        "AI_DET_SUBMIT frame=2 bytes=519168\nAI_DET_INFER frame=2 cpu=6 wall_ms=20\n")
    return tmp_path


def test_injected_delay_isolated_from_natural_replay(replay):
    log = replay/"logs/s1v7.stdout"
    injected = log.read_text().replace("binary=exe", "binary=exe delay_id=2").replace(
        "purpose=3 x=0 y=0 returned=3 age_ms=34", "purpose=5 x=0 y=0 returned=4 age_ms=68")
    log.write_text(injected)
    with pytest.raises(ValueError, match="unexpected delay"):
        seq.device(replay, 1, "v7", {"binary": "exe"})
    _, meta = seq.device(replay, 1, "v7", {"binary": "exe"}, delay_id=2)
    assert meta["detector"]["age_ms"]["maximum"] == 68
    log.write_text(injected.replace("returned=4", "returned=3"))
    with pytest.raises(ValueError, match="two frames late"):
        seq.device(replay, 1, "v7", {"binary": "exe"}, delay_id=2)


@pytest.mark.parametrize("profile", ["v81", "v82"])
def test_extent_veto_and_blended_coast(replay, profile):
    log = replay/"logs"
    controller = seq.vd.V81 if profile == "v81" else seq.vd.V82
    out = (log/"s1v7.stdout").read_text().replace(seq.vd.V7, controller)
    out = out.replace("VEHICLE_DIAG ", "VEHICLE_DIAG coast_blended=0 ")
    out = out.replace("coast_blended=0 id=4", "coast_blended=1 id=4")
    out = out.replace("frame=3 target=seq1 motion_gate_reason=NONE",
                      "frame=3 target=seq1 motion_gate_reason=VEHICLE_BORDER_FRAGMENT")
    (log/f"s1{profile}.stderr").write_bytes((log/"s1v7.stderr").read_bytes())
    path = log/f"s1{profile}.stdout"
    path.write_text(out)
    _, meta = seq.device(replay, 1, profile, {"binary": "exe"})
    assert meta["events"]["VEHICLE_BORDER_FRAGMENT"] == [3]
    assert meta["events"]["coast_blended"] == [3]
    other = seq.vd.V82 if profile == "v81" else seq.vd.V81
    for invalid in (out.replace(controller, other),
                    out.replace("coast_blended=0 ", ""),
                    out.replace("coast_blended=0 id=2", "coast_blended=1 id=2"),
                    out.replace("recovery_reason=NONE", "recovery_reason=VEHICLE_RECOVERY_EXTENT_CONFLICT", 1)):
        path.write_text(invalid)
        with pytest.raises(ValueError):
            seq.device(replay, 1, profile, {"binary": "exe"})


def test_exclusive_profiles():
    common = ["--run", ".", "--videos", ".", "--artifacts", ".", "--out", "report.json", "--check-only"]
    for variant in ("", "v81", "v82", "v83", "v84"):
        args = seq.parse_args(common + (["--" + variant] if variant else []))
        assert args.v83 == (variant == "v83")
        assert args.v84 == (variant == "v84")
        assert (args.v81, args.v82, args.check_only) == (variant == "v81", variant == "v82", True)
    with pytest.raises(SystemExit) as exc:
        seq.parse_args(common + ["--v81", "--v82"])
    assert exc.value.code == 2
    args.v81 = args.v82 = True
    with pytest.raises(ValueError, match="mutually exclusive"):
        seq.run(args)


@pytest.mark.parametrize("profile", ["v81", "v82", "v83", "v84"])
def test_separate_report_roundtrip(replay, monkeypatch, profile):
    """Exercise the real report keys and check-only path with a four-frame fixture."""
    samples, meta = seq.device(replay, 1, "v7", {"binary": "exe"})
    config = {"v81": seq.vd.V81, "v82": seq.vd.V82, "v83": seq.vd.V83, "v84": seq.vd.V84}[profile]
    meta["identity"]["controller"] = config
    monkeypatch.setitem(seq.SEQUENCES, 2, seq.SEQUENCES[1])
    monkeypatch.setattr(seq.ev, "bundle_identity", lambda _: (
        {"manifest": seq.ev.STAGED, "model": "model", "labels": "labels"}, None))
    monkeypatch.setattr(seq, "file_info", lambda path, expected=None: {"sha256": expected})
    monkeypatch.setattr(seq, "history", lambda root, n: (samples, {}))

    def device(run, n, selected, common):
        assert n == 2 and selected == profile
        return samples, meta

    monkeypatch.setattr(seq, "device", device)
    path = replay/"report.json"
    args = seq.parse_args(["--run", str(replay), "--artifacts", str(replay), "--videos", str(replay),
                           "--seq", "2", "--out", str(path), "--" + profile])
    seq.run(args)
    report = json.loads(path.read_text())
    assert report["files"][profile]["sha256"] == config
    result = report["sequences"]["seq2"]
    assert result[profile]["accepted"] == 1 and "v7_to_v8" not in result
    assert result["history_to_" + profile]["tracking_px"]["maximum"] == 0
    args.check_only = True
    seq.run(args)
    result[profile]["accepted"] += 1
    path.write_text(json.dumps(report))
    with pytest.raises(ValueError, match="changed comparison report"):
        seq.run(args)


def test_tight_projection_matches_adapter_and_available_flag(replay):
    log = replay/"logs"
    path = log/"s1v84.stdout"
    (log/"s1v84.stderr").write_bytes((log/"s1v7.stderr").read_bytes())
    out = (log/"s1v7.stdout").read_text().replace(seq.vd.V7, seq.vd.V84)
    fields = ("VEHICLE_DIAG coast_blended=0 tight_output=0 shrink_fit=0 control_eased=0 tracking_eased=0"
              " host_available=0 rect0_eased=0 rect0_x=30 rect0_y=20 rect0_w=42 rect0_h=50 ")
    out = (out.replace("VEHICLE_DIAG ", fields)
           .replace("host_available=0", "host_available=1", 1)
           .replace("control_eased=0", "control_eased=1", 1)
           .replace("rect0_eased=0 rect0_x=30", "rect0_eased=1 rect0_x=45", 1)
           .replace("control_x=30", "control_x=45", 1))
    path.write_text(out)
    samples, meta = seq.device(replay, 1, "v84", {"binary": "exe"})
    assert samples[1].rect0 == (45, 20, 42, 50) and samples[1].host_available
    assert samples[2].rect0 == (30, 20, 42, 50) and not samples[2].host_available
    assert meta["events"]["rect0_eased"] == [1]
    for before, after in [("rect0_eased=1", "rect0_eased=0"), ("host_available=0", "host_available=1"),
                          ("tight_output=0", ""), ("rect0_y=20", "rect0_y=21"), ("rect0_w=42", "rect0_w=0"),
                          ("rect0_x=45", "rect0_x=30"), ("shrink_fit=0", "shrink_fit=1")]:
        path.write_text(out.replace(before, after, 1))
        with pytest.raises(ValueError):
            seq.device(replay, 1, "v84", {"binary": "exe"})
    clipped = dict(rect0_eased="0", host_available="1", rect0_x="0", rect0_y="1", rect0_w="10", rect0_h="19")
    frame = dict(x=-3, y=1, w=13, h=24, phase="SUSPECTED")
    assert seq.vd.interface_rect(clipped, frame, 20, 20, tight=True) == (0, 1, 10, 19)


def test_only_tracking_can_follow_confirmed_shrink(replay):
    log = replay/"logs"
    path = log/"s1v82.stdout"
    (log/"s1v82.stderr").write_bytes((log/"s1v7.stderr").read_bytes())
    out = (log/"s1v7.stdout").read_text().replace(seq.vd.V7, seq.vd.V82)
    out = out.replace("VEHICLE_DIAG ", "VEHICLE_DIAG coast_blended=0 ")
    out = out.replace("frame=2 target=seq1 motion_gate_reason=NONE",
                      "frame=2 target=seq1 shrink_blended=1 shrink_supported=1 motion_gate_reason=VEHICLE_SHRINK_PROBE")
    out = out.replace("source=MOTION_SEARCH accepted=0 observed=0 control=1 reacquired=0 x=30",
                      "source=MOTION_SEARCH accepted=0 observed=0 control=1 reacquired=0 x=34", 1)
    path.write_text(out)
    samples, meta = seq.device(replay, 1, "v82", {"binary": "exe"})
    assert samples[2].center[0] == samples[2].control[0] + 4
    assert meta["events"]["shrink_blended"] == meta["events"]["VEHICLE_SHRINK_PROBE"] == [2]
    for key, val in (("shrink_supported=1", "shrink_supported=0"), ("shrink_blended=1", "shrink_blended=0"),
                     ("control_x=30", "control_x=34"), ("shrink_blended=1", "shrink_blended=2")):
        path.write_text(out.replace(key, val))
        with pytest.raises(ValueError):
            seq.device(replay, 1, "v82", {"binary": "exe"})


def test_frame_number_and_prediction_separation(replay):
    samples, meta = seq.device(replay, 1, "v7", {"binary": "exe"})
    assert meta["detector"]["calls"] == 1
    assert meta["events"][seq.TAKEOVER] == [2]
    scores = seq.summary(samples)
    assert (scores["measured"], scores["accepted"], scores["control"]) == (3, 1, 3)
    assert scores["phases"]["SEARCHING"] == 2
    assert scores["takeover_spans"] == [[2, 2]]
    assert scores["search_spans"] == [[3, 3]]
    assert scores["motion_control_step_px"]["count"] == 1
    assert scores["motion_tracking_step_px"]["maximum"] == 0
    assert json.loads(json.dumps(scores)) == scores


@pytest.mark.parametrize("old,new", [
    ("binary=exe", "binary=other"), ("sequence=1", "sequence=3"),
    ("id=3 begin_us=", "id=2 begin_us="), ("x=30 y=20", "x=31 y=20"),
    ("begin_us=68000", "begin_us=67000"), ("frame=1 target=", "frame=2 target="),
    ("age_ms=34", "age_ms=35"), ("ASYNC_CALL id=2", "ASYNC_CALL id=1"),
    ("trail_trimmed=0", "trail_trimmed=1"), ("template_transaction=0", "template_transaction=1"),
    ("ASYNC_END frames=4", "ASYNC_END frames=5")
])
def test_reject_inconsistent_replay(replay, old, new):
    path = replay/"logs/s1v7.stdout"
    path.write_text(path.read_text().replace(old, new, 1))
    with pytest.raises(ValueError):
        seq.device(replay, 1, "v7", {"binary": "exe"})


def test_paired_centers_and_times(replay):
    before, _ = seq.device(replay, 1, "v7", {"binary": "exe"})
    after = [replace(row, ms=5000 + row.ms + i, center=(row.center[0]+10+i, row.center[1]))
             for i, row in enumerate(before)]
    after[1] = replace(after[1], accepted=False, control=None, source="NONE")
    diff = seq.compare(before, after)
    assert diff["removed_spans"] == [[1, 1]] and diff["common_accepted_px"]["count"] == 0
    assert diff["tracking_px"]["over10_spans"] == [[1, 3]]
    assert diff["common_control_px"]["over10"] == 0
    assert diff["control_removed_spans"] == [[1, 1]]
    assert diff["final_offset_ms"] == 3
    assert seq.spans([2, 3, 7, 10, 11]) == [[2, 3], [7, 7], [10, 11]]


def test_historical_identity_and_clock(replay, monkeypatch):
    path = replay/"field-1217/v3/standard/seq1-edge/frames.csv"
    path.parent.mkdir(parents=True)
    path.write_text("frame_id,timestamp_ms,tracking_phase,target_class_status,target_class_id,"
                    "accepted,reacquired,control_source,control_valid,tracking_x,tracking_y,"
                    "tracking_width,tracking_height\n" +
                    "".join(f"{i},{33*i},TRACKING,FIXED,2,1,0,NONE,0,30,20,42,50\n" for i in range(4)))
    spec = replace(seq.SEQUENCES[1], historical_csv=seq.digest(path))
    monkeypatch.setitem(seq.SEQUENCES, 1, spec)
    samples, _ = seq.history(replay, 1)
    assert seq.summary(samples)["elapsed_ms"] == 99
    monkeypatch.setitem(seq.SEQUENCES, 1, replace(spec, seed=(31, 20, 42, 50)))
    with pytest.raises(ValueError, match="historical seed"):
        seq.history(replay, 1)
    path.write_text(path.read_text().replace("3,99,", "3,66,"))
    with pytest.raises(ValueError, match="changed artifact"):
        seq.history(replay, 1)
    monkeypatch.setitem(seq.SEQUENCES, 1, replace(spec, historical_csv=seq.digest(path)))
    with pytest.raises(ValueError, match="historical trajectory"):
        seq.history(replay, 1)
