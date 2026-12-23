"""Data semantics and reviewed-vs-draft isolation for seq8–12."""
import csv
import json
from pathlib import Path
import sqlite3
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import passage_annotations as pa


BOX = [1., 3., 18., 10.]


def test_validation_package_only_selected_by_exact_manifest(tmp_path, monkeypatch):
    packages = (pa.DATA, pa.QUEUE, pa.CHECK, pa.TEMPORAL, pa.RESERVE, pa.VALIDATION,
                pa.HOLDBACK, pa.AUDIT, pa.CHALLENGE)
    assert len({p["dataset-manifest.json"] for p in packages}) == len(packages)
    for package in packages:
        monkeypatch.setattr(pa, "digest", lambda path, p=package: p["dataset-manifest.json"])
        assert pa.package_for(tmp_path) == package
    monkeypatch.setattr(pa, "digest", lambda path: "0" * 64)
    with pytest.raises(ValueError, match="unknown dataset"):
        pa.package_for(tmp_path)


def label(state, t=10):
    measured = state in (pa.VISIBLE, pa.PARTIAL)
    return dict(frame_id=t, target_state=state, annotation_policy_version="1.1",
                ground_truth_schema_version="1.2", target_bbox_xywh=None, visible_bbox_xywh=None,
                estimated_bbox_xywh=None, estimate_available=False, candidate_distractors=[],
                distractors=[], target_id="van", episode_id="van_full_object",
                bbox_valid=False, visible_bbox_valid=False, review_status=pa.PENDING,
                bbox_source="not_available", identity_status="ambiguous",
                local_frame_id=t-10, timestamp_us=t*30000, ui_frame=t+1, pts=t*512,
                raw_crop_sha256="input", candidate_bbox_xywh=BOX if measured else None,
                candidate_source="raw_image_keypoint" if measured else "not_available",
                candidate_box_role={pa.VISIBLE: "full_object", pa.PARTIAL: "visible_part"}.get(state))


def prediction(**changes):
    return {**dict(accepted="1", observation_valid="1", control_valid="1", reacquired="0",
                   control_source="OBSERVATION", tracking_x=1, tracking_y=3,
                   tracking_width=18, tracking_height=10), **changes}


@pytest.mark.parametrize("state", pa.STATES)
def test_no_automatic_promotion(state):
    ref = label(state)
    assert pa.reference(ref, True) == ref["candidate_bbox_xywh"]
    with pytest.raises(ValueError):
        pa.reference(ref, False)
    checked = dict(ref, review_status=pa.CONFIRMED.get(state, "manual_confirmed_no_bbox"),
                   identity_status="ambiguous" if state == pa.UNKNOWN else "certain")
    if state in pa.CONFIRMED:
        checked.update(visible_bbox_xywh=BOX, visible_bbox_valid=True, bbox_source="human_confirmed")
        if state == pa.VISIBLE:
            checked.update(target_bbox_xywh=BOX, bbox_valid=True)
    checked["candidate_bbox_xywh"] = [100., 100., 10., 30.]
    assert pa.reference(checked, False) == ref["candidate_bbox_xywh"]
    with pytest.raises(ValueError):
        pa.reference(checked, True)


def test_no_label_from_click_partial_or_estimated_full_extent():
    with pytest.raises(ValueError):
        pa.reference(dict(label(pa.PARTIAL), candidate_bbox_xywh=None, init_bbox_xywh=BOX), True)
    with pytest.raises(ValueError):
        pa.reference(dict(label(pa.PARTIAL), candidate_box_role="full_object"), True)
    with pytest.raises(ValueError):
        pa.reference(dict(label(pa.PARTIAL), target_bbox_xywh=BOX, bbox_valid=True,
                          review_status="manual_confirmed_partial_visible", identity_status="certain",
                          bbox_source="human_confirmed", visible_bbox_xywh=BOX,
                          visible_bbox_valid=True), False)
    for state in (pa.HIDDEN, pa.OUT, pa.UNKNOWN):
        with pytest.raises(ValueError):
            pa.reference(dict(label(state), candidate_bbox_xywh=BOX), True)
        ref = dict(label(state), estimated_bbox_xywh=BOX, estimate_available=True,
                   review_status="manual_confirmed_no_bbox",
                   identity_status="ambiguous" if state == pa.UNKNOWN else "certain")
        p = pa.measurement(prediction(), ref, True, False)
        assert p["iou"] is p["error_px"] is None


@pytest.mark.parametrize("bad", ([0, 0, float("nan"), 1], [1, 1, 4, -1],
                                 [1, 0, 3840, 55], [0, 2, False, 14], [0, 0, 1]))
def test_reject_invalid_pixel_geometry(bad):
    with pytest.raises(ValueError):
        pa.reference(dict(label(pa.VISIBLE), candidate_bbox_xywh=bad), True)


def test_missing_is_retained_a8_and_motion_are_not_accepted():
    visible = label(pa.VISIBLE)
    predicted = prediction(accepted="0", observation_valid="0", control_source="MOTION_SEARCH")
    pts = [pa.measurement(prediction(), visible, True, True),
           pa.measurement(predicted, visible, False, True),
           pa.measurement(prediction(observation_valid="0"), visible, True, True),
           pa.measurement(prediction(accepted="0"), visible, True, True)]
    result = pa.stats(pts)[pa.VISIBLE]
    assert result["frames"] == 4 and result["missing"] == 3
    assert result["accepted"] == result["matches50"] == result["predicted"] == 1
    assert result["a8"] == 3 and result["mean_iou_observed"] == 1
    assert all(q["iou"] is None and q["error_px"] is None for q in pts[1:])


def test_partial_is_center_only_neighbor_is_a_geometric_hint():
    ref = label(pa.PARTIAL)
    ref["candidate_distractors"] = [dict(same_class=True, distractor_id="other",
                                         bbox_xywh=[4, 7, 18, 10])]
    hit = pa.measurement(prediction(tracking_x=4, tracking_y=7), ref, True, True)
    assert hit["error_px"] == 5 and hit["iou"] is None and hit["nearer_neighbor"] == "other"
    empty = pa.measurement(prediction(accepted="0"), ref, False, True)
    assert empty["nearer_neighbor"] is empty["error_px"] is None
    stats = pa.stats([hit, empty])[pa.PARTIAL]
    assert stats["median_error_px"] == stats["p95_error_px"] == 5 and stats["missing"] == 1


def test_event_timelines_are_split_at_the_next_loss():
    states = [pa.HIDDEN, pa.HIDDEN, pa.UNKNOWN, pa.PARTIAL, pa.VISIBLE, pa.VISIBLE, pa.OUT,
              pa.PARTIAL, pa.VISIBLE, pa.VISIBLE, pa.VISIBLE]
    points = [pa.measurement(prediction(reacquired=str(int(i == 3))), label(s, i+10), True, True)
              for i, s in enumerate(states)]
    a, b = pa.events(points)
    assert (a["first"], a["last"], a["accepted"], a["a8"]) == (10, 11, 2, 2)
    assert a["first_visible"] == a["internal_return"] == 13 and a["first_full"] == 14
    assert a["first_match50"] == 14 and a["first_three_match50"] is None
    assert b["state"] == pa.OUT and b["first_three_match50"] == 18
    assert pa.events(points[:2])[0]["first_match50"] is None


def test_sqlite_read_only_episode_requires_revision_and_bound_video(tmp_path):
    file = tmp_path/"work.sqlite"
    ep = dict(target_id="van", episode_id="van_full_object", first_frame=10,
              last_frame=10, init_frame=10, init_bbox_xywh=BOX)
    video = dict(width=3840, height=2160, frame_count=200, sha256="sha")
    db = sqlite3.connect(file)
    with db:
        db.execute("CREATE TABLE video(id,info)")
        db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(video),))
        db.execute("CREATE TABLE episodes (id,target_id,category,target_scope,init_frame,init_box)")
        db.execute("INSERT INTO episodes VALUES('van_full_object','van','vehicle','full_object',10,?)",
                   (json.dumps(BOX),))
        db.execute("CREATE TABLE frames(episode_id,frame_id,data,revision)")
        db.execute("INSERT INTO frames VALUES('van_full_object',10,?,0)", (json.dumps(label(pa.OUT)),))
    with pytest.raises(ValueError, match="unreviewed"):
        pa.selected_frames(file, ep, video)
    with db:
        db.execute("UPDATE frames SET revision=1")
    db.close()
    before = file.read_bytes()
    assert pa.selected_frames(file, ep, video) == [dict(label(pa.OUT), review_revision=1)]
    with pytest.raises(ValueError, match="video mismatch"):
        pa.selected_frames(file, ep, dict(video, sha256="another"))
    assert before == file.read_bytes()


def test_frame_id_and_ui_time_must_match():
    refs = [label(pa.PARTIAL, t) for t in (10, 11)]
    times = {i: (i*30000, i*512, {"van": "input"}) for i in (10, 11)}
    ep = dict(frames=2, first_frame=10, target_id="van", episode_id="van_full_object")
    pa.check_rows(refs, ep, times, True)
    for wrong in ([refs[1], refs[0]], refs[:1], [refs[0], dict(refs[1], ui_frame=11)],
                  [refs[0], dict(refs[1], pts=1)], [refs[0], dict(refs[1], raw_crop_sha256="other")]):
        with pytest.raises(ValueError):
            pa.check_rows(wrong, ep, times, True)


def test_no_silent_draft_scoring():
    with pytest.raises(ValueError, match="choose"):
        pa.dataset(Path("absent"), [], False, None)
    with pytest.raises(ValueError, match="choose"):
        pa.dataset(Path("absent"), [], True, Path("another"))


def test_source_index_rejects_repeated_packet_even_if_file_digest_matches(tmp_path):
    file = tmp_path/"index.csv"
    video = dict(frame_count=2, frame_index=file.name)
    for pts in [512, 0]:
        with file.open("w") as fd:
            csv.writer(fd).writerows([
                ("frame_id", "ui_frame", "pts", "timestamp_us", "cropped_targets", "raw_crops_sha256"),
                (0, 1, 0, 0, "van car", "a b"), (1, 2, pts, round(pts*1e6/15360), "", "")])
        video["frame_index_sha256"] = pa.digest(file)
        if pts:
            assert pa.index(tmp_path, video)[0][2] == {"van": "a", "car": "b"}
        else:
            with pytest.raises(ValueError, match="frame/PTS"):
                pa.index(tmp_path, video)
