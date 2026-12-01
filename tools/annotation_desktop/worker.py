"""Subprocess protocol: one JSON line per model candidate."""
import argparse
from contextlib import redirect_stdout
import json
from pathlib import Path
import sys

import cv2


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--video", required=True)
    p.add_argument("--model", choices=("fear", "siamabc", "csrt"), default="fear")
    p.add_argument("--repo")
    p.add_argument("--weights")
    p.add_argument("--anchor", type=int, required=True)
    p.add_argument("--start", type=int, required=True)
    p.add_argument("--end", type=int, required=True)
    p.add_argument("--box", nargs=4, type=float, required=True)
    a = p.parse_args()
    step = 1 if a.end >= a.start else -1
    if not min(a.start, a.end) <= a.anchor <= max(a.start, a.end):
        raise ValueError("anchor must be within propagation range")
    cap = cv2.VideoCapture(a.video)
    if not cap.isOpened():
        raise ValueError("cannot open video")

    def read(fid):
        cap.set(cv2.CAP_PROP_POS_FRAMES, fid)
        ok, frame = cap.read()
        if not ok:
            raise ValueError(f"cannot decode frame {fid}")
        return frame

    frame = read(a.anchor)
    if a.model == "fear":
        root = Path(__file__).resolve().parents[2]
        sys.path.insert(0, str(root / "scripts"))
        from run_fear_video import FearAdapter
        repo = Path(a.repo).resolve()
        tracker = FearAdapter(repo, repo / "model_training/config", "fear_tracker", a.weights)
        tracker.initialize(frame, a.box)
        update = tracker.update
    elif a.model == "siamabc":
        root = Path(__file__).resolve().parents[2]
        sys.path.insert(0, str(root / "scripts"))
        from run_siamabc_video import SiamABCAdapter
        repo = Path(a.repo).resolve()
        with redirect_stdout(sys.stderr):
            tracker = SiamABCAdapter(repo, repo / "core/config", "SiamABC_tracker", "S_Tiny", a.weights)
        tracker.initialize(frame, a.box)
        update = tracker.update
    else:
        tracker = cv2.TrackerCSRT_create()
        tracker.init(frame, tuple(round(v) for v in a.box))

        def update(image):
            ok, box = tracker.update(image)
            return box if ok else None

    print(json.dumps({"frame_id": a.anchor, "box": a.box}), flush=True)
    for fid in range(a.anchor + step, a.end + step, step):
        box = update(read(fid))
        print(json.dumps({"frame_id": fid, "box": list(map(float, box)) if box is not None else None}), flush=True)
    cap.release()


if __name__ == "__main__":
    main()
