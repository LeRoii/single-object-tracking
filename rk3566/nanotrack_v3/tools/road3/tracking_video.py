"""Render an audit video from verified offline tracking logs and paired reference crops."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from . import tracking_eval as ev
from .benchmark import keyed
from .io_utils import digest, rows

MODES = ("old", "flat", "v8")
TITLES = ("VisDrone9   /   FP16", "YOLOv8n   /   INT8   原阈值", "YOLOv8n   /   INT8   分阶段")
STATES = dict(visible="完全可见", partial_occlusion="部分遮挡", full_occlusion="完全遮挡",
              out_of_view="出画", unlabeled="无实测框")
TRUTH, OK, PRED, ALERT = "50E9CB", "FFCB46", "B492FF", "FF586C"


def color(rgb):
    return rgb[4:] + rgb[2:4] + rgb[:2]


def stamp(i):
    t = (i*100+15)//30
    return f"0:{t//6000:02}:{t//100%60:02}.{t%100:02}"


def events(i, ref, records):
    def text(x, y, message, rgb="F3F6FA", size=21):
        return (f"Dialogue: 0,{stamp(i)},{stamp(i+1)},Default,,0,0,0,,"
                f"{{\\an7\\pos({x},{y})\\fs{size}\\1c&H{color(rgb)}&}}{message}\n")

    def rectangle(left, box, rgb, thickness):
        x, y = ref["roi"][:2]
        l, t, r, b = [min(415, max(0, round(v-o))) for v, o in zip(box, [x, y, x, y])]
        if l >= r or t >= b:
            return ""
        # The inner counter-clockwise path cuts out the interior.
        d = min(thickness, (r-l)//2, (b-t)//2)
        path = (f"m {l} {t} l {r} {t} {r} {b} {l} {b} {l} {t} "
                f"m {l+d} {t+d} l {l+d} {b-d} {r-d} {b-d} {r-d} {t+d} {l+d} {t+d}")
        return text(left, 112, r"{\p1}"+path+r"{\p0}", rgb)

    state = ref["state"] if ref["truth"] is not None or ref["state"] != "visible" else "unlabeled"
    yield text(24, 12, f'RK3588    /    {ref["target"]}      帧  {ref["frame"]:03d}    ·    {STATES[state]}',
               size=26)
    for j, (label, rgb) in enumerate(zip(("实测真值", "接受观测", "未接受 / 预测", "全遮或出画仍接受"),
                                         (TRUTH, OK, PRED, ALERT))):
        yield text([626, 766, 904, 1066][j], 19, label, rgb, 19)
    for col, row in enumerate(records):
        left = 16+432*col
        yield text(left+6, 65, TITLES[col], "A7C1DF", 23)
        if ref["truth"]:
            yield rectangle(left, ref["truth"], TRUTH, 3)
        accepted = row["accepted"] == "1"
        rgb = ALERT if accepted and state in ("full_occlusion", "out_of_view") else OK if accepted else PRED
        box = ev.vehicle.corners([float(row[k]) for k in ("x", "y", "w", "h")])
        init = row["phase"] == "INIT"
        yield rectangle(left, box, "FFFFFF" if init else rgb, 2)
        phase = dict(TRACKING="跟踪", SUSPECTED="疑似", SEARCHING="搜索", INVALID="无效", INIT="初始化")
        status = phase[row["phase"]]
        if init:
            status += "   检测框" if row["adopted"] == "1" else "   原始框"
        elif ref["truth"]:
            status += f'    IoU  {ev.iou(box, ref["truth"]):.2f}'
        if row["reacquired"] == "1":
            status += "    重捕确认"
        yield text(left+6, 541, status, "FFFFFF" if init else rgb, 22)
        probe = {"none": "", "strong": "    强候选核验", "weak": "    弱候选核验"}[row["tier"]]
        yield text(left+6, 580, "算法控制源    "+row["source"]+probe, "C5D3E5", 18)


def render(a):
    paired = json.loads((a.run/"pairs.json").read_text())
    targets = ev.truth(a.root, a.vehicle)
    streams = []
    for mode in MODES:
        data = a.run/"logs"/(mode+".stdout")
        if digest(data) != paired["inputs"][mode]["stdout_sha256"]:
            raise ValueError("changed replay")
        streams.append(keyed(data.read_text().splitlines(), "ASYNC_FRAME", "id"))
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        # Use the same held reference crop in all columns. No truth enters tracking.
        with (d/"trace.ass").open("w") as ass:
            ass.write("""[Script Info]
ScriptType: v4.00+
PlayResX: 1312
PlayResY: 624
[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Noto Sans CJK SC,22,&H00FFFFFF,&H00FFFFFF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,0,0,0,1
[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
""")
            images = {row["id"]: row for row in rows(a.vehicle/"vehicle.jsonl")}
            for i, ref in enumerate(item for name in ev.vehicle.TARGETS for item in targets[name]):
                src = images[ref["id"]]
                frame = (a.vehicle/src["image"]).resolve()
                if digest(frame) != src["image_sha256"]:
                    raise ValueError("changed visualization input")
                (d/f"{i:04d}.png").symlink_to(frame)
                ass.writelines(events(i, ref, [frames[i+1] for frames in streams]))
        subprocess.run(["ffmpeg", "-v", "error", "-n", "-framerate", "30", "-i", "%04d.png",
                        "-vf", "pad=432:416:0:0:0x101923,split=3[a][b][c];[a][b][c]hstack=inputs=3,"
                               "pad=1312:624:16:112:0x101923,ass=trace.ass",
                        "-c:v", "libx264", "-threads", "4", "-crf", "18", "-preset", "fast",
                        "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(a.out.resolve())],
                       cwd=d, check=True)
    print(digest(a.out))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("root", "vehicle", "run", "out"):
        p.add_argument("--"+key, type=Path, required=True)
    render(p.parse_args())
