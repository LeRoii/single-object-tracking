"""Verify one paced RK3588 vehicle replay with per-frame diagnostics."""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path

from . import concurrent as ac, tracking_eval as ev
from .benchmark import keyed, stats
from .geometry import area, intersect
from .io_utils import digest, dump

V6 = "2e35228ba84d179771c28318f8fe5fbc3539a1fe961820a9651ab30ca89f3399"
V7 = "865fe11b65f01dd5780d1ff50ad1ba5491acc5e8ba7869f7ae35b6a3d172826d"
V8 = "e9e01ec914696b9c01e8e4fec134ae4c4b0ed8b9852848d136a28af0995ef1d6"
V81 = "f72bbb7af846aa78fa82f247d1aadee5f9ade0a6609af3070408211e3a20e417"
V82 = "8c69e54528dd0a7c236d61a488a2e41b4569219f7d240a3f61b9eef1961a5928"
V83 = "8c4312291a8a090077e1e0352399af3223627671564a2efb6b201cef88adc1cb"
V84 = "8fc4d65b8da3758bcdf4b749369faa9c8a876458998cda02fa6f3bc3c05ddb52"
V85 = "4724a084522994685844911498bf924242a4022c27ec9bf46c809d3d7ae9d8c5"
V86 = "1b7c7512bd98cca3a11a9a25029df3e896352e87668543c7e4d21f4ef8712986"
PROFILES = {V6: "v6", V7: "v7", V8: "v8", V81: "v81", V82: "v82", V83: "v83",
            V84: "v84", V85: "v85", V86: "v86"}
REASONS = ("motion_gate_reason", "state_change_reason", "recovery_reason",
           "template_action", "template_transition_result", "template_transition_reason",
           "selected_template")
FLAGS = ("observation_present", "observation_valid", "motion_control_authorized", "safe_reused_recent")
PREDICTION = ("prediction_x", "prediction_y", "prediction_w", "prediction_h")
EVENTS = {"VEHICLE_PREDICTION_TAKEOVER": "state_change_reason",
          "VEHICLE_FRAGMENT_HISTORY": "motion_gate_reason",
          "VEHICLE_EXTENT_RESPONSE_DROP": "motion_gate_reason",
          "WEAK_RECOVERY_TEMPLATE_OFFSET": "recovery_reason",
          "RECOVERY_PROBATION_REJECTED": "recovery_reason"}
RESUME_EVENTS = {"TRIMMED_RECOVERY_TEMPLATE_OFFSET": "recovery_reason",
                 "RECOVERY_RETAINED_RECENT": "recovery_reason"}
EXTRA_EVENTS = {"VEHICLE_BORDER_FRAGMENT": "motion_gate_reason",
                "VEHICLE_RECOVERY_EXTENT_CONFLICT": "recovery_reason"}


SCALE_EVENTS = ("VEHICLE_SHRINK_PROBE", "shrink_blended", "suspected_crop", "larger_crop")
TRANSITION_FLAGS = ("control_eased", "tracking_eased")
TIGHT_FLAGS = ("tight_output", "shrink_fit", "rect0_eased")


def transitions(row, frame, enabled, *, tight=False):
    def verified():
        return (enabled and frame["accepted"] == "1" and frame["observed"] == "1"
                and frame["reacquired"] == "0" and frame["phase"] == "TRACKING"
                and frame["source"] == "OBSERVATION" and frame["control"] == "1"
                and row["template_action"] == "NONE" and row["observation_present"] == "1")

    for flag in TIGHT_FLAGS:
        value = row.get(flag, None if tight else "0")
        if value not in ("0", "1") or (value == "1" and not tight):
            raise ValueError(f"missing or invalid {flag} diagnostic")
        if value == "0":
            continue
        if flag == "shrink_fit":
            if (row.get("shrink_blended") != "1" or frame["accepted"] != "0" or
                    row["state_change_reason"] != "VEHICLE_PREDICTION_TAKEOVER"):
                raise ValueError("shrink_fit requires a prediction takeover")
        elif not verified():
            raise ValueError(f"{flag} requires an accepted observation")
        yield flag
    refreshed = row.get("crop_refreshed", "0")
    if refreshed not in ("0", "1") or (refreshed == "1" and
                                       (not enabled or row.get("suspected_crop") != "1")):
        raise ValueError("invalid refresh on expired crop")
    if refreshed == "1":
        yield "crop_refreshed"
    for flag in TRANSITION_FLAGS:
        value = row.get(flag, None if enabled else "0")
        if value not in ("0", "1"):
            raise ValueError("missing or invalid scale transition diagnostic")
        if value == "1":
            if not verified():
                raise ValueError("unexpected scale transition on unverified observation")
            yield flag


def interface_rect(row, frame, width, height, *, tight):
    """Validate the logged A8 integer projection before any separate host limiter."""
    if not tight and "rect0_eased" not in row and "tight_output" not in row:
        return None  # Archived runs predate the interface trace.
    if row.get("host_available") != str(int(frame["phase"] in ("TRACKING", "SUSPECTED"))):
        raise ValueError("wrong A8 host availability")
    eased = tight and row.get("control_eased") == "1"
    if row.get("rect0_eased") != str(int(eased)):
        raise ValueError("wrong rect0 smoothing source")
    try:
        rect = tuple(int(row["rect0_"+k]) for k in "xywh")
        source = [float(row["control_"+k] if eased else frame[k]) for k in "xywh"]
    except KeyError as exc:
        raise ValueError("missing interface geometry") from exc
    if not all(map(math.isfinite, source)):
        raise ValueError("invalid interface source")
    for j, limit in enumerate((width, height)):
        lo, hi = rect[j], rect[j]+rect[j+2]
        # The source is rounded to six decimals in the text log. A C++ float
        # can lie either side of a half pixel at this precision.
        start = min(limit-1, max(0, source[j]))
        end = min(limit, max(lo+1, source[j]+source[j+2]))
        if not (0 <= lo < hi <= limit and abs(start-lo) <= .501 and abs(end-hi) <= .501):
            raise ValueError("rect0 disagrees with its clipped source")
    return rect


def interface_center(rect):
    return rect[0]+rect[2]//2, rect[1]+rect[3]//2


def extra_events(row, frame, *, v82=False):
    if v82:
        if row["motion_gate_reason"] == SCALE_EVENTS[0]:
            if (row.get("shrink_supported") != "1" or frame["accepted"] != "0" or
                    row["template_action"] != "NONE"):
                raise ValueError("shrink probe requires corroboration and no acceptance or learning")
            yield SCALE_EVENTS[0]
        for key in SCALE_EVENTS[1:]:
            if row.get(key, "0") not in ("0", "1"):
                raise ValueError("invalid vehicle scale flag")
            if row.get(key) == "1":
                yield key
    for reason, key in EXTRA_EVENTS.items():
        if row[key] == reason:
            if frame["accepted"] == "1" or row["template_action"] == "STAGE_RECENT":
                raise ValueError("rejected candidate cannot be staged or accepted")
            yield reason
    if row.get("coast_blended") not in ("0", "1"):
        raise ValueError("missing or invalid coast blend diagnostic")
    if row["coast_blended"] == "1":
        if (frame["source"] != "MOTION_SEARCH" or frame["accepted"] != "0"
                or frame["phase"] != "SEARCHING" or row["motion_control_authorized"] != "1"
                or row["state_change_reason"] == "VEHICLE_PREDICTION_TAKEOVER"):
            raise ValueError("unexpected blend outside motion search")
        yield "coast_blended"


def verify_diagnostic(row, frame, j, *, v82=False, v85=False):
    if (row["frame"] != str(j) or row["target"] != frame["target"]
            or row["observation_valid"] != frame["observed"]
            or any(row[k] not in ("0", "1") for k in FLAGS)
            or any(not row[k] for k in REASONS)
            or row["selected_template"] not in ("RECENT", "SAFE", "STAGED", "ANCHOR")
            or row["template_action"] not in ("NONE", "STAGE_RECENT", "COMMIT_RECENT", "ROLLBACK_RECENT")
            or row["template_transition_result"] not in
                ("NONE", "PENDING", "APPLIED", "PREPARE_FAILED", "TRACKER_REJECTED")):
        raise ValueError("invalid vehicle diagnostic or frame binding")
    retained = row["recovery_reason"] == "RECOVERY_RETAINED_RECENT"
    if (not v85 and row["recovery_reason"] in RESUME_EVENTS or
            retained != (row["template_transition_reason"] == "DISCARD_OFFSET_TRIAL")):
        raise ValueError("unexpected trial discard or recovery profile")
    if retained and (
            row["template_action"] != "ROLLBACK_RECENT" or
            row["template_transition_result"] != "APPLIED" or
            frame["control"] != "1" or
            row["selected_template"] != "RECENT" or frame["reacquired"] != "0" or
            frame["accepted"] != "1" or frame["source"] != "OBSERVATION" or
            frame["phase"] != "TRACKING" or frame["observed"] != "1"):
        raise ValueError("invalid retained Recent after trial discard")
    numeric = list(PREDICTION)
    for pair in (("recent_width", "recent_height"), ("recent_score", "recent_peak_margin")):
        if any(k in row for k in pair):
            numeric.extend(pair)
    if (any(k not in row or not math.isfinite(float(row[k])) for k in numeric)
            or ("recent_width" in row and ("recent_score" not in row or
                min(float(row[k]) for k in ("recent_width", "recent_height")) <= 0))):
        raise ValueError("invalid recent response or prediction")
    if (frame["source"] == "MOTION_SEARCH" and
            (row["motion_control_authorized"] != "1" or row["observation_present"] != "0"
             or frame["phase"] != "SEARCHING" or frame["accepted"] != "0")):
        raise ValueError("invalid motion search control")
    shifted = row.get("shrink_blended") == "1"
    if row["state_change_reason"] == "VEHICLE_AWAITING_OBSERVATION" and (
            frame["phase"] != "SEARCHING" or frame["source"] != "NONE"
            or any(frame[k] != "0" for k in ("control", "accepted", "observed", "reacquired"))
            or row["motion_control_authorized"] != "0" or row["observation_present"] != "0"):
        raise ValueError("invalid post-takeover wait")
    takeover = row["state_change_reason"] == "VEHICLE_PREDICTION_TAKEOVER"
    if shifted and not (v82 and takeover):
        raise ValueError("unexpected shrink blend outside V8.2 takeover")
    if takeover:
        # Tracking may follow a dual-confirmed visual tracklet in V8.2.
        # Independent prediction must still be the only source of control.
        axes = ("x", "y", "w", "h")
        if (frame["source"] != "MOTION_SEARCH" or frame["reacquired"] != "0"
                or (v82 and any(float(row["control_"+k]) != float(row["prediction_"+k]) for k in axes))
                or (not shifted and any(float(frame[k]) != float(row["prediction_"+k]) for k in axes))):
            raise ValueError("takeover must publish the independent prediction")


def extent_metrics(episode, refs):
    """Keep box fit separate from acceptance and identity, only use full visible labels."""
    for frame, ref in zip(episode[1:], refs[1:]):
        if ref["state"] != "visible" or ref["truth"] is None:
            continue
        truth = ref["truth"]
        box = ev.vehicle.corners([float(frame[k]) for k in "xywh"])
        overlap = area(intersect(box, truth))
        predicted, expected = area(box), area(truth)
        if min(predicted, expected) <= 0:
            raise ValueError("invalid visible tracking or reference box")
        yield frame["accepted"] == "1" and frame["observed"] == "1", dict(
            area_ratio=predicted/expected, coverage=overlap/expected, occupancy=overlap/predicted)


def extent_summary(rows):
    def summarize(boxes):
        return {k: stats((b[k] for b in boxes), 1) for k in boxes[0]} if boxes else {}
    return dict(visible=summarize([box for _, box in rows]),
                accepted=summarize([box for accepted, box in rows if accepted]))


def diagnostics(stdout, episodes, targets, report, *, v81=False, v82=False, v83=False, v84=False, v85=False):
    reasons = {**EVENTS, **RESUME_EVENTS} if v85 else EVENTS
    rows = keyed(stdout.splitlines(), "VEHICLE_DIAG", "id")
    # Existing V8.3 archives have no tight_output flag. Preserve their exact JSON.
    has_extent = v84 or (v83 and any("tight_output" in row for row in rows.values()))
    events, counts, unaccepted = [], Counter(), Counter()
    transactions = []
    for name, episode in episodes.items():
        track = report["tracks"][name]
        track["returns"] = [e for e in report["returns"] if e["target"] == name]
        track["callback_ms"] = stats([(int(r["end_us"])-int(r["begin_us"]))/1000
                                      for r in episode[1:]], 1)
        for j, frame in enumerate(episode[1:], 1):
            row = rows.pop(int(frame["id"]), None)
            if row is None:
                raise ValueError("missing vehicle diagnostic")
            verify_diagnostic(row, frame, j, v82=v82, v85=v85)
            if has_extent and "tight_output" not in row:
                raise ValueError("missing tight output diagnostic")
            counts.update(transitions(row, frame, v83, tight=v84))
            if has_extent:
                interface_rect(row, frame, 1920, 1080, tight=v84)
            if v81:
                counts.update(extra_events(row, frame, v82=v82))
            tx = int(row.get("template_transaction", "-1"))
            if row["template_action"] == "NONE":
                if tx != 0 or row["template_transition_result"] != "NONE":
                    raise ValueError("unexpected template transaction")
            else:
                if tx <= (transactions[-1]["id"] if transactions else 0):
                    raise ValueError("template transaction did not advance across targets")
                if row["template_transition_result"] != "APPLIED":
                    raise ValueError("template transaction failed")
                transactions.append(dict(target=name, frame=j, id=tx, action=row["template_action"]))
            ref = targets[name][j]
            state = "unlabeled" if ref["state"] == "visible" and ref["truth"] is None else ref["state"]
            if frame["source"] == "OBSERVATION" and frame["accepted"] == "0":
                unaccepted[state] += 1
            for reason, key in reasons.items():
                if row[key] == reason:
                    counts[reason] += 1
                    events.append(dict(target=name, frame=j, state=state, reason=reason,
                                       source=frame["source"], accepted=frame["accepted"] == "1",
                                       template=row["selected_template"], action=row["template_action"],
                                       result=row["template_transition_result"],
                                       recent={k: float(v) for k, v in row.items() if k.startswith("recent_")}))
    if rows:
        raise ValueError("unexpected vehicle diagnostic")
    names = (*reasons, *EXTRA_EVENTS, "coast_blended") if v81 else reasons
    if v82:
        names = (*names, *SCALE_EVENTS)
    if v83:
        names = (*names, *TRANSITION_FLAGS)
        if counts["crop_refreshed"]:
            names += ("crop_refreshed",)
    if has_extent:
        names += TIGHT_FLAGS
    result = dict(counts={k: counts[k] for k in names}, events=events, transactions=transactions,
                  unaccepted_observation_control=dict(unaccepted))
    if has_extent:
        per_target = {k: list(extent_metrics(v, targets[k])) for k, v in episodes.items()}
        result["extent"] = dict(
            **extent_summary([r for rows in per_target.values() for r in rows]),
            tracks={k: extent_summary(v) for k, v in per_target.items()},
            rules="Non-init visible tracking_bbox vs measured box. Area ratio = tracking/truth. "
                  "Coverage = intersection/truth. Occupancy = intersection/tracking. "
                  "Accepted requires an observed and accepted frame, regardless of IoU.")
    return result


def score(stdout, stderr, identity, controller, targets):
    if controller not in PROFILES or identity["manifest"] != ev.STAGED:
        raise ValueError("expected a registered vehicle profile with the original staged detector")
    episodes, meta = ev.parse(stdout, stderr, identity, targets, controller_sha256=controller)
    report = ev.evaluate(episodes, targets)
    if report["flag_inconsistencies"]:
        raise ValueError("inconsistent observation or control flags")
    detail = diagnostics(stdout, episodes, targets, report, v81=controller in (V81, V82, V83, V84, V85, V86),
                         v82=controller in (V82, V83, V84, V85, V86), v83=controller in (V83, V84, V85, V86),
                         v84=controller in (V84, V85, V86), v85=controller in (V85, V86))
    return dict(**meta, **report, profile=PROFILES[controller], diagnostics=detail)


def run(a):
    targets = ev.truth(a.root, a.vehicle)
    identity, thresholds = ev.bundle_identity(a.bundle)
    if digest(a.seeds) != ac.SEEDS or any(digest(a.tracker/k) != v for k, v in ac.TRACKER.items()):
        raise ValueError("changed initialization or tracker files")
    out, err = a.stdout.read_bytes(), a.stderr.read_bytes()
    report = score(out.decode(errors="replace"), err.decode(errors="replace"),
                   dict(identity, binary=digest(a.binary)), digest(a.controller), targets)
    report.update(thresholds=thresholds, tracker_files=ac.TRACKER,
                  stdout_sha256=hashlib.sha256(out).hexdigest(),
                  stderr_sha256=hashlib.sha256(err).hexdigest(),
                  vehicle_identity_sha256=ev.CARS, truth_version=ev.vehicle.VERSION, promotion=False,
                  scope="Paced RK3588 offline video, no camera commands or pod acceptance",
                  rules=dict(frame="zero based per car, initialization excluded from scores",
                             visible="tracking_bbox IoU, match requires accepted and observed IoU >= 0.45",
                             recovery="first match in continuous visible segment after full occlusion "
                                      "or exit, delay_ms from first visible entry to matched callback exit",
                             timing="callback excludes decode and pacing, FPS includes both after init",
                             control="algorithm flags only, motion search is not an accepted observation"))
    if a.check_only:
        if json.loads(a.out.read_text()) != report:
            raise ValueError("changed evaluation")
    else:
        dump(a.out, report)
    summary = {k: report[k] for k in ("profile", "states", "within_30_frames", "recovered", "returns")}
    print(json.dumps(dict(summary, counts=report["diagnostics"]["counts"], timing=report["timing"]),
                     sort_keys=True))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("stdout", "stderr", "root", "vehicle", "bundle", "tracker", "binary",
                 "controller", "seeds", "out"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--check-only", action="store_true")
    run(parser.parse_args())
