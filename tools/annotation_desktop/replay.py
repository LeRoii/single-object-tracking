"""Read-only presentation view. All public frame indices here are zero based."""
from pathlib import Path
import json

from functools import partial
from .thumbnails import Thumbnails
from PySide6.QtCore import Qt, QUrl, QRectF
from PySide6.QtGui import QImage, QPainter, QColor, QPen
from PySide6.QtQuick import QQuickImageProvider
from PySide6.QtQuickWidgets import QQuickWidget

STATES = dict(visible="完整可见", partial_occlusion="部分遮挡", full_occlusion="完全遮挡",
              out_of_view="出画", ambiguous="身份不确定")
EVENTS = dict(full_occlusion="完全遮挡", out_of_view_reentry="出画重入",
              same_class_distractor="同类干扰", deformation="目标形变")
COLORS = ["#41ffd6", "#ffcb48", "#82baff", "#ff906c"]


def layers(row):
    observed = None
    if row.get("review_status", "").startswith("manual_confirmed"):
        if row.get("target_state") == "partial_occlusion":
            observed = row.get("visible_bbox_xywh")
        elif row.get("target_state") == "visible":
            observed = row.get("target_bbox_xywh")
    candidate = row.get("candidate_bbox_xywh")
    return [[observed] if observed else [], [candidate] if candidate else [],
            [row["estimated_bbox_xywh"]] if row.get("estimated_bbox_xywh") else [],
            [d["bbox_xywh"] for d in row.get("distractors", []) if d.get("bbox_xywh")]]


def render(frame, groups, width, height, detail=False, mask=15):
    """Crop from the original video. Never derive truth from candidates."""
    h, w = frame.shape[:2]
    boxes = [box for group in groups for box in group]
    src = QRectF(0, 0, w, h)
    if detail and boxes:
        x = min(b[0] for b in boxes)
        y = min(b[1] for b in boxes)
        bw = max(b[0]+b[2] for b in boxes)-x
        bh = max(b[1]+b[3] for b in boxes)-y
        factor = min(width / max(bw*2.2, 1), height / max(bh*1.9, 1))
        cw, ch = min(width/factor, w), min(height/factor, h)
        src = QRectF(max(0, min(w-cw, x+(bw-cw)/2)), max(0, min(h-ch, y+(bh-ch)/2)), cw, ch)
    scale = min(width/src.width(), height/src.height())
    out = QImage(max(1, round(src.width()*scale)), max(1, round(src.height()*scale)), QImage.Format_RGB32)
    raw = QImage(frame.data, w, h, frame.strides[0], QImage.Format_BGR888)
    painter = QPainter(out)
    painter.setRenderHint(QPainter.SmoothPixmapTransform)
    painter.drawImage(QRectF(out.rect()), raw, src)
    for idx in (3, 2, 0, 1):
        if not mask & (1 << idx):
            continue
        for x, y, bw, bh in groups[idx]:
            for color, stroke in (("#80071826", 5), (COLORS[idx], 3)):
                pen = QPen(QColor(color), stroke)
                if idx == 1:
                    pen.setDashPattern([6/stroke, 4/stroke])
                    pen.setCapStyle(Qt.FlatCap)
                painter.setPen(pen)
                painter.drawRect(QRectF((x-src.x())*scale, (y-src.y())*scale, bw*scale, bh*scale))
    painter.end()
    return out


def moments(rows, start, end):
    """One representative per phase, plus verified recovery landmarks if present."""
    points = {}
    def state(i):
        return rows[i].get("target_state","ambiguous")
    first = next((i for i in range(start, end+1) if state(i) in ("full_occlusion","out_of_view")), start)
    last = next((i for i in range(first-1, -1, -1) if state(i) == "visible" and layers(rows[i])[0]), None)
    if last is not None:
        points[last] = "完整可见"
    if first > 0 and state(first-1) == "partial_occlusion":
        points[first-1] = "部分遮挡"
    points[first] = STATES.get(state(first), "事件起点")
    seen = next((i for i in range(first+1, len(rows)) if layers(rows[i])[0]), None)
    if state(first) in ("full_occlusion", "out_of_view") and seen is not None:
        points[seen] = "首次重现"
        valid = lambda i: state(i) == "visible" and rows[i].get("identity_status") == "certain" and layers(rows[i])[0]
        reliable = next((i for i in range(seen,len(rows)) if valid(i)),None)
        stable = next((i for i in range(seen,len(rows)-2) if all(valid(j) for j in range(i,i+3))),None)
        if reliable is not None:
            points[reliable] = "可靠重现"
        if stable is not None:
            points[stable] = "稳定重现" if stable != reliable else "可靠且稳定重现"
    if end > first and state(end) != state(first):
        points.setdefault(end, STATES.get(state(end), "事件终点"))
    return points


class Pictures(QQuickImageProvider):
    def __init__(self):
        super().__init__(QQuickImageProvider.Image)
        self.images = {}

    def requestImage(self, name, size, requested):
        return self.images.get(name.split('/')[0], QImage())


class Replay(QQuickWidget):
    def __init__(self, owner):
        super().__init__(owner)
        self.owner = owner
        self.pictures = Pictures()
        self.engine().addImageProvider("frames", self.pictures)
        self.setResizeMode(QQuickWidget.SizeRootObjectToView)
        self.setSource(QUrl.fromLocalFile(str(Path(__file__).with_name("Replay.qml"))))
        self.ui = self.rootObject()
        if not self.ui:
            raise RuntimeError(str(self.errors()))
        self.ui.command.connect(self.command)
        self.serial = 0
        self.thumbs = Thumbnails(self)

    def begin(self):
        w = self.owner
        eid = w.episode.currentData()
        self.rows = [{} for _ in range(w.info["frame_count"])]
        for fid, data in w.project.db.execute("SELECT frame_id,data FROM frames WHERE episode_id=?", (eid,)):
            if 0 <= fid < len(self.rows):
                self.rows[fid] = json.loads(data)
        self.events = []
        for e in w.project.events(eid):
            start = e.get("start_frame",e.get("onset_frame",e.get("first_unobservable_frame")))
            end = e.get("end_frame",e.get("last_unobservable_frame"))
            if isinstance(start,int) and isinstance(end,int) and 0 <= start <= end < len(self.rows):
                self.events.append((start,end,EVENTS.get(e.get("type"),e.get("type","事件"))))
        self.events.sort()
        if not self.events:
            self.events = [(0,len(self.rows)-1,"完整视频")]
        self.ui.setProperty("eventNames", [f"{name}   {s+1}–{e+1}" for s,e,name in self.events])
        self.ui.setProperty("total",len(self.rows))
        episode = next(e for e in w.project.episodes() if e["id"] == eid)
        self.ui.setProperty("clipName", f'{Path(w.info["path"]).name}   /   目标 {episode["target_id"]}')
        self.ui.setProperty("running",False)
        self.ui.setProperty("looping",False)
        self.select(min(range(len(self.events)),key=lambda j:max(0,self.events[j][0]-w.fid,w.fid-self.events[j][1])))
        self.ui.enterView()

    def finish(self):
        self.thumbs.stop()

    def select(self,index):
        self.finish()
        w = self.owner
        start,end,_ = self.events[index]
        pad = round(2*w.info["fps"])
        self.lo, self.hi = max(0,start-pad), min(len(self.rows)-1,end+pad)
        self.ui.setProperty("eventIndex",index)
        self.ui.setProperty("loopRange",f"{self.lo+1}–{self.hi+1}")
        # Include an adjacent occlusion when reviewing the following interference.
        a,b = start,end
        if index and self.events[index-1][1]+1 == start and self.events[index-1][2] in ("完全遮挡","出画重入"):
            a,b,_ = self.events[index-1]
        points = moments(self.rows,a,b)
        if a != start:
            points.setdefault(start,"同类干扰" if self.events[index][2]=="同类干扰" else "事件起点")
        points.setdefault(end,"事件终点")
        if start <= w.fid <= end:
            points.setdefault(w.fid,"当前选帧")
        self.keys = sorted(points)
        self.labels = points
        self.pictures.images.clear()
        self.ui.setProperty("stills",[])
        self.loaded = []
        jobs = [(fid,partial(render,groups=layers(self.rows[fid]),width=440,height=232,detail=True))
                for fid in self.keys]
        self.thumbs.start(w.info["path"],jobs,self.thumbnails_ready)

    def thumbnails_ready(self, images):
        for i,fid in enumerate(self.keys):
            key = "key"+str(i)
            ok = i < len(images) and images[i] is not None
            if ok:
                self.pictures.images[key] = images[i]
            self.loaded.append(dict(fid=fid,label=self.labels[fid],
                                    source="image://frames/"+key+"/"+str(self.serial) if ok else ""))
        self.ui.setProperty("stills",self.loaded)

    def command(self, name, value):
        w = self.owner
        if not w.reviewing:
            return
        if name == "edit":
            w.switch_mode()
        elif name == "screen":
            w.toggle_screen()
        elif name == "play":
            w.toggle_play()
        elif name == "speed":
            if w.play_timer.isActive():
                w.play_timer.setInterval(self.interval())
        elif name == "layers":
            w.show_frame()
        elif name in ("seek","event"):
            if w.play_timer.isActive():
                w.toggle_play()
            if name=="event":
                self.select(value)
                value = self.lo
            w.seek(value)

    def interval(self):
        return max(1,round(1000/self.owner.info["fps"]/self.ui.property("speed")))

    def display(self, image, fid):
        row = self.rows[fid]
        groups = layers(row)
        self.serial += 1
        mask = self.ui.property("mask")
        self.pictures.images["main"] = render(image,groups,1600,900,False,mask)
        aspect = max(.6,min(3,self.ui.property("detailRatio")))
        self.pictures.images["detail"] = render(image,groups,720,round(720/aspect),True,mask)
        current = " · ".join(name for start,end,name in self.events if start<=fid<=end)
        self.ui.setProperty("heading",current or "目标回放")
        self.ui.setProperty("frame",fid)
        self.ui.setProperty("stateText",STATES.get(row.get("target_state"),"待判定"))
        self.ui.setProperty("clockText",f'{fid/self.owner.info["fps"]:.3f} s')
        self.ui.setProperty("hasLayers",[bool(group) for group in groups])
        self.ui.setProperty("reviewText","待审核" if row.get("review_status","needs_human_review")=="needs_human_review" else "已审核")
        source = row.get("candidate_source")
        self.ui.setProperty("modelText",{"siamabc":"SiamABC","fear":"FEAR","csrt":"CSRT"}.get(source,source or "—"))
        self.ui.setProperty("serial",self.serial)
