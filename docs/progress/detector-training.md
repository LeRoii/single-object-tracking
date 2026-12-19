# Detector 训练任务进度

- 任务状态：`candidate_ready_promotion_held`
- 最近核对：`2026-10-22T21:34:11+08:00`
- 核对分支/工作树：`codex/detector-progress-sync` / `/home/u20/single-object-tracking/.worktrees/detector-progress-sync`
- 核对基线：`main@29b083e4e6ced2fd46eb7f9ecf821287b4cc401a`
- 责任边界：VisDrone9 数据转换/审计、YOLOv8n 训练、PT/ONNX 一致性、RKNN 转换和候选模型 provenance。

## 2026-12-19T10:55:17+08:00 · 取消点选初始化采用检测框的 IoU 下限

- `codex/init-click-no-iou`，工作树 `/home/u20/.codex/worktrees/init-click-no-iou/single-object-tracking`，基线 `main@8e327c6589aa7b7423c34e70d2097539ff36f814`。结果提交用 `git log -1 --format=%H -S '取消点选初始化采用检测框的 IoU 下限' -- docs/progress/detector-training.md` 定位。
- `select_initial_tracker_seed` 不再用初始 ROI 与检测框的 IoU<0.20 拒绝换框。已确立类别、同帧同时间、整目标模式、置信度、点击落在框内且只有一个有效实例等条件保留。该函数也用于启用实例引导时的初始化。类别评分中的 IoU 项、后续复核和重捕条件、NanoTrack 观测确认、A8 初始化回执与模型配置不变。
- 主机产物在 `A=/home/u20/single-object-tracking/artifacts/init-click-no-iou-20261219`。`R=/home/u20/single-object-tracking`，`NT=rk3566/nanotrack_v3`。所有视频、模型、临时测试入口、二进制和日志均在 Git 外。

### 验证

```bash
SDK=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119
RK=$R/artifacts/board-validation/ten-car-main-debug-integration-20261122
B=$A/host
cmake -S "$NT" -B "$B" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DBUILD_A8_ADAPTER_TESTS=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_CXX_FLAGS="" -DA8_SDK_INCLUDE_DIR="$SDK" -DRKNN_INCLUDE_DIR="$RK"
cmake --build "$B" -j3
ctest --test-dir "$B" --output-on-failure -j1
PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests
```

- `a8_adapter` 与 `long_term_runtime` 新断言在原实现均失败，移除下限后均通过。涵盖 128×128 点选内的 32×64 框、远大于点选框的检测、手选时多个实例重叠和后续观测验证。x86 Debug CTest 33/33，Python 92/92。额外尝试 `-Werror=switch` 时，原 `adapters/a8/native-lib_impl.cpp:145` 的日志映射漏掉 `kPairedTrackletReanchor`，本次未改该文件。
- `A/host/test_long_term_runtime`、`A/host/test_a8_adapter` 的 SHA-256 分别为 `b6a7e73a8445bc4549668e741121395e0c6c6e3456ed29466c97b482411f2c37`、`f48035d714ad5f12cf32a24f959d7b655dbe7d23efce4aba58ddcf99d24a743c`。
- 主机回放工具取自 `7f98e995f584e95a34dad631b0c3cc7d1c905b33` 的 `tools/road3_host`，仅在工件目录内适配 main 的九类接口。使用 `98ea1a54a38c73eb936cfae49d38268f4daf9395` 的 x86 ONNX 桥。改动前 `bash "$A/host-driver.sh"`，改动后 `cmake --build "$A/onnx" --target road3_host_replay -j3`，分别保留 `A/{before,after}/road3_host_replay`。SHA-256 依次为 `2ff0f8d0c97da7801916c0627187873b0903556d718b792ce5814df9ddd99710`、`1b0d61b19bd32de81eb926ef4558fac2efbc630b49aae6f5c452de52d8bb88e0`。两份 `onnx_rknn_bridge.py` 均为 `12180fa3940e1de6efbb4f5d697754f9f446e31d3130327584055c6d73fe7f13`。
- 用 `e2d1ce254b3dc24c4d6dbac3454fd5656339cf64` 的 `road3.replay` 和 `road3.disjoint` 计分。`bash "$A/replay.sh" "$run" "$size"` 取 `run=before/after`、`size=128/measured` 四组，再分别追加 `--check-only` 复算。`python3 -B "$A/compare.py"` 和 `python3 -B "$A/assess-init.py"` 核对工件和逐帧字段。`host-driver.sh`、`replay.sh` 哈希为 `b445250716221f48d3ed0837a746396db74ccee3f5e5b808ef90b5461d16f1cc`、`3c2706b5d9312b4171e4c5f175ee6d4994e4d9272ee3d280be61fcb2e244fd25`。复现需另取空输出目录。

### 回放输入和结果

ONNX Runtime CPU 1.19.2，`R/data/occ_video_1/1.mp4`（`eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`），核对了十车标签清单。使用 `full_object_estimates_v1`，仅对完全可见且有实测框的帧算 IoU。关闭相机运动估计，固定延迟 1 帧交付。以下路径相对 `R/artifacts/`。

| 输入 | SHA-256 |
|---|---|
| `pod-main-5e24d55-20261215/payload/config/controller.conf` | `838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38` |
| `yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx` | `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8` |
| `detector-road3-rk3588-20261218/staged/legacy/visdrone9.txt` | `41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992` |
| `rk3588-debug-deploy/nanotrack/template_backbone.onnx` | `3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0` |
| `rk3588-debug-deploy/nanotrack/search_backbone.onnx` | `2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f` |
| `rk3588-debug-deploy/nanotrack/head.onnx` | `72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1` |

报告保存在 `A/<run>/click-<size>/report.json`，每车命令、输入、输出哈希及失败检查均在其中，零交集另见 `A/<run>/identity-<size>.json`。

| 输入 | 改前报告 SHA-256 | 改后报告 SHA-256 |
|---|---|---|
| 128 | `fe127f949fe262f5598ff8b7403d9eda8923398b894f6ccd769161a2a566449f` | `829b53c7e29ab4a8fda4c6323c0f43ba9b4d87af99c0a8c910895ce89fc86138` |
| measured | `d025e6fbc016d391d7f65b322b8ec754f3599127aeab29019f983e591069b8a4` | `23887010609c181808158562c899cd8a7c21d8d8521253d4a84b6b9ca783c2dc` |

- 按首帧实测中心取整放置 128×128 方框，检测框采用 0/10→7/10，2,491 个可评分帧平均跟踪 IoU 0.0824→0.6287。首帧日志的 `tracking_bbox` 仍写用户输入，实际换框以 `HOST_INIT` 为准。完全可见时采纳且无交集的观测由 539 降至 193，剩余全部属于首帧 `UNKNOWN/NO_MATCH` 的 `car_003/004/009`。
- 用首帧实测目标框起跟，两版均为 7/10 换框、平均 IoU 0.8302，十车 2,710 帧的跟踪框、状态、控制框、有效位、观测接受、重捕和模板动作一致。改后 128 组换框的七条轨迹，首帧之后 1,890 帧的这些字段也与实测初框组一致。
- 128 组连续控制检查失败从 1 条轨迹 9 帧变为 4 条轨迹 8 帧。原 `car_008` 第 241–249 帧恢复，改后 `car_001/002/005` 第 178/216/171 帧、`car_007` 第 218–222 帧为 `SUSPECTED` 且 `control_valid=0`。`car_007` 另在完全遮挡的 217 帧接受观测，预测连续性检查也失败。帧号从 0 开始。四组均未通过完整十车验收。

### Handoff

用户指定仅合入本次初始化改动。保持公共契约、检测权重、控制规则和训练候选分支独立。后续三类模型评测需同步其单独的点选模拟规则并重算，不能沿用旧门槛的结果。板端恢复后由板端对话原生 Debug 复查上述轨迹。此次无板端、交叉编译或人工吊舱验收结论。

## 2026-10-22 协调基线同步核对

- 主工作树 `/home/u20/single-object-tracking` 在同步检查时已经位于
  `main@29b083e4e6ced2fd46eb7f9ecf821287b4cc401a`，工作区干净；目标 commit
  与 HEAD 相同，因此未执行 merge、reset、restore 或文件覆盖。
- 本次进度更新从该 commit 创建独立分支和工作树，不消费其他工作树的
  未提交文件。
- 在本地现存候选工件上实际执行 `sha256sum` 和 `stat`，结果如下；这些
  大文件继续保持在 Git 之外：

| 层级 | 实际路径 | 字节数 | SHA-256 |
| --- | --- | ---: | --- |
| PT checkpoint | `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-best.pt` | 6235363 | `6744672ac5e35debba2a647ad570e9fe84a1cabd1c45c9840080d0a4127fe36d` |
| RKOPT ONNX | `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx` | 12072229 | `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8` |
| RK3566 FP16 RKNN | `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rk3566-fp16.rknn` | 7797510 | `3698bc9bea1f43a4bac2826a09e03be0439fddfbc5c5604d8ed0f92b36881df0` |
| Candidate manifest | `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/detector-manifest.json` | 3890 | `05e6d8c7c210b7f9d85b8fb712aa00b014f310e46e85f171ce1158afc90ba63e` |
| VisDrone9 labels | `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/visdrone9.txt` | 64 | `41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992` |

- 当前 tracked canonical 仍是 COCO：
  `rk3566/nanotrack_v3/models/detector-manifest.json` SHA-256
  `8adcb1026803d688a7b85c55977d533eac6c15070ac4260bedb09d1da49d6061`，
  `rk3566/nanotrack_v3/models/coco80.txt` SHA-256
  `bd17f1ee35d5f3c862a4894605855abbb9dda4b0621fdb0ac4c2c8c7bb7e730a`。
- 基线回归命令
  `/home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q rk3566/nanotrack_v3/tests`
  实际结果为 `76 passed in 2.77s`。
- 本次没有重新训练、重新导出 ONNX、重新转换 RKNN，也没有通过 SSH
  重跑开发板或真实吊舱测试；板端结论仍只引用已提交证据，并由
  `board-validation.md` 的所有者维护。

## 已观察证据

- 完整训练：100/100 epochs；冻结 `best.pt` SHA-256：
  `6744672ac5e35debba2a647ad570e9fe84a1cabd1c45c9840080d0a4127fe36d`。
- 独立验证：precision `0.45418`、recall `0.34786`、mAP50 `0.34907`、mAP50-95 `0.20716`。
- RKOPT ONNX SHA-256：
  `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`。
- RK3566 FP16 RKNN SHA-256：
  `3698bc9bea1f43a4bac2826a09e03be0439fddfbc5c5604d8ed0f92b36881df0`。
- 候选 manifest SHA-256：
  `05e6d8c7c210b7f9d85b8fb712aa00b014f310e46e85f171ce1158afc90ba63e`。
- labels SHA-256：
  `41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992`。
- 训练/导出/转换证据：
  `rk3566/nanotrack_v3/docs/visdrone9-detector-training.md`。

## 当前裁决

- VisDrone9 模型是成功完成训练、转换和真实板端功能验证的候选模型。
- 仓库 canonical `rk3566/nanotrack_v3/models/detector-manifest.json` 仍保留原 COCO detector；不得把候选表述为已正式切换。
- 板端 promotion hold 属于集成验收结论，详细状态由
  `board-validation.md` 管理。

## Blockers

- 相同输入和相同采样协议下的旧/新模型资源对比尚未闭环。
- 集成长稳测试中 VmHWM 持续增长，未通过 promotion gate。
- 现有人员样例没有 detector-confirmed reacquisition；固定阈值下 usable hypotheses 少于 COCO 基线。

## Next action

保持候选工件及 provenance 不变，等待板端任务完成内存路径隔离/修复后的同协议复测；如果重新训练或重新转换，必须生成新的工件身份，不能覆盖本次证据。

## Handoff

候选板端发布目录：
`/home/cat/Project/SOT/nanotrack_v3_longterm/releases/yolov8n-visdrone9-rk3566-fp16-v1`。
协调对话在 promotion gate 全部通过前不得把它写成 canonical detector。

本次核对没有产生新的模型身份、状态变化或公共契约字段，因而不请求
修改 `integration-contract.yaml`；协调对话只需集成本任务进度提交。

### 2026-11-08 统一非训练测试数据消费约束

- 时间：`2026-11-08T22:07:03+08:00`。
- 分支/工作树：`codex/detector-occ-video-contract` /
  `/home/u20/single-object-tracking/.worktrees/detector-occ-video-contract`。
- 生效基线：`main@9d0085f63e5e332db2142bfff71bfcef5f20b8c7`；本次仅记录
  下游消费约束，不改变 detector 的训练数据、训练流程、候选模型身份或 promotion 状态。
- 从该基线起，所有非训练用途的 detector/长时跟踪集成功能测试、回归测试和开发板
  证据必须使用 `/home/u20/single-object-tracking/data/occ_video_1`。复制到开发板或其他
  目标环境后，必须先按公共契约核对以下身份：`1.mp4`
  `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`，
  `annotation_metadata.json`
  `5641650435a1980694f982cf1fa6715ba959b1515938cee383c8db8ec4aeb076`，
  `occlusion_events.json`
  `a43f016c96b34c8a0ec6125dcb944ba4fa07a79d99a46ce696bbb29841ded256`，
  `annotation_status.csv`
  `e44fd23514d6871e72d628ad4843fc90bb4246f306322ee297c8a2aa75818036`，
  `labels.sha256`
  `9ec01854884126350f93e1af3a4aee002d38ce7c2d50c71c78de0f1a8dc0a648`；并验证
  manifest 中 271 个标签文件。
- `sot-v1.mp4` 和 `girl_dance.mp4` 不得再形成新的非训练证据；已有历史证据保留原有
  输入身份和边界。`occ_video_1` 的 169--181 帧估计框不得作为普通 IoU ground truth。
- 已在主机端核对上述五个契约哈希、`checksums.sha256`、271 个标签哈希和视频属性
  `1920x1080 @ 30/1 fps, 271 frames`。本次未复制数据到开发板，也未运行 detector、
  长时跟踪或板端测试，因而不形成新的功能、性能或板端证据。
- 公共契约已经包含该约束，无需协调对话修改 `integration-contract.yaml`；协调对话只需
  集成本任务提交，并要求相关消费任务按契约记录输入哈希。

## 后续更新模板

```text
时间：<ISO 8601 + timezone>
分支/工作树：<branch> / <absolute path>
基线/结果提交：<base commit> / <result commit>
数据/训练身份：<audit/config/checkpoint SHA-256>
导出/转换身份：<ONNX/RKNN/manifest/labels SHA-256>
验证：<command -> observed result>
边界/阻塞：<facts>
下一步：<one concrete action>
Handoff：<requested contract change or none>
```
