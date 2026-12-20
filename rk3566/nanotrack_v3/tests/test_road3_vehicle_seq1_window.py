"""Protect index boundaries, source separation and paired replay identity."""
from argparse import Namespace
from dataclasses import replace
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_seq1_window as win
from road3 import vehicle_seq_review as review


def sample(i, x, accepted=True, **kwargs):
    center = (x, 0)
    return win.seq.Sample(i*34, "TRACKING" if accepted else "SEARCHING", accepted,
                          "OBSERVATION" if accepted else "MOTION_SEARCH",
                          kwargs.get("reacquired", False), center, center, kwargs.get("takeover", False))


def test_same_binary_review_requires_explicit_subset(tmp_path):
    with pytest.raises(ValueError, match="both profiles"):
        review.generate(Namespace(extra_run=tmp_path, next_run=tmp_path, seq=None))


def test_review_dense_seq1_and_late_seq7_returns():
    rows = [sample(i, i) for i in range(3364)]
    report = {v: dict(search_spans=[], takeover_spans=[], suspected_spans=[],
                      reacquired=[], events={}) for v in ("history", "v7", "v8", "v81", "v82")}
    report["v7_to_v8"] = report["history_to_v8"] = win.seq.compare(rows, rows)
    frames = review.choose_frames(1, report, [rows[:2877]] * 5)
    for first, last in review.SEQ1_WINDOWS:
        assert set(range(first, last + 1)).issubset(frames)
    report["v81"]["reacquired"] = [1674, 2191, 2929, 3035]
    report["v82"]["reacquired"] = [1674, 2204, 2328, 2748, 3363]
    frames = review.choose_frames(7, report, [rows] * 5)
    assert max(frames) == 3363
    for frame in (2191, 2204, 2328, 2748, 2929, 3035):
        assert {frame - 1, frame, frame + 1}.issubset(frames)
        assert any("内部重捕" in label for label in frames[frame])


def test_window_boundary_and_internal_flags():
    rows = [sample(0, 0, False), sample(1, 2), sample(2, 18, False, takeover=True),
            sample(3, 19, False), sample(4, 30), sample(5, 28, False), sample(6, 20, reacquired=True)]
    rows[3] = replace(rows[3], control=None, source="NONE")
    history = [sample(i, 0) for i in range(len(rows))]
    proxy = [(20, 0)]*len(rows)
    stats = win.window(rows, history, proxy, 2, 6)
    assert (stats["frames"], stats["searching"], stats["takeover"]) == (5, 2, 1)
    assert stats["search_spans"] == [[3, 3], [5, 5]]
    assert stats["takeover_spans"] == [[2, 2]]
    assert stats["tracking_step_px"]["maximum"] == 16 and stats["tracking_step_px"]["peak_frame"] == 2
    assert stats["control_step_px"]["count"] == 3
    assert stats["control_to_tracking_px"]["maximum"] == 0
    assert stats["control_to_proxy_px"]["count"] == 4
    shifted = rows.copy()
    shifted[2] = replace(shifted[2], control=(40, 0))
    assert win.window(shifted, history, proxy, 2, 6)["control_to_tracking_px"]["maximum"] == 22
    assert stats["history_center_px"]["p95"] == 30
    assert stats["proxy_center_px"]["mean"] == pytest.approx(4.2)
    assert stats["reaccepted"] == [4, 6] and stats["reaccepted_step_px"]["maximum"] == 11
    assert stats["reacquired"] == [6] and stats["reacquired_step_px"]["maximum"] == 8
    short = win.window(rows, history, proxy, 1, 3)
    assert short["reaccepted_step_px"] == short["reacquired_step_px"] == {"count": 0}
    with pytest.raises(ValueError, match="frame count"):
        win.window(rows, history, proxy[:-1], 1, 3)


def test_interface_available_steps_are_not_bridged():
    rows = [sample(0, 0)]
    for i, x in enumerate([1, 3, 20, 42, 40, 39], 1):
        rows.append(replace(sample(i, x+1), rect0=(x, 0, 3, 1), host_available=i not in (3, 4)))
    proxy = [r.center for r in rows]
    stats = win.interface_motion(rows, proxy, 2, 6)
    assert stats["host_available"] == 3
    assert stats["rect0_step_px"]["maximum"] == 22
    assert stats["rect0_host_step_px"]["count"] == 2
    assert stats["rect0_to_tracking_px"]["maximum"] == 0
    assert stats["rect0_to_proxy_px"]["maximum"] == 0
    assert stats["rect0_host_restore"] == [dict(frame=5, rect0_center=[41, 0], previous_projection_px=2,
                                               last_available_frame=2, from_last_available_px=37)]
    one = win.interface_motion(rows, proxy, 5, 5)
    assert one["rect0_host_restore"] == stats["rect0_host_restore"]
    assert one["rect0_host_step_px"] == {"count": 0}
    rows[4] = sample(4, 43)
    with pytest.raises(ValueError, match="complete rect0"):
        win.interface_motion(rows, proxy, 5, 5)


def test_paired_identity(tmp_path, monkeypatch):
    seq = win.seq
    monkeypatch.setattr(seq.ev, "bundle_identity", lambda _: (
        dict(manifest=seq.ev.STAGED, model="model", labels="labels"), None))
    monkeypatch.setattr(seq, "file_info", lambda path, expected=None: {"sha256": expected or "exe"})
    versions = {"v81": "1.6.0", "v82": "1.6.0"}
    calls = []

    def read_device(run, n, profile, common):
        calls.append((run, n, profile, common["binary"]))
        return [], dict(runtime=versions[profile], driver="0.7.2", identity=dict(opencv="4.5.1"))

    monkeypatch.setattr(seq, "device", read_device)
    _, meta = win.paired_replays(tmp_path)
    assert calls == [(tmp_path, 1, key, "exe") for key in ("v81", "v82")]
    assert meta["files"]["v81"]["sha256"] == seq.vd.V81
    assert meta["files"]["v82"]["sha256"] == seq.vd.V82
    versions["v82"] = "1.6.1"
    with pytest.raises(ValueError, match="different RKNN"):
        win.paired_replays(tmp_path)


def test_roundtrip_and_changed_reference(tmp_path, monkeypatch):
    proxy = tmp_path/"seq1-nanotrackv3-20261211/bboxes.csv"
    proxy.parent.mkdir()
    proxy.write_text("0,0,2,2\n"*2877)
    rows = [replace(sample(i, 1), center=(1, 1)) for i in range(2877)]
    video = tmp_path/"seq1.mov"
    video.write_bytes(b"fixture")
    monkeypatch.setitem(win.seq.SEQUENCES, 1, replace(win.seq.SEQUENCES[1], video=win.seq.digest(video)))
    monkeypatch.setattr(win, "PROXY", win.seq.digest(proxy))
    monkeypatch.setattr(win.seq, "history", lambda path, n: (rows, {}))
    monkeypatch.setattr(win, "paired_replays", lambda run: ({"v81": rows, "v82": rows}, {}))
    args = Namespace(out=tmp_path/"result.json", videos=tmp_path, artifacts=tmp_path,
                     run=tmp_path, check_only=False)
    win.run(args)
    data = json.loads(args.out.read_text())
    windows = data["windows"]
    assert {key: v["v82"]["frames"] for key, v in windows.items()} == {
        "760-918": 159, "809-917": 109, "1435-1475": 41, "2790-2876": 87, "1-2876": 2876}
    assert windows["809-917"]["v81"]["proxy_center_px"]["peak_frame"] == 809
    assert windows["1435-1475"]["v82"]["tracking_step_px"]["peak_frame"] == 1435
    args.check_only = True
    win.run(args)
    windows["760-918"]["v82"]["searching"] = 1
    args.out.write_text(json.dumps(data))
    with pytest.raises(ValueError, match="changed seq1"):
        win.run(args)
    proxy.write_text("0,0,4,4\n"*2877)
    with pytest.raises(ValueError, match="changed artifact"):
        win.evaluate(args)
