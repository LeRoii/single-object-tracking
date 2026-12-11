"""Regression coverage for interactive video navigation."""
import os
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

import numpy as np
from PySide6.QtCore import QPoint, QRect
from PySide6.QtWidgets import QApplication, QDialog, QMessageBox

from .app import Canvas, EstimateDialog, Window
from .store import Project


class FakeCapture:
    def __init__(self):
        self.position = 0
        self.set_calls = []
        self.read_calls = []

    def set(self, _property, frame_id):
        self.position = int(frame_id)
        self.set_calls.append(self.position)
        return True

    def read(self):
        self.read_calls.append(self.position)
        image = np.full((32, 48, 3), self.position, dtype=np.uint8)
        self.position += 1
        return True, image


class NavigationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.config_dir = tempfile.TemporaryDirectory()
        cls.previous_config = os.environ.get("XDG_CONFIG_HOME")
        os.environ["XDG_CONFIG_HOME"] = cls.config_dir.name
        cls.app = QApplication.instance() or QApplication([])

    @classmethod
    def tearDownClass(cls):
        if cls.previous_config is None:
            os.environ.pop("XDG_CONFIG_HOME", None)
        else:
            os.environ["XDG_CONFIG_HOME"] = cls.previous_config
        cls.config_dir.cleanup()

    def test_sequential_and_cached_frames_avoid_random_seek(self):
        window = Window()
        capture = FakeCapture()
        window.cap = capture
        window.info = {"frame_count": 20, "fps": 30}
        window.slider.setMaximum(19)
        for fid in (0, 1, 2, 1, 2, 3, 9, 10):
            window.seek(fid)
            self.assertEqual(int(window.canvas.frame[0, 0, 0]), fid)
        self.assertEqual(capture.set_calls, [9])
        self.assertEqual(capture.read_calls, [0, 1, 2, 3, 9, 10])

    def test_pending_state_stays_selected_across_frames_and_saved_state_is_shown(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "sticky-state.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.edit(eid, 2, state="full_occlusion")
            project.add_episode("person", 0, [20, 5, 10, 10])
            window = Window()
            window.project = project
            window.info = info
            window.cap = FakeCapture()
            window.slider.setMaximum(2)
            window.refresh_episodes()
            window.state.setCurrentText("partial_occlusion")
            saved = project.frame(eid, 2)[0]
            window.seek(1)
            window.seek(2)
            self.assertEqual(window.state.currentText(), "partial_occlusion")
            self.assertIn("已存状态：full_occlusion", window.detail.text())
            self.assertEqual(project.frame(eid, 2)[0], saved)
            window.show_frame()
            self.assertEqual(window.state.currentText(), "partial_occlusion")
            window.episode.setCurrentIndex(1)
            self.assertEqual(window.state.currentText(), "ambiguous")
            project.db.close()

    def test_estimate_dialog_requires_basis_and_confirm_empty_saves_provenance(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "estimate.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            window = Window()
            window.project = project
            window.info = info
            window.cap = FakeCapture()
            window.slider.setMaximum(2)
            window.refresh_episodes()
            window.seek(1)
            window.state.setCurrentText("full_occlusion")
            window.draw_mode.setCurrentText("估计框")
            window.on_box([6, 5, 10, 10])

            def fill_dialog(dialog):
                dialog.method.setCurrentText("bidirectional_interpolation")
                dialog.basis.setText("0, 2")
                dialog.note.setPlainText("遮挡前后位置")
                dialog.uses_future.setChecked(True)
                dialog.validate_and_accept()
                return dialog.result()

            with patch.object(EstimateDialog, "exec", fill_dialog):
                window.confirm_empty()
            row = project.frame(eid, 1)[0]
            self.assertEqual(row["estimated_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            self.assertEqual(row["estimate_method"], "bidirectional_interpolation")
            self.assertIsNone(row["estimate_uncertainty_px"])
            self.assertEqual(row["estimate_basis_frames"], [0, 2])
            self.assertTrue(row["estimate_review_uses_future_frames"])
            self.assertIsNone(row["target_bbox_xywh"])
            window.seek(2)
            window.seek(1)
            self.assertIn("估计方法：bidirectional_interpolation", window.detail.text())
            with patch.object(EstimateDialog, "exec", return_value=QDialog.Rejected):
                window.confirm_empty()
            self.assertEqual(project.frame(eid, 1)[0], row)
            project.db.close()

    def test_forward_button_prefills_full_occlusion_and_manual_edit_keeps_source(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "forward.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 4}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.edit(eid, 1, state="visible", box=[6, 5, 10, 10])
            for fid in (2, 3):
                project.edit(eid, fid, state="full_occlusion")
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(3)
            window.refresh_episodes(); window.seek(2); window.end.setValue(3)
            with patch("tools.annotation_desktop.app.QMessageBox.question",
                       return_value=QMessageBox.Yes):
                window.forward_estimates()
            self.assertEqual(project.frame(eid, 2)[0]["estimate_proposal_bbox_xywh"],
                             [7.0, 5.0, 10.0, 10.0])
            window.state.setCurrentText("full_occlusion")
            window.draw_mode.setCurrentText("估计框")
            window.on_box([8, 5, 10, 10])

            def accept_generated(dialog):
                self.assertEqual(dialog.method.currentText(), "forward_motion")
                self.assertFalse(dialog.method.isEnabled())
                self.assertEqual(dialog.basis.text(), "0, 1")
                dialog.validate_and_accept()
                return dialog.result()

            with patch.object(EstimateDialog, "exec", accept_generated):
                window.confirm_empty()
            row = project.frame(eid, 2)[0]
            self.assertEqual(row["estimated_bbox_xywh"], [8.0, 5.0, 10.0, 10.0])
            self.assertEqual(row["estimate_initial_bbox_xywh"], [7.0, 5.0, 10.0, 10.0])
            self.assertTrue(row["estimate_manual_adjusted"])
            project.db.close()

    def test_zoom_keeps_cursor_anchor_and_small_box_source_coordinates(self):
        canvas = Canvas()
        canvas.resize(640, 400)
        canvas.set_frame(np.zeros((1080, 1920, 3), dtype=np.uint8), [])
        anchor = QPoint(510, 230)
        source_before = ((anchor.x() - canvas.offset.x()) / canvas.scale,
                         (anchor.y() - canvas.offset.y()) / canvas.scale)
        canvas.set_zoom(12.0, anchor)
        source_after = ((anchor.x() - canvas.offset.x()) / canvas.scale,
                        (anchor.y() - canvas.offset.y()) / canvas.scale)
        self.assertAlmostEqual(source_before[0], source_after[0], delta=0.2)
        self.assertAlmostEqual(source_before[1], source_after[1], delta=0.2)
        target = [1000, 500, 14, 12]
        canvas.focus_box(target)
        rect = QRect(round(canvas.offset.x() + target[0] * canvas.scale),
                     round(canvas.offset.y() + target[1] * canvas.scale),
                     round(target[2] * canvas.scale), round(target[3] * canvas.scale))
        mapped = canvas.view_rect_to_box(rect)
        for actual, expected in zip(mapped, target):
            self.assertAlmostEqual(actual, expected, delta=0.2)
        canvas.fit_view()
        self.assertEqual(canvas.zoom, 1.0)
        self.assertEqual(canvas.pan, QPoint())
        canvas.actual_pixels()
        self.assertAlmostEqual(canvas.scale, 1.0, delta=0.001)

    def test_undo_pending_box_preserves_saved_truth_and_earlier_drawings(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "pending.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 2}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            saved = project.frame(eid, 0)[0]
            window = Window()
            window.project = project
            window.info = info
            window.cap = FakeCapture()
            window.slider.setMaximum(1)
            window.refresh_episodes()
            window.on_box([6, 5, 10, 10])
            window.draw_mode.setCurrentText("可见部分框")
            window.on_box([8, 5, 7, 9])
            window.canvas.start = QPoint(10, 10)
            window.canvas.end = QPoint(20, 20)
            window.undo_pending_box()
            self.assertIsNone(window.canvas.start)
            self.assertEqual(window.visible_drawn, [8, 5, 7, 9])
            window.undo_pending_box()
            self.assertIsNone(window.visible_drawn)
            self.assertEqual(window.drawn, [6, 5, 10, 10])
            window.undo_pending_box()
            self.assertIsNone(window.drawn)
            self.assertEqual(project.frame(eid, 0)[0], saved)
            self.assertEqual(window.undo_pending_shortcut.key().toString(), "Esc")
            project.db.close()

    def test_recent_project_reopens_existing_database(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "saved-project.db"
            project = Project(path)
            project.db.close()
            first = Window()
            first.load_project(Project.open_existing(path))
            first.settings.sync()
            second = Window()
            second.open_recent_project()
            self.assertEqual(second.project.path, path)
            self.assertIn(str(path), second.windowTitle())
            first.project.db.close()
            second.project.db.close()

    def test_open_button_selects_existing_db_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "old-project.db"
            project = Project(path)
            project.db.close()
            window = Window()
            with patch("tools.annotation_desktop.app.QFileDialog.getOpenFileName",
                       return_value=(str(path), "")) as choose:
                window.open_project()
            choose.assert_called_once()
            self.assertEqual(window.project.path, path)
            window.project.db.close()

    def test_confirmed_frame_hides_candidate_until_requested(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "candidate.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.candidate(eid, 1, [6, 5, 10, 10], 0, source="siamabc")
            project.edit(eid, 1, state="visible", box=[7, 5, 10, 10])
            window = Window()
            window.project = project
            window.info = info
            window.cap = FakeCapture()
            window.slider.setMaximum(2)
            window.refresh_episodes()
            window.seek(1)
            self.assertIsNone(window.canvas.boxes[0][0])
            self.assertEqual(next(box for box, _, label in window.canvas.boxes if label == "真值"),
                             [7.0, 5.0, 10.0, 10.0])
            window.show_confirmed_candidates.setChecked(True)
            self.assertEqual(window.canvas.boxes[0][0], [6.0, 5.0, 10.0, 10.0])
            self.assertEqual(project.frame(eid, 1)[0]["candidate_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            window.focus_target()
            self.assertGreater(window.canvas.zoom, 1.0)
            self.assertIn("显示比例：", window.zoom_label.text())
            project.db.close()

    def test_batch_button_requires_explicit_review_confirmation(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "batch.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.candidate(eid, 1, [6, 5, 10, 10], 0, source="siamabc")
            project.candidate(eid, 2, [7, 5, 10, 10], 0, source="siamabc")
            window = Window()
            window.project = project
            window.info = info
            window.cap = FakeCapture()
            window.slider.setMaximum(2)
            window.end.setMaximum(2)
            window.refresh_episodes()
            window.end.setValue(2)
            with patch("tools.annotation_desktop.app.QMessageBox.question",
                       return_value=QMessageBox.No):
                window.batch_confirm()
            self.assertEqual(project.frame(eid, 1)[0]["review_status"], "needs_human_review")
            window.state.setCurrentText("partial_occlusion")
            with patch("tools.annotation_desktop.app.QMessageBox.question",
                       return_value=QMessageBox.Yes):
                window.batch_confirm()
            self.assertEqual(project.frame(eid, 1)[0]["review_status"], "manual_confirmed_partial_visible")
            self.assertEqual(project.frame(eid, 2)[0]["review_status"], "manual_confirmed_partial_visible")
            project.db.close()

    def test_confirm_button_accepts_partial_candidate_without_extra_drawing(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "partial.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.candidate(eid, 1, [6, 5, 10, 10], 0, source="siamabc")
            window = Window()
            window.project = project
            window.info = info
            window.cap = FakeCapture()
            window.slider.setMaximum(2)
            window.end.setMaximum(2)
            window.refresh_episodes()
            window.seek(1)
            window.state.setCurrentText("partial_occlusion")
            window.confirm()
            row = project.frame(eid, 1)[0]
            self.assertIsNone(row["target_bbox_xywh"])
            self.assertEqual(row["visible_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            self.assertEqual(row["review_status"], "manual_confirmed_partial_visible")
            window.visible_drawn = [8, 5, 8, 10]
            window.state.setCurrentText("visible")
            with patch.object(window, "error") as warning:
                window.confirm()
            warning.assert_called_once()
            self.assertEqual(project.frame(eid, 1)[0]["visible_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            self.assertEqual(window.visible_drawn, [8, 5, 8, 10])
            window.state.setCurrentText("partial_occlusion")
            window.confirm()
            self.assertEqual(project.frame(eid, 1)[0]["visible_bbox_xywh"], [8.0, 5.0, 8.0, 10.0])
            window.seek(2)
            window.seek(1)
            self.assertIn(([8.0, 5.0, 8.0, 10.0], "#f7a8e5", "可见部分"), window.canvas.boxes)
            project.db.close()


if __name__ == "__main__":
    unittest.main()
