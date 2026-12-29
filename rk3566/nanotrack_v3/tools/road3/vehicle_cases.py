"""Make a self-contained, frame-aligned Road3 host replay viewer."""
import argparse
import base64
from collections import defaultdict
import csv
import json
from pathlib import Path

import cv2

from . import replay, tracking_eval as ev, vehicle_comparison as comparison, vehicle_replay
from .geometry import area
from .io_utils import digest


# One crop and frame interval per case, shared across all treatments and delays.
# The first key is the entry point. Frame numbers are zero-based, as in frames.csv.
CASES = (
    (1, 109, 123, (116, 119), 1, "可见时框偏大"),
    (1, 164, 193, (172, 164, 169, 174, 180, 182, 188, 190, 191), 1, "遮挡保护与重捕"),
    (2, 208, 234, (213, 210, 214, 215, 216, 230), 1, "仍有误接受"),
    (3, 122, 173, (166, 124, 139, 143, 172), 2, "模板试验回退"),
    (4, 233, 247, (241, 239, 242, 243), 2, "目标离开画面"),
    (10, 153, 174, (168, 158, 169, 172), 2, "接受与控制"),
    (5, 0, 5, (0, 1, 5), 1, "初始化模板"),
)
RUNS = {1: {"base": "base", "publish-d1": "output"},
        2: {"base-d2": "base", "verified-d2": "candidate", "publish-d2": "output"}}
MANIFEST = "a744a56245123a4f631b14cb7f96e2b4ab3543a1a344c4f8b0f8d69f6970c68a"


def load_runs(a, targets, truth):
    data, provenance = {}, {}
    for delay, runs in RUNS.items():
        baseline = None
        for name, mode in runs.items():
            folder = a.artifacts/"road3-v6"/name
            report, _ = comparison.load(folder, targets, truth)
            cmd = json.loads((folder/"car_001/result.json").read_text())["command"]
            opts = argparse.Namespace(root=a.root, artifacts=a.artifacts, mode=mode, out=folder,
                                      binary=Path(cmd[0]), tracker=Path(cmd[1]), delay=delay,
                                      check_only=True)
            expected, manifest, labels = vehicle_replay.prepare(opts)
            if mode == "output" and opts.binary != folder.parent/"publish/road3_host_replay":
                raise ValueError("expected the post-visual tracking correction binary")
            identity = report["identity"]
            if (identity != dict(expected, graph=manifest["artifact"]["sha256"], manifest=MANIFEST)
                    or digest(folder/"host-manifest.json") != MANIFEST):
                raise ValueError("unexpected model, controller or replay identity: "+name)
            if baseline:
                comparison.paired(baseline, report)
            else:
                baseline = report
            provenance[name] = dict(identity=identity, decisions=report["decision_sha256"], csv={})
            data[name] = {}
            for number in sorted({case[0] for case in CASES}):
                target = f"car_{number:03}"
                path = folder/target
                result = json.loads((path/"result.json").read_text())
                frames = path/"frames.csv"
                seed = replay.initial_box(targets[target][0]["truth"], None)
                args = [opts.binary, opts.tracker, opts.controller, opts.onnx, folder/"host-manifest.json",
                        labels, a.root/"1.mp4", *seed, delay, frames, "--camera-off"]
                if (digest(path/"result.json") != report["results_sha256"][target]
                        or result["command"] != list(map(str, args))
                        or digest(frames) != result["files"]["frames.csv"]):
                    raise ValueError("changed frame log")
                provenance[name]["csv"][target] = result["files"]["frames.csv"]
                with frames.open() as stream:
                    data[name][target] = list(csv.DictReader(stream))
    return data, provenance


def observation(row, ref):
    score = ev.score_frame(comparison.convert(row), ref)
    track, display = [replay.corners([float(row[prefix+"_"+key])
                                      for key in ("x", "y", "width", "height")])
                      for prefix in ("tracking", "display")]
    if int(row["frame_id"]) != ref["frame"] or min(area(track), area(display)) <= 0:
        raise ValueError("invalid replay geometry")
    out = {k: score[k] for k in ("phase", "accepted", "observed", "reacquired", "control", "source")}
    out.update(track=track, display=display, guard=row["motion_gate_reason"])
    if ref["frame"] and ref["truth"]:
        out.update(iou=score["iou"], ratio=area(track)/area(ref["truth"]), error=score["center_px"])
    elif "partial_center_px" in score:
        out.update(error=score["partial_center_px"])
    return out


def cases(data, targets):
    for number, start, end, keys, delay, title in CASES:
        name = f"car_{number:03}"
        frames, points = [], []
        for ref in targets[name][start:end+1]:
            i = ref["frame"]
            runs = {key: observation(rows[name][i], ref) for key, rows in data.items()}
            gt = ref["truth"] if ref["state"] == "visible" else None
            center = ref["partial_center"] if ref["state"] == "partial_occlusion" else None
            frames.append(dict(i=i, state=ref["state"], gt=gt, center=center, runs=runs))
            if center:
                points.append(center)
            for box in [gt] + [r[k] for r in runs.values() for k in ("track", "display")]:
                if box:
                    points.extend((box[:2], box[2:]))
        # Fixed viewport prevents artificial motion when the tracker switches state.
        def origin(axis, span, bound):
            values = [p[axis] for p in points]
            if max(values)-min(values) > span:
                raise ValueError("case exceeds crop")
            return max(0, min(bound-span, round((min(values)+max(values)-span)/2)))
        w, h = (320, 200) if number == 3 else (256, 160)
        crop = [origin(0, w, 1920), origin(1, h, 1080), w, h]
        yield dict(name=name, title=title, frames=frames, crop=crop, keys=sorted(keys),
                   delay=delay, entry=keys[0]-start)


def add_images(video, clips):
    requests = defaultdict(list)
    for clip in clips:
        for frame in clip["frames"]:
            requests[frame["i"]].append((frame, clip["crop"]))
    cap = cv2.VideoCapture(str(video))
    try:
        if cap.get(cv2.CAP_PROP_FPS) != 30:
            raise ValueError("unexpected video clock")
        for i in range(max(requests)+1):
            ok, bgr = cap.read()
            if not ok or bgr.shape != (1080, 1920, 3):
                raise ValueError("missing source frame")
            for frame, (x, y, w, h) in requests[i]:
                ok, png = cv2.imencode(".png", bgr[y:y+h, x:x+w])
                if not ok:
                    raise ValueError("PNG encoding failed")
                frame["png"] = base64.b64encode(png).decode("ascii")
    finally:
        cap.release()


def main(a):
    a.artifacts = a.artifacts.resolve()
    a.root = (a.root or a.artifacts.parents[1]/"data/occ_video_1").resolve()
    vehicle = a.artifacts/"vehicle-v1"
    targets = ev.truth(a.root, vehicle)
    truth = json.loads((vehicle/"identity.json").read_text())["targets"]
    data, sources = load_runs(a, targets, truth)
    clips = list(cases(data, targets))
    add_images(a.root/"1.mp4", clips)
    info = dict(video=ev.VIDEO, labels=ev.LABELS, trace=digest(vehicle/"trace.jsonl"),
                vehicle=ev.CARS, runs=sources)
    payload = json.dumps(dict(clips=clips, runs=RUNS, match=ev.MATCH, info=info),
                         ensure_ascii=False, allow_nan=False, separators=(",", ":")).replace("<", "\\u003c")
    page = HTML.replace("__DATA__", payload).encode()
    if a.check_only:
        if a.out.read_bytes() != page:
            raise ValueError("viewer differs from verified input")
    else:
        with a.out.open("xb") as stream:
            stream.write(page)
    print(len(clips), "cases,", sum(len(c["frames"]) for c in clips), "crops,", digest(a.out))


HTML = """<!doctype html>
<html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; style-src 'unsafe-inline'; script-src 'unsafe-inline'">
<title>车辆跟踪 · 逐帧对照</title>
<style>
*{box-sizing:border-box}
body{margin:0 auto;padding:22px 3%;max-width:1400px;background:#10151c;color:#eef2f7;
 font:15px/1.5 system-ui,sans-serif;font-variant-numeric:tabular-nums}
h1{font-size:23px;margin:0;letter-spacing:.03em}
header,.row,.bar,.split,footer{display:flex;align-items:center;flex-wrap:wrap;gap:10px}
header,.split,footer{justify-content:space-between}
small,footer,details,.muted{color:#afbdca;font-size:13px}
button,select{font:inherit;color:inherit;border:1px solid #3e4a5a;background:#1a2431;padding:6px 12px;border-radius:6px;cursor:pointer}
button:hover,select:hover{background:#303f52}
button.active,#play{color:#09242b;background:#69e1d5;border-color:#69e1d5}
button:disabled{opacity:.42;cursor:default}
header{border-bottom:1px solid #303b48;padding-bottom:13px}
nav{margin:16px 0 12px}
#choose{flex:1;max-width:395px;font-size:17px;font-weight:600}
#keys{display:flex;gap:4px;flex-wrap:wrap}
#keys button{padding:3px 10px}
label,summary,input{cursor:pointer}
button:focus-visible,input:focus-visible,select:focus-visible{outline:2px solid #69e1d5}
input{accent-color:#69e1d5}
.truth{color:#49ffbb}.track{color:#ffcf46}.display{color:#efa4ff}
#panels{display:grid;gap:13px;margin:10px auto 14px}
article{border:1px solid #354354;border-radius:10px;overflow:hidden;background:#1a222d;min-width:0}
article .split{margin:8px 13px;gap:5px}
h2{font-size:17px;margin:0}
.bad{color:#ff9387}.good{color:#68e4c8}
.scene{position:relative;background:black}
img,svg{display:block;width:100%;aspect-ratio:8/5}
img{image-rendering:pixelated}
svg{position:absolute;inset:0;fill:none}
svg>*{vector-effect:non-scaling-stroke;stroke:currentColor;stroke-width:2;filter:drop-shadow(0 1px 1px #111)}
svg .display{stroke-dasharray:6 4}
.metric{border-bottom:1px solid #354354;padding:0 0 9px}
.metric b{font-size:18px}
#seek{width:100%;margin:8px 0}
#stamp{font:600 17px monospace}
#state{font-weight:bold}
.bar{background:#19222c;padding:12px 15px;border-radius:9px}
#bands{display:flex;width:100%;gap:3px}
#bands button{font-size:12px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;padding:1px 0;
 border:0;border-radius:3px;border-bottom:3px solid var(--tone);min-width:8px}
#bands button.here{background:var(--tone);color:#142331}
footer,details{margin-top:12px}
pre{font-size:12px;overflow-wrap:anywhere;white-space:pre-wrap}
@media(min-width:841px) and (max-height:925px){
 body{padding:12px 2%;max-width:clamp(920px,calc((100vh - 432px) * 3.33),1400px)}
 article .split{margin:5px 10px}header{padding-bottom:5px}nav{margin:8px 0}
 .bar{padding:8px 12px;gap:5px}#panels{margin:6px 0 9px}#seek{margin:3px 0}
}
@media(max-width:840px){#panels{grid-template-columns:1fr!important}#choose{max-width:100%;flex:auto}}
</style>
<header><h1>车辆跟踪 · 逐帧对照</h1><small>1.mp4　/　30 fps　/　主机 ONNX 回放　/　固定检测延迟</small></header>
<nav class="split"><div class="row"><select aria-label="案例" id="choose"></select>
<select id="delay" aria-label="检测延迟"><option value="1">延迟 1 帧</option><option value="2">延迟 2 帧</option></select></div>
<div class="row"><small>关键帧</small><div id="keys"></div></div></nav>
<div class="split"><div class="row">
<label class="truth"><input id="gt" type="checkbox" checked>真值框 / 可见中心</label>
<label class="track"><input id="tr" type="checkbox" checked>跟踪输出</label>
<label class="display"><input id="ds" type="checkbox" checked>显示框（虚线）</label>
</div><small id="caption"></small></div>
<noscript>本地浏览器需启用 JavaScript 才能查看逐帧对照。</noscript>
<main id="panels"></main>
<div class="bar"><div class="split" style="width:100%">
<div class="row"><button id="prev" aria-label="上一帧">◀</button><button id="play">播放</button>
<button id="next" aria-label="下一帧">▶</button>
<select id="speed" aria-label="回放速度"><option value="2">2 fps</option><option value="5" selected>5 fps</option><option value="10">10 fps</option><option value="30">30 fps</option></select></div>
<b id="stamp"></b><span id="state"></span></div>
<input id="seek" type="range" aria-label="当前帧">
<div id="bands"></div></div>
<footer><span>← → 逐帧　空格 播放 / 暂停　点击状态段跳到起点</span><span id="range"></span></footer>
<details><summary>读图说明与数据来源</summary>
<p>各列使用同一视频帧的原始像素裁片。绿色为标注，部分遮挡仅显示已标注的可见中心，完全遮挡与出画不绘制真值。黄色取 tracking_bbox，紫色虚线取 display_bbox，可分别隐藏。未接受时，黄色框仅表示本帧输出位置。第 0 帧是模板初始化，排除在打分之外。</p>
<p>面积比为跟踪输出面积除以真值面积。IoU 与面积比仅用于有完整真值的可见帧，未接受时仅供观察位置。尺寸与中心误差以原视频像素计。可见帧需接受、观测有效且 IoU 达到 0.45 才算匹配。接受、观测有效与控制有效分别读取日志，不等同于实际控制行为。</p>
<p>“模板缩放”是有回退的试验组。“输出修正”保留初始化模板尺寸，符合条件时修正跟踪输出，两者均含尺寸融合改动和遮挡保护。时间按原视频帧号换算。仅选取局部片段，不能代替总体评测或设备测试。</p>
<pre id="src"></pre></details>
<script id="payload" type="application/json">__DATA__</script>
<script>
'use strict';
const {clips,runs,info,match}=JSON.parse(document.getElementById('payload').textContent);
const el=id=>document.getElementById(id);
const states={visible:['完全可见','#68dfc1'],partial_occlusion:['部分遮挡','#f7c664'],
 full_occlusion:['完全遮挡','#ff9387'],out_of_view:['出画','#a4b4dd']};
const labels={base:'原版',candidate:'模板缩放 · 试验',output:'输出修正 + 保护'};
const phases={TRACKING:'跟踪',SUSPECTED:'存疑',SEARCHING:'搜索',INVALID:'无效'};
const sources={NONE:'无',OBSERVATION:'观测',MOTION_SEARCH:'运动搜索'};
let clip,index,timer;
const cached=new WeakMap();
function picture(f){
 if(!cached.has(f)){
   const img=new Image();
   img.alt='原始视频局部';
   img.src='data:image/png;base64,'+f.png;
   cached.set(f,img);
 }
 return cached.get(f);
}
clips.forEach((c,k)=>el('choose').add(new Option(c.name+'　'+c.title,k)));
el('src').textContent=JSON.stringify(info,null,2);
const dims=b=>(b[2]-b[0]).toFixed(1)+' × '+(b[3]-b[1]).toFixed(1);
function rect(b,cls){
 const [x,y,r,d]=b;
 return '<rect class="'+cls+'" x="'+x+'" y="'+y+'" width="'+(r-x)+'" height="'+(d-y)+'"/>';
}
function panel(f,id,mode){
 const r=f.runs[id], s=el('gt').checked;
 const hidden=['full_occlusion','out_of_view'].includes(f.state);
 const low=r.accepted&&r.iou!==undefined&&(!r.observed||r.iou<match);
 const status=!f.i?'初始化模板':r.accepted?(hidden?'误接受（按标注）':
   low?'接受 · 未达匹配线':r.reacquired?'重捕接受':'已接受'):'未接受';
 const color=!f.i||(!f.gt&&!hidden)?'muted':low||r.accepted===hidden?'bad':'good';
 const content=(s&&f.gt?rect(f.gt,'truth'):'')
   +(s&&f.center?'<circle class="truth" cx="'+f.center[0]+'" cy="'+f.center[1]+'" r="3"/>':'')
   +(el('tr').checked?rect(r.track,'track'):'')+(el('ds').checked?rect(r.display,'display'):'');
 const metrics=r.iou===undefined?'<small>'+(!f.i?'首帧不评分':hidden?'无实测框':'无完整真值框')+'</small>':
   '<span>IoU <b>'+r.iou.toFixed(3)+'</b></span><span>面积比 <b>'+r.ratio.toFixed(2)+'×</b></span>';
 const error=r.error===undefined?'':'<span>'+(f.center?'距可见中心':'中心差')+' <b>'+r.error.toFixed(1)+'</b> px</span>';

 const logged=!f.i?'第 0 帧 · 建立模板':(phases[r.phase]||'其他')+' · 观测'+(r.observed?'有效':'无效');
 const ctrl=!f.i?'':r.control?'控制有效 · '+sources[r.source]:'控制无效';
 return '<article><div class="split"><h2>'+labels[mode]+'</h2><b class="'+color+'">'+status+'</b></div>'+
   '<div class="scene">'+
   '<svg viewBox="'+clip.crop.join(' ')+'">'+content+'</svg></div>'+
   '<div class="split metric">'+metrics+error+'</div><div class="split">'+
   '<span>'+logged+'</span><span>'+ctrl+'</span></div>'+
   '<div class="split dims"><small class="track">跟踪 '+dims(r.track)+'</small>'+
   '<small class="display">显示 '+dims(r.display)+'</small></div>'+
   '<div class="split"><small>'+id+'</small><small>'+(r.guard==='VEHICLE_EXTENT_RESPONSE_DROP'?'遮挡保护触发':'')+'</small></div></article>';
}
function draw(){
 const f=clip.frames[index], variants=runs[el('delay').value];
 el('seek').value=f.i;
 el('stamp').textContent='第 '+f.i+' 帧　'+(f.i/30).toFixed(3)+' s';
 el('state').textContent='标注 · '+states[f.state][0];
 el('state').style.color=states[f.state][1];
 el('caption').textContent=!f.i?'第 0 帧用于初始化模板':f.gt?
   '真值 '+dims(f.gt)+' px　面积比 > 1 表示偏大':
   f.center?'仅比较可见中心':f.state==='partial_occlusion'?'无可见中心标注，不计误差':'无实测框，不计算 IoU';
 el('panels').style.gridTemplateColumns='repeat('+Object.keys(variants).length+',1fr)';
 el('panels').innerHTML=Object.entries(variants).map(([id,mode])=>panel(f,id,mode)).join('');
 for(const scene of document.querySelectorAll('.scene'))scene.prepend(picture(f).cloneNode());
 for(const b of el('keys').children)b.classList.toggle('active',+b.value===f.i);
 for(const b of el('bands').children)b.classList.toggle('here',+b.value<=f.i&&f.i<=+b.dataset.end);
 el('prev').disabled=!index;
 el('next').disabled=index===clip.frames.length-1;
}
function stop(){clearInterval(timer);timer=null;el('play').textContent='播放'}
function step(delta){stop();index=Math.max(0,Math.min(clip.frames.length-1,index+delta));draw()}
function go(i){step(i-clip.frames[index].i)}
function play(){
 if(timer)return stop();
 if(index===clip.frames.length-1){index=0;draw()}
 el('play').textContent='暂停';
 timer=setInterval(()=>{index++;draw();if(index===clip.frames.length-1)stop()},1000/Number(el('speed').value));
}
function jump(parent,i,text){
 const b=document.createElement('button');b.textContent=text;b.value=i;
 b.setAttribute('aria-label','跳到第 '+i+' 帧');
 b.onclick=()=>go(i);el(parent).append(b);return b;
}
function choose(){
 stop();clip=clips[+el('choose').value];index=clip.entry;
 const frames=clip.frames, a=frames[0].i,b=frames[frames.length-1].i;
 frames.forEach(picture);
 el('seek').min=a;el('seek').max=b;el('delay').value=clip.delay;
 el('range').textContent='帧号从 0 开始　当前片段 '+a+' – '+b;
 el('keys').replaceChildren();el('bands').replaceChildren();
 clip.keys.forEach(i=>jump('keys',i,i));
 for(let k=0;k<frames.length;){
   const start=frames[k++], [label,color]=states[start.state];
   while(k<frames.length&&frames[k].state===start.state)k++;
   const end=frames[k-1].i,b=jump('bands',start.i,label);
   b.style.setProperty('--tone',color);b.style.flex=end-start.i+1;
   b.dataset.end=end;b.title=label+' '+start.i+' – '+end;
 }
 draw();
}
el('choose').onchange=choose;
for(const id of ['delay','gt','tr','ds'])el(id).onchange=draw;
for(const input of document.querySelectorAll('select'))input.addEventListener('change',()=>input.blur());
el('prev').onclick=()=>step(-1);el('next').onclick=()=>step(1);
el('play').onclick=play;el('speed').onchange=()=>{if(timer){stop();play()}};
el('seek').oninput=()=>go(+el('seek').value);
document.onkeydown=e=>{
 if(e.target.tagName==='SELECT'||e.altKey||e.metaKey||e.ctrlKey)return;
 if(e.key==='ArrowRight'||e.key==='ArrowLeft'){e.preventDefault();step(e.key==='ArrowRight'?1:-1)}
 if(e.key===' '&&e.target.type!=='checkbox'){e.preventDefault();if(!e.repeat)play()}
};
choose();
</script></html>
"""


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--root", type=Path, help="default: data/occ_video_1 next to artifacts")
    parser.add_argument("--check-only", action="store_true")
    main(parser.parse_args())
