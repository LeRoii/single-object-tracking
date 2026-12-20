# Road3 V8.3 车辆尺度切换与 seq1 控制中心连续性

**保留为默认关闭的实验配置。** 本页使用最终 `road3-v83g`，后缀 a–f 均为过程证据。基线 `c8244944d64b76f67cd44b4a9645246dad38afa0`，分支 `codex/detector-road3-rk3588`，工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`。提交以本页首次入库版本为准。所有视频帧号从零开始，含区间两端，设备日志的 id 等于帧号加一。搜索扣除短暂的 `VEHICLE_PREDICTION_TAKEOVER`。全程统计扣除初始化帧。

本文的取片是从原图裁出 NanoTrack 的搜索区域。缩小取片和增长取片分别对应目标尺度变小和变大。单步指相邻帧的中心位移。

## 为什么会跳动

1. **框与控制中心分离。** V8.2 车辆缩小时可渐进修正跟踪框。运动接管的控制框仍须来自原有预测。一旦回到有效观测，控制中心会一次性跨过两者的偏差。第 835 帧应同时查看跟踪中心、控制中心及框宽，不能由跟踪框位移推算控制跳变。
2. **放大搜索区域改变 NanoTrack 输入。** 转弯和末段的大框取片切入或退出时，位置与尺寸均可能跳变。单独平滑显示层无法解决日志中的跟踪和控制突变。尝试直接修改模型的解码与取片范围时，主机延迟 2 帧又发生 34 帧搜索，未保留。
3. **检测间隔和单次延迟不同。** 较稳定的显示状态可让检测间隔到 200 ms。V8.2 同时用 150 ms 判定两次取样间隔和每条结果是否过期。即使结果只晚到 1–2 帧，两次印证仍会失败，主机转弯时失去增长取片支持。实机取样常为约 100 ms，不一定复现相同故障。
4. **取片空窗。** 在 e 的真实异步回放中，唯一一批跨两帧的结果来自第 825 帧，66 ms 后在 827 返回。上一批源帧是 822，距 827 约 167 ms，已不能再取片。e 在 NanoTrack 推理之后才消费新结果，827 首次停用疑似期取片，Recent 原始分从 0.703 降至 0.021。843–907 控制无效，908–920 搜索，921 恢复时控制中心突跳 61.95 px。该现象不能由固定延迟的主机三组测试单独解释。e 的同程序 V8.2 这批只晚 1 帧，未触发同样的空窗。
5. **取样相位改变造成第二处回归。** f 的迟到取片消除了主机固定晚两帧时 849–905 的控制空缺，但转弯前的检测请求从 1421、1427、1433、1439 变成 1424、1430、1436、1442，1439–1440 大裁片退出后，1441 转为运动接管，1452–1481 又发生 30 帧搜索。不能因前段恢复就判为通过。g 在增长差异尚未消失时按现有 100 ms 间隔主动复查，不再等待约 200 ms 的空闲刷新。固定晚两帧时实际请求为 1424、1430、1433、1436、1442、1445、1448、1454，转弯搜索消失。

## 改动边界

- 唯一配置差异为 `road3_vehicle_scale_transition=true`。默认值 false。限于原车辆缩小连续性开启、分层 Road3 车辆类别、通用全目标取片关闭的组合。没有序号、帧号或已知轨迹分支。其余类别、模型、标定阈值、业务配置和控制协议未改。
- 仅将两次独立取样的确认间隔上限调整为 `max(detector_stale_ms, min(motion_max_dt_ms, display_detector_initial_interval_ms))`，本配置为 200 ms。保留当前批次和实际取片时距源帧不超过 150 ms、源帧及时间递增、同类唯一、置信度至少 0.75、宽高均至少为原观测 1.2 倍、相邻候选 IoU 至少 0.35 等检查。运动预测框短边至少 64 px。取片使用最近证据，候选框不能直接成为控制观测。
- 疑似期已经确认过连续缩小证据、旧取片刚过期时，在推理前非阻塞地取出刚到的疑似验证结果。要求源时间与缓存观测吻合、来源严格更新、间隔和年龄均不超过 150 ms、最多晚两帧、同类唯一且至少 0.75、与前次证据、源帧和上帧跟踪框的 IoU 均至少 0.55，且仍符合缩小范围。旧框只作一致性检查。新框只引导本帧取片，原流程仍消费同一批次一次并独立判断当前观测，这一步不等待检测也不提交额外请求。
- 只有增长探测已命中、差异仍存在、显示刷新启用、跟踪正常、工作线程空闲且无更高优先级任务时，才在距证据源时间 100–200 ms 内请求增长复查，复用原显示检测通道。弱证据、歧义、搜索和状态变化仍由原路径撤销取片。该策略可能增加检测次数。
- 在 `LongTermRuntime::process_frame` 末端处理输出。由支持缩小取片的预测接管回到有效观测时，166 ms 窗口内限制控制中心和两个框的宽高，跟踪中心保留观测。增长取片进出时，133 ms 窗口内对两个中心和宽高都做限制。每次切换可重启窗口。令 `d=clamp(Δt_ms×0.03,0.5,2)`。宽高各自按上一输出的 ±14%×d 限步。中心通常按当前短边的 11%×d 限步，另保证距本帧缓动前中心不超过当前短边的 40%。两者冲突时先保跟随距离。到期回到本帧原值，因而没有全程硬性限速承诺。
- 该步骤不回写模型、运动状态、模板、显示框或接受与控制授权。无效控制、重捕、模板切换、保护期、贴边或时序不连续会断开平滑。未接受的运动预测不被平滑或延长。自测包括重复三帧开、三帧关，短边 100 px、每帧位移 15 px，避免窗口反复刷新时落后超过 40 px。
- **接口限制。** 本工作树 `adapters/a8/native-lib_impl.cpp` 以 `tracking_bbox` 生成 `rect[0]`，另可启用适配器限幅。本文 `control_bbox` 指算法日志中的有效控制输出。缩小恢复时控制中心的改善不能直接推断为 A8 的实际输出改善。未改适配器，也未测实物伺服。

## seq1 最终程序，真实异步时序

`s1v82` 和 `s1v83` 均无额外延迟。原图 1280×720，固定类别 2。两次回放的控制 2876/2876 均有效，均为 0 搜索、0 内部重捕。V8.2 接受 2703、预测接管 173，V8.3 接受 2701、接管 175。新版在 27 帧调节控制框、28 帧调节跟踪框，增长取片 35 帧。自然时序下这段没有触发取片衔接。检测到达年龄最大分别 34、67 ms，事件顺序非完全一致。单次新旧差异不能全归于配置。

|区间|控制中心最大单步 px|跟踪中心最大单步 px|跟踪框宽高最大相对变化|控制中心距独立参考均值 px|
|---|---:|---:|---:|---:|
|809–917 缩小再恢复|48.55 → 10.99|9.75 → 9.68|39.61% → 14.28%|10.41 → 10.98|
|1435–1475 转弯|39.44 → 19.91|39.44 → 19.91|10.00% → 10.00%|13.89 → 12.58|
|2790–2876 末段|19.85 → 12.85|19.85 → 12.20|2.65% → 2.85%|7.41 → 6.69|
|1–2876 全程|48.55 → 19.91|39.44 → 19.91|39.61% → 14.28%|2.18 → 2.15|

- 第 835 帧跟踪中心只移动 4.98 → 5.15 px，控制中心移动 48.55 → 10.90 px。新版控制中心距本帧跟踪中心 36.32 px，第 839 帧重合。缩小段跟踪框最大宽度变化 103.66 → 37.37 px，最大高度变化 26.91 → 17.12 px。宽高相对变化取各自与上帧比值减一的绝对值，再取两者较大者。控制框全程最大相对变化 36.43% → 16.25%。第 835 帧的跟踪框宽 158.1 → 224.3 px，暂时多框进了护栏，839 帧回到 157.6 px。第 1444 帧转弯时跟踪中心距参考 33.3 → 7.4 px，第 1452 帧两版都仍在白车上，但独立参考更偏车尾。尺寸连续性不证明车身轮廓更准。
- 连续有效控制中心最大位移向量变化 48.55 → 24.15 px，均值 2.46 → 2.36 px。超过 20 px 的步数 4 → 0，超过 15 px 的步数 20 → 3，超过 10 px 的步数 31 → 43。较大的单步位移被分摊到数帧，P95 从 4.35 增至 4.49 px，缩小段 P95 从 4.11 增至 8.55 px。三个阈值只用于观察分布，不作验收线。
- 跟踪中心距独立参考均值 1.76 → 1.72 px，峰值 39.91 → 41.02 px，转弯尚有偏差。独立参考 `seq1-nanotrackv3-20261211/bboxes.csv` 和历史 x86 回放均为算法输出，不能当作真值。只用参考中心，不以参考框 IoU 判断精度。单步取本帧与上帧的欧氏距离，包含进入区间的一步。控制单步仅计两帧都有效的情形，向量变化要求连续三帧均有效。
- 两版均请求 955 次，954 次在片内返回，1 次结束后取回，无过期。检测工作线程单次耗时均值/P95 分别为 23.81/27.29 → 24.02/28.30 ms。非初始化跟踪回调为 8.76/10.00 → 8.81/10.11 ms。两项异步重叠，不能相加作为逐帧耗时。

## 延迟专项

### RK3588 单次迟到复现

`j1v82` 与 `j1v83` 都使用最终程序和相同视频、初框、模型、运行环境。在离线检测适配器让第 825 帧那一次疑似验证请求最早于第 827 帧取回。记录显示两版的源 id=826、返回 id=828、结果年龄 67 ms、ROI 左上 (526,304)，各 955 次请求，无过期。其余异步完成时序未强制对齐。

|指标|V8.2|V8.3|
|---|---:|---:|
|827 的 Recent 原始分|0.020864|0.799990|
|827 跟踪中心单步位移 px|20.94|2.91|
|全程控制无效|65 帧，843–907|0|
|全程搜索|10 帧，908–917|0|
|全程有效控制最大步长 px|60.75|18.02|
|跟踪中心距独立参考均值 px|4.74|1.74|

新版 827 帧只刷新了推理取片，两版控制均来自原运动预测，均未接受。新版 835 回到观测，控制中心仍落后跟踪中心 37.88 px，到 840 已重合。第 908 帧旧版跟踪框比原车大且右偏，新版仍框住白车。`delay-review.html` 中有 347 张同帧样本。未加入增长刷新前，f 使用同样的指定迟到试验也从 13 帧搜索、65 帧控制无效变为两项均零。两次旧版搜索长度不同，说明单次迟到以外的时序仍在变化。

### 主机固定时钟 ONNX

每组使用最终同一主机可执行文件，视频时钟为 `floor(i×33333/1000)` ms。交替模式以检测请求次数为准，第一次 1 帧，第二次 2 帧，依次循环。初始化不调用检测器。跨无效控制不算单步。全部 2877 帧完整解码。

|延迟|搜索帧 V8.2 → V8.3|控制无效帧|控制最大步长 px|跟踪距参考均值 px|检测请求|
|---|---|---:|---:|---:|---:|
|1 帧|1456–1477 共 22 → 0|9 → 9|116.10 → 24.41|4.36 → 1.44|608 → 613|
|2 帧|1458–1484 共 27 → 0|57 → 0|120.53 → 21.68|5.28 → 1.42|571 → 593|
|交替|1454–1488 共 35 → 0|0 → 0|112.58 → 19.98|4.73 → 1.38|610 → 612|

固定 1 帧时，432–440 控制无效，两版相同。固定 2 帧在 809–917 区间移除了 849–905 的无效段，跟踪中心到参考均值从 17.54 降到 2.87 px。V8.2 在该段记录的 5.39 px 控制最大步长排除了连续 57 帧的空缺，不能直接与 V8.3 的 13.61 px 比顺滑度。转弯区间 1435–1490 新版三组控制最大步长分别为 19.84、21.68、12.91 px。ONNX 的请求次数和精度不能外推为设备实测。

主机十车采用相同 `full_object_estimates_v1` 口径，固定 1/2 帧决策摘要均与 V8.2 存档一致。两组可见匹配分别为 2433/2481、2435/2481，完全遮挡与出视野均无误接受，30 帧内返回 9/9。原主机评测器另有 car_005 可见框失败和延迟 1 帧的 car_001 重捕失败，两套判据分别记录。

## 七段自然回放

历史列是同步 x86 ONNX VisDrone9 的搜索帧数，检测模型与时钟不同。V8.2 存档为 `road3-v82g`，本轮 V8.2 和 V8.3 均由 `road3-v83g/payload/track` 运行。三项分别是接受 / 搜索 / 预测接管帧数，未复跑处用 —。无逐帧身份真值，搜索少、内部重捕和提交模板都不能证明身份正确。

|视频|历史搜索|V8.2 存档|本轮 V8.2|本轮 V8.3|新版内部重捕帧|
|---|---:|---|---|---|---|
|seq1|0|2701 / 0 / 175|2703 / 0 / 173|2701 / 0 / 175|无|
|seq2|21|2643 / 20 / 0|—|2643 / 20 / 0|258|
|seq3|947|1820 / 651 / 5|—|1836 / 631 / 9|1186、1429、1984|
|seq4|0|707 / 0 / 0|—|707 / 0 / 0|无|
|seq5|29|448 / 29 / 0|—|448 / 29 / 0|无|
|seq6|0|998 / 0 / 0|—|998 / 0 / 0|无|
|seq7|1169|2566 / 773 / 24|2207 / 1130 / 21|2206 / 1145 / 12|1674、2298、2714、2942|

- 对比上次 V8.2 存档，seq1、2、4、5、6 的接受集合及控制有效性逐帧一致。seq2 仍在 238–257 搜索，跟踪中心差均值 0.57 px，最大 6.90 px。seq4、6 的最大中心差均不足 0.001 px，seq5 最大 0.31 px，仍在 449–477 搜索至片尾。对比本轮同程序 V8.2，seq1 第 842、847 帧从接受改为预测接管，控制仍有效。以上是等帧号对齐的结果。
- 七段自然回放仅 seq1 出现增长或疑似取片、跟踪或控制缓动。seq3 视角突变按约定单列，末次搜索为 2249 至片尾。未为此调整策略。
- seq7 同一程序中，V8.2 与 V8.3 在 1674 均回到暗红车，2295/2298 之后均看到了旁车误捕。第 2298 帧两版中心都在画面右边缘的浅色车上，原暗红车在偏左处。第 2714 帧两版均框在银白车。V8.3 在 2298 和 2714 内部确认并在 2301 和 2717 提交模板，不能记作找回原目标。2942 落在红色大车车头前方，2970 两版框都在该位置附近，不能据此确认原车。V8.3 从 3008 搜索至片尾。上次 V8.2 在 2741 和 2936 的错误重捕属于存档，不能套用为本次事件。
- seq7 的存档 V8.2 与本轮关闭新选项的 V8.2 相差 357 帧搜索，同程序开关相差 15 帧。不能由此判断新增策略导致或消除了退化。按用户要求不以 seq7 调参。

## occ_video_1 十车

相同的 `1.mp4` 各解码 10 次，每轮 2710 帧含十次初始化。采用 `full_object_estimates_v1`。完全可见、有真值、接受观测且跟踪框 IoU ≥ 0.45 才计匹配。均值涵盖拒绝帧。部分遮挡、完全遮挡、出画和 1 帧无标签均不计入可见 IoU。A、B 代表先后两轮，设备顺序为 V8.3 A、V8.2 A、其他六段、V8.3 B。V8.2 存档 A/B 匹配数为 2441、2444。

|同程序|可见匹配 / 2481|平均 IoU|接受低于 0.45|全遮误接受 / 109|出画误接受 / 60|30 帧内返回|检测均值 / P95 ms|非初始化回调均值 / P95 ms|
|---|---:|---:|---:|---:|---:|---:|---:|---:|
|V8.2 A|2446|0.86512|2|0|0|9/9|23.15 / 24.51|8.80 / 10.40|
|V8.3 A|2441|0.86311|2|0|0|9/9|23.29 / 24.71|8.54 / 10.01|
|V8.3 B|2441|0.86315|2|0|0|9/9|22.98 / 24.51|9.01 / 10.53|

- 同程序下降 5 帧（约 0.20 个百分点）。两轮差异均为 car_003 第 142–145 帧试用模板被回滚、直至 146 再次重捕，以及第 216 帧边缘残片保护比旧版提前一帧触发。旧版这五帧接受，新版使用运动预测，未计作可见匹配。三轮均为 861 次检测、0 过期，约 29.94 fps 受主动限速约束。没有触发增长或疑似取片、推理前取片更新、控制或跟踪缓动。没有证据将差异归因于平滑，也不能宣称无退化。
- 三轮均在 car_005 第 169、170 帧接受了低于匹配线的框，IoU 分别约 0.417、0.373。没有接受 IoU 低于 0.10 的可见观测。若看控制有效但**跟踪框** IoU 低于 0.10，旧版有 car_004 第 138 帧，V8.3 A 增加 car_003 第 139 帧，B 另有 car_003 第 145 帧（0.09993）。这些帧为运动预测。该统计未对独立控制框计算 IoU。
- 三次回放的返回等待均为 7、0、2、6、4、0、2、5、3 帧。完全遮挡 109 帧、出画 60 帧仍全部保留既有运动预测授权。零误接受不代表没有输出。部分遮挡的可见部分中心只有 12/49 帧可用，按表中顺序的跟踪中心平均偏差为 6.49、6.22、6.22 px。完全遮挡仅有 4 帧估计中心，辅助偏差 6.78、6.80、6.82 px，包含估计不确定性。出画不计算 IoU。

## 主机测试和复核入口

- Linux Debug 独立执行 CTest 34/34，A8 适配器独立重复五次通过，含浏览器测试的 pytest 385/385。中间版 f 曾在同时进行六路 ONNX 回放时出现 A8 适配器 `INPUT_DISCONTINUITY` 失败，独立重跑通过。并发负载的影响未定量证明。未修改适配器或放宽断言。
- `paired-review.html` 对照同程序自然回放的 seq1、seq7，共 415 帧。`delay-review.html` 对照同程序指定迟到的 seq1。`seq-review.html` 使用七段 V8.2 存档与 V8.3 新结果，共 714 帧。三个页面均保留历史 x86 列，seq1 可开关独立参考，使用方向键逐个切换抽样帧。`vehicle-review.html` 有十车中的 8 个窗口共 247 帧，可切换 A、B 轮，左侧为旧版存档，右侧为本轮，未包含 car_005。全量数值以日志复算为准。
- 正常回放与人为迟到的结果分开统计。网页为离线单文件，抽样范围以每页标注为准。浏览器复查见 `browser-*.log`，包括跳转、切换对照和小屏宽度。

## 工件与复算

Linux 主机最终目录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v83g`。所有 SHA-256 明细见[同名清单](road3-rk3588-vehicle-v83.sha256)。本次输入为 `/home/u20/sot-data/seq1.mov` 至 `seq6.mov`、`seq7.MOV` 和 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4`。`payload/seq-seeds.txt`、`payload/async-seeds.txt` 分别给出七段与十车初始框，固定车辆类别，不通过检测选初框。seq1 初框为 (590,440,78,86)。

|相对路径或位置|SHA-256|
|---|---|
|SOURCES，71 个编译输入|`fc3c84c7bb9d71b137a0f66230d498b2d6bf9093bf1360a0ea8dbbd5174f088c`|
|payload/track|`fe6ab8cbcb678c6df9cef1ac4163c648260d88e46d38bba6720ed7aad49e6c65`|
|WSL /home/wjm/road3-v83.WFZdVEtQ/track.dbg|`4b3433a2221a744a0c8f4de808343af44c0661fb8da07407e57c85e41a2c3aee`|
|checked/road3_host_replay|`ce98bdfc5e0e913929eff3b0f3ea9f9b0ef2fce84456a7939b5539cf4c6eebf5`|
|payload/v8/detector-rk3588-int8.rknn|`37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`|
|payload/v8/detector-manifest.json|`82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254`|
|payload/v8/road3.txt|`77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`|
|payload/nano/manifest.json|`3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261`|
|payload/v82.conf|`8c69e54528dd0a7c236d61a488a2e41b4569219f7d240a3f61b9eef1961a5928`|
|payload/v83.conf|`8c4312291a8a090077e1e0352399af3223627671564a2efb6b201cef88adc1cb`|

设备为 OK3588，Linux 5.10.66 aarch64，OpenCV 4.5.1，RKNN 1.6.0 (9a7b5d24c)，驱动 0.7.2。`/usr/lib/librknnrt.so` 为 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。设备无原生编译工具，用已有 WSL 工具链编译独立离线测量程序。证据范围为隔离程序的 RK3588 离线实测，不包含生产交付、开发板原生 Debug 移交或人工实装验收。回放程序未接入摄像头与控制通路。CPU 4–7，nice 15，检测工作线程允许在 CPU 4–7 调度（日志 `requested_cpus=4` 是数量），检测 NPU 0，NanoTrack NPU 1。seq7 限 41509 µs，其余限 33333 µs。按初始化起算，帧节拍和异步完成时机允许波动。

`iterations.sha256` 保留中间实验依据。a 仅分离取样间隔，b 试验修改解码与取片，c 的设备程序因未登记配置摘要在首帧前拒绝执行。d 修正登记后完成部分回放，设备在 seq7 配对过程中断连，重连时 uptime 约 95 秒，先前临时目录消失，原因未查明。已取回部分保留在 `road3-v83d/logs`，未拼入最终数据。e 加入持续切换时的滞后保护。首次打包误带 d 清单，被构建前校验拒绝，记录在 `road3-v83e/manifest-failure`。在全新目录改用 e 的清单，71 项通过才编译。f 加入取片衔接和离线延迟复现，只保留两次指定延迟的设备复现。g 增加增长阶段刷新并全量复测。设备重启后的原服务保持运行，未发业务或看门狗启停命令。

最终批次于主机时间 2026-12-20T15:45:35+08:00 至 16:05:31+08:00 执行，设备 14 次完整回放共 33692 帧，含正常回放 27938 帧和人为迟到两次各 2877 帧，均含初始化。各段前后读取的温度最高 67.461 ℃。第 13 段后取回进程退出（143），续取最后一轮及设备汇总，28 个日志与设备 SHA-256 全部相符。归档后逐项核验设备 e、f、g 临时目录的日志和输入，删除仅限本次创建的已核验临时文件，进程 `viewlink_app` 和 `app_watchdog.sh` 及启动标识与最终批次开始时一致。未改设备业务。历史 RGA 异常及 d 期间重启原因未查清。

下一步建议单独排查 car_003 试用回滚时的运动偏移和 car_005 低质量观测，评估缩小时控制滞后及转弯时框与车身的差异。任何真实接口验证均须先明确输出取自哪一个框。保持默认关闭，无契约更新或合并建议。

### 主机与 WSL 实际调用

下列为调用记录，复跑生成步骤应将输出指向新目录，历史目录只作只读复算。主机和 WSL 构建分别在对应工作区执行。

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export K="$A/road3-v81" H="$A/road3-v8"
export F="$A/road3-v5" S=/home/u20/sot-data T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export L="$A/road3-v82g"
export O="$A/road3-v83g"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
set -e;cmake -S .. -B "$O/debug" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122" > "$O/cmake.log"; cmake --build "$O/debug" -j3 > "$O/build.log" 2>&1 || { grep 'error:' "$O/build.log" |head -10;exit 1; };  "$O/debug/test_long_term_runtime" > "$O/targeted.log" 2>&1;tail -4 "$O/targeted.log"
(cd "$W"; env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests > "$O/pytest-final.log" 2>&1; rc=$?;tail -10 "$O/pytest-final.log";exit "$rc")
tag=checked;set -e; cmake -S road3_host -B "$O/$tag" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON > "$O/$tag-cmake.log" 2>&1; cmake --build "$O/$tag" --target road3_host_replay -j5 > "$O/$tag-build.log" 2>&1 || { grep -E 'error:|ERR' "$O/$tag-build.log" | head -12;exit 1; }; sha256sum "$O/$tag/road3_host_replay"
set -euo pipefail
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1 PYTHONPATH="$R/.venvs/yolov8-visdrone/lib/python3.10/site-packages"
runseq(){
 local prog=$1 conf=$2 tag=$3 d=$4
 "$prog" "$T" "$conf" "$A/onnx/yolov8n_refine_r1-640/detector.onnx" "$K/checked-d1/host-manifest.json" "$K/payload/v8/road3.txt" "$S/seq1.mov" 590 440 78 86 "$d" "$O/$tag.csv" --camera-off --seq1 >"$O/$tag.stdout" 2>"$O/$tag.stderr" || { tail -4 "$O/$tag.stderr";return 1; }
 tail -1 "$O/$tag.stdout"
}

(for v in 83;do for d in 2 1 alternate;do runseq "$O/checked/road3_host_replay" "$O/payload/v$v.conf" "v$v-d$d" "$d" & pids+=($!);done;done;for pid in "${pids[@]}";do wait "$pid";done)
(for v in 82;do for d in alternate 1 2;do runseq "$O/checked/road3_host_replay" "$O/payload/v$v.conf" "v$v-d$d" "$d" & pids+=($!);done;done;for pid in "${pids[@]}";do wait "$pid";done)
set -e; export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1;
run7(){
 b="$O/$1/road3_host_replay"; t=$2; delay=$3; out="$O/$4"
 "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$b" --mode "$t" --delay "$delay" --out "$out" > "$out.log" 2>&1 || { tail -12 "$out.log";return 1; }
 tail -1 "$out.log"
 "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$b" --mode "$t" --delay "$delay" --out "$out" --check-only >>"$O/verifications.log" 2>&1 || { tail -9 "$O/verifications.log";return 1; }
}
pair7(){
 "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$1" --after "$2" --out "$O/$3.json"
 "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$1" --after "$2" --out "$O/$3.json" --check-only > /dev/null
}
trial(){
 run7 "$1" "$2" "$3" "$4"
 pair7 "$L/checked-d$3" "$O/$4" "$4"
}
trial checked v83 1 checked-d1 & pid=$!;trial checked v83 2 checked-d2;wait "$pid";cmp "$O/checked-d1.conf" "$O/payload/v83.conf"
```

在 WSL 的独立构建目录解包 `sources.tar` 之后执行，`sha256sum -c SOURCES` 必须通过。

```bash
sha256sum -c SOURCES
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

设备端按 `complete.sh` 执行。脚本保留了原临时路径、服务进程及启动时刻检查，不能在另一在线实例直接复用。每段使用 `timeout 225 nice -n 15 taskset -c 4-7 ./track "$video" "$seeds" nano "$cfg" v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 "$@"`，七段附加 `--offline-seq "$s"`，十车附加 `--offline-30hz`。日志位于 `logs/$n.stdout` 和 `logs/$n.stderr`，设备原始计数与摘要见 `complete.log`。`j1v83` 与 `j1v82` 另传 `--delay-frame 825`，对已提交的这一次请求在第 827 帧前暂停取出结果，不增加休眠。两份记录在 `injected/logs` 下按 `s1v83` 和 `s1v82` 建立硬链接，与自然回放分目录复算。

独立复跑主机测试的命令如下。

```bash
set -e
ctest --test-dir "$O/debug" --output-on-failure -R '^a8_adapter$' --repeat until-fail:5 >"$O/a8-repeat.log" 2>&1
tail -4 "$O/a8-repeat.log"
ctest --test-dir "$O/debug" --output-on-failure >"$O/ctest-isolated.log" 2>&1
tail -4 "$O/ctest-isolated.log"
```

### 对已归档记录只读复算

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export K="$A/road3-v81" H="$A/road3-v8"
export F="$A/road3-v5" S=/home/u20/sot-data T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export L="$A/road3-v82g"
export O="$A/road3-v83g"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
set -euo pipefail
(cd "$U"; sha256sum --quiet -c "$O/SOURCES"; sha256sum --quiet -c docs/road3-rk3588-vehicle-v83.sha256)
(cd "$O/logs"; sha256sum --quiet -c ../retained.sha256)
sha256sum --quiet -c "$O/iterations.sha256"
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
score7(){
 local n="$1" log="$O/logs/$1"
 shift
 "$P" -m road3.vehicle_device_eval --stdout "$log.stdout" --stderr "$log.stderr" --root "$V" --vehicle "$A/vehicle-v1" --binary "$O/payload/track" --bundle "$O/payload/v8" --tracker "$O/payload/nano" --controller "$O/payload/v${n#?}.conf" --seeds "$O/payload/async-seeds.txt" --out "$O/$n.json" "$@"
}
for t in a83 a82 b83; do score7 "$t" --check-only |cmp - "$O/$t.summary"; done
"$P" -m road3.vehicle_seq1_window --run "$O/injected" --videos "$S" --artifacts "$R/artifacts" --out "$O/delayed-window.json" --compare-scale --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq_eval --run "$O/injected" --videos "$S" --artifacts "$R/artifacts" --out "$O/injected/seq-paired-v82.json" --v82 --seq 1 --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq_eval --run "$O/injected" --videos "$S" --artifacts "$R/artifacts" --out "$O/injected/seq-paired-v83.json" --v83 --seq 1 --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq_review --videos "$S" --artifacts "$R/artifacts" --compare-scale --next-run "$O/injected" --run "$O/injected" --report "$O/injected/seq-paired-v82.json" --out "$O/delay-review.html" --seq 1 --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq1_window --run "$O" --videos "$S" --artifacts "$R/artifacts" --out "$O/seq1-window.json" --compare-scale --check-only
"$P" -m road3.vehicle_scale_metrics --run "$O" --videos "$S" --artifacts "$R/artifacts" --out "$O/scale-steps.json" --check-only
"$P" -m road3.vehicle_seq_eval --run "$O" --videos "$S" --artifacts "$R/artifacts" --out "$O/seq-comparison.json" --v83 --check-only
"$P" -m road3.vehicle_seq_eval --run "$O" --videos "$S" --artifacts "$R/artifacts" --out "$O/seq-paired-v82.json" --v82 --seq 1 7 --check-only
"$P" -m road3.vehicle_seq_eval --run "$O" --videos "$S" --artifacts "$R/artifacts" --out "$O/seq-paired-v83.json" --v83 --seq 1 7 --check-only
"$P" -m road3.vehicle_seq_review --videos "$S" --artifacts "$R/artifacts" --compare-scale --next-run "$O" --run "$L" --report "$L/seq-comparison.json" --out "$O/seq-review.html" --check-only
"$P" -m road3.vehicle_seq_review --videos "$S" --artifacts "$R/artifacts" --compare-scale --next-run "$O" --run "$O" --report "$O/seq-paired-v82.json" --out "$O/paired-review.html" --seq 1 7 --check-only
"$P" -m road3.vehicle_device_review --v82-run "$L" --v83-run "$O" --check-only
```

首次生成结果时移除 `--check-only`，十车评分标准输出分别重定向到 `$O/$t.summary`。原始视频、模型、日志、截图和自包含网页均留在 Git 之外。

### 逐帧核对差异

下列片段在上面的只读复算完成后执行。第一段输出中心差均值、最大值和帧号，控制有效性变化数及开头四组接受变化区间。第二段按日志打印增长取片、疑似取片、推理前更新、控制缓动、跟踪缓动的次数。第三段列出 seq7 的内部重捕，末段按目标和帧号比较十车匹配，并单列控制有效但跟踪 IoU 低于 0.10 的帧。

```bash
"$P" - "$O" "$L" <<'PY'
from road3.vehicle_seq_eval import *
import sys
p,k=map(Path,sys.argv[1:])
for base,now in [(k/'seq-comparison.json',p/'seq-comparison.json'),(p/'seq-paired-v82.json',p/'seq-paired-v83.json')]:
 if not now.exists():continue
 reports=[json.loads(j.read_text())['sequences'] for j in (base,now)]
 for key in reports[0]:
  out=[]
  for ver,path,rep in zip(('v82','v83'),(base.parent,now.parent),reports):
   data=(path/'logs'/f's{key[3:]}{ver}.stdout').read_text().splitlines()
   out.append(trajectory(keyed(data,'ASYNC_FRAME','id'),keyed(data,'VEHICLE_DIAG','id'),int(key[3:]),ver,int(rep[key][ver]['identity']['pace_us']))[0])
  stats=compare(*out)
  print(base.stem,key,len(out[0]),*(stats['tracking_px'][k]for k in ['mean','maximum','peak_frame']),stats['control_changed'],stats['added_spans'][:4],stats['removed_spans'][:4])
PY
"$P" - "$O" <<'PY'
from pathlib import Path
import sys
import collections
p=Path(sys.argv[1])
for log in sorted((p/'logs').glob('*.stdout')):
 rows=[dict(x.split('=',1)for x in line.split()[1:]) for line in log.read_text().splitlines() if line.startswith('VEHICLE_DIAG ')]
 m=max(min(float(q["prediction_w"]),float(q["prediction_h"])) for q in rows)
 print(log.stem,len(rows),round(m,2),*(sum(int(q[k])for q in rows)for k in ['larger_crop','suspected_crop','crop_refreshed','control_eased','tracking_eased']))
PY
"$P" - "$O" <<'PY'
from road3.vehicle_seq_eval import *
import sys
p=Path(sys.argv[1])
for tag in ['s7v82','s7v83']:
 if not (p/'logs'/f'{tag}.stdout').exists(): continue
 data=(p/'logs'/f'{tag}.stdout').read_text().splitlines()
 rows=keyed(data,'ASYNC_FRAME','id');diags=keyed(data,'VEHICLE_DIAG','id')
 r,t=trajectory(rows,diags,7,tag[-3:],41509)
 s=summary(r)
 print(tag,[(s[k]) for k in ('accepted','searching','takeover','reacquired','search_spans')])
 for i in s['reacquired']:
  q=rows[i+1]
  print(i,q['source'],q['tier'],[round(float(q[k]))for k in ('x','y','w','h')],[(j,diags[j+1]['template_action'])for j in range(i,min(len(r),i+9)) if diags[j+1]['template_action']!='NONE'])
PY
"$P" - "$O" "$A" "$V" <<'PY'
import sys,itertools
from pathlib import Path
from road3 import tracking_eval as ev, tracking_pairs as tp
from road3.io_utils import digest
p,a,v=map(Path,sys.argv[1:])
targets=ev.truth(v,a/'vehicle-v1')
identity=dict(ev.bundle_identity(p/'payload/v8')[0],binary=digest(p/'payload/track'))
scores={}
for tag in ['a82','a83','b83']:
 if not (p/'logs'/f'{tag}.stdout').exists(): continue
 x,y=((p/'logs'/f'{tag}.{s}').read_text() for s in ('stdout','stderr'))
 ep,_=ev.parse(x,y,identity,targets,controller_sha256=digest(p/f'payload/v{tag[1:]}.conf'))
 scores[tag]=tp.visible_scores(ep,targets)
 print(tag,"control_valid and tracking IoU < .10",[(k,round(q['iou'],5)) for k,q in scores[tag].items() if q['control'] and q['iou'] < .10])
 print(tag,[(k,round(q['iou'],3))for k,q in scores[tag].items() if q["accepted"] and not q["matched"]])
for key in scores['a82']:
 r=[s[key]for s in scores.values()]
 if len(set(q["matched"] for q in r))!=1:
  print(key,[(q['matched'],round(q['iou'],3),q['source']) for q in r])
PY
```
