from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.pod_probe import digest, summarize


def test_trace_binds_identical_load_and_frame_indices(tmp_path):
    files = ["probe", "input.bgr", "x/model.rknn", "x/labels.txt", "x/detector-manifest.json"]
    (tmp_path/"x").mkdir()
    for filename in files:
        (tmp_path/filename).write_text(filename)
    keys = ("binary", "input", "model", "labels", "manifest")
    header = "IDENTITY " + " ".join(f"{k}={digest(tmp_path/f)}" for k, f in zip(keys, files))
    run = (header + " core=0 nms=0.45 candidates=0.25000,0.25000,0.25000\n"
           "API 1.6\nDRIVER 0.7\nOpenCV 4\nROW 0 0 1 2 3 6 4 1\nBOX 0 0 0.93 1 2 3 4\n")
    logs = [tmp_path/"a", tmp_path/"b"]
    for f in logs:
        f.write_text(run)
    assert summarize(logs, tmp_path, "x", 1)["ms"]["total"]["p95"] == 6
    for bad in (run.replace("0.93", "0.89"), run.replace("DRIVER 0", "DRIVER 1"),
                run.replace("ROW 0", "ROW 1"), run.replace("core=0", "core=1"),
                run.replace(" 3 6 ", " 3 7 "), run.split("BOX ")[0]):
        logs[1].write_text(bad)
        with pytest.raises(ValueError):
            summarize(logs, tmp_path, "x", 1)
