# Road3 V8.2 车辆尺度变化与 seq1 连续跟踪实验

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 [V8.1](road3-rk3588-vehicle-v81.md) `347adaa2f94d2c89d58daf504d3c06ae6f09560a`。本报告、控制器与 [工件清单](road3-rk3588-vehicle-v82.sha256) 同提交。

**保留为默认关闭的候选。** 本轮 RK3588 隔离回放中 seq1 长搜索消失，跟踪中心更接近白车。控制中心恢复时仍有阶跃，转弯及末段也有局部跳动。主机固定延迟 2 帧仍有退化，seq7 有明确误捕。按用户要求 seq3 只记录，不据此调参。未改变模型、初始化、跟踪辅助和强弱重捕的分档阈值。

## seq1 的失效链与改动

- 固定类别 2，1280×720，首框 `590 440 78 86`。第 769 帧起旧版持续接管。车身缩小，运动预测保留 261.72×119.86。第 809 帧 Recent 原始框 203.23×107.51，高度只比预测高的 90% 小约 0.36 px。分数 0.648，峰值间隔 0.00686，Safe 复用了 Recent。高度和峰值同时下降触发 `VEHICLE_EXTENT_RESPONSE_DROP`，未接受计时早已超过 200 ms，转入搜索并在第 918 帧重捕。问题在于把正常缩小当作遮挡残片，单纯降低保护门限会削弱遮挡防线。
- 新配置只在 V8.1 末尾增加 `road3_vehicle_shrink_continuity=true`，仅用于 Road3 车辆实验。疑似期要求两个独立、一致、足够新的检测来源，强度至少 0.75，源时间递增，间隔和最新批次年龄上限 150 ms，配对 IoU 至少 0.35。当前对齐框与 Recent 解码框 IoU 至少 0.55 才支持缩小。新批次未通过会撤销对应证据，重复读取同源不会累积次数。确认后可改变下一次 NanoTrack 裁片。
- 仅当原判定尚未要求搜索且遮挡联合保护会在超时后升级时，允许 `VEHICLE_SHRINK_PROBE` 继续局部探测。需要两轴同步缩小、形状未明显压扁、相邻观测与两帧前原框的相应 IoU 均至少 0.60、无运动冲突、预测仍可信。高分残片、贴边保护、模板试用等保留原限制。每帧重判，不重置超时，不因此接受或学习。第 806–834 帧共 29 帧触发，第 835 帧由原有 `DETECTOR_PAIR_SHRINK_REANCHOR` 恢复观测。
- 接管时只给跟踪和显示中心做有界外观修正，证据消失时衰减，控制框保持原运动预测。检测框不直接授权控制。接近镜头时也允许重新取更大的上下文，已接受车辆的放大路径要求预测短边至少 64 px，防止小目标频繁带入邻物。通用整车裁片开关保持关闭。共 39 帧使用疑似期裁片、36 帧使用放大裁片、52 帧使用接管修正，帧数可重叠。
- 迭代保留在 `road3-v82` 至 `road3-v82f`，最终版为 `road3-v82g`。仅延后一次判断仍有 106 帧搜索。加入缩小支持后转弯处还搜了 15 帧。放开尺度后末段出现 94.6 px 跳动。中间版 D 消除长搜，但 seq7 小车触发 180 帧放大。尝试限制放大到 1.25 倍时转弯重新出现 7 帧搜索和约 121 px 跳动，已放弃。最终只保留小目标门限，未按视频或帧号设置策略。调参集与复测集重合。

## 同一设备、同一可执行文件的 seq1 对照

零基帧号，区间含两端，日志 id 为帧号加一。搜索扣除疑似期运动接管。中心差采用原图像素，与 `seq1-nanotrackv3-20261211/bboxes.csv` 的 NanoTrack 参考比较，另列 `8e327c6589aa7b7423c34e70d2097539ff36f814` 的同步 x86 VisDrone9 历史轨迹。两者均是算法输出，不能据此计算真实精度。步长是本帧与上一帧的中心距离，包含进入区间的那一步。

|帧段|搜索 V8.1 → V8.2|接管|距独立参考均值|距历史均值|跟踪最大步长|控制最大步长|
|---|---:|---:|---:|---:|---:|---:|
|760–918|109 → 0|45 → 73|41.71 → 4.18|41.55 → 4.08|57.55 → 11.93|57.55 → 47.60|
|809–917|109 → 0|0 → 28|54.45 → 2.68|54.29 → 2.49|0.36 → 9.68|0.36 → 47.60|
|1435–1475|0 → 0|3 → 0|19.20 → 13.02|19.49 → 13.33|16.84 → 39.64|16.84 → 39.64|
|2790–2876|0 → 0|0 → 0|21.50 → 7.23|21.85 → 7.09|4.77 → 22.95|4.77 → 22.95|
|1–2876|109 → 0|150 → 175|5.94 → 1.76|5.92 → 1.70|57.55 → 39.64|57.55 → 47.60|

第 820 帧新框中心贴近白车，但仍偏宽，控制十字仍在护栏方向。第 835 帧观测恢复，控制中心跳动 47.60 px。第 875 帧旧框偏到护栏，新框在原白车，距独立参考约 1.0 px。第 1444 帧新框没有覆盖整车，第 1452 帧参考自身偏向车尾。第 2809 帧又出现放大裁片切换。全段跟踪步长 P95 4.24 → 4.72 px，控制到跟踪中心最大分离 43.14 px。连续性有改善，仍需解决局部突变和尺度滞后。

两个版本各调用检测 955 次。检测单次平均 / P95 为 22.76 / 27.47 → 23.95 / 27.93 ms，非初始化回调均值 8.85 → 8.85 ms。检测异步并行，不将两项相加，也不代表相机到伺服的实际时延。

## 七段回归

V8.1 存档为上次实验，七段当时暂停了 viewlink。为分开服务负载与算法影响，本次在同一程序、同一服务状态下额外复跑了 seq1、seq7 及十车 V8.1。表中均为搜索帧数。除 seq3 使用历史 `47dba98c98d0856adb45aac59eb59b729b294ee6` 外，历史列来源与 seq1 相同。

|视频|历史 x86|V8.1 存档|本轮 V8.1|本轮 V8.2|复核|
|---|---:|---:|---:|---:|---|
|seq1|0|109|109|0|本轮接受 2617 → 2701，另有 175 帧预测接管|
|seq2|21|20|—|20|238–257 搜索，258 恢复。与存档接受帧集合相同，跟踪中心差均值 0.59 px，最大 12.34 px，259、295 仍在同一白车|
|seq3|947|558|—|651|突变视角，末段 2316–2476 未恢复。按约定单列，未优化|
|seq4|0|0|—|0|全程接受|
|seq5|29|29|—|29|449–477 树冠遮挡，至结束未恢复|
|seq6|0|0|—|0|全程接受|
|seq7|1169|836|976|773|接受帧数增多，但第 2741、2936 帧出现错误重捕|

- seq4–6 的接受集合与存档一致，最大中心差均小于 0.01 px。七段中仅 seq1 触发新增探测、裁片或修正。seq2–7 的差异不能简单归因到开关。无身份真值，不用搜索总数代替正确率。
- seq7 第 1674 帧各版框在暗红车。第 2298 帧 V8.2 仍跟暗红车，同程序 V8.1 接管已偏向右侧白车。第 2741 帧 V8.2 弱档重捕路侧黄色物体，2748 提交。第 2936 帧重捕到另一辆红色大车，2939 提交。2952 起持续搜索到结束。两次错误重捕均有观测授权输出。更早的 V8.1 存档在 3035 后也有灯杆误接受。应补充身份、背景和负样本约束，当前不能从内部确认或模板提交推断身份正确。
- `paired-review.html` 最后两栏为同一程序的 seq1 和 seq7，含 424 张同帧抽样。`seq-review.html` 的 V8.1 列为存档。第 370–400、760–940、1435–1475、2790–2876 帧逐帧保留，方向键可单步。用局部视图检查远距离串车。白圈是独立参考，彩色十字是算法控制中心。`vehicle-review.html` 抽取八组遮挡片段，A/B 两轮对照 V8.1 存档，十个目标均在统计内。

## occ_video_1 十车

每轮 2710 帧含十次初始化。可见帧要求接受、有观测且跟踪框 IoU 至少 0.45 才计匹配。部分遮挡和全遮挡不混入可见 IoU。使用 `full_object_estimates_v1`。原片 `data/occ_video_1/1.mp4`，目标与初始帧见 `payload/async-seeds.txt`。

|本轮同程序|匹配 / 2481|可见平均 IoU|接受未达线|全遮误接受 / 109|出画误接受 / 60|30 帧内返回|检测均值 / P95 ms|非初始化回调均值 / P95 ms|
|---|---:|---:|---:|---:|---:|---:|---:|---:|
|V8.1|2439|0.86168|2|0|0|9/9|23.32 / 24.52|8.46 / 10.01|
|V8.2 A|2441|0.86271|2|0|0|9/9|23.16 / 24.58|8.65 / 10.20|
|V8.2 B|2444|0.86462|2|0|0|9/9|23.26 / 24.60|8.76 / 10.42|

三轮顺序为 V8.2 A、V8.1、其余视频、V8.2 B。速度分别约 29.94 fps，源于主动限速。没有过期检测。V8.2 两轮均未触发新增策略，2–5 帧的差异未证明收益。返回等待均不超过 7 帧。两轮新版本的部分遮挡可见中心偏差均约 6.23 px，仅 49 帧中的 12 帧有可用中心。全遮挡 4 个估计中心只作辅助，平均偏差约 6.83 和 6.78 px。全遮和出画三轮均保留原有运动预测控制输出，0 误接受不等于无控制。V8.1 存档另有 004 出画误接受 2 帧的 A 轮，不能据当前零例宣称修复。

本轮设备最终批次共 12 次文件回放、27938 帧，24 个日志文件取回后逐一比对哈希。各段前后的温度采样最高约 67.5℃。清理前重核本次生成的设备临时文件与本地保留副本，已移除本次临时目录，最终检查两个原进程及启动标识不变。三份本地 HTML 均已在断网 Chromium 测试，逐页重建并比对字节。下一步优先分离第 835 帧观测恢复的控制阶跃与放大裁片切换，验证转弯对检测延时的敏感性。seq7 的误捕另做身份验证实验。

## 主机与设备身份及复核命令

主机 x86 Linux。十车固定检测延迟 1、2 帧时，V8.1 存档与 V8.2 决策哈希分别完全相同，按 `full_object_estimates_v1` 得 2433、2435 个可见匹配，完全遮挡和出画均 0 误接受，9 次返回均在 30 帧内。另一套主机原评测器仍有 car_005 可见框失败和延迟 1 帧的 car_001 重捕失败，不能混为同一口径。seq1 另用同一主机程序关闭或开启实验选项，固定帧时钟，结果如下。

|检测延迟|连续搜索区间 V8.1 → V8.2|距历史中心均值 px|
|---|---|---:|
|1 帧|381–1457 → 1456–1477|104.2 → 4.4|
|2 帧|无 → 1458–1484|2.4 → 5.2|

主机 ONNX 只复现机制。固定延迟 2 帧在转弯时多搜了 27 帧，仍有明确回归。主机 Debug CTest 34/34，含界面测试的 pytest 363/363。中间版 D 曾在并行负载下出现一项 A8 输入时序测试失败，单跑全套通过，具体诱因未证实。

- 本轮最终运行目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v82g`。`SOURCES` 的 SHA-256 为 `382e1dc18c8f2d9304010ef5195a43006c861547fba4f22844c36b418daf6d22`，覆盖 71 个文件。`payload/track` 为 `03fa6268953ccb9c57b4335fc0abe9643f84ce6d0c3be6d22716ec9e3dd9cda9`。WSL 工作目录 `/home/wjm/road3-v82.wEq70lWX` 的 `track.dbg` 为 `d33ecebae108037dbf693936518ccc175212a2b98e5d48e1f396cf339d8d3692`。Linux 主机 ONNX 可执行文件 `checked/road3_host_replay` 为 `c7222a99de6ab535c088cc72eebf90e92b73bec11fce5e7dbf826796f6efc446`。
- YOLOv8n 640 INT8 `payload/v8/detector-rk3588-int8.rknn` 为 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`，NanoTrack 清单 `payload/nano/manifest.json` 为 `3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261`。模型、清单、标签、初始框、控制器、各输入与日志的完整路径和摘要见随附 SHA-256 清单。`iterations.sha256` 另存中间版记录。
- OK3588，Linux 5.10.66 aarch64，OpenCV 4.5.1，RKNN 1.6.0 (9a7b5d24c)，驱动 0.7.2，`/usr/lib/librknnrt.so` 为 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。设备未查到 cmake/g++，仅用 WSL 10.3.0 工具链生成独立文件回放器，未生成生产包。检测用 NPU 0，NanoTrack 用 1，固定 CPU 4–7，nice 15，关闭相机运动，进程不连伺服。seq1–6 与十车最小间隔 33333 µs，seq7 为 41509 µs。每帧按实际回调时间处理，异步返回时机不固定。
- 全程未操作业务和看门狗，逐段核查 viewlink PID 1542、app_watchdog.sh PID 1543，启动标识均为 1249。主机取回会话在 seq2 中途退出，设备端继续运行，未复跑或替换日志。上一版 RGA 异常的根因仍待独立排查。这里仅证明被测固件的离线文件回放，不代表开发板原生 Debug 验证、生产移交或人工吊舱验收。

### 原始构建与输入

下方路径用于复算已留存的结果。重建和重跑请另选空目录，保存旧日志和原始哈希。主机的 `$L` 为最终目录，`$K` 为 V8.1，`$H` 为 V8。

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export K="$A/road3-v81" H="$A/road3-v8" D="$A/road3-v82d" E="$A/road3-v82e"
export F="$A/road3-v5" S=/home/u20/sot-data T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export L="$A/road3-v82g"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
(cd .. && sha256sum --quiet -c "$L/SOURCES" && sha256sum --quiet -c docs/road3-rk3588-vehicle-v82.sha256)
sha256sum --quiet -c "$L/iterations.sha256"
(cd "$S" && sha256sum --quiet -c "$L/seq.sha256")
(cd "$L/payload" && sha256sum --quiet -c SHA256SUMS)
(cd "$L/logs" && sha256sum --quiet -c ../retained.sha256)
```

主机实际构建、测试和回放命令摘录，去掉构建日志重定向，重跑时先将 `$L` 指向空的复现实验目录并提供相同配置。

```bash
cmake -S .. -B "$L/debug" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122"
cmake --build "$L/debug" -j3
ctest --test-dir "$L/debug" --output-on-failure
(cd "$W" && env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests)
cmake -S road3_host -B "$L/checked" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON
cmake --build "$L/checked" --target road3_host_replay -j5
set -eo pipefail
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1 PYTHONPATH="$R/.venvs/yolov8-visdrone/lib/python3.10/site-packages"
runseq(){
 local prog=$1 conf=$2 tag=$3 d=$4
 "$prog" "$T" "$conf" "$A/onnx/yolov8n_refine_r1-640/detector.onnx" "$K/checked-d1/host-manifest.json" "$K/payload/v8/road3.txt" "$S/seq1.mov" 590 440 78 86 "$d" "$L/$tag.csv" --camera-off --seq1 >"$L/$tag.stdout" 2>"$L/$tag.stderr" || { tail -4 "$L/$tag.stderr";return 1; }
 tail -1 "$L/$tag.stdout"
}

for v in 81 82;do for d in 1 2;do runseq "$L/checked/road3_host_replay" "$L/payload/v$v.conf" "v$v-d$d" "$d" & done;done; wait

export PYTHONPATH="$PWD"
for d in 1 2;do
  out="$L/checked-d$d"
  "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$L/checked/road3_host_replay" --mode v82 --delay "$d" --out "$out"
  "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$K/checked-d$d" --after "$out" --out "$out.json"
done
```

WSL 在解压 `sources.tar` 的独立目录执行以下命令。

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
```

设备端 `/tmp/road3-v82-check.1nx51Hiw/82g` 的确切执行顺序、文件映射、校验与逐段状态检查见 `$L/complete.sh`，运行记录见 `complete.log`。以下为两种参数形式。

```bash
timeout 225 nice -n 15 taskset -c 4-7 ./track "$video" seq-seeds.txt nano "$cfg" v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 --offline-seq "$s"
timeout 225 nice -n 15 taskset -c 4-7 ./track 1.mp4 async-seeds.txt nano "$cfg" v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 --offline-30hz
```

### 主机现有结果的只读复核

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export K="$A/road3-v81" H="$A/road3-v8" D="$A/road3-v82d" E="$A/road3-v82e"
export F="$A/road3-v5" S=/home/u20/sot-data T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export L="$A/road3-v82g"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
score7(){
 local n="$1" log="$L/logs/$1"
 shift
 "$P" -m road3.vehicle_device_eval --stdout "$log.stdout" --stderr "$log.stderr" --root "$V" --vehicle "$A/vehicle-v1" --binary "$L/payload/track" --bundle "$L/payload/v8" --tracker "$L/payload/nano" --controller "$L/payload/v${n#?}.conf" --seeds "$L/payload/async-seeds.txt" --out "$L/$n.json" "$@"
}
for t in a81 a82 b82;do score7 "$t" --check-only | cmp - "$L/$t.summary";done
"$P" -m road3.vehicle_seq_eval --run "$L" --videos "$S" --artifacts "$R/artifacts" --out "$L/seq-comparison.json" --v82 --check-only
"$P" -m road3.vehicle_seq_eval --run "$L" --videos "$S" --artifacts "$R/artifacts" --out "$L/seq-paired-v81.json" --v81 --seq 1 7 --check-only
"$P" -m road3.vehicle_seq_eval --run "$L" --videos "$S" --artifacts "$R/artifacts" --out "$L/seq-paired-v82.json" --v82 --seq 1 7 --check-only
"$P" -m road3.vehicle_seq1_window --run "$L" --videos "$S" --artifacts "$R/artifacts" --out "$L/seq1-window.json" --check-only
"$P" -m road3.vehicle_seq_review --run "$H" --videos "$S" --artifacts "$R/artifacts" --report "$H/seq-comparison.json" --out "$L/paired-review.html" --extra-run "$L" --next-run "$L" --seq 1 7 --check-only
"$P" -m road3.vehicle_seq_review --run "$H" --videos "$S" --artifacts "$R/artifacts" --report "$H/seq-comparison.json" --out "$L/seq-review.html" --extra-run "$K" --next-run "$L" --check-only
"$P" -m road3.vehicle_device_review --run "$H" --v8 --v81-run "$K" --v82-run "$L" --check-only
```
