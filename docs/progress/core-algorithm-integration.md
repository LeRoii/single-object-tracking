# 核心算法集成与源码交付

时间：2026-12-11T21:29:16+08:00。
分支 `codex/core-continuity-main`；工作树 `/home/u20/.codex/worktrees/core-continuity-main/single-object-tracking`。
基线 `main@2456e2876713e7b39a6991eab378b48d1bdeec2b`，已创建 annotated tag `v0` 指向该基线。
本条记录随实现提交；结果提交可由 `git log -1 -- docs/progress/core-algorithm-integration.md` 获取。

## 范围与使用

用户明确授权把核心算法合入 main，并排除 protected 回放及消融实验。
仅提取 `886f8ea35b7c1d528477ace72030104e6bcdd3dc` 的连续响应裁剪/暂定控制逻辑，以及 `b6ff892de0dc9018ceaf87e39bac96631036f370` 的连续响应重锚尺寸修正及对应单元测试。
- Recent 响应下降但相邻空间几何连续时，保留下一帧视觉裁剪；暂定期间冻结可信运动和模板学习、输出 control_valid=false；显式遮挡和空间跳变仍拒绝。
- 满足时间连续响应恢复及 Recent/Safe 一致条件后重锚；Safe 可能复用 Recent，不能视作两个独立模型确认。
- 仅在连续响应重锚时可采用当前已确认尺寸，普通跟踪与一般重捕尺寸限制保留。
- 提供 `rk3566/nanotrack_v3/config/visible-core-continuity.conf`，在基线 `rk3588-seq1-tracklet-hold.conf` 上仅增加三项启用配置：连续性开启、深度响应下降容许时长 1000 ms、重锚原始尺寸开启。超时后仍需响应底线与几何支持，1000 ms 不是整个暂定状态的硬超时。
- 现有启动配置的 `controller_config` 指向这份新文件即可启用；旧配置和默认参数保留旧行为。不要把控制器配置当作程序的完整运行配置。
- detector 原始框/显示框功能、模型和 main 交互界面保持基线状态。模板更新、框平滑未使用实验中的关闭配置。

没有合入 x86 ONNX 适配、protected/primary/shadow 回放、基准前端、同步检测实验、detector 消融开关、普通 Recent 遮挡诊断、分类器训练或显示框诊断日志。没有合并实验分支历史。

## 验证

实际执行：
```sh
cmake -S rk3566/nanotrack_v3 -B /tmp/nt-core-continuity-main-build -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/nt-core-continuity-main-build -j4
ctest --test-dir /tmp/nt-core-continuity-main-build --output-on-failure
```
构建成功，CTest 25/25 PASS；覆盖响应下降时控制无效、冻结与裁剪保持、连续恢复重锚、尺寸修正、遮挡否决、空间跳变和持续低响应转搜索，以及新配置解析。`git diff --check` 通过。

- `rk3566/nanotrack_v3/config/visible-core-continuity.conf` SHA-256 `431629859934322233948c020c10ab43b9a49aff8f28b0e2b562df5eb3990776`
- `/tmp/nt-core-continuity-main-build/test_long_term_controller` SHA-256 `cb3461404add8ef7d0ce06013565cfcc2713c8e0964722d43a6d818d35d98fe9`
- `/tmp/nt-core-continuity-main-build/test_controller_support` SHA-256 `6581b6bd5f38d9f1ce393ba716b7ba56a933bd4f6f1ae9f7794490e6705dee5e`
- `/tmp/nt-core-continuity-ctest.log` SHA-256 `91b9633fb786272fbe3ed0cf929cc74de540576a8e19fc1e28802834f702ce8f`

## 交付边界与 Handoff

这是用户授权的 main 核心源码集成。输入模型未修改，无新模型/板端二进制产出。本次主机测试不是 RKNN 推理、板端回放或吊舱验收。新配置保留旧模板更新和平滑设置，因此不能引用实验分支 seq1 的 1.673 px 作为本版实测性能；本版本尚未完整视频回放。已知完全遮挡误接受和 detector 框不完整的问题没有在此次集成中解决。
后续板端验证任务应绑定本次结果提交、新配置哈希及实际模型/程序哈希，执行原生构建和 seq1/遮挡回归。协调契约的生产 handoff 不由本任务改写。尚未 push，未修改 Debug 或已有实验分支。

## 2026-12-11T21:57:32+08:00 RK3588 A8 吊舱隔离安装候选

- 分支 `codex/core-continuity-main`，工作树 `/home/u20/.codex/worktrees/core-continuity-main/single-object-tracking`；源码基线 `main@2f1d5c4f45b969f4c709d6aa8afcc3ab0cc48aa7`。本记录与其提交一起由 `git log -1 -- docs/progress/core-algorithm-integration.md` 定位，未修改算法源码。
- 用户提供 WSL Windows 地址 `192.168.1.101`；WSL SSH 主机指纹 `SHA256:dvq49WcjaG+J3+Da4EG7a3SAWy7RvtBihiySYI1/Edw` 与旧记录相同，登录主机 `plzy`。吊舱 `root@192.168.2.119` 指纹 `SHA256:ukCnmiyhU3GFmsFCdm99JvNqe7dh+rFD0xlKiyGTt7w`，`hostname=ok3588`、`uname -m=aarch64`。SSH 密码由用户提供，未写入工件或日志。
- 本机输入包 `/home/u20/single-object-tracking/artifacts/pod-main-2f1d5c4-20261211/input.tar.gz` SHA-256 `716c6173c6f887b8c11c44b04f1d19edaffb5dd5e1a15faa4b0e04711e17ab68`，含此源码提交的生产头/源文件、A8 adapter、配置及现有 RK3588 模型；WSL 实际 `sha256sum -c input/inputs.sha256` 全通过。基于 WSL `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker` 的隔离副本 `/home/wjm/pod-main-2f1d5c4-20261211/sdk`，用 `BUILD_JOBS=4 ./run.sh --platform A8 --no-install` 编译成功。WSL A8 库 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/A8_libs/libviewlink.a` SHA-256 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040`。编译日志 `/home/wjm/pod-main-2f1d5c4-20261211/build.log` SHA-256 `483a2f3e069f1e859b32993199dfde4dda6e113d1a69e04c064a26687b6c0430`。生成 AArch64 `viewlink_app` SHA-256 `d22838e37e1356096cda779834285a86d407644582225404ef3f607b22af43bf`；本机副本在同工件根 `payload/bin/viewlink_app`。
- 本机最终安装包 `/home/u20/single-object-tracking/artifacts/pod-main-2f1d5c4-20261211/deploy.tar.gz` SHA-256 `403608c9f10fb0f0c40655679ad87051d18e837bbfef5e9bd4a49b215e249adf`，WSL 同哈希，Windows 备份 `C:\Users\pinling\Downloads\nanotrack-main-2f1d5c4-deploy-v2.tar.gz` 同哈希。旧同名无 v2 包的哈希不同，不用于此版本。controller 配置 SHA-256 `431629859934322233948c020c10ab43b9a49aff8f28b0e2b562df5eb3990776`；detector 与 NanoTrack 模型原文件来自已保存的 RK3588 交付包，逐项哈希见安装包 `models.sha256`。启动脚本使用吊舱现存 `/app/nanotrack_rk3588_fused4_20261209/with-video-config`，其 SHA-256 `e060e6aa0f774ca50a2574a856c38cd1f400f904befe0e551ff02533cd612ec4`。
- 实际通过 WSL 密码 SSH 将安装包放到吊舱 `/tmp/nanotrack-main-2f1d5c4-deploy.tar.gz`，先核对归档 SHA-256 和 gzip，再解压到新 staging、执行 `sha256sum -c payload.sha256` 与 `sha256sum -c models.sha256`，全项通过后原子改名到 `/app/nanotrack_rk3588_main_2f1d5c4_20261211`。新程序、配置哈希与上述一致，原 `/app/bin/viewlink_app` SHA-256 `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70` 保持不变。`LD_LIBRARY_PATH=/app/lib:/usr/lib ldd` 未见缺失动态库。
- 安装时原厂 `/app/bin/viewlink_app` 与 `/app/script/app_watchdog.sh` 正在运行；新程序没有启动。运行 `sh /app/nanotrack_rk3588_main_2f1d5c4_20261211/start-test.sh --check` 按设计返回 1：`Another viewlink_app or watchdog is running`，因此视频命名空间预检和模型加载仍未执行。只有人工完成旧程序/看门狗切换后，才能再次执行 `--check`，通过后用 `AI_CONTROL_LIMIT=0 sh /app/nanotrack_rk3588_main_2f1d5c4_20261211/start-test.sh` 启动；停止脚本同目录 `stop-test.sh`。
- 证据边界：完成的是 A8 交叉编译、吊舱静态安装、哈希和动态库核对；未执行该候选的 RKNN 模型加载/推理、视频回调、吊舱跟踪或人工效果验收。最新板端 handoff `available=false` 未改变；协调者需单独审查并记录。下一步由人在适当时机切换正式程序，先运行候选 `--check` 并保留输出，再按上条启动并回传日志与视频。

## 2026-12-14T22:35:22+08:00 视觉跟踪算法移植

集成分支 `codex/steady-main-3fb8de8`，工作树 `/home/u20/.codex/worktrees/steady-main-3fb8de8/single-object-tracking`。基线 `main@86289a655ea978617104dc53cb941ef1706e436d`，算法来源 `3fb8de836a3d5eb716ee441287abd0dc175ed5e9`。按用户指定范围提取截至该提交的算法及其测试，结果提交由 `git log -1 -- rk3566/nanotrack_v3/config/visible-guarded-tracking.conf` 定位。

- 主程序或 A8 通过控制器配置 `rk3566/nanotrack_v3/config/visible-guarded-tracking.conf` 启用整套逻辑。保留已有配置、CLI、模型加载、RKNN 后端和异步 detector。新配置沿用回放参数，包括 400 ms 搜索门限和极长的普通模板更新间隔，普通模板在短片中基本固定，重捕仍可更新。长期运行影响待测。
- 集成精确视觉裁剪和解码、弱跳变和稀疏外观保护、横移判断、冻结位置修正、遮挡恢复和模板增长约束、边缘预测、局部历史匹配、形变及 detector 显示框跟随。运行时统一初始化及提交视觉历史，搜索期暂定框不确认重捕或赋予控制权限。旧配置缺省关闭新增四项，公共控制器与显示实现随源码更新。构建需 OpenCV video 光流模块。
- 排除 ONNX 适配、同步检测包装、独立基线、消融开关、训练和标注工具。未更改协调契约、模型和设备。

### 主机验证

运行目录为上述集成工作树。证据目录 `/home/u20/single-object-tracking/artifacts/main-3fb8de8-20261214` 保留编译脚本、日志、测试程序和逐帧记录。完整模型、视频、标签及头文件路径和 SHA-256 见 `inputs.sha256`，输出哈希见 `SHA256SUMS`。各组实际命令见 `parity/*/result.json`。

```bash
export N=rk3566/nanotrack_v3 B=/tmp/nt-main-3fb8de8
export X=/home/u20/.codex/worktrees/nanotrack-baseline-shadow/single-object-tracking/$N
cmake -S "$N" -B "$B" -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" -j4
ctest --test-dir "$B" --output-on-failure
# 本机复跑时从证据目录取回外部脚本
D=/home/u20/single-object-tracking/artifacts/main-3fb8de8-20261214
mkdir -p "$B/parity"
cp "$D/compile.sh" "$B/"
cp "$D/parity/check.py" "$B/parity/"
bash "$B/compile.sh"
for s in seq1-edge seq2 seq4 seq5 seq6 seq7 car_001-edge car_004-edge; do
  python3 "$B/parity/check.py" "$s"
done
```

CTest 26/26 通过，含初始化和失败重试只提交一次视觉历史的测试。用本机 RKNN API 头文件编译了跟踪器目标文件。另用工作树外的 ONNX 适配器和同步 detector 逐帧对照 `/home/u20/single-object-tracking/artifacts/seq24-continuity-20261214/v5`。临时测试目录中 .rknn 链接指向实际 ONNX 权重，测试入口显式包裹同步检测器，原 CLI 日志固定的 detector_synchronous=0 不描述这个临时入口。

六段原片与 occ_video_1 的 car_001、car_004 各一组初框共 11,632 帧，除八项耗时外所有 CSV 字段一致。seq2 第 238–258 帧搜索，第 259 帧重捕，seq4 全程跟踪，seq7 第 2563 帧后仍未找回。这里只验证移植一致性，未重新评分真值。

```text
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  /home/u20/.codex/worktrees/steady-main-3fb8de8/single-object-tracking/rk3566/nanotrack_v3/config/visible-guarded-tracking.conf
72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/head.onnx
2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/search_backbone.onnx
3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/template_backbone.onnx
43b80c6bbc6b3f1cf720f7633fa6dfe4c0a1df3b5e6a6a57cd8709abc25ccba4  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/yolov8n-visdrone9-416.onnx
fabe63a1457c5e150bf811255b0c4bbded8864ceac04a522ff1a084eba8aedf9  parity/replay
831225e7a811febacec6146f2a39e0ca162edc00cc8f98bcd01a23eab352c999  production.o
4c083e37d662314c9b7a777458e353077459157a7dec4c5155c0f53c651de80b  test_long_term_runtime
0caeceac25885a1fcf0edb1fe8364abfbe6cf41564a42583d91bb3a5b8e4298b  test_native_geometry
0456a7d20cf58dc20490888adb495628acaaf7d7f60b139ac37f8bd847aadd02  tests.log
```

### Handoff

尚未做 RK3588 链接、RKNN 推理、异步检测实测或设备部署。后续需在目标环境确认 OpenCV video 可用，按新配置单独核验异步时序、长序列模板更新与遮挡表现。

## 2026-12-14T23:24:29+08:00 检测请求只复制裁剪区域

独立分支 `codex/detector-submit-speed`，工作树 `/home/u20/.codex/worktrees/detector-submit-speed/single-object-tracking`，基线 `main@95ac709c41354056b9454fce337ea29c0b97765d`。本节随实现一同提交。只消费该基线源码，未取用其他开发分支的模型或程序。

历史测试 8228 用的是 `7f9f5598fc5bb99d1dd34460cfd43841d30ddbe4`。基线沿用整图复制实现。RKNN 引擎现在接收独立裁剪副本，保留整图尺寸和整数原点，解码仍使用整图坐标。工作线程返回存储供下一次提交复用。其他引擎默认保留整图语义。检测调度、模型、类别、控制算法均未修改。

在 `rk3566/nanotrack_v3` 执行以下主机检查。CTest 26/26 通过，含带行填充、边缘小数框、异步输入覆盖、缓冲区复用和整帧扩容。独立 ASan/UBSan 单测通过，沙箱内 LeakSanitizer 无法枚举线程，已在外部复跑通过。使用本机 RKNN 头文件编译引擎目标文件成功。

```sh
cmake -S . -B /tmp/sot-speed-new -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/sot-speed-new -j4
cmake --build /tmp/sot-speed-new --target test_yolo_detector_adapter -j3
ctest --test-dir /tmp/sot-speed-new --output-on-failure
g++ -std=c++17 -Iinclude -I/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122 $(pkg-config --cflags opencv4) -c src/yolo_rknn_engine.cpp -o /tmp/sot-speed-new/yolo_rknn_engine.o
g++ -std=c++17 -pthread -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -no-pie -Iinclude src/{tracker_math,yolo_detector_adapter}.cpp tests/test_yolo_detector_adapter.cpp -o /tmp/sot-speed-new/test-sanitized
/tmp/sot-speed-new/test-sanitized
```

证据目录 `/home/u20/single-object-tracking/artifacts/detector-submit-speed-95ac709` 含 `bench.cpp`、`locations`、`base-*.txt`、`new-*.txt`（帧号、提交微秒）、`stats.txt` 和 `sot-speed-ctest.log`。用 8228 的 177 个检测请求帧的记录框中心生成 416×416 窗口，图像为 3840×2160 合成 BGR，OpenCV 随机种子 8228。分别链接基线和新实现的 Release 静态库，运行 `./bench-base <locations 2>base-1.txt | sha256sum` 及对应的 `bench-new`，交替三轮。531 次 submit 均值 5.988 → 0.091 ms，P95 8.796 → 0.184 ms。六轮 640×640 RGB 预处理输出流 SHA-256 均为 `7e5215bb95e038d1b95450c37fd2beb2b620b3be9e096e7423233c375b307075`。未加载模型，未回放现场图像。

输入和工件 SHA-256，路径相对上述证据目录。

```text
872e49518f30cb8bea97dca56a31798446887f2bf7cb52d6ae60bb3dab7c4563  bench-base
c7fdbfe98006fb40a6f572c31c23c5fc4efe0b565e19487a71ad0cf61214dab8  bench-new
6bee7cb7d4bbad7846fdd641c1e87654e2e6fa58287b10a7dfa813f3c872dbc9  test_yolo_detector_adapter
3a03d390331795f0150622232473efd2038f26ea77786570afd29674f9bd08f9  yolo_rknn_engine.o
c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a  /home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122/rknn_api.h
2f037f4ce43b2991d706c3f186d4f89de923394b689e8116c46b16f2ba9f2957  ../fused4-8228-timing/frames.csv
911c099be0ed66416482b99e38f9ee20c60f54c6b957c469ad6bc57d97dfa142  test-sanitized
7a7445dd9e20b426dcfd2c29b463b9872c73ea3da0c6502aa5457bf8ad93e765  bench.cpp
87fcb68a5a5573fe4e2dcf57b1c1ddde6751f9774fcaec3b68310c13b31357e8  locations
```

### Handoff

尚未做目标端链接、RKNN 推理或吊舱验收。下一步在 RK3588 实测提交耗时、异步检测返回帧龄、回调 P95 和实际帧率，检查检测返回时序变化对显示框和重捕获的影响。

## 2026-12-14T23:41:51+08:00 A8 检测工作线程分核候选

分支 `codex/detector-submit-speed`，工作树 `/home/u20/.codex/worktrees/detector-submit-speed/single-object-tracking`。
基线 `103e50530da8a358297557a1976da7c2c465d906`，本节随代码提交。主机测试使用下方列出的 SDK 和 RKNN 头文件，不消费其他候选程序。

10125 的 3038 帧日志快照在 `/home/u20/single-object-tracking/artifacts/roi-10125-timing/full`。
第 2–3008 帧约 20.01 FPS，725 个显示刷新请求帧平均回调 79.25 ms。只读查看该进程时，
线程 10221、10261 都限于 CPU 2，旧记录未标明检测线程 ID。将同核争用作为待验证假设。
本次仅 A8 新建的检测线程默认请求 CPU 4–7，保留继承模式和失败回退。计时字段见
`rk3566/nanotrack_v3/adapters/a8/README.md`。没有改变模型、检测请求策略、阈值或 CSV 协议。

在 `rk3566/nanotrack_v3` 执行：

```sh
cmake -S . -B /tmp/sot-worker -DCMAKE_BUILD_TYPE=Release -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR=/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122
cmake --build /tmp/sot-worker -j4
ctest --test-dir /tmp/sot-worker --output-on-failure
```

主机 CTest 32/32 通过，含 A8 回调、工作线程亲和性、继承与非法 CPU 回退、调用线程范围不变。
证据目录 `/home/u20/single-object-tracking/artifacts/detector-worker-103e505`。在该目录运行 `bash run.sh` 和
`python3 summarize.py`。x86 Linux 使用 8228 的 177 个位置、合成 4K BGR、OpenCV 单线程，
交替三轮，调用方固定 CPU 2，检测工作线程继承 CPU 2 或使用 CPU 4。每组 531 次请求，
提交平均 0.917 / 0.158 ms，通知平均 0.758 / 0.001 ms，提交加一次整图换色平均 7.303 / 6.647 ms。
六次 RGB 字节流 SHA-256 均为 `7e5215bb95e038d1b95450c37fd2beb2b620b3be9e096e7423233c375b307075`。
测试未运行模型，未复现设备的 50 ms 峰值。以下 SHA-256 相对证据目录。

```text
9b2de864dbc8b6a953a2a5a8c14bdf172fe150261c6498cfdd3684e7435c4354  contention
3cd896b70a7f12a6b867bbfd43917dea68c3ea6ecc538a1f9d428f0241a05815  contention.cpp
5cd7648e12e11f8ac2e69e6ca3c7b66268b09c26f9be1dd9dbd94734a287a9a0  run.sh
b431ce12c07786727ac8e6110f4a6e9c328d48490bfa35fa4f2c91604da16642  summarize.py
0cb435aec99ebe0895ca1650e7aa7f7c8aaa629728a0ce3d8f1083998e6706f7  test_a8_adapter
97fa943552f16d41ff118d83dae5f8d860f64fd59ebcf63b0f12083608d9f34f  test_yolo_detector_adapter
bcf253990e15cd4fab6e50c18e0bde8eea48519b79b98c45ccd3ebae399e9d9e  sot-worker-tests.log
87fcb68a5a5573fe4e2dcf57b1c1ddde6751f9774fcaec3b68310c13b31357e8  ../detector-submit-speed-95ac709/locations
32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f  /home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119/native-lib.h
c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a  /home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122/rknn_api.h
```

### Handoff

尚未进行 A8 交叉编译或设备部署。后续用同一候选程序切换大核开关，比对提交时间、
工作线程 CPU、结果帧龄、跟踪回调耗时和重捕获。不能将主机分核测试换算成吊舱 FPS。

## 2026-12-15T00:05:16+08:00 A8 性能对照及停止脚本修复

用户要求将 `103e505` 和 `0a1fb24` 合入并推送 main，保留 A8 默认大核。
分支 `codex/detector-submit-speed`，工作树 `/home/u20/.codex/worktrees/detector-submit-speed/single-object-tracking`，
本次脚本改动基于 `0a1fb24fce84e96782fc0c0bd72c1ba0e3d71b5c`，本节与修复同一提交。
本地 main 基线 `95ac709c41354056b9454fce337ea29c0b97765d`。

用户手动运行同一程序的 5612（大核）和 9956（继承）两组测试。
输入记录位于 `/home/u20/single-object-tracking/artifacts/pod-worker-0a1fb24-20261214/ab-5612-9956/ab-5612-9956.tar`，
SHA-256 `6fee78a85651ca47456649d86b020aa4e4df9b0589608dfddb98b81841391417`。
同目录 `python3 analyze.py` 按回调起点间隔排除初始化后得到 29.95 和 20.87 FPS，
通知平均 0.009 和 50.543 ms。均识别为 car，时长和现场画面不同，未验证框真值。
程序、模型和控制器配置保持原样，未重编译。设备目录 `/app/nanotrack_rk3588_worker_0a1fb24_20261214`。
本地证据目录 `/home/u20/single-object-tracking/artifacts/pod-worker-0a1fb24-20261214/stop-fix`。下列 SHA-256 中 payload 为更新后的测试包。

```text
ea97e48688f1c40011eb0839dbc3e0b9d59845ea8cc2f4611faf5414668d69be  payload/bin/viewlink_app
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  payload/config/controller.conf
aaddf1f206eb9cdb99ce1904793eca878a54ae17c6d00486f5beae162e29db9a  payload/models.sha256
9efe79312d4c17e5c22698f24e5437d3bb1b11f0318e53b62bb22bf27cc98f7d  payload/stop-test.sh
0812e23e1f61937f3f9b466b8beb6c59dfb04eb7223bbe69247c75a4b18b54d4  payload/payload.sha256
9db293ea450c6489fa10a724afbec793cc0fbc515b9ebbeb00295a8e804e19e1  deploy.tar
6701b9e10c3f4bcbbdca98736e2dc32e43862851a2258509fbe511adf5330c22  pod-check.log
381be043b336376ae4445f86bf17f88be69c5a3bb8b655ef146a5ecdcc53130e  sot-worker-stop-tests.log
```

`cmake --build /tmp/sot-worker -j4` 和 `ctest --test-dir /tmp/sot-worker --output-on-failure`
通过 33/33。Linux sh 和 BusyBox sh 对隔离进程验证正常退出、忽略 TERM 后强制退出、
其他目录同名程序保持运行、重复停止。原宿主注册的 SIGTERM 处理函数直接返回。
原脚本与清单备份在设备目录下的 `stop-backup-kZGxjo`。更新后执行
`sha256sum -c payload.sha256`、`sha256sum -c models.sha256` 均通过。
安装命令含程序路径时预检 busy=1，独立执行 `sh ./start-test.sh --check` 返回 busy=0。

### Handoff

本次未启动或停止真实应用。待用户下一轮核对真实程序退出与日志完整性。
保留历史部署包，后续打包使用 adapters/a8 下的停止脚本。未改变生产验收状态。

## 2026-12-15T20:28:22+08:00 点选方框形状校准和恢复诊断

分支 `codex/field-geometry-1215`，工作树 `/home/u20/.codex/worktrees/field-geometry-1215/single-object-tracking`。
基线 `main@dde0952882e2aaffb3d9344119d2b95e4e60ab5b`。结果随本记录提交，可由
`git log -1 -- docs/evaluation/rk3588-field-geometry-20261215.md` 和下述目录的 `commit.txt` 获取。
[分析和复测范围](../evaluation/rk3588-field-geometry-20261215.md) 包括录屏位置、门槛、异常与证据限制。

### 输入与输出

报告 `/home/u20/share/RK3588测试报告及附件_20261212-20261215.zip` 的 SHA-256 为
`5a062386d86c466b2fd93a56a9e30f8aafb310d15a4fd7f0ae426b60475e6eee`。
解包到 `/tmp/nt-field-review-1215`。15 日 12 轮 `review-20261215/raw/run_*/frames.log`
和输入清单、部署记录所列源码、`/home/u20/share/1215录屏/` 六段录屏均核对哈希。
历史吊舱程序依赖用户资料中的标识，未登录设备。14 日使用旧配置，未将其作为同场景 A/B。

实验目录 `A=/home/u20/single-object-tracking/artifacts/field-review-20261215`。
`evidence.sha256` 的 SHA-256 为 `f029251194392d8b12c515238f19cc57acc3ca948b10aaae8a0cd252cbfac5e8`。
其下 `binary-and-inputs.sha256` 绑定 `host-inputs.sha256`、`field-14-inputs.sha256`、
`field-15-inputs.sha256`、`video.sha256`、测试程序及 `06-35-comparison.mp4`。
以下依次为文件 SHA-256 和名称，设备模型路径相对 15 日部署根目录
`/app/nanotrack_rk3588_main_dde0952_20261215`，主机模型绝对路径见 `host-inputs.sha256`。

```text
6621c8ed46bc8f59c2ce6adc886a3555523a9926a270087caacc8ef2afc35d09  bin/viewlink_app
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  config/controller.conf
4da379f54093d79f02775e90bfea33ebee0837c6fc73a324499279b4c57807c5  models/nanotrack/head.rknn
d3cb0e3879df6a1272adb59bf501324f1f8f55b58309d3c4da4a731b600973ee  models/nanotrack/search_backbone.rknn
eaf7f80f134d4ba5016b2c33620a631111a4143d5f4fdcea744ddc77bf137d55  models/nanotrack/template_backbone.rknn
8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c  models/detector/yolov8n-visdrone9-rk3588-fp16.rknn
72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1  head.onnx
2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f  search_backbone.onnx
3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0  template_backbone.onnx
43b80c6bbc6b3f1cf720f7633fa6dfe4c0a1df3b5e6a6a57cd8709abc25ccba4  yolov8n-visdrone9-416.onnx
4886aae62b42bb34a2262e560d6eb5382eb481cd3f8d400f3f2c9b372410ec7b  host/base
a4689a80bef7e9f1de07ac24f1edc5d162ddec4e4f8fc119ffc8f8eaaec841f3  host/candidate
4e04351569de848465c35952c77f5515565ed2abb4ec67bfbc4662bcc94adbf2  base-replay
39c527f45431cc644881b4efcac68702d9c94c752192ad314e2e513a5edf8751  v4-replay
```

### 主机复查

执行的主要命令如下。基线在 `/home/u20/single-object-tracking/.worktrees/occlusion-main-integration`
使用 `B=/tmp/nt-1215-field-build-base` 和 `V=base`。外部主机桥接脚本在临时目录引入 ONNX 和同步检测适配，未合入源树。

```bash
R=/home/u20/single-object-tracking
A=$R/artifacts/field-review-20261215
export N=rk3566/nanotrack_v3 B=/tmp/nt-1215-field-build
export X=/home/u20/.codex/worktrees/nanotrack-baseline-shadow/single-object-tracking/rk3566/nanotrack_v3
V=v4
cmake -S "$N" -B "$B" -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" -j4
ctest --test-dir "$B" --output-on-failure
python3 -B "$A/field.py"
g++ -std=c++17 -O2 -I"$N/include" "$A/controller_replay.cpp" "$B/libnanotrack_controller_support.a" "$B/libnanotrack_math.a" -lpthread -o "$A/$V-replay"
"$A/$V-replay" "$N/config/visible-guarded-tracking.conf" < "$A/unknown.txt" > "$A/$V.csv" 2>"$A/$V.err"
python3 -B "$A/audit.py" "$V"
bash "$R/artifacts/main-3fb8de8-20261214/compile.sh"
"$R/.venvs/rknn-convert/bin/python" -B "$A/probe.py" "$V"
"$R/.venvs/rknn-convert/bin/python" -B "$A/screenprobe.py" "$V"
"$R/.venvs/rknn-convert/bin/python" -B "$A/offsets.py" "$V"
export T="$A/compare-$V"
printf '%s\n' seq1-edge seq2 seq4 seq5 seq6 seq7 car_001-edge car_004-edge | xargs -P 3 -n 1 python3 "$B/parity/ab.py"
python3 -B "$A/comparison.py"
```

对照脚本 `ab.py`、`check.py` 和 `compile.sh` 保存于 `$A/host`。基线用 `check.py` 跑同一序列清单。
`host/parity-base`、`compare-v4/*/inputs.json`、`compare-v4/*/result.json` 记录基线、输入及实际运行参数。
`testsv4.log` 26/26 通过，`v4-ab.log` 8 段 11,632 帧非计时字段相同。
`initial-geometry-v4.csv` 66 次中 52 次改为接受，`recovery-v4.csv` 列出 40 次恢复和随后搜索。
`screen-v4.log`、`offsets-v4.log`、`probe-v4.log` 记录录屏局部与图案对照。主机实验复用记录中的点选和局部估计值，不能作为 RK3588 时延或吊舱效果验收。

### Handoff

候选只提交于独立工作树。没有合并 main、改部署配置、交叉编译或操作设备。
后续验证先对照固定目标点选，再看遮挡恢复和误认背景。保留已有恢复试用保护。
若需打包，由协调方另行确认候选及输入身份。

## 2026-12-15T21:30:31+08:00 未知类别恢复与越界裁剪

分支 `codex/field-geometry-1215`，工作树 `/home/u20/.codex/worktrees/field-geometry-1215/single-object-tracking`。
上一版 `1101cf1b95dbc83e47adef921bcf193486c797a3`，结果随本记录提交，提交号见下述 `$A/commit.txt`
及 `git log -1 -- docs/evaluation/rk3588-field-recovery-20261215.md`。
[现场回放、控制条件、验证结果及未解决问题](../evaluation/rk3588-field-recovery-20261215.md)。

### 输入与证据

沿用上一节同一报告压缩包、解包目录、六段录屏、两版设备记录、主机模型、配置和 x86 ONNX 临时桥接。
`P=/home/u20/single-object-tracking/artifacts/field-review-20261215`，`A=$P/followup`。
`$P/host-inputs.sha256` 和 `$P/video.sha256` 已重新验证，设备输入清单仍为 `$P/field-{14,15}-inputs.sha256`。
视频源 `/home/u20/single-object-tracking/data/occ_video_1/1.mp4` 的 SHA-256 为
`eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`。
标注和状态清单的精确路径及哈希见 `$A/visibility.csv`。八段常规回归的输入及命令见
`/home/u20/single-object-tracking/artifacts/seq24-continuity-20261214/v5/*/run.json`
和 `$A/guard/standard/*/result.json`，对照结果来自 `$P/compare-v4`。
其余两版各 38 次回放的输入、程序 SHA-256、环境和命令在 `$A/{old,guard}/*/run.json`。
裁剪微测使用种子 999 的固定随机图，输入窗口见 `$A/pad.csv`。

以下 SHA-256 的路径相对 `$A`。所有主机模型的绝对路径与逐文件 SHA-256 见上节及 `../host-inputs.sha256`。
主机对照程序 `/tmp/nt-1215-field-build/parity/replay` 与 `../host/candidate` 已核对一致。

```text
28c9ddf5e9961c57d0dea0f4ef909bddb9bf54ab5bed31448fe503e644b8c369  evidence.sha256
e118d0918b12d0a9374afb0a44193d3838024b91e129d727eb2fd7a21abd1ecc  binaries.sha256
a4689a80bef7e9f1de07ac24f1edc5d162ddec4e4f8fc119ffc8f8eaaec841f3  ../host/candidate
c4b7e6445f0b60d7a39673a9093d4c9b519965c5edb870229c726f2f7eabc364  guard/replay
988b70a47f17098ad612619a468a1e899d4059413f297d8ecb3b2dde6e165c76  proxy-old
e2f657612fce4ac9a97667b20ec2eba8731fc3f58797ec7d077e4b6185e6f3b9  proxy-guard
39b20c12bd201e68860ac6a85519fbc715e134ea59011a1934e26e76d64458da  pad_bench
11d45ef1563a4ed1f2a0baddb73c8b85420d288ff8ebbaf88d22f9e1919e6cf1  guard-comparison.mp4
```

### 主机验证

以下为工作树中执行的主要命令。构建目录 `B=/tmp/nt-1215-followup`，主机桥接单独链接，保留上一版临时模型目录 `/tmp/nt-1215-field-build/parity/models`。先前使用 `fresh` 重编译桥接和 NanoTrack，最后一次仅修改控制器及单测后重新构建静态库并链接。临时实验脚本和大文件均留在证据目录。

```bash
R=/home/u20/single-object-tracking
N=rk3566/nanotrack_v3
B=/tmp/nt-1215-followup
P=$R/artifacts/field-review-20261215
A=$P/followup
PY=$R/.venvs/rknn-convert/bin/python
sha256sum --quiet -c "$P/host-inputs.sha256"
sha256sum --quiet -c "$P/video.sha256"
cmake -S "$N" -B "$B" -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" -j4
ctest --test-dir "$B" --output-on-failure
bash "$A/compile.sh" pad fresh
bash "$A/compile.sh" guard ""
python3 -B "$A/times.py"
python3 -B "$A/pad.py"
"$PY" -B "$A/field_proxy.py"
g++ -O2 -std=c++17 -I"$N/include" $(pkg-config --cflags opencv4) "$A/proxy.cpp" "$B/libnanotrack_controller_support.a" "$B/libnanotrack_math.a" $(pkg-config --libs opencv4) -lpthread -o "$A/proxy-guard"
"$A/proxy-guard" "$N/config/visible-guarded-tracking.conf" "$A"
g++ -O3 -std=c++17 -I"$N/include" $(pkg-config --cflags opencv4) "$A/pad_bench.cpp" $(pkg-config --libs opencv4) -o "$A/pad_bench"
"$A/pad_bench" "$A/pad.csv" > "$A/bench.csv"
export BIN="$A/guard/replay" T="$A/guard/standard"
printf '%s\n' seq1-edge seq2 seq4 seq5 seq6 seq7 car_001-edge car_004-edge | xargs -P 3 -n 1 python3 "$A/ab.py"
"$PY" -B "$A/runs.py" guard
"$PY" -B "$A/occ.py" guard
"$PY" -B "$A/longer.py"
"$PY" -B "$A/cycles.py" guard
"$PY" -B "$A/extended.py"
cd "$A"
"$PY" -B metrics.py
"$PY" -B video_guard.py
./pad_bench pad.csv > bench-solo.csv
"$PY" -B check.py
sha256sum --quiet -c binaries.sha256
sha256sum --quiet -c evidence.sha256
```

`tests-guard.log` 26/26 通过，`guard.standard` 八段 11,632 帧非计时字段一致。
`metrics.log` 十车关闭检测器的可见帧 IoU 按车等权从 0.7356 提至 0.7880。
`check.log` 六个长遮挡返回的试用提交从一组增至六组，六个离场或替换构造片段的离场后接受帧从 186 降至 0。
两轮各 807 个窗口裁剪逐字节一致。编译仍有基线已存在的 `carrier` 可选框可能未初始化警告。
`proxy-{old,guard}.log` 记录三组录屏局部与原始观测拼合的近似重放。

### Handoff

控制器与图像裁剪候选仅在本分支。未更改控制授权、设备配置、模型或推理平台，未合并主分支、交叉编译、部署或进行吊舱验收。
仍有 003、004 等未知类别目标未能恢复，室内误分类及横移滞后未定因。后续交由协调方确认候选及输入身份后，优先由人工对照屋顶、摄像头标志、货车和大范围越界搜索。

## 2026-12-18T09:48:43+08:00 FIELD1217 现场几何退出和恢复复核

分支 codex/field-1217，工作树 /home/u20/.codex/worktrees/field-1217/single-object-tracking，基线 5e24d5559539893e725d10ce8a2d39bd27706d80，结果为本条所在提交。
详见 [现场证据与结果](../evaluation/rk3588-field-20261217.md)。未修改模型、配置、检测调度或设备接口。

```bash
R=/home/u20/single-object-tracking
A=$R/artifacts/field-1217
P=$R/artifacts/field-review-20261215
D=/tmp/sot1217review
Z=/home/u20/share/RK3588测试报告及附件_20261216-20261217.zip
N=rk3566/nanotrack_v3
B=/tmp/field1217
PY=$R/.venvs/rknn-convert/bin/python
python3 -m zipfile -e "$Z" "$D"
(cd "$D/review-20261216"; tr -d '\r' <evidence.sha256 | sha256sum -c --quiet -)
(cd "$D/review-20261217/raw"; tr -d '\r' <../evidence.sha256 | sha256sum -c --quiet -)
sha256sum --quiet -c "$P/host-inputs.sha256"
cmake -S "$N" -B "$B" -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" -j5 > "$A/build-confirm.log" 2>&1
ctest --test-dir "$B" --output-on-failure > "$A/tests-confirm.log"
python3 -B "$A/field.py" > "$A/log"
python3 -B "$A/times.py" > "$A/time"
python3 -B "$A/diag.py" > "$A/diag"
python3 -B "$A/rec.py" > "$A/rec"
python3 -B "$A/prepare.py"
for V in base v2; do
  if [ "$V" = base ]; then B=/tmp/main-5e24d55-wDjY; else B=/tmp/field1217; fi
  g++ -std=c++17 -O2 -I"$N/include" "$A/controller_replay.cpp" "$B/libnanotrack_controller_support.a" "$B/libnanotrack_math.a" -lpthread -o "$A/$V-replay" && "$A/$V-replay" "$N/config/visible-guarded-tracking.conf" < "$A/unknown.txt" > "$A/$V.csv" 2>"$A/$V.err"
  g++ -std=c++17 -O2 -I"$N/include" "$A/target.cpp" "$B/libnanotrack_controller_support.a" "$B/libnanotrack_math.a" -lpthread -o "$A/$V-target" && "$A/$V-target" "$N/config/visible-guarded-tracking.conf" "$A" | tee "$A/$V.target"
done
bash "$A/compile.sh" v1 fresh
bash "$A/compile.sh" v2 ""
V=v2
export BIN="$A/$V/replay" T="$A/$V/standard"; mkdir -p "$T"; printf '%s\n' seq1-edge seq2 seq4 seq5 seq6 seq7 car_001-edge car_004-edge | xargs -P 3 -n 1 python3 "$A/ab.py" > "$A/$V.standard" 2>&1; cat "$A/$V.standard"
"$PY" -B "$A/occ.py" "$V" > "$A/v2.occ"
"$PY" -B "$A/metrics.py" > "$A/metrics.log"
python3 -B "$A/check.py" > "$A/check.log"
python3 -B "$A/bench.py" > "$A/bench.log"
python3 -B "$A/pipeline.py" > "$A/pipeline.log"
"$PY" -B "$A/blur.py" > "$A/blur.log"
python3 -B "$A/audit.py" > "$A/audit.log"
"$PY" -B "$A/video.py"
"$PY" -B "$A/window.py"
```

主机 26/26 通过。日志 24 个早期几何退出中 6 次校正、3 次单帧等待。四个独立恢复片段三次改裁剪、一次拒绝远处冲突。8 段常规 11,632 帧非耗时字段一致。十车可见帧按车平均 IoU 0.788018 → 0.788304，003 下降约 0.0016。控制器 P95 2.149 → 2.166 微秒。复核数据保存在上述 A 目录下的 early.csv、visibility.csv、base.target、v2.target、v2/standard/*/result.json、v2/*/run.json、guard-comparison.mp4、04-windows.png、04-zoom.png。驱动使用 nanotrack-baseline-shadow 工作树的 x86 ONNX 适配器和同步检测包装，仅供离线验证。

输入及输出 SHA-256 如下。设备条目取自随包 12 份一致的 inputs.sha256，未连接设备重新取证。

```text
0ddd032209a552ea571f5f83dd79d409323632c98821686082b77e9fedc7787c  /home/u20/share/RK3588测试报告及附件_20261216-20261217.zip
cb4a8ec69ce92016439726f71974d950b61517b2ef795b6fcfed6a8c2539183f  /home/u20/share/20261216_04.mp4
05a5e0f6e4a292d08975f94fa69113d9b153624780285ade6cd51c8d910017de  /tmp/sot1217review/review-20261216/raw/run_20261216_01sh/inputs.sha256
86460fda9d552dc7dcbfdd43aa93faa8c544b321e48ab76848c3f61d4e5f03a3  /app/nanotrack_rk3588_main_5e24d55_20261216/bin/viewlink_app
755af79caf8dfa61d96977d890de9490debcc90410ca8c65fa0ca88de6feb542  /app/nanotrack_rk3588_main_5e24d55_20261216/config/production-deployment.conf
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  /app/nanotrack_rk3588_main_5e24d55_20261216/config/controller.conf
4da379f54093d79f02775e90bfea33ebee0837c6fc73a324499279b4c57807c5  /app/nanotrack_rk3588_main_5e24d55_20261216/models/nanotrack/head.rknn
d3cb0e3879df6a1272adb59bf501324f1f8f55b58309d3c4da4a731b600973ee  /app/nanotrack_rk3588_main_5e24d55_20261216/models/nanotrack/search_backbone.rknn
eaf7f80f134d4ba5016b2c33620a631111a4143d5f4fdcea744ddc77bf137d55  /app/nanotrack_rk3588_main_5e24d55_20261216/models/nanotrack/template_backbone.rknn
8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c  /app/nanotrack_rk3588_main_5e24d55_20261216/models/detector/yolov8n-visdrone9-rk3588-fp16.rknn
72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/head.onnx
2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/search_backbone.onnx
3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/template_backbone.onnx
3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/manifest.json
43b80c6bbc6b3f1cf720f7633fa6dfe4c0a1df3b5e6a6a57cd8709abc25ccba4  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/yolov8n-visdrone9-416.onnx
e7fda96f477aad7e5e6a66b6a802cead17fada744d547f4eac8e7beeffdcec9e  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/detector-manifest.json
41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/visdrone9.txt
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  rk3566/nanotrack_v3/config/visible-guarded-tracking.conf
c4b7e6445f0b60d7a39673a9093d4c9b519965c5edb870229c726f2f7eabc364  /home/u20/single-object-tracking/artifacts/field-review-20261215/followup/guard/replay
78b79deda8747975f8b389d74e8a1e4e777eff4297e5e392ce11f62db16e4429  /home/u20/single-object-tracking/artifacts/field-1217/v2/replay
865e9922b7f723a07e8a6da15e5782496eb9121b16d669fd179fdbe0d3c12557  /tmp/field1217/test_long_term_controller
bacca8a7c42c2211c0882d25b28f56008c90c6087fbb4f122d8b807b0607efa8  /home/u20/single-object-tracking/artifacts/field-1217/base-bench
0881f09547c6b1957bc54411c4c159f2a2b433115e14ce4a912ec9ead6bed89a  /home/u20/single-object-tracking/artifacts/field-1217/base-replay
26f4ad3a1c72e30d1d00c239627a08447150fac12d48696319ae51b7880b064a  /home/u20/single-object-tracking/artifacts/field-1217/base-target
44b3ad0962196b8a9da2bfe84b2edc83959ed7f484ba0caf2bf1bc859d012913  /home/u20/single-object-tracking/artifacts/field-1217/v2-bench
2333e6477e256ee1cd689af35022978371a559c39d83b8d559b2f89baea19630  /home/u20/single-object-tracking/artifacts/field-1217/v2-replay
f013f7a3336f9b394079282cff491f5a2b3a22e4587c98266a0eacb87c05733c  /home/u20/single-object-tracking/artifacts/field-1217/v2-target
ccc775d300aebbe869f33ce25b32f1f6534d700f825978390751a2a6da828f6c  /home/u20/single-object-tracking/artifacts/field-1217/early.csv
78f0c063d72881de7d0f0ba9965a6770c05eea2db06a4cf8786c2dee0470df7c  /home/u20/single-object-tracking/artifacts/field-1217/visibility.csv
4190647808146b94325232e8a1f5addba83f612226ba13ac4cf7d3804fdcdc06  /home/u20/single-object-tracking/artifacts/field-1217/guard-comparison.mp4
eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d  /home/u20/single-object-tracking/data/occ_video_1/1.mp4
```

### Handoff

未合入 main，未交叉编译或部署。当前只有第 04 轮录屏完成校验，待 16 日 06、05 及 17 日 04 等录屏传完再核对车辆身份。无法用叠框录屏代替原始输入，003、004 恢复及夜间强光仍有风险。后续需人工验证真实吊舱的身份连续性、回调耗时和搜索占比。

## 2026-12-18T11:22:44+08:00 FIELD1217B 录屏确认换车与试用回退

codex/field-1217，工作树 /home/u20/.codex/worktrees/field-1217/single-object-tracking，基线 c22a502329e5fbe68dfdefbcae49437839189f0a，结果为本条所在提交。现场为 5e24d55，模型、设备程序、压缩包和输入清单身份沿用上一条。核验五个录屏，并以第一轮候选为离线对照。详见 [录屏复核及改动](../evaluation/rk3588-field-video-20261217.md)。

```bash
R=/home/u20/single-object-tracking
A=$R/artifacts/field-1217
H=$A/followup
P=$R/artifacts/field-review-20261215
N=rk3566/nanotrack_v3
B=/tmp/field1217
PY=$R/.venvs/rknn-convert/bin/python
sha256sum -c "$H/videos.sha256"
sha256sum --quiet -c "$P/host-inputs.sha256"
"$PY" -B "$H/screen.py"
python3 -B "$H/inspectlog.py" | tee "$H/inspect.log"
python3 -B "$H/snip.py"
"$PY" -B "$H/reviewvideo.py"
ffmpeg -v error -i "$H/field-review.mp4" -f null -
# 改动前从 c22a502 构建目录保留旧库和匹配头文件
cp "$B"/libnanotrack_{debug_telemetry,controller_support,math}.a "$H/old/"
git archive HEAD "$N/include" | tar -x -C "$H/old"
# 沿用上一条的 Release 配置
cmake --build "$B" -j5 >"$H/build-final" 2>&1
ctest --test-dir "$B" --output-on-failure >"$H/tests-final"
bash "$A/compile.sh" v3 fresh
bash "$A/compile.sh" v3confirm ""
cmp "$A/v3confirm/replay" "$A/v3/replay"
for V in old v3;do if [ "$V" = old ];then L=$H/old;I=$H/old/$N/include;else L=$B;I=$N/include;fi;g++ -std=c++17 -O2 -I"$I" "$H/testfield.cpp" "$L"/libnanotrack_{controller_support,math}.a -lpthread -o "$H/$V-field" && "$H/$V-field" "$N/config/visible-guarded-tracking.conf" "$H" > "$H/$V.field";head -5 "$H/$V.field";tail -2 "$H/$V.field";done
python3 -B "$H/bench_cases.py"; for V in old v3; do if [ "$V" = old ]; then L=$H/old;I=$H/old/$N/include;else L=$B;I=$N/include;fi;g++ -std=c++17 -O3 -DNDEBUG -I"$I" "$H/bench_cases.cpp" "$L"/libnanotrack_{controller_support,math}.a -lpthread -o "$H/$V-cost" || exit 1;done;for V in old v3 v3 old;do echo "$V";"$H/$V-cost" "$N/config/visible-guarded-tracking.conf" "$H"|grep '^us ';done|tee "$H/cost.log"
V=v3
export BIN="$A/$V/replay" T="$A/$V/standard"; mkdir -p "$T"; printf '%s\n' seq1-edge seq2 seq4 seq5 seq6 seq7 car_001-edge car_004-edge | xargs -P 3 -n 1 python3 -B "$H/ab.py" > "$H/$V.standard" 2>&1; cat "$H/$V.standard"
export PYTHONPATH="$A"
"$PY" -B "$A/occ.py" v3 >"$H/v3.occ"
"$PY" -B "$H/metrics.py" >"$H/metrics.log"
python3 -B "$H/check.py" >"$H/check.log"
python3 -B "$H/diff.py" | tee "$H/diff.log"
python3 -B "$H/bench.py" >"$H/bench.log"
python3 -B "$H/pipeline.py" >"$H/pipeline.log"
```

主机 CTest 26/26。16 日 05 #9 恢复片段重建由接受变为拒绝，去掉额外远处候选的 two.cpp 复核结果相同。06 #13 在试用回退后仅下一帧调整推理裁剪。8 段常规及 34 个构造样本非耗时字段一致，十车可见帧 IoU 均值保持 0.788304。控制器 P95 2.139 → 2.176 微秒，耗时范围见复查报告。对照输出在 A/v2，新结果在 A/v3，汇总及慢放在 H。下列 SHA-256 依次记录五段输入、模型、配置、可执行文件、离线关键实验与结果。

```text
CB4A8EC69CE92016439726F71974D950B61517B2EF795B6FCFED6A8C2539183F  /home/u20/share/20261216_04.mp4
56E19439CC78EFD05B3E0C7E0DFDE11AC113A5F1F162DB3C6EE47D142F396E39  /home/u20/share/20261216_05.mp4
45C48AC13395A968297B1438410637EF184035624093C345FF1806747479FDBC  /home/u20/share/20261216_06.mp4
81F5C005D21F84B79BA4616E50E19AD09BED2ABEF8AAA19C4FC3503774D1CE0A  /home/u20/share/20261217_01.mp4
21936D312ED8332F8C8C6B7CB974F3F4D920AAA8D9B36C57FEE071E58C35D595  /home/u20/share/20261217_04.mp4
72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/head.onnx
2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/search_backbone.onnx
3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/template_backbone.onnx
3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261  /home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack/manifest.json
43b80c6bbc6b3f1cf720f7633fa6dfe4c0a1df3b5e6a6a57cd8709abc25ccba4  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/yolov8n-visdrone9-416.onnx
e7fda96f477aad7e5e6a66b6a802cead17fada744d547f4eac8e7beeffdcec9e  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/detector-manifest.json
41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992  /home/u20/single-object-tracking/artifacts/x86-debug-models/detector416/visdrone9.txt
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  rk3566/nanotrack_v3/config/visible-guarded-tracking.conf
78b79deda8747975f8b389d74e8a1e4e777eff4297e5e392ce11f62db16e4429  /home/u20/single-object-tracking/artifacts/field-1217/v2/replay
6b47aac73e614a6a75ca748b719e09a1fbb974993cc583cd4499909a307dcfd7  /home/u20/single-object-tracking/artifacts/field-1217/v3/replay
5f257d7a658c2819d731c2313df100658f16ba131e2ed4d3998bed3f121e2acc  /tmp/field1217/test_adaptive_display_box
1cfb2b64214056256689c46f6b1c2982f8a00855948433b233740a0c0ce095ea  /tmp/field1217/test_long_term_controller
531bc7b837e723b57eb86cba6b757383205db33fba4b6218104a1bfda5b69bca  /home/u20/single-object-tracking/artifacts/field-1217/followup/old-field
6fef54d73b32342502f29177e163f4a0138839a8f867f9eabaf88f8bea6e94e7  /home/u20/single-object-tracking/artifacts/field-1217/followup/old-cost
586b0763af5e522e475c2674ae05cc7dede44b2c5236dd2f80015bded48cea23  /home/u20/single-object-tracking/artifacts/field-1217/followup/old-two
b8966fd8442a78391eb10d4ba48af657688cea75c11f49a25504b8e4b9d6ca3f  /home/u20/single-object-tracking/artifacts/field-1217/followup/v3-field
8826ca4ab248e82c840d3dc6fb954deb917250a98d985f1358e3002ebbbcb0da  /home/u20/single-object-tracking/artifacts/field-1217/followup/v3-cost
fc363797e02c9f7a0bd7a0498c4de67779942cc24ef8e987ec0eebd283af919d  /home/u20/single-object-tracking/artifacts/field-1217/followup/v3-two
44b3ad0962196b8a9da2bfe84b2edc83959ed7f484ba0caf2bf1bc859d012913  /home/u20/single-object-tracking/artifacts/field-1217/followup/prior-bench
8cfae74fecc4713356b915a4f036073dfc5f5b33c00f71b447d316924e784d2a  /home/u20/single-object-tracking/artifacts/field-1217/followup/v3-bench
eebdf1ff6717c41594cf842784940e28a5eaa0dad9b739f428ff9df5c1a8f8cd  /home/u20/single-object-tracking/artifacts/field-1217/followup/field-review.mp4
ad2732bd10280662b71b2de7cca17a353c5170279ad7a63b2e250e4a9dd8cd7f  /home/u20/single-object-tracking/artifacts/field-1217/followup/old.field
a7b69c1eea0198bea987a671053938900b5a7613acd56b1160c2e3fbd1d42e49  /home/u20/single-object-tracking/artifacts/field-1217/followup/v3.field
d263257368b4cdd9448aae9e155d1eca8bb7b1cd12b7395a9ce4a6130d27c953  /home/u20/single-object-tracking/artifacts/field-1217/followup/visibility.csv
a02e261a5fc284b9466d59dec0399477db1858cfd0ae6809ab9fa786d9d11ad0  /home/u20/single-object-tracking/artifacts/field-1217/followup/diff.log
b1491536ebe689b1b059391a7b972dbf6a85946c36147e16f5b47f88e9c3fa6b  /home/u20/single-object-tracking/artifacts/field-1217/followup/bench.log
5e462cea9690fd489d85b386191e68358273e002628da045f97f22321fced78b  /home/u20/single-object-tracking/artifacts/field-1217/followup/cost.log
7c5050cfdf748682354a6dffa991da79a5668a23f59bfb59596942db80ef1290  /home/u20/single-object-tracking/artifacts/field-1217/followup/pipeline.log
```

### Handoff

本次仅修改本分支的显示候选、恢复复核、诊断标志与测试。未合入 main，未交叉编译或部署。五个源录屏是现场旧版输出，未当作原始算法输入。候选表和短片段状态只能近似重建，未证明新裁剪能持续锁住原车。夜间失锁、003/004 及拥挤场景恢复时长仍需复查。下一步在可用时由人工对照同色邻车、连续遮挡、夜间车灯，验证实际控制与耗时。

## 2026-12-29T09:27:56+08:00 · Road3-RC1 合入 main

- 工作树 /home/u20/single-object-tracking/.worktrees/road3-rc1-main，分支 codex/road3-rc1-main。以 main@4f4e8a2ad0117f76af3754337c8dd0f3ad51a8d4 执行 git merge --no-commit --no-ff Road3-RC1（8512dd69849ac25e31e1961bc1f0e6ddc616d571）。合并结果由 Road3-RC1-main^{commit} 定位。
- 保留点选初始化和 Road3 骑行者测试。与原标签相比，运行源码、配置和测试无差异。按用户要求纳入部署模型，未引入训练权重。
- 输入包 ec8e7cbbf6e2688e9c62a962930fda4d6543e95d47abdf6c078d7d7ee6af4d5e  /home/u20/single-object-tracking/artifacts/road3-rc1/release/packages/Road3-RC1-inputs.tar.gz。在 /home/u20/single-object-tracking/artifacts/road3-rc1/release/packages 执行 sha256sum -c ARCHIVES.sha256，三包通过。解包后 SHA256SUMS 通过。下列路径相对 rk3566/nanotrack_v3/deploy/road3-rc1，sha256sum -c config/inputs.sha256 及 Git 暂存内容逐项比对均通过。

~~~
64cc7fbaaa51924f3b6903c3faa34a839bf646183d3b4e97513b7ce6a47f06d9  config/controller.conf
68a1d966d6bb3ebf5f8cbeac7119bdf5cade531e3a4f237c6b50a9227683c869  config/production-deployment.conf
82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254  models/detector/detector-manifest.json
37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0  models/detector/detector-rk3588-int8.rknn
77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2  models/detector/road3.txt
4da379f54093d79f02775e90bfea33ebee0837c6fc73a324499279b4c57807c5  models/nanotrack/head.rknn
3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261  models/nanotrack/manifest.json
d3cb0e3879df6a1272adb59bf501324f1f8f55b58309d3c4da4a731b600973ee  models/nanotrack/search_backbone.rknn
eaf7f80f134d4ba5016b2c33620a631111a4143d5f4fdcea744ddc77bf137d55  models/nanotrack/template_backbone.rknn
~~~

主机回归 35/35 通过，日志 /tmp/rc1-main-1229.log。命令和重点测试程序 SHA-256 如下。

~~~
cmake -S "rk3566/nanotrack_v3" -B "/tmp/rc1-main-1229" -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR="/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122" -DCMAKE_BUILD_TYPE=Release && cmake --build "/tmp/rc1-main-1229" -j6 && ctest --test-dir "/tmp/rc1-main-1229" --output-on-failure
2ec32d50ff07f22421543ade2ae5b990c23aa22dac508c0892c26f1f7276c6d6  /tmp/rc1-main-1229/test_a8_adapter
9c48ab348a2f25e8bd9dbab34742c2b469353df894600dc1274ddc8b3bf1c425  /tmp/rc1-main-1229/test_long_term_runtime
~~~

Handoff 本次只验证主机和交付输入完整性。未新增板端或吊舱验收证据，未调整生产交接。
