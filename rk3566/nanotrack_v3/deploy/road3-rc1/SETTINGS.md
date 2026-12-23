# Road3-RC1 参数核对表

本表对照 [ControllerConfig](../../include/controller_config.hpp)、[冻结文件](config/controller.conf) 和主机 `road3_rc1_offline` 对实际对象的 `effective.json` 读回。后者 SHA-256 为 `e1b456c3f862a52161a3ca0cb5fa69de07588ba83db7f8eac298f69006c763d8`。板端应保留自己的读回，逐项比较语义。浮点列显示序列化后的实际精度，配置仍用原字符串。201 个字段中显式 195 个，另有 3 个取结构体初值、3 个已弃用且解析器拒绝显式设置。不得从本表重写配置。

## 配置之外的约束

- 有路径时 `load_controller_config` 从结构体初值读入文件，不经 `default_controller_config("visible")` 的便利默认值。另有 `detector_vocabulary` 和 `detector_profile` 来自已核验的引擎。必须为 Road3、`person,rider,vehicle` 和分层重捕。用途阈值与精确边界见 [README](README.md)。`calibrated=false` 仍如实保留，不能据此推断没有读取分层阈值。
- 下表列出所有布尔字段，初值均为 false，读回 67 项 true，7 项 false。true 只表示允许。类别、状态、足够的历史、检测批次有效性、是否有测量框和相机输入会进一步限制触发。主机证据没有覆盖每个逻辑分支。
- `passage_profile_enabled()` 同时需要车辆通行、车辆遮挡保护、运动搜索、重捕检测支持、全目标模式和分层配置。`vehicle_passage_enabled` 还需要目标类为 2。人、骑行者和 UNKNOWN 不会得到同一套车辆规则。`road3_vehicle_entry_guard`、车辆补丁和对比度等分支仍可能在 A8 上工作。
- 实例引导已关，预取字段虽开也不能单独启用实例引导。普通稳定更新门槛为 1,000,000 帧，近期更新间隔 1,000,000 ms。短片通常不会靠常规定时更新模板，重捕后仍可能建立、确认或回滚暂存模板。
- `src/long_term_runtime.cpp` 的 `measured_roi` 在 4K 片段和自动分类的人手拖框调试可为真。A8 的 SDK 输入和离线回调均为假。依赖此条件的矩形和车身种子逻辑、端部跟踪及其标定、灰度引导及过滤、未分类长车分支和宽检测窗口不会按实测框模式触发。测量宽度 ≥320 且 ≥2 倍高度时，具备其他条件的检测源窗口可按两倍宽向上取 128 的倍数，上限 1280。A8 用普通 416 源窗口。网络始终为 640。详见 [初始化](README.md)。
- 生产启动环境如下。`adapters/a8/road3_rc1.hpp` 和 `runtime/start.sh` 双重约束。请求将检测工作线程绑定到大核，实际 CPU 掩码须在设备确认。`AI_CONTROL_LIMIT=0` 不影响宿主自身限幅。相机运动补偿关闭，视觉估计、目标运动搜索和模板验证仍按各自条件执行。

```sh
unset AI_DEBUG_DIR
export AI_CONTROL_LIMIT=0 AI_CAMERA_MOTION=0 AI_CAMERA_FUSED_PREPROCESS=0 AI_CAMERA_OVERLAP=0
export AI_CAMERA_FAST_RESIZE=0 AI_CAMERA_WORKER=0 AI_CORNER_CAPTURE=0 AI_DEBUG_IMAGES=0
export AI_DETECTOR_BIG_CORES=1 AI_DETECTOR_TIMING=0
```

## 布尔开关

| 字段 | 结构体初值 | controller.conf | 实际读回 |
|---|---|---|---|
| `calibrated` | false | false | false |
| `guarded_visual_tracking_enabled` | false | true | true |
| `display_expire_shrink_enabled` | false | true | true |
| `published_axis_recovery_enabled` | false | true | true |
| `early_detector_validation_enabled` | false | true | true |
| `adaptive_display_enabled` | false | true | true |
| `display_detector_refresh_enabled` | false | true | true |
| `display_stability_enabled` | false | true | true |
| `display_static_anchor_enabled` | false | true | true |
| `suspected_detector_guard_enabled` | false | true | true |
| `suspected_tracklet_hold_enabled` | false | false | false |
| `recognized_response_continuity_grace_enabled` | false | true | true |
| `response_continuity_reanchor_raw_size_enabled` | false | true | true |
| `tracking_safe_retry_enabled` | false | true | true |
| `visual_probe_tracker_diagnostic_enabled` | false | true | true |
| `visual_probe_tracker_recovery_enabled` | false | true | true |
| `detector_identity_enabled` | false | true | true |
| `detector_aligned_initialization_enabled` | false | true | true |
| `road3_vehicle_symmetric_size` | false | true | true |
| `road3_vehicle_occlusion_guard` | false | true | true |
| `road3_vehicle_motion_takeover` | false | true | true |
| `road3_vehicle_high_score_guard` | false | true | true |
| `road3_vehicle_weak_template_guard` | false | true | true |
| `road3_vehicle_coast_continuity` | false | true | true |
| `road3_vehicle_weak_recovery_refine` | false | true | true |
| `road3_vehicle_fragment_entry_guard` | false | true | true |
| `road3_vehicle_recovery_extent_guard` | false | true | true |
| `road3_vehicle_coast_blend` | false | true | true |
| `road3_vehicle_border_strip_guard` | false | true | true |
| `road3_vehicle_shrink_continuity` | false | true | true |
| `road3_vehicle_scale_transition` | false | true | true |
| `road3_vehicle_tight_output` | false | true | true |
| `road3_vehicle_resume_fit` | false | true | true |
| `road3_vehicle_follow` | false | true | true |
| `road3_vehicle_passage` | false | true | true |
| `road3_vehicle_passage_fit` | false | true | true |
| `road3_vehicle_stationary_guard` | false | true | true |
| `road3_vehicle_extent_motion` | false | true | true |
| `road3_vehicle_rect_seed` | false | true | true |
| `road3_vehicle_long_body` | false | true | true |
| `road3_vehicle_return_probe` | false | true | true |
| `road3_vehicle_crossing_guard` | false | true | true |
| `road3_vehicle_contrast` | false | true | true |
| `road3_vehicle_occlusion_trend` | false | true | true |
| `road3_vehicle_contrast_probe` | false | true | true |
| `road3_vehicle_end_calibration` | false | true | true |
| `road3_vehicle_entry_guard` | false | true | true |
| `road3_vehicle_long_return` | false | true | true |
| `road3_vehicle_neutral_guide` | false | true | true |
| `road3_vehicle_exit_guard` | false | true | true |
| `road3_vehicle_body_seed` | false | true | true |
| `road3_vehicle_neutral_filter` | false | true | true |
| `road3_vehicle_lane_guard` | false | true | true |
| `road3_vehicle_contraction_guard` | false | true | true |
| `road3_vehicle_overlap_guard` | false | true | true |
| `road3_vehicle_patch_guard` | false | true | true |
| `road3_vehicle_exit_margin` | false | true | true |
| `road3_distinct_end_tracking` | false | true | true |
| `tracking_instance_guide_enabled` | false | false | false |
| `tracking_instance_guide_prefetch_enabled` | false | true | true |
| `detector_full_object_crop_enabled` | false | false | false |
| `recovery_motion_audit_enabled` | false | 继承 | false |
| `frozen_motion_position_reanchor_enabled` | false | true | true |
| `recovery_confident_motion_gate_enabled` | false | true | true |
| `recovery_motion_gate_growth_enabled` | false | true | true |
| `recovery_tracker_supported_detector_enabled` | false | false | false |
| `search_preserve_held_trend_enabled` | false | true | true |
| `corroborated_motion_history_enabled` | false | true | true |
| `motion_search_enabled` | false | true | true |
| `search_reacquisition_requires_detector` | false | 弃用 | false |
| `recovery_conflict_requires_detector` | false | true | true |
| `recovery_requires_detector_support` | false | true | true |
| `recovery_restore_initial_aspect` | false | true | true |
| `lower_band_visibility_veto` | false | true | true |

## 其余字段

| 字段 | 结构体初值 | controller.conf | 实际读回 |
|---|---|---|---|
| `sensor` | "visible" | visible | visible |
| `template_policy` | TemplatePolicy::kRecentSafeV1 | recent_safe_v1 | recent_safe_v1 |
| `recovery_policy` | RecoveryPolicy::kUnifiedCandidatesV1 | unified_candidates_v1 | unified_candidates_v1 |
| `reliable_score` | 0.80F | 0.80 | 0.800000012 |
| `reliable_psr` | 8.0F | 4.2 | 4.19999981 |
| `reliable_apce` | 8.0F | 8.0 | 8 |
| `reliable_peak_margin` | 0.10F | 0.04 | 0.0399999991 |
| `weak_score` | 0.55F | 0.55 | 0.550000012 |
| `weak_psr` | 5.0F | 4.0 | 4 |
| `weak_apce` | 4.0F | 4.0 | 4 |
| `weak_peak_margin` | 0.04F | 0.02 | 0.0199999996 |
| `template_agreement_iou` | 0.30F | 0.30 | 0.300000012 |
| `max_center_distance` | 1.50F | 1.50 | 1.5 |
| `max_area_log_change` | 1.00F | 1.00 | 1 |
| `max_aspect_log_change` | 0.70F | 0.70 | 0.699999988 |
| `max_accepted_scale_step_ratio` | 1.00F | 1.0 | 1 |
| `accepted_scale_deadband_ratio` | 0.00F | 0.0 | 0 |
| `accepted_scale_smoothing_alpha` | 1.00F | 1.0 | 1 |
| `accepted_scale_median_window_frames` | 1 | 1 | 1 |
| `accepted_scale_direction_confirm_frames` | 1 | 1 | 1 |
| `accepted_scale_output_hysteresis_px` | 0.00F | 0.0 | 0 |
| `accepted_center_smoothing_alpha` | 1.00F | 1.0 | 1 |
| `accepted_center_max_correction_ratio` | 0.00F | 0.0 | 0 |
| `search_output_smoothing_alpha` | 0.00F | 0.50 | 0.5 |
| `max_reacquisition_center_distance` | 0.00F | 0.75 | 0.75 |
| `recovery_dual_template_max_motion_diagonals` | 1.0F | 继承 | 1 |
| `display_car_padding_x` | 0.0F | 0 | 0 |
| `display_car_padding_y` | 0.0F | 0 | 0 |
| `display_person_padding_x` | 0.0F | 0 | 0 |
| `display_person_padding_y` | 0.0F | 0 | 0 |
| `display_unknown_padding_x` | 0.0F | 0 | 0 |
| `display_unknown_padding_y` | 0.0F | 0 | 0 |
| `display_detector_blend_alpha` | 0.20F | 1.00 | 1 |
| `display_center_smoothing_alpha` | 1.00F | 1.00 | 1 |
| `display_max_size_step_ratio` | 0.05F | 0.05 | 0.0500000007 |
| `display_stability_center_deadband_ratio` | 0.04F | 0.04 | 0.0399999991 |
| `display_stability_size_deadband_ratio` | 0.03F | 0.03 | 0.0299999993 |
| `display_stability_center_alpha` | 0.65F | 0.65 | 0.649999976 |
| `display_stability_size_alpha` | 0.25F | 0.25 | 0.25 |
| `display_stability_max_center_step_ratio` | 0.75F | 0.75 | 0.75 |
| `display_stability_max_center_lag_ratio` | 1.0F | 1.00 | 1 |
| `display_suspected_max_center_step_ratio` | 0.15F | 0.15 | 0.150000006 |
| `display_detection_consistency_iou` | 0.50F | 0.50 | 0.5 |
| `display_detection_confirmations` | 2 | 2 | 2 |
| `display_reacquisition_blend_frames` | 5 | 1 | 1 |
| `display_detector_min_interval_ms` | 100 | 100 | 100 |
| `display_detector_initial_interval_ms` | 200 | 200 | 200 |
| `display_detector_max_interval_ms` | 1000 | 1000 | 1000 |
| `display_runtime_p95_speedup_ms` | 20.0F | 20.0 | 20 |
| `display_runtime_p95_slowdown_ms` | 25.0F | 25.0 | 25 |
| `display_runtime_p95_pause_ms` | 30.0F | 30.0 | 30 |
| `uncertain_ms` | 200 | 200 | 200 |
| `local_recovery_ms` | 1000 | 1000 | 1000 |
| `assisted_recovery_ms` | 3000 | 3000 | 3000 |
| `suspicion_enter_ms` | 100 | 100 | 100 |
| `suspicion_clear_ms` | 100 | 100 | 100 |
| `recognized_suspect_min_failed_metrics` | 3 | 3 | 3 |
| `unknown_suspect_min_failed_metrics` | 1 | 3 | 3 |
| `unknown_response_grace_ms` | 0 | 1500 | 1500 |
| `unknown_response_recovery_ms` | 100 | 60 | 60 |
| `unknown_response_stable_recovery_ms` | 0 | 120 | 120 |
| `unknown_search_seed_min_ms` | 0 | 120 | 120 |
| `response_psr_drop_ratio` | 0.25F | 0.25 | 0.25 |
| `response_apce_drop_ratio` | 0.30F | 0.30 | 0.300000012 |
| `recent_visibility_height_ratio` | 0.0F | 0.0 | 0 |
| `recent_visibility_center_residual` | 0.0F | 0.0 | 0 |
| `visual_suspect_bright_ratio` | 0.0F | 0.90 | 0.899999976 |
| `visual_suspect_min_confidence` | 0.40F | 0.40 | 0.400000006 |
| `visual_suspect_max_center_px` | 30.0F | 30 | 30 |
| `visual_suspect_consecutive_frames` | 2 | 2 | 2 |
| `recognized_response_continuity_grace_ms` | 250 | 1000 | 1000 |
| `road3_vehicle_size_scale` | 1.0F | 继承 | 1 |
| `road3_vehicle_output_scale` | 1.0F | 0.95 | 0.949999988 |
| `tracking_instance_guide_max_age_ms` | 300 | 150 | 150 |
| `suspected_detector_guard_min_confidence` | 0.35F | 0.35 | 0.349999994 |
| `suspected_detector_guard_min_iou` | 0.50F | 0.50 | 0.5 |
| `suspected_detector_guard_required_hits` | 2 | 2 | 2 |
| `occlusion_hold_frames` | 12 | 12 | 12 |
| `occlusion_trigger_consecutive_unreliable` | 2 | 2 | 2 |
| `occlusion_trigger_min_dimension_ratio` | 0.70F | 0.70 | 0.699999988 |
| `occlusion_reference_window` | 8 | 8 | 8 |
| `occlusion_probe_interval_frames` | 5 | 5 | 5 |
| `occlusion_gradual_dimension_ratio` | 0.85F | 0.85 | 0.850000024 |
| `occlusion_gradual_consecutive_frames` | 2 | 2 | 2 |
| `occlusion_min_reference_samples` | 3 | 3 | 3 |
| `occlusion_shrink_step_ratio` | 0.97F | 0.97 | 0.970000029 |
| `occlusion_suspicion_clear_frames` | 2 | 2 | 2 |
| `occlusion_peak_margin_drop` | 0.02F | 0.02 | 0.0199999996 |
| `occlusion_motion_residual_threshold` | 0.75F | 0.75 | 0.75 |
| `occlusion_confirmation_iou` | 0.50F | 0.50 | 0.5 |
| `occlusion_confirmation_center_distance` | 0.35F | 0.35 | 0.349999994 |
| `occlusion_confirmation_max_area_log_change` | 0.50F | 0.50 | 0.5 |
| `occlusion_confirmation_max_aspect_log_change` | 0.40F | 0.40 | 0.400000006 |
| `detector_interval_ms` | 500 | 100 | 100 |
| `detector_stale_ms` | 150 | 150 | 150 |
| `detector_max_candidates` | 3 | 3 | 3 |
| `detector_candidate_max_center_ratio` | 0.15F | 0.02 | 0.0199999996 |
| `detector_target_mode` | DetectorTargetMode::kFullObject | full_object | FULL_OBJECT |
| `detector_search_scale` | 1.5F | 1.5 | 1.5 |
| `detector_subtarget_max_probes` | 9 | 9 | 9 |
| `detector_confirmation_iou` | 0.50F | 0.50 | 0.5 |
| `detector_confirmation_center_distance` | 0.35F | 0.35 | 0.349999994 |
| `detector_confirmation_max_area_log_change` | 0.50F | 0.50 | 0.5 |
| `detector_confirmation_max_aspect_log_change` | 0.40F | 0.40 | 0.400000006 |
| `stable_frames_for_update` | 15 | 1000000 | 1000000 |
| `recent_update_interval_ms` | 1000 | 1000000 | 1000000 |
| `recent_probation_frames` | 3 | 3 | 3 |
| `template_bridge_min_stable_frames` | 0 | 弃用 | 0 |
| `template_bridge_max_duration_ms` | 0 | 弃用 | 0 |
| `confirmation_window` | 3 | 3 | 3 |
| `confirmation_required` | 2 | 2 | 2 |
| `search_tracking` | 1.0F | 1.0 | 1 |
| `search_uncertain` | 1.5F | 1.5 | 1.5 |
| `search_local_initial` | 2.0F | 2.0 | 2 |
| `search_local_late` | 3.0F | 3.0 | 3 |
| `search_assisted` | 4.0F | 4.0 | 4 |
| `search_lost` | 4.0F | 4.0 | 4 |
| `motion_alpha` | 0.85F | 0.85 | 0.850000024 |
| `motion_beta` | 0.05F | 0.05 | 0.0500000007 |
| `motion_max_dt_ms` | 200 | 200 | 200 |
| `recovery_confirmation_required` | 2 | 3 | 3 |
| `search_reacquisition_min_age_ms` | 0 | 400 | 400 |
| `motion_search_confidence_ms` | 1000 | 2500 | 2500 |
| `motion_max_speed_diagonals_per_s` | 100.0F | 1.0 | 1 |
| `motion_max_acceleration_diagonals_per_s2` | 1000.0F | 2.0 | 2 |
| `motion_scale_rate_limit_per_s` | 100.0F | 0.50 | 0.5 |
| `search_probe_interval_ms` | 100 | 100 | 100 |
