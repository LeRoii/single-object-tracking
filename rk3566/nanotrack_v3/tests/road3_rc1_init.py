#!/usr/bin/env python3
"""Exercise startup message matching in a disposable x86 adapter copy, no NPU or SDK app."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

NT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(NT/"deploy/road3-rc1"))
from offline import INPUTS, ROOT, check, index, sha
from audit import SDK_HEADER, verify_inputs


def test(a, tmp):
    # Production is immutable. Only the temporary copy below has a different
    # install root, so its five absolute paths and their checksums also change.
    stage, files = a.stage.resolve(), tmp/"app"
    sdk, lib = a.sdk.resolve(), a.lib.resolve()
    records = verify_inputs(stage)
    check(sha(sdk/"native-lib.h")==SDK_HEADER and lib.name=="libAI.a", "SDK inputs")
    check(b"native-lib_impl.cpp.o" in subprocess.check_output(["ar", "t", lib]),"SDK library")
    for name in records:
        dest = files/name
        dest.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(stage/name,dest)
    (files/"log").mkdir()
    original = "/app/road3-rc1"
    cfg = files/"config/production-deployment.conf"
    check(cfg.read_text().count(original)==5,"production paths")
    cfg.write_text(cfg.read_text().replace(original,str(files)))
    manifest = files/"config/inputs.sha256"
    manifest.write_text("".join(f"{sha(files/n)}  {n}\n" for n in records))
    digest = sha(manifest)
    check(sum(records[k]!=v for k,v in index(manifest).items())==1,"only install prefix should change")
    src = NT/"adapters/a8"
    for name in ("native-lib_impl.cpp","road3_rc1.hpp"):
        data = (src/name).read_text()
        check(data.count(original)==(1 if name.endswith("hpp") else 2),"unexpected source paths")
        (tmp/name).write_text(data.replace(original,str(files)).replace(INPUTS,digest))
    out = a.output.resolve()
    out.mkdir(parents=True,exist_ok=False)
    exe = out/"fixture"
    # Link the copied entry object first. The linker must not extract the
    # original /app member from the static library.
    subprocess.run(["c++","-std=c++17","-O2","-DNDEBUG","-DAI_PLATFORM_A8","-DAI_PLATFORM_NAME=A8",
                    "-Wall","-Wextra","-Wpedantic","-I"+str(sdk),"-I"+str(NT/"include"),"-I"+str(src),
                    "-I"+str(a.opencv),str(tmp/"native-lib_impl.cpp"),str(NT/"tests/road3_rc1_init.cpp"),
                    str(lib),"-lpthread","-ldl","-lopencv_imgcodecs","-lopencv_video","-lopencv_imgproc",
                    "-lopencv_core","-o",str(exe)],check=True)
    check(original.encode() not in exe.read_bytes() and str(files).encode() in exe.read_bytes(),
          "unexpected installation path in host fixture")
    with (out/"out.log").open("x") as stdout, (out/"err.log").open("x") as stderr:
        subprocess.run([exe],stdout=stdout,stderr=stderr,check=True)
    err = (out/"err.log").read_text()
    stdout = (out/"out.log").read_text()
    ready = re.findall(r'^ready="(.*)"$',(ROOT/"runtime/start.sh").read_text(),re.M)
    check(len(ready)==1,"launcher pattern")
    expected = ready[0].replace("$root",str(files)).replace("$inputs",digest)
    check([l for l in err.splitlines() if l.startswith("AI_READY ")]==[expected]*2 and
          err.count("AI_TRACKER operation=tracker_detector_init error=")==1 and
          "input shape does not match detector manifest" in err,
          "wrong success or error marker "+err[-360:])
    check(stdout.count(" api=HOST_FIXTURE driver=NO_DRIVER")==11 and
          "HOST_FIXTURE ONLY:" in stdout and
          len((files/"log/frames.csv").read_text().splitlines())==1, "initialization mismatch")
    for name in ("fixture","out.log","err.log"):
        print(sha(out/name),out/name)
    print("PASS: host fixture only. Both ready markers match. Rejected 416. Inference disabled.")


if __name__=="__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("sdk","lib","opencv","stage","output"):
        p.add_argument("--"+name,required=True,type=Path)
    with tempfile.TemporaryDirectory() as tmpdir:
        test(p.parse_args(),Path(tmpdir).resolve())
