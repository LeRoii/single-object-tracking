from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.benchmark import BASE, VIDEO, TRACE, comparison, parse, stats


def fixture():
    ids = dict(BASE, binary="b"*64, classes="9", confidence="0.25", nms="0.45",
               opencv="4.5", video=VIDEO, trace=TRACE)
    lines = ["ROAD3_ID " + " ".join(f"{k}={v}" for k, v in ids.items()),
             "ROAD3_RUNTIME synthetic api", "ROAD3_DRIVER synthetic driver"]
    records = ["AI_DET_WORKER tid=9 requested_cpus=4 cpu=5 affinity_error=0"]
    for n in range(2710):
        num = n+1
        epoch, frame = divmod(n//2, 271)
        mode = "init" if (frame+epoch+n) % 2 else "async"
        wall = 100 if epoch == 0 else (41 if mode == "init" else 51)
        lines.append(f"ROAD3_ROW id={num} mode={mode} pass={epoch} frame={frame} raw=0 kept=0 "
                     f"total_ms={wall} response_ms={wall+.2}")
        records.append(f"AI_DET_SUBMIT frame={num} cpu=2 bytes=519168 total_ms=0.1")
        records.append(f"AI_DET_INFER frame={num} cpu=5 wall_ms={wall} thread_cpu_ms=4 "
                       f"pre_ms=2 infer_ms={wall-4} post_ms=2")
    lines.append("ROAD3_END requests=2710 maxrss_kib=90000")
    return "\n".join(lines), "\n".join(records), ids


def test_fixed_trace_modes_warmup_and_zeros():
    s, e, identity = fixture()
    data = parse(s, e, identity)
    new = dict(data, identity=dict(data["identity"], classes="3", model="a"*64))
    summary = comparison(data, new)
    assert data["async_worker"]["wall_ms"]["count"] == 1084
    assert data["async_worker"]["wall_ms"]["p95"] == 51
    assert data["init"]["wall_ms"]["mean"] == 41
    assert summary["paired"]["async_worker_p95_ms"]["within_10pct"]
    assert summary["tracking_callback_p95"] is None and not summary["promotion"]
    with pytest.raises(ValueError, match="runtime"):
        comparison(data, dict(new, runtime="different"))
    with pytest.raises(ValueError, match="binary"):
        comparison(data, dict(new, identity=dict(new["identity"], binary="c"*64)))


def test_incomplete_malformed_or_wrong_protocol_rejected():
    s, e, identity = fixture()
    for bad in (e.rsplit("\n", 1)[0], e+"\n"+e.splitlines()[-1], e.replace("cpu=5", "cpu=1"),
                e.replace("wall_ms=51", "wall_ms=nan"), e.replace("bytes=519168", "bytes=100"),
                e.replace("affinity_error=0", "affinity_error=1")):
        with pytest.raises(ValueError):
            parse(s, bad, identity)
    with pytest.raises(ValueError, match="fixed inputs"):
        parse(s, e, dict(identity, binary="anything else"))
    with pytest.raises(ValueError, match="1000"):
        stats([1.]*999)
