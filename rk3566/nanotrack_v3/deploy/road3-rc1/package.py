#!/usr/bin/env python3
"""Cross-build owner only. Assemble previously locked, manually supplied A8 artifacts.
Never runs or uploads the ELF, accesses a pod, or grants production approval.
"""
import argparse
import gzip
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

SDK = Path(__file__).resolve().parent
INPUTS = "c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636"
HOST_LIB = "fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040"
ABI = "32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f"
PREFIX = "/app/road3-rc1"


def require(test, msg):
    if not test:
        raise ValueError(msg)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory(path):
    result = {}
    for line in path.read_text().splitlines():
        digest, name = line.split("  ", 1)
        require(re.fullmatch("[0-9a-f]{64}", digest) and name not in result and
                re.fullmatch(r"[\w./+-]+", name) and ".." not in Path(name).parts, line)
        result[name] = digest
    return result


def verify_export(root, commit):
    require((root/"SOURCE").read_text() ==
            f"Road3-RC1\ncommit={commit}\ninputs_sha256={INPUTS}\n", root)
    entries = inventory(root/"SHA256SUMS")
    require("SOURCE" in entries, root)
    for name, digest in entries.items():
        f = root/name
        require(not Path(name).is_absolute() and f.is_file() and not f.is_symlink() and
                f.resolve() == f and sha(f) == digest, f)
    return entries


def inspect(path, role):
    require(path.is_file() and not path.is_symlink(), path)
    env = dict(os.environ, LC_ALL="C")
    def read(tool, *args):
        return subprocess.check_output([tool, *args, str(path)], env=env, text=True, errors="replace")
    h, d, p = read("readelf", "-hW"), read("readelf", "-dW"), read("readelf", "-lW")
    require(re.search(r"Machine:\s+AArch64\b", h) and "ELF64" in h and
            "little endian" in h and re.search(r"Type:\s+(DYN|EXEC)\b", h), path)
    require("(RPATH)" not in d and "(RUNPATH)" not in d, "remove build search path: "+str(path))
    needed = set(re.findall(r"\(NEEDED\).*?\[([^]]+)\]", d))
    require(all(re.fullmatch(r"[\w.+-]+", n) for n in needed), "nonportable shared object name")
    if role == "lib":
        sonames = re.findall(r"\(SONAME\).*?\[([^]]+)\]", d)
        require("Requesting program interpreter:" not in p and
                (not sonames or sonames == [path.name]), path)
        return needed
    require("Requesting program interpreter: /lib/ld-linux-aarch64.so.1]" in p, path)
    strings = read("strings", "-a")
    for marker in ("nanotrack_rk3588_", "visdrone9", "detector-416", "detector-rk3566",
                   "HOST_A8 ", "HOST_CLIP ", "DEBUG_READY ", "ONNXRuntime", ".onnx",
                   "road3_host_replay", "offline-cases", "occ_video_1", "ground_truth"):
        require(marker.lower() not in strings.lower(), f"{path}: unexpected {marker}")
    if role == "app":
        for marker in (INPUTS, PREFIX+"/config/production-deployment.conf",
                       PREFIX+"/log/frames.csv", "Road3-RC1", "AI_READY candidate=",
                       "detector=YOLOv8n-640-INT8 classes=person,rider,vehicle"):
            require(marker in strings, f"missing {marker}")
        require("librknnrt.so" in needed, path)
        symbols = read("nm", "-g", "--defined-only")
        for func in ["tracker_detector_init", "do_tracker_detector", "sr_infer_frame", "sr_model_init"]:
            require(len(re.findall(r"^[a-fA-F0-9]+ T "+func+r"$", symbols, re.M)) == 1, func)
        require(not re.search(r"__wrap_(tracker_detector_init|do_tracker_detector|write_serial|rknn_init)",
                              symbols), "instrumented app")
    else:
        for marker in ("/param_data/systemconf.ini", PREFIX+"/log", PREFIX+"/bin/viewlink_app",
                       "RC1_PRIVATE", "--check", "--start"):
            require(marker in strings, f"wrong namespace helper: {marker}")
    return needed


def library_closure(app, helper, libs):
    direct = inspect(app, "app") | inspect(helper, "wrapper")
    pending, used = set(direct), set()
    while pending:
        name = pending.pop()
        if name not in libs or name in used:
            continue
        used.add(name)
        pending.update(inspect(libs[name], "lib") - used)
    require(used == set(libs), "unreferenced library in --lib")
    return direct


def assemble(a):
    for value in (a.commit, a.board_record, a.coordinator_lock):
        require(re.fullmatch(r"[0-9a-f]{40}", value) and value != "0"*40, "need exact Git IDs")
    sidecar = a.out.with_name(a.out.name+".sha256")
    require(not a.out.exists() and not sidecar.exists(), "do not overwrite a release")
    sdk = verify_export(SDK, a.commit)
    meta = verify_export(a.inputs, a.commit)
    index = a.inputs/"config/inputs.sha256"
    require(sha(index) == INPUTS and sha(a.host_lib) == HOST_LIB and sha(a.native_header) == ABI,
            "source, host ABI or input mismatch")
    source = inventory(index)
    require("config/inputs.sha256" in meta and "package.py" in sdk and
            "ai_alg/CMakeLists.txt" in sdk, "incomplete export")
    require(len(source) == 9 and all(meta[name] == sha(a.inputs/name) == digest
            for name, digest in source.items()), "model/config mismatch")
    for name in ("start.sh","stop.sh","OPERATE.md","with-video-config.c"):
        require("runtime/"+name in sdk, name)
    dependencies = inventory(a.dependencies)
    require(all(re.fullmatch(r"/(?:usr/)?lib(?:64)?/[\w.+/-]+|/app/lib/[\w.+/-]+", n)
                for n in dependencies), "unexpected device path")
    libs = {p.name:p for p in a.lib}
    require(len(libs) == len(a.lib) and all(re.fullmatch(r"lib[\w+.-]+\.so(?:\.\d+)*", n)
            and not n.startswith(("libc.so","libpthread.so","libdl.so","libm.so","libstdc++.so",
                                  "librknnrt.so")) for n in libs), "invalid local library")
    device_names = {Path(n).name for n in dependencies}
    require(len(device_names)==len(dependencies) and device_names.isdisjoint(libs),
            "a library cannot have two declared sources")
    runtime = [v for n,v in dependencies.items() if Path(n).name == "librknnrt.so"]
    require(len(runtime)==1, "record one expected device RKNN runtime")
    direct = library_closure(a.app, a.helper, libs)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)/"road3-rc1"
        additions = {name:a.inputs/name for name in [*source,"config/inputs.sha256"]}
        additions.update({"bin/viewlink_app":a.app, "bin/with-video-config":a.helper,
                          "dependencies.sha256":a.dependencies})
        additions.update({k:SDK/"runtime"/k for k in ("start.sh","stop.sh","OPERATE.md")})
        additions.update({"lib/"+k:v for k,v in libs.items()})
        for name, item in additions.items():
            dest = root/name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(item, dest)
            dest.chmod(0o755 if name.startswith("bin/") or name.endswith(".sh") else 0o644)
            require(sha(dest) == sha(item), dest)
        for name in ("lib","log","runs","private"):
            (root/name).mkdir(mode=0o700, exist_ok=True)
        (root/"VERSION").write_text(
            f"candidate=Road3-RC1\ncommit={a.commit}\ninputs_sha256={INPUTS}\n"
            f"board_record={a.board_record}\ncoordinator_lock={a.coordinator_lock}\n"
            f"host_lib_sha256={HOST_LIB}\nnative_header_sha256={ABI}\n"
            f"runtime_sha256={runtime[0]}\nprogram_sha256={sha(a.app)}\nhelper_sha256={sha(a.helper)}\n"
            f"direct_dependencies={','.join(sorted(direct))}\nacceptance=pending_human_test\n")
        names = sorted([*additions, "VERSION"])
        (root/"SHA256SUMS").write_text("".join(f"{sha(root/n)}  {n}\n" for n in names))
        for checkfile in ["SHA256SUMS","config/inputs.sha256"]:
            subprocess.run(["sha256sum","-c",checkfile], cwd=root, check=True, stdout=subprocess.DEVNULL)
        with a.out.open("xb") as out, gzip.GzipFile(filename="", mode="wb", fileobj=out, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as t:
                for item in [root,*sorted(root.rglob("*"))]:
                    info = t.gettarinfo(str(item), str(item.relative_to(root.parent)))
                    info.mtime = info.uid = info.gid = 0
                    info.uname = info.gname = ""
                    if item.is_file():
                        with item.open("rb") as src:
                            t.addfile(info, src)
                    else:
                        t.addfile(info)
        with tarfile.open(a.out) as t:
            actual = {m.name:m for m in t if m.isfile()}
            expected = {"road3-rc1/"+n for n in [*names, "SHA256SUMS"]}
            require(actual.keys() == expected, "unexpected package contents")
            for path, m in actual.items():
                require(hashlib.sha256(t.extractfile(m).read()).hexdigest() == sha(root.parent/path),
                        "archive verification failed: "+path)
    line = f"{sha(a.out)}  {a.out.name}"
    with sidecar.open("x") as out:
        out.write(line + "\n")
    print(line)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("commit","board-record","coordinator-lock"):
        p.add_argument("--"+key, required=True)
    for key in ("inputs","host-lib","native-header","app","helper","dependencies","out"):
        p.add_argument("--"+key, required=True, type=Path)
    p.add_argument("--lib", action="append", default=[], type=Path)
    assemble(p.parse_args())
