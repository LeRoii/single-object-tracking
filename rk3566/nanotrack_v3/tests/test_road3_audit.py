from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.audit import census, source_identity, check_ptq


def record(base, name, parent, split="train"):
    subset = "train" if split in ("train", "proxy") else "val"
    path = base/("VisDrone2019-DET-"+subset)/f"{parent:07d}_00001_d_{name}.jpg"
    path.parent.mkdir(exist_ok=True)
    path.write_bytes(name.encode())
    return dict(source_image=str(path), source="det", group="visdrone/"+str(parent),
                kind="roi", id=split+"_"+name, roi=[0, 0, 416, 416],
                split=split, image_sha256=split+name, boxes=[[0, 0, 0, 30, 40]])


def test_split_source_bytes_survive_renaming(tmp_path):
    first = record(tmp_path, "a", 1)
    second = record(tmp_path, "a", 2, "frozen")
    parts = dict(train={"visdrone/1"}, review={"visdrone/2"})
    with pytest.raises(ValueError, match="original frame bytes"):
        census({"train": [first], "frozen": [second]}, parts)
    Path(second["source_image"]).write_bytes(b"different")
    data = census({"train": [first], "frozen": [second]}, parts)
    assert data["unique_original_sha256"] == data["paths"] == 2
    with pytest.raises(ValueError, match="inconsistent source parent"):
        source_identity(dict(first, group=second["group"]), parts)
    with pytest.raises(ValueError, match="eligible VisDrone"):
        source_identity(first, dict(train=set()))
    with pytest.raises(ValueError, match="repeated crop"):
        census({"train": [first, dict(first, id="other")]}, parts)
    with pytest.raises(ValueError, match="training only"):
        source_identity(dict(second, source="lasot"), parts)


def test_ptq_recomputes_pixels_and_membership(tmp_path, monkeypatch):
    from road3 import audit
    patch = np.zeros((416, 416, 3), np.uint8)
    patch[:, :, 2] = 120
    sample = dict(id="patch", group="test", stratum=1, brightness=40, split="train")
    item = dict(sample, source_image="original", roi=[0, 0, 416, 416])
    monkeypatch.setattr(audit, "validate", lambda *a: (None, {}))
    monkeypatch.setattr(audit, "rows", lambda p: iter([sample]))
    monkeypatch.setattr(audit, "stratify", lambda values: [(1, item)])
    monkeypatch.setattr(audit, "digest", lambda p: "sha")
    def read(p):
        if p == "original":
            return patch.copy()
        return audit.preprocess(patch, int(p.parent.name))[0][:, :, ::-1]
    monkeypatch.setattr(audit, "read_image", read)
    assert check_ptq(tmp_path, [], "test")["distinct_raw_patches"] == 1
    sample["stratum"] = 0
    with pytest.raises(ValueError, match="membership"):
        check_ptq(tmp_path, [], "test")
    sample["stratum"] = 1
    monkeypatch.setattr(audit, "read_image", lambda p: read(p) if p == "original" else read(p)[:, :, ::-1])
    with pytest.raises(ValueError, match="pixels"):
        check_ptq(tmp_path, [], "test")
