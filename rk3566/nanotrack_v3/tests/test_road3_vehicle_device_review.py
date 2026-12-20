import json
import os
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_device_eval as vd, vehicle_device_review as review
from test_road3_vehicle_device_eval import synthetic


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


def test_v81_blend_requires_motion_search(tmp_path, augmented):
    path = tmp_path/"a81.stdout"
    out = augmented.replace(vd.V8, vd.V81)
    for flag in ("", " coast_blended=2", " coast_blended=1"):
        path.write_text(out.replace("trail_trimmed=0", "trail_trimmed=0"+flag))
        with pytest.raises(ValueError, match="coast_blended"):
            review.read_log(path, "exe", "a81", v8=True)
    out = (out.replace("trail_trimmed=0", "trail_trimmed=0 coast_blended=0")
           .replace("coast_blended=0", "coast_blended=1", 1)
           .replace("phase=TRACKING accepted=1 observed=1", "phase=SEARCHING accepted=0 observed=0", 1)
           .replace("source=OBSERVATION", "source=MOTION_SEARCH", 1)
           .replace("observation_present=1 observation_valid=1 motion_control_authorized=0",
                    "observation_present=0 observation_valid=0 motion_control_authorized=1", 1))
    path.write_text(out)
    log, _ = review.read_log(path, "exe", "a81", v8=True)
    assert review.observation(log, 2, v8=True)["coast_blended"] is True
    assert review.observation(log, 3, v8=True)["coast_blended"] is False


def test_v81_split_runs_and_report_identity(tmp_path, augmented, monkeypatch):
    baseline, extra = tmp_path/"original", tmp_path/"followup"
    args = ["--run", str(baseline), "--v81-run", str(extra)]
    with pytest.raises(SystemExit) as exc:
        review.main(args)
    assert exc.value.code == 2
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
    for root, version in ((baseline, "7"), (extra, "81")):
        (root/"payload").mkdir(parents=True)
        (root/"logs").mkdir()
        binary, cfg = root.name.encode(), version.encode()
        (root/"payload/track").write_bytes(binary)
        (root/"payload"/f"v{version}.conf").write_bytes(cfg)
        monkeypatch.setitem(review.PROFILE, version, review.sha(cfg))
        out = augmented.replace(vd.V8, review.sha(cfg)).replace("binary=exe", "binary="+review.sha(binary))
        if version == "81":
            out = out.replace("trail_trimmed=0", "trail_trimmed=0 coast_blended=0")
        for tag in ("a"+version, "b"+version):
            (root/"logs"/(tag+".stdout")).write_text(out)
            (root/"logs"/(tag+".stderr")).write_bytes(b"")
            report = dict(identity=dict(review.EXPECTED, binary=review.sha(binary), controller=review.sha(cfg)),
                          stdout_sha256=review.sha(out.encode()), stderr_sha256=review.sha(b""),
                          vehicle_identity_sha256=review.CAR_SHA, profile="v"+version)
            write_json(root/(tag+".json"), report)
    args.append("--v8")
    review.main(args)
    assert not (baseline/"vehicle-review.html").exists()
    doc = (extra/"vehicle-review.html").read_text()
    assert "V7 / V8.1" in doc and "分批回放" in doc and "A 轮先" not in doc
    assert "重启后的补测" in doc and "viewlink 同时运行" in doc
    for name in ("v7/payload/track", "v81/payload/track", "v7/payload/v7.conf", "v81/payload/v81.conf"):
        assert name in doc
    args.append("--check-only")
    review.main(args)
    report["identity"]["binary"] = review.sha(b"original")
    write_json(extra/"a81.json", report)
    with pytest.raises(ValueError, match="report identity"):
        review.main(args)
    (extra/"payload/track").write_bytes(b"original")
    with pytest.raises(ValueError, match="wrong replay"):
        review.main(args)
    (extra/"payload/v81.conf").write_bytes(b"7")
    with pytest.raises(ValueError, match="SHA-256 mismatch"):
        review.main(args)


@pytest.mark.parametrize("candidate", [8, 81])
@pytest.mark.skipif(not os.getenv("ROAD3_BROWSER_TEST"), reason="requires local browser")
def test_v8_offline_rounds_and_overlays(tmp_path, augmented, candidate):
    from playwright.sync_api import sync_playwright

    path = tmp_path/"a8.stdout"
    path.write_text(augmented)
    log, _ = review.read_log(path, "exe", "a8", v8=True)
    sample = review.observation(log, 2, v8=True)
    a, b = f"a{candidate}", f"b{candidate}"
    name = "V8.1" if candidate == 81 else "V8"
    runs = {tag: dict(sample) for tag in ("a7", a, b, "b7")}
    runs[a].update(trimmed=True, reacquired=True)
    runs[b].update(retained=True, source="MOTION_SEARCH", accepted=False, phase="SEARCHING")
    frames = [dict(f=i, id=str(i), state="visible", origin=[0, 0], truth=[0, 0, 10, 10],
                   runs={tag: dict(r) for tag, r in runs.items()}) for i in (1, 2)]
    if candidate == 81:
        frames[1]["runs"][b].update(coast_blended=True, recovery="VEHICLE_RECOVERY_EXTENT_CONFLICT")
        frames[0]["runs"][b].update(coast_blended=True)
    clip = dict(name="car_001", entry=1, title="测试", frames=frames)
    data = dict(clips=[clip], hashes={}, pictures={"1": "", "2": ""})
    doc = review.render_page(True, 7, candidate).replace("@@DATA@@", json.dumps(data))
    assert "V6" not in doc and "@@" not in doc
    with sync_playwright() as pw, pw.chromium.launch() as browser:
        page = browser.new_page(offline=True)
        page.set_default_timeout(5000)
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.set_content(doc)
        body = f"#body{candidate}"
        assert "V7 / "+name in page.title()
        assert page.locator(".legend b").all_text_contents() == ["V7", name]
        assert "基线" in page.inner_text("#head7") and name+"　候选" in page.inner_text(f"#head{candidate}")
        assert "弱档裁剪" in page.inner_text(body)
        page.keyboard.press("ArrowRight")
        page.focus("#car")
        page.keyboard.press("b")
        assert page.input_value("#frame") == "2" and page.input_value("#round") == "b"
        assert "保留运动轨迹" in page.inner_text(body)
        assert "保留运动轨迹" not in page.inner_text("#body7")
        if candidate == 81:
            for label in ("外观渐进修正", "重捕框尺度异常"):
                assert label in page.inner_text(body) and label in page.inner_text("#jumps")
            assert "V8.1" in page.text_content("#dbg81")
        page.keyboard.press("a")
        assert "弱档裁剪" in page.inner_text(body)
        page.check("#showcontrol")
        assert page.locator(f'#svg{candidate} rect[stroke="#ff94af"]').count() == 1
        assert not errors
