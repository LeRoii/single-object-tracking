#!/bin/bash
set -euo pipefail
work=/home/wjm/a8-fused4-20261209
compiler=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++
base=$work/input/rk3566/nanotrack_v3
sdk=/home/wjm/a8-corner-capture-17d8b9b-20261209/sdk
libs=/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/A8_libs
for name in test_fused_preprocess test_a8_preprocess; do
  "$compiler" -std=c++17 -O2 -Wall -Wextra -I"$base/include" -I"$base/adapters/a8" \
    -I"$sdk/ai_alg/sr_include" -I"$sdk/ai_alg/include_A6_A8" "$base/tests/$name.cpp" \
    -L"$libs" -Wl,--start-group -lopencv_imgproc -lopencv_core -lade -littnotify -ltegra_hal \
    -Wl,--end-group -lpthread -ldl -lz -o "$work/$name"
  sha256sum "$work/$name"
done
