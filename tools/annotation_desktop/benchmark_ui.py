"""Measure sequential review latency on the canonical desktop dataset."""
import argparse
import json
import os
from pathlib import Path
import statistics
import tempfile
import time

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtWidgets import QApplication

from .app import SOURCE_ROOT, Window
from .store import Project


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--dataset", type=Path, default=SOURCE_ROOT / "data/occ_video_1")
    parser.add_argument("--start", type=int, default=30)
    parser.add_argument("--count", type=int, default=30)
    args = parser.parse_args()
    app = QApplication([])
    with tempfile.TemporaryDirectory() as tmp:
        window = Window()
        window.show()
        window.project = Project(Path(tmp) / "benchmark.sqlite")
        window.info = window.project.create_video(args.dataset / "1.mp4")
        window.attach_video()
        window.project.import_existing(args.dataset / "ground_truth/car_002")
        window.refresh_episodes()
        app.processEvents()
        times = []
        for fid in range(args.start, args.start + args.count):
            start = time.perf_counter()
            window.seek(fid)
            app.processEvents()
            times.append((time.perf_counter() - start) * 1000)
        print(json.dumps({"frames": args.count, "start_frame": args.start,
                          "mean_ms": round(statistics.mean(times), 2),
                          "median_ms": round(statistics.median(times), 2),
                          "max_ms": round(max(times), 2)}))


if __name__ == "__main__":
    main()
