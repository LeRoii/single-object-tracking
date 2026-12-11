#!/usr/bin/env bash
set -euo pipefail
exec 9>/tmp/codex-a8-build.lock
flock -n 9
original=/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker
work=/home/wjm/a8-corner-capture-17d8b9b-20261209
cd "$original"
sha256sum CMakeLists.txt ai_alg/CMakeLists.txt ai_alg/source/native-lib_impl.cpp build_A8/viewlink_app A8_libs/libviewlink.a > "$work/original-before.sha256"
test "$(sha256sum A8_libs/libviewlink.a | cut -d' ' -f1)" = fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040
test ! -e "$work/sdk"
mkdir "$work/sdk"
cp -a CMakeLists.txt run.sh cross_A6_A8.cmake include src ai_alg "$work/sdk/"
ln -s "$original/A8_libs" "$work/sdk/A8_libs"
cd "$work/sdk"
rm -rf ai_alg/nanotrack/include ai_alg/nanotrack/source
mkdir -p ai_alg/nanotrack/include ai_alg/nanotrack/source
cp -a "$work/input/rk3566/nanotrack_v3/include/." ai_alg/nanotrack/include/
cp -a "$work/input/rk3566/nanotrack_v3/src/." ai_alg/nanotrack/source/
cp "$work/input/native-lib_impl.cpp" "$work/input/diagnostic_trace.cpp" ai_alg/source/
cp "$work/input/rk3566/nanotrack_v3/adapters/a8/"*.hpp ai_alg/source/
python3 - <<'PY'
from pathlib import Path
p=Path('ai_alg/CMakeLists.txt');s=p.read_text()
s=s.replace('  ${CMAKE_CURRENT_SOURCE_DIR}/source/init_frame_snapshot.cpp\n','')
s=s.replace('add_library(AI STATIC','add_library(AI STATIC\n  ${CMAKE_CURRENT_SOURCE_DIR}/source/diagnostic_trace.cpp\n  ${CMAKE_CURRENT_SOURCE_DIR}/nanotrack/source/detector_track_identity.cpp',1)
p.write_text(s)
p=Path('CMakeLists.txt');p.write_text(p.read_text()+'\nset_property(TARGET viewlink_app APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--wrap=tracker_detector_init,--wrap=do_tracker_detector,--wrap=write_serial")\n')
PY
BUILD_JOBS=4 ./run.sh --platform A8 --no-install > "$work/build.log" 2>&1
cp build_A8/viewlink_app "$work/viewlink_app"
file "$work/viewlink_app"
sha256sum "$work/viewlink_app" "$work/build.log" > "$work/build.sha256"
cd "$original"
sha256sum -c "$work/original-before.sha256" > "$work/original-unchanged.log"

compiler=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++
libs="$original/A8_libs"
"$compiler" -std=c++17 -O2 -I"$work/input/rk3566/nanotrack_v3/adapters/a8" -I"$work/sdk/ai_alg/sr_include" -I"$work/sdk/ai_alg/include_A6_A8" "$work/input/rk3566/nanotrack_v3/tests/test_corner_capture.cpp" -L"$libs" -Wl,--start-group -lopencv_imgproc -lopencv_core -lade -littnotify -ltegra_hal -Wl,--end-group -lpthread -ldl -lz -lstdc++fs -o "$work/test_corner_capture" > "$work/probe-build.log" 2>&1
sha256sum "$work/test_corner_capture" >> "$work/build.sha256"
