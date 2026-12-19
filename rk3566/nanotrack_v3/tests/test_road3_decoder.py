from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import io
from types import SimpleNamespace

from road3.convert import forward, simulate
from road3.decoder import Decoder
from road3.inference import expected_outputs, preprocess
from road3.io_utils import digest, dump, save_image, write_rows


def test_native_crop_does_not_resize(monkeypatch):
    import cv2
    monkeypatch.setattr(cv2, "resize", lambda *args: pytest.fail("unexpected resize"))
    source = np.arange(416*416*3, dtype=np.uint8).reshape(416, 416, 3)
    rgb, transform = preprocess(source, 416)
    np.testing.assert_array_equal(rgb, source[:, :, ::-1])
    assert transform == (1., 0, 0, 416, 416)
    assert [m[2] for m in expected_outputs(416, 3).values()] == [52, 52, 26, 26, 13, 13]


def fixtures(tmp_path):
    image = tmp_path/"view.jpg"
    save_image(image, np.zeros((416, 416, 3), dtype=np.uint8))
    item = dict(id="proxy_00001", image="view.jpg", image_sha256=digest(image))
    idx = tmp_path/"proxy.jsonl"
    write_rows(idx, [item])
    dump(tmp_path/"report.json", dict(proxy=dict(sha256=digest(idx))))
    return item


def test_simulator_never_interprets_dfl_or_sum_as_probability(tmp_path):
    item = fixtures(tmp_path)
    maps = [np.zeros(shape, dtype="float32") for shape in expected_outputs(512, 9, 9).values()]
    for m in maps[2::3]:
        m.fill(2.0)
    maps[1][0, 4, 5, 5] = .9
    fake = SimpleNamespace(inference=lambda **kwargs: maps)
    result = forward(fake, [item], tmp_path, 512, 9, None)
    assert len(result[0]["raw"]) == 1 and result[0]["raw"][0][0] == 4
    maps[1][0, 1, 5, 5] = 1.25
    with pytest.raises(ValueError, match="probabilities"):
        forward(fake, [item], tmp_path, 512, 9, None)
    with pytest.raises(ValueError, match="sample count"):
        simulate(fake, tmp_path, tmp_path/"bad", 512, 2, tmp_path/"none", 9)


def test_probe_compares_count_order_and_full_coordinates(tmp_path):
    path = tmp_path/"probe"
    path.write_bytes(b"fixture")
    decoder = Decoder(path, 640, 3)
    decoder.process = SimpleNamespace(stdin=io.BytesIO(), stdout=io.BytesIO(
        b"1 0 0.7 20 20 80 80\n0\n1 1 0.7 20 20 80 80\n1 0 0.7 20 20 82 80\n"))
    ref = [[0, .7, 20, 20, 80, 80], [1, .1, 120, 120, 160, 160]]
    decoder.verify([], ref, "one")
    assert decoder.summary()["matches"] == 1
    for expected in ("count", "class", "discrepancy"):
        with pytest.raises(ValueError, match=expected):
            decoder.verify([], ref, expected)
