from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from road3 import vehicle_device_eval as vd
from test_road3_tracking_eval import replay


@pytest.fixture(scope="module")
def synthetic():
    identity = dict(binary="exe", model=vd.ev.MODEL, manifest=vd.ev.STAGED,
                    labels=vd.ev.LABELS, classes="3")
    targets, rows = {}, []
    for n, name in enumerate(vd.ev.vehicle.TARGETS):
        targets[name] = [dict(frame=j, target=name, roi=[n, 0, 416, 416], state="visible",
                              truth=[0, 0, 10, 10]) for j in range(vd.ac.FRAMES)]
        for j in range(1, vd.ac.FRAMES):
            i = n*vd.ac.FRAMES+j+1
            rows.append(f"VEHICLE_DIAG id={i} frame={j} target={name} motion_gate_reason=NONE"
                        " state_change_reason=NONE recovery_reason=NONE template_transition_reason=NONE"
                        " template_action=NONE template_transition_result=NONE template_transaction=0 selected_template=RECENT"
                        " observation_present=1 observation_valid=1 motion_control_authorized=0"
                        " safe_reused_recent=0 prediction_x=0 prediction_y=0 prediction_w=10 prediction_h=10"
                        " recent_score=0.99 recent_peak_margin=0.1 recent_width=10 recent_height=10")
    out, err = replay(targets, identity)
    return out+"\n"+"\n".join(rows), err, identity, targets


@pytest.mark.parametrize("controller", [vd.V6, vd.V7, vd.V8, vd.V81, vd.V82, vd.V83])
def test_vehicle_identity_and_no_trigger(synthetic, controller):
    out, err, identity, targets = synthetic
    if controller == vd.V83:
        out = out.replace("VEHICLE_DIAG ", "VEHICLE_DIAG control_eased=0 tracking_eased=0 ")
    if controller in (vd.V81, vd.V82, vd.V83):
        out = out.replace("VEHICLE_DIAG ", "VEHICLE_DIAG coast_blended=0 ")
    with pytest.raises(ValueError, match="expected V6 or V7"):
        vd.score(out, err, identity, vd.ac.CONTROLLER, targets)
    out = out.replace(vd.ac.CONTROLLER, controller)
    report = vd.score(out, err, identity, controller, targets)
    assert report["profile"] == vd.PROFILES[controller]
    assert report["states"]["visible"]["matched"] == 2700
    assert report["tracks"]["car_010"]["callback_ms"]["count"] == 270
    assert report["diagnostics"]["events"] == []
    assert ("coast_blended" in report["diagnostics"]["counts"]) == (controller in (vd.V81, vd.V82, vd.V83))
    with pytest.raises(ValueError, match="wrong replay identity"):
        vd.ev.parse(out, err, identity, targets)  # V5 parser still requires its original hash.
    with pytest.raises(ValueError, match="wrong replay identity"):
        vd.score(out, err, dict(identity, binary="changed"), controller, targets)
    with pytest.raises(ValueError, match="expected V6 or V7"):
        vd.score(out, err, dict(identity, manifest=vd.ev.FLAT), controller, targets)


def test_transition_does_not_authorize_control():
    frame = dict(accepted="1", observed="1", reacquired="0", phase="TRACKING",
                 control="1", source="OBSERVATION")
    row = dict(control_eased="1", tracking_eased="0", template_action="NONE", observation_present="1")
    assert list(vd.transitions(row, frame, True)) == ["control_eased"]
    refreshed = dict(row, control_eased="0", suspected_crop="1", crop_refreshed="1")
    assert list(vd.transitions(refreshed, frame, True)) == ["crop_refreshed"]
    with pytest.raises(ValueError, match="invalid refresh"):
        list(vd.transitions(dict(refreshed, suspected_crop="0"), frame, True))
    for key, value in (("accepted", "0"), ("observed", "0"), ("reacquired", "1"),
                       ("phase", "SEARCHING"), ("source", "MOTION_SEARCH"), ("control", "0")):
        with pytest.raises(ValueError):
            list(vd.transitions(row, {**frame, key: value}, True))
    with pytest.raises(ValueError):
        list(vd.transitions(row, frame, False))
    with pytest.raises(ValueError):
        list(vd.transitions({}, frame, True))


def test_v82_keeps_v81_diagnostics_but_binds_new_controller(synthetic):
    out, err, identity, targets = synthetic
    out = out.replace(vd.ac.CONTROLLER, vd.V82)
    with pytest.raises(ValueError, match="coast blend diagnostic"):
        vd.score(out, err, identity, vd.V82, targets)
    out = (out.replace("VEHICLE_DIAG ", "VEHICLE_DIAG coast_blended=0 ")
           .replace("phase=TRACKING accepted=1 observed=1", "phase=SEARCHING accepted=0 observed=0", 1)
           .replace("source=OBSERVATION", "source=MOTION_SEARCH", 1)
           .replace("observation_present=1 observation_valid=1 motion_control_authorized=0",
                    "observation_present=0 observation_valid=0 motion_control_authorized=1", 1)
           .replace("coast_blended=0", "coast_blended=1", 1))
    report = vd.score(out, err, identity, vd.V82, targets)
    assert report["profile"] == "v82" and report["diagnostics"]["counts"]["coast_blended"] == 1
    with pytest.raises(ValueError, match="wrong replay identity"):
        vd.score(out, err, identity, vd.V81, targets)


def test_template_transactions_span_targets(synthetic):
    out, err, identity, targets = synthetic
    out = out.replace(vd.ac.CONTROLLER, vd.V7)
    for n in (1, 2):
        old = next(s for s in out.splitlines() if s.startswith(
            f"VEHICLE_DIAG id={(n-1)*vd.ac.FRAMES+2} "))
        new = old.replace("template_action=NONE template_transition_result=NONE template_transaction=0",
                          f"template_action=STAGE_RECENT template_transition_result=APPLIED template_transaction={n}")
        out = out.replace(old, new)
    diag = vd.score(out, err, identity, vd.V7, targets)["diagnostics"]
    assert [r["id"] for r in diag["transactions"]] == [1, 2]
    for bad in ("APPLIED template_transaction=1", "PREPARE_FAILED template_transaction=2"):
        with pytest.raises(ValueError, match="template transaction"):
            vd.score(out.replace("APPLIED template_transaction=2", bad), err, identity, vd.V7, targets)


def test_vehicle_diagnostic_identity_and_takeover(synthetic):
    out, err, identity, targets = synthetic
    out = (out.replace(vd.ac.CONTROLLER, vd.V7)
           .replace("phase=TRACKING accepted=1 observed=1", "phase=SEARCHING accepted=0 observed=0", 1)
           .replace("source=OBSERVATION", "source=MOTION_SEARCH", 1)
           .replace("observation_present=1 observation_valid=1 motion_control_authorized=0",
                    "observation_present=0 observation_valid=0 motion_control_authorized=1", 1)
           .replace("motion_gate_reason=NONE", "motion_gate_reason=VEHICLE_FRAGMENT_HISTORY", 1)
           .replace("state_change_reason=NONE", "state_change_reason=VEHICLE_PREDICTION_TAKEOVER", 1)
           .replace("state_change_reason=NONE recovery_reason=NONE",
                    "state_change_reason=NONE recovery_reason=WEAK_RECOVERY_TEMPLATE_OFFSET", 1))
    report = vd.score(out, err, identity, vd.V7, targets)
    assert report["states"]["visible"]["source"]["MOTION_SEARCH"] == 1
    assert report["diagnostics"]["counts"]["VEHICLE_FRAGMENT_HISTORY"] == 1
    assert report["diagnostics"]["counts"]["VEHICLE_PREDICTION_TAKEOVER"] == 1
    assert report["diagnostics"]["counts"]["WEAK_RECOVERY_TEMPLATE_OFFSET"] == 1
    for old, new in (("VEHICLE_DIAG id=2 ", "missing id=2 "),
                     ("prediction_x=0", "prediction_x=10"),
                     ("motion_control_authorized=1", "motion_control_authorized=0"),
                     ("observation_valid=0", "observation_valid=1"),
                     ("frame=1 target=car_001", "frame=2 target=car_001"),
                     ("recent_height=10", "recent_height=nan")):
        with pytest.raises(ValueError):
            vd.score(out.replace(old, new, 1), err, identity, vd.V7, targets)
