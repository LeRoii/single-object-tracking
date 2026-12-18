"""Stage one checksummed, standalone detector for interactive RK3588 Debug."""
import argparse
from pathlib import Path
import re
import shutil

from .benchmark import sha256_file, verify_bundle


def stage(source, destination, baseline=False):
    files, identity = verify_bundle(source, baseline)
    model, manifest, labels = files
    if (not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*\.rknn", model.name)
            or not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*\.txt", labels.name)
            or any(p.parent != source or p.is_symlink() for p in files)):
        raise ValueError("require local unambiguous detector filenames")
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
    destination.mkdir(parents=True, exist_ok=False)
    for p in files:
        shutil.copyfile(p, destination/p.name)
    output, actual = verify_bundle(destination, baseline)
    if actual != identity:
        raise ValueError("detector changed while staging")
    debug = destination/"detector.conf"
    debug.write_text(conf, encoding="utf8")
    with (destination/"SHA256SUMS").open("x") as stream:
        for path in [*output, debug]:
            stream.write(f"{sha256_file(path)}  {path.name}\n")
    return dict(identity, config=sha256_file(debug), checksums=sha256_file(destination/"SHA256SUMS"))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--legacy", action="store_true", help="only accept the exact archived VisDrone9")
    a = p.parse_args()
    print(stage(a.source, a.out, a.legacy))
