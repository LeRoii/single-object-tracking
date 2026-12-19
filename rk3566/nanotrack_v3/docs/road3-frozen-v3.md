# Road3 第三版人工数据与冻结评测登记

正式评分与选型见[冻结评测结果](road3-frozen-results-v3.md)。以下保留评分前登记内容。

## 评分前登记

2026-12-19，评测源码 `3d6de3d85c95b041e25df0ca4507be6927e8d190`。本节在读取冻结评分前登记。R、W、A、P 见[环境说明](road3-rk3588.md)。`D=$A/review-metrics-v3`，`Q=$D/labels-v3`，`B=$A/host-reviewed-no-iou`。本轮结果限于主机。

- **主选为重训 YOLOv8n 640 INT8**。它是 5 个量化候选中唯一通过标定静态检查的模型，宏召回 79.49%，误点选 64 次。优先考虑它在原链路上的部署成本，仍须板测。
- **精度备选为 YOLO11s 640 FP16**。它是 5 个半精度候选中唯一通过标定静态检查的模型，宏召回 80.55%，误点选 74 次。其余模型用于分辨率、架构和量化对照。ONNX 仅作浮点参考。
- 沿用[原有门槛](road3-host-results.md#人工锁定之后)。同后端比旧九类，三类召回提升至少 10 / 15 / 0 个百分点，宏召回提升至少 8 个百分点，每百图多报最多 5 个，128 像素中心模拟错误采用数不增加。INT8 相对配对 FP16 每类召回净损失不超过 2 个百分点，比较时使用 INT8 的阈值。以未舍入值判断。任一失败均不得宣称通过。只在通过的预选中按主选、备选顺序推荐下一阶段，若均未通过则保持原模型并说明研究优先级。误重捕、身份、时序、设备耗时均需另验。
- 协议 `road3_v2`、`unique_click_no_seed_iou_floor`，原始分数下限 0.001，NMS 0.45，同类 IoU ≥ 0.50 配对。按人 / 骑行者 / 车辆排列。确认阈值均为 0.50，重捕阈值不从单帧推导。分辨率对照另用同权重、同后端、同精度、全类 0.25 固定阈值，配对比较 640 和较小网络。冻结集不重新寻优。场景与分组分析只用于说明结果，不据此调参。
- 旧九类 ONNX `$R/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx` 为 `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8`，Toolkit 基线 `$A/rknn/legacy-cache/host-rebuilt-legacy.rknn` 为 `81e47da4dc4a28ae49b689ee45998d1448d978245f696aed6acc311de0c2f063`。九类经固定规则归并，模拟基线用旧 ONNX 重建。两者不要与设备上归档的 RKNN 混用。

## 数据核对

只读复核 `$A/review-v1`。逐一对照 `$A/review-metrics-v2/ignore-check.json`、原有版本和 900 张原图哈希。72 张均新增 reviewed，其他图片无修订。原 168 个忽略区现余 11 个，分布于冻结集 8 张。标定 28 新增一人，冻结 64 张改忽略区，63 张补场景，目标框未改。训练 6476 张、自动验证 480 张、标定 300 张、冻结 600 张的父组、源图路径、图像文件哈希跨集合无交集。父组分别为 285、19、18、31 个，冻结图来自 293 张源图。不能把 600 张裁剪视为 600 次独立拍摄。

| 集合 | 人 / 骑行者 / 车辆 | 图像索引 SHA-256 | 锁定真值 SHA-256 |
| --- | --- | --- | --- |
| 标定 | 1783 / 421 / 1916 | `4b72f54728bdd1a82d65592a884cae7158b93eaaebbc69e94c8cfbb7f95ac122` | `bd2dcba3b1c663a8ec719628993d05d72e43e0f61a35da6750e733ed1b70a818` |
| 冻结 | 3197 / 861 / 3089 | `5f678bfe459d24c4fde9059ee97c5cc1671c63d25556f4b1d0296890d1e8f0b7` | `ef63d5d35e0bbd56740bb49952fd0a12afe61ea0b4b4440f447b5f69079dd5ce` |

冻结图标记空车 64、同乘 26、遮挡 65、困难背景 132、推车 1、交会 1。标记可以重叠。后两项不足以说明泛化。场景标记属于整图，无法把其中的全部误报归因于空车。文件为 `$Q/{calibration,frozen}.jsonl` 与 `$Q/locked-{calibration,frozen}/truth.jsonl`。两组在独立快照内分别锁定，已与当时的线上所有最新记录比对，历史版本不改。锁定时未评分。两份 manifest.json 的哈希分别为 `30bc340f8ba9dbfc91066ee283f5c3c115bedbb7f54b906f3f1b77ef7efcaeb6`、`44dfd87db8df91e97242ed2b06d4cf2ec450a3a968f36bd61f8c833f031967d9`。

## 模型与固定工作点

ONNX 路径为 `$A/onnx/<标签去掉末尾 -onnx>/detector.onnx`。其余为 `$A/rknn/<标签>/detector-rk3588-<精度>.rknn`。报告为 `$D/<标签>/calibration.json`。以下登记覆盖本次全部 17 份报告。

| 标签 | 候选阈值 | 标定宏召回 % | 模型 SHA-256 | 标定报告 SHA-256 |
| --- | --- | --- | --- | --- |
| yolo11n_refine-416-onnx | 0.18 / 0.10 / 0.25 | 73.70 | `45889518ad9aa976ac92be121b263d728f72ef785ecac193ed77493f9391148c` | `e8ad51e4d69d662cd446428fc1a9a87ef221e9832bea256c3aece637e6a0a569` |
| yolo11n_refine-640-fp16 | 0.15 / 0.10 / 0.18 | 79.33 | `1110530d3c1f78a5f20f37752367a33b2285b2293b6c22add6af08df89b828f7` | `a8d4c996bd0c9689d89a09717cfd3d7c84b50b945edc1987cf5fb60d765c23df` |
| yolo11n_refine-640-int8 | 0.15 / 0.10 / 0.15 | 79.30 | `e699ca1cdfb83e355a98d6820f357f6ffe5ae9c43ab59a0783cf0e6f72b5c17b` | `135f4e5cbbf9c399b5bfca2ddf398c9e49009bdede0bc0389712d9762bca9993` |
| yolo11n_refine-640-onnx | 0.15 / 0.12 / 0.15 | 79.44 | `b4d166fb48cd933f597843cc82c58c61b8f306752c9f4145d46b00edb9bc7b17` | `08c5bcf75f348fcf7a67b499de08949aff2e15b95ec120cc3869c3936d6e90d5` |
| yolo11s_refine-416-fp16 | 0.18 / 0.10 / 0.20 | 76.05 | `c90c517f6c11bb7dab60d050c436386918b26c67c251f265eff3e34cddeebd79` | `de27c28cfb1697ad423043cbd8de24b978f04e290ac2c47382733b12ecf46b4c` |
| yolo11s_refine-416-int8 | 0.15 / 0.08 / 0.20 | 74.64 | `741ff5b5b4da1f4f49f27cf3b80ee7bf9815bd8909742a2672cbb3b25192760f` | `14b7e041237a238532028c86603e478082cad18c5217982288a5811c809e884f` |
| yolo11s_refine-416-onnx | 0.18 / 0.10 / 0.20 | 76.05 | `22c58aff2c8928cf33596f81f2a02fa830ce0abf98d2ec632daee5d90be8ae93` | `ae7981172dab8bf5a36083aa4f41bf74b2ba942241c3613bbec9c0a6da1333ac` |
| yolo11s_refine-512-fp16 | 0.18 / 0.08 / 0.22 | 78.72 | `8f3372f91e7efa2e63113eaec23a8e72138473b44236d4b44268eeb06f1f6d99` | `9da2a6a5ac552216cedcf8be5b61f301409c5241db132e83f02db03dd14f37d8` |
| yolo11s_refine-512-int8 | 0.18 / 0.10 / 0.25 | 78.84 | `0429851b3f5a561c324cf7f65ceb49409f296c476d81309539cc6d5d576b074a` | `fd698ff196ef78b9386e3186e0a832d39814acc265fa2bb3e123b62c61362865` |
| yolo11s_refine-512-onnx | 0.18 / 0.08 / 0.22 | 78.70 | `5085528cb05a7b53ae23bf1821aab84bba18c0c8559c45fb4f0d019d9c67e995` | `dc160291c60ec93652057280b4cdb09e0248807698753722fe3677f55f1c1254` |
| yolo11s_refine-640-fp16-r1 | 0.15 / 0.08 / 0.25 | 80.55 | `8d5955b8991cbdd2485d0c9b999ad12e22af4c40078e7cd3cf7414722045748a` | `4b22ed73b9bd0ae50e163c9f4065c7eb815a7c0e03bd172626196b7987bd1e1c` |
| yolo11s_refine-640-int8-r1 | 0.20 / 0.10 / 0.18 | 79.82 | `e2910ea33d5a7c5538a668e8abfce1104f6644d7e5163bcc61fd71a01b93f816` | `2247df04efdb1a6a941d17b6d288c93d997d6dc0306c7cb32d2c2192e7f0e2ab` |
| yolo11s_refine-640-onnx | 0.15 / 0.08 / 0.25 | 80.55 | `a18fb223f48ecc4fbf195067d4548374088c0b97582826a2908d385c780b1001` | `b82e00cf55091cdab050db8fee6f25c1dbd3d5b62ad0b8ae32dba1ce4f931f4b` |
| yolov8n_refine_r1-416-onnx | 0.18 / 0.08 / 0.25 | 73.55 | `b2543309c2ee967e31f6a5457d2e642921208548ce8139641501a9d3d19d845f` | `cc8059cd7f43bff173ed891038efc0bc48a689cca13c04daffedfac45fb569eb` |
| yolov8n_refine_r1-640-fp16 | 0.15 / 0.08 / 0.15 | 79.56 | `c77d868876c63f5e092fad99c495506e352aec2ee0cec06ab58c35782137a8dc` | `6419adc41fd3ef2d4124cec91ae7fd5d8ce65a1b514b9f7a7097266070335415` |
| yolov8n_refine_r1-640-int8 | 0.12 / 0.08 / 0.18 | 79.49 | `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0` | `f057203eb267214da48d7ea9c58ee52c358ec13be05b8385881617c6afbaec41` |
| yolov8n_refine_r1-640-onnx | 0.15 / 0.08 / 0.15 | 79.52 | `62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac` | `cbde78e8df06e3593e260ac52c43288bd0c4c5003a10d4be2c38e990ce67b890` |

## 复现方法

在 tools 目录，首次建立独立空目录执行 `mkdir -p "$Q"` 和 `cp -a "$A"/review-v1/{images,selection.json,calibration.jsonl,frozen.jsonl,revisions} "$Q/"`，对每组分别调用 `road3.review.freeze` 与 `locked`，跨组检查用 `road3.dataset.verify_groups`。复算已有证据使用上面的固定 Q 和新的输出目录，不从可编辑的在线目录重新推断历史版本。

先对全表执行标定，核验模型和标定报告哈希、记录角色后，才逐个以固定工作点评分。以下为单个标签 t 的命令，s 依次取 calibration、frozen。量化配对与候选用同一 ONNX 来源。

```bash
 f=()
 if [[ $t == *-onnx ]]; then
   old=$A/predictions/legacy-$s; new=$A/predictions/${t%-onnx}-$s
 else
   old=$A/rknn/legacy-cache/$s; new=$A/rknn/$t/$s
   if [[ $t == *-int8* ]];then f=(--floating "$A/rknn/${t/-int8/-fp16}/$s"); fi
 fi
 if [ "$s" = frozen ];then f+=(--operating-point "$D/$t/calibration.json"); fi
 mkdir -p "$D/$t"
 test ! -e "$D/$t/$s.json"
 "$P" -m road3.evaluate --root "$Q" --split "$s" --legacy "$old" --candidate "$new" "${f[@]}" --out "$D/$t/$s.json" > "$D/$t/$s.log" 2>&1 || { tail -10 "$D/$t/$s.log"; exit 1; }
```
