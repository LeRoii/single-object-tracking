"""Three-way Road3 reviews keep the evidence separate from visual reference points."""
from argparse import Namespace
import hashlib
import json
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


def prepare(tmp_path, monkeypatch, paired):
    base, candidate = tmp_path, tmp_path if paired else tmp_path/"next"
    candidate.mkdir(exist_ok=True)
    report = base/("seq-paired-v82.json" if paired else "seq-comparison.json")
    other = candidate/("seq-paired-v83.json" if paired else "seq-comparison.json")
    reference = base/"proxy.csv"
    reference.write_text("100,100,20,20\n"*review.seq.SEQUENCES[1].frames)
    proxy = review.seq.file_info(reference)
    for key, path in (("v82", report), ("v83", other)):
        sequences = {}
        for n in (1, 7):
            stats = dict(accepted=42, searching=1, takeover=2, search_spans=[],
                         takeover_spans=[], suspected_spans=[], reacquired=[])
            replay = dict(stats, identity=dict(pace_us="33333", opencv="4"),
                          runtime="1.6", driver="0.7", stdout=key,
                          events={"larger_crop": [385]} if n == 1 else {})
            if n == 7:
                replay["reacquired"] = [2741, 2936 if key == "v82" else 3300]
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
    monkeypatch.setattr(review, "load_tracks", lambda runs, artifacts, n, r: make_tracks(n))
    monkeypatch.setattr(review, "pictures", lambda path, spec, indices: ((i, "img") for i in indices))
    args = Namespace(run=base, next_run=candidate, extra_run=None, seq=[1, 7] if paired else None,
                     compare_scale=True, report=report, videos=base, artifacts=base)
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
