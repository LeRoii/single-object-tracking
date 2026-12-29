"""Immutable dataset manifests and training inputs."""
import hashlib
import json
from pathlib import Path


def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for part in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(part)
    return h.hexdigest()


def dump(path, obj):
    with open(path, "x", encoding="utf8") as stream:
        json.dump(obj, stream, ensure_ascii=False, sort_keys=True, indent=2, allow_nan=False)
        stream.write("\n")


def write_rows(path, rows):
    with open(path, "x", encoding="utf8") as stream:
        for row in rows:
            stream.write(json.dumps(row, sort_keys=True, allow_nan=False) + "\n")


def rows(path):
    with open(path, encoding="utf8") as stream:
        for line in stream:
            yield json.loads(line)


def read_image(path):
    import cv2

    image = cv2.imread(str(path), cv2.IMREAD_COLOR | cv2.IMREAD_IGNORE_ORIENTATION)
    if image is None:
        raise ValueError(f"unreadable image {path}")
    return image


def mask_uncertain(image, boxes, masks):
    """Neutralize ambiguous pixels. Never paint over a retained annotation."""
    import numpy as np

    mask = np.zeros(image.shape[:2], dtype=np.uint8)
    for x1, y1, x2, y2 in masks:
        mask[y1:y2, x1:x2] = 1
    for _, x1, y1, x2, y2 in boxes:
        mask[y1:y2, x1:x2] = 0
    image[mask > 0] = 114
    return float(mask.mean())


def save_image(path, image):
    import cv2

    if not cv2.imwrite(str(path), image, [cv2.IMWRITE_JPEG_QUALITY, 96]):
        raise OSError(path)


def save_sample(root, split, name, image, boxes):
    relative = Path("images") / split / (name + ".jpg")
    path = root / relative
    h, w = image.shape[:2]
    lines = []
    for c, x, y, right, bottom in boxes:
        if c not in (0, 1, 2) or not (0 <= x < right <= w and 0 <= y < bottom <= h):
            raise ValueError(f"bad box in {name}")
        lines.append(f"{c} {(x+right)/(2*w):.9f} {(y+bottom)/(2*h):.9f} "
                     f"{(right-x)/w:.9f} {(bottom-y)/h:.9f}\n")
    save_image(path, image)
    label = root / "labels" / split / (name + ".txt")
    label.write_text("".join(lines))
    return dict(id=name, image=str(relative), image_sha256=digest(path),
                label_sha256=digest(label), shape=[w, h], boxes=boxes)
