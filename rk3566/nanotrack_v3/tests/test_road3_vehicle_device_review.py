import json
import os
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_device_eval as vd, vehicle_device_review as review
from test_road3_vehicle_device_eval import synthetic, TIGHT_FLAGS

SHRINK_FLAGS = " shrink_supported=0 shrink_blended=0"


@pytest.fixture
def augmented(synthetic):
    out = synthetic[0].replace(vd.ac.CONTROLLER, vd.V8)
    return out.replace("template_transaction=0", "template_transaction=0 coast_retained=0 trail_trimmed=0"
                       " control_x=1 control_y=2 control_w=9 control_h=10")


def test_legacy_replay_and_template(tmp_path, synthetic):
    path = tmp_path/"a7.stdout"
    path.write_text(synthetic[0].replace(vd.ac.CONTROLLER, vd.V7))
    log, _ = review.read_log(path, "exe", "a7")
    assert "control" not in review.observation(log, 2)
    assert review.sha(review.render_page(False, 6, 7).encode()) == (
        "71b3862bb95f97ddf31d72f743f88502b24491b60e495d801fe8c8d94c02e75e")
    with pytest.raises(ValueError, match="continuity"):
        review.read_log(path, "exe", "a7", v8=True)


def test_v8_profile_and_controls(tmp_path, augmented):
    path = tmp_path/"b8.stdout"
    path.write_text(augmented)
    log, _ = review.read_log(path, "exe", "b8", v8=True)
    assert review.observation(log, 2, v8=True)["control"] == [1, 2, 9, 10]
    with pytest.raises(ValueError, match="wrong replay"):
        review.read_log(path, "exe", "b7", v8=True)
    for old, new in (("control_w=9", "control_w=0"), ("control_y=2", "control_y=nan"),
                     ("coast_retained=0", "coast_retained=1"), ("trail_trimmed=0", "trail_trimmed=1")):
        path.write_text(augmented.replace(old, new, 1))
        with pytest.raises(ValueError):
            review.read_log(path, "exe", "b8", v8=True)


@pytest.mark.parametrize("version", ["81", "82"])
def test_blend_requires_motion_search(tmp_path, augmented, version):
    tag = "a"+version
    path = tmp_path/(tag+".stdout")
    out = augmented.replace(vd.V8, review.PROFILE[version])
    if version == "82":
        out = out.replace("trail_trimmed=0", "trail_trimmed=0"+SHRINK_FLAGS)
    for flag in ("", " coast_blended=2", " coast_blended=1"):
        path.write_text(out.replace("trail_trimmed=0", "trail_trimmed=0"+flag))
        with pytest.raises(ValueError, match="coast_blended"):
            review.read_log(path, "exe", tag, v8=True)
    out = (out.replace("trail_trimmed=0", "trail_trimmed=0 coast_blended=0")
           .replace("coast_blended=0", "coast_blended=1", 1)
           .replace("phase=TRACKING accepted=1 observed=1", "phase=SEARCHING accepted=0 observed=0", 1)
           .replace("source=OBSERVATION", "source=MOTION_SEARCH", 1)
           .replace("observation_present=1 observation_valid=1 motion_control_authorized=0",
                    "observation_present=0 observation_valid=0 motion_control_authorized=1", 1))
    path.write_text(out)
    log, _ = review.read_log(path, "exe", tag, v8=True)
    assert review.observation(log, 2, v8=True)["coast_blended"] is True
    assert review.observation(log, 3, v8=True)["coast_blended"] is False


def test_v82_takeover_corrects_tracking_only(tmp_path, augmented):
    path = tmp_path/"a82.stdout"
    out = (augmented.replace(vd.V8, vd.V82)
           .replace("trail_trimmed=0", "trail_trimmed=0 coast_blended=0"+SHRINK_FLAGS)
           .replace("phase=TRACKING accepted=1 observed=1", "phase=SEARCHING accepted=0 observed=0", 1)
           .replace("source=OBSERVATION", "source=MOTION_SEARCH", 1)
           .replace("observation_present=1 observation_valid=1 motion_control_authorized=0",
                    "observation_present=0 observation_valid=0 motion_control_authorized=1", 1)
           .replace("state_change_reason=NONE", "state_change_reason=VEHICLE_PREDICTION_TAKEOVER", 1)
           .replace("control_w=9", "control_w=10", 1)
           .replace("prediction_x=0 prediction_y=0", "prediction_x=1 prediction_y=2", 1)
           .replace("shrink_blended=0", "shrink_blended=1", 1))
    # The position correction may decay without a fresh detector-supported probe.
    path.write_text(out)
    log, _ = review.read_log(path, "exe", "a82", v8=True)
    sample = review.observation(log, 2, v8=True)
    assert sample["shrink_blended"] and not sample["shrink_supported"]
    assert sample["box"] != sample["control"] == sample["pred"]
    probe = out.replace("motion_gate_reason=NONE", "motion_gate_reason=VEHICLE_SHRINK_PROBE", 1)
    probe = probe.replace("shrink_supported=0", "shrink_supported=1", 1)
    path.write_text(probe)
    log, _ = review.read_log(path, "exe", "a82", v8=True)
    assert review.observation(log, 2, v8=True)["gate"] == "VEHICLE_SHRINK_PROBE"
    for old, new in (("shrink_blended=1", ""), ("shrink_blended=1", "shrink_blended=2"),
                     ("shrink_blended=1", "shrink_blended=0"),
                     ("shrink_supported=1", "shrink_supported=0"), ("control_x=1", "control_x=0"),
                     ("prediction_h=10", "prediction_h=11"), ("coast_blended=0", "coast_blended=1"),
                     ("VEHICLE_PREDICTION_TAKEOVER", "NONE"),
                     ("motion_control_authorized=1", "motion_control_authorized=0")):
        path.write_text(probe.replace(old, new, 1))
        with pytest.raises(ValueError, match="shrink"):
            review.read_log(path, "exe", "a82", v8=True)


def test_paired_tight_run_needs_both_versions_and_both_rounds(tmp_path, augmented, monkeypatch):
    run = tmp_path/"pair"
    args = ["--v84-run", str(run)]
    with pytest.raises(SystemExit):
        review.main(args)
    with pytest.raises(SystemExit):
        review.main([*args, "--v83-run", str(tmp_path/"archive")])
    assert review.comparison(False, None, None, run, run) == (83, 84)
    assert review.FIT_CLIP[0:4] == (5, 158, 181, 169)
    (run/"payload").mkdir(parents=True)
    (run/"logs").mkdir()
    binary = b"paired"
    (run/"payload/track").write_bytes(binary)
    for v in ("83", "84"):
        cfg = v.encode()
        (run/f"payload/v{v}.conf").write_bytes(cfg)
        monkeypatch.setattr(vd, "V"+v, review.sha(cfg))
        out = (augmented.replace(vd.V8, review.sha(cfg)).replace("binary=exe", "binary="+review.sha(binary))
               .replace("trail_trimmed=0", "trail_trimmed=0 coast_blended=0"+SHRINK_FLAGS+TIGHT_FLAGS))
        if v == "84":
            out = out.replace("tight_output=0", "tight_output=1", 1)
        for tag in ("a"+v, "b"+v):
            (run/f"logs/{tag}.stdout").write_text(out)
            (run/f"logs/{tag}.stderr").write_bytes(b"")
            report = dict(identity=dict(review.EXPECTED, binary=review.sha(binary),
                                        controller=review.sha(cfg), opencv="4.5.1"),
                          runtime="1.6", driver="0.7", stdout_sha256=review.sha(out.encode()),
                          stderr_sha256=review.sha(b""), vehicle_identity_sha256=review.CAR_SHA,
                          profile="v"+v)
            (run/f"{tag}.json").write_text(json.dumps(report))
    logs, hashes = review.verified_logs(run, 83, 84, None, None, run, run)
    assert set(logs) == {"a83", "b83", "a84", "b84"}
    assert hashes["v83/payload/track"] == hashes["v84/payload/track"]
    assert review.observation(logs["a84"], 2, v8=True)["tight_output"]
    assert not review.observation(logs["a83"], 2, v8=True)["tight_output"]
    (run/"b84.json").write_text(json.dumps(dict(report, driver="other")))
    with pytest.raises(ValueError, match="environments"):
        review.verified_logs(run, 83, 84, None, None, run, run)


@pytest.mark.parametrize("left,right", [("7", "81"), ("81", "82"), ("82", "83")])
def test_split_runs_and_report_identity(tmp_path, augmented, monkeypatch, left, right):
    baseline, extra = tmp_path/"original", tmp_path/"followup"
    if right == "83":
        args = ["--v83-run", str(extra)]
        with pytest.raises(SystemExit) as exc:
            review.main([*args, "--v82-run", str(extra)])
        assert exc.value.code == 2
    elif right == "82":
        args = ["--run", str(tmp_path/"unused"), "--v82-run", str(extra)]
        with pytest.raises(SystemExit) as exc:
            review.main([*args, "--v8"])
        assert exc.value.code == 2
        args.extend(["--v81-run", str(baseline)])
    else:
        args = ["--run", str(baseline), "--v81-run", str(extra)]
    with pytest.raises(SystemExit) as exc:
        review.main(args)
    assert exc.value.code == 2
    if right == "83":
        args.extend(["--v82-run", str(baseline)])
    else:
        args.append("--v8")
    src = tmp_path/"vehicle-v1"
    (src/"images").mkdir(parents=True)
    key = "car_001_001"
    image = "images/"+key+".png"
    header = b"\x89PNG\r\n\x1a\n"+bytes(8)+struct.pack(">II", 416, 416)
    (src/image).write_bytes(header)
    trace = dict(id=key, target="car_001", frame=1, roi=[0, 0, 416, 416],
                 truth=[0, 0, 10, 10], state="visible", partial_center=None)
    sample = dict(id=key, image=image, image_sha256=review.sha(header))
    def write_json(path, data):
        raw = json.dumps(data).encode()
        path.write_bytes(raw)
        return review.sha(raw)

    manifest = dict(video=review.EXPECTED["video"], input_sha256=write_json(src/"vehicle.jsonl", sample),
                    trace_sha256=write_json(src/"trace.jsonl", trace))
    monkeypatch.setattr(review, "CAR_SHA", write_json(src/"identity.json", manifest))
    monkeypatch.setattr(review, "V8_CLIPS", ((1, 1, 1, 1, "测试"),))
    for root, version in ((baseline, left), (extra, right)):
        (root/"payload").mkdir(parents=True)
        (root/"logs").mkdir()
        binary, cfg = root.name.encode(), version.encode()
        (root/"payload/track").write_bytes(binary)
        (root/"payload"/f"v{version}.conf").write_bytes(cfg)
        if version == "83":
            monkeypatch.setattr(vd, "V83", review.sha(cfg), raising=False)
        else:
            monkeypatch.setitem(review.PROFILE, version, review.sha(cfg))
        out = augmented.replace(vd.V8, review.sha(cfg)).replace("binary=exe", "binary="+review.sha(binary))
        if version in ("81", "82", "83"):
            out = out.replace("trail_trimmed=0", "trail_trimmed=0 coast_blended=0")
        if version in ("82", "83"):
            out = out.replace("trail_trimmed=0", "trail_trimmed=0"+SHRINK_FLAGS)
        for tag in ("a"+version, "b"+version):
            log = out+"\n# "+tag+"\n"
            (root/"logs"/(tag+".stdout")).write_text(log)
            (root/"logs"/(tag+".stderr")).write_bytes(b"")
            report = dict(identity=dict(review.EXPECTED, binary=review.sha(binary), controller=review.sha(cfg)),
                          stdout_sha256=review.sha(log.encode()), stderr_sha256=review.sha(b""),
                          vehicle_identity_sha256=review.CAR_SHA, profile="v"+version)
            write_json(root/(tag+".json"), report)
    if right == "83":
        # The new executable also replays V8.2 once. Neither archived
        # baseline round may be read from the new run directory.
        (extra/"logs/a82.stdout").write_text("separate replay")
        (extra/"a82.json").write_text("{}")
    review.main(args)
    assert not (baseline/"vehicle-review.html").exists()
    doc = (extra/"vehicle-review.html").read_text()
    assert "分批回放" in doc and "A 轮先" not in doc
    if right == "83":
        assert "V8.2 / V8.3" in doc and "V8.1" not in doc and "重启后的补测" not in doc
        assert "V8.2 存档" in doc and "不比较时延" in doc and "额外复跑" in doc
        for tag in ("a82", "b82"):
            assert review.sha((baseline/"logs"/(tag+".stdout")).read_bytes()) in doc
    elif right == "82":
        assert "V8.1 / V8.2" in doc and "V7" not in doc
        assert "只有 B 轮的服务运行状态相同" in doc and "重启后的补测" in doc
    else:
        assert "V7 / V8.1" in doc and "viewlink 同时运行" in doc and "重启后的补测" in doc
    for version in (left, right):
        assert f"v{version}/payload/track" in doc and f"v{version}/payload/v{version}.conf" in doc
        for tag in ("a"+version, "b"+version):
            assert f"v{version}/{tag}.json" in doc and f"v{version}/logs/{tag}.stdout" in doc
    args.append("--check-only")
    review.main(args)
    if right == "83":
        review.main([*args, "--v8", "--run", str(tmp_path/"v8"), "--v81-run", str(tmp_path/"v81")])
    report["identity"]["binary"] = review.sha(b"original")
    write_json(extra/f"b{right}.json", report)
    with pytest.raises(ValueError, match="report identity"):
        review.main(args)
    (extra/"payload/track").write_bytes(b"original")
    with pytest.raises(ValueError, match="wrong replay"):
        review.main(args)
    (extra/"payload"/f"v{right}.conf").write_text(left)
    with pytest.raises(ValueError, match="SHA-256 mismatch"):
        review.main(args)


@pytest.mark.parametrize("baseline,candidate", [(7, 8), (7, 81), (81, 82), (82, 83), (83, 84)])
@pytest.mark.skipif(not os.getenv("ROAD3_BROWSER_TEST"), reason="requires local browser")
def test_v8_offline_rounds_and_overlays(tmp_path, augmented, baseline, candidate):
    from playwright.sync_api import sync_playwright

    path = tmp_path/"a8.stdout"
    path.write_text(augmented)
    log, _ = review.read_log(path, "exe", "a8", v8=True)
    sample = review.observation(log, 2, v8=True)
    a, b = f"a{candidate}", f"b{candidate}"
    names = {7: "V7", 8: "V8", 81: "V8.1", 82: "V8.2", 83: "V8.3", 84: "V8.4"}
    name = names[candidate]
    runs = {tag: dict(sample) for tag in (f"a{baseline}", a, b, f"b{baseline}")}
    runs[a].update(trimmed=True, reacquired=True)
    runs[b].update(retained=True, source="MOTION_SEARCH", accepted=False, phase="SEARCHING")
    frames = [dict(f=i, id=str(i), state="visible", origin=[0, 0], truth=[0, 0, 10, 10],
                   runs={tag: dict(r) for tag, r in runs.items()}) for i in (1, 2, 3)]
    if candidate == 84:
        frames[0]["runs"][a].update(tight_output=True, host_available=True, rect0=[4, 6, 11, 9],
                                    display=[7, 8, 20, 21])
    if candidate in (81, 82, 83, 84):
        frames[1]["runs"][b].update(coast_blended=True, recovery="VEHICLE_RECOVERY_EXTENT_CONFLICT")
        frames[0]["runs"][b].update(coast_blended=True)
    if candidate in (82, 83, 84):
        frames[2]["runs"][b].update(gate="VEHICLE_SHRINK_PROBE", shrink_supported=True,
                                   change="VEHICLE_PREDICTION_TAKEOVER", shrink_blended=True,
                                   retained=False, present=False, authorized=True, pred=sample["control"])
    clip = dict(name="car_001", entry=1, title="测试", frames=frames)
    data = dict(clips=[clip], hashes={}, pictures={"1": "", "2": "", "3": ""})
    doc = review.render_page(True, baseline, candidate).replace("@@DATA@@", json.dumps(data))
    assert "V6" not in doc and "@@" not in doc
    with sync_playwright() as pw, pw.chromium.launch() as browser:
        page = browser.new_page(offline=True)
        page.set_default_timeout(5000)
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.set_content(doc)
        body = f"#body{candidate}"
        assert names[baseline]+" / "+name in page.title()
        assert page.locator(".legend b").all_text_contents() == [names[baseline], name]
        assert names[baseline]+"　基线" in page.inner_text(f"#head{baseline}")
        assert name+"　候选" in page.inner_text(f"#head{candidate}")
        if candidate == 82:
            assert "V8.1 暂停" in page.inner_text("#roundLoad")
        if candidate == 83:
            assert "A 轮 · V8.2 存档" in page.inner_text("#roundLoad")
        trim = "重捕裁剪" if candidate == 84 else "弱档裁剪"
        assert trim in page.inner_text(body)
        if candidate == 84:
            assert "跟踪框贴合" in page.inner_text(body)
            assert "接口可用" in page.inner_text(body)
            page.check("#showrect0")
            assert page.locator('#svg84 rect[stroke="#fff"]').get_attribute("x") == "4"
            page.check("#showdisplay")
            assert page.locator('#svg84 rect[stroke="#52f6f2"]').get_attribute("x") == "7"
            page.evaluate("document.activeElement.blur()")
        page.keyboard.press("ArrowRight")
        page.focus("#car")
        page.keyboard.press("b")
        assert page.input_value("#frame") == "2" and page.input_value("#round") == "b"
        assert "保留运动轨迹" in page.inner_text(body)
        assert "保留运动轨迹" not in page.inner_text(f"#body{baseline}")
        if candidate in (81, 82, 83, 84):
            for label in ("外观渐进修正", "重捕框尺度异常"):
                assert label in page.inner_text(body) and label in page.inner_text("#jumps")
            assert name in page.text_content(f"#dbg{candidate}")
        if candidate in (82, 83, 84):
            if candidate != 84:
                assert "两版均运行 viewlink" in page.inner_text("#roundLoad")
            if candidate == 83:
                assert "B 轮 · V8.2 存档" in page.inner_text("#roundLoad")
            page.locator("#jumps button", has_text="位置修正").click()
            assert page.input_value("#frame") == "3"
            assert "缩小目标位置修正" in page.inner_text(body)
            assert "缩小目标局部核验" in page.inner_text(body)
            assert "位置修正" not in page.inner_text(f"#body{baseline}")
            page.check("#showcontrol")
            page.check("#showpred")
            assert page.locator(f'#svg{candidate} rect[stroke="#ff94af"]').get_attribute("x") == "1"
            assert page.locator(f'#svg{candidate} rect[stroke="#f1a0ff"]').get_attribute("x") == "1"
            assert page.locator(f'#svg{candidate} rect[stroke="#ffbf6b"]').get_attribute("x") == "0"
            page.focus("#car")
        page.keyboard.press("a")
        if candidate == 82:
            assert "V8.1 暂停" in page.inner_text("#roundLoad")
        if candidate == 83:
            assert "A 轮 · V8.2 存档" in page.inner_text("#roundLoad")
        assert trim in page.inner_text(body)
        page.check("#showcontrol")
        assert page.locator(f'#svg{candidate} rect[stroke="#ff94af"]').count() == 1
        assert not errors
