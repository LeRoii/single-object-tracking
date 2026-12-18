from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from argparse import Namespace
from road3.crossover import FIELDS, Split, check_requests, first_difference


@pytest.mark.parametrize("init,later", [("fp16", "fp16"), ("onnx", "onnx"),
                                       ("onnx", "fp16"), ("fp16", "onnx")])
def test_detector_choice_changes_only_after_first_request(init, later):
    image = np.arange(12, dtype=np.uint8).reshape(1, 2, 2, 3)

    def infer(inputs, data_format):
        assert inputs[0] is image and data_format == ["nhwc"]
        return "fp16"

    def onnx(outputs, feeds):
        assert outputs is None
        np.testing.assert_array_equal(feeds["images"], image.transpose(0, 3, 1, 2).astype(np.float32)/255.)
        return "onnx"

    graph = Namespace(name="images", session=Namespace(run=onnx))
    switch = Split(Namespace(inference=infer), graph, init, later)
    assert [switch.inference([image], ["nhwc"]) for _ in range(4)] == [init, later, later, later]


def test_paired_trace_first_difference():
    ref = [dict(dict.fromkeys(FIELDS, "0"), frame_id=str(i)) for i in range(5)]
    changed = [dict(r, tracker_ms="1") for r in ref]
    assert first_difference(ref, changed) == {}
    changed[1].update(tracking_x="0.000001")
    changed[3].update(tracking_x="5", observation_valid="1")
    assert first_difference(ref, changed) == {"tracking_x": 1, "observation_valid": 3}
    with pytest.raises(ValueError):
        first_difference(ref, changed[:-1])
    with pytest.raises(ValueError):
        first_difference(ref, changed[::-1])


def test_crossover_uses_common_inputs_only_after_initialization():
    def response(i, method):
        return dict(input_sha256=str(i), output_sha256=method+str(i))

    traces = {x+"_"+y: [response(0, x), response(1, y), response(2 if x == y else 3, y)]
              for x in ("onnx", "fp16") for y in ("onnx", "fp16")}
    check_requests(traces)
    for frame, message in ((0, "wrong initial"), (1, "detector switch")):
        wrong = traces["fp16_onnx"].copy()
        wrong[frame] = response(frame, "wrong")
        with pytest.raises(ValueError, match=message):
            check_requests(dict(traces, fp16_onnx=wrong))
    with pytest.raises(ValueError, match="shared pixels"):
        check_requests(dict(traces, onnx_fp16=[response(0, "onnx"), response(4, "fp16")]))
