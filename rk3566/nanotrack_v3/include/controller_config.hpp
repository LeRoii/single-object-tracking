#pragma once

#include "long_term_types.hpp"
#include "detector_profile.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace nanotrack {

enum class TemplatePolicy { kRecentSafeV1 };
enum class RecoveryPolicy { kUnifiedCandidatesV1 };

const char* to_string(TemplatePolicy policy);
const char* to_string(RecoveryPolicy policy);

struct ControllerConfig {
  std::string sensor = "visible";
  bool calibrated = false;
  TemplatePolicy template_policy = TemplatePolicy::kRecentSafeV1;
  RecoveryPolicy recovery_policy = RecoveryPolicy::kUnifiedCandidatesV1;

  float reliable_score = 0.80F;
  float reliable_psr = 8.0F;
  float reliable_apce = 8.0F;
  float reliable_peak_margin = 0.10F;
  float weak_score = 0.55F;
  float weak_psr = 5.0F;
  float weak_apce = 4.0F;
  float weak_peak_margin = 0.04F;
  float template_agreement_iou = 0.30F;
  float max_center_distance = 1.50F;
  float max_area_log_change = 1.00F;
  float max_aspect_log_change = 0.70F;
  float max_accepted_scale_step_ratio = 1.00F;
  float accepted_scale_deadband_ratio = 0.00F;
  float accepted_scale_smoothing_alpha = 1.00F;
  int accepted_scale_median_window_frames = 1;
  int accepted_scale_direction_confirm_frames = 1;
  float accepted_scale_output_hysteresis_px = 0.00F;
  float accepted_center_smoothing_alpha = 1.00F;
  float accepted_center_max_correction_ratio = 0.00F;
  // 0 disables smoothing of a frozen-motion search output. Search crops retain
  // their independent motion hypothesis regardless of this publication filter.
  float search_output_smoothing_alpha = 0.00F;
  float max_reacquisition_center_distance = 0.00F;
  // Limit for full-object dual-template recovery, in predicted-box diagonals.
  float recovery_dual_template_max_motion_diagonals = 1.0F;

  // Opt-in visual recurrence, appearance checks and provisional search geometry.
  bool guarded_visual_tracking_enabled = false;
  bool display_expire_shrink_enabled = false;
  bool published_axis_recovery_enabled = false;
  bool early_detector_validation_enabled = false;
  bool adaptive_display_enabled = false;
  bool display_detector_refresh_enabled = false;
  float display_car_padding_x = 0.0F;
  float display_car_padding_y = 0.0F;
  float display_person_padding_x = 0.0F;
  float display_person_padding_y = 0.0F;
  float display_unknown_padding_x = 0.0F;
  float display_unknown_padding_y = 0.0F;
  float display_detector_blend_alpha = 0.20F;
  float display_center_smoothing_alpha = 1.00F;
  float display_max_size_step_ratio = 0.05F;
  // Optional display-only stabilization. It never changes the tracker or
  // control boxes published by the controller.
  bool display_stability_enabled = false;
  // For an unknown target whose initial image patch stays unchanged, hold
  // its display box at the established location until the image changes.
  bool display_static_anchor_enabled = false;
  float display_stability_center_deadband_ratio = 0.04F;
  float display_stability_size_deadband_ratio = 0.03F;
  float display_stability_center_alpha = 0.65F;
  float display_stability_size_alpha = 0.25F;
  float display_stability_max_center_step_ratio = 0.75F;
  float display_stability_max_center_lag_ratio = 1.0F;
  // Recognized targets retain the detector offset during tentative frames.
  // Bound their visible center step while entering and leaving SUSPECTED.
  float display_suspected_max_center_step_ratio = 0.15F;
  float display_detection_consistency_iou = 0.50F;
  int display_detection_confirmations = 2;
  int display_reacquisition_blend_frames = 5;
  std::int64_t display_detector_min_interval_ms = 100;
  std::int64_t display_detector_initial_interval_ms = 200;
  std::int64_t display_detector_max_interval_ms = 1000;
  float display_runtime_p95_speedup_ms = 20.0F;
  float display_runtime_p95_slowdown_ms = 25.0F;
  float display_runtime_p95_pause_ms = 30.0F;

  std::int64_t uncertain_ms = 200;
  std::int64_t local_recovery_ms = 1000;
  std::int64_t assisted_recovery_ms = 3000;
  // Candidate defaults pending calibration.
  std::int64_t suspicion_enter_ms = 100;
  std::int64_t suspicion_clear_ms = 100;
  // Recognized targets: distinct absolute/relative response failures needed
  // to enter SUSPECTED. UNKNOWN uses its separate threshold.
  std::int64_t recognized_suspect_min_failed_metrics = 3;
  // Zero preserves the ordinary response-quality search policy.
  // 1 preserves legacy entry; 2 counts distinct absolute/relative failures.
  std::int64_t unknown_suspect_min_failed_metrics = 1;
  std::int64_t unknown_response_grace_ms = 0;
  // Continuous reliable response needed to clear UNKNOWN grace only.
  std::int64_t unknown_response_recovery_ms = 100;
  // Zero disables the corroborated response path and provisional search seed.
  std::int64_t unknown_response_stable_recovery_ms = 0;
  std::int64_t unknown_search_seed_min_ms = 0;
  float response_psr_drop_ratio = 0.25F;
  float response_apce_drop_ratio = 0.30F;
  // Optional car-only early partial-visibility gate. Zero disables both.
  float recent_visibility_height_ratio = 0.0F;
  float recent_visibility_center_residual = 0.0F;
  // Optional visual evidence gate for an already suspected car. Zero disables.
  float visual_suspect_bright_ratio = 0.0F;
  float visual_suspect_min_confidence = 0.40F;
  float visual_suspect_max_center_px = 30.0F;
  int visual_suspect_consecutive_frames = 2;
  // Experimental detector corroboration of a reliable NanoTrack observation.
  bool suspected_detector_guard_enabled = false;
  bool suspected_tracklet_hold_enabled = false;
  // Follow a continuous, control-invalid Recent crop through
  // a response dip while trusted motion and learning remain frozen.
  bool recognized_response_continuity_grace_enabled = false;
  std::int64_t recognized_response_continuity_grace_ms = 250;
  // Adopt the verified current extent at response-continuity reanchor.
  bool response_continuity_reanchor_raw_size_enabled = false;
  // Trial: retry a visibly degraded ordinary Recent inference with Safe on
  // the same frame; healthy frames keep the existing single-head schedule.
  bool tracking_safe_retry_enabled = false;
  bool visual_probe_tracker_diagnostic_enabled = false;
  bool visual_probe_tracker_recovery_enabled = false;
  // Experimental identity evidence uses a bounded independent refresh cadence.
  bool detector_identity_enabled = false;
  bool detector_aligned_initialization_enabled = false;
  // Optional Road3 vehicle calibration. Keep other vocabularies and the
  // detector envelope used for display and click arbitration unchanged.
  float road3_vehicle_size_scale = 1.0F;
  // Mutually exclusive alternative applied only at the output boundary.
  float road3_vehicle_output_scale = 1.0F;
  bool road3_vehicle_symmetric_size = false;
  bool road3_vehicle_occlusion_guard = false;
  bool road3_vehicle_motion_takeover = false;
  bool road3_vehicle_high_score_guard = false;
  bool road3_vehicle_weak_template_guard = false;
  bool road3_vehicle_coast_continuity = false;
  bool road3_vehicle_weak_recovery_refine = false;
  bool road3_vehicle_fragment_entry_guard = false;
  bool road3_vehicle_recovery_extent_guard = false;
  bool road3_vehicle_coast_blend = false;
  bool road3_vehicle_border_strip_guard = false;
  bool road3_vehicle_shrink_continuity = false;
  bool road3_vehicle_scale_transition = false;
  bool road3_vehicle_tight_output = false;
  bool road3_vehicle_resume_fit = false;
  bool road3_vehicle_follow = false;
  bool road3_vehicle_passage = false;
  bool road3_vehicle_passage_fit = false;
  bool road3_vehicle_stationary_guard = false;
  bool road3_vehicle_extent_motion = false;
  bool road3_vehicle_rect_seed = false;
  bool road3_vehicle_long_body = false;
  bool road3_vehicle_return_probe = false;
  bool road3_vehicle_crossing_guard = false;
  bool road3_vehicle_contrast = false;
  bool road3_vehicle_occlusion_trend = false;
  bool road3_vehicle_contrast_probe = false;
  bool road3_vehicle_end_calibration = false;
  bool road3_vehicle_entry_guard = false;
  bool road3_vehicle_long_return = false;
  bool road3_vehicle_neutral_guide = false;
  bool road3_vehicle_exit_guard = false;
  bool road3_vehicle_body_seed = false;
  bool road3_vehicle_neutral_filter = false;
  bool road3_vehicle_lane_guard = false;
  bool road3_vehicle_contraction_guard = false;
  bool road3_vehicle_overlap_guard = false;
  bool road3_vehicle_patch_guard = false;
  bool road3_vehicle_exit_margin = false;
  bool road3_distinct_end_tracking = false;
  bool tracking_instance_guide_enabled = false;
  bool tracking_instance_guide_prefetch_enabled = false;
  std::int64_t tracking_instance_guide_max_age_ms = 300;
  bool detector_full_object_crop_enabled = false;
  bool recovery_motion_audit_enabled = false;
  bool frozen_motion_position_reanchor_enabled = false;
  bool recovery_confident_motion_gate_enabled = false;
  bool recovery_motion_gate_growth_enabled = false;
  bool recovery_tracker_supported_detector_enabled = false;
  bool search_preserve_held_trend_enabled = false;
  bool corroborated_motion_history_enabled = false;
  float suspected_detector_guard_min_confidence = 0.35F;
  float suspected_detector_guard_min_iou = 0.50F;
  int suspected_detector_guard_required_hits = 2;
  int occlusion_hold_frames = 12;
  // Legacy parsing/metadata compatibility; adaptive coast uses size evidence.
  int occlusion_trigger_consecutive_unreliable = 2;
  float occlusion_trigger_min_dimension_ratio = 0.70F;
  int occlusion_reference_window = 8;
  int occlusion_probe_interval_frames = 5;
  float occlusion_gradual_dimension_ratio = 0.85F;
  int occlusion_gradual_consecutive_frames = 2;
  int occlusion_min_reference_samples = 3;
  float occlusion_shrink_step_ratio = 0.97F;
  int occlusion_suspicion_clear_frames = 2;
  float occlusion_peak_margin_drop = 0.02F;
  float occlusion_motion_residual_threshold = 0.75F;
  float occlusion_confirmation_iou = 0.50F;
  float occlusion_confirmation_center_distance = 0.35F;
  float occlusion_confirmation_max_area_log_change = 0.50F;
  float occlusion_confirmation_max_aspect_log_change = 0.40F;
  std::int64_t detector_interval_ms = 500;
  std::int64_t detector_stale_ms = 150;
  std::size_t detector_max_candidates = 3;
  float detector_candidate_max_center_ratio = 0.15F;
  DetectorTargetMode detector_target_mode = DetectorTargetMode::kFullObject;
  float detector_search_scale = 1.5F;
  std::size_t detector_subtarget_max_probes = 9;
  float detector_confirmation_iou = 0.50F;
  float detector_confirmation_center_distance = 0.35F;
  float detector_confirmation_max_area_log_change = 0.50F;
  float detector_confirmation_max_aspect_log_change = 0.40F;

  int stable_frames_for_update = 15;
  std::int64_t recent_update_interval_ms = 1000;
  int recent_probation_frames = 3;
  int template_bridge_min_stable_frames = 0;
  std::int64_t template_bridge_max_duration_ms = 0;
  int confirmation_window = 3;
  int confirmation_required = 2;

  float search_tracking = 1.0F;
  float search_uncertain = 1.5F;
  float search_local_initial = 2.0F;
  float search_local_late = 3.0F;
  float search_assisted = 4.0F;
  float search_lost = 4.0F;

  float motion_alpha = 0.85F;
  float motion_beta = 0.05F;
  std::int64_t motion_max_dt_ms = 200;
  bool motion_search_enabled = false;
  bool search_reacquisition_requires_detector = false;
  // For known classes, require independent detector evidence after an identity
  // conflict. UNKNOWN uses tracker-only confirmation once current conflicts clear.
  bool recovery_conflict_requires_detector = false;
  int recovery_confirmation_required = 2;
  // Applies to known classes; UNKNOWN cannot request class-matched detection.
  bool recovery_requires_detector_support = false;
  bool recovery_restore_initial_aspect = false;
  bool lower_band_visibility_veto = false;
  std::int64_t search_reacquisition_min_age_ms = 0;
  std::int64_t motion_search_confidence_ms = 1000;
  float motion_max_speed_diagonals_per_s = 100.0F;
  float motion_max_acceleration_diagonals_per_s2 = 1000.0F;
  float motion_scale_rate_limit_per_s = 100.0F;
  std::int64_t search_probe_interval_ms = 100;
  // Populated only by the verified engine, never by a generic tracking config.
  DetectorVocabulary detector_vocabulary = DetectorVocabulary::kLegacy;
  DetectorProfile detector_profile{};

  bool staged_vehicle(std::optional<int> id) const {
    return id == 2 && detector_target_mode == DetectorTargetMode::kFullObject &&
           detector_profile.tiered_recovery();
  }

  bool passage_profile_enabled() const {
    return road3_vehicle_passage && road3_vehicle_occlusion_guard && motion_search_enabled &&
        recovery_requires_detector_support && detector_target_mode == DetectorTargetMode::kFullObject &&
        detector_profile.tiered_recovery();
  }

  bool vehicle_passage_enabled(std::optional<int> id) const {
    return id == 2 && passage_profile_enabled();
  }
};

ControllerConfig default_controller_config(const std::string& sensor);
ControllerConfig load_controller_config(const std::string& path);
void validate_controller_config(const ControllerConfig& config);
std::string controller_config_identity(const ControllerConfig& config);

}  // namespace nanotrack
