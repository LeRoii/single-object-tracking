from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from road3.size_effect import paired_counts, summarize


def test_resolution_change_tracks_individual_matches():
    def row(sizes, scores):
        boxes = [[0, 0, 0, side, side] for side in sizes]
        detections = [[0, value, *b[1:]] for b, value in zip(boxes, scores)]
        return dict(id=str(sizes), boxes=boxes, raw=detections, ignore=[], image_sha256="test")
    sizes = [15, 16, 32, 64, 96, 160, 161]
    a = [row([size], [.8]) for size in sizes]
    b = [row([size], [.24]) for size in sizes]
    a[0], b[0] = b[0], a[0]
    counts = paired_counts(list(range(1, 8)), a, b)
    report = summarize(counts)
    assert report["priority"]["lost"] == [4, 0, 0]
    assert report["under16"]["gained"] == [1, 0, 0]
    assert report["all"]["lost"] == [6, 0, 0]
    assert report["96_160"]["gt"] == [2, 0, 0]
    assert report["over160"]["lost"] == [1, 0, 0]
    assert report["all"]["recall_change_interval"][1] is None
    with pytest.raises(ValueError, match="different inputs"):
        paired_counts(["parent"], a[:1], b[-1:])
