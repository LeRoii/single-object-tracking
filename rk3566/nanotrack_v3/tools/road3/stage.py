"""Stage one checksummed, standalone detector for interactive RK3588 Debug."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct

from .benchmark import sha256_file, verify_bundle


def embedded(model, manifest):
    """Independent sanity check for our local 2.3.2, unencrypted RKNN v6 exports.

    This is a host diagnostic for a pinned file layout. The tensor query on
    the board remains authoritative for runtime types, scales and zero points.
    """
    data = model.read_bytes()
    if len(data) < 72 or data[:8] != b"RKNN\0\0\0\0":
        raise ValueError("unexpected RKNN header")
    version, size = struct.unpack_from("<QQ", data, 8)
    offset = 64 + size
    if (version != 6 or not size or offset + 8 >= len(data)
            or struct.unpack_from("<Q", data, offset)[0] != len(data) - offset - 8):
        raise ValueError("unexpected RKNN v6 length")
    metadata = data[offset+8:]
    info = json.loads(metadata)
    inp = manifest["input"]
    outputs = manifest["outputs"]
    count = len(outputs)
    if (info["target_platform"] != ["rk3588"] or info["network_platform"] != "ONNX"
            or info["version"] != manifest["provenance"]["toolkit_version"]
            or info["version"] != "2.3.2" or info["input_num"] != 1
            or info["output_num"] != count or info["norm_tensor_num"] != count + 1
            or len(info["norm_tensor"]) != count + 1 or len(info["graph"]) != count + 1):
        raise ValueError("RKNN metadata disagrees with target, Toolkit or IO count")
    quant = manifest["conversion"]["quantized"]
    dtype = (dict(qnt_method="layer", qnt_type="int8", vx_type="int8") if quant
             else dict(qnt_method="", qnt_type="", vx_type=""))
    batch, height, width, channels = inp["shape"]
    ports = [dict(name=inp["name"], shape=[batch, channels, height, width]), *outputs]
    for i, (port, tensor, edge) in enumerate(zip(ports, info["norm_tensor"], info["graph"])):
        expected = dict(left="output" if i else "input", left_tensor_id=max(0, i-1),
                        right="norm_tensor", right_tensor_id=i)
        # The archived VisDrone graph has numeric output names.
        check_name = i == 0 or manifest.get("profile") == "road3_v1"
        if (edge != expected or tensor["tensor_id"] != i or tensor["dim_num"] != 4
                or tensor["size"] != port["shape"] or tensor["dtype"] != dtype
                or (check_name and tensor["url"] != port["name"])):
            raise ValueError(f"RKNN port {i} disagrees with manifest")
    return hashlib.sha256(metadata).hexdigest()


def reviewed_manifest(files, identity, root, calibration, click_probe):
    """Bind a new Debug manifest to the exact calibration run and C++ click replay."""
    from . import clicks, evaluate
    model, manifest, _ = files
    info = json.loads(manifest.read_bytes())
    report = calibration.read_bytes()
    op = evaluate.replay_calibration(root, json.loads(report))
    row = op["candidate"]
    meta = row["identity"]
    if (meta["backend"] != "toolkit_in_memory" or meta["legacy"]
            or Path(meta["model"]).resolve() != model.resolve()
            or meta["model_sha256"] != identity["model"]
            or info["conversion"]["quantized"] != ("floating" in op)):
        raise ValueError("calibration must match this RKNN and include paired FP16 for INT8")
    records, index, truth_sha = evaluate.truth(root, "calibration")
    samples, checked = evaluate.aligned(records, index, Path(op["calibration_inputs"]["candidate"]),
                                       "calibration")
    if checked != meta or truth_sha != op["truth_sha256"] or len(samples) != 300:
        raise ValueError("changed or incomplete calibration inputs")
    result = clicks.replay(samples, False, row["floors"], row["confirm"], click_probe)
    expected = {k: n for k, n in row["clicks128"].items() if k != "detector_miss"}
    if (not result["clicks"] or result["mismatches"] or result["python"] != expected
            or result["clicks"] != sum(expected.values())):
        raise ValueError("reviewed C++ click decisions disagree")
    if sha256_file(manifest) != identity["manifest"] or calibration.read_bytes() != report:
        raise ValueError("calibration report or source manifest changed during staging")
    info["thresholds"].update(candidate=row["floors"], initialization=row["confirm"])
    info["reviewed_operating_point"] = dict(
        split="calibration", samples=len(samples), clicks=result["clicks"],
        source_manifest_sha256=identity["manifest"], truth_sha256=truth_sha,
        report_sha256=hashlib.sha256(report).hexdigest(), click_probe_sha256=result["binary_sha256"])
    return (json.dumps(info, sort_keys=True, indent=2, allow_nan=False)+"\n").encode()


def stage(source, destination, baseline=False, check_only=False, *,
          review_root=None, calibration=None, click_probe=None):
    files, identity = verify_bundle(source, baseline)
    model, manifest, labels = files
    if (not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*\.rknn", model.name)
            or not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*\.txt", labels.name)
            or any(p.parent != source or p.is_symlink() for p in files)):
        raise ValueError("require local unambiguous detector filenames")
    inputs = (review_root, calibration, click_probe)
    reviewed, pin = None, None
    if any(p is not None for p in inputs):
        if baseline or any(p is None for p in inputs):
            raise ValueError("reviewed Road3 staging requires review root, calibration and click probe")
        reviewed = reviewed_manifest(files, identity, *inputs)
        pin = hashlib.sha256(reviewed).hexdigest()
        identity = dict(identity, manifest=pin)
    conf = f"""# RK3588 detector only. Supply video, tracker models and controller separately.
interactive=true
sensor=visible
detector_model={model.name}
detector_labels={labels.name}
detector_manifest={manifest.name}
detector_class_id=-1
detector_conf=0.25
detector_nms=0.45
target_class_min_roi_coverage=0.50
target_class_max_center_ratio=0.60
target_class_ambiguity_margin=0.10
"""
    debug = destination/"detector.conf"
    checksums = destination/"SHA256SUMS"
    if not check_only:
        destination.mkdir(parents=True, exist_ok=False)
        for p in files:
            if p == manifest and reviewed is not None:
                (destination/p.name).write_bytes(reviewed)
            else:
                shutil.copyfile(p, destination/p.name)
        debug.write_bytes(conf.encode())
    else:
        entries = list(destination.iterdir())
        if (destination.is_symlink() or any(p.is_symlink() or not p.is_file() for p in entries)
                or {p.name for p in entries} != {debug.name, checksums.name, *(p.name for p in files)}
                or debug.read_bytes() != conf.encode()):
            raise ValueError("unexpected staged files or configuration")
    output, actual = verify_bundle(destination, baseline, reviewed_manifest_sha256=pin)
    if actual != identity:
        raise ValueError("detector changed while staging")
    lines = "".join(f"{sha256_file(path)}  {path.name}\n" for path in [*output, debug])
    if not check_only:
        with checksums.open("xb") as stream:
            stream.write(lines.encode())
    if checksums.read_bytes() != lines.encode():
        raise ValueError("staged checksum list changed")
    result = dict(identity, config=sha256_file(debug), checksums=sha256_file(checksums))
    if check_only:
        result["embedded"] = embedded(output[0], json.loads(output[1].read_text()))
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--legacy", action="store_true", help="only accept the exact archived VisDrone9")
    p.add_argument("--review-root", type=Path, help="directory with locked calibration truth")
    p.add_argument("--calibration", type=Path, help="reviewed Toolkit calibration report")
    p.add_argument("--click-probe", type=Path, help="host road3_click_probe for replay")
    p.add_argument("--check-only", action="store_true",
                   help="recheck the exact Debug bundle and embedded metadata without writing")
    a = p.parse_args()
    print(stage(a.source, a.out, a.legacy, a.check_only, review_root=a.review_root,
                calibration=a.calibration, click_probe=a.click_probe))
