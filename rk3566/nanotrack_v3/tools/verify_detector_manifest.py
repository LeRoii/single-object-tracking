#!/usr/bin/env python3
"""Validate a YOLOv8 detector manifest and artifact identities."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
from pathlib import Path
from typing import Any, Dict, Iterable, Optional

from rknn_targets import SUPPORTED_RKNN_TARGETS, require_supported_target


class ManifestError(ValueError):
    """The detector manifest or one of its referenced artifacts is invalid."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _require_mapping(value: Any, name: str) -> Dict[str, Any]:
    if not isinstance(value, dict):
        raise ManifestError(f"{name} must be a JSON object")
    return value


def _require_keys(value: Dict[str, Any], keys: Iterable[str], name: str) -> None:
    for key in keys:
        if key not in value:
            raise ManifestError(f"{name} is missing required key: {key}")


def _require_sha256(value: Any, name: str) -> str:
    if not isinstance(value, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", value):
        raise ManifestError(f"{name} must be 64 hexadecimal characters")
    return value.lower()


def _artifact_path(manifest_path: Path, declared: Any, override: Optional[Path], name: str) -> Path:
    if override is not None:
        return Path(override)
    if not isinstance(declared, str) or not declared:
        raise ManifestError(f"{name} file must be a non-empty path")
    return manifest_path.parent / declared


def _verify_file(path: Path, expected_hash: Any, name: str, size: Optional[Any] = None) -> None:
    if not path.is_file():
        raise ManifestError(f"{name} file does not exist: {path}")
    expected = _require_sha256(expected_hash, f"{name} SHA-256")
    actual = sha256_file(path)
    if actual != expected:
        raise ManifestError(
            f"{name} SHA-256 mismatch: expected {expected}, actual {actual}"
        )
    if size is not None:
        if not isinstance(size, int) or isinstance(size, bool) or size < 0:
            raise ManifestError(f"{name} size_bytes must be a non-negative integer")
        actual_size = path.stat().st_size
        if actual_size != size:
            raise ManifestError(
                f"{name} size mismatch: expected {size}, actual {actual_size}"
            )


def _validate_provenance(provenance: Dict[str, Any]) -> None:
    required = (
        "source_file",
        "source_size_bytes",
        "source_url",
        "source_repository",
        "source_commit",
        "source_sha256",
        "toolkit_version",
        "python_executable",
        "host_os",
    )
    _require_keys(provenance, required, "provenance")
    for key in required:
        if key == "source_size_bytes":
            continue
        if not isinstance(provenance[key], str) or not provenance[key]:
            raise ManifestError(f"provenance.{key} must be a non-empty string")
    if (
        not isinstance(provenance["source_size_bytes"], int)
        or isinstance(provenance["source_size_bytes"], bool)
        or provenance["source_size_bytes"] <= 0
    ):
        raise ManifestError("provenance.source_size_bytes must be a positive integer")
    _require_sha256(provenance["source_sha256"], "provenance.source_sha256")


def _validate_training_artifact(value: Any, name: str) -> None:
    artifact = _require_mapping(value, name)
    _require_keys(artifact, ("file", "size_bytes", "sha256"), name)
    if not isinstance(artifact["file"], str) or not artifact["file"]:
        raise ManifestError(f"{name}.file must be a non-empty string")
    if (
        not isinstance(artifact["size_bytes"], int)
        or isinstance(artifact["size_bytes"], bool)
        or artifact["size_bytes"] <= 0
    ):
        raise ManifestError(f"{name}.size_bytes must be a positive integer")
    _require_sha256(artifact["sha256"], f"{name}.sha256")


def _validate_training(value: Any) -> None:
    training = _require_mapping(value, "training")
    _require_keys(
        training,
        ("checkpoint", "repository", "config", "dataset_audit"),
        "training",
    )
    _validate_training_artifact(training["checkpoint"], "training.checkpoint")
    _validate_training_artifact(training["config"], "training.config")
    _validate_training_artifact(training["dataset_audit"], "training.dataset_audit")
    if "selection_sha256" in training:
        _require_sha256(training["selection_sha256"], "training.selection_sha256")
    repository = _require_mapping(training["repository"], "training.repository")
    _require_keys(repository, ("url", "commit"), "training.repository")
    if not isinstance(repository["url"], str) or not repository["url"]:
        raise ManifestError("training.repository.url must be a non-empty string")
    if not isinstance(repository["commit"], str) or len(repository["commit"]) != 40:
        raise ManifestError("training.repository.commit must contain 40 characters")
    try:
        int(repository["commit"], 16)
    except ValueError as error:
        raise ManifestError("training.repository.commit must be hexadecimal") from error


def _validate_input(input_tensor: Dict[str, Any]) -> int:
    _require_keys(
        input_tensor,
        ("name", "shape", "dtype", "layout", "color_order", "pad_value"),
        "input",
    )
    shape = input_tensor["shape"]
    if (not isinstance(shape, list) or len(shape) != 4 or
            shape[0] != 1 or shape[3] != 3 or
            not isinstance(shape[1], int) or isinstance(shape[1], bool) or
            shape[1] < 32 or shape[1] % 32 or shape[2] != shape[1]):
        raise ManifestError("input shape must be square NHWC with side divisible by 32")
    if input_tensor["dtype"] != "uint8":
        raise ManifestError("input dtype must be uint8")
    if input_tensor["layout"] != "NHWC":
        raise ManifestError("input layout must be NHWC")
    if input_tensor["color_order"] != "RGB":
        raise ManifestError("input color_order must be RGB")
    if input_tensor["pad_value"] != 114:
        raise ManifestError("input pad_value must be 114")
    return shape[1]


def _expected_roles(include_score_sum: bool) -> list[str]:
    roles = []
    for stride in (8, 16, 32):
        roles.extend((f"box_s{stride}", f"class_s{stride}"))
        if include_score_sum:
            roles.append(f"score_sum_s{stride}")
    return roles


def _validate_outputs(outputs: Any, class_count: int, dfl_bins: int,
                      input_size: int) -> None:
    if not isinstance(outputs, list) or len(outputs) not in (6, 9):
        raise ManifestError("outputs must declare exactly six or nine tensors")
    roles = []
    for index, value in enumerate(outputs):
        tensor = _require_mapping(value, f"outputs[{index}]")
        _require_keys(tensor, ("name", "role", "shape", "dtype", "layout"), f"outputs[{index}]")
        role = tensor["role"]
        if not isinstance(role, str):
            raise ManifestError(f"outputs[{index}].role must be a string")
        roles.append(role)
        if tensor["layout"] != "NCHW":
            raise ManifestError("output layout must be NCHW")
        if tensor["dtype"] not in ("float32", "int8"):
            raise ManifestError("output dtype must be float32 or int8")

    expected = _expected_roles(len(outputs) == 9)
    if roles != expected:
        raise ManifestError(f"output roles must be exactly: {', '.join(expected)}")

    for tensor in outputs:
        role = tensor["role"]
        stride = int(role.rsplit("s", 1)[1])
        grid = input_size // stride
        if role.startswith("box_"):
            channels = 4 * dfl_bins
        elif role.startswith("class_"):
            channels = class_count
        else:
            channels = 1
        expected_shape = [1, channels, grid, grid]
        if tensor["shape"] != expected_shape:
            raise ManifestError(
                f"{role} shape must be {expected_shape}, got {tensor['shape']}"
            )


def load_and_verify_manifest(
    manifest_path: Path,
    model_path: Optional[Path] = None,
    labels_path: Optional[Path] = None,
    expected_target: Optional[str] = None,
) -> Dict[str, Any]:
    manifest_path = Path(manifest_path)
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ManifestError(f"cannot read manifest JSON {manifest_path}: {error}") from error
    manifest = _require_mapping(manifest, "manifest")
    _require_keys(
        manifest,
        (
            "schema_version",
            "artifact",
            "labels",
            "provenance",
            "conversion",
            "input",
            "outputs",
            "class_count",
            "dfl_bins",
            "calibrated",
            "deployment_status",
        ),
        "manifest",
    )
    if manifest["schema_version"] != 1:
        raise ManifestError("schema_version must be 1")
    if manifest["calibrated"] is not False:
        raise ManifestError("calibrated must be false for bring-up thresholds")
    if manifest["deployment_status"] != "function_only_board_unverified":
        raise ManifestError(
            "deployment_status must be function_only_board_unverified"
        )

    artifact = _require_mapping(manifest["artifact"], "artifact")
    labels = _require_mapping(manifest["labels"], "labels")
    provenance = _require_mapping(manifest["provenance"], "provenance")
    conversion = _require_mapping(manifest["conversion"], "conversion")
    input_tensor = _require_mapping(manifest["input"], "input")
    _require_keys(artifact, ("file", "size_bytes", "sha256"), "artifact")
    _require_keys(labels, ("file", "count", "sha256"), "labels")
    _require_keys(
        conversion,
        ("target_platform", "quantized", "mean_values", "std_values"),
        "conversion",
    )

    _validate_provenance(provenance)
    if "training" in manifest:
        _validate_training(manifest["training"])
    try:
        actual_target = require_supported_target(conversion["target_platform"])
        if expected_target is not None:
            expected_target = require_supported_target(expected_target)
    except ValueError as error:
        raise ManifestError(f"conversion.target_platform {error}") from error
    if expected_target is not None and actual_target != expected_target:
        raise ManifestError(
            f"conversion target mismatch: expected {expected_target}, got {actual_target}"
        )
    road3 = manifest.get("profile") == "road3_v1"
    if "profile" in manifest and not road3:
        raise ManifestError("unknown detector profile")
    if not isinstance(conversion["quantized"], bool) or (conversion["quantized"] and not road3):
        raise ManifestError("conversion.quantized requires the Road3 profile")
    if conversion["quantized"]:
        ptq = _require_mapping(conversion.get("ptq"), "conversion.ptq")
        _require_keys(ptq, ("count", "source", "train_sha256", "samples_sha256", "list_sha256"),
                      "conversion.ptq")
        if type(ptq["count"]) is not int or ptq["count"] != 1000 or ptq["source"] != "train":
            raise ManifestError("conversion.ptq requires 1000 training samples")
        for key in ("train_sha256", "samples_sha256", "list_sha256"):
            _require_sha256(ptq[key], "conversion.ptq."+key)
    elif "ptq" in conversion:
        raise ManifestError("PTQ metadata requires a quantized model")
    if conversion["mean_values"] != [[0.0, 0.0, 0.0]]:
        raise ManifestError("conversion.mean_values must be [[0, 0, 0]]")
    if conversion["std_values"] != [[255.0, 255.0, 255.0]]:
        raise ManifestError("conversion.std_values must be [[255, 255, 255]]")
    input_size = _validate_input(input_tensor)

    class_count = manifest["class_count"]
    dfl_bins = manifest["dfl_bins"]
    if not isinstance(class_count, int) or isinstance(class_count, bool) or class_count <= 0:
        raise ManifestError("class_count must be a positive integer")
    if not isinstance(dfl_bins, int) or isinstance(dfl_bins, bool) or dfl_bins <= 1:
        raise ManifestError("dfl_bins must be an integer greater than one")
    if labels["count"] != class_count:
        raise ManifestError("labels count must equal class_count")
    _validate_outputs(manifest["outputs"], class_count, dfl_bins, input_size)

    resolved_model = _artifact_path(manifest_path, artifact["file"], model_path, "model")
    resolved_labels = _artifact_path(manifest_path, labels["file"], labels_path, "labels")
    _verify_file(resolved_model, artifact["sha256"], "model", artifact["size_bytes"])
    _verify_file(resolved_labels, labels["sha256"], "labels")
    try:
        names = resolved_labels.read_text(encoding="utf-8").splitlines()
        label_count = sum(bool(s) for s in names)
    except (OSError, UnicodeError) as error:
        raise ManifestError(f"cannot read labels file {resolved_labels}: {error}") from error
    if label_count != class_count:
        raise ManifestError(
            f"labels file contains {label_count} non-empty lines, expected {class_count}"
        )
    if road3:
        thresholds = _require_mapping(manifest.get("thresholds"), "thresholds")
        stages = {"candidate": .001, "initialization": .50, "recovery": .25}
        if "assistance" in thresholds or "recovery_strong" in thresholds:
            stages.update(assistance=.001, recovery_strong=.25)
        if set(thresholds) != set(stages):
            raise ManifestError("unexpected or incomplete Road3 thresholds")
        for stage, floor in stages.items():
            values = thresholds.get(stage)
            if (not isinstance(values, list) or len(values) != 3 or
                    any(type(v) not in (float, int) or not math.isfinite(v) or not floor <= v < 1
                        or (stage == "candidate" and v > .50)
                        for v in values)):
                raise ManifestError(f"invalid Road3 thresholds for {stage}")
        if "recovery_strong" in stages and any(
                high <= low for low, high in zip(thresholds["recovery"], thresholds["recovery_strong"])):
            raise ManifestError("strong recovery threshold must exceed weak threshold")
        if (actual_target != "rk3588" or input_size not in (416, 512, 640) or dfl_bins != 16
                or names != ["person", "rider", "vehicle"] or "training" not in manifest
                or len(manifest["outputs"]) != 6
                or any(t["dtype"] != "float32" or t["name"] != t["role"]
                       for t in manifest["outputs"])):
            raise ManifestError("Road3 requires RK3588, exact labels, training and six float views")
    elif names == ["person", "rider", "vehicle"] or "thresholds" in manifest:
        raise ManifestError("Road3 labels require the road3_v1 profile")
    return manifest


def verify_session_detector(manifest, detector, log, host=False):
    """Bind telemetry to the manifest and RKNN's physical, pre-dequantization ports."""
    quantized = manifest["conversion"]["quantized"]
    if host:
        if (manifest.get("host_execution_backend") != "ONNX Runtime CPU" or quantized
                or manifest["artifact"]["sha256"] != manifest["provenance"]["source_sha256"]
                or not manifest["artifact"]["file"].endswith(".onnx")
                or detector["rknn_api_version"] != "ONNXRuntime"
                or detector["rknn_driver_version"] != "x86 CPU"):
            raise ManifestError("expected the host-only ONNX bridge")
        _require_sha256(manifest.get("reference_rknn_sha256"), "reference RKNN")
    elif ("host_execution_backend" in manifest or "reference_rknn_sha256" in manifest
          or not manifest["artifact"]["file"].endswith(".rknn")
          or detector["rknn_api_version"] in {"ONNXRuntime", "mock-api"}
          or detector["rknn_driver_version"] in {"x86 CPU", "mock-driver"}):
        raise ManifestError("host or simulated detector cannot be board evidence")

    model = [s for s in log.splitlines() if s.startswith("YOLO_RKNN_MODEL ")]
    suffix = (f" api={detector['rknn_api_version']} driver={detector['rknn_driver_version']}"
              f" target={manifest['conversion']['target_platform']} quantized={int(quantized)}"
              f" outputs={len(manifest['outputs'])}")
    if len(model) != 1 or not model[0].endswith(suffix):
        raise ManifestError("wrong detector runtime or precision in run log")
    tensors = [s for s in log.splitlines() if s.startswith("YOLO_RKNN_TENSOR ")]
    descriptions = [detector["input_tensor_description"], *detector["output_tensor_descriptions"]]
    ports = [manifest["input"], *manifest["outputs"]]
    if len(ports) != len(tensors) or len(ports) != len(descriptions):
        raise ManifestError("incomplete detector tensor list")
    for i, (tensor, description, spec) in enumerate(zip(tensors, descriptions, ports)):
        direction = "output" if i else "input"
        prefix = f"YOLO_RKNN_TENSOR direction={direction} index={max(i-1, 0)} description={description} "
        if not tensor.startswith(prefix):
            raise ManifestError("inconsistent detector tensor description or order")
        try:
            _, shape, dtype, layout, size = description.rsplit(",", 4)
            qnt, zp, scale = tensor[len(prefix):].split()
            if not qnt.startswith("qnt=") or not zp.startswith("zp=") or not scale.startswith("scale="):
                raise ValueError("missing quantization metadata")
            zero, factor = int(zp[3:]), float(scale[6:])
        except (ValueError, AttributeError) as exc:
            raise ManifestError("malformed detector tensor") from exc
        if quantized:
            low = -128 if dtype == "INT8" else 0
            if (dtype not in ("INT8", "UINT8") or qnt != "qnt=AFFINE"
                    or not low <= zero < low+256 or not math.isfinite(factor) or factor <= 0):
                raise ManifestError("invalid affine quantization parameters")
            width = 1
        else:
            identity = not host and qnt == "qnt=AFFINE" and zero == 0 and factor == 1.
            if (dtype not in (("FLOAT32",) if host else ("FP16", "FP32"))
                    or (qnt != "qnt=NONE" and not identity)):
                raise ManifestError("unexpected floating tensor")
            width = 2 if dtype == "FP16" else 4
        if (shape != "x".join(map(str, spec["shape"])) or layout != spec["layout"]
                or size != f"bytes={math.prod(spec['shape'])*width}"):
            raise ManifestError("wrong physical detector dimensions, layout or byte count")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--model", type=Path, help="override manifest-relative model path")
    parser.add_argument("--labels", type=Path, help="override manifest-relative labels path")
    parser.add_argument("--expected-target", choices=SUPPORTED_RKNN_TARGETS)
    arguments = parser.parse_args()
    try:
        manifest = load_and_verify_manifest(
            arguments.manifest,
            arguments.model,
            arguments.labels,
            arguments.expected_target,
        )
    except ManifestError as error:
        parser.error(str(error))
    print(
        "detector manifest verified: "
        f"target={manifest['conversion']['target_platform']} "
        f"outputs={len(manifest['outputs'])} "
        f"classes={manifest['class_count']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
