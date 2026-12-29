from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3.io_utils import digest, dump
from road3.train import check_epochs, prepare_resume


def interrupted(root):
    source = root/"screen"
    (source/"weights").mkdir(parents=True)
    original, last = root/"pretrain.pt", source/"weights/last.pt"
    for f in [original, last, source/"weights/best.pt", source/"weights/epoch0.pt"]:
        f.write_bytes(f.name.encode("ascii"))
    previous = dict(epochs=4, name="screen", batch=4)
    (source/"results.csv").write_text("epoch,time\n1,120\n2,240\n")
    dump(source/"inputs.json", dict(model=str(original), model_sha256=digest(original),
                                    data_sha256="hash", params=previous))
    state = dict(epoch=1, version="8.3.228", ema=True, optimizer={"state": {1: 1}},
                 train_args=dict(previous, model=str(original), save_dir=str(source)),
                 train_results={"epoch": [1, 2]})
    target = root/"next"
    target.mkdir()
    return target, last, state, dict(previous, name="next"), "hash"


def test_resume_keeps_prior_run_and_validates_history(tmp_path):
    args = interrupted(tmp_path)
    target, last = args[:2]
    inherited = prepare_resume(*args)
    assert inherited["epoch"] == 2
    assert inherited["inputs_sha256"] == digest(last.parents[1]/"inputs.json")
    assert len(inherited["inherited"]) == 3
    for name, sha in inherited["inherited"].items():
        assert sha == digest(target/name)
    assert not (target/"weights/last.pt").exists()
    (target/"weights/best.pt").write_bytes(b"new")
    assert (last.parent/"best.pt").read_bytes() == b"best.pt"


@pytest.mark.parametrize("change", ["epoch", "batch", "optimizer", "inputs", "csv", "complete"])
def test_refuse_mixed_or_finished_resume_inputs(tmp_path, change):
    args = interrupted(tmp_path)
    target, last, state, params = args[:4]
    if change == "epoch":
        state["epoch"] = 0
    if change == "batch":
        params["batch"] = 2
    if change == "optimizer":
        state["optimizer"] = None
    if change == "inputs":
        (tmp_path/"pretrain.pt").write_bytes(b"modified")
    if change == "csv":
        (last.parents[1]/"results.csv").write_text("epoch\n1\n1\n")
    if change == "complete":
        dump(last.parents[1]/"completed.json", {})
    with pytest.raises(ValueError):
        prepare_resume(*args)
    assert not list(target.iterdir())


def test_epoch_counts(tmp_path):
    path = tmp_path/"results.csv"
    path.write_text("epoch\n1\n2\n")
    check_epochs(path, 2)
    with pytest.raises(ValueError):
        check_epochs(path, 3)
    with pytest.raises(ValueError):
        check_epochs(path, 1)
