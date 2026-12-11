# 遮挡辅助估计与评测口径修订 v1.2

**日期：** 2026-12-11  
**适用范围：** 新制作或重新导出的长时单目标跟踪标注包。历史数据和指标继续保留原版本。

本文延续 [v1.1 的完整可见 IoU、部分遮挡可见中心和身份评测口径](ground-truth-evaluation-policy-v1.1.zh-CN.md)，仅修订完全遮挡及出画期间的辅助估计、字段要求和评测用途。本文与 v1.1 或 [长时真值需求 v1.0](long-term-tracking-dataset-ground-truth-requirements.zh-CN.md) 冲突时，以本文为准。

## 1. 辅助估计生成

- `full_occlusion` 和 `out_of_view` 帧的 `target_bbox_xywh`、`visible_bbox_xywh` 均为 `null`。`estimated_bbox_xywh` 可选，始终是辅助估计，不是可观测真值。
- 标注工具的 `forward_motion` 候选只使用遮挡开始前、按当前口径人工确认且身份确定的**完整可见** `target_bbox_xywh`。至少需要连续两帧；取最近连续的最多五帧，以其中心对帧号作线性拟合，并从最后一个真值中心前向外推。框宽高保持最后一个完整可见真值框的尺寸。`partial_occlusion` 的 `visible_bbox_xywh` 不参与速度、位置或尺寸计算。
- 工具批量生成的框是待审核候选。逐帧确认或调整后才写入 `estimated_bbox_xywh`；既有人工估计框不被批量覆盖。若外推中心已出画，`full_occlusion` 区间生成停止，应重新检查状态或手工处理。
- 保留原始自动框 `estimate_initial_bbox_xywh`、生成方法版本 `estimate_generation_version`、依据帧 `estimate_basis_frames`、依据真值哈希 `estimate_basis_truth_sha256`、人工调整标记 `estimate_manual_adjusted` 和人工是否参考后续帧 `estimate_review_uses_future_frames`。人工参考重现后的帧属于离线复核，不得据此证明在线前向预测能力。手工创建估计框时，记录方法和依据帧；无有意义估计时允许不画框。

## 2. 字段与审核

有估计框时，`estimate_method` 与 `estimate_basis_frames` 必填；前向法依据帧只能早于当前帧，双向插值须同时包含前后帧。`estimate_confidence`、`estimate_uncertainty_px`、`estimate_scale_uncertainty_ratio` 和 `estimate_reviewer_note` 改为选填。人无法可靠估计完全遮挡位置的不确定半径，因此不要求填写，也不得用缺失值冒充零误差或高置信度。`estimate_available` 明确表示本帧是否有辅助估计框。

工具导出 `ground_truth_schema_version=1.2`、`evaluation_policy_version=full-visible-iou-reappearance-v2`，并标记 `occlusion_estimate_scoring=qualitative_only`。尚未确认的外推候选、依据真值已变化的自动估计，以及缺少方法或依据帧的旧估计框都会使导出保持草稿，直至重新生成或复核。缺少上述选填字段本身不使其成为草稿。逐帧可观测真值仍按 v1.1 审核，旧记录不因本次辅助估计字段修订而自动重标。

## 3. 评测用途

- 完整可见帧只用人工确认的完整目标框计算 IoU；部分遮挡帧只用人工确认的可见部分框中心计算误差，沿用 v1.1 分组。
- 完全遮挡和出画时，辅助估计框只供可视化与“是否明显失常”的人工复核；不计算相对于这些框的正式位置准确率或中心误差。原始自动外推框与人工调整框分别保留，不可用后者反向给同一外推方法打准确率。
- 位置跳变、出画、尺寸异常和长时间外推应作为复核线索；“明显失常”目前是定性判断，不能冒充已标定的数值门限。记录缺输出、身份错误以及首次可靠重现后的定位和找回耗时。首次可靠重现帧的可观测真值可用于客观评价预测终点和重捕效果。
- 辅助估计本身不授权设备控制；detector 候选也不能直接产生 `control_valid=true`。算法运行、板端验证和吊舱人工验收继续分别取证。

现有 `scripts/evaluate_occ_video_1.py` 尚未消费本版桌面标注包。下游评测器须先实现本版指标分组、版本隔离和重现后评分，才能宣称已按 v1.2 评测。
