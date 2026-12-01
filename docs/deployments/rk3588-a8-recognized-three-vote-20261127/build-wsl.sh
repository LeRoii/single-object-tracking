#!/usr/bin/env bash
set -euo pipefail
root=/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker
work=/home/wjm/a8-recognized-three-vote-fe7aa10-20261127
cd "$root"
test "$(sha256sum A8_libs/libviewlink.a | cut -d' ' -f1)" = fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040
mkdir -p "$work/backup"
for name in CMakeLists.txt ai_alg/CMakeLists.txt ai_alg/source/native-lib_impl.cpp build_A8/viewlink_app; do
  mkdir -p "$work/backup/$(dirname "$name")"; cp -p "$name" "$work/backup/$name"
done
cp -a ai_alg/nanotrack/include "$work/backup/include"
cp -a ai_alg/nanotrack/source "$work/backup/source"
restore() {
  cp -p "$work/backup/CMakeLists.txt" CMakeLists.txt
  cp -p "$work/backup/ai_alg/CMakeLists.txt" ai_alg/CMakeLists.txt
  cp -p "$work/backup/ai_alg/source/native-lib_impl.cpp" ai_alg/source/native-lib_impl.cpp
  cp -p "$work/backup/build_A8/viewlink_app" build_A8/viewlink_app
  rm -rf ai_alg/nanotrack/include ai_alg/nanotrack/source
  cp -a "$work/backup/include" ai_alg/nanotrack/include
  cp -a "$work/backup/source" ai_alg/nanotrack/source
  rm -f ai_alg/source/control_error_limiter.hpp ai_alg/source/diagnostic_trace.cpp
  sha256sum CMakeLists.txt ai_alg/CMakeLists.txt ai_alg/source/native-lib_impl.cpp build_A8/viewlink_app > "$work/restored.sha256"
}
trap restore EXIT
cp -a "$work/input/rk3566/nanotrack_v3/include/." ai_alg/nanotrack/include/
cp -a "$work/input/rk3566/nanotrack_v3/src/." ai_alg/nanotrack/source/
cp "$work/input/native-lib_impl.cpp" ai_alg/source/native-lib_impl.cpp
cp "$work/input/control_error_limiter.hpp" ai_alg/source/control_error_limiter.hpp
cp "$work/input/diagnostic_trace.cpp" ai_alg/source/diagnostic_trace.cpp
python3 - <<'PYCODE'
from pathlib import Path
p=Path('ai_alg/CMakeLists.txt');s=p.read_text();assert 'add_library(AI STATIC' in s
s=s.replace('add_library(AI STATIC','add_library(AI STATIC\n  ${CMAKE_CURRENT_SOURCE_DIR}/source/diagnostic_trace.cpp\n  ${CMAKE_CURRENT_SOURCE_DIR}/nanotrack/source/detector_track_identity.cpp',1)
p.write_text(s)
p=Path('CMakeLists.txt');p.write_text(p.read_text()+'\nset_property(TARGET viewlink_app APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--wrap=tracker_detector_init,--wrap=do_tracker_detector,--wrap=write_serial")\n')
PYCODE
BUILD_JOBS=4 ./run.sh --platform A8 > "$work/build.log" 2>&1
cp build_A8/viewlink_app "$work/viewlink_app"
file "$work/viewlink_app"
sha256sum "$work/viewlink_app" "$work/build.log"
