from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))


from argparse import Namespace
import json

from road3 import evaluate
from road3.io_utils import digest, dump
from road3.predict import save
from road3 import review


def test_check_pair_rejects_mixed_backends_and_unpinned_baseline():
    legacy = dict(legacy=True, backend="onnx", model="other.onnx", model_sha256="0"*64, side=640)
    with pytest.raises(ValueError, match="same backend"):
        evaluate.check_pair(legacy, dict(legacy=False, backend="toolkit_in_memory"))
    with pytest.raises(ValueError, match="VisDrone9 graph"):
        evaluate.check_pair(legacy, dict(legacy=False, backend="onnx"))


def test_replay_calibration_before_frozen_scoring(tmp_path, monkeypatch):
    """Isolated fixture. No real review, image or model is touched."""
    old = tmp_path/"old.onnx"
    new = tmp_path/"candidate.onnx"
    old.write_bytes(b"fixture legacy")
    new.write_bytes(b"fixture road3")
    monkeypatch.setattr(evaluate, "LEGACY_ONNX", digest(old))
    labels = tmp_path/"labels.txt"
    labels.write_text("person\nrider\nvehicle\n")
    dump(tmp_path/"export.json", dict(smoke_only=False, onnx_sha256=digest(new),
                                      input_side=640, labels_sha256=digest(labels)))
    boxes = [[c, 10+130*c, 10, 110+130*c, 110] for c in range(3)]

    def fixture(root, split):
        return [dict(id=split, group=split, source_image=split, image_sha256=split,
                     ignore=[], boxes=boxes)], split, split+"truth"
    monkeypatch.setattr(evaluate, "truth", fixture)
    monkeypatch.setattr(review, "read_index", fixture)

    def args(split):
        for role, model, legacy in (("old", old, True), ("new", new, False)):
            path = tmp_path/split/role
            path.mkdir(parents=True)
            predictions = [[c, .84, *b] for c, *b in boxes if c != 1 or not legacy]
            if not legacy:
                predictions.append([0, .25, 187, 162, 225, 200])
            save(path, [dict(id=split, image_sha256=split, raw=predictions)],
                 split, model, split, legacy, 640, "onnx")
        return Namespace(split=split, root=tmp_path, legacy=tmp_path/split/"old",
                         candidate=tmp_path/split/"new", floating=None, operating_point=None)
    op = tmp_path/"cal.json"
    cal = evaluate.measure(args("calibration"))
    dump(op, cal)
    frozen = args("frozen")
    with pytest.raises(ValueError, match="fixed operating point"):
        evaluate.measure(frozen)
    frozen.operating_point = op
    result = evaluate.measure(frozen)
    assert result["calibration_report_sha256"] == digest(op)
    assert result["candidate"]["recall"] == [1, 1, 1]
    assert result["candidate"]["floors"] == cal["candidate"]["floors"]
    cal["candidate"]["confirm"] = [.90]*3
    op.write_text(json.dumps(cal))
    with pytest.raises(ValueError, match="changed calibration"):
        evaluate.measure(frozen)
