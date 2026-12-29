# Road3 初始化确认阈值标定

2026-12-19，RK3588 640 INT8 的主机模拟缓存。结论是暂留人、骑行者、车辆的确认阈值各 0.50。YOLOv8n 提高阈值后在原数据上少错选 13 次，分组留出只少错选 2 次，同时少 16 次正确采用。最集中的 visdrone/86 组有 43 次基线误选，参与拟合时减少 8 次，留出该组后没有减少。优先补独立场景和实际偏点击数据，暂不把全量拟合值写入运行清单。

## 计分与边界

只读 v3 人审标定集 300 张、18 个父组。使用 416 固定裁窗内短边 32～160 像素的 1562 个目标，以标注中心为模拟点选，初始框 128×128。采用判定沿用 `LongTermRuntime`，不设初始框 IoU 门槛。类别确认要求分数严格高于该类阈值。所有超过 0.50 且包含点击点的框仍参与唯一性判断。只有事后评估正确性才要求与标注同类且框 IoU 至少 0.50。固定候选批次逐次对照主机 C++ 探针，核对是否采用及所选索引，三组均无分歧。

每类在 0.50～0.90 间按 0.05 搜索。实验预设每类保留至少 95%、总计保留至少 97% 基线正确采用数，在可行范围内先最小化误选，再最大化正确采用，平分时选阈值总和较小者。这两个比例只约束拟合数据。逐一留出整个父组，以其余 17 组拟合后评分该组，汇总所有留出点选。原始 v3 两模型初始化阈值均为 0.50，已与 v3 标定报告复核一致。保留所有高分竞争框后，调整小于等于 0.50 的候选下限不影响点选决定。

| 模型 | 全量拟合确认阈值，人 / 骑行者 / 车辆 | 各 0.50 正确 / 误选 | 全量拟合正确 / 误选 | 分组留出正确 / 误选 |
| --- | --- | --- | --- | --- |
| YOLOv8n | 0.55 / 0.60 / 0.60 | 1284 / 64 | 1255 / 51 | 1268 / 62 |
| YOLO11n | 0.55 / 0.60 / 0.65 | 1288 / 58 | 1250 / 47 | 1266 / 56 |
| YOLO11n [量化换样](road3-quant-watch.md) | 0.55 / 0.65 / 0.60 | 1290 / 58 | 1255 / 44 | 1270 / 55 |

YOLOv8n 各 0.50 时行人、骑行者、车辆分别误选 48、7、9 次，分组留出为 48、5、9 次。误选类型依次为选到其他标注对象 25→24、同类位置不足 29→28、类别错误 10→10。按 v3 候选下限的同类贪心匹配另有 101 次漏检，可能与上述类别重叠，不能再加到分母。初始化确认阈值不会改变原始漏检数。留出结果衡量选择方法，不能当作同一固定阈值的独立验证。这里没有读取冻结集、重新按点击位置裁图、实际跟踪或板端点选。

## 复现与工件

从 `rk3566/nanotrack_v3/tools` 执行，结果文件只创建一次。已生成时加 `--check-only` 复算。新增模型使用与量化换样相同的调用方式，省略 `--v3` 后使用候选下限各 0.25，替换缓存目录与输出文件。

```bash
R=/home/u20/single-object-tracking
A=$R/artifacts/detector-road3-rk3588-20261218
V=$A/road3-v4
Q=$A/review-metrics-v3/labels-v3
P=$R/.venvs/yolov8-visdrone/bin/python
B=$A/host-reviewed-no-iou
for m in yolov8n_refine_r1-640-int8 yolo11n_refine-640-int8; do
  "$P" -m road3.initialization_calibration --root "$Q" --predictions "$A/rknn/$m/calibration" \
    --v3 "$A/review-metrics-v3/$m/calibration.json" --binary "$B/road3_click_probe" \
    --out "$V/initialization/$m.json"
done
"$P" -m road3.initialization_calibration --root "$Q" --predictions "$V/quant-watch/candidate/calibration" \
  --binary "$B/road3_click_probe" --out "$V/initialization/yolo11n-qwatch.json"
```

真值 `$Q/locked-calibration/truth.jsonl` SHA-256 `bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818`，探针 `$B/road3_click_probe` 为 `cad4048f49eb715fbd372b00ef2f6a59171dfb076bfb9f3a96dae5299aa4fec4`。模型位于对应 `calibration` 缓存的上一级 `detector-rk3588-int8.rknn`。报告内记录模型、原始预测、标定索引和 v3 对照身份，逐组统计在 `by_held_out_group`。

| `$V/initialization/` 内报告 | 模型 SHA-256 | 报告 SHA-256 |
| --- | --- | --- |
| yolov8n_refine_r1-640-int8.json | `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0` | `0943b023338c8d164c8735947faede483fed792faefbba5a2852a54d736d0042` |
| yolo11n_refine-640-int8.json | `e699ca1cdfb83e355a98d6820f357f6ffe5ae9c43ab59a0783cf0e6f72b5c17b` | `e88b8b2f08a7fc8275f9a8cf0d404f38b61cb74f7ad8a133200139e919c322fb` |
| yolo11n-qwatch.json | `29461f9972e0570d30d4a5eece499801c55551c2ef20ba7e8cd773f992cd9ec0` | `68f0e0c4cd0dce8befd93b77576d464b73f6e8eb9e25e75564688d57c7cc048b` |
