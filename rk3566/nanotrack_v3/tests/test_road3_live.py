from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from argparse import Namespace
from hashlib import sha256
from io import BytesIO, StringIO

from road3 import live
from road3.io_utils import write_rows


@pytest.mark.parametrize("header", [
    b"SIM_REQUEST 0 0 0 1", b"SIM_REQUEST 0 -1 0 2", b"SIM_REQUEST 0 1 665 2",
    b"SIM_REQUEST 1 1 1 2", b"SIM_REQUEST 271 0 0 1", b"SIM_REQUEST 0 0 0 0",
    b"SIM_REQUEST 0 0 0", b"SIM_REQUEST 0 0 1505 2", b"SIM_REQUEST -1 0 0 2",
])
def test_bad_initial_request(header):
    with pytest.raises(ValueError):
        live.parse_request(header, -1)


def test_frame_order_and_purpose():
    assert live.parse_request(b"SIM_REQUEST 0 1504 664 2", -1)["frame"] == 0
    assert live.parse_request(b"SIM_REQUEST 270 1504 664 3", 1)["purpose"] == 3
    for header in (b"SIM_REQUEST 50 0 0 1", b"SIM_REQUEST 51 0 0 2", b"SIM_REQUEST 51 0 0 6"):
        with pytest.raises(ValueError):
            live.parse_request(header, 50)


@pytest.mark.parametrize("side,classes,count", [(416, 3, 6), (512, 3, 6), (640, 3, 6), (640, 9, 9)])
def test_fixed_logical_float_maps(side, classes, count):
    dims = live.expected_outputs(side, classes, count)
    raw = [np.zeros(shape, np.float32) for shape in dims.values()]
    raw[0].flat[0] = -100
    raw[1].flat[0] = 1.000001
    data = np.frombuffer(live.output_bytes(raw, side, classes), dtype="=f4")
    assert data.size == sum(a.size for a in raw)
    assert data[0] == -100 and data[raw[0].size] == 1.
    for bad in (raw[:-1], raw[::-1], None):
        with pytest.raises(ValueError):
            live.output_bytes(bad, side, classes)
    raw[1].flat[0] = 1.1
    with pytest.raises(ValueError, match="probabilities"):
        live.output_bytes(raw, side, classes)
    raw[0].flat[0] = np.nan
    with pytest.raises(ValueError, match="simulated"):
        live.output_bytes(raw, side, classes)


def test_simulator_uses_only_packed_rgb_and_counts_requests(tmp_path):
    rgb = np.arange(512*512*3, dtype=np.uint8).reshape(1, 512, 512, 3)
    def inference(inputs, data_format):
        assert data_format == ["nhwc"] and len(inputs) == 1
        np.testing.assert_array_equal(inputs[0], rgb)
        return [np.zeros(shape, np.float32) for shape in live.expected_outputs(512, 3).values()]

    model = tmp_path/"weights"
    model.write_bytes(b"fake")
    session = live.Live(Namespace(inference=inference), model, 512, 3)
    marker = "HOST_TOOLKIT in_memory=1 side=512 classes=3"
    header = b"SIM_REQUEST 0 10 15 2\n"
    child = Namespace(stdout=BytesIO(marker.encode()+b"\n"+header+rgb.tobytes()), stdin=BytesIO())
    log = StringIO()
    result = session.exchange(child, log)
    assert log.getvalue().splitlines() == [marker]
    assert result == [dict(frame=0, x=10, y=15, purpose=2, input_sha256=sha256(rgb).hexdigest(),
                           output_sha256=sha256(child.stdin.getvalue()).hexdigest())]
    write_rows(tmp_path/"requests.jsonl", result)
    def check(n, y):
        return session.check(tmp_path, [marker], dict(submitted=n), dict(roi=[10, y, 416, 416]))
    assert check(1, 15) == live.digest(tmp_path/"requests.jsonl")
    for args in [(2, 15), (1, 10)]:
        with pytest.raises(ValueError, match="requests"):
            check(*args)
    child.stdout = BytesIO(header+b"short")
    with pytest.raises(ValueError, match="incomplete RGB"):
        session.exchange(child, log)


def test_rebuild_pixels_from_original_video(tmp_path, monkeypatch):
    image = np.zeros((1080, 1920, 3), np.uint8)
    image[:416, :416] = [5, 6, 7]
    rgb = live.preprocess(image[:416, :416], 512)[0]
    (tmp_path/"car_001").mkdir()
    write_rows(tmp_path/"car_001"/"requests.jsonl", [dict(frame=0, x=0, y=0, input_sha256=sha256(rgb).hexdigest())])
    monkeypatch.setattr(live.replay, "TARGETS", ["car_001"])
    def source(path):
        it = iter(range(272))
        return Namespace(read=lambda: (next(it) < 271, image), release=lambda: None)
    monkeypatch.setattr(live.cv2, "VideoCapture", source)
    assert live.verify_pixels("test", tmp_path, 512) == 1
    image[50, 50] = 0
    with pytest.raises(ValueError, match="RGB bytes"):
        live.verify_pixels("test", tmp_path, 512)


def test_needs_matched_baseline_and_no_review():
    args = Namespace(loop_binary=None, loop_tracker=None, loop_controller=None, loop_root=None,
                     loop_baseline=None)
    assert not live.options(args, False)
    args.loop_controller = "cfg"
    with pytest.raises(ValueError):
        live.options(args, True)
    args.loop_binary = args.loop_tracker = args.loop_root = "x"
    assert live.options(args, True)
    with pytest.raises(ValueError):
        live.options(args, False)
    args.loop_baseline = "base"
    assert live.options(args, False)
    with pytest.raises(ValueError):
        live.options(args, True)
    args.review = "review"
    with pytest.raises(ValueError):
        live.options(args, False)
