#!/bin/bash
set -euo pipefail
cd /home/wjm/a8-camera-performance-20261208
compiler=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++
sdk=/home/wjm/a8-main-3eef0b5-20261208/sdk
libs=/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/A8_libs
for target in benchmark_camera_stages test_phase_camera_motion; do
 "$compiler" -std=c++17 -O2 -Iinput -I"$sdk/ai_alg/sr_include" -I"$sdk/ai_alg/include_A6_A8" "input/$target.cpp" -L"$libs" -Wl,--start-group -lopencv_imgproc -lopencv_core -lade -littnotify -ltegra_hal -Wl,--end-group -lpthread -ldl -lz -o "$target" > "$target-build.log" 2>&1
 gzip -c "$target" > "$target.gz"
done
sha256sum benchmark_camera_stages test_phase_camera_motion
