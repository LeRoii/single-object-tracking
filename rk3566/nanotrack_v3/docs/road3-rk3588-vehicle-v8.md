# Road3 V8 车辆预测、重捕首帧和旧视频复测

2026-12-20，`codex/detector-road3-rk3588`，基线 `0fc3386c6c775c6aa373378b7e00354684a06a2f`。本报告与对应源码同一提交。[145 项文件路径和 SHA-256](road3-rk3588-vehicle-v8.sha256)。结论为实验候选未通过，三个选项都默认关闭。

## 实现与取舍

- `road3_vehicle_coast_continuity` 把临时接管时的运动框写入公开框平滑历史。控制器仍按 SUSPECTED 运行。运动预测可信且已获准时，禁止局部外观搜索替换公开跟踪和显示位置，保留内部搜索证据、独立控制位置和边界投影。
- `road3_vehicle_weak_recovery_refine` 只修正经 NanoTrack 验证、检测支持有效、运动可信且未过期的车辆弱档恢复。排除相机运动补偿、同类歧义、裁边和已恢复高度的情况。主方向速度至少为预测长度的 0.25 倍每秒，主轴长度为预测的 1.30–1.80 倍，横向在 0.80–1.20 倍。支持框主轴至少为 1.15 倍且前缘相差不超过 0.25 倍时保留前缘，向尾部裁至预测长度。用同一修正框开始模板试用，保留原始观测和回滚机制。
- `road3_vehicle_fragment_entry_guard` 允许超时、仍处疑似状态的高分残片在运动可信且现有判定为暂缓时多试探一次。当前帧仍拒绝，不学习、不直接授权。另对冻结超过 200 ms、预测和解码同时贴上下同一边、峰差低于冻结参考 30% 的严重扁平或展宽残片转搜索。退出试探由独立搜索条件和既有时限控制。三项都仅用于分阶段 Road3 车辆。

## 可见、遮挡和重捕

十辆车各 271 帧，排除初始化。全可见 2481 帧按对外 tracking_bbox 计算，需接受、有观测且 IoU ≥0.45。部分遮挡 49 帧仅 12 帧有可见中心，全遮 109 帧仅 4 帧有估计中心，仅报告辅助误差。出画 60 帧，另有 1 帧无标注。帧号从 0 开始。基线为本次同一程序的 V7 配置。整体按 A7、A8、七段历史对照、B8、B7 顺序执行。

|吊舱离线|正确帧|接受但 IoU 未达线|全遮接受|部分中心均误差 px|预测段最大步长 px|算法回调均值 / P95 ms|检测工作线程均值 / P95 ms|
|---|---:|---:|---:|---:|---:|---:|---:|
|A7|2431|3|0|6.23|43.40|7.563 / 8.861|20.075 / 20.297|
|A8|2445|2|1|6.23|6.93|7.560 / 8.635|19.991 / 20.275|
|B8|2442|2|1|6.23|6.92|7.600 / 8.920|20.254 / 20.321|
|B7|2429|3|0|6.23|43.40|7.602 / 8.974|20.479 / 20.331|

每组 862 次异步检测，过期 0。算法回调不含初始化及视频解码，异步线程耗时与其重叠。四组都在 30 帧内找回 9/9，出画误接受 0。V7 全遮均为运动预测，V8 两轮均额外误接受 car_003 第 217 帧，原始高度约 25、预测 44，宽比约 1.09 未达到 1.10。不能按恢复次数判定通过。

- A/B 两轮可见匹配分别净增 14/13，来自 003、006、010。003 第 146 帧 IoU 两次均 0.606 → 0.846，006 第 214 帧 0.317 → 0.461 和 0.293 → 0.451，010 重现后正确帧延迟两次均从 8 降至 3。
- 预测段只取相邻两帧均为 MOTION_SEARCH 的中心位移，跨状态另计。A 轮 226 → 214 对，平均 1.88 → 0.91 px，但进出预测最大跳动从 34.14 增到 41.64 px。V8 取消外观覆盖后，003 第 139 帧和 004 第 138、139、142 帧已可见但未接受，跟踪框 IoU <0.10。独立控制框在 V7 和 V8 都有这四帧偏差。抑制孤立跳动也延迟了对真实重现的跟随。
- 主机 ONNX 固定延迟 1/2 帧。相同程序重新跑 V7，决策哈希与旧 V7 一致。下表严格通过数含初始化，另考核短窗找回、偏差和连续性。

|配置|正确帧 d1 / d2|全遮误接受|严格通过数，满分 10|
|---|---:|---:|---:|
|V7|2429 / 2431|0 / 0|5 / 7|
|仅连续性|2429 / 2431|0 / 0|8 / 9|
|仅弱档修正|2434 / 2436|0 / 5|5 / 6|
|仅残片入口|2427 / 2429|0 / 0|5 / 7|
|V8 联合|2433 / 2435|0 / 0|8 / 9|

主机 d2 早期未加贴边保护时 003 第 217–221 帧误接受。最终主机复测消除该 5 帧，代价是第 216 帧提前放弃。正式目录用 `checked`，早期 `cli` 和 `v8-d*` 只供排错。主机没有复现吊舱第 217 帧的剩余问题。

## 找回的历史记录

旧结果为 x86 ONNX VisDrone9 同步回放。seq1、2、4、5、6、7 对应 `8e327c6589aa7b7423c34e70d2097539ff36f814`，seq3 使用更早的 `47dba98c98d0856adb45aac59eb59b729b294ee6`。本次同一原视频、同一固定车辆初框，固定类别 2，关闭相机补偿。解码 13567 帧每版，比较时各去掉首帧。按解码帧号对齐，历史时钟、检测器、平台均不同。搜索计数排除短时运动接管。无逐帧身份真值，下表定位差异，身份描述来自原视频抽查。

|视频|总帧|历史 / V7 / V8 搜索帧|目检与边界|
|---|---:|---:|---|
|seq1|2877|0 / 109 / 109|809–917 偏向护栏，918 重捕原车。对独立 NanoTrack 位置参考均误差 1.04 / 5.95 / 5.95 px，参考非真值。|
|seq2|2664|21 / 2286 / 2282|238 路牌遮挡，历史 259 找回。两组在 255 提前接纳 68.55×115.69，预测仅 50.79×50.88，258 提交，漂向车后路面，393 后再无接受。|
|seq3|2477|947 / 528 / 699|原车为蓝车后白 SUV。两版 1186 都串车，历史也有错车。V7 在 2346 回到疑似原车并保持至 2476，V8 尾段未找回。|
|seq4|708|0 / 0 / 0|两版均全程接受。|
|seq5|478|29 / 29 / 29|449–477 同为搜索，末段树冠遮挡。|
|seq6|999|0 / 0 / 0|两版均全程接受。|
|seq7|3364|1169 / 1019 / 746|两版 1674 找回暗红车。V8 中段仍跟原车，树遮后 2741 和 3128 错车。V7 后段也串车。|

seq4–6 两版中心差峰值均 <0.001 px。seq3 的外观覆盖和裁尾标志都未触发，异步回调与裁片位置会有差异。单轮差异不能直接归因某开关。长时间搜索中控制有效标志可能一直为真，不能表示车仍在框内。后续应复核异常尺度、贴边误接受和局部外观持续支持。保留 V7 作为本次实验基线，不建议升级。

## 复算与证据

在同提交的独立工作树，从 `rk3566/nanotrack_v3/tools` 执行。主机 CTest 34/34，pytest 342/342，浏览器离线核对两轮 8 个片段共 247 帧。主机输入、RKNN 和 NanoTrack 的实际路径及哈希在清单中，未提交权重和媒体。

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking PYTHONDONTWRITEBYTECODE=1
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export J="$A/road3-v7-recheck" H="$A/road3-v8" S=/home/u20/sot-data
export F="$A/road3-v5" T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"

set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
for pair in v7:v7 continuity:continuity refine:refine entry:entry checked:v8;do
  for delay in 1 2;do
    run="$H/${pair%:*}-d$delay"
    "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$H/checked/road3_host_replay" --mode "${pair#*:}" --delay "$delay" --out "$run" --check-only
    "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$J/v7-d$delay" --after "$run" --out "$run.json" --check-only
  done
done
set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
score7(){
 local n="$1" log="$H/logs/$1"
 shift
 "$P" -m road3.vehicle_device_eval --stdout "$log.stdout" --stderr "$log.stderr" --root "$V" --vehicle "$A/vehicle-v1" --binary "$H/payload/track" --bundle "$H/payload/v8" --tracker "$H/payload/nano" --controller "$H/payload/v${n#?}.conf" --seeds "$H/payload/async-seeds.txt" --out "$H/$n.json" "$@"
}
for tag in a7 a8 b8 b7;do score7 "$tag" --check-only | cmp - "$H/$tag.summary";echo "verified $tag";done
"$P" -m road3.vehicle_device_review --run "$H" --v8 --check-only

"$P" -m road3.vehicle_seq_eval --run "$H" --videos "$S" --artifacts "$R/artifacts" --out "$H/seq-comparison.json" --check-only
```

上述回放由相同命令去掉 `--check-only` 在空输出目录生成。主机编译 `cmake -S road3_host -B "$H/checked" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON`、`cmake --build "$H/checked" --target road3_host_replay -j5`。Debug 在准确的暂存快照中执行，`$H/source-v8` 为保存的源码。测试命令如下。

```bash
set -e;cmake -S .. -B "$H/test-v8" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122" > "$H/cmake-v8.log"; cmake --build "$H/test-v8" -j3 > "$H/build-v8.log" 2>&1 || { grep 'error:' "$H/build-v8.log" |head -10;exit 1; }; ctest --test-dir "$H/test-v8" --output-on-failure > "$H/ctest-v8.log" 2>&1 || { grep -E 'FAIL:|Error:|exception|what\(\)' "$H/ctest-v8.log"|head -14;exit 1; };tail -4 "$H/ctest-v8.log"
cd "$H/source-v8"; env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests > "$H/pytest-v8.log" 2>&1; rc=$?;tail -10 "$H/pytest-v8.log";exit "$rc"
```

设备为 ok3588 Linux 5.10.66 aarch64，OpenCV 4.5.1，RKNN 1.6.0，驱动 0.7.2。`/usr/lib/librknnrt.so` SHA-256 为 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。该设备无原生编译环境。仅构建独立文件回放工具，WSL `/home/wjm/road3-v8.3MhwRDWt` 解包 `$H/sources.tar`，核对 `sha256sum -c SOURCES` 后执行以下命令。`track.dbg` SHA-256 为 `b909c39f52a5138bd54927f14a868a63ac8d56eaab1a79cb6acfe1c5eaf70c67`，精简的 `track` 见清单。视频节拍 33333 µs，seq7 41509 µs。

```bash
set -euo pipefail
SDK=/home/wjm/pod-main-5e24d55-20261215/sdk
CXX=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++
SYS=$("$CXX" -print-sysroot)
export CXX SDK SYS
"$CXX" -dumpfullversion
ls src/*.cpp tools/*.cpp | xargs -P4 -n1 sh -c '"$CXX" -std=c++17 -O2 -g -ffunction-sections -fdata-sections -Iinclude -I"$SDK/ai_alg/include" -I"$SYS/usr/include/opencv4" -c "$1" -o "$1.o"' sh
"$CXX" src/*.o tools/*.o -Wl,--gc-sections -Wl,--wrap=rknn_init -lopencv_videoio -lopencv_video -lopencv_imgproc -lopencv_core -lrknnrt -pthread -ldl -o track.dbg
"${CXX%g++}strip" -o track track.dbg
sha256sum track track.dbg
# 在设备隔离目录，变量由已留存的 replay.sh 逐组指定
timeout 225 nice -n 8 taskset -c 4-7 ./track "$video" "$seeds" nano "$cfg" v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 "$@"
```

实际设备目录 `/tmp/road3-v8.4aXgTYmm`。十车参数 `1.mp4 async-seeds.txt` 加 `--offline-30hz`，单视频参数 `seqN.mov seq-seeds.txt` 加 `--offline-seq N`，seq7 扩展名为 MOV。程序只读文件，未向相机或舵机发送命令。脚本绑定当时的进程身份，禁止盲目重用。首轮主机日志连接在 s2v8 中途退出 143，设备脚本仍在执行。后九组用独立只读连接补录结束标记和哈希，36 份日志全部校验相符。结束后复核 viewlink PID 1531 状态 S、看门狗 1532 状态 S，启动时刻均未变。回放不代表真实吊舱人工验收、开发板原生 Debug 验证或生产交付。
