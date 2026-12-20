"""Create a self-contained diagnostic viewer for verified seq1–7 paired replays."""
import argparse
from base64 import b64encode
from collections import defaultdict
import csv
import hashlib
import json
from pathlib import Path

import cv2

from . import vehicle_seq_eval as seq


def choose_frames(n, report, rows):
    """Retain neighbors for each event. Bound storage even on noisy trajectories."""
    _, before, after = rows
    end = len(before) - 1
    candidates = defaultdict(list)

    def mark(frame, label):
        if frame is not None:
            candidates[frame].append(label)

    def longest(spans):
        return sorted(spans, key=lambda span: span[0] - span[1])

    mark(0, "初始框")
    mark(end, "末帧")
    pair = report["v7_to_v8"]
    for key, label in (("tracking_px", "跟踪中心最大分歧"), ("common_control_px", "控制中心最大分歧")):
        stat = pair[key]
        if stat.get("maximum", 0) >= .05:
            mark(stat["peak_frame"], label)
    # Earlier investigation landmarks from seq2-7-20261214/events.csv.
    # These are context only, not truth or the selected historical replay.
    for frame in {2: (400,), 4: (363,)}.get(n, ()):
        mark(frame, "早期关注帧")
    for label, check in (
            ("V8 新增搜索", lambda a, b: b.searching and not a.searching),
            ("仅 V7 搜索", lambda a, b: a.searching and not b.searching),
            ("V8 新增内部重捕", lambda a, b: b.reacquired and not a.reacquired),
            ("V8 新增接管", lambda a, b: b.takeover and not a.takeover)):
        spans = seq.spans(i for i in range(1, end + 1) if check(before[i], after[i]))
        if spans:
            mark(longest(spans)[0][0], label)
    for key, label in (("coast_retained", "保留预测"), ("trail_trimmed", "裁剪拖尾"),
                       ("WEAK_RECOVERY_TEMPLATE_OFFSET", "模板偏移")):
        hits = report["v8"]["events"].get(key, [])
        if hits:
            mark(hits[0], label)
    # Interleave the three sources so a noisy run cannot crowd out the others.
    for key, name in (("history", "历史"), ("v8", "V8"), ("v7", "V7")):
        stats = report[key]
        for spans, label in (("search_spans", "搜索"), ("takeover_spans", "接管"),
                             ("suspected_spans", "疑似")):
            if stats[spans]:
                mark(longest(stats[spans])[0][0], name + label)
        if stats["reacquired"]:
            mark(stats["reacquired"][0], name + "内部重捕")
    mark(report["history_to_v8"]["tracking_px"]["peak_frame"], "历史与 V8 最大分歧")
    for key, label in (("removed_spans", "V8 未接受"), ("added_spans", "V8 新接受")):
        if pair[key]:
            mark(longest(pair[key])[0][0], label)
    for key, name in (("history", "历史"), ("v8", "V8"), ("v7", "V7")):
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
        if len(selected | nearby) <= 48:
            selected.update(nearby)
    for i in candidates:
        if i in selected:
            for j in (i-2, i+2):
                if 0 <= j <= end and len(selected) < 56:
                    selected.add(j)
    return {i: candidates.get(i, []) for i in sorted(selected)}


def load_tracks(run, artifacts, n, report):
    sources = []
    history, meta = seq.history(artifacts, n)
    with Path(meta["csv"]["path"]).open() as data:
        boxes = [seq.box(r, "tracking_", True) for r in csv.DictReader(data)]
    sources.append((history, boxes))
    for profile in ("v7", "v8"):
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
    return dict(box=boxes[i], control=row.control, ms=round(row.ms - samples[0].ms, 3),
                phase=row.phase, takeover=row.takeover, accepted=row.accepted, source=row.source,
                reacquired=row.reacquired, trail=[p.center for p in samples[max(0, i-9):i+1]])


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


def generate(a):
    raw = a.report.read_bytes()
    manifest = json.loads(raw)
    included = [n for n in seq.SEQUENCES if f"seq{n}" in manifest["sequences"]]
    # Recompute the supplied report in its entirety, including hashes, detector
    # traces, template transitions and historical class/seed/frame checks.
    seq.run(argparse.Namespace(run=a.run, videos=a.videos, artifacts=a.artifacts,
                               out=a.report, seq=included, check_only=True))
    if a.report.read_bytes() != raw:
        raise ValueError("report changed during verification")
    videos = []
    cv2.setNumThreads(1)
    for n in sorted(set(a.seq or included)):
        name = f"seq{n}"
        if n not in included:
            raise ValueError(f"missing {name} in report")
        r, spec = manifest["sequences"][name], seq.SEQUENCES[n]
        sources = load_tracks(a.run, a.artifacts, n, r)
        selected = choose_frames(n, r, [s for s, _ in sources])
        frames = [dict(index=i, labels=selected[i], image=image,
                       runs=[observation(s, b, i) for s, b in sources])
                  for i, image in pictures(Path(r["video"]["path"]), spec, selected)]
        print(name, len(frames), "frames selected from", spec.frames, flush=True)
        summary = [{k: r[v][k] for k in ("accepted", "searching", "takeover", "reacquired")}
                   for v in ("history", "v7", "v8")]
        videos.append(dict(name=name, width=spec.width, height=spec.height, frames=frames,
                           count=spec.frames, source=r["history"]["source"], summary=summary,
                           history=r["history"]["csv"], video=r["video"],
                           logs=[r[v]["stdout"] for v in ("v7", "v8")],
                           pace=int(r["v8"]["identity"]["pace_us"])))
    if not videos:
        raise ValueError("no sequences selected")
    payload = dict(videos=videos, report=hashlib.sha256(raw).hexdigest(), files=manifest["files"],
                   decoder=cv2.__version__)
    js = json.dumps(payload, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
    return PAGE.replace("@@DATA@@", js.replace("<", "\\u003c")).encode("utf-8")


PAGE = r'''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>车辆跟踪复查 · 同帧对照</title>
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
@media(max-width:720px){#panels{grid-template-columns:1fr}.context{padding:9px}.data,.cardtitle{font-size:14px}.bar,nav{gap:7px}nav select{max-width:100%}}
</style></head>
<body><main>
<header><div><h1>车辆跟踪复查 · 同帧对照</h1>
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
<label>局部视野 <select id="zoom"><option value="0">三栏同区域</option><option value="1">各自居中</option><option value="2">全画面</option></select></label>
<label><input type="checkbox" id="trail" checked>轨迹</label>
<label><input type="checkbox" id="control" checked>控制中心</label>
<label><input type="checkbox" id="box" checked>跟踪框</label>
<strong id="label"></strong>
</div>
<section id="panels"></section>
<section class="context">
<svg id="scene" role="img" aria-label="同一原图与三条轨迹"></svg>
<div>
<h2>整段统计 · 不含初始化帧</h2>
<table id="stats"><thead><tr><th>回放</th><th>接受帧</th><th>搜索帧</th><th>接管帧</th><th>重捕次数</th></tr></thead><tbody></tbody></table>
<div id="report"></div>
<p id="reference"></p>
<p id="timing"></p>
<p>按解码帧号对齐。时间从各自初始化时刻开始计算，Δ 表示该栏减去 V7 的经过时间。异步检测的返回帧可能随负载变化。</p>
</div></section>
<details><summary>复查说明与输入身份</summary>
<p>历史列使用同步 x86 ONNX 与 VisDrone9，V7 和 V8 使用 RK3588 异步 Road3 INT8。固定车辆类别和同一初始框。历史版本与时钟均有差异，不宜把差异全部归因于本轮改动。</p>
<p>按状态变化、中心距离峰值和均匀间隔抽取代表帧及前后帧。滑块和播放会跨越未抽取区间，途经空档时标明跳帧。上下键切换序列，左右键切换抽取帧，空格播放或暂停。</p>
<p>每段从第 0 帧开始。未接受时也显示输出框。重捕为程序内部事件，接管指疑似期的运动预测，统计搜索时已扣除接管。控制中心仅来自日志有效标志。没有真实伺服输出或逐帧精度判定。</p>
<p>全景与局部视图共用按比例缩小的原视频帧，坐标和距离均为原图像素。早期关注帧对应 12 月 14 日 events.csv 中 seq2 第 400 帧和 seq4 第 363 帧，仅供定位历史问题。</p>
<pre id="hashes"></pre></details>
</main><script id="data" type="application/json">@@DATA@@</script>
<script>
"use strict";
const $=id=>document.getElementById(id), data=JSON.parse($("data").textContent);
$("data").remove();
const names=["历史","V7","V8"], colors=["#c3b3ff","#58d4ff","#ffbd67"];
const phases={TRACKING:"跟踪",SEARCHING:"搜索",SUSPECTED:"疑似",INVALID:"无效",INIT:"初始化"};
const sources={NONE:"无控制",OBSERVATION:"观测",MOTION_SEARCH:"运动预测"};
const fmt=x=>x.toFixed(1), pt=p=>p?fmt(p[0])+"，"+fmt(p[1]):"—";
const delta=x=>Math.abs(x)<.05?"0.0":(x>=0?"+":"")+fmt(x);
const midpoint=([x,y,w,h])=>[x+w/2,y+h/2];
const clamp=(v,lo,hi)=>Math.min(hi,Math.max(lo,v));
let video,pos=0,timer=null;
$("coverage").textContent=data.videos.length+" 段 · "+data.videos.reduce((n,v)=>n+v.frames.length,0)+" 张抽取帧";
for(const [i,v] of data.videos.entries()) $("seq").add(new Option(v.name,i));
const fields=["跟踪中心","框宽 × 高","控制来源","控制中心","经过时间","相对 V7 的 Δ"];
for(let i=0;i<3;i++){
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
 return paint(marks,"#101621")+paint(marks,color);
}
function draw(id,view,f,indices){
 const svg=$(id),scale=view[2]/(id==="scene"?740:440);
 svg.setAttribute("viewBox",view.join(" "));svg.style.aspectRatio=view[2]+"/"+view[3];
 svg.innerHTML='<image x="0" y="0" width="'+video.width+'" height="'+video.height+'" preserveAspectRatio="none"/>'+indices.map(i=>overlay(f.runs[i],i,scale)).join("");
 svg.firstChild.setAttribute("href","data:image/jpeg;base64,"+f.image);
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
  $("state"+i).textContent=status;
  [pt(points[i]),fmt(r.box[2])+" × "+fmt(r.box[3]),sources[r.source]||r.source,pt(r.control),(r.ms/1000).toFixed(3)+" s",delta(r.ms-f.runs[1].ms)+" ms"].forEach((x,j)=>$("val"+i+j).textContent=x);
  draw("focus"+i,viewport($("zoom").value==="1"?[r]:f.runs),f,[i]);
 }
 const a=f.runs[1].control,b=f.runs[2].control;
 $("report").innerHTML="<b>V7 / V8 跟踪中心差 "+dist(points[1],points[2])+"</b><b>控制中心差 "+(a&&b?dist(a,b):"无共同控制")+"</b>";
 draw("scene",[0,0,video.width,video.height],f,[0,1,2]);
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
 $("reference").textContent="历史 x86 · VisDrone9 · "+video.source.slice(0,10)+(video.name==="seq3"?"（较早版本）":"")+"。V7 / V8 · RK3588 · Road3 INT8";
 $("timing").textContent="原图 "+video.width+" × "+video.height+" · "+video.count+" 帧 · 设备最小回调间隔 "+(video.pace/1000).toFixed(3)+" ms";
 $("hashes").textContent=JSON.stringify({report_sha256:data.report,decoder:data.decoder,source:video.source,history:video.history,video:video.video,logs:video.logs,files:data.files},null,2);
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
