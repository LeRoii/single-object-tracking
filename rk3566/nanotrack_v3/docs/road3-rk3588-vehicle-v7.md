# Road3 V7 车辆遮挡、重捕和模板验证

2026-12-20，分支 `codex/detector-road3-rk3588`，基线 `c37225e6c32d008328df088360ef5e29dc85173b`。代码与本报告同提交。[输入、产物与 SHA-256](road3-rk3588-vehicle-v7.sha256) 记录主机绝对路径。[V6](road3-rk3588-vehicle-v6.md) 的检测权重、三阶段阈值、尺寸修正和无初始化 IoU 限制全部保留。三个新开关默认关闭，只对分档 Road3 整目标车辆（类 2）生效。

## 本轮实现

- `road3_vehicle_motion_takeover` 在内部仍处于 SUSPECTED、无有效控制、没有模板切换或运动更新的帧，允许独立运动预测接管对外输出。需要初始化后有效观测修正、连续帧、递增时间、间隔 ≤200 ms、有效可信控制记录、速度证据 ≤2500 ms、有效的影子运动模型和画内预测框。断帧、重捕和恢复回滚清除资格。对外是 SEARCHING / MOTION_SEARCH，`accepted=0`，无观测，发布预测位置。内部继续局部核验，不让猜测更新模板、速度或重捕计数。接管改变下游看到的阶段，A8 状态映射和伺服效果仍需独立核对。
- `road3_vehicle_high_score_guard` 在 V6 遮挡保护上增加四帧连续原始解码框历史。第一种情况是分数 ≥0.99、连续两帧峰值间隔低于基线超过 0.05、APCE 至少为基线 99%、宽度最大与最小比小于 1.05、高度低于三帧前和当前运动预测高度的 90%。第二种情况是运动输入已冻结、峰值间隔低于冻结参考一半，连续两帧相对当前预测变扁并扩张（高 <65%、宽 >110%）。两种都禁止用残片重新定位。沿用 200 ms 等待上限，搜索优先。缺框、断帧、贴边、试用期等清空历史。`VEHICLE_FRAGMENT_HISTORY` 是共同原因码，不能只按它区分两种情况。
- `road3_vehicle_weak_template_guard` 读取实际支持恢复的检测命中档位。弱档恢复仍须 NanoTrack 验证。试用期双头通过原有可靠性和几何检查后，如任一轴中心偏差超过两框在该轴较小尺寸的 15%，用已提交的 Recent 继续评估，清零试用连续计数和检测支持次数，保留来源水位，禁止立即提交。持续偏离达 3 帧回滚，更早触发硬拒绝仍直接回滚。强档、行人和骑行者保持原路径。

## 回放有效性

第一版离线程序每车新建控制器，同时复用 NanoTrack，导致模板事务号重用。`RecentSafeTemplates::prepare` 会拒绝已有编号。四次预跑的 `car_008` 都在尾段连续 4 次 PREPARE_FAILED，V7 的 `car_010` 连续 6 次失败，延迟到 31 帧。保留 `road3-v7` 原始输入和日志，排除这些结果。相同的生命周期问题也可能影响 [V5 历史回放](road3-rk3588-tracking-v5.md) 的可比性，不沿用其重捕统计。

正式对照在 `road3-v7-recheck`。同一跟踪器与同一 LongTermRuntime 配对，逐目标 initialize，保留防重校验。记录每帧事务号，评分要求全程严格递增、动作成功和每次接管的跟踪输出框等于独立预测。另有合成反例覆盖跨车编号回退、准备失败和篡改预测框。两组 V6/V7 使用同一新二进制，按 V6、V7、V7、V6 顺序。预跑到复测同时调整了横向扩张的残片规则，预跑不作单因素对照。

数据来自 `data/occ_video_1/1.mp4`，`full_object_estimates_v1`，每车从 0 编号，共 10 车各 271 帧，排除初始化。2481 帧完全可见使用对外 tracking_bbox，接受且有有效观测且 IoU ≥0.45 才记正确。49 帧部分遮挡仅 12 帧有可见中心。109 帧全遮仅 4 帧有估计中心，误差只作辅助。60 帧出画和 1 帧无有效框另列。重捕延迟从重新完全可见到该段第一次正确接受，单次正确不能证实身份长期稳定。`car_002` 第 213、214 帧天桥栏杆附近仍能看到部分白车，建议复核遮挡起点，本文始终按已锁定标注计数。

## RK3588 隔离视频结果

两轮是同一段视频的重复测量，顺序交叉以观察时序差异。每行 2700 个非初始化回调。全遮列按“误接受 / 运动预测 / 无控制”排列，出画只列误接受。可见正确按全部 2481 帧统计，低重叠为已接受但 IoU <0.45。

| 轮次 | 可见正确 | 低重叠 | 全遮 109 帧 | 出画 60 帧 | 30 帧内找回 | 回调均值 / P95 ms | 异步检测均值 / P95 ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| A V6 | 2436 | 11 | 5 / 66 / 38 | 0 | 9/9 | 7.617 / 9.074 | 19.939 / 20.225 |
| A V7 | 2427 | 3 | 0 / 109 / 0 | 1 | 9/9 | 7.576 / 8.944 | 19.955 / 20.234 |
| B V7 | 2428 | 3 | 0 / 109 / 0 | 0 | 9/9 | 7.592 / 8.935 | 19.990 / 20.271 |
| B V6 | 2435 | 12 | 5 / 66 / 38 | 0 | 9/9 | 7.589 / 8.946 | 20.000 / 20.263 |

异步检测实测调用数依次 862、862、861、862，过期均为 0。摊到全部非初始化帧为 6.366、6.371、6.374、6.385 ms。检测与跟踪并行，二者不可直接相加。回调时间不含视频解码、节拍等待和诊断输出，30 Hz 限速后 29.94–29.95 FPS，不能外推最大吞吐或业务并发耗时。四组模板动作依次 16、22、22、16 个，全部成功。

- 每轮 V7 发生 54 次接管，覆盖 41 帧全遮、10 帧部分遮挡、3 帧可见。109 帧全遮中还包括原流程已在搜索的帧。部分遮挡有效控制 40 → 49，12 个可见中心平均距离 A 轮 8.84 → 6.22 px、B 轮 8.84 → 6.23 px。仅 4 个全遮估计中心对应平均距离 10.86 → 6.83 / 6.82 px，样本太少且位置有估计误差。
- V6 两次都接受 `car_002` 213–216 和 `car_003` 217。V7 两次在 002 的 213–215 帧进入残片保护，216 仍拒绝。003 的 217 帧在更早的跟踪路径改变后已进入搜索。两次残片原因码仅见于 002 和 010，不能把 003 的改善单独归给扩张判据。`car_010` 第 168 帧高分触发保护，V6 在 172 恢复，V7 在 177 重新核验，恢复延迟从 3 到 8 帧。
- `car_006` 两轮 V7 在 214 帧均已内部重捕，IoU 仅 0.317。215、216 帧回到 Recent 后达到 0.500、0.566，217 回滚，220 再暂存，223 提交。V6 在 217 提交后，220 帧 IoU 只有 0.306 / 0.253。新保护避免偏框延续，尚未解决错误首帧。`car_003` 147、148 也保留 Recent，149 回滚，153 才再暂存。两轮均少 5 个正确帧。B 轮第 145 帧运动预测仍获控制，tracking_bbox IoU 低于 0.10，不能据此认定控制中心精度达标。
- `car_004` 在 A 轮 241 出画后仍接受贴底的 43.49 × 15.27 px 框，242 才转搜索。B 轮未重现。两版出画段均有算法控制标志，V7 A 轮其中 59 帧由运动搜索提供，其余三组各 60 帧。出画、全遮应分开判断，未验证云台行为。
- V7 相对 V6 可见正确 A 轮增 6 失 15，B 轮增 6 失 13。两轮增加的帧全部位于 006，损失集中于 003、010，另有 004 和 008。共同接受的可见帧分别 2430、2431，平均 IoU 0.8685 → 0.8704 和 0.8687 → 0.8699，面积比中位数 1.034 → 1.038 和 1.033 → 1.037。`car_008` 两轮 V6 在 257、V7 在 258 恢复。可见覆盖下降，建议保留实验开关。

## 主机隔离对照

同一新版 Release 可执行文件，ONNX CPU 固定延迟 1 帧 / 2 帧，逐项只在 V6 上启动一个开关。对照 `$G/publish-d1` 和 `$G/publish-d2`，三个新开关全关闭时，两种延迟剔除 7 个计时字段后的决策哈希各自与原版一致。

| 方案 | 可见正确 | 接受低重叠 | 全遮误收 | 全遮有控制 | 严格通过车辆 |
|---|---:|---:|---:|---:|---:|
| V6 | 2419 / 2442 | 21 / 2 | 3 / 4 | 68 / 70 | 0 / 1 |
| 只开预测接管 | 2419 / 2442 | 21 / 2 | 3 / 4 | 109 / 109 | 4 / 6 |
| 只开残片保护 | 2419 / 2436 | 21 / 2 | 0 / 0 | 66 / 67 | 0 / 1 |
| 只开弱档模板保护 | 2429 / 2437 | 2 / 2 | 3 / 4 | 68 / 70 | 1 / 1 |
| V7 联合 | 2429 / 2431 | 2 / 2 | 0 / 0 | 109 / 109 | 5 / 7 |

主机各组都在 30 帧内找回 9/9，出画误接受 0。严格评测另查控制连续、短时恢复窗口和预测加速度。V7 第 1 种延迟 `car_001` 恢复帧 191 超出 [182,190)，`car_008` 在接管转内部搜索的 247–248 帧中心跳动。两种延迟都剩 002 和 006 预测连续性、005 第 169、170 帧可见框门槛。例如在 1 帧延迟 002 第 225→226 帧跟踪中心 y 707.6→721.7，控制中心 y 707.6→708.0。局部视觉搜索能独立改跟踪和显示框，接管后首个内部搜索的平滑历史也仍来自接管前的内部输出。下一步单独记录局部搜索命中、接管前后发布历史和控制坐标，分别验证过渡，不能以显示跳动直接推断控制跳动。设备日志没有完整主机评测字段，不套用严格通过数。

重点复测 006 首个弱档接受、003 后续保守回滚、010 过早升级和 004 出画。需增加独立视频、不同速度、边缘及相似车辆交会。本轮只对车辆和固定视频有效，未验证行人、骑行者、相机运动补偿、正式并发、原生开发板 Debug、生产构建或人工吊舱验收。

## 复算与运行环境

在本次工作树执行。`road3-v7-recheck` 保留结果。下列复算只读已完成的各组输出。生成新记录时，主机回放和配对命令去掉 `--check-only` 并使用独立输出目录。设备评分须先取得新日志，再运行 `score7 "$tag"` 生成新报告，不能将生成命令的标准输出与旧摘要比较。任何比较前先检查 V6 和 V7 清单。

```bash
export R=/home/u20/single-object-tracking
export W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218"
export F="$A/road3-v5" G="$A/road3-v6" H="$A/road3-v7-recheck"
export P="$R/.venvs/yolov8-visdrone/bin/python" T="$R/artifacts/rk3588-debug-deploy/nanotrack"
export V="$R/data/occ_video_1" PYTHONDONTWRITEBYTECODE=1
cd "$U"
sha256sum -c "$H/SOURCES" --quiet
sha256sum -c docs/road3-rk3588-vehicle-v6.sha256 --quiet
sha256sum -c docs/road3-rk3588-vehicle-v7.sha256 --quiet
cd "$U/tools"
set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
for pair in default:output coast:motion fragment:fragment weak:weak-template v7:v7;do
  for delay in 1 2;do
    run="$H/${pair%:*}-d$delay"
    "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$H/cli/road3_host_replay" --mode "${pair#*:}" --delay "$delay" --out "$run" --check-only
    "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$G/publish-d$delay" --after "$run" --out "$run.json" --check-only
  done
done
set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
score7(){
 local n="$1" log="$H/logs/$1"
 shift
 "$P" -m road3.vehicle_device_eval --stdout "$log.stdout" --stderr "$log.stderr" --root "$V" --vehicle "$A/vehicle-v1" --binary "$H/payload/track" --bundle "$H/payload/v8" --tracker "$H/payload/nano" --controller "$H/payload/v${n#?}.conf" --seeds "$H/payload/async-seeds.txt" --out "$H/$n.json" "$@"
}
for tag in a6 a7 b7 b6;do score7 "$tag" --check-only | cmp - "$H/$tag.summary";echo "verified $tag";done
"$P" -m road3.vehicle_device_review --run "$H" --check-only
```

共同接受帧的口径沿用 `tracking_pairs.compare`。重算时读取同一批已核验日志和报告。

```bash
"$P" - "$V" "$A/vehicle-v1" "$H" <<'PY'
from pathlib import Path
import sys,json
from road3 import tracking_pairs as pairs,tracking_eval as ev
from road3.io_utils import digest
root,vehicle,h=map(Path,sys.argv[1:])
refs=ev.truth(root,vehicle)
p=h/'payload'
identity=dict(ev.bundle_identity(p/'v8')[0],binary=digest(p/'track'))
for tag in ['a','b']:
 runs={}
 for n in ['6','7']:
  log=h/'logs'/(tag+n)
  raw=[log.with_suffix('.'+ext) for ext in ['stdout','stderr']]
  r=json.loads((h/(tag+n+'.json')).read_text())
  assert [digest(f) for f in raw]==[r['stdout_sha256'],r['stderr_sha256']]
  episodes,meta=ev.parse(*(f.read_text(errors='replace') for f in raw),identity,refs,
                         controller_sha256=digest(p/('v'+n+'.conf')))
  assert all(r[k]==v for k,v in meta.items())
  runs[n]=pairs.visible_scores(episodes,refs)
 c=pairs.compare(runs['6'],runs['7'])
 print(tag,c['common_accepted'],c['gained'],c['lost'])
 for side in ['before','after']:
  d=c[side]
  print(side,d['matched'],d['iou']['mean'],d['area_ratio']['median'],d['center_px']['mean'])
 print([(k,v['gained'],v['lost']) for k,v in c['tracks'].items() if v['gained'] or v['lost']])
PY
```

主机 C++ Debug 34/34、Python 含回环服务器与浏览器 324/324。首次新加的扁框测试同时撞到其它观测门槛，改为隔离测试冻结、重复与峰差并重跑全套。受限环境的 5 个本地端口测试在开放回环权限后重跑通过。中途终止的 `motion-d*` 不作证据，完整重跑保存在 `coast-d*`。离线页 `$H/vehicle-review.html` 将原图裁片与跟踪框、独立预测和真值分层显示，7 个片段 219 帧。断网 Chromium 148 检查两轮逐段载图、切帧、390 px 布局，输出 `$H/browser-verified.log`。

主机构建和测试命令如下。复建时更换构建目录以保留原始二进制。

```bash
cd "$U/tools"
cmake -S .. -B "$H/debug" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122"
cmake --build "$H/debug" -j3
ctest --test-dir "$H/debug" --output-on-failure
cmake -S road3_host -B "$H/cli" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON
cmake --build "$H/cli" --target road3_host_replay -j5
cd "$W"
env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests
```

设备是 `ok3588`、Linux 5.10.66 aarch64、OpenCV 4.5.1、RKNN 1.6.0 (9a7b5d24c)、driver 0.7.2，`/usr/lib/librknnrt.so` SHA-256 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。设备没有原生 g++ 和 cmake。仅为文件回放，WSL 目录 `/home/wjm/road3-v7.YcUGaoPf` 用 GCC 10.3.0 和已有 SDK 编译 71 项源码清单对应程序。`track.dbg` SHA-256 `fe10c06ee77034bdc77bce79976d13ced46af17780102f12f11af037e0461113`，`track` SHA-256 `356f325bd6926bc2509c9f24323faae38c6121ad22a03b8430796ff215f2ae4f`。WSL 在空目录解包 `$H/sources.tar`，校验 `sha256sum -c SOURCES` 后执行以下命令。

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

临时目录 `/tmp/road3-v7.w8nBNWdQ`。先核对设备和可执行文件身份、`payload/SHA256SUMS`、运行库、原进程和看门狗。用户授权暂挂 viewlink 后运行 `$H/replay.sh`，其 PID、起始时钟和目录仅对应本次环境，不可直接重放该脚本。每组文件实验命令如下，`cfg` 依次取 `v6.conf v7.conf v7.conf v6.conf`，日志前缀分别为 `a6 a7 b7 b6`。

```bash
timeout 165 nice -n 8 taskset -c 4-7 ./track 1.mp4 async-seeds.txt nano "$cfg" \
  v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 --offline-30hz
```

检测在 NPU core 0，NanoTrack 在 core 1，相机补偿关闭。`initial-state.log`、`run.log` 和 `final-state.log` 记录 `/app/bin/viewlink_app` PID 1531、开始时钟 1260，S→T→S，看门狗 1532 保持运行，结束后 core 2 负载 54%。`logs` 保存四组 stdout 和 stderr，与设备逐个核对哈希，再清理两次回放临时副本。没有写入业务目录、发送控制指令或改动启动项。这只能验证隔离的文件回放和进程恢复，实时画面、伺服和人工验收仍待实测。
