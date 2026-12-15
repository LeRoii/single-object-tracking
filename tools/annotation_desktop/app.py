"""Single-user annotation desktop; model predictions remain unconfirmed."""
import json
import hashlib
import math
import os
from collections import OrderedDict
from pathlib import Path
import sys
import weakref

import cv2
import numpy as np
from PySide6.QtCore import Qt, QRect, QRectF, QPoint, QProcess, QSettings, QTimer, Signal
from PySide6.QtGui import QColor, QIcon, QImage, QKeySequence, QPainter, QPen, QPixmap, QShortcut
from PySide6.QtWidgets import (QApplication, QComboBox, QFileDialog, QHBoxLayout,
    QAbstractSpinBox, QCheckBox, QDialog, QDialogButtonBox, QFormLayout,
    QInputDialog, QLabel, QLineEdit, QMainWindow, QMessageBox, QPushButton,
    QScrollArea, QSizePolicy, QSlider, QSpinBox, QSplitter, QTextEdit,
    QToolButton, QVBoxLayout, QWidget)

from PySide6.QtWidgets import QMenu, QStackedWidget, QGraphicsOpacityEffect
from PySide6.QtCore import QPropertyAnimation, QEasingCurve, QVariantAnimation
from .studio import tool, icon, loupe, Filmstrip, StatePicker
from .replay import Replay, STATES as STATE_LABELS
from .store import Project, ESTIMATE_METHODS, validate_estimate_details

ROOT = Path(__file__).resolve().parents[2]
SOURCE_ROOT = ROOT if (ROOT / "repos/fear").exists() else ROOT.parents[1]
FRAME_CACHE_BYTES = 256 * 1024 * 1024
REVERSE_READ_AHEAD = 24


class DistractorDialog(QDialog):
    def __init__(self, fid, previous, category, box, image, parent):
        super().__init__(parent)
        self.setWindowTitle(f"第 {fid + 1} 帧 · 保存干扰物")
        form = QFormLayout(self)
        x, y, w, h = box
        crop = image[max(0, int(y)):math.ceil(y+h), max(0, int(x)):math.ceil(x+w)]
        if crop.size:
            pixels = np.ascontiguousarray(crop)
            preview = QLabel()
            frame = QImage(pixels.data, pixels.shape[1], pixels.shape[0],
                           pixels.strides[0], QImage.Format_BGR888)
            preview.setPixmap(QPixmap.fromImage(frame).scaled(
                200, 140, Qt.KeepAspectRatio, Qt.SmoothTransformation))
            form.addRow("待保存区域", preview)
        self.ids = QComboBox()
        self.ids.setEditable(True)
        self.ids.setCompleter(None)  # Let Return accept the prefilled ID in one press.
        self.ids.setInsertPolicy(QComboBox.NoInsert)
        self.ids.addItems([str(item["distractor_id"]) for item in previous])
        if len(previous) != 1:
            self.ids.setCurrentIndex(-1)
            self.ids.lineEdit().setPlaceholderText("请选择或输入 ID" if previous else "请输入 ID")
        form.addRow("干扰物 ID", self.ids)
        self.category = QLineEdit(category)
        form.addRow("类别", self.category)
        buttons = QDialogButtonBox(QDialogButtonBox.Ok | QDialogButtonBox.Cancel)
        buttons.accepted.connect(self.accept)
        buttons.rejected.connect(self.reject)
        form.addRow(buttons)
        self.ids.setFocus()
        self.ids.lineEdit().selectAll()

    def accept(self):
        if not self.ids.currentText().strip() or not self.category.text().strip():
            QMessageBox.warning(self, "无法保存", "请填写干扰物 ID 和类别")
            return
        super().accept()


class EstimateDialog(QDialog):
    """Collect provenance for one human auxiliary estimate."""

    def __init__(self, frame_id, frame_count, existing=None, parent=None):
        super().__init__(parent)
        existing = existing or {}
        self.frame_id = frame_id
        self.frame_count = frame_count
        self.setWindowTitle(f"第 {frame_id + 1} 帧辅助估计说明")
        self.setMinimumWidth(440)
        layout = QVBoxLayout(self)
        layout.addWidget(QLabel("估计框不是可观测真值；人工无需猜测不确定半径。"))
        form = QFormLayout(); layout.addLayout(form)
        self.method = QComboBox(); self.method.addItems(sorted(ESTIMATE_METHODS))
        generated = existing.get("estimate_proposal_bbox_xywh") or existing.get("estimate_initial_bbox_xywh")
        self.method.setCurrentText("forward_motion" if generated else
                                   existing.get("estimate_method") or "manual_judgement")
        self.method.setEnabled(not generated)
        form.addRow("估计方法", self.method)
        self.basis = QLineEdit()
        self.basis.setPlaceholderText("例如 166, 167；帧号从 1 开始")
        basis = existing.get("estimate_proposal_basis_frames") or existing.get("estimate_basis_frames") or []
        self.basis.setText(", ".join(str(i + 1) for i in basis))
        self.basis.setReadOnly(bool(generated))
        form.addRow("依据帧", self.basis)
        self.uses_future = QCheckBox("人工核对或调整时参考了目标重现后的帧")
        self.uses_future.setChecked(bool(existing.get("estimate_review_uses_future_frames")))
        layout.addWidget(self.uses_future)
        self.note = QTextEdit(); self.note.setPlaceholderText("记录运动假设、场景约束或争议（推荐）")
        self.note.setFixedHeight(65); self.note.setPlainText(existing.get("estimate_reviewer_note") or "")
        form.addRow("补充说明", self.note)
        buttons = QDialogButtonBox(QDialogButtonBox.Ok | QDialogButtonBox.Cancel)
        buttons.accepted.connect(self.validate_and_accept); buttons.rejected.connect(self.reject)
        layout.addWidget(buttons)
        self.details = None
        self.existing = existing

    def validate_and_accept(self):
        try:
            try:
                basis = [int(token) - 1 for token in self.basis.text().replace("，", ",").replace(",", " ").split()]
            except ValueError as exc:
                raise ValueError("依据帧请填写整数帧号，用逗号分隔（从 1 开始）") from exc
            self.details = validate_estimate_details({
                "estimate_method": self.method.currentText(),
                "estimate_confidence": self.existing.get("estimate_confidence"),
                "estimate_uncertainty_px": self.existing.get("estimate_uncertainty_px"),
                "estimate_scale_uncertainty_ratio": self.existing.get("estimate_scale_uncertainty_ratio"),
                "estimate_basis_frames": basis,
                "estimate_reviewer_note": self.note.toPlainText(),
                "estimate_initial_bbox_xywh": (self.existing.get("estimate_proposal_bbox_xywh") or
                                                self.existing.get("estimate_initial_bbox_xywh")),
                "estimate_generation_version": (self.existing.get("estimate_proposal_version") or
                                                self.existing.get("estimate_generation_version")),
                "estimate_basis_truth_sha256": (self.existing.get("estimate_proposal_basis_sha256") or
                                                self.existing.get("estimate_basis_truth_sha256")),
                "estimate_review_uses_future_frames": self.uses_future.isChecked(),
            }, self.frame_id, self.frame_count)
        except ValueError as exc:
            QMessageBox.warning(self, "估计信息无效", str(exc))
            return
        self.accept()


class CollapsibleGroup(QWidget):
    """Compact section used inside the independently scrolling action panel."""

    def __init__(self, title, expanded=False):
        super().__init__()
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(2)
        self.toggle = QToolButton()
        self.toggle.setText(title)
        self.toggle.setCheckable(True)
        self.toggle.setChecked(expanded)
        self.toggle.setToolButtonStyle(Qt.ToolButtonTextBesideIcon)
        self.toggle.setArrowType(Qt.DownArrow if expanded else Qt.RightArrow)
        layout.addWidget(self.toggle)
        self.content = QWidget()
        self.items = QVBoxLayout(self.content)
        self.items.setContentsMargins(8, 0, 4, 5)
        self.items.setSpacing(3)
        layout.addWidget(self.content)
        self.content.setVisible(expanded)
        self.fade = QGraphicsOpacityEffect(self.content)
        self.content.setGraphicsEffect(self.fade)
        self.fade.setOpacity(1.)
        self.animation = QPropertyAnimation(self.fade,b"opacity",self)
        self.animation.setDuration(150)
        self.animation.setStartValue(0.)
        self.animation.setEndValue(1.)
        self.toggle.toggled.connect(self.expand)
        self.toggle.toggled.connect(
            lambda open_: self.toggle.setArrowType(Qt.DownArrow if open_ else Qt.RightArrow))


    def expand(self, opened):
        self.animation.stop()
        self.content.setVisible(opened)
        if opened:
            self.animation.start()


class Canvas(QLabel):
    double_clicked = Signal()
    box_drawn = Signal(list)
    scale_changed = Signal(float)
    MIN_ZOOM = 0.5
    MAX_ZOOM = 32.0
    HANDLE_PX = 7

    def __init__(self):
        super().__init__()
        self.setMinimumSize(480, 270)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)
        self.setFocusPolicy(Qt.StrongFocus)
        self.setAlignment(Qt.AlignCenter)
        self.frame = None
        self.boxes = []
        self.start = None
        self.end = None
        self.scale = 1
        self.zoom = 1.0
        self.offset = QPoint()
        self.pan = QPoint()
        self.pan_start = None
        self.editable_box = None
        self.edit_start = None
        self.edit_origin = None
        self.edit_handle = None
        self.edit_preview = None
        self.base_key = None
        self.base_pixmap = None
        self.reported_scale = None

    def fit_scale(self):
        if self.frame is None:
            return 1.0
        h, w = self.frame.shape[:2]
        return min(self.width() / w, self.height() / h)

    def set_zoom(self, zoom, anchor=None):
        if self.frame is None:
            return
        new_zoom = max(self.MIN_ZOOM, min(self.MAX_ZOOM, zoom))
        if new_zoom == self.zoom:
            return
        anchor = anchor or QPoint(self.width() // 2, self.height() // 2)
        source_x = (anchor.x() - self.offset.x()) / self.scale
        source_y = (anchor.y() - self.offset.y()) / self.scale
        self.zoom = new_zoom
        h, w = self.frame.shape[:2]
        new_scale = self.fit_scale() * self.zoom
        base_x = (self.width() - round(w * new_scale)) // 2
        base_y = (self.height() - round(h * new_scale)) // 2
        self.pan = QPoint(round(anchor.x() - base_x - source_x * new_scale),
                          round(anchor.y() - base_y - source_y * new_scale))
        self.update_image()

    def zoom_by(self, factor, anchor=None):
        self.set_zoom(self.zoom * factor, anchor)

    def fit_view(self):
        self.zoom = 1.0
        self.pan = QPoint()
        self.update_image()

    def actual_pixels(self):
        self.set_zoom(1.0 / self.fit_scale())

    def focus_box(self, box):
        if self.frame is None or box is None:
            return
        x, y, w, h = box
        if w <= 0 or h <= 0:
            return
        desired_scale = min(self.width() / (w * 2), self.height() / (h * 2))
        self.zoom = max(self.MIN_ZOOM, min(self.MAX_ZOOM, desired_scale / self.fit_scale()))
        scale = self.fit_scale() * self.zoom
        image_h, image_w = self.frame.shape[:2]
        base_x = (self.width() - round(image_w * scale)) // 2
        base_y = (self.height() - round(image_h * scale)) // 2
        self.pan = QPoint(round(self.width() / 2 - base_x - (x + w / 2) * scale),
                          round(self.height() / 2 - base_y - (y + h / 2) * scale))
        self.update_image()

    def view_rect_to_box(self, rect):
        if self.frame is None:
            return None
        h, w = self.frame.shape[:2]
        x1 = max(0.0, min(float(w), (rect.x() - self.offset.x()) / self.scale))
        y1 = max(0.0, min(float(h), (rect.y() - self.offset.y()) / self.scale))
        x2 = max(0.0, min(float(w), (rect.x() + rect.width() - self.offset.x()) / self.scale))
        y2 = max(0.0, min(float(h), (rect.y() + rect.height() - self.offset.y()) / self.scale))
        if x2 - x1 < 1 or y2 - y1 < 1:
            return None
        return [round(x1, 2), round(y1, 2), round(x2 - x1, 2), round(y2 - y1, 2)]

    def cancel_drag(self):
        if self.start is None and self.edit_start is None:
            return False
        self.start = self.end = None
        self.edit_start = self.edit_origin = self.edit_handle = self.edit_preview = None
        self.update_image()
        return True

    def set_frame(self, image, boxes, editable_box=None):
        if image is not self.frame:
            self.base_key = None
        self.frame, self.boxes = image, boxes
        self.editable_box = list(editable_box) if editable_box is not None else None
        self.update_image()

    def editable_rect(self):
        if self.editable_box is None:
            return None
        x, y, w, h = self.editable_box
        return QRectF(self.offset.x() + x * self.scale,
                      self.offset.y() + y * self.scale, w * self.scale, h * self.scale)

    def edit_hit(self, point):
        rect = self.editable_rect()
        if rect is None:
            return None
        x, y = point.x(), point.y()
        left, right, top, bottom = rect.left(), rect.right(), rect.top(), rect.bottom()
        radius = min(self.HANDLE_PX, max(3, min(rect.width(), rect.height()) / 5))
        near_left, near_right = abs(x - left) <= radius, abs(x - right) <= radius
        near_top, near_bottom = abs(y - top) <= radius, abs(y - bottom) <= radius
        for hit, active in (("nw", near_left and near_top), ("ne", near_right and near_top),
                            ("se", near_right and near_bottom), ("sw", near_left and near_bottom),
                            ("n", near_top and left <= x <= right),
                            ("e", near_right and top <= y <= bottom),
                            ("s", near_bottom and left <= x <= right),
                            ("w", near_left and top <= y <= bottom)):
            if active:
                return hit
        return "move" if left <= x <= right and top <= y <= bottom else None

    def edited_box(self, point):
        x, y, width, height = self.edit_origin
        dx = (point.x() - self.edit_start.x()) / self.scale
        dy = (point.y() - self.edit_start.y()) / self.scale
        image_h, image_w = self.frame.shape[:2]
        handle = self.edit_handle
        if handle == "move":
            return [round(max(0, min(image_w - width, x + dx)), 2),
                    round(max(0, min(image_h - height, y + dy)), 2), width, height]
        left, top, right, bottom = x, y, x + width, y + height
        if "w" in handle:
            left = max(0, min(right - 1, left + dx))
        if "e" in handle:
            right = min(image_w, max(left + 1, right + dx))
        if "n" in handle:
            top = max(0, min(bottom - 1, top + dy))
        if "s" in handle:
            bottom = min(image_h, max(top + 1, bottom + dy))
        return [round(left, 2), round(top, 2), round(right - left, 2),
                round(bottom - top, 2)]

    def update_edit_cursor(self, point):
        hit = self.edit_hit(point)
        cursor = {"move": Qt.SizeAllCursor, "nw": Qt.SizeFDiagCursor,
                  "se": Qt.SizeFDiagCursor, "ne": Qt.SizeBDiagCursor,
                  "sw": Qt.SizeBDiagCursor, "n": Qt.SizeVerCursor,
                  "s": Qt.SizeVerCursor, "e": Qt.SizeHorCursor,
                  "w": Qt.SizeHorCursor}.get(hit, Qt.CrossCursor)
        self.setCursor(cursor)

    def update_image(self):
        if self.frame is None:
            return
        h, w = self.frame.shape[:2]
        self.scale = self.fit_scale() * self.zoom
        if self.reported_scale != self.scale:
            self.reported_scale = self.scale
            self.scale_changed.emit(self.scale)
        sw, sh = round(w*self.scale), round(h*self.scale)
        self.offset = QPoint((self.width()-sw)//2, (self.height()-sh)//2) + self.pan
        key = (id(self.frame), self.width(), self.height(), sw, sh,
               self.offset.x(), self.offset.y())
        if key != self.base_key:
            self.base_pixmap = QPixmap(self.size())
            self.base_pixmap.fill(QColor("#10151d"))
            left = max(0, self.offset.x())
            top = max(0, self.offset.y())
            right = min(self.width(), self.offset.x() + sw)
            bottom = min(self.height(), self.offset.y() + sh)
            if right > left and bottom > top:
                x1 = max(0, math.floor((left - self.offset.x()) / self.scale))
                y1 = max(0, math.floor((top - self.offset.y()) / self.scale))
                x2 = min(w, math.ceil((right - self.offset.x()) / self.scale))
                y2 = min(h, math.ceil((bottom - self.offset.y()) / self.scale))
                rgb = cv2.cvtColor(self.frame[y1:y2, x1:x2], cv2.COLOR_BGR2RGB)
                image = QImage(rgb.data, x2 - x1, y2 - y1, rgb.strides[0], QImage.Format_RGB888)
                target = QRectF(self.offset.x() + x1 * self.scale,
                                self.offset.y() + y1 * self.scale,
                                (x2 - x1) * self.scale, (y2 - y1) * self.scale)
                painter = QPainter(self.base_pixmap)
                painter.drawPixmap(target, QPixmap.fromImage(image),
                                   QRectF(0, 0, x2 - x1, y2 - y1))
                painter.end()
            self.base_key = key
        pix = self.base_pixmap.copy()
        p = QPainter(pix)
        for box, color, label in self.boxes:
            if box is None:
                continue
            p.setPen(QPen(QColor(color), 2))
            x, y, bw, bh = box
            px=self.offset.x()+round(x*self.scale); py=self.offset.y()+round(y*self.scale)
            p.drawRect(QRect(px, py, round(bw*self.scale), round(bh*self.scale)))
            p.drawText(px, max(15, py-3), label)
        selected = self.edit_preview or self.editable_box
        if selected is not None:
            x, y, bw, bh = selected
            left = self.offset.x() + x * self.scale
            top = self.offset.y() + y * self.scale
            right, bottom = left + bw * self.scale, top + bh * self.scale
            if self.edit_preview is not None:
                p.setPen(QPen(QColor("#00e5ff"), 2))
                p.drawRect(QRectF(left, top, right - left, bottom - top))
            else:
                p.setPen(QPen(QColor("#1d2430"), 1))
            p.setBrush(QColor("#ffffff") if self.edit_preview is None else QColor("#00e5ff"))
            for hx in (left, right):
                for hy in (top, bottom):
                    p.drawRect(QRectF(hx - 3, hy - 3, 6, 6))
            p.setBrush(Qt.NoBrush)
        if self.start and self.end:
            p.setPen(QPen(QColor("#00e5ff"), 2))
            p.drawRect(QRect(self.start, self.end).normalized())
        p.end()
        self.setPixmap(pix)

    def resizeEvent(self, event):
        super().resizeEvent(event)
        self.update_image()

    def mouseDoubleClickEvent(self, event):
        if event.button()==Qt.LeftButton:
            self.cancel_drag()
            self.double_clicked.emit()

    def mousePressEvent(self, event):
        self.setFocus(Qt.MouseFocusReason)
        if event.button() == Qt.MiddleButton:
            self.pan_start=event.position().toPoint()
            return
        if event.button() == Qt.LeftButton and self.frame is not None:
            point = event.position().toPoint()
            hit = self.edit_hit(point)
            if hit is not None:
                self.edit_start = point
                self.edit_origin = self.editable_box.copy()
                self.edit_handle = hit
                self.edit_preview = self.edit_origin.copy()
                return
            self.start = event.position().toPoint()
            self.end = self.start

    def mouseMoveEvent(self, event):
        if self.pan_start is not None:
            now=event.position().toPoint()
            self.pan+=now-self.pan_start
            self.pan_start=now
            self.update_image()
            return
        if self.edit_start is not None:
            self.edit_preview = self.edited_box(event.position().toPoint())
            self.update_image()
            return
        if self.start:
            self.end = event.position().toPoint()
            self.update_image()
        else:
            self.update_edit_cursor(event.position().toPoint())

    def mouseReleaseEvent(self, event):
        if event.button()==Qt.MiddleButton:
            self.pan_start=None
            return
        if event.button() == Qt.LeftButton and self.edit_start is not None:
            box = self.edited_box(event.position().toPoint())
            changed = any(abs(a - b) > 0.01 for a, b in zip(box, self.edit_origin))
            self.edit_start = self.edit_origin = self.edit_handle = self.edit_preview = None
            if changed:
                self.box_drawn.emit(box)
            self.update_image()
            self.update_edit_cursor(event.position().toPoint())
            return
        if self.start and self.end:
            r = QRect(self.start, self.end).normalized()
            box = self.view_rect_to_box(r)
            if box is not None:
                self.box_drawn.emit(box)
        self.start = self.end = None
        self.update_image()

    def wheelEvent(self, event):
        delta = event.angleDelta().y() or event.pixelDelta().y()
        if delta:
            self.zoom_by(1.25 ** (delta / 120), event.position().toPoint())
            event.accept()


EVENT_STYLES = {
    "full_occlusion": ("完全遮挡", "#ef6262"),
    "out_of_view_reentry": ("出画重入", "#48b9ff"),
    "same_class_distractor": ("同类干扰", "#ffa53d"),
    "deformation": ("目标形变", "#bb8aff"),
}
OTHER_EVENT = ("其他事件", "#b8c4d4")


def event_icon(kind):
    swatch = QPixmap(14, 14)
    swatch.fill(QColor(EVENT_STYLES.get(kind, OTHER_EVENT)[1]))
    return QIcon(swatch)


class Tracks(QWidget):
    """Status and event lanes, independent from job progress."""
    selected = Signal(int)

    def __init__(self, parent):
        super().__init__()
        self.owner = parent
        self.setFixedHeight(94)
        self.cache_eid = None
        self.cache_rows = None
        self.cache_events = None
        self.cache_event_details = None
        self.setMouseTracking(True)

    def invalidate(self):
        self.cache_eid = None
        self.cache_rows = None
        self.cache_events = None
        self.cache_event_details = None
        self.update()

    def load_cache(self, eid, count):
        if self.cache_eid == eid and self.cache_rows is not None and len(self.cache_rows) == count:
            return
        rows = [("ambiguous", "needs_human_review") for _ in range(count)]
        for fid, raw in self.owner.project.db.execute(
                "SELECT frame_id,data FROM frames WHERE episode_id=?", (eid,)):
            if 0 <= fid < count:
                row = json.loads(raw)
                rows[fid] = (row["target_state"], row["review_status"])
        event_frames = {}
        event_details = {}
        for record in self.owner.project.db.execute("SELECT data FROM events WHERE episode_id=?", (eid,)):
            event = json.loads(record[0])
            start = event.get("start_frame", event.get("onset_frame", event.get("first_unobservable_frame")))
            end = event.get("end_frame", event.get("last_unobservable_frame"))
            if end is None and event.get("re_emergence_frames"):
                end = event["re_emergence_frames"][-1]
            if start is not None and end is not None:
                description = f"{event.get('type', '事件')}：第 {start+1}–{end+1} 帧"
                for fid in range(max(0, start), min(count-1, end)+1):
                    event_frames.setdefault(fid, set()).add(event.get("type"))
                    event_details.setdefault(fid, []).append(description)
        self.cache_eid, self.cache_rows = eid, rows
        self.cache_events = {}
        for fid, kinds in event_frames.items():
            bands = [color for kind, (_, color) in EVENT_STYLES.items() if kind in kinds]
            if kinds.difference(EVENT_STYLES):
                bands.append(OTHER_EVENT[1])
            self.cache_events[fid] = bands
        self.cache_event_details = event_details

    def paintEvent(self, _):
        p = QPainter(self)
        p.fillRect(self.rect(), QColor("#f4f6fa"))
        info, eid = self.owner.info, self.owner.episode.currentData()
        if not info or not eid:
            return
        names = ("目标状态", "事件/干扰", "审核")
        colors = {"visible":"#52c17e", "partial_occlusion":"#e3b341", "full_occlusion":"#b95757",
                  "out_of_view":"#596779", "ambiguous":"#8968b0"}
        count = info["frame_count"]
        self.load_cache(eid, count)
        rows, event_frames = self.cache_rows, self.cache_events
        for lane, name in enumerate(names):
            y = 5 + lane*29
            p.setPen(QColor("#34455b")); p.drawText(4, y+16, name)
            p.fillRect(90, y, self.width()-98, 22, QColor("#e3e9f0"))
            for fid in (event_frames if lane == 1 else range(count)):
                x = 90 + round(fid * (self.width() - 98) / count)
                x2 = 90 + round((fid + 1) * (self.width() - 98) / count)
                width = max(1, x2 - x)
                if lane == 1:
                    bands = event_frames[fid]
                    for i, color in enumerate(bands):
                        top = 22 * i // len(bands)
                        bottom = 22 * (i + 1) // len(bands)
                        p.fillRect(x, y + top, width, bottom - top, QColor(color))
                else:
                    state, review = rows[fid]
                    color = colors[state] if lane == 0 else (
                        "#52c17e" if review.startswith("manual_confirmed") else "#627080")
                    p.fillRect(x, y, width, 22, QColor(color))
        x = 90 + self.owner.fid*(self.width()-98)/count
        p.setPen(QPen(QColor("#1453dd"), 2)); p.drawLine(round(x), 0, round(x), 90)

    def mousePressEvent(self, event):
        if self.owner.info and self.width() > 98:
            self.owner.canvas.setFocus(Qt.MouseFocusReason)
            fid = int((event.position().x()-90)*self.owner.info["frame_count"]/(self.width()-98))
            self.selected.emit(max(0,min(self.owner.info["frame_count"]-1,fid)))

    def mouseMoveEvent(self, event):
        info, eid = self.owner.info, self.owner.episode.currentData()
        if not info or not eid or self.width() <= 98:
            return
        fid = int((event.position().x()-90)*info["frame_count"]/(self.width()-98))
        fid = max(0, min(info["frame_count"]-1, fid))
        self.load_cache(eid, info["frame_count"])
        details = self.cache_event_details.get(fid, [])
        self.setToolTip(f"第 {fid+1} 帧" + ("\n" + "\n".join(details) if details else "\n无事件"))


class Window(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("逐影 · 遮挡视频标注")
        self.resize(1350, 850)
        self.project = None
        self.info = None
        self.cap = None
        self.decode_next = 0
        self.frame_cache = OrderedDict()
        self.fid = 0
        self.drawn = None
        self.visible_drawn = None
        self.estimate_drawn = None
        self.distractor_drawn = None
        self.pending_box_history = []
        self.process = None
        self.pending = b""
        self.job_revision = {}
        self.model_hash = None
        self.settings = QSettings("SingleObjectTracking", "AnnotationDesktop")
        self.play_timer=QTimer(self)
        self.play_timer.timeout.connect(self.advance)
        self.reviewing = False
        self.replay = None
        self.pages = QStackedWidget()
        self.setCentralWidget(self.pages)
        outer = QWidget()
        self.pages.addWidget(outer)
        self.setStyleSheet(Path(__file__).with_name("studio.qss").read_text())
        self.setWindowIcon(QIcon(str(Path(__file__).with_name("mark.svg"))))
        base = QVBoxLayout(outer)
        base.setContentsMargins(8,4,8,0)
        base.setSpacing(5)
        bar = QWidget(); bar.setObjectName("paper")
        top = QHBoxLayout(bar); base.addWidget(bar)
        top.setContentsMargins(12,7,12,7)
        logo = QLabel(); logo.setPixmap(self.windowIcon().pixmap(28,28)); top.addWidget(logo)
        brand = QLabel("逐影"); brand.setObjectName("title"); top.addWidget(brand)
        top.addSpacing(18)
        project_menu = QMenu(self)
        project_btn = QPushButton("项目")
        project_btn.setIcon(icon("folder")); project_btn.setMenu(project_menu)
        top.addWidget(project_btn)
        self.open_btn = QPushButton("打开项目"); top.addWidget(self.open_btn); self.open_btn.clicked.connect(self.open_project)
        self.new_btn = QPushButton("新建项目"); top.addWidget(self.new_btn); self.new_btn.clicked.connect(self.new_project)
        self.recent_btn = QPushButton("打开最近项目"); top.addWidget(self.recent_btn)
        self.recent_btn.clicked.connect(self.open_recent_project)
        self.recent_btn.setEnabled(bool(self.settings.value("last_project", "")))
        self.video_btn = QPushButton("导入视频"); top.addWidget(self.video_btn); self.video_btn.clicked.connect(self.load_video)
        self.export_btn = QPushButton("导出标注"); top.addWidget(self.export_btn); self.export_btn.clicked.connect(self.export)
        imp = QPushButton("导入已有标注"); top.addWidget(imp); imp.clicked.connect(self.import_existing)
        help_btn = QPushButton("快捷键 F1"); top.addWidget(help_btn); help_btn.clicked.connect(self.show_shortcut_help)
        self.title = QLabel("先打开项目，再导入视频"); top.addWidget(self.title, 1)
        for button in (self.new_btn,self.recent_btn,self.video_btn,imp):
            top.removeWidget(button)
            button.hide()
            action = project_menu.addAction(button.text(),button.click)
            if button is self.recent_btn:
                self.recent_action = action
                action.setEnabled(button.isEnabled())
        self.open_btn.setObjectName("flat")
        for button in (self.export_btn,help_btn):
            top.removeWidget(button)
        self.mode_btn = QPushButton("案例回放")
        self.mode_btn.setIcon(icon("video","#ffffff"))
        self.mode_btn.setObjectName("primary")
        self.mode_btn.clicked.connect(self.switch_mode)
        top.addWidget(self.mode_btn)
        top.addSpacing(16)
        help_btn.setIcon(icon("keyboard")); help_btn.setObjectName("flat")
        top.addWidget(help_btn)
        tool(top,"max","全屏 F11",self.toggle_screen)
        self.export_btn.setIcon(icon("share")); top.addWidget(self.export_btn)
        self.title.setObjectName("hint")
        self.title.setMinimumWidth(0)
        self.title.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
        self.workspace = QSplitter(Qt.Horizontal); base.addWidget(self.workspace, 1)
        self.workspace.setChildrenCollapsible(False)
        left_panel = QWidget(); left_panel.setObjectName("rail"); left_panel.setFixedWidth(50)
        left = QVBoxLayout(left_panel); left.setContentsMargins(0, 0, 0, 0)
        left.setContentsMargins(6,8,6,8); left.setSpacing(4)
        self.episode = QComboBox(); self.episode.currentIndexChanged.connect(self.on_episode_changed)
        btn = QPushButton("新建目标（先画框）"); btn.clicked.connect(self.add_episode)
        self.scope = QComboBox()
        self.scope.addItem("完整目标","full_object")
        self.scope.addItem("局部目标","local_part")
        self.draw_mode = QComboBox(); self.draw_mode.addItems(["目标框", "可见部分框", "估计框", "干扰物框"])
        self.draw_mode.setToolTip("画框类型：1 目标、2 可见部分、3 估计、4 干扰物；框内拖动、四角或边缘拖动可调整")
        self.draw_mode.currentIndexChanged.connect(self.on_draw_mode_changed)
        preannotate = QPushButton("模型预标注整段"); preannotate.clicked.connect(self.preannotate_video)
        rerun = QPushButton("从当前帧重新推理"); rerun.clicked.connect(self.rerun_from_current)
        self.mode_tools = []
        for i,kind in enumerate(("rect","target","pin","compare")):
            button = tool(left,kind,self.draw_mode.itemText(i)+f" ({i+1})",
                          lambda _, idx=i:self.draw_mode.setCurrentIndex(idx))
            button.setCheckable(True)
            self.mode_tools.append(button)
        self.mode_tools[0].setChecked(True)
        left.addStretch()
        tool(left,"undo","撤销本帧 Ctrl+Z",self.undo)
        tool(left,"redo","重做本帧 Ctrl+Shift+Z",self.redo)
        self.workspace.addWidget(left_panel)
        self.canvas = Canvas(); self.canvas.box_drawn.connect(self.on_box)
        self.workspace.addWidget(self.canvas)
        self.canvas.setText("打开项目或从「项目」菜单新建，导入视频后画框")
        self.canvas.double_clicked.connect(self.focus_target)
        self.zoom_animation = QVariantAnimation(self)
        right_panel = QWidget(); right_panel.setMinimumWidth(300); right_panel.setMaximumWidth(420)
        right_panel.setObjectName("panel")
        right = QVBoxLayout(right_panel); right.setContentsMargins(12,8,12,8); right.setSpacing(5)
        target_bar = QHBoxLayout(); right.addLayout(target_bar)
        target_bar.addWidget(self.episode,1)
        target_bar.addWidget(self.draw_mode)
        self.preview = QLabel(); self.preview.setObjectName("loupe")
        self.preview.setAlignment(Qt.AlignCenter)
        effect = QGraphicsOpacityEffect(self.preview)
        effect.setOpacity(1.)
        self.preview.setGraphicsEffect(effect)
        self.preview_fade = QPropertyAnimation(effect,b"opacity",self)
        self.preview_fade.setDuration(180)
        self.preview_fade.setStartValue(.2)
        self.preview_fade.setEndValue(1.)
        self.preview.setToolTip("局部对照 · 青色实线为人工确认框，黄色虚线为模型候选，蓝色为估计，橙色为干扰物")
        self.preview.setSizePolicy(QSizePolicy.Ignored,QSizePolicy.Fixed)
        right.addWidget(self.preview)
        self.frame_summary = QLabel()
        self.frame_summary.setObjectName("hint")
        right.addWidget(self.frame_summary)
        self.workspace.addWidget(right_panel)
        self.workspace.setStretchFactor(0, 0)
        self.workspace.setStretchFactor(1, 1)
        self.workspace.setStretchFactor(2, 0)
        self.workspace.setSizes([50, 900, 335])
        self.action_buttons = {}

        def add_action(layout, name, label, callback, shortcut=None):
            button = QPushButton(label)
            button.clicked.connect(callback)
            if shortcut:
                button.setToolTip(f"{label}（{shortcut}）")
            layout.addWidget(button)
            self.action_buttons[name] = button
            return button

        state_row = QHBoxLayout(); right.addLayout(state_row)
        state_row.addWidget(QLabel("待确认状态"))
        self.state = StatePicker()
        for key,title in STATE_LABELS.items():
            self.state.addItem(title,key)
        self.state.setCurrentText("visible")
        self.state.setToolTip("切换帧时保持选择；Ctrl+1～5 选择状态，当前帧已存状态显示在详情中")
        state_row.addWidget(self.state)
        self.state.currentIndexChanged.connect(lambda _: self.on_state_selected(self.state.currentText()))
        self.state_help = QLabel(); self.state_help.setObjectName("hint"); self.state_help.setWordWrap(True); right.addWidget(self.state_help)
        confirmation = QHBoxLayout(); right.addLayout(confirmation)
        add_action(confirmation, "confirm", "确认本帧", self.confirm_current, "Ctrl+Enter")
        add_action(confirmation, "confirm_next", "确认并下一帧", lambda: self.confirm_current(True), "Ctrl+Shift+Enter")
        self.action_buttons["confirm_next"].setObjectName("primary")
        estimate_row = QHBoxLayout(); right.addLayout(estimate_row)
        add_action(estimate_row, "confirm_empty", "确认无估计框", self.confirm_without_estimate)
        add_action(estimate_row, "delete_estimate", "删除估计/外推框", self.delete_estimate,
                   "Ctrl+Delete")
        add_action(right, "undo_pending", "撤销刚画的框", self.undo_pending_box, "Esc")
        history_row = QHBoxLayout()
        add_action(history_row, "undo", "撤销本帧", self.undo, "Ctrl+Z")
        add_action(history_row, "redo", "重做本帧", self.redo, "Ctrl+Shift+Z")
        end_row = QHBoxLayout(); right.addLayout(end_row)
        end_row.addWidget(QLabel("终点帧（从 1 开始）"))
        self.end = QSpinBox()
        self.end.setMinimum(1)
        end_row.addWidget(self.end)

        self.action_scroll = QScrollArea()
        self.action_scroll.setWidgetResizable(True)
        self.action_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        self.action_scroll.setMinimumHeight(0)
        right.addWidget(self.action_scroll, 1)
        advanced = QWidget()
        advanced_layout = QVBoxLayout(advanced)
        advanced_layout.setContentsMargins(0, 0, 0, 0)
        advanced_layout.setSpacing(4)
        self.advanced_groups = {}

        def add_group(key, title, expanded=False):
            group = CollapsibleGroup(title, expanded)
            advanced_layout.addWidget(group)
            self.advanced_groups[key] = group
            return group.items

        setup = add_group("setup","目标与预标注",True)
        for item in (self.scope,btn,preannotate,rerun):
            setup.addWidget(item)
        setup.addLayout(history_row)
        interval = add_group("interval", "区间与传播")
        add_action(interval, "batch", "批量确认候选框（至终点）", self.batch_confirm, "Ctrl+B")
        add_action(interval, "mark_range", "标记状态区间（待逐帧确认）", self.mark_range)
        add_action(interval, "forward_estimates", "真值前向外推（至终点）", self.forward_estimates,
                   "Ctrl+Shift+F")
        add_action(interval, "propagate_backward", "向前传播", lambda: self.propagate(-1))
        add_action(interval, "propagate_forward", "向后传播", lambda: self.propagate(1))

        events = add_group("events", "事件与干扰")
        legend = QLabel("<br>".join(
            "　".join(f'<span style="color:{color}">■</span> {title}' for title, color in pair)
            for pair in (list(EVENT_STYLES.values())[:2], list(EVENT_STYLES.values())[2:])))
        events.addWidget(legend)
        events.addWidget(QLabel("新建事件类型"))
        self.event_type = StatePicker()
        for kind, (title, _) in EVENT_STYLES.items():
            self.event_type.addItem(event_icon(kind), title, kind)
            self.event_type.setItemData(self.event_type.count() - 1, title, Qt.ToolTipRole)
        events.addWidget(self.event_type)
        add_action(events, "add_event", "记录事件：当前帧至终点", self.add_event)
        events.addWidget(QLabel("已记录事件（当前目标）"))
        self.event_list = QComboBox()
        self.event_list.setPlaceholderText("暂无已记录事件")
        events.addWidget(self.event_list)
        add_action(events, "delete_event", "删除选中事件", self.delete_selected_event)
        add_action(events, "candidate_distractor", "候选框存为干扰物",
                   self.save_candidate_distractor, "Ctrl+D")
        add_action(events, "save_distractor", "保存干扰物框", self.save_distractor)

        inference = add_group("inference", "推理与显示")
        self.engine = QComboBox()
        self.engine.addItems(["SiamABC (GPU)", "FEAR (GPU)", "CSRT (备用)"])
        inference.addWidget(self.engine)
        add_action(inference, "cancel", "取消推理", self.cancel)
        self.show_confirmed_candidates=QCheckBox("显示已确认帧的候选框")
        self.show_confirmed_candidates.toggled.connect(lambda _checked: self.show_frame())
        inference.addWidget(self.show_confirmed_candidates)

        details = add_group("details", "当前帧详情")
        add_action(details, "review_report", "检查待确认与缺框", self.review_report)
        self.detail = QLabel("无标注"); self.detail.setWordWrap(True)
        self.detail.setSizePolicy(QSizePolicy.Preferred, QSizePolicy.Maximum)
        details.addWidget(self.detail)
        advanced_layout.addStretch()
        self.action_scroll.setWidget(advanced)
        zoom_controls = QHBoxLayout()
        self.zoom_buttons = {}
        for label, action in (("缩小 −", lambda: self.canvas.zoom_by(1 / 1.25)),
                              ("放大 +", lambda: self.canvas.zoom_by(1.25)),
                              ("原始像素 100%", self.canvas.actual_pixels),
                              ("适应窗口", self.canvas.fit_view),
                              ("聚焦当前目标", self.focus_target)):
            button = QPushButton(label)
            button.clicked.connect(action)
            button.setIcon(icon(("minus","plus","fit","max","target")[len(self.zoom_buttons)]))
            button.setObjectName("flat")
            button.setText("100%" if "100%" in label else "")
            zoom_controls.addWidget(button)
            self.zoom_buttons[label] = button
        self.zoom_label = QLabel("显示比例：--")
        zoom_controls.addWidget(self.zoom_label)

        self.canvas.scale_changed.connect(
            lambda scale: self.zoom_label.setText(f"显示比例：{scale * 100:.0f}%"))
        controls = QHBoxLayout(); base.addLayout(controls)
        prev=QPushButton("◀"); prev.clicked.connect(lambda:self.seek(self.fid-1)); controls.addWidget(prev)
        self.play_btn=QPushButton("播放"); self.play_btn.clicked.connect(self.toggle_play); controls.addWidget(self.play_btn)
        self.slider=QSlider(Qt.Horizontal); self.slider.setTracking(False)
        self.slider.valueChanged.connect(self.seek); controls.addWidget(self.slider,1)
        self.slider.sliderReleased.connect(lambda: self.canvas.setFocus(Qt.MouseFocusReason))
        next_=QPushButton("▶"); next_.clicked.connect(lambda:self.seek(self.fid+1)); controls.addWidget(next_)
        prev.setToolTip("上一帧（←；Shift+← 前移 10 帧）")
        next_.setToolTip("下一帧（→；Shift+→ 后移 10 帧）")
        self.play_btn.setToolTip("播放或暂停（Space）")
        self.frame_label=QLabel("0/0"); controls.addWidget(self.frame_label)
        controls.addSpacing(14); controls.addLayout(zoom_controls)
        self.strip = Filmstrip()
        self.strip.selected.connect(self.seek)
        base.addWidget(self.strip)
        self.tracks=Tracks(self); self.tracks.selected.connect(self.seek); base.addWidget(self.tracks)
        self.statusBar().setFixedHeight(24)
        self.statusBar().showMessage("就绪")
        self.install_shortcuts()
        for combo in (self.episode, self.scope, self.draw_mode, self.state,
                      self.event_type, self.event_list, self.engine):
            combo.activated.connect(
                lambda _index: QTimer.singleShot(0, lambda: self.canvas.setFocus(Qt.OtherFocusReason)))
        self.on_state_selected(self.state.currentText())
        self.workspace.restoreState(self.settings.value("studio_splitter", b""))

    def install_shortcuts(self):
        """Central shortcut map; disabled while the user edits a control."""
        self.shortcuts = {}
        self.shortcut_help = []

        def bind(name, description, keys, callback):
            sequences = keys if isinstance(keys, tuple) else (keys,)
            self.shortcut_help.append(f"{', '.join(str(key) for key in sequences):<22} {description}")
            for key in sequences:
                shortcut = QShortcut(QKeySequence(key), self)
                shortcut.setContext(Qt.WindowShortcut)
                shortcut.activated.connect(lambda action=callback: self.run_shortcut(action))
                self.shortcuts.setdefault(name, []).append(shortcut)
            return self.shortcuts[name][0]

        bind("previous", "上一帧", "Left", lambda: self.seek(self.fid - 1))
        bind("next", "下一帧", "Right", lambda: self.seek(self.fid + 1))
        bind("previous_ten", "前移 10 帧", "Shift+Left", lambda: self.seek(self.fid - 10))
        bind("next_ten", "后移 10 帧", "Shift+Right", lambda: self.seek(self.fid + 10))
        bind("play", "播放 / 暂停", "Space", self.toggle_play)
        for index, name in enumerate(("目标框", "可见部分框", "估计框", "干扰物框"), 1):
            bind(f"draw_{index}", f"绘制模式：{name}", str(index),
                 lambda i=index: self.draw_mode.setCurrentIndex(i - 1))
        for index, state in enumerate(("visible", "partial_occlusion", "full_occlusion",
                                       "out_of_view", "ambiguous"), 1):
            bind(f"state_{index}", f"待确认状态：{state}", f"Ctrl+{index}",
                 lambda value=state: self.state.setCurrentText(value))
        bind("confirm", "确认本帧", ("Ctrl+Return", "Ctrl+Enter"), self.confirm_current)
        bind("confirm_next", "确认并下一帧",
             ("Ctrl+Shift+Return", "Ctrl+Shift+Enter"), lambda: self.confirm_current(True))
        bind("delete_estimate", "删除当前估计/外推框", "Ctrl+Delete", self.delete_estimate)
        self.undo_pending_shortcut = bind("undo_pending", "撤销未确认画框", "Esc", self.undo_pending_box)
        bind("undo", "撤销本帧", "Ctrl+Z", self.undo)
        bind("redo", "重做本帧", "Ctrl+Shift+Z", self.redo)
        bind("zoom_in", "放大", ("+", "="), lambda: self.canvas.zoom_by(1.25))
        bind("zoom_out", "缩小", "-", lambda: self.canvas.zoom_by(1 / 1.25))
        bind("fit", "适应窗口", "0", self.canvas.fit_view)
        bind("actual", "原始像素 100%", "Ctrl+0", self.canvas.actual_pixels)
        bind("focus", "聚焦当前目标", "F", self.focus_target)
        bind("candidate_distractor", "候选框存为干扰物", "Ctrl+D", self.save_candidate_distractor)
        bind("batch", "批量确认候选框", "Ctrl+B", self.batch_confirm)
        bind("forward_estimates", "真值前向外推估计框", "Ctrl+Shift+F", self.forward_estimates)
        bind("export", "导出标注", "Ctrl+E", self.export)
        bind("open", "打开项目", "Ctrl+O", self.open_project)
        bind("new", "新建项目", "Ctrl+N", self.new_project)
        bind("screen","全屏","F11",self.toggle_screen)
        bind("mode","切换回放与标注","F6",self.switch_mode)
        bind("help", "显示快捷键", "F1", self.show_shortcut_help)
        self.open_btn.setToolTip("打开项目（Ctrl+O）")
        self.new_btn.setToolTip("新建项目（Ctrl+N）")
        self.export_btn.setToolTip("导出标注（Ctrl+E）")
        self.zoom_buttons["缩小 −"].setToolTip("缩小（-）")
        self.zoom_buttons["放大 +"].setToolTip("放大（+ 或 =）")
        self.zoom_buttons["原始像素 100%"].setToolTip("原始像素（Ctrl+0）")
        self.zoom_buttons["适应窗口"].setToolTip("适应窗口（0）")
        self.zoom_buttons["聚焦当前目标"].setToolTip("聚焦当前目标（F）")
        app = QApplication.instance()
        window_ref = weakref.ref(self)

        def sync_focus(*_):
            window = window_ref()
            if window is None:
                detach_focus()
            else:
                window.update_shortcut_enabled()

        def detach_focus(*_):
            try:
                app.focusChanged.disconnect(sync_focus)
            except (RuntimeError, TypeError):
                pass

        app.focusChanged.connect(sync_focus)
        self.destroyed.connect(detach_focus)
        self.update_shortcut_enabled()

    def resizeEvent(self,event):
        super().resizeEvent(event)
        if hasattr(self,"preview"):
            self.strip.setVisible(self.height()>=800 and self.info is not None)
            self.preview.setFixedHeight(max(76,min(196,self.height()-625)))
            self.preview.setVisible(self.height()>=700)
            self.state_help.setVisible(self.height()>=775)
            self.action_buttons["undo_pending"].setVisible(self.height()>=745)

    def closeEvent(self,event):
        self.strip.thumbs.stop()
        self.settings.setValue("studio_splitter", self.workspace.saveState())
        if self.replay:
            self.replay.finish()
        super().closeEvent(event)

    def toggle_screen(self):
        if self.isFullScreen():
            self.showNormal()
        else:
            self.showFullScreen()

    def switch_mode(self):
        if self.play_timer.isActive():
            self.toggle_play()
        if not self.reviewing:
            if not self.cap or not self.episode.currentData() or self.canvas.frame is None:
                return self.error("请先打开视频项目并选择目标")
            if self.process:
                return self.error("请先等待推理完成或取消推理")
            if self.pending_box_history or self.canvas.start or self.canvas.edit_origin:
                return self.error("请先确认或撤销未保存的画框")
            if self.replay is None:
                self.replay = Replay(self)
                self.pages.addWidget(self.replay)
            self.replay.begin()
            self.reviewing = True
            self.pages.setCurrentWidget(self.replay)
            self.statusBar().hide()
            self.replay.setFocus()
        else:
            self.replay.finish()
            self.reviewing = False
            self.pages.setCurrentIndex(0)
            self.statusBar().show()
            self.canvas.setFocus()
            self.sync_state_from_current_frame()
            self.preview_fade.start()
        self.update_shortcut_enabled()
        self.show_frame()

    def update_shortcut_enabled(self, *_):
        focus = QApplication.focusWidget()
        while focus is not None:
            if isinstance(focus, (QLineEdit, QTextEdit, QAbstractSpinBox, QComboBox, QSlider)):
                editable = True
                break
            focus = focus.parentWidget()
        else:
            editable = False
        allowed = {"previous","next","previous_ten","next_ten","play","mode","screen","help"}
        for name,shortcuts in self.shortcuts.items():
            for shortcut in shortcuts:
                shortcut.setEnabled(not editable and (not self.reviewing or name in allowed))

    def run_shortcut(self, action):
        if QApplication.activeModalWidget() or QApplication.activePopupWidget():
            return
        focus = QApplication.focusWidget()
        while focus is not None:
            if isinstance(focus, (QLineEdit, QTextEdit, QAbstractSpinBox, QComboBox, QSlider)):
                return
            focus = focus.parentWidget()
        action()

    def show_shortcut_help(self):
        dialog = QDialog(self)
        dialog.setWindowTitle("快捷键")
        dialog.resize(560, 500)
        layout = QVBoxLayout(dialog)
        layout.addWidget(QLabel("快捷键在主窗口生效；编辑帧号、文本或下拉选项时暂停。"))
        keys = QTextEdit()
        keys.setReadOnly(True)
        keys.setPlainText("\n".join(self.shortcut_help))
        layout.addWidget(keys)
        close = QDialogButtonBox(QDialogButtonBox.Close)
        close.rejected.connect(dialog.reject)
        layout.addWidget(close)
        dialog.exec()

    def error(self, message):
        QMessageBox.warning(self, "标注工具", str(message))

    def project_directory(self, for_new=False):
        recent = self.settings.value("last_project", "")
        if recent and Path(recent).parent.is_dir():
            return str(Path(recent).parent)
        if not for_new:
            return str(ROOT)
        documents = Path.home() / "Documents"
        return str(documents if documents.is_dir() else Path.home())

    def open_project(self):
        path, _ = QFileDialog.getOpenFileName(
            self, "打开标注项目", self.project_directory(),
            "标注项目 (*.sqlite *.sqlite3 *.db);;所有文件 (*)")
        if not path: return
        try: self.load_project(Project.open_existing(path))
        except Exception as exc: self.error(exc)

    def new_project(self):
        path, _ = QFileDialog.getSaveFileName(
            self, "新建标注项目", str(Path(self.project_directory(for_new=True)) / "annotation-project.sqlite"),
            "标注项目 (*.sqlite);;所有文件 (*)")
        if not path: return
        project_path = Path(path).expanduser()
        if not project_path.suffix:
            project_path = project_path.with_suffix(".sqlite")
        if project_path.exists():
            return self.error("项目文件已存在，请使用“打开项目”")
        try: self.load_project(Project(project_path))
        except Exception as exc: self.error(exc)

    def open_recent_project(self):
        path = self.settings.value("last_project", "")
        if not path: return self.error("还没有最近使用的项目")
        try: self.load_project(Project.open_existing(path))
        except Exception as exc: self.error(exc)

    def load_project(self, project):
        if self.play_timer.isActive(): self.toggle_play()
        if self.cap: self.cap.release()
        self.cap = None
        if self.project: self.project.db.close()
        self.project = project
        self.info = project.info()
        self.fid = 0
        self.frame_cache.clear()
        self.drawn = self.visible_drawn = self.estimate_drawn = self.distractor_drawn = None
        self.pending_box_history.clear()
        self.canvas.cancel_drag()
        self.setWindowTitle(f"逐影 · 遮挡视频标注 — {project.path}")
        self.title.setText(f"项目：{project.path}")
        self.settings.setValue("last_project", str(project.path))
        self.recent_btn.setEnabled(True)
        self.recent_action.setEnabled(True)
        self.preview.clear(); self.frame_summary.clear(); self.canvas.clear()
        self.canvas.frame = None
        self.canvas.base_key = None
        self.zoom_animation.stop()
        self.strip.thumbs.stop()
        self.strip.hide()
        self.canvas.fit_view()
        if self.info and Path(self.info["path"]).is_file():
            self.attach_video()
        elif self.info:
            self.title.setText(f"项目：{project.path}；原视频路径不存在")
        self.refresh_episodes()
        self.statusBar().showMessage(f"当前项目：{project.path}",4500)

    def load_video(self):
        if not self.project: return self.error("请先打开项目")
        path, _ = QFileDialog.getOpenFileName(self, "选择视频", "", "Video (*.mp4 *.avi *.mov *.mkv)")
        if not path: return
        try:
            self.info = self.project.create_video(path)
            self.attach_video()
        except Exception as e: self.error(e)

    def attach_video(self):
        if self.cap: self.cap.release()
        self.cap = cv2.VideoCapture(self.info["path"])
        if not self.cap.isOpened(): return self.error("视频文件无法打开")
        self.decode_next = 0
        self.frame_cache.clear()
        self.strip.load(self.info)
        self.strip.setVisible(self.height()>=800)
        self.slider.setMaximum(self.info["frame_count"]-1)
        self.end.setMaximum(self.info["frame_count"])
        self.title.setText(Path(self.info["path"]).name)
        self.title.setToolTip(self.info["sha256"])
        self.seek(0)

    def refresh_episodes(self):
        self.episode.blockSignals(True); self.episode.clear()
        if self.project:
            for e in self.project.episodes():
                self.episode.addItem(f'目标 {e["target_id"]}  ·  {e["category"]}', e["id"])
        self.episode.blockSignals(False)
        self.advanced_groups["setup"].toggle.setChecked(not self.episode.count())
        self.sync_state_from_current_frame()
        self.show_frame()
        self.refresh_event_list()
        self.tracks.invalidate()

    def on_episode_changed(self):
        self.sync_state_from_current_frame()
        self.refresh_event_list()
        self.tracks.invalidate()
        self.show_frame()

    def sync_state_from_current_frame(self):
        eid = self.episode.currentData()
        state = self.project.frame(eid, self.fid)[0]["target_state"] if self.project and self.info and eid else "visible"
        self.state.setCurrentText(state)

    def on_state_selected(self, state):
        for name in ("confirm_empty","delete_estimate"):
            self.action_buttons[name].setVisible(state in ("full_occlusion","out_of_view","ambiguous"))
        mode = {"visible": "目标框", "partial_occlusion": "可见部分框"}.get(state, "估计框")
        self.draw_mode.setCurrentText(mode)
        self.state_help.setText({
            "visible": "确认完整目标框；模型候选需人工核对。",
            "partial_occlusion": "只确认实际可见部分的框。",
            "full_occlusion": "估计框可选；没有时点“确认无估计框”。",
            "out_of_view": "出画期间估计框可选，可确认无估计框。",
            "ambiguous": "身份或位置不确定，可确认无估计框。",
        }.get(state, ""))
        self.show_frame()

    def preannotate_video(self):
        eid = self.episode.currentData()
        if not eid or not self.info:
            return self.error("请先选择目标并导入视频")
        episode = next(item for item in self.project.episodes() if item["id"] == eid)
        self.seek(episode["init_frame"])
        self.rerun_from_current()

    def rerun_from_current(self):
        if not self.info:
            return self.error("请先导入视频")
        self.end.setValue(self.info["frame_count"])
        self.propagate(1)

    def refresh_event_list(self):
        self.event_list.clear()
        eid=self.episode.currentData()
        if not eid or not self.project: return
        for event in self.project.events(eid):
            start=event.get("start_frame", event.get("onset_frame"))
            end=event.get("end_frame", event.get("last_unobservable_frame"))
            label=(f"{event.get('type', '事件')}：第 {start+1}–{end+1} 帧"
                   if start is not None and end is not None else event["event_id"])
            self.event_list.addItem(event_icon(event.get("type")), label, event["event_id"])
        if self.event_list.count():
            self.event_list.setCurrentIndex(0)

    def add_episode(self):
        if not self.info or not self.drawn: return self.error("先在画布上框选目标")
        name, ok = QInputDialog.getText(self,"目标 ID","输入目标 ID")
        if not ok or not name.strip(): return
        category, ok = QInputDialog.getText(self,"目标类别","输入类别（如 car / person）",text="unknown")
        if not ok: return
        try:
            eid=self.project.add_episode(name.strip(),self.fid,self.drawn,
                                         category=category.strip() or "unknown",scope=self.scope.currentData())
            self.drawn=self.visible_drawn=self.estimate_drawn=None
            self.forget_pending_boxes("drawn", "visible_drawn", "estimate_drawn")
            self.refresh_episodes(); self.episode.setCurrentIndex(self.episode.findData(eid))
        except Exception as e: self.error(e)

    def import_existing(self):
        if not self.info: return self.error("请先导入对应视频")
        path=QFileDialog.getExistingDirectory(self,"选择含 frames.jsonl 的标注目录")
        if not path: return
        try:
            eid=self.project.import_existing(path)
            self.refresh_episodes(); self.episode.setCurrentIndex(self.episode.findData(eid))
        except Exception as e: self.error(e)

    def end_frame_id(self):
        return self.end.value() - 1

    def add_event(self):
        eid=self.episode.currentData()
        if not eid: return self.error("请先创建目标")
        try:
            self.project.add_event(eid,self.event_type.currentText(),min(self.fid,self.end_frame_id()),max(self.fid,self.end_frame_id()))
            self.refresh_event_list()
            self.tracks.invalidate()
        except Exception as e: self.error(e)

    def delete_selected_event(self):
        eid=self.episode.currentData()
        event_id=self.event_list.currentData()
        if not eid or not event_id: return self.error("请先选择一条事件")
        answer=QMessageBox.question(self,"删除事件",f"删除“{self.event_list.currentText()}”？逐帧状态和框不会改变。")
        if answer != QMessageBox.Yes: return
        if self.project.delete_event(eid,event_id):
            self.refresh_event_list()
            self.tracks.invalidate()
            self.statusBar().showMessage("事件已删除；逐帧状态未改变")

    def save_candidate_distractor(self):
        self.save_distractor(from_candidate=True)

    def save_distractor(self, *, from_candidate=False):
        eid = self.episode.currentData()
        if not eid:
            return self.error("请先选择目标")
        if self.play_timer.isActive():
            self.toggle_play()
        fid = self.fid
        row, _ = self.project.frame(eid, fid)
        box = row.get("candidate_bbox_xywh") if from_candidate else self.distractor_drawn
        if not box:
            return self.error("本帧没有模型候选框" if from_candidate else "请先画干扰物框")
        previous = self.project.frame(eid, fid - 1)[0].get("distractors", []) if fid else []
        category = next(item["category"] for item in self.project.episodes() if item["id"] == eid)
        dialog = DistractorDialog(fid, previous, category, box, self.canvas.frame, self)
        if dialog.exec() != QDialog.Accepted:
            return
        name = dialog.ids.currentText().strip()
        if any(str(item["distractor_id"]) == name for item in row.get("distractors", [])):
            if QMessageBox.question(self, "替换干扰物框",
                                    f"第 {fid+1} 帧已有干扰物 {name}，是否替换？",
                                    QMessageBox.Yes | QMessageBox.No, QMessageBox.No) != QMessageBox.Yes:
                return
        current, _ = self.project.frame(eid, fid)
        if from_candidate and current.get("candidate_bbox_xywh") != box:
            return self.error("候选框已更新，请重新核对后保存")
        try:
            self.project.add_distractor(eid, fid, name, box, dialog.category.text().strip())
        except ValueError as exc:
            return self.error(exc)
        if not from_candidate:
            self.distractor_drawn = None
            self.forget_pending_boxes("distractor_drawn")
        self.show_frame()
        self.statusBar().showMessage(f"第 {fid+1} 帧已保存干扰物 {name}，可用 Ctrl+Z 撤销")

    def mark_range(self):
        eid=self.episode.currentData()
        if not eid: return self.error("请先创建目标")
        state=self.state.currentText()
        start,end=sorted((self.fid,self.end_frame_id()))
        for fid in range(start, end + 1):
            row, _ = self.project.frame(eid, fid)
            if row["review_status"] == "needs_human_review" and any(
                    row.get(key) is not None for key in
                    ("target_bbox_xywh", "visible_bbox_xywh", "estimated_bbox_xywh")):
                return self.error(f"第 {fid+1} 帧有已存框，请逐帧复核")
        marked = 0
        for fid in range(start,end+1):
            try:
                marked += bool(self.project.mark_state_draft(eid, fid, state))
            except ValueError as exc:
                return self.error(exc)
        self.tracks.invalidate()
        self.show_frame()
        self.statusBar().showMessage(f"已标记 {marked} 帧状态；仍需逐帧确认框或无框")

    def forward_estimates(self):
        eid = self.episode.currentData()
        if not eid: return self.error("请先创建目标")
        if self.play_timer.isActive(): self.toggle_play()
        start, end = sorted((self.fid, self.end_frame_id()))
        try:
            plan = self.project.plan_forward_estimates(eid, start, end)
        except ValueError as exc:
            return self.error(exc)
        if not plan.proposals:
            return self.error("区间内已有人工估计框，无需生成外推候选")
        message = (f"第 {start+1}–{end+1} 帧生成 {len(plan.proposals)} 个外推候选；"
                   f"保留 {len(plan.preserved)} 个已有估计框。\n"
                   f"仅使用完整可见真值帧 {', '.join(str(i + 1) for i in plan.basis_frames)} 的中心运动，"
                   "框大小沿用最后一帧。候选须逐帧人工确认。")
        if QMessageBox.question(self, "真值前向外推", message,
                                QMessageBox.Yes | QMessageBox.No, QMessageBox.No) != QMessageBox.Yes:
            return
        try:
            count = self.project.apply_forward_estimates(plan)
            self.tracks.invalidate(); self.show_frame()
            self.statusBar().showMessage(f"已生成 {count} 个外推候选；请逐帧确认或调整")
        except ValueError as exc:
            self.error(exc)

    def on_box(self, box):
        name = ("drawn", "visible_drawn", "estimate_drawn", "distractor_drawn")[
            self.draw_mode.currentIndex()]
        self.pending_box_history.append((name, getattr(self, name)))
        setattr(self, name, box)
        self.show_frame()

    def on_draw_mode_changed(self, _index):
        for index,button in enumerate(self.mode_tools):
            button.setChecked(index==_index)
        self.canvas.cancel_drag()
        self.show_frame()

    def forget_pending_boxes(self, *names):
        self.pending_box_history = [entry for entry in self.pending_box_history
                                    if entry[0] not in names]

    def undo_pending_box(self):
        if self.canvas.cancel_drag():
            self.statusBar().showMessage("已取消当前画框")
            return
        if not self.pending_box_history:
            self.statusBar().showMessage("当前没有未确认画框；已确认的框请用“撤销本帧”")
            return
        name, previous = self.pending_box_history.pop()
        setattr(self, name, previous)
        self.show_frame()
        self.statusBar().showMessage("已撤销刚画的框；已保存标注未改变")

    def seek(self, fid):
        if not self.info: return
        next_fid=max(0,min(self.info["frame_count"]-1,int(fid)))
        if next_fid != self.fid:
            self.zoom_animation.stop()
            self.drawn=self.visible_drawn=self.estimate_drawn=self.distractor_drawn=None
            self.pending_box_history.clear()
            self.canvas.cancel_drag()
        self.fid=next_fid
        self.slider.blockSignals(True); self.slider.setValue(self.fid); self.slider.blockSignals(False)
        self.end.setValue(self.fid + 1)
        self.show_frame()

    def focus_target(self):
        if not self.project or not self.info:
            return self.error("请先打开项目并导入视频")
        eid = self.episode.currentData()
        if not eid:
            return self.error("请先选择目标")
        row, _ = self.project.frame(eid, self.fid)
        if row["target_state"] == "partial_occlusion":
            box = self.visible_drawn or self.drawn or row["visible_bbox_xywh"]
        else:
            box = self.drawn or row["target_bbox_xywh"]
        box = box or row.get("estimate_proposal_bbox_xywh") or row.get("estimated_bbox_xywh") or row["candidate_bbox_xywh"]
        if box is None:
            return self.error("当前帧没有可聚焦的目标框或候选框")
        canvas = self.canvas
        if not canvas.isVisible():
            return canvas.focus_box(box)
        start, origin = canvas.zoom, canvas.pan
        self.zoom_animation.stop()
        self.zoom_animation.deleteLater()
        if start > 1.01:
            end, dest = 1., QPoint()
        else:
            canvas.focus_box(box)
            end, dest = canvas.zoom, canvas.pan
        self.zoom_animation = QVariantAnimation(self)
        self.zoom_animation.setDuration(210)
        self.zoom_animation.setStartValue(0.)
        self.zoom_animation.setEndValue(1.)
        self.zoom_animation.setEasingCurve(QEasingCurve.OutCubic)
        def interpolate(t):
            canvas.zoom = start+(end-start)*t
            canvas.pan = origin+(dest-origin)*t
            canvas.update_image()
        interpolate(0)
        self.zoom_animation.valueChanged.connect(interpolate)
        self.zoom_animation.start()

    def toggle_play(self):
        if not self.info: return
        if self.play_timer.isActive():
            self.play_timer.stop(); self.play_btn.setText("播放")
        else:
            if self.reviewing and self.replay.ui.property("looping") and not self.replay.lo <= self.fid < self.replay.hi:
                self.seek(self.replay.lo)
            elif self.fid == self.info["frame_count"]-1:
                self.seek(0)
            self.play_timer.start(self.replay.interval() if self.reviewing else max(1,round(1000/self.info["fps"])))
            self.play_btn.setText("暂停")

        if self.reviewing:
            self.replay.ui.setProperty("running",self.play_timer.isActive())

    def advance(self):
        if self.reviewing and self.replay.ui.property("looping") and self.fid>=self.replay.hi:
            self.seek(self.replay.lo)
            return
        if self.fid >= self.info["frame_count"]-1:
            self.toggle_play()
        else:
            self.seek(self.fid+1)

    def show_frame(self):
        if not self.cap or not self.info: return
        image = self.frame_cache.get(self.fid)
        if image is None:
            # Video codecs decode forward from a keyframe. Read a short block on
            # reverse cache misses so holding Left does not seek for every frame.
            frame_bytes = (next(iter(self.frame_cache.values())).nbytes if self.frame_cache else
                           max(1, self.info.get("width", 0) * self.info.get("height", 0) * 3))
            reverse_count = min(REVERSE_READ_AHEAD, max(1, FRAME_CACHE_BYTES // frame_bytes))
            first = max(0, self.fid - reverse_count + 1) if self.fid < self.decode_next - 1 else self.fid
            if first != self.decode_next:
                self.cap.set(cv2.CAP_PROP_POS_FRAMES, first)
            for frame_id in range(first, self.fid + 1):
                ok, decoded = self.cap.read()
                if not ok: return
                self.frame_cache[frame_id] = decoded
                self.frame_cache.move_to_end(frame_id)
                while (len(self.frame_cache) > 1 and
                       sum(frame.nbytes for frame in self.frame_cache.values()) > FRAME_CACHE_BYTES):
                    self.frame_cache.popitem(last=False)
            self.decode_next = self.fid + 1
            image = self.frame_cache[self.fid]
        else:
            self.frame_cache.move_to_end(self.fid)
        if self.reviewing:
            self.replay.display(image,self.fid)
            return
        boxes=[]; editable_box=None; eid=self.episode.currentData()
        if eid:
            row,_=self.project.frame(eid,self.fid)
            loupe(self.preview,image,row)
            self.frame_summary.setText(("待审核" if row["review_status"]=="needs_human_review" else "已审核")+
                                       "   ·   "+STATE_LABELS.get(row["target_state"],"待判定")+f"   /   第 {self.fid+1} 帧")
            confirmed=row["review_status"].startswith("manual_confirmed")
            candidate=(row["candidate_bbox_xywh"] if (not confirmed or
                       self.show_confirmed_candidates.isChecked()) and
                       not self.drawn and not self.visible_drawn else None)
            boxes=[(candidate,"#e3b341","候选"),
                   (row.get("estimate_proposal_bbox_xywh") if not self.estimate_drawn else None,
                    "#8cabf5","外推候选"),
                   (row["estimated_bbox_xywh"] if not self.estimate_drawn else None,
                    "#7ea5d8","估计"),
                   (row["target_bbox_xywh"] if not self.drawn else None,"#52c17e","真值")]
            if (row["target_state"] == "partial_occlusion" and
                    row["visible_bbox_xywh"] is not None and not self.visible_drawn):
                boxes.append((row["visible_bbox_xywh"], "#f7a8e5", "可见部分"))
            boxes.extend((d.get("bbox_xywh"),"#fa8d69",d.get("distractor_id","干扰"))
                         for d in row.get("distractors", []))
            note = ("\n可见部分框未填；导出仍为草稿" if
                    row["review_status"] == "manual_confirmed_partial_target_only" else
                    "\n已保存可见部分框；部分遮挡按可见部分中心评测" if
                    row["target_state"] == "partial_occlusion" and
                    row["visible_bbox_xywh"] is not None and row["target_bbox_xywh"] is None else "")
            if row.get("estimated_bbox_xywh") is not None:
                method = row.get("estimate_method") or "待补充"
                note += f"\n估计方法：{method}；人工调整：{bool(row.get('estimate_manual_adjusted'))}"
            elif row.get("estimate_proposal_bbox_xywh") is not None:
                note += "\n外推候选待逐帧确认，可在估计框模式下重新画框调整"
            self.detail.setText(f"已存状态：{row['target_state']}\n审核：{row['review_status']}\n"
                                f"身份：{row['identity_status']}\n画框后点确认{note}")
            mode = self.draw_mode.currentIndex()
            if mode == 0:
                editable_box = self.drawn or row["target_bbox_xywh"] or candidate
            elif mode == 1:
                editable_box = self.visible_drawn or row["visible_bbox_xywh"] or candidate
            elif mode == 2:
                editable_box = (self.estimate_drawn or row.get("estimate_proposal_bbox_xywh") or
                                row["estimated_bbox_xywh"])
            else:
                editable_box = self.distractor_drawn
        else:
            editable_box = (self.drawn, self.visible_drawn, self.estimate_drawn,
                            self.distractor_drawn)[self.draw_mode.currentIndex()]
        if self.drawn: boxes.append((self.drawn,"#00e5ff","当前编辑"))
        if self.visible_drawn: boxes.append((self.visible_drawn,"#f7a8e5","可见部分"))
        if self.estimate_drawn: boxes.append((self.estimate_drawn,"#8cabf5","当前估计"))
        if self.distractor_drawn: boxes.append((self.distractor_drawn,"#fa8d69","当前干扰"))
        self.canvas.set_frame(image,boxes,editable_box)
        self.frame_label.setText(f"{self.fid+1}/{self.info['frame_count']}")
        self.tracks.update()

    def confirm(self):
        eid=self.episode.currentData()
        if not eid: return self.error("请先创建目标")
        row,_=self.project.frame(eid,self.fid)
        state=self.state.currentText()
        if self.visible_drawn is not None and state != "partial_occlusion":
            return self.error("已画可见部分框，请先将右上角状态设为 partial_occlusion 再确认")
        if state == "partial_occlusion":
            visible_box=(self.visible_drawn or self.drawn or row["visible_bbox_xywh"] or
                         row["candidate_bbox_xywh"])
            if visible_box is None:
                return self.error("部分遮挡帧需要可见部分框；请画框或确认候选框")
            box=None
        else:
            box=self.drawn or row["target_bbox_xywh"] or row["candidate_bbox_xywh"]
            visible_box=None
        try:
            self.project.edit(eid,self.fid,state=state,box=box,visible_box=visible_box)
            self.drawn=self.visible_drawn=self.estimate_drawn=None
            self.forget_pending_boxes("drawn", "visible_drawn", "estimate_drawn")
            self.tracks.invalidate()
            self.show_frame()
            return True
        except Exception as e: self.error(e)
        return False

    def confirm_current(self, advance=False):
        state = self.state.currentText()
        confirmed = (self.confirm() if state in ("visible", "partial_occlusion")
                     else self.confirm_empty())
        if confirmed and advance and self.fid < self.info["frame_count"] - 1:
            self.seek(self.fid + 1)
        return confirmed

    def confirm_without_estimate(self):
        eid = self.episode.currentData()
        if not eid:
            return self.error("请先创建目标")
        state = self.state.currentText()
        if state not in ("full_occlusion", "out_of_view", "ambiguous"):
            return self.error("当前状态需要确认可见目标框")
        try:
            self.project.edit(eid, self.fid, state=state,
                              identity="ambiguous" if state == "ambiguous" else "certain")
            self.estimate_drawn = None
            self.forget_pending_boxes("estimate_drawn")
            self.tracks.invalidate(); self.show_frame()
            return True
        except Exception as exc:
            self.error(exc)
            return False

    def batch_confirm(self):
        eid = self.episode.currentData()
        if not eid: return self.error("请先选择目标")
        if self.process: return self.error("预标注仍在运行，请等待完成或取消")
        if self.play_timer.isActive(): self.toggle_play()
        target_state = self.state.currentText()
        if target_state not in ("visible", "partial_occlusion"):
            return self.error("请先在右上角选择 visible 或 partial_occlusion")
        start, end = sorted((self.fid, self.end_frame_id()))
        try:
            plan = self.project.plan_batch_confirm(eid, start, end, target_state)
        except ValueError as exc:
            return self.error(exc)
        if not plan.candidates:
            return self.error("区间内没有待确认的候选框")
        partial_note = ("部分遮挡候选框须准确包围可见部分；只保存可见部分框，按其中心单列评测。\n" if
                        target_state == "partial_occlusion" else "")
        message = (f"当前目标：{eid}\n第 {start+1}–{end+1} 帧\n"
                   f"将各帧候选框确认为 {target_state} 真值：{len(plan.candidates)} 帧\n"
                   f"保留已有人工真值：{len(plan.preserved)} 帧\n\n"
                   f"{partial_note}请确认你已逐帧查看这段视频，目标身份一致且候选框准确。"
                   "完全遮挡、出画、形变或干扰段应单独复核。")
        answer = QMessageBox.question(
            self, "批量确认候选框", message,
            QMessageBox.Yes | QMessageBox.No, QMessageBox.No)
        if answer != QMessageBox.Yes: return
        try:
            accepted = self.project.apply_batch_confirm(plan)
            self.tracks.invalidate()
            self.show_frame()
            self.statusBar().showMessage(f"已批量确认 {accepted} 帧；原有人工真值未改动")
        except ValueError as exc:
            self.error(exc)

    def confirm_empty(self):
        eid=self.episode.currentData()
        if not eid: return self.error("请先创建目标")
        state=self.state.currentText()
        if state=="visible": return self.error("请先选择遮挡、出画或不确定状态")
        row,_=self.project.frame(eid,self.fid)
        estimate=(self.estimate_drawn or row.get("estimate_proposal_bbox_xywh") or row.get("estimated_bbox_xywh")
                  if state in ("full_occlusion","out_of_view","ambiguous") else None)
        details = None
        if estimate is not None:
            dialog = EstimateDialog(self.fid, self.info["frame_count"], row, self)
            if dialog.exec() != QDialog.Accepted:
                return
            details = dialog.details
        try:
            self.project.edit(eid,self.fid,state=state,estimate=estimate,estimate_details=details,
                              identity="ambiguous" if state == "ambiguous" else "certain")
            self.drawn=self.visible_drawn=self.estimate_drawn=None
            self.forget_pending_boxes("drawn", "visible_drawn", "estimate_drawn")
            self.tracks.invalidate()
            self.show_frame()
            return True
        except Exception as e: self.error(e)
        return False

    def delete_estimate(self):
        eid = self.episode.currentData()
        if not eid or not self.project or not self.info:
            return self.error("请先打开项目并选择目标")
        self.canvas.cancel_drag()
        had_pending = self.estimate_drawn is not None
        self.estimate_drawn = None
        self.forget_pending_boxes("estimate_drawn")
        try:
            had_saved = self.project.delete_estimate(eid, self.fid)
        except Exception as exc:
            return self.error(exc)
        self.show_frame()
        if had_saved:
            self.statusBar().showMessage("已删除当前帧估计框和外推候选；遮挡状态未变，可用“撤销本帧”恢复")
        elif had_pending:
            self.statusBar().showMessage("已删除当前帧未保存的估计框")
        else:
            self.statusBar().showMessage("当前帧没有估计框或外推候选")

    def undo(self):
        eid=self.episode.currentData()
        if eid: self.project.undo(eid,self.fid); self.tracks.invalidate(); self.show_frame()

    def redo(self):
        eid=self.episode.currentData()
        if eid: self.project.redo(eid,self.fid); self.tracks.invalidate(); self.show_frame()

    def propagate(self, direction):
        eid=self.episode.currentData()
        if not eid or self.process: return
        row,_=self.project.frame(eid,self.fid)
        box=row["target_bbox_xywh"]
        if (not box or row["review_status"] != "manual_confirmed_visible" or
                row["identity_status"] != "certain"):
            return self.error("推理起点需要身份明确、人工确认的完整可见目标框")
        end=self.end_frame_id()
        if (end-self.fid)*direction <= 0: return self.error("传播终点方向无效")
        self.job_revision={i:self.project.frame(eid,i)[1] for i in range(min(self.fid,end),max(self.fid,end)+1)}
        model=("siamabc","fear","csrt")[self.engine.currentIndex()]
        python=SOURCE_ROOT/(".venvs/siamabc/bin/python" if model=="siamabc" else
                            ".venvs/fear/bin/python" if model=="fear" else ".venvs/annotation-desktop/bin/python")
        repo=SOURCE_ROOT/("repos/siamabc" if model=="siamabc" else "repos/fear")
        weights=repo/("assets/S_Tiny/model_S_Tiny_v1.pt" if model=="siamabc" else
                      "evaluate/checkpoints/FEAR-XS-NoEmbs.ckpt")
        self.current_model = model
        self.model_hash = hashlib.sha256(weights.read_bytes()).hexdigest() if model!="csrt" else None
        args=["-m","tools.annotation_desktop.worker","--video",self.info["path"],"--model",model,
              "--repo",str(repo),"--weights",str(weights),"--anchor",str(self.fid),
              "--start",str(self.fid),"--end",str(end),"--box",*map(str,box)]
        self.pending=b""; self.process=QProcess(self)
        self.process.setWorkingDirectory(str(ROOT)); self.process.readyReadStandardOutput.connect(lambda:self.read_candidates(eid))
        self.process.readyReadStandardError.connect(self.read_error)
        self.process.finished.connect(self.finished)
        self.process.start(str(python),args)
        self.statusBar().showMessage("自动预标注运行中")

    def read_candidates(self,eid):
        self.pending+=bytes(self.process.readAllStandardOutput())
        while b"\n" in self.pending:
            line,self.pending=self.pending.split(b"\n",1)
            try:
                item=json.loads(line)
                fid=item["frame_id"]
                if item["box"] is not None:
                    self.project.candidate(eid,fid,item["box"],self.job_revision[fid],self.current_model,self.model_hash)
                self.statusBar().showMessage(f"已预标注帧 {fid+1}")
            except (ValueError,KeyError) as e: self.statusBar().showMessage(f"候选被跳过：{e}")
        self.show_frame()

    def read_error(self):
        self.statusBar().showMessage(bytes(self.process.readAllStandardError()).decode(errors="replace")[-250:])

    def finished(self, code, _status):
        self.process=None
        self.statusBar().showMessage("预标注完成" if code==0 else f"推理退出：{code}；请检查终端/模型环境")
        self.show_frame()

    def cancel(self):
        if self.process: self.process.kill()

    def export(self):
        eid=self.episode.currentData()
        if not eid: return self.error("请先创建目标")
        path=QFileDialog.getExistingDirectory(self,"选择导出目录")
        if path:
            output = self.project.export(Path(path)/eid,eid)
            self.statusBar().showMessage("已导出："+str(Path(path)/eid))
            metadata = json.loads((output / "annotation_metadata.json").read_text())
            if metadata["draft"]:
                QMessageBox.information(self, "已导出草稿",
                                        "标注包仍是草稿；请检查待确认帧、旧口径帧和事件边界。\n"
                                        + self.review_report_text())

    def review_report_text(self):
        eid = self.episode.currentData()
        if not eid or not self.info:
            return "请先选择目标并导入视频"
        rows = [self.project.frame(eid, fid)[0] for fid in range(self.info["frame_count"])]
        pending = [fid + 1 for fid, row in enumerate(rows)
                   if row["review_status"] == "needs_human_review"]
        missing = [fid + 1 for fid, row in enumerate(rows)
                   if ((row["target_state"] == "visible" and row["target_bbox_xywh"] is None) or
                       (row["target_state"] == "partial_occlusion" and row["visible_bbox_xywh"] is None))]
        legacy = [fid + 1 for fid, row in enumerate(rows)
                  if row.get("annotation_policy_version") != "1.1"]
        proposals = [fid + 1 for fid, row in enumerate(rows)
                     if row.get("estimate_proposal_bbox_xywh") is not None]
        def describe(name, frames):
            sample = "、".join(map(str, frames[:10]))
            return f"{name}：{len(frames)} 帧" + (f"（如第 {sample} 帧）" if frames else "")
        return "\n".join((describe("待确认", pending), describe("可见但缺框", missing),
                          describe("旧口径待复核", legacy), describe("外推候选待确认", proposals)))

    def review_report(self):
        QMessageBox.information(self, "标注检查", self.review_report_text())


def main():
    app=QApplication(sys.argv)
    window=Window(); window.show()
    sys.exit(app.exec())


if __name__=="__main__": main()
