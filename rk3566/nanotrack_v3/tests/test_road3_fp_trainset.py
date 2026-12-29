from pathlib import Path
import sys
from types import SimpleNamespace

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import convert
from road3.fp_trainset import crowd, include, variants


def test_negative_eligibility_and_variants():
    item = dict(id="a", augmentation="identity", shape=[416, 416], split="train",
                brightness=80, evidence="unoccupied_cycle", boxes=[[0, 0, 0, 30, 50]] * 3)
    assert crowd(item) and include(item, set(), set())
    for extra in (dict(augmentation="blur"), dict(split="proxy"), dict(shape=[640, 640])):
        assert not include(dict(item, **extra), {"a"}, set())
    assert not include(item, {"a"}, {"a"})
    image = np.full((416, 416, 3), 100, np.uint8)
    results = dict(variants(item, image))
    assert len(results) == 4 and all(x.shape == image.shape for x in results.values())
    assert list(dict(variants(dict(item, evidence="other"), image))) == ["crowd_blur"]


def test_simulator_never_opens_frozen_in_calibration_mode(monkeypatch, tmp_path):
    seen = []
    monkeypatch.setattr(convert, "simulate", lambda *a, **kw: seen.append(a[8]))
    monkeypatch.setattr(convert.live, "options", lambda *a: False)
    args = SimpleNamespace(simulate=None, unmasked=None, vehicle=None, recrop=None, mot=None,
                           review=tmp_path, cache_review=None, probe=None, calibration_only=True)
    convert.run_simulator(SimpleNamespace(init_runtime=lambda: 0), args, tmp_path, 640, None, 3)
    assert seen == ["calibration"]
