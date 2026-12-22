"""CSV interchange and evidence boundaries for the portable occlusion scorer."""
import csv
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import passage_annotations as pa, score_occlusion as sc


def frame(i, state):
    role = {pa.VISIBLE: "full_object", pa.PARTIAL: "visible_part"}.get(state)
    return dict(frame_id=10+i, local_frame_id=i, ui_frame=11+i, pts=512*(i+10),
                timestamp_us=round(1e6*(i+10)/30), target_state=state, annotation_policy_version="1.1",
                ground_truth_schema_version="1.2", target_bbox_xywh=None, visible_bbox_xywh=None,
                bbox_valid=False, visible_bbox_valid=False, estimated_bbox_xywh=None,
                estimate_available=False, candidate_bbox_xywh=[1, 3, 18, 10] if role else None,
                candidate_box_role=role, candidate_source="raw_image_keypoint" if role else "not_available",
                candidate_distractors=[], review_status=pa.PENDING, identity_status="ambiguous",
                bbox_source="not_available", episode_id="van_full_object")


@pytest.fixture()
def refs():
    return [frame(i, s) for i, s in enumerate((pa.VISIBLE, pa.HIDDEN, pa.PARTIAL, pa.VISIBLE,
                                              pa.VISIBLE, pa.VISIBLE, pa.OUT, pa.UNKNOWN))]


def csv_file(path, refs, *, base="local", change=None, header=None):
    cols = ["frame_id", "accepted", *sc.BOX]
    rows = [[r[sc.BASES[base]], int(i != 1), *([1, 3, 18, 10] if i != 1 else [""]*4)]
            for i, r in enumerate(refs)]
    if header:
        cols.extend(header)
        for row, ref in zip(rows, refs, strict=True):
            row.extend(ref[k] for k in header)
    if change:
        change(cols, rows)
    with path.open("w", newline="") as fd:
        csv.writer(fd).writerows([cols, *rows])
    return sc.digest(path)


@pytest.mark.parametrize("base", sc.BASES)
def test_time_base_state_and_missing_fields(tmp_path, refs, base):
    dest = tmp_path/"tracking.csv"
    sha = csv_file(dest, refs, base=base, header=("timestamp_us", "ui_frame", "local_frame_id", "pts"))
    rows, fields = sc.predictions(dest, sha, refs, base)
    assert not any(fields.values())
    points, events = sc.episode(rows, refs, True, fields)
    summary = sc.measures(points, fields)
    assert len(points) == len(refs)-1 and summary[pa.VISIBLE]["matches50"] == 3
    assert summary[pa.VISIBLE]["frames"] == 3 and summary[pa.PARTIAL]["median_error_px"] == 0
    assert summary[pa.HIDDEN]["accepted"] == 0 and summary[pa.OUT]["accepted"] == 1
    assert all(summary[state][name] is None for state in pa.STATES for name in sc.TELEMETRY)
    assert events[0]["first_visible"] == 12 and events[0]["first_three_match50"] == 13
    assert events[0]["a8"] is None and events[0]["internal_return"] is None
    assert events[1]["first_visible"] is None and points[-1]["iou"] is None


def test_motion_and_control_are_not_observations(tmp_path, refs):
    def add(columns, rows):
        columns.extend(["a8_available", "control_valid", "control_source", "reacquired",
                        "observation_valid"])
        for i, r in enumerate(rows):
            r.extend([int(i == 6), 1, "MOTION_SEARCH" if i == 1 else "OBSERVATION", int(i == 2),
                      int(i not in (1, 6))])
    dest = tmp_path/"track.csv"
    rows, fields = sc.predictions(dest, csv_file(dest, refs, change=add), refs, "local")
    assert all(fields.values())
    points, events = sc.episode(rows, refs, True, fields)
    assert points[0]["predicted"] and points[0]["control"] and not points[0]["accepted"]
    assert events[0]["internal_return"] == 12 and events[0]["a8"] == 0
    assert events[1]["accepted"] == 0 and events[1]["a8"] == 1


@pytest.mark.parametrize("change", [
    lambda h, r: r.pop(0),
    lambda h, r: r.pop(),
    lambda h, r: r.append(r[-1]),
    lambda h, r: r.reverse(),
    lambda h, r: r[2].__setitem__(0, 1),
    lambda h, r: r[0].__setitem__(-1, 123),
    lambda h, r: r[0].__setitem__(1, "true"),
    lambda h, r: r[0].__setitem__(2, "-0.1"),
    lambda h, r: r[3].__setitem__(4, 0),
    lambda h, r: r[4].__setitem__(2, "nan"),
    lambda h, r: r[5].__setitem__(3, "inf"),
    lambda h, r: r[5].__setitem__(2, 3840),
    lambda h, r: r[2].__setitem__(5, ""),
    lambda h, r: r[1].__setitem__(4, 2),
    lambda h, r: r[0].pop(),
    lambda h, r: r[0].append(1),
    lambda h, r: h.__setitem__(1, "display"),
    lambda h, r: h.__setitem__(-1, "frame_id"),
    lambda h, r: h.__setitem__(-1, "reacquired"),
    lambda h, r: h.__setitem__(-1, "control_source"),
])
def test_misalignment_and_bad_fields_rejected(tmp_path, refs, change):
    path = tmp_path/"run.csv"
    sha = csv_file(path, refs, header=("pts",), change=change)
    with pytest.raises(ValueError):
        sc.predictions(path, sha, refs, "local")


def test_inconsistent_prediction_flags_rejected(tmp_path, refs):
    path = tmp_path/"run.csv"
    for col, flag in [("reacquired", 1), ("control_source", "MOTION_SEARCH")]:
        def add(columns, rows):
            columns.append(col)
            for row in rows:
                row.append(flag)
        sha = csv_file(path, refs, change=add)
        with pytest.raises(ValueError):
            sc.predictions(path, sha, refs, "local")


def test_input_binding_and_missing_telemetry(tmp_path, refs):
    video = tmp_path/"seq8.mov"
    video.write_bytes(b"source")
    value = {"video": video.name, "video_sha256": sc.digest(video), "first_frame": 10,
             "last_frame": 17, "init_bbox_xywh": [1, 3, 18, 10]}
    req = {"clips": {"van": value}}
    path = tmp_path/"run.csv"
    sub = tmp_path/"input.json"
    data = dict(plan=req, algorithm_id="tracker", config_id="config", frame_base="local",
                results={"van": {"csv": path.name, "sha256": csv_file(path, refs)}})
    labels = {"van": refs}

    def score(d):
        sub.write_text(json.dumps(d))
        return sc.score(labels, req, sub, True, tmp_path)
    out = score(data)
    assert not out["formal_evaluation_authorized"] and out["identity_accuracy"] is None
    assert out["label_source"] == "candidate" and out["video_hashes_verified"]
    assert all(p["a8"] is None for p in out["runs"]["van"]["points"])
    for change in (dict(algorithm_id=""), dict(config_id=0), dict(results={}), dict(frame_base="ui"),
                   dict(frame_base="bad"), dict(plan={}), dict(results={"van": {"csv": path.name}})):
        with pytest.raises(ValueError):
            score(dict(data, **change))
    for key in value:
        with pytest.raises(ValueError, match="different inputs"):
            score(dict(data, plan={"clips": {"van": {**value, key: 9}}}))
    video.write_bytes(b"wrong video")
    with pytest.raises(ValueError, match="changed input"):
        score(data)
    video.write_bytes(b"source")
    path.write_text(path.read_text()+"\n")
    with pytest.raises(ValueError, match="changed predictions"):
        score(data)
    sub.write_text('{"plan": {}, "plan": {}}')
    with pytest.raises(ValueError, match="duplicate"):
        sc.read_json(sub)


def test_unknown_dataset_and_incomplete_cli_rejected(tmp_path, monkeypatch):
    (tmp_path/"dataset-manifest.json").write_text("{}")
    with pytest.raises(ValueError, match="unknown dataset"):
        pa.package_for(tmp_path)
    for options in (["--report", "test.json"], ["--plan", "test.json", "--allow-draft"],
                    ["--check", "test.json", "--submission", "input.json"]):
        monkeypatch.setattr(sys, "argv", ["score", "--data", str(tmp_path), *options])
        with pytest.raises(SystemExit) as exc:
            sc.main()
        assert exc.value.code == 2
    assert not (tmp_path/"test.json").exists()


def test_pairing_uses_all_frames_and_keeps_partial_separate():
    def point(frame_id, state, value):
        return dict(frame=frame_id, state=state, accepted=value is not None,
                    iou=value if state == pa.VISIBLE else None,
                    error_px=value if state == pa.PARTIAL else None)

    def build(values):
        states = 4*[pa.VISIBLE] + 4*[pa.PARTIAL] + [pa.HIDDEN, pa.OUT, pa.UNKNOWN]
        return [point(i, state, value) for i, (state, value) in enumerate(zip(states, values, strict=True))]

    a = build([.2, .9, None, .7, 5, 2, None, None, 1, 1, None])
    b = build([.5, .1, .6, None, 1, None, 7, None, None, 1, 1])
    paired = sc.paired_points(a, b)
    assert paired[pa.VISIBLE] == dict(common=2, gained=1, lost=1, missing_both=0,
                                      common_before_mean_iou=.55, common_after_mean_iou=.3,
                                      gained_mean_iou=.6, lost_mean_iou=.7, gained50=2, lost50=2)
    assert paired[pa.PARTIAL] == dict(common=1, gained=1, lost=1, missing_both=1,
                                      common_before_mean_error_px=5, common_after_mean_error_px=1,
                                      gained_mean_error_px=7, lost_mean_error_px=2)
    assert paired[pa.HIDDEN] == dict(common=0, gained=0, lost=1, missing_both=0)
    assert paired[pa.OUT]["common"] == paired[pa.UNKNOWN]["gained"] == 1
    for bad in [b[:-1], b[::-1], [dict(b[0], state=pa.UNKNOWN), *b[1:]]]:
        with pytest.raises(ValueError):
            sc.paired_points(a, bad)


def test_cli_recomputes_before_and_after(tmp_path, refs, monkeypatch):
    keys = {"van": refs}
    active = {"clips": {"van": {"first_frame": 10}}}
    monkeypatch.setattr(pa, "package_for", lambda data: pa.TEMPORAL)
    monkeypatch.setattr(pa, "dataset", lambda *args, **kwargs: (keys, {}))
    monkeypatch.setattr(sc, "plan", lambda *args: active)
    output = tmp_path/"results.json"
    for tag in ("before", "after"):
        path = tmp_path/(tag+".csv")
        sub = dict(plan=active, algorithm_id=tag, config_id="cfg", frame_base="local",
                   results={"van": {"csv": path.name, "sha256": csv_file(path, refs)}})
        (tmp_path/(tag+".json")).write_text(json.dumps(sub))
    options = ["score", "--data", str(tmp_path), "--allow-draft", "--submission",
               str(tmp_path/"after.json"), "--baseline", str(tmp_path/"before.json")]

    def run(action):
        monkeypatch.setattr(sys, "argv", [*options, action, str(output)])
        sc.main()

    run("--report")
    run("--check")
    report = sc.read_json(output)
    change = report["comparison"]
    assert change["baseline"]["algorithm_id"] == "before"
    assert change["baseline_telemetry"] == report["telemetry"]
    assert change["summary"] == change["runs"]["van"]
    assert change["summary"][pa.PARTIAL]["common"] == 1
    with pytest.raises(SystemExit):
        run("--report")
    report["comparison"]["summary"][pa.VISIBLE]["common"] = 99
    output.write_text(json.dumps(report))
    with pytest.raises(SystemExit):
        run("--check")
    (tmp_path/"before.csv").write_text("changed")
    with pytest.raises(SystemExit):
        run("--check")


def test_reject_reused_csv_or_inconsistent_columns(tmp_path, refs):
    path = tmp_path/"run.csv"
    item = dict(csv=path.name, sha256=csv_file(path, refs))
    sub = tmp_path/"input.json"
    req = {"clips": {"a": {}, "b": {}}}
    other = tmp_path/"b.csv"
    other.hardlink_to(path)
    for name in [path.name, other.name, "timed.csv"]:
        entry = dict(item, csv=name)
        reason = "reused file"
        if name == "timed.csv":
            def add(cols, rows):
                cols.append("a8_available")
                for row in rows:
                    row.append("0")
            entry["sha256"] = csv_file(tmp_path/name, refs, change=add)
            reason = "inconsistent telemetry"
        sub.write_text(json.dumps(dict(plan=req, algorithm_id="test", config_id="a",
                                       frame_base="local", results={"a": item, "b": entry})))
        with pytest.raises(ValueError, match=reason):
            sc.score({"a": refs, "b": refs}, req, sub, True)
