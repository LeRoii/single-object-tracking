# 遮挡真值与评测口径修订 v1.1

> 2026-12-11 起，辅助估计的字段要求和评测用途改按 [v1.2](ground-truth-evaluation-policy-v1.2.zh-CN.md) 执行；本版保留作历史口径。完整可见与部分遮挡的框语义继续适用。

**日期：** 2026-12-10  
**适用范围：** 此日期之后新制作或重新审核的长时单目标跟踪数据与评测。旧版数据和历史指标保留原版本，不得直接混合比较。  
**来源：** 用户明确要求：仅完整可见时使用 IoU；其他状态使用中心位置；部分遮挡帧只标可见部分框。随后明确部分遮挡中心取可见部分框中心，完全遮挡及出画用估计框中心单列统计。

本文修订覆盖 [长时跟踪真值需求 v1.0](long-term-tracking-dataset-ground-truth-requirements.zh-CN.md) 和 [遮挡视频标注需求](occlusion-video-annotation-requirements.zh-CN.md) 中与部分遮挡双框及 IoU 适用范围冲突的条款；其余身份、事件、时间、溯源和安全约束继续适用。

## 1. 逐帧真值

| 状态 | 位置字段 | 评测用途 |
| --- | --- | --- |
| 完整可见 `visible` | 人工确认的 `target_bbox_xywh`；`visible_bbox_xywh` 可与之相同 | IoU |
| 部分遮挡 `partial_occlusion` | **只要求**人工确认的 `visible_bbox_xywh`；`target_bbox_xywh=null` | 可见部分中心误差 |
| 完全遮挡 `full_occlusion` | 可观测框均为 `null`；可提供 `estimated_bbox_xywh` 及估计依据和不确定度 | 估计中心误差，单列诊断 |
| 完全出画 `out_of_view` | 可观测框均为 `null`；可提供画面外的 `estimated_bbox_xywh` | 估计中心误差，单列诊断 |
| 身份或位置不明 `ambiguous` | 可观测框均为 `null`；仅在有明确估计依据时提供估计框 | 有估计时单列诊断，否则不计算位置误差 |

新标注中的 `visible` 必须表示目标完整可见；轻微遮挡或被画面边界截断时也不能仅因可见比例较高就进入 IoU 组。旧版 `visible` 曾允许 `visibility_ratio >= 0.8`，迁移时必须人工核对每帧，不能按状态字面自动认定其完整可见。

部分遮挡候选框只有在人工确认其准确包围**实际可见部分**后，才能写入 `visible_bbox_xywh`。没有可见部分框时该帧仍待审核。旧项目已有部分遮挡完整目标框时应保留原始记录和版本；新评测不得把该框当作部分遮挡的 IoU 真值。`bbox_valid` 若专指完整 `target_bbox_xywh`，部分遮挡时为 `false`；可另用 `visible_bbox_valid=true` 表示可见部分框已确认。不要把 `bbox_valid=false` 误解为该帧没有可用的可见区域真值。

## 2. 指标定义

1. **完整可见 IoU**：仅对已确认完整可见且目标身份正确、真值框和算法输出框均有效的帧计算。无算法框另计缺框率，不把缺框帧从分母中悄悄删掉；具体成功率门限由评测方案另定。
2. **部分遮挡中心误差**：真值中心为 `visible_bbox_xywh` 的中心；算法中心为该帧正式跟踪输出框的中心。欧氏距离以源图像素报告，并单列有效帧数、缺输出帧数与身份错误帧数。用户说明现有跟踪输出通常经 detector 修正为可见区域框；若某算法输出的是完整目标框，须在结果中标明框语义，不能把两种语义的中心误差直接比较。
3. **完全遮挡和出画估计中心误差**：估计参考点为 `estimated_bbox_xywh` 的中心，分别按状态单列，且必须标作“相对于人工辅助估计的误差”。保留估计方法、置信等级、不确定范围及依据帧。缺估计框或缺算法预测框时不计算数值误差，分别报告覆盖率和缺输出率。出画中心允许位于图像外，不得裁剪到边界。该指标不得写作可观测位置精度，也不授权设备控制。
4. 同类别干扰下的身份正确性、重捕延迟和错误重捕仍须独立报告。位置接近不等于身份正确；detector 候选不能直接作为正式跟踪输出或 `control_valid`。

## 3. 版本与交接

- 新桌面工具导出使用 `ground_truth_schema_version=1.1`，并在元数据中记录 `evaluation_policy_version=full-visible-iou-other-center-v1`。逐帧记录 `annotation_policy_version=1.1`；旧项目未按新口径重审的帧计入 `legacy_policy_frame_count`，使导出保持草稿。旧版数据不就地覆盖，视频、标注包和评测脚本的哈希与版本必须随结果保存。
- `scripts/evaluate_occ_video_1.py` 等现有评测程序尚未按此版本修改。下游评测对话消费新标注前应先完成指标分组、估计中心单列、缺框计数与旧版结果隔离；不能仅因数据包标明 v1.1 就声称评测已符合本修订。
- `docs/progress/STATUS.md` 和 `docs/progress/integration-contract.yaml` 由协调对话维护。本任务通过 `docs/progress/annotation-desktop.md` 的 Handoff 交接本修订，不直接修改这两个文件。
