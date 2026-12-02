"""Regression coverage for interactive video navigation."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

import numpy as np
from PySide6.QtWidgets import QApplication

from .app import Window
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


if __name__ == "__main__":
    unittest.main()
