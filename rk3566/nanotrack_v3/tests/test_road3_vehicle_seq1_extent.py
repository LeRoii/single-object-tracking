"""Regression coverage for independent detection selection and paired extent measurements."""
from argparse import Namespace
import hashlib
import json
from pathlib import Path
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_seq1_extent as extent


def test_reference_selects_unique_vehicle_before_strong_threshold():
    select = extent.select
    strong = [.75, 10, 20, 30, 40]
    weak = [.30, 10, 20, 30, 40]
    center = [20, 30]
    assert select([strong], center) == ("eligible", [10, 20, 20, 20])
    assert select([strong, weak], center) == ("ambiguous", None)
    assert select([weak], center) == ("low_confidence", None)
    assert select([strong], [31, 41]) == ("no_match", None)
    assert select([strong], [10, 20]) == ("off_center", None)
    assert select([[.92, 1, 20, 30, 40]], center) == ("clipped", None)


def test_occupancy_distinguishes_background_from_cropping():
    large = extent.metrics((0, 0, 20, 20), (5, 5, 10, 10))
    small = extent.metrics((5, 5, 10, 10), (0, 0, 20, 20))
    assert large["iou"] == small["iou"] == .25
    assert large["fill"] == small["coverage"] == .25
    assert small["fill"] == large["coverage"] == 1
    assert large["edge_mae_px"] == 5 and large["center_distance_px"] == 0
    assert extent.metrics((1, 1, 2, 2), (6, 6, 1, 1))["iou"] == 0
    stats = extent.summarize([small, large])
    assert stats["large"] == stats["small"] == 1
    with pytest.raises(ValueError, match="area"):
        extent.metrics((0, 0, 0, 1), (1, 1, 2, 2))


def test_paired_availability_and_missing_proxy_are_separate():
    ref = [10, 20, 30, 40]
    rows = [dict(status="eligible", box=ref) for _ in range(5)]
    rows[2] = dict(status="ambiguous", box=None)
    samples, boxes = {}, {}
    for name, gap in (("v83", 1), ("v84", 3)):
        samples[name] = [SimpleNamespace(accepted=i == 1, host_available=i != gap) for i in range(5)]
        boxes[name] = {i: dict(tracking=ref, display=ref, rect0=ref, control=None) for i in range(1, 5)}
    report = extent.window(rows, samples, boxes, 1, 4)
    assert report["eligible"] == 3 and report["frames"] == 4
    assert report["excluded"] == {"ambiguous": [[2, 2]]}
    assert report["host_both"] == report["accepted_both"] == 1
    for run in report["runs"].values():
        assert run["tracking"]["n"] == run["display_paired"]["n"] == run["host_available"] == 3
        assert run["control"] == {"n": 0}
        assert run["rect0_host"]["n"] == run["display_host"]["n"] == 1
    assert extent.window(rows, samples, boxes, 2, 2)["runs"]["v84"]["tracking"] == {"n": 0}
    with pytest.raises(ValueError, match="interval"):
        extent.window(rows, samples, boxes, 0, 4)


def test_reopen_verified_stdout(tmp_path):
    path = tmp_path/"trace"
    path.write_text("ASYNC_FRAME id=2 x=1 y=2 w=3 h=4\n"
                    "VEHICLE_DIAG id=2 display_x=3 display_y=4 display_w=5 display_h=6\n")
    log = extent.seq.file_info(path)
    sample = SimpleNamespace(rect0=(1, 2, 3, 4), control=None, host_available=False)
    assert extent.device_boxes(log, [None, sample])[1]["display"] == (3, 4, 5, 6)
    sample.host_available = None
    with pytest.raises(ValueError, match="complete A8"):
        extent.device_boxes(log, [None, sample])
    path.write_text("")
    with pytest.raises(ValueError, match="changed"):
        extent.device_boxes(log, [None, sample])


def test_reference_and_report_roundtrip(tmp_path, monkeypatch):
    files = dict(network=dict(path="current", sha256="network"))
    row = dict(i=0, center=[2, 2], vehicles=[], status="no_match", box=None)
    rows = [row, dict(row, i=1)]
    doc = dict(schema=extent.SCHEMA, rules=extent.RULES, source_sha256="archive", tools={},
               inputs=dict(network=["old", "network"]), rows=rows)
    path = tmp_path/"reference.json"
    path.write_text(json.dumps(doc))
    monkeypatch.setattr(extent, "ARCHIVE", extent.digest(path))
    canonical = json.dumps(rows, sort_keys=True, separators=(",", ":")).encode()
    monkeypatch.setattr(extent, "ROWS", hashlib.sha256(canonical).hexdigest())
    monkeypatch.setattr(extent, "WINDOWS", ((1, 1),))
    monkeypatch.setattr(extent, "inputs", lambda a: (files, [[2, 2]]*2))
    calls = []

    def pair(root, profiles, *, delay_id):
        calls.append((root, profiles, delay_id))
        samples = [None, SimpleNamespace(host_available=False)]
        return {k: samples for k in profiles}, dict(logs={k: dict(stdout={}) for k in profiles})

    monkeypatch.setattr(extent.win, "paired_replays", pair)
    monkeypatch.setattr(extent, "device_boxes", lambda log, trajectory: {})
    args = Namespace(reference=path, run=tmp_path, out=tmp_path/"report.json",
                     check_only=False, extract=False, delay_frame=825)
    extent.run(args)
    assert calls == [(tmp_path, ("v83", "v84"), 826)]
    args.check_only = True
    extent.run(args)
    args.out.write_text("{}")
    with pytest.raises(ValueError, match="changed seq1 extent"):
        extent.run(args)
    with pytest.raises(ValueError, match="inconsistent"):
        extent.reference(path, files, [[2, 2], [3, 3]])
    doc["source_sha256"] = extent.digest(extent.__file__)
    doc["rows"][1]["box"] = [1, 2, 3, 4]
    path.write_text(json.dumps(doc))
    with pytest.raises(ValueError, match="changed seq1 reference"):
        extent.run(args)
