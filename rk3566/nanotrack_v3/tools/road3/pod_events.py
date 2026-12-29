"""Probe fully hidden and newly visible car windows with preloaded device outputs."""
import argparse
import json
from pathlib import Path

from .io_utils import digest, dump, read_image, rows, write_rows
from .pod_calibration import BINARY, chunks, manifests, read_predictions
from .recovery_tiers import describe, event, pair_stats, probe
from .temporal_calibration import CARS
from .vehicle import verify

LEVELS = {"v8": .60, "tune": .60, "n11": .65, "q11": .65}


def select(trace):
    selected, last, gap, future = [], {}, set(), set()
    for r in trace:
        name, frame, box = r["target"], r["frame"], r["truth"]
        if r["state"] in ("full_occlusion", "out_of_view"):
            selected.append(dict(r, previous=last[name], offset=None))
            if r["state"] == "full_occlusion":
                gap.add(name)
        if box is not None:
            if r["state"] != "visible":
                raise ValueError("unsupported visible truth")
            if name in gap:
                future.update((name, frame+d, d) for d in (0, 3, 6))
                gap.remove(name)
            for d in (0, 3, 6):
                if (name, frame, d) in future:
                    selected.append(dict(r, previous=last[name], offset=d))
                    future.remove((name, frame, d))
            last[name] = box
    # A clip can end while the target is absent. It never contributes a return.
    if future:
        raise ValueError("incomplete return events")
    return selected


def prepare(vehicle, pod, save):
    if digest(vehicle/"identity.json") != CARS:
        raise ValueError("wrong vehicle trace")
    verify(vehicle)
    selected = select(rows(vehicle/"trace.jsonl"))
    if len(selected) != 196 or len(set(r["id"] for r in selected)) != 196:
        raise ValueError("unexpected event count")
    entries = {r["id"]: r for r in rows(vehicle/"vehicle.jsonl")}
    folder = pod/"payload"/"events"
    output = pod/"events.jsonl"
    if save:
        folder.mkdir()
        write_rows(output, selected)
    elif list(rows(output)) != selected:
        raise ValueError("changed event selection")
    hashes = {}
    padded = selected + selected[:4]
    for i in range(4):
        file = folder/f"{i}.bgr"
        with file.open("xb" if save else "rb") as stream:
            for item in padded[i*50:i*50+50]:
                row = entries[item["id"]]
                img = vehicle/row["image"]
                if digest(img) != row["image_sha256"]:
                    raise ValueError("changed image")
                bgr = read_image(img).tobytes()
                if save:
                    stream.write(bgr)
                elif stream.read(len(bgr)) != bgr:
                    raise ValueError("changed input pixels")
            if not save and file.stat().st_size != 50*416*416*3:
                raise ValueError("unexpected size")
        hashes[i] = digest(file)
    return padded, hashes


def evaluate_events(records, high):
    from collections import Counter, defaultdict
    hidden = defaultdict(lambda: defaultdict(list))
    returns = defaultdict(list)
    for rec in records:
        entry = probe(rec, rec["raw"], rec["previous"], high)
        if rec["offset"] is None:
            hidden[rec["state"]][rec["target"]].append(entry)
        else:
            returns[rec["target"]].append(entry)
    results = {k: event(v) for k, v in returns.items()}
    if len(results) != 9:
        raise ValueError("missing event")
    summary = {}
    for state, targets in hidden.items():
        stats, pairs = Counter(), Counter()
        for frames in targets.values():
            for f in frames:
                stats.update(describe(f))
            pairs.update(pair_stats(frames, 3)[0])
        summary[state] = dict(frames=stats, pairs=pairs)
    for name in ("strong", "combined"):
        summary[name] = dict(first=sum(int(v["probes"][0][name+"_hit"]) for v in results.values()),
                             total=sum(int(f[name+"_hit"]) for v in results.values() for f in v["probes"]),
                             two=sum(int(v[name+"_two"]) for v in results.values()))
    return dict(events=results, summary=summary, high=high)


def run(vehicle, pod, save, check):
    padded, hashes = prepare(vehicle, pod, save)
    if save:
        return
    log = pod/"events.log"
    blocks = chunks(log.read_text())
    if set(blocks) != {f"{m}.{i}" for m in LEVELS for i in range(4)}:
        raise ValueError("incorrect batches")
    if digest(pod/"payload"/"probe") != BINARY:
        raise ValueError("unexpected probe")
    report = dict(inputs=hashes, log=digest(log), vehicle=CARS, selection=digest(pod/"events.jsonl"),
                  scope="196 fixed windows, no tracking or action", binary=BINARY, promotion=False)
    for name, high in LEVELS.items():
        _, ids = manifests(pod/"payload", name)
        data = read_predictions(blocks, name, ids, hashes, padded, batches=4)
        if any(a["raw"] != b["raw"] for a, b in zip(data[:4], data[-4:])):
            raise ValueError("repeated predictions changed")
        report[name] = dict(identity=ids, **evaluate_events(data[:-4], high))
        print(name, report[name]["summary"])
    path = pod/"events.json"
    if check:
        if json.loads(path.read_text()) != json.loads(json.dumps(report)):
            raise ValueError("changed event report")
    else:
        dump(path, report)
    print(digest(path))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--vehicle", required=True, type=Path)
    p.add_argument("--pod", required=True, type=Path)
    p.add_argument("--prepare", action="store_true")
    p.add_argument("--check-only", action="store_true")
    a = p.parse_args()
    run(a.vehicle, a.pod, a.prepare, a.check_only)
