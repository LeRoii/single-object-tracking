#!/bin/bash
set -euo pipefail
cd /home/wjm/a8-corner-consensus-9668e92-20261209
compiler=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++
sdk=/home/wjm/a8-corner-capture-17d8b9b-20261209/sdk
libs=/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/A8_libs
for target in replay unit; do
  if [ "$target" = replay ]; then source=rk3566/nanotrack_v3/tools/corner_experiment/replay.cpp; else source=rk3566/nanotrack_v3/tests/test_corner_consensus.cpp; fi
  "$compiler" -std=c++17 -O2 -Wall -Wextra -I"$sdk/ai_alg/sr_include" -I"$sdk/ai_alg/include_A6_A8" "$source" -L"$libs" -Wl,--start-group -lopencv_imgproc -lopencv_core -lade -littnotify -ltegra_hal -Wl,--end-group -lpthread -ldl -lz -o "$target" > "$target-build.log" 2>&1
done
sha256sum replay unit source-9668e92.tar.gz "$libs/libviewlink.a" > build.sha256
