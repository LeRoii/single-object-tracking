"""Rebuild automatic proxy samples from untouched pixels for a paired ablation."""
import argparse
import json
from pathlib import Path

from .io_utils import digest, dump, read_image, rows, save_image, write_rows


def build(dataset, out):
    path = dataset/"proxy.jsonl"
    if digest(path) != json.loads((dataset/"report.json").read_text())["proxy"]["sha256"]:
        raise ValueError("wrong proxy identity")
    out.mkdir(parents=True, exist_ok=False)
    (out/"images/proxy").mkdir(parents=True)
    records = []
    for item in rows(path):
        if (item["split"] != "proxy" or item["augmentation"] != "identity"
                or item["image"] != f"images/proxy/{item['id']}.jpg"):
            raise ValueError("unexpected item")
        x, y, r, b = item["roi"]
        image = read_image(item["source_image"])[y:b, x:r]
        if image.shape != (416, 416, 3):
            raise ValueError("unexpected crop")
        dest = out/item["image"]
        save_image(dest, image)
        sha = digest(dest)
        if item["masked"] == 0 and sha != item["image_sha256"]:
            raise ValueError("source or encoding changed")
        records.append({**item, "original_masked": item["masked"], "masked": 0.,
                        "image_sha256": sha})
    write_rows(out/"proxy.jsonl", records)
    info = dict(proxy=dict(sha256=digest(out/"proxy.jsonl"), samples=len(records)),
                source_sha256=digest(path), scope="automatic unmasked diagnostic")
    dump(out/"report.json", info)
    print(info)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--dataset", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    build(a.dataset, a.out)
