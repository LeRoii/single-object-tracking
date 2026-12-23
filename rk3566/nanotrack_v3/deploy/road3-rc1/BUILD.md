# Road3-RC1 构建与交接

仅限 RK3588 A8 可见光。仓库路径 `rk3566/nanotrack_v3` 中的目录名不表示本次 SoC。下面给出 Bash 复现方式。所有输出用独立新目录。复制路径按各机实际位置替换，校验值不能跟着路径改变。

## 先核对来源

在包含标签的仓库中读 `Road3-RC1^{commit}`。与交接单、协调者记录、`SOURCE` 文件的 40 位提交逐项核对，不能以可移动分支名代替。Git 的独立研究版本为 `39116ca93340f09438753d5fb0f4a2a911ae0fb0`。交接根 `/home/u20/single-object-tracking/artifacts/road3-rc1/release` 的 `packages` 内按用途分三个 gzip 包。

| 文件 | 用途与排除项 |
|---|---|
| `Road3-RC1-inputs.tar.gz` | 9 个应用输入、摘要和版本，无可执行程序。板端和交叉编译均使用 |
| `Road3-RC1-board.tar.gz` | 原生 Debug、可视化、离线验证源和测试。另需指定版本的两个外部头、设备 RKNN 运行库、OpenCV 和测试输入 |
| `Road3-RC1-sdk.tar.gz` | 生产 `ai_alg` 源码覆盖层、启动隔离和打包器。另需原 SDK 和预编译宿主。禁止把整个目录装机 |

在可信交接单上核对 `ARCHIVES.sha256` 自身及分包摘要，使用独立的空目录。可只传本任务所需的两份包及摘要表。将 `pair` 设为 `board` 或 `sdk`，`RC_COMMIT` 和 `ARCHIVES_SHA` 从交接记录取得，不能直接信任收到的归档。

```bash
set -euo pipefail
: "${RC_COMMIT:?}" "${ARCHIVES_SHA:?}" "${packages:?}" "${pair:?}"
case "$pair" in board|sdk) ;; *) exit 2 ;; esac
work=$(mktemp -d "$HOME/road3-rc1.XXXXXXXX")
cd "$work"
printf '%s  %s\n' "$ARCHIVES_SHA" "$packages/ARCHIVES.sha256" | sha256sum -c -
for name in inputs "$pair"; do
  file=Road3-RC1-$name.tar.gz
  (cd "$packages"; grep -F "  $file" ARCHIVES.sha256 | sha256sum -c -)
  tar -xzf "$packages/$file"
  (cd "$name"; sha256sum --quiet -c SHA256SUMS; grep -Fx "commit=$RC_COMMIT" SOURCE)
done
cmp inputs/SOURCE "$pair/SOURCE"
(cd inputs; sha256sum -c config/inputs.sha256)
stage=$work/inputs
```

## 主机复现

实际环境为 Ubuntu 22.04.5、Linux 6.8.0-149-generic x86_64、i5-9400F 六核、GCC 11.4、CMake 3.22.1、OpenCV 4.5.5（`/usr/local`）、Python 3.10.12、NumPy 1.26.4、ONNX Runtime CPU 1.19.2。`tools/road3_host` 通过 Git 取 `98ea1a54a38c73eb936cfae49d38268f4daf9395` 的 `x86/rknn_api.h`、`src/rknn_api_onnx.cpp`、`src/onnx_rknn_bridge.py`。该提交不在 RC1 祖先链。单独解压板端源码不能构建这条主机路径。历史 V9.7 对照程序、标注和视频依赖下列只读路径。重跑无需训练和重新量化。

```bash
set -euo pipefail
R=/home/u20/single-object-tracking
RD=$R/.worktrees/road3-rc1/rk3566/nanotrack_v3
DD=$RD/deploy/road3-rc1
RC=$R/artifacts/road3-rc1
PD=$RC/release
RS=$(mktemp -d "$RC/replay.XXXXXXXX")
RM=$RS/stage
A=$R/artifacts/detector-road3-rk3588-20261218
K=$A/road3-v81
C=$A/road3-v84c
T=$R/artifacts/rk3588-debug-deploy/nanotrack
YO=$A/onnx/yolov8n_refine_r1-640/detector.onnx
N96=$A/road3-complex-lanes/bench
Z=$A/road3-complex-passing/bench/verified97
S=/home/u20/sot-data
V=$R/data/occ_video_1
RA=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts
SDK=$RA/direction-debug-20261119
RKII=$R/artifacts/board-validation/ten-car-main-debug-integration-20261122
A8LIB=/home/u20/.codex/attachments/d3a6e0ed-3d7e-4e5c-ba3d-ab120c198476/libviewlink.a
P=$R/.venvs/yolov8-visdrone/bin/python
export PYTHONPATH="$RD/tools:$R/.venvs/yolov8-visdrone/lib/python3.10/site-packages"
export PYTHONDONTWRITEBYTECODE=1
cd "$RD"
rev=$(git rev-parse 'Road3-RC1^{commit}')
test "$(git rev-parse HEAD)" = "$rev"
test -z "$(git status --porcelain)"
git cat-file -e '98ea1a54a38c73eb936cfae49d38268f4daf9395^{commit}'
(cd "$PD/packages"; sha256sum -c ARCHIVES.sha256)
tar -xzf "$PD/packages/Road3-RC1-inputs.tar.gz" -C "$RS"
mv "$RS/inputs" "$RM"
(cd "$RM"; sha256sum -c SHA256SUMS; sha256sum -c config/inputs.sha256)
python3 -B "$DD/export.py" "$RM" "$RS/check" --commit "$rev"
cmp "$RS/check/ARCHIVES.sha256" "$PD/packages/ARCHIVES.sha256"
cmake -S . -B "$RS/debug" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON \
  -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR="$SDK" \
  -DRKNN_INCLUDE_DIR="$RKII" -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$RS/debug" --parallel 2
ctest --test-dir "$RS/debug" --output-on-failure
cmake -S tools/road3_host -B "$RS/host" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DROAD3_HOST_CLI=ON -DA8_SDK_INCLUDE_DIR="$SDK"
cmake --build "$RS/host" --parallel 2 --target road3_rc1_offline road3_host_replay \
  road3_host_cli road3_rc1_invalid_init
"$RS/host/road3_rc1_invalid_init"
python3 -B "$DD/audit.py" --stage "$RM" --onnx "$T" "$YO" \
  "$K/checked-d1/host-manifest.json" --binary "$RS/host/road3_rc1_offline"
```

主机 Release 为 `-O3 -DNDEBUG`，用于 ONNX 模拟。调试测试用 `-g`。主机桥开启 `NANOTRACK_HOST_DISPLAY_CADENCE`，仅 `--cadence30` 才覆盖显示统计采样，下面的固定延迟和异步回调都使用实际运行耗时。主机 Debug 和真实设备不要共用测试输出。以下命令按组展开等价于逐例运行，脚本不覆盖既有结果。

```bash
common=(--history "$Z" --stage "$RM" --tracker "$T" --detector "$YO"
        --host-manifest "$K/checked-d1/host-manifest.json"
        --replay "$RS/host/road3_host_replay" --adapter "$RS/debug/test_a8_adapter")
"$P" -B "$DD/verify_replay.py" "${common[@]}" --sot "$S" --occ "$V" \
  --out "$RS/fixed" --case all
clips=("$P" -B "$DD/verify_clips.py" "${common[@]}" --segments "$N96/all_segments"
       --archive "$RS/fixed/archive.json" --out "$RS/clips")
"${clips[@]}"
"${clips[@]}" --verify
for batch in async serial; do
  python3 -B "$DD/offline.py" "$RS/host/road3_rc1_offline" "$RM" "$RS/$batch" \
    --occ "$V" --sot "$S" --onnx "$T" "$YO" "$K/checked-d1/host-manifest.json" --case all
done
"$P" -B "$DD/summarize.py" --study "$RS" --data "$R/data" --vehicle "$A/vehicle-v1" \
  --out "$RS/baseline.json"
```

原两轮的并行负载不同。以上顺序用于复现方法，不能强求异步帧序和耗时逐位一致。只检查存档可在上述环境中将最后一条的 `--study` 换成 `"$RC/study"`，`--out` 使用新文件。逐条核对视频、模型及结果摘要。`--case archive` 仅重放已存输出到两个适配器，`verify_clips.py` 不带 `--verify` 时才重新推理。

### 主机预链接、假运行库和隔离预检

```bash
a=$RS/sdk-link
python3 -B "$DD/audit.py" --export-ai "$a/ai_alg"
mkdir -p "$a/ai_alg/include"
cp "$C/sdk/ai_alg/include/"{native-lib.h,rknn_api.h} "$a/ai_alg/include/"
cmake -S "$a/ai_alg" -B "$a/build" -DPLATFORM_TYPE=A8 \
  -DCMAKE_CXX_FLAGS="-I/usr/local/include/opencv4" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$a/build" --parallel 1
c++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -I"$a/ai_alg/include" tests/road3_rc1_link.cpp \
  -Wl,--whole-archive "$a/build/libAI.a" -Wl,--no-whole-archive -Wl,--no-undefined \
  -lpthread -ldl -L/usr/local/lib -lopencv_imgcodecs -lopencv_video -lopencv_imgproc \
  -lopencv_core -o "$a/test_link"
"$a/test_link"
python3 -B tests/road3_rc1_init.py --sdk "$C/sdk/ai_alg/include" --lib "$a/build/libAI.a" \
  --opencv /usr/local/include/opencv4 --stage "$RM" --output "$RS/init-fixture1"
pkg=$RS/check
(cd "$pkg"; for group in inputs board sdk; do tar -xzf "Road3-RC1-$group.tar.gz"; done)
python3 -B tests/road3_rc1_packaging.py --export "$pkg" --native-header "$SDK/native-lib.h" \
  --host-lib "$A8LIB" --old-app "$RA/main-a2cdefa-a8-20261122/viewlink_app"
```

上述 `init` 使用内存中的模型接口替身，异常入口及只执行 `--check` 的启动测试均不涉及设备。另将 `tests/road3_rc1_link.cpp` 中 `int main()` 之前的拒绝调用桩编成静态库，替代下节 `RKNN_LIBRARY` 在 x86 复建板端源码包。只能执行 CTest、非法入口检查和 `preflight`，该替身被调用会终止。板上严禁使用这些桩。

### 主机交互入口复验

主机 `road3_host_cli` 仅用于 ONNX 交互测试。`src/main.cpp` 的 GTK 兼容修复后 SHA-256 为 `59b632f06b31f5b1972827d4b33d4053deee4d3068597b3306a1c6616bfb4a1a`，导出器只允许 V9.7 三个源码目录中这一个固定文件有差异。主机原有二进制不用于板端。可使用既有的独立虚拟屏幕操作记录复验。必须使用专用临时显示，禁止向工作桌面发送按键。`gui/trial3/command` 是实际主机模型和视频参数，`gui/trial3/files.sha256` 可核对输出。自动操作的播放帧数随时序变化。可在上文主机复现环境用以下命令。`RS` 必须为新的输出目录，所需 Xvfb、XTest 和 GTK 只用于测试。

```bash
export RS RD V T RM YO K
mkdir "$RS/gui"
cp "$RC/study/gui/"{check.sh,key.cpp} "$RS/gui/"
c++ -std=c++17 -O2 -Wall -Wextra -Werror "$RS/gui/key.cpp" -lXtst -lX11 -o "$RS/gui/key"
unset WAYLAND_DISPLAY
xvfb-run -a -e /dev/stderr -s '-screen 0 1440x900x24 -nolisten tcp' bash "$RS/gui/check.sh" repeat
```

## 开发板原生 Debug 和离线验证

由板端对话在具备完整原生开发环境的独立 RK3588 上操作。此处是待执行步骤。不能把吊舱当开发板。仅在设备识别、输入摘要和板端运行库确认后开始。使用上文 `pair=board` 的工作目录，Bash、CMake ≥3.16（以下 `ctest --test-dir` 使用 ≥3.20）、C++17、Python 3、OpenCV（含 video、videoio、highgui、imgcodecs、可用解码器及图形桌面）、RKNN 头和动态库。板端输入目录由本地离线拷贝获得，`V` 只需 `1.mp4`，`S` 需要大小写准确的 12 个序列，见 [视频清单](offline-videos.sha256) 和 [起帧与 ROI](offline-cases.plan)。视频与真值都不进入运行包。

| 外部编译输入 | 主机参考位置 | SHA-256 |
|---|---|---|
| SDK 接口头 | `$SDK/native-lib.h` | `32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f` |
| 原生调试所用头 | `$RKII/rknn_api.h` | `c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a` |
| 生产 SDK 头 | `$C/sdk/ai_alg/include/rknn_api.h` | `370180a3f07ce4a768527a8c2d6506becd0a0047959b37714b6028e5ebf250b1` |
| A8 预编译宿主 | `$A8LIB`，SDK `A8_libs/libviewlink.a` | `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040` |

两个 RKNN 头确有差异，禁止混用。`native-lib.h` 通过引号包含 `rknn_api.h`，板端务必把前者放入只含接口头的目录。按现有 SDK 使用权限从本机准备或核对板上已有文件。外部头及原宿主二进制不提交 Git。板端若必须改头或运行库，先记录差异，不能默认为等价。

```bash
: "${SDK:?}" "${RKII:?}" "${RKNN_LIBRARY:?}" "${V:?}" "${S:?}"
cd "$work"
test "$(uname -m)" = aarch64
tr '\000' '\n' </proc/device-tree/compatible | grep -Fx rockchip,rk3588
uname -a
test ! -e "$SDK/rknn_api.h"
printf '%s  %s\n' 32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f "$SDK/native-lib.h" \
  c48e11a6f41b451a5fd1e4ad774ea60252d3d94f78bee9b21ea3d21b21deba9a "$RKII/rknn_api.h" | sha256sum -c -
lib=$(readlink -f "$RKNN_LIBRARY")
sha256sum "$lib"
c++ --version
cmake --version
python3 --version
b=$work/debug
d=$work/board/deploy/road3-rc1
out=$work/results
mkdir "$out"
cmake -S "$work/board" -B "$b" -DCMAKE_BUILD_TYPE=Debug \
  -DENABLE_RKNN_RUNTIME=ON -DRKNN_INCLUDE_DIR="$RKII" -DRKNN_LIBRARY="$lib" \
  -DBUILD_TESTING=ON -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR="$SDK" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON 2>&1 | tee "$out/configure.log"
cmake --build "$b" --parallel 2 --target all road3_rc1_offline road3_rc1_invalid_init \
  2>&1 | tee "$out/build.log"
ctest --test-dir "$b" --output-on-failure 2>&1 | tee "$out/ctest.log"
sha256sum "$b"/{CMakeCache.txt,compile_commands.json,nanotrack_v3,test_a8_adapter,road3_rc1_offline,road3_rc1_invalid_init}
ldd "$b/road3_rc1_offline" | tee "$out/loader.txt"
"$b/road3_rc1_invalid_init" 2>&1 | tee "$out/invalid.log"
python3 -B "$d/offline.py" "$b/road3_rc1_offline" "$stage" "$out" --case preflight
sha256sum "$out/preflight/effective.json"
```

确认 `CMAKE_CROSSCOMPILING` 为假，最终解析的 `librknnrt.so` 确与指定文件相同，记录所有依赖及其摘要、编译参数、CPU/NPU/温度和版本。不能只看 `ldd` 或模型预检。使用可交互桌面打开原生调试界面，选择 car_003 附近小车（源图首帧近似 `986,669,40,38`）。`r` 后拖动并回车，选区界面 `c` 取消选择，`n` 单步，空格播放或暂停，`q` 退出。记录实际 ROI、选择时间、暂停、重选和关闭行为。核对自动类别、遮挡和日志。该程序不直接运行 A8 回调。

```bash
"$b/nanotrack_v3" --video "$V/1.mp4" --interactive \
  --model-dir "$stage/models/nanotrack" --controller-config "$stage/config/controller.conf" \
  --sensor visible --camera-motion false \
  --detector-model "$stage/models/detector/detector-rk3588-int8.rknn" \
  --detector-manifest "$stage/models/detector/detector-manifest.json" \
  --detector-labels "$stage/models/detector/road3.txt" --detector-conf 0.25 --detector-nms 0.45 \
  --output-boxes "$out/interactive.csv" --session-metadata "$out/interactive.json" \
  >"$out/interactive.log" 2>"$out/interactive.err"
python3 -B "$d/offline.py" "$b/road3_rc1_offline" "$stage" "$out" \
  --occ "$V" --sot "$S" --case all | tee "$out/replay.log"
find "$out" -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum >"$work/results.sha256"
sha256sum "$work/results.sha256"
```

- 24 例应各保留 `command.json`、`out.log`、`err.log`、`run/frames.csv`、`effective.json`、`result.json`。可按单例 `--case car_003` 等分开执行，不重用已完成的输出目录。追溯原视频零基帧号，记录实际读帧数与首次失败。绝不传 `--onnx`。缺视频或 GUI 要标为未覆盖。
- 分开记录模型加载、推理、端到端回调和人工交互结果。三图与 YOLO 应报告同一真实 API/驱动，`target=rk3588 quantized=1 outputs=6`，检查检测命中、模板/搜索/头真实执行。复核 201 项、控制授权、三框和接口，特别是不可用仍内部预测和可用却无观测的帧。没有真值时不报告精度或正确重捕。
- 发给协调者板端证据提交、完整构建和运行命令、日志路径与校验表、依赖/模型/输入身份、环境、回归与已知问题。区分预热、INIT、DO 的 P50/P95/P99/最大值、最慢帧、间隔、批次年龄与陈旧数。确认开发板实测是否足以交接由板端和协调者决定。未通过不得按本候选继续生产交付。

## 锁定后才允许的 A8 生产编译

以下为交叉编译对话的模板。尚未执行。由协调者先确认板端记录和源码、输入、适配器、已知风险，给出可核对的锁定提交。`BOARD_RECORD`、`LOCK_COMMIT` 均为 Git 完整 ID。打包器只查格式与文件，不校验授权语义。必须先读两份记录，确认该板端交付仍是最新，且明确允许本版 A8 生产编译。既有公共契约的旧模型或历史设备实验不能代替本次授权。

历史环境为 WSL 的 A8 SDK、Buildroot AArch64 GNU 10.3、OpenCV 3.4.15 静态库。实际版本和库库存由编译方核验。A8 接口头和 `libviewlink.a` 必须匹配上表。RKNN 链接库与设备上的运行库分开记录，不能将 sysroot 的链接副本随包替换设备运行库。根据上文 `pair=sdk` 取包，以下只在隔离 SDK 副本执行，保留原工程不变。

```bash
: "${BOARD_RECORD:?}" "${LOCK_COMMIT:?}" "${DEPENDENCIES:?}"
original=/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker
tool=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu
build=$work/isolated
mkdir -p "$build/ai_alg"
(cd "$original"
  cp -a CMakeLists.txt run.sh cross_A6_A8.cmake include src A8_libs "$build/"
  cp -a ai_alg/include ai_alg/sr_include ai_alg/include_A6_A8 "$build/ai_alg/")
cp -a "$work/sdk/ai_alg/." "$build/ai_alg/"
cd "$build"
printf '%s  %s\n' \
  32be8b05a8bf008701679de793135f2adbb5452841441bde34d2cedf49dca38f ai_alg/include/native-lib.h \
  370180a3f07ce4a768527a8c2d6506becd0a0047959b37714b6028e5ebf250b1 ai_alg/include/rknn_api.h \
  fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040 A8_libs/libviewlink.a | sha256sum -c -
test -e A8_libs/libopencv_video.a
"$tool-gcc" --version
"$tool-g++" --version
printf '\nset_target_properties(viewlink_app PROPERTIES SKIP_BUILD_RPATH TRUE BUILD_WITH_INSTALL_RPATH FALSE INSTALL_RPATH "")\n' >> CMakeLists.txt
sha256sum CMakeLists.txt run.sh cross_A6_A8.cmake ai_alg/CMakeLists.txt > "$work/build-inputs.sha256"
BUILD_JOBS=4 ./run.sh --platform A8 --no-install > "$work/build.log" 2>&1
app=$build/build_A8/viewlink_app
helper=$work/with-video-config
"$tool-gcc" -std=c11 -O2 -Wall -Wextra -Werror "$work/sdk/runtime/with-video-config.c" -o "$helper"
"$tool-readelf" -dW "$app"
"$tool-nm" -g --defined-only "$app" | grep -E ' (tracker_detector_init|do_tracker_detector|sr_model_init|sr_infer_frame)$'
sha256sum "$app" "$helper" build_A8/ai_alg/libAI.a "$work/build.log" "$DEPENDENCIES"
python3 -B "$work/sdk/package.py" --commit "$RC_COMMIT" \
  --board-record "$BOARD_RECORD" --coordinator-lock "$LOCK_COMMIT" \
  --inputs "$stage" --host-lib "$build/A8_libs/libviewlink.a" \
  --native-header "$build/ai_alg/include/native-lib.h" --app "$app" --helper "$helper" \
  --dependencies "$DEPENDENCIES" --out "$work/Road3-RC1-A8.tar.gz"
(cd "$work"; sha256sum -c Road3-RC1-A8.tar.gz.sha256; tar -tzf Road3-RC1-A8.tar.gz)
```

1. 先查实际 SDK 的根工程、包含顺序、软链接、工具链、源文件、脚本是否另行安装/剥除符号，`libopencv_video.a` 等库是否齐全。只对独立副本做必要构建适配，记录所有变更。不得套用旧的 trace、`--wrap`、SDK 原 `ai_alg/source`、旧模型或捕获逻辑。不要改锁定源码。若头、宿主或源需更换，退回协调者核准。保留 `CMakeCache.txt`、编译行、`link.txt` 和链接图。核对 `ai_alg/road3` 的 24 个目标文件、C++17、`-O2 -DNDEBUG`、`AI_PLATFORM_NAME=A8` 和 `AI_PLATFORM_A8`。避免后来附加的调试宏或优化参数覆盖。
2. 跟踪中的 LK 使用 `calcOpticalFlowPyrLK`。链接时 `opencv_video` 必须在 `imgproc/core` 前，检查 SDK 静态库组（包括 ade、ittnotify、tegra_hal、zlib 等传递依赖）、rknnrt、pthread、dl、yaml-cpp、spdlog 和宿主媒体依赖。主机可链接不保证旧版 SDK 可编译。用未 strip 的可执行文件供 `nm` 检查四入口，不能有调试包装、RPATH/RUNPATH、测试数据或旧根。只运行静态审计和打包，不执行目标 ELF。
3. `DEPENDENCIES` 指向事先核准的设备依赖 SHA-256 表，格式为 64 位小写十六进制、两个空格、设备绝对路径。至少有且只有一个 `librknnrt.so`，同时核对当前设备 ABI 兼容的系统库。按实际 DT_NEEDED 和依赖闭包添加必要非系统库，只有获准随包提供的库才使用逐个 `--lib /absolute/path/libxxx.so.N`。表中不能与本地库同名。不要打包 glibc、系统加载器或 RKNN 运行库。生成的 `VERSION` 记录直接依赖，人工预检加载器并记录实际解析路径与逐库摘要。检查本机现成用户空间兼容性，不能从历史路径推定设备完整状态。
4. 仅输出 `Road3-RC1-A8.tar.gz` 及校验和、构建报告。运行包内容为 `bin/viewlink_app`、无 setuid 的 `bin/with-video-config`、需要的 `lib`、冻结 `config` 与 `models`、`VERSION`、`dependencies.sha256`、`SHA256SUMS`、手动启停脚本、`OPERATE.md` 和空的日志与私有配置目录。无源代码、构建脚本、离线程序、调试工具、数据或历史目录。将生产提交和校验表交还协调者。不开板端复测，不连接或启动真实吊舱。

## 历史设备参考与边界

- `$C/service-final.log` SHA-256 `c70a9e3c9703f41716ad5a448e2287d804b5f04b0de613eceba2e5c950164f42` 对应历史 `forlinx,ok3588`、`rockchip,rk3588`、Linux 5.10.66、AArch64，`/usr/lib/librknnrt.so` 为 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。`$C/logs/s1v84.stdout` SHA-256 `af70cf4bf27b69e31d81ef15d8615fa26548a66b2fc2885edf9f46482613cec6` 为历史 API 1.6.0 / 驱动 0.7.2。`$RA/manual-1912/environment.txt` SHA-256 `67778be4946a92bccfaf56aaf454e9bf0c12b55fc65f920cb6a117236ec3669d` 仅作老依赖定位。
- 历史 `$R/artifacts/pod-main-5e24d55-20261215/big-19700101-130945-3368-du37gl/stderr.log` SHA-256 `efdcec22f3724dfd71bf55379b7d6275232560d7ad023709d3dbff6c536cbd96`。旧可执行程序 `ac123e5805b9b4fd487c6116e65350ba8d80efb625f2c437b7a84dffe7fa51d7` 是 VisDrone9 版本。仅用于核对调用格式。宿主配置含设备私有信息，不在源码、模型和交接包中提供。
- 新设备记录必须重新取得。运行时用当次设备的 `/param_data/systemconf.ini` 私有副本。人工按 [操作卡](runtime/OPERATE.md) 预检。未完成设备验证、生产编译及人工验收前，不能把任何历史值当作 RC1 实测。
