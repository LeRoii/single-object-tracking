# Road3 车辆框偏大与全遮挡误接受的主机复盘

2026-12-19，基线 `5729d50f9f2ae0898831d33db494df3a6e5ce3b8`。代码、测试和本记录同一提交。只验证 RK3588 实验方案在 x86 主机上的行为。[V5 离线记录](road3-rk3588-tracking-v5.md)保留原值，[本轮 SHA-256 与绝对路径](road3-rk3588-vehicle-v6.sha256)覆盖模型、执行文件、配置、指标、输入和逐帧页。

**建议保留可选设置继续验证，暂不切换默认配置。** 只校正最终跟踪框能消除大部分面积偏差。联合检查车辆高度和响应峰能拦住多数全遮误接受，但等待证据也会损失可见正确帧和连续控制。未换权重、未改 V5 分阶段阈值、未增加初始化 IoU 限制。未连接设备，未改 A8 状态映射、契约和生产包。

## 两个问题来自哪里

### 车辆框偏大

1. 复算 V5 的旧 VisDrone9 和分阶段 8n INT8，在共同接受的 2243 个可见帧上，跟踪框面积相对真值的中位数由 1.032 增至 1.165。更换检测器同时改变了初始化、跟踪辅助和异步时序，不能把差值都归给 INT8 量化。
2. 重读 V4 的 300 张设备标定图日志。模拟以真值中心点击，边长 128，限同一真值被三个版本都采用车辆框的 1223 例，包含错误采用。旧版、8n FP16、8n INT8 检测框面积比中位数依次是 1.028、1.121、1.114。8n 的两种精度都已有偏大趋势。
3. 主机 ONNX 延迟一帧，V5 可见且直接接受 RECENT 的 2414 帧，解码原框、发布跟踪框、显示框面积比中位数为 1.134、1.165、1.182。`long_term_runtime.cpp` 原先对可信刷新做半权重混合，再偏向两者较大的尺寸。除保留的小尺寸等例外，检测面积小到跟踪面积的一半才允许缩小。小幅扩大会保留，对称的小幅收缩却常被抵消。三种框不能混算。
4. 在 300 图上从 0.90、0.93、0.95、0.97、1.00 选缩放，逐个留出 15 个来源组时其余组都选 0.95。全部 1466 个车辆采用例，面积比 1.114 → 1.021，平均 IoU 0.833 → 0.851。固定该值复算 V3 的 600 张已复核冻结图的 Toolkit 缓存，2443 例，面积比 1.088 → 1.000，平均 IoU 0.841 → 0.852，IoU ≥ 0.50 从 2374 到 2376，增加 3、损失 1。20/27 组均值改善，753 例 IoU 变差，460 例未改尺寸。静态测的是采用框，416 裁片边界保守代替原图边界，缩后须仍包含点击，不能直接代表后续跟踪。

### 全遮挡误接受和观测控制

- 历史 V5 设备记录中全遮 109 帧有 22 帧仍接受，均来自运动区域内的跟踪观测。另有 21 帧没有接受却仍用观测控制。弱档候选核验当帧没有直接接受。设备日志不足以判定每次误收的响应原因，下述定位来自同视频的主机回放，逐帧号从 0 开始。
- 主机 ONNX 延迟一帧的 14 次全遮误收都走直接接受。高度已塌缩时，受限后的框仍可保持合理形状，局部纹理能产生很高的分数，Recent 和 Safe 也可能复用同一响应。只将已识别目标的失败票数从 3 改成 2 反而导致 41 帧全遮、35 帧出画被接受，可见正确降到 2322，30 帧内恢复降到 8/9。过早进入错误的恢复轨迹会放大局部判断错误。
- 例子见 `car_001` 第 172 帧。原始高度是运动预测高度的 84.8%，峰值区分度相对可信参考下降 0.420，原始分数仍为 0.985。`car_002` 第 214 帧的高度为 41.69 / 47.71 px，区分度下降 0.118，PSR 仅降 2.6%，APCE 反升 4.6%，分数 0.999801。仅靠低分或统一调高置信度线无法兼顾两类情况。单独用高度 < 90% 和区分度下降 > 0.10 筛 V5 一帧回放的直接接受行，也会命中 73 个可见帧。未按片段特调高分例外，未修改遮挡边界真值。
- `publish_tentative` 原先在启用运动搜索或可信控制仍有效时，可能把未接受的疑似框作为 `OBSERVATION` 输出。V5 一帧回放的全遮有 14 帧接受，但观测控制有 30 帧。必须分开统计。

## 实现和开关

`ControllerConfig` 新字段均默认禁用或为 1。只对已解析分阶段策略、整目标、类号 2 生效。主机 `output` 配置在 V5 的 `controller.conf` 后追加以下三行。

```ini
road3_vehicle_occlusion_guard=true
road3_vehicle_symmetric_size=true
road3_vehicle_output_scale=0.95
```

- `long_term_controller.cpp` 在有可信参考、非试用、无边界裁剪、尚未判为搜索的普通跟踪中，联合要求原始分数 < 0.99、峰值区分度相对可信参考下降 > 0.10、解码高度 < 预测高度的 90%。记录 `VEHICLE_EXTENT_RESPONSE_DROP`。先进入疑似，冻结可信运动更新、响应学习和模板学习。连续未接受达到已有 `uncertain_ms=200` 时进入搜索。保留已有独立双头核验的提前路径，防止普通双头一致或先前的暂停学习标记覆盖本次拒绝。连续性复核显式检查可选值存在。
- 启用保护后，车辆疑似观测均不能授权观测控制。只有原有搜索授权可产生 `MOTION_SEARCH`。保留强弱分层与 NanoTrack 核验。`control_valid=false` 只描述算法输出，A8 的 `host_tracking_status.hpp` 仍可将 SUSPECTED 映射到跟踪状态，`rect[0]` 仍走跟踪框，不能据此推断实际伺服停止。
- `long_term_runtime.cpp` 只在已确认、新鲜的跟踪刷新上，允许半权混合后宽高均在 RECENT 框的 90%–110% 内时双向调整。沿用逐帧限幅，最大 10%，排除疑似保护框。该项可改变发布的控制框几何。
- `road3_vehicle_output_scale` 在 `finish_visual_tracking` 完成形状恢复和内部记忆后，围绕中心只改 `tracking_bbox`。限直接接受的 RECENT，跳过重捕帧、裁边、触图像边界、缩后短边小于 10 px 的框。宽高各乘 0.95 对应面积乘 0.9025。不会缩小独立显示框或改变模板。保留 `road3_vehicle_size_scale` 作为初始化及刷新的对照实验，两项范围 [0.90, 1.00]，禁止同时非 1。早期在回调前校正的版本存在 3 帧被回调改回，已排除。

## 评测方法和结果

同一 `data/occ_video_1/1.mp4` 的 10 次单目标回放，每次 271 帧。首帧实测 ROI，自动确定类别，关闭相机运动补偿，局部检测区域 416，8n 输入 640。沿用 [V5 分阶段清单](road3-rk3588-tracking-v5.md)，车辆初始化 > 0.50，辅助 ≥ 0.30，重捕弱档 [0.25, 0.60)，强档 ≥ 0.60。比较时固定检测返回延迟、后端、真值、检测图和跟踪模型。NanoTrack 使用 ONNX Runtime CPU。没有测量 NPU 延迟、并发负载或吊舱控制。

主表排除 10 个初始化帧。2481 帧可见且有实测框，49 帧部分遮挡，109 帧全遮，60 帧出画，`car_004` 第 42 帧无实测框。可见正确要求接受、观测有效且 `tracking_bbox` IoU ≥ 0.45。可见平均 IoU 包含预测。面积比和配对 IoU 只用同帧双方均接受的可见框。部分遮挡只对 12 帧可见中心计误差，全遮只有 4 帧估计中心可作辅助。重现后 30 帧指全遮或出画后首段连续可见内第 0–29 帧出现正确观测，不证明身份持续正确。严格评测器另含首帧，要求全遮时无观测、处于搜索并保持预测和控制连续。十车共享视频，本轮已经用于调试，不是独立视频盲测。

| 后端与延迟 | 可见正确 / 2481 | 可见平均 IoU | 共同接受数 | 面积比中位数 | 配对平均 IoU | 全遮接受 / 109 | 全遮观测控制 | 出画接受 / 60 | 严格通过 / 10 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ONNX 1 帧 | 2425 → 2419 | 0.8130 → 0.8557 | 2439 | 1.166 → 1.048 | 0.8182 → 0.8616 | 14 → 3 | 30 → 3 | 0 → 0 | 0 → 0 |
| ONNX 2 帧 | 2444 → 2442 | 0.8183 → 0.8600 | 2442 | 1.158 → 1.041 | 0.8243 → 0.8655 | 15 → 4 | 30 → 4 | 0 → 0 | 1 → 1 |
| Toolkit2 INT8 1 帧 | 2434 → 2430 | 0.8221 → 0.8591 | 2436 | 1.141 → 1.023 | 0.8277 → 0.8656 | 15 → 3 | 35 → 3 | 0 → 0 | 0 → 0 |

INT8 模拟的全遮误收减少 80%。本轮唯一残留为 `car_002` 的 213–215 帧，分数依次为 0.999902、0.999873、0.998031。新规则命中 22 个全遮帧、2 个部分遮挡帧、0 个可见帧。全遮观测控制减少 32 帧，其中 12 帧来自误收减少，另 20 帧来自禁用未接受的疑似观测控制。全遮运动搜索控制 62 → 67 帧，无有效控制 12 → 39 帧。有控制的部分遮挡帧 49 → 40，可见帧 2480 → 2474。部分中心和全遮估计中心的平均误差分别保持为 8.84、10.87 px。

INT8 前后 30 帧内均找回 9/9，`car_001` 从重现后 5 帧推迟到 10 帧，第 192 帧超过该段严格窗口 [182,190)。`car_003` 第 183 帧 IoU 从 0.47 降到 0.44，`car_007` 第 225 帧和 `car_008` 第 257 帧各增加 1 个正确帧。共同接受帧平均中心误差 2.013 → 1.980 px。在直接接受 RECENT 的可见帧上，独立显示框面积比中位数仍为 1.161 → 1.162。检测请求含首帧从 525 到 523，不能当作耗时测量。严格评测未通过，10 个目标中 9 个未通过连续控制，7 个未通过全遮状态，4 个未通过预测连续性，2 个有可见框问题，1 个未通过重捕窗口，同一目标可有多种问题。

### 分离尺寸修正、遮挡保护和检测时序

| ONNX 实验 | 正确帧，1 / 2 帧延迟 | 可见平均 IoU，1 / 2 | 全遮接受，1 / 2 | 出画接受，1 / 2 |
|---|---:|---:|---:|---:|
| V5 基线 | 2425 / 2444 | 0.8130 / 0.8183 | 14 / 15 | 0 / 0 |
| 只开末端尺寸校正 | 2425 / 2444 | 0.8524 / 0.8549 | 14 / 15 | 0 / 0 |
| 只开遮挡保护 | 2418 / 2442 | 0.8118 / 0.8162 | 3 / 4 | 0 / 0 |
| 保护加双向调整 | 2418 / 2442 | 0.8180 / 0.8239 | 3 / 4 | 0 / 0 |
| 再加末端尺寸校正 | 2419 / 2442 | 0.8557 / 0.8600 | 3 / 4 | 0 / 0 |
| 双向调整加初始化及刷新缩框，无保护 | 2432 / 2399 | 0.8569 / 0.8510 | 21 / 21 | 0 / 0 |
| 双向调整加初始化及刷新缩框，有保护 | 2431 / 2402 | 0.8549 / 0.8502 | 3 / 3 | 0 / 2 |
| 末端校正，联合异常直接进搜索，临时对照 | 2423 / 2436 | 0.8579 / 0.8609 | 3 / 4 | 0 / 0 |

- 最小改动是仅追加 `road3_vehicle_output_scale=0.95`。和原始配置相比，两个延迟分别修正 2381、2388 帧，面积比中位数从 1.166、1.158 降为 1.055、1.046。没有改变任何帧的正确观测判定。该单项只验证了 ONNX，未单独测 INT8。它也没有减少全遮误收。
- 旧配置在新程序重复回放，两个延迟各 2710 帧，去除 7 个实测耗时字段后各自的整组决策 SHA-256 与基线一致。逐项隔离末端校正时分别改变 2368、2375 帧。仅 `tracking_x/y/width/height` 允许变化，中心保持误差按坐标校正公式 ≤ 0.0002 px。控制、显示、请求时序、跟踪内部记录等非耗时字段逐项相等。这项保证只属于末端缩放。
- 缩小初始化模板会改变采样和后续轨迹。两帧延迟有保护时比基线少 42 个正确帧，其中 `car_003` 净少 38。第 143 帧归一化中心距离 0.174672 略低于 0.175 的融合门限，重捕中心高约 18 px，IoU 0.441。第 166 帧原始框 IoU 0.832，却因高度低于既有尺度下限进入搜索，到 193 才恢复。这两处均未触发新遮挡规则。`car_004` 的 241–242 帧还出现出画误收。故不选缩小初始化模板，即使同图 INT8 模拟中该实验有 2434 → 2434 个可见正确帧、15 → 3 个全遮误收。
- 保护加末端校正的两组 ONNX 回放，完整重现事件均为 9/9。请求数含首帧分别为 524 → 528、520 → 523。全遮时 `MOTION_SEARCH` 分别 61 → 65、61 → 66，`NONE` 分别 18 → 41、18 → 39。部分遮挡有效控制均由 49 降至 42。缺口集中于 `car_004` 的 127–132 帧及 `car_010` 的 157 帧。部分可见中心平均误差都为 9.36 px，辅助估计中心误差都为 10.90 px。
- 同样的高度与响应条件改为立即进入搜索，两个延迟下全遮的 `MOTION_SEARCH` 都增至 94 帧，`NONE` 降到 12、11 帧，严格通过数变成 3/10、4/10。但在两帧延迟下 `car_001` 比基线晚 4 帧，`car_006` 晚 3 帧，`car_007` 晚 3 帧，`car_008` 早 2 帧。`car_001` 第 192 帧超出严格窗口 [182,190)。该临时源码仅用于主机对照，未将“立刻搜索”带入配置或作为 INT8 结果。

### 剩余案例

- `car_002` 全遮后的 213–215 帧两组 ONNX 仍误收，分数均高于 0.99。`car_010` 在两帧延迟下还于 168 帧发生 `DETECTOR_SUPPORTED_REANCHOR`，分数 0.999832，下一帧才标为可见。需要核验高分局部纹理与真实形变的区别。没有把全遮定义改成低分或静止。
- 一帧延迟少 7 个正确帧、增 1 帧。`car_001` 晚 1 帧。`car_006` 原本全遮误收 199–203 帧，改后全拒。两版同在 205 帧搜索、217 帧重捕，但请求从 213/216 移到 212/215。候选 216 帧重置形状窗口，217 帧用弱档核验，Safe 复用 Recent。重捕中心 y 和高为 741.0 / 78.8，真值 757.9 / 50.0，218–223 帧已接受但 IoU 仅 0.341–0.383。220 帧提交的试用模板持续偏高。`car_008` 早 1 帧。
- 两帧延迟少 4 个正确帧、增 2 帧。`car_007` 第 224–227 帧输出框位置已接近真值，仍在等第二次检测确认，228 帧才接受。`car_008` 提前 2 帧。仅开保护也复现上述损失。建议保留独立的两次确认，评估疑似期的检测时序，以及弱档重捕后试用模板与原模板的持续中心偏离。
- [逐帧对照页](file:///home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v6/cases.html)为本机独立 HTML，7 组、167 个原视频裁片。已核对裁片像素、1670 个日志框和断网 Chromium 交互，切换延迟时显示对应 ONNX 运行。页面不含 INT8 模拟或直接搜索临时实验。地址随本机工件保存，不随 Git 分发。

## 复现与证据边界

工作树 `codex/detector-road3-rk3588`。控制器源自 `$R/artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf`，SHA-256 `838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38`，区别于本分支公共契约中的历史 `52a3722e…`。只比较实验配置。旧 RKNN 模型、NanoTrack 及来源另见 [V5 工件记录](road3-rk3588-tracking-v5-evidence.md)。下面给出本机环境与运行参数。已有运行以 `--check-only` 验证，重跑须使用新输出目录，避免覆盖原始记录。

```bash
export R=/home/u20/single-object-tracking
export W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218"
export F="$A/road3-v5" G="$A/road3-v6" P="$R/.venvs/yolov8-visdrone/bin/python"
export T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
cmake -S .. -B "$G/debug" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON \
  -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON \
  -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 \
  -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122"
cmake --build "$G/debug" -j2
ctest --test-dir "$G/debug" --output-on-failure
cmake -S road3_host -B "$G/publish" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON
cmake --build "$G/publish" --target road3_host_replay -j3
cd "$W"
env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages \
  "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests
cd "$U/tools"
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
"$P" -m road3.tracking_pairs --root "$V" --vehicle "$A/vehicle-v1" --run "$F" --out "$F/pairs.json" --check-only
"$P" -B -m road3.vehicle_size_calibration --artifacts "$A" --out "$G/size.json" --check-only
"$P" -B -m road3.vehicle_size_calibration --artifacts "$A" --out "$G/frozen-size.json" --frozen --check-only
"$P" -B -m road3.vehicle_cases --artifacts "$A" --out "$G/cases.html" --check-only
```

C++ Debug 最后两次均为 34/34，Python 含浏览器回归 320/320。并行负载期间曾在 `a8_adapter` 的实际回调测试看到第 2 帧 `INPUT_DISCONTINUITY` 与实例引导断言失败，该路径有 200 ms 时间限制。保留失败与复测日志，未改 A8 或放宽断言，确切调度原因未确定。Release 构建仍有既有可选值及聚合初始化编译警告。

### ONNX 逐帧对照

每次回放在 `$G/<运行名>/` 保留 `identity.json`、`host-manifest.json`、`car_001` 至 `car_010` 的 `result.json`、`frames.csv`、`evaluator.json` 和原始日志。各比较 JSON 包含双方的程序、配置和模型身份以及每辆车的 `result.json` 哈希，后者记录完整命令与逐文件哈希。表中每个比较名对应 `$G/<比较名>.json`。`base` 和 `base-d2` 分别是两个延迟的参照。早期消融先用本机临时入口运行，后以统一入口逐项复核。`publish` 是本提交的 Release 回放程序，`fixed` 是尚无末端缩放的中间版，`final` 为关闭新选项的早期版本。保留各自身份，勿用文件夹名称推定最终版本。

| 模式 | 一帧 / 两帧运行名 | 二进制目录，依次 | 比较名 |
|---|---|---|---|
| base | base / base-d2 | `$F/cli` / `$G/final` | 基准 |
| base | publish-base-r1 / publish-base-d2 | `$G/publish` | default-d1 / default-d2 |
| two | two / 未跑 | `$F/cli` | ablate-votes |
| guard | single-guard / guard-d2 | `$G/fixed` | only-guard / guard-d2 |
| guard-symmetric | no-seed / no-seed-d2 | `$G/fixed` | symmetric / symmetric-d2 |
| size | publish-size / size-d2 | `$G/publish` / `$G/fixed` | size-d1 / size-d2 |
| candidate | release / verified-d2 | `$G/fixed` | release / verified-d2 |
| output | publish-d1 / publish-d2 | `$G/publish` | paired-d1 / paired-d2 |
| output-only | extent-d1 / extent-d2 | `$G/publish` | extent-d1 / extent-d2 |
| output | early-d1 / early-d2 | `$G/early-search` | early-d1 / early-d2 |

```bash
verify_vehicle() {
  "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" \
    --binary "$1/road3_host_replay" --mode "$2" --delay "$3" --out "$G/$4" --check-only
}
verify_vehicle "$G/publish" output 1 publish-d1
verify_vehicle "$G/publish" output 2 publish-d2
pair() {
  "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" \
    --before "$G/$1" --after "$G/$2" --out "$G/$3.json" ${4:-} --check-only
}
pair base publish-d1 paired-d1
pair base-d2 publish-d2 paired-d2
pair no-seed publish-d1 output-isolated-d1 --output-only
pair no-seed-d2 publish-d2 output-isolated-d2 --output-only
pair publish-base-r1 extent-d1 extent-d1 --output-only
pair publish-base-d2 extent-d2 extent-d2 --output-only
```

直接搜索的临时对照仅将 `VEHICLE_EXTENT_RESPONSE_DROP` 中 `unaccepted_since_ms_` 初始化之后的超时分支替换为 `disposition = RecentDisposition::kSearch;`。保留临时源码、链接命令与哈希。其余对象取自 `publish`，从 `$G/publish` 执行以下命令重新构建时应先另存输出。

```bash
cd "$G/publish"
d="$G/early-search"
g++ -O3 -DNDEBUG -Wall -Wextra -Wpedantic -std=c++17 -I"$U/include" \
  -c "$d/long_term_controller.cpp" -o "$d/long_term_controller.cpp.o"
bash "$d/link.sh"
cp onnx_rknn_bridge.py "$d/"
```

### INT8 模拟

从同一 8n ONNX、1000 张训练集 PTQ 样本与 V5 清单重建。每组的旧、新程序共享同一次 Toolkit2 2.3.2 内存量化图，NanoTrack 仍为 CPU ONNX Runtime 1.23.2，纯 ONNX 对照使用 1.19.2。模拟脚本逐请求复算视频裁片和输入像素 SHA-256。最终重建导出 `1c4af446…`，初始化缩框试验为 `02db4160…`，均与 V5 的 `37b48e58…` 文件哈希不同。性能只在同一次重建内部比较。另按 RGB 输入 SHA-256 与早期同权重 Toolkit 回放缓存求交，基线 518/518，候选 455/455，基线与候选 462/462 的共同输入均有相同的解码前输出哈希。其余输入未据此验证，不能推断直接加载 V5 的 RKNN 或与设备数值等价。

```bash
cd "$U/tools"
export PYTHONPATH="$PWD" OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=2
verify_simulation() {
  "$R/.venvs/rknn-convert/bin/python" -u -m road3.tracking_int8_host --root "$V" \
    --binary "$G/$1/road3_host_replay" --tracker "$T" --controller "$G/$2.conf" \
    --artifacts "$A" --out "$G/$3" --baseline-binary "$F/cli/road3_host_replay" \
    --baseline-out "$G/$3-base" --check-only
}
verify_simulation fixed candidate int8-fixed
verify_simulation output output int8-output-r1
pair int8-fixed-base int8-fixed sim-fixed
pair int8-output-r1-base int8-output-r1 sim-output
"$R/.venvs/rknn-convert/bin/python" "$G/int8-overlap-output-r1.py" "$A" | cmp - "$G/int8-overlap-output-r1.json"
sha256sum -c "$U/docs/road3-rk3588-vehicle-v6.sha256"
```

`$G/output/road3_host_replay` 与 `$G/publish/road3_host_replay` 内容一致。早期二进制身份变化、退出码 143 中断的组及回调前校正版没有纳入比较。主表采用新目录完整重跑的 `publish-base-r1`、`publish-size`、`int8-output-r1` 和同次基线。历史日志与中间结果保留在工件目录。
