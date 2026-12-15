"""Durable, revisioned annotation project and ground-truth export."""
import hashlib
import json
import math
import sqlite3
from contextlib import closing
from dataclasses import dataclass
from pathlib import Path


STATES = {"visible", "partial_occlusion", "full_occlusion", "out_of_view", "ambiguous"}
ESTIMATE_METHODS = {"forward_motion", "bidirectional_interpolation", "scene_constrained", "manual_judgement"}
ESTIMATE_CONFIDENCE = {"high", "medium", "low"}
ESTIMATE_FIELDS = ("estimate_method", "estimate_confidence", "estimate_uncertainty_px",
                   "estimate_scale_uncertainty_ratio", "estimate_basis_frames", "estimate_reviewer_note",
                   "estimate_initial_bbox_xywh", "estimate_generation_version",
                   "estimate_manual_adjusted", "estimate_review_uses_future_frames",
                   "estimate_basis_truth_sha256")
FORWARD_ESTIMATE_VERSION = "forward_truth_linear_v1"


def validate_estimate_details(details, frame_id, frame_count):
    if not isinstance(details, dict):
        raise ValueError("有估计框时须记录估计方法和依据帧")
    method = details.get("estimate_method")
    confidence = details.get("estimate_confidence")
    if method not in ESTIMATE_METHODS or confidence not in ESTIMATE_CONFIDENCE | {None}:
        raise ValueError("估计方法或置信等级无效")
    numeric = {}
    for key in ("estimate_uncertainty_px", "estimate_scale_uncertainty_ratio"):
        value = details.get(key)
        if value is not None:
            try:
                value = float(value)
            except (TypeError, ValueError) as exc:
                raise ValueError(f"{key} 须为数值") from exc
            if not math.isfinite(value) or value <= 0:
                raise ValueError(f"{key} 须为大于 0 的有限数值")
        numeric[key] = value
    basis = details.get("estimate_basis_frames")
    if not isinstance(basis, list) or not basis or any(type(i) is not int or not 0 <= i < frame_count for i in basis):
        raise ValueError("依据帧须为视频内的有效帧号列表")
    if len(set(basis)) != len(basis):
        raise ValueError("依据帧不能重复")
    if method == "forward_motion" and any(i >= frame_id for i in basis):
        raise ValueError("前向运动估计只能使用当前帧之前的依据帧")
    if method == "bidirectional_interpolation" and not (any(i < frame_id for i in basis) and
                                                           any(i > frame_id for i in basis)):
        raise ValueError("双向插值须包含当前帧前后的依据帧")
    note = details.get("estimate_reviewer_note", "")
    if not isinstance(note, str):
        raise ValueError("估计说明须为文本")
    uses_future = details.get("estimate_review_uses_future_frames", False)
    if type(uses_future) is not bool:
        raise ValueError("是否参考后续帧须为布尔值")
    initial = details.get("estimate_initial_bbox_xywh")
    if initial is not None and (not isinstance(initial, (list, tuple)) or len(initial) != 4 or
                                not all(math.isfinite(float(v)) for v in initial) or
                                initial[2] <= 0 or initial[3] <= 0):
        raise ValueError("原始前向预测框无效")
    version = details.get("estimate_generation_version")
    if version is not None and (initial is None or version != FORWARD_ESTIMATE_VERSION or method != "forward_motion"):
        raise ValueError("原始预测框与生成方法不一致")
    source_hash = details.get("estimate_basis_truth_sha256")
    if version is not None and (not isinstance(source_hash, str) or len(source_hash) != 64 or
                                any(char not in "0123456789abcdef" for char in source_hash)):
        raise ValueError("自动外推缺少依据真值哈希")
    adjusted = details.get("estimate_manual_adjusted", False)
    if type(adjusted) is not bool:
        raise ValueError("人工调整标记须为布尔值")
    return {"estimate_method": method, "estimate_confidence": confidence,
            **numeric, "estimate_basis_frames": sorted(basis), "estimate_reviewer_note": note.strip(),
            "estimate_initial_bbox_xywh": list(map(float, initial)) if initial is not None else None,
            "estimate_generation_version": version, "estimate_manual_adjusted": adjusted,
            "estimate_review_uses_future_frames": uses_future,
            "estimate_basis_truth_sha256": source_hash}


@dataclass(frozen=True)
class BatchConfirmPlan:
    episode_id: str
    start_frame: int
    end_frame: int
    candidates: tuple
    preserved: tuple
    target_state: str = "visible"


@dataclass(frozen=True)
class ForwardEstimatePlan:
    episode_id: str
    start_frame: int
    end_frame: int
    basis_frames: tuple
    basis_revisions: tuple
    basis_truth_sha256: str
    proposals: tuple
    preserved: tuple


def video_info(path):
    import cv2

    path = Path(path).resolve()
    h = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            h.update(chunk)
    cap = cv2.VideoCapture(str(path))
    if not cap.isOpened():
        raise ValueError(f"无法打开视频: {path}")
    width = int(cap.get(cv2.CAP_PROP_FRAME_WIDTH))
    height = int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT))
    fps = float(cap.get(cv2.CAP_PROP_FPS))
    count = 0
    while cap.read()[0]:
        count += 1
    cap.release()
    if not count or not width or not height or fps <= 0:
        raise ValueError("视频元数据无效")
    return {"path": str(path), "sha256": h.hexdigest(), "width": width,
            "height": height, "fps": fps, "frame_count": count}


def valid_box(box, width, height):
    if box is None:
        return None
    if len(box) != 4:
        raise ValueError("框必须是 [x,y,width,height]")
    import math
    x, y, w, h = map(float, box)
    if not all(map(math.isfinite, (x, y, w, h))) or w <= 0 or h <= 0:
        raise ValueError("框大小或坐标无效")
    x2, y2 = min(width, x + w), min(height, y + h)
    x, y = max(0, x), max(0, y)
    if x2 <= x or y2 <= y:
        raise ValueError("真值框必须在画面内")
    return [x, y, x2 - x, y2 - y]


class Project:
    @classmethod
    def open_existing(cls, path):
        """Validate a project before opening it with write access."""
        path = Path(path).expanduser().resolve()
        if not path.is_file():
            raise FileNotFoundError(f"项目文件不存在: {path}")
        try:
            with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
                tables = {row[0] for row in db.execute(
                    "SELECT name FROM sqlite_master WHERE type='table'")}
                required = {"video", "episodes", "frames", "events", "history"}
                if not required <= tables:
                    raise ValueError("所选文件不是标注工具的 SQLite 项目")
        except sqlite3.DatabaseError as exc:
            raise ValueError("所选文件不是有效的 SQLite 项目") from exc
        return cls(path)

    def __init__(self, path):
        self.path = Path(path).resolve()
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.db = sqlite3.connect(self.path)
        self.db.row_factory = sqlite3.Row
        self.db.executescript("""
            PRAGMA journal_mode=WAL;
            CREATE TABLE IF NOT EXISTS video (id INTEGER PRIMARY KEY CHECK(id=1), info TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS episodes (
              id TEXT PRIMARY KEY, target_id TEXT NOT NULL, category TEXT NOT NULL,
              target_scope TEXT NOT NULL, init_frame INTEGER NOT NULL, init_box TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS frames (
              episode_id TEXT NOT NULL, frame_id INTEGER NOT NULL, data TEXT NOT NULL,
              revision INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(episode_id,frame_id));
            CREATE TABLE IF NOT EXISTS events (
              id TEXT PRIMARY KEY, episode_id TEXT NOT NULL, data TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS history (
              id INTEGER PRIMARY KEY AUTOINCREMENT, episode_id TEXT NOT NULL,
              frame_id INTEGER NOT NULL, previous TEXT NOT NULL, current TEXT NOT NULL,
              changed_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, undone INTEGER NOT NULL DEFAULT 0);
        """)

    def create_video(self, path):
        info = video_info(path)
        row = self.db.execute("SELECT info FROM video WHERE id=1").fetchone()
        if row and json.loads(row[0])["sha256"] != info["sha256"]:
            raise ValueError("项目已绑定另一视频")
        with self.db:
            self.db.execute("INSERT OR REPLACE INTO video VALUES(1,?)", (json.dumps(info),))
        return info

    def info(self):
        row = self.db.execute("SELECT info FROM video WHERE id=1").fetchone()
        return json.loads(row[0]) if row else None

    def episodes(self):
        return [dict(x) for x in self.db.execute("SELECT * FROM episodes ORDER BY id")]

    def add_episode(self, target_id, init_frame, box, category="unknown", scope="full_object"):
        info = self.info()
        if not info or not 0 <= init_frame < info["frame_count"]:
            raise ValueError("初始化帧无效")
        box = valid_box(box, info["width"], info["height"])
        if scope not in ("full_object", "local_part"):
            raise ValueError("目标范围无效")
        eid = f"{target_id}_{scope}"
        with self.db:
            self.db.execute("INSERT INTO episodes VALUES(?,?,?,?,?,?)",
                            (eid, target_id, category, scope, init_frame, json.dumps(box)))
        self.edit(eid, init_frame, state="visible", box=box)
        return eid

    def frame(self, eid, fid):
        row = self.db.execute("SELECT data,revision FROM frames WHERE episode_id=? AND frame_id=?", (eid, fid)).fetchone()
        return (json.loads(row[0]), row[1]) if row else (self._empty(fid), 0)

    def _empty(self, fid):
        info = self.info()
        return {"frame_id": fid, "timestamp_us": round(fid * 1_000_000 / info["fps"]),
                "target_state": "ambiguous", "target_bbox_xywh": None,
                "visible_bbox_xywh": None, "bbox_valid": False,
                "estimated_bbox_xywh": None, "estimate_available": False,
                "candidate_bbox_xywh": None,
                "review_status": "needs_human_review", "identity_status": "ambiguous"}

    def edit(self, eid, fid, *, state, box=None, estimate=None, estimate_details=None,
             visible_box=None, identity="certain"):
        info = self.info()
        if state not in STATES or not 0 <= fid < info["frame_count"]:
            raise ValueError("状态或帧号无效")
        if state in ("full_occlusion", "out_of_view", "ambiguous") and box is not None:
            raise ValueError("不可观测帧不能保存真值框")
        box = valid_box(box, info["width"], info["height"]) if box else None
        visible_box = valid_box(visible_box, info["width"], info["height"]) if visible_box else None
        if state == "visible" and box is None:
            raise ValueError("可见帧需要目标框")
        if state == "visible":
            visible_box = box
        elif state == "partial_occlusion":
            visible_box = visible_box or box
            box = None
        data, rev = self.frame(eid, fid)
        if estimate is not None:
            if state not in ("full_occlusion", "out_of_view", "ambiguous"):
                raise ValueError("只有不可观测帧可以保存估计框")
            if len(estimate) != 4 or not all(math.isfinite(float(v)) for v in estimate) or estimate[2] <= 0 or estimate[3] <= 0:
                raise ValueError("估计框无效")
            estimate = list(map(float, estimate))
            if isinstance(estimate_details, dict):
                estimate_details = dict(estimate_details)
                initial = (data.get("estimate_proposal_bbox_xywh") or
                           data.get("estimate_initial_bbox_xywh"))
                if initial is not None:
                    estimate_details["estimate_initial_bbox_xywh"] = initial
                    estimate_details["estimate_generation_version"] = (
                        data.get("estimate_proposal_version") or data.get("estimate_generation_version"))
                    estimate_details["estimate_basis_truth_sha256"] = (
                        data.get("estimate_proposal_basis_sha256") or data.get("estimate_basis_truth_sha256"))
                    estimate_details["estimate_method"] = "forward_motion"
                    estimate_details["estimate_basis_frames"] = (
                        data.get("estimate_proposal_basis_frames") or data.get("estimate_basis_frames"))
                    estimate_details["estimate_manual_adjusted"] = any(
                        abs(a - b) > 1e-6 for a, b in zip(estimate, initial))
            estimate_details = validate_estimate_details(estimate_details, fid, info["frame_count"])
        elif estimate_details is not None:
            raise ValueError("没有估计框时不能保存估计说明")
        prev = json.dumps(data, ensure_ascii=False)
        review_status = ("manual_confirmed_partial_visible" if state == "partial_occlusion" and visible_box
                         else "needs_human_review" if state == "partial_occlusion"
                         else "manual_confirmed_visible" if box else "manual_confirmed_no_bbox")
        data.update(target_state=state, target_bbox_xywh=box, visible_bbox_xywh=visible_box,
                    bbox_valid=box is not None, visible_bbox_valid=visible_box is not None,
                    estimated_bbox_xywh=estimate, estimate_available=estimate is not None,
                    **(estimate_details or {key: None for key in ESTIMATE_FIELDS}),
                    estimate_proposal_bbox_xywh=None, estimate_proposal_method=None,
                    estimate_proposal_basis_frames=None, estimate_proposal_version=None,
                    estimate_proposal_basis_sha256=None,
                    annotation_policy_version="1.1",
                    identity_status=identity,
                    review_status=review_status,
                    bbox_source="human_confirmed" if box or visible_box else "not_available")
        self._put(eid, fid, data, rev, prev)

    def delete_estimate(self, eid, fid):
        """Remove only the current frame's estimate and proposal, preserving its state."""
        data, rev = self.frame(eid, fid)
        if (data.get("estimated_bbox_xywh") is None and
                data.get("estimate_proposal_bbox_xywh") is None):
            return False
        previous = json.dumps(data, ensure_ascii=False)
        data["estimated_bbox_xywh"] = None
        data["estimate_available"] = False
        for key in ESTIMATE_FIELDS:
            data[key] = None
        for key in ("estimate_proposal_bbox_xywh", "estimate_proposal_method",
                    "estimate_proposal_basis_frames", "estimate_proposal_version",
                    "estimate_proposal_basis_sha256"):
            data[key] = None
        self._put(eid, fid, data, rev, previous)
        return True

    def candidate(self, eid, fid, box, expected_revision, source="unknown", model_sha256=None):
        data, rev = self.frame(eid, fid)
        if rev != expected_revision or data["review_status"] != "needs_human_review":
            return False
        info = self.info()
        data["candidate_bbox_xywh"] = valid_box(box, info["width"], info["height"])
        data["candidate_source"] = source
        data["candidate_model_sha256"] = model_sha256
        self._put(eid, fid, data, rev, json.dumps(self.frame(eid, fid)[0]))
        return True

    def mark_state_draft(self, eid, fid, state):
        """Record a proposed state without claiming that its box was reviewed."""
        if state not in STATES:
            raise ValueError("目标状态无效")
        data, rev = self.frame(eid, fid)
        if data["review_status"] != "needs_human_review":
            return False
        if data.get("target_bbox_xywh") or data.get("visible_bbox_xywh") or data.get("estimated_bbox_xywh"):
            raise ValueError(f"第 {fid+1} 帧有已存框，请逐帧复核")
        identity = "ambiguous" if state == "ambiguous" else "certain"
        if data["target_state"] == state and data["identity_status"] == identity:
            return False
        previous = json.dumps(data, ensure_ascii=False)
        data["target_state"] = state
        data["identity_status"] = identity
        data["review_status"] = "needs_human_review"
        if state not in ("full_occlusion", "out_of_view", "ambiguous"):
            for key in ("estimate_proposal_bbox_xywh", "estimate_proposal_method",
                        "estimate_proposal_basis_frames", "estimate_proposal_version",
                        "estimate_proposal_basis_sha256"):
                data[key] = None
        self._put(eid, fid, data, rev, previous)
        return True

    def plan_forward_estimates(self, eid, start, end):
        """Extrapolate full-object centers from prior reviewed full-visible truth only."""
        info = self.info()
        if not info or not 0 <= start <= end < info["frame_count"]:
            raise ValueError("前向外推帧范围无效")
        if not any(item["id"] == eid for item in self.episodes()):
            raise ValueError("目标不存在")

        def reliable(fid):
            row, revision = self.frame(eid, fid)
            valid = (row.get("target_state") == "visible" and row.get("bbox_valid") is True and
                     row.get("target_bbox_xywh") is not None and
                     row.get("review_status") == "manual_confirmed_visible" and
                     row.get("annotation_policy_version") == "1.1" and
                     row.get("identity_status") == "certain")
            return (row, revision) if valid else None

        last = next((fid for fid in range(start - 1, -1, -1) if reliable(fid)), None)
        if last is None:
            raise ValueError("起点之前缺少按当前口径确认的完整可见真值框")
        anchors = []
        for fid in range(last, max(-1, last - 5), -1):
            value = reliable(fid)
            if value is None:
                break
            row, revision = value
            anchors.append((fid, revision, row["target_bbox_xywh"]))
        anchors.reverse()
        if len(anchors) < 2:
            raise ValueError("前向外推至少需要连续两帧已确认的完整可见真值框")
        basis_hash = self._truth_basis_hash(eid, [item[0] for item in anchors])
        mean_t = sum(item[0] for item in anchors) / len(anchors)
        denominator = sum((item[0] - mean_t) ** 2 for item in anchors)
        centers = [(box[0] + box[2] / 2, box[1] + box[3] / 2) for _, _, box in anchors]
        mean_x = sum(center[0] for center in centers) / len(centers)
        mean_y = sum(center[1] for center in centers) / len(centers)
        vx = sum((item[0] - mean_t) * center[0] for item, center in zip(anchors, centers)) / denominator
        vy = sum((item[0] - mean_t) * center[1] for item, center in zip(anchors, centers)) / denominator
        anchor_fid, _, anchor_box = anchors[-1]
        anchor_cx, anchor_cy = centers[-1]
        width, height = anchor_box[2:]
        proposals, preserved = [], []
        for fid in range(start, end + 1):
            row, revision = self.frame(eid, fid)
            if row.get("target_state") != "full_occlusion":
                raise ValueError(f"第 {fid+1} 帧尚未标为 full_occlusion；请分段外推")
            if row.get("estimated_bbox_xywh") is not None:
                preserved.append(fid)
                continue
            cx = anchor_cx + vx * (fid - anchor_fid)
            cy = anchor_cy + vy * (fid - anchor_fid)
            if not 0 <= cx < info["width"] or not 0 <= cy < info["height"]:
                raise ValueError(f"第 {fid+1} 帧预测中心已出画；请检查状态或手动估计")
            proposals.append((fid, revision, (cx - width / 2, cy - height / 2, width, height)))
        return ForwardEstimatePlan(eid, start, end, tuple(item[0] for item in anchors),
                                   tuple(item[1] for item in anchors), basis_hash,
                                   tuple(proposals), tuple(preserved))

    def _truth_basis_hash(self, eid, frame_ids):
        data = []
        for fid in frame_ids:
            row, _ = self.frame(eid, fid)
            data.append((fid, row.get("target_state"), row.get("target_bbox_xywh"),
                         row.get("annotation_policy_version"), row.get("identity_status")))
        return hashlib.sha256(json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode()).hexdigest()

    def apply_forward_estimates(self, plan):
        if self.plan_forward_estimates(plan.episode_id, plan.start_frame, plan.end_frame) != plan:
            raise ValueError("真值或区间标注已变化，请重新生成外推")
        with self.db:
            for fid, revision, box in plan.proposals:
                row, current_revision = self.frame(plan.episode_id, fid)
                if revision != current_revision:
                    raise ValueError("区间标注已变化，请重新生成外推")
                previous = json.dumps(row, ensure_ascii=False)
                row.update(estimate_proposal_bbox_xywh=list(box),
                           estimate_proposal_method="forward_motion",
                           estimate_proposal_basis_frames=list(plan.basis_frames),
                           estimate_proposal_version=FORWARD_ESTIMATE_VERSION,
                           estimate_proposal_basis_sha256=plan.basis_truth_sha256)
                current = json.dumps(row, ensure_ascii=False)
                updated = self.db.execute(
                    "UPDATE frames SET data=?,revision=? WHERE episode_id=? AND frame_id=? AND revision=?",
                    (current, revision + 1, plan.episode_id, fid, revision))
                if updated.rowcount != 1:
                    if revision != 0:
                        raise ValueError("区间标注已变化，请重新生成外推")
                    self.db.execute("INSERT INTO frames VALUES(?,?,?,?)",
                                    (plan.episode_id, fid, current, 1))
                self.db.execute("DELETE FROM history WHERE episode_id=? AND frame_id=? AND undone=1",
                                (plan.episode_id, fid))
                self.db.execute("INSERT INTO history(episode_id,frame_id,previous,current) VALUES(?,?,?,?)",
                                (plan.episode_id, fid, previous, current))
        return len(plan.proposals)

    def plan_batch_confirm(self, eid, start, end, target_state="visible"):
        """Prepare a reviewed candidate interval; reject uncertain boundaries."""
        info = self.info()
        if target_state not in ("visible", "partial_occlusion"):
            raise ValueError("批量确认只支持可见或部分遮挡状态")
        if not info or not 0 <= start <= end < info["frame_count"]:
            raise ValueError("批量确认帧范围无效")
        if not any(row["id"] == eid for row in self.episodes()):
            raise ValueError("目标不存在")
        for event in self.events(eid):
            event_start = event.get("start_frame", event.get("onset_frame", event.get("first_unobservable_frame")))
            event_end = event.get("end_frame", event.get("last_unobservable_frame"))
            if event_end is None and event.get("re_emergence_frames"):
                event_end = event["re_emergence_frames"][-1]
            if event_start is not None and event_end is not None and event_start <= end and event_end >= start:
                raise ValueError(f"第 {max(start, event_start)+1} 帧位于 {event.get('type', '事件')} 事件内；请分段确认")

        candidates, preserved = [], []
        previous_box = None
        for fid in range(start, end + 1):
            row, revision = self.frame(eid, fid)
            review = row["review_status"]
            if review.startswith("manual_confirmed"):
                allowed_states = ("visible", "partial_occlusion") if target_state == "partial_occlusion" else ("visible",)
                has_relevant_box = (row["visible_bbox_xywh"] is not None if row["target_state"] == "partial_occlusion"
                                    else row["bbox_valid"])
                if row["target_state"] not in allowed_states or not has_relevant_box:
                    raise ValueError(f"第 {fid+1} 帧已有不可观测真值；请分段确认")
                preserved.append(fid)
                box = (row["visible_bbox_xywh"] if row["target_state"] == "partial_occlusion"
                       else row["target_bbox_xywh"])
            else:
                allowed_states = ("ambiguous", "visible", "partial_occlusion") if target_state == "partial_occlusion" else ("ambiguous", "visible")
                if review != "needs_human_review" or row["target_state"] not in allowed_states:
                    raise ValueError(f"第 {fid+1} 帧状态需单独复核；请分段确认")
                if row.get("estimated_bbox_xywh") is not None or row.get("distractors"):
                    raise ValueError(f"第 {fid+1} 帧含估计框或干扰物；请单独复核")
                box = row.get("candidate_bbox_xywh")
                if box is None:
                    raise ValueError(f"第 {fid+1} 帧缺少候选框；请分段确认")
                try:
                    checked_box = valid_box(box, info["width"], info["height"])
                except (TypeError, ValueError) as exc:
                    raise ValueError(f"第 {fid+1} 帧候选框无效；请单独复核") from exc
                if any(abs(a - b) > 1e-6 for a, b in zip(checked_box, map(float, box))):
                    raise ValueError(f"第 {fid+1} 帧候选框超出画面；请单独复核")
                box = checked_box
                candidates.append((fid, revision, tuple(box)))
            if previous_box is not None:
                px, py, pw, ph = previous_box
                x, y, w, h = box
                distance = math.hypot((x + w / 2) - (px + pw / 2),
                                      (y + h / 2) - (py + ph / 2))
                diagonal = max(math.hypot(pw, ph), math.hypot(w, h))
                if distance > 2 * diagonal or max(w / pw, pw / w, h / ph, ph / h) > 2.5:
                    raise ValueError(f"第 {fid+1} 帧候选框位置或尺寸突变；请单独复核")
            previous_box = box
        return BatchConfirmPlan(eid, start, end, tuple(candidates), tuple(preserved), target_state)

    def apply_batch_confirm(self, plan):
        """Apply a reviewed plan atomically, preserving candidate provenance."""
        if self.plan_batch_confirm(plan.episode_id, plan.start_frame, plan.end_frame, plan.target_state) != plan:
            raise ValueError("区间标注已变化，请重新检查批量确认预览")
        with self.db:
            for fid, revision, box in plan.candidates:
                row, current_revision = self.frame(plan.episode_id, fid)
                if current_revision != revision:
                    raise ValueError("区间标注已变化，请重新检查批量确认预览")
                previous = json.dumps(row, ensure_ascii=False)
                partial = plan.target_state == "partial_occlusion"
                row.update(target_state=plan.target_state,
                           target_bbox_xywh=None if partial else list(box),
                           visible_bbox_xywh=list(box), bbox_valid=not partial,
                           visible_bbox_valid=True,
                           annotation_policy_version="1.1",
                           estimated_bbox_xywh=None, identity_status="certain",
                           review_status=("manual_confirmed_partial_visible" if partial
                                          else "manual_confirmed_visible"),
                           bbox_source="human_confirmed",
                           review_method="batch_after_visual_review")
                current = json.dumps(row, ensure_ascii=False)
                updated = self.db.execute(
                    "UPDATE frames SET data=?,revision=? WHERE episode_id=? AND frame_id=? AND revision=?",
                    (current, revision + 1, plan.episode_id, fid, revision))
                if updated.rowcount != 1:
                    raise ValueError("区间标注已变化，请重新检查批量确认预览")
                self.db.execute("DELETE FROM history WHERE episode_id=? AND frame_id=? AND undone=1",
                                (plan.episode_id, fid))
                self.db.execute("INSERT INTO history(episode_id,frame_id,previous,current) VALUES(?,?,?,?)",
                                (plan.episode_id, fid, previous, current))
        return len(plan.candidates)

    def _put(self, eid, fid, data, rev, prev):
        cur = json.dumps(data, ensure_ascii=False)
        with self.db:
            self.db.execute("INSERT INTO frames VALUES(?,?,?,?) ON CONFLICT(episode_id,frame_id) DO UPDATE SET data=excluded.data,revision=excluded.revision",
                            (eid, fid, cur, rev + 1))
            self.db.execute("DELETE FROM history WHERE episode_id=? AND frame_id=? AND undone=1", (eid, fid))
            self.db.execute("INSERT INTO history(episode_id,frame_id,previous,current) VALUES(?,?,?,?)",
                            (eid, fid, prev, cur))

    def undo(self, eid, fid):
        row = self.db.execute("SELECT id,previous FROM history WHERE episode_id=? AND frame_id=? AND undone=0 ORDER BY id DESC LIMIT 1", (eid, fid)).fetchone()
        if not row:
            return False
        _, rev = self.frame(eid, fid)
        with self.db:
            self.db.execute("UPDATE frames SET data=?,revision=? WHERE episode_id=? AND frame_id=?",
                            (row["previous"], rev + 1, eid, fid))
            self.db.execute("UPDATE history SET undone=1 WHERE id=?", (row["id"],))
        return True

    def redo(self, eid, fid):
        row = self.db.execute("SELECT id,current FROM history WHERE episode_id=? AND frame_id=? AND undone=1 ORDER BY id LIMIT 1", (eid, fid)).fetchone()
        if not row:
            return False
        _, rev = self.frame(eid, fid)
        with self.db:
            self.db.execute("UPDATE frames SET data=?,revision=? WHERE episode_id=? AND frame_id=?",
                            (row["current"], rev + 1, eid, fid))
            self.db.execute("UPDATE history SET undone=0 WHERE id=?", (row["id"],))
        return True

    def import_existing(self, directory):
        """Import a reviewed episode without rewriting its original files."""
        directory = Path(directory)
        meta = json.loads((directory / "annotation_metadata.json").read_text())
        episode = meta.get("episode", {})
        video = meta.get("video", {})
        info = self.info()
        if video.get("sha256") != info["sha256"] or video.get("frame_count") != info["frame_count"]:
            raise ValueError("导入数据与当前视频身份或帧数不符")
        eid = episode.get("episode_id") or episode.get("id") or directory.name
        target_id = episode.get("target_id", eid)
        scope = episode.get("target_scope", "full_object")
        init_frame = episode.get("init_frame", 0)
        rows = [json.loads(line) for line in (directory / "frames.jsonl").read_text().splitlines() if line.strip()]
        if len(rows) != info["frame_count"] or [r.get("frame_id") for r in rows] != list(range(info["frame_count"])):
            raise ValueError("标注帧号不连续或帧数不符")
        init_box = episode.get("init_bbox_xywh") or episode.get("init_box") or rows[init_frame].get("target_bbox_xywh")
        if init_box is None:
            raise ValueError("缺少初始化框")
        with self.db:
            self.db.execute("INSERT INTO episodes VALUES(?,?,?,?,?,?)",
                            (eid, target_id, episode.get("category", "unknown"), scope,
                             init_frame, json.dumps(valid_box(init_box, info["width"], info["height"]))))
            for row in rows:
                box = row.get("target_bbox_xywh")
                if row.get("target_state") in ("full_occlusion", "out_of_view", "ambiguous") and box:
                    raise ValueError("不可观测帧包含真值框")
                row.setdefault("candidate_bbox_xywh", None)
                row.setdefault("estimated_bbox_xywh", None)
                row.setdefault("estimate_available", row["estimated_bbox_xywh"] is not None)
                row.setdefault("review_status", "needs_human_review")
                row.setdefault("identity_status", "ambiguous")
                self.db.execute("INSERT INTO frames VALUES(?,?,?,1)", (eid, row["frame_id"], json.dumps(row, ensure_ascii=False)))
            events_path = directory / "events.json"
            if events_path.exists():
                for event in json.loads(events_path.read_text()).get("events", []):
                    event_id = event.get("event_id")
                    if event_id:
                        self.db.execute("INSERT INTO events VALUES(?,?,?)",
                                        (event_id, eid, json.dumps(event, ensure_ascii=False)))
        return eid

    def add_event(self, eid, event_type, start, end):
        if event_type not in ("full_occlusion", "out_of_view_reentry", "same_class_distractor", "deformation"):
            raise ValueError("事件类型无效")
        if not 0 <= start <= end < self.info()["frame_count"]:
            raise ValueError("事件帧范围无效")
        event_id = f"{eid}_{event_type}_{start}_{end}"
        data = {"event_id": event_id, "episode_id": eid, "type": event_type,
                "start_frame": start, "end_frame": end}
        if event_type in ("full_occlusion", "out_of_view_reentry"):
            count = self.info()["frame_count"]
            previous = next((i for i in range(start - 1, -1, -1)
                             if self.frame(eid, i)[0]["bbox_valid"]), None)
            first_visible = next((i for i in range(end + 1, count)
                                  if self.frame(eid, i)[0]["target_state"] in ("visible", "partial_occlusion")), None)
            visible = next((i for i in range(end + 1, count)
                            if self.frame(eid, i)[0]["bbox_valid"] and
                            self.frame(eid, i)[0]["identity_status"] == "certain"), None)
            stable = next((i for i in range(end + 1, count - 2)
                           if all(self.frame(eid, j)[0]["bbox_valid"] for j in range(i, i + 3))), None)
            identity_certain = visible is not None and self.frame(eid, visible)[0]["identity_status"] == "certain"
            usable = previous is not None and stable is not None and identity_certain
            data.update(last_reliable_pre_event_frame=previous, first_unobservable_frame=start,
                        last_unobservable_frame=end, first_visible_frame=first_visible,
                        first_reliable_reappearance_frame=visible, stable_reappearance_frame=stable,
                        identity_ambiguous_after_reappearance=not identity_certain,
                        valid_for_recovery_evaluation=usable,
                        invalid_reason=None if usable else "缺少已确认的遮挡前框或连续三帧可靠重现")
        with self.db:
            self.db.execute("INSERT OR REPLACE INTO events VALUES(?,?,?)", (event_id, eid, json.dumps(data)))

    def events(self, eid):
        return [json.loads(row[0]) for row in self.db.execute(
            "SELECT data FROM events WHERE episode_id=? ORDER BY id", (eid,))]

    def delete_event(self, eid, event_id):
        with self.db:
            cursor = self.db.execute(
                "DELETE FROM events WHERE episode_id=? AND id=?", (eid, event_id))
        return cursor.rowcount == 1

    def add_distractor(self, eid, fid, distractor_id, box, category="unknown"):
        if not distractor_id.strip():
            raise ValueError("干扰物 ID 不能为空")
        info = self.info()
        if not 0 <= fid < info["frame_count"]:
            raise ValueError("帧号无效")
        data, rev = self.frame(eid, fid)
        previous = json.dumps(data, ensure_ascii=False)
        target = self.db.execute("SELECT category FROM episodes WHERE id=?", (eid,)).fetchone()
        if target is None:
            raise ValueError("目标不存在")
        items = [x for x in data.get("distractors", []) if str(x.get("distractor_id")) != distractor_id]
        items.append({"distractor_id": distractor_id, "category": category,
                      "bbox_xywh": valid_box(box, info["width"], info["height"]),
                      "same_class": category.casefold() == target["category"].casefold()})
        data["distractors"] = items
        self._put(eid, fid, data, rev, previous)

    def export(self, directory, eid):
        out = Path(directory)
        out.mkdir(parents=True, exist_ok=True)
        episode = next(x for x in self.episodes() if x["id"] == eid)
        info = self.info()
        rows = [self.frame(eid, fid)[0] for fid in range(info["frame_count"])]
        unreviewed = sum(row["review_status"] == "needs_human_review" for row in rows)
        incomplete_partial = sum(row["target_state"] == "partial_occlusion" and
                                 row["visible_bbox_xywh"] is None
                                 for row in rows)
        unresolved = sum(row["review_status"] == "needs_human_review" or
                         (row["target_state"] == "partial_occlusion" and
                          row["visible_bbox_xywh"] is None)
                         for row in rows)
        legacy_policy = sum(row.get("annotation_policy_version") != "1.1" for row in rows)
        pending_estimate_proposals = sum(row.get("estimate_proposal_bbox_xywh") is not None for row in rows)
        incomplete_estimate = 0
        stale_estimate_source = 0
        for row in rows:
            if row.get("estimated_bbox_xywh") is not None:
                try:
                    validate_estimate_details(row, row["frame_id"], info["frame_count"])
                except ValueError:
                    incomplete_estimate += 1
                    continue
                if (row.get("estimate_generation_version") == FORWARD_ESTIMATE_VERSION and
                    row.get("estimate_basis_truth_sha256") !=
                        self._truth_basis_hash(eid, row["estimate_basis_frames"])):
                    stale_estimate_source += 1
        events = [json.loads(r[0]) for r in self.db.execute("SELECT data FROM events WHERE episode_id=?", (eid,))]
        has_unobservable = any(self.frame(eid, fid)[0]["target_state"] in ("full_occlusion", "out_of_view")
                               for fid in range(info["frame_count"]))
        covered = set()
        for event in events:
            if event.get("type") in ("full_occlusion", "out_of_view_reentry") and \
               event.get("first_reliable_reappearance_frame") is not None and \
               event.get("stable_reappearance_frame") is not None and \
               event.get("valid_for_recovery_evaluation") is True:
                start, end = event.get("start_frame"), event.get("end_frame")
                if start is not None and end is not None:
                    covered.update(range(start, end + 1))
        event_complete = not has_unobservable or all(
            fid in covered for fid in range(info["frame_count"])
            if self.frame(eid, fid)[0]["target_state"] in ("full_occlusion", "out_of_view"))
        formal = (not unresolved and not legacy_policy and not incomplete_estimate and
                  not stale_estimate_source and not pending_estimate_proposals and event_complete)
        metadata = {"ground_truth_schema_version": "1.2", "video": info,
                    "evaluation_policy_version": "full-visible-iou-reappearance-v2",
                    "occlusion_estimate_scoring": "qualitative_only",
                    "draft": not formal, "formal_evaluation_authorized": formal,
                    "unresolved_review_count": unresolved,
                    "unreviewed_frame_count": unreviewed,
                    "incomplete_partial_bbox_count": incomplete_partial,
                    "incomplete_estimate_count": incomplete_estimate,
                    "stale_estimate_source_count": stale_estimate_source,
                    "pending_estimate_proposal_count": pending_estimate_proposals,
                    "legacy_policy_frame_count": legacy_policy,
                    "episode": {**episode, "init_box": json.loads(episode["init_box"])}}
        (out / "annotation_metadata.json").write_text(json.dumps(metadata, ensure_ascii=False, indent=2) + "\n")
        with (out / "frames.jsonl").open("w") as f:
            for fid in range(info["frame_count"]):
                data, _ = self.frame(eid, fid)
                data["estimate_available"] = data.get("estimated_bbox_xywh") is not None
                data["ground_truth_schema_version"] = "1.2"
                f.write(json.dumps(data, ensure_ascii=False) + "\n")
        (out / "events.json").write_text(json.dumps({"ground_truth_schema_version": "1.2", "events": events}, ensure_ascii=False, indent=2) + "\n")
        with (out / "checksums.sha256").open("w") as f:
            for name in ("annotation_metadata.json", "frames.jsonl", "events.json"):
                f.write(f"{hashlib.sha256((out / name).read_bytes()).hexdigest()}  {name}\n")
        return out
