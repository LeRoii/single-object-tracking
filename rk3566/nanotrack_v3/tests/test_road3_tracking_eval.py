from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import tracking_eval as ev
from road3 import concurrent as ac


def replay(targets, identity):
    meta = dict(identity, video=ac.VIDEO, controller=ac.CONTROLLER, seeds=ac.SEEDS,
                host="0", pod="1", rounds="1", camera="off", stale_ms="150",
                tracker=ac.TRACKER["manifest.json"], opencv="4.2")
    lines = ["ASYNC_ID "+" ".join(f"{k}={v}" for k, v in meta.items()),
             "unrelated stdout", "ASYNC_RUNTIME 1.6.0", "ASYNC_DRIVER 0.7.2"]
    trace = ["unrelated stderr", "AI_DET_WORKER requested_cpus=4 affinity_error=0"]
    trace.extend(["REPLAY_CORE inputs=1 outputs=1 core=1 rc=0"]*2)
    trace.extend(["REPLAY_CORE inputs=2 outputs=2 core=1 rc=0",
                  "REPLAY_CORE inputs=1 outputs=6 core=0 rc=0"])
    for index, (name, records) in enumerate(targets.items()):
        x, y = records[0]["roi"][:2]
        for j in range(ac.FRAMES):
            i = ac.FRAMES*index+j+1
            start = i*34000
            flag = int(j > 0)
            phase, source = ("TRACKING", "OBSERVATION") if j else ("INIT", "NONE")
            lines.append(f"ASYNC_FRAME id={i} begin_us={start} end_us={start+21000} phase={phase}"
                         f" accepted={flag} observed={flag} reacquired=0 x=0 y=0 w=10 h=10"
                         f" control={flag} source={source} hypothesis={'MOTION' if j else 'NONE'}"
                         f" tier=none target={name} adopted=0 class=-1")
            if j not in (0, 1):
                continue
            lines.append(f"ASYNC_CALL id={i} purpose={3 if j else 2} x={x} y={y}"
                         f" returned={i+j} age_ms={34*j}")
            trace.append(f"AI_DET_SUBMIT frame={i} bytes=519168 total_ms=0.2")
            trace.append(f"AI_DET_INFER frame={i} cpu=4 wall_ms=17 thread_cpu_ms=2"
                         " pre_ms=1 infer_ms=14 post_ms=1")
    lines.append(f"ASYNC_END frames={i} maxrss_kib=42")
    return "\n".join(lines), "\n".join(trace)


def test_paced_no_warmup_and_bindings():
    identity = dict(binary="exe", model=ev.MODEL, labels=ev.LABELS, classes="3", manifest="manifest")
    targets = {name: [{"roi": [x, 0, 416, 416]}] for x, name in enumerate(ev.vehicle.TARGETS)}
    out, err = replay(targets, identity)
    episodes, info = ev.parse(out, err, identity, targets)
    assert len(episodes) == 10 and episodes["car_010"][-1]["id"] == "2710"
    assert info["timing"]["init_ms"]["count"] == 10
    assert info["timing"]["all_noninit_ms"]["count"] == 2700
    assert info["timing"]["async_calls"] == 10
    for before, after in (("pod=1", "pod=0"), (ev.MODEL, "wrong"),
                          ("target=car_001", "target=car_002"), ("purpose=2 x=0", "purpose=2 x=1"),
                          ("ASYNC_FRAME id=2 ", "ASYNC_FRAME id=1 "), ("tier=none", "tier=other"),
                          ("begin_us=68000 ", "begin_us=67000 "),
                          ("age_ms=34", "age_ms=35"), ("frames=2710", "frames=2709")):
        with pytest.raises(ValueError):
            ev.parse(out.replace(before, after, 1), err, identity, targets)
    with pytest.raises(ValueError):
        ev.parse(out, err.replace("AI_DET_INFER", "missing", 1), identity, targets)
    with pytest.raises(ValueError, match="core assignments"):
        ev.parse(out, err.replace("core=0", "core=1"), identity, targets)
    with pytest.raises(ValueError, match="tracking record"):
        ev.parse(out.replace("tier=none", "tier=weak", 1), err, identity, targets)


def test_visible_only_iou_recovery_and_separate_control():
    states = ["visible", "visible", "visible", "partial_occlusion", "full_occlusion",
              "partial_occlusion", "visible", "visible", "visible", "visible", "out_of_view"]
    truth, episode = [], []
    for j, state in enumerate(states):
        truth.append(dict(frame=j, state=state, target="car_001",
                          truth=[0, 0, 10, 10] if state == "visible" and j != 9 else None,
                          partial_center=[5, 1] if j == 3 else None,
                          estimate_center=[8, 1] if j == 4 else None))
        flag = "0" if j in (0, 6, 10) else "1"
        episode.append(dict(x="10" if j in (1, 2, 7) else "0", y="0", w="10", h="10",
                            phase="TRACKING", accepted=flag, observed=flag,
                            reacquired="1" if j == 4 else "0", control="1",
                            source="MOTION_SEARCH" if flag == "0" else "OBSERVATION",
                            hypothesis="DETECTOR", tier="weak" if j == 4 else "none",
                            adopted="0", begin_us=j*34000, end_us=j*34000+1000, **{"class": "-1"}))
    report = ev.evaluate({"car_001": episode}, {"car_001": truth})
    visible, partial, full, out, missing = (report["states"][key] for key in ev.STATES)
    assert visible["frames"] == 5 and visible["matched"] == 1
    assert visible["iou"]["mean"] == pytest.approx(.4)
    assert visible["accepted_severe"] == 3
    assert report["severe_accepted_runs"][0] == dict(target="car_001", first=1, last=2,
                                                    frames=2, control=2)
    assert not any("iou" in s for s in (partial, full, out, missing))
    assert partial["frames"] == 2 and partial["partial_center_px"]["count"] == 1
    assert partial["partial_center_px"]["mean"] == 4
    assert full["estimated_center_px"]["mean"] == 5
    assert full["accepted"] == 1 and out["accepted"] == 0 and out["control"] == 1
    assert [r["frame"] for r in report["hidden_alerts"]] == [4, 10]
    assert missing["frames"] == 1
    assert report["tiers"]["weak"]["reacquired"] == 1
    assert report["tiers"]["weak"]["matched"] == 0
    assert report["tiers"]["weak"]["hypotheses"] == {"DETECTOR": 1}
    event, = report["returns"]
    assert event["visible"] == 6 and event["first_match"] == 8
    assert event["delay_frames"] == 2 and event["delay_ms"] == 69


def test_return_does_not_span_new_gap_or_count_partial_only():
    state = ["full_occlusion", "visible", "partial_occlusion", "visible", "out_of_view",
             "visible", "visible", "full_occlusion"]
    frames = [dict(target="car_001", frame=i, state=s, matched=i in (3, 6),
                   begin_us=i*34000, end_us=i*34000+1000) for i, s in enumerate(state)]
    first, second = ev.returns(frames)
    assert first["first_match"] is None and not first["within_30_frames"]
    assert second["first_match"] == 6 and second["delay_frames"] == 1
