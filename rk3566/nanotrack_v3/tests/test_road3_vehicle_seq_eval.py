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


def test_extent_veto_and_blended_coast(replay):
    log = replay/"logs"
    out = (log/"s1v7.stdout").read_text().replace(seq.vd.V7, seq.vd.V81)
    out = out.replace("VEHICLE_DIAG ", "VEHICLE_DIAG coast_blended=0 ")
    out = out.replace("coast_blended=0 id=4", "coast_blended=1 id=4")
    out = out.replace("frame=3 target=seq1 motion_gate_reason=NONE",
                      "frame=3 target=seq1 motion_gate_reason=VEHICLE_BORDER_FRAGMENT")
    (log/"s1v81.stderr").write_bytes((log/"s1v7.stderr").read_bytes())
    path = log/"s1v81.stdout"
    path.write_text(out)
    _, meta = seq.device(replay, 1, "v81", {"binary": "exe"})
    assert meta["events"]["VEHICLE_BORDER_FRAGMENT"] == [3]
    assert meta["events"]["coast_blended"] == [3]
    for invalid in (out.replace("coast_blended=0 id=2", "coast_blended=1 id=2"),
                    out.replace("recovery_reason=NONE", "recovery_reason=VEHICLE_RECOVERY_EXTENT_CONFLICT", 1)):
        path.write_text(invalid)
        with pytest.raises(ValueError):
            seq.device(replay, 1, "v81", {"binary": "exe"})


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
