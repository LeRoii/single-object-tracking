from pathlib import Path
import sys

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import json
import cv2

from road3.io_utils import digest, dump, write_rows
from road3.review import COUNTS, freeze, latest, locked, record_review, validate_review


def example(root, split="calibration"):
    image = np.zeros((416, 416, 3), np.uint8)
    image[140:216, 128:178] = 128
    (root/"images").mkdir(exist_ok=True)
    sample = dict(id=f"{split}_00000", image=f"images/{split}_00000.jpg", split=split,
                  boxes=[[0, 128, 140, 178, 216]], masks=[])
    path = root/sample["image"]
    assert cv2.imwrite(str(path), image)
    sample["image_sha256"] = digest(path)
    return sample


def confirmation(item):
    return dict(reviewer="unit-test", status="reviewed", revision=0, flags=[],
                all_checked=True, boxes=item["boxes"], ignore=[], image_sha256=item["image_sha256"])


def test_revisions(tmp_path):
    item = example(tmp_path)
    good = confirmation(item)
    record_review(tmp_path, item, good)
    assert latest(tmp_path, item)["revision"] == 1
    with pytest.raises(ValueError, match="stale"):
        record_review(tmp_path, item, good)
    record_review(tmp_path, item, dict(good, revision=1, boxes=[]))
    assert latest(tmp_path, item)["revision"] == 2
    assert len(list((tmp_path/"revisions"/item["id"]).glob("*.json"))) == 2


@pytest.mark.parametrize("change", [
    dict(all_checked=False), dict(status="proposal"), dict(reviewer=" "),
    dict(boxes=[[3, 0, 0, 10, 10]]), dict(ignore=[[1, 2, 6, 999]]), dict(flags=["?"]),
    dict(boxes=[[1, 0, 0, 20, 20], [1, 0, 0, 20, 20]]),
])
def test_no_silent_confirmation(tmp_path, change):
    with pytest.raises(ValueError):
        validate_review(dict(confirmation(example(tmp_path)), **change))


def test_lock_and_detect_tampering(tmp_path, monkeypatch):
    monkeypatch.setitem(COUNTS, "calibration", 1)
    item = example(tmp_path)
    path = tmp_path/"calibration.jsonl"
    write_rows(path, [item])
    dump(tmp_path/"selection.json", dict(splits={"calibration": {"sha256": digest(path)}}))
    with pytest.raises(ValueError, match="not confirmed"):
        freeze(tmp_path, "calibration")
    good = confirmation(item)
    record_review(tmp_path, item, good)
    with pytest.raises(ValueError, match="insufficient"):
        freeze(tmp_path, "calibration")
    boxes = item["boxes"] + [[1, 10, 22, 57, 73], [2, 100, 100, 178, 190]]
    record_review(tmp_path, item, dict(good, revision=1, boxes=boxes))
    freeze(tmp_path, "calibration")
    assert locked(tmp_path, "calibration")[0][0]["boxes"] == boxes
    manifest = tmp_path/"locked-calibration/manifest.json"
    info = json.loads(manifest.read_text())
    manifest.write_text(json.dumps(dict(info, classes={"0": 200})))
    with pytest.raises(ValueError, match="coverage mismatch"):
        locked(tmp_path, "calibration")
    manifest.write_text(json.dumps(info))
    with pytest.raises(ValueError, match="locked"):
        record_review(tmp_path, item, good)
    (tmp_path/"locked-calibration/truth.jsonl").write_text("[]")
    with pytest.raises(ValueError, match="mismatch"):
        locked(tmp_path, "calibration")


def test_cache_review_uses_only_image_identity_and_cannot_score(tmp_path, monkeypatch):
    from road3 import convert, evaluate
    monkeypatch.setitem(COUNTS, "calibration", 1)
    item = example(tmp_path)
    path = tmp_path/"calibration.jsonl"
    write_rows(path, [item])
    dump(tmp_path/"selection.json", dict(splits={"calibration": {"sha256": digest(path)}}))
    model = tmp_path/"model.rknn"
    model.write_bytes(b"fixture")
    result = tmp_path/"predictions"

    def inference(_, records, dataset, side, classes, decoder):
        assert records == [{k: item[k] for k in ("id", "image", "image_sha256")}]
        return [dict(id=item["id"], image_sha256=item["image_sha256"], raw=[])]
    monkeypatch.setattr(convert, "forward", inference)
    with pytest.raises(ValueError, match="human-reviewed"):
        convert.simulate(None, tmp_path, result, 640, 1, model, 3, split="calibration")
    convert.simulate(None, tmp_path, result, 640, 1, model, 3, split="calibration", blind=True)
    assert json.loads((result/"predictions.json").read_text())["input_sha256"] == digest(path)
    assert not (tmp_path/"revisions").exists()
    with pytest.raises(ValueError, match="human-reviewed"):
        evaluate.truth(tmp_path, "calibration")
    with pytest.raises(ValueError, match="incomplete"):
        convert.simulate(None, tmp_path, result, 640, 2, model, 3, split="calibration", blind=True)
    good = confirmation(item)
    good["boxes"] += [[1, 20, 20, 40, 60], [2, 1, 1, 10, 20]]
    record_review(tmp_path, item, good)
    freeze(tmp_path, "calibration")
    records, sha, _ = evaluate.truth(tmp_path, "calibration")
    samples, _ = evaluate.aligned(records, sha, result, "calibration")
    assert samples[0]["boxes"] == good["boxes"] and not samples[0]["raw"]


@pytest.fixture
def synthetic_server(tmp_path, monkeypatch, request):
    import os
    import threading
    if not os.getenv("ROAD3_BROWSER_TEST"):
        pytest.skip("needs local loopback")
    from road3.review import review_server
    monkeypatch.setitem(COUNTS, "calibration", 1)
    monkeypatch.setitem(COUNTS, "frozen", 1)
    splits = {}
    recheck = None
    notes = []
    for split in COUNTS:
        item = example(tmp_path, split)
        path = tmp_path/(split+".jsonl")
        write_rows(path, [item])
        splits[split] = dict(sha256=digest(path))
        if getattr(request, "param", False):
            record_review(tmp_path, item, dict(confirmation(item), ignore=[[10, 10, 41, 42]]))
            notes.append(dict(id=item["id"], revision=1, image_sha256=item["image_sha256"],
                              category="疑似空车", hint="查看左上角"))
    dump(tmp_path/"selection.json", dict(splits=splits))
    if notes:
        recheck = tmp_path/"recheck.json"
        dump(recheck, notes[::-1])
    with review_server(tmp_path, 0, recheck) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server
        finally:
            server.shutdown()
            thread.join()


def test_idle_preconnect_does_not_block_review(synthetic_server):
    import socket
    from http.client import HTTPConnection

    address = synthetic_server.server_address
    # Browsers and forwarding tools may open a socket before sending an HTTP request.
    with socket.create_connection(address, timeout=2):
        conn = HTTPConnection(*address, timeout=2)
        try:
            conn.request("GET", "/index", headers={"Host": "localhost:61461"})
            response = conn.getresponse()
            assert response.status == 200
            assert len(json.loads(response.read())) == 2
        finally:
            conn.close()


def test_concurrent_review_saves(synthetic_server, tmp_path):
    from concurrent.futures import ThreadPoolExecutor
    from http.client import HTTPConnection
    from threading import Barrier

    item = json.loads((tmp_path/"calibration.jsonl").read_text())
    data = json.dumps(confirmation(item))
    ready = Barrier(2, timeout=3)

    def save():
        conn = HTTPConnection(*synthetic_server.server_address, timeout=3)
        try:
            headers = {"Host": "localhost:61461", "Origin": "http://localhost:61461",
                       "Content-Type": "application/json"}
            ready.wait()
            conn.request("POST", "/item/"+item["id"], data, headers)
            response = conn.getresponse()
            return response.status, json.loads(response.read())
        finally:
            conn.close()

    with ThreadPoolExecutor(max_workers=2) as workers:
        futures = [workers.submit(save) for _ in range(2)]
        success, conflict = sorted((f.result() for f in futures), key=lambda r: r[0])
    assert success == (200, latest(tmp_path, item))
    assert success[1]["revision"] == 1
    assert conflict[0] == 409 and "stale" in conflict[1]["error"]


def test_forwarded_review(synthetic_server, tmp_path):
    from http.client import HTTPConnection

    def request(host, path, origin=None):
        conn = HTTPConnection(*synthetic_server.server_address, timeout=3)
        headers = {"Host": host}
        body = None
        if origin:
            headers.update({"Origin": origin, "Content-Type": "application/json"})
            body = json.dumps(confirmation(item))
        try:
            conn.request("POST" if origin else "GET", path, body, headers)
            result = conn.getresponse()
            return result.status, result.read()
        finally:
            conn.close()

    host = "localhost:61161" if synthetic_server.server_port != 61161 else "localhost:61162"
    path = "/item/calibration_00000"
    for local in (host, "127.0.0.1:34567", "[::1]:34567"):
        assert request(local, "/")[0] == 200
    for invalid in ("localhost.example:61161", "localhost:0", "localhost:65536", "localhost:abc"):
        assert request(invalid, "/index")[0] == 403
    item = json.loads(request(host, path)[1])
    assert request(host, "/image/"+item["id"])[0] == 200
    for wrong in ("http://localhost:8768", "http://127.0.0.1:61161", "http://example.org"):
        assert request(host, path, wrong)[0] == 403
    assert not (tmp_path/"revisions").exists()
    assert request(host, path, "http://"+host)[0] == 200
    assert json.loads(request(host, path)[1])["review"]["revision"] == 1


@pytest.mark.parametrize("synthetic_server", [True], indirect=True)
def test_recheck_queue(tmp_path, synthetic_server):
    from playwright.sync_api import sync_playwright
    with sync_playwright() as pw, pw.chromium.launch() as browser:
        page = browser.new_page()
        page.set_default_timeout(5000)
        page.goto(f"http://127.0.0.1:{synthetic_server.server_port}/")
        page.wait_for_selector("#ignores button")
        assert "冻结 1" in page.inner_text("#jump option:checked")
        assert "0 / 2" in page.inner_text("#progress")
        assert page.inner_text("#advice") == "查看左上角"
        assert not page.is_checked("#parked")
        page.fill("#identity", "review-test")
        page.click("#ignores button")
        page.keyboard.press("Delete")
        page.check("#parked")
        page.keyboard.press("c")
        page.click("#accept")
        page.wait_for_function("document.querySelector('#jump').selectedIndex === 1")
        page.reload()
        page.wait_for_selector("#ignores button")
        assert "标定 1" in page.inner_text("#jump option:checked")
        assert "1 / 2" in page.inner_text("#progress")
        page.goto(page.url+"?all")
        page.wait_for_selector("#list button")
        assert not page.is_visible("#queue")
        assert "2 / 2" in page.inner_text("#progress")
    folder = tmp_path/"revisions/frozen_00000"
    previous, current = [json.loads(f.read_text()) for f in sorted(folder.glob("*.json"))]
    assert previous["ignore"] and not current["ignore"]
    assert current["boxes"] == previous["boxes"] and current["flags"] == ["parked"]


def test_review_browser(tmp_path, synthetic_server):
    """Opt in via ROAD3_BROWSER_TEST, exercising a completely synthetic snapshot."""
    from playwright.sync_api import sync_playwright
    server = synthetic_server
    with sync_playwright() as pw:
        browser = pw.chromium.launch()
        try:
            with browser.new_page(viewport={"width": 1280, "height": 900}) as page:
                page.set_default_timeout(5000)
                page.goto(f"http://127.0.0.1:{server.server_port}/")
                page.wait_for_selector("#list button")
                page.press("#identity", "c")
                assert not page.is_checked("#checked")
                page.fill("#identity", "ui-test")
                page.focus("#checked")
                page.keyboard.press("Control+c")
                assert not page.is_checked("#checked")
                page.keyboard.down("c")
                page.keyboard.down("c")
                page.keyboard.up("c")
                assert page.is_checked("#checked")
                page.keyboard.press("c")
                assert not page.is_checked("#checked")
                assert not (tmp_path/"revisions").exists()
                page.click("#accept")
                assert "勾选" in page.inner_text("#message")
                page.click("#tools button:nth-child(2)")
                box = page.locator("#cv").bounding_box()
                page.mouse.move(box["x"]+30, box["y"]+40)
                page.mouse.down()
                page.mouse.move(box["x"]+100, box["y"]+90)
                page.mouse.up()
                assert page.locator("#list button").count() == 2
                page.click("#del")
                assert page.locator("#list button").count() == 1
                page.click("#undo")
                page.click("#list button:first-child")
                assert page.inner_text("#zoom") == "2×"
                page.click("#larger")
                assert page.inner_text("#zoom") == "4×"
                # Source view is now [101,205) x [126,230). Move the
                # viewport 26 source pixels right and 13 pixels down.
                page.check("#checked")
                def mouse(u, v):
                    bounds = page.locator("#cv").bounding_box()
                    page.mouse.move(bounds["x"] + bounds["width"]*u,
                                    bounds["y"] + bounds["height"]*v)
                mouse(.5, .5)
                page.mouse.down(button="right")
                mouse(.25, .375)
                page.mouse.up(button="right")
                assert page.is_checked("#checked")
                page.click("#tools button:nth-child(1)")
                page.keyboard.press("Escape")
                mouse(.75, .25)
                page.mouse.down()
                mouse(.875, .5)
                page.mouse.up()
                assert not page.is_checked("#checked")
                assert page.locator("#list button").count() == 3
                page.click("#fit")
                mouse(.5, .5)
                page.mouse.wheel(0, -60)
                page.wait_for_function("document.querySelector('#zoom').textContent==='2×'")
                page.click("#pan")
                mouse(.125, .25)
                page.mouse.down()
                mouse(.75, .75)
                page.mouse.up()
                assert page.locator("#list button").count() == 3
                # Cancelling dirty navigation must also reset visible split and number.
                page.once("dialog", lambda dialog: dialog.dismiss())
                page.select_option("#split", "frozen")
                assert page.input_value("#split") == "calibration"
                assert page.input_value("#number") == "1"
                page.check("#checked")
                page.click("#accept")
                page.wait_for_function("document.querySelector('#split').value==='frozen'")
                assert page.input_value("#number") == "1" and page.inner_text("#zoom") == "1×"
                page.click("#unsure")
                page.wait_for_function("document.querySelector('#state').textContent.includes('存疑')")
                page.reload()
                page.wait_for_selector("#list button")
                assert "存疑" in page.inner_text("#state")
            revision = json.loads((tmp_path/"revisions/calibration_00000/000001.json").read_text())
            assert revision["boxes"][1][0] == 1
            assert revision["boxes"][0] == [0, 128, 140, 178, 216]
            assert revision["boxes"][2] == [0, 205, 165, 218, 191]
        finally:
            browser.close()
