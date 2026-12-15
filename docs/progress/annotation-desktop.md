# 单人桌面标注工具进度

## 2026-12-01T20:54:43+08:00 首版桌面闭环

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，基线 `291e62d1cb4211cf32b2dfc160ade78305774044`。该任务独立于现有板端验证和生产交叉编译；未修改协调者的 `STATUS.md` 或 `integration-contract.yaml`。
- 新增单人 PySide6 标注界面和 SQLite 项目：导入视频、完整目标/局部目标、逐帧画框与状态、同类干扰框、连续事件、双向区间传播、候选/真值/估计分层、确认保护、撤销重做、导入既有 `frames.jsonl`、导出带哈希的逐帧包。推理进程与界面分离。SAM 不在首版依赖中。
- 测试输入 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`，SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`，1920×1080、30 FPS、271 帧。评测目标为现有 `ground_truth/car_002`，仅在其 `bbox_valid` 可观测帧算普通 IoU，遮挡估计框未计入。
- 神经网络候选权重：FEAR `/home/u20/single-object-tracking/repos/fear/evaluate/checkpoints/FEAR-XS-NoEmbs.ckpt`，SHA-256 `8efe7dfd3498e385f332fd655f360a848d723f5fd77c2d433b2c084029616be5`；SiamABC `/home/u20/single-object-tracking/repos/siamabc/assets/S_Tiny/model_S_Tiny_v1.pt`，SHA-256 `556f790e13969c009d657eddbea3fdcea9ccf3c7fdf399fd56dc6f2e8f91c058`。二者实际使用宿主 GPU 运行，CSRT 是 CPU 备用后端。
- 实际执行三种模型 0–270 帧预标注，均产生 271 帧结果。FEAR 遮挡前 0–209 帧平均 IoU `0.728`，重现后 230–270 帧 `0.686`，其中 1 帧低于 0.2；CSRT 分别 `0.726` / `0.793`，后段 0 帧低于 0.2；SiamABC 分别 `0.729` / `0.794`，后段 0 帧低于 0.2。SiamABC 以人工确认的第 230 帧重置后，第 230–270 帧平均 IoU `0.879`，0 帧低于 0.2，因此作为首版默认引擎。FEAR 同帧重置后段 IoU 仅 `0.434`，不作为默认模型。
- 输出日志保存在 `/tmp/annotation-{fear,csrt,siamabc}-car002.jsonl`、`/tmp/annotation-{fear,siamabc}-car002-reanchor.jsonl`；SHA-256 依次为 `65aa88eba910cec5320f1991c4d12b1dff980271205bb1b58c960f7e3f8a82b2`、`087751e471edc43429d114cca1ee6e6f40d333d9b3157cfe41b04c199e0b2f`、`da982941fb01566e46f8655f7c7e20e476f2cbaa7801c615cea361e3d5269349`、`3f3c86badb251ce2830cb0242b0df7bad19b8608ba231f86d6472447c55c0b5f`、`f4952d42e8d4dd9bdcb25da9619d5f2131371c2a551c3949b8a525f691211d3d`。
- 本机独立界面环境 `/home/u20/single-object-tracking/.venvs/annotation-desktop` 装入 PySide6 6.12.1、OpenCV contrib 5.1.0.95。实际运行单测 `4/4 PASS`；Qt offscreen 打开真实视频及 `car_002` 271 帧并定位完全遮挡帧通过；通过 Qt `QProcess` 发起 CSRT 0–3 帧推理并收到 3 帧候选；SiamABC/FEAR GPU 命令行推理完成。未声称真实桌面人工验收、跨视频泛化或开发板证据。
- SiamABC 初始化日志改写入 stderr 后，最终协议以第 230–232 帧跑通，stdout 恰为 3 条 JSON 候选；`/tmp/annotation-siamabc-cleanstdout.jsonl` SHA-256 `ed4078785984d79930dfd0ca04af4be0b6d01b7c8b9d4509e780cbd8b017b3dc`。
- 下游影响：此工具输出的可观测真值与估计框分开，算法评分程序应只消费 `bbox_valid=true` 的人工确认真值。当前仅在 `car_002` 单段视频比较模型，需增加形变、局部目标与不同场景人工标注后再宣称广泛优于其他模型。多人协作与 SAM 辅助列后续 TODO。

## 2026-12-01T20:57:00+08:00 画布与播放操作补齐

- 在同一独立工作树补齐连续播放/暂停、鼠标滚轮缩放和中键平移，画布框坐标仍映射到原视频像素。该补充将与本条记录一同提交。

## 2026-12-01T21:34:43+08:00 X11 Qt 启动依赖修复

- 用户在实际桌面运行 `./.worktrees/desktop-annotation/run_annotation_desktop.sh` 时报告 Qt `xcb` 插件无法加载；检查 `ldd` 确认缺少 `libxcb-cursor.so.0`，`dpkg-query` 确认未安装 `libxcb-cursor0`。起始分支 `codex/desktop-annotation@2014810672f9e84c12ea27b9ec14e609f0e924b6`，工作树原有启动脚本可执行位修改由用户操作产生，保留该位。
- 从 Ubuntu Jammy 镜像取得 `libxcb-cursor0_0.1.1-4ubuntu1_amd64.deb`，`/tmp/libxcb-cursor0_0.1.1-4ubuntu1_amd64.deb` SHA-256 `c9b5d1ad4af57397b1bd77e0a92750e34419def134c0282a0836ae9efc07cf64`；解压到忽略目录 `/home/u20/single-object-tracking/.venvs/annotation-desktop/xcb-libs`，其中 `usr/lib/x86_64-linux-gnu/libxcb-cursor.so.0` SHA-256 `729297e66519bdb0df3ac8d5a2950e2e09b1e8d0b9eeea33250fce57a27aafa3`。未修改系统包。启动脚本在该目录存在时设置 `LD_LIBRARY_PATH`，文档说明系统安装及本地解压两种方式。
- 实际 `LD_LIBRARY_PATH=... ldd .../PySide6/Qt/plugins/platforms/libqxcb.so` 确认 `libxcb-cursor.so.0` 已解析；在不受限的临时 X11 显示器上执行 `xvfb-run -a timeout 6s bash run_annotation_desktop.sh`，程序运行至超时，退出码 124，期间无 `xcb` 插件错误。受限沙箱中的同命令因无法连接虚拟显示器失败，不作为应用缺陷证据。尚未取得用户真实桌面窗口的人工确认。

## 2026-12-01T22:06:30+08:00 桌面逐帧卡顿修复

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `4d507485e87c162add0288241450f9cb8ab1ca94`，起始工作树干净。统一测试视频仍为 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`，SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`，测试标注为该目录的 `ground_truth/car_002`。
- 复现：在 PySide6 offscreen 中导入真实 271 帧标注、窗口显示后连续切换第 30–59 帧，`seek+paint` 平均 `184.3 ms`，最大 `246.6 ms`；`cProfile` 对 10 帧显示 OpenCV `VideoCapture.set` 占 `1.183 s/10`，时间轴数据库和绘制约 `0.093 s/10`。根因是连续播放时每帧都对 MP4 执行随机定位。
- 修复：对连续帧直接顺序解码，保留最近 12 帧供前后查看；同帧编辑复用画面；滑块拖动结束后再定位；时间轴按目标缓存状态/事件并在编辑时失效；画布缓存已转换和缩放的底图，框操作只重绘覆盖层。所有坐标仍为原视频像素，不改变候选、真值和估计的分层。
- 实际运行 `python -m tools.annotation_desktop.benchmark_ui`（解释器 `/home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python`）：第 30–59 帧平均 `16.51 ms`、中位 `12.70 ms`、最大 `130.33 ms`，最大值为第一次随机跳到第 30 帧；`--start 0 --count 30` 连续播放第 0–29 帧平均 `13.69 ms`、最大 `21.44 ms`。独立时间轴重绘均值从约 `7.2 ms` 到 `2.7 ms`。这些是本机 offscreen 数值，不代表用户真实 X11 显示帧率。
- 实际运行 `python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -v`，`5/5 PASS`；导航回归覆盖顺序、回看缓存和随机跳帧帧号；`python -m compileall -q tools/annotation_desktop` 通过。`xvfb-run -a timeout 5s bash run_annotation_desktop.sh` 在临时 X11 中运行至超时，退出码 124，无 Qt 插件错误。真实桌面的播放流畅度仍待用户复测。

## 2026-12-02T11:25:57+08:00 项目重新打开与最近项目

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `6a4e43dd24172f7340bf687ed0c03fc6fe015934`，起始工作树干净。用户报告在“新建/打开项目”中找不到此前保存的项目；代码确认该按钮误用 `getSaveFileName` 且仅筛选 `.sqlite`，未记住最近位置，窗口也不显示当前项目路径。
- 改为独立的“打开项目”“新建项目”“打开最近项目”：打开使用已有文件对话框，接受 `.sqlite/.sqlite3/.db` 并提供全部文件选项；新建拒绝覆盖已有路径；Qt 设置记住最近项目；标题栏显示项目绝对路径。旧版首次打开对话框的默认目录为工作树，因此新打开入口在没有最近路径时从同一目录开始。SQLite 在获得写权限前先以只读方式验证项目表，避免误选其他数据库后写入标注表。评测标注包仍经单独的“导入已有标注”入口导入。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -v`：`8/8 PASS`、退出码 0，覆盖 `.db` 项目打开、最近项目重开、缺失文件不新建、其他数据库不改写和既有数据恢复。`git diff --check` 通过。对仓库工作树及 `~/Documents`、`~/Downloads`、`~/Videos` 的有限范围搜索未发现用户既有项目文件；不能据此断言用户没有保存在其他目录。真实桌面文件选择体验仍待用户复测。

## 2026-12-10T21:22:58+08:00 时间轴事件与候选框显示澄清

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `0e6034f24a18a2804960707a9324510c04665f8e`，起始工作树干净。只读检查用户项目 `/home/u20/sot-data/annotation-project1210.sqlite`：单目标 `1_full_object`；事件 `full_occlusion` 覆盖内部帧 0–20（界面第 1–21 帧），`valid_for_recovery_evaluation=false`，与第 1–3 帧 `visible` 冲突；该橘色段来自人工事件记录，不是预标注进度。内部帧 1（界面第 2 帧）`candidate_bbox_xywh` 与 `target_bbox_xywh` 均为 `[990,589,32,37]`，`review_status=manual_confirmed_visible`。当前视频 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4` SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`。
- 已确认帧默认只画真值框；增加“显示已确认帧的候选框”开关供比较，候选与真值数据仍分别保存。中轨鼠标悬停显示事件类型和界面帧范围；右侧列出事件并可单独删除误记事件，删除操作经确认且不修改逐帧状态/框。没有直接修改用户原项目。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -v`：`10/10 PASS`；`python -m compileall -q tools/annotation_desktop` 及 `git diff --check` 通过。另将上述用户 SQLite 以只读备份到临时目录并在 Qt offscreen 中打开：第 2 帧默认候选隐藏、真值显示；勾选后候选显示；复制项目中的事件删除后为 0 条，原项目仍为 1 条。此验证不代表用户真实桌面操作已验收。

## 2026-12-10T21:33:47+08:00 批量确认可见区间候选框

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `648faf0c6233248cfa662eddbf89d76edaa9618e`，起始工作树干净。输入为项目内选定目标的逐帧候选框与现有事件，输出为同一 SQLite 项目中逐帧可撤销的 `manual_confirmed_visible` 真值；未修改用户原项目 `/home/u20/sot-data/annotation-project1210.sqlite`，也未生成模型或二进制文件。
- 新增“批量确认候选框（至终点）”：当前帧与右侧终点形成闭区间，预览显示待确认数和保留数，并要求用户确认已经逐帧看过视频。逐帧写入各自候选框，保留候选来源与已确认真值。遇事件区间、不可观测/已审核非可见状态、缺候选、估计框、干扰物框、越界框或明显跳框时整段拒绝；应用前重算计划防止预览后修改，数据库事务保证批量写入原子性。此功能只供人工核验后的可见区间使用，不自动判定身份或遮挡。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`：`14/14 PASS`，含弹窗拒绝/同意、事件与缺候选拦截、旧计划拒绝、候选来源保留和逐帧撤销。`python -m compileall -q tools/annotation_desktop` 与 `git diff --check` 通过。尚无真实桌面人工操作验收；下游应继续区分人工批量审核真值与模型候选，遮挡/出画帧需逐帧处理。

## 2026-12-10T21:58:14+08:00 部分遮挡候选框确认

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `cd39018d1350b9ce8eeb642ad42b5b1542ed26ca`，起始工作树干净。用户明确允许人工核对后的候选框作为部分遮挡帧的完整目标真值，无需另画目标框。此需求与 `rk3566/nanotrack_v3/docs/long-term-tracking-dataset-ground-truth-requirements.zh-CN.md` 第 9 节“部分遮挡时 `visible_bbox_xywh` 必填”的完整交付要求，以及原桌面工具“须另画可见部分框”的交互规则存在差异；先保留目标框与可见部分框的不同语义，未提供可见部分框时标为草稿，未改写统一真值需求文档。
- 单帧“确认当前框”可在 `partial_occlusion` 状态直接采纳当前候选作为 `target_bbox_xywh`；批量确认也可选择右上角 `partial_occlusion`，将连续区间中各帧候选采纳为部分遮挡目标框。`visible_bbox_xywh` 未经单独核对时保持 `null`，新增 `manual_confirmed_partial_target_only` 审核状态，导出元数据记录 `incomplete_partial_bbox_count`，`formal_evaluation_authorized=false`。若补画可见区域并再次确认，则可消除这一草稿原因。其他批量确认安全拦截仍有效。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`：`17/17 PASS`；包含单帧和批量部分遮挡候选确认、草稿门和补全后的正式导出。`python -m compileall -q tools/annotation_desktop` 与 `git diff --check` 通过。未修改用户 SQLite 项目；真实桌面操作及对完整真值需求文档的最终调整仍待人审。

## 2026-12-10T22:05:30+08:00 已保存可见部分框回显

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `2c59e509a9d0a4217b86c44bbd74f8ed383a30d9`，起始工作树干净。用户报告可见部分框确认后切帧返回不见；代码确认 `show_frame()` 只画当前编辑的 `visible_drawn`，不画数据库里的 `visible_bbox_xywh`。另有 `visible` 状态会把单独画的可见部分框替换为目标框的潜在静默损失路径。
- 只读检查 `/home/u20/sot-data/annotation-project1210.sqlite`：界面第 163 帧保留可见部分框 `[854.94,801.37,47.38,39.14]`，但 `target_bbox_xywh=null`、`bbox_valid=false`；第 164 帧是已确认的部分遮挡目标框而可见部分未标。原项目未修改。修复为部分遮挡帧从持久化字段回显粉色可见部分框；若新画可见部分框时状态不是 `partial_occlusion`，阻止确认并保留当前画框供状态纠正。缺完整目标框时界面提示导出仍为草稿。
- 实际运行桌面/存储单测 `17/17 PASS`，新增回归覆盖保存后切至下一帧再返回时的回显，以及错误状态被拦截且临时画框保留。将上述用户项目经 SQLite 只读连接备份到临时文件，在 Qt offscreen 中打开副本并定位界面第 163 帧，观察到保存框与粉色回显框坐标一致。`compileall` 和 `git diff --check` 通过；真实桌面人工操作尚待用户复测。

## 2026-12-10T22:20:25+08:00 用户修订评测与部分遮挡标注口径

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `9cd9869c4c0b8beb0eafcdcb35bfdc0bd12001bd`，起始工作树干净。输入为用户明确修订的标注与指标定义；未修改现有用户 SQLite、旧版数据包和历史评测结果，也未修改协调对话拥有的 `STATUS.md` 或 `integration-contract.yaml`。
- 用户决定：仅完整可见时使用 IoU；部分遮挡只标可见部分框，并以该框中心作中心误差真值；完全遮挡和出画以估计框中心单列统计，不能混为可观测位置精度。用户说明当前跟踪输出通常经 detector 修正为可见区域框。新文档 `rk3566/nanotrack_v3/docs/ground-truth-evaluation-policy-v1.1.zh-CN.md` 记录字段、指标、估计不确定性和版本边界；旧版需求文档保留历史内容并指向修订，冲突时以 v1.1 为准。
- 桌面工具单帧和批量部分遮挡确认现在只写 `visible_bbox_xywh`，完整目标框留空，`visible_bbox_valid=true`，`bbox_valid=false`；没有可见部分框仍需审核。导出元数据标记 `ground_truth_schema_version=1.1`、`evaluation_policy_version=full-visible-iou-other-center-v1`。逐帧 `annotation_policy_version` 防止旧项目未经重审就取得新口径正式授权；`legacy_policy_frame_count` 非零则保持草稿。用户项目中的旧标注不被自动迁移。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`：`18/18 PASS`，覆盖部分遮挡单帧/批量确认、可见区域回显、旧口径帧重审门。`compileall`、`git diff --check` 通过。另将用户 SQLite 经只读连接备份到临时目录，在 Qt offscreen 中确认副本的界面第 163 帧：仅保留可见部分框、`annotation_policy_version=1.1`；副本导出 `draft=true`、`legacy_policy_frame_count=270`，原项目未改动。未执行新的算法评测或板端验证。
- **Handoff / 待协调**：协调对话需将此新口径纳入下一版集成契约；评测负责人需修改 `scripts/evaluate_occ_video_1.py` 等评测器，分别输出完整可见 IoU、部分遮挡可见中心误差、完全遮挡/出画相对估计中心误差和缺框/估计覆盖率，并与旧版结果隔离。在评测器实际修改、测试和冻结前，新文档与工具导出不能视为新口径评测已完成。不得把辅助估计提升为精确可观测真值或让 detector 候选直接授权控制。

## 2026-12-10T22:36:22+08:00 小目标画布缩放与聚焦

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `f24bc812b760e4573b177b2bfee8a9e7a7ead93c`，起始工作树干净。原画布已有隐藏的滚轮缩放和中键平移，但滚轮以画布中心缩放且无显式控件；高倍率时重绘整张图像导致耗时明显增加。
- 新增放大、缩小、原始像素 100%、适应窗口、聚焦当前目标及显示比例；滚轮围绕鼠标所指图像位置缩放，最大为适应窗口比例的 32 倍。聚焦优先用当前帧人工真值/可见部分，缺失时用候选框。画布只转换并缩放当前可见的源图区域，画框时将屏幕矩形裁剪并映射回原视频像素；缩放和平移不改标注数据、视频或真值语义。
- 验证输入 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`，SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`。Qt offscreen 定位内部帧 162，聚焦 `[854.94,801.37,47.38,39.14]` 可见部分框后保存 `/tmp/annotation-zoom-preview.png`，SHA-256 `9d38187f4ac3cebb5841e683ea64bbb27c09f3189548084404d18f991d4ff1e8`；人工检查预览图中目标和框同处画布中央。该 1920×1080 帧在 640×400 离屏画布上连续 12 次缩放重绘中位 `0.48 ms`、最大 `0.77 ms`，不代表用户真实 X11 显示延迟。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`：`19/19 PASS`，其中新增回归验证指针锚点、14×12 像素小框的原图坐标、适应/原始像素和聚焦按钮。`python -m compileall -q tools/annotation_desktop`、`git diff --check` 通过。尚待用户真实桌面手工检查缩放手感；目前没有证据表明改用其他语言能改善此任务，先继续使用 PySide6。

## 2026-12-10T23:00:58+08:00 误画临时框撤销

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `79d2ffa0e7b16cd7000f7bfe5a96ad987e22d6aa`，起始工作树干净。用户询问误画框如何删除；现有未确认框仅能切帧清除，已保存框可用“撤销本帧”。
- 新增“撤销刚画的框（Esc）”按钮和 Escape 快捷键。拖拽中按 Esc 先取消当前拖拽；已画未确认时撤销最近一次画框并恢复同类型上一次临时框，其他类型临时框保持；保存、切帧或换项目时只清理对应临时历史。该功能不写 SQLite，已保存标注仍由原“撤销本帧”处理。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`：`20/20 PASS`；随后针对拖拽取消补充断言，单项回归 `1/1 PASS`。Qt offscreen 中实际打开窗口并以 `QTest.keyClick(window, Qt.Key_Escape)` 验证临时框被清除；`compileall` 与 `git diff --check` 通过。未修改用户项目或任何数据集；真实桌面 Esc 交互待用户复测。

## 2026-12-11T10:21:35+08:00 目标状态下拉框跨帧保持

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，起始提交 `24fe2b63c4dde701958ce7c87461f78abc719651`，起始工作树干净。用户要求右上角目标状态下拉框切换到下一帧时维持上一帧选择；旧行为在每次 `show_frame()` 时读取该帧已存状态并覆盖选择，连续标同类状态需要反复选择。
- 下拉框明确标为“待确认状态”，切帧和画面重绘不覆盖用户选择；详情区新增“已存状态”单独展示数据库里的当前帧值。打开项目或切换目标时重新读取当前目标状态，避免沿用另一目标的待确认选择。只改变下拉框或切帧不写项目数据库；单帧确认、状态区间与批量确认继续使用当前待确认选择。
- 实际运行 `timeout 90s /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`：`21/21 PASS`；新测试验证跨帧保持、已存状态显示、目标切换重置及数据库不变。`python -m compileall -q tools/annotation_desktop`、`git diff --check` 通过。未修改用户 SQLite；真实桌面连续标注体验待用户复测。

## 2026-12-11T10:41:32+08:00 遮挡期辅助估计溯源与不确定范围

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`；起始提交 `fdac29f2cd7e9e888a9739f702585570988693b0`，起始工作树干净。本任务未修改协调者拥有的 `STATUS.md` 和 `integration-contract.yaml`，也未改写用户现有 SQLite 项目。
- 按现行 v1.1 真值政策与长时真值需求第 10.2 节，在有辅助估计框时弹窗填写 `estimate_method`、`estimate_confidence`、`estimate_uncertainty_px`、`estimate_scale_uncertainty_ratio`、`estimate_basis_frames` 和可选说明。依据帧号采用从 0 开始的源视频帧号；前向法只允许先前帧，双向插值要求前后帧。取消弹窗不保存；已保存估计可再次打开修改。无估计框允许确认不可观测状态，`estimate_available=false`。
- 项目数据库沿用逐帧 JSON 和原有撤销历史，未做破坏性数据库迁移；导出 `frames.jsonl` 包含全部估计字段和 `estimate_available`。旧项目若有估计框而缺少完整溯源，导出 `annotation_metadata.json` 的 `incomplete_estimate_count` 增加，保持 `draft=true`，不得用于正式估计中心误差。辅助估计不写入可观测真值框，不改变控制授权。用户手册补充操作步骤。
- 实际执行 `/home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -v`，`23/23 PASS`，覆盖窗体保存与跨帧回显、导出字段、旧记录草稿门和撤销重做；`python -m compileall -q tools/annotation_desktop` 与 `git diff --check` 通过。测试使用临时 SQLite 和模拟画面，尚未取得用户真实桌面的人工操作验收；无模型或二进制产物。
- **Handoff / 待协调**：评测程序消费这批估计框时，须读取估计方法、依据帧和不确定范围，单列为相对人工辅助估计的中心误差；尤其不能用引用未来帧的离线估计证明在线预测能力。新评测器的实现与验证仍由下游负责。

## 2026-12-11T11:27:00+08:00 完全遮挡真值前向外推与评测口径 v1.2

- 分支/工作树 `codex/desktop-annotation` / `/home/u20/single-object-tracking/.worktrees/desktop-annotation`；起始提交 `abb4f9625b80bb44a9064755735cda9029f9216c`，起始工作树干净。用户决定：完全遮挡期的外推只使用此前完整可见的已确认真值框，不使用部分遮挡的可见部分框；不再要求人工填写中心或尺寸不确定范围，遮挡期只定性检查轨迹是否明显失常。
- 工具新增“真值前向外推估计框（至终点）”：至少两帧连续、当前口径确认且身份确定的完整可见真值；最近最多五帧中心线性拟合速度，最后一帧真值框尺寸保持不变。批量结果只写 `estimate_proposal_bbox_xywh`，已有人工估计不被覆盖；出画中心、状态不符、缺少可靠锚点或预览后数据变化会阻止生成。逐帧确认时可直接接受或重画位置和大小，原始自动框与最终估计分开存储，记录生成版本、依据帧及其真值哈希、人工调整和是否参考后续帧。后续若修改依据真值，导出会以 `stale_estimate_source_count` 保持草稿。
- 新 [v1.2 口径](../../rk3566/nanotrack_v3/docs/ground-truth-evaluation-policy-v1.2.zh-CN.md) 覆盖旧版辅助估计字段要求及评分用途：有估计框时仍需方法和依据帧，主观置信/中心半径/尺寸比例改为选填；完全遮挡/出画辅助框只供定性复核，不再给出相对人工估计的正式中心准确率。导出标记 `ground_truth_schema_version=1.2`、`evaluation_policy_version=full-visible-iou-reappearance-v2`、`occlusion_estimate_scoring=qualitative_only`；待确认候选和缺方法/依据帧的旧估计会保持草稿。可观测真值的 v1.1 语义不变，旧文档增加 v1.2 指针，不重写历史条款。
- 实际执行 `/home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_store tools.annotation_desktop.test_app -q`，`26/26 PASS`；覆盖部分遮挡框不参与外推、原始与人工框分层、撤销重做、旧口径锚点拒绝、过期计划拒绝、待确认候选和依据真值变化后的草稿门。`python -m compileall -q tools/annotation_desktop` 与 `git diff --check` 通过。测试使用临时 SQLite 与模拟图像，没有修改用户项目或统一测试数据；真实桌面逐帧操作尚待用户验收，无板端、模型或二进制结果。
- **Handoff / 待协调**：协调对话需采纳 v1.2 估计口径并同步集成契约；评测负责人需更新消费者，停止把人工辅助估计中心误差当正式评分，增加重现后可观测定位、找回时间和定性轨迹复核。当前 `scripts/evaluate_occ_video_1.py` 未消费 v1.2 桌面导出，不能宣称评测器已迁移。

## 2026-12-11T13:48:22+08:00 桌面布局与主要快捷键

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，起始提交 `996890e172aa422f5fcf2aa0830352e882a1c936`，起始工作树干净。用户提供的截图显示底部三轨时间轴被纵向堆叠的右侧按钮挤出窗口；用户选择“常用固定、高级折叠”，快捷键在全窗口生效但不抢编辑控件输入。
- 右侧固定状态、单帧确认、无可观测框、临时框撤销、本帧撤销/重做和终点帧；区间传播、事件干扰、推理显示、帧详情放入可折叠且独立滚动的面板。中央画布及左右栏可调宽，画布最小尺寸改为 480×270，底部三轨固定为 94 像素并保持在主工作区之外。新增帧导航、播放、画框类型、状态、确认/撤销、缩放、批量/外推、项目和导出的快捷键；`F1` 展示完整清单。画布点击获取键盘焦点，编辑控件和弹窗内暂停主窗口快捷键。单人项目 SQLite 和标注语义未改。
- 离屏 Qt 使用实际视频 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`（SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`）第 171 帧生成 `/tmp/annotation-layout-1280x720.png`（SHA-256 `c33ffa204a9a828bea822fa50a17d46037b2bde7550ba0d1ac36caa5b270ad32`）；窗口 1280×720 时画布 749×484、三轨区域 y=595、高 94、完整位于窗口内。布局回归还覆盖 1600×900，以及右侧全部展开后独立滚动且时间轴不位移。
- 实际执行桌面与存储完整回归 `python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -v`，首次 `28/28 PASS`；随后为清理测试窗口焦点监听补充弱引用与关闭清理，桌面用例单独 `13/13 PASS`、新布局及快捷键用例单独 `2/2 PASS`。增补确认文本框中的 `Ctrl+Z` 只撤销文本、不撤销项目帧，单项 `1/1 PASS`；F1 离屏实际打开“快捷键”对话框。`python -m compileall -q tools/annotation_desktop` 和 `git diff --check` 通过。单独重复存储测试在导入用例耗时异常时中止，未记为通过；存储代码没有修改。真实 X11 桌面手感仍待用户验收，本次没有板端或模型结果。
- **Handoff**：只涉及标注工具 UI 和操作说明，协调者的 `STATUS.md`、`integration-contract.yaml` 未改。下游算法评测契约与 v1.2 数据语义不因本次布局改变。

## 2026-12-11T14:03:34+08:00 逐帧快捷键与倒退卡顿修复

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，起始提交 `9ce14343ec9be34d0718a3380425010fe9cd5bb1`，起始工作树干净。仅修改桌面标注工具与本任务文档，未改用户 SQLite、协调者 `STATUS.md` 或 `integration-contract.yaml`。
- 复现：在状态下拉框获取焦点后，窗口级左右方向键被禁用；画布回看超过 12 帧缓存后，每帧反向随机定位 MP4。真实视频 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`，SHA-256 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`，1920×1080、30 FPS、271 帧。修复前离屏回看 179→140 帧中位 `690.7 ms`、95 分位 `893.9 ms`、最大 `931.0 ms`。
- 下拉框完成选择、滑块释放、时间轴点击后恢复画布键盘焦点；文本与数字编辑期间仍保护其方向键。反向缓存未命中时顺序解码一小段先前帧，按 256 MiB 上限和实际帧大小限制预读数量，避免每帧随机定位。视频解码与真值/候选分层未变。
- 实际离屏测量：前进 140→180 帧中位 `27.5 ms`，倒退 179→100 帧中位 `8.9 ms`、95 分位 `20.0 ms`、最大 `660.4 ms`，80 次中 2 次超过 100 ms；再前进 101→180 帧中位 `9.7 ms`。仍有缓存边界的偶发解码等待，真实 X11 键盘手感待用户复测。
- 实际运行 `QT_QPA_PLATFORM=offscreen /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app.NavigationTest.test_backward_navigation_reads_a_block_instead_of_seeking_each_frame tools.annotation_desktop.test_app.NavigationTest.test_shortcuts_edit_frames_and_pause_inside_input_controls tools.annotation_desktop.test_app.NavigationTest.test_sequential_and_cached_frames_avoid_random_seek -v`，`3/3 PASS`，覆盖反向成块读取、下拉框选择后快捷键恢复及顺序播放/缓存帧身份。完整套件曾开始运行，已通过前 7 项；因临时 SQLite 初始化异常缓慢而中止，未计为完整通过。存储层未改，无板端或模型结果。
- **Handoff**：仅桌面交互性能修复，评测与 v1.2 数据语义不变，无需更新协调契约。

## 2026-12-11T20:34:12+08:00 图像框直接拖动与缩放

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，起始提交 `d45a2acde6effc17a95a9777a8e1d1f9b1289a63`，起始工作树干净。仅修改标注界面、交互回归和工具手册；未修改用户项目 `/home/u20/sot-data/annotation-project1210.sqlite`、统一视频或协调者文件。
- 画布为左侧选中的目标框、可见部分框、外推候选/估计框显示白色可编辑角点，拖动预览为青色，原框的候选/真值颜色与标签仍保留；框内拖动移动，边缘或角点拖动调整宽高，框外仍能重新画框。缩放/平移后仍按原视频坐标计算；编辑限制在图像边界内且宽高至少 1 像素。当前帧仅形成待确认编辑，目标/可见部分须按“确认当前框”，估计框须按“标为无可观测框”并完成溯源弹窗；Esc 取消拖动或待确认修改。已有干扰物继续按原 ID 保存流程。
- 外推候选经人工拖动或缩放后，保存时仍将原始自动候选留在 `estimate_initial_bbox_xywh`，并计算 `estimate_manual_adjusted`；不得把移动后的估计框变为可观测真值。旧真值/可见框在确认前不会写入 SQLite。框类型与 v1.2 评测语义保持一致。
- 实际运行 `QT_QPA_PLATFORM=offscreen /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`，`32/32 PASS`，耗时 `138.128 s`。新回归覆盖放大后拖动与角点缩放坐标、拖动中取消、外推候选确认前数据库不变、确认后原始候选溯源和人工调整标记，以及真值/部分可见框确认门。随后补充切换画框类型时取消正在进行的拖动、保留原候选颜色与标签，定向交互回归 `3/3 PASS`；`compileall` 和 `git diff --check` 通过。以统一视频 `data/occ_video_1/frame_000175.png` 做离屏放大视觉检查，截图 `/tmp/annotation-drag-handles.png` SHA-256 `1d5cfa777ffd604aa72bf428526121f14ee9e62678d96a4b97fef005d7cfaba3`，可见外推候选蓝框及白色编辑角点。测试使用模拟图像和临时 SQLite；真实 X11 桌面鼠标手感待用户复测，无开发板或模型结果。
- **Handoff**：标注交互变化不影响已有导出字段或协调契约；仍要求估计框与可观测真值分开消费。

## 2026-12-11T21:01:20+08:00 删除当前帧估计与外推候选

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，起始提交 `c13533112ea1b204ae0b32ef4335d9dc3da8eb17`，起始工作树干净。此前只能在估计保存恰为本帧最后一步时用“撤销本帧”删去，重新执行“标为无可观测框”又会沿用旧估计；用户要求能删除当前估计框。
- 新增“删除估计/外推框”与 `Ctrl+Delete`：清除当前帧未保存估计编辑、已保存 `estimated_bbox_xywh`、待确认 `estimate_proposal_bbox_xywh` 及对应方法/依据/原始外推框元数据。保持 `target_state`、`review_status`、身份、可观测真值和跟踪候选不变；已保存修改经同帧历史记录可撤销/重做。完全遮挡帧允许无辅助估计，导出仍独立标记 `estimate_available=false`。
- 实际执行 `timeout 180s env QT_QPA_PLATFORM=offscreen /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`，`33/33 PASS`，耗时 `50.410 s`。新增测试覆盖已保存估计、外推候选、无框重复删除、状态与真值保持、撤销重做及窗口快捷键；随后增补“删除后可按新真值重新外推”的回归，定向 `1/1 PASS`。在 1100×720 和 1280×720 离屏窗口检查新按钮文字宽度均有余量。使用临时 SQLite 与模拟图像；未触碰用户现有 SQLite 项目或统一视频。真实桌面操作仍待用户复测，无模型/板端/二进制产物。
- **Handoff**：仅工具交互和同一估计字段清理，不更改 v1.2 真值/评测契约。

## 2026-12-11T22:32:47+08:00 按目标、状态、逐帧框重整单人审核流程

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，基线 `bba7a24e4d5d0be69b3d400acce68b59ac95d8d7`；本次只改标注工具及本任务进度文件。用户授权保留现有 SQLite 项目与已确认标注，因此没有迁移或修改 `/home/u20/sot-data/annotation-project1210.sqlite`，也没有改协调者的 `STATUS.md`、`integration-contract.yaml`。
- 左侧以选定目标、整段模型预标注、从人工确认的可见帧重新推理为入口；中间逐帧查看模型候选；右侧先定状态，再确认该状态对应的框或无框。状态选择自动切换完整目标、可见部分、估计框画法；`Ctrl+Enter` 确认本帧、`Ctrl+Shift+Enter` 确认并下一帧。完整可见仅确认完整目标框，部分遮挡仅确认可见部分框；完全遮挡、出画及身份不确定帧允许辅助估计框，也可明确确认无估计框。旧的传播、批量确认、区间事件和干扰物操作仍在高级面板。
- 状态区间标记现在也接受 `visible`，仅在未审核且无已存框的帧写待审核状态草稿，跳过所有人工确认帧，不把改状态当作人工确认。重新推理只使用身份明确、人工确认的完整可见锚点；候选写入仍由修订号及待审核状态保护。批量确认不再把 `ambiguous` 隐式当成 `visible`。导出草稿时显示待确认、缺对应可见框、旧口径及外推候选的检查摘要；事件边界仍由人工核对。原有 v1.2 字段和评测语义保持不变。
- 实际执行 `QT_QPA_PLATFORM=offscreen /home/u20/single-object-tracking/.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`，`34/34 PASS`，耗时 `31.773 s`；新流程定向用例补充候选保留、待确认数量变化、确认后下一帧和初始帧预标注入口，`1/1 PASS`。`python -m compileall -q tools/annotation_desktop` 与 `git diff --check` 通过。测试使用模拟视频帧和临时 SQLite，没有执行真实桌面人工验收或新的模型推理，也没有板端证据。
- 将用户项目原文件复制到 `/tmp/annotation-project-review-clone.sqlite` 后以当前 `Project.open_existing` 打开，读取到 1 个目标、271 帧、182 帧已确认；原件与副本 SHA-256 均为 `ec3d354d0194fcb1e1158fab8907b115ab93009c344c0637a68f1ac0a4662f2e`。旧项目仍有未确认帧和部分旧口径记录；不会因打开或预标注而自动变成正式真值。
- **Handoff**：本次只调整桌面审核路径，不修改 v1.2 数据契约。下游评测继续只使用人工确认且语义匹配的可观测框；辅助估计框只作定性复核。真实 X11 操作流畅度与整段 GPU 模型交互仍待用户复测。

## 2026-12-15T21:40:14+08:00 统一界面帧号并区分事件菜单

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，起点 `f46c7dfc1364ffba23faa082de4c3a065fada03b`。修改 `tools/annotation_desktop/` 下的界面、校验提示、回归和手册。
- 终点、估计依据输入及外推预览统一从 1 开始。为新建类型和已记录事件加独立标签。已有项目及导出仍从 0 编号，无数据迁移。
- 执行 `env QT_QPA_PLATFORM=offscreen ../../.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`，35/35 通过，耗时 30.677 秒。临时 SQLite 验证界面第 183–188 帧写入 182–187 并正确回显。`git diff --check` 通过。未修改用户项目，没有模型或二进制产物。真实桌面待复测。
- Handoff 保留 v1.2 数据约定，评测读取端无需调整。

## 2026-12-15T21:47:07+08:00 候选框直接保存为干扰物

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，基线 `5f1d6a8896b28b91c841ec2422441e3307847edd`。在 `tools/annotation_desktop/` 增加 Ctrl+D、候选区域预览和共用的干扰物保存弹窗。默认采用同目标上一帧唯一的干扰物 ID 和跟踪目标类别，多 ID 时人工选取，同帧替换前询问。手动修改类别后按类别比较记录 same_class。
- 实际执行 `env QT_QPA_PLATFORM=offscreen ../../.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store -q`，36/36 通过（32.608 秒）。用 `/home/u20/sot-data/annotation-project1210.sqlite` 及 WAL 的临时副本离屏测试第 184 帧 Ctrl+D，读取 ID 2、car，保存 [898,841,36,48]，原候选、主目标框和审核状态保持。禁用 ID 自动补全后，单次回车对预填与新输入均通过，定向回归 1/1 和 git diff --check 通过。
- Handoff 现有项目未改写，导出结构不变，干扰事件仍按区间单独记录。无模型或二进制产物，真实桌面尚待人工复测。

## 2026-12-15T21:53:14+08:00 事件时间轴分色

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，基线 `9fdfe1e0e515b35773035cf71767a309e2b83cbc`。更新 `tools/annotation_desktop/app.py` 和同目录 README。完全遮挡红、出画重入蓝、同类干扰橙、形变紫。重叠类型上下分色，事件菜单和图例同步。
- 在 Qt offscreen 下运行 `../../.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app.NavigationTest.test_event_uses_displayed_frame_numbers tools.annotation_desktop.test_app.NavigationTest.test_compact_layout_keeps_all_timeline_lanes_visible -q`，2/2 通过。临时 SQLite 模拟四种重叠事件，经 QImage 像素断言和 `/tmp/annotation-event-colors.png` 目视检查通过，轨道总高 94 像素。`git diff --check` 通过。
- Handoff 仅显示变化，未修改用户项目或数据契约。未进行真实桌面验收，无模型或二进制产物。

## 2026-12-15T22:57:54+08:00 逐影浅色工作台及只读 QML 回放

- 工作树 `/home/u20/single-object-tracking/.worktrees/desktop-annotation`，分支 `codex/desktop-annotation`，起点 `0509997764e8f30ab0a99dbc695a2fe36667a419`。在 `tools/annotation_desktop/` 复用 PySide6 编辑画布与 SQLite，重做工具栏、局部对照、折叠面板、缩略条与小屏布局。增加 Qt Quick 案例回放，F6 保持当前帧切换，F11 全屏，四类图层、倍速、事件前后两秒循环及关键帧导航。缩略图独立解码，切帧不插值。重新确认完整可见帧优先保留已有人工框。
- 执行 `env QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software ../../.venvs/annotation-desktop/bin/python -m unittest tools.annotation_desktop.test_app tools.annotation_desktop.test_store tools.annotation_desktop.test_replay -q`，38/38 通过，33.627 秒。覆盖只读快捷键、返回帧、循环、未审核候选不充当重现和已有标注保护。修复首次离屏回归的状态栏高度漂移与缩略图空分组问题。git diff --check 通过。
- 执行 `env PYTHONPATH=. LD_LIBRARY_PATH=/home/u20/single-object-tracking/.venvs/annotation-desktop/xcb-libs/usr/lib/x86_64-linux-gnu xvfb-run -a ../../.venvs/annotation-desktop/bin/python /tmp/studio_check.py`。输入为 `/home/u20/sot-data/annotation-project1210.sqlite`（SHA-256 `9ff3fc7881bdbdae47a7f9b5d195b5df8a5531371d603b9b0741e57149902c82`）临时副本和 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`。第 188 帧见 20 张视频缩略图与 6 张回放关键帧，播放返回时数据库 total_changes 未变。1440×900 截图 `/tmp/zy-editor.png`、`/tmp/zy-replay.png`，1280×720 截图 `/tmp/zy-small.png`。未在真实投影设备验收，未运行新模型或生成二进制。
- Handoff 现有项目与 v1.2 导出不变。回放关键帧只用于浏览，未增加算法评测模式。无协调契约变更。
