"""Create a self-contained viewer for verified seq1–7 replays, up to V8.4."""
import argparse
from base64 import b64encode
from collections import defaultdict
import csv
import hashlib
import json
import math
from pathlib import Path

import cv2

from . import vehicle_seq_eval as seq


SEQ1_WINDOWS = ((370, 400), (760, 940), (1435, 1475), (2790, 2876))
SCALE_PAIR = ("v82", "v83")
TIGHT_PAIR = ("v83", "v84")
NAMES = {"v7": "V7", "v8": "V8", "v81": "V8.1", "v82": "V8.2", "v83": "V8.3", "v84": "V8.4"}
SCALE_EVENTS = {"VEHICLE_SHRINK_PROBE": "缩小探测", "larger_crop": "放大裁剪",
                "crop_refreshed": "新检测衔接", "control_eased": "控制平滑", "tracking_eased": "跟踪框平滑",
                "shrink_fit": "预测期间框尺寸修正", "tight_output": "跟踪框贴合", "rect0_eased": "接口框平滑",
                "suspected_crop": "疑似期裁剪", "shrink_blended": "中心修正"}


# Fixed review questions survive shifts in asynchronous event timing.
# Frame numbers use zero-based video indices, not the device's one-based IDs.
REVIEW = {
    1: {808: "预测接管转入搜索", 840: "长搜索中的控制中心",
        875: "搜索期间与历史轨迹的偏离", 918: "长搜索后重捕位置"},
    2: {238: "首次搜索起点", 252: "重捕前的预测方向", 255: "设备重捕时的目标身份",
        259: "与历史重捕位置对照", 295: "重捕后的同车连续性",
        393: "再次疑似时的目标身份", 420: "长搜索初段的轨迹分离",
        1594: "与历史共同接受时的位置差异"},
    3: {1017: "变焦前蓝车后方的原车", 1186: "首次重捕时的目标身份", 1431: "第二次搜索的恢复时差",
        1964: "第三次搜索的恢复时差", 2000: "恢复后各版本是否仍跟随同车",
        2306: "末段短暂重捕位置", 2346: "末段再次搜索与重捕", 2476: "末帧目标归属"},
    7: {1674: "首次重捕时的目标身份", 2150: "持续接受与搜索的分歧",
        2298: "短暂重捕的目标身份", 2451: "与历史重捕位置对照",
        2540: "长搜索期间的同车连续性", 2674: "后段首次恢复时差",
        2741: "后段恢复后是否跟随同车", 2929: "树遮挡后的目标身份",
        3035: "灯杆穿过车辆时的重捕", 3045: "车辆刚与灯杆分开",
        3060: "核对车辆与灯杆位置",
        3089: "高分接受时的背景位置", 3128: "末段重捕位置"},
}


def choose_frames(n, report, rows):
    """Retain neighbors for each event. Bound storage even on noisy trajectories."""
    _, before, after, *extra = rows
    scale = "v83" in report
    old, new = TIGHT_PAIR if "v84" in report else SCALE_PAIR if scale else ("v7", "v8")
    old_name, new_name = NAMES[old], NAMES[new]
    end = len(before) - 1
    candidates = defaultdict(list)

    def mark(frame, label):
        if frame is not None:
            candidates[frame].append(label)

    def longest(spans):
        return sorted(spans, key=lambda span: span[0] - span[1])

    mark(0, "初始框")
    mark(end, "末帧")
    questions = REVIEW.get(n, {})
    if scale and n == 1:
        questions = {808: "观察缩小时的跟踪框", 840: "恢复后的控制中心",
                     875: "与历史轨迹的偏离", 918: "核对原车位置"}
    for frame, label in questions.items():
        mark(frame, "复核 · " + label)
    profiles = [("history", "历史"), (new, new_name), (old, old_name)]
    for profile, name, prev, a, b in zip(("v81", "v82"), ("V8.1", "V8.2"),
                                         ("V8", "V8.1"), rows[2:], extra):
        profiles.append((profile, name))
        contrast = seq.compare(a, b)
        for key, label in (("tracking_px", "跟踪中心"), ("common_control_px", "控制中心")):
            stat = contrast[key]
            if stat.get("maximum", 0) >= .05:
                mark(stat["peak_frame"], f"{prev} / {name} " + label + "最大分歧")
        for key, label in (("coast_blended", "外观渐进修正"), ("coast_retained", "保留预测")):
            hits = report[profile]["events"].get(key, [])
            if hits:
                mark(hits[0], name + " " + label)
        for key, label in (("removed_spans", "未接受"), ("added_spans", "新接受")):
            if contrast[key]:
                mark(longest(contrast[key])[0][0], f"相比 {prev}，{name} " + label)
    pair = seq.compare(before, after) if scale else report["v7_to_v8"]
    for key, label in (("tracking_px", "跟踪中心最大分歧"), ("common_control_px", "控制中心最大分歧")):
        stat = pair[key]
        if stat.get("maximum", 0) >= .05:
            mark(stat["peak_frame"], label)
    # Earlier investigation landmarks from seq2-7-20261214/events.csv.
    # These are context only, not truth or the selected historical replay.
    for frame in {2: (400,), 4: (363,)}.get(n, ()):
        mark(frame, "早期关注帧")
    for label, check in (
            (f"{new_name} 新增搜索", lambda a, b: b.searching and not a.searching),
            (f"仅 {old_name} 搜索", lambda a, b: a.searching and not b.searching),
            (f"{new_name} 新增内部重捕", lambda a, b: b.reacquired and not a.reacquired),
            (f"{new_name} 新增接管", lambda a, b: b.takeover and not a.takeover)):
        spans = seq.spans(i for i in range(1, end + 1) if check(before[i], after[i]))
        if spans:
            mark(longest(spans)[0][0], label)
    for key, label in (("coast_retained", "保留预测"), ("trail_trimmed", "裁剪拖尾"),
                       ("WEAK_RECOVERY_TEMPLATE_OFFSET", "模板偏移")):
        hits = report[new]["events"].get(key, [])
        if hits:
            mark(hits[0], label)
    if scale:
        for key, name in profiles[1:]:
            for event, label in SCALE_EVENTS.items():
                hits = report[key]["events"].get(event, [])
                if hits:
                    mark(hits[0], f"{name} {label}")
    # Interleave sources so a noisy run cannot crowd out the others.
    for key, name in profiles:
        stats = report[key]
        for spans, label in (("search_spans", "搜索"), ("takeover_spans", "接管"),
                             ("suspected_spans", "疑似")):
            if stats[spans]:
                mark(longest(stats[spans])[0][0], name + label)
        if stats["reacquired"]:
            mark(stats["reacquired"][0], name + "内部重捕")
    mark(report["history_to_" + new]["tracking_px"]["peak_frame"], f"历史与 {new_name} 最大分歧")
    for key, label in (("removed_spans", f"{new_name} 未接受"), ("added_spans", f"{new_name} 新接受")):
        if pair[key]:
            mark(longest(pair[key])[0][0], label)
    for key, name in profiles:
        for frame in report[key]["reacquired"][1:]:
            mark(frame, name + "内部重捕")
        for start, _ in longest(report[key]["search_spans"])[1:]:
            mark(start, name + "搜索")
    # A quiet video still deserves a few uniformly spaced samples.
    for k in range(1, 10):
        frame = round(end * k / 10)
        if not any(abs(j-frame) < 5 for j in candidates):
            mark(frame, "等距抽取")
    selected = set()
    for i in candidates:
        nearby = set(range(max(0, i-1), min(end, i+1)+1))
        if len(selected | nearby) <= 54:
            selected.update(nearby)
    for i in candidates:
        if i in selected:
            for j in (i-2, i+2):
                if 0 <= j <= end and len(selected) < 60:
                    selected.add(j)
    if n == 1 and (scale or "v82" in report):
        # Keep complete transitions at native frame cadence for manual stepping.
        for first, last in SEQ1_WINDOWS:
            selected.update(range(first, last+1))
        mark(370, "接管前后的连续性")
        mark(400, "核对接管后的目标位置")
        mark(760, "长搜索前的接管与恢复")
        if scale:
            mark(809, "核对缩小时的连续性")
            mark(835, "复核恢复时的控制中心跳动")
            mark(917, "核对长搜索区间末端的位置")
        else:
            mark(809, "V8.1 转入长搜索的首帧")
            mark(917, "V8.1 内部重捕前的预测")
        mark(940, "复核重捕后的位置")
        mark(1435, "转弯前的跟踪中心")
        mark(1448, "转弯时的框尺寸变化")
        mark(1469, "核对转弯后的跟踪中心")
        mark(1475, "转弯后的同车连续性")
        mark(2790, "末段运动变化前的跟踪位置")
        mark(2861, "末段恢复时的中心与框尺寸")
    if n == 7 and (scale or "v82" in report):
        # The tree crossing has several brief returns. Don't let the general
        # sampling budget hide either the archived or the new return frames.
        for key in ((old, new) if scale else ("v81", "v82")):
            for i in report[key]["reacquired"][:12]:
                selected.update(range(max(0, i-1), min(end, i+1)+1))
    return {i: candidates.get(i, []) for i in sorted(selected)}


def seq1_reference(meta, selected, rows, names=("V8.1", "V8.2")):
    """Compare two independently recorded center references, neither a truth label."""
    raw = Path(meta["path"]).read_bytes()
    if hashlib.sha256(raw).hexdigest() != meta["sha256"]:
        raise ValueError("changed seq1 reference")
    proxy = [seq.center(tuple(map(float, r))) for r in csv.reader(raw.decode().splitlines())]
    history = [r.center for r in rows[0]]
    for first, last in SEQ1_WINDOWS:
        for name, samples in zip(names, rows[-2:]):
            for label, reference in (("历史", history), ("独立参考", proxy)):
                distance = {i: math.dist(samples[i].center, reference[i]) for i in range(first, last+1)}
                peak = max(distance, key=distance.get)
                selected[peak].append(f"{name} 距{label}中心区间峰值 {distance[peak]:.1f} px")
    return proxy


def load_tracks(runs, artifacts, n, report):
    sources = []
    history, meta = seq.history(artifacts, n)
    with Path(meta["csv"]["path"]).open() as data:
        boxes = [seq.box(r, "tracking_", True) for r in csv.DictReader(data)]
    sources.append((history, boxes))
    for profile, run in runs.items():
        meta = report[profile]
        path = run/"logs"/f"s{n}{profile}.stdout"
        raw = path.read_bytes()
        if hashlib.sha256(raw).hexdigest() != meta["stdout"]["sha256"]:
            raise ValueError(f"changed log {path}")
        lines = raw.decode(errors="replace").splitlines()
        frames = seq.keyed(lines, "ASYNC_FRAME", "id")
        diag = seq.keyed(lines, "VEHICLE_DIAG", "id")
        samples, _ = seq.trajectory(frames, diag, n, profile, int(meta["identity"]["pace_us"]))
        sources.append((samples, [seq.box(frames[i+1]) for i in range(len(samples))]))
    return sources


def observation(samples, boxes, i):
    row = samples[i]
    result = dict(box=boxes[i], control=row.control, ms=round(row.ms - samples[0].ms, 3),
                  phase=row.phase, takeover=row.takeover, accepted=row.accepted, source=row.source,
                  reacquired=row.reacquired, trail=[p.center for p in samples[max(0, i-9):i+1]])
    if row.rect0 is not None:
        result["rect0"] = seq.vd.interface_center(row.rect0)
        result["host_available"] = row.host_available
        if row.display is not None:
            result["display"] = row.display
    return result


def pictures(path, spec, indices):
    """Decode once in order. Never use container frame count or seek across MOV edits."""
    cap = cv2.VideoCapture(str(path), cv2.CAP_FFMPEG)
    try:
        for i in range(spec.frames):
            if not cap.grab():
                raise ValueError(f"truncated {path} at {i}")
            if i not in indices:
                continue
            ok, image = cap.retrieve()
            if not ok or image.shape != (spec.height, spec.width, 3):
                raise ValueError(f"unexpected image for {path} frame {i}")
            thumb = cv2.resize(image, (1024, round(1024 * spec.height / spec.width)),
                               interpolation=cv2.INTER_AREA)
            ok, jpeg = cv2.imencode(".jpg", thumb, [cv2.IMWRITE_JPEG_QUALITY, 81])
            if not ok:
                raise ValueError(f"could not encode frame {i}")
            yield i, b64encode(jpeg).decode("ascii")
        if cap.grab():
            raise ValueError(f"unexpected extra frames in {path}")
    finally:
        cap.release()


def verified_report(a, run, path, profile=None):
    raw = path.read_bytes()
    manifest = json.loads(raw)
    included = [n for n in seq.SEQUENCES if f"seq{n}" in manifest["sequences"]]
    # Recompute the supplied report in its entirety, including hashes, detector
    # traces, template transitions and historical class/seed/frame checks.
    seq.run(argparse.Namespace(run=run, videos=a.videos, artifacts=a.artifacts,
                               delay_frame=getattr(a, "delay_frame", None),
                               out=path, seq=included, check_only=True,
                               v81=profile == "v81", v82=profile == "v82", v83=profile == "v83",
                               v84=profile == "v84"))
    if path.read_bytes() != raw:
        raise ValueError("report changed during verification")
    return manifest, included, hashlib.sha256(raw).hexdigest()


def generate(a):
    tight = getattr(a, "compare_tight", False)
    scale = tight or getattr(a, "compare_scale", False)
    old, new = TIGHT_PAIR if tight else SCALE_PAIR if scale else ("v7", "v8")
    option = "--compare-tight" if tight else "--compare-scale"
    if scale and (a.extra_run or not a.next_run):
        raise ValueError(f"{option} requires --next-run and excludes --extra-run")
    if not scale and a.next_run and not a.extra_run:
        raise ValueError("--next-run requires --extra-run")
    baseline = a.run if scale else a.extra_run
    paired = a.next_run is not None and baseline.resolve() == a.next_run.resolve()
    delay = getattr(a, "delay_frame", None)
    if delay is not None and (not scale or not paired or a.seq != [1]):
        raise ValueError("delay review requires same-binary seq1 only")
    if paired and not a.seq:
        raise ValueError("specify the sequences replayed with both profiles")
    if scale and paired and a.report.resolve() != (a.run/f"seq-paired-{old}.json").resolve():
        raise ValueError(f"paired {option} requires --report <run>/seq-paired-{old}.json")
    manifest, included, sha = verified_report(a, a.run, a.report, old if scale else None)
    runs = {old: a.run} if scale else dict(v7=a.run, v8=a.run)
    payload = dict(report=sha, files=manifest["files"], decoder=cv2.__version__)
    reports = {}
    extras = ((new, a.next_run),) if scale else (("v81", a.extra_run), ("v82", a.next_run))
    for profile, run in extras:
        if not run:
            continue
        filename = f"seq-paired-{profile}.json" if paired else "seq-comparison.json"
        extra, _, sha = verified_report(a, run, run/filename, profile)
        if scale and paired and manifest["files"]["track"] != extra["files"]["track"]:
            raise ValueError("different paired replay binaries")
        reports[profile] = extra["sequences"]
        runs[profile] = run
        payload[profile] = dict(report_sha256=sha, files=extra["files"])
    videos = []
    cv2.setNumThreads(1)
    for n in sorted(set(a.seq or included)):
        name = f"seq{n}"
        if n not in included:
            raise ValueError(f"missing {name} in report")
        r, spec = manifest["sequences"][name].copy(), seq.SEQUENCES[n]
        for profile, sequences in reports.items():
            if name not in sequences:
                raise ValueError(f"missing {name} in {profile} report")
            other = sequences[name]
            if any(other.get(k) != r.get(k) for k in ("video", "seed", "history", "position_reference")):
                raise ValueError(f"different {profile} inputs for {name}")
            if scale:
                r["history_to_"+new] = other["history_to_"+new]
                if paired:
                    left, right = r[old], other[new]
                    if (any(left[k] != right[k] for k in ("runtime", "driver"))
                            or left["identity"]["opencv"] != right["identity"]["opencv"]):
                        raise ValueError(f"different paired replay environments for {name}")
            r[profile] = other[profile]
        sources = load_tracks(runs, a.artifacts, n, r)
        rows = [s for s, _ in sources]
        selected = choose_frames(n, r, rows)
        if delay is not None:
            selected.setdefault(delay, []).append("人为延迟 · 发出疑似验证请求")
            selected.setdefault(delay+2, []).append("人为延迟 · 两帧后收到结果")
        ref_names = (NAMES[old], NAMES[new]) if scale else ("V8.1", "V8.2")
        ref = seq1_reference(r["position_reference"], selected, rows, ref_names) if a.next_run and n == 1 else None
        frames = [dict(index=i, labels=selected[i], image=image,
                       runs=[observation(s, b, i) for s, b in sources])
                  for i, image in pictures(Path(r["video"]["path"]), spec, selected)]
        print(name, len(frames), "frames selected from", spec.frames, flush=True)
        summary = [{k: r[v][k] for k in ("accepted", "searching", "takeover", "reacquired")}
                   for v in ("history", *runs)]
        videos.append(dict(name=name, width=spec.width, height=spec.height, frames=frames,
                           count=spec.frames, source=r["history"]["source"], summary=summary,
                           history=r["history"]["csv"], video=r["video"],
                           logs=[r[v]["stdout"] for v in runs],
                           pace=int(r[old if scale else "v8"]["identity"]["pace_us"])))
        if ref is not None:
            videos[-1]["proxy"] = r["position_reference"]
            for frame in frames:
                frame["proxy"] = ref[frame["index"]]
    if not videos:
        raise ValueError("no sequences selected")
    payload["videos"] = videos
    js = json.dumps(payload, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
    note = "同一程序的两次回放" if paired else f"{NAMES[old]} 存档与 {NAMES[new]} 回放"
    if delay is not None:
        note += f" · 第 {delay} 帧检测延迟两帧"
    page = (PAGE.replace("@@TITLE@@", note if scale else "同帧对照")
            .replace("@@BASE@@", NAMES[old])
            .replace("@@OTHER@@", NAMES[new])
            .replace("@@EXTRA@@", f"{new}:data.{new}" if scale else "v81:data.v81"))
    tokens = TIGHT if tight else SCALE if scale else NEXT
    for token, code in tokens.items():
        if not scale and paired and token == "NAMES":
            code = code.replace("V8.1 存档", "V8.1 同程序").replace('"V8.2"', '"V8.2 同程序"')
        page = page.replace("@@" + token + "@@", code if a.next_run else "")
    page = (page.replace("@@RECT0@@", RECT0 if tight else "")
            .replace("@@RECT0_TOGGLE@@", RECT0_TOGGLE if tight else ""))
    return page.replace("@@DATA@@", js.replace("<", "\\u003c")).encode("utf-8")


# Inline only for five-way reviews so archived three/four-way pages remain
# byte-for-byte reproducible, including their original JavaScript and CSS.
NEXT = {
    "STYLE": """
main{max-width:1800px}
@media(min-width:1161px){.four #panels{grid-template-columns:repeat(5,minmax(0,1fr))}}
@media(min-width:1161px) and (max-width:1430px){.cardtitle,.data{font-size:12px;padding:7px}}
@media(min-width:721px) and (max-width:1160px){.four #panels{grid-template-columns:repeat(3,minmax(0,1fr))}}
#window{display:flex;align-items:center;gap:8px;flex-wrap:wrap;margin:8px 0}
#window[hidden]{display:none}
.data span:nth-last-child(3),.data span:last-child{color:#ffdd95}
""",
    "WINDOW": """
<div id="window" hidden>
<button data-start="370">370–400 接管</button>
<button data-start="760">760–940 长搜索</button>
<button data-start="1435">1435–1475 转弯</button>
<button data-start="2790">2790–2876 末段</button>
<select id="peaks" aria-label="跳到中心差距峰值"></select>
<label><input id="proxy" type="checkbox" checked>白圈标示独立参考中心</label>
<small>以上四段逐帧保留。历史列与独立 NanoTrack 参考均为算法输出。彩色十字标示控制中心，可与跟踪框分离。中心差距不代表精度。</small>
</div>
""",
    "NAMES": 'names[3]="V8.1 存档";names.push("V8.2");colors.push("#ff8fa8");',
    "FIELDS": 'fields.push("距历史中心","距独立参考");',
    "VALUES": """
  $("val"+i+"6").textContent=i?dist(points[i],points[0]):"基准";
  $("val"+i+"7").textContent=f.proxy?dist(points[i],f.proxy):"—";""",
    "RING": """
 if(f.proxy&&$("proxy").checked){
  const [x,y]=f.proxy;
  svg.insertAdjacentHTML("beforeend",'<circle cx="'+x+'" cy="'+y+'" r="'+6*scale+'" fill="none" stroke="#080b10" stroke-width="'+4*scale+'"/><circle cx="'+x+'" cy="'+y+'" r="'+6*scale+'" fill="none" stroke="#fff" stroke-width="'+2*scale+'"/>');
 }""",
    "CHOOSE": """
 $("window").hidden=!video.proxy;
 $("peaks").replaceChildren(new Option("定位区间峰值",""));
 video.frames.forEach((f,i)=>{
  for(const label of f.labels)if(label.includes("区间峰值"))$("peaks").add(new Option(f.index+" · "+label,i));
 });
 for(const button of $("window").querySelectorAll("[data-start]")){
  button.onclick=()=>jump(video.frames.findIndex(f=>f.index===+button.dataset.start));
 }
 $("peaks").onchange=e=>{if(e.target.value!==""){jump(+e.target.value);e.target.value=""}};
 $("proxy").onchange=display;""",
    "HASHES": ",v82:data.v82,position_reference:video.proxy",
}


# Reuse the same window, event and zoom controls in the compact view.
# Keep the independent crosshair separate from the control-center toggle.
SCALE = {
    **NEXT,
    "STYLE": NEXT["STYLE"] + "#peaks{max-width:min(100%,375px)}\n",
    "NAMES": "",
    "WINDOW": NEXT["WINDOW"].replace("白圈标示独立参考中心", "白色十字标示独立参考中心")
                            .replace("760–940 长搜索", "760–940 缩小与恢复"),
    "RING": """
 if(f.proxy&&$("proxy").checked){
  const [x,y]=f.proxy,d=10*scale;
  const cross='M'+(x-d)+','+y+'h'+2*d+' M'+x+','+(y-d)+'v'+2*d;
  for(const [color,width] of [["#080b10",4],["#fff",2]]){
   svg.insertAdjacentHTML("beforeend",'<path class="reference" d="'+cross+'" stroke="'+color+'" stroke-width="'+width*scale+'"/>');
  }
 }""",
    "HASHES": ",position_reference:video.proxy",
}


RECT0_TOGGLE = ('<label><input type="checkbox" id="rect0" checked>接口中心（粉圈）</label>'
                '<label><input type="checkbox" id="outline" checked>显示框（青色虚线）</label>')
RECT0 = """
 if(r.display&&$("outline").checked){
  const [x,y,w,h]=r.display;
  marks+='<rect class="outline" x="'+x+'" y="'+y+'" width="'+w+'" height="'+h+'" stroke="#52f6f2" stroke-dasharray="'+6*scale+' '+4*scale+'"/>';
 }
 if(r.rect0&&$("rect0").checked){
  const [x,y]=r.rect0;
  marks+='<circle class="rect0" cx="'+x+'" cy="'+y+'" r="'+9*scale+'" stroke="#ff80bf"/>';
 }
"""
TIGHT = {
    **SCALE,
    "FIELDS": SCALE["FIELDS"] + 'fields.push("接口中心","接口距跟踪中心","接口状态");',
    "VALUES": SCALE["VALUES"] + """
  $("val"+i+"8").textContent=pt(r.rect0);
  $("val"+i+"9").textContent=r.rect0?dist(points[i],r.rect0):"—";
  $("val"+i+"10").textContent=r.rect0?(r.host_available?"可用":"不可用"):"—";""",
    "CHOOSE": SCALE["CHOOSE"] + '$("rect0").onchange=$("outline").onchange=display;',
    "WINDOW": SCALE["WINDOW"] + """<p>粉圈标出限幅前的 A8 rect[0] 整数中心。缺少记录时显示 —。
青色虚线是算法原始显示框，实线是跟踪框，均非人工标注。搜索中也可有接口框，不能据此推断上层已采纳或伺服已执行。</p>""",
}


PAGE = r'''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>车辆跟踪复查 · @@TITLE@@</title>
<style>
*{box-sizing:border-box}body{background:#0d1520;color:#eef4fa;margin:0;font:14px/1.55 system-ui,"Microsoft YaHei",sans-serif;font-variant-numeric:tabular-nums}
main{max-width:1440px;margin:auto;padding:22px}h1,h2,p{margin:0}h1{font-size:23px}h2{font-size:16px}
small,p,summary,label{color:#b4c5d6}small{font-size:13px}button,select,input{font:inherit;color:inherit;accent-color:#68cdee}
button,select{padding:6px 12px;background:#1a2939;color:#f2f7fc;border:1px solid #405368;border-radius:7px;cursor:pointer;max-width:100%}
select{min-width:0}button:hover,select:hover{border-color:#92ccea}button:disabled{opacity:.5;cursor:default}
header,nav,.bar,.cardtitle{display:flex;gap:12px;align-items:center;flex-wrap:wrap}header,.cardtitle{justify-content:space-between}
nav{margin:16px 0 7px}#jump{max-width:min(100%,340px)}#label{color:#f1ca77}
#seek{width:100%;margin:3px 0 9px}#frames{font-weight:650}#gap{font-size:13px;color:#b8c7d5}
#panels{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:12px;margin:9px 0}
.four #panels{grid-template-columns:repeat(4,minmax(0,1fr))}
@media(max-width:1160px){.four #panels{grid-template-columns:repeat(2,minmax(0,1fr))}}
article,.context,details{background:#142131;border:1px solid #2a4055;border-radius:12px;overflow:hidden}
article{border-top:3px solid var(--line)}article h2{color:var(--line)}.cardtitle,.data{padding:9px 12px}
svg{width:100%;height:auto;display:block;background:#090f15}
.data{display:grid;grid-template-columns:auto 1fr;gap:3px 10px}.data span:nth-child(odd){color:#9caec1}
.data span:nth-child(even){text-align:right;overflow-wrap:anywhere}
.context{display:grid;grid-template-columns:minmax(0,1.15fr) minmax(0,1fr);gap:16px;align-items:center;padding:12px 15px}
.context p{margin:5px 0}.bar{font-size:13px}#report{display:flex;gap:10px;margin:10px 0;flex-wrap:wrap}
#report b{background:#25374a;padding:5px 10px;border-radius:5px}
summary{cursor:pointer}details{margin-top:12px;padding:12px}pre{white-space:pre-wrap;overflow-wrap:anywhere;color:#c7d8ea}
#stats{width:100%;border-collapse:collapse;text-align:right}th,td{padding:5px;border-bottom:1px solid #344658}
th:first-child,td:first-child{text-align:left}th{color:#a6bbd1;font-weight:500}
@media(max-width:930px){main{padding:12px}#panels{gap:6px}.cardtitle,.data{padding:6px;font-size:12px}.context{grid-template-columns:1fr}.data{gap:2px 5px}}
@media(max-width:720px){#panels,.four #panels{grid-template-columns:1fr}.context{padding:9px}.data,.cardtitle{font-size:14px}.bar,nav{gap:7px}nav select{max-width:100%}}
@@STYLE@@</style></head>
<body><main>
<header><div><h1>车辆跟踪复查 · @@TITLE@@</h1>
<p>实线框为跟踪输出，十字为有效控制中心，折线连接最多 10 帧跟踪中心。无逐帧身份真值。</p></div>
<strong id="coverage"></strong></header>
<nav aria-label="序列和帧导航">
<select id="seq" aria-label="选择视频"></select>
<select id="jump" aria-label="跳到事件"></select>
<button id="prev" title="上一张（←）">←</button>
<button id="next" title="下一张（→）">→</button>
<button id="play">播放</button>
<span id="frames"></span><span id="gap"></span>
</nav>
<input id="seek" aria-label="选择抽取帧" type="range" min="0" value="0">
<div class="bar">
<label>局部视野 <select id="zoom"><option value="0">各栏同区域</option><option value="1">各自居中</option><option value="2">全画面</option></select></label>
<label><input type="checkbox" id="trail" checked>轨迹</label>
<label><input type="checkbox" id="control" checked>控制中心</label>@@RECT0_TOGGLE@@
<label><input type="checkbox" id="box" checked>跟踪框</label>
<strong id="label"></strong>
</div>
@@WINDOW@@<section id="panels"></section>
<section class="context">
<svg id="scene" role="img" aria-label="同一原图与各版本轨迹"></svg>
<div>
<h2>整段统计 · 不含初始化帧</h2>
<table id="stats"><thead><tr><th>回放</th><th>接受帧</th><th>搜索帧</th><th>接管帧</th><th>重捕次数</th></tr></thead><tbody></tbody></table>
<div id="report"></div>
<p id="reference"></p>
<p id="timing"></p>
<p>按解码帧号对齐。时间从各自初始化时刻开始计算，Δ 表示该栏减去 @@BASE@@ 的经过时间。异步检测的返回帧可能随负载变化。</p>
</div></section>
<details><summary>复查说明与输入身份</summary>
<p>历史列使用同步 x86 ONNX 与 VisDrone9，其余列使用 RK3588 异步 Road3 INT8。固定车辆类别和同一初始框。历史版本与时钟均有差异，不宜把差异全部归因于本轮改动。</p>
<p>标有“复核”的帧用于检查指定问题，提示不代表已确认目标身份。另按状态变化、中心距离峰值和均匀间隔抽取代表帧及前后帧。滑块和播放会跨越未抽取区间，途经空档时标明跳帧。上下键切换序列，左右键切换抽取帧，空格播放或暂停。</p>
<p>每段从第 0 帧开始。未接受时也显示输出框。重捕为程序内部事件，接管指疑似期的运动预测，统计搜索时已扣除接管。控制中心仅来自日志有效标志。没有真实伺服输出或逐帧精度判定。</p>
<p>全景与局部视图共用按比例缩小的原视频帧，坐标和距离均为原图像素。早期关注帧对应 12 月 14 日 events.csv 中 seq2 第 400 帧和 seq4 第 363 帧，仅供定位历史问题。</p>
<pre id="hashes"></pre></details>
</main><script id="data" type="application/json">@@DATA@@</script>
<script>
"use strict";
const $=id=>document.getElementById(id), data=JSON.parse($("data").textContent);
$("data").remove();
const names=["历史","@@BASE@@","@@OTHER@@"], colors=["#c3b3ff","#58d4ff","#ffbd67","#55e0a0"];
if(data.v81){names.push("V8.1");document.body.classList.add("four")}@@NAMES@@
const phases={TRACKING:"跟踪",SEARCHING:"搜索",SUSPECTED:"疑似",INVALID:"无效",INIT:"初始化"};
const sources={NONE:"无控制",OBSERVATION:"观测",MOTION_SEARCH:"运动预测"};
const fmt=x=>x.toFixed(1), pt=p=>p?fmt(p[0])+"，"+fmt(p[1]):"—";
const delta=x=>Math.abs(x)<.05?"0.0":(x>=0?"+":"")+fmt(x);
const midpoint=([x,y,w,h])=>[x+w/2,y+h/2];
const clamp=(v,lo,hi)=>Math.min(hi,Math.max(lo,v));
let video,pos=0,timer=null;
$("coverage").textContent=data.videos.length+" 段 · "+data.videos.reduce((n,v)=>n+v.frames.length,0)+" 张抽取帧";
for(const [i,v] of data.videos.entries()) $("seq").add(new Option(v.name,i));
const fields=["跟踪中心","框宽 × 高","控制来源","控制中心","经过时间","相对 @@BASE@@ 的 Δ"];@@FIELDS@@
for(let i=0;i<names.length;i++){
 const card=document.createElement("article");card.style.setProperty("--line",colors[i]);
 card.innerHTML='<div class="cardtitle"><h2>'+names[i]+'</h2><b id="state'+i+'"></b></div><svg id="focus'+i+'" role="img" aria-label="'+names[i]+' 局部画面"></svg><div class="data">'+fields.map((k,j)=>'<span>'+k+'</span><span id="val'+i+j+'"></span>').join("")+'</div>';
 $("panels").append(card);
}
function viewport(runs){
 if($("zoom").value==="2")return [0,0,video.width,video.height];
 const left=Math.min(...runs.map(r=>r.box[0])),top=Math.min(...runs.map(r=>r.box[1]));
 const right=Math.max(...runs.map(r=>r.box[0]+r.box[2])),bottom=Math.max(...runs.map(r=>r.box[1]+r.box[3]));
 const [cx,cy]=[(left+right)/2,(top+bottom)/2];
 const w=Math.min(video.width,video.height*1.6,Math.max(284,(right-left)*1.85,(bottom-top)*2.96)),h=w/1.6;
 if(w<right-left||h<bottom-top)return [0,0,video.width,video.height];
 return [clamp(cx-w/2,0,video.width-w),clamp(cy-h/2,0,video.height-h),w,h];
}
function overlay(r,i,scale){
 const [x,y,w,h]=r.box,color=colors[i],sw=2.1*scale;
 const paint=(body,a)=>'<g fill="none" stroke="'+a+'" stroke-width="'+(a===color?sw:sw*1.8)+'">'+body+'</g>';
 let marks="";
 if($("trail").checked)marks+='<polyline stroke-linejoin="round" points="'+r.trail.map(p=>p.join(",")).join(" ")+'"/>';
 if($("box").checked)marks+='<rect x="'+x+'" y="'+y+'" width="'+w+'" height="'+h+'"/>';
 if(r.control&&$("control").checked){
  const [cx,cy]=r.control,d=7*scale;
  marks+='<path d="M'+(cx-d)+','+cy+'h'+2*d+' M'+cx+','+(cy-d)+'v'+2*d+'"/>';
 }
@@RECT0@@ return paint(marks,"#101621")+paint(marks,color);
}
function draw(id,view,f,indices){
 const svg=$(id),scale=view[2]/(id==="scene"?740:440);
 svg.setAttribute("viewBox",view.join(" "));svg.style.aspectRatio=view[2]+"/"+view[3];
 svg.innerHTML='<image x="0" y="0" width="'+video.width+'" height="'+video.height+'" preserveAspectRatio="none"/>'+indices.map(i=>overlay(f.runs[i],i,scale)).join("");
 svg.firstChild.setAttribute("href","data:image/jpeg;base64,"+f.image);@@RING@@
}
function display(){
 const all=video.frames,f=all[pos],prev=pos&&all[pos-1];
 $("frames").textContent="第 "+f.index+" 帧 · "+(pos+1)+" / "+all.length;
 $("gap").textContent=prev&&f.index>prev.index+1?"较上张跨 "+(f.index-prev.index)+" 帧":"";
 $("label").textContent=f.labels.join(" · ")||"事件邻帧";
 $("seek").value=pos;$("jump").value=f.labels.length?pos:"";
 $("prev").disabled=pos===0;$("next").disabled=pos===all.length-1;
 const points=f.runs.map(r=>midpoint(r.box)),dist=(a,b)=>fmt(Math.hypot(a[0]-b[0],a[1]-b[1]))+" px";
 for(const [i,r] of f.runs.entries()){
  const status=f.index===0?"初始化":(r.takeover?"预测接管":phases[r.phase])+" · "+(r.reacquired?"内部重捕":r.accepted?"接受":"未接受");
  $("state"+i).textContent=status;@@VALUES@@
  [pt(points[i]),fmt(r.box[2])+" × "+fmt(r.box[3]),sources[r.source]||r.source,pt(r.control),(r.ms/1000).toFixed(3)+" s",delta(r.ms-f.runs[1].ms)+" ms"].forEach((x,j)=>$("val"+i+j).textContent=x);
  draw("focus"+i,viewport($("zoom").value==="1"?[r]:f.runs),f,[i]);
 }
 $("report").replaceChildren();
 for(let i=2;i<names.length;i++){
  const a=f.runs[i-1].control,b=f.runs[i].control,badge=document.createElement("b");
  badge.textContent=names[i-1]+" / "+names[i]+" 跟踪中心差 "+dist(points[i-1],points[i])+" · 控制中心差 "+(a&&b?dist(a,b):"无共同控制");
  $("report").append(badge);
 }
 draw("scene",[0,0,video.width,video.height],f,[...f.runs.keys()]);
}
function stop(){clearInterval(timer);timer=null;$("play").textContent="播放"}
function jump(i){stop();pos=clamp(i,0,video.frames.length-1);display()}
function choose(index){
 index=clamp(index,0,data.videos.length-1);$("seq").value=index;video=data.videos[index];
 $("seek").max=video.frames.length-1;
 $("jump").replaceChildren(new Option("选择事件",""));
 video.frames.forEach((f,i)=>{if(f.labels.length)$("jump").add(new Option(f.index+" · "+f.labels.join(" / "),i))});
 const body=$("stats").tBodies[0];body.replaceChildren();
 video.summary.forEach((r,i)=>{
  const tr=body.insertRow();
  [names[i],r.accepted,r.searching,r.takeover,r.reacquired.length].forEach(x=>tr.insertCell().textContent=x);
  tr.cells[0].style.color=colors[i];
 });
 $("reference").textContent="历史 x86 · VisDrone9 · "+video.source.slice(0,10)+(video.name==="seq3"?"（较早版本）":"")+"。"+names.slice(1).join(" / ")+" · RK3588 · Road3 INT8";
 $("timing").textContent="原图 "+video.width+" × "+video.height+" · "+video.count+" 帧 · 设备最小回调间隔 "+(video.pace/1000).toFixed(3)+" ms";
 $("hashes").textContent=JSON.stringify({report_sha256:data.report,decoder:data.decoder,source:video.source,history:video.history,video:video.video,logs:video.logs,files:data.files,@@EXTRA@@@@HASHES@@},null,2);@@CHOOSE@@
 jump(0);
}
function play(){
 if(timer){stop();return}
 if(pos===video.frames.length-1)jump(0);
 $("play").textContent="暂停";timer=setInterval(()=>{pos++;display();if(pos===video.frames.length-1)stop()},350);
}
$("seq").onchange=e=>choose(+e.target.value);
$("jump").onchange=e=>{if(e.target.value!=="")jump(+e.target.value)};
$("prev").onclick=()=>jump(pos-1);$("next").onclick=()=>jump(pos+1);$("play").onclick=play;
$("seek").oninput=e=>jump(+e.target.value);
for(const id of ["zoom","trail","control","box"])$(id).onchange=display;
document.addEventListener("keydown",e=>{
 if(e.altKey||e.ctrlKey||e.metaKey||e.target.matches("select,input"))return;
 if(e.code==="ArrowLeft"||e.code==="ArrowRight"){e.preventDefault();jump(pos+(e.code==="ArrowRight"?1:-1))}
 if(e.code==="ArrowUp"||e.code==="ArrowDown"){e.preventDefault();choose(+$("seq").value+(e.code==="ArrowDown"?1:-1))}
 if(e.code==="Space"&&!e.target.matches("button,summary")){e.preventDefault();play()}
});
choose(0);
</script></body></html>'''


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("run", "videos", "artifacts", "report", "out"):
        p.add_argument("--"+arg, type=Path, required=True)
    p.add_argument("--seq", type=int, choices=seq.SEQUENCES, nargs="+")
    p.add_argument("--extra-run", type=Path, help="V8.1 run with seq-comparison.json, or the same directory "
                   "as --next-run with seq-paired-v81.json, seq-paired-v82.json and explicit --seq "
                   "for same-binary comparisons")
    p.add_argument("--next-run", type=Path, help="candidate directory for the selected comparison")
    p.add_argument("--delay-frame", type=int, help="require and label an injected two-frame delay")
    modes = p.add_mutually_exclusive_group()
    modes.add_argument("--compare-scale", action="store_true",
                   help="show history, V8.2 (--run and --report) and V8.3 (--next-run). "
                        "For the same directory use --report <run>/seq-paired-v82.json and --seq.")
    modes.add_argument("--compare-tight", action="store_true",
                       help="show history, V8.3 (--run and --report) and V8.4 (--next-run). "
                            "For the same directory use --report <run>/seq-paired-v83.json and --seq.")
    p.add_argument("--check-only", action="store_true")
    args = p.parse_args()
    document = generate(args)
    if args.check_only:
        if document != args.out.read_bytes():
            raise ValueError("changed diagnostic viewer")
    else:
        with args.out.open("xb") as fp:
            fp.write(document)
    print(args.out, len(document), hashlib.sha256(document).hexdigest())
