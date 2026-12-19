from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import json

from convert_yolov8_rk3566 import build_detector_manifest
from verify_detector_manifest import ManifestError, load_and_verify_manifest, verify_session_detector
from road3.inference import decode, expected_outputs, postprocess, preprocess
from road3.metrics import ap_summary, click_outcome, compare, evaluate, tune
from road3.predict import legacy
from road3.ptq import stratify
from road3.metrics import tune_confirmation
from road3.evaluate import verify_pair


def test_dfl_rgb_grid_and_nms():
    image = np.empty((416, 416, 3), dtype=np.uint8)
    image[:] = (5, 10, 200)
    rgb, tr = preprocess(image, 640)
    assert rgb[0, 0].tolist() == [200, 10, 5]
    heads = [np.zeros(shape, np.float32) for shape in expected_outputs(640, 3).values()]
    heads[1][0, 0, 10, 10] = .25
    heads[1][0, 0, 10, 11] = .87
    heads[1][0, 1, 11, 10] = .6
    heads[1][0, 1, 70, 70] = .25
    b, c = decode(heads, 640, 3)
    assert b.shape == (8400, 4) and b[810].tolist() == [84, 84, 120, 120]
    detections = postprocess(b, c, tr, .25)
    assert [d[0] for d in detections] == [0, 1, 1]
    assert detections[0][2] == pytest.approx(32*416/640)
    with pytest.raises(ValueError):
        decode(heads, 512, 3)
    heads[3][0, 2, 0, 0] = -1.
    with pytest.raises(ValueError):
        decode(heads, 640, 3)


def test_legacy_uses_only_predictions():
    raw = [[0, .8, 20, 0, 45, 50], [8, .7, 10, 20, 60, 65],
           [1, .9, 100, 100, 130, 130], [4, .8, 140, 0, 210, 120]]
    assert legacy(raw) == [[2, .8, 140, 0, 210, 120], [1, .7, 10, 0, 60, 65]]
    assert sorted(legacy(raw, [.75]*3)) == [raw[0], [2, .8, 140, 0, 210, 120]]


def example():
    targets = [[0, 30, 30, 62, 94], [1, 140, 100, 206, 220], [2, 300, 0, 410, 160]]
    pred = [[c, .9, *b] for c, *b in targets]
    return dict(boxes=targets, raw=pred, ignore=[])


def test_unique_click_accepts_low_roi_iou_but_grades_against_truth():
    s = example()
    target = s["boxes"][0]
    detail = {}
    assert click_outcome(target, s["raw"], [.5]*3, detail) == "seed_correct"
    assert detail["seed_iou"] == pytest.approx(.125)
    assert detail["target_iou"] == 1
    summary = evaluate([s], False, [.25]*3)
    assert summary["recall"] == [1, 1, 1]
    assert summary["clicks128"] == {"seed_correct": 3}
    assert ap_summary([s], False)["mAP50_95"] == pytest.approx(1)

    tiny = [0, .8, 42, 58, 50, 66]
    assert click_outcome(target, [tiny], [.5]*3) == "seed_wrong"
    assert click_outcome(target, [tiny], [.8]*3) == "class_unconfirmed"
    assert click_outcome(target, [tiny, *s["raw"]], [.5]*3) == "instances_ambiguous"
    assert click_outcome(target, [[0, .9, 30, 30, 46, 94]], [.5]*3) == "off_click_or_weak"


def test_match_is_one_to_one_and_checks_class_and_ignore():
    s = example()
    s["raw"][0][0] = 1
    s["raw"].extend([s["raw"][1], [2, .95, 3, 280, 105, 390]])
    s["ignore"] = [[0, 270, 110, 400]]
    m = evaluate([s], False, [.25]*3)
    assert m["tp"] == [0, 1, 1] and m["fp"] == [0, 2, 0]
    assert m["scales"]["32_63"]["confusion"][0][1] == 1
    # Wrong-class first, then the correct rider, so AP is 0, 0.5, 1.
    assert ap_summary([s], False)["mAP50_95"] == pytest.approx(.5)


def test_operating_point_and_failure():
    s = example()
    s["raw"][1][1] = .17
    s["raw"].append([0, .21, 200, 240, 270, 350])
    old = evaluate([s], False, [.25]*3)
    best = tune([s], old)
    result = evaluate([s], False, best)
    assert result["tp"] == [1, 1, 1] and result["fp"] == [0, 0, 0]
    assert compare(old, result)["checks"]["rider"]
    s["raw"][2][1] = .03
    with pytest.raises(ValueError, match="operating point"):
        tune([s], old)


def test_ptq_never_uses_review_records():
    with pytest.raises(ValueError, match="not enough"):
        stratify([dict(split="calibration")]*1500)


def test_ignore_region_and_confirmation_cannot_hide_click_competitor():
    row = dict(boxes=[[0, 70, 70, 170, 170]], ignore=[[119, 119, 250, 250]],
               raw=[[0, .94, 70, 70, 170, 170], [1, .60, 119, 119, 250, 250]])
    stats = evaluate([row], False, [.25]*3, [.50, .70, .50])
    assert stats["fp"] == [0, 0, 0] and stats["tp"] == [1, 0, 0]
    assert stats["detected_clicks"] == {"instances_ambiguous": 1}
    with pytest.raises(ValueError, match="confirmation point"):
        tune_confirmation([row], [.25]*3, stats)


def test_confirmation_grid_maximizes_correct_subject_to_error_cap():
    good = dict(boxes=[[0, 60, 60, 160, 160]], raw=[[0, .81, 60, 60, 160, 160]], ignore=[])
    wrong = dict(boxes=good["boxes"], raw=[[1, .63, 60, 60, 160, 160]], ignore=[])
    baseline = evaluate([good], False, [.25]*3)
    assert tune_confirmation([good, wrong], [.25]*3, baseline) == [.50, .65, .50]
    with pytest.raises(ValueError, match="hide"):
        tune_confirmation([good, wrong], [.51]*3, baseline)


def test_same_size_does_not_establish_quantized_pair():
    bundle = dict(input=640, outputs=6, training={"checkpoint": "pt"}, labels=["person"],
                  thresholds={}, provenance={"source_sha256": "one", "toolkit_version": "2.3.2"})
    verify_pair(bundle, bundle)
    with pytest.raises(ValueError, match="training"):
        verify_pair(bundle, dict(bundle, training={"checkpoint": "other"}))
    with pytest.raises(ValueError, match="source_sha256"):
        verify_pair(bundle, dict(bundle, provenance={"source_sha256": "two"}))


def quantized_fixture(tmp_path):
    for filename in ("input.onnx", "model.rknn", "best.pt", "data.yaml", "report.json"):
        (tmp_path/filename).write_bytes(b"fixture")
    labels = tmp_path/"labels.txt"
    labels.write_text("person\nrider\nvehicle\n")
    data = build_detector_manifest(onnx_path=tmp_path/"input.onnx", rknn_path=tmp_path/"model.rknn",
        labels_path=labels, source_url="file:///fixture", source_repository="fixture", source_commit="4"*40,
        toolkit_version="2.3.2", python_executable="/python", host_os="Linux", output_count=6,
        target_platform="rk3588", training_checkpoint=tmp_path/"best.pt", training_repository="local",
        training_commit="a"*40, training_config=tmp_path/"data.yaml", dataset_audit=tmp_path/"report.json")
    data["profile"] = "road3_v1"
    data["thresholds"] = dict(candidate=[.1, .2, .25], initialization=[.5]*3, recovery=[.25]*3)
    data["conversion"].update(quantized=True, ptq=dict(count=1000, source="train", train_sha256="b"*64,
                                                     samples_sha256="c"*64, list_sha256="d"*64))
    return data


def tensor_log(data, dtype, quantization, host=False):
    from math import prod
    api, driver = ("ONNXRuntime", "x86 CPU") if host else ("2.1.0 (fixture)", "0.9.8")
    ports = [data["input"], *data["outputs"]]
    descriptions, lines = [], []
    width = {"UINT8": 1, "INT8": 1, "FP16": 2, "FP32": 4, "FLOAT32": 4}[dtype]
    for i, port in enumerate(ports):
        shape = "x".join(map(str, port["shape"]))
        desc = f"p{i},{shape},{dtype},{port['layout']},bytes={prod(port['shape'])*width}"
        descriptions.append(desc)
        direction = "output" if i else "input"
        lines.append(f"YOLO_RKNN_TENSOR direction={direction} index={max(0, i-1)} "
                     f"description={desc} {quantization}")
    quantized = int(data["conversion"]["quantized"])
    lines.append(f"YOLO_RKNN_MODEL path=fixture api={api} driver={driver} target=rk3588 "
                 f"quantized={quantized} outputs={len(ports)-1}")
    detector = dict(rknn_api_version=api, rknn_driver_version=driver,
                    input_tensor_description=descriptions[0], output_tensor_descriptions=descriptions[1:])
    return detector, "\n".join(lines)


@pytest.mark.parametrize("dtype,quantized,quantization", [
    ("FP16", False, "qnt=AFFINE zp=0 scale=1"),
    ("FP32", False, "qnt=NONE zp=0 scale=0"),
    ("INT8", True, "qnt=AFFINE zp=-128 scale=0.00392"),
    ("UINT8", True, "qnt=AFFINE zp=255 scale=0.00392"),
])
def test_tensor_session_identity(tmp_path, dtype, quantized, quantization):
    data = quantized_fixture(tmp_path)
    data["conversion"]["quantized"] = quantized
    detector, log = tensor_log(data, dtype, quantization)
    verify_session_detector(data, detector, log)
    for wrong in (log.split("\n", 1)[-1], log.replace("index=1", "index=2", 1),
                  log.replace("target=rk3588", "target=rk3566"), log+"\n"+log):
        with pytest.raises(ManifestError):
            verify_session_detector(data, detector, wrong)
    for field, value in (("layout", "NHWC"), ("shape", [1, 10, 80, 80])):
        bad = dict(data, outputs=[dict(data["outputs"][0], **{field: value}), *data["outputs"][1:]])
        with pytest.raises(ManifestError, match="dimensions"):
            verify_session_detector(bad, detector, log)
    with pytest.raises(ManifestError, match="simulated"):
        verify_session_detector(data, dict(detector, rknn_api_version="mock-api"), log)


@pytest.mark.parametrize("dtype,quantized,quantization", [
    ("FP16", False, "qnt=AFFINE zp=1 scale=1"),
    ("FP16", False, "qnt=AFFINE zp=0 scale=0.5"),
    ("FP16", True, "qnt=AFFINE zp=0 scale=1"),
    ("INT8", True, "qnt=AFFINE zp=128 scale=1"),
    ("INT8", True, "qnt=AFFINE zp=0 scale=nan"),
    ("INT8", True, "qnt=AFFINE zp=0 scale=0"),
    ("UINT8", True, "qnt=AFFINE zp=-1 scale=1"),
    ("UINT8", True, "qnt=NONE zp=0 scale=1"),
    ("INT8", False, "qnt=AFFINE zp=0 scale=1"),
])
def test_tensor_session_rejects_physical_port_mismatch(tmp_path, dtype, quantized, quantization):
    data = quantized_fixture(tmp_path)
    data["conversion"]["quantized"] = quantized
    with pytest.raises(ManifestError):
        verify_session_detector(data, *tensor_log(data, dtype, quantization))


def test_tensor_session_host_only(tmp_path):
    data = quantized_fixture(tmp_path)
    data.update(host_execution_backend="ONNX Runtime CPU", reference_rknn_sha256="e"*64)
    data["conversion"]["quantized"] = False
    data["artifact"]["file"] = "input.onnx"
    detector, log = tensor_log(data, "FLOAT32", "qnt=NONE zp=0 scale=1", host=True)
    verify_session_detector(data, detector, log, host=True)
    with pytest.raises(ManifestError, match="simulated"):
        verify_session_detector(data, detector, log)
    with pytest.raises(ManifestError, match="hexadecimal"):
        verify_session_detector(dict(data, reference_rknn_sha256=" "+"a"*63), detector, log, host=True)
    data["provenance"]["source_sha256"] = "d"*64
    with pytest.raises(ManifestError, match="ONNX bridge"):
        verify_session_detector(data, detector, log, host=True)


def test_staging_checks_exact_bundle_and_omits_training_files(tmp_path):
    from road3.stage import stage
    from road3.io_utils import digest

    data = quantized_fixture(tmp_path)
    manifest = tmp_path/"detector-manifest.json"
    target = tmp_path/"debug"
    manifest.write_text(json.dumps(data))
    with pytest.raises(ValueError, match="floors"):
        stage(tmp_path, target)
    data["thresholds"]["candidate"] = [.25]*3
    manifest.write_text(json.dumps(data))
    with pytest.raises(ValueError, match="baseline"):
        stage(tmp_path, target, True)
    result = stage(tmp_path, target)
    assert result["manifest"] == digest(manifest)
    assert result["model"] == digest(target/"model.rknn")
    assert {p.name for p in target.iterdir()} == {
        "detector-manifest.json", "model.rknn", "labels.txt", "detector.conf", "SHA256SUMS"}
    for line in (target/"SHA256SUMS").read_text().splitlines():
        sha, relative = line.split("  ")
        assert digest(target/relative) == sha
    config = (target/"detector.conf").read_text().splitlines()
    assert "detector_class_id=-1" in config and "detector_model=model.rknn" in config
    with pytest.raises(FileExistsError):
        stage(tmp_path, target)
    (tmp_path/"model.rknn").write_bytes(b"changed")
    with pytest.raises(ManifestError, match="SHA-256"):
        stage(tmp_path, tmp_path/"altered")


def staged_fixture(tmp_path):
    import struct
    from road3.io_utils import digest

    info = quantized_fixture(tmp_path)
    info["thresholds"]["candidate"] = [.25]*3
    model = tmp_path/"model.rknn"
    ports = [dict(name="images", shape=[1, 3, 640, 640]), *info["outputs"]]
    metadata = dict(target_platform=["rk3588"], network_platform="ONNX", version="2.3.2",
                    input_num=1, output_num=6, norm_tensor_num=7, norm_tensor=[], graph=[])
    for i, port in enumerate(ports):
        metadata["norm_tensor"].append(dict(tensor_id=i, dim_num=4, size=port["shape"],
            url=port["name"], dtype=dict(qnt_method="layer", qnt_type="int8", vx_type="int8")))
        metadata["graph"].append(dict(left="output" if i else "input", left_tensor_id=max(0, i-1),
                                      right="norm_tensor", right_tensor_id=i))
    tail = json.dumps(metadata).encode()
    model.write_bytes(struct.pack("<8sQQ40x", b"RKNN", 6, 1) + b"x" + struct.pack("<Q", len(tail)) + tail)
    info["artifact"].update(sha256=digest(model), size_bytes=model.stat().st_size)
    (tmp_path/"detector-manifest.json").write_text(json.dumps(info))
    return info


def test_staged_static_metadata_and_unexpected_files(tmp_path):
    from road3.io_utils import digest
    from road3.stage import stage, embedded
    info = staged_fixture(tmp_path)
    model = tmp_path/"model.rknn"
    out = tmp_path/"debug"
    identity = stage(tmp_path, out)
    verified = stage(tmp_path, out, check_only=True)
    assert verified.pop("embedded") and verified == identity
    (out/"other.txt").write_text("old release")
    with pytest.raises(ValueError, match="unexpected staged"):
        stage(tmp_path, out, check_only=True)
    (out/"other.txt").unlink()
    sums = out/"SHA256SUMS"
    sums.write_bytes(sums.read_bytes().split(b"\n", 1)[1])
    with pytest.raises(ValueError, match="checksum"):
        stage(tmp_path, out, check_only=True)
    (out/"detector.conf").write_text("detector_class_id=0")
    with pytest.raises(ValueError, match="configuration"):
        stage(tmp_path, out, check_only=True)
    info["conversion"]["quantized"] = False
    with pytest.raises(ValueError, match="RKNN port 0"):
        embedded(model, info)
    info["conversion"]["quantized"] = True
    info["outputs"][1]["name"] = "other"
    with pytest.raises(ValueError, match="RKNN port 2"):
        embedded(model, info)
    model.write_bytes(model.read_bytes()[:-1])
    with pytest.raises(ValueError, match="length"):
        embedded(model, info)


def test_staged_tracking_thresholds(tmp_path):
    path = tmp_path/"detector-manifest.json"
    info = staged_fixture(tmp_path)
    t = info["thresholds"]

    def verify():
        path.write_text(json.dumps(info))
        return load_and_verify_manifest(path, expected_target="rk3588")

    t["assistance"] = [.25, .25, .30]
    with pytest.raises(ManifestError, match="incomplete"):
        verify()
    t["recovery_strong"] = [.40, .50, .60]
    assert verify()["thresholds"] == t
    t["recovery_strong"][1] = t["recovery"][1]
    with pytest.raises(ManifestError, match="strong"):
        verify()
    t["recovery_strong"][1] = .50
    t["assistance"] = [.25, .25]
    with pytest.raises(ManifestError, match="assistance"):
        verify()


def test_quantized_explicit_profile_and_provenance(tmp_path):
    path = tmp_path/"manifest.json"
    data = quantized_fixture(tmp_path)

    def verify():
        path.write_text(json.dumps(data))
        return load_and_verify_manifest(path, expected_target="rk3588")

    assert verify()["profile"] == "road3_v1"
    data["thresholds"]["candidate"][1] = .51
    with pytest.raises(ManifestError, match="candidate"):
        verify()
    data["thresholds"]["candidate"][1] = .20
    data["thresholds"]["recovery"][1] = .1
    with pytest.raises(ManifestError, match="recovery"):
        verify()
    data["thresholds"]["recovery"][1] = .35
    data["conversion"]["ptq"]["source"] = "proxy"
    with pytest.raises(ManifestError, match="training"):
        verify()
    data["conversion"]["ptq"]["source"] = "train"
    data["profile"] = "legacy"
    with pytest.raises(ManifestError, match="profile"):
        verify()
    data.pop("profile")
    with pytest.raises(ManifestError, match="quantized"):
        verify()


def test_reviewed_stage_requires_replay_and_explicit_pin(tmp_path, monkeypatch):
    from road3 import clicks, evaluate
    from road3.benchmark import verify_bundle
    from road3.io_utils import digest
    from road3.stage import stage

    staged_fixture(tmp_path)
    target, cal = tmp_path/"debug", tmp_path/"op.json"
    manifest = tmp_path/"detector-manifest.json"
    source_sha = digest(manifest)
    opts = dict(review_root=tmp_path, calibration=cal, click_probe=tmp_path/"probe")
    with pytest.raises(ValueError, match="click probe"):
        stage(tmp_path, target, calibration=cal)
    cal.write_text(json.dumps(dict(split="proxy", human_truth=False)))
    with pytest.raises(ValueError, match="replayable calibration"):
        stage(tmp_path, target, **opts)
    meta = dict(backend="toolkit_in_memory", legacy=False, model=str(tmp_path/"model.rknn"),
                model_sha256=digest(tmp_path/"model.rknn"))
    outcomes = dict(seed_correct=57, seed_wrong=1)
    row = dict(identity=meta, floors=[.10, .18, .35], confirm=[.55, .65, .50],
               clicks128=dict(outcomes, detector_miss=1))
    op = dict(candidate=row, truth_sha256="b"*64, calibration_inputs=dict(candidate="cache"))
    probe = dict(python=outcomes, clicks=58, mismatches=[], binary_sha256="c"*64)
    monkeypatch.setattr(evaluate, "replay_calibration", lambda root, report: report)
    monkeypatch.setattr(evaluate, "truth", lambda *a: ([], "a"*64, "b"*64))
    monkeypatch.setattr(evaluate, "aligned", lambda *a: ([{}]*300, meta))
    monkeypatch.setattr(clicks, "replay", lambda *a: probe)
    cal.write_text(json.dumps(op))
    with pytest.raises(ValueError, match="paired FP16"):
        stage(tmp_path, target, **opts)
    op["floating"] = {}
    for field, value in (("backend", "onnx"), ("legacy", True), ("model_sha256", "2"*64)):
        old = meta[field]
        meta[field] = value
        cal.write_text(json.dumps(op))
        with pytest.raises(ValueError, match="match this RKNN"):
            stage(tmp_path, target, **opts)
        meta[field] = old
    cal.write_text(json.dumps(op))
    for field, value in (("mismatches", ["bad"]), ("python", {}), ("clicks", 1)):
        old = probe[field]
        probe[field] = value
        with pytest.raises(ValueError, match="click decisions"):
            stage(tmp_path, target, **opts)
        probe[field] = old
    assert not target.exists()
    result = stage(tmp_path, target, **opts)
    checked = stage(tmp_path, target, check_only=True, **opts)
    assert checked.pop("embedded") and checked == result
    assert digest(manifest) == source_sha != result["manifest"]
    staged = target/manifest.name
    doc = json.loads(staged.read_text())
    assert doc["thresholds"] == dict(candidate=row["floors"], initialization=row["confirm"],
                                     recovery=[.25]*3)
    assert doc["calibrated"] is False
    assert doc["reviewed_operating_point"]["report_sha256"] == digest(cal)
    assert doc["reviewed_operating_point"]["source_manifest_sha256"] == source_sha
    with pytest.raises(ValueError, match="default floors"):
        verify_bundle(target, False)
    with pytest.raises(ValueError, match="reviewed"):
        verify_bundle(target, False, reviewed_manifest_sha256=source_sha)
    doc["thresholds"]["recovery"][0] = .30
    staged.write_text(json.dumps(doc))
    with pytest.raises(ValueError, match="reviewed"):
        verify_bundle(target, False, reviewed_manifest_sha256=digest(staged))
