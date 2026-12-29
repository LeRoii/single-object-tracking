"""Stage the original V4 balanced RK3588 INT8 weights with V5 tracking thresholds."""
import argparse
import hashlib
import json
from pathlib import Path

from verify_detector_manifest import load_and_verify_manifest
from .stage import embedded


SOURCE = {
    "detector-manifest.json": "937925f75a5e7eb41802789fe12359909a2f5b8294bac0b11b5fb37179af7858",
    "detector-rk3588-int8.rknn": "37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0",
    "road3.txt": "77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2",
}
MANIFEST = "detector-manifest.json"


def bundle(source, out, check_only=False):
    # These hashes bind the starting thresholds, architecture, PTQ and label order.
    data = {name: (source/name).read_bytes() for name in SOURCE}
    if any(hashlib.sha256(value).hexdigest() != SOURCE[name] for name, value in data.items()):
        raise ValueError("expected original Road3 INT8 balanced detector")
    info = json.loads(data[MANIFEST])
    info["thresholds"].update(assistance=[.25, .25, .30], recovery_strong=[.40, .50, .60])
    data[MANIFEST] = (json.dumps(info, indent=2, sort_keys=True)+"\n").encode()
    if not check_only:
        out.mkdir(parents=True, exist_ok=False)
        for name, value in data.items():
            with (out/name).open("xb") as stream:
                stream.write(value)
    if (out.is_symlink() or set(p.name for p in out.iterdir()) != set(data)
            or any((out/k).is_symlink() or (out/k).read_bytes() != v for k, v in data.items())):
        raise ValueError("unexpected staged detector files")
    load_and_verify_manifest(out/MANIFEST, expected_target="rk3588")
    embedded(out/info["artifact"]["file"], info)
    return {k: hashlib.sha256(v).hexdigest() for k, v in data.items()}


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--check-only", action="store_true")
    args = p.parse_args()
    print(json.dumps(bundle(args.source, args.out, args.check_only), sort_keys=True))
