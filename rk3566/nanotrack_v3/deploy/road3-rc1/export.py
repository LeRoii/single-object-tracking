#!/usr/bin/env python3
"""Export a clean, pinned RC1 checkout as separate inputs, board and SDK archives."""
import argparse
import gzip
import hashlib
import io
from pathlib import Path
import re
import subprocess
import tarfile

import audit
from offline import ROOT, INPUTS, check, sha

NT = ROOT.parents[1]
SUB = "deploy/road3-rc1"
RESEARCH = "39116ca93340f09438753d5fb0f4a2a911ae0fb0"


def git(*args):
    return subprocess.check_output(["git", *args], cwd=NT, text=True).strip()


def record(files):
    return "".join(f"{hashlib.sha256(b).hexdigest()}  {p}\n" for p,b in sorted(files.items()))


def archive(path, label, files, revision):
    files = {**files, "SOURCE": f"Road3-RC1\ncommit={revision}\ninputs_sha256={INPUTS}\n".encode()}
    files["SHA256SUMS"] = record(files).encode()
    with path.open("xb") as out:
        with gzip.GzipFile(filename="", mode="wb", fileobj=out, mtime=0) as gz:
            with tarfile.open(mode="w", fileobj=gz) as tar:
                for name, data in sorted(files.items()):
                    member = tarfile.TarInfo(f"{label}/{name}")
                    member.mode = 0o755 if name.endswith(".sh") else 0o644
                    member.size = len(data)
                    tar.addfile(member, io.BytesIO(data))
    with tarfile.open(path) as tar:
        check(len(tar.getmembers()) == len(files), path)
        for m in tar:
            check(m.isfile() and m.name.startswith(label+"/") and
                  tar.extractfile(m).read() == files[m.name[len(label)+1:]], m.name)
    print(path.name, len(files), path.stat().st_size, sha(path))


def board_files():
    # Unmodified CMake, including the support files required by the Debug tests.
    names = {"CMakeLists.txt", "tests/test_verify_board_schema.sh", "tests/test_a8_stop.py",
             "tests/road3_rc1_offline.cmake", "scripts/verify_board.sh", "adapters/a8/stop-test.sh",
             "adapters/a8/native-lib_impl.cpp", "tools/verify_detector_manifest.py",
             "tools/rknn_targets.py", "tests/road3_rc1_invalid_init.cpp", "tests/road3_rc1_offline.cpp"}
    names.update(re.findall(r"(?<![\w./])((?:src|tools|tests)/[\w./-]+\.cpp)\b",
                            (NT/"CMakeLists.txt").read_text()))
    for folder in ("include","tests","adapters/a8","tools","tools/preprocess_experiment",
                   "tools/corner_experiment"):
        names.update(str(p.relative_to(NT)) for p in (NT/folder).glob("*.hpp"))
    for test in ["test_controller_support.cpp", "test_cli.cpp"]:
        for conf in re.findall(r'"([\w-]+\.conf)"', (NT/"tests"/test).read_text()):
            if (NT/"config"/conf).is_file():
                names.add("config/"+conf)
    for source in ["offline.py", "offline-cases.plan", "offline-videos.sha256"]:
        names.add(SUB+"/"+source)
    return names


def source(names, revision):
    tracked = set(git("ls-files").splitlines())
    check(set(names) <= tracked, "untracked input " + str(set(names)-tracked))
    result = {}
    for name in sorted(names):
        path = NT/name
        check(not path.is_symlink() and path.resolve() == path, name)
        data = path.read_bytes()
        check(data == subprocess.check_output(
            ["git","show",revision+":rk3566/nanotrack_v3/"+name], cwd=NT), name)
        result[name] = data
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--commit", required=True)
    a = parser.parse_args()
    check(git("rev-parse","HEAD") == a.commit and len(a.commit) == 40 and
          not git("status","--porcelain","--untracked-files=all"), "use a clean, exact commit")
    git("merge-base","--is-ancestor",RESEARCH,"HEAD")
    # The Debug CLI alone has a GTK window visibility fix. Keep it pinned
    # separately. No production translation unit or algorithm may diverge.
    changed = git("diff","--relative","--name-only",RESEARCH,"HEAD","--","src","include","config")
    check(changed == "src/main.cpp" and sha(NT/"src/main.cpp") ==
          "59b632f06b31f5b1972827d4b33d4053deee4d3068597b3306a1c6616bfb4a1a",
          "algorithm core or Debug CLI changed")
    inputs = audit.verify_inputs(a.stage)
    models = {name:(a.stage/name).read_bytes() for name in [*inputs, "config/inputs.sha256"]}
    for rel in ("controller.conf","inputs.sha256","production-deployment.conf"):
        check(models["config/"+rel] == (ROOT/"config"/rel).read_bytes(), rel)
    names = board_files()
    sdk = {str(p.relative_to(NT)) for p in audit.files()}
    check(sdk <= names, "board source misses production files")
    sdk_extra = {SUB+"/"+f for f in ("ai/CMakeLists.txt", "runtime/start.sh", "runtime/stop.sh",
                  "runtime/with-video-config.c", "runtime/OPERATE.md", "package.py")}
    all_src = source(names | sdk | sdk_extra, a.commit)
    overlay = {("ai_alg/road3/"+name): all_src[name] for name in sdk}
    overlay["ai_alg/CMakeLists.txt"] = all_src[SUB+"/ai/CMakeLists.txt"]
    overlay.update({name[len(SUB)+1:]: all_src[name] for name in sdk_extra
                    if not name.endswith("CMakeLists.txt")})
    a.out.mkdir(parents=True, exist_ok=False)
    for label, content in [("inputs",models), ("board",{k:all_src[k] for k in names}), ("sdk",overlay)]:
        archive(a.out/f"Road3-RC1-{label}.tar.gz",label,content,a.commit)
    with (a.out/"ARCHIVES.sha256").open("x") as f:
        for item in sorted(a.out.glob("*.tar.gz")):
            f.write(f"{sha(item)}  {item.name}\n")


if __name__ == "__main__":
    main()
