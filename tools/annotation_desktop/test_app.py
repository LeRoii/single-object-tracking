"""Regression coverage for interactive video navigation."""
import os
import unittest

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

import numpy as np
from PySide6.QtWidgets import QApplication

from .app import Window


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
        cls.app = QApplication.instance() or QApplication([])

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


if __name__ == "__main__":
    unittest.main()
