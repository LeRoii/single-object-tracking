"""Local human review. Proposals, revisions and locked labels stay separate."""
import argparse
from collections import Counter
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
from threading import Lock
from urllib.parse import urlsplit

from .io_utils import digest, dump, rows, write_rows

COUNTS = {"calibration": 300, "frozen": 600}
FLAGS = ("parked", "pushing", "passenger", "crossing", "occlusion", "background")


def read_index(root, split, images=False):
    selection = json.loads((root/"selection.json").read_text())
    idx = root/f"{split}.jsonl"
    sha = digest(idx)
    if sha != selection["splits"][split]["sha256"]:
        raise ValueError("modified review proposals")
    values = list(rows(idx))
    if len(values) != COUNTS[split]:
        raise ValueError("incomplete review selection")
    for i, item in enumerate(values):
        if (item["split"] != split or item["id"] != f"{split}_{i:05d}"
                or item["image"] != f"images/{item['id']}.jpg"):
            raise ValueError("wrong item or split")
        if images and digest(root/item["image"]) != item["image_sha256"]:
            raise ValueError(f"modified image {item['id']}")
    return values, sha


def inputs(root, split):
    """The detector may cache predictions before review, without seeing proposals."""
    records, sha = read_index(root, split)
    return [{k: item[k] for k in ("id", "image", "image_sha256")} for item in records], sha


def validate_boxes(boxes, is_ignore=False):
    if not isinstance(boxes, list) or len(boxes) > 500:
        raise ValueError("invalid annotation count")
    seen = set()
    for box in boxes:
        if (not isinstance(box, list) or len(box) != (4 if is_ignore else 5)
                or any(type(v) is not int for v in box)
                or not is_ignore and box[0] not in range(3)):
            raise ValueError("invalid object class or coordinates")
        x, y, right, bottom = box[-4:]
        if not (0 <= x < right <= 416 and 0 <= y < bottom <= 416) or tuple(box) in seen:
            raise ValueError("duplicate or out-of-bounds box")
        seen.add(tuple(box))


def validate_review(record):
    if not isinstance(record, dict) or record.get("status") not in ("reviewed", "uncertain"):
        raise ValueError("invalid status")
    if not isinstance(record.get("reviewer"), str) or not 1 <= len(record["reviewer"].strip()) <= 80:
        raise ValueError("reviewer required")
    if (not isinstance(record.get("flags"), list) or any(f not in FLAGS for f in record["flags"])
            or len(set(record["flags"])) != len(record["flags"])):
        raise ValueError("unknown scene flag")
    validate_boxes(record.get("boxes"))
    validate_boxes(record.get("ignore"), True)
    if record["status"] == "reviewed" and record.get("all_checked") is not True:
        raise ValueError("human confirmation of all targets required")


def latest(root, item):
    directory = root/"revisions"/item["id"]
    last = max(directory.glob("*.json"), default=None)
    if last is None:
        return None
    record = json.loads(last.read_text())
    validate_review(record)
    if any(record[k] != item[k] for k in ("id", "image_sha256", "split")):
        raise ValueError("review identity mismatch")
    if last.stem != f"{record['revision']:06d}":
        raise ValueError("revision mismatch")
    return record


def record_review(root, item, data):
    validate_review(data)
    if (root/f"locked-{item['split']}").exists():
        raise ValueError("labels are locked")
    if data.get("image_sha256") != item["image_sha256"] or digest(root/item["image"]) != item["image_sha256"]:
        raise ValueError("image identity mismatch")
    old = latest(root, item)
    revision = old["revision"] if old else 0
    if data.get("revision") != revision:
        raise ValueError("stale edit, reload before saving")
    new = {k: data[k] for k in ("reviewer", "status", "all_checked", "boxes", "ignore", "flags")}
    new.update(id=item["id"], split=item["split"], image_sha256=item["image_sha256"],
               revision=revision+1, saved_at=datetime.now(timezone.utc).isoformat())
    folder = root/"revisions"/item["id"]
    folder.mkdir(parents=True, exist_ok=True)
    dump(folder/f"{revision+1:06d}.json", new)
    return new


def coverage(reviews, split):
    counts = Counter(t[0] for r in reviews for t in r["boxes"])
    flags = Counter(f for r in reviews for f in r["flags"])
    if min(counts[c] for c in range(3)) < (100 if split == "frozen" else 1):
        raise ValueError("insufficient per-class human labels")
    if split == "frozen" and set(FLAGS)-flags.keys():
        raise ValueError(f"missing scene coverage {sorted(set(FLAGS)-flags.keys())}")
    return {str(k): n for k, n in counts.items()}, dict(flags)


def freeze(root, split):
    values, sha = read_index(root, split, images=True)
    reviews = [latest(root, v) for v in values]
    missing = [v["id"] for v, r in zip(values, reviews) if not r or r["status"] != "reviewed"]
    if missing:
        raise ValueError(f"{len(missing)} not confirmed by a human, first {missing[0]}")
    counts, flags = coverage(reviews, split)
    folder = root/f"locked-{split}"
    folder.mkdir(exist_ok=False)
    write_rows(folder/"truth.jsonl", reviews)
    summary = dict(input_sha256=sha, split=split, status="human_reviewed",
                   truth_sha256=digest(folder/"truth.jsonl"), classes=dict(counts),
                   flags=dict(flags), locked_at=datetime.now(timezone.utc).isoformat())
    dump(folder/"manifest.json", summary)
    print(summary)


def locked(root, split):
    items, sha = read_index(root, split, images=True)
    folder = root/f"locked-{split}"
    if not (folder/"manifest.json").is_file():
        raise ValueError("human-reviewed truth required, automatic proposals are not ground truth")
    info = json.loads((folder/"manifest.json").read_text())
    truth = folder/"truth.jsonl"
    if (info["input_sha256"] != sha or info["status"] != "human_reviewed"
            or info["split"] != split or info["truth_sha256"] != digest(truth)):
        raise ValueError("locked truth mismatch")
    values = list(rows(truth))
    if len(items) != len(values):
        raise ValueError("missing reviews")
    for item, value in zip(items, values):
        if latest(root, item) != value or value["status"] != "reviewed":
            raise ValueError("review history mismatch")
    if coverage(values, split) != (info["classes"], info["flags"]):
        raise ValueError("locked class or scene coverage mismatch")
    return values, sha, info["truth_sha256"]


def review_server(root, port, recheck=None):
    proposals = {item["id"]: item for split in COUNTS for item in read_index(root, split)[0]}
    queue = {}
    if recheck:
        for entry in json.loads(recheck.read_text()):
            key = entry["id"]
            item = proposals[key]
            previous = latest(root, item)
            if (key in queue or entry["image_sha256"] != item["image_sha256"]
                    or not previous or not 1 <= entry["revision"] <= previous["revision"]
                    or not all(isinstance(entry[k], str) and entry[k] for k in ("category", "hint"))):
                raise ValueError("invalid recheck entry")
            queue[key] = entry
    html = Path(__file__).with_name("review.html").read_bytes()
    # Keep revision checks and writes atomic with respect to other requests.
    revisions = Lock()

    class Handler(BaseHTTPRequestHandler):
        timeout = 15

        def respond(self, obj, mime="application/json", status=200):
            body = obj if isinstance(obj, bytes) else json.dumps(obj, ensure_ascii=False).encode()
            self.send_response(status)
            self.send_header("Content-Type", mime)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("X-Frame-Options", "DENY")
            self.end_headers()
            self.wfile.write(body)

        def local(self):
            # An SSH or IDE tunnel preserves the browser's loopback Host and port.
            hosts = self.headers.get_all("Host", [])
            if len(hosts) != 1:
                return False
            match = re.fullmatch(r"(?:localhost|127\.0\.0\.1|\[::1\]):([1-9][0-9]{0,4})", hosts[0])
            return match is not None and int(match[1]) <= 65535

        def do_GET(self):
            if not self.local():
                return self.send_error(403)
            path = urlsplit(self.path).path
            if path == "/":
                return self.respond(html, "text/html; charset=utf-8")
            if path == "/recheck":
                result = []
                with revisions:
                    for key, entry in queue.items():
                        r = latest(root, proposals[key])
                        status = r["status"] if r["revision"] > entry["revision"] else "pending"
                        result.append([key, status, entry["category"], entry["hint"]])
                return self.respond(result)
            if path == "/index":
                result = []
                with revisions:
                    for item in proposals.values():
                        r = latest(root, item)
                        result.append([item["id"], r["status"] if r else "pending"])
                return self.respond(result)
            route = re.fullmatch(r"/(image|item)/([a-z]+_\d{5})", path)
            if not route or route[2] not in proposals:
                return self.send_error(404)
            item = proposals[route[2]]
            if route[1] == "image":
                return self.respond((root/item["image"]).read_bytes(), "image/jpeg")
            with revisions:
                review = latest(root, item)
            return self.respond(dict(id=item["id"], split=item["split"], boxes=item["boxes"],
                                     hints=item["masks"], image_sha256=item["image_sha256"],
                                     review=review,
                                     locked=(root/f"locked-{item['split']}").exists()))

        def do_POST(self):
            if (not self.local() or self.headers.get_all("Origin") != ["http://"+self.headers["Host"]]
                    or self.headers.get("Content-Type") != "application/json"):
                return self.send_error(403)
            key = self.path.removeprefix("/item/")
            if not self.path.startswith("/item/") or key not in proposals:
                return self.send_error(404)
            try:
                size = int(self.headers.get("Content-Length", "-1"))
                if not 1 <= size <= 120000:
                    raise ValueError("bad size")
                obj = json.loads(self.rfile.read(size))
                with revisions:
                    saved = record_review(root, proposals[key], obj)
                return self.respond(saved)
            except (ValueError, KeyError, TypeError, OSError) as exc:
                return self.respond(dict(error=str(exc)), status=409)

    return ThreadingHTTPServer(("127.0.0.1", port), Handler)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True, type=Path)
    p.add_argument("--port", default=8768, type=int)
    p.add_argument("--recheck", type=Path, help="optional list of review IDs, base revisions and notes")
    p.add_argument("--lock", choices=COUNTS)
    args = p.parse_args()
    if args.lock:
        freeze(args.root, args.lock)
    else:
        with review_server(args.root, args.port, args.recheck) as server:
            print(f"http://127.0.0.1:{server.server_port}", flush=True)
            server.serve_forever()
