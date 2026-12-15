"""Qt integration checks for presentation mode and frame identity."""
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM","offscreen")
from PySide6.QtCore import Qt, QSettings
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication

from .app import Window
from .replay import layers, moments
from .store import Project
from .test_app import FakeCapture


class PresentationTest(unittest.TestCase):
    def test_replay_navigation_is_read_only(self):
        app = QApplication.instance() or QApplication([])
        with tempfile.TemporaryDirectory() as d:
            settings = QSettings(str(Path(d)/"prefs.ini"),QSettings.IniFormat)
            with patch("tools.annotation_desktop.app.QSettings",return_value=settings):
                w = Window()
            project = w.project = Project(Path(d)/"review.sqlite")
            info = w.info = dict(path="/sample.mp4",width=48,height=32,frame_count=12,fps=2)
            with project.db:
                project.db.execute("INSERT INTO video VALUES(1,?)",(json.dumps(info),))
            eid = project.add_episode("1",0,[1,2,5,7])
            project.edit(eid,5,state="full_occlusion")
            project.add_event(eid,"full_occlusion",5,5)
            project.candidate(eid,6,[25,10,5,7],0)
            project.edit(eid,6,state="partial_occlusion",visible_box=[5,10,6,6])
            for i in range(7,10):
                project.edit(eid,i,state="visible",box=[5,10,6,10])
            w.cap = FakeCapture()
            w.slider.setMaximum(11)
            w.refresh_episodes()
            w.resize(1280,720)
            w.show()
            w.seek(6)
            writes = project.db.total_changes
            with patch("tools.annotation_desktop.thumbnails.Thumbnails.start"):
                w.switch_mode()
                QTest.qWait(100)
                self.assertTrue(w.reviewing)
                view = w.replay
                self.assertEqual(view.ui.property("frame"),6)
                self.assertIn(7,view.keys)
                self.assertEqual(view.ui.property("total"),12)
                self.assertFalse(w.shortcuts["confirm"][0].isEnabled())
                QTest.keyClick(view,Qt.Key_Z,Qt.ControlModifier)
                QTest.keyClick(view,Qt.Key_Return,Qt.ControlModifier)
                view.command("event",0)
                self.assertEqual(w.fid,1)
                view.ui.setProperty("looping",True)
                view.command("seek",9)
                w.advance()
                self.assertEqual(w.fid,1)
                view.command("seek",6)
                view.command("edit",0)
                self.assertEqual(w.fid,6)
                self.assertFalse(w.reviewing)
                self.assertTrue(w.shortcuts["confirm"][0].isEnabled())
                self.assertEqual(project.db.total_changes,writes)
                self.assertEqual(w.state.currentText(),"partial_occlusion")
            w.close()
            project.db.close()
            w.deleteLater()
            app.processEvents()

    def test_unreviewed_candidate_never_becomes_reappearance(self):
        rows = [dict(target_state="full_occlusion"),
                dict(target_state="visible",candidate_bbox_xywh=[1,1,10,8],
                     review_status="needs_human_review")]
        self.assertFalse(layers(rows[1])[0])
        self.assertEqual(moments(rows,0,0),{0:"完全遮挡"})
