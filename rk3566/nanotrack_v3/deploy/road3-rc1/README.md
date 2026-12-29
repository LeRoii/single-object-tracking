# Road3-RC1 · RK3588 A8 可见光实测候选

> `Road3-RC1-main` 是包含模型的合并标签。原标签 `Road3-RC1` 保留冻结源码。检出合并标签后，在本目录运行 `sha256sum -c config/inputs.sha256`，可核验两份配置、四个 RKNN 模型、类别标签和两份模型清单。以下分包说明针对原始冻结交付。

适用范围为可见光、单目标跟踪、SDK 的 `RK_A8` 接口。当前交付止于源码、配置、模型和主机验证。板端任务负责原生 Debug 和离线测试，协调者锁定后才由交叉编译任务输出生产包，真实吊舱由人操作。自动控制未经实机验收。

- 冻结身份取本地注解标签 `Road3-RC1` 指向的提交，工作树为 `/home/u20/single-object-tracking/.worktrees/road3-rc1`，分支 `codex/road3-rc1`。`git rev-parse 'Road3-RC1^{commit}'` 给出源码提交，`git rev-parse refs/tags/Road3-RC1` 给出标签对象。使用方逐项核对外部交接记录，不能只取可变的分支顶端。
- 主机目录 `/home/u20/single-object-tracking/artifacts/road3-rc1`，`release/HANDOFF.md` 列明提交、包、验证次序和可复制提示词。`release/packages/` 隔离 `inputs`、`board`、`sdk`。仅 `inputs` 提供模型。`study/` 保留主机证据。三份输入均不可单独当作吊舱程序安装。
- [主机回归](VALIDATION.md) · [复现、原生 Debug 和生产构建交接](BUILD.md) · [控制器字段与实验开关](SETTINGS.md) · [风险和人工测试表](CHECKLIST.md) · [最终运行包操作卡](runtime/OPERATE.md) · [输入摘要](config/inputs.sha256)。只将操作卡放入运行包。

## 选版依据及相对 V9.7 的变化

研究分支 `codex/detector-road3-rk3588` 的 [V9.7](../../docs/road3-rk3588-vehicle-v97.md) 为 `39116ca93340f09438753d5fb0f4a2a911ae0fb0`，父提交 V9.6 为 `0eeb1eac2898265d78195fbe45a306b12fa7fd63`。已将当时的 15 项修改和证据单独提交保存。选 V9.7 的依据是标准回放中 seq1–7 确认数未下降，seq3 未确认但接口可用从 4 帧降为 0，十车两档非耗时列一致，两个已知扰动案例的出画内部预测许可从 33、12 帧降为 0。107 段开发集的完全可见匹配增加，两档身份待定确认归零。代价包括第 2 档部分遮挡少确认 45 帧，实际异步路径仍可能锁错或丢失。此选择没有引入新算法规则。

在 `rk3566/nanotrack_v3` 目录执行以下检查。`src`、`include`、`config` 三棵子树的 Git 对象应分别为 `3ae64f28b0c2df97d52bcc33cd41c944438bb642`、`6a5a8a989845c16318df7c1c6d1a407e58cedcf7`、`8a319cf5bcbd84afdf6ba549c1cde5629762e16d`。完整历史 diff 保留在 Git。

```bash
v97=39116ca93340f09438753d5fb0f4a2a911ae0fb0
git diff --exit-code "$v97" Road3-RC1 -- src include config ':(exclude)src/main.cpp'
git diff "$v97" Road3-RC1 -- src/main.cpp
git diff --stat "$v97" Road3-RC1 -- . ../../docs/progress
git diff "$v97" Road3-RC1 -- adapters/a8
git rev-parse Road3-RC1:rk3566/nanotrack_v3/{src,include,config}
```

| 部位 | V9.7 | RC1 与实际影响 |
|---|---|---|
| 算法、权重、运行参数 | 主机 `verified97/v97.conf`，Road3 分层清单 | 同一算法源码、195 个配置项和 6 个继承值，部署固定原 RKNN 与分层清单。ONNX 和 RKNN 的数值、时序仍会不同 |
| 宿主路径 | `/app/nanotrack_rk3588_a8_camera_seed_20261129`，版本 `nanotrack-a8-camera-seed-v1` | 唯一根 `/app/road3-rc1`，版本 `Road3-RC1`。固定 `config/production-deployment.conf` 和 `log/frames.csv`。拒绝路径重定向、错误指纹、类别或非分层组合 |
| 环境 | 可切换相机、算法限幅、大小核、角点留图和调试计时。原适配器相机开关还受实例引导约束 | 固定与所选实验相符的取值，拒绝不兼容环境。仅请求检测线程 CPU 4–7。去除角点采集与检测计时日志，保留逐帧日志，增加初始化实际种子、耗时和加载信号。时间开销可能变化 |
| 模型初始化 | 入口错误时曾可能沿用旧会话 | 进入 `tracker_detector_init` 即清理上下文和输出，模型错误时标记可见光不可用并清版本。合法输入使用共用构造函数。就绪标记输出到 stderr，不能作为首次跟踪或控制证明 |
| 帧与取消 | 先检查帧，缺像素的替换 INIT 可能保留上一目标 | 拒绝 `is_bad_frame`。新 INIT 先撤销旧任务，即使失败也不能继续旧目标。坏 DO 帧清输出、返回 false，后续正常帧仍可处理。尺寸不匹配拒绝，不能热切换分辨率。CSV 无法写入时初始化失败或本次 DO 清输出并返回失败。DO 写入失败并不自动撤销整个会话，须立即人工停止排查。取消和红外切换保持原撤销行为 |
| ABI 和几何 | INIT 握手，DO 按阶段返回，可选平滑控制框 | `native-lib.h`、`control_rect.hpp`、`host_tracking_status.hpp`、对外 C 函数签名和合法帧输出选择未改。没有附加控制限幅，没有改宿主对失败、串口和保持时间的处理 |
| 交互调试入口 | OpenCV 在窗口仍显示时可能报告 NaN，导致首次按键即退出 | 仅 `src/main.cpp` 的窗口存活判断改变。OpenCV 4 的属性为 NaN 或 -1 时查询实际图像区域，缺失或异常时退出。只影响交互可用性，SDK、离线回调和固定回放均不编译该文件 |
| 构建 | 研究工具、历史 SDK 接入方法共存 | 独立 SDK 源清单和启动器。增加测试及主机离线入口，编译选项隔离。新增生产链接依赖检查，含 LK 使用的 `opencv_video`。所有测试替身、主机适配、固定时序工具均在 SDK 编译清单外 |

`main` 与研究线分叉，未覆盖或合并。`main` 上移除初始化 ROI IoU 下限的意图已在本线实现，见 `src/long_term_runtime.cpp` 的 `select_initial_tracker_seed` 和 `tests/test_a8_adapter.cpp` 的 128×128/32×64 例。其他分支、既有实验记录及公共契约没有随本标签更新。

## 生产路径逐项核对

### 1–2. 参数从哪里来

[入口代码](../../adapters/a8/native-lib_impl.cpp) → [摘要及环境校验](../../adapters/a8/road3_rc1.hpp) → [五个绝对路径](config/production-deployment.conf) → [完整控制器配置](config/controller.conf) → 引擎校验模型和标签 → 把词表与分档结构注入控制器及初始化匹配器 → 创建实际异步 `YoloDetectorAdapter` 和 `LongTermRuntime`。无旧路径回退或命令行调参。`inputs.sha256` 固定 9 项，清单自身 SHA-256 为 `c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636`，编译进适配器和启动预检。

主机逐项核对配置解析及运行对象读回，预检和回调首轮 24 例均为 201 项相同记录，另核对引擎词表、分层和 NMS。是否具备触发条件另列于 [SETTINGS.md](SETTINGS.md)。模型清单和控制器 `calibrated=false` 均保留，检测清单原状态 `function_only_board_unverified` 未擅自重标。

### 3–4. 模型、标签和来源

以下以 `R=/home/u20/single-object-tracking` 和 `A=$R/artifacts/detector-road3-rk3588-20261218` 为基准。每个运行文件的完整 SHA-256 见 [清单](config/inputs.sha256)。`study/models-provenance.sha256` 保留 1,017 条输入记录，包括训练集的 1,000 张 PTQ 图，另有主机依赖清单。重现本候选优先使用原二进制。相同权重重新转换未必生成同一文件。

- NanoTrack V3 官方仓库 `$R/repos/siamtrackers/NanoTrack`，提交 `248663fde6bf7c40190cf10ee396d5662919ecd3`，`models/pretrained/nanotrackv3.pth` 摘要 `4f0d25108385a67bdec5fa01ca37c74acb72343b53996dd645fe18b86e512e69`。`$R/artifacts/rk3588-debug-deploy/nanotrack` 的 `export_metadata.json`、三图 ONNX、`manifest.json` 和三图非量化 RKNN 对应同一提交与权重。Toolkit2 2.3.2，RK3588。清单没有逐图转换输入 ONNX 的逐项绑定，已分别查 ONNX 导出摘要、相同来源、接口形状及成品摘要，无法仅由这些记录证明数值等价。
- YOLOv8n `$A/runs/yolov8n_refine_r1/weights/epoch70.pt` 为 `9ff6984eceef8f402d3858eabeff9c5ece92713a76f841d76f121953fa3ad3df`。`$A/onnx/yolov8n_refine_r1-640/{export.json,detector.onnx}` 绑定来源和图。转换清单来源提交 `6a6bc752dc78af818d322af64676d1142a027ad3`，Toolkit2 2.3.2，RK3588，INT8，`ptq-v2/640.txt` 为 `6607ab84a38dbe2c928b9e32ae87f968b50e61c2f9beb18fcb54c502f3d466ca`。训练/选型记录、原图清单和 1000 张量化输入文件已核验。算法评测的真值和片段不进部署包。
- `$A/rknn/yolov8n_refine_r1-640-int8` 与 `$A/road3-v81/payload/v8` 的 RKNN 逐字节相同，文件摘要 `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`。只用后者的 `detector-manifest.json`（`82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254`）。与转换目录初版 `ba08bb997ddc6b03c3679af1a7d48d2f7451b6b0e61ae37cb8c8b8dfbfb2d339` 仅 `thresholds` 不同。拒绝初版、平层版、重新量化、416 和 VisDrone9。模型内部 provenance 中的主机训练路径只作溯源，部署按五个固定路径加载。
- 实际输入文件在 `release/packages/Road3-RC1-inputs.tar.gz`。下表是主机使用的独立输入，禁止放入 SDK 或运行包。

| 主机输入 | SHA-256 |
|---|---|
| `template_backbone.onnx` | `3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0` |
| `search_backbone.onnx` | `2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f` |
| `head.onnx` | `72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1` |
| `detector.onnx` | `62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac` |
| `$A/road3-v81/checked-d1/host-manifest.json` | `a744a56245123a4f631b14cb7f96e2b4ab3543a1a344c4f8b0f8d69f6970c68a` |

### 5. 阈值和授权

| ID 与类别 | 通用候选底线 | 初始化采用 | 跟踪辅助预筛 | 重捕弱候选 | 重捕强候选 |
|---|---:|---:|---:|---:|---:|
| 0 person 人 | 0.12 | >0.50 | ≥0.25 | [0.25,0.40) | ≥0.40 |
| 1 rider 骑行者 | 0.12 | >0.50 | ≥0.25 | [0.25,0.50) | ≥0.50 |
| 2 vehicle 车辆 | 0.25 | >0.50 | ≥0.30 | [0.25,0.60) | ≥0.60 |

`DetectorProfile::detection_floors` 按用途选择预筛。通用列只适用于未指定用途。全类别，NMS 0.45，按类阈值优先于引擎默认 0.25。初始化预筛允许等于 0.50，采用时严格大于。刷新、视觉遮挡、疑似核验使用辅助列，控制器仍另查几何、时序与疑似核验置信度 0.35 等条件。搜索先检查类别、批次代次、时效和位置，按空间距离、置信度排序后强候选优先，同批最多 3 个。强候选不会自动得到最近邻特权，弱候选可能在等候时过期。

全目标、`unified_candidates_v1` 的确认证据为 NanoTrack 独立命中。统一候选要求 3 次验证及当前帧命中，已知类别还要求检测支持，冲突会阻止确认。UNKNOWN 的路径不同，不能概括成每次重捕必有三次检测。弱车辆重捕有单独的范围修正和模板保护，仍可能重捕错车或后续回滚。`control_valid` 可以来自内部运动预测，不能由单一检测框授权。返回可用、观测通过、内部控制和宿主实际控制必须分列。

### 6–7. 初始化和检测时序

| 路径 | 目标与初始化 | 时钟和回包 | 能比较的内容 |
|---|---|---|---|
| `--seq1` 到 `--seq7` 固定延迟实验 | 历史 ROI，指定车辆 ID 2，临时关闭 `detector_aligned_initialization_enabled`，不跑初始化分类 | 规定的序列周期，d1/d2 或请求交替 1、2 帧 | 给定同一初框和身份的算法回归 |
| 十车固定延迟 | 浮点种子、自动分类、`measured_roi=false` | 视频时钟，d1/d2 | 有真值的框和遮挡事件对照 |
| 4K `--clip30` | 片段初框、自动分类、`measured_roi=true` | 30 Hz 合成时戳，已保留的解码片段，从局部起点取帧 | 明确给出尺寸的选择效果。须注明标注未经人工签核 |
| 原生交互式 Debug | `--bbox` 或 R 后拖框，自动类时 `measured_roi=true`。无拖动时不生成 128 框 | 解码时钟和手动操作，默认检测线程，无 A8 宿主 | 用于调试和确认交互行为，不能代替 A8 实际回调 |
| `road3_rc1_offline` | 输入整数 ROI，真实 `do_tracker_detector`，自动类，`measured_roi=false` | 按视频 FPS 控制最短起调间隔，不丢帧。稳态时钟、真实异步工作线程 | 主机用 ONNX CPU，板端用 RKNN。调用共用的 `make_context`，跳过生产根入口，映射 5 个路径 |
| A8 生产 | SDK 交付 `init_track_box`，无可依赖的点选/框选来源字段。两者均按原行为 `measured_roi=false`，不猜测意图 | 宿主实际送帧，稳态毫秒，最少递增 1 ms。包括宿主间隔、跳帧、队列和资源争用 | 需要真实程序及人工回传 |

初始化为同帧阻塞检测，再建立模板。ROI 左上和右下在源图裁剪，最小边 1。先在每类内择优，再按类别分差 0.10 排除歧义。候选资格看中心在框内且归一化中心距 ≤0.60，或覆盖 ROI 面积 ≥0.50。排序含 0.10 权重的 IoU 项，**没有采用框的最小 IoU 门槛**。采用还需唯一覆盖中心、同源帧/时间、已建立类别、完整目标模式及分数 >0.50。多实例、离中心、低分等可沿用原 ROI，未识别时可能 UNKNOWN。手工实测范围还可能触发长车端部保留。`init_ack=1` 只表示完成初始化，`seed_unverified` 标记检测对齐后尚待跟踪确认的种子。

4K 例 `11line`，原图 `(145,1309,868,245)` 作为实测框时初次检测窗口可扩大到 1280，A8 采用常规 416 窗口。128×128 点选只是一个宿主实例，不能从尺寸认定用户做了点选。`11line` 及 `11line128` 在首轮异步实验均为 `NO_ESTABLISHED_MATCH`。实际 A8 框选能否由上游提供可靠来源标记需另行确认，本轮未改变 ABI。

交互式程序还会在车辆且 `lower_band_visibility_veto=true` 时调用 `lower_occluding_band`。固定回放和 A8 传 false。V9.7 的 `LongTermRuntime::process_frame` 显式丢弃该入参。两端仍可用内部视觉证据，额外计算可能改变实际时序。CLI 会话元数据 `rect0_bbox=tracking_bbox` 是调试约定，无法记录真实 A8 的条件切换。窗口历史标题 `NanoTrack V3 RK3566 Debug` 也不能用于判定芯片或已加载模型。

异步跟踪不保证检测在下一帧到达。`detector_interval_ms=100`，搜索探测间隔 100 ms，显示检测初值 200 ms、范围 100–1000 ms。`detector_stale_ms=150` 用于时效检查，代次、帧号、请求时间及用途另有约束。批次年龄与网络推理耗时不同，超过 150 ms 的批次未必全记为 `STALE`。真实耗时还会影响显示刷新间隔和暂停状态。`motion_max_dt_ms=200`、`motion_search_confidence_ms=2500`、`search_reacquisition_min_age_ms=400` 不能解释为宿主固定保持或失控保护时限。

### 8. 视频格式与坐标

- `AI_TRACK_INFO.platform_type=RK_A8`，可见光，`rgb_img_size` 为算法图像大小。历史 3368 轮记录为 3840×2160、步长 11520，初框 128×128。SDK 入口没有独立 stride 或缓冲区长度，适配器假设 RGB888、连续、每行 3W。若实际是带对齐的 RGB、BGR、NV12、裁切后坐标或缩放后的显示坐标，必须先在宿主侧核实。分辨率改变要重新建模。未启用红外、独立 `STATE_AI_DETECT` 或 SR，SR 函数返回 false。
- 回调转源图 BGR，NanoTrack 取 127 模板和 255 搜索区，头部使用特征。检测器从原图 ROI 提取，BGR 转 RGB，等比例线性缩放到 640×640，填充 114。输入 UINT8 NHWC，由 RKNN 处理归一化。6 个 NCHW 输出按 8、16、32 步幅的 DFL 框与 3 类分数配对，`want_float=1` 由运行库反量化，逆 letterbox 后回到源图。**416 是常规原图裁块边长**，网络边长始终为 640。设备通道顺序仍需用已知颜色画面确认。
- 统一采用原图像素左上角 XYWH。回调未做屏幕、光轴、PIP、畸变或缩放坐标变换。宿主需保证选区在正确像素空间，返回后正确映射到显示和控制。主机已逐帧验证 BGR → 紧密 RGB → BGR 像素相同。相机运动估计和实例引导关闭，运动搜索仍开启。移动相机、快速转台、变焦下的表现不可从固定机位回放推出。

### 9–10. 输出、握手和限幅

| 信号 | 实际来源和边界 |
|---|---|
| `STATE_INIT_TRACK` | 成功返回 true。`rect[0]` 和 `rect[2]` 为裁剪后的输入框，`rect[1]` 和 `rect_show` 为初始化显示框。历史宿主可能再改写初始框。首行 CSV 为合成握手行。真实跟踪种子看 `AI_TRACK_DIAG` 中 `state=INIT` 那行的 `seed` 和 `seed_reason` |
| `tracking_bbox` | 内部发布的跟踪/预测框，默认是 `rect[0]` 的来源。丢失时可能仍有非空坐标 |
| `control_bbox` | 内部控制框。仅开启贴合输出、`vehicle_control_eased`、类别 2、已接受、有效观测和控制、`TRACKING`、`OBSERVATION` 且非重捕时进入 `rect[0]`，日志 `rect0_eased=1`。其余情况仍用跟踪/预测框 |
| `display_bbox` | `rect[1]` 与 `rect_show`，允许独立平滑或预测。零额外边距不保证显示框始终等于最新检测框 |
| `rect[2..4]` | DO 分别为计划预测、按搜索比例放大的区域、检测候选区或空框 |
| `accepted`、`observation_valid`、`control_valid` | 前两项共同表明内部记录了有效观测。控制可走 `OBSERVATION` 或 `MOTION_SEARCH`，使用时要看具体来源。即使观测被接受也可能错认目标 |
| DO 返回 | 完成帧的 `TRACKING/SUSPECTED` 返回 true，`SEARCHING` 返回 false。按既有约定无额外 `control_valid`、种子验证或 `accepted` 限制。false 帧不自动取消，是否继续送帧由宿主决定。取消、异常、输入非法、未激活时返回 false 并清输出 |

输出先裁剪，左右上下分别四舍五入，保证有效框至少 1×1。日志 `AI_TRACK_DIAG control` 表示实际写出的 `rect[0]`。CSV 中的 `control_*` 表示内部控制框。`AI_CONTROL_LIMIT=0` 固定，算法不追加误差限幅，`real_err=output_err`。外部限幅、起调、失效保持、串口和执行器独立且未改。已有的框平滑仍保留。旧宿主观察见 [V8.4 证据边界](../../docs/road3-rk3588-vehicle-v84.md)。返回 false 也不能推断已立即停机。实际控制来源与退出延迟须由人记录。

### 11–12. 依赖、旧路径和隔离

SDK 只导入 [明确列出的 24 个编译单元](ai/CMakeLists.txt) 与本地头文件闭包，成品包含 4 个 C 入口。`src/main.cpp`、主机 ONNX 桥、`FixedDelay`、`--cadence30`、`--seqN`、评测脚本、真值、预录检测结果、测试替身、诊断包装器均不进入。生产没有 `NANOTRACK_HOST_DISPLAY_CADENCE` 或 `ROAD3_OFFLINE_ONNX` 宏。代码中保留的相机/限幅实现不表示开关开启。适配器没有旧部署根。打包器会拒绝已知旧根、旧模型、插桩和主机标记，仍须人工核查最终 ELF、链接图和运行日志。

预编译宿主 `libviewlink.a` 独立于适配器。静态字符串可见 `/app/model/classes.txt`、`/app/model/config/{VIS,IR}_classes.txt`、`./classes.txt`、`/app/model/SR_realTime_RK3588.rknn`、媒体升级和网络配置路径。发现字符串不证明当前路径执行过，亦无法仅靠搜索排除全部运行时访问。禁止覆盖旧模型、改旧类表或复制旧启动器。保留宿主工作目录 `/app`，进程私有挂载使旧模型目录只读，视频配置用本机原配置的私有副本，不携带历史私密种子。检查 OSD 类名、录像、字体、业务启动、存储卡和更新行为，旧宿主若依赖不可用则停止。还需确认主程序仍调用本次入口。挂载仅隔离指定路径，应用仍有真实相机、网络、UART 与系统服务访问能力。

最终程序、设备动态库、板端系统、驱动、编译环境与人工验收均须另行补证。当前公共契约不是本次生产交付授权。
