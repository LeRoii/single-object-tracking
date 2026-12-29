# YOLO11n 640 量化复查

**保留 YOLO11n 作为研究对照。** 训练后量化时增加小行人样本，人审标定集的行人召回提高 1.74 个百分点，但每百图误报多了 29.33 个。自动验证图上的行人召回仅提高 0.22 个百分点，尚不足以支持更换模型。

本篇只报告 300 张人审标定图和 480 张未遮罩自动验证图的主机实验。前者已用于原工作点标定，后者参与过训练期选型。两者都不能替代独立留出验证。未读取冻结集图像、预测或真值，未改变默认模型、运行门槛或控制逻辑。同一批权重随后在[吊舱离线实验](road3-rk3588-offline-v4.md)中另作验证。

## 对照方法

同一 epoch65 及 ONNX，Rockchip Toolkit2 2.3.2 主机内存模拟，保持 640 RGB、W8A8、按通道量化、NMS 0.45。复用 [v3 评分前登记](road3-frozen-v3.md) 的 INT8 候选阈值 0.15 / 0.10 / 0.15，按人、骑行者、车辆排列。FP16 统一使用同一组阈值，另给出全类 0.25 对照。每个工作点独立做同类、IoU ≥ 0.50、一对一贪心匹配，不二次寻优。

以原 1000 张训练 PTQ 裁剪为基础，种子 42 随机换入 200 张训练集不同源图，每组至多 6 张，来自 65 个训练父组。每张新增窗口至少有 3 个短边 <32 像素的行人。始终裁原图，保留原先 800 张的像素和位置。PTQ 总量不变，短边 <32 行人实例由 1725 增至 3015。检测器权重未重新训练。种子、样本数量、前处理和工作点保持固定，无目标窗口由 150 降至 119，平均亮度 <70 的窗口均为 159。换样带来的其他分布变化也可能影响结果。

## 结果

每组按人、骑行者、车辆排列。召回和 FP 均在同一工作点比较，FP 为该组误报框数，FP/100 为三类合计每百图误报框数。损失为 FP16 减 INT8，单位是百分点，负数表示 INT8 召回更高。

| 数据 | 阈值 | 模型 | 召回率 % | 召回损失 | FP | FP/100 |
| --- | --- | --- | --- | --- | --- | --- |
| 人审 300 | v3 | FP16 | 70.11 / 80.52 / 88.15 | 基准 | 637 / 199 / 411 | 415.67 |
| 人审 300 | v3 | 原 INT8 | 68.98 / 81.24 / 87.68 | 1.12 / -0.71 / 0.47 | 579 / 225 / 405 | 403.00 |
| 人审 300 | v3 | 增密 INT8 | 70.72 / 80.76 / 88.26 | -0.62 / -0.24 / -0.10 | 632 / 236 / 429 | 432.33 |
| 人审 300 | 0.25 | FP16 | 65.28 / 74.58 / 85.96 | 基准 | 353 / 88 / 278 | 239.67 |
| 人审 300 | 0.25 | 原 INT8 | 64.89 / 75.77 / 85.33 | 0.39 / -1.19 / 0.63 | 349 / 106 / 270 | 241.67 |
| 人审 300 | 0.25 | 增密 INT8 | 66.01 / 75.53 / 85.86 | -0.73 / -0.95 / 0.10 | 372 / 100 / 284 | 252.00 |
| 自动 480 | v3 | FP16 | 70.84 / 74.32 / 81.72 | 基准 | 834 / 332 / 579 | 363.54 |
| 自动 480 | v3 | 原 INT8 | 69.73 / 75.44 / 81.10 | 1.11 / -1.12 / 0.62 | 811 / 368 / 552 | 360.63 |
| 自动 480 | v3 | 增密 INT8 | 69.95 / 75.60 / 81.30 | 0.89 / -1.28 / 0.43 | 833 / 356 / 571 | 366.67 |
| 自动 480 | 0.25 | FP16 | 65.51 / 67.90 / 78.97 | 基准 | 502 / 222 / 393 | 232.71 |
| 自动 480 | 0.25 | 原 INT8 | 64.23 / 68.38 / 78.77 | 1.29 / -0.48 / 0.19 | 478 / 232 / 378 | 226.67 |
| 自动 480 | 0.25 | 增密 INT8 | 64.40 / 69.50 / 78.85 | 1.11 / -1.61 / 0.12 | 478 / 229 / 378 | 226.04 |

### 人审 300 张逐目标对照

在 v3 阈值下，将每个模型与 FP16 配对。丢失和新增只计匹配状态改变的真值。若低至 0.001 仍能在两端匹配同一真值，则记录置信度下穿或上穿阈值。其余包含定位、分类、NMS、候选被截断或匹配顺序变化，无法归因到单一网络层。短边按原始 416 窗口中的真值像素计算。

| 对照模型 | 真值 | 数量 | 丢失 | 新增 | 其中下穿 | 其中上穿 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 原 INT8 | 人 | 1783 | 42 | 22 | 32 | 15 |
| 原 INT8 | 人 <16 | 769 | 26 | 10 | 19 | 5 |
| 原 INT8 | 人 16–31 | 597 | 12 | 6 | 11 | 5 |
| 原 INT8 | 人 32–160 | 417 | 4 | 6 | 2 | 5 |
| 原 INT8 | 人 >160 | 0 | 0 | 0 | 0 | 0 |
| 原 INT8 | 骑行者 | 421 | 3 | 6 | 3 | 3 |
| 原 INT8 | 车辆 | 1916 | 24 | 15 | 16 | 10 |
| 增密 INT8 | 人 | 1783 | 26 | 37 | 19 | 26 |
| 增密 INT8 | 人 <16 | 769 | 16 | 18 | 13 | 10 |
| 增密 INT8 | 人 16–31 | 597 | 5 | 11 | 4 | 10 |
| 增密 INT8 | 人 32–160 | 417 | 5 | 8 | 2 | 6 |
| 增密 INT8 | 人 >160 | 0 | 0 | 0 | 0 | 0 |
| 增密 INT8 | 骑行者 | 421 | 4 | 5 | 3 | 3 |
| 增密 INT8 | 车辆 | 1916 | 18 | 20 | 11 | 13 |

### 如何解读

- 人审标定图上，原 INT8 相对 FP16 丢失 42 人、新增 22 人，净少 20 人。38 个丢失目标的短边小于 32，32 个丢失目标仍有低分匹配。两类情况可能重叠。
- 直接比较新旧 INT8，换样后新增 52 人、丢失 21 人，净多 31 人。其中短边 <32 净多 30 人。18 个父组中 9 组改善、2 组下降、7 组持平，`visdrone/86` 和 `visdrone/356` 就贡献了 23 个净新增，收益集中。
- 人审标定集 FP16、原 INT8、增密 INT8 的 mAP50–95 依次为 42.64%、42.27%、43.04%。v3 工作点下，新旧 INT8 总误报数从 1209 增至 1297，每百图多报 29.33 个。确认阈值 0.50、128 像素中心模拟正确采用数从 1288 增至 1290，错误采用数均为 58。模拟不包含实际点选误差、身份切换或丢失重捕。
- 自动验证图上同工作点的行人召回改善较小，每百图误报多 6.04 个。固定 0.25 时两组误报变化方向不同。换样效果对数据分布和工作点敏感。下一轮建议固定 150 个背景窗口，以及骑行者、车辆和亮度分层配额，只替换行人组。可在标定集比较相同误报预算下的召回，独立验证应另取未参与选择的父组。
- [原模型冻结评测](road3-frozen-results-v3.md)中行人量化净损失 2.13 个百分点的结论保持不变。新模型未做冻结评分。此处的主机内存模拟不包括 RKNN 文件重载和设备时延。

## 输入与运行记录

路径变量见[环境说明](road3-rk3588.md)，以下均为 SHA-256。A 为 `/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218`，D 为 `$A/road3-v4/quant-watch`。生成的样本、模型、预测、日志和报告均在 Git 外。

| 文件 | SHA-256 |
| --- | --- |
| `$A/runs/yolo11n_refine/weights/epoch65.pt` | `a99354b9546cdbce6d0b8f00877a0934670a500e39045394abfb1c1bb4345693` |
| `$A/onnx/yolo11n_refine-640/detector.onnx` | `b4d166fb48cd933f597843cc82c58c61b8f306752c9f4145d46b00edb9bc7b17` |
| `$A/rknn/yolo11n_refine-640-fp16/detector-rk3588-fp16.rknn` | `1110530d3c1f78a5f20f37752367a33b2285b2293b6c22add6af08df89b828f7` |
| `$A/rknn/yolo11n_refine-640-int8/detector-rk3588-int8.rknn` | `e699ca1cdfb83e355a98d6820f357f6ffe5ae9c43ab59a0783cf0e6f72b5c17b` |
| `$A/data-v2/train.jsonl` | `2211c0fddffc5f36b6d9f7f3a835a51be0ee97b8f394456a8e59abf4d03a86e5` |
| `$A/ptq-v2/640.txt` | `6607ab84a38dbe2c928b9e32ae87f968b50e61c2f9beb18fcb54c502f3d466ca` |
| `$D/ptq/samples.jsonl` | `3a19f78ac141d7f397357d3ba982cddaa47d9d0cc0d622d7eb733c43a18a0cfe` |
| `$D/ptq/640.txt` | `0856cd749e28ccd8976eac04547d2684eb5b72474c4edad44380dae8091a3066` |
| `$A/review-metrics-v3/labels-v3/locked-calibration/truth.jsonl` | `bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818` |
| `$A/review-metrics-v3/yolo11n_refine-640-int8/calibration.json` | `135f4e5cbbf9c399b5bfca2ddf398c9e49009bdede0bc0389712d9762bca9993` |
| `$A/unmasked/proxy.jsonl` | `388a003682b18a15486a02987be7ef64c449c99cc5a99abbac1b2d458962e3ab` |
| `$A/host-debug/road3_decoder_probe` | `f7bd9a82d20a6d95945c5b12c35aca1f2f6d3a9a3e6c3083fb8958643b1a799a` |
| `$A/host-reviewed-no-iou/road3_decoder_probe` | `6087803d4a67b3b1164d8e5002e1d194a923ec2eebaae4179196ea254bb2a763` |
| `$D/original.json` | `66f87561e515bf9d88af3dd883d5bd3692069518327d9bd3583eb1406616323c` |
| `$D/candidate/detector-rk3588-int8.rknn` | `29461f9972e0570d30d4a5eece499801c55551c2ef20ba7e8cd773f992cd9ec0` |
| `$D/candidate/detector-manifest.json` | `05016bd8c302c80f18bc946e3fe8fff60d44976d55221c1af13ba97d5318fee5` |
| `$D/candidate/road3.txt` | `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2` |
| `$D/dense.json` | `39b0b03f82fa2807a1cf36c7ad388d60a29654cba62f2508880a0830030527e2` |
| `$D/diagnostics.json` | `3c45983682b10007449333dc2004bd986b5ccf7a7f68edd10dc35f4998ec0f2d` |
| `$D/build2.log` | `bb31164bd54a496f7e27ba6fcc566783245186206f0fa3bcb37ea9acf5e3238e` |

1000 个 PTQ 窗口与训练原图逐像素核对通过。增密版在人审与自动验证组分别完成 3896 与 5976 个框的 C++ 解码对照，最大坐标差 <0.000111 像素，最大分数差 <5×10⁻¹⁰。C++ 比对仅覆盖 0.25 阈值。原模型使用 host-debug 探针，增密版使用 host-reviewed-no-iou 探针，两者各自与同一解码规则比较。三个报告均通过重新计算，单元测试 3 项通过。

## 复现

在本任务工作树的 `rk3566/nanotrack_v3/tools` 执行。训练检查点所属源码为 `6a6bc752dc78af818d322af64676d1142a027ad3`，转换使用 `e77e06c018114f5d0e3ef1d0ad1edb962015cf22` 的 `road3.convert` 组件和本提交新增的 `road3.quant_watch`。清单的 source_commit 记录当时已有的转换基线。PTQ 清单中含绝对路径，换目录会改变列表哈希。已归档的 D 只做复核，新建实验另用空目录。

```bash
export A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218
export D="$A/road3-v4/quant-watch"
R=/home/u20/single-object-tracking
P=$R/.venvs/yolov8-visdrone/bin/python
RK=$R/.venvs/rknn-convert/bin/python
export PYTHONDONTWRITEBYTECODE=1 MKL_NUM_THREADS=2 OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1
mkdir -p "$D"
taskset -c 0,1 "$P" - <<'PY'
import os
from pathlib import Path
from road3.quant_watch import prepare
prepare(Path(os.environ['A']),Path(os.environ['D'])/'ptq')
PY
taskset -c 0,1 "$P" - <<'PY'
from road3.quant_watch import verify_dense
from pathlib import Path
import os
verify_dense(Path(os.environ['A']), Path(os.environ['D']))
PY
CUDA_VISIBLE_DEVICES="" PYTHONPATH="$PWD" taskset -c 0,1 "$RK" -u - <<'PY' > "$D/build2.log" 2>&1
import os
from pathlib import Path
from road3.quant_watch import build
build(Path(os.environ['A']), Path(os.environ['D']), 'e77e06c018114f5d0e3ef1d0ad1edb962015cf22')
PY
for v in original dense diagnostics; do
  taskset -c 0,1 "$P" -m road3.quant_watch --artifacts "$A" --out "$D" --variant "$v"
  taskset -c 0,1 "$P" -m road3.quant_watch --artifacts "$A" --out "$D" --variant "$v" --check-only
done
taskset -c 0,1 "$P" -m pytest -q -p no:cacheprovider ../tests/test_road3_quant_watch.py
```

数据准备和评分使用训练环境，量化转换使用独立 Toolkit 环境。主机 CPU 限定 0 和 1。原图与标定组的 `raw.jsonl`、`cpp.json` 分别位于每个模型目录的 `unmasked`、`calibration` 下。报告内保存逐组输入、原始预测、模型和解码对照身份。前两项版本需先生成并通过复核，第三项按真值复现两版 INT8 间的直接变化和分组统计。
