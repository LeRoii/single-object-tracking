"""Three-way Road3 reviews keep the evidence separate from visual reference points."""
from argparse import Namespace
from dataclasses import replace
import hashlib
import json
import os
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3 import vehicle_seq_review as review


def make_tracks(n):
    size = review.seq.SEQUENCES[n].frames
    tracks = []
    for j in range(3):
        boxes = [(100 + j + (5 if i == 835 else 0), 100, 20, 20) for i in range(size)]
        rows = [review.seq.Sample(i * 34, "TRACKING", True, "OBSERVATION", False,
                                  review.seq.center(b), (120, 110)) for i, b in enumerate(boxes)]
        tracks.append((rows, boxes))
    return tracks


def prepare(tmp_path, monkeypatch, paired, *, tight=False):
    base, candidate = tmp_path, tmp_path if paired else tmp_path/"next"
    candidate.mkdir(exist_ok=True)
    old, new = ("v83", "v84") if tight else ("v82", "v83")
    report = base/(f"seq-paired-{old}.json" if paired else "seq-comparison.json")
    other = candidate/(f"seq-paired-{new}.json" if paired else "seq-comparison.json")
    reference = base/"proxy.csv"
    reference.write_text("100,100,20,20\n"*review.seq.SEQUENCES[1].frames)
    proxy = review.seq.file_info(reference)
    for key, path in ((old, report), (new, other)):
        sequences = {}
        for n in (1, 7):
            stats = dict(accepted=42, searching=1, takeover=2, search_spans=[],
                         takeover_spans=[], suspected_spans=[], reacquired=[])
            replay = dict(stats, identity=dict(pace_us="33333", opencv="4"),
                          runtime="1.6", driver="0.7", stdout=key,
                          events={"larger_crop": [385]} if n == 1 else {})
            if n == 7:
                replay["reacquired"] = [2741, 2936 if key == old else 3300]
            if tight and key == new and n == 1:
                replay["events"].update(shrink_fit=[820], rect0_eased=[835], tight_output=[840])
            entry = dict(video=dict(path=str(base/f"seq{n}.mov")), seed=[10, 10, 20, 20],
                         history=dict(stats, source="commit", csv="csv"))
            entry[key] = replay
            entry["history_to_" + key] = dict(tracking_px=dict(peak_frame=5))
            if n == 1:
                entry["position_reference"] = proxy
            sequences[f"seq{n}"] = entry
        path.write_text(json.dumps(dict(sequences=sequences, files=dict(track="exe"))))
    calls = []
    monkeypatch.setattr(review.seq, "run", lambda a: calls.append(a))
    def load(runs, artifacts, n, r):
        tracks = make_tracks(n)
        if tight:
            for rows, _ in tracks[1:]:
                rows[835] = replace(rows[835], rect0=(107, 100, 21, 23), host_available=True,
                                    display=(101, 103, 28, 27))
        return tracks
    monkeypatch.setattr(review, "load_tracks", load)
    monkeypatch.setattr(review, "pictures", lambda path, spec, indices: ((i, "img") for i in indices))
    args = Namespace(run=base, next_run=candidate, extra_run=None, seq=[1, 7] if paired else None,
                     compare_scale=not tight, compare_tight=tight, report=report, videos=base, artifacts=base)
    return args, other, calls


@pytest.mark.parametrize("paired", [True, False])
def test_three_way_review(tmp_path, monkeypatch, paired):
    args, other, calls = prepare(tmp_path, monkeypatch, paired)
    page = review.generate(args).decode()
    assert [(a.out, a.v82, a.v83) for a in calls] == [(args.report, True, False), (other, False, True)]
    assert all(a.check_only and a.seq == [1, 7] for a in calls)
    assert '["历史","V8.2","V8.3"]' in page and "相对 V8.2" in page and "V7" not in page
    assert "同一程序的两次回放" in page if paired else "V8.2 存档与 V8.3 回放" in page
    assert 'class="reference"' in page and "@@" not in page
    data = json.loads(page.split('type="application/json">')[1].split("</script>")[0])
    assert data["report"] == hashlib.sha256(args.report.read_bytes()).hexdigest()
    assert data["v83"]["report_sha256"] == hashlib.sha256(other.read_bytes()).hexdigest()
    one, seven = data["videos"]
    assert one["logs"] == ["v82", "v83"] and len(one["summary"]) == 3
    frames = {f["index"]: f for f in one["frames"]}
    assert [r["box"][0] for r in frames[835]["runs"]] == [105, 106, 107]
    assert frames[835]["proxy"] == [110, 110]
    assert "V8.3 放大裁剪" in frames[385]["labels"]
    for start, end in review.SEQ1_WINDOWS:
        labels = [label for i in range(start, end+1) for label in frames[i]["labels"]]
        for version in ("V8.2", "V8.3"):
            for name in ("历史", "独立参考"):
                assert sum(f"{version} 距{name}中心区间峰值" in label for label in labels) == 1
    assert "proxy" not in seven
    events = {f["index"] for f in seven["frames"]}
    for peak in (2741, 2936, 3300):
        assert {peak-1, peak, peak+1} <= events


@pytest.mark.parametrize("paired", [True, False])
def test_tight_review_compares_adapter_center(tmp_path, monkeypatch, paired):
    args, other, calls = prepare(tmp_path, monkeypatch, paired, tight=True)
    page = review.generate(args).decode()
    assert [(a.out, a.v83, a.v84) for a in calls] == [(args.report, True, False), (other, False, True)]
    assert '["历史","V8.3","V8.4"]' in page and "相对 V8.3" in page and "V8.2" not in page
    assert "同一程序的两次回放" in page if paired else "V8.3 存档与 V8.4 回放" in page
    assert "@@" not in page and "接口中心" in page
    data = json.loads(page.split('type="application/json">')[1].split("</script>")[0])
    assert data["v84"]["report_sha256"] == hashlib.sha256(other.read_bytes()).hexdigest()
    one, seven = data["videos"]
    assert one["logs"] == ["v83", "v84"]
    frames = {f["index"]: f for f in one["frames"]}
    assert "V8.4 接口框平滑" in frames[835]["labels"]
    assert frames[835]["runs"][2]["rect0"] == [117, 111]
    assert frames[835]["runs"][2]["display"] == [101, 103, 28, 27]
    assert frames[835]["runs"][2]["host_available"]
    assert "rect0" not in frames[835]["runs"][0]
    events = {f["index"] for f in seven["frames"]}
    assert {2936, 3300} <= events


@pytest.mark.skipif(not os.getenv("ROAD3_BROWSER_TEST"), reason="requires local browser")
def test_browser_interface_center_independent_of_control(tmp_path, monkeypatch):
    from playwright.sync_api import sync_playwright
    args, _, _ = prepare(tmp_path, monkeypatch, True, tight=True)
    page = review.generate(args).decode()
    with sync_playwright() as pw, pw.chromium.launch() as browser:
        p = browser.new_page(offline=True)
        p.set_default_timeout(5000)
        errors = []
        p.on("pageerror", lambda error: errors.append(str(error)))
        p.set_content(page)
        p.evaluate("jump(video.frames.findIndex(f=>f.index===835))")
        assert p.inner_text("#val28") == "117.0，111.0"
        assert p.inner_text("#val210") == "可用"
        p.uncheck("#control")
        assert p.locator("#focus2 circle.rect0").count() == 2
        assert p.locator("#focus2 rect.outline").count() == 2
        p.uncheck("#outline")
        assert not p.locator("#focus2 rect.outline").count()
        p.uncheck("#rect0")
        assert not p.locator("#focus2 circle.rect0").count()
        assert p.locator("#focus2 path.reference").count() == 2
        assert not errors


def test_delayed_page_is_explicit_and_seq1_only(tmp_path, monkeypatch):
    args, _, calls = prepare(tmp_path, monkeypatch, True)
    args.delay_frame = 825
    with pytest.raises(ValueError, match="seq1 only"):
        review.generate(args)
    args.seq = [1]
    page = review.generate(args).decode()
    assert "第 825 帧检测延迟两帧" in page and "两帧后收到结果" in page
    assert len(calls) == 2 and all(a.delay_frame == 825 for a in calls)


@pytest.mark.parametrize("change,reason", [
    ("subset", "both profiles"), ("report", "seq-paired-v82"), ("extra", "excludes"),
    ("candidate", "requires"), ("seed", "inputs"), ("runtime", "environments"),
    ("binary", "binaries"), ("missing", "missing seq7"), ("proxy", "changed seq1 reference"),
])
def test_reject_mixed_or_changed_evidence(tmp_path, monkeypatch, change, reason):
    args, other, _ = prepare(tmp_path, monkeypatch, True)
    data = json.loads(other.read_text())
    if change == "subset":
        args.seq = None
    elif change == "report":
        args.report = other
    elif change == "extra":
        args.extra_run = tmp_path
    elif change == "candidate":
        args.next_run = None
    elif change == "seed":
        data["sequences"]["seq1"]["seed"][1] += 1
    elif change == "runtime":
        data["sequences"]["seq1"]["v83"]["driver"] = "new driver"
    elif change == "binary":
        data["files"]["track"] = "other"
    elif change == "missing":
        del data["sequences"]["seq7"]
    elif change == "proxy":
        (tmp_path/"proxy.csv").write_text("")
    other.write_text(json.dumps(data))
    with pytest.raises(ValueError, match=reason):
        review.generate(args)
