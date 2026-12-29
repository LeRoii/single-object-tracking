from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from copy import deepcopy

from road3 import concurrent as ac


def sample(host=False):
    rounds = 1 if host else 3
    count = ac.FRAMES*(rounds*ac.TARGETS+1)
    lines = [f"ASYNC_ID video={ac.VIDEO} controller={ac.CONTROLLER} seeds={ac.SEEDS} host={int(host)} "
             f"rounds={rounds} stale_ms=150 camera=off binary=exe classes=9 opencv=fake "
             + " ".join(f"{k}={v}" for k, v in ac.BASE.items()),
             "ASYNC_RUNTIME "+("ONNXRuntime" if host else "test"),
             "ASYNC_DRIVER "+("x86 CPU" if host else "driver")]
    trace = [f"AI_DET_WORKER requested_cpus={0 if host else 4} affinity_error=0"]
    for i in range(1, count+1):
        idx = (i-1) % ac.FRAMES
        phase = "TRACKING" if idx else "INIT"
        start = i*40000
        lines.append(f"ASYNC_FRAME id={i} begin_us={start} end_us={start+26000} phase={phase}"
                     " accepted=1 observed=1 reacquired=0 x=1 y=1 w=10 h=10")
        if idx != 0 and idx % 5:
            continue
        # End the episode with a post-drain, one deliberately stale early request.
        delta = 0 if not idx else 4 if idx == 5 else 2
        terminal = idx == 270
        dest, age = (0, -1) if terminal else (i+delta, delta*40)
        lines.append(f"ASYNC_CALL id={i} purpose={3 if idx else 2} x=10 y=20 returned={dest} age_ms={age}")
        trace.append(f"AI_DET_SUBMIT frame={i} bytes=519168 total_ms=0.2")
        trace.append(f"AI_DET_INFER frame={i} cpu=4 wall_ms=50 thread_cpu_ms=4 pre_ms=2 infer_ms=46 post_ms=1")
    lines.append(f"ASYNC_END frames={count} maxrss_kib=500")
    return "\n".join(lines), "\n".join(trace)


def test_concurrent_budget_does_not_mix_initialization_or_terminal_and_stale():
    r = ac.parse(*sample(), {"binary": "exe"}, 3)
    assert not r["promotion"]
    m = r["measured"]
    assert m["frames"] == 30*271 and m["initialization_wall_ms"]["count"] == 30
    assert m["async_calls"] == 30*54 and m["returned"] == 30*53
    assert m["drained"] == 30 and m["stale"] == 30
    assert m["stale_rate"] == pytest.approx(1/53)
    assert m["fps"] == 25 and m["tracking_ms"]["p95"] == 26
    assert m["per_noninit_frame_ms"] == 10
    after = deepcopy(r)
    after["identity"]["classes"] = "3"
    after["measured"]["fps"] = 23.7
    after["measured"]["tracking_ms"]["p95"] = 27.5
    after["measured"]["stale_rate"] = .02
    after["measured"]["wall_ms"]["mean"] = 54
    after["measured"]["per_noninit_frame_ms"] = 13.
    report = ac.compare(r, after)
    assert not report["promotion"]
    assert report["metrics"]["detector_mean"]["within_limit"]
    for key in ("throughput", "stale_rate", "tracking_p95", "worker_ms_per_noninit_frame"):
        assert not report["metrics"][key]["within_limit"]
    after["identity"]["controller"] = "changed"
    with pytest.raises(ValueError, match="matched"):
        ac.compare(r, after)


def test_host_smoke_cannot_enter_board_comparison():
    stdout, stderr = sample(True)
    r = ac.parse(stdout, stderr, {}, 1, True)
    with pytest.raises(ValueError, match="native"):
        ac.compare(r, r)
    with pytest.raises(ValueError, match="replay length"):
        ac.parse(stdout, stderr, {}, 1)
    with pytest.raises(ValueError, match="async run"):
        ac.parse(stdout, stderr, {}, 3)


@pytest.mark.parametrize("stream,old,new,reason", [
    (0, "returned=10", "returned=11", "batch age"),
    (0, "returned=10 age_ms=160", "returned=0 age_ms=-1", "last pending"),
    (0, "age_ms=160", "age_ms=151", "batch age"),
    (0, "end_us=66000", "end_us=40000", "frame record"),
    (1, "frame=1 cpu=4", "frame=1 cpu=3", "worker"),
    (1, "bytes=519168", "bytes=128", "worker"),
    (1, "AI_DET_SUBMIT frame=6 ", "AI_DET_SUBMIT frame=1 ", "duplicate"),
    (1, "wall_ms=50", "wall_ms=NaN", "worker timings"),
    (1, "wall_ms=50", "wall_ms=35", "worker timings"),
    (1, "AI_DET_INFER frame=1 ", "LOST frame=1 ", "incomplete"),
])
def test_reject_malformed_worker_and_delivery(stream, old, new, reason):
    data = list(sample())
    assert old in data[stream]
    data[stream] = data[stream].replace(old, new, 1)
    with pytest.raises(ValueError, match=reason):
        ac.parse(*data, {}, 3)
