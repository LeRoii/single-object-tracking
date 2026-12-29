"""Shared source-pixel XYWH helpers. Prediction alone is never a measurement."""
import math


def box(row, prefix="", legacy=False):
    names = ("x", "y", "width", "height") if legacy else ("x", "y", "w", "h")
    b = tuple(float(row[prefix+k]) for k in names)
    if not all(map(math.isfinite, b)) or min(b[2:]) <= 0:
        raise ValueError("invalid box")
    return b


def center(b):
    x, y, w, h = b
    return x + w/2, y + h/2


def corners(box):
    x, y, w, h = box
    return [x, y, x+w, y+h]


def observed(row):
    return row["accepted"] == row["observation_valid"] == "1"
