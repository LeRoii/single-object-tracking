"""Regression coverage for interactive video navigation."""
import os
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

import numpy as np
from PySide6.QtCore import QCoreApplication, QEvent, QPoint, QRect, Qt
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication, QDialog, QLineEdit, QMessageBox

from .app import Canvas, DistractorDialog, EstimateDialog, Window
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

    def tearDown(self):
        for widget in list(QApplication.topLevelWidgets()):
            if isinstance(widget, Window):
                widget.deleteLater()
        QCoreApplication.sendPostedEvents(None, QEvent.DeferredDelete)
        QApplication.processEvents()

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

    def test_state_first_review_flow_preserves_confirmed_frames(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "review-flow.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 4}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            original = project.frame(eid, 0)[0]
            self.assertTrue(project.candidate(eid, 1, [6, 5, 10, 10], 0))
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(3)
            window.refresh_episodes(); window.seek(1); window.end.setValue(3)
            window.state.setCurrentText("visible")
            window.mark_range()
            self.assertEqual(project.frame(eid, 0)[0], original)
            self.assertEqual(project.frame(eid, 1)[0]["review_status"], "needs_human_review")
            self.assertEqual(project.frame(eid, 1)[0]["candidate_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            self.assertIn("待确认：3 帧", window.review_report_text())
            self.assertTrue(window.confirm_current(True))
            self.assertEqual(window.fid, 2)
            self.assertEqual(project.frame(eid, 1)[0]["target_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            window.state.setCurrentText("partial_occlusion")
            self.assertEqual(window.draw_mode.currentText(), "可见部分框")
            window.on_box([8, 5, 6, 10])
            self.assertTrue(window.confirm_current(True))
            self.assertEqual(window.fid, 3)
            self.assertIsNone(project.frame(eid, 2)[0]["target_bbox_xywh"])
            self.assertEqual(project.frame(eid, 2)[0]["visible_bbox_xywh"], [8.0, 5.0, 6.0, 10.0])
            window.state.setCurrentText("full_occlusion")
            self.assertTrue(window.confirm_without_estimate())
            self.assertEqual(project.frame(eid, 3)[0]["review_status"], "manual_confirmed_no_bbox")
            self.assertIsNone(project.frame(eid, 3)[0]["estimated_bbox_xywh"])
            self.assertIn("待确认：0 帧", window.review_report_text())
            with patch.object(window, "propagate") as launch:
                window.preannotate_video()
            launch.assert_called_once_with(1)
            self.assertEqual(window.fid, 0)
            self.assertEqual(window.end.value(), 4)
            window.close(); project.db.close()

    def test_candidate_distractor_preserves_truth_and_reuses_previous_id(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "distractors.sqlite")
            info = {"width": 48, "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("1", 0, [5, 5, 10, 10], category="car")
            project.add_distractor(eid, 0, "2", [20, 5, 10, 10])
            project.candidate(eid, 1, [21, 5, 10, 10], 0)
            project.edit(eid, 1, state="partial_occlusion", visible_box=[6, 5, 10, 5])
            before, _ = project.frame(eid, 1)
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(2)
            window.refresh_episodes(); window.seek(1)

            def accept(dialog):
                self.assertEqual(dialog.ids.currentText(), "2")
                self.assertEqual(dialog.category.text(), "car")
                return QDialog.Accepted

            with patch.object(DistractorDialog, "exec", accept):
                window.action_buttons["candidate_distractor"].click()
                with patch.object(QMessageBox, "question", return_value=QMessageBox.No):
                    window.save_candidate_distractor()
            after, _ = project.frame(eid, 1)
            self.assertEqual(after.pop("distractors"), [{"distractor_id": "2", "category": "car",
                             "bbox_xywh": before["candidate_bbox_xywh"], "same_class": True}])
            self.assertEqual(after, before)
            project.undo(eid, 1)
            self.assertEqual(project.frame(eid, 1)[0], before)
            project.redo(eid, 1)
            project.add_distractor(eid, 1, "3", [34, 5, 10, 10], "car")
            window.seek(2)
            with patch.object(window, "error") as warning:
                window.save_candidate_distractor()
                warning.assert_called_once()
            window.distractor_drawn = [35, 5, 10, 10]

            def choose(dialog):
                self.assertEqual(dialog.ids.currentText(), "")
                self.assertEqual(dialog.ids.count(), 2)
                dialog.ids.setCurrentIndex(1)
                dialog.category.setText("truck")
                return QDialog.Accepted

            with patch.object(DistractorDialog, "exec", choose):
                window.action_buttons["save_distractor"].click()
            saved, = project.frame(eid, 2)[0]["distractors"]
            self.assertEqual(saved["distractor_id"], "3")
            self.assertFalse(saved["same_class"])
            window.close(); project.db.close()

    def test_event_uses_displayed_frame_numbers(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "events.sqlite")
            info = {"width": 48, "height": 32, "fps": 30, "frame_count": 188}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(187)
            window.end.setMaximum(188)
            window.refresh_episodes()
            self.assertEqual(window.end.minimum(), 1)
            window.seek(182)
            self.assertEqual(window.end.value(), 183)
            window.event_type.setCurrentText("same_class_distractor")
            window.end.setValue(188)
            window.add_event()
            event, = project.events(eid)
            self.assertEqual((event["start_frame"], event["end_frame"]), (182, 187))
            self.assertEqual(window.event_list.currentText(), "same_class_distractor：第 183–188 帧")
            window.close(); project.db.close()

    def test_backward_navigation_reads_a_block_instead_of_seeking_each_frame(self):
        window = Window()
        capture = FakeCapture()
        window.cap = capture
        window.info = {"frame_count": 80, "fps": 30}
        window.slider.setMaximum(79)
        frame_bytes = 32 * 48 * 3
        with patch("tools.annotation_desktop.app.FRAME_CACHE_BYTES", frame_bytes * 30):
            for fid in range(61):
                window.seek(fid)
            for fid in range(59, 9, -1):
                window.seek(fid)
                self.assertEqual(int(window.canvas.frame[0, 0, 0]), fid)
        self.assertLessEqual(len(capture.set_calls), 2)
        self.assertIn(7, capture.read_calls)
        self.assertIn(30, capture.read_calls)

    def test_compact_layout_keeps_all_timeline_lanes_visible(self):
        for width, height in ((1280, 720), (1600, 900)):
            with self.subTest(size=(width, height)):
                window = Window()
                window.resize(width, height)
                window.show()
                QApplication.processEvents()
                self.assertEqual(window.tracks.height(), 94)
                self.assertLessEqual(window.tracks.geometry().bottom(),
                                     window.centralWidget().height())
                self.assertGreaterEqual(window.canvas.width(), 480)
                self.assertGreaterEqual(window.canvas.height(), 270)
                timeline_y = window.tracks.y()
                for group in window.advanced_groups.values():
                    group.toggle.setChecked(True)
                QApplication.processEvents()
                self.assertGreater(window.action_scroll.verticalScrollBar().maximum(), 0)
                window.action_scroll.verticalScrollBar().setValue(
                    window.action_scroll.verticalScrollBar().maximum())
                QApplication.processEvents()
                self.assertEqual(window.tracks.y(), timeline_y)
                self.assertTrue(window.action_buttons["confirm"].isVisible())
                window.close()

    def test_shortcuts_edit_frames_and_pause_inside_input_controls(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "keys.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 20}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(19)
            window.refresh_episodes(); window.show()
            window.canvas.setFocus(); QApplication.processEvents()
            QTest.keyClick(window.canvas, Qt.Key_Right)
            self.assertEqual(window.fid, 1)
            QTest.keyClick(window.canvas, Qt.Key_Right, Qt.ShiftModifier)
            self.assertEqual(window.fid, 11)
            QTest.keyClick(window.canvas, Qt.Key_Left, Qt.ShiftModifier)
            self.assertEqual(window.fid, 1)
            QTest.keyClick(window.canvas, Qt.Key_3)
            self.assertEqual(window.draw_mode.currentText(), "估计框")
            QTest.keyClick(window.canvas, Qt.Key_3, Qt.ControlModifier)
            self.assertEqual(window.state.currentText(), "full_occlusion")
            QTest.keyClick(window.canvas, Qt.Key_1, Qt.ControlModifier)
            window.draw_mode.setCurrentText("目标框")
            window.on_box([6, 5, 10, 10])
            QTest.keyClick(window.canvas, Qt.Key_Return, Qt.ControlModifier)
            self.assertEqual(project.frame(eid, 1)[0]["target_bbox_xywh"], [6.0, 5.0, 10.0, 10.0])
            QTest.keyClick(window.canvas, Qt.Key_Z, Qt.ControlModifier)
            self.assertEqual(project.frame(eid, 1)[0]["review_status"], "needs_human_review")
            QTest.keyClick(window.canvas, Qt.Key_Z, Qt.ControlModifier | Qt.ShiftModifier)
            self.assertEqual(project.frame(eid, 1)[0]["review_status"], "manual_confirmed_visible")
            window.on_box([7, 5, 10, 10])
            QTest.keyClick(window.canvas, Qt.Key_Escape)
            self.assertIsNone(window.drawn)
            QTest.keyClick(window.canvas, Qt.Key_Right)
            QTest.keyClick(window.canvas, Qt.Key_3, Qt.ControlModifier)
            QTest.keyClick(window.canvas, Qt.Key_Return, Qt.ControlModifier | Qt.ShiftModifier)
            self.assertEqual(project.frame(eid, 2)[0]["target_state"], "full_occlusion")
            self.assertIsNone(project.frame(eid, 2)[0]["target_bbox_xywh"])
            with patch("tools.annotation_desktop.app.QFileDialog.getExistingDirectory",
                       return_value="") as choose_export:
                QTest.keyClick(window.canvas, Qt.Key_E, Qt.ControlModifier)
            choose_export.assert_called_once()

            editor = QLineEdit(window)
            editor.show(); editor.setFocus(); QApplication.processEvents()
            mode_before_editor = window.draw_mode.currentText()
            QTest.keyClicks(editor, "12")
            self.assertEqual(editor.text(), "12")
            self.assertEqual(window.draw_mode.currentText(), mode_before_editor)
            before = window.fid
            QTest.keyClick(editor, Qt.Key_Right)
            self.assertEqual(window.fid, before)
            saved = project.frame(eid, 2)[0]
            QTest.keyClick(editor, Qt.Key_Z, Qt.ControlModifier)
            self.assertNotEqual(editor.text(), "12")
            self.assertEqual(project.frame(eid, 2)[0], saved)
            window.state.setFocus(); QApplication.processEvents()
            draw_before = window.draw_mode.currentText()
            QTest.keyClick(window.state, Qt.Key_3)
            self.assertEqual(window.draw_mode.currentText(), draw_before)
            before = window.fid
            window.state.activated.emit(window.state.currentIndex())
            QApplication.processEvents()
            self.assertIs(QApplication.focusWidget(), window.canvas)
            QTest.keyClick(window.canvas, Qt.Key_Right)
            self.assertEqual(window.fid, before + 1)
            window.canvas.setFocus(); QApplication.processEvents()
            QTest.keyClick(window.canvas, Qt.Key_Space)
            self.assertTrue(window.play_timer.isActive())
            QTest.keyClick(window.canvas, Qt.Key_Space)
            self.assertFalse(window.play_timer.isActive())
            window.close(); project.db.close()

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
                dialog.basis.setText("1, 3")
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
            window.refresh_episodes(); window.seek(2); window.end.setValue(4)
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
                self.assertEqual(dialog.basis.text(), "1, 2")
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

    def test_canvas_drag_and_corner_resize_emit_source_boxes_without_saving(self):
        canvas = Canvas()
        canvas.resize(640, 400)
        canvas.show()
        QApplication.processEvents()
        canvas.set_frame(np.zeros((100, 160, 3), dtype=np.uint8),
                         [([40, 25, 20, 20], "#8cabf5", "外推候选")],
                         [40, 25, 20, 20])
        canvas.set_zoom(2.0)
        emitted = []
        canvas.box_drawn.connect(emitted.append)

        def point(x, y):
            return QPoint(round(canvas.offset.x() + x * canvas.scale),
                          round(canvas.offset.y() + y * canvas.scale))

        center, moved = point(50, 35), point(55, 39)
        QTest.mousePress(canvas, Qt.LeftButton, pos=center)
        QTest.mouseMove(canvas, moved)
        QTest.mouseRelease(canvas, Qt.LeftButton, pos=moved)
        self.assertEqual(len(emitted), 1)
        for actual, expected in zip(emitted[-1], [45, 29, 20, 20]):
            self.assertAlmostEqual(actual, expected, delta=0.3)
        canvas.set_frame(canvas.frame, [], emitted[-1])
        corner, larger = point(65, 49), point(69, 52)
        QTest.mousePress(canvas, Qt.LeftButton, pos=corner)
        QTest.mouseMove(canvas, larger)
        QTest.mouseRelease(canvas, Qt.LeftButton, pos=larger)
        self.assertEqual(len(emitted), 2)
        for actual, expected in zip(emitted[-1], [45, 29, 24, 23]):
            self.assertAlmostEqual(actual, expected, delta=0.3)
        canvas.set_frame(canvas.frame, [], emitted[-1])
        center = point(57, 40)
        QTest.mousePress(canvas, Qt.LeftButton, pos=center)
        QTest.mouseMove(canvas, point(60, 40))
        self.assertTrue(canvas.cancel_drag())
        QTest.mouseRelease(canvas, Qt.LeftButton, pos=point(60, 40))
        self.assertEqual(len(emitted), 2)
        canvas.close()

    def test_editing_estimate_proposal_waits_for_confirmation_and_preserves_provenance(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "drag-estimate.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 3}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.edit(eid, 1, state="visible", box=[6, 5, 10, 10])
            project.edit(eid, 2, state="full_occlusion")
            plan = project.plan_forward_estimates(eid, 2, 2)
            project.apply_forward_estimates(plan)
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(2)
            window.refresh_episodes(); window.seek(2)
            window.state.setCurrentText("full_occlusion")
            window.draw_mode.setCurrentText("估计框")
            window.show(); QApplication.processEvents()
            box = window.canvas.editable_box
            self.assertEqual(box, [7.0, 5.0, 10.0, 10.0])
            center = QPoint(round(window.canvas.offset.x() + 12 * window.canvas.scale),
                            round(window.canvas.offset.y() + 10 * window.canvas.scale))
            moved = center + QPoint(round(2 * window.canvas.scale), 0)
            QTest.mousePress(window.canvas, Qt.LeftButton, pos=center)
            window.draw_mode.setCurrentText("目标框")
            QTest.mouseRelease(window.canvas, Qt.LeftButton, pos=moved)
            self.assertIsNone(window.drawn)
            self.assertIsNone(window.estimate_drawn)
            window.draw_mode.setCurrentText("估计框")
            QTest.mousePress(window.canvas, Qt.LeftButton, pos=center)
            QTest.mouseMove(window.canvas, moved)
            QTest.mouseRelease(window.canvas, Qt.LeftButton, pos=moved)
            for actual, expected in zip(window.estimate_drawn, [9.0, 5.0, 10.0, 10.0]):
                self.assertAlmostEqual(actual, expected, delta=0.03)
            self.assertIsNone(project.frame(eid, 2)[0]["estimated_bbox_xywh"])
            self.assertEqual(project.frame(eid, 2)[0]["estimate_proposal_bbox_xywh"], box)
            with patch.object(EstimateDialog, "exec", lambda dialog:
                              (dialog.validate_and_accept(), dialog.result())[1]):
                window.confirm_empty()
            saved = project.frame(eid, 2)[0]
            for actual, expected in zip(saved["estimated_bbox_xywh"], [9.0, 5.0, 10.0, 10.0]):
                self.assertAlmostEqual(actual, expected, delta=0.03)
            self.assertEqual(saved["estimate_initial_bbox_xywh"], box)
            self.assertTrue(saved["estimate_manual_adjusted"])
            window.on_box([10, 5, 10, 10])
            window.canvas.setFocus(); QApplication.processEvents()
            QTest.keyClick(window.canvas, Qt.Key_Delete, Qt.ControlModifier)
            self.assertIsNone(window.estimate_drawn)
            cleared = project.frame(eid, 2)[0]
            self.assertEqual(cleared["target_state"], "full_occlusion")
            self.assertIsNone(cleared["estimated_bbox_xywh"])
            self.assertIsNone(cleared["estimate_initial_bbox_xywh"])
            window.undo()
            self.assertEqual(project.frame(eid, 2)[0], saved)
            window.close(); project.db.close()

    def test_dragging_saved_truth_and_visible_part_requires_explicit_confirmation(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Project(Path(directory) / "drag-truth.sqlite")
            info = {"path": "/sample.mp4", "sha256": "test", "width": 48,
                    "height": 32, "fps": 30, "frame_count": 2}
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)", (json.dumps(info),))
            eid = project.add_episode("car", 0, [5, 5, 10, 10])
            project.edit(eid, 1, state="partial_occlusion", visible_box=[8, 5, 8, 10])
            window = Window(); window.project = project; window.info = info
            window.cap = FakeCapture(); window.slider.setMaximum(1)
            window.refresh_episodes(); window.show(); QApplication.processEvents()

            def move_one_pixel(box):
                scale, offset = window.canvas.scale, window.canvas.offset
                center = QPoint(round(offset.x() + (box[0] + box[2] / 2) * scale),
                                round(offset.y() + (box[1] + box[3] / 2) * scale))
                target = center + QPoint(round(scale), 0)
                QTest.mousePress(window.canvas, Qt.LeftButton, pos=center)
                QTest.mouseMove(window.canvas, target)
                QTest.mouseRelease(window.canvas, Qt.LeftButton, pos=target)

            window.seek(0)
            move_one_pixel([5, 5, 10, 10])
            self.assertEqual(project.frame(eid, 0)[0]["target_bbox_xywh"], [5.0, 5.0, 10.0, 10.0])
            self.assertAlmostEqual(window.drawn[0], 6, delta=0.03)
            window.confirm()
            self.assertAlmostEqual(project.frame(eid, 0)[0]["target_bbox_xywh"][0], 6, delta=0.03)

            window.seek(1)
            window.state.setCurrentText("partial_occlusion")
            window.draw_mode.setCurrentText("可见部分框")
            move_one_pixel([8, 5, 8, 10])
            self.assertEqual(project.frame(eid, 1)[0]["visible_bbox_xywh"], [8.0, 5.0, 8.0, 10.0])
            self.assertAlmostEqual(window.visible_drawn[0], 9, delta=0.03)
            window.confirm()
            row = project.frame(eid, 1)[0]
            self.assertAlmostEqual(row["visible_bbox_xywh"][0], 9, delta=0.03)
            self.assertIsNone(row["target_bbox_xywh"])
            window.close(); project.db.close()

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
            window.confirm_current()
            self.assertEqual(project.frame(eid, 1)[0]["target_bbox_xywh"], [7.0, 5.0, 10.0, 10.0])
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
            window.end.setMaximum(3)
            window.refresh_episodes()
            window.end.setValue(3)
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
            window.end.setMaximum(3)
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
