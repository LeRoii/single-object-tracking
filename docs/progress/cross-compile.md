# 生产交叉编译任务进度

- 任务状态：`a8_fused4_human_timing_observed_main_integration_authorized`
- 最近核对：`2026-12-09T22:40:49+08:00`
- 核对分支/工作树：`codex/a8-fused-integrate-20261209` / `/home/u20/.codex/worktrees/rk3588-integrate-three-improvements/single-object-tracking`
- 实际部署/测试源码：`7f9f5598fc5bb99d1dd34460cfd43841d30ddbe4`；用户本轮授权将当前改动合入main并推送，main整合目标为本记录所在提交，实际远端身份以推送后ls-remote为准。
- 责任边界：11673人工短测观察到28.07FPS，尚未稳定30FPS；合并代码不等于正式生产或目标身份验收。未重新部署/启停吊舱程序，协调契约保持原裁决。

## 2026-12-09T22:40:49+08:00 11673人工测试记录及main合并授权

- 实际消费源码7f9f559、部署记录a009fc70285bb243adf7070c272cda5f3841cca0，程序SHA63468cbeaf44e555c9f73eb9d34c0dd2cb5d498df89e99f48feda2986a723c76。用户明确表示已测后要求合并并推送；不将状态日志当目标身份验收。原始13文件已从吊舱只读取回并逐项核对哈希，比较用7512八项日志身份再次匹配。
- 测试目录/app/nanotrack_rk3588_fused4_20261209/log/manual-fused-1-limit-0-5034-11673，357 DO_TRACK及3 INIT，全部TRACKING/UNKNOWN，357次配准有效、fused_used=1、workers=4、亲和错误0。三段27.62/28.51/27.97FPS，按段内起点间隔汇总28.074FPS；回调均27.845ms，预处理8.523ms（合并5.598、后续配准派发2.925），runtime18.325ms。间隔均35.620ms，回调外7.772ms，2个间隔>50ms、0个>100ms。没有AI异常，宿主canvas告警与旧版本都存在；未由进程缺席推断异常退出。
- 相较7512：26.370->28.074FPS（+6.46%），完整回调29.847->27.845ms（-2.002），预处理10.485->8.523ms（-1.962），runtime18.359->18.325ms基本不变。三个初始化172.114/157.315/142.011ms单列，不混入正常帧。每段仅约3.7~4.8秒、非同场景开关配对，不证明全部场景30FPS或身份保持。
- 汇总与日志身份保存docs/deployments/rk3588-a8-fused4-20261209/manual-11673-timing.json；原始数据位于artifacts/a8-fused4-20261209/manual-11673。src跟踪核心相对main@3eef0b599782bc428dc91161f470824744635f5a无差异；当前改动为相机预处理、A8接线/默认关闭的取证设施、独立实验/回归和文档，裁剪一致性实验未接入运行路径。
- main工作树/home/u20/single-object-tracking/.worktrees/occlusion-main-integration起始干净、HEAD3eef0b5；当前分支以其为祖先，可快进整合。主机31/31及同源ARM两项单测证据保持有效，7f9f559之后仅文档，合并后将再次核对源树身份，不把文档改动误报为新程序验证。远端核对/快进及非强制推送结果记录于本次终端证据。

### Handoff

- 协调/Debug接收本提交和7f9f559对应A8源码/测试身份。用户授权main合并与推送，不包含Debug同步；未修改STATUS/integration-contract。后续消费main时仍核对实际head、模型和已部署63468cbe程序，main代码同步不会自动替换板端程序。
- 实际调用频率已升至约28FPS，剩余约2.3ms平均间隔缺口及波动仍待优化。性能分析使用preprocessing_ms而非合并模式的camera elapsed_ms，并结合完整callback_us；没有更改相位门限、跟踪阈值、控制输出或A8库。

## 2026-12-09T22:33:10+08:00 四线程合并预处理A8候选安装完成，等待用户启动

- 实际消费7f9f5598fc5bb99d1dd34460cfd43841d30ddbe4；归档SHA e3a5ae61d419dde63dbab62fa1c898cfadaed5b1308294aa23b3cc193cf8110c。WSL1.101隔离目录/home/wjm/a8-fused4-20261209/sdk执行BUILD_JOBS=4 ./run.sh --platform A8 --no-install成功。宿主库fec1c432...，原SDK关键源码/旧构建/库五项前后校验全部OK。部署副本仅替换配置/日志路径及身份文本，prepare-input.py与实际编译输入cmp相同；诊断封装2e10606d...复用已核验版本。
- 新viewlink_app SHA63468cbeaf44e555c9f73eb9d34c0dd2cb5d498df89e99f48feda2986a723c76，包SHAb3aa17982b05343b0c052fc95150cf86a7b2f94a49a0a982317e3b1d8c063641。安装根/app/nanotrack_rk3588_fused4_20261209。七项模型从逐项重新核验的ad50710目录复制，model清单1ff2ad62...一致；controller b02c85cd...不变，部署配置3f787c4f...仅改根目录。
- 主机31/31通过；同源ARM test_fused_preprocess（b904c2b5...）及test_a8_preprocess（cf0ef4f6...）在吊舱执行均PASS，验证像素、位移、断帧、取消、异常重试、模式/分辨率切换和回退；仅合成输入，不调用摄像头/串口或RKNN。源程序保留原路径开关，AI_CAMERA_FUSED_PREPROCESS默认1，4个streamed worker；为0回原同帧重叠路径。CONTROL_LIMIT/DEBUG_IMAGES/CORNER_CAPTURE均0。
- payload/models校验通过；初次裸ldd因未设置/app/lib显示两个编解码库缺失，保留初始记录，按启动相同LD_LIBRARY_PATH=/app/lib:/usr/lib复查后全部解析，loader --verify成功。开启/关闭合并的start-test --check均CHECK OK，日志分别preflight-fused-1-limit-0-4790-10174及preflight-fused-0-limit-0-4790-10204；非法开关拒绝。脚本SHAd5a43d2d...与本地一致，最终PREFLIGHT_EXIT=0。
- /app/bin/viewlink_app仍46325de3...，rknn runtime仍9c5e4317...；预检前后无viewlink进程，未启动/停止应用或改自启动。RKNN驱动debug路径不存在，未将历史驱动版本当本次观测；模型实际加载和完整回调表现等待用户启动。
- 完整源码、输入/输出路径、库/模型/程序/配置/脚本/日志哈希、命令、环境及边界见docs/deployments/rk3588-a8-fused4-20261209/deployment.json。原始构建和验证材料保留artifacts/a8-fused4-20261209。手动启动/停止和原路径对照命令见同目录README。

### Handoff

- 协调/Debug接收7f9f559及本部署记录。用户下一步运行候选并点选，之后应联合AI_CAMERA的fused_used/preprocessing_ms、events callback_us/起点间隔与跟踪CSV分析；合并阶段时间不再含于相机elapsed_ms，不能错算或重复相加。CSV17未改，文本preprocess_schema=1。
- 本候选仅为人工实际帧率和跟踪测试；尚无30FPS或效果验收，不升级生产契约。STATUS/integration-contract未改，未合main或推送。若回归，停候选后AI_CAMERA_FUSED_PREPROCESS=0使用同一程序对照，无需替换宿主库。

## 2026-12-09T22:26:56+08:00 用户授权合并4线程接入A8并部署独立候选

- 基线23199755d7fda819900405faf4369748f61c6e2a干净，新分支codex/a8-fused-integrate-20261209，工作树同上。实际消费本任务e0786bd算子及2319975结果，原始工件39项哈希已复核；上游291e62d/6b927bc/742b1f2/23ec614未变，无新增上游算法消费。用户本轮明确授权编译部署供人工测试，延续此前免开发板验证范围；这是独立候选，不是正式生产handoff。
- 精确合并算子迁至公共include；A8固定streamed四线程，新增AI_CAMERA_FUSED_PREPROCESS默认1、为0完全走原重叠路径。禁用相机/工作线程/精确缩图或非4K时走旧路径。预生成小图直接进入原灰度/相位，原始尺寸仍用于位移缩放/连续性；无新采样/降精度或跟踪门变化。
- 主机cmake构建及完整CTest31/31 PASS 10.86s，实际C回调在4K合并开/关都覆盖初始化/跟踪/异常/取消/重选/搜索返回值。独立预处理回归覆盖逐像素/位移/epoch/断帧/时间逆序/分辨率切换/旧新路径切换/关闭前提/异常清理，全部通过。
- AI_CAMERA文本新增preprocess_schema=1及fused_requested/used/workers/ms、preprocessing_ms、fused_affinity_error；CSV17不变。存图/四角取证默认关闭，算法限幅0。输入/模型/控制配置继续使用ad50710已部署候选，程序93694ed及模型清单已读取，部署前逐项重新验证。
- 下一步以本提交精确源码在WSL1.101隔离交叉编译，ARM单测、库/模型/载荷/启动脚本静态预检，安装到/app/nanotrack_rk3588_fused4_20261209；用户手动启动，不代替用户测试。配置、脚本模板及日志约定在docs/deployments/rk3588-a8-fused4-20261209。

### Handoff

- 协调/Debug接收本接入提交及后续部署身份；保持状态/契约原裁决，不自动标生产交付。实际帧率/跟踪效果待人工测试，不能把独立算子0.7~0.9ms收益当完整回调收益。本轮不合main/push。

## 2026-12-09T22:16:25+08:00 整幅合并预处理独立验证完成，4线程节省约0.7~0.9ms

- 最终消费e0786bd3059304b78613c14c977dac100422ec38，源码包ef77e13c3e3a375cb618cebafe23fc3da3fd528c9c7baa04a67cd0a32227b53b。独立unit SHA6a532c1dd84a2fe3db8216f69ccca834c6e09d1d6265140762538a4ad504cee5，benchmark SHA8bbd984caf4f624b1b535569acce560452fbf9958db905ed32558829ca35a204。编译机1.101，吊舱2.119，OpenCV3.4.15、GCC10.3 -O2；未链接libviewlink/RKNN、未加载模型。
- 主机相关3/3通过，最终扩展两种内核单测通过；ARM streamed/tiled×1..4线程，随机/极值/全部累加值/stride/回退/别名/输入保留/调用者亲和性全部通过。三版各198帧×6方案的BGR/小RGB/灰度逐像素一致，配准valid/epoch一致、CSV记录的累计x/y/response差0。输入是已获授权2:38单帧放大4K并生成平移序列，不能当真实传感器回放或跟踪效果证明。
- 最终180计时帧/方案：原重叠7.659ms（P95 8.514）；仅颜色移大核7.237ms（P95 7.593）；合并1/2/3/4线程11.314/7.772/6.906/6.745ms，4线程P95 6.803。最终4线程节省0.913ms/11.9%，首版节省0.727ms/9.7%。仅移颜色在三组有快有慢，未见稳定收益；分块版多线程较慢，最终保留两种内核并默认streamed。
- 计时包含完整4K BGR写出、整幅AREA/灰度/相位及线程等待；不含输入生成、校验/写日志、跟踪/NPU/宿主开销。当前独立基准不能直接代入现场10.485ms配准重叠区间；约0.9ms收益不足以证明现场约4.6ms缺口已消除，未宣称30FPS。
- 原始数据路径artifacts/a8-fused-preprocess-20261209，最终CSV final/pod.csv SHA f051d271412d19f3335c12cb471a5c1e93d646cf7a77e95e54d14f9800be5a2b，stderr SHA526d522f2e16a7f29352e447dcdeb412ae2ee815ed516de13a49d4a7080e9387。全部提交/输入/编译/库/二进制/日志哈希、命令、分段统计和环境见docs/experiments/rk3588-a8-fused-preprocess-20261209/results.json及README。
- 最后只读核对viewlink_app无进程，stock SHA46325de3...与原有证据一致。未改A8适配源码、宿主库、算法输入、配置/模型、跟踪门槛；未部署/启停跟踪程序、未合main/push。四上游头291e62d/6b927bc/742b1f2/23ec614复核未变，无新结果消费。

### Handoff

- 协调/Debug需接收e0786bd及本结果记录：独立合并4线程具备像素等价与小幅实测提速证据，但A8实际回调/NPU竞争和30FPS仍未验证；不得自动升级为生产交付或覆盖已部署程序。后续若用户授权接入，保留原路径开关，先测实际完整回调及分位耗时，不更改配准门或算法输入。STATUS与integration-contract不改。

## 2026-12-09T22:13:09+08:00 第二版未胜出，保留两种独立内核并默认首版

- 实际消费7a4662460789319d8908181ae7fc9ce19c7d0b50；ARM单测与198帧×6方案逐像素和配准一致性全部通过。第二版原路径7.404ms；颜色移大核7.381ms；合并1/2/3/4线程9.587/7.173/7.002/7.029ms。相比首版，寄存器分块只改善低线程数，3/4线程未改善，保留原始证据，不把理论读写减少当实测提速。
- 最终实验代码保留streamed/tiled开关，默认较快的首版streamed；主机/ARM单测扩展为两种内核×1..4线程。新工具仅用于固定最终代码身份的复核，不接入A8或部署跟踪程序。结果CSV SHA61291ca474cf4bd0b0a4333460b82a9ebd33968e1843c52b6a9159f09c699c6e，见artifacts/a8-fused-preprocess-20261209/v2。

### Handoff

- 当前证据支持首版4线程约0.7ms独立提速，远未证明完整回调30FPS。协调/Debug应保留两版结果与测量边界；后续如授权接入，再验证跟踪/NPU竞争与宿主回调，不同时修改算法输入或配准规则。

## 2026-12-09T22:09:30+08:00 首版实测后优化寄存器累加，准备同条件复测

- 实际消费e5d3d44c00d9af574843c6693bfa4e75acd23cc5，归档67b54232...。吊舱NEON单测通过；198帧×6方案（含预热）完整BGR/小图/灰度一致，配准<=1e-8px；三轮180计时帧/方案。原有重叠7.467ms；仅颜色移大核7.557ms；合并1/2/3/4线程10.947/7.636/6.852/6.740ms。仅CPU独立工具，无跟踪/NPU竞争，不能替代现场10.485ms基准。
- 首版工具unit401b5ef5...、benchmark f58da902...；结果CSV SHA29293567d2e77ebee3ef0de60cd29921eb47323514af0762e69d56505a7e6109，路径artifacts/a8-fused-preprocess-20261209/pod.csv。全部现有原始日志保留。
- 因收益不足，第二版只把ARM内核的纵向累加从逐行缓存读写改为48x12分块寄存器累加；仍每144像素完整AREA、原舍入和原灰度/相位。主机再次验证后将重新编译、NEON像素验证和同条件测时。跟踪程序未修改/部署/启停。

### Handoff

- 继续保持独立实验身份；首版收益不足以宣称30FPS，不推荐单独移动颜色转换。第二版未完成ARM实测前不可作为候选交付。没有消费他任务新结果或修改协调文件。

## 2026-12-09T22:05:01+08:00 整幅预处理合并与大核线程独立实验

- 用户授权先做第1/2项，保持整幅配准及算法输入不变，先不部署跟踪程序。基线a32ab135c4b31c5646c563d785eee5323ab61ca7干净，新分支codex/a8-fused-preprocess-20261209，工作树同上；未消费新上游结果，生产handoff仍不可用。
- 只增加独立fused预处理/benchmark/测试和CMake入口。完整4K RGB->BGR与12x12 AREA合并源图扫描，持久1..4大核线程对照；另保留仅把现有颜色转换移至大核的方案。A8适配与跟踪逻辑不改。
- 主机像素单测通过，覆盖全部累加值/stride/极值/别名/回退/输入保留/亲和性；18帧6方案的完整BGR、RGB小图、灰度逐像素一致，配准结果<=1e-8px。主机结果不代表ARM NEON或吊舱性能。实测输入为已授权2:38帧的4K放大图，哈希19244ab8...，不是原生4K序列。
- 下一步仅独立工具交叉编译、吊舱NEON单测与同输入六方案计时；不部署/启停viewlink，不访问摄像头/串口，不合main/推送。实验说明在docs/experiments/rk3588-a8-fused-preprocess-20261209/README.md。

### Handoff

- 协调/Debug接收本实验提交及随后测时记录；这是未接入A8的优化候选，不是板端交付。STATUS/契约保持原样；当前尚无30FPS证据，不把独立CPU提速直接当整机效果。

## 2026-12-09T21:48:25+08:00 四角一致性离线实测完成：可挡误报，但未证明总体提速

- 实际消费本任务9668e92d1e3f62e7320f0ca8d278b672c00438a3；源码包d32ee6106b83ff0ee4c1e0c1f4a3c3709c937ccf1772aef0af32cbba9debfb15。WSL1.101独立编译工具replay SHA546d2f7927203e9a0f6b69594eba7b554af40dec5bf5044f12e5d72d9610cc76，unit SHA c82f54c2fee152de6fdb1b176efa00174a5debf781812ea65b83b6881738f830。未修改A8适配源码、SDK、宿主库、viewlink或模型。
- 主机4/4相关CTest、吊舱合成单测exit0。主机与吊舱对441张图像436连续帧对各3轮，两票采用226（51.8%）、三票103（23.6%），其余整幅回退；>=30px运动子集102对仅13/0对采用裁剪。各轮选择稳定，主机/吊舱无判定差；独立整幅重算与415条可比日志最大差<1e-8px。输入442项（图像+capture.csv）远端与本地哈希匹配，未跨缺帧/点选边界比较。
- RK3588独立CPU4、OpenCV8线程、-O2：原整幅小图配准2.555ms；两票总5.003ms（纹理0.371、角落3.393、回退1.238），p95 8.380ms；三票总4.783ms、p95 10.749ms。全部是内存中已缩小灰度图，磁盘、原始4K取图/缩图/转灰度、回调/模型不在计时内，不宣称30FPS或端到端提速。设备无viewlink进程，未启动/停止应用或访问摄像头/串口。
- frame34/441典型假零位移由纹理门触发整幅回退，546由无一致票回退。已采用帧单步相对整幅最大差两票16.04px、三票4.12px；累计相对差两票最高94.09px、三票10.27px。无人工真值，不能把接近整幅当真实准确率。回退越多当然越接近参照，当前两票累计漂移仍需处理；三票快速段全回退，性能收益不足以支持直接接入。
- 数据与结果身份、程序/日志哈希、完整命令及边界见 `docs/experiments/rk3588-a8-corner-consensus-20261209/results.json`，原CSV留在artifacts/a8-corner-consensus-20261209。pod.csv SHA60e3c2607ee17e156d665db8ff946b3c56ca13761496e09552b32ba77dffba9f。未继续调参数凑通过结果。

### Handoff

- 协调/Debug接收9668e92及本结果记录，只作离线实验：误报防护有证据，累计位移和端到端性能尚不支持替换。没有A8接线/新viewlink部署、没有main合并/推送，STATUS/生产契约不改。若后续继续，需要解决累计位置漂移并取得原始4K预处理计时；不能把本轮灰度小图计时当整条链路收益。

## 2026-12-09T21:43:11+08:00 四角多区域一致性离线候选

- 用户授权先用本次保存图像试较大区域裁剪+纹理选择+多区域一致性+整幅回退，未授权新viewlink部署。基线45477ad干净，分支 `codex/a8-corner-consensus-offline-20261209`，工作树同上；上游291e62d/6b927bc/742b1f2/23ec614未变，未消费新上游结果。实际消费17d8b9b候选manual6074的441图像+9日志，450项与远端哈希重新一致。
- 新增仅离线工具/测试，两票与三票固定对照：结构张量最小特征值>=4、方向比率>=0.05；候选response>=0.25、NCC>=0.85、相互差<=12原图像素，最多三角；不足时原整幅门回退。无整幅答案参与裁剪投票，不接A8/不改控制。具体规则/命令和局限见docs/experiments/rk3588-a8-corner-consensus-20261209/README.md。源码与本节同提交，结果身份从Git查询。
- 主机相关4/4回归通过，合成平移/无纹理/冲突/全无效/输入保留通过；441图像436连续帧对×3轮，初步两票采用226帧、三票103帧，已采用裁剪相对整幅均无>20像素偏差；不是人工真值。最终-O2结果另存，不能混用默认优化级别历史计时。
- 现有图像已是配准灰度输入，测时仅覆盖内存中小图纹理/配准/回退，不包含4K缩图/灰度/跟踪或取证IO。WSL1.101可达，库fec1c432校验一致，吊舱图像仍在且没有viewlink进程；下一步仅独立工具交叉构建和实际RK3588小图计时，不启动/停止跟踪程序，不部署算法候选。

### Handoff

- 协调/Debug接收本提交的离线实验及数据身份；参数是实验候选，不是生产批准。不得把主机相对整幅一致当真值准确率，也不得把预缩小灰度图耗时当4K端到端收益；保留生产契约/STATUS不变，不合main/推送。

## 2026-12-09T21:25:56+08:00 四角取证候选独立安装完成，等待用户点选

- 实际消费本任务提交17d8b9b2d2c9004e95311cbb76955fac1ff0a688，源码归档SHA-256 `07967c60b27ce3e315733147155c644e559c39f9f8d7378d59f1d38f556b7904`；WSL改为用户指定1.101:2222。独立目录 `/home/wjm/a8-corner-capture-17d8b9b-20261209/sdk` 执行 `BUILD_JOBS=4 ./run.sh --platform A8 --no-install` 成功。原SDK关键源码、库和旧构建哈希前后不变。
- 新程序SHA-256 `c21ead0bc44c2cfb8370fad4897685a44c8278123003cb1e5144fbdaa8a391c5`，包 `db99a9ee722d5d30b556b4255476acadd0399c1c49a04dfd270fa4390bf5223f`。吊舱独立目录 `/app/nanotrack_rk3588_corner_capture_17d8b9b_20261209`；七项模型从逐项重新校验的第二版目录复制，控制配置b02c85cd不变。默认CORNER_CAPTURE1，原整幅相机/重叠/线程开启，CONTROL_LIMIT0、旧DEBUG_IMAGES0。
- 同SDK编译的独立test_corner_capture哈希76bcfc4eb985612e20f98c6882e3c92ca0d1ce38c5c35b4a66b54aec1e9095be，吊舱运行exit0；验证合成输入拷贝/存图/限额，无摄像头/串口访问。终端单帧复制6.027ms不是稳态回调结果，未据此声称取证无开销；用户测试后必须比较频率及丢弃记录。完整日志在artifacts/a8-corner-capture-20261209/pod-unit.log（仅stdout，诊断stderr保留于工具输出）。
- 上传包/payload/模型哈希全通过、ldd无缺失、loader --verify退出0、start-test --check为CHECK OK，预检目录log/preflight-limit-0-814-3897。stock PID1540及46325de3哈希保留，未启动候选或发送跟踪命令。全部输入/输出/模型/配置/日志路径和哈希见 `docs/deployments/rk3588-a8-corner-capture-17d8b9b-20261209/deployment.json`。

### Handoff

- 协调/Debug接收17d8b9b及本部署记录提交，独立取证候选静态预检和合成图单测通过，实际图像/帧率/快速回中共同内容待用户验证。按新README启动、四方向点选、取消后等2秒停止；新capture.csv schema1需与AI_CORNER丢弃标记和原tracking CSV17联合分析。没有更改STATUS/契约，没有合main或push。

## 2026-12-09T21:21:40+08:00 四角裁剪旁路取证：主机28/28通过，准备独立编译

- 用户授权添加四角两种尺寸测试日志/图像并编译安装，用户手动点选。基线本任务48b5743（源码ad50710），干净工作树切到 `codex/a8-corner-capture-20261209`；四上游头仍291e62d/6b927bc/742b1f2/23ec614，未消费新上游候选。当前源码与本节同提交；生产契约仍不可用。
- 原整幅配准保持控制路径。为避免实时八次phase额外负载，改为同步只复制所需RGB区域/已有整幅小图，异步保存两种裁剪的灰度输入，离线计算八组位移。新增AI_CORNER_CAPTURE默认0，实验启动设1；6次点选×前6秒/180输入、3槽、640MiB字节上限。逐帧记录复制/漏存/时间，CSV只列完成文件，PGM不调用JPEG库，header时间不污染测量像素。具体布局、字段和测量边界见 `docs/experiments/rk3588-a8-corner-capture-20261209/README.md`。
- 主机构建+CTest28/28 PASS 20.23s。覆盖缓冲所有权/非连续输入/四角像素和比例/限额/已知位移/共同区域NCC，无效或跨漏存帧不能当相邻帧比较。完整命令、程序和日志哈希在host-validation.json；不将主机测试当板端实测。
- 用户提供新WSL地址1.101后已连通，核对吊舱基线程序93694ed一致；原版PID1540运行、/app可用4.2GiB。没有停止程序或启动候选，下一步独立SDK构建、哈希预检，再给人工命令。

### Handoff

- 协调/Debug接收本次源码提交及取证schema1约定；生产CSV仍17，未知/已知目标逻辑和控制不变，不合main/推送。候选只为判断裁剪的相邻帧共同内容；不能用整幅配准估算重叠比例充当真值，不能用点选画面边缘证明物理最大转速。

## 2026-12-08T23:57:13+08:00 第二版人工回调验证完成：约26.4FPS，未达30FPS

- 用户手动启动并回复已测，实际程序哈希与93694ed候选一致，参数OVERLAP/WORKER/FAST_RESIZE/CAMERA均1，CONTROL_LIMIT/DEBUG_IMAGES均0。日志 `manual-limit-0-1579-7512`；三次点选分别161/275/116跟踪回调，6.05/10.42/4.34秒，26.430/26.285/26.492FPS。552次回调均值29.85ms，间隔约37.9ms，最大51.85ms，无超过100ms间隔。第一版约25FPS、31.8ms，仅不同现场运行对比，不是同输入配对A/B。
- 相机内部均值10.401ms（resize7.522、phase2.659），含派发/颜色转换重叠区间10.485ms；runtime18.359ms、tracker18.194ms。重叠期间资源竞争使相机单项比第一版8.13ms慢，完整回调仍约快2ms；两阶段已重叠，不能额外再叠加颜色转换时间。回调外约8ms仍存在，不能认为逐帧30FPS已经恢复。
- 555行含3次初始化全部TRACKING/UNKNOWN；552次配准有效、REGISTERED、线程亲和错误0，全部返回true。实例关联guide全部未应用，本次不能验证可识别目标补偿效果或目标身份准确率。日志有宿主canvas/RGA_BLIT参数报错，未见算法异常，不能泛称整个宿主无报错。无传感器帧号，FPS仅回调起点统计。
- 用户明确确认测试后手动停程序；最终日志和初次快照八项哈希一致，非意外退出。frames.csv SHA-256 `cb7c252fb37c41064ec6f73507a75512014b446ff186b0876e140afe6cba76db`，stderr `3073c4aa4b3698f5a2a204eeca829d8c6835983cd3acdd24cb1922dc2ec3d0da`。完整事件、环境、配置身份和测量边界见 `docs/deployments/rk3588-a8-camera-overlap-ad50710-20261208/manual-7512-timing.json`，原文件保留在本工作树artifacts同名目录manual-7512-final。

### Handoff

- 协调/Debug应接收源码ad50710与本提交的独立安装/实测记录：第二版实际小幅提速到26.4FPS，30FPS目标仍未达成；用户已手动停止。未合main/推送，不自动升级生产handoff。后续若继续优化，需区分颜色转换/配准内存竞争、18.4ms跟踪和约8ms宿主回调外间隔，避免仅看camera_ms。

## 2026-12-08T23:54:31+08:00 用户确认手动重启；第二版恢复验证并独立安装

- 实际消费本任务已提交源码 `ad507104acac99313f650db02ecd7b4055bc40b2`，工作树/分支同上。重新核对四上游头仍为291e62d/6b927bc/742b1f2/23ec614；未消费其他任务新候选，未改STATUS/契约。用户明确确认上次重启为手动，本轮恢复独立探针验证，不将其归因为程序崩溃。
- 当前吊舱上同SDK相机单测exit0，45次变换位移/response/有效性差异0。预热5次后40次统计：专用线程并行缩图3.834ms、phase2.595ms、含派发7.438ms；RGB重叠模式联合区间9.874ms，其中resize6.315ms、phase2.697ms。后者包含正常颜色转换且存在资源竞争，不能直接与前者相减推断完整回调收益。单帧素材是此前用户已授权的158s截图放大4K，非传感器原始4K；完整视频未上传。
- WSL独立SDK构建 `BUILD_JOBS=4 ./run.sh --platform A8 --no-install` 成功，原SDK源码/旧程序/库哈希不变。新程序SHA-256 `93694ed10c68e377294ee4a01aca88603615b6cf988b4bdab7622a9c0cfd9218`，包 `2ff6c7d3d337fefefe18997db3c3a2a1ef43ee8c0b292fde6930ded598ea8a41`。独立目录 `/app/nanotrack_rk3588_camera_overlap_ad50710_20261208`；配置/七项模型复用重新校验的既有main3eef0b5工件，A8库仍fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040。
- 上传、payload/模型校验、ldd、loader verify、start-test --check均通过，预检目录 `log/preflight-limit-0-1324-5317`。保留原程序PID1537，没有启动候选或发送跟踪控制。已给用户手动切换和约10秒点选步骤，实际回调/FPS待验证。完整路径、输入和输出哈希见 `docs/deployments/rk3588-a8-camera-overlap-ad50710-20261208/deployment.json`。

### Handoff

- 协调/Debug接收ad50710及本记录提交：第二版独立组件通过、已编译安装、待用户闭环；上一版约25FPS不转借给本版。保留正式handoff不可用，未合main/推送。下一步读取本版实际回调频率/分段耗时/异常及日志身份，不能只凭独立探针宣称逐帧达标。

## 2026-12-08T23:31:35+08:00 第二步候选主机通过；吊舱重启打断独立测时

- 在f7ab83d基础上实现当前帧RGB颜色转换与相机计算重叠，并将精确4K面积平均上下半输出分给两个相机计算线程；每帧全部计算完成再交给runtime，像素、质量门、累计位移语义不变。AI_CAMERA_OVERLAP=0可关闭重叠；WORKER=0同时关闭专用线程和并行缩图。未修改宿主库或宿主线程亲和性。
- 主机26/26 PASS 7.58秒；新增线程任务异常恢复、重复提交拒绝、在途取消先等待、RGB/BGR等效测试。最终并行缩图在白灰车149s起374帧的主机对比，缩略图、位移、response差异0，有效性完全一致。源码和本记录同一提交，结果身份从Git查询。这里只证实主机功能等效，不将0db81a8的25FPS实测算作新版性能。
- 吊舱在独立probe执行期间断开并重启，现场 `/proc/uptime` 69.14秒、回到 `/app/bin/viewlink_app` PID1537，/tmp探针文件清空；本任务没有执行重启或停止命令。pstore无保留信息，当前日志无法归因。已请求用户确认是否手动重启；在答复前停止设备侧测试负载，终止本机旧断线SSH等待。该重叠/并行版尚未作为viewlink部署或启动，不能将重启归因于它；独立测时被中断、没有完整输出，不能当作通过。
- 上一版用户两次测试日志已经完整保存关键跟踪段，634个DO_TRACK回调，约25FPS。相机阶段8.13ms、含派发8.39ms；尚未证明稳定30FPS，更不等于逐个传感器帧身份验证。保留此前performance.json及manual-6674-timing.json历史证据。

### Handoff

- 协调/Debug须区分0db81a8实测候选与本次仅主机验证的后续候选；main/Debug/生产契约不改。先确认这次重启是否人为，再恢复独立探针及人工完整回调测试。若非人为，需要保留启动/供电/内核证据，不仅凭突然截断的应用日志归因。

## 2026-12-08T23:24:00+08:00 用户完成0db81a8测试，实际25FPS；继续同帧重叠优化

- 用户手动启动并回复已测，程序仍为0db81a8的b6dc3528d19abdb2907cd4efafe6360bc13a8c37cd40ad0121462336e632e70f，日志manual-limit-0-1235-6674。两次282/352个跟踪回调，11.23/13.88秒，实际25.025/25.289FPS，回调均值31.953/31.590ms，间隔39.960/39.543ms；无超过100ms间隔。634帧全部TRACKING/UNKNOWN，返回true；这不是人工确认原目标身份。相机内部均值8.133ms，resize5.345ms、phase2.586ms，含派发8.390ms；CPU2宿主不变，工作线程CPU4/5/7，亲和性错误0。frameCSV/stderr快照哈希24b77920ee6bddbe56b6a52ccc99aba61a859fdb302750a7fa76e17b4802fd06 / 19cd56a707cd5abbb9fa97e1435e0110f5adec8faddc79d7610eaefe02cb8f97；完整统计见本轮artifacts/manual-6674-snapshot/summary.json。进程仍运行，UART日志快照不是整次最终文件。
- 约8ms回调外间隔使32ms回调仍只有25FPS，因此没有宣称已逐帧30FPS。继续只优化适配层：在原RGB→BGR前提交本帧相机任务，颜色转换后等待结果，再进入runtime；灰度按RGB通道顺序等价计算。AI_CAMERA_OVERLAP默认1，可置0对照；不排队、不使用旧帧位移，不改宿主线程亲和性。异常/取消/析构先drain，之后才能释放宿主输入；重复提交被拒绝。
- 主机测试增加RGB等效、重复提交拒绝、取消等待/缓冲失效后重用，26/26通过。相同SDK吊舱独立探针45次真实画面变换RGB重叠与原BGR路径位移/response/有效性差异0。重叠计算尚待新viewlink人工回调验证，不将原0db81a8测试结果归于本次修改。源码及本记录同一提交，结果身份从Git查询；不上main、不push、不修改生产handoff。

### Handoff

- 协调/Debug接收本次实际25FPS边界和后续重叠候选；虽然配准已大幅改善，0db81a8尚未达到约30FPS。下一步独立编译安装重叠候选，用户手动切换后比较同场景完整回调/间隔，而不是只比较camera_ms。

## 2026-12-08T23:18:53+08:00 相机优化候选交叉编译、独立安装与静态预检

- 实际消费本任务源码 `0db81a8124e771125d5e616d095029116b9c08c5`，算法基线 main3eef0b5；源码包 SHA-256 `8e224fcb1192d71e9e4bf5a1128b14b23b3d926a40294906bdcbe6e287f89a36`。在 `/home/wjm/a8-camera-fast-0db81a8-20261208/sdk` 独立构建，命令 `BUILD_JOBS=4 ./run.sh --platform A8 --no-install` 成功。原 SDK 关键源码、旧程序和 A8 库前后哈希一致，库仍 fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040。
- 程序 SHA-256 `b6dc3528d19abdb2907cd4efafe6360bc13a8c37cd40ad0121462336e632e70f`；安装包 `75637865b48214331127bf1aa585a5b39eb09691f0792259144e5bdaa5b04ebe`。吊舱目录 `/app/nanotrack_rk3588_camera_fast_0db81a8_20261208`，从已重新逐项校验的main3eef0b5候选复制七项模型，配置controller保持原 b02c85cd05b4120a688e4045331805d1525b495be41de21b32771dd2bcedbf6b。默认相机补偿/精确缩图/专用线程开启，限幅/存图关闭；可用 FAST_RESIZE=0及WORKER=0同时恢复原计算路径。
- 已执行新包及模型全哈希校验、ldd和动态加载器verify、`sh start-test.sh --check`，全部通过。预检 `log/preflight-limit-0-1158-5022`；原版PID1534及原bin哈希不变。未启动候选或发送跟踪/伺服命令；已请求用户手动切换并点选约10秒，待回报后核对完整回调和实际输入频率。
- 独立组件的OpenCV8线程补充测量完成，优化后含派发等待均值9.254ms，输出保持一致。该结果仍不能代替真实回调30FPS验证。完整源码/模型/二进制/日志身份和边界见本目录 `docs/deployments/rk3588-a8-camera-fast-0db81a8-20261208/deployment.json`；进度和记录同一提交，结果身份从Git查询。

### Handoff

- 协调/Debug接收0db81a8及本安装记录提交；候选仅独立静态预检通过，等待用户闭环测试，保持生产handoff为false。未修改STATUS/契约，未合main或推送。
- 后续使用本候选实际日志中的resize/phase/dispatch和CPU字段判断，不把历史106ms与独立9ms当成同环境A/B；必要时用户以两个开关同时置0跑原路径对照。日志目录按启动单独保存。

## 2026-12-08T23:14:00+08:00 相机分段测时及保留面积平均的性能候选

- 用户要求定位缩图/相位相关耗时并优化，尽量保留补偿、避免影响逐帧跟踪。从干净 `41782f7456d2dd7a17da76a26cb01fefa34678f6` 新建 `codex/a8-camera-performance-20261208`，实际消费算法 main `3eef0b599782bc428dc91161f470824744635f5a` 和本任务上一轮日志/SDK。四上游仍为 291e62d/6b927bc/742b1f2/23ec614，无其他新候选消费；未改 STATUS/契约。结果源码身份从本节同一 Git 提交查询。
- WSL `.103:2222` 初次超时，用户联网后恢复；经已固定主机指纹连接 `.2.119`。仅运行独立相机测时/一致性程序，原 `/app/bin/viewlink_app` 保持运行，无摄像头/串口访问。明确获用户许可，将此前 155146 视频2:38单帧经既有视口裁剪及4K放大后传入吊舱；这不是原生4K传感器画面。完整原片只在主机读取。
- 同一 SDK OpenCV3.4.15、原调用线程约束CPU2、线程数1、同一真实画面合成平移，预热5次后40次：原缩图149.03ms，相位相关13.11ms，总163.16ms；精确缩图且独立大核线程后缩图5.65ms，相位相关2.69ms，含派发等待总9.17ms，p95 11.48ms、最大14.19ms。普通不约束独立基线约20ms，说明计算环境会显著影响耗时；历史回调106ms没有CPU/分段信息，不能声称已复现其精确环境。可确定测得路径以缩图为主。
- 新增精确4K BGR12×12面积平均NEON实现，保留所有输入像素和OpenCV原舍入；不采用先线性缩图/抽样。其他尺寸/类型回退原AREA。A8专用同步相机工作线程仅把自身绑定CPU4–7，调用方等本帧完成，无排队/返回后借用缓冲/改变宿主线程亲和性。默认 FAST_RESIZE/WORKER均1，可分别置0对照；失败亲和性有日志。NanoTrack/质量门/控制框/返回值/模型/配置保持原样。文本AI_CAMERA追加分段与线程日志，CSV schema17不变。
- 吊舱45次同图变换，各模式像素、位移、response、有效性完全一致；主机白灰车149s起374帧放大4K序列逐像素/位移/response完全一致。主机26/26 PASS，9.86s；同SDK交叉构建的相机单测在吊舱PASS，覆盖4K非连续stride、常量/随机图/累计平移/失效恢复。相机工作线程201次调用及异常后重用通过，调用方亲和性不变。精确路径多种实现比较及落选日志均保留。
- 全部输入、源码、程序、日志哈希及测量边界见 `docs/experiments/rk3588-a8-camera-performance-20261208/performance.json`。本节只证明独立组件性能与补偿输出一致；尚未运行新viewlink闭环，不能承诺已达30FPS或真实目标跟踪效果。

### Handoff

- 协调/Debug接收本节源码提交和performance.json；相机优化为候选，不改生产handoff、不合main、不推送。主机回放是像素/配准等效检查，不是真值评分或完整NanoTrack回放。
- 下一步以本提交构建独立A8候选，保留原模型与控制配置、增加FAST_RESIZE/WORKER开关，交由用户手动点击验证CPU、分段耗时、完整回调及输入间隔。不要依据9ms独立结果宣称30FPS闭环达标。

## 2026-12-08T20:02:26+08:00 最新 main 独立候选安装完成，等待手动测试

- 分支 `codex/a8-latest-deploy-20261208`，工作树同上，基线及准备提交 `c8ebe9441976406e2c097250f5387825a8592a29`；再次 HTTPS 查询 GitHub main 仍为 `3eef0b599782bc428dc91161f470824744635f5a`，实际编译该 main 生产源码。本次提交只增加构建/启动脚本、配置副本和部署记录，不改生产算法。结果提交从 Git 查询。
- 用户提供 `192.168.1.103` 后，使用现有 SSH 密钥登录 WSL `wjm@192.168.1.103:2222`；经该机转发连接 `root@192.168.2.119`，核对既有吊舱主机指纹一致。在 `/home/wjm/a8-main-3eef0b5-20261208/sdk` 独立复制 SDK，使用原 A8 库 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040` 构建；原 SDK 关键源码、原构建二进制及库哈希前后不变。
- 执行 `BUILD_JOBS=4 ./run.sh --platform A8 --no-install` 成功。新程序 SHA-256 `a533f8c5cef4f847d4db132dc0e82f722f00383671942d2d94d60ec8c6854c47`；包 `7ed2f51245eb6bbb417c7a0d3148716963c288f413fa363bab763d80a67744bc`。本地输入、输出、模型、配置、编译日志和部署日志的绝对路径及全部 SHA-256 见 `docs/deployments/rk3588-a8-main-3eef0b5-20261208/deployment.json`；准备阶段主机回归 26/26 PASS。
- 吊舱独立目录 `/app/nanotrack_rk3588_main_3eef0b5_20261208` 上传哈希及全部 payload/七项模型校验通过，ELF 依赖全部解析，动态加载器 `--verify` 返回 0，`sh start-test.sh --check` 返回 `CHECK OK; program not started`。预检日志位于 `log/preflight-limit-0-1649-6167`。BusyBox tar 不支持 -z，首次未解出文件；随后 `gzip -dc ... | tar xf -` 成功。没有运行模型初始化或跟踪，不能声称实机效果通过。
- 保留 `/app/bin/viewlink_app` PID1534（start_ticks1256）和 watchdog PID1535，原版二进制哈希仍为 `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70`。用户先手动 `sh /app/nanotrack_rk3588_main_3eef0b5_20261208/stop-stock.sh`，再 `sh /app/nanotrack_rk3588_main_3eef0b5_20261208/start-test.sh`；新停止脚本只针对原版进程及对应看护，不改开机配置，尚未执行。测试停止用同目录 `stop-test.sh`。
- 默认 `AI_CONTROL_LIMIT=0`、`AI_CAMERA_MOTION=1`、`AI_DEBUG_IMAGES=0`；主配置是 main 原样 `rk3588-ten-car-identity.conf`。构建副本只重定向配置和日志路径及更新版本标识，保留初始化/跟踪/SUSPECTED 原返回值；日志通过原私有挂载包装器写入每次启动目录，保留此前视频配置。没有使用其他任务未提交改动。

### Handoff

- 协调/Debug 对话请接收本节同一提交及 deployment.json，登记“main 3eef0b5 A8 独立测试候选已安装、静态预检通过、人工启动与效果待验收”；生产契约仍 `available=false`，本任务未修改 STATUS/契约，也未合并或推送 main。
- 下一次测试分析使用本次程序、配置和模型身份及对应 `log/manual-*` 日志，不将历史开发板/吊舱结果冒充此次验收。用户反馈启动输出及测试现象后再读日志。原看护会重启原程序，手动切换时需先运行 stop-stock；没有主动停止现有画面。

## 2026-12-08T19:39:03+08:00 最新 main 部署准备与 A8 异步测试适配

- 开始工作树仍为 `f882283`，已明确报告与最新 main 不一致；以干净 `3eef0b599782bc428dc91161f470824744635f5a` 新建本轮分支。读取最新 main 的 STATUS、共享契约和 board-validation，核对异步候选源码 `b69eb6c7c5e89568ad5195099ea0386e5ad73e6f`、记录 `07d54d2c514a2056bc6fb23ddb801c6c49b5a0e0` 已集成；不把此前候选板测当成本次程序验收。共享生产 handoff 仍 false，未修改其裁决。
- 初次主机 **25/26 PASS**，A8 旧模拟 detector 只实现 detect_blocking，而最新核心通过 submit/poll 等待初始化，导致种子/相机提示两处断言失败。只修正 `tests/test_a8_adapter.cpp` 的模拟异步提交和消费，并增加初始化恰好提交一次且结果已消费断言；算法、配置和适配源码均未改。复测 **26/26 PASS，8.54 秒**，实际命令及源码、测试程序、前后日志哈希见 `docs/deployments/rk3588-a8-main-3eef0b5-20261208/preparation.json`。该记录与测试修复同一提交，结果身份从 Git 查询。
- 已保存原 main 算法源码归档 `/home/u20/.codex/worktrees/rk3588-integrate-three-improvements/single-object-tracking/artifacts/a8-main-3eef0b5-20261208/input/algorithm-3eef0b5.tar.gz`，SHA-256 `80420f2b69c6ef8808b24184e454ef734181838ca0445dec23f2ad7d1a1c9208`。本地原独立包七项 RK3588 官方 NanoTrack/VisDrone9 模型及清单逐个重新验证通过，输入绝对路径及哈希见 preparation.json。没有消费其他工作树未提交修改、没有新增模型或生产二进制。
- 实测 `192.168.1.104:2222`、`192.168.1.105:2222` 均 No route to host，`192.168.2.119:22` 超时，已请求用户提供当前 Windows/WSL 地址或恢复网络。GitHub SSH 22 超时、443 公钥认证失败；HTTPS 只读确认 main 成功。没有连接到吊舱、没有更改其进程或文件，也未提供未经安装验证的启动命令。
- 上游头仍为开发板 `291e62d1cb4211cf32b2dfc160ade78305774044`、数据 `6b927bc744a751a6b232f01ef6c8d0f119b924f2`、实验 `742b1f2de047ca02b7b783f3c58c9ca0cf67d33c`、A8 `23ec614b198380033ce21947970adbe922831968`。本轮未直接消费其新增工件；models 为本地既有交付缓存并重新哈希，未据此声称实机加载通过。

### Handoff

- 协调/Debug 可接收本节同一提交中的 A8 测试模拟器修复；保留旧同步测试失败证据，不把修复误报成算法修改或吊舱修复。共享 STATUS/契约由协调对话维护。
- 等待可达的 WSL 编译机地址后，核对实际 A8 SDK/库、用锁定 main 源码交叉编译，统一独立包路径及启动脚本，验证上传哈希和静态预检后才给用户启动命令。用户自行启动和测试，不主动启动吊舱程序。本节不是部署完成或人工验收，未合并/推送 main。

## 2026-11-29T23:29:46+08:00 A8 适配层合入本地 main

- 用户明确要求将本次 A8 适配层改动合入 main，先不部署。实际消费 `codex/a8-camera-seed-validity@02dc189c3b94f89e12a3f7b1c93ffa3aea0e049b`；目标工作树 `/home/u20/single-object-tracking/.worktrees/occlusion-main-integration` 合并前干净，分支 main，基线 `69edd22b6e23ee42466729a013d58fae9d7da3df`。本节记录与集成一并进入 main，最终结果提交以包含本节的 Git 提交为准。
- 重新核验 `docs/experiments/rk3588-a8-camera-adapter-20261129/manifest.json` 中全部源码、SDK 头、主机测试二进制及保留日志 SHA-256，一致。复用该源码实际 **26/26 PASS** 回归结果；本轮只增加合并记录，算法及适配源码与已测 `02dc189` 完全相同，不重复运行同一套测试。测试程序 SHA-256 `bc523e27d3af7e72880e60282e2d5635f49a042b7f336f5fd9101973542ef4d8`，CTest 日志 SHA-256 `25b7c93ddc1c644b4e3dfc980f15da5d66034719a0dc8538dbd7691f4270046e`，完整路径及其他哈希见 manifest。
- `git diff 69edd22 02dc189 -- rk3566/nanotrack_v3/src rk3566/nanotrack_v3/include` 为空；改动为 A8 适配源码、配套日志/说明及测试构建入口。保持 INIT 成功=true、TRACKING/SUSPECTED=true、SEARCHING=false；初始化验证标志不额外改变返回值或控制框。采用 `git merge --ff-only codex/a8-camera-seed-validity`，合并后检查 HEAD 与源分支一致、工作树干净。
- 已重新核对开发板 `291e62d1cb4211cf32b2dfc160ade78305774044`、数据 `6b927bc744a751a6b232f01ef6c8d0f119b924f2`、实验 `742b1f2de047ca02b7b783f3c58c9ca0cf67d33c`、交叉编译 `23ec614b198380033ce21947970adbe922831968`；没有消费其新候选。没有新模型、生产二进制、实机测试、交叉编译或吊舱部署，不推送远端、不修改 Debug，生产 handoff 仍未批准。

### Handoff

- 请协调及 Debug 对话接收包含本节的 main 提交：前三项算法改进和 A8 相机输入适配均已在本地 main；返回值保持用户既定语义。STATUS/契约仍由协调对话更新，本任务未改写。
- 适配说明和前一节中“未合入 main”是当时的交付状态，现由本节更新；实机/生产验证边界仍有效。后续部署需另行统一包路径、核对 SDK/库身份并保留实机证据；本轮不启动这些操作。

## 2026-11-29T23:28:09+08:00 A8 相机位移接线，保留原返回值逻辑

- 继续已暂停的本任务工作树修改，没有消费其他任务未提交内容。实际取用 `69edd22b6e23ee42466729a013d58fae9d7da3df` 中已记录的 `docs/deployments/rk3588-a8-recognized-three-vote-20261127/native-lib_impl.cpp`（SHA-256 `863c7b15527f980497c83b0cfa2c5ca2f0605b784007cdff36190811d0af24f6`），在 `rk3566/nanotrack_v3/adapters/a8/` 建立可维护源码候选，保留历史部署快照。新增相机参考管理、宿主返回值帮助函数、适配说明及实际 C 回调主机测试。
- **用户明确修正了上节 Handoff 的返回值要求**：不把初始化验证标志或内部 `control_valid` 作为 A8 的额外返回值门槛。初始化成功仍返回 true，DO_TRACK 只按 TRACKING/SUSPECTED=true、SEARCHING=false；标志只在适配层日志中展示，不清空或改变 `rect[0]`。核心既有初始化标志及内部输出语义不改。本项取代此前“生产适配必须检查该标志来改变返回值”的建议，不能再照旧建议接线。
- 相机输入复用 `PhaseCameraMotion`。在配置开启 `tracking_instance_guide_enabled` 时默认启用，可用 `AI_CAMERA_MOTION=0` 对照；从 BGR 帧估计累计原图像素平移，分别传给 initialize 和 process_frame。取消、红外切换、无效输入、异常清除连续性；新点选、超过 motion_max_dt_ms、重复/倒退时间及尺寸变化重建参考，断点样本无效。AI_CAMERA 记录有效性、epoch、位移、响应、update耗时、失效原因、种子验证标志、实际返回值及 guide 应用/检测源年龄。不新增图像落盘。算法输出限幅默认保持关闭，库及串口不改。
- 主机实际构建及串行 CTest **26/26 PASS，7.97 秒**（适配回调测试 0.53 秒）。`test_a8_adapter` 直接编译实际 native-lib_impl.cpp 与本地保留的 SDK ABI 头，使用 tracker/detector 测试实现，执行真实 runtime/controller 和 OpenCV；未调用 RKNN 模型加载函数由链接器剔除。测试覆盖位移方向、原图尺度、参考帧不借用宿主指针、中断/时间/尺寸/纹理失效、取图提示实际生效、取消/再初始化/切红外/异常、UNKNOWN、12 组状态与验证/控制标志组合，以及标志不改控制显示框。不是 NPU/真实图像身份或伺服闭环测试。
- 主机测试程序 `/tmp/nt-a8-camera-host/test_a8_adapter` SHA-256 `bc523e27d3af7e72880e60282e2d5635f49a042b7f336f5fd9101973542ef4d8`；日志 `/home/u20/.codex/worktrees/rk3588-integrate-three-improvements/single-object-tracking/artifacts/a8-camera-adapter-20261129/ctest.log` SHA-256 `25b7c93ddc1c644b4e3dfc980f15da5d66034719a0dc8538dbd7691f4270046e`，逐回调输出保存在 `/home/u20/.codex/worktrees/rk3588-integrate-three-improvements/single-object-tracking/artifacts/a8-camera-adapter-20261129/callbacks-and-regression.log`。native-lib.h SHA-256 `32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f`，rknn_api.h `c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a`；全部源码/输入头/日志哈希和实际复现命令见 `docs/experiments/rk3588-a8-camera-adapter-20261129/manifest.json`。没有新增模型或生产程序，不将测试程序哈希当作 viewlink_app。
- 核对上游头：开发板 `291e62d1cb4211cf32b2dfc160ade78305774044`、数据 `6b927bc744a751a6b232f01ef6c8d0f119b924f2`、实验 `742b1f2de047ca02b7b783f3c58c9ca0cf67d33c`、交叉编译 `23ec614b198380033ce21947970adbe922831968`；本轮无新增模型/算法工件消费。仅借用留存 SDK 头进行主机编译并重新哈希，不宣称它是新板端交付。共享 STATUS/契约未改，latest_handoff.available=false。

### Handoff

- 协调及 Debug 对话应接收本节同一提交，重点接收用户最终确认的 phase-only 返回值契约，撤销旧的初始化标志返回值门槛建议。候选尚未自动合入 main，未推送、未生产交叉编译、未部署或启动吊舱。
- A8 接收方需用本目录 native-lib_impl.cpp 与同提交核心源，优先包含本目录帮助头并使用自身 SDK ABI 头；候选配置/日志根路径预留在源码中，未创建部署目录，构建交付前必须与实际包统一。后续原生/生产构建、SDK 库身份、相机实时耗时及真实效果需单独验证。宿主初始化覆盖框的既有限制仍保留。

## 2026-11-29T23:05:46+08:00 前三项改动选择性集成

- 实际消费实验分支 `codex/rk3588-pod-replay-optimization@e3d439e4c816c642a8bb7ec1955a6879ea115cb2` 中的已提交部分：`6370389309329eb87f4fd20bffb4127ed46a32bb` 检测框辅助初始化；`dd680a4696e631a91ed8f5461e317e096169fcfe` 独立实例关联与取图中心提示；`62e179687605e05c4d710950fcda0b7511919920` 中心死区；`dcb5175e54633d6a57eb687698e24b1314770a7d` 局部车框拒绝；`1eb5159f6e65443096ba77586468dd6c7484e7f1` 只取新鲜度配置；`38f49bc1bb603a26456a0b40821147b38c349781` 提前读取已完成检测。没有整体合入实验分支。原工作树三个未提交响应图取证文件原样保留。
- 控制器质量/几何门槛、NanoTrack 模型推理和搜索重捕获判定保留 main 原实现；不带入第四项搜索身份守护、尺寸收窄、分轴死区或其他前置实验。关联仅修改传给 tracker 的取图计划，控制器原计划仍参与验收；无有效初始相机位移、UNKNOWN、过期/歧义检测、进入搜索等情况不获得该提示。
- 通用默认三个开关均为 false。`rk3588-ten-car-identity.conf` 显式开启前三项，新鲜度上限 150 ms，SHA-256 `b02c85cd05b4120a688e4045331805d1525b495be41de21b32771dd2bcedbf6b`。原生 CLI 还需 `--camera-motion true` 才具备关联的初始和逐帧相机输入；A8 适配层未接入此输入。生产适配必须检查 `initialization_seed_unverified`/`control_valid`，不能只沿用忽略该字段的旧 `host_tracking_available`；本轮未更改宿主库、串口、算法输出限幅或生产启动脚本。
- 实际执行 manifest 中的 CMake 构建和串行 CTest：**25/25 PASS，8.14 秒**；主机 RKNN/OpenCV 头文件下的 `main.cpp` 语法检查退出 0、无诊断。覆盖三项开关/指纹、框选择与初始化验证、相机/时间中断、局部检测和歧义拒绝、取图死区、早读/晚读一次路由、UNKNOWN 回退、异常后同帧重试。日志 `/home/u20/.codex/worktrees/rk3588-integrate-three-improvements/single-object-tracking/artifacts/integrate-three-20261129/ctest.log` SHA-256 `accfdf253c12dd7afc0daf7b2ee5431593c8eb57e5c2f2f7d2f007276cb0e6b7`；主机 runtime 测试程序 SHA-256 `5db9982ed935414c0f31f559c80757e6ddff14dcd4891fbaed8ad2a2280f5982`。完整输入提交、源码/配置、验证命令、日志和工件哈希见 `docs/experiments/rk3588-three-improvements-integration-20261129/manifest.json`。
- 已重新核对上述三份既有实验 manifest 的 Git blob 与磁盘字节，以及对应结果包 SHA-256。此前大实验快照显示：检测初始化减少掉头片段早期误疑；关联提示改善白车片段连续性；早读使提议源帧年龄中位数从 150 ms 降到 100 ms。但后段仍可能混入邻车，正式多目标回归未全部通过；这些结果不能替代本次精简组合的板端/吊舱验证。没有新增模型或生产二进制，没有新开发板运行。
- 重新核对上游分支头：开发板 `291e62d1cb4211cf32b2dfc160ade78305774044`，数据 `6b927bc744a751a6b232f01ef6c8d0f119b924f2`，实验 `742b1f2de047ca02b7b783f3c58c9ca0cf67d33c`，交叉编译 `23ec614b198380033ce21947970adbe922831968`，本轮不消费其新工件。共享 `STATUS.md` 与 `integration-contract.yaml` 不改，生产 handoff 仍为 false。目标 main 工作树合并前干净且为上述基线，采用 `git merge --ff-only codex/integrate-three-tracking-improvements`；最终 main 与本记录提交一致时才算合并完成。未推送远端、未修改 Debug、未部署吊舱。

### Handoff

- 请协调对话接收本节同一提交及 manifest，登记“前三项源码已集成、主机通过、集成快照尚无板端验证”，不要自动更新生产批准。Debug 对话如需同步，应接收该精简集成提交，而不是整体实验分支。
- A8 后续接收此提交时需补齐初始/逐帧相机位移，以及初始化未验证时的控制有效性检查；在此之前不能声称三个开关在吊舱上均已生效。下一步验证应使用本次集成快照，单独记录模型、输入、二进制及日志身份。暂停的算法实验不因本地合并而恢复。

## 2026-11-27T11:45:45+08:00 用户要求合并当前候选到 main

- `main` 工作树 `/home/u20/single-object-tracking/.worktrees/occlusion-main-integration` 合并前干净且位于 `a2cdefa609ef3fd6bbcbf937f2d8eccb51377741`；本轮实际消费 `codex/rk3588-recognized-display@5d9162e6c5f29c2cfc8ef8435861f1c186b0afde`，通过 `git merge --ff-only codex/rk3588-recognized-display` 快进到同一提交。算法源码身份 `fe7aa10bce7080955321c6102a83b8045a53b5f0`；没有消费其他任务未集成候选。任务进度本节与合并后验证记录同一提交，结果提交以 Git 身份为准。
- 在合并后的 `main` 实际执行 `cmake -S rk3566/nanotrack_v3 -B /tmp/nt-merge-recognized-main -DENABLE_RKNN_RUNTIME=OFF -DBUILD_TESTING=ON`、`cmake --build /tmp/nt-merge-recognized-main -j4`、`ctest --test-dir /tmp/nt-merge-recognized-main --output-on-failure -j4`：**25/25 PASS**。配置、构建和 CTest 日志 `/tmp/nt-merge-recognized-main-{configure,build,ctest}.log` SHA-256 分别为 `cea48f6e5af9433a9c72b2d8caa6ad6b56c4e45c816c3ae46ac16fe31973d310`、`b2a721ee5d9ed4bcac7ae220b24074aa065680b4935aed0cd8ff8351`、`7c45ce36c847e2f59de3994f710b8a96df17c00793252fc257bc288ba82164ba`。此处只证实主机合并与回归；没有新开发板验证。
- 用户随后报告该候选吊舱测试中整机重启两次。本任务只读取两份运行日志：一次约运行 27 秒，一次约 211 秒，均在输出中突然截止，第二次截止前跟踪回调仍正常；重启原因尚未确定，不能把此次源码合并视为吊舱功能验收或生产批准。协调契约 `latest_handoff.available=false`，`STATUS.md`/`integration-contract.yaml` 未改，且没有推送远端。

### Handoff

- 请协调和 Debug 对话接收 `main` 此项合并及验证记录，评审已识别目标三项响应判定与显示过渡；另需在下次吊舱复测前补齐能够跨重启保留的内核/串口供电证据。吊舱两次重启仍为开放问题，不得据 `main` 合并推断板端或吊舱通过。

## 2026-11-27T11:23:00+08:00 用户授权的吊舱独立安装和静态预检

- 用户本轮明确要求安装并提供启动命令。任务分支 `codex/rk3588-recognized-display`，工作树 `/home/u20/.codex/worktrees/rk3588-recognized-display/single-object-tracking`，本轮起点 `bcc78e555da80d7a1945041ef54dde550c17d4ea`，实际消费算法源码 `fe7aa10bce7080955321c6102a83b8045a53b5f0` 和已记录的独立 A8 包；没有消费其他任务新提交。共享契约最新生产 handoff 仍为 `available=false`。
- WSL 编译机 `/home/wjm/a8-recognized-three-vote-fe7aa10-20261127/deploy.tar` SHA-256 `0739a32623f549943b5fcb7b5900c9fc1b4f7bf53de3dbd3900b8decad739123`，经 WSL 传至吊舱 `192.168.2.119:/app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127.tar`，吊舱上哈希一致后解包到独立目录 `/app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127/`。原 `/app/bin/viewlink_app` 哈希保持 `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70`；新程序哈希 `5c5d6bfdc3716f906374c0c15bf1f30bd9650d654be0f555c94de733d635bb26`。吊舱执行 `sha256sum -c payload.sha256` 和 `sha256sum -c models.sha256` 全通过，七项模型/manifest/labels 身份匹配。运行 `sh start-test.sh --check` 返回 `CHECK OK; program not started`；预检目录 `/app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127/log/preflight-limit-0-3708-26929/`，其中 `input-check.log` SHA-256 `a3d1e7d91d1d2c30c9a11deb99984d2e9e6030e88b4e0f240ebcba79adb924aa`，`video-preflight.log` SHA-256 `fc8149040e8142ecfa77009b4c459c9ce1933e72165658a7c34d462a67782632`。最终检查没有运行中的 `viewlink_app`。
- 吊舱 SSH ED25519 指纹与 WSL 旧记录不同；新指纹 `SHA256:ukCnmiyhU3GFmsFCdm99JvNqe7dh+rFD0xlKiyGTt7w` 固定在本轮隔离的 `/home/wjm/a8-recognized-three-vote-fe7aa10-20261127/pod-known_hosts`，未覆盖旧记录。传输前吊舱主机名 `ok3588`、原程序和上轮候选程序的 SHA-256 与已记录身份一致。没有启动程序或进行目标点选，本次仅证明安装和静态预检通过。

### Handoff

- 请协调和 Debug 对话接收本轮安装记录提交；候选目录和手动启动命令见 `docs/deployments/rk3588-a8-recognized-three-vote-20261127/README.md`。共享 `STATUS.md`/`integration-contract.yaml` 未更新，不能把静态预检当成吊舱运行或人工效果验收。等待用户自行启动并反馈可识别目标显示与跟踪表现。

## 2026-11-27T11:16:13+08:00 三项改动 A8 独立候选已编译、未部署

- 实际消费已提交源码 `fe7aa10bce7080955321c6102a83b8045a53b5f0`，基线仍为 `main@a2cdefa609ef3fd6bbcbf937f2d8eccb51377741`；未消费其他任务的新候选。分支/工作树 `codex/rk3588-recognized-display` / `/home/u20/.codex/worktrees/rk3588-recognized-display/single-object-tracking`。A8 库 `A8_libs/libviewlink.a` SHA-256 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040`；AI 适配源码 SHA-256 `863c7b15527f980497c83b0cfa2c5ca2f0605b784007cdff36190811d0af24f6`，两者未修改。
- WSL 编译机 `192.168.1.105:2222` 输入 tar `/home/wjm/a8-recognized-three-vote-fe7aa10-20261127/input.tar` SHA-256 `4e78a369bda502355503820913c643dffd3653c2b7df344e84442d0eafb04a2d`；实际执行 `flock -n /tmp/codex-a8-build.lock bash /home/wjm/a8-recognized-three-vote-fe7aa10-20261127/input/build-wsl.sh` 成功。构建日志 `/home/wjm/a8-recognized-three-vote-fe7aa10-20261127/build.log` SHA-256 `b518b952eaffde4c1f1e1d9ecfba3aa07f0c84e1984abc777529107c86d2073f`；AArch64 程序 `/home/wjm/a8-recognized-three-vote-fe7aa10-20261127/viewlink_app` SHA-256 `5c5d6bfdc3716f906374c0c15bf1f30bd9650d654be0f555c94de733d635bb26`。编译机原有四项源码/程序恢复清单 SHA-256 `f11dd9db0c784c63aa5e08215aae0f577d02d478f6e4a0b7aef2b211f827b40e`，与上轮相同。
- 独立交付包与说明位于 `docs/deployments/rk3588-a8-recognized-three-vote-20261127/`；大型工件在忽略目录 `artifacts/recognized-three-vote-a8-20261127/`。部署 tar SHA-256 `0739a32623f549943b5fcb7b5900c9fc1b4f7bf53de3dbd3900b8decad739123`，程序、配置、模型、启动/停止脚本的包内哈希本地 `sha256sum -c payload.sha256` 和 `sha256sum -c models.sha256` 全通过；脚本 `sh -n` 通过。模型清单 SHA-256 `1ff2ad62b3ac7090bc650ff66d677b19a6d5249b89da4c6007abd71caabf5508`，配置 SHA-256 `5758d443899e52c42698ad638587f52ecb67a6548087b129c546445ed7de0931`。本轮未在开发板原生运行，未安装或运行于吊舱；吊舱视觉效果及交互控制尚待人工检验。

### Handoff

- 请协调和 Debug 对话接收源码 `fe7aa10bce7080955321c6102a83b8045a53b5f0` 和本轮交付记录；独立候选程序与包已就绪，但共享 `STATUS.md`/`integration-contract.yaml` 未更新，也没有协调认可的生产 handoff。旧 `fdf6ba2` 吊舱候选保持原状，人工安装和点选测试后再评估三项改动是否达到目标。

## 2026-11-27T11:12:00+08:00 已识别目标三项响应判定及显示切换主机候选

- 分支/工作树 `codex/rk3588-recognized-display` / `/home/u20/.codex/worktrees/rk3588-recognized-display/single-object-tracking`；本轮实际消费本分支已提交候选 `07edbaa8ec5984f87d95e96ebf4b0f7154a004bb`，其基础为本地 `main@a2cdefa609ef3fd6bbcbf937f2d8eccb51377741`。重新核对 `Debug@18f2673fbb65e2a27acf93241afb9b3e8bebf0ec`、A8 编译任务 `23ec614b198380033ce21947970adbe922831968` 等分支头，没有消费未集成内容；`integration-contract.yaml` SHA-256 `df76f965a63143b73b4fb65168eccb01fc2cc876ba5dddb39d33691cd7a7c095`，仍无协调批准的最新板端 handoff。本节源码及测试与进度记录同一提交，确切结果提交以 Git 提交身份为准。
- 用户要求的三项修改：已识别目标 `recognized_suspect_min_failed_metrics` 默认及 RK3588 候选配置均为 `3`；去重计算绝对/相对响应失败，PSR 与峰值区分度单项急跌不再独自触发 `SUSPECTED`，APCE 单项急跌仍可触发。原始分数底线、几何及其他安全检查不变；低于三项但出现响应下降的可靠/弱观测暂停模板学习。`SUSPECTED` 显示框保持检测器得到的相对中心偏移，临时中心每帧最多移动显示框较大边的 15%；恢复 `TRACKING` 后从当前显示位置再平滑 3 帧。控制框及 A8 库、串口协议未改。配置文件 `rk3566/nanotrack_v3/config/rk3588-ten-car-identity.conf` SHA-256 `5758d443899e52c42698ad638587f52ecb67a6548087b129c546445ed7de0931`。
- 主机实际执行 `cmake -S rk3566/nanotrack_v3 -B /tmp/nt-recognized-suspect-3-host -DENABLE_RKNN_RUNTIME=OFF -DBUILD_TESTING=ON`、`cmake --build /tmp/nt-recognized-suspect-3-host -j4`、`ctest --test-dir /tmp/nt-recognized-suspect-3-host --output-on-failure -j4`，观察到 **25/25 PASS**。构建日志 `/tmp/nt-recognized-suspect-3-build.log` SHA-256 `bfa255d751dd146695646a0b1516d060df1659cf040ab41c5fe42e3ad1c92682`；测试日志 `/tmp/nt-recognized-suspect-3-ctest.log` SHA-256 `027ebd1e5cc9edf6ede37ddeed2f2fb574c6260742c68a1c581bc5de65ae3c8d`。新增测试覆盖 9323 类似 PSR/峰值区分度下降、APCE 单项急跌、三项进入、几何/分数底线、显示中心偏移及切换步长；历史检测器守护测试显式沿用旧阈值 1，确保其原有守护断言仍有效。主机合成事件不代表吊舱图像回放或人工视觉验收。

### Handoff

- 请协调和 Debug 对话接收本轮结果提交并评审：识别目标响应门槛变为三项及显示框进入/离开 `SUSPECTED` 时的平滑；`STATUS.md` 和共享契约尚未修改。本轮是用户要求的独立吊舱候选，不是生产批准或新开发板验收。后续 A8 编译和独立包身份将追加记录，人工测试结果需由用户回报。

## 2026-11-27T10:38:14+08:00 A8 交叉编译和吊舱静态预检

- 分支/工作树 `codex/rk3588-recognized-display` / `/home/u20/.codex/worktrees/rk3588-recognized-display/single-object-tracking`；本轮实际消费已提交源码 `fdf6ba2ee510ddf75736c35caaa661b75687de2e`（基线 `main@a2cdefa609ef3fd6bbcbf937f2d8eccb51377741`），没有消费其他任务未集成候选。配套 A8 AI 接口源码、配置、脚本和部署说明位于 `docs/deployments/rk3588-a8-recognized-display-20261127/`，随本节结果提交。A8 接口在初始化时将算法检测显示框交给 `rect[1]`、`rect_show`；`rect[0]` 仍为点选控制框；A8 库及串口协议未修改。库 `A8_libs/libviewlink.a` SHA-256 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040`，AI 适配源码 SHA-256 `863c7b15527f980497c83b0cfa2c5ca2f0605b784007cdff36190811d0af24f6`。
- WSL 编译机 `192.168.1.105:2222` 上用仓库提交源码和适配源码组装 `/home/wjm/a8-recognized-display-fdf6ba2-20261127/input/`，输入 tar SHA-256 `dd5dc088ba9a5992477678e5cb4d94b6ccd09637466aa93338e9262d94951a9f`。执行 `flock -n /tmp/codex-a8-build.lock bash /home/wjm/a8-recognized-display-fdf6ba2-20261127/input/build-wsl.sh` 成功，日志 `/home/wjm/a8-recognized-display-fdf6ba2-20261127/build.log` SHA-256 `da5f8836dee5e0397757d2935963d6e71bd21c5566aeb880426a8ad43a8d3ea8`；AArch64 程序 `/home/wjm/a8-recognized-display-fdf6ba2-20261127/viewlink_app` SHA-256 `f3671802b6b3f428ac12c54e36a177670789fc6db82e29ce319af347449838e6`。WSL 原有四项源码和程序哈希在构建后恢复，恢复清单 SHA-256 `f11dd9db0c784c63aa5e08215aae0f577d02d478f6e4a0b7aef2b211f827b40e`。大型输入、部署包、二进制和日志另存于本工作树忽略目录 `artifacts/recognized-display-a8-20261127/`；哈希清单已入 Git。
- 部署 tar SHA-256 `f9e2afc10d8039f329a36564f4b333ee7492d5f27ccd9a2170711bb8c6d5ff3d`，已安装到吊舱 `192.168.2.119:/app/nanotrack_rk3588_recognized_display_fdf6ba2_20261127/`。吊舱实际执行 `sha256sum -c payload.sha256`、`sha256sum -c models.sha256` 全部通过，七个模型/manifest/labels 文件均匹配；执行 `sh start-test.sh --check` 得到 `CHECK OK; program not started`。本次预检日志 `/app/nanotrack_rk3588_recognized_display_fdf6ba2_20261127/log/preflight-limit-0-979-7851/`；其中 `input-check.log` SHA-256 `a3d1e7d91d1d2c30c9a11deb99984d2e9e6030e88b4e0f240ebcba79adb924aa`、`video-preflight.log` SHA-256 `f40b92b611c389c6d9dcb5914841589f444415b11e2619e3ac3764ae3fb22885`。原 `/app/bin/viewlink_app` SHA-256 `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70` 未变。候选未启动，尚无吊舱视觉/跟踪效果证据。手动启动和停止命令、运行日志位置见部署 README。配置默认 `AI_CONTROL_LIMIT=0`、`AI_DEBUG_IMAGES=0`，未改 UNKNOWN 策略或几何门槛。

### Handoff

- 请协调和 Debug 对话接收本次结果提交及 `fdf6ba2` 源码候选，评审已识别目标的检测显示框、保留平滑门槛和 A8 初始化输出语义。共享 `STATUS.md`、`integration-contract.yaml` 未修改；本次是用户要求的隔离吊舱试测候选，没有协调认可的生产 handoff 或开发板新验收。等待用户手动点选白车/黑车等目标报告显示贴合和抖动情况后再判断效果；不以静态预检代替人工验收。

## 2026-11-27T10:28:07+08:00 可识别目标检测框显示主机候选

- 用户在分析吊舱 `manual-limit-0-1502-14754` 的白车/黑车两次点选后要求：可识别目标使用检测框显示，但保持稳定。分支/工作树 `codex/rk3588-recognized-display` / `/home/u20/.codex/worktrees/rk3588-recognized-display/single-object-tracking`，干净起点及实际消费本地 `main@a2cdefa609ef3fd6bbcbf937f2d8eccb51377741`；`Debug@18f2673fbb65e2a27acf93241afb9b3e8bebf0ec` 只核对、未消费。源码差异仅 `AdaptiveDisplayBox`、RK3588 显式配置和对应单测，不改控制框、串口协议、A8 库或 UNKNOWN 显示路径。协调契约 `latest_handoff.available=false`，此项仍是隔离候选。
- 现移除车辆检测框强制重定心至 NanoTrack 中心以及后续检测修正的零中心偏移；初始化显示框使用裁剪后的检测框，确认后的检测框同时提供显示中心和尺寸，保留零额外留边。RK3588 配置 `display_detector_blend_alpha=1.00`，表示确认框是平滑目标；原有两次一致检测确认、类别/几何/竞争候选过滤、三帧中位与死区平滑、每帧 5% 尺寸步长继续约束实际显示输出。配置 SHA-256 `e2ad5128093875d52ae5ea8776e7ebc388f0e81dc6954b8d83ff3e3a8659be96`。初始点选控制框仍是点击框，不能因显示框调整而改变伺服输入。
- 实际 `cmake -S rk3566/nanotrack_v3 -B /tmp/nt-recognized-display-host -DENABLE_RKNN_RUNTIME=OFF`、`cmake --build /tmp/nt-recognized-display-host -j4`、`ctest --test-dir /tmp/nt-recognized-display-host --output-on-failure -j4`：**25/25 PASS**。最终 build/CTest 日志 SHA-256 `bb80cdcf0722200dfc00eb58d3d1db998a60b50ebeb8fa448347efed5852afd7` / `634daedb7c8fa203a74f044843252a481bd3d436344ea0d050e45ef9fb97cce8`；测试覆盖车框初始和持续检测中心、尺寸、同类邻车拒绝、交替检测抖动及持续中心修正。`git diff --check` 通过。无 RK3588 板端或吊舱画面实测，不以主机测试声称视觉效果验收。

### Handoff

- 请协调和 Debug 对话接收本节结果提交，评审类 2 车辆显示中心从跟踪器改为检测器确认框的语义；共享 STATUS 和 integration-contract 未修改。下一步补 A8 算法接口的初始化显示输出，交叉编译独立程序，做吊舱静态预检后由用户手动启动、点选测试。A8 候选和人工效果另行记录，不把本条主机候选视为板端交付。

## 2026-11-20T11:47:16+08:00 UNKNOWN 两项策略及恢复/搜索连续性集成

- 用户要求合并当前改动，按此前约定集成到本地main和Debug；本节目标 `main` / `/home/u20/single-object-tracking/.worktrees/occlusion-main-integration`，干净起点 `80fa51e02a9692136e1f69c17d804eba681dc9e7`。实际消费跨编译已提交 `e91a490910952efdaf7878d6b51db693d0597b70`，其中算法提交 `99567634db1bfdf8cf59bbd5f5d01631e5057272` 与 `b486a8db8d6411bfc4649eaeb82a274f34c0d028`。本节随源码形成结果提交，可由本分支 `git log -1 --format=%H -- docs/progress/cross-compile.md` 查询。远端起点核对main `80fa51e02a9692136e1f69c17d804eba681dc9e7`、Debug `af9e5dbbac08c07b35e8f3c8ad6917d19af0b0e2`；开发板 `291e62d1cb4211cf32b2dfc160ade78305774044`、数据 `6b927bc744a751a6b232f01ef6c8d0f119b924f2`、实验 `742b1f2de047ca02b7b783f3c58c9ca0cf67d33c` 未消费。
- 8个通用算法/配置解析/日志/测试文件精确取自已提交源码；保留两分支界面差异，Debug十个专有交互文件未变。新增 `rk3566/nanotrack_v3/config/rk3588-unknown-recovery-consistency.conf`，与已部署候选controller配置逐字节相同，SHA-256 `7adee7d651ff861f658b7b6f0bc4f212ab89da89cbcf126eec8fbbe6ff2991f6`。通过既有 `--controller-config` 入口选择该配置即可启用UNKNOWN两项失败、1500ms容忍、60ms恢复与120ms连续临时位置搜索起点；全局默认仍保持原兼容行为。单项异常跟踪但暂停学习，绝对/相对指标去重；几何和已识别目标分流保持原样。
- `git diff e91a490 -- <8 files>` 零差异，两个分支上述9项文件一致，`git diff --cached --check`通过。实际 `cmake -S rk3566/nanotrack_v3 -B /tmp/nt-integrate-current-main -DENABLE_RKNN_RUNTIME=OFF` 与 `cmake --build /tmp/nt-integrate-current-main -j2`成功；两边CTests依次运行避免共用/tmp冲突，本分支 `ctest --test-dir /tmp/nt-integrate-current-main --output-on-failure -j2` **23/23 PASS**。配置日志SHA `48bb8b2a1428643b4f62eb60f533e7b0f02b5b7a26cba03f7e72d938f889fb8b`、构建日志 `19663038ae83e2623d062201be21467ad390ddf66c591086244f393722708766`、CTest日志 `29b1b13ed31dbf53e9d1a81254aa710eec2f8b1bf608054bd1d9107f0a695592`，路径分别为 `/tmp/nt-integrate-current-main-configure.log`、`/tmp/nt-integrate-current-main-build.log`、`/tmp/nt-integrate-current-main-ctest.log`；主机test_long_term_controller `36ac6819428268261f039a539b7c99440f7cc7919cbc83463c9997a936717568`。本轮不改Python评测代码，未重复其既有回归。
- 仅源码集成；本轮未连接/改变吊舱进程、未交叉编译新二进制、未新增板端或人测验收。原部署仍绑定b486a8d、程序 `c18b5277029f79754f03d0031aa51a0fdbc7af6c5f06aa7c595d3d70be2a5e6e`，部署候选不能自动视为生产批准。本轮用户请求合并，尚未推送远端。部署专用脚本/工件记录保留跨编译分支。

### Handoff

- 请协调、开发板和后续Debug任务接收本节集成提交，复核源码和新增显式配置；合并不改变共享STATUS/集成契约的生产handoff裁决。原部署效果尚待人工测试，不能以主机23项通过替代板端或原目标身份验证。共享进度仍由协调对话自行更新，本任务未代发消息。

## 2026-11-20T00:54:49+08:00 UNKNOWN 通用源码集成至 main 与 Debug

- 用户要求把本轮改动合入两个分支。精确消费 `codex/rk3588-a8-cross-compile@073efdc578f50117119e9beebb251c6b410cc6b8` 的 15 个通用算法、日志、测试、评测及板端校验文件；目标干净基线为 `main@4eea40485298561b2f187f07e48879a6cf132956`、`Debug@417a265e318bc1861703b80677e6fa7bb2dbfd1e`。本节在两个目标分支分别随集成源码提交，结果提交可由各分支 `git log -1 --format=%H -- docs/progress/cross-compile.md` 查询。Debug 专有交互文件及跨编译分支的部署包、旧日志未并入；其他任务新候选未消费。
- `git diff 073efdc --` 对上述 15 个文件在两个目标工作树均为零字节差异；`git diff --check` 通过。各自执行 `cmake -S rk3566/nanotrack_v3 -B /tmp/nt-merge-unknown-{main,debug} -DENABLE_RKNN_RUNTIME=OFF`、`cmake --build ... --parallel 2`，构建成功。两边顺序执行 `ctest --test-dir ... --output-on-failure -j2` 均 **23/23 PASS**；`python3 -m unittest tests.test_evaluate_occ_video_1 scripts.tests.test_evaluate_human_occlusion_constraints -q` 均 **32/32 PASS**。没有新模型转换、开发板原生运行或吊舱人工验收。
- 主机测试工件 `/tmp/nt-merge-unknown-main/test_long_term_controller` SHA-256 `2f9fd7e2a10c73efdfa57b73d5075d3dfd333857bf2aff4ec5491d66a33323b8`，`/tmp/nt-merge-unknown-debug/test_long_term_controller` SHA-256 `285514ce8f6595998cf86fb2c557f2a859bca585dd5e4804d890e87808fbad0c`。CTest 日志 `/tmp/nt-merge-unknown-main-ctest.log` / `/tmp/nt-merge-unknown-debug-ctest.log` SHA-256 `366e44460b900baf98612ab31bc47de13b723017d61369528fee1dcd35efa05d` / `1fb9a54a90ef440ca1fda11f10ba57d738380c82170d7196fa7a35ffcb9cc1a9`；评测单测日志 `/tmp/nt-merge-unknown-main-python.log` / `/tmp/nt-merge-unknown-debug-python.log` SHA-256 `ff81eae61feca71af26a2dba50d78ef09962b57399b0f2e9f8dea2ee69ae5da6` / `e6de5bc1a80250ec48218466ed3f977fc8702096a840cc781f85a9cbb0d42db8`。这些是主机回归证据，不是 RK3588 运行程序身份。

### Handoff

- 请协调对话重新核对并接收两分支集成提交及源码/测试身份。合入源码不改变候选吊舱程序 SHA-256 `72eb81ff6c8485afd8a4a46fed407072c3bd0a108ac1aa7bf863c83b5165fd42`、模型清单 SHA-256 `1ff2ad62b3ac7090bc650ff66d677b19a6d5249b89da4c6007abd71caabf5508` 或其人工验收边界。已观察到最后一次吊舱点击后宿主无新算法回调却持续发送旧伺服指令，该问题尚未修复；源码合并不表示板端或吊舱通过，也不自动更新共享契约。

## 前置条件

开发板验证在本任务之前完成。开发板具备完整原生编译环境；交互式 Debug 版本用于板端开发、调试和测试。只有开发板任务形成明确 handoff 后，交叉编译任务才消费该结果。

“最新结果”不以文件时间戳判断，而是由协调对话锁定的以下身份共同确定：

- 已通过相应开发板门槛的源代码 commit；
- 对应模型、manifest 和 labels 路径及 SHA-256；
- 必需配置和接口版本；
- 开发板验证记录路径及裁决。

## 本任务只需确认

1. 能取得上述精确 commit 和工件，而不是旧工作树、旧板端目录或未提交副本。
2. 交叉编译命令针对这份最新结果执行并返回成功。
3. 记录生产产物路径；如流程方便，同时记录产物 SHA-256，便于人工部署时核对。

## 不属于本任务

- 不负责算法、模型或交互式 Debug 功能开发。
- 不负责开发板原生编译、调试或板端验收。
- 不要求重新建立完整工具链/sysroot provenance，只使用现有交叉编译环境完成编译确认。
- 不负责把产物部署到真实吊舱。
- 不负责真实吊舱测试，也不得声明吊舱测试通过。

## 2026-10-22 首次同步与重新核对

### 实际检查结果

- 当前基线已包含协调规则提交 `29b083e4e6ced2fd46eb7f9ecf821287b4cc401a`；同步前主工作树位于 `main`、HEAD 正好等于该提交且工作树干净，因此没有执行 merge、rebase、reset 或文件覆盖。
- 本任务按仓库规则在独立分支和工作树中重新核对；开始核对时该工作树 HEAD 同样为 `29b083e4e6ced2fd46eb7f9ecf821287b4cc401a`，无未提交修改。
- 已依次读取根目录 `AGENTS.md`、`docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 和本文件；同时按上游依赖读取 `docs/progress/board-validation.md`。
- `integration-contract.yaml` 的 SHA-256 为 `b9698f121c36f8db6eb57b715ccb8ffe12b8a26d3952c6702f905b4dae9f49ac`。其中 `development_board_validation.latest_handoff.available=false`，`source_commit`、`model_artifacts`、`configuration`、`evidence` 和 `verdict` 全部为 `null`。
- `board-validation.md` 的 SHA-256 为 `94546ad2efd0038e30bb66ec83abd15fb60ddbffc373dfaf6b5fd87ee308dfb4`；其当前裁决为 `functional_pass_promotion_held`，明确记录 detector-confirmed reacquisition、内存平台化及可见光/红外标定等门槛尚未通过。
- 因协调者尚未发布可消费的板端 handoff，本任务目前没有被授权消费的源 commit、模型/manifest/labels 哈希、配置或板端裁决，故不能把任何旧工作树、旧 WSL 源码或历史 `viewlink_app` 产物当作本轮输入。
- 本轮没有执行交叉编译。此处的阻塞发生在输入身份确认之前，不是编译器或代码构建失败。

### 实际执行的核对命令

```bash
git status --short --branch
git branch --show-current
git rev-parse HEAD
git branch --all --contains 29b083e4e6ced2fd46eb7f9ecf821287b4cc401a
git show --no-patch --format='%H%n%P%n%D%n%s' 29b083e4e6ced2fd46eb7f9ecf821287b4cc401a
sha256sum docs/progress/integration-contract.yaml \
  docs/progress/board-validation.md \
  docs/progress/cross-compile.md
```

观察结果：主工作树同步前为干净的 `main@29b083e4e6ced2fd46eb7f9ecf821287b4cc401a`；任务工作树创建后为干净的 `codex/cross-compile-progress-sync@29b083e4e6ced2fd46eb7f9ecf821287b4cc401a`；协调契约没有可消费 handoff。

## 当前阻塞与证据边界

- **阻塞项：** 等待开发板验证任务形成达到协调者要求的结果，并由协调对话把精确身份写入 `development_board_validation.latest_handoff`。
- **证据边界：** 当前只能证明生产交叉编译任务已经同步协调基线、读取当前契约并识别到输入未就绪；不能证明已经取得最新板端结果，不能证明本轮交叉编译成功，也不能证明部署或真实吊舱验收。
- **不采用的历史证据：** 早期 A6 构建成功、旧二进制路径或旧对话中的哈希不属于当前协调者锁定的 handoff，除非协调对话以后明确把完全相同的身份发布为最新 handoff。

## 2026-10-30 用户授权的候选生产交叉编译

### 输入身份与裁决

- 时间：`2026-10-30T17:55:23+08:00`。
- 分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`。
- 精确仓库核心源基线：`main@b827c0a6d8916e9c0832c748e30722f6f2fe5563`；开始时工作树干净。WSL 的生产 C ABI adapter 和 `ai_alg/CMakeLists.txt` 不在该仓库 commit 中，是本轮基于备份版本完成的生产集成文件，其最终哈希在下文单独锁定。
- 用户明确授权在公共契约尚未发布 handoff 的情况下，对当前 `main` 和保留的 canonical COCO detector 执行一次候选生产交叉编译。该授权只允许验证生产编译链，不改变仓库规定的开发板/真实吊舱验收边界。
- 当前 `docs/progress/integration-contract.yaml` SHA-256 为 `3d52ec1e0741620e38bb48810bbd1b8f1fb7d89df0c7989d208afecee87504a6`，其中 `development_board_validation.latest_handoff.available=false`；`docs/progress/board-validation.md` SHA-256 为 `840756c8f8230ff5c170f14ed1a5428e5d239b403155f7050db30fe84267dcc1`。因此本节结果是候选编译，不是协调者批准的板端 handoff 消费结果。

canonical COCO detector 的部署身份如下；RKNN 哈希来自跟踪仓库中的 manifest 声明，本轮交叉编译环境没有复制或执行模型，不能把声明哈希提升为本轮模型加载证据：

| 工件 | 生产路径/来源 | SHA-256 |
| --- | --- | --- |
| COCO RKNN | `/app/model/yolov8n-rk3566-fp16.rknn`；由 manifest 声明 | `4d53a9b1e12996556294be8e099fe2dc0815d5c9cfdc327edfe350832baf8cf6` |
| detector manifest | `/app/model/detector-manifest.json`；仓库 `rk3566/nanotrack_v3/models/detector-manifest.json` | `8adcb1026803d688a7b85c55977d533eac6c15070ac4260bedb09d1da49d6061` |
| COCO80 labels | `/app/model/coco80.txt`；仓库 `rk3566/nanotrack_v3/models/coco80.txt` | `bd17f1ee35d5f3c862a4894605855abbb9dda4b0621fdb0ac4c2c8c7bb7e730a` |
| production controller config | `/app/model/visible-default.conf`；仓库 `rk3566/nanotrack_v3/config/visible-default.conf` | `b9a128b78063056173626af1c7c7d2c580a59b295c45a4afc0ef8e2e04bff95b` |

### 同步、备份与生产边界

- WSL 工程：`/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker`。
- 修改前将 `ai_alg` 完整复制为 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg.backup-20261030-before-main-b827`；原目录和备份各有 1273 个文件，`diff -qr` 无输出。备份中的 `source/native-lib_impl.cpp` SHA-256 为 `8f814a3bc282b3783e7d290f40abee7503cb3465d8a095fd2b8f8b665d1aec04`，`CMakeLists.txt` SHA-256 为 `75cfd954fdda7e2b1a87f2254ef7f568cdbf7a6a61b3bd1296f4d6a5811d682c`。
- 通过 SSH 复用连接和 `scp` 只同步生产白名单：16 个头文件、13 个核心源文件、`visible-default.conf`、生产 C ABI adapter 和 `ai_alg/CMakeLists.txt`，合计 32 个文件。本地基线与 WSL 落盘文件逐文件 SHA-256 对比无差异。
- 最终 WSL `ai_alg/source/native-lib_impl.cpp` SHA-256 为 `08735f05ea5e631ca459fce7cc164428d69ac77caf2a349f3b66ae2d76c5391b`；最终 `ai_alg/CMakeLists.txt` SHA-256 为 `2dc1029fc7b92d75fc028bb8531552f05d76eeffa505d6bfb0a3adc6105d8dae`。
- 纳入的 Debug 分支生产改进包括位置门控、门控后候选上限、`OCCLUSION_HOLD`、单帧异常终止保护和目标类别初始化；adapter 使用 `YoloRknnEngine::labels().size()` 配置自动类别建立。
- 未同步 `main.cpp`、CLI/运行时参数解析、HighGUI、键鼠交互、逐帧播放、调试覆盖层、调试遥测、视频/CSV/metadata 输出和 tracking log。生产源目录扫描以及最终归档成员/符号扫描均未发现这些对象或引用。
- C ABI、RGB888 `1920x1080`、stride `5760`、`STATE_INIT_TRACK` 当帧输出、正常/不确定/丢失均返回 `true`、丢失期输出预测框等既有 adapter 语义保持不变；本轮没有在开发板上执行这些运行时行为。

### 实际命令与观察结果

主机侧先对精确源基线执行 RKNN-independent 回归：

```bash
cmake -S rk3566/nanotrack_v3 -B /tmp/nanotrack-main-b827-host \
  -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF
cmake --build /tmp/nanotrack-main-b827-host -j4
ctest --test-dir /tmp/nanotrack-main-b827-host --output-on-failure
```

观察结果：`16/16` 通过。

WSL 中只执行 A6 生产构建：

```bash
cd /home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker
BUILD_JOBS=4 ./run.sh --platform A6
```

观察结果：退出码 `0`；CMake 重新配置；GNU AArch64 C++ `10.3.0`；`target_class.cpp.o` 和其余生产核心进入 `libAI.a`；`viewlink_app` 链接成功。

| 产物 | 大小/时间（Asia/Shanghai） | SHA-256 |
| --- | --- | --- |
| `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/build_A6/viewlink_app` | 32394856 bytes；`2026-10-30 17:53:28 +0800` | `768e65e635c3c78ff9d61f8963e8131ec5cb897c301fefcaffc31d17003da988` |
| `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/build_A6/ai_alg/libAI.a` | 513498 bytes；`2026-10-30 17:53:27 +0800` | `8050dd530d3ce03538b740386c8e5c8fd2ec525888ed19e0dab8a550ead7da20` |

`file` 将 `viewlink_app` 识别为 ARM aarch64 ELF。`libAI.a` 含 14 个预期对象并导出真实的 `tracker_detector_init`、`do_tracker_detector`、`sr_model_init`、`sr_infer_frame` C 符号；无 stub、CLI、main、HighGUI、交互或调试对象/符号。

### 风险、阻塞和证据边界

- 交叉环境链接的 `A6_libs/librknnrt.so` SHA-256 为 `135f497b820ae161d36f756c26b949419d271918e915e71663d424e5c1d799e7`，可见版本字符串为 RKNN runtime `1.5.2`；canonical COCO manifest 记录模型由 toolkit `2.3.2` 转换，而最新板端验证使用 RKNN API `2.3.2`。本轮只完成链接，没有模型加载/推理，故旧链接库与 2.3.2 模型/部署 runtime 的兼容性仍是明确风险。
- 开发板最新记录仍为 `functional_pass_promotion_held`，且公共契约 `latest_handoff.available=false`。本次候选构建不绕过该门槛，不把 `b827c0a` 宣称为协调者批准的生产 handoff。
- 没有把产物部署到开发板或真实吊舱，没有执行板端模型加载、推理、跟踪、长期恢复、内存平台或场景验收；不能声明开发板或吊舱验收通过。
- 下一步由协调对话决定是否更新公共契约并锁定可消费 handoff；若以后批准的源 commit、模型、配置或 runtime 身份不同，必须重新交叉编译。人工可使用上述路径和 SHA-256 取得候选产物进行后续受控部署。

## 2026-10-30 实际测试板候选目录暂存

- 时间：`2026-10-30T18:19:53+08:00`。
- 经 Windows/WSL 连接 `root@192.168.2.119`，板端身份为 `rk3566_rk3568`、AArch64、Buildroot 2021.11、Linux 5.10.198；只执行文件检查和候选目录暂存，没有启动程序或执行板端测试。
- 新建隔离目录 `/app/nanotrack_b827_candidate`，没有覆盖 `/app/bin/viewlink_app`、`/app/viewlink_appnt3` 或 `/app/model`。原程序在操作后 SHA-256 仍分别为 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357` 和 `55d5d709ac08ac7dd119e7c6fe01b96263afd1eeb0f7d36318d2152f330c3598`。
- 已暂存并在板端复核：
  - `/app/nanotrack_b827_candidate/bin/viewlink_app`：`768e65e635c3c78ff9d61f8963e8131ec5cb897c301fefcaffc31d17003da988`；
  - `model/coco80.txt`：`bd17f1ee35d5f3c862a4894605855abbb9dda4b0621fdb0ac4c2c8c7bb7e730a`；
  - `model/detector-manifest.json`：`8adcb1026803d688a7b85c55977d533eac6c15070ac4260bedb09d1da49d6061`；
  - `model/visible-default.conf`：`b9a128b78063056173626af1c7c7d2c580a59b295c45a4afc0ef8e2e04bff95b`。
- 板卡、WSL、Windows 用户目录和当前仓库均未找到四个必需 RKNN 文件，旧的反向隧道 `127.0.0.1:10022` 也未在线。当前明确缺少：
  - `template_backbone.rknn`，期望 SHA-256 `38b60334e8e0f0999bfb7ff9e943090546461f9307682653685237e24b2a7709`；
  - `search_backbone.rknn`，期望 SHA-256 `92125f1ef6254dade5786bb999faa5b9d9412ceb2b7987f6dbba82f959b7ef6a`；
  - `head.rknn`，期望 SHA-256 `2065bfca503cca9197e67de1a754efad930dfed4d2fc73881c77d9e850dcb600`；
  - `yolov8n-rk3566-fp16.rknn`，manifest 声明 SHA-256 `4d53a9b1e12996556294be8e099fe2dc0815d5c9cfdc327edfe350832baf8cf6`。
- 当前候选 binary 仍使用编译期绝对路径 `/app/model`，不会自动读取新目录下的 `model/`。在四个 RKNN 工件取得前不启动；取得后还需要在“重新编译为 `/app/nanotrack_b827_candidate/model`”和“将模型安装到既有 `/app/model`”之间确认部署方式。前者保持候选目录隔离且不影响现有模型，建议优先采用。

## 2026-10-30 生产部署配置解析器（Task 1，仅主机验证）

- 时间：`2026-10-30T18:39:38+08:00`。
- 分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；输入基线 `28ac6307f698ae1abd0efac8f62de5e3cf5753b4`，开始时工作树干净。本节结果提交可用 `git log -1 --format=%H -- rk3566/nanotrack_v3/src/production_deployment_config.cpp` 查询。
- 输入需求：`.superpowers/sdd/2026-10-30-rk3566-production-deployment-config/task-1-brief.md`。新增 `rk3566/nanotrack_v3/include/production_deployment_config.hpp`、`src/production_deployment_config.cpp` 和 `tests/test_production_deployment_config.cpp`，修改同目录 `CMakeLists.txt`。
- 新接口要求恰好五个路径键，允许空行、`#` 注释和首尾空白，拒绝未知/重复/缺失/空值及非 `key=value` 行；加载时同时检查 tracker 三个 RKNN 文件和 controller/detector/manifest/labels 均为普通文件。相对路径按进程当前目录解释，无隐式默认路径。
- 先写测试并实际执行 RED：下述 configure/build/focused 命令退出 `2`，原因是 `production_deployment_config.hpp` 尚不存在。实现后重复同一命令，退出 `0`、focused `1/1`；完整 CTest `17/17`、零失败。测试程序含 12 个行为用例，必需缺失键、空值、重复键和各缺失工件逐项覆盖；使用隔离临时目录及占位文件，不使用真实模型。

```bash
cmake -S rk3566/nanotrack_v3 -B /tmp/nanotrack-deployment-config -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF && cmake --build /tmp/nanotrack-deployment-config -j4 && ctest --test-dir /tmp/nanotrack-deployment-config -R production_deployment_config --output-on-failure
ctest --test-dir /tmp/nanotrack-deployment-config --output-on-failure
git diff --check
```

- 主机测试输出 `/tmp/nanotrack-deployment-config/test_production_deployment_config` SHA-256：`6ea2a77c6021c29f8f2e75ce7853fb598f46fa3e63b704129732fff063227fce`；主机库 `/tmp/nanotrack-deployment-config/libnanotrack_production_deployment_config.a` SHA-256：`d85c18660bf862f22ae2d2b58eeb0b0e7ad45a353bc06f79518ca97139cf4a40`。生成物留在 Git 外。
- 边界：本任务只验证配置语法和文件存在/类型，不验证模型内容、哈希或 runtime 兼容性；未交叉编译、未连接板卡、未启动模型或吊舱。公共契约 `latest_handoff.available=false` 和现有候选编译裁决保持不变。
- Handoff：后续生产 adapter 应消费本提交的严格解析/验证接口；下一步按计划实现配置选择与 WSL adapter 集成。协调对话无需因本次主机测试调整板端批准状态。

## 2026-10-30 配置化 A6 候选构建暂存（Task 2，连接中断）

- 时间：`2026-10-30T18:57:18+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；输入 HEAD 为 Task 1 commit `ebbfec37fba05283240a598cbc15b79a08be4aac`。
- 先对 WSL 当前 adapter 和 CMake 做只读快照，确认原 SHA-256 分别为 `08735f05ea5e631ca459fce7cc164428d69ac77caf2a349f3b66ae2d76c5391b` 和 `2dc1029fc7b92d75fc028bb8531552f05d76eeffa505d6bfb0a3adc6105d8dae`。修改前建立可恢复备份 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg.backup-20261030-before-deployment-config`，备份文件哈希与上述原文件一致。
- 本地静态接入检查对原快照得到预期 RED：`5/16` 通过、11 项失败，失败项正是旧五个硬编码路径、未调用严格 parser、五路径未接入及 CMake 未包含 parser source。补丁后得到 GREEN：`18/18` 通过；adapter 除 parser include、唯一固定 `kDeploymentConfig=/app/nanotrack_b827_candidate/config/production-deployment.conf`、五路径接入外保持原字节行为，CMake 只新增 `production_deployment_config.cpp`。
- 经 WSL 临时目录逐项 `sha256sum -c` 成功后，已经落盘并再次核对以下文件：
  - `ai_alg/source/native-lib_impl.cpp`：`687293fc0ebef2630d878a5e68f30a4a2d7663aeb7495081bc90bc934cfb4ca0`；
  - `ai_alg/CMakeLists.txt`：`0d763471acf50160e3fdc3c176c2e22a9141870bb473923f29adc213731c693b`；
  - `ai_alg/nanotrack/include/production_deployment_config.hpp`：`f6c3035decc01e0b0428d07d300dbb3f3b7edc00f9a4fdbac570a106726d51e6`；
  - `ai_alg/nanotrack/source/production_deployment_config.cpp`：`1c644b15d392c5b0e2711352d3dd044ce66e1b2a5a35aa28849d5d76e6e02cd9`；
  - `deployment_b827/config/production-deployment.conf`：`220b77f494b7c577f9dc2e0306f3fe1ce2ad1a0c684ed93b9bbd61f9b458e82c`。
- 随后向 WSL 临时目录传输三个 NanoTrack RKNN、VisDrone9 RKNN/manifest/labels 和 controller config 时，`100.104.145.88:2222` 连接中断。断线后 `tailscale ping -c 3 100.104.145.88` 无响应，SSH 和 TCP 2222 均超时；本机 `tailscale0` 路由仍存在。由于无法重新进入 WSL，临时工件目录的大小和 SHA、最终 `deployment_b827` 工件身份均**未确认**，不得把传输动作视为成功。
- 本节没有执行 `BUILD_JOBS=4 ./run.sh --platform A6`，没有产生新的 `viewlink_app`/`libAI.a` 身份，也没有连接开发板或启动候选程序。Task 2 当前状态为 `blocked_on_wsl_reachability_after_adapter_staging`；恢复连接后的第一步必须先核对上述五个已安装文件和临时工件目录，再补传/校验七个工件，然后才允许运行 A6 构建。
- RKNN 风险保持不变：交叉环境历史 runtime 为 `1.5.2`，临时 VisDrone9 工件及板端历史环境为 `2.3.2`；即使后续编译成功，也不能据此声明模型加载、推理、开发板或吊舱验收。

## 2026-10-31 配置化 A6 候选构建完成（Task 2）

- 时间：`2026-10-31T15:46:59+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；输入 HEAD 为 `e976d8083f5d53f5bb7e4ac5fa7c2cea0f24917c`，包含 Task 1 parser commit `ebbfec37fba05283240a598cbc15b79a08be4aac` 和中断暂存记录。
- WSL 恢复后首先重新核对前节五个已安装文件，SHA-256 未变化。断线留下的 RKNN 半文件没有被采用；改用 `rsync --partial --append-verify` 续传，然后在临时目录和最终 `deployment_b827` 目录分别核对工件身份。

| 部署工件 | WSL 候选路径 | SHA-256 |
| --- | --- | --- |
| NanoTrack template | `deployment_b827/model/template_backbone.rknn` | `38b60334e8e0f0999bfb7ff9e943090546461f9307682653685237e24b2a7709` |
| NanoTrack search | `deployment_b827/model/search_backbone.rknn` | `92125f1ef6254dade5786bb999faa5b9d9412ceb2b7987f6dbba82f959b7ef6a` |
| NanoTrack head | `deployment_b827/model/head.rknn` | `2065bfca503cca9197e67de1a754efad930dfed4d2fc73881c77d9e850dcb600` |
| temporary VisDrone9 RKNN | `deployment_b827/model/yolov8n-visdrone9-rk3566-fp16.rknn` | `3698bc9bea1f43a4bac2826a09e03be0439fddfbc5c5604d8ed0f92b36881df0` |
| VisDrone9 manifest | `deployment_b827/config/detector-manifest.json` | `05e6d8c7c210b7f9d85b8fb712aa00b014f310e46e85f171ce1158afc90ba63e` |
| VisDrone9 labels | `deployment_b827/config/visdrone9.txt` | `41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992` |
| controller config | `deployment_b827/config/visible-default.conf` | `b9a128b78063056173626af1c7c7d2c580a59b295c45a4afc0ef8e2e04bff95b` |
| deployment config | `deployment_b827/config/production-deployment.conf` | `220b77f494b7c577f9dc2e0306f3fe1ce2ad1a0c684ed93b9bbd61f9b458e82c` |

- `production-deployment.conf` 只指向 `/app/nanotrack_b827_candidate` 下的上述 tracker/controller/detector/manifest/labels 路径。adapter 只固定该配置文件自身的位置；未知/重复/缺失/空键、缺文件或模型初始化异常均沿现有 `catch` 使 `tracker_detector_init()` 返回 `false`，没有 fallback。
- 实际执行：

```bash
cd /home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker
BUILD_JOBS=4 ./run.sh --platform A6
```

- 观察结果：退出码 `0`；CMake 重新配置；GNU AArch64 C++ 工具链完成 `production_deployment_config.cpp.o`、`target_class.cpp.o` 及其余生产对象编译，`libAI.a` 和 `viewlink_app` 链接成功。完整日志位于 WSL `deployment_b827/build-A6-configurable.log`，SHA-256 `e9d0e480dd82ced5d0f4121401ee7150a3c7fb362e878300358a7cebdd8262e5`。

| 产物 | 大小/时间（Asia/Shanghai） | SHA-256 |
| --- | --- | --- |
| `build_A6/viewlink_app` | 32404424 bytes；`2026-10-31 15:46:31 +0800` | `80554ffe9bde5c0ea0a729c56902d657d548214018eee84a445f3203c22f4692` |
| `build_A6/ai_alg/libAI.a` | 551452 bytes；`2026-10-31 15:46:30 +0800` | `4eb1fd42f5063b327cb72545a2747319305061852b143b184930a4aebf0af76f` |

- `file` 将新程序识别为 ARM aarch64 ELF。`libAI.a` 含 `production_deployment_config.cpp.o`、`target_class.cpp.o` 和真实 `tracker_detector_init`、`do_tracker_detector`、`sr_model_init`、`sr_infer_frame` C 符号；归档成员没有 `main/debug/highgui/telemetry/tracking_log/video/csv` 对象，字符串扫描确认唯一部署配置绑定为 `/app/nanotrack_b827_candidate/config/production-deployment.conf`。
- 新二进制已复制到 WSL `deployment_b827/bin/viewlink_app` 并复核为同一 SHA。被替换的旧候选二进制保存在 `deployment_b827.backup-20261031-old-binary/viewlink_app`，SHA-256 `768e65e635c3c78ff9d61f8963e8131ec5cb897c301fefcaffc31d17003da988`。没有修改 WSL 工程外的现有板端程序或 `/app/model`。
- 证据边界：Task 2 只证明锁定工件已取得并且配置化生产代码在现有 A6 环境成功交叉编译。VisDrone9 仅是临时功能候选，不是 COCO80 或最终 detector 验收；本节未执行板端模型加载、推理、跟踪/长期恢复、内存平台或真实吊舱测试。交叉链接 runtime `1.5.2` 与模型/历史板端环境 `2.3.2` 的兼容风险仍需板端启动暴露，编译成功不消除该风险。
- 下一步：按 Task 3 对板端执行只读 preflight，在不覆盖 `/app/bin/viewlink_app`、`/app/viewlink_appnt3`、`/app/model` 的前提下，以临时目录复制精确白名单，并做有界前台启动；这仍不是开发板验收或吊舱验收。

## 2026-10-31 板端隔离暂存 preflight（Task 3，因现有进程停止）

- 时间：`2026-10-31T15:57:25+08:00`；输入 HEAD `e3dae4ad090937c3a40f419046dce9c1678f879d`。通过 WSL 连接测试板 `root@192.168.2.119`，只执行只读 preflight；没有复制、改名、删除、停止或启动任何板端程序。
- 板端身份仍为 `rk3566_rk3568`、AArch64、Buildroot 2021.11、Linux 5.10.198；NPU driver 报告 `v0.9.3`。板端系统时钟错误地显示为 `2017-08-04`，因此后续证据时间必须同时使用根代理时间和板端原始时间，不能依赖板端 mtime 排序。
- `/app` 所在根文件系统可用约 26,980,744 KiB，`/tmp` 可用约 1,902,712 KiB，空间和 inode 足够。`sha256sum/wc/od/awk/tr/find/sort/cmp/readlink/tar/mv/mkdir/chmod/sleep/kill/timeout` 可见；`file/readelf/ldd` 未在 `command -v` 输出中出现，不能把缺少这些工具误写成依赖正常。
- 受保护程序仍未变化：`/app/bin/viewlink_app` SHA-256 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`；`/app/viewlink_appnt3` SHA-256 `55d5d709ac08ac7dd119e7c6fe01b96263afd1eeb0f7d36318d2152f330c3598`。现有旧候选目录仍只有早期 binary 和 COCO/config 文件，本轮未修改。
- 安全阻塞：`ps` 和 `pidof viewlink_app` 均确认 `/app/bin/viewlink_app` 正在运行，PID `784`，同时存在 `app_watchdog.sh` PID `785`。按“不得启动第二实例、不得终止既有程序、必须确认 watchdog 不会自动拉起”的约束，Task 3 在复制前停止；没有为了继续 smoke 而 kill 生产进程或修改 watchdog。
- 下一步需要人工先停止现有 `viewlink_app` 及其自动拉起机制，或者明确授权根代理对这两个确切进程/机制执行受控停用。恢复后必须从完整只读 preflight 重新开始，不能沿用 PID 或进程空闲结论；随后才可复制九文件白名单、保留旧候选并执行有界前台 smoke。
- 证据边界：当前只证明测试板可达、身份/空间/保护文件已核对，并识别出并发冲突。没有形成新候选暂存、模型加载、启动、跟踪、重检测、开发板验收或吊舱验收证据。

## 2026-10-31 板端隔离候选发布与跟踪指令 smoke（Task 3）

- 时间：`2026-10-31T16:24:12+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；输入 HEAD `7a865280b261cacd253e0665c43e326fadd9656c`。用户人工停止原 `viewlink_app` 和 `app_watchdog.sh` 后重新执行完整 preflight，确认二者均不在运行；未由本任务终止或修改生产进程、自启动或 watchdog。
- 板端证据目录为 `/tmp/codex_nanotrack_20261031T161155`。板端系统时钟仍错误地显示为 `2017-08-04`；本节时间采用根代理的 Asia/Shanghai 时间，板端文件 mtime 仅作为原始信息保留。
- 从 WSL `deployment_b827` 只复制 Task 2 锁定的九文件白名单到 `/app/nanotrack_b827_candidate.staging-20261031T161155-codex`。白名单 SHA-256 为 `77fd1d3a56ebb67b575aa352afea0e4a9dfa267903db4645fa501b7c952f27e1`，只读核验脚本 SHA-256 为 `aa1ff2bb7aba956a766ebf3694f05b6248037e93c5ff3f68f1802f67f9fbe95c`。staging 的九项 size/SHA、AArch64 ELF header、五个配置路径和“无额外文件/目录”检查全部通过。
- 旧候选目录未删除，保留为 `/app/nanotrack_b827_candidate.backup-20261031T161155-codex`；已验证 staging 以同文件系统 rename 发布为 `/app/nanotrack_b827_candidate`。发布后再次执行 `sh /tmp/codex_nanotrack_20261031T161155/verify-candidate.sh /app/nanotrack_b827_candidate`，九文件哈希全部匹配 Task 2，程序仍为 `80554ffe9bde5c0ea0a729c56902d657d548214018eee84a445f3203c22f4692`。
- 动态库只对本次进程设置 `LD_LIBRARY_PATH=/app/lib`，没有修改系统环境、启动脚本或 `/app/lib`。实际 loader 检查显示应用依赖可解析；`librknnrt.so` 实际来自 `/lib/librknnrt.so`，SHA-256 `62f849a06a522a190b96d14da4339910bdd228048ad9b3adfeb12f959cba8b8d`，RKNN API `1.6.0 (9a7b5d24c@2023-12-13T17:31:11)`，NPU driver `0.9.3`。这消除了“本板 runtime 不能加载本候选四个模型”的启动风险，但不改变模型质量或场景验收边界。

实际有界启动形式为：

```sh
cd /app
timeout -s TERM -k 2 <seconds> env LD_LIBRARY_PATH=/app/lib \
  /app/nanotrack_b827_candidate/bin/viewlink_app
```

- 10 秒启动 smoke 中，三个 NanoTrack RKNN 和 VisDrone9 RKNN/manifest/labels 均报告上述 API/driver 身份并完成初始化；stdout/stderr SHA-256 分别为 `b8e54b36c1ea9442411d3d7aee7d3eccfa50d33689c2f3995a35807b1ab4d539`、`9bf009dee6ac9012c4a7fe37a701184f8a00a79be5d67c9ffa2afb933420d9cf`。进程不响应 TERM，随后由本次 `timeout -k 2` 的 KILL 边界结束，观察到状态 `137`，退出后无残留。
- 首个 90 秒窗口没有在日志中观察到跟踪初始化事件，不能证明当时指令已到达。用户随后明确要求再次启动并在第二个 120 秒窗口内确认“已下发”。该窗口 stdout `/tmp/codex_nanotrack_20261031T161155/stdout.trackcmd2.log` 为 725091 bytes、SHA-256 `d19ebd92e8780c60e0777ea68429838ddab88f368faadcedf80ab6778a6ae0ab`；stderr 为 5638 bytes、SHA-256 `702176188399a36d939495a8b6961ba8470d23afd746cbacbcc60cd04cceb60a`。
- 第二个窗口再次成功初始化四个模型，并实际记录 `TRACK_INIT: ... init_box=(940,519,64,64)`；紧随其后的首帧记录为 `DO_TRACK first frame: rect[0]=(942,506,58,64), ... use init_box=(940,519,64,64)`。日志没有 `track init failed`，说明本候选在正确进程库路径下收到了该次上位机指令，完成任务初始化，并由 `do_tracker_detector()` 返回了有效首帧框。
- 后续两次 `DO_TRACK reinit` 分别使用 `(1137,479,64,64)` 和 `(729,558,64,64)`；二者之前均出现 `do_track: new click during inference, drop result`。因此只把它们记录为后续新点击/框选触发的重初始化，不把它们宣称为 YOLO 自动重检测或长期恢复证据。
- 120 秒窗口同样在 TERM 后由 KILL 边界结束，控制终端明确记录 `Killed`，退出后无 `viewlink_app` 或 `app_watchdog` 残留。本窗口的 `exit.trackcmd2.txt` 内容为 `0`，经复核是多层 SSH 引号导致的错误状态捕获，不能作为程序退出码；本节仅采用控制终端的 KILL 观察和退出后进程检查，不把该文件提升为有效退出证据。
- stderr 中仍有缺失 `/mnt/sdcard/user_custom.xml`、thermal sysfs、`XDG_RUNTIME_DIR` 和串口设备的板级应用告警；它们没有阻止本次模型初始化和跟踪首帧返回，但本任务未修复或验证这些非算法外设路径。stdout 中大量 `rk-debug_err layinfo->numLayer=..., mInitSucee=0` 也被原样保留，未据此声明显示/叠加链正常。
- 退出后重新生成受保护文件和 `/app/model` 的 tree/SHA/symlink 快照；四份 `cmp` 均返回 `0`。受保护程序仍为 `/app/bin/viewlink_app` SHA-256 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357` 和 `/app/viewlink_appnt3` SHA-256 `55d5d709ac08ac7dd119e7c6fe01b96263afd1eeb0f7d36318d2152f330c3598`；`/app/model` 未改变，也没有新增 symlink。
- 证据边界：本节是隔离候选的模型加载和一条人工下发跟踪指令 smoke，证明当前二进制/配置/四模型能够在这块板上启动并返回首帧框；它不是开发板验证任务的完整复测，不证明检测器自动重检测、长期恢复效果、内存平台、场景指标或真实吊舱验收。公共契约仍为 `latest_handoff.available=false`，VisDrone9 仍只是临时功能候选；真实吊舱部署和测试仍须人工完成。
- Handoff：请协调对话采纳“配置化 A6 交叉编译成功 + 隔离板端模型加载/单次跟踪初始化 smoke 成功”的精确候选证据，但不要据此把公共契约改成批准的开发板 handoff，也不要宣称吊舱验收。若协调者锁定的最终 source/model/config 身份变化，必须重新交叉编译。

## 完成条件

- `development_board_validation.latest_handoff.available=true`；
- 本地取得的 commit 和工件哈希与 handoff 完全一致；
- 对该结果执行交叉编译并观察到成功退出；
- 将命令、结果和生产产物路径写入本文件。

## 2026-10-31 零伺服偏移诊断版交叉编译与隔离上传

- 时间：`2026-10-31T23:50:00+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；开始时 HEAD 为 `98a196fa7d4dca5480a081fe39775bda01101d7c`。
- 用户确认的诊断边界是：上位机继续读取真实 `rect_show`；宿主伺服控制使用的 `track_box_result.rect[0]` 在初始化帧及所有后续跟踪帧始终以 1920x1080 图像中心为中心，使其整数中心偏移严格为 `(0,0)`；`rect[1..4]`、NanoTrack 推理、尺寸保护、长期状态机、质量判定、检测器和模型配置不变。
- 保留上一轮已由人工观察确认“框高不再缩到 1”的尺寸保护：输出宽高限制为初始框对应维度的 `0.75..1.33`，且裁剪到图像边缘。该保护的主机单测与本轮完整回归一并执行。
- 新增适配层诊断日志：每帧记录 `mode/quality/accepted/control_valid`、真实/控制/最终/预测框、三类中心偏移、选中观测的 raw score、penalized peak、PSR、APCE、peak margin、中心残差、面积和宽高比变化；另逐条记录 anchor/recent observation 的框及五项响应指标。

本轮先完成控制框纯函数红绿验证：缺少 `centered_control_box` 时测试按预期编译失败；实现后，奇数尺寸、偶数尺寸和 1x1 边缘小框均保持原宽高、输入框不被修改，并得到整数中心 `(960,540)`。适配层合同检查确认只在初始化和正常输出各调用一次居中函数，`rect_show` 与 `rect[1]` 均使用真实框且没有被控制框替换。

主机侧重新建立干净的 RKNN-independent 构建目录并执行：

```bash
cmake -S rk3566/nanotrack_v3 -B /tmp/nanotrack-zero-control-host \
  -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF
cmake --build /tmp/nanotrack-zero-control-host -j4
ctest --test-dir /tmp/nanotrack-zero-control-host --output-on-failure
```

观察结果：`17/17` 测试通过，零失败；`git diff --check` 通过。原计划引用的 `/tmp/nanotrack-scale-guard` 已被环境清理，因此使用上述全新目录重新配置，而不是复用旧测试结果。

同步到 WSL 的适配层源码和帮助头文件 SHA-256 分别为：

- `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg/source/native-lib_impl.cpp`：`2b56081633ad6a1084a875bb7444a70745f667cf20aea23a37bb7a8610a553fe`；
- `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg/include/control_output_safety.hpp`：`bee1882c3523e3e30ceb6b292b9ec3b2705d76db1dd0f2d15c639fb2f4e8cd30`。

实际交叉编译命令：

```bash
cd /home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker
BUILD_JOBS=4 ./run.sh --platform A6
```

观察结果：退出码 `0`，重新编译适配层及 NanoTrack 相关对象，成功链接 `libAI.a` 和 `viewlink_app`。新工件身份为：

| 工件 | 大小 | SHA-256 |
| --- | ---: | --- |
| `build_A6/viewlink_app` | 32,408,600 bytes | `e68509753b886e184a6b0be875129939ecfba2377d98452822311ff938415062` |
| `build_A6/ai_alg/libAI.a` | 554,748 bytes | `cb6440e45f1bb0b3528810a4155bb658badbdee942bbabd59a4ab30bd6083f0c` |

`file` 将程序识别为 ARM aarch64 ELF；字符串复核可见 `AI_TRACK_DIAG state=INIT/DO_TRACK`、`selected_pscore` 和 `AI_TRACK_OBS`。新程序与上一轮诊断程序 `3298c835d468e1876d9638ee88f9829dd753d97f76042b9cd7c602ff763bfb43` 不同。

板端只执行隔离上传，没有启动程序。新路径为：

```text
/app/nanotrack_b827_zero_control_diag_20261031/bin/viewlink_app
```

传输先落到同目录 `viewlink_app.staging`，板端 SHA-256 匹配后改为权限 `755` 并原子重命名。最终板端大小仍为 32,408,600 bytes、SHA-256 仍为 `e68509753b886e184a6b0be875129939ecfba2377d98452822311ff938415062`，暂存文件不存在，进程检查输出 `ZERO_CONTROL_DIAG_NOT_RUNNING`。

上传前后受保护程序保持不变：

- `/app/bin/viewlink_app`：`a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`；
- `/app/nanotrack_b827_candidate/bin/viewlink_app`：`80554ffe9bde5c0ea0a729c56902d657d548214018eee84a445f3203c22f4692`。

- 证据边界：本节证明控制/显示通道分离通过纯函数和适配层合同检查、主机 17/17 回归通过、A6 交叉编译成功且新工件已隔离上传。由于新程序尚未启动，本节不证明上位机实际显示、伺服静止、质量门判断、模型运行或真实吊舱验收；这些结论必须以后续人工下发指令的实际观察为准。
- 下一步：按用户指令启动该隔离程序时，进程环境需包含 `LD_LIBRARY_PATH=/app/lib:/usr/lib`，保留 stdout/stderr 日志，并由用户确认“真实框可见且伺服不动”；不得据此升级公共开发板 handoff 或吊舱验收状态。

## 2026-11-01 自适应遮挡滑行板端改动同步、A6 构建与诊断启动

- 时间：`2026-11-01T00:15:30+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`。开发板验证分支最新提交为 `codex/adaptive-occlusion-coast@617bef92986741c4702e01a2727cd5e3e5ed9367`；其中三次末端板上修正对应共享提交 `3890c50bc6aff067027d63f0140d798f783d472e`、`e3ec19615a0d931544fa9567f288be62a0935551`、`d589215f1c0319f2686d6364edfec86a67a0c63e`，开发板独立工作树均为 clean。该上游分支合入本诊断分支后的 merge commit 为 `433deff6d93611d38dcc884f3ef18ad55d12a1f6`。
- 合并仅在 `rk3566/nanotrack_v3/CMakeLists.txt` 出现一处源列表相邻冲突：保留本分支 `production_deployment_config` 测试，同时保留上游 `occlusion_evidence` 测试和源文件。合并前主机基线 CTest `17/17` 通过；合并后新建 `/tmp/codex_postmerge_host_build` 并重新配置、构建、执行 CTest，结果为 `18/18` 通过，零失败。
- WSL 工程 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker` 不是 Git checkout。同步前备份位于 `ai_alg/backup-before-adaptive-coast-433deff`，其中原 `CMakeLists.txt` SHA-256 为 `0d763471acf50160e3fdc3c176c2e22a9141870bb473923f29adc213731c693b`。只将合并提交的 `include/`、`src/`、`config/` 分别同步到 WSL `ai_alg/nanotrack/include/`、`source/`、`config/`，并在 WSL AI 源列表中增加 `occlusion_evidence.cpp`；保留既有零控制诊断 `native-lib_impl.cpp`。同步后的三组目录执行 checksum dry-run 无文件差异，WSL `ai_alg/CMakeLists.txt` SHA-256 为 `55aabecdd167459b4ebd03822e5af0d7e2f07e23083b89d4b2025bfc7e7f3279`。
- 实际交叉编译命令仍为 `BUILD_JOBS=4 ./run.sh --platform A6`，退出码 `0`；日志观察到新增 `occlusion_evidence.cpp.o` 编译，随后 `libAI.a` 和 `viewlink_app` 链接成功。新程序 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/build_A6/viewlink_app` 为 ARM aarch64 ELF，SHA-256 为 `313a5e767f84cf73a24133859564300a05a0d60abc7d52be4cc0ad613a37bb05`。
- 新诊断目录为 `/app/nanotrack_433deff_adaptive_zero_control_20261101`；板上程序 SHA-256 与 WSL 完全一致。新 `visible-default.conf` SHA-256 为 `2010c6cd16553595844a12f103f53412942289262d866b9fadba26b2821337ed`，包含自适应遮挡证据/确认参数；旧共享配置已保留为 `/app/nanotrack_b827_candidate/config/visible-default.conf.pre-433deff`，SHA-256 `b9a128b78063056173626af1c7c7d2c580a59b295c45a4afc0ef8e2e04bff95b`。
- 首次切换时旧 PID `30016` 短暂处于不可中断 `D` 状态并继续占用 `/dev/video0`，导致新实例持续出现 `VIDIOC_STREAMON`/格式设置失败。停止新实例后旧实例恢复为可终止状态；结束已核验的旧进程并确认视频设备释放，再以 `LD_LIBRARY_PATH=/app/lib:/usr/lib` 启动新版本。最终仅有新 PID `16804`，启动后六秒内摄像头相关错误计数为 `0`；日志位于新目录 `log/stdout.log` 和 `log/stderr.log`。
- 证据边界：本节证明已取得并合并最新自适应遮挡滑行源码、主机回归通过、A6 交叉编译成功、工件/配置哈希匹配并在测试板上无摄像头冲突地启动。尚未收到本次人工跟踪反馈，不能宣称 `quality/accepted`、框稳定、伺服静止、长期恢复或真实吊舱验收通过；公共契约仍是 `latest_handoff.available=false`，本结果是用户授权的诊断候选，不是协调者批准的生产 handoff。
- 下一步：由用户通过上位机执行多次约十秒的稳定目标跟踪后取消；保留日志并分析 `quality`、`accepted`、框尺寸和状态转换。任何人工结果只按实际观察记录，不提升为未达到的发布门。

### 现场绿屏恢复与六次稳定目标测试日志

- 首次无摄像头冲突启动后，用户明确反馈上位机为绿屏。对比上一版正常日志确认：采集、VPSS 和七路 MPP encoder 均已初始化，但新实例两次 `eglInitialize()` 返回 `EGL_NOT_INITIALIZED (0x3001)`，持续输出 `mInitSucee=0`；上一版同阶段则成功识别 `OpenGL ES 3.2`、ARM、`Mali-G52`。绿屏日志保留为新目录 `log/stdout.green-no-xdg.log` 和 `log/stderr.green-no-xdg.log`。
- 单变量重启仅增加 `XDG_RUNTIME_DIR=/var/run`，同时保留 `LD_LIBRARY_PATH=/app/lib:/usr/lib`。新 PID `19190` 的两套图形实例均成功识别 `Mali-G52`，`eglInitialize failed`、`mInitSucee=0` 和摄像头启动错误计数均为 `0`；用户随后明确反馈画面已恢复。该结果只证明启动环境修正，不是算法或吊舱验收。
- 画面恢复后的日志基线为 stdout `400` 行、stderr `63` 行，二者均无 `TRACK_INIT` 或 `AI_TRACK_DIAG`。用户完成测试后，从该基线之后观察到六次初始化，初始框依次为 `(837,472,64,64)`、`(889,315,64,64)`、`(1576,731,64,64)`、`(522,510,64,64)`、`(1507,464,64,64)`、`(305,183,64,64)`。
- 六次 `DO_TRACK` 帧数依次为 `119/106/86/99/57/109`。前五次 `RELIABLE=0`、`accepted=0`；第六次只有第 `474` 帧为 `RELIABLE + accepted=true + control_valid=true`，下一帧即因 PSR `5.528008 < reliable_psr 6.0` 降为 `WEAK + accepted=false`，再下一帧 PSR `4.558636` 降为 `REJECTED`。六次的 `RELIABLE/WEAK/REJECTED` 计数分别为 `0/3/116`、`0/3/103`、`0/0/86`、`0/0/99`、`0/8/49`、`1/1/107`。
- 前五次首帧拒绝分别由峰值间隔低于 weak 门（`0.019654`、`0.024922`）、PSR 低于 weak 门（`4.532691`、`4.893508`）以及峰值间隔低于 weak 门（`0.019521`）直接解释；对应 raw score 仍为 `0.999413/0.889625/0.957912/0.896523/0.999833`。这证明 `accepted` 与当前“仅可靠观测可接受”的代码规则一致，但当前 PSR/peak-margin 门或其度量对这些稳定目标不适用，不能把现象归因于 raw score 低。
- 六次状态机均在没有稳定可靠历史的情况下按 `UNCERTAIN -> LOCAL_RECOVERY -> ASSISTED_RECOVERY -> LOST` 推进，`OCCLUSION_HOLD=0`。因此本次同步的自适应遮挡滑行没有机会工作；它不能修复发生在其前面的质量门拒绝。所有逐帧 `control_err=(0,0)`，但这不推翻宿主在初始化/首帧覆盖算法控制框的既有反汇编证据，也不能单凭日志声明伺服静止。
- 前五次最终框保持 `64x64`；第六次最终框范围为宽 `68..80`、高 `40..58`。这再次表明 raw NanoTrack 尺寸保护不覆盖长期状态机的 motion 预测框，`accepted=false` 后预测高度仍会低于初始框的 `0.75` 下限。本轮未修改阈值、PSR计算、accepted策略、motion estimator 或宿主控制代码。
- 证据边界：本节是用户人工触发、日志可复核的六次功能诊断；没有标注真值，不能形成精度、稳定率、重捕率或吊舱验收结论。下一步应由算法/板端验证任务先选择单变量方向：验证 PSR/peak-margin 计算，或用有标注稳定序列标定门限；交叉编译任务不应直接猜测阈值并继续叠加修复。

达到以上条件只能表述为“最新板端结果已成功交叉编译”，不能表述为“已部署”或“吊舱测试通过”。

## Next action

1. 将本次候选编译记录和任务 commit 交给协调对话，但保持 `latest_handoff.available=false`，直到开发板验证任务发布达到门槛的精确 handoff。
2. handoff 发布后核对 source commit、模型/manifest/labels、配置、runtime 身份、证据路径和裁决。
3. 若批准身份与本次候选输入完全一致，协调对话可决定如何采纳候选编译证据；任何一项不同都必须重新执行 A6 交叉编译，不能沿用本节哈希。
4. 真实吊舱部署和测试仍由人完成；没有明确人工反馈不得声明吊舱验收通过。

## Handoff

- 请协调对话采纳本次候选编译记录：`main@b827c0a6d8916e9c0832c748e30722f6f2fe5563` 已在现有 WSL 环境中生成 AArch64 `viewlink_app`，其路径和 SHA-256 见上文。
- 公共契约当前没有“用户授权的未批准 handoff 候选编译”字段。协调对话如更新公共状态，应明确区分候选编译成功与批准 handoff 编译成功；在 handoff 未发布前保持 `latest_result_access_confirmed=false`，不得仅据本节把 `development_board_validation.latest_handoff.available` 改为 `true`。
- 需要协调对话决定是否增加/记录 candidate compile 状态，并准确保留三方身份：交叉环境链接库可见 runtime `1.5.2`、本次实际测试板部署 runtime API `1.6.0` / driver `0.9.3`、临时 VisDrone9 模型 toolkit `2.3.2`。本候选四模型已在该测试板加载，但这不等于最终 runtime 兼容矩阵、模型质量或吊舱验收；真实吊舱部署和测试仍由人完成。

## 后续更新模板

```text
时间：<ISO 8601 + timezone>
分支/工作树：<branch> / <absolute path>
最新板端 handoff：<source commit, model/manifest/labels SHA-256>
取得结果：<path or checkout, matched yes/no>
交叉编译命令：<exact command>
编译结果：<exit code and concise observed result>
生产产物：<path, optional SHA-256>
下一步：<hand to human for pod deployment/test>
```

## 2026-11-01 NanoTrack 初始化输入帧快照诊断（本地实现通过，等待 WSL 恢复）

- 时间：`2026-11-01T13:09:28+08:00`。
- 分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`。
- 本轮起始 HEAD：`2b200a4b38782af6592501d8953e9a0917d541b9`。
- 用户确认的设计：每次 `STATE_INIT_TRACK` 在 RGB 转 BGR 后、调用 NanoTrack 初始化前，仅保存一张未标注完整 PNG；保存失败只记录日志，不改变跟踪、框或伺服输出语义。设计和实施计划分别为
  `docs/superpowers/specs/2026-11-01-init-frame-snapshot-design.md`（SHA-256
  `eee60536bde29b6c4cb9245b3dac88f130e38471f2348fbed6f71e6f7717183e`）和
  `docs/superpowers/plans/2026-11-01-init-frame-snapshot.md`（SHA-256
  `0e85a12b18b01cde32aa7587c578a7194b2af290845290c6eaf4ec0df3f1a7c1`）。
- 按 TDD 先观察到 RED：快照测试因 `init_frame_snapshot.hpp` 不存在编译失败，适配器顺序测试因找不到 `save_init_frame_snapshot` 失败。最小实现后，2x2 BGR PNG 真实写入/读回像素一致；不存在父目录时返回 `false`、提供错误文本且不抛异常；适配器调用位于 `make_bgr_view()` 后、`LongTermRuntime::initialize()` 前且仅出现一次。
- 本地诊断暂存文件 SHA-256：`init_frame_snapshot.hpp`
  `6fb2bcb7944ac43d9619511dba25c7dff5b5bf25318bcefb7704b2642561af0f`，
  `init_frame_snapshot.cpp`
  `192e4bc053dd574f11c25cc0d16b3e89c868dec8ea82c2ade48a98b92da2ca59`，
  接入后的 `native-lib_impl.cpp`
  `f4ae4df28d4f0bced7fff953bad17609fad2826a668214945dbe27a0b5fcf0f4`。
  这些适配器暂存文件位于本计划隔离的 git-ignored 执行目录；在 WSL 恢复后必须按上述哈希同步并复核，不能仅凭文件名消费。
- RKNN-independent 基线和实现后回归均为 CTest `18/18` 通过；快照聚焦测试和适配器调用顺序测试也通过。
- 外部阻塞：`ssh -o BatchMode=yes -o ConnectTimeout=8 wjm@100.104.145.88 true` 在 TCP 连接阶段超时，尚未进入 SSH 认证。故本轮没有写入 WSL、没有执行 `BUILD_JOBS=4 ./run.sh --platform A6`、没有生成或部署新的 A6 二进制，也没有在吊舱上生成 PNG。现有板端程序和目录未被本轮修改。
- 下一步：Windows/WSL 的 Tailscale SSH 恢复后，将上述三份经测试文件及 CMake 源文件项同步到 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg/` 并逐项核对 SHA-256；随后完成 A6 编译、隔离部署，在用户下发一次初始化后读取 `/app/nanotrack_433deff_init_frame_diag_20261101/log/nanotrack_init_input.png`，核对尺寸、颜色、内容和初始化框日志。

### 证据边界

当前只证明诊断保存逻辑在主机 OpenCV 环境中按预期工作，并且现有 RKNN-independent 回归未被破坏；不能声明 WSL 源码已更新、A6 交叉编译成功、板端图片已生成、输入图像正确、跟踪质量改善或真实吊舱验收通过。

## 2026-11-01 NanoTrack 初始化输入帧快照诊断完成

- 时间：`2026-11-01T14:04:41+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；实施前基线为 `2b200a4b38782af6592501d8953e9a0917d541b9`，设计/计划提交为 `05f21b2bd29a9d62842a89e6027ce930ad1ed638`。
- WSL 实际通过 `100.104.145.88:2222` 恢复连接。写入前备份位于 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg/backup-before-init-frame-snapshot-05f21b2/`；只在现有适配层的 RGB→BGR 后、`LongTermRuntime::initialize()` 前增加无控制副作用的 PNG 保存，并在 `ai_alg/CMakeLists.txt` 增加对应源文件和 `opencv_imgcodecs`。
- 第一次 A6 编译暴露 `cv::MatStep` 直接传给 `%zu` 的告警；停止部署后先增加 `frame_step_bytes()` 聚焦 RED 测试，再以 `frame.step[0]` 返回 `std::size_t` 修正。最终主机快照测试、适配器顺序测试和 RKNN-independent CTest `18/18` 均通过。
- 最终同步文件 SHA-256：`include/init_frame_snapshot.hpp` 为 `76266b222847868b9c44907dc6aea2da041c1f976abb15718601c4976d7b8e55`；`source/init_frame_snapshot.cpp` 为 `39afbed46eae4438fd1daf688541aa197df97303ac222e1abef923a76e579095`；`source/native-lib_impl.cpp` 为 `39fec2569be78682621c4d67f8c23e17593b6c00c88225ae26c7182a1b11191a`；`ai_alg/CMakeLists.txt` 为 `bef7585ef5ab3cf905861f1ddeb2eb51f5ef109fd054cb5be5250a3e16889e3c`。
- 实际执行 `cd /home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker && BUILD_JOBS=4 ./run.sh --platform A6`，最终退出码 `0` 且无编译告警。`build_A6/viewlink_app` 为 ARM aarch64 ELF、34,888,216 bytes、SHA-256 `9daea988453a3ae03d83dff8467da293be0139e357c73200f3c90216a0531bff`；`build_A6/ai_alg/libAI.a` 为 588,638 bytes、SHA-256 `0d812eb62c867ad54c7922d17d54db36a9cb0897b8d109d85db49c80842f1496`。
- 诊断程序隔离部署到 `/app/nanotrack_433deff_init_frame_diag_20261101`，板端程序哈希与 WSL 一致；受保护的 `/app/bin/viewlink_app` 仍为 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。以 `XDG_RUNTIME_DIR=/var/run LD_LIBRARY_PATH=/app/lib:/usr/lib` 启动，进程 PID `6047` 持续运行，启动日志没有 `eglInitialize failed`、`mInitSucee=0` 或 `track init failed`。
- 用户下发后实际发生两次 `STATE_INIT_TRACK`：第一次在诊断 frame 1，第二次在 frame 59，因此固定文件名被第二次初始化覆盖，不是同一条日志重复打印。两次初始框均为 `(1047,484,64,64)`。
- 最终快照 `/app/nanotrack_433deff_init_frame_diag_20261101/log/nanotrack_init_input.png` 为 2,018,708 bytes、SHA-256 `3aae880f8d7701010b8fa80f13acb5d8c0463a0bdc16c1fab84dad5a6d2db4d9`。本地 `file` 识别为 `1920 x 1080, 8-bit/color RGB, non-interlaced`；适配层日志为 `width=1920 height=1080 channels=3 step=5760`。人工查看显示当前室内真实画面，色彩自然，无绿屏、行错位或明显通道交换；初始框坐标位于画面中央偏右的杯子/把手区域。由此可确认进入 NanoTrack 初始化前的完整 BGR 帧内容和内存步长正确。
- 同一日志中第一次初始化后的 57 个跟踪帧统计为 `quality0/quality1/quality2=0/3/54`、`accepted1/accepted0=0/57`。枚举 `0/1/2` 对应 `Reliable/Weak/Rejected`。实际配置 `/app/nanotrack_b827_candidate/config/visible-default.conf` SHA-256 为 `2010c6cd16553595844a12f103f53412942289262d866b9fadba26b2821337ed`，要求 `reliable_psr=6.0`；本次 PSR 约为 `4.5..5.9`，因此没有观测达到 Reliable，而控制器只接受 Reliable 观测。这把 `accepted=false` 定位到质量门/度量层，不支持“输入帧格式错误”假设。

### 证据边界与 Handoff

- 本节证明诊断代码通过主机回归和 A6 交叉编译，并在测试板取得了可目视复核的初始化输入帧；它不证明门限应如何修改，也不证明跟踪质量、重捕、伺服控制或真实吊舱验收。
- 本轮没有修改 PSR/APCE/peak-margin 计算、可靠门限、accepted 策略、长期状态机或控制输出。下一步应由算法/开发板验证任务基于有标注稳定序列核对 PSR 度量或标定门限；交叉编译任务只在协调者锁定新的精确源码/配置身份后重新构建。
- 公共契约仍应保持 `development_board_validation.latest_handoff.available=false`；协调对话可采纳本节的“初始化输入正确、拒绝发生在质量门之后”诊断证据，但不得据此宣称开发板或吊舱验收通过。

## 2026-11-03 可见光 PSR 4.5/4.5 候选验证与主线同步

- 时间：`2026-11-03T23:54:32+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；本轮起始 HEAD：`6ae23ee40a468067dd325ccb17809a01a5ff8d24`。
- 用户在同一测试板上分别完成两轮静止目标人工点选。旧门限轮为 `reliable_psr=6.0`、`weak_psr=5.0`，共 6 次初始化、817 个跟踪帧，`RELIABLE/WEAK/REJECTED=439/28/350`、`accepted=431`；其中 3/6 组从未进入接受跟踪。冻结日志为 `/app/nanotrack_433deff_init_frame_diag_20261101/log/{stdout,stderr}.threshold-20261103.log`，SHA-256 分别为 `a82072441fe06b9677af0769dc15fdc28a9c71bccfb889b0c7050ab7b361b2dd`、`819ced0e04cd0bb3641e9add93bffdcc742076a6d9344bc6de63d8bd29b7ae9a`。
- 单变量候选仅把可见光 PSR 门限改为 `4.5/4.5`；板端原配置保留为 `/app/nanotrack_b827_candidate/config/visible-default.conf.pre-psr45-20261103`，SHA-256 `2010c6cd16553595844a12f103f53412942289262d866b9fadba26b2821337ed`。实际候选配置 SHA-256 为 `fb6e0ab48a5a2ae57873a53ae8cccae7a5c8a03ffd9e347dc9f966922580c15b`。两轮均使用同一诊断程序 `/app/nanotrack_433deff_init_frame_diag_20261101/bin/viewlink_app`，SHA-256 `9daea988453a3ae03d83dff8467da293be0139e357c73200f3c90216a0531bff`。
- 新门限轮同样为 6 次初始化，共 882 个跟踪帧，`RELIABLE/WEAK/REJECTED=857/11/14`、`accepted=783`；六组均进入接受跟踪，最长连续未接受为 4 帧，状态帧分布 `TRACKING/UNCERTAIN/LOCAL_RECOVERY/ASSISTED_RECOVERY/LOST=783/98/1/0/0`。仅 1 帧 PSR 低于 4.5；其余拒绝主要由瞬时 peak margin 触发，均未推进到 assisted recovery 或 lost。冻结日志为 `/app/nanotrack_433deff_init_frame_diag_20261101/log/{stdout,stderr}.psr45-20261103.log`，SHA-256 分别为 `5e223405d930183ee05afb662b2481468d40090a2bced147db6e369762a4f85e`、`efe8b29274c66fb46f8b6bff7bcc91a3bc9985efabfba3fda7186137a03930a4`；测试程序已停止。
- 两轮目标不同，因此上述差异不是同目标 A/B 因果证明；日志没有标注真值，也不能证明框始终落在正确目标上。用户只确认所选目标均为静止且按预期不应跟丢。该结果支持将 `4.5/4.5` 保留为候选，但不构成精度、稳定率、重捕率、开发板正式验收或真实吊舱验收。
- 主线同步同时修改随包 `rk3566/nanotrack_v3/config/visible-default.conf` 与 `default_controller_config("visible")`，避免内置默认仍为 `6.0/5.0` 或出现 `reliable_psr < weak_psr` 的非法组合；红外默认和其余质量门均未修改。测试先按 TDD 得到预期 RED：`controller_support` 对内置默认和随包配置共报 4 项旧值失败；最小实现后聚焦测试通过，随后执行 `cmake --build /tmp/nanotrack-psr45-host-20261103 -j4` 和 `ctest --test-dir /tmp/nanotrack-psr45-host-20261103 --output-on-failure`，结果 `18/18` 通过、零失败。同步后的随包配置 SHA-256 为 `fb6e0ab48a5a2ae57873a53ae8cccae7a5c8a03ffd9e347dc9f966922580c15b`。
- 本轮没有修改协调对话拥有的 `docs/progress/STATUS.md` 或 `docs/progress/integration-contract.yaml`，没有执行 A6 生产交叉编译、生产部署或真实吊舱验收。生产交叉编译仍须等待协调者批准的开发板 handoff；本提交只同步经本轮功能诊断支持的可见光 PSR 候选门限及其回归测试。

## 2026-11-04 静止目标阈值分层与控制器尺度稳定候选

- 时间：`2026-11-04T21:59:03+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；实施前 HEAD：`7b87042b75e886cf2427f89d521078da59c660eb`。用户先批准本地源码修改和主机验证；随后于 `2026-11-04T22:05:44+08:00` 明确要求继续实机测试，授权本候选提交、A6 交叉编译、隔离部署和测试进程启动。提交前主机构建成功、CTest `18/18` 通过；本节后续继续记录交叉编译与实机启动的真实结果，不以授权本身代替完成证据。
- 诊断输入为十次人工确认的静止目标测试，共 1878 个 `DO_TRACK` 帧。冻结日志 `/tmp/stdout.scale-static-20261104.log`、`/tmp/stderr.scale-static-20261104.log` 的 SHA-256 分别为 `7dff6ee141452021acbfae1246108c4b33d64df068df2a21490c1f16ac2864ba`、`2e02db905df70a6efedb0a0a76151b04a478e4cafd7f027a45d872021fbf4023`。用户补充确认第十次恢复的是同一目标，且本次目标不属于 detector 支持类别；因此同目标恢复和无 detector 候选不记为异常。
- 排除人工报告跟丢的第七次后，48 次从 accepted 进入 non-accepted 的起点中，47 次涉及 `reliable_peak_margin < 0.06`，只有 1 次主要由 `PSR < 4.5` 触发。第七次恢复窗口存在约 `4.30..4.47` 的 PSR。由此把可见光候选分层改为 `reliable_psr=4.2`、`weak_psr=4.0`、`reliable_peak_margin=0.04`、`weak_peak_margin=0.02`；`calibrated=false` 保持不变，raw score、APCE、几何门、模板确认和红外配置不变。
- 根因链路为：非可靠帧触发搜索倍率从 `1.0` 扩到 `1.5` 或更大；更大原图区域仍缩放到固定 `255x255`，改变目标采样、响应峰和尺度回归；此前恢复观察的宽高又会直接进入最终框和下一帧参考，形成锯齿。候选新增 `max_accepted_scale_step_ratio=0.05`：每个 accepted 帧的宽、高分别相对最后 accepted 控制框最多变化正负 5%，中心仍采用可靠观察中心；同一稳定框进入 `ControllerOutput`、运动修正/重初始化、控制器当前状态和既有 `commit_bbox()` 路径。值 `1.0` 明确定义为兼容旧行为的“不限制”哨兵，故 generic/infrared 不改变行为。
- 普通 non-accepted 路径现在立即调用既有 `MotionEstimator::freeze_scale()`，把宽高恢复到最后 accepted 框并清零尺度速度；中心继续按运动模型预测。扩大搜索仍用于定位，但未确认观察的原始尺度不再污染最终框。两次一致 Reliable 的三帧窗口确认规则保持不变；确认重捕后，观察中心立即恢复，尺度仍通过 5% 限制后统一写回。
- 设计和计划分别为 `docs/superpowers/specs/2026-11-04-visible-threshold-scale-stabilization-design.md`、`docs/superpowers/plans/2026-11-04-visible-threshold-scale-stabilization.md`。TDD RED 实际观察到：新配置字段不存在导致编译失败；未限制实现产生 7 项接受尺度断言失败；普通丢失产生 6 项冻结/恢复断言失败；`1.0` 兼容语义产生 1 项断言失败。最小实现后，配置/元数据聚焦测试 `2/2` 通过，控制器/运行时聚焦测试 `2/2` 通过。最终自审又发现板端证据校验器未强制新元数据字段；新增缺失字段和 `1.01` 越界负例后先观察到 `verify_board_schema` 错误放行并失败，再补充 `scripts/verify_board.sh` 的 `(0,1]` 校验，聚焦测试恢复通过。
- 在 `/tmp/nanotrack-visible-scale-stabilization` 执行 `cmake -S rk3566/nanotrack_v3 -B /tmp/nanotrack-visible-scale-stabilization -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF`、`cmake --build /tmp/nanotrack-visible-scale-stabilization -- -j2`、`ctest --test-dir /tmp/nanotrack-visible-scale-stabilization --output-on-failure`；配置、构建成功，CTest `18/18` 通过、零失败，`git diff --check` 成功。修改后的随包 `rk3566/nanotrack_v3/config/visible-default.conf` SHA-256 为 `b2a333ca0cfe8173d63f5cfa71f24304e7cabd08d7656d3ada71b902b32372bf`。

### 证据边界与下一步

- 当前只证明候选配置、控制器尺度限制、丢失冻结和运行时提交一致性通过 RKNN-independent 主机测试。十次测试只有正样本人工语义，没有相似干扰、遮挡和错误重捕负样本，故不得把候选标为正式阈值标定完成。
- 截至本地候选提交前，尚未执行 A6 交叉编译、板端/吊舱部署或修改远程配置，也没有启动或停止远程进程。用户已授权继续实机测试；下一步按隔离候选方式交叉编译、核验工件哈希、部署并启动，由人进行同协议静止目标与负样本测试，比较 false-loss 起点、逐帧宽高变化、身份保持和错误接受。
- 本轮没有修改协调对话拥有的 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或开发板任务拥有的 `docs/progress/board-validation.md`。公共契约仍应保持 `development_board_validation.latest_handoff.available=false`，真实吊舱验收只能由人报告。

### A6 交叉编译、隔离部署与实机测试启动

- 时间：`2026-11-04T22:15:03+08:00`；输入源码提交：`7dabe87d52e2126421196667f7b261e8151c6491`。提交前重新执行主机构建与完整 CTest，结果仍为 `18/18` 通过、零失败。
- WSL 工程为 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker`。同步前将 8 个 NanoTrack 源码/配置输入保存到 `ai_alg/backup-before-visible-scale-7dabe87/`；同步包 `/tmp/nanotrack-visible-scale-7dabe87.tgz` 为 30,459 bytes，SHA-256 `a28716e66080d094b31d35e8f85a5803b6c128c8de23b81f39e91451c08133f9`。解包后逐项哈希与本地提交一致，再更新 WSL `ai_alg/nanotrack/{include,source,config}` 和 `deployment_b827/config/visible-default.conf`；既有快照/中心控制框诊断适配器未改动。
- 实际在 WSL 工程根目录执行 `BUILD_JOBS=4 ./run.sh --platform A6`，退出码 `0`，重新编译 `controller_config.cpp.o`、`long_term_controller.cpp.o` 等生产对象并成功链接 `libAI.a` 和 `viewlink_app`。完整日志 `deployment_b827/build-A6-visible-scale-7dabe87.log` 为 2,525 bytes，SHA-256 `2bc4d508ab6b9dfec9971cd90d5c797016341e8ded8783508219d3f12286b65f`。

| A6 工件 | 大小 | SHA-256 |
| --- | ---: | --- |
| `build_A6/viewlink_app` | 34,888,416 bytes | `a86c13ad278f06f140cf2a7cf27b8b1ced677a93556eb73c76c78ea6fda29c0b` |
| `build_A6/ai_alg/libAI.a` | 590,426 bytes | `f17c2899d7397b98ac833f4ec95766a0dbfd009cb45c1dd555bccf66bf3315b9` |

- `file` 将程序识别为 ARM aarch64 ELF；`libAI.a` 包含生产 `controller_config`、`long_term_controller`、`production_deployment_config`、`native-lib_impl` 等对象，二进制字符串可见 `max_accepted_scale_step_ratio`、逐帧 `AI_TRACK_DIAG` 格式和固定部署配置路径。
- 板端启动前确认无 `viewlink_app` 或 `app_watchdog` 进程。新程序隔离部署到 `/app/nanotrack_7dabe87_visible_scale_20261104/bin/viewlink_app`，板端大小和 SHA-256 与 WSL 完全一致。受保护的 `/app/bin/viewlink_app` 仍为 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`，未被覆盖。
- 运行配置 `/app/nanotrack_b827_candidate/config/visible-default.conf` 由上一轮 `4.5/4.5` 版本原子替换为本轮配置，当前 SHA-256 为 `b2a333ca0cfe8173d63f5cfa71f24304e7cabd08d7656d3ada71b902b32372bf`；旧配置保存在同目录 `visible-default.conf.pre-visible-scale-7dabe87-20261104`，SHA-256 `fb6e0ab48a5a2ae57873a53ae8cccae7a5c8a03ffd9e347dc9f966922580c15b`。
- 实际以 `XDG_RUNTIME_DIR=/var/run`、`LD_LIBRARY_PATH=/app/lib:/usr/lib` 后台启动隔离程序；启动 PID `17854`，stdout/stderr 分别为 `/app/nanotrack_7dabe87_visible_scale_20261104/log/stdout.visible-scale-20261104.log` 和 `stderr.visible-scale-20261104.log`。启动后复核进程存活，三个 NanoTrack RKNN 与 VisDrone9 RKNN 均报告 API `1.6.0 (9a7b5d24c@2023-12-13T17:31:11)`、driver `0.9.3` 并完成初始化。既有缺失 `user_custom.xml` 和 thermal sysfs 告警仍存在，但未阻止本次进程和模型初始化。
- 当前仅达到“候选源码提交、A6 交叉编译、隔离部署和模型启动成功”。实机点选尚未开始，不能据此评价阈值、尺度稳定、身份保持、伺服行为或吊舱验收；日志仍在增长，必须在用户完成后冻结并重新计算最终大小/SHA-256，再做逐次统计分析。

### 十一次实机点选冻结日志与分析

- 时间：`2026-11-04T22:29:58+08:00`。用户报告测试完成，并特别要求关注第 5 次；第 6 次末尾目标已超出画面。停止前核对 PID `17854` 的可执行路径为本节隔离候选；程序不响应 TERM，等待 10 秒后以 KILL 结束，随后确认无 `viewlink_app` 残留。
- 冻结 stdout 为 32,867 bytes、SHA-256 `f712859acd84d3c6e2693ac07b523f39c6ae7f09fc560a67b2601457eeea0f1c`；冻结 stderr 为 1,655,106 bytes、SHA-256 `94d4a168bee0f11ef7fc32a3c4bb62a44ff48dfbff1582cda00553631b5abb3a`。板端原路径位于 `/app/nanotrack_7dabe87_visible_scale_20261104/log/`，本地复核副本为 `/tmp/{stdout,stderr}.visible-scale-20261104.log`。
- 日志实际包含 11 次 `TRACK_INIT` 和 2,209 个 `DO_TRACK` 帧。全部帧为 `Reliable/Weak/Rejected=2191/6/12`、`accepted=2171`；状态为 `TRACKING/UNCERTAIN/LOCAL_RECOVERY=2171/36/2`，没有进入 `ASSISTED_RECOVERY` 或 `LOST`。以第 6 次原始框首次触及上边界的 frame 1198 作为出画分析边界并排除其后 19 帧，剩余画面内 2,190 帧为 `Reliable=2177`、`accepted=2160`，没有 `LOST`。
- 第 5 次为 frame 782..986，共 205 帧，`Reliable/Rejected=203/2`、`accepted=201`，最长连续未接受 3 帧，没有进入本地恢复或丢失。frame 783/784 的 PSR 分别为 `6.34/5.23`，拒绝原因是 peak margin 仅 `0.0035/0.0077`；frame 785/786 两次可靠观察后恢复接受。frame 957 是 anchor margin `0.0323` 与 recent margin `0.6118` 的模板分歧导致的一帧保守拒绝，frame 958 即恢复。原始框开头出现 `59x56 -> 67x65 -> 72x62 -> 73x78`，稳定输出仅为约 `60x61 -> 61x61 -> 61x61 -> 64x64`，说明 5% 限制压住了突变，但不能消除响应本身的中心/尺度波动。
- 第 6 次在 frame 988..1197 的画面内部分共 210 帧，全部判为 Reliable，209 帧 accepted；只有 frame 1195 因模板分歧保守未接受一帧。frame 1198 起原始框 `y=0`，与用户报告的末尾出画相符：后续 19 帧仍有 11 帧 accepted，最终宽度由约 60 累计增长到 85。frame 1207/1208 因 PSR `4.19/4.02` 为 Weak；frame 1209/1210 的 PSR `4.268/4.299` 在新门限下为 Reliable，frame 1211 的 PSR `4.499` 使确认成立，输出中心相对预测框跳变约 78 像素。frame 1212..1216 又在 Rejected/Reliable/Accepted 间摆动。这是出画边界处的错误恢复风险，不能算作普通静止目标跟踪失败，但证明低 PSR 门限和现有 1.5 倍中心残差门不足以单独阻止边界伪峰确认。
- 完全画面内的逐帧尺寸仍有高频小幅变化：最终宽度在 56.6% 的相邻帧发生变化，变化中位数 1 像素、P95 为 2 像素、最大 4 像素，方向反转 866 次；最终高度仅 6.2% 的相邻帧变化。对应原始宽度有 70.3% 的相邻帧变化、P95 为 5 像素、最大 12 像素。故本轮限制显著降低单帧尺度突变和高度抖动，但不是低通或死区，不能把“宽度快速来回变化”标记为解决。
- 其余画面内区间中，第 10 次开头是质量波动最大的一组：4 个未接受片段、最长 4 帧、一次进入 `LOCAL_RECOVERY`；PSR 始终为 `5.57..6.89`，主要原因仍是 peak margin `0.004..0.031`，不是 PSR 4.2 门限。继续无条件降低 peak-margin 门会把明显多峰响应直接标为 Reliable，不由本轮正样本日志支持。
- 本轮建议保持当前阈值作为候选，不继续下调；下一轮代码设计应分别处理两个结构问题：对 accepted 尺度增加小变化死区/时间平滑以消除 1..2 像素高频反转；对连续边界接触/部分出画增加可见性门，并限制恢复中心相对运动预测的跳变，避免仅靠两个彼此一致的边界伪峰恢复控制。未经用户再次确认，本节没有修改算法或配置；除冻结并停止本轮测试进程外，只更新本任务进度记录。

## 2026-11-04 可见光尺度死区/平滑与普通恢复中心门本地主机实现

- 时间：`2026-11-04T23:05:20+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；实施前 HEAD：`6e4791d72063bb9ab624b6e9fb29e89bf4bc007d`。配置契约提交为 `c8c8ef6aeccbd9d3fa227e0bb216d8ebeb5ff103`，控制器行为提交为 `1f2608aa97bd7d8f1e300ab9eab11ce20b8b0ac4`；本节的元数据、证据校验和进度记录随最终实现提交一并形成。
- 用户确认的设计保持可见光质量门 `reliable_psr/weak_psr=4.2/4.0`、peak margin `0.04/0.02` 和外层尺度上限 `max_accepted_scale_step_ratio=0.05`；新增 `accepted_scale_deadband_ratio=0.02`、`accepted_scale_smoothing_alpha=0.10` 和 `max_reacquisition_center_distance=0.75`。通用/红外有效兼容值为 `0/1/0`，其中已有 `scale_step=1` 继续作为完全不限制的哨兵。随包可见光配置 SHA-256 为 `431487f2758c82bdbd0842017ef33619ea94e37da622aaeb0f89a5814eb96a8e`。
- accepted 宽高现在分别处理：相对最后 accepted 尺寸不超过 2% 时保持；超过时先把原始观察限制在正负 5%，再向限制后目标移动 10%，因此可见光每个 accepted 帧的单维最大变化为 0.5%。中心仍取原始可靠观察中心并由既有 `centered_box` 保证框合法；持续真实尺度变化会逐步收敛，进入 2% 死区后停止。non-accepted 尺度冻结、运行时 `commit_bbox()` 使用最终控制器框的既有语义保持不变。
- 普通 motion 恢复（含模板分歧触发的确认）只有在已计算的归一化中心残差不超过固定 `0.75` 时才进入两次确认队列，门限不再随搜索倍率放大；失败会清空普通确认队列。detector 确认和 `OCCLUSION_HOLD` probe 确认保持原有独立几何门，未修改。按用户边界，本轮没有新增画面边缘、部分可见或出画处理。
- 设计文档 `docs/superpowers/specs/2026-11-04-visible-scale-smoothing-recovery-gate-design.md` SHA-256 为 `17fb2b109036e86ae1f353f8e28baf4431e70ad3b98ccbf142557f5e98237028`；实施计划 `docs/superpowers/plans/2026-11-04-visible-scale-smoothing-recovery-gate.md` SHA-256 为 `fc097baab8f9572d317c49dcfd2e335f59038636270a0bbe79a65b23bfd79d38`。
- TDD RED 依次观察到：配置测试因三个字段和 identity API 不存在而编译失败；旧控制器产生 deadband、0.5% 平滑步长、普通恢复队列清理和 runtime commit 共 21 项断言失败；元数据测试因三个字段不存在而编译失败。最小实现后，配置聚焦测试 `1/1`、控制器/运行时/遮挡聚焦测试 `3/3`、元数据/板端 schema 聚焦测试 `2/2` 均通过。
- 实际主机命令为 `cmake -S rk3566/nanotrack_v3 -B /tmp/nanotrack-visible-scale-recovery-host -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF`、`cmake --build /tmp/nanotrack-visible-scale-recovery-host -j4`、`ctest --test-dir /tmp/nanotrack-visible-scale-recovery-host --output-on-failure` 和 `git diff --check`。实施前基线和实现后回归均为 CTest `18/18` 通过、零失败；实现后 `git diff --check` 无输出。session metadata 与板端 verifier 在既有 schema version `9` 下新增并强制三个有效设置，缺失、非有限和越界负例均被测试覆盖。
- 独立最终代码审查复现了浮点边界缺陷：accepted 宽度为 `60` 时，字面上正负 2% 的 `61.2F/58.8F` 会因两边独立舍入而错误进入平滑。新增这两个精确边界及 `61.2002F/58.7998F` 边界外回归，先观察到聚焦测试 2 项失败；随后改为先计算同一 float deadband allowance，再构造包含式上下界。修正后聚焦测试 `1/1`、完整 CTest `18/18` 通过，`git diff --check` 无输出。

### 证据边界与下一步

- 本节只证明 RKNN-independent 主机逻辑、配置解析、控制器状态、运行时提交、元数据序列化和板端证据 schema 回归通过。没有执行 A6 生产交叉编译，没有写入 WSL 或开发板/吊舱，没有复制或部署二进制/配置，没有停止或启动远程进程，也没有产生新的板端或真实吊舱测试结果。
- 本轮未修改协调对话拥有的 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或开发板任务拥有的 `docs/progress/board-validation.md`。公共契约和真实吊舱人工验收边界保持不变；任何交叉编译、隔离部署、进程操作和下一轮实机点选都需要用户另行明确授权。

## 2026-11-05 尺度死区/平滑候选 A6 编译、吊舱复测与高度抖动分析

- 时间：`2026-11-05T21:24:48+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；生产输入提交：`4c4511001bad4f28a552e3005a3cad6617256148`。操作前工作树干净，用户明确授权交叉编译、隔离部署、启动测试并在完成后冻结日志。
- 同步包 `/tmp/nanotrack-scale-smooth-4c45110-vj4ibu.tgz` 为 22,012 bytes、SHA-256 `200372e454a8dee75f16e47bb9c3254d97c635acd2ea7d1b1a8655c0e73029c2`。只同步生产使用的 `controller_config.hpp`、`tracking_log.hpp`、`controller_config.cpp`、`long_term_controller.cpp`、`tracking_log.cpp` 和 `visible-default.conf`；WSL 写入前备份位于 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/ai_alg/backup-before-scale-smooth-4c45110-20261105/`，没有同步测试或主机调试入口。
- WSL 工程 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker` 实际执行 `BUILD_JOBS=4 ./run.sh --platform A6`，退出码 `0`；日志 `deployment_b827/build-A6-scale-smooth-4c45110.log` 为 2,525 bytes、SHA-256 `0258d737a24901245146d83f49c54611150ea1c622717756f5e3664237e87ca6`。`build_A6/viewlink_app` 为 ARM aarch64 ELF、34,898,056 bytes、SHA-256 `c16c9ad77733a00a5d8a43d3a4879da6c29c097f0a6babd6c283e37f7dfb3cc6`；`build_A6/ai_alg/libAI.a` 为 597,856 bytes、SHA-256 `d60a0775813e0dba4578a1cd1735244b41d5eee7620515de761b412a18943285`。二进制字符串包含 `accepted_scale_deadband_ratio`、`accepted_scale_smoothing_alpha`、`max_reacquisition_center_distance` 和固定生产部署配置路径。
- 新程序隔离部署到 `/app/nanotrack_4c45110_scale_smooth_20261105/bin/viewlink_app`，板端大小/哈希与 WSL 一致。共享运行配置 `/app/nanotrack_b827_candidate/config/visible-default.conf` 更新为 SHA-256 `431487f2758c82bdbd0842017ef33619ea94e37da622aaeb0f89a5814eb96a8e`；上一轮配置保存在 `visible-default.conf.pre-scale-smooth-4c45110-20261105`，SHA-256 `b2a333ca0cfe8173d63f5cfa71f24304e7cabd08d7656d3ada71b902b32372bf`。受保护的 `/app/bin/viewlink_app` 始终保持 SHA-256 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。
- 以 `XDG_RUNTIME_DIR=/var/run`、`LD_LIBRARY_PATH=/app/lib:/usr/lib` 启动隔离候选，PID 为 `2185`。三个 NanoTrack RKNN 和 VisDrone9 RKNN 均报告 API `1.6.0 (9a7b5d24c@2023-12-13T17:31:11)`、driver `0.9.3` 并完成初始化。用户完成同目标重复点选后，先核对 `/proc/2185/exe` 为本轮隔离程序；TERM 等待 10 秒仍未退出，随后只对该 PID 执行 KILL，并确认无 `viewlink_app` 或 `app_watchdog` 残留。
- 冻结 stdout 为 28,771 bytes、SHA-256 `17f14fd2d19271fcbce93fb055e05bc624daa7e46b5c6575ff0cd998df6b971f`；stderr 为 1,474,217 bytes、SHA-256 `6d8536e5b199a72490e1490b81f6b9917bbed1c14e437cd19572150ca32259f4`。板端原路径为 `/app/nanotrack_4c45110_scale_smooth_20261105/log/`，本地复核副本位于 `/tmp/nanotrack-4c45110-logs/`；板端、WSL 和本地哈希一致。
- 日志实际包含 10 次初始化和 1,967 个 `DO_TRACK` 帧；`Reliable/Weak/Rejected=1897/18/52`、`accepted=1820`，最长连续未接受为 4 帧，状态模式为 `TRACKING/UNCERTAIN/LOCAL_RECOVERY=1820/145/2`，没有进入 assisted recovery 或 lost。52 个 Rejected 全部满足 `selected_margin < 0.02`，18 个 Weak 全部满足 `selected_margin < 0.04`，没有一帧由 PSR 低于 `4.0/4.2` 主导。
- 在同一次初始化内部统计最终控制框：宽度变化率由上一轮 `56.6%` 降为 `33.5%`，变化 P95 由 3 像素降为 1 像素；但高度变化率由上一轮 `6.2%` 升到 `24.3%`，共 475 次，其中 472 次为 1 像素，方向反转 303 次，`48<->49` 往返 102 次。475 次高度变化中，448 次发生在 `Reliable && accepted` 帧，故用户观察到的高度“呼吸”真实存在，且不是降低质量门限可以解决的问题。
- 十组控制框高度都从初始化的 `64` 缓慢收敛到 `48/49`，首次到达不高于 49 像素需要 72..150 帧；上一轮 5% 单帧限制下只需 8..27 帧。当前逻辑对持续偏离死区的原始尺度每个 accepted 帧只移动至多 0.5%，浮点小步累积后在整数输出上形成频繁 1 像素变化和反转；稳定框又由 `LongTermRuntime::process_frame()` 通过 `tracker_.commit_bbox(result.output.bbox)` 写回 NanoTrack，下一帧搜索裁剪和尺度回归随之改变，构成尺度反馈。新日志的 raw 高度变化率为 `45.6%`，与该反馈解释一致，但两轮不是逐帧同步 A/B，不能把全部差异单独归因于本次代码。

### 结论、证据边界与下一步

- 当前候选实现了“限制单帧大跳”，但以更长时间、更高频率的 1 像素高度呼吸为代价；不能标记尺度稳定问题已解决。阈值不是本轮视觉抖动的主因，不建议继续下调 PSR 或 peak-margin 门限。
- 下一版应在保持真实尺度可缓慢变化的前提下，增加尺度观测的时间一致性和整数输出迟滞，例如先对 5 帧左右可靠尺度取中值/要求连续同向证据，再更新浮点尺度，并只在跨过明确像素迟滞边界后改变输出宽高；还需明确区分供 NanoTrack 下一帧裁剪的内部尺度状态和供显示/控制的稳定输出，避免未经验证的反馈耦合。未经用户确认，本轮没有继续修改算法或参数。
- 本轮是人机协同的吊舱功能复测，不是开发板正式 handoff、精度标定或真实吊舱验收。没有修改协调对话拥有的 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或开发板任务拥有的 `docs/progress/board-validation.md`。

## 2026-11-05 可见光尺度时间一致性与输出迟滞本地主机实现

- 时间：`2026-11-05T21:48:25+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；实施前基线：`95231b10b408db689680c38b8abeeed9bcbefd2c`；配置与证据契约提交：`d1320cb14d225788ed7ed83671c4710e0e2e3901`；控制器行为、测试和本节记录随同一后续提交形成，准确提交号以本节所在 Git 提交为准。
- 用户确认的设计与计划分别为 `docs/superpowers/specs/2026-11-05-visible-scale-temporal-hysteresis-design.md`（SHA-256 `b46658afceee03d575ccdc63690f4f5c3ab68e52d5d36d8164f97df8b71704b9`）和 `docs/superpowers/plans/2026-11-05-visible-scale-temporal-hysteresis.md`（SHA-256 `545e32cad95eceec2abadc1f665b45e0d457a70276d9cbdec01f15eb23052c1f`）。最终随包可见光配置 `rk3566/nanotrack_v3/config/visible-default.conf` SHA-256 为 `dbd412b7df5998fb52b3faa55327754322bb5fcd8a7bdf7c4c0d44127c8871f6`。
- 保持质量门 `reliable_psr/weak_psr=4.2/4.0`、peak margin `0.04/0.02`，以及已有尺度步长/死区/平滑 `0.05/0.02/0.10` 不变。新增并记录可见光有效设置：`accepted_scale_median_window_frames=5`、`accepted_scale_direction_confirm_frames=3`、`accepted_scale_output_hysteresis_px=0.75`；通用和红外兼容值为 `1/1/0`。三个字段进入配置解析、校验、identity、schema-9 session metadata 和板端证据校验。
- 控制器现在为宽、高分别保留 accepted 原始尺度窗口、浮点滤波值、最终发射值、方向和连续确认数。窗口填满前保持尺寸；中值超出既有 2% 死区后，需三个同向中值才按既有正负 5% 外限和 0.10 alpha 更新；滤波值与最终值差小于 0.75 像素时保持，达到边界时每帧最多沿该方向移动一像素。最终框仍是控制器、motion、`LongTermRuntime::commit_bbox()`、适配器输出和日志的唯一共同框，没有增加内部/显示双框。
- 初始化重置全部尺度状态；普通、detector 和遮挡恢复在处理恢复观察前只清空样本/方向证据，保留滤波及最终尺度，因此不会因恢复框直接跳变。non-accepted 和 abort 路径不采样、不更新尺度状态；短间隔保留已有 accepted 历史。`1/1/0` 兼容路径保留原有每帧尺度行为，其中原有 unrestricted `1/0/1` 继续精确输出原始 accepted 尺寸。
- TDD RED 先观察到：新增私有状态尚不存在导致控制器测试编译失败；改为纯行为回归后，旧实现产生 65 个控制器断言失败和 8 个运行时断言失败，具体覆盖窗口前提前更新、`48/49` 高度往返、0.75 像素边界未迟滞、每帧变化超过一像素、恢复跳变和 runtime 高度提交抖动。最小实现后的聚焦命令 `ctest --test-dir /tmp/nanotrack-visible-temporal-hysteresis-host --output-on-failure -R 'long_term_controller|long_term_runtime'` 为 `2/2` 通过。
- 独立整分支审查发现并复现两个重要缺陷：中值进入滤波死区后，最终发射尺寸会停止追赶已有滤波积压；合法 `5/3/0` 配置会因固定一像素步长越过滤波值而反向抖动。新增 600 帧持续增长/缩小收敛测试和零迟滞单调增长测试，先观察到聚焦测试分别出现“长期未收敛”和 8 次反转失败；修正为在死区内继续追赶滤波值，并在迟滞不大于 0.5 像素时采用不越过滤波值的至多一像素步长。选定的 0.75 像素边界仍保持达到边界时移动一整像素。
- 实际主机命令：`cmake -S rk3566/nanotrack_v3 -B /tmp/nanotrack-visible-temporal-hysteresis-host -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF`、`cmake --build /tmp/nanotrack-visible-temporal-hysteresis-host -j4`、`ctest --test-dir /tmp/nanotrack-visible-temporal-hysteresis-host --output-on-failure`、`git diff --check`。修改前基线和实现后完整回归均为 CTest `18/18` 通过、零失败；实现后格式检查无输出。

### 证据边界与下一步

- 本节只证明 RKNN-independent 主机上的配置、时间尺度状态、精确 0.75 像素边界、恢复/失败冻结、运行时最终框提交、元数据和证据 schema 行为。没有写入 WSL，没有执行 A6 交叉编译，没有生成或部署新的二进制/配置，没有连接吊舱，也没有停止或启动任何远程进程。
- 因此“吊舱框抖动已改善”仍未得到实机证据。后续只有在用户另行明确授权后，才能以准确源码提交和配置哈希进行 A6 交叉编译、隔离部署，并由人执行同目标复测；不得以主机 `18/18` 或编译成功替代真实吊舱验收。
- 本轮没有修改协调对话拥有的 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或开发板任务拥有的 `docs/progress/board-validation.md`；公共 handoff 与真实吊舱人工验收边界保持不变。

## 2026-11-06 尺度时间一致性候选 A6 编译与吊舱复测

- 时间：`2026-11-06T21:11:31+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；生产输入提交：`c6a216f0d8c11961d24590aba437f6d70b02dc88`。操作前工作树干净，用户明确要求再次实机测试，并延续本轮已确认的交叉编译、隔离部署、启动和完成后冻结日志授权。
- 首次同步沿用了上一轮六文件清单，遗漏本轮新增私有状态的 `include/long_term_controller.hpp`。第一次实际执行 `BUILD_JOBS=4 ./run.sh --platform A6` 退出码为 `2`，编译器明确报告 `reset_scale_state`、`DimensionScaleState` 和 `stabilize_accepted_bbox` 声明与实现不一致；失败日志 `deployment_b827/build-A6-temporal-c6a216f.log` 为 8,279 bytes、SHA-256 `46936f00bf445e2df151368db9876cfdf3a4e806cfee589a791228165948f41e`，此时板端尚未写入。
- WSL 原头文件备份到 `ai_alg/backup-before-temporal-c6a216f-20261105/include/long_term_controller.hpp`，SHA-256 为 `834db5f5a5e664990956742c7532a4dd231a267c3869cf1f9806a634030890d2`；补同步后的头文件 SHA-256 为 `5583666e7fbf530170cd09e53260585eb1b40ba1b28467a0a555fb9b56db64c2`。补齐后逐一复核的七个生产输入为：`controller_config.hpp` `e466209de5ee3413550f967331b6f97571aa0a346fee8e81db0a0d6cc72e8854`、`tracking_log.hpp` `3c9ece661b148d083ed8df83f1307fc0e0646c5bdd5280bdb29b7463966308c1`、`long_term_controller.hpp` `5583666e7fbf530170cd09e53260585eb1b40ba1b28467a0a555fb9b56db64c2`、`controller_config.cpp` `dcc4942598489aed1c2162ab883d3cc13eb7ce5b039fa58f2701b9b649627bf9`、`long_term_controller.cpp` `2d14629e40d1e125bd67efa5eef2aaa641a542b731325e4e531524a1f60bb4f2`、`tracking_log.cpp` `a8a809a4032e94a32aa8b70906dacb1472d219b813d5226872f53262bd4fb666`、`visible-default.conf` `dbd412b7df5998fb52b3faa55327754322bb5fcd8a7bdf7c4c0d44127c8871f6`。
- 第二次执行同一 A6 命令退出码为 `0`。重试日志 `deployment_b827/build-A6-temporal-c6a216f-retry.log` 为 2,525 bytes、SHA-256 `ba23131ce009a97c2f0f521f5176f66dd965f1065276a40c00ac174bdd64d222`。`build_A6/viewlink_app` 为 ARM aarch64 ELF、34,903,264 bytes、SHA-256 `90672c847d76ee8ae24fa052ec845e21763ce9f88aac90915c0b23e8018a851e`；`build_A6/ai_alg/libAI.a` 为 612,636 bytes、SHA-256 `4251e6f24d0fb0730d9a2b057a9dbca7f8030af2011f41cd2c713eba4306babe`。二进制字符串包含 `accepted_scale_median_window_frames`、`accepted_scale_direction_confirm_frames` 和 `accepted_scale_output_hysteresis_px`。
- 候选只部署到 `/app/nanotrack_c6a216f_temporal_scale_20261106/bin/viewlink_app`，板端哈希与 WSL 一致。旧共享配置备份为同目录 `config/visible-default.pre-c6a216f.conf`，SHA-256 `431487f2758c82bdbd0842017ef33619ea94e37da622aaeb0f89a5814eb96a8e`；共享测试配置更新为 `dbd412b7df5998fb52b3faa55327754322bb5fcd8a7bdf7c4c0d44127c8871f6`。受保护的 `/app/bin/viewlink_app` 始终保持 SHA-256 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。
- 以 `XDG_RUNTIME_DIR=/var/run`、`LD_LIBRARY_PATH=/app/lib:/usr/lib` 启动隔离候选，PID 为 `1904`；`/proc/1904/exe` 哈希为本轮候选哈希，RTSP 端口 `554` 由该 PID 监听。三个 NanoTrack RKNN 与 VisDrone9 RKNN 均记录 API `1.6.0 (9a7b5d24c@2023-12-13T17:31:11)`、driver `0.9.3` 并完成初始化。用户报告测试完成后先核验进程路径；TERM 等待 5 秒未退出，随后只对 PID `1904` 执行 KILL，并确认无 `viewlink_app` 或 `app_watchdog` 残留。
- 冻结 stdout 为 28,771 bytes、SHA-256 `fff550912d9bbb2dd670a3f85a0ff7452ace4e108a41edc4045598d6dd04f971`；stderr 为 1,619,421 bytes、SHA-256 `cc6fad3b5b9cc82c54fb8a6ae95ca5448065bafcbc579aa49282d46e621311b9`。板端原路径为 `/app/nanotrack_c6a216f_temporal_scale_20261106/log/`。含日志和旧配置副本的冻结包在板端 `/tmp/nanotrack-c6a216f-test-20261106.tgz`、WSL `deployment_b827/nanotrack-c6a216f-test-20261106.tgz`，大小 255,336 bytes、SHA-256 均为 `f8d17adca7e790e8377c46b52259680e50be15bfd8da0f4e55ca1fa3b9b39ccf`；本地复核副本位于 `/tmp/nanotrack-c6a216f-analysis/`。

### 十一次点选的尺度与质量结果

- 日志实际包含 11 次初始化和 2,161 个 `DO_TRACK` 帧。`Reliable/Weak/Rejected=2088/28/45`，`accepted=1982`；状态模式为 `TRACKING/UNCERTAIN/LOCAL_RECOVERY=1982/178/1`，没有进入 assisted recovery、lost 或 occlusion hold，单次最长连续未接受为 4 帧。全部 28 个 Weak 的 PSR 为 `4.970..7.007`、margin 为 `0.0200..0.0399`；全部 45 个 Rejected 的 PSR 为 `5.892..6.584`、margin 为 `0.0011..0.0196`，因此本轮非 Reliable 帧仍由 peak-margin 门解释，不是 PSR `4.2/4.0` 过高。
- 在同一次初始化内部统计，原始宽度相邻帧变化率为 `71.3%`、P95 `4` 像素、最大 `11` 像素、方向反转 `1,143` 次；原始高度变化率为 `53.6%`、P95 `12` 像素、最大 `21` 像素、方向反转 `840` 次。最终/控制框宽度变化率降为 `6.1%`，高度降为 `6.6%`；两者单帧最大变化均为 `1` 像素，方向反转分别为 `2/1` 次，`48<->49` 往返为 `0`。2,161 帧中最终框与控制框的宽高完全一致，全部 2,172 条诊断的 `control_err=(0,0)`。
- 宽高任一变化的相邻帧为 264/2,150，即 `12.3%`；变化间隔中位数为 4 帧，最长连续变化仅 2 帧。264 次变化中，132 次仅高度减 1、119 次仅宽度减 1、9 次宽高同时减 1，仅有 4 次正向变化。故本轮主要行为是初始 `64x64` 向 tracker 持续支持的约 `49..55` 像素尺度单向缓慢收敛，而不是上一轮 `48/49` 高频来回呼吸。
- 与上一轮相同目标复测的非同步对照相比，最终宽度变化率由 `33.5%` 降至 `6.1%`，最终高度由 `24.3%` 降至 `6.6%`，高度方向反转由 `303` 次降至 `1` 次，`48<->49` 往返由 `102` 次降至 `0`。两轮不是逐帧同步 A/B，不能将比例差异解释为精度提升，但本轮日志直接证明时间一致性和输出迟滞已消除绝大多数最终框尺度反转。
- 第 5 次是本轮质量波动最大的区间之一：190 帧中 `Reliable/Weak/Rejected=162/13/15`、accepted 132，出现一次 local recovery；最终高度只出现一次 `64->65` 后降至 `60`，宽度仅两次反转。第 3、9、11 次也有较多 uncertain 帧，但十一组均未 lost。当前日志不支持继续下调 PSR 或 peak-margin 来解决框抖动；尺度抖动主因是原始回归噪声，已由本轮时间滤波显著隔离。

### 证据边界与下一步

- 本节证明准确提交 `c6a216f` 已在既有 A6 环境交叉编译、以隔离候选在真实吊舱上运行，并取得用户人工点选后的逐帧日志。`2026-11-06T21:14:56+08:00`，用户在查看本轮实际画面后明确反馈“是的，明显稳定”，回答的是整体框、特别是高度相对上一轮是否明显稳定；该人工观感与日志中尺度反转和高频呼吸显著减少相互印证，但仍不等同于跟踪精度、长期稳定率或吊舱整体验收通过。
- 共享配置当前仍是本轮测试配置，但板上没有运行中的 `viewlink_app` 或 `app_watchdog`；正式 `/app/bin/viewlink_app` 未被替换。若继续优化，应先由用户评价本轮视觉观感；在没有新的主观问题或标注误差证据前，不建议继续增加平滑或降低质量门。
- 本轮只修改本任务拥有的 `docs/progress/cross-compile.md`，没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`。公共 handoff 状态和“真实吊舱测试只能由人验收”的边界保持不变。

## 2026-11-06 新小目标位置抖动复测与只读诊断

- 时间：`2026-11-06T21:31:45+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；测试源码/程序仍为 `c6a216f0d8c11961d24590aba437f6d70b02dc88` / `90672c847d76ee8ae24fa052ec845e21763ce9f88aac90915c0b23e8018a851e`，配置仍为 `dbd412b7df5998fb52b3faa55327754322bb5fcd8a7bdf7c4c0d44127c8871f6`，没有重新编译或修改参数。启动前无 `viewlink_app`/`app_watchdog`，受保护程序仍为 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。
- 同一隔离候选以 PID `7534` 启动，`/proc/7534/exe` 和 RTSP `554` 监听均核验为该候选。用户说明第 1 次目标是柜门把手，后续目标是所附画面白框圈住的椅子扶手末端，第 8 次目标被遮挡、该次丢失属于预期；用户主观反馈本轮“框的位置抖得比较厉害”。用户提供的参考图为 1920x1440 JPEG、SHA-256 `a24ad95517cb319d5665ae113c90079fdcc30d508ca41c0438ec1d56171c45dc`，显示该目标尺寸小、局部纹理弱，附近有扶手和椅背强边缘。
- 完成后先核验 PID 路径；TERM 等待 5 秒仍未退出，只对 PID `7534` 执行 KILL，并确认无残留进程。冻结 stdout 为 41,059 bytes、SHA-256 `96e46cf3e19efb2e8836e927a2bf73bd9062b06287efc618a050151b0f917938`；stderr 为 1,977,824 bytes、SHA-256 `9abe8f10599b152287489870066ccbabb5d7ffcd8534eed5669ea3319550f714`。板端日志位于 `/app/nanotrack_c6a216f_temporal_scale_20261106/log/{stdout,stderr}.new-target-20261106.log`。冻结包在板端 `/tmp/nanotrack-c6a216f-new-target-20261106.tgz`、WSL `deployment_b827/nanotrack-c6a216f-new-target-20261106.tgz`，大小 322,326 bytes、SHA-256 均为 `352db3b62724eb08e1d266a328b26aee14641e32ead3f789fdf3917b125d8afe`；本地复核副本位于 `/tmp/nanotrack-c6a216f-new-target-analysis/`。
- 日志实际包含 12 次初始化和 2,637 个跟踪帧。第 1 段柜门把手只有 4 帧 accepted，随后进入 local/assisted/lost，lost 84 帧。按用户说明排除第 8 段遮挡；日志第 10 段另有一次独立失败，120 帧中仅 1 帧 accepted、lost 81 帧，frame 2078 起从 Weak 转为 Rejected，frame 2079 原始中心跳到约 `(1538.5,962.5)`、PSR `3.245`、中心残差 `2.028`，随后未恢复。若用户计数与日志初始化一一对应，这不是已声明的第 8 次遮挡，需要后续单独复核当时画面条件。
- 排除第 1、8、10 段后，其余九段小目标共 2,156 帧，`Reliable/Weak/Rejected=2107/24/25`、accepted 1,934；模式为 `TRACKING/UNCERTAIN=1934/222`，没有进入 local recovery 或 lost。大量 Reliable 帧仍处于 uncertain，符合双模板位置不一致触发确认而非质量阈值拒绝。
- 同一程序上一轮目标的最终框中心相邻位移 P50/P95/最大为 `3.61/10.77/23.77` 像素，高频二阶变化 P95 为 `14.55` 像素。本轮排除第 1、8、10 段后的对应位置指标约为 `6.0/20.25/46.62` 像素和 `29.83` 像素，均约翻倍。accepted 且模板选择可唯一判定的帧中，最终中心与被选观测中心差不超过 `0.71` 像素，证明观测位置抖动基本原样进入最终框。
- 两模板中心距离在本轮成功小目标段的 P50/P95/最大为 `7.19/24.52/44.28` 像素，上一轮为 `2.03/8.00/46.48` 像素；模板 IoU 低于当前 `0.30` agreement 门的比例由 `0.14%` 升到 `4.13%`。可识别的连续模板切换 257 次，切换帧中心位移 P95 为 `29.26` 像素；同模板连续帧仍有 `18.10` 像素，说明模板切换会放大抖动，但小目标自身定位峰噪声也是独立来源。accepted 连续帧中心跳变不小于 15 像素共有 276 次，上一轮只有 11 次。
- 尺度稳定修改仍按预期工作：排除第 1、8 段后，最终宽/高变化率为 `9.0%/7.7%`，单帧最大变化均为 1 像素，`48<->49` 往返为 0。因此本轮问题是中心位置而非宽高。源码也与日志一致：`stabilize_accepted_bbox()` 只对宽高做时间处理，中心直接取 `observation`；`accept_observation()` 将该框写入 motion/current，runtime 又把 accepted 最终框提交给 NanoTrack 下一帧使用。

### 诊断结论与边界

- 当前证据支持的根因是：新目标小且纹理/边缘歧义更强，anchor/recent 两模板定位中心明显分歧；现有控制器逐帧按质量/分数选择观测后，对 accepted 中心没有时间滤波或迟滞，所选峰值直接成为最终框并反馈给下一帧，所以用户看到明显位置抖动。PSR/peak-margin 对单张响应图的可靠性判断不能表达双模板中心分歧，继续降低或提高现有质量门都不是位置抖动的直接修复。
- 最小后续方向应保持现有尺度和质量参数不变，先为 accepted 中心增加基于 motion prediction 的单一时间稳定层，并用“交替位置噪声应抑制、真实匀速移动应缓慢跟随、non-accepted/恢复路径不错误推进”的主机失败测试约束；先处理选择后的共同输出可同时覆盖同模板噪声和模板切换放大，避免同时改模板选择和中心滤波而无法归因。未经用户明确确认，本节没有修改代码、配置、阈值或远程状态。
- 这是无位置真值的人工功能诊断，能够证明输出中心高频变化与用户观感一致，不能给出像素精度或断言第 8 次遮挡行为已正确实现。板上当前没有运行中的候选或正式程序。

## 2026-11-06 可见光 accepted 中心运动感知稳定层本地主机实现

- 时间：`2026-11-06T21:59:28+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；诊断后的源码基线为 `8972d6ff9badae9675f8eba7149eca5d8064900e`，设计提交为 `9a53c90`，计划提交为 `a10f389`，配置/证据契约提交为 `f44bb78`，中心状态估计提交为 `0fa4740`；遥测、运行时回归和本节记录随同一后续提交形成，准确提交号以本节所在 Git 提交为准。
- 用户确认的设计与实施计划分别为 `docs/superpowers/specs/2026-11-06-visible-center-state-estimation-design.md`（SHA-256 `d8b08618fe3d5ff91be003ae68ddcb8660a08833658a83d32d683ed0a70e5509`）和 `docs/superpowers/plans/2026-11-06-visible-center-state-estimation.md`（SHA-256 `6e339c8f6e46cf3a1405c1624ceb9b999505369bc6889fb35c922c8140a67dce`）。最终随包可见光配置 `rk3566/nanotrack_v3/config/visible-default.conf` SHA-256 为 `54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`。
- 保持可见光质量门 `reliable_psr/weak_psr=4.2/4.0`、peak margin `0.04/0.02`、双模板选择、恢复门、motion 参数以及既有尺度时间滤波全部不变。新增可见光有效设置 `accepted_center_smoothing_alpha=0.35` 和 `accepted_center_max_correction_ratio=0.25`；通用及红外兼容值为 `1.0/0.0`，其中零 ratio 表示不限制修正，故兼容配置仍精确输出所选原始中心。两个字段进入配置解析、合法性校验、identity、schema-9 session metadata 和板端证据校验；没有改变 tracking CSV 列或 schema 版本。
- 普通 accepted 帧现在以 `SearchPlan::motion_predicted_bbox` 中心为先验，计算所选原始观察中心的二维 innovation；先把 innovation 的欧氏长度限制为 `0.25 * sqrt(final_width * final_height)`，再以 `0.35` 融合，最后用既有 frame-safe centering helper 重建最终框。尺度仍由既有时间滤波独立产生。确认重捕帧不与丢失前预测混合，而是一次采用已确认原始中心并由该唯一最终框重置 motion。rejected、coast 和 abort 路径不产生 accepted 中心修正。
- 最终框仍是控制器当前状态、motion correction、runtime `commit_bbox()`、模板暂存、适配器输出和既有显示/控制路径的唯一共同框；没有引入“显示平滑但 NanoTrack 继续提交原始框”的双框。`ControllerOutput` 同时保留 selected 原始 bbox、原始 innovation、实际 correction 和是否触发限幅。accepted 帧新增 `DEBUG_EVENT event=center_filter`，逐帧同时输出 `raw_bbox`、`motion_bbox`、`innovation`、`correction`、`limited` 和 `final_bbox`，便于实机复测时判断网络/模板选择原始噪声是否仍存在，避免平滑掩盖根因。
- TDD 第一轮 RED：新增配置字段不存在，`test_controller_support.cpp` 编译明确报字段缺失；板端 schema 负例同时显示校验器错误放行 `missing_center_alpha`。最小契约实现后，`controller_support|tracking_log|verify_board_schema` 为 `3/3` 通过，随后完整 CTest `18/18` 通过。
- TDD 第二轮 RED：中心诊断字段尚不存在，`test_long_term_controller.cpp` 编译失败。最小实现后，聚焦测试覆盖并通过：`1.0/0.0` 精确兼容、交替 40 像素原始跳变的最终单帧位移小于 10 像素、精确/略超限幅边界、对角限幅保持方向、持续同向移动逐帧推进、1 像素目标有限性、画面边缘、rejected/abort 隔离和带陈旧速度的确认重捕原始中心重置。
- TDD 第三轮 RED：运行时最终框提交回归已经通过，但 `debug_telemetry` 因不存在 `center_filter` 事件失败；这符合运行时提交路径本身未改、只新增集成回归的边界。加入 accepted-only 遥测后，`debug_telemetry|long_term_runtime` 为 `2/2` 通过。最终实际执行 `cmake --build /tmp/nanotrack-visible-center-state-host -j4`、`ctest --test-dir /tmp/nanotrack-visible-center-state-host --output-on-failure` 和 `git diff --check`，结果 CTest `18/18` 通过、零失败，格式检查无输出。

### 证据边界与下一步

- 本节只证明 RKNN-independent 主机上的配置契约、二维限幅公式、兼容行为、恢复/失败隔离、单一最终框提交和可审计遥测。没有写入 WSL，没有执行 A6 交叉编译，没有生成或部署新二进制/配置，没有连接吊舱，也没有停止或启动任何远程进程。
- 因此当前不能声明小目标框位置抖动已经在吊舱上改善，也不能凭主机测试断言跟踪精度、响应延迟或快速真实运动表现合格。下一步只有在用户另行明确授权后，才能按准确源码提交和配置哈希交叉编译、隔离部署，并由人使用同目标复测；应同时保留 `center_filter` 原始/最终日志以量化 P50/P95 位移、限幅比例和真实运动滞后。
- 本轮只修改本任务拥有的 `docs/progress/cross-compile.md`，没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`；公共 handoff 和真实吊舱人工验收边界保持不变。

## 2026-11-06 accepted 中心稳定层 A6 编译与吊舱实测

- 时间：`2026-11-06T22:27:00+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；生产输入提交：`216d88c558a0c2f2812620ee5e32c6dbd7d20761`。操作前工作树干净。同步到 WSL `ai_alg/nanotrack/` 并逐一核对的生产输入为：`controller_config.hpp` `d0c95e971c32880dda91dba14948eac9e98dd87d37bae8d7cb1f2b758a9eff9d`、`long_term_controller.hpp` `d515ce34c8e109c7eec324989fee3048d7b6c78a243c21832e239322eecdc8f9`、`tracking_log.hpp` `9956d7c6913d2afa70dbe08d7e6cfb9b2cb2018503a82d935f34f68d28b22791`、`controller_config.cpp` `95aad4617adadf1308a2319edeaf5065f3ce864a91edd16f968748a0d1364f6e`、`long_term_controller.cpp` `369c4dab97d81604b80e5ee342c643ab6e80dbf7b2d4db3b4e32b447466cda06`、`tracking_log.cpp` `1201f87910150b1dea9a12c017273316971123b362db0e90652c2fbd905e4995` 和 `visible-default.conf` `54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`。写入前备份位于 `ai_alg/backup-before-center-216d88c-20261106/`。
- 实际执行 `BUILD_JOBS=4 ./run.sh --platform A6`，退出码为 `0`。构建日志 `deployment_b827/build-A6-center-216d88c.log` 为 2,525 bytes、SHA-256 `377abb4ce18fdbee0d3bdc1a2f128297eb728df69fa5197e9beee8c94fce63d4`。`build_A6/viewlink_app` 为 ARM aarch64 ELF、34,907,504 bytes、SHA-256 `78608bea1c9dfcb4151331c50c4c8cca497e04fd6ddc9c671bd7017087c600e5`；`build_A6/ai_alg/libAI.a` 为 614,606 bytes、SHA-256 `e075f6ca90956f849a24532333bbb481c4f9791214a93f33daf5107b8b5b16a7`。程序字符串包含 `accepted_center_smoothing_alpha` 和 `accepted_center_max_correction_ratio`。
- 候选只部署到 `/app/nanotrack_216d88c_center_state_20261106/bin/viewlink_app`，板端程序和配置哈希与 WSL 一致。共享测试配置原版本备份为候选目录 `config/visible-default.pre-216d88c.conf`，SHA-256 `dbd412b7df5998fb52b3faa55327754322bb5fcd8a7bdf7c4c0d44127c8871f6`；测试时共享配置更新为 `54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`。受保护的 `/app/bin/viewlink_app` 始终保持 SHA-256 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。
- 隔离候选以 PID `17914` 启动；`/proc/17914/exe` 哈希与候选一致，RTSP `554` 由该 PID 监听。三个 NanoTrack RKNN 与 VisDrone9 RKNN 均记录 API `1.6.0 (9a7b5d24c@2023-12-13T17:31:11)`、driver `0.9.3` 并完成初始化。用户报告测试完成后再次核验 PID 路径；TERM 等待 10 秒仍未退出，只对 PID `17914` 执行 KILL，并确认无 `viewlink_app` 或 `app_watchdog` 残留。
- 冻结 stdout 为 32,867 bytes、SHA-256 `f1d5a077b64a9c1e6a785181446f8d7c327c4546334a59627731290f6b2cecb1`；stderr 为 2,262,022 bytes、SHA-256 `a6abd5b4c434e99c7ceefc76e69fa854c9a95eb0926ed28060a173ab1bd5aae5`。板端日志位于 `/app/nanotrack_216d88c_center_state_20261106/log/`。含日志、实际配置和旧配置副本的冻结包在板端 `/tmp/nanotrack-216d88c-center-test-20261106.tgz`、WSL `deployment_b827/nanotrack-216d88c-center-test-20261106.tgz` 和本地 `/tmp/nanotrack-216d88c-center-analysis/` 均为 382,890 bytes、SHA-256 `a3e19a3176ffbdb397c90325ef1ab429de1ad0787cdc22a2b990da785ba1a7fe`。

### 十二次点选的中心、质量和恢复结果

- 日志实际包含 12 次初始化和 3,017 个 `DO_TRACK` 帧。`Reliable/Weak/Rejected=2951/40/26`，accepted 2,617；模式为 `TRACKING/UNCERTAIN/LOCAL_RECOVERY=2617/382/18`，没有 assisted recovery、lost 或 occlusion hold，最长连续未接受为 7 帧。全部十二段均重新进入 tracking，但这是无位置真值的功能日志，不能据此证明像素精度或长期吊舱验收通过。
- 连续 accepted 帧中，最终中心相邻位移 P50/P95/最大为 `5.00/7.50/11.72` 像素；上一轮未加中心稳定层的非同步对照为 `6.95/20.62/46.62` 像素。该结果直接证明平滑在连续 accepted 状态内大幅压低了尖峰；但两轮输入和吊舱轨迹未逐帧同步，不能把差值解释为精度提升。
- 当前仍有 400 个 non-accepted 帧，其中 334 帧本身仍是 Reliable。两模板 IoU 低于 `0.30` 的比例为 300/3,017，即 `9.9%`；在 334 个 Reliable-but-not-accepted 帧中有 198 个低于该门，即 `59.3%`，两模板中心距离 P50/P95/最大为 `27.7/41.1/126.1` 像素。故本轮大量 uncertain/确认不是 PSR `4.2/4.0` 过高，而主要与 anchor/recent 位置分歧及其后续确认状态有关。
- 关键剩余问题是 `reacquired` 语义过宽：源码在任一 non-accepted 帧后设置 `loss_start_ms_`，之后确认接受即 `reacquired=true`；中心稳定层对所有该类帧均按设计以 alpha `1.0` 绕过限幅和平滑。日志中共有 275 次这种恢复接受，占全部跟踪帧 `9.1%`，其中 189 次只经历 1 个 non-accepted 帧、70 次只经历 2 个。恢复接受跳变 P50/P95/最大为 `21.10/36.12/45.79` 像素；203/275 超过 10 像素，186/275 超过 15 像素。反之，2,331 个连续 accepted 修正相对 motion prediction 的 P95 仅 `5.83` 像素。也就是说，当前高频常态噪声已被压住，但短暂 uncertain 后周期性直接贴回原始中心，形成新的显著跳点。
- 连续 accepted 帧所选观察中心与最终中心的距离 P50/P95/最大为 `7.57/36.03/57.72` 像素；按最终框面积计算，2,331 帧中有 1,000 帧即 `42.9%` 的观察创新超过名义 `0.25*sqrt(area)` 上限。说明固定 `0.35/0.25` 在吊舱持续缓慢运动时经常进入限幅，可能积累跟随滞后；该现象与本轮两模板低 IoU 和确认次数同时上升相关，但非同步测试不足以证明因果。
- 尺度路径没有回归：最终宽度变化 289/3,005，即 `9.6%`，高度变化 234/3,005，即 `7.8%`，宽高单帧最大变化均为 1 像素。全部诊断仍为中心控制框 `control_err=(0,0)`；本轮分析针对的是内部真实/最终跟踪框，不是已经固定到画面中心的伺服控制框。

### 诊断结论与下一步

- 本轮不支持继续调低 PSR 或 peak-margin。直接问题不是网络每帧都坏，也不是尺度再次抖动，而是“双模板位置分歧触发短暂 uncertain”与“所有确认恢复帧都无条件绕过中心稳定层”组合后，约每十一帧出现一次恢复跳变。中心平滑没有掩盖原始问题：原始双模板分歧仍完整保留在 `AI_TRACK_OBS`，并且日志已经定位到稳定层在哪类状态失效。
- 最小后续方向应先拆分短暂确认恢复与真正重捕获：1--2 帧 uncertain 后的可靠确认继续走受限中心修正，只有 detector/遮挡确认、local/assisted recovery 或明确长间隔恢复才一次采用原始中心。其次再用连续同向创新的时间证据增加追赶速度，避免简单整体提高 alpha 后重新放大静止目标噪声。两项应分开做失败测试和单变量实机验证。
- A6 生产适配层没有编入主机 `DebugTelemetry` 的 `center_filter` 事件，因此板端日志没有直接输出 `limited` 标志；本轮通过 `AI_TRACK_DIAG` 与两个 `AI_TRACK_OBS` 的指标匹配重建 selected 观察并完成统计。这不影响上述跳变证据，但后续若修改状态语义，应把 selected raw、实际 correction、limited 和 `reacquired` 原因直接加入生产诊断，减少离线推断。
- 本轮没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`。共享测试配置仍是本轮候选配置，但板上没有运行中的正式或候选程序；正式 `/app/bin/viewlink_app` 未替换。真实吊舱体验仍只能由人验收。

## 2026-11-06 短暂 uncertain 与真正重捕获分流的本地主机实现

- 时间：`2026-11-06T22:48:44+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；实施基线为 `db5ee1cb26d101bcd343d54403c0e8d32c35204e`，第一阶段行为提交为 `b38731c3e5733b7a7fdaff7dd66a0cc3b31bb997`，路径遥测和本节记录随下一提交形成。
- 保持可见光中心参数 `accepted_center_smoothing_alpha=0.35`、`accepted_center_max_correction_ratio=0.25` 以及质量、模板、尺度、恢复时间、detector 和伺服参数全部不变。普通 direct accepted 行为不变；在 `kTracking`/`kUncertain` 中完成的两帧确认现在标为短确认，继续使用尺度历史、受限中心融合和 `motion_.correct()`，不再把中心直接贴回原始观察。只有 `kLocalRecovery`、`kAssistedRecovery`、`kLost`、detector 确认及遮挡 probe 确认仍标为真正重捕获，并保留原始中心、尺度证据重置和 motion reinitialize。
- 新增 `AcceptedObservationPath`，将 accepted 输出区分为 `direct`、`short_confirmation`、`local_or_deeper_recovery`、`detector_recovery` 和 `occlusion_probe_recovery`。主机 `center_filter` 遥测新增 `acceptance_path` 与 `reacquired`，同时保留 raw/motion/innovation/correction/limited/final 字段。短 coast 配置暴露出一个既有状态耦合：若短确认不再走重捕获分支，过期 coast latch 会阻止以后重新触发遮挡 coast；现已让任一 accepted 路径关闭过期 coast 临时状态，而只有真正重捕获才重置遮挡证据和 motion。
- TDD RED 先在一帧 gap 后确认用例中复现旧实现的 `reacquired=true` 和原始中心跳变；最小分类改动后 `long_term_controller|long_term_runtime` 为 `2/2` 通过，形成提交 `b38731c`。路径测试随后因 enum/输出字段不存在按预期编译失败；实现五类路径和遥测后聚焦测试 `3/3` 通过。第一次完整回归为 `17/18`，唯一失败是旧 replay 仍把短 gap 和一帧 coast 结束后的确认断言为 motion reinitialize；按新语义更新断言并修复过期 coast latch 后，`long_term_controller|long_term_runtime|debug_telemetry|long_term_replay` 为 `4/4` 通过。
- 最终实际执行 `cmake --build /tmp/nanotrack-visible-center-state-host -j4`、`ctest --test-dir /tmp/nanotrack-visible-center-state-host --output-on-failure` 和 `git diff --check`；结果 CTest `18/18` 通过、零失败，格式检查无输出。测试覆盖 direct、短确认、local-or-deeper、detector、遮挡 probe 五类输出，短确认后的下一帧恢复 direct，以及短 coast 结束后仍可重新触发新的 coast。

### 证据边界与下一步

- 本节只证明 RKNN-independent 主机控制器语义、运行时最终框提交、回放状态和调试遥测。没有写入 WSL，没有执行新的 A6 交叉编译，没有生成或部署新的吊舱程序/配置，也没有启动或停止远程进程；因此不能据此宣称小目标框抖动已在吊舱上改善。
- 下一步应在额度充足并获得用户明确授权后，以最终准确提交同步生产输入、交叉编译并隔离部署，再由人使用同一小目标复测。生产 `AI_TRACK_DIAG` 适配层还需在 A6 集成时加入 acceptance path、reacquired、selected raw center、实际 correction 和 limited，才能直接量化短确认跳点是否消失。
- 本轮只修改本任务拥有的 `docs/progress/cross-compile.md`，没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`；真实吊舱验收仍只能由人报告。

## 2026-11-07 选择性中心恢复吊舱复测与真实 `rect[0]` 候选

- 时间：`2026-11-07T09:06:11+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；生产控制器输入提交为 `f5023b38b27911ad2d68d3ade2b1ef07670cdd8a`，操作前工作树干净。公共 handoff 仍为 unavailable，本节是用户明确授权的诊断候选实测，不是正式交付。
- 首轮只同步 `long_term_controller.hpp`、`long_term_controller.cpp` 和增加生产诊断的外部 `native-lib_impl.cpp`；同步包 `/tmp/nanotrack-f5023b3-production.tgz` 为 16,773 bytes、SHA-256 `fde286d6197d808be3447bd41550dc1dd9d01b84c7a49ad82353857ea7454ebc`。三文件 WSL 落盘哈希分别为 `917a60627b9fc4da801ff8e3af40d8c06fdbf3e0b36c5bda2ca58611f5f1b565`、`b9a1d875f4fae6d386c0c88da805dc338692f04454f2bb7dcf7846af91a57e2a`、`074fbb275cdc00b6a338498b226a8a2a2584b9fc507137a222a268a25258bd4f`；写入前备份位于 `ai_alg/backup-before-selective-f5023b3-20261107/`。
- 第一次实际执行 `BUILD_JOBS=4 ./run.sh --platform A6` 退出码 `0`。构建日志 `deployment_b827/build-A6-selective-f5023b3.log` 为 2,525 bytes、SHA-256 `21b93297982dd9a338f998d6a5237888a8685ff8e128fbbda87e013dadb07c9d`；`viewlink_app` 为 34,907,536 bytes、SHA-256 `2f4b504e1f766ee43d1233cc7952db14dd17f516a5c6d0500bb5e2a7c4424253`，`libAI.a` 为 615,458 bytes、SHA-256 `c36bfe213768f1fe5cbcfbae2f140eff1c821c339150c646dd2be5a1144cb580`。程序字符串包含五类 `acceptance_path`、`reacquired`、selected raw center、innovation/correction 和 limited。
- 候选隔离部署到 `/app/nanotrack_f5023b3_selective_center_20261107/`，板端程序哈希与 WSL 一致；配置仍为 `54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`。启动 PID `2854`，三个 NanoTrack 模型和 VisDrone9 detector 均记录 API `1.6.0`、driver `0.9.3` 并完成加载，RTSP 客户端完成 OPTIONS/DESCRIBE/SETUP。用户完成人工点选并反馈“已经基本可以”。停止前复核 `/proc/2854/exe` 和哈希；TERM 等待 10 秒未退出后只对该 PID 执行 KILL，随后无 `viewlink_app` 或 watchdog 残留。
- 冻结 stdout/stderr 分别为 24,675/436,640 bytes，SHA-256 为 `672b6e8ed6c5b7e196e4d3d999ccb60d36691dda999d128c9e0a2784caa11fd0` / `58fb096f3c21857bf55d225887be6bea53a9cc2b1bb998125a158fd916431fcd`。日志包在板端 `/tmp/nanotrack-f5023b3-selective-test-20261107.tgz`、WSL `deployment_b827/` 和本地 `/tmp/` 均为 74,177 bytes、SHA-256 `8337b74a6e94e674778a606c67c888bf6cff9d3893342cdb24f3a361fda9885e`。
- 日志包含 3 次初始化、497 个跟踪帧；Reliable/Weak/Rejected=`469/10/18`，accepted=`402`，模式只有 TRACKING/UNCERTAIN=`402/95`。66 次 accepted 为 `short_confirmation`，其余 336 次为 direct；没有 local-or-deeper、detector、occlusion-probe 或任何 `reacquired=1`。最长 non-accepted 连续段只有 2 帧。
- 短确认最终中心跳变 P50/P95/最大为 `5.00/6.40/7.21` 像素，而相应原始观察相对上一最终框仍为 `9.19/18.21/22.64` 像素；短确认实际 correction 为 `2.35/5.57/5.60` 像素，10/66 次触发限幅。旧实现上一轮恢复接受跳变为 `21.10/36.12/45.79` 像素，虽非同步同输入对照，但本轮直接诊断证明短确认不再把原始跳变直接写入最终框。连续 direct accepted 位移为 `3.61/7.07/10.31` 像素；宽高连续变化最大仍各为 1 像素。第 3 段 accepted 仅 41/81，说明模板/质量确认频繁仍存在，但没有进入更深恢复或产生旧式重置跳点。
- 用户随后明确要求将 `rect[0]` 改为真实跟踪值并保留原中心赋值行为为注释。外部生产适配层在初始化和普通帧分别保留 `// info->track_box_result.rect[0] = control_rect;`、`// info.track_box_result.rect[0] = control_rect;`，新赋值分别为 `initial_rect`、`final_box`。诊断 `control/control_err` 同步改为实际 emitted `rect[0]`，另加 `legacy_center` 对照，避免继续打印虚假零误差。静态要求测试先在旧文件失败，修改后通过；最终适配层 SHA-256 为 `6cc6261a9a82d93ef571e790f2793a7d6a2a7258765c52b8478a2acb24bcb79d`，旧版本备份于 `ai_alg/backup-before-real-rect0-f5023b3-20261107/`。
- 第二次 A6 构建退出码 `0`；日志 `deployment_b827/build-A6-rect0-real-f5023b3.log` 为 2,525 bytes、SHA-256 `ee5b04aac096068bd11ad350c8f6199f6a882936799374d630deeb38c67cb9fd`。真实 `rect[0]` 候选 `viewlink_app` 为 34,907,536 bytes、SHA-256 `221c00e32ed0b59f4ea4c9e27b122dd43248cb9d7147ede2823f412dd77725ad`；`libAI.a` 为 615,618 bytes、SHA-256 `d7d8bbb91228babc0efe01b846e4433f53eafad65081e55ab8e0f54ee1205941`。程序字符串确认同时包含真实 control 诊断和 `legacy_center`。
- 新程序只暂存到 `/app/nanotrack_f5023b3_real_rect0_20261107/bin/viewlink_app`，板端哈希与 WSL 一致；随附配置哈希仍为 `54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`。受保护的 `/app/bin/viewlink_app` 仍为 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。真实 `rect[0]` 会驱动物理吊舱，本节按安全边界没有启动该新候选，等待用户确认现场已准备好。

### 证据边界

- 本节实测支持“选择性短确认显著消除了旧式重置跳点”，并有用户“基本可以”的人工观感；没有位置真值，不能据此声明精度、长期稳定或吊舱整体验收通过。真实 `rect[0]` 候选目前只有静态要求测试、A6 编译和板端哈希证据，尚无启动、模型加载或物理控制测试证据。
- 本轮没有修改协调对话拥有的 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或开发板任务拥有的 `docs/progress/board-validation.md`。正式程序未覆盖，板端当前没有运行中的候选或 watchdog。

## 2026-11-07 WSL 生产源码自助修改指南

- 时间：`2026-11-07T09:21:53+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；输入 HEAD 为 `5dbeffecbe15b8a67ca817cfdabfe0697ec0596b`，开始时工作树干净。
- 新增 `docs/wsl-production-source-guide.md`，依据 WSL `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker` 的实际文件、生产 CMake 清单、函数位置和 SHA-256 编写。指南覆盖当前编辑入口、关键功能到源码的映射、配置/模型路径、A6 编译流程、输出字段和物理控制安全边界。
- 只读核对确认 WSL 工程不是 Git 仓库；当前生产适配层、控制配置、控制器、NanoTrack 源码和最新 A6 程序哈希分别为 `6cc6261a9a82d93ef571e790f2793a7d6a2a7258765c52b8478a2acb24bcb79d`、`54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`、`b9a1d875f4fae6d386c0c88da805dc338692f04454f2bb7dcf7846af91a57e2a`、`b6c5da83c280a823111a4116be728ff7e9ac6e673ccffd75116faa4280dcce8c` 和 `221c00e32ed0b59f4ea4c9e27b122dd43248cb9d7147ede2823f412dd77725ad`。
- `deployment_b827/` 被确认是混合历史目录：其 `bin/viewlink_app` 哈希为 `80554ffe9bde5c0ea0a729c56902d657d548214018eee84a445f3203c22f4692`，不是当前 `build_A6/viewlink_app`；其 `config/visible-default.conf` 也缺少两个最新中心平滑字段。指南明确禁止把该目录或任何 `backup-*` 当作最新源码/程序。
- 本轮只编写文档，没有修改 WSL 源码、配置或二进制，没有执行新的交叉编译、板端部署或远程进程操作，也没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`。

## 2026-11-07 真实 `rect[0]` 吊舱闭环复测

- 时间：`2026-11-07T10:26:35+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；输入 HEAD 为 `b75deac6f1601b56e701a502093a4bd0dbc053ef`，开始时工作树干净。本轮没有修改源码、配置或二进制。
- 启动前确认板端无 `viewlink_app`，并复核隔离候选 `/app/nanotrack_f5023b3_real_rect0_20261107/bin/viewlink_app` SHA-256 为 `221c00e32ed0b59f4ea4c9e27b122dd43248cb9d7147ede2823f412dd77725ad`；受保护的 `/app/bin/viewlink_app` 仍为 `a60b61a34cdaf0b43d27726a5ce311e9e995a8d34bb874657c944eabd86fb357`。运行配置 `/app/nanotrack_b827_candidate/config/visible-default.conf` 为 `54dcc973feed11ad3e9e7838c8f35e86b0d587d5aa143863a625c849fa5dae19`。
- 实际启动 PID `7996`，`/proc/7996/exe` 路径和哈希均与候选一致；三个 NanoTrack 模型和 VisDrone9 detector 均记录 RKNN API `1.6.0`、driver `0.9.3` 并完成加载，RTSP 客户端完成 OPTIONS/DESCRIBE/SETUP。用户点选静止目标并报告吊舱开始移动但框未锁住目标。
- 日志记录 5 次初始化和 83 个跟踪帧。五段 accepted/总帧分别为 `6/14`、`3/17`、`8/19`、`7/18`、`7/15`；合计 Reliable/Weak/Rejected=`34/5/44`，accepted/control_valid=`31/31`，52/83（62.7%）帧 `control_valid=0`。每段只在最初约 3–8 个接受帧后进入 UNCERTAIN/LOCAL，最长连续未接受分别为 `6/10/11/11/8` 帧，说明现象可重复，不是单次误点。
- 五次初始化的真实控制误差约为 `x=-391..-425`、`y=-218..-224`；各段结束时仍约为 `x=-384..-410`、`y=-193..-216`，伺服看到的误差没有随吊舱运动明显收敛。所有 52 个 `control_valid=0` 帧仍向 `rect[0]` 写入非中心的预测/最终框，当前 C ABI 没有把控制有效性传给宿主，因此宿主没有可见的停止条件。
- 接受帧的观测创新 P50/P95/最大为 `10.27/33.43/45.84` 像素；除一次真正重捕外，最终中心 correction 最大只有 `5.60` 像素，31 个接受帧中 9 次触发限幅。配置 `accepted_center_max_correction_ratio=0.25`、`accepted_center_smoothing_alpha=0.35` 对 64×64 框恰好给出约 `64×0.25×0.35=5.6` 像素/帧的最大普通修正。所有帧 raw-final 中心差 P50/P95/最大为 `24.05/100.33/151.61` 像素。
- 源码链路确认 `stabilize_accepted_center()` 产生的慢速平滑 `output.bbox` 同时被 `tracker_.commit_bbox(result.output.bbox)` 回写为下一帧 NanoTrack 搜索状态，并由 adapter 写入真实 `rect[0]`。因此吊舱造成的快速画面位移远大于状态修正速度时，搜索中心逐帧落后；PSR 从初始约 `5.8–7.3` 下降到 `2–3`，随后拒绝观测，而非中心 `rect[0]` 又继续驱动吊舱，形成闭环正反馈。当前证据不支持把根因归为单纯阈值不合适或网络无法识别静止目标。
- 冻结 stdout/stderr 分别为 24,675/81,345 bytes，SHA-256 为 `2467f55f57fa58d7b6cd7449cb96c75f3cb0058569317aa53e2bfafce7e3036c` / `505b9961d17712cb752c3545225b6177a75e912ba3db8e742390e073e462634c`。日志包位于板端和 WSL `/tmp/nanotrack-real-rect0-test-20261107-1019.tgz`，本地同名 `/tmp` 文件为 16,280 bytes、SHA-256 `735dadf96f0675cc1fd508c437c482d29a6644d80bcaaa86b5d187b39ff65f03`。
- 停止前复核 PID 对应的精确程序路径和哈希；TERM 等待 10 秒未退出后只对 PID `7996` 执行 KILL，随后确认板端无 `viewlink_app`。下一步应先设计并验证“内部跟踪状态、显示平滑框、伺服控制框”三者解耦，以及 `control_valid=0` 时的明确零速/中心控制语义；未经用户确认不修改源码或再次运行吊舱。

### 证据边界

- 本轮证明当前平滑和控制复用会在真实吊舱闭环下稳定复现失锁，并证明真实 `rect[0]` 会触发吊舱运动；没有宿主 yaw/pitch 命令日志，不能仅凭算法日志裁定宿主速度增益、PID 或设备侧命令是否还有独立问题。
- 真实目标在世界坐标中静止，但相机由吊舱驱动，因此图像中的目标不是静止的。初始高质量响应表明网络能够定位该目标；后续低质量是快速画面运动、慢速状态回写和持续控制共同作用下的结果，不能外推为网络在所有动态场景下均无问题。
- 本轮没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`，没有覆盖正式程序，也不构成真实吊舱验收通过。

## 2026-11-07 跟踪、显示与 `rect[0]` 状态解耦及 A6 编译

- 时间：`2026-11-07T19:58:23+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`；实现提交为 `e03c0053181c2f9ca17bbdf613249753a17b3735`，本节记录随下一提交形成。开始时任务工作树和主工作树均干净；任务分支相对 `main` 多 62 个提交，`main` 另有独立阈值提交 `bc047461545ae0efba2abf81d7eb924dd1a1290c`，未执行重置或覆盖。
- 用户在 WSL 手工实现了 `tracking_bbox/display_bbox/control_bbox` 初稿。只读复核确认其控制器和运行时方向正确，但生产 `native-lib_impl.cpp` 仍把 `rect[0]` 写成旧的 `output.bbox`，且初稿让显示平滑继续引用快速 tracking motion prediction；交替 40 像素测试实测显示框在约 `87.9/112.0` 中心间反向摆动，单帧约 24 像素，故未直接把该副本作为完成证据。
- 最终控制器把 `tracking_bbox` 定义为所选真实观察中心加既有稳定宽高，写入 `current_bbox_`、motion correction/reinitialize、NanoTrack `commit_bbox()` 和 recent-template staging；`display_bbox` 使用独立持久状态继续执行 `0.35/0.25` 中心平滑，兼容字段 `bbox` 等于 `display_bbox`；`control_bbox` 当前等于 `tracking_bbox`。质量阈值、尺度参数、模型和 detector 行为均未修改。
- 用户随后明确要求当前 `rect[0]` 始终输出真实跟踪框。最终外部生产适配层普通帧明确执行 `info.track_box_result.rect[0] = tracking_box`，不按 `control_valid` 改写为中心框；`control_valid` 只保留为诊断。`rect[1]` 和 `rect_show` 使用 `display_bbox`。旧中心赋值保留为注释 `// info.track_box_result.rect[0] = legacy_center_rect;`；初始化帧继续输出真实 `initial_rect`，其旧中心赋值也继续以注释保留。
- TDD RED 在本地未实现树上编译失败，明确报告 `ControllerOutput` 缺少三个新字段。最小实现第一次运行时，`long_term_controller` 暴露上述显示框反向摆动，`long_term_runtime` 的测试夹具因持续 10 像素位移在第 13 帧越界；依据实际中心日志加入独立显示状态，并将夹具改为仍可区分两框但不会越界的 2 像素持续创新。最终聚焦 `long_term_controller|long_term_runtime` 为 `2/2` 通过；完整 RKNN-independent 构建及 CTest 为 `18/18` 通过，零失败。
- WSL 工程 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker` 不是 Git 仓库。写入前四文件备份位于 `ai_alg/backup-before-bbox-split-e03c005-20261107/`；备份哈希分别为：头文件 `a81c5560621214bd2446fe542f475bb0fb06dec7bea6dc40ca3ed39e29487ca1`、控制器 `c3f0b01734e0594a2cc928ad1f256679d29054437f599cb4a561f30084303c1a`、运行时 `70583e8230660543278614edc56b641c97abbe011b5742916fa419a420370478`、适配层 `48e8fa203adc277199b07adb91da3163fcd5171e746c296cb3be80e49b5b54ea`。
- Git 精确源码同步到 WSL 后逐文件 SHA-256 一致：`long_term_controller.hpp` `1060735b7a59701381932be0be2cb21ae9841123a27cbe28946b8b726037fb04`、`long_term_controller.cpp` `422f3e0dfecefe7e6adf00bf96b8b73704518e022a892529dfdec33badf2347f`、`long_term_runtime.cpp` `a2f4adae0c7940dfbce3403562d1a01c01841523bff961486ea7fbf7df74d5c4`；最终外部 `native-lib_impl.cpp` SHA-256 为 `6270159723281f05da6202b5fff3ad638805fcf18ad5f42e58b4d6d3fb51a47d`。
- 在 WSL 实际执行 `BUILD_JOBS=4 ./run.sh --platform A6`，退出码 `0`；控制器、运行时和生产适配层均重新编译，`libAI.a` 和 `viewlink_app` 链接成功。`build_A6/viewlink_app` 为 ARM aarch64 ELF、34,907,536 bytes、SHA-256 `e6bdce97d1b29d44331ade503e4a78b07b718b83ca0b018f5ac41e2894de0a0f`；`build_A6/ai_alg/libAI.a` 为 615,770 bytes、SHA-256 `57dd57fd01f06590f5d1ce14f5ad3255c0871a64acad77b2d8251ed53262f7c7`。构建仅出现既有 `centered_control_box` 模板内部未使用 `frame_width/frame_height` 的警告，无编译或链接错误。

### 证据边界

- 本节证明主机逻辑回归、Git/WSL 精确源码身份和 A6 交叉编译成功；没有部署新程序，没有启动或停止开发板/吊舱进程，也没有证明真实吊舱已经锁定目标。
- 按用户明确要求，`control_valid=false` 时 `rect[0]` 仍会输出运动预测 tracking box，并可能继续驱动吊舱。这是当前选定接口语义，不应误解为控制安全门已经传递到宿主。
- 本轮只修改本任务拥有的 `docs/progress/cross-compile.md`，没有修改 `docs/progress/STATUS.md`、`docs/progress/integration-contract.yaml` 或 `docs/progress/board-validation.md`；公共 handoff 和真实吊舱人工验收边界保持不变。

### 主线集成

- 用户明确要求把最近修改合入 `main`。本地 `main@bc047461545ae0efba2abf81d7eb924dd1a1290c` 与任务分支 `47b4d38433145fe7c558cd10d72496769b0c2de5` 合并为 `99d3d1b61ca6b915905425892afb66dff6730167`；两个父提交均保留。四个冲突均来自 `4.5/4.5` 阈值提交在两条历史中的重复及任务分支后续演进，解决结果逐文件与任务分支一致，保留后续实测形成的 `reliable_psr=4.2`、`weak_psr=4.0`、peak margin `0.04/0.02` 和全部尺度/中心稳定参数。
- 合并提交形成后，在 `main` 上重新执行完整 RKNN-independent CTest，结果 `18/18` 通过、零失败；`git diff --check` 无输出，任务分支已被 `main` 包含。该结果不替代 A6 模型加载、板端运行或真实吊舱人工测试。

## 2026-11-08 统一非训练测试数据契约同步

- 时间：`2026-11-08T22:06:07+08:00`；分支/工作树：`codex/cross-compile-main-b827` / `/home/u20/single-object-tracking/.worktrees/cross-compile-main-b827`。开始时工作树干净，任务分支由 `47b4d38433145fe7c558cd10d72496769b0c2de5` 以 fast-forward 同步到 `main@9d0085f63e5e332db2142bfff71bfcef5f20b8c7`。
- 只读消费了该提交的 `docs/progress/STATUS.md` 和 `docs/progress/integration-contract.yaml`，SHA-256 分别为 `a9cc25901727e8be2e5f767dd1a65b7707ef808e0fd697ee83e6f9476738cb91` 和 `cd9137fdf15618cd70eb87e8231e48b57f16d2caf5733d00c6761b63b8159fdb`。公共契约仍为 `development_board_validation.latest_handoff.available=false`，本节没有取得新的协调者批准生产输入，也没有执行交叉编译。
- 纯交叉编译/链接检查不要求视频。以后若对交叉编译产物执行新增运行冒烟、板端/生产版本一致性检查或算法回归，只允许使用统一数据集 `occ_video_1`；`sot-v1.mp4` 和 `girl_dance.mp4` 不得产生新的非训练算法证据，既有历史记录保持原样。
- 数据集只存在于契约指定的宿主路径 `/home/u20/single-object-tracking/data/occ_video_1`，没有复制到本任务工作树。实际只读核验结果如下：

| 输入 | 实际宿主路径 | SHA-256 / 观察结果 |
| --- | --- | --- |
| 视频 | `/home/u20/single-object-tracking/data/occ_video_1/1.mp4` | `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d` |
| 标注元数据 | `/home/u20/single-object-tracking/data/occ_video_1/annotation_metadata.json` | `5641650435a1980694f982cf1fa6715ba959b1515938cee383c8db8ec4aeb076` |
| 遮挡事件 | `/home/u20/single-object-tracking/data/occ_video_1/occlusion_events.json` | `a43f016c96b34c8a0ec6125dcb944ba4fa07a79d99a46ce696bbb29841ded256` |
| 标注状态 | `/home/u20/single-object-tracking/data/occ_video_1/annotation_status.csv` | `e44fd23514d6871e72d628ad4843fc90bb4246f306322ee297c8a2aa75818036` |
| 标签清单 | `/home/u20/single-object-tracking/data/occ_video_1/labels.sha256` | `9ec01854884126350f93e1af3a4aee002d38ce7c2d50c71c78de0f1a8dc0a648` |
| 标签目录 | `/home/u20/single-object-tracking/data/occ_video_1/labels` | 271 个文件；`sha256sum -c labels.sha256` 全部通过 |

### Handoff

- 本轮实际消费路径仅为宿主 `/home/u20/single-object-tracking/data/occ_video_1`，消费动作仅限上述文件和标签清单的只读哈希核验；没有解码视频、运行算法或形成新回归结论。
- 目标环境消费路径为 `null`：本轮没有把数据复制到 WSL、RK3566 板端或生产吊舱，也没有运行交叉编译产物冒烟或版本一致性检查。将来执行这些检查时，必须记录实际目标路径，并在目标环境重新核对视频、元数据、遮挡事件、标注状态和标签清单哈希后才可运行。
- 数据集只覆盖一个短时、可见光、整车目标和一次行人经过遮挡的片段；不能据此证明跨场景、长时、红外或真实吊舱验收。真实吊舱部署和测试仍只能由人完成。
