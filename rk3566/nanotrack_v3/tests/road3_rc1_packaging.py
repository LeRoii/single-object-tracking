#!/usr/bin/env python3
"""Packaging-only test. No device, ELF execution, mounts, signals or production package."""
import argparse
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]/"deploy/road3-rc1"
sys.path.insert(0,str(ROOT))
import package as pkg


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def reject(f, *args):
    try:
        f(*args)
    except ValueError:
        return
    raise RuntimeError(f"accepted unexpected {args}")


def executable(path, command):
    path.write_text("#!/bin/sh\nset -eu\n"+command+"\n")
    path.chmod(0o755)


def check_launcher(root, work):
    # Substitute every device and OS probe in a disposable shell script.
    # Only --check can run, even if the production script changes.
    config = work/"systemconf.ini"
    config.write_text("fixture\n")
    loader = work/"ld-fixture"
    lib = work/"librknnrt.so"
    lib.write_text("fixture library\n")
    shadow = work/"shadow"
    shadow.mkdir()
    shutil.copyfile(lib, shadow/lib.name)
    guard = work/"unexpected-app-call"
    executable(root/"bin/viewlink_app", f"touch {guard}\nexit 99")
    executable(root/"bin/with-video-config", '[ "$1" = --check ] || exit 2')
    device = work/"compatible"
    device.write_bytes(b"rockchip,rk3588\0")
    start = root/"start.sh"
    s = start.read_text()
    for a,b in (("/app/road3-rc1",str(root)), ("/param_data/systemconf.ini",str(config)),
                ("/lib/ld-linux-aarch64.so.1",str(loader)), ("/proc/device-tree/compatible",str(device)),
                ("/app/bin/viewlink_app",str(work/"stock")), ("/sys/kernel/debug",str(work/"debug")),
                ("/mnt/sdcard /run/media/mmcblk1p1 /run/media/sdcard /update",str(work/"media")),
                ('$(uname -m)',"aarch64"), ('$(id -u)',"0"), (":/app/lib:/usr/lib", "")):
        require(a in s,a)
        s = s.replace(a,b)
    start.write_text(s.split('nohup "$wrapper"')[0].replace('set -eu','set -eu\n[ "$1" = --check ]')+
                     '\nexit 98\n')
    deps = root/"dependencies.sha256"
    deps.write_text(f"{pkg.sha(lib)}  {lib}\n")
    version = root/"VERSION"
    version.write_text(f"candidate=Road3-RC1\ninputs_sha256={pkg.INPUTS}\n"
                       f"runtime_sha256={pkg.sha(lib)}\n")
    sums = root/"SHA256SUMS"
    names = pkg.inventory(sums)
    sums.write_text("".join(f"{pkg.sha(root/n)}  {n}\n" for n in sorted(names)))

    def run(shell, library, needle, success=False):
        executable(loader, f'echo "librknnrt.so => {library} (fixture)"')
        p = subprocess.run([*shell, str(start), "--check"],text=True, capture_output=True)
        require((p.returncode==0)==success and needle in p.stdout+p.stderr and not guard.exists(),
                (p.returncode,p.stdout,p.stderr))
        require(not (root/"runs/.launching").exists(), "preflight lock left behind")

    for shell in (["sh"],["busybox","sh"]):
        run(shell,lib,"CHECK OK",True)
        run(shell,shadow/lib.name,"unexpected dependency")
        run(shell,work/"missing","unreadable library")
        unexpected = root/"lib/rogue.so"
        unexpected.write_text("bad\n")
        run(shell,lib,"unlisted")
        unexpected.unlink()
        media = work/"media"
        media.mkdir(exist_ok=True)
        update = media/"update.rknn"
        update.touch()
        run(shell,lib,"update media")
        update.unlink()
        with lib.open("a") as f:
            f.write("changed\n")
        run(shell,lib,"dependency mismatch")
        lib.write_text("fixture library\n")
    print("PASS sh and BusyBox: --check only, 2 positive and 10 negative checks, no app")


def test(paths,work):
    inputs, sdk = paths.export/"inputs", paths.export/"sdk"
    rev = (sdk/"SOURCE").read_text().splitlines()[1].split("=")[1]
    pkg.verify_export(sdk,rev)
    pkg.verify_export(inputs,rev)
    require(pkg.sha(paths.host_lib)==pkg.HOST_LIB and pkg.sha(paths.native_header)==pkg.ABI,"ABI")
    reject(pkg.inspect,Path(sys.executable).resolve(),"app")
    reject(pkg.inspect,paths.old_app,"app")
    reject(pkg.verify_export,inputs,"0"*40)
    for name in ("package.py","runtime/start.sh","runtime/stop.sh","runtime/OPERATE.md",
                 "runtime/with-video-config.c","ai_alg/CMakeLists.txt"):
        require(pkg.sha(sdk/name)==pkg.sha(ROOT/name.replace("ai_alg/","ai/")),name)
    deps = work/"dependencies.sha256"
    deps.write_text("1"*64+"  /usr/lib/librknnrt.so\n")
    a = SimpleNamespace(commit=rev,board_record="a"*40,coordinator_lock="b"*40,inputs=inputs,
                        host_lib=paths.host_lib,native_header=paths.native_header,app=work/"app",
                        helper=work/"wrapper",dependencies=deps,out=work/"fixture.tgz",lib=[])
    a.app.write_text("test fixture, no executable code\n")
    a.helper.write_text("test fixture, no executable code\n")
    def inspect(path,role):
        return {"librknnrt.so"} if role=="app" else set()
    with patch.object(pkg,"SDK",sdk):
        # No assertion of real ELF compatibility or board approval.
        with patch.object(pkg,"inspect",inspect), contextlib.redirect_stdout(io.StringIO()):
            reject(pkg.assemble,SimpleNamespace(**{**vars(a),"board_record":""}))
            reject(pkg.assemble,SimpleNamespace(**{**vars(a),"lib":[work/"librknnrt.so"]}))
            reject(pkg.assemble,SimpleNamespace(**{**vars(a),"lib":[work/"libextra.so"]}))
            with deps.open("a") as f:
                f.write("2"*64+"  /app/lib/librknnrt.so\n")
            reject(pkg.assemble,a)
            deps.write_text("1"*64+"  /usr/lib/librknnrt.so\n")
            pkg.assemble(a)
            reject(pkg.assemble,a)
            clone = SimpleNamespace(**{**vars(a),"out":work/"replica.tgz"})
            pkg.assemble(clone)
            require(pkg.sha(a.out)==pkg.sha(clone.out),"nondeterministic archive")
    with tarfile.open(a.out) as f:
        files = {m.name for m in f if m.isfile()}
        require(len(files)==18 and all(m.startswith("road3-rc1/") for m in files),files)
        require(not any(m.endswith((".onnx",".cc",".h",".py",".cpp",".mp4",".log",".csv")) for m in files),
                "non-runtime file")
        require(all((m.isdir() or m.isfile()) and ".." not in Path(m.name).parts and
                    not Path(m.name).is_absolute() for m in f),"unexpected fixture member")
        f.extractall(work)
    print("PASS negative ELF, input, identity and dependency checks. Deterministic temporary fixture.")
    check_launcher(work/"road3-rc1",work)


if __name__=="__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("export","native-header","host-lib","old-app"):
        p.add_argument("--"+name,type=Path,required=True)
    with tempfile.TemporaryDirectory() as d:
        test(p.parse_args(),Path(d).resolve())
