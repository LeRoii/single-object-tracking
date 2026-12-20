import json
import os
from pathlib import Path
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


@pytest.mark.skipif(not os.getenv("ROAD3_BROWSER_TEST"), reason="requires local browser")
def test_v8_offline_rounds_and_overlays(tmp_path, augmented):
    from playwright.sync_api import sync_playwright

    path = tmp_path/"a8.stdout"
    path.write_text(augmented)
    log, _ = review.read_log(path, "exe", "a8", v8=True)
    sample = review.observation(log, 2, v8=True)
    runs = {tag: dict(sample) for tag in ("a7", "a8", "b8", "b7")}
    runs["a8"].update(trimmed=True, reacquired=True)
    runs["b8"].update(retained=True, source="MOTION_SEARCH", accepted=False, phase="SEARCHING")
    frames = [dict(f=i, id=str(i), state="visible", origin=[0, 0], truth=[0, 0, 10, 10],
                   runs=runs) for i in (1, 2)]
    clip = dict(name="car_001", entry=1, title="测试", frames=frames)
    data = dict(clips=[clip], hashes={}, pictures={"1": "", "2": ""})
    doc = review.render_page(True, 7, 8).replace("@@DATA@@", json.dumps(data))
    assert "V6" not in doc and "@@" not in doc
    with sync_playwright() as pw, pw.chromium.launch() as browser:
        page = browser.new_page(offline=True)
        page.set_default_timeout(5000)
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.set_content(doc)
        assert "V7 / V8" in page.title()
        assert page.locator(".legend b").all_text_contents() == ["V7", "V8"]
        assert "基线" in page.inner_text("#head7") and "候选" in page.inner_text("#head8")
        assert "弱档裁剪" in page.inner_text("#body8")
        page.keyboard.press("ArrowRight")
        page.focus("#car")
        page.keyboard.press("b")
        assert page.input_value("#frame") == "2" and page.input_value("#round") == "b"
        assert "保留运动轨迹" in page.inner_text("#body8")
        assert "保留运动轨迹" not in page.inner_text("#body7")
        page.keyboard.press("a")
        assert "弱档裁剪" in page.inner_text("#body8")
        page.check("#showcontrol")
        assert page.locator('#svg8 rect[stroke="#ff94af"]').count() == 1
        assert not errors
