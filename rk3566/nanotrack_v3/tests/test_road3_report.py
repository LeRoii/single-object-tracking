from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import report
from road3.io_utils import digest, dump


def test_parity_rejects_vacuous_or_unrelated_evidence():
    evidence = dict(matched=999, pt=1000, onnx=999, max_xywh=.01,
                    max_score=.0008, samples=64, seed=42)
    report.parity(evidence)
    for changed in (dict(matched=0, pt=0, onnx=0), dict(matched=1000),
                    dict(matched=990), dict(max_xywh=float("nan")), dict(seed=43),
                    dict(max_score=.01), dict(samples=63)):
        with pytest.raises(ValueError):
            report.parity(dict(evidence, **changed))


def test_decoder_binds_actual_probe_model_and_expected_count(tmp_path):
    probe = tmp_path/"probe"
    probe.write_text("binary")
    path = tmp_path/"cpp.json"
    dump(path, dict(binary=str(probe), binary_sha256=digest(probe), classes=3, nms=.45,
                    score=.25, side=640, samples=480, matches=800, max_score=0., max_pixels=.01,
                    backend="toolkit_in_memory", input_sha256="input", model_sha256="model"))
    def verify(model="model", matches=800, image="input"):
        return report.decoder(path, probe, 640, model, 480, matches,
                              backend="toolkit_in_memory", input_sha256=image)
    assert verify()["matches"] == 800
    for values in (dict(model="other"), dict(matches=801), dict(image="other")):
        with pytest.raises(ValueError, match="mismatched"):
            verify(**values)
    probe.write_text("updated")
    with pytest.raises(ValueError, match="binary_sha256"):
        verify()


def test_refuse_invalid_tags_and_false_boolean_matches(tmp_path):
    with pytest.raises(ValueError, match="mismatched"):
        report.require(dict(legacy=0), legacy=False)
    with pytest.raises(ValueError, match="run name"):
        report.verify(tmp_path, "../unrelated-640", "int8")
    with pytest.raises(ValueError, match="unsupported"):
        report.verify(tmp_path, "screen-640", "fp16", "data-v1")


def test_retries_pair_only_their_own_conversion(tmp_path, monkeypatch):
    tag = "detector_r1-640"
    assert report.conversion_name(tag, "fp16", 0) == tag+"-fp16"
    for retry in [1, 2]:
        def inspect(args):
            for key, precision in (("candidate", "int8"), ("floating", "fp16")):
                name = f"{tag}-{precision}-r{retry}"
                assert getattr(args, key) == tmp_path/"rknn"/name/"unmasked"
            raise RuntimeError("received correct pair")
        monkeypatch.setattr(report.evaluate, "measure", inspect)
        with pytest.raises(RuntimeError, match="correct pair"):
            report.proxy_scores(tmp_path, tag, "int8", True, retry)
    for model, precision, retry in [(tag, "onnx", 1), ("legacy", "fp16", 1),
                                    (tag, "fp16", -1), (tag, "int8", True)]:
        with pytest.raises(ValueError, match="retry"):
            report.check_cache(tmp_path, model, precision, retry)
