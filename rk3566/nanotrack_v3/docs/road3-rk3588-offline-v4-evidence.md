# RK3588 离线对照复核清单

对应[结果和适用边界](road3-rk3588-offline-v4.md)。实验于 2026-12-19 在主机发起，时区 +08:00。设备时钟显示 1970，日志中的设备日期不可代替实验时间。源代码位于 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking` 的 `rk3566/nanotrack_v3`，分支 `codex/detector-road3-rk3588`。初始基线 e77e06c018114f5d0e3ef1d0ad1edb962015cf22。训练及转换代码 `e094c34678b72f959d6fc34b2d39bc2c3d01b05a`，独立探针 `4713dc2fc7012d22e5ccca632d702bcf61c4bcb6`。统计代码与本文一起提交。

## 工件和入口

```bash
set -eu
R=/home/u20/single-object-tracking
W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218
V=$A/road3-v4
D=$V/pod
P=$R/.venvs/yolov8-visdrone/bin/python
RK=$R/.venvs/rknn-convert/bin/python
Q=$A/review-metrics-v3/labels-v3
B=$A/host-reviewed-no-iou
export R W A V D P RK Q B PYTHONDONTWRITEBYTECODE=1 OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
cd "$W/rk3566/nanotrack_v3/tools"
(cd "$D/payload" && sha256sum -c ../retained.sha256)
```

- `$Q/locked-calibration/truth.jsonl` SHA-256 为 `bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818`，`$Q/calibration.jsonl` 为 `4b72f54728bdd1a82d65592a884cae7158b93eaaebbc69e94c8cfbb7f95ac122`。300 张，18 组。480 张自动代理 `$A/unmasked/proxy.jsonl` 为 `388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab`。
- `$R/data/occ_video_1/1.mp4` 为 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`，`$A/vehicle-v1/identity.json` 为 `03dfd2fa385e1b7dc88736aa43c5e2f8d08300b05227abeaf0ebf30683f0dcd4`。十车索引 `vehicle.jsonl` 为 `e50d9fc0b2ce356fbad24750ccb3f5c9a36ccc406d7b129f27e5ed8e17deae2a`。计时抽 j=0…49 对应的第 (53j mod 2710) 行，从零开始。事件按原轨迹逐目标选，片尾未返回只统计在不可见帧。
- `$B/road3_click_probe` 为 `cad4048f49eb715fbd372b00ef2f6a59171dfb076bfb9f3a96dae5299aa4fec4`，`$B/road3_decoder_probe` 为 `6087803d4a67b3b1164d8e5002e1d194a923ec2eebaae4179196ea254bb2a763`。
- 源模型 `$A/runs/yolov8n_refine_r1/weights/epoch70.pt` 为 `9ff6984eceef8f402d3858eabeff9c5ece92713a76f841d76f121953fa3ad3df`。8n 微调数据生成前逐项验算 data-v2 和 MOT 审计。1000 个原始训练 PTQ 窗口按 290 / 270 / 290 / 150 个分层选，最后为背景。11n 的 checkpoint、ONNX、PTQ 与 200 张训练替换的实际命令见[量化换样](road3-quant-watch.md)。
- `$D/payload/{old,v8,n11}` 来自 `$A/staged/{legacy,yolov8n_refine_r1-640-int8,yolo11n_refine-640-int8}`。fp8 与 fp11 同名替换精度后缀为 fp16。tune、fpt 分别来自 `$V/rknn8-{int8,fp16}`，q11 来自 `$V/quant-watch/candidate`。每个目录仅取 RKNN、标签和清单。balanced 使用 v8 相同 RKNN 与标签，仅将清单的 candidate 改为 [0.12,0.12,0.25]，初始化 [0.5,0.5,0.5]，重捕 [0.25,0.25,0.25]。不含发布所需独立校验或默认配置变更。

## 主机命令

已有报告请直接执行复核段。数据、训练和转换以新输出目录生成，下列变量为本次实际使用的路径。复现时保留现有输出，另选空路径，训练记录和模型封装哈希可能随时间和路径变化。

```bash
"$P" -B -m road3.fp_trainset --src "$A/data-v2" --ptq "$A/ptq-v2" --corrections "$A/mot-track-zero.json" --out "$V/trainset"
"$P" -m road3.ptq --dataset "$V/trainset" --side 640 --out "$V/ptq" --identity-only
(
  export PYTHONPATH="$A/packages:$W/rk3566/nanotrack_v3/tools" YOLO_OFFLINE=true YOLO_AUTOINSTALL=false YOLO_CONFIG_DIR="$A/settings" MPLCONFIGDIR="$A/mpl" OMP_NUM_THREADS=2 POLARS_MAX_THREADS=2 MKL_NUM_THREADS=2; cd "$A/weights" || exit;
  "$P" -u -m road3.train --data "$V/trainset" --model "$A/runs/yolov8n_refine_r1/weights/epoch70.pt" --out "$V/tune8" --epochs 4 --lr 0.00006 --warmup-bias-lr 0.0 --batch 8 --workers 2 --device 0
  "$P" -m road3.export --weights "$V/tune8/weights/best.pt" --side 640 --dataset "$V/trainset" --out "$V/onnx8"
)
for p in int8 fp16; do
  if [[ "$p" == int8 ]]; then cores=0,1,2; opts=(--ptq "$V/ptq"); else cores=3,4; opts=(); fi
  PYTHONPATH=$PWD MKL_NUM_THREADS=2 OMP_NUM_THREADS=2 taskset -c "$cores" "$RK" -u -m road3.convert --source "$V/onnx8" --dataset "$V/trainset" --out "$V/rknn8-$p" --unmasked "$A/unmasked" --review "$Q" --calibration-only --probe "$B/road3_decoder_probe" --source-commit e094c34678b72f959d6fc34b2d39bc2c3d01b05a --training-commit e094c34678b72f959d6fc34b2d39bc2c3d01b05a "${opts[@]}" > "$V/convert-$p.log" 2>&1
done
```

训练用 RTX 2060。末轮 best.pt 的 PT/ONNX 校验在 64 张图中匹配 546/546，最大 xywh 差 0.01069 像素以内，分数差 0.000017 以内。Toolkit2 2.3.2 逐张 C++ 解码对照在 FP16 人审 / 代理为 3725 / 5863 框，INT8 为 3749 / 5874。主机模拟和设备重载分别计分。复核划分只打开 calibration 和 unmasked，未重跑 frozen。

```bash
"$P" -B -m road3.static_fp --review "$Q" --proxy "$A/unmasked" --legacy-calibration "$A/rknn/legacy-cache/calibration" --legacy-proxy "$A/rknn/legacy-rebuilt/unmasked" --int8 "$V/rknn8-int8" --fp16 "$V/rknn8-fp16" --out "$V/static-tune.json" --check-only
"$P" -m road3.initialization_calibration --root "$Q" --predictions "$V/rknn8-int8/calibration" --binary "$B/road3_click_probe" --out "$V/initialization/tune.json" --check-only
"$P" -B -m road3.small_fp --review "$Q" --proxy "$A/unmasked" --int8 "$A/rknn/yolov8n_refine_r1-640-int8" --fp16 "$A/rknn/yolov8n_refine_r1-640-fp16" --out "$V/small-v8.json" --check-only
"$P" -m road3.recovery_tiers --artifacts "$A" --out "$V/tiers" --check-only
"$P" -m road3.pod_parity --pod "$D" --vehicle "$A/vehicle-v1" --rknn "$A/rknn" --out "$D/parity.json" --check-only
"$P" -m road3.pod_calibration --review "$Q" --pod "$V/pod" --binary "$B/road3_click_probe" --check-only
"$P" -m road3.pod_events --vehicle "$A/vehicle-v1" --pod "$V/pod" --check-only
"$P" -m road3.pod_selection --artifacts "$A" --binary "$B/road3_click_probe" --check-only
ctest --test-dir "$B" --output-on-failure
(cd "$W" && env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 /home/u20/single-object-tracking/.venvs/yolov8-visdrone/bin/python -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests)
```

计时原始日志 rounds.log、tuned.log 和 balanced.log 按每个 `BEGIN 模型.轮次` 到匹配的 `END 模型.轮次` 之间的行拆出独立日志，保留换行。对每个模型核对版本、输入、逐帧序号、分项计时之和和首轮 50 窗检测框。复核可以直接读留存的日志，避免重写已有报告。

```bash
"$P" - <<'PY'
import json, os
from pathlib import Path
from road3.pod_probe import summarize
d = Path(os.environ["D"])
for name in ("old", "v8", "n11", "q11", "tune", "balanced"):
    run = summarize([d/f"{name}.{i}.log" for i in (1, 2)], d/"payload", name, 500)
    assert run == json.loads((d/f"{name}.json").read_text())
    print(name, run["ms"]["total"])
PY
```

## 设备和复测边界

设备为用户指定的 ok3588，Linux 5.10.66 aarch64，RKNN 1.6.0 (9a7b5d24c@2023-12-13T17:31:11)，驱动 0.7.2，OpenCV 4.5.1。业务程序与看门狗 PID 1539 / 1540 在实验结束仍存在，没有启动、重启或修改它们。每组运行前检查进程及温度低于 70 ℃，日志可见采样最高约 57.3 ℃，未连续监测。独立程序只读离线文件，不接相机、跟踪服务、控制、串口或看门狗。没有开发板原生 Debug 或真实业务验收。仅在用户本轮授权范围内运行。设备与主机都验证 52 项文件内容一致，设备临时目录 `/tmp/road3.EZ042UmJ` 已清除，临时连接已关闭，证据保留在主机。

| 文件 | SHA-256 |
|---|---|
| /usr/lib/librknnrt.so | `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910` |
| /usr/lib/libopencv_core.so.4.5 | `a0742131913582f5210463539b5fa898bfee002fd73893204364456d39b174a3` |
| /usr/lib/libopencv_imgproc.so.4.5 | `b931e09d49408d7b81679bd295da6a3b1f3682f91427b72ed8a0a08db05448f9` |
| SDK ai_alg/include/rknn_api.h | `370180a3f07ce4a768527a8c2d6506becd0a0047959b37714b6028e5ebf250b1` |

吊舱未找到编译工具。独立诊断使用中转机已有 A8 工具链 GCC 10.3.0，源文件和 include 从上述探针提交取出。OpenCV 使用 sysroot 配套 4.5 头文件。原 SDK 另一组 OpenCV 头与链接库不匹配，未采用。该诊断程序不属于生产交叉编译产物。

```bash
cd /home/wjm/road3-exp.RbWhjSgl
SDK=/home/wjm/pod-main-5e24d55-20261215/sdk; CXX=/home/wjm/rk_cross_build_tools/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/aarch64-buildroot-linux-gnu-g++; "$CXX" -std=c++17 -O2 -g -Iinclude -I"$SDK/ai_alg/include" -I"$("$CXX" -print-sysroot)/usr/include/opencv4" -Wl,--gc-sections -Wl,--wrap=rknn_init -ffunction-sections -fdata-sections src/yolo_rknn_engine.cpp src/yolo_detector_adapter.cpp src/yolov8_postprocess.cpp src/sha256.cpp src/tracker_math.cpp tools/road3_pod_probe.cpp -lopencv_imgproc -lopencv_core -lrknnrt -pthread -ldl -o probe && sha256sum probe && "$CXX" -dumpfullversion
```

设备使用主机预解码的 416 方形 BGR 字节，不上传人审标签。另建新目录时，预先按上表准备模型和探针，可用以下命令再生成相同顺序的输入。正式复核用原始记录。cal 和 refs 子目录下的诊断清单把三类普通候选降至 .08，原清单不动。设备对照只更改普通候选并使用 kDisplayRefresh，完整框在主机分用途评分。

```bash
"$P" -m road3.pod_probe --out "$V/pod" --prepare "$A/vehicle-v1"
"$P" -m road3.pod_calibration --review "$Q" --pod "$V/pod" --binary "$B/road3_click_probe" --prepare
"$P" -m road3.pod_events --vehicle "$A/vehicle-v1" --pod "$V/pod" --prepare
(cd "$D/payload" && sha256sum cal/* > CALSUMS && sha256sum events/* > EVENTSUMS)
```

下列为设备侧原始调用的等价循环，需在另获授权的独立目录中先核验对应文件 SHA-256 和现场进程状态。计时 n=500，冒烟 n=2，标定 n=50。每次调用有超时，非零退出应停止该批。计时顺序 old、v8、n11、q11、q11、n11、v8、old，后续 tune 和 balanced 各两次。每次输出带 BEGIN/END 标记。下列命令只列核心推理步骤，温度及进程检查与设备状态采样由现场单独完成。各轮 PID 属于这次记录，勿作为其他设备上的固定条件。

```bash
set -eu
run_series() {
  run=$1
  m=${run%.*}
  echo "BEGIN $run"
  timeout 80 nice -n 10 taskset -c 4,5 ./probe input.bgr aaf721fe2f25b700eb183a736e30586386b7a2da6646eb4a219a1cfbe0f26f6e "$m"/*.rknn "$m"/detector-manifest.json "$m"/*.txt "$n"
  echo "END $run"
}
n=500
for tag in old.1 v8.1 n11.1 q11.1 q11.2 n11.2 v8.2 old.2 tune.1 tune.2 balanced.1 balanced.2; do
  run_series "$tag"
  sleep 1
done
run_batch() {
  m=$1
  prefix=$2
  manifest=$3
  folder=$4
  sums=$5
  shift 5
  for i in "$@"; do
    echo "BEGIN $prefix.$i"
    sha=$(awk -v fn="$folder/$i.bgr" '$2==fn{print $1}' "$sums")
    timeout 30 nice -n 10 taskset -c 4,5 ./probe "$folder/$i.bgr" "$sha" "$m"/*.rknn "$manifest" "$m"/*.txt 50
    echo "END $prefix.$i"
  done
}
# calibration.log
for m in v8 tune n11 q11 old fp8 fpt fp11; do
  case "$m" in old) manifest=old/detector-manifest.json;; fp*) manifest=refs/$m.json;; *) manifest=cal/$m.json;; esac
  run_batch "$m" "$m" "$manifest" cal CALSUMS 0 1 2 3 4 5
done
# events.log
for m in v8 tune n11 q11; do run_batch "$m" "$m" "cal/$m.json" events EVENTSUMS 0 1 2 3; done
# balanced.log 末段
run_batch balanced direct balanced/detector-manifest.json cal CALSUMS 0 1 2 3 4 5
```

## SHA-256 清单

相对 `$V`。模型和大文件均在 Git 外。全部三类标签与 v8/road3.txt 相同。`pod/retained.sha256` 包括所有上机输入的逐文件哈希。

```text
02f5c844c524135ad67a467d14c97660560257ee8dbda23352f2246c7a8ecb9a  trainset/report.json
93f14c5c4614367f82eeb9109fbff15e38495a9ad1c5194503f2fe5be7d6b67b  trainset/train.jsonl
06d30a380c269f9348f237f6e65aefc8f99898475a9166ce2f8ad436d639dd7b  ptq/calibration.json
30935bf35fce28d035893da6245a131ecc9004db319b6f6c125a1e62399e4cb1  ptq/samples.jsonl
0552f8eb823794da6d12a057c3c2bcce7339e035ab7101eea9f79d7c3f9cf60c  ptq/640.txt
5798c5603e8e4f1dc1bed2e46223f72b6cd97c5faf5859d73116a372a79639da  tune8/completed.json
f5f758f4d64f1fe413a028397fd89a9b778a4ba51eb4b292263e22991cb59e42  tune8/weights/best.pt
72dfb54bacf178e8a7efb1b836928a746cbe0acb9fe9cdf4b116aea5d3d5ef6c  tune8/weights/last.pt
513e6285e1a2b3f4e930d31881b8735c9e384d6e1ffbc9c5d5453e3fd9c438ce  onnx8/export.json
a6390b98c1d66726bfdf67c690b26ae119b6a01795ce7bfdcf7903b9adfffb26  onnx8/detector.onnx
d6bccf9e7644f93008c6a79bc9a24c1952e35c49c4600e7d666c6f4773ea40e0  rknn8-fp16/detector-manifest.json
8842843c18d76135ce93c5577b9a366c8c36bd55b468fa2b2a44783cc6cf9139  rknn8-fp16/detector-rk3588-fp16.rknn
134e0a4eeb3e44fae66e3f941bc68eb99fdf59bcbe632c0b2ad24912da0e9bbb  rknn8-int8/detector-manifest.json
19d7d0b89a7124b314fcc97eb077af9c01b88fcc38e78a42964af1bbe386c51d  rknn8-int8/detector-rk3588-int8.rknn
09f14e61794b55de8fc77cf0a3947a7efecb316f43b47922ee4a86ee674fad85  rknn8-fp16/calibration/raw.jsonl
3d3a257d10f6854292dd28e078e8c46b84cb32ba6b66d1e5b26e7f791c5b5299  rknn8-int8/calibration/raw.jsonl
03ed81e74eae411414ecca0749a8c5586e85feeaee618cd11dcbf27ce47ae8f8  rknn8-fp16/unmasked/raw.jsonl
661f0de9a4df55fe5f71b79ad65538f6303fabaa86263ff6ebe4b44796cd8c31  rknn8-int8/unmasked/raw.jsonl
1468ed24f3f63483f38756f8642496b009d32fc128a40e53ce3304818c818a09  static-tune.json
ef389254c1e0cf6a373e6407d4b27fede85f7c731f85ef834928d782ce7be717  static-v8.json
425865c9ad0a7bb2d6279a637c889853c06b9eae8ff92aa33753be64ce47090f  small-v8.json
28781d033bb81637784fe906b2ee0062accd2455c247695fd8ad6aa64e44fa0a  initialization/tune.json
da26c64b3f3ce758c113e2c508aa0fd250db168072b874521d106bf6cfff5587  pod/retained.sha256
4ad755ab24a5f49821e414fb40e4e9b28c4afd760f6bc51fcb478af273926d46  pod/selection.jsonl
fdabcc6c1bf85dbf0351e7c55fa67d107f7a8e16e51be51eae670e700d83d7b9  pod/events.jsonl
5aabc9f4ddb43d83013b580698dbb696b403d8b4eaafad871d81c22526f17e10  pod/balanced.json
b43a4f6ef716839d57e890a9cc4dc2dedf06b933d8991528d8643062f35cd5a7  pod/diagnostics.json
b7d4bc25f84547703c3cf8c4f4584acd1a2e977092b518c6330041a4d75a28ea  pod/events.json
2363725085cff507bd3782a815a166496eccfe812324251a51019f1831c51060  pod/n11.json
b14b454df52ffbad873f777c2dc27c6c450ff44d56f56a14f7c7a571fd95e89a  pod/old.json
1d1ff93b62f89c556e1e5440cb94ff3309c9a87e8a67de5c7042a92e59dc1ece  pod/parity.json
6b5c62cc8a0f9311d7b7852b1569ab12c4df0a789ddaa545473b67be37fab684  pod/q11.json
6cb3f9e696de91c5768bc7ff5409f7dfa71df128412ee9ed550b44e51ccdec86  pod/selected.json
9380a067af4e230d497c1e05d0d646ca2a52ebd492ac145506fe928595cdfc4f  pod/tune.json
14dc82f6613eaf3752926a3ba51cd9977ffcdfcfb957f48f30085ee9eeeab8cd  pod/v8.json
ec43ba3a8a89689d85ae56c6865bfcaf19d97d19ad19cf5ce1f2c43ee382e209  pod/smoke.log
a2441cb3f5e33742718273194f5b268a9bf31ebf3eafa95468ee663c508b6cd6  pod/rounds.log
527bdf10b937a231c974be9c36220a202ccbe72c9d8afaa447aa2ddde2d61e13  pod/tuned.log
46266e8be39603394e0525211fe65a72ec7e0952fa1ed26ce79fcbe991bdeeb6  pod/balanced.log
d718ba0edaf14c1753a7b5551ed0d137e791f7542bfa8350b5224b28bad27ece  pod/calibration.log
31675086bbf0f03425008e0ab96a5bb76d66a38607c3145c8e92becf814b1b51  pod/events.log
72cce15becd6f3a3215b4e4dc9192f5a12c20c3fb0947c2d8a0d58274f1d2def  pod/payload/BALSums
f85b9648f94c4b3c0ebad328e82a0f1d5a3cb134080a23c393a24bcb7a3ff913  pod/payload/CALSUMS
03b87fe5eeba85525f31c3f71b2f7303c38bebd2355ed391de49d05b69aee4c3  pod/payload/EVENTSUMS
c45f7e79cc90ce0e1f5696e644f0a993c2be75a1e19eecdad9717827c7b2f08b  pod/payload/REFSUMS
af91c593975d47a4fef8d44b0c58b49011aad5f293bd267ca86c281dfc63c4bf  pod/payload/SHA256SUMS
e1606d7b576eef3e5db37d50d9311d8ac2cf0abdcf1c5ff0a3bb63532785ae6f  pod/payload/TUNESUMS
937925f75a5e7eb41802789fe12359909a2f5b8294bac0b11b5fb37179af7858  pod/payload/balanced/detector-manifest.json
37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0  pod/payload/balanced/detector-rk3588-int8.rknn
4121978e1c1b4115850e98dadb2f7405fc595ffbcc089b827bc3dcd71ea88909  pod/payload/cal/n11.json
f997486d6fc1b8b545800b2a9b386e89b9dbd1d350a15246a9dac123c935ea54  pod/payload/cal/q11.json
f6a9f1ecc24b1eff3f2855d553ede62f77118e3b38f7632d962b6bea23848435  pod/payload/cal/tune.json
9463eabceb7e49779c6a7b957dcedcd0452fa442d5d1ef94062acc736f9acdbe  pod/payload/cal/v8.json
b65421fbfbfc5bff99f372c0dd53871bb8c273fec78cf87cf64dde6b43e60cb2  pod/payload/fp11/detector-manifest.json
1110530d3c1f78a5f20f37752367a33b2285b2293b6c22add6af08df89b828f7  pod/payload/fp11/detector-rk3588-fp16.rknn
4ea5c991f24c3d6b7db729b1744edb26af18a69426eb2db569c23c3a66b50ed3  pod/payload/fp8/detector-manifest.json
c77d868876c63f5e092fad99c495506e352aec2ee0cec06ab58c35782137a8dc  pod/payload/fp8/detector-rk3588-fp16.rknn
d6bccf9e7644f93008c6a79bc9a24c1952e35c49c4600e7d666c6f4773ea40e0  pod/payload/fpt/detector-manifest.json
8842843c18d76135ce93c5577b9a366c8c36bd55b468fa2b2a44783cc6cf9139  pod/payload/fpt/detector-rk3588-fp16.rknn
25c9b20ff980f8283fc17037fbb86bb075a6da748c0b4507deab748d863dc244  pod/payload/n11/detector-manifest.json
e699ca1cdfb83e355a98d6820f357f6ffe5ae9c43ab59a0783cf0e6f72b5c17b  pod/payload/n11/detector-rk3588-int8.rknn
ac2b536c3a46761138ecc67a2be865890b8bc0bbe2fb7195c2bb8b12d34049c9  pod/payload/old/detector-manifest.json
41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992  pod/payload/old/visdrone9.txt
8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c  pod/payload/old/yolov8n-visdrone9-rk3588-fp16.rknn
aba304e24c9d28247687ecbc2fc52810637e5588782632ccef22fb6cdef8423a  pod/payload/probe
05016bd8c302c80f18bc946e3fe8fff60d44976d55221c1af13ba97d5318fee5  pod/payload/q11/detector-manifest.json
29461f9972e0570d30d4a5eece499801c55551c2ef20ba7e8cd773f992cd9ec0  pod/payload/q11/detector-rk3588-int8.rknn
697bbfbef5e2008eaf481e6875e5014f147a273d1be5bd7b943feab86d507275  pod/payload/refs/fp11.json
c288c1e51c8544f506d76ff84cf52cb6095b7ad6dd6afe4c516488feef4b66ab  pod/payload/refs/fp8.json
347e62959b33c4c0e8e238df768d5b1b5526f71500171e528c5c3611b286d142  pod/payload/refs/fpt.json
134e0a4eeb3e44fae66e3f941bc68eb99fdf59bcbe632c0b2ad24912da0e9bbb  pod/payload/tune/detector-manifest.json
19d7d0b89a7124b314fcc97eb077af9c01b88fcc38e78a42964af1bbe386c51d  pod/payload/tune/detector-rk3588-int8.rknn
ba08bb997ddc6b03c3679af1a7d48d2f7451b6b0e61ae37cb8c8b8dfbfb2d339  pod/payload/v8/detector-manifest.json
37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0  pod/payload/v8/detector-rk3588-int8.rknn
77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2  pod/payload/v8/road3.txt
aaf721fe2f25b700eb183a736e30586386b7a2da6646eb4a219a1cfbe0f26f6e  pod/payload/input.bgr
```
