# Road3 V9.7 研究快照及 RC1 选版输入

2026-12-23，主机离线。`codex/detector-road3-rk3588`，父 `0eeb1eac2898265d78195fbe45a306b12fa7fd63`。用户要求暂停新增算法规则时，工作树已有 15 个修改文件。保存该现场并核对既有回放。候选版使用独立工作树，后续实验不得更改冻结标签。

## 可复现输入

`R=/home/u20/single-object-tracking`，`A=$R/artifacts/detector-road3-rk3588-20261218`，`N=$A/road3-complex-passing/bench`，`Z=$N/verified97`。本目录同名 `.sha256` 记录文件绝对路径，包含上游身份、输入清单和回归结果。`$Z/SOURCES` 以本工程根为相对路径。`$Z/lock.sha256` 包含主机程序、输入及脚本。`$N/lock97sha` 相对 `$N`，扰动输入绑定 107 片段的像素清单。全帧解码、检测和跟踪在 x86_64 CPU 进行，使用与 V9.6 相同的 ONNX 输入和时间轴。NanoTrack 三图在 `$R/artifacts/rk3588-debug-deploy/nanotrack`，识别用 `$A/onnx/yolov8n_refine_r1-640/detector.onnx`。`$A/road3-v81/payload/v8` 是目标 RK3588 工件。ONNX 桥接结果不能证明 INT8 等价或板端时延。

在 V9.6 配置基础上仅新增 `road3_vehicle_overlap_guard`、`road3_vehicle_patch_guard`、`road3_vehicle_exit_margin` 三个显式开启的实验开关，代码默认关闭。涉及邻车交会时同类候选与局部纹理核对、静止与长时间未匹配的模板约束及侧边离场预测抑制。既有测试清单在 `$Z/SOURCES`，主机回放配置及每帧记录由 `tools/road3/vehicle_replay.py`、`vehicle_passages.py` 核对。无新增模型训练。研究版 A8 仍按阶段报告可用性，INIT 应答和控制许可是不同字段。

## 已完成核对

- `ctest --test-dir "$Z/debug" --output-on-failure` 35/35，A8 另重复 5 次，主机 pytest 467/467，含本地浏览器复测。`bash "$N/check-sanitizers.sh"` ASan/UBSan 5/5，禁用泄漏检测。
- `bash "$N/regress97.sh"` 核对 `$R/data/occ_video_1` 10 目标两档和 `/home/u20/sot-data/seq1..7` 九组（seq1 加延迟 2 和交替）。V9.6 对照在 `$A/road3-complex-lanes/bench/verified96`。`$Z/regression.json` SHA-256 `e3ef8dd2ef32ae33ea0c8181730c759e98de7e93f58c2cfae9d1ab86dab27de2`。排除七列耗时，十车 20 对逐帧无差异。seq1 三档确认 2662/2713/2714，第一档从零计 432–440 帧均不可用。序列仅 seq3 从零计 2256–2259 帧存在四列差异，未确认却可用 4 → 0，确认数 1887 不变。seq7 只有 1762 个确认帧，不能证明身份。十车两档含初始化的评估器通过 7/10、8/10，可见观测平均 IoU 0.8660、0.8575。两档仍有持续控制和全遮挡语义失败，第一档另有重捕判据失败。
- 已有扰动单例，比较 `$N/sweep/{v96,v97}/*.report.json`。`11line-inner-d4`、`11utility-right-d4` 出画内部许可分别 33/33、12/12 → 0，A8 都为零。`9convoy-original-d1` 部分可见确认数 82 → 120，其可见中心平均偏差 56.71 → 5.91 px。`11slow-original-d2` 身份待定确认 12 → 0，部分可见确认 171 → 156。分母不同，不能把均值当作同帧对照。使用冻结开发标注，未经过用户逐帧验收。`seq8–12` 其余标准和扰动回放仍在进行，快照没有将未完成的任务计算在内。资源争用时 `9maersk`、`11lemon` 曾初始化超时，保留失败目录，降低并发复跑，未改超时阈值。
- 已补读的 16 段素材和修订意见保存在 `$A/road3-complex-keyframes`，`raw.log`、`*.json` 和 `revisions.json`。未合入评分数据，保留 107 段复核项目 `$R/data/seq8_12_review107_v1` 和 `$R/data/seq8_12_occlusion_cover_v1`。未审核标注不作正式验收。

## 复查

```bash
cd /home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking/rk3566/nanotrack_v3
source /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-complex-passing/bench/snapshot-env.sh
sha256sum --quiet -c "$Z/lock.sha256" "$Z/SOURCES"
(cd "$N" && sha256sum --quiet -c lock97sha)
"$P" "$N/regress.py"
for delay in 1 2; do
  "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$Z/host/road3_host_replay" --mode v97 --delay "$delay" --out "$Z/v97-d$delay" --check-only
  "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$ORIGIN96/v96-d$delay" --after "$Z/v97-d$delay" --out "$Z/paired-d$delay.json" --check-only
done
```

原视频 `seq7.MOV` 扩展名大写。回放的 `--clip30` 使用明确量取框，板端 A8 宿主只有初始化矩形，不能据此猜测用户是否画框。研究版不作为直接烧录或发包入口。协调者尚未锁定交接。
