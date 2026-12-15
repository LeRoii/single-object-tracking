"""Decode small frame previews without seeking the live video or touching SQLite."""
from concurrent.futures import ThreadPoolExecutor
from threading import Event

import cv2
from PySide6.QtCore import QTimer

POOL = ThreadPoolExecutor(max_workers=2, thread_name_prefix="previews")


def decode(path, jobs, cancelled):
    cap = cv2.VideoCapture(path)
    result = []
    try:
        pos = 0
        for fid, paint in jobs:
            if cancelled.is_set():
                break
            if fid < pos or fid-pos > 48:
                cap.set(cv2.CAP_PROP_POS_FRAMES, fid)
                pos = fid
            while pos < fid and cap.grab():
                pos += 1
            ok, frame = cap.read()
            result.append(paint(frame) if ok and pos == fid else None)
            pos += 1
        return result
    finally:
        cap.release()


class Thumbnails:
    def __init__(self, parent):
        self.poll = QTimer(parent)
        self.poll.timeout.connect(self.check)
        self.cancelled = Event()

    def stop(self):
        self.cancelled.set()
        self.poll.stop()

    def start(self, path, jobs, receive):
        self.stop()
        self.cancelled = Event()
        self.future = POOL.submit(decode, path, jobs, self.cancelled)
        self.receive = receive
        self.poll.start(40)

    def check(self):
        if self.future.done():
            self.poll.stop()
            try:
                images = self.future.result()
            except cv2.error:
                images = []
            self.receive(images)
