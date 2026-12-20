"""Verify one paced RK3588 vehicle replay with per-frame diagnostics."""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path

from . import concurrent as ac, tracking_eval as ev
from .benchmark import keyed, stats
from .io_utils import digest, dump

V6 = "2e35228ba84d179771c28318f8fe5fbc3539a1fe961820a9651ab30ca89f3399"
V7 = "865fe11b65f01dd5780d1ff50ad1ba5491acc5e8ba7869f7ae35b6a3d172826d"
V8 = "e9e01ec914696b9c01e8e4fec134ae4c4b0ed8b9852848d136a28af0995ef1d6"
V81 = "f72bbb7af846aa78fa82f247d1aadee5f9ade0a6609af3070408211e3a20e417"
V82 = "8c69e54528dd0a7c236d61a488a2e41b4569219f7d240a3f61b9eef1961a5928"
V83 = "8c4312291a8a090077e1e0352399af3223627671564a2efb6b201cef88adc1cb"
PROFILES = {V6: "v6", V7: "v7", V8: "v8", V81: "v81", V82: "v82", V83: "v83"}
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
EXTRA_EVENTS = {"VEHICLE_BORDER_FRAGMENT": "motion_gate_reason",
                "VEHICLE_RECOVERY_EXTENT_CONFLICT": "recovery_reason"}


SCALE_EVENTS = ("VEHICLE_SHRINK_PROBE", "shrink_blended", "suspected_crop", "larger_crop")
TRANSITION_FLAGS = ("control_eased", "tracking_eased")


def transitions(row, frame, enabled):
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
            if (not enabled or frame["accepted"] != "1" or frame["observed"] != "1"
                    or frame["reacquired"] != "0" or frame["phase"] != "TRACKING"
                    or frame["source"] != "OBSERVATION" or frame["control"] != "1"
                    or row["template_action"] != "NONE" or row["observation_present"] != "1"):
                raise ValueError("unexpected scale transition on unverified observation")
            yield flag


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


def verify_diagnostic(row, frame, j, *, v82=False):
    if (row["frame"] != str(j) or row["target"] != frame["target"]
            or row["observation_valid"] != frame["observed"]
            or any(row[k] not in ("0", "1") for k in FLAGS)
            or any(not row[k] for k in REASONS)
            or row["selected_template"] not in ("RECENT", "SAFE", "STAGED", "ANCHOR")
            or row["template_action"] not in ("NONE", "STAGE_RECENT", "COMMIT_RECENT", "ROLLBACK_RECENT")
            or row["template_transition_result"] not in
                ("NONE", "PENDING", "APPLIED", "PREPARE_FAILED", "TRACKER_REJECTED")):
        raise ValueError("invalid vehicle diagnostic or frame binding")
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


def diagnostics(stdout, episodes, targets, report, *, v81=False, v82=False, v83=False):
    rows = keyed(stdout.splitlines(), "VEHICLE_DIAG", "id")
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
            verify_diagnostic(row, frame, j, v82=v82)
            counts.update(transitions(row, frame, v83))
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
            for reason, key in EVENTS.items():
                if row[key] == reason:
                    counts[reason] += 1
                    events.append(dict(target=name, frame=j, state=state, reason=reason,
                                       source=frame["source"], accepted=frame["accepted"] == "1",
                                       template=row["selected_template"], action=row["template_action"],
                                       result=row["template_transition_result"],
                                       recent={k: float(v) for k, v in row.items() if k.startswith("recent_")}))
    if rows:
        raise ValueError("unexpected vehicle diagnostic")
    names = (*EVENTS, *EXTRA_EVENTS, "coast_blended") if v81 else EVENTS
    if v82:
        names = (*names, *SCALE_EVENTS)
    if v83:
        names = (*names, *TRANSITION_FLAGS)
        if counts["crop_refreshed"]:
            names += ("crop_refreshed",)
    return dict(counts={k: counts[k] for k in names}, events=events, transactions=transactions,
                unaccepted_observation_control=dict(unaccepted))


def score(stdout, stderr, identity, controller, targets):
    if controller not in PROFILES or identity["manifest"] != ev.STAGED:
        raise ValueError("expected V6 or V7 or V8 or V8.1 or V8.2 or V8.3 with the original staged detector")
    episodes, meta = ev.parse(stdout, stderr, identity, targets, controller_sha256=controller)
    report = ev.evaluate(episodes, targets)
    if report["flag_inconsistencies"]:
        raise ValueError("inconsistent observation or control flags")
    detail = diagnostics(stdout, episodes, targets, report, v81=controller in (V81, V82, V83),
                         v82=controller in (V82, V83), v83=controller == V83)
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
