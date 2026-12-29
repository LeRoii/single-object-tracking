# Detector 训练任务进度

## 2026-12-24T02:20:26+08:00 · Road3-RC1 主机基准冻结交接

`codex/road3-rc1`，`/home/u20/single-object-tracking/.worktrees/road3-rc1`，父提交 `428bcf7ee311ccf212b524c80cbeb3b2ff296b36`，研究对照 `39116ca93340f09438753d5fb0f4a2a911ae0fb0`。本提交只补离线统计和记录。源码身份取 `git rev-parse 'Road3-RC1^{commit}'`，在独立解包复核后记录于 `/home/u20/single-object-tracking/artifacts/road3-rc1/release/HANDOFF.md` 及三份归档的 `SOURCE`，不回写或移动已冻结标签。完整配置、入口、相对 V9.7 的所有行为差异和操作边界见 [README](../../rk3566/nanotrack_v3/deploy/road3-rc1/README.md)。

- `R=/home/u20/single-object-tracking`，`RS=$R/artifacts/road3-rc1/study`，`DD=$R/.worktrees/road3-rc1/rk3566/nanotrack_v3/deploy/road3-rc1`。核对 [98 项文件清单](../../rk3566/nanotrack_v3/deploy/road3-rc1/evidence.sha256)（`e6b1d235ada67bbc89ffa2629614eed826b8795ee01b6e724bf8d36c746dfcaf`）。`$RS/stage/config/inputs.sha256` 为 `c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636`，固定 NanoTrack 三图、原版三类 YOLOv8n 640 RK3588 INT8、两个清单、标签和配置。`$RS/async/seq1/effective.json` 为 `e1b456c3f862a52161a3ca0cb5fa69de07588ba83db7f8eac298f69006c763d8`。`$RS/host/road3_rc1_offline` 为 `331c4e8804f78738be9f92cc2b0a6346f098c748e6e0e2bb2101153fae96a61e`。`adapters/a8/native-lib_impl.cpp` 为 `51e8f2588f02c6cf200ac7b5ac0dfa8212ac2a1ab8f81ee1d5abd66aec6fd878`。
- [命令与构建边界](../../rk3566/nanotrack_v3/deploy/road3-rc1/BUILD.md)及[逐例结果](../../rk3566/nanotrack_v3/deploy/road3-rc1/VALIDATION.md)。`verify_replay.py` 29 组共 24,712 次 DO，`verify_clips.py` 214 组共 38,088 次 DO，重新推理后适配器输出与 V9.7 一致。4K 有 10 组刷新间隔和 8 组暂停统计差异。V9.6 / V9.7 既有 1,680 次初框与时序扰动核对完毕。主机 CTest 35/35，在本工作树 `ROAD3_BROWSER_TEST=1` 的 pytest 467/467，`$RS/pytest-rc1.log` 为 `a6a0f1ce3385318f1f180f37fc69f2117097ce5d5220540275441c10440b6089`。
- `offline.py --onnx` 实跑 24 例两轮，每轮 17,719 帧，已排除各 24 次 INIT。`"$P" -B "$DD/summarize.py" --study "$RS" --data "$R/data" --vehicle "$A/vehicle-v1" --out "$RS/baseline-checked.json"` 与 `baseline.json`、`baseline-repeat.json` 同为 `4ffe07cbd42017f650a59f84305425c8a2a212c0320b093373b3dca0eaee45a0`。`(cd "$RS"; sha256sum --quiet -c records.sha256 fixed/results.sha256 models-provenance.sha256 runtime.sha256)` 通过。`records.sha256` 为 `9e78c144f16216593f7e0d89eff2fcea67b3de630673b8aa595db7f88b2b5a1f`，共 1,559 项。
- 真实异步存在风险。两轮分别有 17/6 帧可用却内部未授权，881/914 帧不可用仍有内部运动控制。`seq2` 长时间丢失，`car_003/004` 未重捕，`car_007` 显示失配，`car_010` 全遮挡误接受 3 帧，`11line` 出画仍有内部预测。外层 DO P95 33.564 / 24.036 ms，最大 1,621.384 / 2,482.594 ms。主机 CPU ONNX 不代表板端 RKNN 或串口实控。没有新规则、第二阶段审查或消融实验。

### Handoff

请协调者先登记标签和包身份作为待验证候选。使用 `release/packages` 的 `inputs` + `board` 做独立 RK3588 原生 Debug、交互调试及 24 例真实 RKNN 离线验证。仅在板端出具完整证据且协调者明确锁定后，生产任务取同版 `inputs` + `sdk` 交叉编译并静态核查，实际吊舱操作及验收均由人负责。[实测清单](../../rk3566/nanotrack_v3/deploy/road3-rc1/CHECKLIST.md)。公共契约 SHA-256 `df76f965a63143b73b4fb65168eccb01fc2cc876ba5dddb39d33691cd7a7c095` 未授权本版。原生板端、生产程序、实机依赖和人工实测均待完成。没有改其他进度文件、合并、发布远端或启动实机。

## 2026-12-24T01:53:46+08:00 · 原生调试窗口兼容性与人工检查表

`codex/road3-rc1`，`/home/u20/single-object-tracking/.worktrees/road3-rc1`，父提交 `db26121d4fa66e80c7efcb1717ea34e940f62776`。`RS=/home/u20/single-object-tracking/artifacts/road3-rc1/study`。本次仅修复妨碍交互调试的窗口判断，更新导出检查和 `rk3566/nanotrack_v3/deploy/road3-rc1/{README,BUILD,CHECKLIST}.md`。不改变生产程序的行为或算法参数。

- 主机 OpenCV 4.5.5 GTK 独立虚拟显示，`gui/trial1` 未取得显示连接，`gui/trial2/out.log`（`1dd2e9c0b85f84acda4e018a391fd19e889287a37dae1cb6a13581b2b55b2ce3`）按 R 即误报 window_closed。`cd "$RS/gui"`，`xvfb-run -a -e /dev/stderr -s '-screen 0 1440x900x24 -nolisten tcp' ./probe`，`probe.log` 为 `b09afc3503fd5643a12d5d3d3e70e2ccdcfe294249be0cbf3694166ee69dd6d9`。活动 1280×720 时可见性为 NaN，关闭后 -1 且取矩形异常。OpenCV 4 及以上只在两个不确定值下核对窗口图像区域，零值和异常仍退出。
- `cmake --build "$RS/host" --parallel 1 --target road3_host_cli`，主机 CLI 从 `7739c82d1d09f3a71b5b9f3f5f24004bb818566ed3e8b690bba908c99ae9dfbc` 更新至 `d29edf58c3cfa04e7162ae824f128f22e5a0ef8ec7a1ec83c59a52fdb77b21d6`。`xvfb-run -a -e /dev/stderr -s '-screen 0 1440x900x24 -nolisten tcp' bash "$RS/gui/check.sh" trial3`，`gui/trial3/command` 为原命令，`files.sha256` 为 `4f483657ea5d4eac3f6208e36b004a2c4c3cb275e514c942da173b904cf00dbf`，`sha256sum --quiet -c files.sha256` 通过。取消、拖框、单步、重选、播放/暂停、主动退出共 28 帧，两次初始目标均为车辆。测试辅助文件仅存主机。CLI 元数据的 rect0_bbox 字段不可当作 A8 有条件平滑的实际输出。
- `git diff --exit-code 39116ca93340f09438753d5fb0f4a2a911ae0fb0 -- src include config ':(exclude)src/main.cpp'` 在 NanoTrack 目录为空。导出器现单独锁死 `src/main.cpp` 的 SHA-256 `59b632f06b31f5b1972827d4b33d4053deee4d3068597b3306a1c6616bfb4a1a`。此文件在板端源码清单，未出现在 SDK 的 74 个生产源/头中。`road3_host_replay` 和 `road3_rc1_offline` 仍为 `85b5e634fa38375645088a286faa0b36d2aa36e3a41619a2c61725262fd23034`、`331c4e8804f78738be9f92cc2b0a6346f098c748e6e0e2bb2101153fae96a61e`。主机脚本块过语法检查。

### Handoff

该兼容性修复须用板端真实 HighGUI 后端复核。手动清单列明失控、遮挡、出画、误锁与日志边界。下一步结束异步复核、最终解包重建和冻结，不能以主机 UI 测试替代板端。

## 2026-12-24T01:35:16+08:00 · RC1 配置核对、模型来源与编译交接

`codex/road3-rc1`，`/home/u20/single-object-tracking/.worktrees/road3-rc1`，父提交 `bed71a65d194066b6349f837abe490dcdf6e1057`。`R=/home/u20/single-object-tracking`，`RS=$R/artifacts/road3-rc1/study`，`DD=rk3566/nanotrack_v3/deploy/road3-rc1`。仅更新文档。结果提交由 `git log --format=%H --diff-filter=A -- "$DD/SETTINGS.md"` 获取。

- `git diff --exit-code 39116ca93340f09438753d5fb0f4a2a911ae0fb0 -- src include config` 在 `rk3566/nanotrack_v3` 为空。`$DD/README.md` 记录相对 V9.7 的部署、输入、安全、计时和接口差异。`$DD/SETTINGS.md` 经脚本逐项对比 `config/controller.conf` 与 `$RS/async/preflight/effective.json`（`e1b456c3f862a52161a3ca0cb5fa69de07588ba83db7f8eac298f69006c763d8`）。195 个显式值，6 个结构体初值，67 个 true，7 个 false。A8 点框来源不可判别，`measured_roi=false`，与 4K 实测框模式不同。保留原有阶段返回值、外部限幅和相机关闭约定。
- 核对原始权重、ONNX、RKNN、标签、转换与 1,000 张校准图，`$RS/models-provenance.sha256` 共 1,017 项，`3b2370f63f4ff67fc0f145e306a31db172f3d9950a261557438d787e4db7300f`，可用 `sha256sum --quiet -c "$RS/models-provenance.sha256"` 复验。原 YOLOv8n 640 INT8 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`，与转换时相比配套 manifest 仅 thresholds 修改，运行只用 `82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254`。九项摘要及来源见 `$DD/config/inputs.sha256` 与 README。
- `$DD/BUILD.md` 七组 Bash 命令过 `bash -n`。父提交 `python3 -B "$DD/export.py" "$RS/stage" "$RS/round2" --commit bed71a65d194066b6349f837abe490dcdf6e1057`，`round2/ARCHIVES.sha256` 为 `6e21568a4b4915c40cc62af6cd51752cf4e0f6dda07a6b3066356d5babc3f104`，按指南两种组合分别解包、逐文件复核，`guide-check.TAezLrTL` 用前轮 x86 拒绝推理桩 `road3_rc1_offline`（`e6b0e2652aa2b8dc275dcc51f4f5ebed04a5abac262f1d00f61a27438bf680bf`）执行 `offline.py --case preflight`，与主机读回逐字节相同。`guide-check.eJjYkBV6` 只校验 SDK 与输入。旧导出均为过程件。

### Handoff

待既有扰动组与扩展回放结束，做单独异步复测，形成最终摘要和不可移动的源码交接点。原生 Debug、实际 SDK 链接、设备运行库、私有挂载、真实视频和控制均未验证。公共契约和其他任务文件未改。

## 2026-12-24T01:12:05+08:00 · RC1 解包编译、加载标记和异步输出检查

`codex/road3-rc1`，`/home/u20/single-object-tracking/.worktrees/road3-rc1`，父提交 `d2abd8a4404c3ee699a97de564d899e74c90c110`。`R=/home/u20/single-object-tracking`，`RS=$R/artifacts/road3-rc1/study`，`DD=rk3566/nanotrack_v3/deploy/road3-rc1`。本次更新校验、打包预检和主机测试，算法与 A8 C++ 入口未改。

- 从父提交 `python3 -B "$DD/export.py" "$RS/stage" "$RS/round1" --commit d2abd8a4404c3ee699a97de564d899e74c90c110`，解包分别验 SHA。`round1/ARCHIVES.sha256` 为 `ae014cc1cd9fec4a8dda6e01812c4e5b8e3aa9e58cda79a8df5110e2bc200c10`。本机强制禁止推理的静态桩配 SDK 头编译解包的 board，Debug、ENABLE_RKNN_RUNTIME、BUILD_TESTING、BUILD_A8_ADAPTER_TESTS，`cmake --build "$RS/round1/host-dry/debug" --parallel 1 --target all road3_rc1_offline road3_rc1_invalid_init`。`ctest --test-dir "$RS/round1/host-dry/debug" --output-on-failure` 为 36/36，4 类入口错误拒绝。`round1/host-dry/debug/` 中 `nanotrack_v3`、`road3_rc1_offline`、`road3_rc1_invalid_init` 依次 `195aec6bb66422ec2fe888919feef0c23720a5453e33061a065cbd6a3181b6f3`、`e6b0e2652aa2b8dc275dcc51f4f5ebed04a5abac262f1d00f61a27438bf680bf`、`9b50800529f1711defa246c5b3f77089d2c1dde0becc971fa21bc800af08a6c1`。预检读回 `effective.json` 为 `e1b456c3f862a52161a3ca0cb5fa69de07588ba83db7f8eac298f69006c763d8`。试包仅作证据，交接应使用最终标签导出物。
- `python3 -B tests/road3_rc1_init.py --sdk "$C/sdk/ai_alg/include" --lib "$RS/sdk-link/build/libAI.a" --opencv /usr/local/include/opencv4 --stage "$RS/stage" --output "$RS/init-fixture1"`，`C=$R/artifacts/detector-road3-rk3588-20261218/road3-v84c`。x86 `fixture` 为 `b6601f18db565d1e9c09030397a774c49febb54615abfa71c6ea7e6fe80c17c7`。仅在临时副本映射安装目录和相关摘要，模拟张量元数据，连续两次初始化就绪行与脚本吻合，错误 416 输入被拒绝。`python3 -B tests/road3_rc1_packaging.py --export "$RS/packing-test" …` 以临时文件和替代依赖测试打包。sh、BusyBox 各 1 正 5 反通过，补查同名库解析路径。无安装、真实挂载、应用启动或 NPU 证据。
- `summarize.py --only fixed`、`--only async` 从原文件重核，`$RS/fixed-check.json`、`$RS/async-check3.json` 分别 `3ccc349585c71b86fd587321904e208eeeba343b1c407418a9232ecd9d809092`、`7e6e5b398e04b9d86a97b990bdbb83303eaa4c0adab93038a9d3193800af836f`。24 例实际加载 ONNX CPU，加入四模型路径和 API、驱动核验后重算摘要不变。仅用 V8.4 旧日志改前缀测解析器，排除 5 类错配。17,695 次非 INIT 的 rect 来源、几何、阶段核对通过。17 次接口可用但内部控制无效，881 次反向不一致。十车完全遮挡仍有 3 帧观测。4K 草稿中 11line 出画有 33 帧内部预测控制且接口不可用。

### Handoff

4K 固定延迟全量主机推理复验和早已启动的 V9.6/V9.7 扰动对照尚未结束。重跑独占本任务主机工作负载的 24 例后冻结。协调者需另行登记和锁定，开发板原生、生产编译与人工实测均未完成。

## 2026-12-24T00:26:02+08:00 · 固定延迟回归、A8 链接与隔离交付

`codex/road3-rc1`，`/home/u20/single-object-tracking/.worktrees/road3-rc1`。已提交上一里程碑 `2724596050b990eed245647a7bf7d9691ace5740`，本条及链接清单、隔离启动和打包工具以此为父提交。`RS=/home/u20/single-object-tracking/artifacts/road3-rc1/study`。本地 `main`、V9.7、开发板及交叉编译分支未变。

- `deploy/road3-rc1/verify_replay.py` 分别按 `s1-d1/s1-d2/s1-dalternate/s2-d1…s7-d1`、`car_001-d1…car_010-d2` 对照已锁定 V9.7。`$RS/fixed/results.sha256` 为 `653c6f29c92fa4ce3659db550d46d05a49650c3abf9e0a4fbd2feb91af4ab33f`，每组 `command.json` 为准确命令和 SHA。29 组 24,741 帧，忽略七项实测耗时后逐列相同，24,712 个非 INIT 回调的输出重放和 HOST 记录相同。21,467 次接口可用，另有 1,040 次内部控制有效但接口不可用。seq1 晚一帧时原始 432–440 均不可用。保留初始化模式和时序差异。
- 补列 `opencv_video`（缺少时实际链接报 `calcOpticalFlowPyrLK`）和 `dl`。主机导出 `audit.py --export-ai`，`cmake -DPLATFORM_TYPE=A8 …` 后用 `tests/road3_rc1_link.cpp` 对 `libAI.a` 执行 `--whole-archive --no-undefined`，四入口通过，7 个 RKNN 调用替身均未触发。板端头 `$RS/host-link/{build/libAI.a,test_link}` 分别为 `de554e8f8a359fc2e163bab722dfb537beae4e7db5b1acba001a14c1a72010e5`、`a78c9f9a82c7314aa6fba89d042a9be9d43baeb16afef3fce3e7748681250ede`，A8 SDK 头 `$RS/sdk-link/{build/libAI.a,test_link}` 分别为 `92781e3026752140cdee6c908a0590a8dee97a941713e05bcdd32d91ac7a118d`、`acff476ae40d5e289d1bb58334c4f3df0748e4193c7d04681f3710db3687c025`。
- `cc -std=c11 -Wall -Wextra -Werror -O2 deploy/road3-rc1/runtime/with-video-config.c -o "$RS/launcher/check-wrapper"`，x86 `0eb0bcec13911702c011c34f6137789af6650519fa35af8480c5fe38b019bf5a`。`sh -n`、`busybox sh -n`、异常目录及非目标架构拒绝通过。打包器拒绝 x86 和带旧 RPATH 的历史程序。没有实际挂载、设备访问、生产编译、业务启动或吊舱验收。宿主媒体更新、系统配置及旧类名路径需要独立核查。

### Handoff

下一步导出干净快照、解包复建、汇总异步实测和既有实验边界，最后打标签。当前仅为候选，协调者仍需在原生 Debug 验证后锁定交付身份。

## 2026-12-23T23:53:32+08:00 · Road3-RC1 适配及主机预检

`codex/road3-rc1`，`/home/u20/single-object-tracking/.worktrees/road3-rc1`，父提交 V9.7 `39116ca93340f09438753d5fb0f4a2a911ae0fb0`。源码与本条同提交。未修改 `src/`、`include/`、`config/` 或研究工作树。V9.6 对比 V9.7 已见下节，选择后者，保留遮挡、出画、时序等风险。`main` 本地为 `4f4e8a2ad0117f76af3754337c8dd0f3ad51a8d4`，未合并，远程 SSH 超时。

- 以下相对路径以 `rk3566/nanotrack_v3` 为根，`DD=deploy/road3-rc1`，`RS=/home/u20/single-object-tracking/artifacts/road3-rc1/study`。`$RS/stage` 逐项对照 [输入校验表](../../rk3566/nanotrack_v3/deploy/road3-rc1/config/inputs.sha256)（表 `c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636`），NanoTrack 非量化、原版三类 YOLOv8n 640 RK3588 INT8，控制器与 V9.7 逐字节相同。生产入口只认隔离目录，拒绝错误配置、继承开关、坏帧输出与失败替换后的陈旧任务。关闭相机补偿和算法限幅，保持宿主独立限幅及阶段返回值。实际 A8 点选、异步时序与固定延迟基准有差异。
- `ctest --test-dir "$RS/debug" --output-on-failure` 主机 Debug 35/35，`debug/test_a8_adapter` 为 `38bcce03fd798d813f7a66b5112671372d20d9c52f59259ff5a82d6aae9356d4`。`cmake --build "$RS/host" --parallel 2 --target road3_rc1_offline road3_host_replay road3_host_cli road3_rc1_invalid_init` 后运行 `"$RS/host/road3_rc1_invalid_init"`（`c2f69f45d962cffd476507aa8a3374a527ac486b8649dfa253ad5e17b51f109d`），4 类生产入口错误路径通过。`python3 "$DD/audit.py" --stage "$RS/stage" --binary "$RS/host/road3_rc1_offline"` 验 195 显式 + 6 继承字段和 23 项错误输入。`$RS/source-audit/build/libAI.a` 为 `cf48f00a52cb7aa46b5b68248798defb0ada666b196aa394553b7fd43d1292ef`，24 个编译单元，仅主机静态库。
- `host/road3_rc1_offline` 为 `331c4e8804f78738be9f92cc2b0a6346f098c748e6e0e2bb2101153fae96a61e`，`offline.py --onnx` 24 例 17,719 帧在 `$RS/async`，17 帧接口可用但内部控制无效。`verify_replay.py --case archive` 以 228 份原有 4K 输出逐帧比较两个 SDK 适配器，40,516 次非初始化输出相同，含重复前缀，`$RS/fixed/archive.json` 为 `ff391fccf92f1ee79cece10512e045bb94a9a571f8898f0f43766c6886d94ad4`。不证明重新推理或伺服一致。

### Handoff

`host/road3_host_replay` 为 `85b5e634fa38375645088a286faa0b36d2aa36e3a41619a2c61725262fd23034`，29 组重跑中。待完成冻结和原生 Debug 交接。现有公共契约没有授权生产，板端、A8 交叉编译和人工实测均未完成。本对话不承担第二阶段。

## 2026-12-23T22:48:36+08:00 · Road3 V9.7 研究快照

`codex/detector-road3-rk3588`，`/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，父提交 `0eeb1eac2898265d78195fbe45a306b12fa7fd63`。用户要求立即停止新增算法规则，原有 15 项改动单独保存，与本记录同提交。[核对命令及证据边界](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v97.md)，[148 项工件 SHA-256 与路径](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v97.sha256)。

- `N=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-complex-passing/bench`，`source "$N/snapshot-env.sh"`，`bash "$N/snapshot.sh"` 核对通过，清单 `94acf4c017b22ed2a63507ec3709dc85d2512e9d3c9cfcc8b96fcd27a7f3ccb8`，`verified97/v97.conf` 为 `64cc7fbaaa51924f3b6903c3faa34a839bf646183d3b4e97513b7ce6a47f06d9`。主机 CTest 35/35、A8 另重复 5 次、pytest 467/467、ASan/UBSan 5/5。
- `"$P" "$N/regress.py"` 核对 29 组回归。V9.6 → V9.7，seq1–7 确认数无下降，seq3 未确认但接口可用 4 → 0。十车两档排除耗时无差异，评估器通过 7/10、8/10。两组已知初框与检测延迟组合的出画控制许可均归零。部分遮挡仍可漏跟。seq8–12 完整对照仍在进行，开发标注未经用户签核。

### Handoff

暂停研究迭代，独立分支处理 RC1 选版、配置路径和 A8 兼容性，保留本分支。仅 x86_64 ONNX 证据，未授权生产或改动公共契约。RK3588 原生 Debug 由开发板任务验证，协调者锁定后才允许交叉编译，真实吊舱由人操作。

## 2026-12-23T19:52:35+08:00 · Road3 V9.6　长车、超车和出画

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，父提交 `70803622188cf3fd115b2fdad26026b1db113e58`，本条与源码同提交。[验证、复现与失败边界](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v96.md)和[307 项输入、输出、模型、二进制及脚本的路径和 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v96.sha256)。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-lanes/bench`。`verified96/SOURCES` 为 `129a0da0564f356605fcc5b7217d10c591f5fc0d1ee9509d30f96600eb9bc823`，`verified96/v96.conf` 为 `28c90f9fda066fba057b350cde7f2a84b514a4cc8f3b5f06aba132a670717c2e`。`bash "$N/reproduce.sh" --core`、`bash "$N/seg_check.sh"` 分五批检查及 `bash "$N/reproduce.sh" --evidence` 通过，归档 12443 条。主机 CTest 35/35、A8 另重复 5 次、pytest 467/467。
- `$R/data/seq8_12_occlusion_challenge_v1` 新增 7 个目标。`$R/artifacts/road3-complex-20261222` 内有 `results107.html`、`score107.tar.gz`、`review-107.html`。累计 107 个目标、19151 个目标帧，补读版 5519 个直接读点。`$R/data/seq8_12_occlusion_adjacent_v1.tar.gz` 单独复核 98 帧与 153 个邻车框。解包和复算通过。所有标注仍需人工核对。
- V9.5 → V9.6 同输入标准回放 456 次、扰动 743 对、异步入口 48 次、时序诊断 14 次。两档可见达标 5216 → 5293、5242 → 5297，分母 5319。补读版共有部分观测中心均值 16.06 → 11.67、15.36 → 11.38 px。81 个完全遮挡帧确认与 A8 均 0，预测控制 8 帧。7 个事件均连续三帧达标。1103 个出画帧确认 15 → 0、29 → 0，控制许可 52 → 0、66 → 0。`seq1–7` 与 `occ_video_1` 共 29 组，确认数量未变，控制与接口有变化。

### Handoff

暂不申请公共契约、默认参数或生产交接变更。4 帧延迟加初框扰动暴露 `11line`、`11utility` 出画预测控制 33、12 帧。`seq3` 界面第 2257–2260 帧未确认但 A8 仍可用。继续核对这三处和 `8shuttle`、`9convoy` 等邻车误跟。五个新开关默认关闭。仅主机 ONNX，待协调后开展 RK3588 原生 Debug，生产交叉编译等正式交接，真实吊舱由人部署与验收。

## 2026-12-23T14:02:29+08:00 · Road3 V9.5　进入遮挡、出画和恢复验证

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，父提交 `7be60e07241ebbddfd75711d52b15e6e28eda598`，本条与代码同提交。[同输入对照、复核与复现](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v95.md)和[输入、模型、配置、二进制与输出的 251 个路径及 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v95.sha256)。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-startup/bench`。`$N/verified95/SOURCES` 为 `dbdabdc83402edbbf61a149d4f119e521d67e99aea9694606e34c1d72e678ab8`，`v95.conf` 为 `7c8214569611f12dc42776b51de0cff25428a2854e5a20de4ce666e1b09b8efb`。`bash "$N/reproduce.sh" --check` 含 8207 条证据复核通过。主机 CTest 35/35，A8 另重复 5 次，pytest 466/466。
- `$R/data/seq8_12_occlusion_audit_v1` 追加 7 段 1115 帧，累计 100 段 17970 个目标帧。`$R/artifacts/road3-complex-20261222` 有 `results.html`、`score100.tar.gz`、`review-100.html`。`$R/data/seq8_12_full_events_v1.tar.gz` 单列 7 次完全遮挡前后共 354 帧，原图补点覆盖原插值，不重复计数。两组包解压复算通过，均为未签核开发参考。
- V9.4 → V9.5 共 428 次标准回放、407 对扰动、32 次异步入口和 14 次时序回放。两档完全可见达标 4893 → 4893、4877 → 4894，分母 4915。部分可见共有观测中心误差 13.57 → 13.03、13.44 → 12.37 px。完全遮挡确认和 A8 可用均为 0/81，预测控制 8 帧。连续三帧达标 7 → 7、6 → 7 次。出画确认 41 → 0、55 → 14 帧。`10west` 对向车误跟的初框与时序组合 24/42 → 0/42。29 组 seq1–7 及 `occ_video_1` 排除计时后相同。

### Handoff

暂不申请公共契约或生产配置变更。优先检查 `11steel` 出画后仍可用、`11line` 初框截断、`11load` 亮色车头误导和 `12twin` 异步未恢复。保留三个新增开关默认关闭。仅主机 ONNX。后续需协调锁定前的 RK3588 原生 Debug，生产交叉编译等待正式交接，真实吊舱部署与验收由人完成。

## 2026-12-23T09:08:40+08:00 · Road3 V9.4　遮挡前估速、异步延迟和留出时段

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，父提交 `e34f0b4455834832e722f81bab6ef144a1cefce4`，本条与代码同提交。[同输入评测与复现](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v94.md)和[主机输入、模型、二进制、输出路径及 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v94.sha256)。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-continuity/bench`。`$N/verified94/SOURCES` 为 `8e4ca50526f418f7a4bec8c1580a3618f0073f0df133418d32438a3e9c224b21`，`v94.conf` 为 `b2ae5cfc4a9e7572dd75e4d5278e19cb1d641468b233481115bbac98d79038b8`。主机 `ROAD3_SRC="$(git rev-parse --show-toplevel)" bash "$N/reproduce.sh" --check`、189 项主清单、CTest 35/35、A8 另重复 5 次、pytest 466/466 通过。
- `$R/data/seq8_12_occlusion_holdback_v1` 的 14 段 1764 帧与原 79 段无原片帧重合。共 93 段 16855 个目标帧。`$R/data/seq10_oncoming_v1` 记录 74 帧反向车，独立诊断。均有原图复核页，未人工确认。`$R/artifacts/road3-complex-20261222/continuity` 有五段对照与四段新时段视频，22 个视频已解码验证。
- V9.3 → V9.4 两版 400 次固定延迟回放，另 239 对初框或时序扰动，24 次异步视频入口、14 次定时回放。两档可见达标 4581 → 4742、4516 → 4727，分母 4755 帧。部分遮挡共有观测中心误差 14.74 → 13.89、14.01 → 13.75 像素。完全遮挡接受与 A8 可用各 0/81，内部预测控制仍各 8 帧。29 组 seq1–7 与 `occ_video_1` 回归排除计时后一致。

### Handoff

保留三项改动默认关闭，不请求协调者锁定或更改公共契约。优先处理 `10west` 换车，两版两档均有 61 帧落在对向车上，含出画后 41 帧 A8 可用。`12twin` 第二档少 53 帧观测。另查 `8sand` 驾驶室误捕、`11crane` 跨车道接受与 `10roof` 树冠漂移。主机 ONNX 无法代替 RK3588 板端原生 Debug，生产交叉编译等待协调锁定，真实吊舱部署与验收由人完成。

## 2026-12-23T04:16:19+08:00 · Road3 V9.3　近邻、长车及第六组遮挡候选标注

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，父提交 `2fcd6b139eda195e5d5b979aed021bddd227b4dc`，本条与代码同提交。[对照、复现与边界](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v93.md)和[模型、二进制、输入及结果路径和 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v93.sha256)。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-neighbors`，`X=$R/artifacts/road3-complex-20261222`。`$N/verified93/SOURCES` 为 `574c26b3bd369fb1dad4602d4a5f2afc8ce34d6776e17a86db2473023c9d6d2b`，`$N/timing93/verified93/SOURCES` 为 `b961f3992ac6e9486d503aa46053e5160dfd1bd7a9c5286b4c962526fadfd79c`。后者只改无车头推理时的计时并补测试，复跑受影响的 21 次，4137 行的跟踪及控制结果不变。`$N/verified93/evidence.sha256` 为 `e15894b8a425e6269ebd5af222b954da37e2e0860e5ddb5268aa15c56c9965ee`。主机 `ROAD3_SRC="$(git rev-parse --show-toplevel)" bash "$N/reproduce.sh" --check`、190 项主清单校验、CTest 35/35、A8 另重复 5 次、pytest 465/465 通过。最终主机视频入口八次完整运行。
- `$R/data/seq8_12_occlusion_validation_v1` 新增 8 段，合计 79 段、15091 个目标帧。`$R/data/seq10_12_auxiliary_v1` 单列 341 个邻车和驾驶室辅助帧。所有标注待人工确认。`$X/score93.tar.gz` 全新目录复算通过。`$X/neighbors` 有三段与五段的全景和对照。
- V9.2 → V9.3 的主机固定延迟对照 344 次，另做 114 对初框和延迟扰动。1、2 帧延迟下完全遮挡接受且主机 A8 可用各 2/81 → 0/81，运动预测控制仍各 8 帧。部分遮挡共有观测平均中心误差 16.99 → 12.97、15.75 → 11.85 像素，有效观测各减少 11 帧。`12sky` 第二档可见达标少 5 帧，`9sport` 部分遮挡少 9 帧。29 组 seq1–7 与 `occ_video_1` 回归排除计时后和 V9.2 一致。`car_001` 第一档恢复仍偏晚。

### Handoff

保留三个新开关默认关闭。不请求改公共契约或锁定发布。`12deck` 局部模板需要实测框，当前 A8 点选入口不具备。下一步针对小车、扩大区域的自卸车、公交和蓝篷车检查误拒与恢复，复测选框敏感性。主机 ONNX 结果不能代替 RK3588 原生 Debug 验证。协调者确定来源后才可进入后续交叉编译，吊舱实测及验收由人负责。

## 2026-12-23T01:01:22+08:00 · Road3 V9.2　窄选框、延迟重捕和第五组候选标注

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `e0ac070113cb4ad082b1b16345d7ea0783aede37`，本条与代码同提交。详见[实验记录](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v92.md)及[输入、模型、二进制和结果路径及 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v92.sha256)。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-reserve`。`$N/verified92/SOURCES` 为 `02af3eb34135b9c350c46752658a9e1b8d3e24416af34bbabaa895f9e05279c3`，`evidence.sha256` 为 `30fb0f1d1038d6e9022da5d83560113df1ab4f8a94854929f4fb5262ec1d1d9a`。`ROAD3_SRC="$(git rev-parse --show-toplevel)" bash "$N/reproduce.sh" --check` 及 146 项主清单验证通过。主机 CTest 35/35，A8 另重复 5 次，pytest 465/465。
- `$R/data/seq8_12_occlusion_reserve_v1` 新增 7 段，合计 71 段、13998 目标帧，均待人工复核。标准对照 312 次，去重延长段后 284 份。1、2 帧延迟下新增部分遮挡观测 5、3 帧，完全可见达标数不变，完全遮挡误接受两档仍各 2/81。另测 57 对选框及延迟扰动，固定 4 帧延迟时 `12twin` 和 `9rust` 内部重捕各 0/7 → 7/7，5、6 帧限制仍在。seq1–7 和 occ_video_1 的 29 组非计时字段与 V9.1 一致。`car_001` 第一档恢复仍晚。
- `$R/artifacts/road3-complex-20261222/score92.tar.gz` 在全新目录复算通过，`extended` 保存五段对照与全景，帧号从 1 开始。旧版 64 段便携包、离线复核笔记和视频总览亦已验明。

### Handoff

`road3_vehicle_return_probe` 保持默认关闭，不建议改公共契约。待解决新增段 `10plain` 换车、`12deck` 重捕后停在路牌及 `8black` 搜索不稳定。只完成主机 ONNX 试验，交叉编译前仍需 RK3588 原生 Debug、真实异步回放和人工复核，吊舱验收由人完成。

## 2026-12-22T21:41:19+08:00 · Road3 V9.1 画框初始化和长车遮挡

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `6916003c690cccc88183150d858dcba7d54f962b`，本条与代码同提交。详见[实验、标注、复算与局限](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v91.md)及[输入与工件清单](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v91.sha256)。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-click-support`。`$N/aligned91/SOURCES` 为 `ac1e726ffe3b176d1800d4bee83a693491432bce854609d2ec81976f449aa7c3`，`evidence.sha256` 为 `fb53ddaeddb18febc6271102b01be2086f95ab4e8a5cfebffdbcd49869b83e48`。`ROAD3_SRC="$(git rev-parse --show-toplevel)" bash "$N/reproduce.sh" --check` 通过，清单 124 项核对通过。主机 CTest 35/35，另测 A8 五次，pytest 464/464。
- 新增 `$R/data/seq8_12_occlusion_check_v1`，先于本组回放冻结。四组共 64 段 12981 个目标帧，均待人工复核。`$R/artifacts/road3-complex-20261222` 保存复核页和五段示例。标准框 284 次回放，延迟 1、2 帧部分遮挡观测净增 96、76，完全遮挡观测和 A8 可用均从 3/79 降至 0/79。`9rust`、`11cream` 的共同观测帧仍有误差退化。seq1–7 与 occ_video_1 共 29 组非耗时字段与 V9.0 一致，延迟 1 帧的 `car_001` 仍超出规定窗口。

### Handoff

保留 `road3_vehicle_rect_seed`、`road3_vehicle_long_body` 默认关闭，不建议变更公共契约。下一步验证检测延迟 4 帧时的重捕和窄框偏移导致的完全遮挡误接受，补充隔离时段。主机结果不能替代 RK3588 原生 Debug、异步实测及人工吊舱验收。

## 2026-12-22T18:59:24+08:00 · Road3 V9.0 长车遮挡前运动估计

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `05557a74a0e28189a42139ffcece8e2f66693ce4`。见 [改动、运行步骤和回归](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v90.md) 与 [89 项路径及 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v90.sha256)。提交以本条共同提交的 Git 记录为准。

- `R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-vehicle-motion`。`$N/final90/SOURCES` 为 `0168dc4f08d61c88ea27778f427c8ca67c771c7532e317531411ea3708b76161`，主机程序为 `8bc726b6ec3af7ffad5b74faae13bbac86a42443c60d15fa3fe9110394f9598b`。固定 1、2 帧延迟，沿用 NanoTrack 与 YOLOv8n 640 ONNX。`ROAD3_SRC="$(git rev-parse --show-toplevel)" bash "$N/reproduce.sh" --check` 实跑通过。Debug CTest 35/35，A8 适配器另 5 次，浏览器可用环境 pytest 463/463。
- 59 段 264 次主机配对回放。完全可见达标分别增加 17 帧，部分遮挡接受净增 93、94 帧。变化集中在 9flat、9cobalt 和 8bus。主集完全遮挡 76 帧和出画 961 帧均无观测且 A8 不可用，内部预测各仍有 3、4 帧。`seq1–7` 和 `occ_video_1` 共 29 组非耗时字段逐帧无变化，后者保留 `car_001` 延迟 1 帧重捕超窗。七例对比与轨迹在 `$R/artifacts/road3-complex-20261222/latest`。另冻结的五个时段发现初始化错车和长车收窄风险，单独保留，不计入上述 59 段。

### Handoff

保留默认关闭的 `road3_vehicle_extent_motion` 供后续实验，不建议切换公共契约。下一步核查长车搜索、偏心选框及 `11cream` 提前进入预测，补充新时段评分与复核入口。候选标注待人工复核，尚无该版本 RK3588 原生 Debug 或吊舱验收。

## 2026-12-22T17:13:41+08:00 · seq8–12 遮挡候选标注与可复用评分

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `fca460bd4016e76a6fc45bfba27b739e2384ffd7`，跟踪算法为 V8.9。参见 [计分规则、复算命令和结果](../../rk3566/nanotrack_v3/docs/road3-occlusion-scoring.md) 及 [99 项输入与输出哈希](../../rk3566/nanotrack_v3/docs/road3-occlusion-scoring.sha256)。提交号用 `git log -1 --diff-filter=A --format=%H -- rk3566/nanotrack_v3/docs/road3-occlusion-scoring.md` 取得。

- `R=/home/u20/single-object-tracking`，`E=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-unseen`，`X=$R/artifacts/road3-complex-20261222`。三套候选标注共 59 个片段、12192 个目标帧，去重 5991 个原片帧，0 个人工确认。新增 `$R/data/seq8_12_occlusion_extra_v1` 5 段和原 54 段没有共同帧。回放前已固定 715 帧参考、初始框和配置，`$E/pre.sha256` 的 SHA-256 为 `596b74f8edb2f15a897a43b47e25e42450d24c2146f7c395ef621af9b3eb39ec`。同源原片与开发选样限制保留。
- 主机 V8.6/V8.9 在新时段 20 次回放，完全可见 92 帧均达标。延迟 1/2 帧部分遮挡观测从 441/448 增至 497/494，分母均为 615。两版共同观测 436 帧时，中心误差 7.95 → 8.99、9.13 → 7.84 像素。12scarlet 新增观测 59/55 帧。9cobalt 延迟 2 帧少了 8 帧远处误跟，仍有 76 帧未重捕。`$E/comparison/temporal-eval.json` SHA-256 `2d3fe7dd978436c41a47bb91d440f3b69125adbbf61d9cecbe585d5594498083`。
- 完成 `road3.score_occlusion` 标准库工具。能导出仅含输入的计划，验证第三方 CSV、确认状态和原片，分开统计观测、预测、控制、A8 与事件，重算两版共同、新增和丢失帧。主机 pytest 463/463。596 份 CSV 与原报告对照通过，不含 A8 的字段保持 null。另由配套主机适配器重放 236 份记录生成带 A8 的精简示例。`$X/score.tar.gz` SHA-256 `1164505d260a9b391f43af037aac03a84dd0f964e29ce2be7cd2b4a20aa7ceb8`，独立解压后 `python3 -B -S example.py` 六组对照一致。`$X/index.html` 已测 5 个合集 28 个章节的帧号、暂停、定位和同帧复核。`$X/temporal` 新增 12 个视频共 2860 帧，严格解码与拼接检查通过。

### Handoff

仅登记主机开发证据，不修改公共契约和部署输入。建议先由人工检查五个完全遮挡窗口及 9flat、9cobalt、12scarlet 等重现身份，纠正后另存版本。下一步区分长车重现前的速度低估和同类误跟，保留本次固定结果。仍未完成 RK3588 原生 Debug、生产交付或人工吊舱验收。

## 2026-12-22T16:48:38+08:00 · Road3 V8.9 静止车辆遮挡保护与车队参考集

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `641625a09a3bace63072e418f0464f12ef77e910`。同提交有 [算法、边界和命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v89.md) 和 [模型、程序及数据的 SHA-256 和路径](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v89.sha256)。提交号用 `git log -1 --diff-filter=A --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v89.md` 取得。

- 新增默认关闭的 `road3_vehicle_stationary_guard`。区分静止车辆被遮住前的跟踪漂移和目标真实起步，连续外观证据只解除阻止，不能直接授权控制。`R=/home/u20/single-object-tracking`，`N=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-v89`。实跑主机编译，CTest 35/35，A8 连测 5 次，含浏览器 pytest 433/433，`bash "$N/reproduce.sh" --check` 通过。主机程序 `$N/final89/host/road3_host_replay` SHA-256 `fc8804b8829882abd502195babba9e130bc77f0e90530c1982f8375ce3f306b0`。2353 项归档清单 SHA-256 `7c5adc6fb86fa5f2b12bb6dcf7802e7e2761513dadb768f19b56693319a0e1fb`。
- 实跑 244 次 V8.8/V8.9 配对回放。主集 45 段延迟 1/2 帧，完全遮挡 76 帧的观测接受和 A8 可用从 9/7 均降至 0，内部预测各余 3 帧。出画 961 帧接受和 A8 可用维持 0，内部预测各 4 帧。部分遮挡平均中心误差从 32.52/31.90 降至 14.25/13.89 像素，接受少 11/10 帧。补充集完整可见达标从 586/587 升至 622/622，分母 624。seq1 三种时序、seq2–7 和 occ_video_1 十目标两时序的非耗时字段与 V8.8 一致，保留 car_001 延迟 1 帧恢复超时。主机结果未覆盖硬件和实际控制。
- `$R/data/seq11_12_queue_v1-labels.tar.gz` SHA-256 `d6d50e98ea5178292c910641183945037c54ffced6255eaaaa0a11366fd3e954`，9 段共 1445 个目标帧，已核对 PTS、原片裁图、桌面项目和网页。与主集共享原片及部分目标，均待人工复核。`$R/artifacts/road3-complex-20261222/index.html` 有分段回放和失败样本。

### Handoff

仅登记主机实验，暂不变更公共契约、生产默认值或交叉编译输入。下一步先冻结时间不重叠的五个片段再推理，提供独立计分工具并请人工核对身份、完整遮挡和不确定边界。仍需 RK3588 原生 Debug 验证，真实吊舱由人工验收。

## 2026-12-22T15:48:04+08:00 · Road3 V8.8 遮挡恢复首帧贴合

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `444ee00659354b3ded30f4cee3d54859cbfbf1c9`。同提交附 [算法和复算说明](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v88.md) 与 [工件路径和 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v88.sha256)。提交号用 `git log -1 --diff-filter=A --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v88.md` 取得。

- `L=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-complex-v88`，`Z=$L/final88`。主机 `$Z/host/road3_host_replay` 为 `fcd7b8878aa83ead5694aa683718fd75790c4dd972442d2593bc6a20546a03b1`，`$Z/debug/test_a8_adapter` 为 `ec5cbff301c23adb267eadab4853c2304b2f6f605c34c257afc822715b387565`。原 NanoTrack 与 Road3 YOLOv8n 640 ONNX。只追加默认关闭的 `road3_vehicle_passage_fit`，通过现有验证后才修正过大框。
- `bash "$L/reproduce.sh" --check` 复算通过。208 次主机回放，原 45 段候选标注去重计分。延迟 1/2 帧时完整可见 IoU 达标各增加 10/12 帧，无达标帧损失。12queue 全遮挡误接受仍为 9/7 帧，出画 0/0。8yellow 复跑中仅显示刷新节奏和计时不同。seq1–7 和旧遮挡 10 目标 29 组除计时逐帧一致，car_001 延迟 1 帧仍超时。CTest 35/35，A8 连过 5 次，pytest 433/433。报告 `$Z/draft-eval.json` 为 `af10d1a9f4cf3d99b4d4e8d50b2e982fecfb4b8c5bd648a38e1637819fe2ef80`。左右对照在 `/home/u20/single-object-tracking/artifacts/road3-complex-20261222/fit/fit-compare.mp4`。

### Handoff

请协调对话只登记可选主机实验。下一步验证静止车被大车遮挡与缓行误停，另存队列补充标注并补通用评测入口。候选标注未人工确认。没有 RK3588 原生 Debug、异步 INT8 或真实吊舱新结果，不修改公共契约和生产锁定。

## 2026-12-22T14:31:24+08:00 · Road3 V8.7 车辆遮挡主机回放与逐帧真值草稿

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `37ec2df556e7546eb423a663d7b4b6d63fad9f5f`。算法、测试、[实验记录和命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v87.md) 与 [87 项工件清单](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v87.sha256) 同一提交。仓库根目录用 `git log -1 --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v87.md` 取结果 ID。

- `R=/home/u20/single-object-tracking`，`J=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-v87`。有效回放在 `$J/final87`，主机 `host/road3_host_replay` 为 `f08fd90917f0f502d22333f25d3e55734408a83496443a3eaaf3ee17a57d0d21`，`debug/test_a8_adapter` 为 `0a6420d094d93a7278a3c573f47be1bd67c9f86f31cd850c37ec62c913b888a9`，`v87.conf` 为 `dc6cf112fe9348a91ec27e1ff1d013818cb3a4fc2de4ff5bbdd4d370237a4c35`。模型未变，报告列出路径和 SHA-256。CPU ONNX，关闭相机运动与算法侧限幅。V8.7 只打开默认关闭的 `road3_vehicle_passage`，测试运动接管、颜色与静止图案否决、分层重捕、试用模板回退和侧向出画保护。
- 实际执行 CMake、CTest 35/35，A8 另连续 5 次，pytest 432/432。使用 `road3.vehicle_passages`、`road3.passage_annotations`、`road3.vehicle_replay` 和 A8 适配器复查。新片段合计 208 次 45012 帧，最长片段逐帧计分 180 次。晚 1/2 帧时完整可见匹配 2856 → 3119、2719 → 3053，分母 3267。完全遮挡接受 40 → 9、55 → 7，分母 76，剩余均为 12queue。出画 961 帧均无接受或 A8 可用，未知类别 8yellow 有 4 帧内部预测。9 组 seq1–7 回归非耗时字段完全一致。十车匹配 2440 → 2440、2437 → 2438，零新增漏匹配，晚 1 帧 car_001 仍超时。`bash "$J/reproduce.sh" --check` 实际通过，1764 项实物校验、原始轨迹与报告复算一致。
- `$R/data/seq8_12_occlusion_v1` 有 45 段 10032 目标帧，2551 个候选关键帧，6288 个段内插值框，1193 帧无框。逐帧原图裁图和时间戳已校验，0 帧人工确认，限开发。便携包 `$R/data/seq8_12_occlusion_v1-labels.tar.gz` 为 `224339ef4a8c108c6877ce1d35b99584fd7e40e2cbf54a5e81ac6cfed660d38a`。只读复用桌面程序 `896d316d6389a95b5ff42944c155aa07c8e6d251`，测试在临时副本执行。候选页 `review.html`、工作副本 `$R/data/seq8_12_review`、视频入口 `$R/artifacts/road3-complex-20261222/final/index.html`。44 个 MP4 严格解码 15968 帧，保留失败片段。

### Handoff

请协调对话仅登记默认关闭的主机实验，不调整模型、公共契约或生产锁定。优先核验 5 段完全遮挡及 12queue、11lamp 身份，继续处理 seq12 遮挡后框偏大与 8yellow 重捕。缺独立真值、同目标重入及 RK3588 原生 Debug 异步 INT8 对照。未连接硬件、未交叉编译。真实吊舱部署、测试和验收由人工完成。

## 2026-12-21T21:45:22+08:00 · Road3 V8.6 转向覆盖、恢复跟随与未确认输出

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `e8d0bce1c49be052507861c4ad43f2dd145c4ec3`。代码、测试、[主机对照与完整复现命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v86.md) 和 [435 项绝对路径及 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v86.sha256) 同一提交。仓库根目录执行 `git log -1 --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v86.md` 获取提交 ID。

- 工件根目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v86c`。主机 `host/road3_host_replay` 为 `2ace1cd6b462b43b2ba6c7c9bc982b5233aebd269d95e480e0cbee868a5a4f0f`，`debug/test_a8_adapter` 为 `c86dccd999ba0ff860c5a6fc70d7c2e35afae651d98ed6761bb1455f6d742cea`，`v86.conf` 为 `1b7c7512bd98cca3a11a9a25029df3e896352e87668543c7e4d21f4ef8712986`。模型身份与路径见报告。沿用 NanoTrack 和 YOLOv8n 640 ONNX，CPU 关闭相机运动与算法限幅，未改模型或生产配置。
- 原生主机 Debug CTest 34/34，A8 额外连续 5 次，pytest 405/405。执行 `road3_host_replay`、`road3.vehicle_replay`、`road3.vehicle_comparison`、`road3.vehicle_host_resume --follow` 和只读复算。58 次回放 49482 帧，实际 A8 输出逻辑核验 49424 个非初始化帧。29 组复跑基线的非耗时字段与 V8.5 归档一致。另核验历史日志 15 份 36351 个输出，主机离线复核页 `review.html` 通过 23 组时序检查。
- 晚 1 帧时 seq1 第 432–440 帧因预测超时退出且仍未确认，seq3 的 2259 帧因触边退出。候选在等待期间保持公开搜索，无观测、无控制，未确认却返回可用 10 → 0。第 374→441 帧确认中心位移 40.80 → 11.40 px，441–445 平均误差 7.28 → 14.77 px。835–839 跟随误差 19.38 → 12.15 px。转向初期 1440–1446 整车检测参考覆盖率 0.645 → 0.902，连续可用最大步长 20.00 → 14.21 px。交替晚到时转向左侧漏距仍增加，初期加减速和部分恢复首步变大。seq1 参考为同源检测，缺逐帧人工真值。
- seq2、4、5、6、7 非耗时字段无变化，seq7 仍有 1596 帧搜索。十车晚 1/2 帧可见匹配两版均为 2440、2437，完全遮挡和出画各 0 接受，严格通过 9/10、10/10。晚 1 帧的 car_001 仍超时。

### Handoff

请协调对话仅记录默认关闭的实验候选，不更新公共契约或模型锁定。下一步核对检测过期空档的车头前沿、恢复首帧偏差与局部加减速。待具备原生环境的 RK3588 可用后进行 Debug 与异步 INT8 对照。未连接硬件、未交叉编译，真实吊舱部署测试与验收由人工完成。

## 2026-12-21T20:39:55+08:00 · Road3 V8.5 车辆控制恢复与轮廓主机对照

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `5522ccc3b03a19e981e70d7917c15284a44905dd`。与实现、测试、[复现实验报告](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v85.md) 和 [418 项 SHA-256 清单](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v85.sha256) 同提交，用 `git log -1 --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v85.md` 取结果 ID。

- 工件 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v85d`。主机 `host/road3_host_replay` 为 `2ce290684dd87aaaa8f2d60d7b8963e4ab2c865250b9a40fa17e11c57ed7b795`，`v85.conf` 为 `4724a084522994685844911498bf924242a4022c27ec9bf46c809d3d7ae9d8c5`。模型与阈值不变。报告附 CMake、CTest、pytest、`road3.vehicle_replay`、`road3.vehicle_comparison`、`road3.vehicle_host_resume`、A8 和归档复算命令。`reproduce.sh` 汇总完整步骤，`review.html` 为离线可视化。
- CTest 34/34，适配器额外 5 次，pytest 404/404。主对照 49482 帧，核验非初始化 A8 输出 49424 次。seq1 晚 1、2、交替 1/2 帧的已确认恢复最大步长分别为 30.61 → 9.22、21.93 → 10.20、18.44 → 10.20 px。432 帧未确认接口返回仍跳 38.42 px。历史 66 帧接管仅控制阶段复算 54.20 → 24.21 px。835–839 跟踪框与 1440–1451 车头覆盖改善，参考为同源检测。晚 1 帧时 835–839 控制框中心距参考均值反而从 8.05 增到 19.73 px。seq2–7 非耗时逐帧 CSV 字段相同。
- `occ_video_1` 十车晚 1/2 帧匹配 2435 → 2440、2437 → 2437，旧版已匹配帧无丢失，全遮挡及出画均无接受，内部预测仍有效。严格结果 9/10、10/10，两版晚 1 帧 `car_001` 都超时。`car_003` 145–149 保留，216 仍未接受。`car_006` 标准配置和历史节拍注入均未复现回滚。独立旧配置压力实验中 220–222 保留跟踪，253 帧有局部回退。
- Handoff 仅请协调对话记录默认关闭的实验候选，不更新公共契约。未连硬件，也未做生产交叉编译。下一步在具备原生环境的 RK3588 上做 Debug 对照，重点复测未确认接口、转向前沿与实际试用模板分离。吊舱部署、串口及伺服验收仍待人工。

## 2026-12-20T17:21:00+08:00 · Road3 V8.4 车辆贴框与 A8 输出

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `ad48a0cb1f849340a87f74c3b03e2f960e91c0ec`。本节与代码和 [报告](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v84.md)、[418 项清单](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v84.sha256) 同提交，结果 ID 用 `git log -1 --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v84.md` 查询。

- 本机工件 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v84c`。`payload/track` 为 `34a3d5c224303c9000768136bcf52534679f6712f16893e8ec304326d78fca13`，原版 640 INT8 为 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`，`payload/v84.conf` 为 `8fc4d65b8da3758bcdf4b749369faa9c8a876458998cda02fa6f3bc3c05ddb52`。报告列出其余身份、CMake、CTest、pytest、编译和复算命令。主机 CTest 34/34，A8 独立重复 5 次，pytest 401/401。ONNX 固定 1/2 帧十车严格门限分别 9/10、10/10，1 帧的 car_001 与旧版均超时。
- RK3588 离线 15 次 36402 帧，30 份输出哈希已核对。`tests/test_a8_control_replay.py` 用 SDK 标头和实际输出函数复算 36351 个非初始化帧，一致。51 帧选用平滑控制，39 帧改变整数中心。搜索对宿主仍不可用。没有停止业务、操作伺服或对现行业务作部署验收。
- seq1 连续可用接口步长最大值自然 19.24 → 14.42 px、迟到 21.54 → 17.46 px，但同轨迹只切适配器选框没有降低平均位移。自然 806–834 面积比中位数 1.634 → 0.925，参考为全图检测，该段未获宿主采纳。835 帧内部控制跳变 48.48 px，距上次宿主可用位置 54.20 px。seq2、4、5、6 接受集合与存档相同。seq3 仅记录，seq7 同程序搜索 753 → 779 帧。
- 十车 A/B 两轮可见匹配 2441 → 2447 / 2481，car_003 第 142–145、216 帧与 car_005 第 169、170 帧恢复匹配。两轮低于 0.45 仍接受均 2 → 0，完全遮挡与出画均未误接受，重现 9/9 在 30 帧内匹配。car_003 的 146–148 框偏差、car_006 回滚与首条可用指令衔接仍待验证。复核入口为 `paired-review.html`、`delay-review.html`、`seq-review.html`、`vehicle-review.html`。

### Handoff

请协调者仅登记本次独立实验。保留默认关闭，不更新公共契约，不建议合并或生产移交。下一步分离首个有效控制与连续帧平滑，核对转向及遮挡后轮廓，并由人工验证实际 SDK、串口和伺服。

## 2026-12-20T16:07:49+08:00 · Road3 V8.3 车辆尺度切换与检测延迟对照

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `c8244944d64b76f67cd44b4a9645246dad38afa0`。本节与代码、测试、[实验结果与复算命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v83.md)、[工件路径与 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v83.sha256) 同提交，提交号可用 `git log -1 --diff-filter=A --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v83.md` 取得。

- Linux 工件根目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v83g`。`payload/track` 为 `fe6ab8cbcb678c6df9cef1ac4163c648260d88e46d38bba6720ed7aad49e6c65`，`payload/v8/detector-rk3588-int8.rknn` 为 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`。保留原版 YOLOv8n 640 INT8 与 NanoTrack，配置仅添加默认关闭的 `road3_vehicle_scale_transition`。Linux Debug CTest 34/34，pytest 385/385，A8 单测独立重复 5 次通过。主机 ONNX 固定晚 1、2 帧和交替时，seq1 搜索从 22、27、35 均降至 0，晚 1 帧仍有 9 帧控制无效。
- 最终 RK3588 隔离回放 14 次，33692 帧，28 个日志取回并逐一核验。同程序 seq1 正常时均无搜索，控制中心最大单步 48.55 → 19.91 px，跟踪尺寸最大单步 39.61% → 14.28%。第 835 帧控制中心暂时落后跟踪中心 36.32 px，839 重合。仅要求第 825 帧检测最早在 827 返回时，旧版搜索 10 帧、控制无效 65 帧，新版均为 0。七段与十车复核页为 `seq-review.html`、`paired-review.html`、`delay-review.html`、`vehicle-review.html`。
- 对比存档 seq2、4、5、6 的接受集合和控制有效性一致。seq3 视角突变只记录。seq7 同程序搜索 1130 → 1145，仍有旁车误捕。十车同程序可见匹配 2446/2481 → 2441/2481（两轮），差异在 car_003，均未触发新的取片衔接和平滑。三轮可见接受低于线均有 2 帧（car_005），完全遮挡和出画均无误接受，仍有运动预测授权，9/9 在 7 帧内返回。
- 中间版 d 期间设备断连且重启，原因未明，未拼接中断数据。最终批次前后业务和看门狗进程标识一致，未操作业务。`control_bbox` 与 A8 按 `tracking_bbox` 生成的 `rect[0]` 有别，未测实际伺服。没有原生开发板 Debug、生产移交或人工实装验收结论。

### Handoff

请协调者仅登记独立实验提交，保持默认关闭，不更新公共契约，不建议合并。下一步核对接口实际输出和控制滞后，分析 car_003 回滚及 car_005 低质量观测。seq7 仅作身份风险观察。设备重启原因与先前的 RGA 异常仍待查。

## 2026-12-20T14:43:53+08:00 · Road3 V8.2 车辆尺度与 seq1 对照

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `347adaa2f94d2c89d58daf504d3c06ae6f09560a`。本节与控制器、测试、[结果与复核命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v82.md)、[工件路径与 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v82.sha256) 同提交，提交号由 `git log -1 --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v82.md` 取得。

- 产物根目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v82g`。`payload/track` 为 `03fa6268953ccb9c57b4335fc0abe9643f84ce6d0c3be6d22716ec9e3dd9cda9`，`payload/v8/detector-rk3588-int8.rknn` 为 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`。只追加默认关闭的 `road3_vehicle_shrink_continuity`。Linux Debug CTest 34/34，pytest 363/363。主机 seq1 固定延迟 1 帧搜索 1077 → 22，2 帧 0 → 27，后者仍退化。
- RK3588 离线 12 次共 27938 帧。业务和看门狗保持运行，取回会话曾中断，设备继续执行，全部 24 份日志完成哈希校验。`paired-review.html` 对比同一程序的 seq1 和 seq7，`seq-review.html` 和 `vehicle-review.html` 对比 V8.1 存档。seq1 第 809–917 帧不再连续搜索，81 帧接受、28 帧预测接管。第 835 帧控制跳动 47.60 px。seq2、4、5、6 搜索数与存档一致，seq3 突变单列，seq7 第 2741、2936 帧误捕。无逐帧身份真值。十车同程序 V8.1 匹配 2439/2481，V8.2 两轮 2441、2444，全遮和出画均零误接受，9/9 在 30 帧内返回，新增策略未触发，不能归因为算法提升。

### Handoff

请协调者仅登记本轮独立实验提交。配置保持关闭，不更新公共契约，不建议合并或生产移交。下一步检查恢复时控制跳动、放大裁片突变及转弯时序敏感性，再单独处理 seq7 身份问题。先前设备 RGA 异常仍待调查，无原生开发板 Debug 或人工吊舱验收结论。

## 2026-12-20T13:19:26+08:00 · Road3 V8.1 大框保护与原车身份复核

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `7ad3dd886735693691e721096d8d082dc58cb4d2`。结果用 `git log -1 --format=%H -S 'Road3 V8.1 大框保护与原车身份复核' -- docs/progress/detector-training.md` 查询。[复现命令、分段结论和设备异常](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v81.md) · [100 项工件清单及 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v81.sha256)。

- `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v81` 下 `payload/track` 为 `2e1c6e543ae8b4e6a645a6a75c09dde4ebf45f4a82e8b4d6969db2d71620529e`，`payload/v81.conf` 为 `f72bbb7af846aa78fa82f247d1aadee5f9ade0a6609af3070408211e3a20e417`，模型仍用 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`。主机 CTest 34/34、pytest 347/347。`vehicle_replay`、`vehicle_comparison`、`vehicle_device_eval`、`vehicle_seq_eval` 与两页离线复算通过。新开关默认关闭。
- RK3588 吊舱隔离视频回放，七段各一轮和十车两轮，共保留 18987 帧。seq2 第 255 帧阻止异常框进入模板，258 找回，搜索 20 帧，历史 21。seq4–6 未见新增失车。seq1 仍有 109 帧搜索，seq3 三次错车，seq7 末段高分跟杆。两轮十车各 2441/2481 正确，9/9 返回，全遮误接受 0，出画误接受 2 / 0。无完整身份真值。
- 设备在首批末轮回收时重启，前一启动记录显示 `vpss_chn_proc0` 线程的 RGA 内核 Oops。重启根因待查。该末轮日志丢失，B 轮已在 viewlink 运行下重新取得，不能混用耗时。现有服务状态已复核。尚无人工吊舱验收反馈。

### Handoff

请协调者仅登记实验提交。保留现有契约，不建议合入默认配置或交接生产。先排查 RGA 异常与服务恢复风险，算法再验证长时身份、出画、背景锁定及控制权限。

## 2026-12-20T13:03:29+08:00 · Road3 V8 车辆预测与七段历史对照

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `0fc3386c6c775c6aa373378b7e00354684a06a2f`。提交由 `git log -1 --format=%H -S 'Road3 V8 车辆预测与七段历史对照' -- docs/progress/detector-training.md` 取得。见[实测范围、阻塞及复现命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v8.md)与[145 项输入输出 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v8.sha256)。

- 三个实验开关默认关闭，未改模型、阈值和默认交付配置。主机 Debug CTest 34/34、pytest 342/342，十车 d1/d2 V7 决策哈希复现。`road3.vehicle_replay`、`vehicle_comparison`、`vehicle_device_eval`、`vehicle_seq_eval`、`vehicle_device_review` 复算通过。
- `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v8` 的 `payload/track` 为 `4a5bd13feb8586831a7dcc357edd8eb92e98d8464a51bffceeeacac83d33127d`。同机 18 组共 37974 帧，校验 36 个日志。两轮 V8 可见匹配比 V7 多 14/13，弱档首帧改善。预测内部最大跳动下降，但切换变差且 003 第 217 帧全遮误接受两次。两版均出现 seq1 短时丢失、seq2 过大框误接受和 seq3、7 串车。seq4–6 未见新增失车。历史不是人工真值。
- Handoff 仅记录独立文件实验。下一步验证异常尺度阻断、外观渐进过渡和贴边判定。未交接生产，不修改公共契约、不合并，不作为开发板或真实吊舱人工验收。

## 2026-12-20T12:17:20+08:00 · Road3 V7 车辆遮挡接管与弱候选模板保护

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `c37225e6c32d008328df088360ef5e29dc85173b`。结果提交可用 `git log -1 --format=%H -S 'Road3 V7 车辆遮挡接管与弱候选模板保护' -- docs/progress/detector-training.md` 取得。见[实测、对照、命令与限制](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v7.md)及[输入输出绝对路径与 SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v7.sha256)。

- 车辆实验开关默认关闭。已实现独立运动预测接管、连续解码框和峰差联合保护、弱档恢复后双模板偏移保护。保留原 YOLOv8n 640 INT8、NanoTrack 和分阶段阈值。主机 Debug `ctest` 34/34，`pytest` 324/324。ONNX 固定 1、2 帧延迟共 10 组回放和配对复算均一致，关闭新开关时决策哈希与 V6 一致。V7 全遮误收均为 0，10 车严格通过数 5、7。
- 实验根目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v7-recheck`。主机 `cli/road3_host_replay` SHA-256 `eb9be3e03a1440553975c48c4b41c2e35c3ce0cce3893d8bead814c83c659ed2`。隔离回放 `payload/track` SHA-256 `356f325bd6926bc2509c9f24323faae38c6121ad22a03b8430796ff215f2ae4f`，`payload/SHA256SUMS` SHA-256 `c288fef7328485e76233b779ddd12fa62565387b822f5351b9ef99f091ab3c80`。前序 `road3-v7` 四组发现跨车复用模板事务号，保留但排除。修正回放程序生命周期，评分增加跨车编号递增与执行结果核验，旧 V5 重捕时延也应复测。
- 用户授权 RK3588 吊舱隔离文件实验及临时暂停 viewlink。WSL 工具链只构建回放程序。`ok3588` 上 30 Hz 顺序 a6、a7、b7、b6 各 2710 帧，`road3.vehicle_device_eval --check-only` 四组通过。两轮 V6 → V7 全遮误收 5 → 0，109 帧全遮全部由运动预测输出，两版均在 30 帧内找回 9/9。可见正确分别 2436 → 2427、2435 → 2428，低重叠接受 11 → 3、12 → 3。V7 非初始化回调均值 7.58–7.59 ms，异步检测均值 19.96–19.99 ms。`vehicle-review.html` 7 段 219 帧含两轮。结束后确认原 PID 1531 恢复 S、看门狗 1532 仍运行，临时副本已清理。未进入摄像机、控制和业务部署，未完成人工验收。

### Handoff

请协调者只登记 RK3588 隔离实验与主机证据。全遮改善伴随可见覆盖下降。V7 A 轮 `car_004` 出画仍接受第 241 帧，`car_006` 214 首次弱档接受仍偏，`car_003` 回滚和 `car_010` 提前转搜索均损失可见帧。下一步优先验证出画片段、弱档首帧和预测跳变，人工复核 `car_002` 213–214 天桥处遮挡边界。未改标注，行人和骑行者未验证。暂不更新公共契约、不合并、不移交生产交叉编译，不替代原生开发板 Debug 和真实吊舱人工验收。

## 2026-12-19T20:32:35+08:00 · Road3 车辆尺寸和全遮误接受的主机对照

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `5729d50f9f2ae0898831d33db494df3a6e5ce3b8`。同提交记录实现、测试、[分析与复现命令](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v6.md)和[绝对路径、SHA-256](../../rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v6.sha256)。结果提交可用 `git log -1 --format=%H -S 'Road3 车辆尺寸和全遮误接受的主机对照' -- docs/progress/detector-training.md` 取得。

- `G=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v6`。`$G/publish/road3_host_replay` 为 `8bf500e3251d811d39d3ca31abc09739662d5c6983a6c6cdeb3ff1f66ce91c07`。`$G/output.conf` 为 `2e35228ba84d179771c28318f8fe5fbc3539a1fe961820a9651ab30ca89f3399`。V5 原版三类阈值清单保持，实验配置取自 5e24d55 的控制器，区别于公共契约的历史版本。不开新项时两种延迟共 5420 帧的非耗时字段与参照一致。
- CMake 主机 Debug 和 `ctest --test-dir "$G/debug" --output-on-failure` 最后两次均 34/34，之前并行负载下出现 A8 回调时间间隔失败，未改适配器。含浏览器 Python 320/320。`road3.vehicle_size_calibration` 复核 300/600 图，`vehicle_replay`、`vehicle_comparison` 对照原版、保护、缩放位置与时序。开关只针对分阶段整车。保留原始初始化框，阻止疑似观测授权控制，联合高度与响应变化拒绝可疑更新。ONNX 1/2 帧检测延迟全遮误收 14 → 3、15 → 4，可见正确 2425 → 2419、2444 → 2442。仅末端校正时正确帧数不变，面积比中位数降至 1.055 / 1.046，另见 `$G/extent-d{1,2}.json`。`$G/cases.html` 可离线逐帧对照。
- `road3.tracking_int8_host` 用 Toolkit2 2.3.2 同次重建对照，`$G/int8-output-r1/detector-rk3588-int8.rknn` 为 `1c4af4467914c3d2426875dcd89966cb4834307d55ba0d4d200b9b2a991b44b6`，不同于 V5 的 `37b48e58…`。复核 525 和 523 次请求与输入。`$G/sim-output.json` 为 `e163f4d11628fc1721ee788eb0542a17a160d392052b6c248efdee6376fabe5a`。2436 个共同接受帧面积比中位数 1.141 → 1.023，IoU 均值 0.828 → 0.866。全遮误收 15 → 3，观测控制 35 → 3，出画误收均 0，30 帧内均找回 9/9。可见正确净少 4，部分遮挡有效控制 49 → 40，全遮无有效控制 12 → 39，严格通过均 0/10。无新设备运行，无人工验收。

### Handoff

请协调者只登记主机证据。默认行为未切换，不建议更新公共契约、并入生产或移交交叉编译。下一步检查 `car_002` 高分全遮、`car_001` 重捕延迟和疑似期控制连续性，核对 A8 对疑似状态与 `rect[0]` 的实际使用。另需独立视频和行人、骑行者回归。设备恢复后再按流程原生 Debug 复测真实时序和负载，真实吊舱验收待人工反馈。

## 2026-12-19T16:26:00+08:00 · RK3588 吊舱十车端到端离线视频对照

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线与实测程序源码 `2f4ea7b843784f4aee3763da3c2c51852dc6b2c7`。本次提交 ID 可用 `git log -1 --format=%H -S 'RK3588 吊舱十车端到端离线视频对照' -- docs/progress/detector-training.md` 获取。验证与下方 16:15 的实现记录配套。

[指标和失败分析](../../rk3566/nanotrack_v3/docs/road3-rk3588-tracking-v5.md) · [路径、逐项 SHA-256、命令、运行环境和复现说明](../../rk3566/nanotrack_v3/docs/road3-rk3588-tracking-v5-evidence.md)。`F=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v5`。原始程序 `$F/payload/track` SHA-256 `8884c97e9618e16ca15dddcf7f7493c8069d71515dee00ca66affddd88c532c6`。原版 8n INT8 `$F/payload/v8/detector-rk3588-int8.rknn` 为 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`，同目录五字段清单 SHA-256 `82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254`。日志 `$F/logs`，配对统计 `$F/pairs.json` 为 `b063f20e699182ca489871307bf6be0e2eabe7fd479001e9a0bfa9ac28afaabe`，对比视频 `$F/tracking-comparison.mp4` 为 `17374ea41da0552cc9383215ef95754602de3b71949c6390a3cfd851a8866878`。

- 用户明确授权在 RK3588 吊舱做离线实验并允许暂停 viewlink。程序只使用视频输入，无实体控制。三组各 2710 帧，已校验分核、运行时、日志、帧与检测请求关联，`road3.tracking_eval` 三组和 `road3.tracking_pairs` 均通过 `--check-only`，视频解码复核 2710 帧。主机 Python 314 passed，C++ Debug 34/34，另构建 x86 CLI、回放和并发入口。保留原看门狗、恢复了原进程，26 个临时文件核对后移除，专用连接已关闭。
- 旧 VisDrone9 / 原版 8n 原阈值 / 同权重分阶段，30 帧内正确观测 6/9、8/9、8/9，可见正确 2248、2349、2355（2481 帧），全遮仍接受 19、24、22（109 帧）。异步检测均值 46.54、19.91、19.91 ms。分阶段强弱核验分别有 44、18 帧，弱框核验同帧未接受。配对可见帧中 INT8 框偏大。无行人或骑行者闭环、无并行业务测量、无人工验收。

### Handoff

请协调者保留实验记录，当前不建议替换默认 VisDrone9 或更新公共契约。需要先查全遮接受、疑似状态下的观测控制来源及跟踪框偏大，补分因素重复回放与行人和骑行者验证。本结果不替代原生开发板 Debug、正式并发门禁或真实吊舱人工验收，未移交生产交叉编译。

## 2026-12-19T16:15:00+08:00 · 原版 8n INT8 分阶段跟踪接入与离线程序

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `d9b392099c9a4d2cd5dc8ab90882bdea0139a8ba`，结果见 `git log -1 --format=%H -S '原版 8n INT8 分阶段跟踪接入与离线程序' -- docs/progress/detector-training.md`。沿用下节 A、V、P，`F=$A/road3-v5`，`R=/home/u20/single-object-tracking`。按用户授权准备隔离离线视频诊断。未改公共契约、历史工件、生产配置或吊舱业务。

- `cd rk3566/nanotrack_v3/tools`，`"$P" -m road3.track_bundle --source "$V/pod/payload/balanced" --out "$F/payload/v8"` 后加 `--check-only` 通过。模型和标签保持下节 SHA，清单 `$F/payload/v8/detector-manifest.json` 为 `82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254`。按人、骑行者、车，初始化严格 >.50 且保留歧义检查，辅助入口 .25/.25/.30，重捕弱线均 .25、强线 .40/.50/.60。强优先仅改变合规检测框的探测次序。未命中强框可让位给仍新鲜的其他候选。保留三帧时限与原 NanoTrack 验证、冲突、控制约束。旧清单不开启新策略。
- Debug 主机命令（tools 下） `cmake -S .. -B "$F/host" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122"`，`cmake --build "$F/host" -j4 && ctest --test-dir "$F/host" --output-on-failure` 34/34，含 A8 适配器、分层边界、强失败后弱候补及确认。仓库根目录 `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests` 修正一处新增测试提示匹配后 312 passed。
- 吊舱缺原生编译环境。使用 WSL 已有 SDK 的 GCC 10.3.0 为文件回放编译独立程序，未构建生产产物。源码 `rk3566/nanotrack_v3` 下 `include src/{tracker_math,detector_track_identity,adaptive_display_box,controller_config,long_term_controller,long_term_runtime,long_term_types,recent_safe_templates,response_baseline,recovery_candidates,target_class,motion_estimator,occlusion_evidence,tracking_log,yolo_detector_adapter,yolov8_postprocess,sha256,rknn_model,nanotrack_v3,yolo_rknn_engine}.cpp tools/road3_{async_benchmark,replay_cores}.cpp`，WSL `/home/wjm/road3-track.s5jm8w7k`，`SDK=/home/wjm/pod-main-5e24d55-20261215/sdk; CXX=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++; SYS=$("$CXX" -print-sysroot); export CXX SDK SYS; ls src/*.cpp tools/*.cpp | xargs -P4 -n1 sh -c '"$CXX" -std=c++17 -O2 -g -ffunction-sections -fdata-sections -Iinclude -I"$SDK/ai_alg/include" -I"$SYS/usr/include/opencv4" -c "$1" -o "$1.o"' sh; "$CXX" src/*.o tools/*.o -Wl,--gc-sections -Wl,--wrap=rknn_init -lopencv_videoio -lopencv_video -lopencv_imgproc -lopencv_core -lrknnrt -pthread -ldl -o track.dbg; "${CXX%g++}strip" -o track track.dbg; sha256sum track track.dbg; "$CXX" -dumpfullversion`。取回 `$F/payload/track` 为 `8884c97e9618e16ca15dddcf7f7493c8069d71515dee00ca66affddd88c532c6`。未剥离 `track.dbg` 为 `ac02f91c4b1e805529b5efc5026aec4870ce680547545de2968d348f19625bd9`。
- Handoff 维持候选。输入和程序已在设备临时目录按 `$F/payload/{INPUTS,TRACKSUMS}` 校验，下一步按同一十车种子回放 VisDrone9、原版 8n 分阶段与同权重既有 balanced，逐帧与原真值比对。准备完成不等于板端验证或人工验收。

## 2026-12-19T15:58:00+08:00 · RK3588 吊舱离线检测对照、微调裁决和分阶段阈值

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `4713dc2fc7012d22e5ccca632d702bcf61c4bcb6`。提交见 `git log -1 --format=%H -S 'RK3588 吊舱离线检测对照、微调裁决和分阶段阈值' -- docs/progress/detector-training.md`。以下 `A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`，`V=$A/road3-v4`，`P=/home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python`，工作目录 `rk3566/nanotrack_v3/tools`。

[第 4 轮报告](../../rk3566/nanotrack_v3/docs/road3-rk3588-offline-v4.md)和[工件身份、命令、环境](../../rk3566/nanotrack_v3/docs/road3-rk3588-offline-v4-evidence.md)绑定本次结果。输入准备和转换代码 `e094c34678b72f959d6fc34b2d39bc2c3d01b05a`。设备运行的探针源为本节基线，二进制 `$V/pod/payload/probe` SHA-256 `aba304e24c9d28247687ecbc2fc52810637e5588782632ccef22fb6cdef8423a`。设备缺编译器，单独使用已有 A8 SDK 生成一次性离线诊断程序，未编生产包。用户授权这台 RK3588 的离线实验。未接管业务、相机或控制，52 个文件逐项核对后仅移除本轮设备临时副本，结束仍见原业务和看门狗。非开发板原生 Debug 或吊舱验收。

- 四轮训练、64 图 PT/ONNX 一致性、FP16 / INT8 转换及两组各 780 张主机模拟完成。新 8n INT8 `$V/rknn8-int8/detector-rk3588-int8.rknn` SHA-256 `19d7d0b89a7124b314fcc97eb077af9c01b88fcc38e78a42964af1bbe386c51d`。相同 v3 阈值下实机每百图误报 407.67 → 425.67，误选 57 → 53。暂不采用新权重。
- 8 个 RKNN 实际重载，各跑 300 张人工标定。跟进原 8n INT8 `$V/pod/payload/balanced/detector-rk3588-int8.rknn`（`37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`）。同目录诊断清单 `detector-manifest.json` 为 `937925f75a5e7eb41802789fe12359909a2f5b8294bac0b11b5fb37179af7858`，三类标签 `road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。普通候选 .12/.12/.25 重跑全部标定窗口，与离线后筛逐框一致，FP/百图 369.33，宏召回 78.52%，模拟点选 1272 对、57 错。单核 1000 次调用均值 22.76 ms、P95 23.79 ms。主机自动代理上的骑行者量化损失仍为 2.57 个百分点。11n 换样版继续作对照。
- 软硬件结果存在差异。设备返回窗口中，8n 车强线 .60 对照加保 .25 弱候选，三次至少两次覆盖 7/9 → 9/9。完全遮挡仍有 6/73 对间隔 100 ms 的采样各自有唯一弱框。重捕身份和误接管未测。初始、辅助和重捕拟合均有按父组留一验证，未触碰旧 600 张冻结集。主机 Python 全量 308 passed，已有主机 Debug CTest 34/34，[复核清单](../../rk3566/nanotrack_v3/docs/road3-rk3588-offline-v4-evidence.md)中 76 个文件 SHA-256 验算通过。

### Handoff

请协调者保留 VisDrone9 和现行公共契约，本次仅留下实验候选。下一步需新独立人审图、偏点击及带身份重现序列。建议初始化 >.50 保留唯一性，辅助另测 .25/.25/.30，搜索 .25 保留弱框并独立核验。普通候选与辅助共享下限，单一清单无法实现独立分流。完整跟踪及业务并发需后续独立验证。未改变默认值，没有控制或生产交付授权。

## 2026-12-19T15:36:55+08:00 · 初始化留组复核、量化换样与独立诊断探针

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `e094c34678b72f959d6fc34b2d39bc2c3d01b05a`。提交见 `git log -1 --format=%H -S '初始化留组复核、量化换样与独立诊断探针' -- docs/progress/detector-training.md`。以下 `A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`，`V=$A/road3-v4`，`P=/home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python`，工作目录 `rk3566/nanotrack_v3/tools`。

[初始化报告](../../rk3566/nanotrack_v3/docs/road3-initialization-calibration.md)与[11n 量化报告](../../rk3566/nanotrack_v3/docs/road3-quant-watch.md)列出命令和输入输出哈希。8n 分组留一后误选少 2，正确少 16，留用原有 >0.50 判定。11n 新量化在 300 张上多检出 31 人，误报/百图增加 29.33。运行 `"$P" -m pytest -q -p no:cacheprovider ../tests/test_road3_{pod_probe,initialization_calibration,quant_watch,static_fp}.py` 得 12 passed。静态工具按下节命令在 8n 原模型复核 `$V/static-v8.json` SHA-256 `ef389254c1e0cf6a373e6407d4b27fede85f7c731f85ef834928d782ce7be717`。

```sh
"$P" -B -m road3.static_fp --review "$A/review-metrics-v3/labels-v3" --proxy "$A/unmasked" --legacy-calibration "$A/rknn/legacy-cache/calibration" --legacy-proxy "$A/rknn/legacy-rebuilt/unmasked" --int8 "$A/rknn/yolov8n_refine_r1-640-int8" --fp16 "$A/rknn/yolov8n_refine_r1-640-fp16" --out "$V/static-v8.json" --check-only
"$P" -m road3.pod_probe --out "$V/pod" --prepare "$A/vehicle-v1"
# 在中转机 /home/wjm/road3-exp.RbWhjSgl 编译独立探针
SDK=/home/wjm/pod-main-5e24d55-20261215/sdk; CXX=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++; "$CXX" -std=c++17 -O2 -g -Iinclude -I"$SDK/ai_alg/include" -I"$("$CXX" -print-sysroot)/usr/include/opencv4" -Wl,--gc-sections -Wl,--wrap=rknn_init -ffunction-sections -fdata-sections src/yolo_rknn_engine.cpp src/yolo_detector_adapter.cpp src/yolov8_postprocess.cpp src/sha256.cpp src/tracker_math.cpp tools/road3_pod_probe.cpp -lopencv_imgproc -lopencv_core -lrknnrt -pthread -ldl -o probe && sha256sum probe && "$CXX" -dumpfullversion
# 在用户指定 RK3588 吊舱的 /tmp/road3.EZ042UmJ 内运行，m 依次 old v8 n11 q11，n=2
timeout 80 nice -n 10 taskset -c 4,5 ./probe input.bgr aaf721fe2f25b700eb183a736e30586386b7a2da6646eb4a219a1cfbe0f26f6e "$m"/*.rknn "$m"/detector-manifest.json "$m"/*.txt "$n"
```

设备无原生编译环境，单独用 A8 SDK 编译离线诊断程序，未构建生产包。输入 `$V/pod/payload/input.bgr` 的 SHA-256 见命令，`$V/pod/payload/probe` 为 `aba304e24c9d28247687ecbc2fc52810637e5588782632ccef22fb6cdef8423a`，源文件 `tools/road3_pod_probe.cpp` 为 `14a3b28ab6009ab28cce685ed8f0cc8f2624cae820d34157d3e7a1945a7eddce`，其余代码同基线。模型、清单、标签均由 `$V/pod/payload/SHA256SUMS`（`af91c593975d47a4fef8d44b0c58b49011aad5f293bd267ca86c281dfc63c4bf`）绑定并上机核对。用户授权隔离实验，NPU core 0、RKNN 1.6.0、驱动 0.7.2。四个模型各两张均有框，见 `$V/pod/smoke.log`（`ec43ba3a8a89689d85ae56c6865bfcaf19d97d19ad19cf5ce1f2c43ee382e209`）。无计时结论。

### Handoff

继续原业务和看门狗并发下的隔离重复计时、微调结果评估。未改业务、未测试控制，非原生 Debug 验收。保持默认包和公共契约。

## 2026-12-19T15:33:10+08:00 · 困难样本微调输入和分阶段时序标定

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `e77e06c018114f5d0e3ef1d0ad1edb962015cf22`。提交见 `git log -1 --format=%H -S '困难样本微调输入和分阶段时序标定' -- docs/progress/detector-training.md`。以下 `A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`，`V=$A/road3-v4`，`P=/home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python`，工作目录 `rk3566/nanotrack_v3/tools`。

运行以下命令。原 data-v2 报告 SHA-256 `ca2b2a78322dae0eb43f626381490c663b478388bf1de63b58b6b319c6859ddd`，排除 6 个 MOT 修订窗口，保留 2082 个原始训练样本，另加 49×4 个空置两轮车外观变体及 416 个暗处人群模糊变体，框和次要目标不变。仅训练划分。新报告 `$V/trainset/report.json` 为 `02f5c844c524135ad67a467d14c97660560257ee8dbda23352f2246c7a8ecb9a`，训练索引 `93f14c5c4614367f82eeb9109fbff15e38495a9ad1c5194503f2fe5be7d6b67b`，1000 张未增强原始训练窗 PTQ 索引 `30935bf35fce28d035893da6245a131ecc9004db319b6f6c125a1e62399e4cb1`。转换增加只读标定划分选项。

```sh
"$P" -B -m road3.fp_trainset --src "$A/data-v2" --ptq "$A/ptq-v2" --corrections "$A/mot-track-zero.json" --out "$V/trainset"
"$P" -m road3.ptq --dataset "$V/trainset" --side 640 --out "$V/ptq" --identity-only
"$P" -m pytest -q -p no:cacheprovider ../tests/test_road3_{fp_trainset,temporal_calibration}.py
```

7 项测试通过。两模型的按来源留一拟合及固定时序独立复核见[时序报告](../../rk3566/nanotrack_v3/docs/road3-temporal-calibration.md)，含模型、结果哈希和复核命令。YOLOv8n 提高车辆重捕到 0.60 后完全遮挡附近有车候选 27/109 → 3/109，但返回首帧 5/9 → 3/9。仅为候选存在证据。

### Handoff

未触碰 600 张冻结集，未改变默认模型或控制。严格重捕门槛不宜直接启用，先保留低分复核机会。后续完成 INT8 微调对照、初始化、YOLO11n 换样及用户授权的孤立离线诊断。无公共契约变更。

## 2026-12-19T15:13:43+08:00 · 人审冻结评测完成与模型选型裁决

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，评分前登记 `20782f98a2afe70d492480ed17832a27f82a1fa1` 为本次基线，结果用 `git log -1 --format=%H -S '人审冻结评测完成与模型选型裁决' -- docs/progress/detector-training.md` 定位。实际路径、命令、真值、模型、标定报告、预测关联、主机探针及评测输出哈希见[登记](../../rk3566/nanotrack_v3/docs/road3-frozen-v3.md)和[结果](../../rk3566/nanotrack_v3/docs/road3-frozen-results-v3.md)。

- A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。在 `$A/review-metrics-v3` 对全部 17 组调用 `road3.evaluate --split frozen --operating-point`，逐次重放只基于标定集的工作点。600 张 7147 框，以冻结真值 `ef63d5d35e0bbd56740bb49952fd0a12afe61ea0b4b4440f447b5f69079dd5ce` 评分。未调参、未修改审核记录。8 组 `road3.size_effect` 对照。独立检查 17 个 `frozen.json` 均绑定先前提交的标定报告，原图与在线版本仍一致。
- 旧九类模拟、主选 8n 640 INT8、精度备选 11s 640 FP16 的宏召回依次为 52.30%、77.99%、80.91%。误报每百图 300.67 / 468.17 / 475.17，2939 个模拟点选误选 96 / 111 / 132。17 组均未通过误报上限。主选净增 1005 个误报，其中人 386、骑行者 462、车辆 157。主选单类最大量化损失 1.51 个百分点。11s INT8 同阈值下从 640 到 416 宏召回降 9.13 个百分点，512 降 1.20 个百分点。
- 新增 `road3.frozen_errors`，按原始同类匹配复核误报统计及点选决定。修正 ONNX 诊断缓存后缀后，17 份诊断均完成，每组 2939 次候选点选与对应基线均无 C++ / Python 分歧。仓库根 `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests` 268 passed。
- 两个 `$A/review-metrics-v3/<标签>/debug` 暂存包 `road3.stage --check-only`、模拟引擎和 `sha256sum -c SHA256SUMS` 均通过，仍为未上板研究包。8n 与旧九类的 640 ONNX 在主机 CPU 单次总均值 101.80 / 102.65 ms，不能推断 RK3588 NPU 或真实链路。当前标定包未做十车闭环，既有默认阈值实验不替代新工作点。

### Handoff

冻结静态筛选 0/17 通过，保持 VisDrone9 默认。无需协调者变更公共契约或交叉编译输入。后续优先研究 8n 640 INT8 误报、夜间小人框、空置两轮车及点击错选，保留 11s 640 FP16 作精度对照。仅在训练和独立标定数据优化，另留新数据确认改版效果。推车、车辆交会各仅 1 张。RK3588 未实测，误重捕、身份及实时性仍待验证，未进行吊舱部署或验收。

## 2026-12-19T15:04:46+08:00 · 专项复核完成后的冻结评分前登记

`codex/detector-road3-rk3588`，`/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `3d6de3d85c95b041e25df0ca4507be6927e8d190`。用 `git log -1 --format=%H -S '专项复核完成后的冻结评分前登记' -- docs/progress/detector-training.md` 定位本提交。重查 main@4f4e8a2、Debug@260781b 及当前工作线，无跨任务工件消费。

`$A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。72/72 全部新增确认版本，旧版本逐份比对无改写。原图哈希、审核状态、版本、类别与场景覆盖通过，四组数据按父组、源图和图像哈希互斥。独立复制 900 张与审核历史到 `$A/review-metrics-v3/labels-v3`，分别锁定 300 张 4120 框、600 张 7147 框。新标定集比 v2 多 1 个人。v2 标定和包保留作历史。复现命令、哈希、标定阈值和候选预登记见[冻结评测登记](../../rk3566/nanotrack_v3/docs/road3-frozen-v3.md)。用 `road3.evaluate --split calibration` 重新标定 17 组并核对模型 SHA-256，登记时尚无冻结报告。

### Handoff

主选重训 YOLOv8n 640 INT8，精度备选 11s 640 FP16，分别是同精度下唯一满足标定静态门槛的 RKNN。按登记的每组工作点一次性评测，不据冻结结果调参。此阶段不变更默认或公共契约。

## 2026-12-19T14:09:59+08:00 · 原始 416 输入配对分析与专项复查前的标定快照

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `9e8a84393ad0b9af5ebe18df3935151e57bdb9aa`，本次由 `git log -1 --format=%H -S '原始 416 输入配对分析与专项复查前的标定快照' -- docs/progress/detector-training.md` 定位。A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。实际命令、输入、模型、二进制、标定结果与调试包 SHA-256 见同提交的[主机对照记录](../../rk3566/nanotrack_v3/docs/road3-reviewed-416.md)。

- 只锁定 `$A/review-metrics-v2/labels-v2` 的标定副本，真值 `locked-calibration/truth.jsonl` 为 `cd40deb2b2fe5f100961d2445fe73e7565fb6950d9758d38c9fa4b0ce1dd122a`。v1 标定及其调试包已过期，独立计时和十车实验继续有效。核验两组复查清单与全部含忽略框的图片 ID 完全一致。标定 28 唯一忽略框在 17 份候选的 0.25 和已选阈值下均未过滤预测。线上 900 张仍可修订，600 张冻结图仅缓存预测，未锁定或评分。
- 17 组标定、8 组同权重同精度配对。11s INT8 模拟固定阈值 0.25 的 640 / 512 / 416 宏召回为 77.02% / 76.52% / 71.30%。416 净少 216 个命中，其中短边 < 32 占 204 个。416 在量化候选阈值下骑行者和车辆比 FP16 低 3.09、2.30 个百分点。11s 640 FP16 与重训 v8n 640 INT8 通过本次静态标定检查，保留 512 作速度折中对照。
- 7 个 `$A/review-metrics-v2/<标签>/debug` 暂存包逐一核对清单、模型、标定重放与模拟引擎。均保持 `calibrated=false` 和 `function_only_board_unverified`。主机 ORT CPU 11s 416 总耗时均值 113.12 ms，旧九类 640 为 111.59 ms。不能代替板端测量。
- 主机回放修正首行使用实际跟踪初框。十车旧九类 / 11s 640 / 11s 416 三组 `road3.replay --check-only` 与 `road3.disjoint --check-only` 成功。全部检查通过目标数 0 / 0 / 1。416 在 car_004 出视野仍接收 3 帧。仓库根运行 `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests`，265 passed。

### Handoff

等待用户完成 72 张专项复查。在新快照复核场景覆盖、修订和分组，重新锁定标定、重验候选和阈值，再按固定工作点做独立评测。暂不申请更改公共契约、默认模型或交叉编译输入。RK3588 离线，未进行原生 Debug、设备延时对照或吊舱测试。

## 2026-12-19T14:04:11+08:00 · 忽略区域逐图复查队列

`codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `f8bc2f7b038d902c22f4406d3cd0de6deac1c083`。用 `git log -1 --format=%H -S '忽略区域逐图复查队列' -- docs/progress/detector-training.md` 定位本次提交。A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`，P 和 W 见[运行环境](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

在 tools 下用 `road3.review.read_index(root, split, True)`、`verify_groups`、`latest` 和 `coverage` 检查两组。逐项比对 `$A/review-metrics-v1/labels-v1` 的原记录，按用户明确授权用 `validate_review`、`record_review` 在 `$A/review-v1/revisions/<id>/000002.json` 追加以下四版，保留原版。序号从 1 起算，列出修订 SHA-256。

- 标定 232，calibration_00231，删公交重复框 [2,139,158,173,197]，保留 [2,139,159,175,199]。`6d0a2fc126961907010fb15864d602789084349705d64213de481e1f6853973a`
- 冻结 144，frozen_00143，补空车。`db88da47a8ba101314dd98cf148419b2d41366a43ed2edb5089da2ecc5944534`
- 冻结 343，frozen_00342，补推车。`48f9743f17c97443a8f9bc297f86cc6dcedcc0512a031f8e8a2ba94ec992cf5e`
- 冻结 295，frozen_00294，补交会。`59e4b0336da455b6fb67f2623be8ff32977212b1580bdbc57d3efb44bd4b23a7`

四处修订后标定 300 张 4119 框，冻结 600 张 7147 框，全部 reviewed。冻结的困难背景 132、同乘 26、遮挡 65，新增三类场景各仅 1 张，无法据此评估各场景表现。逐图检查原图及 168 个忽略区域，未自动修改。标定 28 有 1 个，冻结 71 张有 167 个。按整张图优先级分为疑似空车 34、留意乘员 3、局部存疑 21、截断或遮挡 14，仅供人工判断，未用候选模型预测筛选。清单 `$A/review-metrics-v2/ignore-check.json` SHA-256 `6a4c9e4463c9f97fc34b96d15a689a7b461f18075118c4989e4cd00235f325cd`，绑定原图哈希和起始版本。

`$P -B -m road3.review --root "$A/review-v1" --recheck "$A/review-metrics-v2/ignore-check.json"` 仅监听本机 8768。默认打开复查队列，`/?all` 回到完整索引。定位忽略逐框查看。清楚无人骑乘的两轮和敞开骑乘三轮当背景，删除对应忽略框并勾空车。无法判断时保留。确实有乘员时框人车整体。轿车等封闭车仍标车辆。逐张按 C 后确认并继续，保留原判断也要保存新版本。进度取当前版本与清单基线比较，跳过不算完成。仓库根运行 `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_review.py` 15 passed。实页检查冻结 305 首张、提示及放大，未代为提交。

### Handoff

等待用户专项复核。结束后检查新增版本、覆盖及分组，另建独立快照重验标定，再锁定冻结集并评分。旧版本保留。公共契约不变。

## 2026-12-19T13:48:34+08:00 · 416 等权重导出和点选规则同步

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `ade6821df7d03ea56ce8458dd43ca09cd2aaeb4c`，本次用 `git log -1 --format=%H -S '416 等权重导出和点选规则同步' -- docs/progress/detector-training.md` 定位。A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`，B 为 `$A/host-reviewed-no-iou`。同步本机 main@4f4e8a2ad0117f76af3754337c8dd0f3ad51a8d4 取消点选框 IoU 否决的语义，保留分支的独立类别阈值。

在 [复现环境](../../rk3566/nanotrack_v3/docs/road3-rk3588.md) 的 tools 下运行 `$P -m road3.export --weights "$A/runs/$t/weights/$w" --side 416 --selection "$A/selection/$t.json" --dataset "$A/data-v2" --out "$A/onnx/$t-416"`，每组 64 张检查。各行列出 t、w、权重及输出 detector.onnx 的 SHA-256、PT/ONNX 匹配数。

- yolo11s_refine epoch85.pt `e2a81e4d7b6376539773bf11e9bd68ac91cbb3f0abc71f4d190580c845e9a311` → `22c58aff2c8928cf33596f81f2a02fa830ce0abf98d2ec632daee5d90be8ae93`，589/589。
- yolo11n_refine epoch65.pt `a99354b9546cdbce6d0b8f00877a0934670a500e39045394abfb1c1bb4345693` → `45889518ad9aa976ac92be121b263d728f72ef785ecac193ed77493f9391148c`，536/536。
- yolov8n_refine_r1 epoch70.pt `9ff6984eceef8f402d3858eabeff9c5ece92713a76f841d76f121953fa3ad3df` → `b2543309c2ee967e31f6a5457d2e642921208548ce8139641501a9d3d19d845f`，556/556。

`$P -m road3.ptq --dataset "$A/data-v2" --out "$A/ptq-v2-416" --side 416` 生成 1000 张训练图，与 ptq-v2 顺序、ID、组、分层一致。416.txt 为 `318a567ed9ac39827e68cb73d83256cdeb3ed641ff33c02720cf10a7b61dd23f`。用手册主机 CMake 配置改目录 B，`cmake --build "$B" --target road3_decoder_probe road3_engine_probe road3_click_probe -j2`，依次为 `6087803d4a67b3b1164d8e5002e1d194a923ec2eebaae4179196ea254bb2a763`、`968c7fc14694b2f20a9fa70f522dd2d641609ddf768d2fd14d6367e864b09ef8`、`cad4048f49eb715fbd372b00ef2f6a59171dfb076bfb9f3a96dae5299aa4fec4`。
`$P -m road3.decoder --model $A/onnx/yolo11s_refine-416/detector.onnx --dataset $A/data-v2 --binary "$B"/road3_decoder_probe --out $A/review-metrics-v1/416-decoder.json` 最大差 0.000062 px 以内。项目目录下 `$P -m pytest -q -p no:cacheprovider tests/test_road3_{evaluation,clicks,decoder,live,recrop}.py` 56 passed，`cmake --build "$B" -j2 && ctest --test-dir "$B" --output-on-failure -j1` 34/34。

`$P -B -m road3.native_clicks --root "$A/recrop-v1" --binary "$B/road3_click_probe" --legacy "$A/rknn/legacy-recrop/recrop" --candidate "$A/rknn/yolo11s_refine-640-int8-r1/recrop" --initialization --out "$A/initialization-no-iou/yolo11s_refine-640-int8-r1.json"` 及追加 --check-only 通过，输出 `55235e72984ab212255f97b0e366e076d59df31f49182e47cf0ea2c167fe93c7`。1482 个自动重裁样本中，旧九类与 11s INT8 640 采用后几何对齐 799→1079，低 IoU 88→77。不代表类别正确或人工复核结果。

### Handoff

两组人工记录均全量 reviewed，初查冻结缺空车、推车、交会。待复核标注疑点及标定。仅主机候选，保持公共契约和默认九类模型。

## 2026-12-19T12:08:09+08:00 · 整图核对快捷键 C

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，基线 `4f5200144fe15aba7177b79291adad29862197fd`。提交见 `git log -1 --format=%H -S '整图核对快捷键 C' -- docs/progress/detector-training.md`。

- `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_review.py` 得 14 passed。合成图验证 C 切换核对框，长按不重复切换，姓名输入与 Ctrl+C 不触发，快捷键不提交记录。
- `systemctl --user restart road3-review.service` 后通过 `curl --noproxy '*' -fsS --max-time 4 http://127.0.0.1:8768/ | grep 'aria-keyshortcuts'` 确认已加载。无模型或二进制变更。

### Handoff

保存当前图片后刷新页面生效，继续人工复核。无需更新公共契约。

## 2026-12-19T11:09:34+08:00 · 修复复核服务被空闲预连接阻塞

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
基线 `37008844cbaadd43f2fe31b064c06604a712cba9`，提交可用 `git log -1 --format=%H -S '修复复核服务被空闲预连接阻塞' -- docs/progress/detector-training.md` 定位。

- 用户截图为临时端口 61461 连接重置。开发主机 `ss -atnp '( sport = :8768 or dport = :8768 )'` 观察到空闲连接和两个排队请求，直连首页和索引均在 4 秒超时。修复前 `test_idle_preconnect_does_not_block_review` 复现 TimeoutError。改为并发处理连接，空闲超时 15 秒，读写复核版本时串行校验，禁止覆盖过期版本。重新打开请使用固定入口 [复核页](http://127.0.0.1:8768/)。
- `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_review.py` 得 14 passed。临时数据并发提交同一版本，验证一次保存、一次 409。执行 `systemctl --user restart road3-review.service` 后 active，首页 HTTP 200。用 `socat TCP4-LISTEN:47973,bind=127.0.0.1,reuseaddr,fork TCP4:127.0.0.1:8768` 临时转发，保留一条空闲连接，Playwright Chromium 685×685 读取首页、900 张索引及前两张标定图和框均为 200，两图分别显示 6 和 10 个预标框。临时转发已关闭。
- 真实输入为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/review-v1`，两份索引 SHA-256 已复核与上一条一致。测试未向真实集写入记录，未改模型或二进制。

### Handoff

主机环回转发已验证，无法由此确认用户侧转发链路。待用户从固定入口复核标定集。无需变更公共契约。

## 2026-12-19T11:05:36+08:00 · 修复复核页面端口转发返回 403

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
基线 `e2d1ce254b3dc24c4d6dbac3454fd5656339cf64`，本次提交用 `git log -1 --format=%H -S '修复复核页面端口转发返回 403' -- docs/progress/detector-training.md` 定位。

- 开发主机直接访问 8768 返回 200。执行 `curl --noproxy '*' --max-time 4 -sS -o /dev/null -w 'forwarded HTTP %{http_code}\n' -H 'Host: localhost:61161' http://127.0.0.1:8768/` 在修复前返回 403，修复后返回 200。服务仍只监听 127.0.0.1，允许浏览器使用不同的本机转发端口，保存要求同源。
- 执行 `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_review.py` 得 12 passed，含临时合成数据的转发读写、跨源拒绝和浏览器保存重载。真实集只读检查使用 Playwright 将 localhost:61161 的 GET 转至 127.0.0.1:8768，首图和 6 个预标框正常显示，两个分集首图内容与索引 SHA-256 一致。远端用户浏览器实际显示仍需用户确认。
- 服务按[复核说明](../../rk3566/nanotrack_v3/docs/road3-rk3588.md#人工复核和评测)启动，执行 `systemctl --user is-active road3-review.service` 得 active，为当前用户临时服务。输入目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/review-v1`，`calibration.jsonl` SHA-256 `4b72f54728bdd1a82d65592a884cae7158b93eaaebbc69e94c8cfbb7f95ac122`，`frozen.jsonl` SHA-256 `5f678bfe459d24c4fde9059ee97c5cc1671c63d25556f4b1d0296890d1e8f0b7`。未生成真实审核记录或改动模型和二进制。

### Handoff

人工复核仍待完成，检查时标定 0/300、冻结 0/600。下一步先复核标定集，评分前需核对与 main 的初始化规则差异。此次页面修复不涉及板端、吊舱和公共契约变更。

## 2026-12-19T01:02:51+08:00 · 完成三类检测器主机训练、八组模拟和十车回放核对

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `4106ad6bf4893947be719b60d146f4bfa90176b2`。本条提交用 `git log -1 --format=%H -S '完成三类检测器主机训练、八组模拟和十车回放核对' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

基线 `main@8e327c6589aa7b7423c34e70d2097539ff36f814`。按用户最新安排，开发板离线，本次止于主机研发对照。历史记录中“待完成”的 11s 640 INT8 与 11n 640 INT8 配套诊断已完成。完整结果见[主机报告](../../rk3566/nanotrack_v3/docs/road3-host-results.md)，包括训练和量化来源、筛选权重、旧图重建与回退的区别、八个包、诊断输入、二进制及逐项 SHA-256。报告文件 SHA-256 为 `dec081ebfd8980850f513931ff488949037f2c4b86954404f4d191dc8eb71a2e`。

- 通过 `$P -m road3.comparison --root "$A" --tag "$TAG" --precision "$PREC" --retry "$RETRY" --out "$A/comparison/$NAME.json" --check-only` 复算 4 个 ONNX、8 个同次转换模拟结果。11s 640 的 FP16、INT8 使用 `--retry 1`，其余为 0。`road3.report --cache-only --check-only`、`sha256sum -c SHA256SUMS` 与首选模型配对复核命令见[只读复核](../../rk3566/nanotrack_v3/docs/road3-host-results.md#只读复核首选模型)，实际执行返回 0。8 组共 60,608 个输入的 C++ 和 Python 解码最大坐标差低于 0.000129 px。复核报告中的 75 个不同 SHA-256 在本机工件中均有匹配。
- 11s 640 INT8 使用 `A/staged/yolo11s_refine-640-int8-r1/`。`detector-rk3588-int8.rknn` 为 `e2910ea33d5a7c5538a668e8abfce1104f6644d7e5163bcc61fd71a01b93f816`，`detector-manifest.json` 为 `b2c8a452a9e51ad5f8ae280375fee7a2fc216c58e5b01ffb594590f83285d790`，`road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`，`detector.conf` 为 `eecb2e91814579cd2fb63a832b3a12720c3347c38a89ac4f59fd0a1d5c5373f2`。同名 `A/comparison/*.json` 为 `8c7fa2444406ccf917341d9a6a6a4f9bc3380e104917a410b5e9cf5ebdc3109c`。旧模型合并后到候选的宏召回 51.56→74.74%，限 480 张参与筛选的自动标注裁剪。未单独验证电瓶车、真实空车和推车。
- `A/host-class-clicks/road3_click_probe`（`a3ee0febc296d6fd7a886b0d493eaae94e3a802417510fbdd4210633f9120062`）对 `A/recrop-v1` 的 1,482 个点选作原生初始化。旧九类原始框至 11s 640 INT8，换框对齐/低 IoU 314/27→534/40，未确认类别 499→158。预置压力门槛 0.70 得 450/18，未确认 426。不将此值设为默认。`A/initialization/yolo11s_refine-640-int8-r1.json` 含逐类计数。
- `A/host-simulator/road3_host_replay`（`432fda0390b9098b405fe8a74d955077911510b896b2f5330902356551e805fd`）与 `data/occ_video_1/1.mp4`（`eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`）十车实测初框、自动判类、相机关、固定延迟一帧。`A/rknn/yolo11s_refine-640-int8-r1/loop/report.json` 为 `f9ed89660835a8249f35875d839efc194a7c58bda13a5a602d908445a45c17d8`，`A/disjoint-v2/yolo11s_refine-640-int8-r1.json` 为 `78d98f436854121aefe4b75d842567fc85b1dfbd4ca3f485d1a3141985ff3e92`。可见平均 IoU 0.8304→0.8217，全遮挡采纳 18→25，异步请求 354→505（另各 10 次同步初始化）。相同请求比例下每帧工时最多增加 10% 需单次均值不超过原值 77.11%。未取得板端耗时。11s 512 两版本连续跟到邻车 73/72 帧。所有版本均未通过十车全套检查。
- `env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests` 默认沙箱回环 socket 受限，开放本机回环复测 258 passed，含合成浏览器测试。`ctest --test-dir "$A/host-road3-rider" --output-on-failure -j1` 为 x86 Debug 34/34。`bash -n rk3566/nanotrack_v3/scripts/verify_board.sh`、`git diff --check 8e327c65` 通过。主机使用 Toolkit2 内存图，未在真实 Runtime 加载新文件。未执行生产交叉编译或吊舱部署。

### Handoff

保持 VisDrone9 默认、现有控制授权与公共契约。建议协调对话仅登记本分支研发候选。首选进行对照的是 11s 640 INT8，另保留同源 FP16、11n 640 INT8 和 8n 640 FP16。暂缓 512 和骑行者量化损失超标的 8n INT8。没有可提交生产的三类模型。

1. `A/review-v1` 标定 0/300、冻结 0/600 人工完成。两组已分开，预测已缓存，未评分。按主机报告复核入口逐图审核后，仅用标定真值选择阈值，冻结集独立核验。重捕与遮挡另需连续帧检查。
2. 开发板恢复后由板端验证对话用本次锁定的独立包和交互式原生 Debug，分开做固定裁剪、异步跟踪、128 初框压力及逐车语义对照。关注新增 `car_003` 完全遮挡误采纳、车辆框偏大和跨目标风险。开发板验证前不交付交叉编译，吊舱安装和测试由人工执行。
3. 主机与工件目录均为本地，其他工作树须按 Git 提交和哈希消费。此前多次向协调对话发送提交号时客户端报告 `127.0.0.1:0/mcp` 传输失败，尚无接收确认。可从 `git log --reverse --format='%H %s' 8e327c65..codex/detector-road3-rk3588` 取得完整提交列表。

## 2026-12-19T00:13:02+08:00 · 八个精调 RKNN 导出及同源量化损失复核

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `7e34c7887c3c9964fa3f008d8828cf6d971ca30e`。本条提交用 `git log -1 --format=%H -S '八个精调 RKNN 导出及同源量化损失复核' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

三类调试包和同源 FP16/INT8 的完整路径、大小、哈希与诊断指标见[主机结果](../../rk3566/nanotrack_v3/docs/road3-host-results.md#rknn-转换和主机模拟结果)。按复现手册的第二阶段精调和转换重试执行 `road3.convert`，`--simulate 480 --probe "$A/host-debug/road3_decoder_probe" --unmasked "$A/unmasked"`，INT8 使用 `--ptq "$A/ptq-v2"`。用 `road3.evaluate --split proxy`、`road3.sensitivity`、`road3.clicks`、`road3.quantization`（含 `--check-only`）验算。下表路径依次为 `$A/predictions/<NAME>-plain-sim-v2.json` 和 `$A/quantization/<NAME>.json`。

- `yolo11s_refine-640-int8-r1` 的未遮罩报告 / 逐目标量化报告 SHA-256 为 `96e95dbda9caff8afb8b62501d94fd15ea7805eb9173611af28ad7a345b87c4e` / `913d43bd45805436a3e1418ee8a398eb767478969a851a50fffc021732c3fbe2`。
- `yolo11s_refine-512-int8` 的未遮罩报告 / 逐目标量化报告 SHA-256 为 `49471ba6d20eb88ff6db00f001eae974825722d640aa280a949f5fa38b59e42d` / `883a48ffc2d3a507757dc84174c3792f67194e7c9d412bdb3d7827c8655c6478`。
- `yolo11n_refine-640-int8` 的未遮罩报告 / 逐目标量化报告 SHA-256 为 `b4dad05b35c18bb4612eba2df2ffe941be933cdd56794654cad4d2f82a25547b` / `ed8a64d761b4143320cebab16ff81cf43b39f3311461ab22d3650e8e025699cc`。
- `yolov8n_refine_r1-640-int8` 的未遮罩报告 / 逐目标量化报告 SHA-256 为 `171fbb37f671a0d7577187c7a438e3b00e2dc496c19f2d94ebd18fbea9bfb3ca` / `b4bad0e1bd58efb6971c6417d1b4d7d41ac033b148e8fdcab015a2c419e7f2c8`。

- 11s 640 INT8 用 `$A/staged/yolo11s_refine-640-int8-r1/detector-rk3588-int8.rknn`（`e2910ea33d5a7c5538a668e8abfce1104f6644d7e5163bcc61fd71a01b93f816`）。480 张自动诊断上人/骑行者/车 R 为 70.26/72.55/81.41%，宏召回提高 23.18 个百分点，误报总数减少但骑行者、车辆增加。2,305 次原图裁剪中模拟点选正确/错误 496/70→837/92。所有候选默认阈值均增加错误数。8n INT8 骑行者净损失 3.05 个百分点，优先保留 8n FP16 对照。11n INT8 人员净损失 1.29 个百分点。
- 对 `$A/staged/*` 逐个执行 `road3.stage.stage(..., check_only=True)`，`staged-all.json` SHA-256 `6ef3a22e124807c42758b5fe518ee217927194e3ac42b314dac252cc2cfaef56`。运行 `$A/host-profile2/road3_engine_probe "$D/detector-manifest.json"`（探针 `1f3d4ac584167ab42991915f5a43d7ea7eb5449612d7fc846a942427c7472d47`）18 份均通过，`$A/profile2-18.txt` SHA-256 `c808b5426cefe053a7571f4a5e313a9c7b8aef1e77fa2cc3294ad5d743591d91`。桩不涉及真实 SDK 运行。
- 本批含历史中断及第一阶段工件，精调只认主机结果所列八行。旧模型来自相同归档 ONNX 的 Toolkit 内存重建，未在主机上加载部署用 RKNN 进行推理。

### Handoff

保持现有 VisDrone9 配置、公共契约和控制条件。11s 640 INT8 和 11n 640 INT8 尚需完成其余主机诊断与预测缓存。900 张人工复核尚未完成，开发板按用户要求暂离线。暂不具备板端或交叉编译交付依据。

## 2026-12-18T23:57:06+08:00 · 修正 MOT 零号轨迹的跨帧证据并复现历史索引

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `ae7632f5f2b15f2cbceb2ba2a26796a855056152`。本条提交用 `git log -1 --format=%H -S '修正 MOT 零号轨迹的跨帧证据并复现历史索引' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

新建 `road3.dataset` 默认使用真实的 VisDrone MOT 编号 0 作跨帧关联，负号无效。老 `report.json` 未声明 `mot_track_zero` 时复用旧行为。本轮训练和量化不变。历史重建命令加 `--legacy-positive-tracks`。固定 ROI 比较脚本见复现文档的 MOT 轨迹编号核查。

- `$A/mot-track-zero.json` SHA-256 `2d71b128a9f095935c2a867235bac15c28d579c322eeb5e6bf6505da3fcf503b`。教师过滤前 1,271 个 MOT 训练裁剪中新增 5 个骑行者建议框，另 1 个仅更改遮罩。2 个涉及量化，原像素不变。188 个 MOT 诊断图中 1 个变化。标定/冻结原 ROI 53/150 个 MOT 裁剪未变。不外推到重新抽样。
- `$P -m road3.subgroups --root "$A" --data /home/u20/dataset --out "$A/proxy-subgroups.json" --check-only` 恢复历史结果 57/84/5，SHA-256 `8fac89c516c5a81b5c1b4e300684a42e402e33e53826cc53f47513914c54fc14`。`$P -m road3.mot prepare --root "$A" --data /home/u20/dataset --out "$A/mot-v2" --include-partial --check-only` 保持 1,524 个裁剪，189/34/285 条人/骑行者/车轨迹，索引 `bb3dfae0f1f74f89d70e7da9f28a95784d6dd2e57f984990d144639c0cf9723b`。`$P -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 257 通过，1 跳过。

### Handoff

请保留本轮历史标签版本和现用九类契约。下一步完成三类模型量化和模拟链路汇总，待真实人工复核、同板耗时及身份回归。主机模拟无法确认板端性能或吊舱验收。协调消息接口上次仍不可达。

## 2026-12-18T23:30:32+08:00 · 改善小目标复核并核对四组 ONNX 的初始框影响

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `a2d331c7c3a40413c367ac0a8739e3e14a05c476`。本条提交用 `git log -1 --format=%H -S '改善小目标复核并核对四组 ONNX 的初始框影响' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 用 `read_index(A/'review-v1', split, images=True)` 核验 300 + 600 图及索引。`A/review-v1/{selection.json,calibration.jsonl,frozen.jsonl}` SHA-256 依次为 `547a5e420237a0cb16940fdaaa499cc28400aa3bccf5ddcd40ec0d0eaea75389`、`4b72f54728bdd1a82d65592a884cae7158b93eaaebbc69e94c8cfbb7f95ac122`、`5f678bfe459d24c4fde9059ee97c5cc1671c63d25556f4b1d0296890d1e8f0b7`。自动建议中 1,922/4,767 个人框短边小于 16px，最密一张 130 框。只统计预标分布，没有对未锁的真值计分。人审 0/300、0/600。
- `ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_review.py` 合成样本 11 passed。验证按框定位、放大 4 倍、平移后新增框坐标及已有框不变、全图、滚轮、取消切图后保持分集和 1 起始序号、保存和重载。未写入真实复核记录。运行入口见[主机结果](../../rk3566/nanotrack_v3/docs/road3-host-results.md)。
- `road3.replay` 及 `--check-only`、`road3.comparison` 及 `--check-only` 完成 11n ONNX 组，模型哈希 `b4d166fb48cd933f597843cc82c58c61b8f306752c9f4145d46b00edb9bc7b17`，`A/comparison/yolo11n_refine-640-onnx.json` 为 `6e118fc39fe63a6a8824ed82ab4da84569bf43101f5663e114ad1d81f34c22c7`。按手册 `road3.disjoint` 复查 8 种回放。`auto-seed` 相机运动关、固定 1 帧返回，11n 非初始化检测 504/2700，旧 350/2700；双方固定类别 2 且保留实测初框时 506 对 508。四组新 ONNX 使用居中 128 初框时 10 辆车均未采用检测框，均有 355 个完全可见却接受零重叠框的观测。实测初框时四组均为 0。其余模拟器后续结果待复核。

### Handoff

预标统计不替代人工确认。现阶段仅训练研发与主机诊断，未改公共契约、默认算法或板端结论。

## 2026-12-18T23:20:20+08:00 · 复算 YOLO11m 通用预训练权重的离线参考

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `30608ca172dbaa6c538fed147414bc6cf397b983`。本条提交用 `git log -1 --format=%H -S '复算 YOLO11m 通用预训练权重的离线参考' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 执行 `road3.teacher --root "$A" --out "$A/teacher-unmasked.json"`，再以 `--check-only` 重新推理得到一致报告 `9b8d39391a4268b9782bb6bfe5e45ba10e9f6a1bc5f13b0a0e8d18f70db3dde6`。`A/weights/yolo11m.pt` 为 `d5ffc1a674953a08e11a8d21e022781b1b23a19b730afc309290bd9fb5305b95`，`A/unmasked/proxy.jsonl` 为 `388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab`。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 255 passed / 1 skipped。
- RTX 2060、torch 2.4.0+cu121、FP16、640、batch 4。按得分最高的 COCO 类别保留六类并按旧基线关联。480 个裁剪上人/骑/车召回 41.37/25.68/63.25%，单独看 32–160 像素为 76.36/36.68/74.64%，误报 125/百次。骑行者假阳性 37，优先尺寸检出 84/229。11s 640 INT8 模拟同口径为 251、194/229。未用此跨后端比较做模型验收。详见[主机结果](../../rk3566/nanotrack_v3/docs/road3-host-results.md)。
- 尚待全部模拟回放及证据复核。人工标签未锁，开发板离线。

### Handoff

YOLO11m 仅为离线辅助模型。无新增板端依赖，无需更新公共契约。

## 2026-12-18T23:13:56+08:00 · 核对量化实际场景及源数据分区

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `1a23cb72aa3ea1f3b736fd8edd9022315cb20fd5`。本条提交用 `git log -1 --format=%H -S '核对量化实际场景及源数据分区' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 执行 `road3.attributes --root "$A" --data /home/u20/dataset --out "$A/ptq-attributes.json"`，再以 `--check-only` 重算成功。A/audit-v2.json `0088cb89fac1daa65a2252824289e3693301cc7774d37acb83585ed412c7ecb4`，A/data-v2/train.jsonl `2211c0fddffc5f36b6d9f7f3a835a51be0ee97b8f394456a8e59abf4d03a86e5`，A/ptq-v2/samples.jsonl `5ca3fcd29353045fb15491d338884e96d952778d324856e2b2add123ce91477c`。输出 `71023e705082a1a107ae595542b8313c011e07b517f0c3f5bc2dab9cc573af6c`，逐文件列出属性来源及哈希。量化选样与已转模型均未变。
- 1,000 个 PTQ 裁剪来自 VisDrone DET 625、MOT 242、LaSOT 65、UAV123 35、UAVDT 33。150 个裁剪没有自动标注目标。VisDrone 可查到主目标的 708 个中，353 个未遮挡、306 个标 1、49 个标 2。人、骑、车自动框短边 96–160 px 仅 12、24、240 个。UAVDT 的 M_attr 文件记录 20 个白天、10 个夜间、3 个雾天。夜间为车辆样本，没有独立的夜间骑行者结论。
- 项目补充数据仅进训练，UAVDT 自身 test 文件夹下的属性对应 16 段视频、89 张训练图，其中 11 张进入 PTQ。项目人工评测集不含任何 UAVDT 图。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 为 253 passed / 1 skipped。
- 同期 `road3.quantization --tag yolo11s_refine-640 --retry 1` 复核主候选。`A/staged/yolo11s_refine-640-int8-r1/detector-rk3588-int8.rknn` 为 `e2910ea33d5a7c5538a668e8abfce1104f6644d7e5163bcc61fd71a01b93f816`，同目录清单 `b2c8a452a9e51ad5f8ae280375fee7a2fc216c58e5b01ffb594590f83285d790`。`A/predictions/yolo11s_refine-640-int8-r1-plain-sim-v2.json` 为 `96e95dbda9caff8afb8b62501d94fd15ea7805eb9173611af28ad7a345b87c4e`，`A/quantization/yolo11s_refine-640-int8-r1.json` 为 `913d43bd45805436a3e1418ee8a398eb767478969a851a50fffc021732c3fbe2`。Toolkit 内存模拟骑行者 448→452，失 8 增 12，32–160px 失 1 增 5，默认 128 居中误选 92 对旧 70。
- 11s 512 INT8 `A/rknn/yolo11s_refine-512-int8/loop/report.json` 为 `c8d89f665f28caaa5e7bbb57445f879f6142aaacae6289503dbeb45b2e900839`。`road3.disjoint` 及 `--check-only` 输出 `A/disjoint-v2/yolo11s_refine-512-int8.json` 为 `87d2ae650f424cdfc8ae3fa0763e1d8b0e44605d7d25ae302b4615b795b2a1c1`。car_004 144–215 帧接受了与原车不重叠且与 car_003 平均 IoU 0.8593 的 72 个观测。全部 control_valid，无重捕事件，无硬件输出。模型身份见上条。

### Handoff

继续完成主机对照。评测应排除已参与训练的外部来源，勿引用 UAVDT 官方 test 为独立证据。512 的串车风险在两种精度下均出现，请保持旧模型和授权条件，暂无公共契约变更。

## 2026-12-18T22:55:21+08:00 · 按同一实例复核两组 INT8 的得失

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `699937d80079f3b8b0b92e8eb9eaaa274c439f55`。本条提交用 `git log -1 --format=%H -S '按同一实例复核两组 INT8 的得失' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 新增 `road3.quantization`。按复现文档的命令分别指定 `--tag yolo11s_refine-512` 与 `--tag yolov8n_refine_r1-640`，不传 `--retry`，输出为 `A/quantization/<TAG>-int8.json`。两者 `--check-only` 退出 0。`A/unmasked/proxy.jsonl` SHA-256 `388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab`。逐图匹配复现了 `A/predictions/<TAG>-int8-plain-sim-v2.json` 的默认命中数，原报告哈希按上述顺序为 `49471ba6d20eb88ff6db00f001eae974825722d640aa280a949f5fa38b59e42d` 和 `171fbb37f671a0d7577187c7a438e3b00e2dc496c19f2d94ebd18fbea9bfb3ca`。
- `A/rknn/<TAG>-int8/detector-rk3588-int8.rknn` 及同目录 `detector-manifest.json`。11s 512 为 `0429851b3f5a561c324cf7f65ceb49409f296c476d81309539cc6d5d576b074a` 和 `e6b478b52bd347317e65efb510746b2d2ce6d4f44f79fd89aafed82b956c7528`。8n 640 为 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0` 和 `ba08bb997ddc6b03c3679af1a7d48d2f7451b6b0e61ae37cb8c8b8dfbfb2d339`。同源 11s 512 FP16 为 `A/rknn/yolo11s_refine-512-fp16/detector-rk3588-fp16.rknn`，`8f3372f91e7efa2e63113eaec23a8e72138473b44236d4b44268eeb06f1f6d99`，清单 `f0025dbac617515cff3f0fc785d248647c2cd4b4d62c06cb2f70fe20683f62d1`。8n FP16 见上次记录。
- `A/quantization/yolo11s_refine-512-int8.json` 为 `883a48ffc2d3a507757dc84174c3792f67194e7c9d412bdb3d7827c8655c6478`。骑行者两侧均命中 437/623，共同 422，失去 15，新增 15。
- `A/quantization/yolov8n_refine_r1-640-int8.json` 为 `b4bad0e1bd58efb6971c6417d1b4d7d41ac033b148e8fdcab015a2c419e7f2c8`。433→414，损失 3.05 个百分点。失去 23，新增 4。短边不足 32 像素失 18 增 4，32–160 失 5 增 0。失去的 23 个中有 17 个仍有低分匹配（9 个在 [0.20,0.25)），5 个有高分异类重叠，1 个同类达分框 IoU 介于 0.40–0.50。无法证明具体量化层或真实场景误差。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 为 251 passed / 1 skipped。

### Handoff

8n INT8 在此自动标注诊断集的骑行者量化损失超过 2 个百分点，暂保留同源 FP16 对照。继续 11s 640 与 11n 的配对、所有候选闭环与缓存核验。阈值不变，非板端结论，无需改公共契约。

## 2026-12-18T22:32:05+08:00 · 三种结构均已完成两阶段训练和四组浮点图对照

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `ccf8f357fe4d84d9a24fbbb92dd38091a27a3a27`。本条提交用 `git log -1 --format=%H -S '三种结构均已完成两阶段训练和四组浮点图对照' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 新增[主机结果](../../rk3566/nanotrack_v3/docs/road3-host-results.md)，包含四组实际权重与 ONNX 哈希、训练口径、召回率、精确率和默认点选风险。四组 PT 和图复验 SHA-256 均与 export.json 一致，C++ 64 张匹配框分别 611、618、560、583。GT 仍为自动标注，参与选权重，未用人工冻结集。
- `road3.train --data "$A/data-v2" --out "$A/runs/yolo11n_refine" --model "$A/runs/yolo11n_screen/weights/last.pt" --epochs 90 --patience 90 --lr .00035 --warmup-bias-lr 0 --batch 8`。训练源 `6a6bc752dc78af818d322af64676d1142a027ad3`。起始权重 `46bf7072846df0357cfb0ca7feee8ae2695030d55aeab61156537ff9eb9fb258`。`A/runs/yolo11n_refine/completed.json` SHA-256 `d5574add7638c995905d8612eefde9521d2acc5da81b6de24a02ac470ca5516d`，退出 0。`road3.select --run "$A/runs/yolo11n_refine" --dataset "$A/data-v2" --unmasked "$A/unmasked" --legacy "$A/predictions/legacy-unmasked" --out "$A/selection/yolo11n_refine.json" --device cuda:0 --batch 8`，20 份权重选中 epoch65.pt，选择清单 `2c9d906e00fc9fd4e752560f19055b65a7592d3b8259bd3a0c1a0a90f3af8821`。
- `road3.export --side 640 --count 64`，`road3.decoder --samples 64` 和 `road3.evaluate --split proxy` 详见复现手册。A/onnx/yolo11n_refine-640/export.json `b505158ed89080490285eb459445e5ccf34e094b05ba6f5c17d6168e0ba976f7`，A/predictions/yolo11n_refine-640-cpp.json `c1960c6fbbf9925b3c22c760abbe34df56131e4850ff70d07a4a9f9aa00ac686`，A/predictions/yolo11n_refine-640-plain-v2.json `9d73b4a3cabff8de739ef355bf76717b968fbe6a80252d196e50018c916682a2`，召回 65.47/67.90/78.97%，809 对 77 错。
- `road3.report`、`road3.comparison` 和 `--check-only`、`road3.live` 核对三组 FP16 主机内存模拟。A/comparison/yolo11s_refine-640-fp16-r1.json `c8cb0e36e81910376596c013777fb9d4df8f55f3d431719c71440777181828e9`，yolo11s_refine-512-fp16.json `d1dbadd8fec28556099b2194a37e05f73560486507b009638192a922f1b12590`，yolov8n_refine_r1-640-fp16.json `e997d532e17e4edd8116b262f5c233cf8f7f26c721448f204701387b7fc288fb`。三组默认 128 居中误选 100/90/81 对旧 70。十车动态请求含初始 504/530/522，非初始 494/520/512 对旧 354。
- A/rknn/yolo11s_refine-640-fp16-r1/detector-rk3588-fp16.rknn `8d5955b8991cbdd2485d0c9b999ad12e22af4c40078e7cd3cf7414722045748a`，同目录 detector-manifest.json `b471ba8e7668a91721f6a96fcbdd522d4f1fdfe0051fd8066e43af925c421549`。A/rknn/yolov8n_refine_r1-640-fp16/detector-rk3588-fp16.rknn `c77d868876c63f5e092fad99c495506e352aec2ee0cec06ab58c35782137a8dc`，清单 `4ea5c991f24c3d6b7db729b1744edb26af18a69426eb2db569c23c3a66b50ed3`。类别文件 road3.txt 均 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。

### Handoff

继续 11n 后续回放及四组同源 INT8 复核。候选和初始确认仍为 0.25/0.50，不能以自动标签调出的阈值作为实装配置。真实人审尚待完成，开发板离线。当前无需改公共契约、交叉编译或上吊舱。

## 2026-12-18T21:31:49+08:00 · 首帧和后续交换后端定位 11s 512 的串车风险

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `de77df943794f837ba45cb2116ba804ce88d33bb`。本条提交用 `git log -1 --format=%H -S '首帧和后续交换后端定位 11s 512 的串车风险' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 在上一条的 `car_004`、初框、探针、原始图和模型身份上执行复现文档 `road3.crossover`，同一主机可执行文件和 ORT 1.23.2，四组均走同一通信、解码和跟踪路径。A/onnx/yolo11s_refine-512/detector.onnx SHA-256 `5085528cb05a7b53ae23bf1821aab84bba18c0c8559c45fb4f0d019d9c67e995`，A/host-simulator/road3_host_replay `432fda0390b9098b405fe8a74d955077911510b896b2f5330902356551e805fd`。内存重建 FP16，未加载导出的 RKNN 文件推理。四组输出 A/crossover-2/{onnx,fp16}_{onnx,fp16}/car_004，A/crossover-2/report.json `d54a9b863a258206de079dc1a98fcaf4bad68e67a9cba1cf78abefc698da332f`，`--check-only` 通过。两次独立运行四组结果相符，第一次 A/crossover-1/report.json `802ef079552a9ad086919a302e69f670ff3ea2bb9ab8ccd5a585267c79cd286f`。
- 纯 ONNX 和纯 FP16 复现各自跟踪记录的关键字段，纯 FP16 的 70 个请求与原记录哈希完全一致。两个交叉组都能在后续相同像素上校验所用后端。首帧 ONNX 后接 ONNX、FP16 分别为全可见平均跟踪 IoU 0.83365、0.83333，均在内部 144 帧重捕原车。首帧 FP16 后接 ONNX、FP16 分别为 0.48655、0.48660，均在 143–215 帧误跟 car_003，73 帧中没有重捕事件。四组均未通过既有跟踪评测器全部检查。
- `road3.crossover --inspect 0 139 142 --probe "$A/host-debug/road3_decoder_probe"`，探针 `f7bd9a82d20a6d95945c5b12c35aca1f2f6d3a9a3e6c3083fb8958643b1a799a`。A/crossover-guard-r2/report.json `0cfd67cfa6fd01c22b5d352162b4fcca02b8f9756afa59c723d206244ca3b17c`。三次输入和输出张量均复现，C++ 45 框最大坐标差 0.000077 px。139 和 142 两次 car_004 同类框分数为 0.753418/0.670410，IoU 0.723/0.760。car_003 为 0.443604/0.635742，IoU 0.653/0.785。140 和 143 的 `guard_best_confidence` 与邻车分数一致，所记来源 IoU 为对跟踪观测的重叠。原车两帧均有较高分候选。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 248 passed, 1 skipped。

### Handoff

该例支持首帧检测差异会经跟踪状态放大的判断，不证明某个坐标、模型层或置信度是唯一原因。建议跟踪任务在同一场景复查起框细微扰动、遮挡后原目标与邻车的轨迹和身份约束。不能用最高检测分直接重捕。保留上条暂缓意见、旧模型和公共契约，继续其他主机对照，人工标定及板端仍待验证。

## 2026-12-18T21:09:58+08:00 · 逐帧排查被接受的错误观测和邻车重叠

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `0486b8713690cf34a061c0710a16ea5856e4c30d`。本条提交用 `git log -1 --format=%H -S '逐帧排查被接受的错误观测和邻车重叠' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 为 242 passed, 1 skipped。`python -m road3.disjoint` 生成后用 `--check-only` 核对 A/disjoint-v2 下 29 份十车记录（24 组原 ONNX、3 组 Toolkit2 模拟、2 组相同 ORT 复跑）。A/vehicle-v1/trace.jsonl SHA-256 `d7bd27b9757386b3e145b739aa79bb27341f766e0e0a2e4f3c3319b6154d3ece`。全可见、实测真值、接受且观测有效时，额外检查跟踪框与同帧其余车辆的 IoU。全遮挡、出视野、部分遮挡不参与上述 IoU。
- D=A/rknn/yolo11s_refine-512-fp16。D/detector-rk3588-fp16.rknn `8f3372f91e7efa2e63113eaec23a8e72138473b44236d4b44268eeb06f1f6d99`，D/detector-manifest.json `f0025dbac617515cff3f0fc785d248647c2cd4b4d62c06cb2f70fe20683f62d1`，D/road3.txt `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。D/loop/report.json `1fc27267cf734ee5ddeac20f4a129ae7858720886a937309f3f3af0f31f460b4`，D/loop/car_004/frames.csv `1fd7332c6b7897a1704cb0b9cbf1abdc5d91122cfc6ebdce96ace776991ddca8`，A/disjoint-v2/yolo11s_refine-512-fp16.json `192a2699cb1b215d08a1a28bab9a21dd364814fe1d6dce245a39fa5c9723aa8a`。
- 主机实测初框、自动类别、相机运动关、固定延迟 1 帧，以下为从 0 起计的内部 frame_id。该模拟中 car_004 在 133–136 全遮挡，133/134 仍接受观测。139→140 和 142→143 疑似复核命中，143 记录 SUSPICION_CLEARED。143–215 共 73 帧均接受有效观测、control_valid=1、reacquired=0、motion_control_authorized=0。跟踪框与 car_004 真值 IoU 全为 0，与 car_003 最低 0.624、均值 0.855。控制框与原目标中心相距平均 75.39 px，最大 78.97 px。216 再次疑似。复核一致性不足以证明身份，单查重捕标志会漏掉这类错误。
- 复现文档 `road3.replay` + `--check-only`，A/host-simulator/road3_host_replay `432fda0390b9098b405fe8a74d955077911510b896b2f5330902356551e805fd`，统一 ORT 1.23.2 重放旧模型与 11s 512 ONNX。A/closed-loop/ort123-yolo11s_refine-512-d1/car_004/frames.csv `fb810b3bf347625b0b522240dffce91b4c4ba56f11b32d0c33ac7d31d813562d`，A/disjoint-v2/ort123-yolo11s_refine-512-d1.json `5c0ef20b670207664c1395e3fd60b9d1f3555cb5d4fe1db2bf9dabe22f25afd2`。该车 ONNX 的 271 帧跟踪坐标和关键标志与 ORT 1.19.2 一致，144 重捕 IoU 0.721。与同一程序 ORT 1.23.2 的 512 FP16 模拟相比，第 1 帧跟踪横坐标已不同，133 开始接受标志不同。此对照没有锁定误差的唯一来源。同场景 512 ONNX、640 FP16 和旧模拟均无上述 0 交集接受帧。

### Handoff

暂缓 11s 512 FP16。建议跟踪任务复查疑似复核前的身份依据，协调方在后续评审中同时检查错误观测连续段和误重捕。保留原控制策略、旧模型与公共契约，未向硬件输出指令。只完成上述主机回放，训练、其余转换和对比仍在进行，人工标定、冻结测试及板端均未验收。

## 2026-12-18T19:43:55+08:00 · 固定主机模型对照与原生点选复算

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `6a6bc752dc78af818d322af64676d1142a027ad3`。本条提交用 `git log -1 --format=%H -S '固定主机模型对照与原生点选复算' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.comparison --root "$A" --tag yolo11s_refine-640 --precision onnx --out "$A/comparison/yolo11s_refine-640-onnx.json"` 及追加 `--check-only` 均完成，SHA-256 `44349e2c568fbe53dc5f9f3cd75f709df28d7687798b66387eff88530f13bc13`。包括训练和转换证据指纹、原像素自动标签、C++ 原生点选、车辆几何、MOT 及十车相同实测初框的异步检测频率。主机非初始化请求旧 350、新 510，若同比例延续，单次均值最多为旧版的 75.49% 才能满足每帧预算。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 233 passed / 1 skipped。
- `A/rknn/yolo11s_refine-640-fp16-r1/{simulator,unmasked}/raw.jsonl` 对照重建前两份完整的 480 张自动样本，逐文件 SHA-256 相同，主机 C++ 命中对齐 5227、6409，最大坐标差均 <0.0001 像素。重试的十车、MOT 等仍需独立验证。
- 8n `A/onnx/yolov8n_refine_r1-640/detector.onnx` 为 `62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac`。固定 64 张 PT/ONNX/C++ 均 560 框，PT/ONNX 最大 XYWH 差 0.00675 像素以内。`A/native-clicks/yolov8n_refine_r1-640.json` SHA-256 `b53a0626f8f85f263a559b17b57af522d08dc5313b4b0cc30b3c49b0a6966846`，1482 次原生点选，默认 530/45，预设 0.70 压测 468/25（采用框 IoU≥0.5 / <0.5）。旧模型为 315/27。`train_refine yolo11n yolo11n_screen last.pt 90` 训练已启动，首轮权重 `46bf7072846df0357cfb0ca7feee8ae2695030d55aeab61156537ff9eb9fb258`。

### Handoff

自动点选提示应优先复核确认阈值与实际请求比例，不能据此改默认阈值。下一步完成精调、两精度转换与 `comparison` 复核矩阵。保持现有模型和公共契约。

## 2026-12-18T19:29:36+08:00 · 隔离重复转换与 8n 中断续训复核

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `062b08f6d5acca03092397985cdf0a79ac2c6ba8`。本条提交用 `git log -1 --format=%H -S '隔离重复转换与 8n 中断续训复核' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 两项长任务收到 SIGTERM（退出 143，原因未确认）。`A/runs/yolov8n_refine` 训练到 86/90，`weights/last.pt` SHA-256 `8e0552345e0891da9015d788b862fa5ba3940b574b75a1a259620b62f6a87314`。以 `road3.train --resume` 续入 `A/runs/yolov8n_refine_r1`，核对继承的检查点与原始逐轮记录，完成至 90/90。`completed.json` `49cfb375db3244fe793678d45ebb291ea305f989e18c10f4d9c716ddb4c63e84`，`checkpoint.finished` 核对 20 个权重。原精调代码 `e50a6966059388c86c6eb15003bd7abffaaa16bc`，续跑 `062b08f6d5acca03092397985cdf0a79ac2c6ba8`。
- `A/rknn/yolo11s_refine-640-fp16`（`f73236649ed21d74a7d6550fccc287de8cff43f8403cfd3be446e8f0f0256498`）在 MOT 内存模拟中断。旧产物及旧报告保留原路径，已有的闭环仅属于该次转换。相同 ONNX 重建到 `A/rknn/yolo11s_refine-640-fp16-r1`，`detector-rk3588-fp16.rknn` SHA-256 `8d5955b8991cbdd2485d0c9b999ad12e22af4c40078e7cd3cf7414722045748a`、`detector-manifest.json` `b471ba8e7668a91721f6a96fcbdd522d4f1fdfe0051fd8066e43af925c421549`、`road3.txt` `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。`A/staged/yolo11s_refine-640-fp16-r1` 主机 `stage --check-only`、`test_detector_profile` 和 `road3_engine_probe` 9 项通过。新模拟进行中，`road3.report --retry 1` 将配对两次精度的同号重试，禁止回退或混用。修复单独请求缓存或 MOT 时遗漏模拟的问题。
- `A/verified/yolo11s_refine-512-onnx.json`、`…-onnx-cache.json` 用 `road3.report.verify/check_cache` 复算一致，SHA-256 `bdd97c18e8eecaa16361d0e7a77bcb1cd8d6f533b6ce3e499019ae3135aa2b3f` / `dd92b79321cef2b526efc981757e70b682b63cc6368ba07ca16b78ed8680b3fb`。默认 1482 次重新裁剪并按原类别实际初始化，ONNX 旧 315/27、11s 640 532/41、512 542/36（被采用且 IoU≥0.5/被采用且 IoU<0.5，不要求同类）。MOT 512 三类全可见命中 397/423、8/8、606/615，骑行者仅 2 条三次均可见轨迹。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 230 passed / 1 skipped。
- `road3.select --run "$A/runs/yolov8n_refine_r1" --dataset "$A/data-v2" --unmasked "$A/unmasked" --legacy "$A/predictions/legacy-unmasked" --out "$A/selection/yolov8n_refine_r1.json" --device cuda:0 --batch 8` 选中 `weights/epoch70.pt`（第二阶段第 71 轮），SHA-256 `9ff6984eceef8f402d3858eabeff9c5ece92713a76f841d76f121953fa3ad3df`，选择文件 SHA-256 `dc5361c599c07396cab3015873d3caaccbbd058f967bfad9d7e8c70dd054a3db`。原像素代理召回 65.02/69.50/79.63%，32–160 像素 87.68/84.28/82.86%，224.58 FP/百张，居中点选 846 对 82 错。20 个检查点最少也有 80 错，超出旧模型的 67。

### Handoff

8n 暂作保底对照。11s 640 FP16 首次工件仅用于历史诊断，完整链路候选从本次 `-r1` 起复核。下一步为 11n 第二阶段、同源 PT/ONNX/Toolkit 比对和主机回放。暂不要求协调对话变更契约。

## 2026-12-18T19:18:50+08:00 · 人审标定到独立调试包的身份校验

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `ed542d5528eee3db8f8289bcb19e22f024ecb77d`。本条提交用 `git log -1 --format=%H -S '人审标定到独立调试包的身份校验' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.stage --review-root … --calibration … --click-probe …` 和 `--check-only` 都会重放人审标定并比对 C++ 选择。INT8 需要成对 FP16。候选和初始化阈值进入新清单，重捕额外门槛不变。`road3.concurrent board` 另需传主机已核对的清单 SHA-256。固定 ROI 和所有默认包保持原身份。
- `.venvs/yolov8-visdrone/bin/python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests`（解释器在主仓库）229 passed / 1 skipped。另设 `ROAD3_BROWSER_TEST=1` 的人审套件 11 passed。`git diff --check` 通过。
- 反例用 `A/predictions/yolo11s_refine-640-plain-v2.json`（SHA-256 `ed9a1c53c76d9ba17e679d2d68f6fc7d77ff7616e97ad62941590e7ed405103c`）给 `A/rknn/yolo11s_refine-640-fp16` 打包，被 `expected a replayable calibration report` 拒绝，未建输出目录。
- 独立临时合成夹具执行 `review.freeze → evaluate.measure → stage.stage → stage.stage(check_only=True)`，使用首轮 `A/rknn/yolo11s_screen_r1-640-{int8,fp16}` 与 `A/rknn/legacy-cache` 绑定合成预测。900 个合成点选无分歧，候选 0.28/0.25/0.25 可加载，模拟接口 8 项通过。探针 `A/host-class-clicks/road3_click_probe` SHA-256 `a3ee0febc296d6fd7a886b0d493eaae94e3a802417510fbdd4210633f9120062`、`A/host-profile2/road3_engine_probe` `1f3d4ac584167ab42991915f5a43d7ea7eb5449612d7fc846a942427c7472d47`。夹具未进入正式目录，数字不作阈值推荐或识别性能证据。

### Handoff

真实审核 `A/review-v1` 仍为 0/300、0/600。当前没有经人审标定的候选，没有在板测试。继续 120 轮对照和主机工具链，不请求修改契约。

## 2026-12-18T19:02:25+08:00 · 三类骑行者的真实运行时逻辑和旧类兼容回归

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `cf03c334acbca1a4797db20ae82cdbf62081cad7`。本条提交用 `git log -1 --format=%H -S '三类骑行者的真实运行时逻辑和旧类兼容回归' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 在 `test_long_term_runtime` 复用正常初始化、疑似复核路径，单测使用模拟观测。确认门槛等值时保留 UNKNOWN，单一可靠骑行者整体框可初始化，重叠且分数 >0.50 的人体即使没到自己的确认门槛也阻止换框。仅有检测未获得跟踪验证时不得授权控制或报重捕。相同的 ID 1 在三类中可参与两次新鲜复核，在旧九类中保持自行车的原语义。
- `cmake -S rk3566/nanotrack_v3 -B $A/host-road3-rider -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-Werror=switch -DENABLE_RKNN_RUNTIME=OFF -DBUILD_TESTING=ON -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR=/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122`，先构建并单测 `test_long_term_runtime`，再 `cmake --build "$A/host-road3-rider" -j2`、`ctest --test-dir "$A/host-road3-rider" --output-on-failure`，x86 Debug 34/34。`A/host-road3-rider/test_long_term_runtime`（`4b055cce91e43a9b54877d8636a58588ff642ba435f6f5c123e04d4022161a51`）、`full-ctest.log`（`b6d08d0ab3acbfc075937b6a009ebb1b06b2a5ab89a7a808bb3d5708ae65d083`）。
- 11s 精调同一 `epoch85.pt`，按文档“第二阶段精调、导出与复算”`road3.export --side 512 --count 64`、`road3.decoder --samples 64`，`A/onnx/yolo11s_refine-512/detector.onnx` SHA-256 `5085528cb05a7b53ae23bf1821aab84bba18c0c8559c45fb4f0d019d9c67e995`。PT 对 ONNX 匹配 618/618。`road3.predict` 和 `road3.evaluate` 在未遮罩自动 proxy 上的 `A/predictions/yolo11s_refine-512-plain-v2.json`（`8d27b9a763e82735e2c0f3f073974c05aa5cd72bf549126b325baf71a67347a9`）显示召回 67.02/70.14/80.33%，重点尺寸 88.08/82.10/84.00%，模拟点选正确/错误采用 838/92。与精调 640 的 836/100 相比错误较少，仍高于旧 ONNX 合类的 496/67。

### Handoff

单测仅验证实现，无法证明真实骑行者识别、点选或重捕。继续核对 512、轻量候选与量化，默认门槛和公共契约保持不变。

## 2026-12-18T18:55:21+08:00 · 区分起框替换、类别确立和后续异步检测负担

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `abc8f80b503e81c9304f1a8c30bf7d15f1148145`。本条提交用 `git log -1 --format=%H -S '区分起框替换、类别确立和后续异步检测负担' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 按文档“分开比较初始框、类别和请求频率”`cmake -S rk3566/nanotrack_v3/tools/road3_host -B "$A/host-isolate" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-Werror=switch`，`cmake --build "$A/host-isolate" --target road3_host_replay -j2`。二进制 `63fa5d67647c450bd0119e3cacb905c5755aadcf8f1dd48a93658cfb4bd213da`。同一 `data/occ_video_1/1.mp4`，旧九类 ONNX `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8` 和 `A/onnx/yolo11s_refine-640/detector.onnx`（`a18fb223f48ecc4fbf195067d4548374088c0b97582826a2908d385c780b1001`），两者均配套原浮点包检查身份。
- `road3.replay --camera-off --delay 1` 加默认、`--isolate keep-seed`、`--isolate fixed-car` 三种初始化各跑两模型十车，所有结果逐项 `--check-only` 成功。`A/closed-loop/{auto-seed,keep-seed,fixed-car}-{legacy,yolo11s_refine-640}-d1/report.json` 与二进制哈希见 `A/isolate-11s640.sha256`（`c7389a9e3112db02d5a92f6fdf328b191da331cf9e74d933853556b6f8f9122b`，`sha256sum -c --quiet` 成功）。第一组各自重现之前 `off` 汇总，旧和新的 2,491 个完全可见框平均 IoU 分别为 0.8302→0.8111、0.8408→0.8618、0.8749→0.8618。三组隐藏时接受观测分别 20→20、18→12、12→12。第一组新增 `car_003` 150–160 共 11 帧接受但 IoU<0.45，保留原实测框后该现象消失。这两组都能确认该车类别。同一实测初框及固定类别时新模型仍新增 `car_002` 预测连续性失败。
- 核对请求用途、帧号、交付间隔及提交数。2,700 非初始化帧上三组异步请求分别 350→510、349→489、508→489。默认旧模型 `car_003/004/009` 未确认类别且后续零请求，候选确认后分别 61/54/45 次。若板端默认请求比也为 510/350，满足每帧工作量增幅 ≤10% 需要单次均值 ≤旧的 75.49%。这是估算，客观限制仍要按同板输入实测。对照模式只在 x86 回放内启用。
- 同期 `road3.live` 重算 `A/rknn/yolo11s_refine-640-fp16/loop/report.json`（`793a477fa89ef55c53f9e8cb5b9b0fcb15e567a5f32e607989de4358910bb6a7`）成功，504 次输入像素核对。Toolkit2 内存模拟配 ONNX 跟踪，旧模型同后端 `A/rknn/legacy-loop/loop/report.json`（`ad81353522d465d0a53b25a76aa21a2d5f926403fe844601051449cd20e6dbfe`）。去初始化异步 354→494，IoU 0.8304→0.8206，隐藏观测 18→23。新模型 7 个重捕事件中 `car_002` 第 229 帧部分遮挡，无可见 IoU。两者各 0/10 通过已有全门槛。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 228 passed / 1 skipped。

### Handoff

初始化类别、是否采用检测框、后续检测质量需要分别验收。实测框对照不能代表 128 点选。继续精调、模拟及多模型配对，暂不更改控制、默认模型和公共契约。

## 2026-12-18T18:07:53+08:00 · 真实视频入口与浮点端口兼容性核对

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `5f826340772c81c429f35c03c2ec043ce3da73f4`。本条提交用 `git log -1 --format=%H -S '真实视频入口与浮点端口兼容性核对' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 使用文档“主机视频入口和板端日志校验”的命令，在 `$A/host-cli2` 编译 `-DROAD3_HOST_CLI=ON`。运行 `road3_host_cli` 的真实 `src/main.cpp` 视频入口、异步线程、x86 ONNX 桥接。程序 `ef22af21060fc7f914445b62495d0d804a6223a097f9aebb00abb93196f77359`。`$A/host-cli2.sha256` 为 `5c8fb197edd549b4120e4d6241586d26c3b70ccec0bad4b94f01fa0ea98a08a2`，在 A 内 `sha256sum -c --quiet host-cli2.sha256` 成功，包括 NanoTrack 三图、桥接、控制配置、`data/occ_video_1/1.mp4`、CLI 输出视频、CSV/JSONL、运行日志、模型清单和探针。
- 同一 car_001 首帧真值初始化，`--detector-class-id -1 --camera-motion false --replay-fps 0`。旧 `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx`（`b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`）和 `$A/onnx/yolo11s_refine-640/detector.onnx`（`a18fb223f48ecc4fbf195067d4548374088c0b97582826a2908d385c780b1001`）均初始为各自模型中的 2。`$A/cli-v17-old` 请求/完成/错误为 29/28/0，`$A/cli-v17-11s` 为 12/11/0。主机异步数随调度变化，不能作性能对比。`CHECK_HOST_ONNX=1 EXPECTED_RKNN_TARGET=rk3588 EXPECTED_TRACKING_SCHEMA=17 bash rk3566/nanotrack_v3/scripts/verify_board.sh …` 各通过 271 行/270 跟踪帧的主机文件检查。去掉主机标记拒绝新日志。历史 `cli-video-1`、`cli-old-1` 与初次校验失败也保留。
- 旧板端冲突追踪原始日志路径见文档，SHA-256 为 `5dbb86e127ff79e12fb8cdb6bcc8b783e3205d9413e77dfbebcfe1e8057e5e3b`。2.1.0/0.9.8 的 FP16 可带 AFFINE(0,1)。更正本分支前期仅接受 NONE 导致的兼容问题，拒绝其他非恒等浮点量化。`cmake --build "$A/host-profile2" --target road3_engine_probe -j2` 后，探针 `1f3d4ac584167ab42991915f5a43d7ea7eb5449612d7fc846a942427c7472d47` 针对当时 10 个 `$A/staged/*` 包逐个模拟，通过 6×9+4×8 项。`profile2-10.txt` 为 `a3c4c564baeb7a81d60a2d86b58c9b7efdc6b274f6096bbc56a53659bf9f68eb`。仅 RKNN API 桩，不证明设备可加载。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 得 226 通过、1 跳过。`host-v17` 用 `-DCMAKE_CXX_FLAGS=-Werror=switch` 的主机 Debug，`ctest --test-dir "$A/host-v17" --output-on-failure` 34/34，通过单独运行的 `tests/test_verify_board_schema.sh` 老版本、v17 正反例。A8 日志补齐 `paired_tracklet_reanchor`，适配器测试 `876fdedf95a5f30cc8613db58228957ed03e973b8ad880209b57ecf45fb5cd61`，未动控制逻辑。保留既有 recovery_candidates 的 4 个初始化警告。
- `road3.report` 核对精调 11s 640 ONNX，`verified/yolo11s_refine-640-onnx.json` 为 `3c75bd932a15813cfffc3f1496e48de273081d0878ec00c30978550ed4ecec84`，`-onnx-cache.json` 为 `4656866925511211f1e97275187f0c75c74fabbf9058686b9751af38b6aa98c9`。900 个盲预测只缓存，不是已复核目标。其余精调、模拟器和闭环回放仍在运行。

### Handoff

请协调者在候选原生调试时保留 v17 校验依赖，实际核对端口元数据和旧包回退。文件一致性与恢复真值分开，不能把主机通过当成开发板或吊舱结果。无公共契约更新。

## 2026-12-18T17:40:38+08:00 · 在同一批完全可见车辆上拆解中心偏差和框大小

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `41c1ab8183d6626426e737d73aebd2a165d39424`。本条提交用 `git log -1 --format=%H -S '在同一批完全可见车辆上拆解中心偏差和框大小' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 用 `road3.vehicle_geometry` 和 `--check-only` 重算 `A/vehicle-v1` 十车固定裁剪。原图记录、索引、真值版本和命令见复现文档。`A/vehicles/{legacy,yolo11s_refine-640}/report.json` 分别为 `5d5f488ef6996c1c41080413a47b09251ba7e1b9bb1b446d70a1604bb79d325d`、`3dfc20844d1afa3887c0de3bd84016c7914547a0fc3633dc154b1e2d5eb0b006`。主机 ONNX 同位置检测，完全可见 2,491 次中命中 2,447→2,482，新增 40、失去 5。仅以置信度最高车辆计算时命中 136→99。
- `A/vehicle-geometry/yolo11s_refine-640.json` 为 `767bf9ee6a2d9a140cc650cf9df86da7d857bdf9419d9e53bf27cf008f9a66ba`。共同命中 2,442 次，最佳 IoU 均值 0.9065→0.8262，中心误差均值 1.20→1.66 px，面积比均值 1.033→1.185。候选只替换中心为真值可得 0.8393、只替换宽高可得 0.9092，偏大影响更明显，短边 <32 的 365 次上尤其突出。结果限于同一视频同一裁剪协议，未涉及遮挡期间 IoU 或用真值选框参与实际跟踪。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 212 passed / 1 skipped。后续各尺寸及精度保留独立几何报告。

### Handoff

不根据固定视频直接缩放车辆框，不放宽重捕门槛。后续检查真实 C++ 控制器和跟踪器接到各模型候选后的时序结果。公共契约与默认模型保持现状。

## 2026-12-18T17:38:06+08:00 · 拆分骑行工具、乘员数、车辆细类和疑似空车的覆盖

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `5d9b58847d2678cd22ef569057a7abc8a054b7b5`。本条提交用 `git log -1 --format=%H -S '拆分骑行工具、乘员数、车辆细类和疑似空车的覆盖' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 运行 `road3.subgroups --data /home/u20/dataset`、`--index` 两组配对及 `--check-only`，路径、算法与限制见复现文档。`A/proxy-subgroups.json` 为 `8fac89c516c5a81b5c1b4e300684a42e402e33e53826cc53f47513914c54fc14`，含本机 CPU 运行的 YOLO11m 和姿态输出及其权重哈希。日志 `A/prepare-subgroups.log`、`A/check-subgroups.log`。只读重建未遮罩 proxy 的 480 个 ROI，未修改训练标签或人工复核数据。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 211 passed / 1 skipped。
- `A/subgroups/yolo11s_refine-640.json`（`bfc462b50980d82e9bc8fa27cab2bae29af59354418deef2a1a3c3507679d2ff`）。ONNX 按原九类几何归并 / 新三类配对，骑自行车 18→110 /181，摩托 148→300 /384，敞开三轮 8→38 /58。多人框 19→38 /44，步行与车框相交 110→142 /219。货车 163→166 /257，其中 32–160 为 128→126 /198。新模型命中骑行者 448 次，42 次还包含预测人框，可能有相邻行人。模型不能排除人车双报。
- `A/subgroups/yolo11s_refine-640-fp16.json`（`40deb5a2631aea26053cceb7085eacd06080a3e8bac92fbe8b2edf7d89ea3d83`），同批 FP16 Toolkit 模拟命中 448 次，41 次含人框。两后端各自在 84 个孤立车体中出现骑行者关联 6→31，只有 5 个符合辅助网络疑似空车条件，这 5 个均无关联。未标驾驶人不能等同空车。

### Handoff

请保留空车、推车、同乘、相邻行人及货车专项人工复核，避免用自动标注保证覆盖，暂无契约变更。下一步并行完成其他候选和十车框偏差分析。

## 2026-12-18T17:22:56+08:00 · 区分已确认类别、实际换框和保留人工框的风险

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `4ee55246dea8a4839f07e46a3ee901119a7afa24`。本条提交用 `git log -1 --format=%H -S '区分已确认类别、实际换框和保留人工框的风险' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 用 `A/host-class-clicks/road3_click_probe`（`a3ee0febc296d6fd7a886b0d493eaae94e3a802417510fbdd4210633f9120062`）原生九类与三类输入重跑 `road3.native_clicks --check-only`，与 `4cf8999` 的首轮 11s 640 ONNX 报告一致。新加 `--initialization` 后另存并复验 `A/initialization/yolo11s_screen_r1-640.json`，SHA-256 `518bad4e47fb9c41eb545c527e694d027746e0e2ee80ba28e30cc3f25375c4d0`。复现见上文链接末节，日志 `A/verify-initialization-r1.log`。
- 1,482 个自动目标中始终使用原 128 框可达 IoU≥0.5 共 117。按探针实际决策重建，原九类 365，首轮 11s 默认 548，其中对比原 128 框新增 437、损失 6。首轮 11s 有 708 次确认类别却保留原框，14 次类别与代理不符。另有 6 次换框时类别不符。骑行者 145 个中 122 确认正确、7 选人、2 选车、14 未知。确认门槛试探 0.65 时 101 正确、40 未知。未按此调整默认阈值。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 208 passed / 1 skipped。11s 第二阶段 ONNX 未遮罩静态对照初步见 `A/predictions/yolo11s_refine-640-plain-v2.json`（`ed9a1c53c76d9ba17e679d2d68f6fc7d77ff7616e97ad62941590e7ed405103c`），旧/新点选错误 67/100，新模型另一个已标目标 55、框重叠不足 25、类别错 20。此项没有重新裁剪，分母与上面独立目标不同。

### Handoff

首轮静态代理用于检查度量本身。点选诊断需同时给出实际选框与保留手动框时的类别。第二阶段训练、转换和十车回放继续，暂不更新契约。

## 2026-12-18T17:11:27+08:00 · YOLO11s 完成第二阶段并选定同源 640 与 512 的对照权重

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `e50a6966059388c86c6eb15003bd7abffaaa16bc`。本条提交用 `git log -1 --format=%H -S 'YOLO11s 完成第二阶段并选定同源 640 与 512 的对照权重' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.train --data /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/data-v2 --out /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/runs/yolo11s_refine --model /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/runs/yolo11s_screen_r1/weights/epoch25.pt --epochs 94 --patience 94 --lr .00035 --warmup-bias-lr 0 --batch 8` 训练代码 `39c21297d3143877f7178547231537c0c930b99f`，94/94，`A/runs/yolo11s_refine/completed.json` 为 `31445dbfdbff91102573b13589638c3324b8e774e565522400a3fe6ed4a1021a`。训练完成记录校验 21 个文件，`best.pt` 为 `8b1d3b1c76aaa65c90095ef3013ba8dd14da114a818086a298c716507f4b5042`，`last.pt` 为 `11b2700c7eda768e4f231f8ce8a1925af3b8a1147bed10eec451cea698e5ff7d`。
- `road3.select --device cuda:0 --batch 8` 对比 21 个权重。`A/selection/yolo11s_refine.json` 为 `dd440d94961018fd98b5e9d3423f041cafd080d4232504db2b2a212905911004`，选中 `A/runs/yolo11s_refine/weights/epoch85.pt`，SHA-256 `e2a81e4d7b6376539773bf11e9bd68ac91cbb3f0abc71f4d190580c845e9a311`。未遮罩 480 张自动 proxy，PyTorch 人、骑、车召回 70.08/71.91/81.61%，优先区间 88.89/82.97/84.00%，FP/100=245.625。128 初框采用正确/错误 836/100，21 份中错误最少也有 85，高于语义归并旧 ONNX 的 67。只作为后续对照。
- `road3.export` / `road3.decoder` / `road3.convert` 用 `e50a6966059388c86c6eb15003bd7abffaaa16bc`，`A/onnx/yolo11s_refine-640/detector.onnx` 为 `a18fb223f48ecc4fbf195067d4548374088c0b97582826a2908d385c780b1001`。64 张中 611/611，最大坐标误差 0.01648，分数误差 0.00005574。C++ 解码 611 框一致。`A/staged/yolo11s_refine-640-fp16` 内 `detector-rk3588-fp16.rknn` 为 `f73236649ed21d74a7d6550fccc287de8cff43f8403cfd3be446e8f0f0256498`，manifest `9472fd08275ea6b217c679007d9a29e02985796b64f59f6016f6525853f4973a`，`road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`，`SHA256SUMS` 为 `9d3b9caa50a4e523c778fe4bba5a42ccc98747b82f3cfbdd28f5c3b46a8ea4cb`。`stage --check-only`、`test_detector_profile`、`road3_engine_probe` 通过，模拟桩 8/8。全量模拟仍在进行。
- `road3.baseline --mot "$A/mot-v2"` 及 `road3.mot check`，`A/rknn/legacy-mot-r1/host-rebuilt-legacy.rknn` 为 `60667639efebe7fd531f9f23fe5672abac9728a4440ea77ea40d4edac03cec2d`，`mot/report.json` 为 `e36be002de712f5c5cd9b5056f4a4912f1af1e4e1a39519cfc6b1c8989cda7fd`，33,502 框与解码探针对齐，计数同旧 ONNX。

### Handoff

继续新旧配对和量化，YOLOv8n 微调按 `e50a6966059388c86c6eb15003bd7abffaaa16bc` 启动，未宣称其完成。代理误选仍须解决，未对人工评测数据评分。板端及生产继续保持现状。

## 2026-12-18T17:00:36+08:00 · 未参与训练和筛选的 MOT 连续观测对照

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `4cf89996033ee73e6a9a272354bdcd81033f16c1`。本条提交用 `git log -1 --format=%H -S '未参与训练和筛选的 MOT 连续观测对照' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.mot prepare --root "$A" --data /home/u20/dataset --out "$A/mot-v1"` 只选全清晰时有 346 条轨迹、骑行者 2 条，`identity.json` 为 `44c97fb73bf4c68d4d00932c72c3a60c2a9ca391168fc8e7777dcb21acaf5189`。在模型评分前改用独立 `A/mot-v2` 和 `--include-partial` 并追加 `--check-only` 重算。`identity.json` 为 `bb3dfae0f1f74f89d70e7da9f28a95784d6dd2e57f984990d144639c0cf9723b`，`mot.jsonl` 为 `9af5defb6d5b83444647d3cf352e61413a0ddf7e0a895d8dc3f52292c3ddc482`，`trace.jsonl` 为 `2b84983c93474cdacd5c86e56c297b492c42cbbf94b2e4eff13757a8914fb900`。VisDrone2019-MOT-test-dev 排除五个序列，扫描剩余 12 个，10 个父组出现合格轨迹，人/骑/车各 189/34/285，共 1,524 个位置。
- `road3.mot predict --root "$A/mot-v2" --out "$A/mot/legacy" --model "$OLD" --legacy` 及 `road3.mot check` 通过，旧 ONNX `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8` 同上，`A/mot/legacy/report.json` 为 `3596dd64c1837d63deeb8f2ee16a3cb101b0e1c09856a101adba53ae04a0c762`。清晰命中 177/423、5/8、574/615，清晰连续三次均中 45/141、1/2、186/205。轻遮挡中心误差≤标注对角线 1/4 各 93/144、34/94、174/240。最近同类框仅供诊断，自动框可能不准确。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 207 passed / 1 skipped。`A/legacy-mot.log` 记录 Toolkit 环境缺 PIL，改为只在构建输入时加载 PIL，已另起 `legacy-mot-r1`。

### Handoff

保持训练诊断和板端证据分离。人员 141/189 条轨迹来自同一父组，骑行清晰轨迹仅两条，不用其估计总体召回。待完成配对模拟和微调，不更新公共契约。

## 2026-12-18T16:46:49+08:00 · 保留九类原始候选的 C++ 点选对照

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `4832d8c5e254ddac6fba346ba871a2506c9b5896`。本条提交用 `git log -1 --format=%H -S '保留九类原始候选的 C++ 点选对照' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 主机新 Debug 目录 `A/host-class-clicks`，参数同 `host-integration`，`cmake --build "$A/host-class-clicks" --target road3_click_probe -j2`，探针 `a3ee0febc296d6fd7a886b0d493eaae94e3a802417510fbdd4210633f9120062`，既有 `recovery_candidates.cpp` 初始化器警告。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 205 passed / 1 skipped。
- `road3.native_clicks` 对 `A/recrop-v1` 和 `A/recrops/legacy` 与四份同名 ONNX 原始预测，逐一通过 `--check-only`，确认 1,482 目标的原图 ROI、类别确认所选序号和初框采用。`A/native-clicks/<TAG>.json`，`yolo11s_screen_r1-640` 为 `c5dcd0186985eb1070160123f188fa96988a6f97f729b6918ece65577ce7220f`，`yolo11s_screen_r1-512` 为 `77cbba40d8383fcd906257705d72a81b967f366a99bb2f338b0722a290d41b4a`，`yolov8n_screen-640` 为 `7940591a91bb08b49d9a74ccb991a006b6677181dd736d237896c48adaa22c10`，`yolo11n_screen-640` 为 `38f4f56ecbe1bf10c15719937cb77385436374214987b14a6477cf39ac07ae45`。
- 旧模型保留 9 类不合框，按 C++ 选中的检测框与目标几何 IoU≥0.5 / <0.5 计 315/27。其余按上述顺序为 523/38、541/41、527/40、511/38。11s-640 确认试探 0.65 为 473/25，仍新增 18、消除 20 个低 IoU，三类中采用但类别错 4。含类语义的合并评估单列，默认阈值未修改。

### Handoff

额外口径说明九类到三类的归并会影响初始化，绝对低重叠总数和新增失败都应观察。训练期自动标注不证明身份和现场错误率。下一步第二轮选权重与转换，公共契约不变。

## 2026-12-18T16:44:45+08:00 · 保留同一次模型转换的盲预测并隔离人工评分

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `c2f3b6d77221a245e52edeae513bd882369c9a23`。本条提交用 `git log -1 --format=%H -S '保留同一次模型转换的盲预测并隔离人工评分' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.predict --legacy --root "$A/review-v1" --split calibration|frozen` 和 `road3.baseline --dataset "$A/data-v2" --cache-review "$A/review-v1" --probe "$A/host-debug/road3_decoder_probe"`，原 ONNX `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx` 为 `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`。`A/rknn/legacy-cache/host-rebuilt-legacy.rknn` 为 `81e47da4dc4a28ae49b689ee45998d1448d978245f696aed6acc311de0c2f063`，与旧板端二进制不同，日志 `A/legacy-cache.log`。
- `A/review-v1/selection.json` 同前。`road3.report --cache-only --root "$A" --tag legacy --precision onnx|fp16`，各 300 + 600 个输入，追加 `--check-only` 一致。`A/verified/legacy-onnx-cache.json` 为 `4a62f123a232cf362ea6d8d483ec72b760cfb6f92e09b0dbe46021f3fa7fe9db`，`A/verified/legacy-fp16-cache.json` 为 `03c476b47c67ef78684243bbb8fbd3adf989bcc59711277044a6a15868d47a6e`，含 `A/predictions/legacy-{calibration,frozen}` 和 `A/rknn/legacy-cache/{calibration,frozen}` 的预测文件身份。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 204 passed / 1 skipped，另 `ROAD3_BROWSER_TEST=1` 合成界面复验 11 passed。未锁定时评分仍拒绝，盲推理只接收图片路径、ID 和摘要。不记录预测结果作真值。

### Handoff

复核状态 0/300、0/600。先保存候选对应盲预测供复核后使用，开发板离线，未评分、未标定，不更改契约。

## 2026-12-18T16:35:50+08:00 · 跨训练、选权重、导出和主机预测的证据复算

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `9ed01a8b6d7183a618a894612b2ea129addf5cd2`。本条提交用 `git log -1 --format=%H -S '跨训练、选权重、导出和主机预测的证据复算' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.report --root "$A" --tag "$TAG" --precision onnx --dataset data-v1 --out "$A/verified/$TAG-onnx.json"`，TAG=`yolo11s_screen_r1-640` / `yolo11s_screen_r1-512` 均通过，结果文件分别 `7bbf2687522c5589b01f6ed550c4b34ebe15ec4f6df39514157a6462386a8a73` / `bc2257646caa4ebb6495ca4ac663b7904458fa071eac38547cfdde0c30195952`，640 再加 `--check-only` 一致。权重与二进制同前，复验选中 `epoch25.pt`、64 张框数分别 579 / 564，复算两版 proxy、C++ 点击、车辆和重裁报告。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests`，203 passed / 1 skipped。当前实际验证到首轮选中权重 ONNX，第二轮与完整配对量化仍待实测。

### Handoff

640 和 512 版本在未遮罩的自动 proxy 上误选次数均多于按语义合并的旧九类。后续额外核对保留九类原始输出的点选基准，避免混淆真实调用与三类归并评分。继续主机任务，暂不变更契约。

## 2026-12-18T16:29:55+08:00 · 复查独立 Debug 目录与 RKNN 内的模型接口

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `d9896ed39853304849ba999c917ad4c06b8ac172`。本条提交用 `git log -1 --format=%H -S '复查独立 Debug 目录与 RKNN 内的模型接口' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.stage.stage(source, destination, baseline, check_only=True)` 逐项核对 `A/staged` 九个目录，三类源目录为 `A/rknn/<同名>`，旧模型源为 `/home/u20/single-object-tracking/artifacts/pod-main-5e24d55-20261215/payload/models/detector`。输入文件 SHA-256 与输出配置、校验列表及元数据 SHA-256 保存在 `A/stage-screen.json`，文件自身 `06c9dfe69b186ce11a5a91d18ace6d4613b14b432a473c4071b90cdf0932d2a7`。
- 9/9 通过，均为 2.3.2 的 RK3588、ONNX 来源、单输入。旧图 9 输出，三类图 6 输出。4 个三类 INT8 包的输入输出端口都有 int8 标记。该文件内静态记录不能验证运行时返回的尺度与零点，不取代开发板加载及推理。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests`，200 passed / 1 skipped。覆盖错误端口、量化标记、截断文件、夹带文件、缺失校验项、配置变化。第二轮仍在训练。

### Handoff

独立目录交付前复验，勿用接口摘要代替模型 SHA-256。继续完成主机候选训练、转换与评估。暂不切换公共契约。

## 2026-12-18T16:23:32+08:00 · 异步实耗、过期与每帧检测负担测量工具

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `b53f71a8ef1a61eb6aa7d13069086d4119c3ffb7`。本条提交用 `git log -1 --format=%H -S '异步实耗、过期与每帧检测负担测量工具' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.concurrent seeds --trace vehicle-v1/trace.jsonl --out async-seeds-from-trace.txt` 与同格式的 `A/async-seeds.txt` 逐字节一致，SHA-256 `52fed467a4b9d4bd2a60e6fc285c3b6a255911ed1664fac322c3942f2e4c752b`。主机 `tools/road3_host` 的 `host-async` Release 构建 `road3_async_benchmark road3_host_replay -j3`，前者 SHA-256 `e2a97a3db95333a7f66197f287ce03d39c8c36025dba44580d1892af95c6a6d8`。主机原生 SDK 头 `g++ -std=c++17 -Wall -Wextra -Wpedantic -fsyntax-only` 同时检查引擎、主程序及两个基准工具通过。
- 使用 `A/host-async/road3_async_benchmark`、`data/occ_video_1/1.mp4`、上述种子、`artifacts/rk3588-debug-deploy/nanotrack`、`artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf`，最后四个参数分别取 `legacy` / `yolov8n_screen-640` 的 ONNX、`A/closed-loop/off-<名>-d1/host-manifest.json`、`A/staged` 中对应标签和 1。各一段预热后十车 2,710 帧，`A/async-{legacy,yolov8n_screen-640}-r1.{stdout,stderr}`。主机 `parse(..., host=True)` 校验提交、完成、收取及末尾排空。旧/新异步 144/205 次，收到 138/197 次，均超过 150ms，终止后排空 6/8。`A/async-host-r1.sha256` 自身 `004dfe56b468f132873e793c4af062e92aa07ef64f8cf5d48f3de70f8bc631d2`，6 项复验通过。
- `ctest --test-dir "$A/host-integration" --output-on-failure` 全新主机 Debug 构建 34/34。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 199 passed / 1 skipped，异步比较器拒绝主机结果和不足样本。

### Handoff

开发板恢复后由板端任务同板原生 Debug 验证固定 ROI 及异步工具。后者默认 5 轮十车，检测工作线程和正常跟踪各至少 1,000 次，单独统计过期与尾帧排空。主机结果只确认工具行为。开发板、真实吊舱及历史 A8 回调的测量范围有差异，暂不变更公共契约。

## 2026-12-18T16:21:40+08:00 · 逐目标重裁与 C++ 点选初始化诊断

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `1103d8e0225523edf91d1cc71fe40169e688ba0f`。本条提交用 `git log -1 --format=%H -S '逐目标重裁与 C++ 点选初始化诊断' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `cmake --build "$A/host-recrop" -j3 --target road3_click_probe`（配置同 `host-debug`）。`A/host-recrop/road3_click_probe` SHA-256 `c73f9bf0590484e765f751bb551ebb8ea2d82820f1d89202f0d5d61f341ea44a`。`road3.recrop prepare --dataset "$A/data-v2" --plain "$A/unmasked" --out "$A/recrop-v1"` 并加 `--check-only` 重验。`identity.json` 为 `dd213557c7e3f5a88870a8d069714659c2dbb70987b86e2cb1f67be62ce72522`，`recrop.jsonl` 为 `94f8f6636eeb81f0a95c2328ae90a134d792d97c587deba3a8f2df29ee45d4b4`，`trace.jsonl` 为 `b37dae34fec6531eddbc8cc19e8b83eadb7b00bc749d2738820a131d387f0ea7`。剔除边界框 467、同图同类同框重复 273、起框或目标不完整 83，剩余 1,482 个自动标注点击（人 379、骑行者 145、车 958），共 19 个父组，非独立同分布。
- `road3.baseline --dataset "$A/data-v2" --recrop "$A/recrop-v1" --probe "$A/host-debug/road3_decoder_probe"`，九类 ONNX 同前。`A/rknn/legacy-recrop/host-rebuilt-legacy.rknn` SHA-256 `b50e5dbec9c82c61994585bf0fa5846be8b76177868fe9eacb7c8dd723c28c57`，`recrop/clicks.json` 为 `c9f5271bb73fc0b2d886456b2d6cb8b20fea53cfc37b99a758b925eb2e7b011e`。C++ 对齐 30,996 个框，主机模拟 323 次正确采用、31 次误选。
- `road3.recrop predict / score` 用上述九类和前四个三类 ONNX 逐一测量。输入与 `A/recrops/{legacy,yolov8n_screen-640,yolo11n_screen-640,yolo11s_screen_r1-640,yolo11s_screen_r1-512}/clicks.json` 的哈希在 `A/recrop-screen.sha256`（`e84d5e22b52093f0f7b7ca60b6ca4c5b78747f7f8031f181b2c599f5711ae077`）。上述顺序，默认门槛正确 324/520/506/518/532，错误 31/47/43/43/50。三类候选 0.20/0.20/0.25、确认 0.65 时分别正确 467/450/470/484、错误 27/30/28/29，较旧版仍有 20/24/21/23 个新增错误 ID。`score --check-only` 重算通过，全部点击结果与 C++ 选择索引和是否采用一致。新增裁剪测试后 `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 187 passed / 1 skipped。

### Handoff

自动点选只评几何中心和指定目标，九类预测先映射为三类，邻居未穷尽标注。不能用这种结果选线上阈值，不能据此宣称无新增误点。保留默认配置和公共契约，精调后继续同条件对照。

## 2026-12-18T15:56:58+08:00 · Toolkit 内存模拟十车动态请求及像素核验

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `18e0d37a6f5b1c9c30a040d7161373b874bcc24d`。本条提交用 `git log -1 --format=%H -S 'Toolkit 内存模拟十车动态请求及像素核验' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 按复现文档 `Toolkit 内存模拟与实际跟踪请求对照` 的 `cmake -S rk3566/nanotrack_v3/tools/road3_host -B "$A/host-simulator" -DCMAKE_BUILD_TYPE=Release` 和 `cmake --build "$A/host-simulator" --target road3_host_replay -j2` 构建。`A/host-simulator/road3_host_replay` SHA-256 `432fda0390b9098b405fe8a74d955077911510b896b2f5330902356551e805fd`。转换环境 ONNX Runtime 1.23.2 跑 NanoTrack，Toolkit2 2.3.2 模拟检测器。`occ_video_1/1.mp4` 及控制器、跟踪权重、命令、逐车日志与哈希在各 `loop/report.json`。关闭相机运动估计，实测框起跟，延迟一帧。
- `road3.baseline` 重建 `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx`（`b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`），`A/rknn/legacy-loop/host-rebuilt-legacy.rknn` 为 `277d3889ee65788004eb05dc965f6869060dc71ed72385dbbcc40cbc9dbaafb7`，归档模型为 `8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c`。`A/rknn/legacy-loop/loop/report.json` 为 `ad81353522d465d0a53b25a76aa21a2d5f926403fe844601051449cd20e6dbfe`。
- `road3.convert --simulate 0` 附加闭环参数，用 `A/onnx/yolov8n_screen-640/detector.onnx`（`3e00ee681d253bee783679ccea751a425d5b75088b141a9a16b8d437f66805e5`）及 `ptq-v1` 单独导出。`A/rknn/yolov8n_screen-640-int8-loop` 内 `detector-rk3588-int8.rknn`、`detector-manifest.json`、`road3.txt` 的 SHA-256 分别为 `3ff08ca7fb1e6e0a96f21ed42a9caaec16f86e97a25f364aa238aaf755b9ac54`、`84dcbf30a853038bd2241866b1b709ad78e64ed1c428513fd8b506e51566b146`、`77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。`loop/report.json` 为 `4463a0a0df6c06d0df1eaaab5e7b65163492fd681d47c56e3ae5fa2269bc1f94`。
- `road3.live` 由视频独立重建旧/新全部 364/505 个请求的 RGB 像素，SHA-256 一致，重算全部评估与报告通过。2,491 个全可见帧 IoU 0.83038/0.84760，已采纳的低 IoU 帧 2/2，完全遮挡或出画仍观测 18/27。两组各有 7 个重捕事件，均有实测框且 IoU≥0.50，车号和时刻不完全相同。两组全项通过皆 0/10。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 182 passed / 1 skipped。

### Handoff

两次模拟均未执行已导出的 RKNN 字节。请求总量增加约 39%，同板还要检查单位帧负担、过期率和跟踪吞吐量。保持旧模型和公共契约，精调版将一次转换绑定静态、动态两类诊断。

## 2026-12-18T15:38:25+08:00 · 11s 512 量化与十车起框尺寸诊断

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `ff58cd10544ba26cd028a48d0fb879b12d3a34be`。本条提交用 `git log -1 --format=%H -S '11s 512 量化与十车起框尺寸诊断' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 沿用 640 版本的 `road3.convert` 参数，输入改为 `A/onnx/yolo11s_screen_r1-512`，输出改为 `A/rknn/yolo11s_screen_r1-512-{fp16,int8}`。`road3.stage` 到 `A/staged` 下同名目录，`detector-rk3588-{fp16,int8}.rknn` SHA-256 分别为 `3a28923c068919f328426163bf2d0d32349206b1afa72ceb710211468e43c0fb`、`d1381b57f173c5760e21b33680469e7e87f8f6734f4c88ad3ad61006acef6191`，`detector-manifest.json` 为 `165aeaceceb566bd953e47271966a9c000095003e02723e7f89334e64898ac26`、`e73a65932f7ac9cbebad70366e9b62445cf0afef616fe05f6faeb79635459f92`，`road3.txt` 均为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。SHA256SUMS 与解析通过，模拟 SDK 各 8 项通过。
- `A/predictions/yolo11s_screen_r1-512-int8-plain-sim-v2.json` SHA-256 `fd2f02371eec96c61afd6bfbe2262dc46b7a7a7bc6a4658faa1dc1f04d560d82`。480 未遮罩 ROI 的 INT8 召回 61.07/64.53/75.79%，优先尺寸 86.46/84.72/79.76%，相对同源 FP16 最大下降 0.81 个百分点。点选代理正确 821、错误 99，人的全尺寸召回增益及误点选不达目标。未改门槛。
- `road3.replay --camera-off --delay 1 --center128` 和 `--center64`，十车均按首帧中心。旧、8n、11n、11s 640、11s 512 顺序，128 起框采用 0/0/0/0/0，64 为 7/10/10/9/10，后者全可见帧平均 IoU 0.7522/0.8348/0.8123/0.8146/0.8380。128 组同输入位置查固定裁剪 ONNX 记录，所有分数 >0.5 且覆盖点击位置的车辆候选与初框的 IoU 最大约 0.129，低于 0.20。保持生产逻辑。首帧日志仍为输入框，十车首帧均计入低 IoU。实测框起跟时总检测调用（含初始化）分别 360/500/523/440/519，需同时关注每次耗时及每帧平均负担。
- `A/closed-loop-screen5.sha256` SHA-256 `1601d6079873332a5d912f3e1a48398e81501bce848ad70e26f0af767fa07136`。5 个 ONNX 版本 × 5 种设置的 `--check-only` 逐项通过，`vehicle.score(..., check_only=True)` 重算固定 ROI 命中 2,447/2,466/2,464/2,464/2,463，共 2,491 个实测框。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 166 passed / 1 skipped。

### Handoff

仅说明当前 1080p 十车场景，不能把起框现象外推到 4K 或人和骑行者。后续在主机检查量化检测器对闭环的影响，保持公共契约。

## 2026-12-18T15:11:12+08:00 · 训练及复核源图互斥与量化像素重验

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `7f98e995f584e95a34dad631b0c3cc7d1c905b33`。本条提交用 `git log -1 --format=%H -S '训练及复核源图互斥与量化像素重验' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.audit --root "$A" --data /home/u20/dataset --out "$A/audit-v2.json"` 产物 SHA-256 `0088cb89fac1daa65a2252824289e3693301cc7774d37acb83585ed412c7ecb4`，源图清单摘要 `4f690f07d0cadbc714e3b249736405fb06454575a1ecd57861c9ed480d4d9e26`。训练、代理、待人工标定、待人工冻结各 6,476/480/300/600 个 ROI，分别来自 4,204/304/159/293 个原文件、285/19/18/31 个父组。4,960 份源文件无相同 SHA-256 跨集合。MOT 同序列类别及轨迹的锚点上限分别为 4/4/2/2。不能排除异编码同场景或辅助标签错误。
- `A/ptq-v2/calibration.json` SHA-256 `f99b2fbbbdbcce8ab98e9d4cad58b69a25be908ea82c4fdcf5e5b4939bafdafd`。1,000 个不同训练裁剪的顺序、分层、原始均值和 2,000 张 PNG 均核验，512/640 全部像素与部署预处理参考一致。`A/review-v1/selection.json` SHA-256 `547a5e420237a0cb16940fdaaa499cc28400aa3bccf5ddcd40ec0d0eaea75389`，当前标定 0/300、冻结 0/600 已审核，均未锁定。
- `road3.select --run "$A/runs/yolo11n_screen" --dataset "$A/data-v1" --unmasked "$A/unmasked" --legacy "$A/predictions/legacy-unmasked" --device cpu --batch 4 --out "$A/selection/yolo11n_screen.json"` SHA-256 `f61ed5d29c521c638842255c37891676ddf823911ac8ef5b2bc9a0251c651034`。完成清单中两份权重选 `weights/last.pt`，SHA-256 `46bf7072846df0357cfb0ca7feee8ae2695030d55aeab61156537ff9eb9fb258`。仅作为下一阶段初始化，先前已导出的筛选模型仍为当时的 `best.pt`。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 166 passed / 1 skipped。

### Handoff

继续精调，核对 512 和 128 像素起框压力结果。在人工评测及同板运行前均为主机研发证据，不申请替换公共契约或上机。

## 2026-12-18T15:00:44+08:00 · 首轮 11s 640 量化、关闭相机估计的闭环对照

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `7524d62cc009a5bfe2fbb981c73c2454545ddcc0`。本条提交用 `git log -1 --format=%H -S '首轮 11s 640 量化、关闭相机估计的闭环对照' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.convert --source "$A/onnx/yolo11s_screen_r1-640" --dataset "$A/data-v1" --simulate 480 --source-commit 2633341da3249f9ff8d59cf4462f3f6f43e65fac --training-commit ef0e5544afa4723679fc6eae71f9e4f826f239a5 --probe "$A/host-debug/road3_decoder_probe" --unmasked "$A/unmasked"`，FP16 与 `--ptq "$A/ptq-v1"` INT8 分别写 `--out "$A/rknn/yolo11s_screen_r1-640-{fp16,int8}"`。`road3.stage` 至 `A/staged` 下同名目录，模型 `detector-rk3588-{fp16,int8}.rknn` SHA-256 分别为 `961a2599c97a4dfc6493ccd7d103b5b03bb0c7e9457431dfae319c6644b3f65a`、`f90f524d490aa2a6095b96907eda6e17ac3cda40adadd5d6a6ee83fc5b624fe4`，`detector-manifest.json` 为 `d600f4344662ee3a0d548ab98ffcf949500e45682c28801985be938a216393ec`、`a08ee813c13c5fa8068a9fc9519ee13276683e3fd16e5420bd36d5a7ad2df480`，`road3.txt` 均为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。`road3_engine_probe` 两次各通过 8 个桩测试。
- `road3.evaluate --split proxy` 分别核对遮罩及未遮罩 480 个 ROI，`A/predictions/yolo11s_screen_r1-640-int8-plain-sim-v2.json` SHA-256 `cfc72ff8dab17b1565baf78176184b575b8bd84e6112631af6fa26189043dc6f`。同 Toolkit2 2.3.2 内存模拟，旧九类重建参考 `7fc43a2bf5f3b93959be1868c611a502e547ace4726fea5e3870fa305b15f804` 召回 53.31/27.77/73.61%，FP16 64.14/66.77/77.53%，INT8 63.69/68.22/76.79%，单类量化最大降幅 0.74 个百分点。INT8 短边 32–160 为 86.67/84.28/79.70%，每 100 幅未匹配框 233.33，旧 350.63。
- `road3.clicks` 与 `road3.sensitivity` 的 INT8 结果 `A/{clicks,sensitivity}/yolo11s_screen_r1-640-int8.json` 为 `c8b97efd3d9d19086d4b5a7c80825d408d9879ac4e8ccc322eee225360528117`、`919e933840d79b48d6281dbdd8ab0f0fe4e980a4f4f2dbe26b72afc4093bd854`。模拟点选正确/错误采用 804/94，旧 496/70，错误增加 24。统一确认阈值 0.60 的压力场景为 767/69。去掉单一父组时人的召回增益最低仅 8.68 个百分点。保持默认门槛，不从代理结果确定生产参数。
- 按复现文档 `cmake --build "$A/host-onnx-camera" --target road3_host_replay -j2`，输出 SHA-256 `b5dbe9f5c246adb4cc550b1fc610964efe5d5044029aca2347a596d1cef2f412`。`road3.replay --camera-off --delay 1` 与原开启相机运动估计 1/2 帧共 12 个报告，`A/closed-loop-screen.sha256` SHA-256 `319006ed393f114402fc13432ac1c398b50a75db69136a6f81b99d96903e29d7`。关闭时旧/8n/11n/11s 的 2,491 个实测可见框平均 IoU 0.8302/0.8376/0.8151/0.8154，完全遮挡或出画仍采纳观测 20/22/18/21，重捕事件 6/7/6/6，缺少实测 IoU 的事件 0/1/0/1。11n `car_004` 帧号 146–215 累计 70 帧有效观测 IoU <0.45，旧模型同车为 0。十车通过既有全门槛数 0/0/1/0。模型、跟踪器使用 ONNX，不能外推到 RKNN。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 164 passed / 1 skipped。补充 `--center128` 第一帧位置与配置错配检查，单列点选压力回放。

### Handoff

候选和基线均未通过全链路验收。下一步核对数据隔离、完成 512 模拟、三模型精调与对照。需人工复核和后续 RK3588 原生实测，当前不修改公共契约。

## 2026-12-18T14:44:15+08:00 · 历史 A8 异步计时与接收帧复核

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `08ddd342af9eda2858791c3ae21eba31cf6f2c8a`。本条提交用 `git log -1 --format=%H -S '历史 A8 异步计时与接收帧复核' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.historical --root /tmp/sot1217review --controller "$OLD_DIR/../../config/controller.conf" --out "$A/historical-a8.json"`。输出 SHA-256 `908c00745e6176658eb58e3c5e9f6b7931adcdf80af52442b6862db299756f24`。12 轮 `inputs.sha256` SHA-256 一致为 `05a5e0f6e4a292d08975f94fa69113d9b153624780285ade6cd51c8d910017de`。其中 `/app/nanotrack_rk3588_main_5e24d55_20261216/bin/viewlink_app` 为 `86460fda9d552dc7dcbfdd43aa93faa8c544b321e48ab76848c3f61d4e5f03a3`，`models/detector/yolov8n-visdrone9-rk3588-fp16.rknn` 为 `8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c`。保留逐日志路径和哈希，未回到设备取证。
- 56,108 帧与回调完整对齐，1,819 对推理和提交。390 次初始化平均 46.334 ms，1,429 次运行中检测平均 50.662、P95 53.416 ms。正常跟踪回调 46,661 次，P95 28.942 ms。同段剔除 INIT 后的 55,328 个调用起点间隔约合 28.856 次/秒。有接收记录的 1,423 个结果，0/1/2 帧间隔分别 65/1,321/37，最大批次年龄 106 ms，超过 150 ms 为 0。其余 6 次均落在跟踪段末帧，不作过期判定。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 163 passed / 1 skipped。原固定 ROI 工具 1,000 次的最低统计要求保留。

### Handoff

仅归档日志统计。无视频输入哈希和新模型同设备配对，不能证明新模型满足耗时约束。主机补充与历史一致关闭相机运动估计、延迟 1 帧的车辆诊断，板端后续另行测量，暂不调整公共契约。

## 2026-12-18T14:40:07+08:00 · 主机十车闭环及固定两帧延迟首轮对照

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `6f66327e5b4a42f81208a0bab4f1df387ba965a5`。本条提交用 `git log -1 --format=%H -S '主机十车闭环及固定两帧延迟首轮对照' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 复用 Git `x86-debug@98ea1a54a38c73eb936cfae49d38268f4daf9395` 的三个 ONNX 接口文件。其余 C++ 逻辑取本任务。核验 `main@8e327c6589aa7b7423c34e70d2097539ff36f814` 的 `docs/progress/core-algorithm-integration.md`、协调契约 RK3588 三个 RKNN 和清单。`R=/home/u20/single-object-tracking`，`R/artifacts/rk3588-debug-deploy/nanotrack/{head,search_backbone,template_backbone}.onnx` 依次为 `72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1`、`2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f`、`3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0`。`R/artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf` 为 `838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38`。开启相机估计，与 12 月 16–17 日历史关闭配置有区别。
- 执行 `tools/road3_host` 的 CMake Release 主机独立构建，`A/host-onnx/road3_host_replay` SHA-256 `36e217160a12fee08f9e8ed861204ad55b625227886c0e0daac5fdbb84101417`。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 156 passed / 1 skipped。`road3.replay --delay 2` 仅在 `R/data/occ_video_1/1.mp4`（`eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`）用对应各车首帧起框，真值 `full_object_estimates_v1`。以主机 ONNX 运行，固定返回延迟，无法衡量真实并发。
- `A/closed-loop/legacy-d2/report.json` `976af9640ff63516ad83f81f6d2218ab594c45ed7987d202888d4a54b33c98ef` 对比 `A/closed-loop/yolo11s_screen_r1-640-d2/report.json` `a26da917969449bf9f610c0301fe73e213433b86a38cbb438451c2a9ad27da94`。各 10×271 帧，2,491 个实测可见帧的跟踪框平均 IoU 0.8602→0.8374，有效采纳 2,383→2,419，采纳框 IoU<0.45 均为 2，完全遮挡或出画仍有有效采纳 20→21。各有 7 次重捕声明且当帧可见 IoU≥0.45，不能代替后续身份核验。全项通过均 0/10，闭环有失败。512 独立固定 ROI 的 `A/vehicles/yolo11s_screen_r1-512/report.json` `e8c3dfc29a6de89d95927842afc2b9ad72bc93eba3c4baebf7c0ae5258a23309` 为 2,463/2,491，最佳 IoU 0.8387。

### Handoff

闭环只用于诊断，不依据统一视频选训练权重或标阈值。继续量化、训练及不同延迟的回放。请协调对话保留原模型及控制规则，关注定位贴合度和遮挡误采纳，暂不作生产锁定。

## 2026-12-18T14:18:39+08:00 · 覆盖原生检测引擎接口和异常清理

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `430f690ed516cee2f5d9d67d886507b03e9e0779`。本条提交用 `git log -1 --format=%H -S '覆盖原生检测引擎接口和异常清理' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 主机 `cmake --build "$A/host-debug" --target road3_engine_probe -j2`，使用 `/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122/rknn_api.h` SHA-256 `c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a`。`A/host-debug/road3_engine_probe` SHA-256 `23e0b0c736bd915871298161a768339be9746fec97345a05304c45ffa7d5c62b`，`ldd` 无 RKNN Runtime。生产目标没有链接测试桩。
- 逐一输入 `A/staged/{legacy,yolo11n_screen-640-{fp16,int8},yolov8n_screen-640-{fp16,int8}}/detector-manifest.json`。`cd "$A" && sha256sum staged/*/SHA256SUMS > mock-screen.sha256` 的清单 SHA-256 `a8118ba5f3d97c6a4f50585229f1318f8ebe37221c59a72fa23f3ba2684138ff`。5 个包各 8 项通过。真实引擎读取工件，合成 SDK 张量测试裁剪、RGB、浮点输出请求、坐标反变换、7 类故障与资源回收。执行主机完整构建，`ctest --test-dir "$A/host-debug" --output-on-failure` 34/34 通过，部署引擎、主程序和固定 ROI 工具的 `g++ -fsyntax-only` 通过。

### Handoff

接口桩不执行模型，无法据此确认 NPU 原生张量类型或速度。继续真实导出、模拟和主机统计。板端恢复后仍需开发板原生 Debug，不触发交叉编译与吊舱部署。

## 2026-12-18T14:13:52+08:00 · 锁定标定结果复算和旧模型身份核验

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `d02739730018d6f0b5dc01a8a4b99842699ceca0`。本条提交用 `git log -1 --format=%H -S '锁定标定结果复算和旧模型身份核验' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 评测工具固定旧 ONNX 身份 `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`，核对旧模拟器重建来源、原归档哈希、候选标签与导出，拒绝 ONNX 与工具模拟混用。`road3.evaluate.measure` 重放 `A/unmasked` 上原 ONNX 的 v8n、11n、11s 640/512，以及 8n、11n 量化和同源 FP16 的 6 份 v2 报告，逐字段对比均相等。早期跨后端浮点诊断只保留历史。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 153 passed / 1 skipped。另用 `ROAD3_BROWSER_TEST=1` 对 `test_road3_review.py` 的回环浏览器测试等 10/10 通过。临时合成数据验证重播及阻止篡改，真实 `A/review-v1` 尚未人工审核。
- `road3.vehicle` 的 `A/vehicles/yolo11s_screen_r1-640/raw.jsonl` SHA-256 `96900c76c6ce884196a5bbc836f57ca8401295d2699e0e55f12ff3eaeef5a895`。运行中模块更新导致首次评分延迟导入出错，保留原始预测，另用 `road3.vehicle.score(A/"vehicle-v1", A/"vehicles/yolo11s_screen_r1-640")` 核验并计分。`report.json` `8f4e2f41a444f32f2aaa73b95496d3bc46ce11874db4cbe8c6eab6d9732f6fe0` 为 2,464/2,491、最佳框平均 IoU 0.8332。原 ONNX 为 2,447/2,491、0.891，新增命中伴随框贴合度下降。

### Handoff

下一阶段复查实际 C++ RKNN 接口与异步统计口径并继续训练。若人工复核未完成，禁止用代理标签替代冻结集。保持控制、公共契约与生产模型不变。

## 2026-12-18T14:07:32+08:00 · 拆分候选和初始化门槛的压力测试与十车浮点参考

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `93145b9520daa9bc2e1b38f9105a9c9eb2cc3a58`。本条提交用 `git log -1 --format=%H -S '拆分候选和初始化门槛的压力测试与十车浮点参考' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.sensitivity` 对 `A/unmasked` 和同后端的九类映射基线运行。`cd "$A" && sha256sum sensitivity/*.json > sensitivity-screen.sha256` 的首批 8 份报告清单 SHA-256 `1d03b57b826675dc02227146ad5e1c4b0b270ef4a66bbca4b775894e391a6b40`，包括四个 ONNX 对照和两种 n 的 FP16、INT8 工具模拟。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 为 151 passed，1 skipped。
- `A/sensitivity/yolo11s_screen_r1-640.json`（`746020f4a67b623715bffe1db54927c582214cdef3adaf87fd795c2596c3dc2d`）在人员候选 0.25→0.15 时人员召回 64.14%→69.24%，每百 ROI 误报 230.8→307.7。另行保留候选 0.25 且三类确认门槛 0.50→0.65，模拟点选正确/错误采用从 796/99 变为 717/63。默认门槛逐个剔除有对应类的单个父视频，人员召回增益在 9.23–12.78 个百分点，骑行者 35.78–47.94，车辆 2.92–5.87。骑行者最大单个来源占 33.71%，人工复核仍是必要条件。
- 对原九分类模型另执行 `road3.baseline --vehicle "$A/vehicle-v1"`。`A/rknn/legacy-vehicles/host-rebuilt-legacy.rknn` SHA-256 `06ddaa364ea34b3286a1475fb5d9a033d98002dfff2dfa34f5f8aac1d637ea33`，同目录 `host-rebuild.json` `aedd2ee56d0b1da88fea30895f7f2b50143f1f69325814dbf9fbfbf6d73e1ea8`，`vehicle/report.json` `10165eced329bd58e506234f3741c780dd21a8e85b6d0a00e9c6bae271060984`。2,710 帧中可测 2,491，命中 2,447，平均最佳 IoU 0.8907。重建图内存模拟，文件与原归档二进制不同。

### Handoff

没有调整任何阈值。等人工标定与冻结复核，暂不能确认误重捕和端侧速度。继续主机训练和候选验证，不更新公共契约。

## 2026-12-18T14:03:19+08:00 · 实际初始化选择核对及 YOLO11s 512 输入对照

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `048634df4744f84f859d297c13fd839e77f1d5d4`。本条提交用 `git log -1 --format=%H -S '实际初始化选择核对及 YOLO11s 512 输入对照' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `A/host-debug/road3_click_probe` 为主机 Debug 可执行文件，SHA-256 `b53850c4ee3820bf863b31ecb7743bfc93f176dc6a548a240dca3e933c505858`。执行文档的 `road3.clicks`，`cd "$A" && sha256sum clicks/*.json > click-screen.sha256`，清单 SHA-256 `b90fa8678f558b43e8baca25c08bedb012e71d3f502e7859f6408567e9f93ec0`。10 组原图预测各 2,305 次虚拟点选，实际 C++ 初始化与 Python 采用判断、选中下标共 23,050 次一致。使用 128×128 居中种子、固定检测结果、空跟踪桩，排除跟踪器和控制执行。`python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 得到 149 passed，1 个受限回环测试跳过。
- `T=yolo11s_screen_r1-512`，沿用 640 同一 `A/runs/yolo11s_screen_r1/weights/epoch25.pt`（`274f8c69e3d0450e52bd9ed7cb19641e45311b281ca9a75006885da1d2c92977`），`road3.export --side 512` 输出 `A/onnx/$T/detector.onnx`（`8146ae6cb7a735b2deec0ee34b7c244f56d180dbea5313741913122da2d66e4a`），64 张 564 个框的 PyTorch、ONNX 及 C++ 解码对齐。`A/predictions/$T-plain-v2.json`（`5b50e5b92112bc00396a917828079f69bb682190275db06672237bb04ca7b8e9`）未遮挡输入自动标签召回按人、骑行者、车辆为 60.81/63.08/76.60%，重点尺度 86.06/81.66/80.58%，FP/100 为 222.08，居中正确/错误采用 810/95。`road3.occ` 的 `A/occ/$T/report.json`（`6514e2a1de00647d2b03282f9746abc20fbeab8745580867224521da4a152f1e`）car_001 充分可见帧 255/258 命中，遮挡后第 183 帧首次命中。

### Handoff

512 待实板衡量速度收益。先保留 640，继续困难样本训练、量化及敏感性分析。待人工复核，居中点选模拟不能推断真实错误重捕。用户确认开发板暂时离线，本轮只完成主机范围，保持公共契约及部署配置不变。

## 2026-12-18T13:50:39+08:00 · YOLO11s 首轮筛选、追加微调及两个轻量基线

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `2633341da3249f9ff8d59cf4462f3f6f43e65fac`。本条提交用 `git log -1 --format=%H -S 'YOLO11s 首轮筛选、追加微调及两个轻量基线' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.train --resume` 30/30 连续完成，`$A/runs/yolo11s_screen_r1/completed.json`
  `cad3f32c5cffedf0a6a14f8ed23f6116dc5e72a0b958c60402aa5c08854b08ef`，
  `weights/best.pt` `85ac0242f939edb58226ca2567da6338abfc6b945e07bf9de687b688addeb9bb`。
  `road3.select --device cuda:0 --batch 8` 比较 8 个保存点，`$A/selection/yolo11s_screen_r1.json`
  `4fee433a4f74a2a5bce2fadb80ab0a5844465ea8afaaff3618d5126cd035955e` 选出 `weights/epoch25.pt`
  `274f8c69e3d0450e52bd9ed7cb19641e45311b281ca9a75006885da1d2c92977`。
  未遮罩自动 proxy 的 PT 召回为 64.14/66.77/77.53%，模拟误选 99。`road3.export --side 640` 及
  `road3.decoder` 64 图 579/579，PT 与 ONNX 最大坐标差 0.00541 px，`$A/onnx/yolo11s_screen_r1-640/detector.onnx`
  `7ab263d18dd0e35ae58050626610806c8f93df52537821bc6dfe9331e47cecd4`。
- 已启动 `road3.train --data "$A/data-v2" ... --epochs 94 --lr .00035 --warmup-bias-lr 0`，
  尽管首轮实际运行 30 轮，选中第 26 轮，追加 94 轮使权重累计 120 轮。`$A/runs/yolo11s_refine/inputs.json`
  `98039ad07e126508668ccedcd691306c1ebc75b309311b096de9f168a21c120b`，
  `args.yaml` `7c9fbf9a07dbe3bc681dc3f4994f4b245e8a8d70a82a3f5352ae7acae30b9ebc`。
  权重加载 499/499，已观测第 1 轮完成。
- `$A/rknn/yolov8n_screen-640-int8/detector-rk3588-int8.rknn`
  `78d43a5b1e3ac2f4c971ff2bc5ce61903d48f7ab1eb96bccb16e609bb280a519`，
  清单 `f49ab4af9ed7a45ca18d3aea2bb283d0d8f5cd98e1fd9ce84b864ef4262d8e6c`，
  标签 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。
  `$A/staged/yolov8n_screen-640-int8/SHA256SUMS` `4c71a7c80c3062d14ddee2128684dd052ada9fdef7e679a139f873daa6f0b28a`。
  `road3.convert` 和 C++ 对齐 4,802/5,713 框，`road3.evaluate --floating`
  `$A/predictions/yolov8n_screen-640-int8-plain-sim-v2.json`
  `a80651d6f3fc8d80fdc1922fd8c2c53ea9826db3acb00d36528d6097e1e16aa4`，
  召回 60.41/64.85/77.61%，骑行者量化损失 1.92 个百分点。模拟误选 91 对 70。
- `road3.vehicle` ONNX 十车回归。`$A/vehicles/yolov8n_screen-640/report.json`
  `5e87c3b96fca20f8fb155987c8036f277e107f10d7eb95856a710b4a145c76a4`、`$A/vehicles/yolo11n_screen-640/report.json`
  `70a82c2db4e8342edb5fd665109f889c12ce0c1e4f0688f346167829c32c2343`。
  两者有候选命中数 2,466/2,464，超过旧 2,447，但平均最佳 IoU 为 0.837/0.839，低于旧 0.891。

### Handoff

持续训练并补齐同后端和 512 比较。首次用自动数据筛出人员增幅超过 10 个百分点的权重，尚无误选达标证明。
本条仅主机证据，板端与人工真值未就绪，不修改公共契约。

## 2026-12-18T13:39:30+08:00 · 十车固定输入和旧模型候选基线

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `39c21297d3143877f7178547231537c0c930b99f`。本条提交用 `git log -1 --format=%H -S '十车固定输入和旧模型候选基线' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.vehicle --root /home/u20/single-object-tracking/data/occ_video_1 --out "$A/vehicle-v1"`。
  校验 `1.mp4` SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`，
  复用 `scripts/evaluate_occ_video_1.py` 与 `full_object_estimates_v1` 核对十个目标包。`identity.json`
  `03dfd2fa385e1b7dc88736aa43c5e2f8d08300b05227abeaf0ebf30683f0dcd4`，
  `vehicle.jsonl` `e50d9fc0b2ce356fbad24750ccb3f5c9a36ccc406d7b129f27e5ed8e17deae2a`，
  `trace.jsonl` `d7bd27b9757386b3e145b739aa79bb27341f766e0e0a2e4f3c3319b6154d3ece`。
- `road3.vehicle --model "$OLD" --legacy` 使用
  `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx`
  `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`。
  `$A/vehicles/legacy/report.json` 为 `5d5f488ef6996c1c41080413a47b09251ba7e1b9bb1b446d70a1604bb79d325d`，
  2,710 个局部输入，2,491 个允许 IoU，目标候选命中 2,447，按置信度最高的车取框仅 136 次命中。
  从无可评分框到有可评分框的 11 次过渡中 6 次首帧命中，包含一次无实测框引起的间断。
  pytest 147 passed、1 skipped。单测覆盖 ROI 保持、遮挡期间无 IoU、出视野及无再命中的段落。

### Handoff

固定裁剪诊断测量的是候选是否存在，不是身份恢复、控制或板端速度。后续比较三类候选和同后端内存模拟。
旧九类契约不变，人审及板端原生验证待完成。

## 2026-12-18T13:27:42+08:00 · 训练权重筛选、导出追溯及三类 YOLOv8n 未遮罩基线

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `ef0e5544afa4723679fc6eae71f9e4f826f239a5`。本条提交用 `git log -1 --format=%H -S '训练权重筛选、导出追溯及三类 YOLOv8n 未遮罩基线' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.select --device cpu --batch 4` 在未遮罩 480 图上核对完成记录和检查点，
  `$A/selection/yolov8n_screen.json` SHA-256 `edff75d127e5aa1c21f13794453664cec09f6ce0eae5c056fe94e87f2723f5e1`。
  两个已登记权重召回和点选计数相同，保留 `$A/runs/yolov8n_screen/weights/best.pt`
  `28547d2e006c3953d0c6b6a51dfdb626f55298300e41e9545be8cc369ab658c8`。
  导出和转换复核训练参数、数据索引、权重和可选筛选报告。有误选或召回缺口仍仅可用于对照。
- `road3.convert` 在改动导出器前用 `47b6a8ee25ee3f96e0827d7dca82e4a4af44c248` 相同逻辑
  补跑 `$A/rknn/yolov8n_screen-640-fp16-check/detector-rk3588-fp16.rknn`
  `b07d0ff93d0963ca4f75d3ab079fc2efdf37a88e55cf4792a8189913d40c890d`，
  清单 `174cb5b29d3b7d8f4f3cc6b36fd6a24ced3958ad454caa09ed73ff03b90a53e1`，
  标签 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。
  遮罩图原始输出与第一次构建一致。C++ 遮罩/未遮罩 4,843/5,734 框通过。
  `road3.evaluate` 输出 `$A/predictions/yolov8n_screen-640-fp16-plain-sim-v2.json`
  `854ae2a0897280661b11683e7ef42a807f300f651e07e2354a3ffb2fd2d31a15`。
  同后端召回 60.99/66.77/77.73%，旧 53.31/27.77/73.61%，模拟正确 827 对 496，错 84 对 70。
- `$A/host-debug/test_detector_profile` 为 `9efd9f8a211f8e915d2b545126b92dad15ee5ffa7dfcf68e7772b657bcc9556e`，
  主机三份新旧清单、C++ 语法、CTest 34/34、pytest 145 passed、1 skipped。

### Handoff

11s 仍在训练。计划在困难集追加微调，继续使用未标定的固定阈值作对照。板端离线、人审未完成，
不更新公共契约。

## 2026-12-18T13:20:39+08:00 · 中断续训实测和未遮罩 YOLO11n 量化复核

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `726f104ca251249ef10441ebbd7e336921d07832`。本条提交用 `git log -1 --format=%H -S '中断续训实测和未遮罩 YOLO11n 量化复核' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- GPU 首轮 YOLO11s 进程在第 15 轮中途退出 143，未确定终止原因。`$A/runs/yolo11s_screen/weights/last.pt`
  SHA-256 `005750619f4fa5b724a19de4eb6f1eaa502779dfc1a4895cda064eae972fe8e6` 包含已完成的 14 轮、
  EMA 和 255 项优化器状态。原目录保留。`road3.train --resume` 继承到独立 `$A/runs/yolo11s_screen_r1`，
  `inputs.json` 为 `43d5bd3b45bd36ba76ac5d135a50740e0c0d46effe7d3e66db5289dd6369a503`，
  `args.yaml` 为 `779dc63c206f96ab20e7fd248005859d3a352bb56f5b5adf43af7a7292636123`。
  已观测从 15/30 恢复，首个恢复轮结束后下轮关闭 Mosaic。`pytest -q .../test_road3_train.py` 8 通过。
- 同源 `$A/rknn/yolo11n_screen-640-fp16-check/detector-rk3588-fp16.rknn`
  `01fa1a911960d4569e906d791459719caebcf70f722c32dd1c05138da497e515`，清单
  `6398c39e8190c53980f0c9e29828adbc63840bbf474963b589d0be0bcc488e76`，标签同上次提交。
  `road3.convert` 重新 build 后产物哈希变化，遮罩 `simulator/raw.jsonl` 和原 FP16 完全一致。
  未遮罩 480 图 5,560 框 C++ 核对成功，`unmasked/cpp.json` 为
  `8ce89b2ff644dd1a314254cdb5c73d1153b5cb159bb628c8f835493f325f10f5`。
  `road3.evaluate --floating` 输出 `$A/predictions/yolo11n_screen-640-int8-plain-sim-v2.json` 为
  `d733a74503d2c4bb96574f8ed374e58b52ae096ba9c10ed2ac716923a125764c`。
  三类 INT8 召回为 59.57/60.03/75.32%，FP16 为 59.57/62.12/75.67%。
  人员增幅不足，骑行者量化损失 2.09 个百分点，模拟误选 111 对基线 70。

### Handoff

以同源未遮罩对照为训练筛选依据。遮罩结果低估了这次量化损失。保持旧契约，继续完成 11s 筛选和二次训练。
开发板、真实误重捕、人审及吊舱均未验证，协调消息工具仍返回本机传输错误。

## 2026-12-18T13:14:50+08:00 · YOLO11n 首轮量化与可回退的交互式配置

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `47b6a8ee25ee3f96e0827d7dca82e4a4af44c248`。本条提交用 `git log -1 --format=%H -S 'YOLO11n 首轮量化与可回退的交互式配置' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.convert --ptq "$A/ptq-v1" --simulate 480 --probe "$PROBE" --unmasked "$A/unmasked"`，
  输入与上一条 YOLO11n FP16 同源。`$A/rknn/yolo11n_screen-640-int8/detector-rk3588-int8.rknn`
  SHA-256 `aa962e52f931e075febaf7af492f7ee021235a6e15416f8c0e8f56b9fda1d826`，
  `detector-manifest.json` 为 `8d4a090888134d62f058be62b854f0137b9b196bbe077fee835ad6806936c745`，
  `road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。
  Toolkit 内存模拟逐框与 C++ 匹配 4,683 / 5,547，分别对应遮罩及未遮罩各 480 图。
  `simulator/cpp.json` 为 `46d712cecea4217719d9ae1d071b0161e5d53dbde4eec07ebab66252882c9f9d`，
  `unmasked/cpp.json` 为 `c0c6e485a1dde550ccea5992e36c2f481cb165f52bdf53e5b55767aabcc6c22c`。
- `road3.evaluate --floating` 同后端自动 proxy 的人、骑、车召回为 61.56/63.72/75.63%，
  相对 FP16 下降 0.71/0.32/0.00 个百分点。相对重建九类人员只增 7.32 个百分点，居中模拟误选 109 对 70。
  `$A/predictions/yolo11n_screen-640-int8-sim-v2.json` 为
  `9707e040089c4ddfda1c1d8d11b2b050d0433aec095abd70dbf1ff382d298df1`。
- `road3.stage`、`sha256sum -c SHA256SUMS`、`test_detector_profile --config ...` 均通过。
  `$A/staged/<目录>/SHA256SUMS` 逐包包含模型、标签、清单和交互配置。该文件 SHA-256 分别为
  `legacy` `23c9ab7095ac8bcbe70b0925024e93a0244fa9f9e808cad3c0802c2b7227c6a4`，
  `yolov8n_screen-640-fp16` `bf71ebc54efb67a8db2033d13d4ec1443fa62b11c8827efd9003b5cf6ed992f4`，
  `yolo11n_screen-640-fp16` `905272f42ebe7d085614e2c06005562d0627e645a4a3df7a6864445fa67b8d60`，
  `yolo11n_screen-640-int8` `0b65d2656294a27518c9763df95e0ac1c5d8bd5b03d87f76b92d6c8c5d56125b`。
  `$A/host-debug/test_detector_profile` 为 `6fef3f91aa455805190ffe584cdf2f78b6618012f74c60cd60061aa64bb5643a`。
  x86 Debug CTest 34/34，pytest 126 passed、1 skipped，运行库相关源文件 `g++ -fsyntax-only` 通过。

### Handoff

仅限主机。共用 C++ 清单校验器，未执行设备加载、延时或误重捕测试。板端离线，人工复核待办。
继续补齐未遮罩 FP16 对照、11s 及困难样本微调。协调者请保留九类契约与现行控制授权条件。

## 2026-12-18T13:01:41+08:00 · YOLO11n 三类筛选和部署解码器逐框核对

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `40da260940f54f3ecb8bb8164e31aba9e3bc1f13`。本条提交用 `git log -1 --format=%H -S 'YOLO11n 三类筛选和部署解码器逐框核对' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.train` 训练 30/30 轮。`$A/runs/yolo11n_screen/weights/best.pt` SHA-256
  `52add79ecf35daba2178dc73f714eaaad831c8f6bab3615247cbe34c97a1a3d6`，
  `completed.json` 为 `52a3892dba355666e6ecc6ebeb644ab3e07353e74bebfb2888d0ec00645e0194`。
  `$A/onnx/yolo11n_screen-640/detector.onnx` 为 `4b4ffb933c5b833a1bc259104cc1dae7ccf02ac673fd38f7aae6c1dc1d362a73`。
  `road3.export` 64 图 538/538，最大坐标差 0.00599 px。`road3.occ` 258/258，平均最佳 IoU 0.763，
  首次再命中 182，`$A/occ/yolo11n_screen-640/report.json` 为
  `df59d156af691d44bf3d211c3d5e83ea60f96eaaacddfdb76eaf9a100e4a24ee`。
- `$A/rknn/yolo11n_screen-640-fp16/detector-rk3588-fp16.rknn` 为
  `e83d544a9c54dfcfa1f5573992a4bf6d682651a9bf84b3d14aa987e64f4d2b81`，
  清单 `detector-manifest.json` 为 `a6f0e74eacde8568463e97f3c1ea0397cad6a517a15aa350bcd416da53f3ea97`，
  `road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。
  主机清单双重校验通过。`$A/predictions/yolo11n_screen-640-plain-v2.json`
  `eabde8de6752ceb1b087ef057c670e84e55627020e6ed358d40294e5e6a425ad`。
  未遮罩 ONNX 召回 59.48/62.12/75.63%，误选 108，均逊于本轮三类 YOLOv8n。
- `cmake --build "$A/host-debug" --target road3_decoder_probe -j2` 生成
  `$A/host-debug/road3_decoder_probe` 为 `f7bd9a82d20a6d95945c5b12c35aca1f2f6d3a9a3e6c3083fb8958643b1a799a`。
  `road3.decoder` 对旧/8n/11n ONNX 各 64 图，659/545/538 框匹配，最大偏差 <0.0001 px。
  pytest 125 passed、1 skipped。`road3.baseline` 产生的 `$A/rknn/legacy-rebuilt/host-rebuilt-legacy.rknn`
  `7fc43a2bf5f3b93959be1868c611a502e547ace4726fea5e3870fa305b15f804` 与存档不同。
  同一源图重建后 480 图 FP16 内存模拟 5,708 框通过 C++ 对照，`simulator/cpp.json` 为
  `769a7c41f7455b081bca60d77ee30f003801d6411e46f611c77de139e43bb524`。
- `road3.evaluate` 自动 proxy 上同后端 FP16 人/骑/车召回，旧 54.24/29.05/74.23%，
  8n 63.34/66.61/78.23%，11n 62.27/64.04/75.63%。`$A/predictions/yolo11n_screen-640-fp16-sim-v2.json`
  `73a0e9073fba4098f226c7b64f94745dca9d24176b434e1cd4d853b4078b9300`。

### Handoff

保留旧板端包，当前结果限主机，不能更新公共契约。继续 YOLO11s、11n INT8 和重复核对其他候选。
板端及人工审核仍待完成。协调工具重试失败，提交可按分支和路径核对。

## 2026-12-18T12:49:35+08:00 · 训练集内挖掘、确认阈值和固定 ROI 计时工具

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `e9c131ce67f1201db7019448c4a1b2812f3b4046`。本条提交用 `git log -1 --format=%H -S '训练集内挖掘、确认阈值和固定 ROI 计时工具' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- `road3.mine` 用上条同一份 YOLOv8n ONNX 预测 5,940 个新训练窗口，其中 1,500 个疑似无人两轮车。
  `$A/mining-v1/mining.json` SHA-256 `d4b1eff8d6a2840f07b4bd3a4d018fa8a7f5974047493e68aaa05c8fffefb69e`，
  `scores.jsonl` 为 `f7f993d19473d26e5c458e03ca123e1439dc27119770432a35f4954d302f9abf`。
- `road3.refine --batch 2`，使用已列明的 YOLO11m 检测和姿态权重，复查 5,121 个
  候选（达到采样上限后跳过该类），实际新增 1,276 个，按中心分别为人 832、骑行者 125、车 170、
  空置两轮车 49、背景 100。`$A/data-v2/teacher.jsonl` 为
  `3d29f958864f083725b6ac2755ca0697a62bffc92b1e0cb3a27a030b4af50137`，
  `report.json` 为 `ca2b2a78322dae0eb43f626381490c663b478388bf1de63b58b6b319c6859ddd`，
  `train.jsonl` 6,476 条 `2211c0fddffc5f36b6d9f7f3a835a51be0ee97b8f394456a8e59abf4d03a86e5`，
  `proxy.jsonl` 480 条与 v1 一致。`road3.ptq` 1,000 张，`$A/ptq-v2/calibration.json`
  为 `f99b2fbbbdbcce8ab98e9d4cad58b69a25be908ea82c4fdcf5e5b4939bafdafd`。不能将教师支持视为人工真值。
- `road3.evaluate` 升至 `road3_v2`，点选保留忽略区候选及全部 >0.50 的竞争实例。点选统计以本版为准，
  保留旧证据。`$A/predictions/yolov8n_screen-640-official-plain-v2.json`
  `ab5c8f40379aaef0c2616100542506bdb96792fa5232831b17f871b69ae1c344`。
  旧/新未遮罩模拟正确 496/828，错误 67/84，新模型 49 次对应另一标注对象，24 次类别不符，
  11 次 IoU 不足。另有 819 次检出但初框 IoU 不满足。未调整控制逻辑。人工确认前不改上线阈值。
- `python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 为 123 passed / 1 skipped。
  主机 CMake Debug 及 CTest 34/34，`$A/host-debug/test_detector_profile`
  `927880e7731528bf3bac146d4a969ddddbada4648424c52c6a27b9a66af4ff7f`。
  上条 g++ 语法检查命令追加 `rk3566/nanotrack_v3/tools/road3_roi_benchmark.cpp` 通过，
  实包核验及合成日志解析通过。未在板上链接执行。

### Handoff

当前只供主机研发。板端恢复后请开发板任务使用文档中的原生 Debug 定序工具及独立完整链路对照，
优先记录旧九类结果。暂不采纳公共契约变更。下一步完成 11n/s 与二次微调、量化差异检查，
人工标定和冻结评测待审核。协调消息工具首次返回传输错误，保留 Git 记录供协调方核对。

## 2026-12-18T12:27:45+08:00 · YOLOv8n 首轮对照和原图裁剪诊断

`codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
上一步 `862e410b3a9a0aa05755eb9362bfcbe33d5caaa8`。本条提交用 `git log -1 --format=%H -S 'YOLOv8n 首轮对照和原图裁剪诊断' -- docs/progress/detector-training.md` 定位。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。
命令与证据口径见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。

- 运行 `road3.train` 30/30 轮，`$A/runs/yolov8n_screen/weights/best.pt` SHA-256
  `28547d2e006c3953d0c6b6a51dfdb626f55298300e41e9545be8cc369ab658c8`，同目录上级
  `completed.json` 为 `5dfa110e576b8b786ee1ee665be14934804b383a018ecc740323236d018c80a6`。
  `road3.export` 的 `$A/onnx/yolov8n_screen-640/detector.onnx` 为
  `3e00ee681d253bee783679ccea751a425d5b75088b141a9a16b8d437f66805e5`，64 图匹配 545/545。
- `road3.convert` 生成 `$A/rknn/yolov8n_screen-640-fp16/` 下 `detector-rk3588-fp16.rknn`
  `816839fdde02efdf5f4244efb7bdb1a608c33fa6e4023def0991726317a17e70`，
  `detector-manifest.json` 为 `b2476784174b3b63398e3c5f5227fa20f00e3bd8b916dbbf8f8dd143a585fcdb`，
  `road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`。
  主机 C++ 读清单通过。`road3.predict` / `evaluate` 对 480 个自动 proxy 的人/骑行者/车召回
  ONNX 为 63.38/66.77/78.23%，内存 FP16 模拟为 63.34/66.61/78.23%。
- `road3.unmasked` 的 `$A/unmasked/proxy.jsonl` 为
  `388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab`。
  `$A/predictions/yolov8n_screen-640-unmasked-metrics.json` 为
  `7838a8bad70c605827921ef458e4c98625276522496ec4de0612bad81f376c2f`。同图旧/新 ONNX
  召回 53.26/27.93/73.65% 与 60.85/66.77/77.73%，误报每百次 350.63→219.58。
  模拟中心点选 128 初框错误 64→84，人员召回增幅及错误数未到目标。未用它标定正式阈值。
- `road3.occ` 主机车辆专项，`$A/occ/{legacy,yolov8n_screen-640}/rois.txt`
  `e553bb20513f750471fcbddf160b6910727d446d6eeb29dd01296491036a9718`。
  258 可见帧命中 255→257，平均最佳 IoU 0.782→0.761，遮挡后首次命中 184→182。
  两份 `report.json` 分别为 `3dc0f5fe0fab4451177bdd6fa52d42e3109b6df8ea56fed3d8858c82e6aa7ba8`
  和 `22d897495b5d4c38ddd4f6558b874ccb8d3021453b79331d00639d7fdf583c56`。不推断实际跟踪成功。

### Handoff

不切换模型，不更新公共契约。下一步比较 YOLO11n/s、挖掘训练集困难样本及检查误选。
人工标定和冻结集待审核，开发板离线，按用户要求先做主机。无板端或真实吊舱验收结论。

## 2026-12-18T12:14:44+08:00 · 主机 RK3588 转换与类别适配

同一分支 `codex/detector-road3-rk3588` / `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，
基线及上一复核工具提交 `537fee8ea79313849ea2bb059a0eb44255b36a6f`。本条结果查
`git log -1 --format=%H -- rk3566/nanotrack_v3/include/detector_profile.hpp`。
实际命令、权重路径和哈希见[复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。
A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。

- 执行 `road3.ptq` 生成训练来源 1,000 张，人/骑/车/背景 290/270/290/150，190 张平均亮度 <70。
  `$A/ptq-v1/calibration.json` SHA-256 `7ec37126fcf92e523ca069c147de0c5bc295cc9233b3bb39debf7099071a3e7d`，
  `samples.jsonl` 为 `288f777083e132d8dcef5eb6052b0dce03a08021a513a70235beba6e76705ff6`。
- `road3.export --smoke` 公开 YOLO11s，`$A/onnx/smoke11s/detector.onnx` SHA-256
  `a1f397200424a6b49851d18811243178f96375c10726262653345efa5c21e645`，8 张图上 PT 与 ONNX 匹配 79/79。
  `road3.convert` 输出 `$A/rknn/smoke11s/detector-rk3588-int8.rknn`
  `a23ab0cf34946f8f564b22064193f8150ca8606c4fa0e58b895aa66e0bfdf39b`。
  Toolkit2 2.3.2 报告输入和六输出变为 int8。4 张图的内存模拟器执行成功。此为 COCO 转换探针。
- 桌面 CMake Debug、RKNN 引擎与 main 的 g++ 语法检查通过，CTest 34/34。头文件
  `rknn_api.h` SHA-256 `c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a`，
  `native-lib.h` 为 `32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f`。
  `$A/host-debug/test_detector_profile` SHA-256 `7d7dcfb0fa74e789b323fa1d442d84504fc6a4f6a8be0805c8057b5a4d98b258`，
  `test_a8_adapter` 为 `e38dd72ee1313dbad3ce22d43264850af4ae56e2baf2b57fcbc6292b97890153`。
  旧 `/home/u20/single-object-tracking/artifacts/pod-main-5e24d55-20261215/payload/models/detector/detector-manifest.json` 对应旧 RK3588 FP16 模型
  `8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c`，主机 C++ 读取九输出成功。
  Python 115 passed、1 skipped，浏览器另测。下一步转换实际完成的三类模型并逐包核验。

### Handoff

候选分支以 manifest `road3_v1` 和顺序一致的标签显式启用。车辆专用规则保持 ID 2。
新增类不授权控制。请勿修改公共契约或进入生产交付，主机模拟没有开发板时延和实际 Runtime 兼容性证据。

## 2026-12-18T12:08:33+08:00 · 三类评测与人工复核入口

分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`。
基线及上一数据提交 `c98397a6a7df523158ca5f639dd20e736aa74343`，本条提交由 `git log -1 --format=%H -- rk3566/nanotrack_v3/tools/road3/review.html` 查询。
目录 A 与下文相同。执行 [复核及旧模型命令](../../rk3566/nanotrack_v3/docs/road3-rk3588.md) 中
`road3.predict --legacy` 和 `road3.evaluate --split proxy`，输入 `$A/data-v1/proxy.jsonl`。
旧 `/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx` 已复核 SHA-256 `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`。
输出 `$A/predictions/legacy-proxy/raw.jsonl` SHA-256 `0c4b9a89309aeaa55319d392cb706acd86dd396b1c3f4896042c1e98ac004a67`，
同目录 `metrics.json` SHA-256 `183a16a69fe35b095ff267f63ed077d8dad058826c14feb2ca984fb771828d2a`。
在 480 张自动标签遮罩 ROI，固定阈值 0.25、按预测几何合框，三类召回 54.19% / 29.05% / 74.19%，
32–160 像素 58.59% / 16.16% / 76.22%，每百张 336.04 个未匹配候选。mAP50 0.42863，mAP50–95 0.22626。
只作训练参考，旧模型可能见过 proxy 来源。无人工真值，不是正式基线或真实点选错误率。

`env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_review.py` 通过 10/10，含一次临时环回端口的 Chromium 合成数据测试。
`env PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests` 115 passed、1 skipped（浏览器已分开跑）。正式复核 0/900。
下一步完成 YOLO11 主机转换、分支内模型适配和同样本对照。

### Handoff

不请求变更公共契约。人审未完成前禁止把预标、自动代理指标和模拟点选用于验收。

## RK3588 Road3 主机端研发 · 数据基线

时间 `2026-12-18T11:51:01+08:00`。状态 `training_in_progress / promotion_held`。
分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`。
创建自 `5e24d5559539893e725d10ce8a2d39bd27706d80`，执行
`git merge --ff-only 8e327c6589aa7b7423c34e70d2097539ff36f814` 后与 main 相同。
本条与本次实现一起提交，结果可查 `git log -1 --format=%H -- rk3566/nanotrack_v3/tools/road3/sources.py`。
已核对 Debug@260781b、双窗口@291e62d、数据集@6b927bc、实验@742b1f2、A8@23ec614。
仅消费 main 已集成代码。原根工作树未跟踪的文档与演示材料未动。

本次 `A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`。初始权重及 wheel 的路径、哈希和实际命令见
[主机复现文档](../../rk3566/nanotrack_v3/docs/road3-rk3588.md)。
在 RTX 2060 6 GB 执行 `road3.supplement`、`road3.dataset`、`road3.prepare_review`。
本地 2,309 个辅助候选保留 810 个（骑行者 138）。
独立训练集 5,200 张，其中常规 ROI 2,600、扰动 1,040、全图 780、背景 780。
源图短边 32–160 的裁后标签人 5,455、骑行者 2,278、车 20,730。允许同帧多次采样。
自动 proxy 480 张。训练器报告两个重复框已去重。独立空车负窗仅 2 张，需专项补强。
`$A/data-v1` 中原始复核建议有重复/纯色窗，保留旧清单并在 `$A/review-v1` 替换标定 1、冻结 12 张。
三类评测建议 300/600 张，尚无人审，不能据此调阈值或宣称收益。

| 相对 A 的工件 | SHA-256 |
| --- | --- |
| supplement/accepted.jsonl | `c744caf7285dd22a938feff524738b16ae3bcbc7a6cdf4bb22acdddd85272de3` |
| data-v1/report.json | `9e29e20c34815d419f5c468d54ae1eea3549778d71abb09a31cc2c286e2c1e75` |
| data-v1/train.jsonl | `f7f4ef5b227e59424c31c927f5c69798c4664ed969f6ebc0d8ecaa40288c2c9d` |
| data-v1/proxy.jsonl | `23806e16940e03267eb546c1e995d2a4fd4b80b25cc0290009de1aca15ace4ac` |
| review-v1/selection.json | `547a5e420237a0cb16940fdaaa499cc28400aa3bccf5ddcd40ec0d0eaea75389` |
| review-v1/calibration.jsonl | `4b72f54728bdd1a82d65592a884cae7158b93eaaebbc69e94c8cfbb7f95ac122` |
| review-v1/frozen.jsonl | `5f678bfe459d24c4fde9059ee97c5cc1671c63d25556f4b1d0296890d1e8f0b7` |

执行 `env PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -p no:cacheprovider rk3566/nanotrack_v3/tests/test_road3_data.py` 得到 7 passed。
`road3.train` 的 YOLOv8n 筛选已启动，AMP 预检通过。第 3 轮自动 proxy mAP50 0.52769，
训练尚未完成。下一步做统一旧模型评估、人审锁定流程、候选训练与 RK3588 转换。
历史开发板只读连通性检查 `ssh -o BatchMode=yes -o StrictHostKeyChecking=yes -o ConnectTimeout=5 neardi@192.168.1.106` 返回 No route to host。
用户明确先完成主机端工作。

### Handoff

请协调者保留旧基线和公共契约。开发板原生 Debug、交叉编译与人工吊舱验收均未开展。
不接受自动预标为人工真值，不替换已部署模型。以下为此前历史记录。

## VisDrone9 历史基线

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
