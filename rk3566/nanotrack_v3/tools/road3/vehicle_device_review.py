#!/usr/bin/env python3
"""Offline vehicle viewer for recorded crops and replay logs from V6 through V8.4."""
import argparse
from base64 import b64encode
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import struct

CLIPS = (
    (2, 208, 236, 213, "高分遮挡"),
    (3, 136, 159, 147, "弱候选与回滚"),
    (3, 205, 246, 217, "高分残片"),
    (4, 232, 248, 241, "出画边界"),
    (6, 207, 230, 214, "重现与模板"),
    (8, 237, 270, 257, "片尾重捕"),
    (10, 145, 193, 168, "遮挡末端"),
)
V8_CLIPS = (
    (2, 208, 236, 226, "运动预测连续性"),
    (3, 136, 159, 146, "弱候选与回滚"),
    (3, 205, 246, 217, "高分残片"),
    (4, 130, 157, 138, "搜索与预测保留"),
    (4, 232, 248, 241, "出画边界"),
    (6, 207, 230, 214, "弱候选首帧修正"),
    (8, 237, 270, 249, "接管转搜索"),
    (10, 145, 193, 168, "遮挡末端"),
)
PROFILE = {
    "6": "2e35228ba84d179771c28318f8fe5fbc3539a1fe961820a9651ab30ca89f3399",
    "7": "865fe11b65f01dd5780d1ff50ad1ba5491acc5e8ba7869f7ae35b6a3d172826d",
    "8": "e9e01ec914696b9c01e8e4fec134ae4c4b0ed8b9852848d136a28af0995ef1d6",
    "81": "f72bbb7af846aa78fa82f247d1aadee5f9ade0a6609af3070408211e3a20e417",
    "82": "8c69e54528dd0a7c236d61a488a2e41b4569219f7d240a3f61b9eef1961a5928",
}
FIT_CLIP = (5, 158, 181, 169, "遮挡前后的框贴合度")
EXPECTED = dict(
    video="eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d",
    tracker="3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261",
    model="37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0",
    labels="77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2",
    manifest="82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254",
    seeds="52fed467a4b9d4bd2a60e6fc285c3b6a255911ed1664fac322c3942f2e4c752b",
    pod="1", host="0", rounds="1", stale_ms="150", camera="off", classes="3")
CAR_SHA = "03dfd2fa385e1b7dc88736aa43c5e2f8d08300b05227abeaf0ebf30683f0dcd4"


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def evaluator():
    # Older reports can be reproduced with only the Python standard library.
    if not __package__:
        import sys
        tools = str(Path(__file__).resolve().parents[1])
        if tools not in sys.path:
            sys.path.insert(0, tools)
    from road3 import vehicle_device_eval
    return vehicle_device_eval


def profile_hash(version):
    if version == "83":
        return evaluator().V83
    if version == "84":
        return evaluator().V84
    return PROFILE[version]


def checked(path, expected):
    data = path.read_bytes()
    if sha(data) != expected:
        raise ValueError(f"SHA-256 mismatch: {path}")
    return data


def fields(line):
    pairs = line.split()[1:]
    obj = dict(s.split("=", 1) for s in pairs)
    if len(obj) != len(pairs):
        raise ValueError("duplicate field")
    return obj


def read_log(path, binary, tag, *, v8=False):
    raw = path.read_bytes()
    headers, ends, frames, diagnostics = [], [], {}, {}
    for line in raw.decode(errors="replace").splitlines():
        if line.startswith("ASYNC_ID "):
            headers.append(fields(line))
        elif line.startswith("ASYNC_END "):
            ends.append(fields(line))
        elif line.startswith(("ASYNC_FRAME ", "VEHICLE_DIAG ")):
            row = fields(line)
            rows = frames if line.startswith("ASYNC_FRAME ") else diagnostics
            i = int(row["id"])
            if i in rows or not 1 <= i <= 2710 or row["target"] != f"car_{(i-1)//271+1:03d}":
                raise ValueError(f"bad frame/target identity in {tag} at {i}")
            if rows is diagnostics and (int(row["frame"]) != (i-1)%271 or (i-1)%271 == 0):
                raise ValueError("bad diagnostic frame")
            rows[i] = row
    header, = headers
    end, = ends
    if (len(frames) != 2710 or len(diagnostics) != 2700 or end["frames"] != "2710" or
            any(header.get(k) != v for k, v in dict(EXPECTED, binary=binary,
                                                    controller=profile_hash(tag[1:])).items())):
        raise ValueError(f"wrong replay or incomplete data: {tag}")
    for i, d in diagnostics.items():
        frame = frames[i]
        if (d["observation_valid"] != frame["observed"] or frame["accepted"] != frame["observed"]
                or (frame["source"] == "NONE") != (frame["control"] == "0")
                or "template_transaction" not in d):
            raise ValueError(f"bad flags or diagnostic version: {tag} {i}")
        if v8:
            if (any(d.get(k) not in ("0", "1") for k in ("coast_retained", "trail_trimmed")) or
                    any("control_"+axis not in d for axis in "xywh") or
                    (d["coast_retained"] == "1" and frame["source"] != "MOTION_SEARCH") or
                    (d["trail_trimmed"] == "1" and frame["reacquired"] != "1")):
                raise ValueError(f"invalid continuity or trim diagnostic: {tag} {i}")
            control = vector(d, ("control_x", "control_y", "control_w", "control_h"))
            if frame["control"] == "1" and min(control[2:]) <= 0:
                raise ValueError(f"invalid control extent: {tag} {i}")
            if tag[1:] in ("81", "82", "83", "84") and (
                    d.get("coast_blended") not in ("0", "1") or
                    (d["coast_blended"] == "1" and
                     (frame["source"] != "MOTION_SEARCH" or frame["phase"] != "SEARCHING"
                      or frame["accepted"] != "0" or d["motion_control_authorized"] != "1"))):
                raise ValueError(f"invalid coast_blended diagnostic: {tag} {i}")
            if tag[1:] in ("82", "83", "84"):
                check_shrink(frame, d, control, tag, i)
            elif d.get("shrink_blended") == "1":
                raise ValueError(f"unexpected shrink_blended flag before V8.2: {tag} {i}")
            if tag[1:] == "84" or "tight_output" in d:
                tight = tag[1:] == "84"
                vd = evaluator()
                list(vd.transitions(d, frame, True, tight=tight))
                vd.interface_rect(d, frame, 1920, 1080, tight=tight)
    return (frames, diagnostics), sha(raw)


def check_shrink(frame, d, control, tag, i):
    if any(d.get(k) not in ("0", "1") for k in ("shrink_supported", "shrink_blended")):
        raise ValueError(f"missing or invalid shrink diagnostic: {tag} {i}")
    if d["motion_gate_reason"] == "VEHICLE_SHRINK_PROBE" and (
            d["shrink_supported"] != "1" or frame["accepted"] != "0" or
            d["template_action"] != "NONE"):
        raise ValueError(f"invalid shrink probe: {tag} {i}")
    # A public tracking offset can decay after the last supported probe.
    # The independent motion prediction must still drive control.
    shifted = d["shrink_blended"] == "1"
    if d["state_change_reason"] != "VEHICLE_PREDICTION_TAKEOVER":
        if shifted:
            raise ValueError(f"shrink_blended outside prediction takeover: {tag} {i}")
        return
    prediction = vector(d, ("prediction_x", "prediction_y", "prediction_w", "prediction_h"))
    if (frame["source"] != "MOTION_SEARCH" or frame["phase"] != "SEARCHING" or
            frame["accepted"] != "0" or frame["reacquired"] != "0" or
            d["motion_control_authorized"] != "1" or d["observation_present"] != "0" or
            d["coast_blended"] != "0" or control != prediction or
            (not shifted and vector(frame, "xywh") != prediction)):
        raise ValueError(f"invalid shrink_blended takeover or control: {tag} {i}")


def vector(row, keys):
    values = [float(row[k]) for k in keys]
    if not all(map(math.isfinite, values)):
        raise ValueError("nonfinite geometry")
    return values


def observation(log, i, *, v8=False):
    frame, d = log[0][i], log[1][i]
    result = dict(
        box=vector(frame, ("x", "y", "w", "h")),
        pred=vector(d, ("prediction_x", "prediction_y", "prediction_w", "prediction_h")),
        accepted=frame["accepted"] == "1", reacquired=frame["reacquired"] == "1",
        source=frame["source"], phase=frame["phase"], tier=frame["tier"], hyp=frame["hypothesis"],
        present=d["observation_present"] == "1", authorized=d["motion_control_authorized"] == "1",
        gate=d["motion_gate_reason"], change=d["state_change_reason"], recovery=d["recovery_reason"],
        transition=d["template_transition_reason"], action=d["template_action"],
        status=d["template_transition_result"], slot=d.get("template_transaction"),
        head=d["selected_template"], reused=d["safe_reused_recent"] == "1",
        score=d.get("recent_score"), margin=d.get("recent_peak_margin"),
        width=d.get("recent_width"), height=d.get("recent_height"))
    if v8:
        result.update(control=vector(d, ("control_x", "control_y", "control_w", "control_h"))
                      if frame["control"] == "1" else None,
                      retained=d["coast_retained"] == "1", trimmed=d["trail_trimmed"] == "1")
        if "coast_blended" in d:
            result["coast_blended"] = d["coast_blended"] == "1"
        if "shrink_blended" in d:
            result.update(shrink_blended=d["shrink_blended"] == "1",
                          shrink_supported=d["shrink_supported"] == "1")
        if "tight_output" in d:
            result.update(tight_output=d["tight_output"] == "1", shrink_fit=d["shrink_fit"] == "1",
                          rect0_eased=d["rect0_eased"] == "1",
                          host_available=d["host_available"] == "1",
                          rect0=vector(d, ("rect0_x", "rect0_y", "rect0_w", "rect0_h")))
            if "display_x" in d:
                result["display"] = vector(d, ("display_x", "display_y", "display_w", "display_h"))
    return result


def verified_logs(run, left, right, v81_run, v82_run=None, v83_run=None, v84_run=None):
    """Bind each report to its own executable, profile and replay logs."""
    logs, hashes = {}, {"vehicle-v1/identity.json": CAR_SHA}
    roots = {"81": v81_run, "82": v82_run, "83": v83_run, "84": v84_run}
    split = right in (81, 82, 83, 84)
    environments = set()
    for tag in (f"a{left}", f"a{right}", f"b{right}", f"b{left}"):
        version = tag[1:]
        root = roots.get(version, run)
        prefix = f"v{version}/" if split else ""
        track = prefix + "payload/track"
        if track not in hashes:
            hashes[track] = sha((root/"payload/track").read_bytes())
            if split:
                config = f"payload/v{version}.conf"
                hashes[prefix+config] = profile_hash(version)
                checked(root/config, hashes[prefix+config])
        key = "logs/"+tag+".stdout"
        logs[tag], hashes[prefix+key] = read_log(root/key, hashes[track], tag, v8=left != 6)
        report_bytes = (root/(tag+".json")).read_bytes()
        report = json.loads(report_bytes)
        if (report["stdout_sha256"] != hashes[prefix+key] or report["profile"] != "v"+version
                or report["vehicle_identity_sha256"] != CAR_SHA
                or report["stderr_sha256"] != sha((root/"logs"/(tag+".stderr")).read_bytes())):
            raise ValueError(f"mismatched report for {tag}")
        if split:
            expected = dict(EXPECTED, binary=hashes[track], controller=profile_hash(version))
            if any(report["identity"].get(k) != v for k, v in expected.items()):
                raise ValueError(f"mismatched report identity for {tag}")
            hashes[prefix+tag+".json"] = sha(report_bytes)
            hashes[prefix+"logs/"+tag+".stderr"] = report["stderr_sha256"]
            if right == 84:
                environments.add((hashes[track], report["runtime"], report["driver"], report["identity"]["opencv"]))
    if len(environments) > 1:
        raise ValueError("different binaries or environments in V8.4 paired replay")
    return logs, hashes


def comparison(v8, v81_run, v82_run, v83_run, v84_run=None):
    if v84_run:
        if v8 or v81_run or v82_run or not v83_run or v83_run.resolve() != v84_run.resolve():
            raise ValueError("--v84-run requires --v83-run from the same paired run")
        return 83, 84
    if v83_run:
        if not v82_run:
            raise ValueError("--v83-run requires the archived --v82-run")
        if v82_run.resolve() == v83_run.resolve():
            raise ValueError("the V8.2 archive and V8.3 run must be separate directories")
        return 82, 83
    if v82_run and not (v81_run and v8):
        raise ValueError("--v82-run requires --v8 and --v81-run")
    if v81_run and not v8:
        raise ValueError("--v81-run requires --v8")
    if v82_run:
        return 81, 82
    if v81_run:
        return 7, 81
    return (7, 8) if v8 else (6, 7)


def generate(run, *, v8=False, v81_run=None, v82_run=None, v83_run=None, v84_run=None):
    """Use reports previously verified by vehicle_device_eval for the same logs."""
    left, right = comparison(v8, v81_run, v82_run, v83_run, v84_run)
    v8 = left != 6
    src = run.parent/"vehicle-v1"
    manifest = json.loads(checked(src/"identity.json", CAR_SHA))
    if manifest["video"] != EXPECTED["video"]:
        raise ValueError("wrong video")
    items = {}
    for file, key in (("vehicle", "input_sha256"), ("trace", "trace_sha256")):
        data = checked(src/(file+".jsonl"), manifest[key])
        items[file] = {r["id"]: r for r in map(json.loads, data.splitlines())}
    logs, hashes = verified_logs(run, left, right, v81_run, v82_run, v83_run, v84_run)
    clips = []
    counts = Counter()
    pictures = {}
    windows = V8_CLIPS if v8 else CLIPS
    if right == 84:
        windows = sorted((*windows, FIT_CLIP))
    for number, first, last, entry, title in windows:
        name = f"car_{number:03d}"
        frames = []
        for f in range(first, last+1):
            key = f"{name}_{f:03d}"
            r, image = items["trace"][key], items["vehicle"][key]
            if (r["target"] != name or r["frame"] != f or r["roi"][2:] != [416,416]
                    or image["image"] != "images/"+key+".png"
                    or (r["truth"] is not None) != (r["state"] == "visible")
                    or (r["partial_center"] is not None and r["state"] != "partial_occlusion")):
                raise ValueError(f"mismatched truth/crop {key}")
            binary = checked(src/image["image"], image["image_sha256"])
            if binary[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">II", binary[16:24]) != (416,416):
                raise ValueError("invalid PNG")
            pictures[key] = b64encode(binary).decode("ascii")
            counts[r["state"]] += 1
            frames.append(dict(id=key, f=f, origin=r["roi"][:2], truth=r["truth"], state=r["state"],
                               partial=r["partial_center"],
                               runs={tag: observation(log, (number-1)*271+f+1, v8=v8)
                                     for tag, log in logs.items()}))
        clips.append(dict(name=name, entry=entry, title=title, frames=frames))
    payload = dict(clips=clips, hashes=hashes, pictures=pictures)
    data = json.dumps(payload, separators=(",", ":"), ensure_ascii=False, allow_nan=False).replace("<", "\\u003c")
    doc = render_page(v8, left, right).replace("@@DATA@@", data).encode("utf-8")
    print("recheck", len(pictures), dict(counts), len(doc), sha(doc))
    return doc


def render_page(v8, left, right):
    """Keep all earlier pages reproducible byte for byte."""
    versions = {81: "8.1", 82: "8.2", 83: "8.3", 84: "8.4"}
    split = right in versions
    baseline, candidate = (versions.get(v, str(v)) for v in (left, right))
    index = f"[{left},{right}][n]" if split else f"({left}+n)"
    tokens = {
        "LEFT": str(left), "RIGHT": str(right),
        "BASELINE": baseline, "CANDIDATE": candidate,
        "VERSION": '(v===81?"8.1":v)' if split else "v",
        "LOAD": "", "LOAD_NOTE": "",
        "INDEX": index,
        "ROUNDS": f"A 轮先 V{left} 后 V{right}，B 轮先 V{right} 后 V{left}。",
        "TITLE": f"V{baseline} / V{candidate} · ",
        "REASONS": "",
        "CONTROL": '<label><input id="showcontrol" type="checkbox">'
                   '<span style="color:#ff94af"><i style="border-style:dashed"></i>控制框</span></label>',
        "INFO": "控制框仅在算法授权时显示。保留运动轨迹指跟踪框继续沿用运动搜索结果。"
                "弱档裁剪指首次重捕时收短运动方向上的拖尾。两者均按逐帧记录显示。",
        "SHORTCUTS": "A / B 切换轮次，",
        "PLOT": 'if($("showcontrol").checked&&r.control)svg+=boxSvg(r.control,f.origin,"#ff94af","2 4",3);',
        "MARKS": ',r.retained?"保留运动轨迹":"",r.trimmed?"弱档裁剪":""',
        "JUMPS": ('if(rr.some(x=>x.trimmed))label="弱档裁剪";'
                  'else if(prev&&rr.some((x,n)=>x.retained&&!prev.runs[$("round").value+'
                  + index + '].retained))label="保留运动轨迹";'),
        "TOGGLE": ',"showcontrol"',
        "KEYS": ('if(!e.altKey&&!e.ctrlKey&&!e.metaKey&&!e.target.matches("input")&&'
                 '(e.code==="KeyA"||e.code==="KeyB")){e.preventDefault();'
                 '$("round").value=e.code==="KeyA"?"a":"b";$("round").onchange();return;}\n '),
    }
    if right == 81:
        tokens["ROUNDS"] = ("V7 与 V8.1 使用各自的程序分批回放。V8.1 的 B 轮为设备重启后的补测，"
                            "当时 viewlink 同时运行，不能直接比较耗时。")
    elif right == 82:
        tokens["VERSION"] = '(v===81?"8.1":"8.2")'
        tokens["ROUNDS"] = ("V8.1 与 V8.2 使用各自的程序分批回放。V8.1 的 A 轮暂停了 viewlink，"
                            "B 轮为设备重启后的补测。V8.2 两轮均保持 viewlink 运行。"
                            "只有 B 轮的服务运行状态相同，A 轮耗时不可直接比较。")
        tokens["LOAD_NOTE"] = '<span id="roundLoad" class="muted"></span>'
        tokens["LOAD"] = ('$("roundLoad").textContent=$("round").value==="a"'
                          '?"A 轮 · viewlink 在 V8.1 暂停，在 V8.2 运行"'
                          ':"B 轮 · 两版均运行 viewlink";')
    elif right == 83:
        tokens["VERSION"] = '(v===82?"8.2":"8.3")'
        tokens["ROUNDS"] = ("V8.2 与 V8.3 分批回放，两轮均有 viewlink 同时运行。"
                            "左列始终使用 V8.2 存档。使用 V8.3 程序额外复跑的 V8.2 A 轮另行记录。"
                            "本页只对照跟踪结果，不比较时延。")
        tokens["LOAD_NOTE"] = '<span id="roundLoad" class="muted"></span>'
        tokens["LOAD"] = ('$("roundLoad").textContent=$("round").value.toUpperCase()+'
                          '" 轮 · V8.2 存档 · 两版均运行 viewlink";')
    elif right == 84:
        tokens["VERSION"] = '(v===83?"8.3":"8.4")'
        tokens["ROUNDS"] = "同一程序分别回放 V8.3 和 V8.4。两轮均按帧号对齐，异步时序可能不同。"
        for key in ("INFO", "MARKS", "JUMPS"):
            tokens[key] = tokens[key].replace("弱档裁剪", "重捕裁剪")
        tokens["INFO"] += "接口框为限幅前的 A8 rect[0]，即使上层未采纳仍可显示。"
        tokens["CONTROL"] += ('<label><input id="showrect0" type="checkbox">'
                              '<span style="color:#fff"><i style="border-style:dashed"></i>接口框</span></label>')
        tokens["CONTROL"] += ('<label><input id="showdisplay" type="checkbox">'
                              '<span style="color:#52f6f2"><i style="border-style:dashed"></i>显示框</span></label>')
        tokens["TOGGLE"] += ',"showrect0","showdisplay"'
        tokens["PLOT"] += 'if($("showdisplay").checked&&r.display)svg+=boxSvg(r.display,f.origin,"#52f6f2","7 5",2);'
        tokens["PLOT"] += 'if($("showrect0").checked&&r.rect0)svg+=boxSvg(r.rect0,f.origin,"#fff","7 5",2);'
        tokens["MARKS"] += (',r.tight_output?"跟踪框贴合":"",r.shrink_fit?"接管尺寸修正":"",'
                            'r.rect0_eased?"接口框平滑":"",r.host_available?"接口可用":"接口不可用"')
        tokens["JUMPS"] += ('if(rr.some((x,n)=>x.tight_output&&'
                            '(!prev||!prev.runs[$("round").value+' + index +
                            '].tight_output)))label=[label,"跟踪框贴合"].filter(Boolean).join(" · ");')
    if split:
        tokens["REASONS"] = ('VEHICLE_RECOVERY_EXTENT_CONFLICT:"重捕框尺度异常",'
                             'VEHICLE_BORDER_FRAGMENT:"边缘残片保护",')
        tokens["MARKS"] += ',r.coast_blended?"外观渐进修正":""'
        tokens["JUMPS"] += ('if(rr.some((x,n)=>x.coast_blended&&'
                            '(!prev||!prev.runs[$("round").value+' + index +
                            '].coast_blended)))label="外观渐进修正";'
                            'if(rr.some(x=>x.recovery==="VEHICLE_RECOVERY_EXTENT_CONFLICT"))'
                            'label="重捕框尺度异常";')
        versions_text = "两版" if right in (82, 83, 84) else "V8.1 "
        tokens["INFO"] += (versions_text+"的外观渐进修正只平移跟踪框与显示框，控制框仍按运动预测输出。"
                           "修正量可在外观线索消失后逐步衰减，标志不代表重捕成功。")
    if right in (82, 83, 84):
        tokens["REASONS"] += 'VEHICLE_SHRINK_PROBE:"缩小目标局部核验",'
        tokens["MARKS"] += ',r.shrink_blended?"缩小目标位置修正":""'
        tokens["JUMPS"] += ('if(rr.some(x=>x.gate==="VEHICLE_SHRINK_PROBE"))label="缩小目标局部核验";'
                            'if(rr.some((x,n)=>x.shrink_blended&&'
                            '(!prev||!prev.runs[$("round").value+' + index +
                            '].shrink_blended)))label=[label,"位置修正"].filter(Boolean).join(" · ");')
        shrink_text = "两版" if right in (83, 84) else "V8.2 "
        tokens["INFO"] += (shrink_text+"检测到目标缩小后，可在局部继续核验。预测接管期间的位置修正"
                           "只影响跟踪框和显示框，控制框始终与独立运动预测一致。")
    result = PAGE
    for name, value in tokens.items():
        base = name in ("LEFT", "RIGHT", "BASELINE", "CANDIDATE", "VERSION", "INDEX", "ROUNDS")
        result = result.replace("@@"+name+"@@", value if v8 or base else "")
    return result


PAGE = r'''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; script-src 'unsafe-inline'; style-src 'unsafe-inline'; base-uri 'none'">
<title>RK3588 · @@TITLE@@车辆遮挡与重捕对照</title>
<style>
:root{color-scheme:dark;--ink:#eff4fa;--bg:#101720;--card:#16222f;--muted:#9daec3;--line:#304255;--a:#68d4ff;--b:#ffbf6b;--ok:#71efb7;--fail:#ff909b}
*{box-sizing:border-box}body{margin:0;font:14px/1.55 system-ui,"Microsoft Yahei","PingFang SC",sans-serif;font-variant-numeric:tabular-nums;background:var(--bg);color:var(--ink)}
main{max-width:1110px;margin:auto;padding:20px 22px}header,.tools,.row,.tagline,.slider,#jumps{display:flex;align-items:center;gap:9px;flex-wrap:wrap}
header,.row,.tagline{justify-content:space-between}header{margin-bottom:13px}h1,h2,p{margin:0}h1{font-size:23px;font-weight:670;letter-spacing:.03em}h2{font-size:16px}
small,.muted,summary{color:var(--muted)}small,.muted{font-size:12px}summary,select,button,label{cursor:pointer}
strong{font-weight:620}button,select,input{color:inherit;background:#203245;border:1px solid #3b526a;border-radius:7px;padding:6px 10px;font:inherit}
button:hover,select:hover{border-color:#86ceff;background:#2d4259}button:disabled{opacity:.48;cursor:auto}
input{accent-color:#66e0c1}input[type=checkbox]{vertical-align:middle;margin-left:0}input[type=range]{padding:0;background:none;height:18px;margin:2px 0;cursor:pointer}
button:focus-visible,select:focus-visible,input:focus-visible{outline:2px solid #6de0c0;outline-offset:2px}
.toolbar,article,details{border:1px solid var(--line);border-radius:13px;background:var(--card)}
.toolbar{padding:12px 16px}#play{background:#82e9ca;color:#0d2a29;border:1px solid transparent;font-weight:640;min-width:65px}
#frame{width:76px}#truth{font-weight:650}.slider{margin-top:8px;flex-wrap:nowrap}.ribbon{flex:1;display:grid;min-width:70px}
#seek{width:100%}#states{display:flex;gap:1px}#states button{flex:1;min-width:0;padding:0;border:0;border-radius:1px;height:8px}
#states button.active{box-shadow:0 0 0 2px white;z-index:1}#jumps{margin:8px 0 0;gap:5px}
#jumps button{padding:3px 8px;font-size:12px}#jumps button.active{box-shadow:0 0 0 1px #95ffe3 inset;color:var(--ok)}
#round{min-width:76px}.legend{display:flex;gap:15px;flex-wrap:wrap;padding:10px 1px;font-size:13px}.legend span{white-space:nowrap}.legend i{display:inline-block;width:13px;height:10px;border:2px solid currentColor;margin-right:5px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:13px}article{min-width:0;overflow:hidden}.tagline{border-top:3px solid currentColor;padding:9px 14px}.tagline strong{font-size:13px;color:var(--ink)}
.art{display:grid;place-items:center;background:#0b1219}.view{width:min(100%,416px);position:relative;aspect-ratio:1;overflow:hidden}
.view img,.view svg{position:absolute;inset:0;width:100%;height:100%;display:block}.body{padding:10px 14px}
.pill{padding:2px 7px;border-radius:5px;background:#203447;font-size:13px;white-space:nowrap}
.pill.good{background:#153e34;color:var(--ok)}.pill.bad{background:#552837;color:var(--fail)}.pill.warn{background:#47351f;color:var(--b)}
dl{display:grid;grid-template-columns:80px 1fr;gap:4px;margin:9px 0 0}dd,dt{margin:0}dt{color:var(--muted)}dd{overflow-wrap:anywhere}
details{padding:10px 14px;margin-top:12px}details p{margin:5px 0}code,pre{font:12px/1.6 ui-monospace,Consolas,monospace;overflow-wrap:anywhere;white-space:pre-wrap}pre{margin:5px 0 0}
footer{margin-top:12px;line-height:1.7;color:var(--muted);font-size:12px}#notice{font-size:13px;color:var(--b)}
@media(max-width:830px){main{padding:12px}.toolbar{padding:10px}.tools{gap:6px}.grid{gap:8px}.body{padding:9px}.tagline{padding:8px}.tagline h2{font-size:14px}dl{grid-template-columns:68px 1fr;font-size:13px}.legend{gap:9px}h1{font-size:19px}}
@media(max-width:620px){.grid{grid-template-columns:1fr}article{max-width:100%}.view{max-width:416px}.tools input,.tools select,.tools button{padding:6px 8px}.legend label{font-size:12px}}
</style></head>
<body><main>
<header><div><h1>@@TITLE@@车辆遮挡与重捕对照</h1><p class="muted">RK3588 · 真实视频裁片 · 同一目标、同一帧并排查看</p></div>
<div><p id="notice"></p><span id="sample" class="muted"></span></div></header>
<section class="toolbar" aria-label="查看回放">
<div class="tools"><select id="car" aria-label="选择车辆"></select><select id="round" aria-label="选择测试轮次"><option value="a">A 轮</option><option value="b">B 轮</option></select>
<button id="prev" title="上一帧（←）">←</button><label>帧 <input id="frame" type="number" step="1" aria-label="输入原视频帧号"></label><button id="next" title="下一帧（→）">→</button>
<button id="play">播放</button><select id="speed" aria-label="选择回放速度"><option value="2">2 帧/秒</option><option value="5" selected>5 帧/秒</option><option value="10">10 帧/秒</option><option value="30">30 帧/秒</option></select>
<span id="truth"></span>@@LOAD_NOTE@@</div>
<div class="slider"><small id="start"></small><div class="ribbon"><input id="seek" aria-label="定位回放帧" type="range"><div id="states"></div></div><small id="end"></small></div>
<div id="jumps"></div></section>
<div class="legend"><label><input id="showtruth" type="checkbox" checked><span style="color:#6dffb7"><i style="border-style:dashed"></i>真值框 / 部分可见中心</span></label>
<label><input id="showbox" type="checkbox" checked>跟踪输出 <b style="color:var(--a)">V@@BASELINE@@</b> / <b style="color:var(--b)">V@@CANDIDATE@@</b></label>@@CONTROL@@
<label><input id="showpred" type="checkbox"><span style="color:#f1a0ff"><i style="border-style:dotted"></i>独立运动预测</span></label>
<span id="roi" class="muted"></span></div>
<div class="grid" id="views"></div>
<details><summary>本帧诊断原文</summary><div id="debug" class="grid"></div></details>
<details><summary>评分口径与数据来源</summary>
<p>每车首帧为 0。横轴色带表示人工标注，绿色可见、黄色部分遮挡、红色完全遮挡、灰色出画。两列使用同一 416 × 416 原图裁片，来自上个有效真值中心附近。实际检测窗口可能不同。框以原图坐标投影，超出裁片会截断。</p>
<p>实线为跟踪输出，即使未接受也会显示。可见帧同时满足观测有效、已接受和 IoU ≥ 0.45 才计为正确。部分遮挡只标注可见中心，缺少标注时不画点。完全遮挡和出画不计算 IoU，估计位置只作参考。遮挡期间的预测控制不代表已经找回。</p>
<p>控制记录是算法输出标志。视频文件按 30 Hz 离线回放，不含实际伺服响应。@@ROUNDS@@@@INFO@@分数和峰差来自 Recent 跟踪响应。网页只提供选定帧，不替代全程评分。</p><pre id="hashes"></pre></details>
<footer>@@SHORTCUTS@@← / → 切换帧，空格播放或暂停。帧号与回放日志一致。显示刷新速度受浏览器性能影响。</footer>
</main><script id="data" type="application/json">@@DATA@@</script>
<script>
"use strict";
const $=id=>document.getElementById(id), data=JSON.parse($("data").textContent);
$("data").remove();
const truthNames={visible:"完全可见",partial_occlusion:"部分遮挡",full_occlusion:"完全遮挡",out_of_view:"出画"};
const color={visible:"#71e8b4",partial_occlusion:"#ffca69",full_occlusion:"#ff909b",out_of_view:"#9daec3"};
const labels={@@REASONS@@
 OBSERVATION:"观测控制", MOTION_SEARCH:"运动预测控制", NONE:"无", TRACKING:"跟踪", SUSPECTED:"疑似", SEARCHING:"搜索", INVALID:"无效",
 STAGED:"试用", SAFE:"安全", RECENT:"近期", ANCHOR:"锚点", strong:"强候选", weak:"弱候选", none:"未分档",
 STAGE_RECENT:"暂存模板",COMMIT_RECENT:"提交模板",ROLLBACK_RECENT:"回滚模板",APPLIED:"成功",PREPARE_FAILED:"准备失败",TRACKER_REJECTED:"跟踪器拒绝",PENDING:"等待",
 VEHICLE_FRAGMENT_HISTORY:"历史形变保护",VEHICLE_PREDICTION_TAKEOVER:"预测接管",VEHICLE_EXTENT_RESPONSE_DROP:"高度与响应同步下降",
 WEAK_RECOVERY_TEMPLATE_OFFSET:"弱候选模板偏移",RECOVERY_PROBATION_REJECTED:"重捕模板试用被拒",RECOVERY_PREPARE_FAILED:"重捕模板准备失败",RECOVERY_CONFIRMED:"重捕核验通过",
 RECOVERY_STAGED:"重捕模板暂存",RECOVERY_COMMITTED:"重捕模板提交",AWAITING_CONFIRMATION:"等待确认",IDENTITY_CONFLICT:"身份冲突",NO_ELIGIBLE_CANDIDATE:"无合格候选",SEARCH_MIN_AGE:"等待最短搜索时长",
 RESPONSE_AND_INNOVATION_RISK:"响应和运动异常",INNOVATION_RISK_ONLY:"运动偏差",RESPONSE_RISK_ONLY:"响应风险",RESPONSE_DEGRADED:"响应下降",
 FROZEN_NO_ACCEPTED_OBSERVATION:"无有效观测，冻结更新",FROZEN_RESPONSE_DEGRADED:"响应下降，冻结更新",FROZEN_CLEAN_PENDING:"等待解除冻结",FREEZE_PERSISTENT_RESPONSE_AND_INNOVATION:"持续异常，冻结更新",
 SUSPICION_ENTERED:"进入疑似",SUSPICION_CONTINUES:"持续疑似",SUSPICION_ESCALATED:"疑似转搜索",SUSPICION_CLEARED:"疑似解除",
 DETECTOR_SUPPORTED_RECENT:"检测支持近期模板",DETECTOR_SUPPORTED_REANCHOR:"检测支持重新定位",OBSERVATION_CONFIRMED:"确认观测",OBSERVATION_LOST:"失去观测",SEARCH_MODE_CHANGED:"切换搜索模式",
 REACQUIRED:"重捕",REANCHORED:"重新定位",ADJACENT_SHAPE_HOLD:"相邻帧形状待核",DETECTOR_CORROBORATED_HISTORY:"检测核验历史",DETECTOR_CORROBORATED_POSITION:"检测核验位置",SCENE_MATCH_POSITION:"场景匹配",SCENE_TRANSLATION_POSITION:"场景位移"
};
const text=x=>labels[x]||x;
const esc=x=>String(x).replaceAll("&","&amp;").replaceAll("<","&lt;").replaceAll(">","&gt;").replaceAll('"',"&quot;");
let clip,pos=0,timer=null,loaded=null;
function boxSvg(a,origin,c,dash="",s=2){
 const [x,y,w,h]=a;
 if(!(w>0&&h>0))return "";
 const xy=' x="'+(x-origin[0])+'" y="'+(y-origin[1])+'" width="'+w+'" height="'+h+'"';
 return '<g fill="none" stroke-dasharray="'+dash+'"><rect'+xy+' stroke="#102434" stroke-opacity=".85" stroke-width="'+(s+1.4)+'"/><rect'+xy+' stroke="'+c+'" stroke-width="'+s+'"/></g>';
}
function centerSvg(point,origin){
 const [x,y]=[point[0]-origin[0],point[1]-origin[1]];
 return '<g transform="translate('+x+','+y+')" fill="none"><circle r="5" stroke="#102434" stroke-width="3"/><g stroke="#6dffb7" stroke-width="1.75"><circle r="5"/><path d="M0,-10V10M-10,0H10"/></g></g>';
}
function iou(b,t){
 const [x,y,w,h]=b,[l,u,r,d]=t;
 const intersection=Math.max(0,Math.min(x+w,r)-Math.max(x,l))*Math.max(0,Math.min(y+h,d)-Math.max(y,u));
 return intersection/(w*h+(r-l)*(d-u)-intersection);
}
function panel(f,v){
 const r=f.runs[$("round").value+v], shade=v===@@LEFT@@?"#68d4ff":"#ffbf6b";
 let svg="",metric="不计 IoU",status=r.accepted?"已接受":r.present?"观测未接受":"无有效观测",style="";
 if($("showpred").checked)svg+=boxSvg(r.pred,f.origin,"#f1a0ff","2 4",2);
 if($("showbox").checked)svg+=boxSvg(r.box,f.origin,shade);@@PLOT@@
 if(f.truth){
  const overlap=iou(r.box,f.truth);
  metric="IoU "+overlap.toFixed(3);
  if(r.accepted){status=overlap>=.45?"正确观测":"框未达线";style=overlap>=.45?"good":"warn";}
  if($("showtruth").checked){
   const [x,y,a,b]=f.truth;
   svg+=boxSvg([x,y,a-x,b-y],f.origin,"#6dffb7","5 3",1.6);
  }
 }else if(f.state==="partial_occlusion"){
  if(f.partial){
   metric="中心偏差 "+Math.hypot(f.partial[0]-r.box[0]-r.box[2]/2,f.partial[1]-r.box[1]-r.box[3]/2).toFixed(1)+" px";
   if($("showtruth").checked)svg+=centerSvg(f.partial,f.origin);
  }else metric="无可见中心标注";
 }else if(r.accepted){status="误接受";style="bad";}
 const active=r.change==="VEHICLE_PREDICTION_TAKEOVER";
 const reasons=[r.change,r.gate,r.recovery].filter(k=>k!=="NONE"&&k!=="VEHICLE_PREDICTION_TAKEOVER");
 const action=r.action==="NONE"?"本帧无变更":text(r.action)+" · "+text(r.status)+(Number(r.slot)>0?" #"+r.slot:"");
 const score=r.score===undefined||r.score===null?"无响应":Number(r.score).toFixed(6)+" / "+Number(r.margin).toFixed(3);
 $("head"+v).innerHTML='<h2>V'+@@VERSION@@+(v===@@LEFT@@?'　基线':'　候选')+'</h2><span class="pill '+style+'">'+status+'</span><strong>'+metric+'</strong>';
 $("svg"+v).innerHTML=svg;
 const marks=[text(r.phase),r.reacquired?"内部重捕":"",active?"预测接管":""@@MARKS@@].filter(Boolean);
 const rows=[
 ["控制来源",r.source==="NONE"?"无有效控制":text(r.source)],["核验来源",(r.hyp==="DETECTOR"?"检测候选":r.hyp==="MOTION"?"运动区域":"无")+(r.tier!=="none"?" · "+text(r.tier):"")],
 ["选用模板",text(r.head)+(r.reused?" · 安全模板复用近期响应":"")],["模板操作",action],["分数 / 峰差",score],
 ["本帧原因",Array.from(new Set(reasons)).map(text).join(" · ")||"—"]];
 $("body"+v).innerHTML='<div class="row"><strong>'+esc(marks.join(" · "))+'</strong><small>'+r.box[2].toFixed(1)+' × '+r.box[3].toFixed(1)+' px</small></div><dl>'+rows.map(q=>'<dt>'+q[0]+'</dt><dd>'+esc(q[1])+'</dd>').join("")+'</dl>';
 $("dbg"+v).textContent="V"+@@VERSION@@+" · "+f.id+"\n"+JSON.stringify(r,null,2);
}
function stop(){clearInterval(timer);timer=null;$("play").textContent="播放"}
function sync(){
 const f=clip.frames[pos];
 if(loaded!==f.id){
   const uri="data:image/png;base64,"+data.pictures[f.id];
   for(const v of [@@LEFT@@,@@RIGHT@@]){$("img"+v).src=uri;$("img"+v).alt=f.id+" 原图";}
   loaded=f.id;
 }
 $("frame").value=f.f;$("seek").value=f.f;$("truth").textContent=truthNames[f.state];$("truth").style.color=color[f.state];
 $("roi").textContent="裁片左上角 ("+f.origin.join(", ")+")";
 $("prev").disabled=!pos;$("next").disabled=pos===clip.frames.length-1;
 $("states").querySelectorAll("button").forEach((b,i)=>b.classList.toggle("active",i===pos));
 $("jumps").querySelectorAll("button").forEach(b=>b.classList.toggle("active",+b.dataset.i===pos));
 for(const v of [@@LEFT@@,@@RIGHT@@])panel(f,v);
}
function jump(i){stop();pos=Math.max(0,Math.min(clip.frames.length-1,Math.round(i)));sync()}
function choose(){
 stop();clip=data.clips[$("car").selectedIndex];@@LOAD@@
 const first=clip.frames[0].f,last=clip.frames.at(-1).f;
 for(const id of ["seek","frame"]){$(id).min=first;$(id).max=last}
 $("start").textContent=first;$("end").textContent=last;
 $("states").replaceChildren();$("jumps").textContent="关键帧";
 const make=(i,label)=>{const b=document.createElement("button");b.textContent=label;b.dataset.i=i;b.onclick=()=>jump(i);return b};
 clip.frames.forEach((f,i)=>{
   const mark=make(i,"");mark.style.background=color[f.state];mark.title=f.f+" · "+truthNames[f.state];mark.setAttribute("aria-label",mark.title);$("states").append(mark);
   const prev=clip.frames[i-1],rr=[@@LEFT@@,@@RIGHT@@].map(v=>f.runs[$("round").value+v]);
   let label=!prev||prev.state!==f.state?truthNames[f.state]:rr.some(x=>x.reacquired)?"重捕":rr.some(x=>x.action!=="NONE")?"模板":f.f===clip.entry?"关注":"";
   if(!label&&rr.some((x,n)=>x.change==="VEHICLE_PREDICTION_TAKEOVER"&&prev.runs[$("round").value+@@INDEX@@].change!==x.change))label="接管";@@JUMPS@@
   if(label)$("jumps").append(make(i,f.f+" "+label));
 });
}
function start(){
 if(pos===clip.frames.length-1)jump(0);
 $("play").textContent="暂停";
 timer=setInterval(()=>{pos++;sync();if(pos===clip.frames.length-1)stop()},1000/Number($("speed").value));
}
for(const v of [@@LEFT@@,@@RIGHT@@]){
 const card=document.createElement("article");
 card.innerHTML='<div class="tagline" id="head'+v+'" style="color:var(--'+(v===@@LEFT@@?"a":"b")+')"></div><div class="art"><div class="view"><img id="img'+v+'" alt=""><svg id="svg'+v+'" viewBox="0 0 416 416" xmlns="http://www.w3.org/2000/svg" aria-hidden="true"></svg></div></div><div class="body" id="body'+v+'"></div>';
 $("views").append(card);
 const pre=document.createElement("pre");pre.id="dbg"+v;$("debug").append(pre);
}
for(const c of data.clips)$("car").add(new Option(c.name+" · "+c.title,c.name+"_"+c.entry));
$("sample").textContent=data.clips.length+" 段 · "+Object.keys(data.pictures).length+" 帧 · A / B 两轮";
$("notice").textContent="隔离回放 · 未发送控制指令";
$("hashes").textContent="SHA-256\n"+Object.entries(data.hashes).map(([k,h])=>k+"  "+h).join("\n");
$("car").onchange=()=>{choose();jump(clip.entry-clip.frames[0].f)};
$("round").onchange=()=>{choose();sync()};
$("prev").onclick=()=>jump(pos-1);$("next").onclick=()=>jump(pos+1);
$("frame").onchange=()=>jump(+$("frame").value-clip.frames[0].f);
$("frame").onkeydown=e=>{if(e.code==="Enter")e.target.blur()};
$("seek").oninput=e=>jump(+e.target.value-clip.frames[0].f);
$("play").onclick=()=>timer?stop():start();
$("speed").onchange=()=>{if(timer){stop();start()}};
for(const id of ["showtruth","showbox","showpred"@@TOGGLE@@])$(id).onchange=sync;
document.addEventListener("keydown",e=>{
 @@KEYS@@if(e.altKey||e.ctrlKey||e.metaKey||e.target.matches("input,select"))return;
 if(e.code==="ArrowRight"||e.code==="ArrowLeft"){e.preventDefault();jump(pos+(e.code==="ArrowLeft"?-1:1))}
 if(e.code==="Space"&&!e.target.matches("button,summary")){e.preventDefault();$("play").click()}
});
$("car").onchange();
</script></body></html>'''


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--v8", action="store_true", help="Use V8 diagnostics and clips")
    parser.add_argument("--v81-run", type=Path, help="Compare a7/b7 from --run to a81/b81 from this directory, requires --v8")
    parser.add_argument("--v82-run", type=Path, help="Archived a82/b82 for comparison with --v83-run or --v8 --v81-run")
    parser.add_argument("--v83-run", type=Path, help="a83/b83 with --v82-run or paired --v84-run")
    parser.add_argument("--v84-run", type=Path, help="a84/b84 and --v83-run from the same program and directory")
    parser.add_argument("--check-only", action="store_true", help="Compare against existing vehicle-review.html")
    parser.add_argument("--run", type=Path, help="Directory next to vehicle-v1 crops, defaults to --v82-run for V8.3")
    args = parser.parse_args(argv)
    try:
        comparison(args.v8, args.v81_run, args.v82_run, args.v83_run, args.v84_run)
    except ValueError as err:
        parser.error(str(err))
    if not args.run and not args.v83_run:
        parser.error("--run is required")
    raw = generate(args.run or args.v82_run or args.v84_run, v8=args.v8, v81_run=args.v81_run,
                   v82_run=args.v82_run, v83_run=args.v83_run, v84_run=args.v84_run)
    out = (args.v84_run or args.v83_run or args.v82_run or args.v81_run or args.run)/"vehicle-review.html"
    if args.check_only:
        if out.read_bytes() != raw:
            raise ValueError("different vehicle-review.html")
        print("verified")
    else:
        with out.open("xb") as fp:
            fp.write(raw)
        print(out)


if __name__ == "__main__":
    main()
