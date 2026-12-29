import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.pod_calibration import BINARY, RUNTIME, chunks, read_predictions


def test_parse_batches():
    log = "BEGIN v8.0\nBOX 123\nEND v8.0"
    assert chunks(log) == {"v8.0": "BOX 123"}
    for text in [log+"\n"+log, log[:-1], log.replace("END", "BEGIN"),
                 log.replace(".0", ".6"), "END v8.0", "BEGIN v8.0"]:
        with pytest.raises(ValueError):
            chunks(text)


def test_300_windows_require_matching_inputs_and_versions():
    blocks = {}
    for i in range(6):
        meta = (f"IDENTITY binary={BINARY} input={i} core=0 nms=0.45 "
                f"candidates=0.08000,0.08000,0.08000\nAPI {RUNTIME[0]}\n"
                f"DRIVER {RUNTIME[1]}\nOpenCV {RUNTIME[2]}\n")
        blocks[f"v8.{i}"] = meta + "".join(f"ROW {j} {j} 1 2 3 6 0 0\n" for j in range(50))
    ids = {i: str(i) for i in range(6)}
    rows = [{} for _ in range(300)]
    assert read_predictions(blocks, "v8", {}, ids, rows) == [{"raw": []}]*300
    with pytest.raises(ValueError):
        read_predictions(blocks, "v8", {}, ids, rows[:-1])
    with pytest.raises(ValueError):
        read_predictions(blocks, "v8", {}, dict(ids) | {2: "wrong"}, rows)
    blocks["v8.3"] = blocks["v8.3"].replace("DRIVER ", "DRIVER stale")
    with pytest.raises(ValueError):
        read_predictions(blocks, "v8", {}, ids, rows)
