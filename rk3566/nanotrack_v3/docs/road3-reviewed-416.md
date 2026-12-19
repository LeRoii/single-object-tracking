# Road3 原始 416 输入与放大输入的主机对照

2026-12-19。仅使用首轮复核并修正公交重复框后的标定快照。专项复核完成前均为暂定结果。没有锁定或评分 600 张冻结图，没有设备速度或吊舱结论。

建议保留 640 作精度对照，优先测量 512 的板端耗时。416 对小目标有明显损失。如果主场景短边至少 32 像素，416 仍值得测量，但还需处理量化损失和出视野误接收。另有 YOLOv8n 重训版 640 INT8 在本次标定通过现有静态检查，可作轻量对照。不能用同一组标定图作最终验收或在冻结集重新选阈值。

## 相同阈值对比

300 个原始 RGB 窗口，18 个父组，人 / 骑行者 / 车辆 1782 / 421 / 1916 个。416 直接输入，另两档放大同一窗口。每对保持训练权重、后端、精度、NMS 0.45 和候选阈值 0.25 一致，INT8 按各自尺寸用同源训练图做 PTQ。以同类 IoU ≥ 0.50 一对一匹配。宏召回是三个类别召回率的算术平均，数值为百分数，差值用候选减 640，单位为百分点。RKNN 采用 Toolkit 内存模拟。

| 候选 | 640 宏召回 | 候选宏召回 | 差值 | 人差值 | 骑行者差值 | 车辆差值 | 每百张误报 640 → 候选 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| yolo11n_refine-416-onnx | 75.27 | 70.05 | -5.22 | -7.80 | -6.18 | -1.67 | 240.00 → 280.00 |
| yolo11s_refine-416-fp16 | 77.37 | 73.12 | -4.25 | -7.46 | -4.04 | -1.25 | 276.00 → 281.33 |
| yolo11s_refine-416-int8 | 77.02 | 71.30 | -5.71 | -7.07 | -6.89 | -3.18 | 289.33 → 264.00 |
| yolo11s_refine-416-onnx | 77.37 | 73.12 | -4.25 | -7.46 | -4.04 | -1.25 | 276.00 → 281.67 |
| yolo11s_refine-512-fp16 | 77.37 | 76.28 | -1.09 | -2.47 | -1.43 | 0.63 | 276.00 → 278.33 |
| yolo11s_refine-512-int8 | 77.02 | 76.52 | -0.50 | -1.74 | -0.24 | 0.47 | 289.33 → 297.33 |
| yolo11s_refine-512-onnx | 77.37 | 76.28 | -1.09 | -2.47 | -1.43 | 0.63 | 276.00 → 278.67 |
| yolov8n_refine_r1-416-onnx | 74.47 | 68.98 | -5.49 | -7.07 | -7.36 | -2.04 | 231.67 → 270.00 |

YOLO11s INT8 的 416 比 640 低 5.71 个百分点（取未舍入数计算），mAP50 从 78.04% 降到 73.52%。相对同权重 640，512 的宏召回降 0.50 个百分点，mAP50 降 1.80 个百分点。每百张误报数也有变化，固定阈值不保证相同误报预算。

| 短边 px | 真值数 | 仅 640 命中 | 仅 416 命中 | 净变化 | 各类召回率变化 |
| --- | --- | --- | --- | --- | --- |
| <16 | 1191 | 183 | 65 | -118 | -12.11/-9.52/-3.99 |
| 16–31 | 1366 | 118 | 32 | -86 | -6.03/-11.48/-5.56 |
| 32–160 | 1562 | 43 | 31 | -12 | 0.72/-0.66/-1.41 |
| 全部 | 4119 | 344 | 128 | -216 | -7.07/-6.89/-3.18 |

416 净减少 216 个命中，其中 204 个来自短边小于 32 的目标。优先尺寸净少 12 个，仍有 43 个原先命中的目标丢失。对 18 个父组做 2000 次配对自助重采样（种子 42），全部尺寸上人、骑行者、车辆召回变化的 95% 分位区间分别为 [−14.09, −2.09]、[−10.62, −2.54]、[−4.89, −1.76] 个百分点。若某次采样分母为零，报告将该类别的区间留空。小样本和视频相关性限制外推。

## 分别标定后的结果

每个候选分别在相应旧九类基线每百张误报增加至多 5 个、车辆召回不降的约束下搜索。旧九类按预设规则映射，模拟基线用归档 ONNX 重建。阈值和召回按人 / 骑行者 / 车辆排列。三类确认阈值均为 0.50。点选列为 1562 个优先尺寸目标中心模拟中采用后正确 / 错误数，其余包括未采用。取消初框 IoU 限制，计分仍检查与目标真值的重合度。固定窗口点选不反映重裁和真实交互。

| 模型 | 阈值 | mAP50 | mAP50–95 | 召回率 | 宏召回 | 每百张误报 | 点选对 / 错 | 未满足 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 旧九类-onnx | 0.25/0.25/0.25 | 45.40 | 27.37 | 61.05/27.32/82.15 | 56.84 | 402.00 | 1001 / 90 | — |
| 旧九类-toolkit_in_memory | 0.25/0.25/0.25 | 45.42 | 27.39 | 61.00/27.32/82.15 | 56.82 | 402.33 | 1002 / 92 | — |
| yolo11n_refine-416-onnx | 0.18/0.10/0.25 | 73.19 | 40.33 | 61.73/75.06/84.29 | 73.69 | 404.67 | 1272 / 68 | person |
| yolo11n_refine-640-fp16 | 0.15/0.10/0.18 | 78.68 | 42.64 | 70.09/80.52/87.37 | 79.33 | 398.33 | 1292 / 55 | person |
| yolo11n_refine-640-int8 | 0.15/0.10/0.15 | 78.57 | 42.27 | 68.97/81.24/87.68 | 79.30 | 403.33 | 1288 / 58 | person |
| yolo11n_refine-640-onnx | 0.18/0.10/0.12 | 78.68 | 42.62 | 68.74/80.52/88.67 | 79.31 | 402.67 | 1292 / 55 | person |
| yolo11s_refine-416-fp16 | 0.18/0.10/0.20 | 74.65 | 40.97 | 65.10/76.72/86.33 | 76.05 | 399.00 | 1276 / 75 | person |
| yolo11s_refine-416-int8 | 0.15/0.08/0.20 | 73.52 | 41.29 | 65.99/73.87/84.03 | 74.63 | 400.33 | 1257 / 68 | person,quantized |
| yolo11s_refine-416-onnx | 0.18/0.10/0.20 | 74.68 | 40.98 | 65.10/76.72/86.33 | 76.05 | 399.00 | 1276 / 75 | person |
| yolo11s_refine-512-fp16 | 0.18/0.08/0.22 | 76.91 | 42.82 | 68.13/80.76/87.27 | 78.72 | 400.33 | 1287 / 76 | person |
| yolo11s_refine-512-int8 | 0.18/0.10/0.25 | 76.24 | 42.75 | 69.14/80.52/86.85 | 78.84 | 403.33 | 1289 / 79 | person |
| yolo11s_refine-512-onnx | 0.18/0.08/0.22 | 76.91 | 42.82 | 68.07/80.76/87.27 | 78.70 | 401.67 | 1287 / 76 | person |
| yolo11s_refine-640-fp16-r1 | 0.15/0.08/0.25 | 78.82 | 43.40 | 71.83/83.37/86.43 | 80.54 | 397.33 | 1293 / 74 | 无 |
| yolo11s_refine-640-int8-r1 | 0.18/0.08/0.25 | 78.04 | 42.88 | 70.65/82.42/86.38 | 79.82 | 406.67 | 1287 / 72 | person |
| yolo11s_refine-640-onnx | 0.15/0.08/0.25 | 78.80 | 43.43 | 71.83/83.37/86.43 | 80.54 | 398.00 | 1293 / 74 | 无 |
| yolov8n_refine_r1-416-onnx | 0.18/0.08/0.25 | 72.70 | 39.94 | 61.90/75.06/83.66 | 73.54 | 403.67 | 1245 / 45 | person |
| yolov8n_refine_r1-640-fp16 | 0.15/0.08/0.15 | 77.86 | 42.42 | 70.15/80.52/88.00 | 79.55 | 403.67 | 1273 / 56 | person |
| yolov8n_refine_r1-640-int8 | 0.12/0.08/0.18 | 77.86 | 43.53 | 71.60/80.05/86.80 | 79.48 | 405.00 | 1284 / 64 | 无 |
| yolov8n_refine_r1-640-onnx | 0.15/0.08/0.15 | 77.83 | 42.43 | 70.09/80.52/87.94 | 79.52 | 404.00 | 1273 / 56 | person |

标定检查要求行人、骑行者比基线至少增加 10、15 个百分点，宏召回至少增加 8 个百分点，车辆和误报满足约束，点选错误不增加。INT8 各类相对同阈值 FP16 召回损失至多 2 个百分点。11s 416 INT8 损失分别为 0.34 / 3.09 / 2.30 个百分点。11s 640 INT8 行人提升 9.66 个百分点，仍小于要求。静态检查通过也需独立评测、跟踪回放和开发板验证。

仅标定第 28 张存在一个忽略框 [371,0,389,32]。对 17 份候选的该图用 `eligible(proposals(...), boxes, ignore)` 核对，0.25 和各自选定阈值下过滤数均为 0，原始 0.001 阈值下各过滤 2–4 个。不能据此断言 AP、重选阈值或其他图不受影响。已知空置的两轮车和敞开骑乘三轮保留为背景，忽略区会使被覆盖至少一半且与所有真值 IoU < 0.50 的预测免计误报。忽略区不剔除点选候选。

## 主机耗时

i5-9400F，ORT 1.19.2 CPU 两线程、OpenCV 4.11.0 一线程，批量 1。预载标定序号 1、4、…、298 共 100 张，每模型预热 8 张，轮换执行次序。单位毫秒，列内依次为均值 / 中位数 / P95。总计含 BGR 转输入、推理、解码和 NMS，排除磁盘和旧九类归并。CPU 非独占，其他任务并行。

| 模型 | 纯网络 | 总计 |
| --- | --- | --- |
| 旧九类 640 | 105.07 / 99.82 / 131.47 | 111.59 / 106.10 / 141.08 |
| 11s 416 | 110.82 / 105.31 / 139.10 | 113.12 / 107.42 / 141.83 |
| 11s 512 | 157.57 / 148.66 / 194.53 | 161.49 / 152.58 / 200.05 |
| 11s 640 | 228.61 / 214.06 / 310.85 | 234.95 / 219.08 / 318.43 |

416 总耗时均值相对 11s 640 降约 52%，相对旧九类 640 增约 1.4%。不能据此推算 NPU 速度、完整回调或视频帧率。

## 独立十车跟踪回放

同一 `data/occ_video_1/1.mp4`，自动类别，首帧以真值中心生成 128×128 点击框。关闭相机运动估计，固定延迟 1 帧，ORT CPU，默认检测阈值。首行日志记录送入 NanoTrack 的实际初框，保留命令中的输入框。对比的是跟踪框。仅完全可见帧算 IoU，部分可见和估计中心误差保存在各目标报告中。

| 方案 | 采用且首帧 IoU ≥ 0.5 | 首帧平均 IoU | 2491 完全可见帧平均 IoU | 已采纳且 IoU < 0.45 | 全遮挡仍采纳 / 109 | 出视野仍采纳 / 60 | 全部检查通过 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 旧九类 | 7/10 | 0.6394 | 0.6310 | 433 | 35 | 30 | 0/10 |
| 11s 640 | 10/10 | 0.8158 | 0.8104 | 13 | 20 | 0 | 0/10 |
| 11s 416 | 10/10 | 0.8396 | 0.8356 | 2 | 15 | 3 | 1/10 |

旧模型首帧已对齐的七车中，可见平均 IoU 依次为 0.8531 / 0.8034 / 0.8327。其余三车为 0.0514 / 0.8285 / 0.8432。总均值提升受初始化影响明显。416 在 car_004 第 241–243 帧出视野仍采纳，不能据总均值判断长时重捕可靠。三组各有 10 次同步初始化，另有 350 / 510 / 507 次异步请求。仅这一段车流视频不足以推断人或骑行者。

## 工件身份

路径变量见[主机复现环境](road3-rk3588.md)。`D=$A/review-metrics-v2`，`Q=$D/labels-v2`，`B=$A/host-reviewed-no-iou`。标定真值 `$Q/locked-calibration/truth.jsonl` SHA-256 为 `cd40deb2b2fe5f100961d2445fe73e7565fb6950d9758d38c9fa4b0ce1dd122a`。表中报告是 `$D/<标签>/calibration.json` 和 `calibration-size.json`。所有哈希均为 SHA-256。各报告内另含原始预测与输入索引哈希。历史 `review-metrics-v1` 的标定及其调试包已被取代。

| 标签 | 模型路径 | 模型 SHA-256 | 标定报告 SHA-256 | 配对报告 SHA-256 |
| --- | --- | --- | --- | --- |
| yolo11n_refine-416-onnx | `$A/onnx/yolo11n_refine-416/detector.onnx` | `45889518ad9aa976ac92be121b263d728f72ef785ecac193ed77493f9391148c` | `d89d39d721265e43e948b54051eb1164fbe915c77888c68c83e4093f44a5fb4f` | `715574f22edea231dc3bc4962f042d1e353136b6549d99eb35af88d330ba4973` |
| 旧九类-onnx | `$R/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx` | `b2948072f01da7fe3b686392a47fe742380c98775c4149111527b7ddf26a5cc8` | — | — |
| yolo11n_refine-640-fp16 | `$A/rknn/yolo11n_refine-640-fp16/detector-rk3588-fp16.rknn` | `1110530d3c1f78a5f20f37752367a33b2285b2293b6c22add6af08df89b828f7` | `ff71e17c7ea98fdd492b92dba72bfd436adf97157e235e3b0e8a9cfec2241520` | — |
| 旧九类-toolkit_in_memory | `$A/rknn/legacy-cache/host-rebuilt-legacy.rknn` | `81e47da4dc4a28ae49b689ee45998d1448d978245f696aed6acc311de0c2f063` | — | — |
| yolo11n_refine-640-int8 | `$A/rknn/yolo11n_refine-640-int8/detector-rk3588-int8.rknn` | `e699ca1cdfb83e355a98d6820f357f6ffe5ae9c43ab59a0783cf0e6f72b5c17b` | `48fdaa597a3a370639578f6ec84db7750a916cf776db0f619dcf821a89821f78` | — |
| yolo11n_refine-640-onnx | `$A/onnx/yolo11n_refine-640/detector.onnx` | `b4d166fb48cd933f597843cc82c58c61b8f306752c9f4145d46b00edb9bc7b17` | `52380aa37828ddea97239e9fd91bd3c4d7dd91e96681dcfff8da03cade2b2512` | — |
| yolo11s_refine-416-fp16 | `$A/rknn/yolo11s_refine-416-fp16/detector-rk3588-fp16.rknn` | `c90c517f6c11bb7dab60d050c436386918b26c67c251f265eff3e34cddeebd79` | `f7bf9d8efe56c5b17da8494be393c1e8540749803392a8bf4b91ba170b8feecd` | `9e0b8fdbb1151edaf607820b7df939a38cc65bf841c472fd7cb9034d2cc470ff` |
| yolo11s_refine-416-int8 | `$A/rknn/yolo11s_refine-416-int8/detector-rk3588-int8.rknn` | `741ff5b5b4da1f4f49f27cf3b80ee7bf9815bd8909742a2672cbb3b25192760f` | `11953da7c011bc60d10bf0bf0be0a0101db09696cf422d43dd524b8ddb7e8daf` | `0d444e0155586059bf2fe08e02cbcb8941755fb4164be2e9b0b3f0472b5373d6` |
| yolo11s_refine-416-onnx | `$A/onnx/yolo11s_refine-416/detector.onnx` | `22c58aff2c8928cf33596f81f2a02fa830ce0abf98d2ec632daee5d90be8ae93` | `38e91cf539c387c5a7701c461eb9e2b286323197fdb2beab8e2a6979cc858c94` | `75f12503d31225ab9081e8744daa66efbaaa0a147e56e7015fea38e19769dad0` |
| yolo11s_refine-512-fp16 | `$A/rknn/yolo11s_refine-512-fp16/detector-rk3588-fp16.rknn` | `8f3372f91e7efa2e63113eaec23a8e72138473b44236d4b44268eeb06f1f6d99` | `c67b7353705b2e101e43218fe592bfe7631466ac1b00aeef7ffeefbb7f2accbd` | `7dd005884dbcbdb75bbd88e16b2486d4d55c312811a2776ce721fb203227fbea` |
| yolo11s_refine-512-int8 | `$A/rknn/yolo11s_refine-512-int8/detector-rk3588-int8.rknn` | `0429851b3f5a561c324cf7f65ceb49409f296c476d81309539cc6d5d576b074a` | `66684ce6d16de34e90d70c0a5eed53def2f570dc39299d2d906547cac4360925` | `d4d91fdf6df573198db05a7c82b5931806c7e1d23bdf3c8708fd78037924adad` |
| yolo11s_refine-512-onnx | `$A/onnx/yolo11s_refine-512/detector.onnx` | `5085528cb05a7b53ae23bf1821aab84bba18c0c8559c45fb4f0d019d9c67e995` | `c3baf55ef4465b8e4f076c81152d5c783e6382f84bbba4c4c2bb138999f7a524` | `5525cca523032a60a2b28e31de11c64b205478221314a2b23298c796678c7236` |
| yolo11s_refine-640-fp16-r1 | `$A/rknn/yolo11s_refine-640-fp16-r1/detector-rk3588-fp16.rknn` | `8d5955b8991cbdd2485d0c9b999ad12e22af4c40078e7cd3cf7414722045748a` | `dd609ff62ae20015af155bdb837594aac6d008c7c9bfc970772529daf4edf85a` | — |
| yolo11s_refine-640-int8-r1 | `$A/rknn/yolo11s_refine-640-int8-r1/detector-rk3588-int8.rknn` | `e2910ea33d5a7c5538a668e8abfce1104f6644d7e5163bcc61fd71a01b93f816` | `1d0612d3ce61cfa3146562476300935b0d6e93cbe1f2b732491ce77f3bf1d693` | — |
| yolo11s_refine-640-onnx | `$A/onnx/yolo11s_refine-640/detector.onnx` | `a18fb223f48ecc4fbf195067d4548374088c0b97582826a2908d385c780b1001` | `47c7634b291c0d1a77d20c2459cf041c41102b4a8e8bed323ce6c10db26b917d` | — |
| yolov8n_refine_r1-416-onnx | `$A/onnx/yolov8n_refine_r1-416/detector.onnx` | `b2543309c2ee967e31f6a5457d2e642921208548ce8139641501a9d3d19d845f` | `b21235abc6449ca5d3485a4a81f472ba144188b5c766430a5e1fe8bbb0ffbd4a` | `1bde557384b6b10bcf8b5a4b8653a3f5f89de4b23373420554d12385c0bfe1c0` |
| yolov8n_refine_r1-640-fp16 | `$A/rknn/yolov8n_refine_r1-640-fp16/detector-rk3588-fp16.rknn` | `c77d868876c63f5e092fad99c495506e352aec2ee0cec06ab58c35782137a8dc` | `8f46c6cd0dc21b9e74cabd0dc510af46ee062941bc019857ae973e33271f0360` | — |
| yolov8n_refine_r1-640-int8 | `$A/rknn/yolov8n_refine_r1-640-int8/detector-rk3588-int8.rknn` | `37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0` | `fd3ae7b36968e641f963b3dee5474df32850d03ff1c50379d9fd4cd6f5d3969f` | — |
| yolov8n_refine_r1-640-onnx | `$A/onnx/yolov8n_refine_r1-640/detector.onnx` | `62fd35d9ad278ac8cc389b1c7ebb09627e5bc81891f2692c79faa9b4ad1a57ac` | `f781472ba5bcc641cb4f02de9fa03c3826da701b52932ed599e87786df03458d` | — |

以下为 `$D/<标签>/debug` 主机暂存包。模型与上表同名项逐字节一致，`road3.txt` 为 `77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2`，`detector.conf` 为 `eecb2e91814579cd2fb63a832b3a12720c3347c38a89ac4f59fd0a1d5c5373f2`。均通过复查和主机模拟引擎测试（每个 INT8 8 项、FP16 9 项）。不能作为板端交付。

| 候选目录 | detector-manifest.json | SHA256SUMS |
| --- | --- | --- |
| yolo11n_refine-640-int8 | `2df81b4dfae4961f75431459ff339bc2b9d6dacced7aa42818277708b54bca33` | `133666302cf178a0e0d9caf2b53d6cc1bae904aec99443355108d733a70ea55a` |
| yolo11s_refine-416-fp16 | `9b3cc4a901d90dd4df92654ae9574a4fd86da4700563f4f84527e577a40c9efb` | `832a95b699047ea5c032431196c391de0ec30cbcaa9a08b3dc02ba2868fbd1a1` |
| yolo11s_refine-416-int8 | `7b70f80c84b63eec2ac8a4dff4eaf9474afea8e7b84b2118dce253aa7663e05e` | `56cbc03f309ee312c5ad4becf4c8d41cd220c1e47ba9476e46d623bb17b63e79` |
| yolo11s_refine-512-int8 | `3c26e1e72d9634385966db4cf27a08c7e438e025b8bb1430dc84a21d37fd53ac` | `d0195f569c7dac0bff02089f64782f3cb3a9c06db2024b95306fe9ed328c1ae6` |
| yolo11s_refine-640-fp16-r1 | `02bc836125a0cdc065a6d45fb8659b87e353841c73ed2c798af7fc0d584e9a66` | `d088fb27aee6256e08fd7c9d0404b60685a2d35ade37c74fe34aa5f3bc6f5037` |
| yolo11s_refine-640-int8-r1 | `34965da94f41c85a6049c0857c83f35ca02509fc4a3eff7e97bda6832c4e105e` | `adedd13903720e7aefe4203a3dc9e2dee2fdff3d948db1dd2447c708f7f92a71` |
| yolov8n_refine_r1-640-int8 | `d9ef5ba859a4fe8e32beaa2f61d261439023dc4167bf7f21cf8d79b11d38680f` | `ad0702193c3546d0188f2a43a630c8ad20f487eb1c5fd6b481d73bc4744c2cbf` |

## 复现与核对

使用手册中的 R、A、W 和 P，在 `$W/rk3566/nanotrack_v3/tools` 下运行。下列路径指向已归档的结果。重跑写入环节时使用新的空目录。标定快照复制时，在线复核仍为首次 900 张加用户允许的 4 处修订。复现该版请沿用已保存的 Q，后续修订要独立归档。

```bash
D=$A/review-metrics-v2
Q=$D/labels-v2
B=$A/host-reviewed-no-iou
mkdir -p "$Q"
cp -a "$A"/review-v1/{images,selection.json,calibration.jsonl,frozen.jsonl,revisions} "$Q/"
"$P" -m road3.review --root "$Q" --lock calibration
for t in yolo11s_refine yolo11n_refine yolov8n_refine_r1; do
  for s in calibration frozen; do
    "$P" -m road3.predict --split "$s" --root "$A/review-v1" \
      --model "$A/onnx/$t-416/detector.onnx" --out "$A/predictions/$t-416-$s"
  done
done
RK=$R/.venvs/rknn-convert/bin/python
for p in fp16 int8; do
  opt=()
  cores=0,1
  if [[ $p == int8 ]]; then opt=(--ptq "$A/ptq-v2-416"); cores=2,3; fi
  PYTHONPATH=$PWD MKL_NUM_THREADS=2 OMP_NUM_THREADS=2 taskset -c "$cores" "$RK" -u -m road3.convert \
    --source "$A/onnx/yolo11s_refine-416" --dataset "$A/data-v2" \
    --out "$A/rknn/yolo11s_refine-416-$p" --cache-review "$A/review-v1" \
    --probe "$B/road3_decoder_probe" --source-commit f8bc2f7b038d902c22f4406d3cd0de6deac1c083 \
    --training-commit 39c21297d3143877f7178547231537c0c930b99f "${opt[@]}"
done
```

416 复用已选 epoch85 的 YOLO11s。三组导出及 PTQ 身份见[训练进度](../../../docs/progress/detector-training.md)的「416 等权重导出和点选规则同步」。两个 RKNN 各做 300 + 600 次主机模拟并在 0.25 阈值与 C++ 对照解码，最大坐标差小于 0.000062 px。冻结图只按图像身份缓存预测。保留 640、512 既有预测。以下 t 取表中 17 个候选标签，只有八个较小尺寸生成配对报告，只有七个调试包执行 stage。

```bash
# 标定
f=()
if [[ $t == *-onnx ]]; then
  old=$A/predictions/legacy-calibration
  new=$A/predictions/${t%-onnx}-calibration
  reference=$A/predictions/${t%-*-onnx}-640-calibration
else
  old=$A/rknn/legacy-cache/calibration
  new=$A/rknn/$t/calibration
  reference=$A/rknn/yolo11s_refine-640-${t##*-}-r1/calibration
  if [[ $t == *-int8* ]]; then f=(--floating "$A/rknn/${t/-int8/-fp16}/calibration"); fi
fi
mkdir -p "$D/$t"
"$P" -m road3.evaluate --root "$Q" --split calibration --legacy "$old" \
  --candidate "$new" "${f[@]}" --out "$D/$t/calibration.json"
# 仅适用于 416、512
"$P" -m road3.size_effect --root "$Q" --split calibration --reference "$reference" \
  --candidate "$new" --out "$D/$t/calibration-size.json"
# 仅适用于调试包表中的 RKNN 候选
F=$D/$t/debug
op=(--source "$A/rknn/$t" --out "$F" --review-root "$Q" --calibration "$D/$t/calibration.json" --click-probe "$B/road3_click_probe")
"$P" -m road3.stage "${op[@]}"
"$P" -m road3.stage "${op[@]}" --check-only
"$B/road3_engine_probe" "$F/detector-manifest.json"
```

耗时与十车实验独立于本轮标注。耗时脚本及 JSON 分别为 `$A/review-metrics-v1/host-timing.py` 和同名 .json，哈希 `2c15544e23a71a8113fd66a145ed5402a76a4e72269d978d2e5a57347daf05e9`、`285fdf792d4dca79f12964ceb55c5e4b9c77974c130811da17bc5f33e784a640`。脚本排他创建结果，复跑先复制到 A 下新建子目录。十车核对运行如下。首次生成时去掉两处 `--check-only`。640 的 car_008 中断副本保留在 `$V/640-car_008-interrupted`，校验前七车后重跑最后三车，最终三组均完整校验。

```bash
PYTHONPATH=$W/rk3566/nanotrack_v3/tools OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 \
  taskset -c 4,5 "$P" -B "$A/review-metrics-v1/host-timing.py"
taskset -c 4,5 cmake -S "$W/rk3566/nanotrack_v3/tools/road3_host" -B "$A/host416-replay" -DCMAKE_BUILD_TYPE=Release
taskset -c 4,5 cmake --build "$A/host416-replay" --target road3_host_replay -j2
set -e
C=$A/host416-replay
V=$A/review-metrics-v1/replay
OLD="$R/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx"
CONF="$R/artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf"
for g in legacy 640 416; do
  opts=(--bundle "$A/staged/legacy" --onnx "$OLD")
  if [[ $g != legacy ]]; then
    tag=yolo11s_refine-$g-fp16
    if [[ $g == 640 ]]; then tag=$tag-r1; fi
    opts=(--bundle "$A/staged/$tag" --onnx "$A/onnx/yolo11s_refine-$g/detector.onnx" --baseline "$V/legacy/report.json")
  fi
  "$P" -u -m road3.replay --root "$R/data/occ_video_1" --binary "$C/road3_host_replay" \
    --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" --controller "$CONF" \
    --delay 1 --camera-off --center128 "${opts[@]}" --out "$V/$g" --check-only
  "$P" -B -m road3.disjoint --root "$A/vehicle-v1" --replay "$V/$g" --out "$V/$g/disjoint.json" --check-only
done
```

- `$C/road3_host_replay` 为 `81e126b78a938215a7369a6b22f6605ed0985b4398b28481d2ab6556f00093e8`，视频为 `eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d`。控制器配置为 `838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38`。
- `$R/artifacts/rk3588-debug-deploy/nanotrack` 下 head.onnx、search_backbone.onnx、template_backbone.onnx 分别为 `72ac584b821b2dc96c75a2691190df4052e08d8c54084bb4026fad1534ea0ee1`、`2a14ee5a35a45b4014be530a2a8b331349cfd28c190b716a75a2dcfdf21d996f`、`3865fdbd43b8df5fd1eee13d884777dd12f2e61e2e00ddab4ad3d1bc388308b0`。
- `$V/{legacy,640,416}/report.json` 分别为 `4a40b6bf5ca2d4e0f93bbd29e5bdd1b5b5fe1d23bd9c306298d322b325385859`、`4173f40f54e70b716087e676f18ee030ca3f17ab1041825592917e43d1ba74a3`、`df985bac5ec6f18bcb8679c4ccd0bb1dc351de0cb6031d4b8ce4b8363a44ca3c`，含每个目标的输入、标签与输出身份。
