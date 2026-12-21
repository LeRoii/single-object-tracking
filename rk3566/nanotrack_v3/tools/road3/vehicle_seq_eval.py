"""Compare the seven pinned vehicle sequences, without treating any run as ground truth."""
import argparse
from collections import Counter
import csv
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path

from . import concurrent as ac, tracking_eval as ev, vehicle_device_eval as vd
from .benchmark import fields, keyed, single, stats
from .io_utils import digest, dump


@dataclass(frozen=True)
class Sequence:
    frames: int
    width: int
    height: int
    seed: tuple
    video: str
    historical_csv: str


# Counts are decoded frames, not MOV container estimates. These exact files
# and initial boxes were used for the corresponding fixed-class x86 replays.
SEQUENCES = {
    1: Sequence(2877, 1280, 720, (590, 440, 78, 86),
                "1b9c01cf41397ea8ae59c46d7ebb54e6b4449b47e36cc70f349285d7fc242c51",
                "9f81d24bba8bac82ca1bb14cc8fd51e24660d21ff57c608b215ed9fd2a295501"),
    2: Sequence(2664, 1920, 1080, (976, 573, 38, 52),
                "4d6b96e88bce8eefde5f4ba5e1660129642cd4a961fbfbaa4f53b8453732a808",
                "224ce90099a3a1fd29a296c21742e454b36fe610d517bfda1175abd6870fd7d8"),
    3: Sequence(2477, 1920, 1080, (1015, 346, 50, 95),
                "7bcc7d703342604f541b6d2b97aa95d9883ea3d09190289dfa5337095fb4cc8f",
                "5f0459ae7abb5b695daf68ec74bf7c6ec1914eca89ecf1506f44a9b003e9e8c7"),
    4: Sequence(708, 1920, 1080, (1031, 328, 42, 62),
                "23b94bd249e8109b4a3e61ec22c395147b0aad983bb4f7f0ae92a7bdad1bc6e6",
                "8f79bf82d2433627c870aa5cf6f8ab7c67cf6254ac5fa3f24332c7c4c2331ecd"),
    5: Sequence(478, 1280, 720, (514, 336, 46, 48),
                "372aa446b266449e4737007baed8eab764fc2a6325f97a65d46e4fb83e3790ba",
                "e28a56147319c5f5b0e97332070fd49f996bc22504a23bcb3765c0929846095f"),
    6: Sequence(999, 1280, 720, (602, 384, 49, 54),
                "a126d01a076e2c99487c182eab8486636cc970e314b09e33b2faaa83024d12ab",
                "c5c802d4b0e3f354f7164a384ab1e8c934c24bfedbdb973b617ff2bcb982908e"),
    7: Sequence(3364, 2340, 1080, (1204, 425, 27, 50),
                "88f46c47169f452e92c5e210be105c7dbd6fdcda1f48a16fdf2e0012b0cd6fe9",
                "142bfeed47f5e2f79df5929c16ff4250d668b8e7527ee850c29dfefd214e0c2e"),
}
PROFILES = {"v7": vd.V7, "v8": vd.V8}
SEEDS = "c324e14a4f82cc7a6cf49f825a92a3ec9b945ce0ac0767d180b307be785aaee2"
TAKEOVER = "VEHICLE_PREDICTION_TAKEOVER"


@dataclass(frozen=True)
class Sample:
    ms: float
    phase: str
    accepted: bool
    source: str
    reacquired: bool
    center: tuple
    control: tuple
    takeover: bool = False
    rect0: tuple = None
    host_available: bool = None
    display: tuple = None

    @property
    def searching(self):
        return self.phase == "SEARCHING" and not self.takeover


def file_info(path, expected=None):
    sha = digest(path)
    if expected is not None and sha != expected:
        raise ValueError(f"changed artifact: {path}")
    return dict(path=str(path.resolve()), sha256=sha)


def box(row, prefix="", legacy=False):
    names = ("x", "y", "width", "height") if legacy else ("x", "y", "w", "h")
    b = tuple(float(row[prefix+k]) for k in names)
    if not all(map(math.isfinite, b)) or min(b[2:]) <= 0:
        raise ValueError("invalid box")
    return b


def center(b):
    x, y, w, h = b
    return x + w/2, y + h/2


def history(artifacts, n):
    spec = SEQUENCES[n]
    if n == 3:
        root = artifacts/"seq2-7-20261214/seq3"
        commit = "47dba98c98d0856adb45aac59eb59b729b294ee6"
    else:
        root = artifacts/"field-1217/v3/standard"/("seq1-edge" if n == 1 else f"seq{n}")
        commit = "8e327c6589aa7b7423c34e70d2097539ff36f814"
    path = root/"frames.csv"
    meta = dict(source=commit, csv=file_info(path, spec.historical_csv))
    samples = []
    with path.open() as stream:
        for i, r in enumerate(csv.DictReader(stream)):
            b = box(r, "tracking_", True)
            if (int(r["frame_id"]) != i or (i == 0 and b != spec.seed)
                    or r["target_class_status"] != "FIXED" or r["target_class_id"] != "2"):
                raise ValueError(f"wrong historical seed, class or frame: seq{n} frame {i}")
            samples.append(Sample(float(r["timestamp_ms"]), r["tracking_phase"], r["accepted"] == "1",
                                  r["control_source"], r["reacquired"] == "1", center(b),
                                  center(box(r, "control_", True)) if r["control_valid"] == "1" else None))
    if len(samples) != spec.frames or any(a.ms >= b.ms for a, b in zip(samples, samples[1:])):
        raise ValueError("incomplete historical trajectory")
    return samples, meta


def detector_timing(trace, raw, frames, spec):
    # concurrent.calls_by_id assumes a detector call on init and a 271-frame
    # boundary. Here one complete file is an episode with no init detection.
    submits, infer = [keyed(trace, tag, "frame") for tag in ("AI_DET_SUBMIT", "AI_DET_INFER")]
    if not raw or set(raw) != set(submits) or set(raw) != set(infer) or 1 in raw or not raw.keys() <= frames.keys():
        raise ValueError("incomplete detector traces or initialization detection")
    ids, times, ages = sorted(raw), [], []
    for i, limit in zip(ids, ids[1:] + [len(frames)+1]):
        call, worker = raw[i], infer[i]
        dest, age = int(call["returned"]), int(call["age_ms"])
        if (int(call["purpose"]) not in (1, 3, 4, 5) or int(worker["cpu"]) not in range(4, 8)
                or int(submits[i]["bytes"]) != 416*416*3
                or not 0 <= float(call["x"]) <= spec.width-416
                or not 0 <= float(call["y"]) <= spec.height-416):
            raise ValueError("wrong detector ROI or worker")
        if dest:
            if (not i <= dest <= min(len(frames), limit)
                    or age != int(frames[dest]["begin_us"])//1000 - int(frames[i]["begin_us"])//1000):
                raise ValueError("wrong detector delivery or age")
            ages.append(age)
        elif limit <= len(frames) or age != -1:
            raise ValueError("missing detector result")
        times.append(float(worker["wall_ms"]))
    if min(times) <= 0:
        raise ValueError("invalid detector time")
    return dict(calls=len(ids), wall_ms=stats(times, 1), age_ms=stats(ages, 1),
                stale=sum(age > ac.STALE for age in ages), drained=len(ids)-len(ages))


def trajectory(frames, diagnostics, n, profile, pace):
    spec = SEQUENCES[n]
    if set(frames) != set(range(1, spec.frames+1)) or set(diagnostics) != set(range(2, spec.frames+1)):
        raise ValueError("incomplete sequence or missing diagnostics")
    samples, times, events = [], [], {}
    last_tx = 0
    for j in range(spec.frames):
        r = frames[j+1]
        b = box(r)
        begin, end = int(r["begin_us"]), int(r["end_us"])
        if (end <= begin or (j and (begin < last_end or begin < last_begin + pace))
                or r["target"] != f"seq{n}" or r["class"] != "2" or r["adopted"] != "0"
                or r["phase"] not in ("INIT", "TRACKING", "SEARCHING", "SUSPECTED", "INVALID")
                or (r["phase"] == "INIT") != (j == 0)
                or any(r[k] not in ("0", "1") for k in ("accepted", "reacquired", "control"))
                or r["observed"] != r["accepted"] or int(r["reacquired"]) > int(r["accepted"])
                or r["tier"] not in ("none", "weak", "strong")
                or r["hypothesis"] not in ("NONE", "DETECTOR", "MOTION")
                or r["source"] not in ("NONE", "OBSERVATION", "MOTION_SEARCH")
                or (r["source"] != "NONE") != (r["control"] == "1")):
            raise ValueError(f"inconsistent sequence frame {j}")
        last_begin, last_end = begin, end
        if not j:
            if b != spec.seed or r["control"] != "0" or r["accepted"] != "0":
                raise ValueError("wrong initial frame or seed")
            samples.append(Sample(begin/1000, "INIT", False, "NONE", False, center(b), None))
            continue
        d = diagnostics[j+1]
        tight = profile in ("v84", "v85", "v86")
        scale = tight or profile in ("v82", "v83")
        vd.verify_diagnostic(d, r, j, v82=scale, v85=profile in ("v85", "v86"))
        for event in vd.transitions(d, r, tight or profile == "v83", tight=tight):
            events.setdefault(event, []).append(j)
        rect0 = vd.interface_rect(d, r, spec.width, spec.height, tight=tight)
        if profile == "v81" or scale:
            for event in vd.extra_events(d, r, v82=scale):
                events.setdefault(event, []).append(j)
        ctrl = box(d, "control_") if r["control"] == "1" else None
        if any(not math.isfinite(float(d["control_"+k])) for k in ("x", "y", "w", "h")):
            raise ValueError("non-finite control box")
        takeover = d["state_change_reason"] == TAKEOVER
        if takeover and d.get("shrink_blended") != "1" and ctrl != b:
            raise ValueError("control must match takeover prediction")
        for flag in ("coast_retained", "trail_trimmed"):
            if d[flag] not in ("0", "1") or (profile == "v7" and d[flag] != "0"):
                raise ValueError("unexpected V8 flag")
            if d[flag] == "1":
                if flag == "coast_retained" and (takeover or r["source"] != "MOTION_SEARCH"):
                    raise ValueError("invalid retained coast")
                events.setdefault(flag, []).append(j)
        tx = int(d["template_transaction"])
        if d["template_action"] == "NONE":
            if tx or d["template_transition_result"] != "NONE":
                raise ValueError("unexpected template transaction")
        elif tx <= last_tx or d["template_transition_result"] != "APPLIED":
            raise ValueError("failed or repeated template transaction")
        else:
            last_tx = tx
        reasons = {**vd.EVENTS, **vd.RESUME_EVENTS} if profile in ("v85", "v86") else vd.EVENTS
        for event, field in reasons.items():
            if d[field] == event:
                events.setdefault(event, []).append(j)
        times.append((end-begin)/1000)
        samples.append(Sample(begin/1000, r["phase"], r["accepted"] == "1", r["source"],
                              r["reacquired"] == "1", center(b), center(ctrl) if ctrl else None, takeover, rect0,
                              d.get("host_available") == "1" if rect0 else None,
                              box(d, "display_") if "display_x" in d else None))
    return samples, dict(events=events, callback_ms=stats(times, 1))


def controller_hash(profile):
    if profile == "v81":
        return vd.V81
    if profile == "v82":
        return vd.V82
    if profile == "v83":
        return vd.V83
    if profile == "v84":
        return vd.V84
    if profile == "v85":
        return vd.V85
    if profile == "v86":
        return vd.V86
    return PROFILES[profile]


def device(run, n, profile, common, *, delay_id=None):
    spec = SEQUENCES[n]
    tag = f"s{n}{profile}"
    out, err = [run/"logs"/f"{tag}.{ext}" for ext in ("stdout", "stderr")]
    blobs = [f.read_bytes() for f in (out, err)]
    lines, trace = [data.decode(errors="replace").splitlines() for data in blobs]
    identity = fields("ID "+single(lines, "ASYNC_ID"))
    if identity.get("delay_id") != (str(delay_id) if delay_id is not None else None):
        raise ValueError("unexpected delay injection")
    pace = 41509 if n == 7 else 33333
    controller = controller_hash(profile)
    expected = dict(common, sequence=str(n), pace_us=str(pace), video=spec.video, controller=controller,
                    host="0", pod="1", rounds="1", camera="off", stale_ms=str(ac.STALE))
    runtime, driver = single(lines, "ASYNC_RUNTIME"), single(lines, "ASYNC_DRIVER")
    if (any(identity.get(k) != v for k, v in expected.items()) or runtime == "ONNXRuntime"
            or driver == "x86 CPU" or not identity.get("opencv")):
        raise ValueError(f"wrong replay identity: {tag}")
    worker = fields("WORKER "+single(trace, "AI_DET_WORKER"))
    cores = Counter(tuple(int(c[k]) for k in ("inputs", "outputs", "core", "rc"))
                    for c in map(fields, (x for x in trace if x.startswith("REPLAY_CORE "))))
    if (worker["affinity_error"] != "0" or worker["requested_cpus"] != "4"
            or cores != Counter([(1, 1, 1, 0)]*2 + [(2, 2, 1, 0), (1, 6, 0, 0)])):
        raise ValueError(f"wrong worker or core assignments: {tag}")
    end = fields("END "+single(lines, "ASYNC_END"))
    if int(end["frames"]) != spec.frames or int(end["maxrss_kib"]) <= 0:
        raise ValueError(f"incomplete replay: {tag}")
    frames = keyed(lines, "ASYNC_FRAME", "id")
    if delay_id is not None:
        call = keyed(lines, "ASYNC_CALL", "id").get(delay_id)
        if n != 1 or not call or int(call["returned"]) != delay_id+2 or call["purpose"] != "5":
            raise ValueError("expected one suspected-validation request delivered two frames late")
    samples, meta = trajectory(frames, keyed(lines, "VEHICLE_DIAG", "id"), n, profile, pace)
    calls = keyed(lines, "ASYNC_CALL", "id")
    fresh_returns = {int(c["returned"])-1 for i, c in calls.items()
                     if c["purpose"] == "5" and 1 <= int(c["returned"])-i <= 2
                     and 0 <= int(c["age_ms"]) <= ac.STALE}
    if not set(meta["events"].get("crop_refreshed", [])) <= fresh_returns:
        raise ValueError("crop refresh without fresh suspected-validation result")
    for key, path, data in zip(("stdout", "stderr"), (out, err), blobs):
        meta[key] = dict(path=str(path.resolve()), sha256=hashlib.sha256(data).hexdigest())
    meta.update(runtime=runtime, driver=driver,
                identity=identity, detector=detector_timing(trace, calls, frames, spec))
    return samples, meta


def spans(indices):
    result = []
    for i in indices:
        if result and i == result[-1][1]+1:
            result[-1][1] = i
        else:
            result.append([i, i])
    return result


def summary(samples):
    rows = samples[1:]
    consecutive = [i for i in range(2, len(samples))
                   if samples[i-1].source == samples[i].source == "MOTION_SEARCH"]
    return dict(frames=len(samples), measured=len(rows), elapsed_ms=samples[-1].ms-samples[0].ms,
                interval_ms=stats([b.ms-a.ms for a, b in zip(samples, rows)], 1),
                phases=dict(Counter(r.phase for r in rows)), sources=dict(Counter(r.source for r in rows)),
                accepted=sum(r.accepted for r in rows), control=sum(r.control is not None for r in rows),
                searching=sum(r.searching for r in rows), takeover=sum(r.takeover for r in rows),
                suspected=sum(r.phase == "SUSPECTED" for r in rows),
                # Control follows motion. Tracking can include a visual offset.
                motion_tracking_step_px=displacement(
                    {i: math.dist(samples[i-1].center, samples[i].center) for i in consecutive}),
                motion_control_step_px=displacement(
                    {i: math.dist(samples[i-1].control, samples[i].control) for i in consecutive}),
                reacquired=[i for i, r in enumerate(rows, 1) if r.reacquired],
                search_spans=spans(i for i, r in enumerate(rows, 1) if r.searching),
                takeover_spans=spans(i for i, r in enumerate(rows, 1) if r.takeover),
                suspected_spans=spans(i for i, r in enumerate(rows, 1) if r.phase == "SUSPECTED"))


def displacement(values):
    if not values:
        return dict(count=0)
    big = [i for i, d in values.items() if d > 10]
    return dict(**stats(values.values(), 1), peak_frame=max(values, key=values.get),
                over10=len(big), over10_spans=spans(big))


def compare(before, after):
    if len(before) != len(after):
        raise ValueError("different frame ranges")
    indices = range(1, len(before))
    distance = {i: math.dist(before[i].center, after[i].center) for i in indices}
    controls = {i: math.dist(before[i].control, after[i].control) for i in indices
                if before[i].control is not None and after[i].control is not None}
    lost = [i for i in indices if before[i].accepted and not after[i].accepted]
    added = [i for i in indices if after[i].accepted and not before[i].accepted]
    removed_control = [i for i in indices if before[i].control is not None and after[i].control is None]
    added_control = [i for i in indices if before[i].control is None and after[i].control is not None]
    offset = [(after[i].ms-after[0].ms)-(before[i].ms-before[0].ms) for i in indices]
    return dict(accepted_removed=len(lost), accepted_added=len(added),
                removed_spans=spans(lost), added_spans=spans(added),
                phase_changed=sum(before[i].phase != after[i].phase for i in indices),
                source_changed=sum(before[i].source != after[i].source for i in indices),
                control_changed=len(removed_control)+len(added_control),
                control_removed_spans=spans(removed_control), control_added_spans=spans(added_control),
                tracking_px=displacement(distance), common_control_px=displacement(controls),
                common_accepted_px=displacement({i: d for i, d in distance.items()
                                                 if before[i].accepted and after[i].accepted}),
                time_offset_ms=stats([abs(d) for d in offset], 1), final_offset_ms=offset[-1])


def run(a):
    selected = [key for key in ("v81", "v82", "v83", "v84", "v85", "v86") if getattr(a, key, False)]
    delay = getattr(a, "delay_frame", None)
    if delay is not None and (a.seq != [1] or selected not in (["v82"], ["v83"], ["v84"], ["v85"], ["v86"]) or
                              not 1 <= delay < SEQUENCES[1].frames-2):
        raise ValueError("delay injection requires a single seq1 scale profile")
    if len(selected) > 1:
        raise ValueError("vehicle replay profiles are mutually exclusive")
    profiles = {key: controller_hash(key) for key in selected} if selected else PROFILES
    payload = a.run/"payload"
    identity, _ = ev.bundle_identity(payload/"v8")
    if identity["manifest"] != ev.STAGED:
        raise ValueError("expected staged Road3 INT8")
    files = {"track": file_info(payload/"track"),
             "seq-seeds.txt": file_info(payload/"seq-seeds.txt", SEEDS)}
    for key, sha in ac.TRACKER.items():
        files["nano/"+key] = file_info(payload/"nano"/key, sha)
    for profile, sha in profiles.items():
        files[profile] = file_info(payload/(profile+".conf"), sha)
    for key, name in (("model", "detector-rk3588-int8.rknn"), ("labels", "road3.txt"),
                      ("manifest", "detector-manifest.json")):
        files["v8/"+name] = file_info(payload/"v8"/name, identity[key])
    common = dict(identity, binary=files["track"]["sha256"], seeds=SEEDS, tracker=ac.TRACKER["manifest.json"])
    results, environments = {}, set()
    for n in sorted(set(a.seq)):
        name = f"seq{n}"
        video = a.videos/(name+(".MOV" if n == 7 else ".mov"))
        result = dict(video=file_info(video, SEQUENCES[n].video), seed=list(SEQUENCES[n].seed))
        historical, meta = history(a.artifacts, n)
        result["history"] = dict(meta, **summary(historical))
        versions = {"history": historical}
        for profile in profiles:
            kwargs = {} if delay is None else {"delay_id": delay+1}
            samples, meta = device(a.run, n, profile, common, **kwargs)
            environments.add((meta["runtime"], meta["driver"], meta["identity"]["opencv"]))
            versions[profile] = samples
            result[profile] = dict(meta, **summary(samples))
            result["history_to_"+profile] = compare(historical, samples)
        if "v8" in profiles:
            result["v7_to_v8"] = compare(versions["v7"], versions["v8"])
        if n == 1:
            proxy = a.artifacts/"seq1-nanotrackv3-20261211/bboxes.csv"
            result["position_reference"] = file_info(
                proxy, "217a60e6d9700b7bb759b8118c95af90d4f4aeeef2342a450b83868cb113af30")
            with proxy.open() as data:
                ref = [center(tuple(map(float, r))) for r in csv.reader(data)]
            if len(ref) != len(historical) or ref[0] != historical[0].center:
                raise ValueError("different seq1 center reference")
            result["proxy_center_px"] = {
                k: displacement({i: math.dist(r.center, ref[i]) for i, r in enumerate(rows) if i})
                for k, rows in versions.items()}
        results[name] = result
    if len(environments) != 1:
        raise ValueError("inconsistent RKNN, driver or OpenCV versions across replays")
    report = dict(files=files, sequences=results, complete=set(a.seq) == set(SEQUENCES), promotion=False,
                  scope="Paired offline RK3588 vehicle replays, no identity or accuracy ground truth",
                  rules=dict(frames="Zero based inclusive intervals. Metrics exclude frame zero.",
                             control="Algorithm validity flag only. No camera or servo output.",
                             history="Synchronous x86 ONNX VisDrone9, different detector and clock. "
                                     "seq3 predates the six other historical baselines.",
                             center="Native pixels at equal decoded indices. >10 px is a review threshold. "
                                    "seq1 independent NanoTrack centers are a proxy only.",
                             search="phases use published state. searching excludes temporary motion takeovers.",
                             step="Motion step is consecutive MOTION_SEARCH center displacement per frame, "
                                  "indexed by the later frame. Large motion can reflect the scene.",
                             timing="Absolute elapsed-time differences from each init. final_offset_ms signed after-before.",
                             accepted="Acceptance and reacquisition are internal flags, not verified target identity."))
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("changed comparison report")
    else:
        dump(a.out, report)
    pair = "history_to_" + selected[0] if selected else "v7_to_v8"
    for name, result in results.items():
        print(name, *(f"{key}={result[key]['accepted']}/{result[key]['searching']}/{result[key]['takeover']}"
                      for key in ("history", *profiles)),
              pair+"_center_over10="+str(result[pair]["tracking_px"]["over10"]))


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("run", "videos", "artifacts", "out"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("--seq", type=int, choices=SEQUENCES, nargs="+", default=list(SEQUENCES))
    parser.add_argument("--check-only", action="store_true")
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--v81", action="store_true", help="Verify the separate V8.1 replay against history")
    variants.add_argument("--v82", action="store_true", help="Verify the separate V8.2 replay against history")
    variants.add_argument("--v83", action="store_true", help="Verify the separate V8.3 replay against history")
    variants.add_argument("--v84", action="store_true", help="Verify the separate V8.4 replay against history")
    variants.add_argument("--v85", action="store_true", help="Verify the separate V8.5 replay against history")
    variants.add_argument("--v86", action="store_true", help="Verify the separate V8.6 replay against history")
    parser.add_argument("--delay-frame", type=int, help="verify one delayed request in an isolated seq1 run")
    return parser.parse_args(argv)


if __name__ == "__main__":
    run(parse_args())
