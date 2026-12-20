# Road3 V8.4 车辆贴框、A8 控制中心与遮挡回放

Detector 独立实验。分支 `codex/detector-road3-rk3588`，基线 `ad48a0cb1f849340a87f74c3b03e2f960e91c0ec`，提交由 `git log -1 --format=%H -- rk3566/nanotrack_v3/docs/road3-rk3588-vehicle-v84.md` 查询。版本号只区分本组实验。配置唯一差异是 `road3_vehicle_tight_output=true`，默认关闭，旧配置的标识不变。没有重训和替换权重，没有按文件名、目标编号或帧号选择算法。

## 先确认 A8 的输出

1. 本工作树 `adapters/a8/native-lib_impl.cpp` 中 `STATE_DO_TRACK` 调用 `set_frame_outputs`。V8.3 用 `tracking_bbox` 生成 `rect[0]`。增长取片时跟踪框本身已经有平滑。缩小后重回观测时，单独平滑的 `control_bbox` 中心没有这条通路。`rect[1]` 与 `rect_show` 使用 `display_bbox`，`rect[2]` 保留预测。初始化另走独立入口。
2. 旧 A8 宿主的已留存 26730 轮记录见 `$I/a8/uart.log` 和 `evidence.sha256`。按回调 ID、返回时间及同一会话下一次返回时间配对，41 个有对应串口记录的搜索回调内部 `control_valid=1`，接口均返回 false，60 个对应的有效长度包均为无效标志、两轴为零。可用回调的 1530 个包中，只有 1 个能在 1 像素误差内单独区分出控制框，632 个也贴近显示框。串口证据不能独自确定每帧取框来源。启动覆写、宿主限幅和调度仍独立。
3. 实验前 `/proc/1534/exe` 是 `/app/bin/viewlink_app`，SHA-256 `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70`。`$I/app-state.log` 没有证实运行服务装载本候选。适配器预设入口为 `/app/nanotrack_rk3588_a8_camera_seed_20261129/config/production-deployment.conf`。主机用 SDK 头核对 `AI_TRACK_INFO` 大小 3248、框偏移 3168、框大小 16 字节。`$I/a8/profiles.log` 已核对自动分类配置、车辆 ID 2、分层开关与模型身份。离线 seq 强制车辆类并给定初框，未覆盖实机点击自动分类。
4. 现在仅对已接受且授权的车辆 TRACKING 观测、带 `vehicle_control_eased` 且非重捕时，`rect[0]` 使用平滑控制中心。边界允许时宽高沿用校准后的跟踪框，避免来回切换未缩放和 0.95 倍宽高。其余仍传跟踪或预测框。共用整数裁剪和取整逻辑，x、y 各加宽、高整除二的结果。实际回调再按配置执行限幅，本轮 `AI_CONTROL_LIMIT=0`。不改宿主的独立限幅。
5. SDK 夹具将同一组故意分离的框送进新旧配置，`rect[0]` 从 (580,441,225,103) 变为 (613,458,224,103)，显示仍为 (600,430,185,96)。这是接口测试输入，和真实视频同编号帧分开。`tests/test_a8_control_replay.py` 另将设备日志逐帧传入真实 SDK 输出函数，比较接口状态、整数框、显示框的四条边与开关状态，随后保持算法观测不变，仅关闭适配器选框来隔离异步调度影响。
6. `TRACKING/SUSPECTED` 返回 true，`SEARCHING` 返回 false。控制轨迹、接口整数框、宿主可用状态和伺服运动有不同含义。本次未连接业务视频流、未发送控制报文，未测新版实际串口、机械响应或动态相机补偿。设备业务和看门狗均未停止。不能据此批准实装。

## 输出策略

- `LongTermRuntime::blend_vehicle_coast` 在缩小预测接管时要求已确认取片、连续一致且方向不反转的跟踪响应。宽高每次在上次尺寸的 90% 到 110% 之间向测量收敛。中心不动也可缩放，证据消失后平滑回到预测尺寸。内部运动预测和模板不使用该显示修正。
- `VehicleScaleTransition::apply` 从上次已发布的预测跟踪位置恢复，减少重新切回旧运动中心的折返。增长取片进出窗口 133 ms，缩小恢复窗口 166 ms。中心残差上限分别为短边 30% 和 20%，不无限累积。增长时显示框按自身上帧位置过渡，稳定检测可保留相对跟踪框偏移，退出时额外 100 ms 仅约束显示。无效、重捕、模板切换、保护期、断帧和贴边有独立保护。目标是贴近轮廓，未增加固定显示边距。
- `car_003` 的强检测也出现沿运动方向拖尾。强档在解码长轴沿运动方向伸长到至少 1.30 倍、横向保持 0.90–1.10 倍时，继续核对融合框、支持框的运动前沿与速度。满足原剪裁条件才去掉尾部，只沿解码框和支持框共同确认的前沿最多推进 10%。保留 NanoTrack 验证、模板试用和回滚。
- 贴边高分残片可绕过运动冻结。仅在连续同一上边或下边、峰差小于 0.10、高度不足预测的 60%、宽度超过预测的 110% 时增加拒绝。另对持续冻结且置信度下降的扁平条带补充守卫。拒绝观测后仍允许已有独立预测，不能延长其授权。第一版 `road3-v84a` 和中间版 `road3-v84b` 保留原始失败日志，b 的两轮都在完全遮挡第 217 帧误接受。
- `car_005` 进入遮挡前，跟踪响应沿运动方向收缩、横向变宽。已接受且运动输入冻结不超过 100 ms，方向有效、无同类歧义和相机运动时，按预测长度及未被遮挡的后沿恢复公共轮廓。首次要求速度年龄不超过 150 ms，延续至 300 ms 还须同向且与上一框 IoU 至少 0.65。只改输出，不回写模板和运动状态。由于旧接口默认取跟踪框，此处也会改变 `rect[0]` 中心。

## seq1 的接口与尺寸

帧号从 0 开始。`s1v83/s1v84` 与 `j1v83/j1v84` 各用同一份程序、初框 (590,440,78,86)、模型、视频、配置基础值和节拍。j 仅将第 825 帧疑似验证请求的最早返回推迟到第 827 帧，各自按实际异步时钟运行。既有 `searching` 统计剔除预测接管，A8 对两类都返回 false。

|时序与开关|宿主可用 / 2876|接管|另计搜索|连续可用中心步长均值 / P95 / 最大，px|大于 10 px|第 1444 帧显示框中心步长，px|
|---|---:|---:|---:|---:|---:|---:|
|自然 V8.3|2701|175|0|1.85 / 4.47 / 19.24|32|70.70|
|自然 V8.4|2703|173|0|1.82 / 4.24 / 14.42|31|16.16|
|迟到 V8.3|2707|169|0|1.87 / 4.47 / 21.54|39|71.54|
|迟到 V8.4|2707|169|0|1.89 / 5.00 / 17.46|40|16.38|

- 自然时序第 835 帧，上一帧为接管。跟踪尺寸步幅从 13.86% 降至 5.11%，接口尺寸从 14.17% 降至 4.79%。两版接口相对上一帧投影都是 5.10 px。新版相对上次宿主可用的第 768 帧仍有 54.20 px 位移，间隔约 2.2 秒。现有返回协议不会把中间预测当成连续可用控制。不能将这段缺口解释成连续帧跳动或声称已经平滑驱动了伺服。
- 内部 `control_bbox` 从独立运动预测转回跟踪，第 835 帧变化从 10.66 增至 48.48 px。这保留了接管期间的独立预测，让恢复后的控制中心从已发布的跟踪坐标衔接。直接使用内部控制框并忽略阶段的其他调用者有跳变风险。迟到组同一帧相邻接口步长从 11.40 降至 10.82 px。
- 自然组、迟到组分别有 26、25 帧触发接口平滑。自然组同轨迹切回旧输出，26 帧中 20 帧整数中心有差别。受切换影响的 44 个连续可用步长均值 10.27 → 10.37 px，最大 13.60 → 14.32 px。此处只替换选框来源，不能将上表两次独立运行的整段峰值改进都归给接口切换。旧版增长窗口已经平滑跟踪框，单改来源没有单独证明减振。
- 中间 b 版迟到组曾在后续转向段附近出现 35 帧搜索，a 版尾段也有过中断。最终运行未复现，单次注入不能证明对任意检测延迟稳定。固定时钟 ONNX 的 1、2、交替 1/2 帧三组都没有另计搜索。两版固定延迟 1 帧的 432–440 帧均存在内部控制无效，其他两组无此缺口。三组内部中心最大步长分别 24.41 → 29.39、21.68 → 31.23、19.98 → 30.81 px，与 A8 接口分开报告。

### 贴合度

`vehicle_seq1_extent.py` 从原片全图等比补边到 640，使用同源 YOLOv8n FP32 ONNX。对每帧只保留覆盖独立历史 NanoTrack 中心且分数至少 0.30 的唯一一辆车，要求该车置信度至少 0.75、距画面四边大于 1 px、中心差不超过框对角线的 35%。候选选择未使用待评输出。重新提取 2877 帧的所有候选和筛选结果与归档完全一致。剔除初始化后可用 2561/2876，缺失不插值。参考框带有同源模型偏差，不能替代人工真值，也不能验证目标身份。

|时序及范围|样本|框|面积比中位数 V8.3 → V8.4|平均 IoU 变化|面积超过参考 1.25 倍的帧数|
|---|---:|---|---:|---:|---:|
|自然全片|2561|跟踪|0.859 → 0.860|0.789 → 0.792|41 → 5|
|自然全片|2561|显示|0.995 → 0.991|0.825 → 0.827|77 → 36|
|双方宿主可用|2387|显示|0.986 → 0.986|0.8295 → 0.8296|37 → 31|
|自然 806–834|29|跟踪和显示|1.634 → 0.925|0.569 → 0.768|29 → 0|
|迟到 806–834|29|显示|1.486 → 0.948|0.653 → 0.798|21 → 0|
|自然 835–839|5|显示|0.924 → 0.839|0.867 → 0.798|0 → 0|
|自然 1435–1475|41|显示|1.109 → 1.097|0.698 → 0.719|12 → 8|
|自然 2790–2876|87|显示|0.949 → 0.956|0.822 → 0.826|0 → 0|

- 缩小期间旧框宽度长时间停在约 262 px，直到 835 帧恢复。新版从 801 帧起调整，805 帧约 199×118，834 帧约 167×96。自然组 806–834 全部处于接管，双方可用数为 0。该段边缘误差均值从 26.21 降至 7.36 px，主要改善算法输出。迟到组第 825 帧由 262×120 收到 176×99，见 `delay1-825.png`。
- 新版在 835–839 仍会短时偏小。自然组 2790–2876 的跟踪和接口框面积比中位数约 0.68，显示框约 0.956。面向人眼的显示使用 `rect_show` 或 `rect[1]`。直接用 `rect[0]` 画框时车身可能被截断。今后应保持中心近似不变，优先用连续可靠的检测边缘约束高度。

## 七段自然回放

V8.3 存档来自 `road3-v83g`。V8.3 本轮只复测 seq1 和 seq7，与 V8.4 使用相同程序。另列历史回放用于定位同帧差异。没有逐帧身份真值，下表每项依次为接受观测、搜索、预测接管的帧数，不将接受数当作准确率。

|序列|历史搜索|V8.3 存档|本轮 V8.3|本轮 V8.4|
|---|---:|---:|---:|---:|
|seq1|0|2701 / 0 / 175|2701 / 0 / 175|2703 / 0 / 173|
|seq2|21|2643 / 20 / 0|—|2643 / 20 / 0|
|seq3|947|1836 / 631 / 9|—|1956 / 511 / 9|
|seq4|0|707 / 0 / 0|—|707 / 0 / 0|
|seq5|29|448 / 29 / 0|—|448 / 29 / 0|
|seq6|0|998 / 0 / 0|—|998 / 0 / 0|
|seq7|1169|2206 / 1145 / 12|2594 / 753 / 16|2563 / 779 / 21|

- seq1 同程序在 842、847 额外接受两帧，跟踪中心逐帧差均值 0.67 px，最大 9.28 px。新版第 835 帧贴合侧边，但车顶与车尾仍有覆盖不足。第 1444 帧突跳减轻，车头外缘仍有滞后。
- seq2、4、5、6 与上次 V8.3 存档的接受集合、控制有效性逐帧相同。最大中心差依次 6.93、0.00018 以下、0.0151 以下、0.00009 以下 px。seq2 仍在 238–257 搜索，seq5 的 449–477 保持搜索。seq3 有视角变化，搜索段 1031–1185、1230–1431、1933–1943、2208–2350，仅记录。
- seq7 的 V8.4 比同程序 V8.3 多搜索 26 帧。新增 2132–2190 搜索，后段于 3059 接受重捕，旧版该段到 3097。2191、2298 画面中两版都落在暗红车附近，后段目标很小，3059 的内部重捕无法确认身份。V8.3 本轮与自身存档搜索差 392 帧，远大于同程序开关差。未放松重捕阈值。seq7 本轮没有 `rect0_eased`、`shrink_fit` 或 `tight_output` 事件，尚不能把差异归因于框处理。

## 核对结论与下一步

最终 RK3588 文件回放 15 次共 36402 帧，30 份输出哈希一致。51 个初始化帧剔除，主机 SDK 函数逐帧复算 36351 次，接口状态、限幅关闭时的整数 `rect[0]`、显示框及四边取整均一致。51 次选平滑框，保持相同观测仅改变接口选框时有 39 次整数中心变化。两种 seq1 运行均有连续峰值下降，也都未证明单独切换选框来源能降低平均位移。最高采样温度 67.461°C，前后 `viewlink_app` 1534 与 `app_watchdog.sh` 1535 的启动标识 1253 不变。设备临时文件按清单校验后清理，归档见本机。

优先补充恢复瞬间的首个可用指令测试，以及车顶、车尾和前沿的人工边缘参考。在相同数据上分离显示、内部预测和可用控制，继续处理 835–839 偏小、转向段滞后、`car_003` 恢复后第 146–148 帧以及 `car_006` 的回滚。控制中断后的第一条命令需要和宿主协同验证，未在算法内擅自改变搜索返回值。保留默认关闭，不作为生产交付或吊舱验收。

## occ_video_1 十车

统一使用 `data/occ_video_1/1.mp4`、`full_object_estimates_v1`、十个原有初框，每次 2710 帧含 10 次初始化。剔除初始化后，完全可见且有真值 2481、部分遮挡 49、完全遮挡 109、出画 60，另有 1 帧无可用框。匹配要求已接受且观测有效、跟踪框 IoU ≥ 0.45。表中均值按完全可见且有真值的帧计算，含预测。仅部分遮挡时使用可见中心误差，估计框的中心误差只作辅助。耗时采用异步检测调用 wall 与非初始化回调，不相加为端到端延迟。

|同一程序|可见匹配|均值 IoU|低于 0.45 仍接受|全遮 / 出画误接受|30 帧内找回|检测均值 / P95 ms|回调均值 / P95 ms|
|---|---:|---:|---:|---:|---:|---:|---:|
|A V8.3|2441|0.86278|2|0 / 0|9/9|23.07 / 24.32|8.70 / 10.26|
|A V8.4|2447|0.86361|0|0 / 0|9/9|23.33 / 24.74|8.77 / 10.38|
|B V8.3|2441|0.86356|2|0 / 0|9/9|22.85 / 24.20|8.80 / 10.42|
|B V8.4|2447|0.86307|0|0 / 0|9/9|23.08 / 24.37|8.88 / 10.40|

- `car_003` 两轮都在第 141 帧确认。A 轮该帧 IoU 从 0.621 降至 0.577。旧版 142 帧试用回滚，146 帧再次重捕。新版 142–145 帧均持续匹配，A 轮为 0.712、0.641、0.588、0.537。146–148 帧由旧版约 0.845、0.811、0.880 降至 0.526、0.544、0.614。两轮第 216 帧都保留了可见末帧，217 帧转入搜索，未把遮挡残片当成车。
- `car_005` 两轮第 169、170 帧约 0.417、0.373 → 0.578、0.556。仍有框偏差，不能按过线等同于精准外轮廓。
- 两车每轮合计新增 7 帧。A 轮 `car_006` 少匹配 214、220、221，多匹配 217、218。B 轮 `car_008` 少匹配 257。净变化均为 +6 帧。新版 A、B 的重新出现到首个匹配等待帧数依次为 [7,0,2,6,4,1,2,5,3] 与 [7,0,2,6,4,0,2,6,3]。`car_006` 仍有模板回滚。检测线程每次 861 次异步调用，均无超龄结果。
- 新版两轮完全可见且已接受的跟踪框平均面积为真值的 1.0525 / 1.0541，目标覆盖率 95.08% / 95.13%，框内目标占比 91.49% / 91.38%。旧版对应 1.0513 / 1.0498、95.07% / 95.05%、91.57% / 91.67%。没有全局缩框收益。部分遮挡中心平均误差 6.24 / 6.23 px，全遮估计中心辅助误差 6.83 / 6.83 px。
- 第 139 帧的 `car_003` 和第 138 帧的 `car_004` 仍有接近零重叠的未接受预测。完全遮挡和出画各 109 / 60 帧仍存在内部运动控制授权。不得将无误接受等同于没有预测风险。
- Linux ONNX 十车固定晚 1/2 帧相对 V8.3 各增加 `car_005` 两帧匹配，未减少原有匹配。严格单目标评估分别 9/10 和 10/10。1 帧延迟的 `car_001` 与原版均为首个可见可靠帧 182、截止 190 之前、实际 191。`car_003` 的 1 帧延迟仍在 141、150 两次重捕。主机固定时钟与 RKNN 真实异步时序分开。

## 工件与测试边界

工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`，最终记录 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-v84c`。`road3-v84a`、`road3-v84b` 为过程记录。输入和输出绝对路径及完整校验值见本页旁的 `road3-rk3588-vehicle-v84.sha256`。二进制、模型、日志、网页、参考框、截图和视频只存在于本机工件目录。

|相对路径|SHA-256|
|---|---|
|SOURCES，73 份源输入|`52e36712c633a693bd9e5ffd1117e95aef41aac400b59f3f03890f4455f9e64e`|
|payload/track|`34a3d5c224303c9000768136bcf52534679f6712f16893e8ec304326d78fca13`|
|debug/test_a8_adapter|`c33a22bab477b22cff25fef4d7509559c6b88b9f278fc70f9b05fa0cc9947c59`|
|checked/road3_host_replay|`5e9dc83412958ac758e361e43f93c79f85b6ca297a6d71d81a883134ef84fb28`|
|payload/v83.conf|`8c4312291a8a090077e1e0352399af3223627671564a2efb6b201cef88adc1cb`|
|payload/v84.conf|`8fc4d65b8da3758bcdf4b749369faa9c8a876458998cda02fa6f3bc3c05ddb52`|
|payload/v8/detector-rk3588-int8.rknn|`37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0`|
|payload/v8/detector-manifest.json|`82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254`|
|payload/v8/road3.txt|`77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`|
|payload/nano/manifest.json|`3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261`|
|payload/1.mp4|`eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`|
|seq.sha256，七片输入|`d32785193c413f511a75cb599878981395c72bb1575e0bb61e777c48a7d78c91`|

- Linux 主机 Debug CTest 34/34，A8 单测连续 5 次通过，含离线 Chromium 网页的 Python 401/401。实际主机 SDK 回调复算见 `a8-recheck.json`。`a8-part.json`、`a8-13logs.json` 为过程子集，不累计帧数。
- RK3588 forlinx,ok3588 Linux 5.10.66 aarch64，RKNN runtime `1.6.0 (9a7b5d24c@2023-12-13T17:31:11)`，驱动 `0.7.2`。设备 `/usr/lib/librknnrt.so` 摘要 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。独立程序将 NanoTrack 绑定 NPU 1，YOLOv8n INT8 640 绑定 NPU 0，视频按原有 416 区域检测调用，不改模型输入。Camera off。整批用 `nice -n 15 taskset -c 4-7`，80°C 中止保护。保留业务负载，耗时含调度影响。
- `paired-review.html` 为同程序 seq1、seq7，`seq-review.html` 为 V8.3 存档和本轮七片，`delay-review.html` 独列延迟试验。青色虚线标显示框，粉圈标 A8 回调中心。`vehicle-review.html` 保留两轮 9 个窗口共 271 张裁片，可打开显示框与接口框独立检查。日志包含所有帧，页面抽帧。

### 主机、离线程序与设备回放

这是实测命令记录。请保留 `$C84` 的现有存档。生成新工件时用新的输出目录，预先准备相同的 `payload`、`toolchain` 和 `sdk`。首次运行的主机程序在末次修正前编译，已移到 `earlier` 隔离。以下只列最终编译和整轮复跑。

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export K="$A/road3-v81" H="$A/road3-v8"
export F="$A/road3-v5" S=/home/u20/sot-data T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export L="$A/road3-v82g"
export O="$A/road3-v83g"
export I="$A/road3-v84a" B84="$A/road3-v84b" C84="$A/road3-v84c"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
set -e;cmake -S .. -B "$C84/debug" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="$R/artifacts/board-validation/ten-car-main-debug-integration-20261122" > "$C84/cmake.log"; cmake --build "$C84/debug" -j2 > "$C84/build.log" 2>&1 || { grep 'error:' "$C84/build.log" |head -10;exit 1; };  "$C84/debug/test_long_term_runtime" > "$C84/targeted.log" 2>&1;tail -4 "$C84/targeted.log"
tag=checked;set -e; cmake -S road3_host -B "$C84/$tag" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON > "$C84/$tag-cmake.log" 2>&1; cmake --build "$C84/$tag" --target road3_host_replay -j4 > "$C84/$tag-build.log" 2>&1 || { grep -E 'error:|ERR' "$C84/$tag-build.log" | head -12;exit 1; }; sha256sum "$C84/$tag/road3_host_replay"
(set -e; export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1;
run7(){
 b="$C84/$1/road3_host_replay"; t=$2; delay=$3; out="$C84/$4"
 "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$b" --mode "$t" --delay "$delay" --out "$out" > "$out.log" 2>&1 || { tail -12 "$out.log";return 1; }
 tail -1 "$out.log"
 "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$b" --mode "$t" --delay "$delay" --out "$out" --check-only >>"$C84/verifications.log" 2>&1 || { tail -9 "$C84/verifications.log";return 1; }
}
pair7(){
 "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$1" --after "$2" --out "$C84/$3.json"
 "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$1" --after "$2" --out "$C84/$3.json" --check-only > /dev/null
}
trial(){
 run7 "$1" "$2" "$3" "$4"
 pair7 "$O/checked-d$3" "$C84/$4" "$4"
}
trial checked v84 1 checked-d1 & pid=$!;trial checked v84 2 checked-d2;wait "$pid";cmp "$C84/checked-d1.conf" "$C84/payload/v84.conf") & occ=$!
set -euo pipefail
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1 PYTHONPATH="$R/.venvs/yolov8-visdrone/lib/python3.10/site-packages"
runseq(){
 local prog=$1 conf=$2 tag=$3 d=$4
 "$prog" "$T" "$conf" "$A/onnx/yolov8n_refine_r1-640/detector.onnx" "$K/checked-d1/host-manifest.json" "$K/payload/v8/road3.txt" "$S/seq1.mov" 590 440 78 86 "$d" "$C84/$tag.csv" --camera-off --seq1 >"$C84/$tag.stdout" 2>"$C84/$tag.stderr" || { tail -4 "$C84/$tag.stderr";return 1; }
 tail -1 "$C84/$tag.stdout"
}

(for v in 84;do for d in 2 1 alternate;do runseq "$C84/checked/road3_host_replay" "$C84/payload/v$v.conf" "v$v-d$d" "$d" & pids+=($!);done;done;for pid in "${pids[@]}";do wait "$pid";done)
(for v in 83;do for d in 2 1 alternate;do runseq "$C84/checked/road3_host_replay" "$C84/payload/v$v.conf" "v$v-d$d" "$d" & pids+=($!);done;done;for pid in "${pids[@]}";do wait "$pid";done)
wait "$occ"
set -e
ctest --test-dir "$C84/debug" --output-on-failure -R '^a8_adapter$' --repeat until-fail:5 >"$C84/a8-repeat.log" 2>&1
tail -4 "$C84/a8-repeat.log"
ctest --test-dir "$C84/debug" --output-on-failure >"$C84/ctest-isolated.log" 2>&1
tail -4 "$C84/ctest-isolated.log"
(cd "$W"; env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests > "$C84/pytest-verified.log" 2>&1; rc=$?;tail -10 "$C84/pytest-verified.log";exit "$rc")
```

前两次离线实验在 WSL 临时目录编译。第三次向 WSL 发送源码被自动审批拒绝。随后仅从同一构建环境取回工具链和 SDK 头文件，使用主机上的副本本地编译。`toolchain.sha256` 记录了实际使用的编译器、库、SDK 头和可执行文件。此处 ARM 程序是独立离线测试工具，未构建或替换生产业务。

```bash
set -euo pipefail
cd "$U"
{ cat "$O/source-files";printf '%s\n' adapters/a8/control_rect.hpp adapters/a8/host_tracking_status.hpp; } |sort -u >"$C84/source-files"
xargs sha256sum < "$C84/source-files" > "$C84/SOURCES"
tar cf "$C84/sources.tar" -T "$C84/source-files" -C "$C84" SOURCES
mkdir "$C84/arm";cd "$C84/arm";tar xf ../sources.tar
sha256sum -c SOURCES > ../arm-check.log
(
SDK="$C84/sdk"
CXX="$C84/toolchain/bin/aarch64-buildroot-linux-gnu-g++"
SYS=$("$CXX" -print-sysroot)
export CXX SDK SYS
"$CXX" -dumpfullversion
ls src/*.cpp tools/*.cpp | xargs -P4 -n1 sh -c '"$CXX" -std=c++17 -O2 -g -ffunction-sections -fdata-sections -Iinclude -I"$SDK/ai_alg/include" -I"$SYS/usr/include/opencv4" -c "$1" -o "$1.o"' sh
"$CXX" src/*.o tools/*.o -Wl,--gc-sections -Wl,--wrap=rknn_init -lopencv_videoio -lopencv_video -lopencv_imgproc -lopencv_core -lrknnrt -pthread -ldl -o track.dbg
"${CXX%g++}strip" -o track track.dbg
sha256sum track track.dbg
) 2>&1| tee "$C84/arm-build.log"
cp track ../payload/
cd "$C84/payload"
chmod 755 track
sha256sum -c <(grep '  track$' "$C84/arm-build.log")
sha256sum 1.mp4 async-seeds.txt seq-seeds.txt nano/* v8/* v83.conf v84.conf track > SHA256SUMS
cp "$O/seq.sha256" "$C84/"
(cd "$S";sha256sum -c "$C84/seq.sha256")
sha256sum SHA256SUMS
```

设备侧运行记录见 `complete.sh`，完整包含帧率、进程检查、温度上限、输入核验、CPU 绑定、超时、顺序和输出断言。临时目录仅用于本轮。每个回放实际命令为

```bash
timeout 225 nice -n 15 taskset -c 4-7 ./track "$video" "$seeds" nano "$cfg" v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 "$@" > "$n.stdout" 2> "$n.stderr"
```

`s` 系列按 `seq-seeds.txt` 逐片提供初框和 `--offline-seq N`，`j` 再加 `--delay-frame 825`。十车用 `async-seeds.txt` 与 `--offline-30hz`。`complete.log` 逐段记录来源、进程、温度、结束计数和日志哈希。设备路径、启动时的系统运行时间和运行时长分见 `device-dir`、`complete.log` 和各次 stdout。前后设备快照分别是 `$I/service-pre.log`、`$C84/service-final.log`。只在人工授权范围做离线回放，不在这里提供生产部署命令。

### 参考框与 SDK 夹具

```bash
cd "$U/tools"
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
"$P" -m road3.vehicle_seq1_extent --videos "$S" --artifacts "$R/artifacts" --network "$A/onnx/yolov8n_refine_r1-640/detector.onnx" --extract --out "$C84/ref-recomputed.json"
"$P" -m road3.vehicle_seq1_extent --videos "$S" --artifacts "$R/artifacts" --network "$A/onnx/yolov8n_refine_r1-640/detector.onnx" --reference "$C84/ref-recomputed.json" --run "$C84" --out "$C84/seq-extent-renewed.json"
cmp <(jq -S .windows "$C84/seq-extent.json") <(jq -S .windows "$C84/seq-extent-renewed.json")
for v in 83 84;do "$C84/debug/test_a8_adapter" --replay-outputs "$C84/payload/v$v.conf" 1280 720 <"$I/a8/fixture.in" 2>"$C84/fixture$v.log" | tee "$C84/fixture$v.out"|cmp - "$I/a8/fixture$v.out";done
```

`$I/a8/evidence.sha256` 是首轮 47 项核验存档。后续增加接口复算脚本的同轨迹对照并完善 README，两项旧版原文备份在 `$C84/a8-initial`，逐项复核旧哈希后仅调整这两条归档路径，保留原清单。`iterations.sha256` 绑定 549 份过程工件，保留过程失败，不把它们计入最终连跑。

### 归档核验和复算

从 `$U/tools` 运行。首次生成时将下列复算命令中的 `--check-only` 移除，并在未生成报告的目录运行。十车评分标准输出分别保留在 `$C84/$t.summary`，`injected` 将 `j1` 日志映射为独立的 `s1` 输入，不混用自然时序。

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export K="$A/road3-v81" H="$A/road3-v8"
export F="$A/road3-v5" S=/home/u20/sot-data T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export L="$A/road3-v82g"
export O="$A/road3-v83g"
export I="$A/road3-v84a" B84="$A/road3-v84b" C84="$A/road3-v84c"
export PYTHONDONTWRITEBYTECODE=1
cd "$U/tools"
set -euo pipefail
(cd "$U"; sha256sum --quiet -c "$C84/SOURCES"; sha256sum --quiet -c docs/road3-rk3588-vehicle-v84.sha256)
(cd "$C84/logs"; sha256sum --quiet -c ../retained.sha256)
sha256sum --quiet -c "$C84/iterations.sha256"
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
score7(){
 local n="$1" log="$C84/logs/$1"
 shift
 "$P" -m road3.vehicle_device_eval --stdout "$log.stdout" --stderr "$log.stderr" --root "$V" --vehicle "$A/vehicle-v1" --binary "$C84/payload/track" --bundle "$C84/payload/v8" --tracker "$C84/payload/nano" --controller "$C84/payload/v${n#?}.conf" --seeds "$C84/payload/async-seeds.txt" --out "$C84/$n.json" "$@"
}
for t in a83 a84 b83 b84; do score7 "$t" --check-only |cmp - "$C84/$t.summary"; done
"$P" -m road3.vehicle_seq1_window --run "$C84/injected" --videos "$S" --artifacts "$R/artifacts" --out "$C84/delayed-window.json" --compare-tight --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq_eval --run "$C84/injected" --videos "$S" --artifacts "$R/artifacts" --out "$C84/injected/seq-paired-v83.json" --v83 --seq 1 --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq_eval --run "$C84/injected" --videos "$S" --artifacts "$R/artifacts" --out "$C84/injected/seq-paired-v84.json" --v84 --seq 1 --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq_review --videos "$S" --artifacts "$R/artifacts" --compare-tight --next-run "$C84/injected" --run "$C84/injected" --report "$C84/injected/seq-paired-v83.json" --out "$C84/delay-review.html" --seq 1 --delay-frame 825 --check-only
"$P" -m road3.vehicle_seq1_window --run "$C84" --videos "$S" --artifacts "$R/artifacts" --out "$C84/seq1-window.json" --compare-tight --check-only
"$P" -m road3.vehicle_scale_metrics --compare-tight --run "$C84" --videos "$S" --artifacts "$R/artifacts" --out "$C84/scale-steps.json" --check-only
"$P" -m road3.vehicle_seq_eval --run "$C84" --videos "$S" --artifacts "$R/artifacts" --out "$C84/seq-comparison.json" --v84 --check-only
"$P" -m road3.vehicle_seq_eval --run "$C84" --videos "$S" --artifacts "$R/artifacts" --out "$C84/seq-paired-v83.json" --v83 --seq 1 7 --check-only
"$P" -m road3.vehicle_seq_eval --run "$C84" --videos "$S" --artifacts "$R/artifacts" --out "$C84/seq-paired-v84.json" --v84 --seq 1 7 --check-only
"$P" -m road3.vehicle_seq_review --videos "$S" --artifacts "$R/artifacts" --compare-tight --next-run "$C84" --run "$O" --report "$O/seq-comparison.json" --out "$C84/seq-review.html" --check-only
"$P" -m road3.vehicle_seq_review --videos "$S" --artifacts "$R/artifacts" --compare-tight --next-run "$C84" --run "$C84" --report "$C84/seq-paired-v83.json" --out "$C84/paired-review.html" --seq 1 7 --check-only
"$P" -m road3.vehicle_device_review --v83-run "$C84" --v84-run "$C84" --check-only
"$P" -m road3.vehicle_seq1_extent --videos "$S" --artifacts "$R/artifacts" --network "$A/onnx/yolov8n_refine_r1-640/detector.onnx" --reference "$I/seq-proxy/reference.json" --run "$C84" --out "$C84/seq-extent.json" --check-only
"$P" -m road3.vehicle_seq1_extent --videos "$S" --artifacts "$R/artifacts" --network "$A/onnx/yolov8n_refine_r1-640/detector.onnx" --reference "$I/seq-proxy/reference.json" --run "$C84/injected" --delay-frame 825 --out "$C84/seq-extent-delay.json" --check-only
(cd "$C84";sha256sum --quiet -c toolchain.sha256)
(cd "$I/seq-proxy";sha256sum --quiet -c SHA256SUMS)
(cd "$I/a8";sha256sum --quiet -c "$C84/a8-initial/evidence.sha256")
(cd "$U";"$P" tests/test_a8_control_replay.py --run "$C84" --adapter "$C84/debug/test_a8_adapter" --out "$C84/a8-recheck.json" --check-only)
```

### 同帧检查

```bash
"$P" - "$C84" "$O" <<'PY'
from road3.vehicle_seq_eval import *
import sys
p,k=map(Path,sys.argv[1:])
for base,now in [(k/'seq-comparison.json',p/'seq-comparison.json'),(p/'seq-paired-v83.json',p/'seq-paired-v84.json')]:
 if not now.exists():continue
 reports=[json.loads(j.read_text())['sequences'] for j in (base,now)]
 for key in reports[0]:
  out=[]
  for ver,path,rep in zip(('v83','v84'),(base.parent,now.parent),reports):
   data=(path/'logs'/f's{key[3:]}{ver}.stdout').read_text().splitlines()
   out.append(trajectory(keyed(data,'ASYNC_FRAME','id'),keyed(data,'VEHICLE_DIAG','id'),int(key[3:]),ver,int(rep[key][ver]['identity']['pace_us']))[0])
  stats=compare(*out)
  print(base.stem,key,len(out[0]),*(stats['tracking_px'][k]for k in ['mean','maximum','peak_frame']),stats['control_changed'],stats['added_spans'][:4],stats['removed_spans'][:4])
PY
"$P" - "$C84" "$A" "$V" <<'PY'
import sys
from pathlib import Path
from road3 import tracking_eval as ev, tracking_pairs as tp
from road3.io_utils import digest
import json,collections
p,a,v=map(Path,sys.argv[1:])
targets=ev.truth(v,a/'vehicle-v1')
identity=dict(ev.bundle_identity(p/'payload/v8')[0],binary=digest(p/'payload/track'))
scores={}
for tag in ['a83','a84','b83','b84']:
 if not (p/f'{tag}.json').exists(): continue
 x,y=((p/'logs'/f'{tag}.{s}').read_text() for s in ('stdout','stderr'))
 ep,_=ev.parse(x,y,identity,targets,controller_sha256=digest(p/f'payload/v{tag[1:]}.conf'))
 scores[tag]=tp.visible_scores(ep,targets)
 r=json.loads((p/(tag+'.json')).read_text());s=r['states'];w=s['visible'];t=r['timing']
 print(tag,w['matched'],round(w['iou']['mean'],5),w['accepted_below_match'],w['control_severe'],[e['delay_frames'] for e in r['returns']],s['full_occlusion']['accepted'],s['out_of_view']['accepted'],s['full_occlusion']['control'],s['out_of_view']['control'],t['async_calls'],t['stale'],round(t['wall_ms']['mean'],2),t['wall_ms']['p95'],round(t['all_noninit_ms']['mean'],2),t['all_noninit_ms']['p95'])
 print('extent',[(key,round(data['mean'],4))for key,data in r['diagnostics']['extent']['accepted'].items()])
 print('partial',s['partial_occlusion']['partial_center_px']['mean'],s['full_occlusion']['estimated_center_px']['mean'])
 print('bad',[(k,round(q['iou'],4),q['accepted']) for k,q in scores[tag].items() if (q['control'] and q['iou'] < .10) or (q['accepted'] and not q['matched'])])
 for car,ids in [('car_003',[139,*range(141,149),216]),('car_005',[169,170])]:
  print(car,[(i,round(scores[tag][car,i]['iou'],3),int(scores[tag][car,i]['matched']))for i in ids])
for key in next(iter(scores.values())):
 r=[s[key]for s in scores.values()]
 if len(set(q['matched'] for q in r))!=1:print(key,[(int(q['matched']),round(q['iou'],3))for q in r])
PY
"$P" - "$C84" <<'PY'
import sys,math
from pathlib import Path
from road3 import vehicle_seq_eval as seq
from road3.vehicle_device_eval import interface_center
for p in sorted((Path(sys.argv[1])/'logs').glob('[sj]1v*.stdout')):
 lines=p.read_text().splitlines();f,d=[seq.keyed(lines,k,'id')for k in ['ASYNC_FRAME','VEHICLE_DIAG']]
 tx=lambda i:seq.center(seq.box(f[i]))
 px=lambda i:seq.center(seq.box(d[i],"display_"))
 rx=lambda i:interface_center(seq.box(d[i],"rect0_"))
 print(p.stem,'host/smooth/search',sum(r['host_available']=='1' for r in d.values()), sum(r['rect0_eased']=='1' for r in d.values()),sum(f[i]['phase']=='SEARCHING' and d[i]['state_change_reason']!='VEHICLE_PREDICTION_TAKEOVER'for i in d))
 for k in (tx,rx,px):
  x=[(round(math.dist(k(i),k(i-1)),2),i-1)for i in range(3,2878)if d[i]['host_available']==d[i-1]['host_available']=='1']
  print(x and sorted(x,reverse=True)[:3])
 for j in (835,1444,1451,2807):
  i=j+1;print(j,d[i]['host_available'],d[i]['rect0_eased'],*(round(math.dist(k(i),k(i-1)),2)for k in [tx,rx,px]),*(round(k(i)[a],1)for k in [tx,rx] for a in range(2)))
PY
```
