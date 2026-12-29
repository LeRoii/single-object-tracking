"""Reproduce the Road3 vehicle ablations with the V5 graph and threshold profile."""
import argparse
import json
import os
from pathlib import Path
import sys

from . import replay, tracking_eval
from .io_utils import digest, dump

MANIFEST = "b5aafb057237db6a1cb622882f4af0e2b2e5dffc6bf1bba634051b414a0cbd16"
MODES = ("base", "two", "scale", "size", "guard", "guard-symmetric", "candidate",
         "output-only", "output", "motion", "fragment", "weak-template", "v7",
         "continuity", "refine", "entry", "v8", "v81", "v82", "v83", "v84", "v85", "v86", "v87", "v88", "v89", "v90", "v91", "v92", "v93", "v94", "v95", "v96", "v97")
V82_OPTIONS = b"road3_vehicle_shrink_continuity=true\n"
V81_OPTIONS = (b"road3_vehicle_recovery_extent_guard=true\n"
               b"road3_vehicle_coast_blend=true\n"
               b"road3_vehicle_border_strip_guard=true\n")

V7_OPTIONS = {"motion": b"road3_vehicle_motion_takeover=true\n",
              "fragment": b"road3_vehicle_high_score_guard=true\n",
              "weak-template": b"road3_vehicle_weak_template_guard=true\n"}
V8_OPTIONS = {"continuity": b"road3_vehicle_coast_continuity=true\n",
              "refine": b"road3_vehicle_weak_recovery_refine=true\n",
              "entry": b"road3_vehicle_fragment_entry_guard=true\n"}


def profile(base, mode):
    if mode not in MODES or not base.endswith(b"\n"):
        raise ValueError("unknown vehicle experiment or incomplete controller")
    if mode == "v97":
        return (profile(base, "v96") + b"road3_vehicle_overlap_guard=true\n"
                b"road3_vehicle_patch_guard=true\n"
                b"road3_vehicle_exit_margin=true\n")
    if mode == "v96":
        return (profile(base, "v95") + b"road3_vehicle_exit_guard=true\n"
                b"road3_vehicle_body_seed=true\n"
                b"road3_vehicle_neutral_filter=true\n"
                b"road3_vehicle_lane_guard=true\n"
                b"road3_vehicle_contraction_guard=true\n")
    if mode == "v95":
        return (profile(base, "v94") + b"road3_vehicle_entry_guard=true\n"
                b"road3_vehicle_long_return=true\n"
                b"road3_vehicle_neutral_guide=true\n")
    if mode == "v94":
        return (profile(base, "v93") + b"road3_vehicle_occlusion_trend=true\n"
                b"road3_vehicle_contrast_probe=true\n"
                b"road3_vehicle_end_calibration=true\n")
    if mode == "v93":
        return (profile(base, "v92") + b"road3_vehicle_crossing_guard=true\n"
                b"road3_vehicle_contrast=true\n" b"road3_distinct_end_tracking=true\n")
    if mode == "v92":
        return profile(base, "v91") + b"road3_vehicle_return_probe=true\n"
    if mode == "v91":
        return (profile(base, "v90") + b"road3_vehicle_rect_seed=true\n"
                b"road3_vehicle_long_body=true\n")
    if mode == "v90":
        return profile(base, "v89") + b"road3_vehicle_extent_motion=true\n"
    if mode == "v89":
        return profile(base, "v88") + b"road3_vehicle_stationary_guard=true\n"
    if mode == "v88":
        return profile(base, "v87") + b"road3_vehicle_passage_fit=true\n"
    if mode == "v87":
        return profile(base, "v86") + b"road3_vehicle_passage=true\n"
    if mode == "v86":
        return profile(base, "v85") + b"road3_vehicle_follow=true\n"
    if mode == "v85":
        return profile(base, "v84") + b"road3_vehicle_resume_fit=true\n"
    if mode == "v84":
        return profile(base, "v83") + b"road3_vehicle_tight_output=true\n"
    if mode == "v83":
        return profile(base, "v82") + b"road3_vehicle_scale_transition=true\n"
    if mode == "v82":
        return profile(base, "v81") + V82_OPTIONS
    if mode == "v81":
        return profile(base, "v8") + V81_OPTIONS
    if mode in V8_OPTIONS or mode == "v8":
        extra = b"".join(V8_OPTIONS.values()) if mode == "v8" else V8_OPTIONS[mode]
        return profile(base, "v7") + extra
    if mode in V7_OPTIONS or mode == "v7":
        extra = b"".join(V7_OPTIONS.values()) if mode == "v7" else V7_OPTIONS[mode]
        return profile(base, "output") + extra
    if mode == "two":
        old = b"recognized_suspect_min_failed_metrics=3\n"
        if base.count(old) != 1:
            raise ValueError("unexpected baseline vote count")
        return base.replace(old, b"recognized_suspect_min_failed_metrics=2\n")
    if mode in ("scale", "size", "candidate"):
        base += b"road3_vehicle_size_scale=0.95\n"
    if mode in ("guard", "guard-symmetric", "candidate", "output"):
        base += b"road3_vehicle_occlusion_guard=true\n"
    if mode in ("size", "guard-symmetric", "candidate", "output"):
        base += b"road3_vehicle_symmetric_size=true\n"
    if mode in ("output-only", "output"):
        base += b"road3_vehicle_output_scale=0.95\n"
    return base


def prepare(a):
    payload = a.artifacts/"road3-v5/payload"
    a.camera_off, a.click = True, None
    a.controller = payload/"controller.conf"
    a.onnx = a.artifacts/"onnx/yolov8n_refine_r1-640/detector.onnx"
    identity = replay.inputs(a)
    detector, thresholds = tracking_eval.bundle_identity(payload/"v8")
    host = a.artifacts/"closed-loop/auto-seed-yolov8n_refine_r1-640-d1/host-manifest.json"
    if digest(host) != MANIFEST or detector["manifest"] != tracking_eval.STAGED:
        raise ValueError("wrong reference detector or host manifest")
    data = json.loads(host.read_text())
    staged = json.loads((payload/"v8/detector-manifest.json").read_text())
    if not digest(a.onnx) == data["artifact"]["sha256"] == staged["provenance"]["source_sha256"]:
        raise ValueError("expected the original source graph")
    data["thresholds"] = thresholds
    if a.mode != "base":
        cfg = profile(a.controller.read_bytes(), a.mode)
        a.controller = a.out.with_name(a.out.name + ".conf")
        if not a.check_only and not a.controller.exists():
            with a.controller.open("xb") as stream:
                stream.write(cfg)
        if a.controller.read_bytes() != cfg:
            raise ValueError("unexpected override")
        identity["controller"] = digest(a.controller)
    return identity, data, payload/"v8/road3.txt"


def run(a):
    ev = replay.evaluator()
    if digest(ev.FULL_OBJECT_OVERLAY_PATH) != replay.OVERLAY:
        raise ValueError("wrong annotation revision")
    identity, data, labels = prepare(a)
    manifest = a.out/"host-manifest.json"
    if not a.check_only:
        a.out.mkdir()
        dump(manifest, data)
        dump(a.out/"identity.json", identity)
    if (json.loads(manifest.read_text()) != data
            or json.loads((a.out/"identity.json").read_text()) != identity):
        raise ValueError("changed run identity")
    env = dict(os.environ, PYTHONPATH=str(Path(sys.prefix)/"lib/python3.10/site-packages"),
               OMP_NUM_THREADS="1", MKL_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1")
    results = {name: replay.run_one(a, ev, name, labels, manifest, env, verify=a.check_only)
               for name in replay.TARGETS}
    if prepare(a) != (identity, data, labels):
        raise ValueError("input changed during replay")
    print(a.mode, replay.overview(results))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "tracker", "artifacts", "out", "binary"):
        parser.add_argument("--"+key, type=Path, required=True)
    parser.add_argument("--mode", choices=MODES, required=True)
    parser.add_argument("--delay", type=int, choices=(1, 2), default=1)
    parser.add_argument("--check-only", action="store_true")
    run(parser.parse_args())
