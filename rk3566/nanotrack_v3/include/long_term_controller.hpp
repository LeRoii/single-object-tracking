#pragma once

#include "controller_config.hpp"
#include "camera_search_motion.hpp"
#include "long_term_types.hpp"
#include "motion_estimator.hpp"
#include "occlusion_evidence.hpp"
#include "response_baseline.hpp"
#include "vehicle_passage.hpp"
#include "recovery_candidates.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace nanotrack {

struct SearchPlan {
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  TrackingMode mode = TrackingMode::kTracking;
  TrackingPhase tracking_phase = TrackingPhase::kInvalid;
  bool observation_valid = false;
  ControlSource control_source = ControlSource::kNone;
  BBox motion_predicted_bbox{};
  BBox predicted_bbox{};
  // Provisional visual crop only; predicted_bbox remains the geometry-gate
  // reference and motion_predicted_bbox remains the independent coast.
  std::optional<BBox> tentative_visual_crop;
  // The rejected-response carrier follows its own adjacent visual extent;
  // the trusted committed size remains frozen for motion and control.
  bool response_continuity_crop = false;
  float search_scale = 1.0F;
  HypothesisSource hypothesis_source = HypothesisSource::kMotion;
  DetectorTargetMode detector_target_mode = DetectorTargetMode::kFullObject;
  std::optional<std::uint64_t> detector_candidate_id;
  std::optional<BBox> detector_candidate_region;
  std::optional<int> detector_candidate_class_id;
  std::optional<float> detector_candidate_confidence;
  std::optional<float> detector_candidate_center_ratio;
  std::size_t detector_same_class_candidates = 0;
  bool detector_same_class_ambiguous = false;
  bool vehicle_trial_veto = false;
  // Hints from the current image. Never an observation or detector hit.
  bool vehicle_history_interrupted = false;
  bool vehicle_camera_input = false;
  bool unclassified_long_roi = false;
  bool vehicle_wide_context = false;
  bool vehicle_appearance_mismatch = false;
  bool vehicle_stationary_hidden = false;
  bool vehicle_patch_hidden = false;
  bool vehicle_hidden() const { return vehicle_stationary_hidden || vehicle_patch_hidden; }
  bool vehicle_patch_fit = false;
  bool vehicle_lane_risk = false;
  std::optional<BBox> vehicle_patch;
  std::optional<MotionSnapshot> vehicle_entry;
  std::optional<BBox> vehicle_return_crop;
  bool detector_candidate_locked = false;
  std::size_t detector_probe_index = 0;
  bool request_detector = false;
  std::optional<DetectorRequest> detector_request;
  bool run_tracker = true;
  std::size_t hold_remaining_frames = 0;
  std::size_t occlusion_coast_age_frames = 0;
  OcclusionProbeType occlusion_probe_type = OcclusionProbeType::kNone;
  bool motion_control_authorized = false;
  bool visual_occlusion_search = false;
  // A fresh detector result corroborates this frame's NanoTrack observation.
  bool suspected_detector_guard = false;
  // A unique matching detector sequence supports target presence only. It
  // cannot directly accept the tracker box or alter the tracker crop.
  bool suspected_detector_presence = false;
  // Two unique hits with a fresh, strong match to the *decoded* vehicle.
  // Only permits continued local probing, never acceptance or learning.
  bool vehicle_shrink_supported = false;
  // One fresh unique match allows a short wait for the independent second hit.
  bool suspected_detector_pending = false;
  // A unique fresh detector batch agrees with the already accepted staged
  // recovery head and the still spatially aligned old Recent head.
  std::optional<std::uint64_t> recovery_probation_detector_source_frame_id;
  // The visual probe itself corroborated a reliable, shrinking Recent box.
  bool visual_probe_target_corrob = false;
  // Two reliable decoded tracker extents and the detector agree on the full
  // object while the size-limited observation covers only its center.
  std::optional<BBox> visual_probe_reanchor_bbox;
  // A fresh unique detection and two independently reliable decoded heads
  // agree on a smaller object after the committed box has lagged in scale.
  // The box comes from the tracker heads, never from the detector candidate.
  std::optional<BBox> visual_pair_shrink_reanchor_bbox;
  // Two fresh unique detector hits and both decoded NanoTrack heads confirm
  // a smaller full object. Geometry comes from the tracker pair.
  std::optional<BBox> detector_pair_shrink_reanchor_bbox;
  std::optional<BBox> detector_pair_display_bbox;
  // Two independent detections establish size; two reliable tracker heads
  // establish identity and center. The detector never supplies the center.
  std::optional<BBox> detector_verified_scale_bbox;
  // Detector-corroborated full-object inference produced agreeing Recent and
  // Safe decoded extents. The reanchor box comes only from those tracker heads.
  std::optional<BBox> full_object_tracker_reanchor_bbox;
  // A unique visual detection and two independent NanoTrack heads verified
  // the same target from a local crop. This frame remains provisional.
  bool visual_local_verified = false;
  std::optional<SearchHint> search_hint;
  std::int64_t motion_search_age_ms = -1;
  std::int64_t motion_velocity_age_ms = -1;
  bool camera_motion_applied = false;
  bool motion_prediction_confident = false;
  float motion_velocity_x = 0.0F;
  float motion_velocity_y = 0.0F;
  float motion_acceleration_x = 0.0F;
  float motion_acceleration_y = 0.0F;
  float motion_scale_velocity_width = 0.0F;
  float motion_scale_velocity_height = 0.0F;
  std::optional<RecoveryCandidateKey> recovery_probe;
  bool recovery_motion_audit = false;
  bool recovery_probe_shape_held = false;
  bool rollback_recent_probe = false;
  bool recovery_paired_tracker_probe = false;
  // Negative evidence only, supplied for a reused Recent/Safe response.
  bool unknown_appearance_mismatch = false;
  // Present only when this frame plans an unlocked subtarget offset.
  std::optional<bool> subtarget_probe_is_final;
  TemplateRunMode template_run_mode = TemplateRunMode::kRecentOnly;
  // Only the primary adjacent-frame inference may use a private visual
  // recurrence. Detector probes and search hypotheses keep their own crops.
  bool primary_tracking_crop = false;
};

enum class AcceptedObservationPath {
  kDirect,
  kTemplateBridge,  // Historical telemetry value.
  kShortConfirmation,
  kLocalOrDeeperRecovery,
  kDetectorRecovery,
  kOcclusionProbeRecovery,
  kSearchReacquisition,
  kPairedTrackletReanchor,
};

enum class TemplateTransitionResult { kNone, kPending, kApplied, kPrepareFailed, kTrackerRejected };

struct TemplateTransitionRequest {
  // A fresh acknowledgement ID for each action. The slot retains the ID of
  // its prepare request until it is committed or discarded.
  std::uint64_t transaction_id = 0;
  TemplateAction action = TemplateAction::kNone;
  BBox bbox{};
  bool recovery = false;
  std::uint64_t template_slot_id = 0;
  // Discard the staged slot, but retain a separately verified Recent track
  // only after the tracker acknowledges the exact discard transaction.
  bool retain_recent = false;
};

const char* to_string(TemplateTransitionResult result);

struct ControllerOutput {
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  TrackingMode mode = TrackingMode::kTracking;
  TrackingPhase tracking_phase = TrackingPhase::kInvalid;
  bool observation_valid = false;
  bool observation_present = false;
  bool trusted_for_state_update = false;
  ControlSource control_source = ControlSource::kNone;
  QualityLevel quality = QualityLevel::kRejected;
  BBox bbox{};
  BBox tracking_bbox{};
  BBox display_bbox{};
  BBox control_bbox{};
  bool control_valid = false;
  bool accepted = false;
  bool reacquired = false;
  std::int64_t recovery_wait_credit_ms = 0;
  bool appearance_hold = false;
  SceneSupport scene_support = SceneSupport::kNone;
  bool tentative_motion_conflict = false;
  bool recovery_shape_window_reset = false;
  std::size_t recovery_focus_retained_hits = 0;
  bool recovery_alias_restarted = false;
  bool vehicle_return_aligned = false;
  bool vehicle_fast_entry = false;
  std::optional<BBox> recovery_support_reference;
  std::optional<std::uint64_t> recovery_support_frame;
  bool motion_update_valid = false;
  bool motion_correction_applied = false;
  bool motion_input_frozen = false;
  bool motion_freeze_started = false;
  bool motion_freeze_cleared = false;
  std::int64_t motion_freeze_age_ms = 0;
  const char* motion_gate_reason = "NONE";
  std::optional<MotionSnapshot> search_entry_motion;
  std::optional<MotionSnapshot> search_entry_reference;
  bool search_entry_reference_held = false;
  bool search_entry_uses_reference = false;
  AcceptedObservationPath accepted_observation_path =
      AcceptedObservationPath::kDirect;
  TemplateKind selected_template = TemplateKind::kAnchor;
  TemplateAction template_action = TemplateAction::kNone;
  std::optional<TemplateTransitionRequest> template_transition;
  TemplateTransitionResult template_transition_result = TemplateTransitionResult::kNone;
  bool template_transition_applied = false;
  bool template_probation_active = false;
  bool recovery_probation_geometry_conflict = false;
  const char* recovery_probation_geometry_reason = nullptr;
  bool recovery_probation_detector_support = false;
  bool recovery_probation_detector_commit = false;
  int recovery_probation_detector_hits = 0;
  bool template_learning_paused_clipped = false;
  bool response_baseline_paused_clipped = false;
  std::uint8_t recovery_triad_rejoined_sources = 0;
  bool recovery_supported_shape_continuity = false;
  const char* template_transition_reason = "NONE";
  const char* state_change_reason = "NONE";
  // Diagnostic masks: score=1, PSR=2, APCE=4, peak margin=8.
  bool unknown_response_vote_enabled = false;
  int unknown_absolute_failure_mask = 0;
  int unknown_relative_failure_mask = 0;
  int unknown_failed_metric_count = 0;
  bool unknown_learning_paused = false;
  bool unknown_grace_active = false;
  std::int64_t unknown_grace_age_ms = 0;
  std::int64_t unknown_grace_reliable_ms = 0;
  std::int64_t unknown_grace_stable_ms = 0;
  int unknown_grace_peak_clean_frames = 0;
  const char* unknown_grace_exit_reason = "NONE";
  const char* unknown_geometry_reason = nullptr;
  BBox unknown_geometry_reference{};
  const char* recovery_reason = "NONE";
  const char* recovery_recent_quality = "NONE";
  const char* recovery_safe_quality = "NONE";
  bool recovery_triad_eligible = false;
  bool recovery_triad_focused = false;
  const char* recovery_conflict_cause = "NONE";
  std::optional<RecoveryConflictTrace> recovery_conflict_trace;
  std::optional<ResponseReference> trusted_response_reference;
  std::optional<float> response_psr_relative_delta;
  std::optional<float> response_apce_relative_delta;
  std::optional<float> response_peak_margin_absolute_delta;
  ResponseMetrics selected_metrics{};
  std::optional<BBox> selected_observation_bbox;
  float center_innovation_x = 0.0F;
  float center_innovation_y = 0.0F;
  float center_correction_x = 0.0F;
  float center_correction_y = 0.0F;
  bool center_correction_limited = false;
  float template_iou = 0.0F;
  float normalized_center_residual = 0.0F;
  float area_log_change = 0.0F;
  float aspect_log_change = 0.0F;
  float search_scale = 1.0F;
  HypothesisSource hypothesis_source = HypothesisSource::kMotion;
  DetectorBatchStatus detector_status = DetectorBatchStatus::kNone;
  std::size_t detector_candidates_queued = 0;
  std::size_t detector_position_valid_count = 0;
  std::size_t detector_tracker_supported_admissions = 0;
  std::size_t detector_position_rejected_count = 0;
  std::optional<std::uint64_t> detector_candidate_id;
  std::size_t detector_same_class_candidates = 0;
  bool detector_same_class_ambiguous = false;
  bool detector_candidate_locked = false;
  std::size_t detector_probe_index = 0;
  std::size_t detector_confirmation_attempts = 0;
  std::size_t detector_confirmation_hits = 0;
  bool occlusion_hold_triggered = false;
  std::size_t occlusion_hold_remaining_frames = 0;
  std::optional<float> occlusion_reference_width;
  std::optional<float> occlusion_reference_height;
  std::optional<float> occlusion_width_ratio;
  std::optional<float> occlusion_height_ratio;
  std::size_t occlusion_consecutive_unreliable_frames = 0;
  std::optional<float> occlusion_observation_width;
  std::optional<float> occlusion_observation_height;
  OcclusionReferenceSource occlusion_reference_source = OcclusionReferenceSource::kNone;
  bool occlusion_suspicion_active = false;
  bool occlusion_suspicion_started = false;
  bool occlusion_suspicion_cleared = false;
  std::size_t occlusion_suspicion_frames = 0;
  std::size_t occlusion_clean_frames = 0;
  std::size_t occlusion_width_shrink_frames = 0;
  std::size_t occlusion_height_shrink_frames = 0;
  bool occlusion_severe_evidence = false;
  bool occlusion_gradual_evidence = false;
  bool occlusion_template_evidence = false;
  bool occlusion_peak_margin_evidence = false;
  bool occlusion_motion_residual_evidence = false;
  OcclusionTriggerReason occlusion_trigger_reason = OcclusionTriggerReason::kNone;
  std::size_t occlusion_coast_age_frames = 0;
  OcclusionProbeType occlusion_probe_type = OcclusionProbeType::kNone;
  std::size_t occlusion_probe_confirmation_hits = 0;
  std::size_t occlusion_probe_confirmation_required = 0;
  std::string occlusion_probe_rejection = "NONE";
  std::optional<BBox> occlusion_probe_motion_bbox;
  std::optional<BBox> occlusion_probe_bbox;
  std::optional<bool> occlusion_probe_anchor_reliable;
  std::optional<bool> occlusion_probe_recent_reliable;
  std::optional<bool> occlusion_probe_template_gate;
  std::optional<bool> occlusion_probe_cross_gate;
  std::optional<bool> occlusion_probe_cross_iou;
  std::optional<bool> occlusion_probe_cross_center;
  std::optional<bool> occlusion_probe_cross_area;
  std::optional<bool> occlusion_probe_cross_aspect;
  std::optional<bool> occlusion_probe_anchor_score_gate;
  std::optional<bool> occlusion_probe_anchor_center_gate;
  std::optional<bool> occlusion_probe_anchor_area_gate;
  std::optional<bool> occlusion_probe_anchor_aspect_gate;
  std::optional<bool> occlusion_probe_recent_score_gate;
  std::optional<bool> occlusion_probe_recent_center_gate;
  std::optional<bool> occlusion_probe_recent_area_gate;
  std::optional<bool> occlusion_probe_recent_aspect_gate;
  bool motion_control_authorized = false;
  std::optional<SearchHint> search_hint;
  std::int64_t motion_search_age_ms = -1;
  bool motion_prediction_confident = false;
  float motion_velocity_x = 0.0F;
  float motion_velocity_y = 0.0F;
  float motion_acceleration_x = 0.0F;
  float motion_acceleration_y = 0.0F;
  float motion_scale_velocity_width = 0.0F;
  float motion_scale_velocity_height = 0.0F;
  std::optional<RecoveryCandidateKey> recovery_candidate_key;
  std::size_t recovery_confirmation_hits = 0;
  bool recovery_detector_center_fused = false;
  bool recovery_supported_center_fused = false;
  bool weak_recovery_trail_trimmed = false;
  bool recovery_passage_fitted = false;
  bool recovery_patch_fitted = false;
  bool recovery_conflict = false;
  std::vector<DetectorCandidateDiagnostic> detector_candidate_diagnostics;
  TargetClassState target_class{};
};

class LongTermController {
 public:
  explicit LongTermController(const ControllerConfig& config);

  void initialize(const BBox& initial_bbox,
                  std::uint64_t frame_id,
                  std::int64_t timestamp_ms,
                  FrameSize frame_size,
                  const TargetClassState& target_class = TargetClassState{});
  SearchPlan begin_frame(std::uint64_t frame_id,
                         std::int64_t timestamp_ms,
                         bool detector_ready,
                         const std::optional<SearchMotionHint>& camera_hint = std::nullopt);
  ControllerOutput finish_frame(
      const SearchPlan& plan,
      const std::vector<TrackerObservation>& observations,
      const std::optional<DetectorBatch>& detector_batch);
  // Revoke unfinished-frame state and any outstanding template request.
  // Committed tracking state is retained.
  void abort_frame() noexcept;
  bool resolve_template_transition(std::uint64_t transaction_id, bool applied) noexcept;
  bool publish_template_transition(ControllerOutput& output,
                                   TemplateTransitionResult result) noexcept;
  bool has_template_probation() const noexcept { return recent_probation_; }
  void discard_template_probation() noexcept;

  TrackingMode mode() const { return mode_; }
  const BBox& current_bbox() const { return current_bbox_; }
  const ControllerConfig& config() const { return config_; }

 private:
  friend class LongTermRuntime;
  void rollback_frame_application(LongTermController&& checkpoint) noexcept;

  struct EvaluatedObservation {
    TrackerObservation observation{};
    QualityLevel quality = QualityLevel::kRejected;
    float center_residual = 0.0F;
    float area_log_change = 0.0F;
    float aspect_log_change = 0.0F;
    bool score_gate = false;
    bool center_gate = false;
    bool area_gate = false;
    bool aspect_gate = false;
    bool align_initial_shape = false;
  };

  struct Confirmation {
    std::uint64_t frame_id = 0;
    BBox bbox{};
  };

  struct CoastProbeCandidate {
    std::uint64_t frame_id = 0;
    BBox bbox{};
  };

  struct QueuedDetectorCandidate {
    std::uint64_t id = 0;
    DetectorCandidate candidate{};
    float center_ratio = 0.0F;
    std::vector<BBox> probes;
    std::size_t same_class_candidates = 0;
    bool same_class_ambiguous = false;
    std::uint64_t source_frame_id = 0;
    std::int64_t source_timestamp_ms = 0;
    std::uint64_t generation = 0;
  };

  struct ActiveDetectorCandidate {
    QueuedDetectorCandidate queued{};
    std::size_t next_probe = 0;
    bool locked = false;
    std::size_t locked_probe_index = 0;
    BBox locked_bbox{};
    std::size_t confirmation_attempts = 0;
    std::vector<BBox> confirmation_boxes;
  };

  struct DetectorIngestResult {
    DetectorBatchStatus status = DetectorBatchStatus::kNone;
    std::size_t position_valid_count = 0;
    std::size_t tracker_supported_admissions = 0;
    std::size_t position_rejected_count = 0;
    std::vector<DetectorCandidateDiagnostic> diagnostics;
  };

  struct ScaleReference {
    float width = 0.0F;
    float height = 0.0F;
  };

  struct DimensionScaleState {
    std::deque<float> samples;
    float filtered = 0.0F;
    float emitted = 0.0F;
    int direction = 0;
    int confirmations = 0;
  };

  TrackingMode mode_for_timestamp(std::int64_t timestamp_ms) const;
  float search_scale_for(TrackingMode mode, std::int64_t timestamp_ms) const;
  bool can_align_initial_shape(const SearchPlan& plan,
                               const EvaluatedObservation& recent) const;
  EvaluatedObservation evaluate(const TrackerObservation& observation,
                                const SearchPlan& plan) const;
  enum class RecentDisposition { kDirect, kTentative, kSearch };
  RecentDisposition assess_recent(const SearchPlan& plan,
                                  const EvaluatedObservation& recent,
                                  const ResponseBaselineEvaluation& response,
                                  ControllerOutput& output);
  RecentDisposition assess_unknown_grace(const SearchPlan& plan,
                                         const EvaluatedObservation& recent,
                                         const std::optional<EvaluatedObservation>& safe,
                                         const ResponseBaselineEvaluation& response,
                                         ControllerOutput& output);
  void clear_unknown_grace() noexcept;
  void publish_tentative(const SearchPlan& plan,
                         const EvaluatedObservation& recent,
                         ControllerOutput& output,
                         bool corroborated_visual_crop = false,
                         bool paired_extent_verified = false,
                         bool paired_tracklet_crop = false,
                         bool paired_strong_verified = false,
                         std::optional<BBox> paired_decoded_crop = std::nullopt);
  void clear_suspicion() noexcept;
  void promote_shadow_prediction() noexcept;
  void restore_prediction_checkpoint() noexcept;
  void complete_frame(const SearchPlan& plan, ControllerOutput& output, bool retain_recent = false);
  BBox constrain_tentative_control(const BBox& observation,
                                  std::int64_t timestamp_ms) const;
  float trusted_elapsed_seconds(std::int64_t timestamp_ms) const;
  bool trusted_control_live(std::int64_t timestamp_ms) const;
  bool search_control_live(std::int64_t timestamp_ms) const;
  bool can_publish_prediction(const SearchPlan&, bool confident) const;
  BBox bound_recent_scale(const BBox& bbox, std::int64_t timestamp_ms) const;
  bool add_confirmation(std::uint64_t frame_id, const BBox& bbox);
  bool uses_unified_recovery() const noexcept;
  bool search_reacquisition_eligible(std::int64_t timestamp_ms) const noexcept;
  void invalidate_unified_recovery() noexcept;
  void cancel_probation() noexcept;
  void reset_template_probation() noexcept;
  void defer_recovery_acceptance(const SearchPlan& plan,
                                 const EvaluatedObservation& selected,
                                 ControllerOutput& output);
  void apply_recovery_acceptance() noexcept;
  SearchHint search_hint_for(const RecoveryCandidate& candidate) const;
  std::optional<EvaluatedObservation> confirm_recovery_candidate(
      const SearchPlan& plan,
      const std::optional<EvaluatedObservation>& recent,
      const std::optional<EvaluatedObservation>& safe,
      ControllerOutput& output);
  std::optional<EvaluatedObservation> verify_recovery_candidate(
      RecoveryCandidateTable& candidates,
      const SearchPlan& plan,
      const std::optional<EvaluatedObservation>& recent,
      const std::optional<EvaluatedObservation>& safe,
      ControllerOutput& output);
  std::vector<BBox> detector_probes(const BBox& region) const;
  void activate_next_detector_candidate();
  bool detector_geometry_consistent(const BBox& reference,
                                    const BBox& bbox) const;
  bool detector_confirmation_consistent(const BBox& bbox) const;
  void reset_scale_state(const BBox& bbox);
  static void reset_scale_evidence(DimensionScaleState& state);
  BBox stabilize_accepted_bbox(const BBox& observation,
                               DimensionScaleState& width_state,
                               DimensionScaleState& height_state) const;
  BBox stabilize_accepted_center(const SearchPlan& plan,
                                 const BBox& observation,
                                 const BBox& scaled_bbox,
                                 bool reacquired,
                                 ControllerOutput& output) const;
  void accept_observation(const SearchPlan& plan,
                          const EvaluatedObservation& selected,
                          AcceptedObservationPath acceptance_path,
                          ControllerOutput& output,
                          const ResponseBaselineEvaluation& response,
                          bool response_continuity_reanchor = false);
  bool motion_input_allows_correction(const SearchPlan& plan,
                                      const EvaluatedObservation& selected,
                                      const ResponseBaselineEvaluation& response,
                                      ControllerOutput& output);
  void reset_motion_input_gate() noexcept;
  DetectorIngestResult ingest_detector_batch(
      const SearchPlan& plan,
      const std::optional<DetectorBatch>& batch);
  void publish_occlusion_evidence(ControllerOutput& output);
  static void validate_output_semantics(const ControllerOutput& output);
  static void finalize_output_semantics(ControllerOutput& output);

  struct TentativeMotionSample {
    BBox observation_bbox;
    BBox motion_bbox;
    std::int64_t timestamp_ms;
  };

  struct TentativeControl {
    BBox bbox;
    std::int64_t timestamp_ms;
    BBox observation_bbox{};
    std::uint64_t frame_id = 0;
    std::vector<TentativeMotionSample> motion_trace{};
    bool crop_eligible = false;
    bool paired_extent_verified = false;
    std::size_t paired_strong_streak = 0;
    std::optional<BBox> paired_decoded_crop = std::nullopt;
    std::size_t paired_decoded_streak = 0;
    bool response_continuity_crop = false;
    std::size_t response_continuity_recovery_streak = 0;
  };

  struct UnknownGraceTrace {
    BBox bbox{};
    std::int64_t since_ms = 0;
    std::int64_t last_ms = 0;
    int frames = 0;
    int peak_clean_frames = 0;
  };

  struct VehicleExtentHistory {
    std::array<BBox, 3> previous{};
    std::size_t count = 0;
    int pending_border_strip = 0;  // -1 top, +1 bottom, 0 no evidence
    unsigned border_grace_frames = 0;
    bool last_peak_drop = false;
    bool deferred_search = false;
  };
  bool vehicle_fragment(const SearchPlan& plan, const TrackerObservation& recent,
                        const ResponseReference& reference);
  VehicleExtentHistory vehicle_extent_{};
  std::optional<MotionSnapshot> vehicle_passage(
      const SearchPlan& plan, const TrackerObservation& recent,
      const ControllerOutput& output, bool& rear_motion, bool& transverse,
      bool& entry);
  bool trusted_box_at_boundary() const;
  bool can_discard_passage_trial(const SearchPlan& plan, const EvaluatedObservation& recent,
                                 const EvaluatedObservation& staged, const ControllerOutput& output) const;
  bool can_probe_vehicle_return(const SearchPlan& plan, bool contrast = false) const;
  std::optional<RecoveryCandidateKey> vehicle_return_key(
      const SearchPlan& plan, const EvaluatedObservation& recent, const EvaluatedObservation& safe,
      const ControllerOutput& output) const;
  bool following_passage(const SearchPlan& plan, std::int64_t max_age_ms) const;
  VehicleMotionHistory vehicle_history_{};
  VehicleLateralExit vehicle_exit_{};
  VehicleBoundaryWindow vehicle_boundary_{};
  std::optional<std::int64_t> vehicle_passage_start_;
  bool vehicle_rear_motion_ = false;
  bool vehicle_transverse_ = false;
  std::optional<MotionSnapshot> vehicle_clean_trend_;
  std::int64_t vehicle_trend_ms_ = 0;

  struct PredictionCheckpoint {
    MotionEstimator motion;
    std::optional<MotionEstimator> shadow_motion;
    std::optional<TentativeControl> tentative_control;
    std::optional<std::int64_t> degraded_since_ms;
    std::optional<std::int64_t> suspected_since_ms;
    std::optional<std::int64_t> clean_since_ms;
    std::optional<std::int64_t> unknown_grace_since_ms;
    std::optional<std::int64_t> unknown_grace_reliable_since_ms;
    std::optional<BBox> unknown_grace_bbox;
    std::optional<UnknownGraceTrace> unknown_grace_trace;
    std::optional<UnknownGraceTrace> unknown_search_trace;
    bool unknown_grace_gap_pending;
    std::vector<float> motion_residual_history;
    std::vector<float> motion_recent_residuals;
    std::optional<std::int64_t> motion_freeze_since_ms;
    std::optional<std::int64_t> motion_clean_since_ms;
    std::optional<ResponseReference> motion_frozen_response_reference;
    std::optional<MotionSnapshot> motion_last_clean_trend;
    int motion_risk_streak;
    std::optional<std::int64_t> motion_response_drop_since_ms;
    TrackingMode mode;
    VehicleExtentHistory vehicle_extent;
    VehicleLateralExit vehicle_exit;
    VehicleBoundaryWindow vehicle_boundary;
  };

  // Trusted state retained across a recovery template trial. Frame IDs,
  // detector generations and template transaction IDs deliberately stay live.
  struct RecoveryRollback {
    PredictionCheckpoint prediction;
    ResponseBaseline response_baseline;
    OcclusionEvidenceTracker occlusion_evidence;
    OcclusionEvidenceDecision occlusion_decision;
    DimensionScaleState width_scale;
    DimensionScaleState height_scale;
    BBox bbox;
    BBox display_bbox;
    std::int64_t trusted_ms;
    std::int64_t prediction_ms;
    std::optional<std::int64_t> loss_start_ms;
    std::optional<std::int64_t> unaccepted_since_ms;
    std::optional<MotionSnapshot> search_reference;
    bool search_reference_held;
    std::optional<std::int64_t> search_clean_since_ms;
    bool motion_search_active;
    bool recovery_conflict_seen;
    bool hold_used;
    std::size_t hold_remaining;
    std::size_t coast_age;
    std::size_t suspicion_frames;
    std::optional<ScaleReference> frozen_scale;
    std::int64_t stage_ms;
    float stage_x;
  };
  PredictionCheckpoint capture_prediction_checkpoint() const;
  void restore_recovery_state() noexcept;
  // At most one entry; vector keeps controller move-assignment noexcept
  // while frame checkpoints deep-copy the trial state.
  std::vector<RecoveryRollback> recovery_rollback_;

  struct RecoveryAcceptance {
    explicit RecoveryAcceptance(const ControllerConfig& config)
        : motion(config), occlusion_evidence(config) {}
    bool weak_vehicle = false;
    int trim_direction = 0;
    BBox bbox{};
    BBox display_bbox{};
    MotionEstimator motion;
    OcclusionEvidenceTracker occlusion_evidence;
    OcclusionEvidenceDecision occlusion_decision;
    DimensionScaleState width_scale;
    DimensionScaleState height_scale;
  };

  ControllerConfig config_;
  MotionEstimator motion_;
  std::optional<MotionEstimator> shadow_motion_;
  std::optional<TentativeControl> tentative_control_;
  std::optional<PredictionCheckpoint> prediction_checkpoint_;
  ResponseBaseline response_baseline_;
  std::optional<std::int64_t> response_degraded_since_ms_;
  std::optional<std::int64_t> suspected_since_ms_;
  std::optional<std::int64_t> response_clean_since_ms_;
  std::optional<std::int64_t> unknown_grace_since_ms_;
  std::optional<std::int64_t> unknown_grace_reliable_since_ms_;
  std::optional<BBox> unknown_grace_bbox_;
  std::optional<UnknownGraceTrace> unknown_grace_trace_;
  std::optional<UnknownGraceTrace> unknown_search_trace_;
  bool unknown_grace_gap_pending_ = false;
  std::optional<MotionSnapshot> search_motion_reference_;
  bool search_motion_reference_held_ = false;
  std::optional<std::int64_t> search_motion_clean_since_ms_;
  std::vector<float> motion_residual_history_;
  std::vector<float> motion_recent_residuals_;
  std::optional<std::int64_t> motion_freeze_since_ms_;
  std::optional<std::int64_t> motion_clean_since_ms_;
  std::optional<ResponseReference> motion_frozen_response_reference_;
  std::optional<MotionSnapshot> motion_last_clean_trend_;
  int motion_risk_streak_ = 0;
  std::optional<std::int64_t> motion_response_drop_since_ms_;
  std::int64_t last_trusted_timestamp_ms_ = 0;
  bool legacy_anchor_observations_ = false;
  bool recent_safe_observations_ = false;
  RecoveryCandidateTable recovery_candidates_;
  struct EarlyVerification {
    RecoveryCandidateTable candidates;
    std::uint64_t frame_id;
    std::uint64_t detector_frame_id;
  };
  std::optional<EarlyVerification> early_verification_;
  std::optional<RecoveryCandidateKey> recovery_motion_audited_candidate_;
  OcclusionEvidenceTracker occlusion_evidence_;
  OcclusionEvidenceDecision occlusion_decision_{};
  FrameSize frame_size_{};
  BBox current_bbox_{};
  BBox initial_bbox_{};
  struct SquareSeed {
    std::int64_t timestamp_ms;
    bool previous_reliable = false;
    enum class ShortAxis { kUnset, kWidth, kHeight };
    ShortAxis aligned_axis = ShortAxis::kUnset;
  };
  std::optional<SquareSeed> square_seed_;
  BBox display_bbox_{};
  DimensionScaleState width_scale_state_{};
  DimensionScaleState height_scale_state_{};
  TargetClassState target_class_{};
  TrackingMode mode_ = TrackingMode::kTracking;
  TrackingMode last_output_mode_ = TrackingMode::kTracking;
  TrackingPhase last_output_phase_ = TrackingPhase::kTracking;
  std::optional<std::int64_t> loss_start_ms_;
  // Continuous completed frames without an accepted observation, including
  // tentative/SUSPECTED frames before the formal search transition.
  std::optional<std::int64_t> unaccepted_since_ms_;
  std::optional<std::int64_t> last_detector_request_ms_;
  std::optional<std::uint64_t> last_detector_request_frame_;
  std::optional<BBox> last_detector_request_motion_bbox_;
  std::deque<QueuedDetectorCandidate> detector_candidates_;
  std::optional<ActiveDetectorCandidate> active_detector_candidate_;
  std::uint64_t next_detector_candidate_id_ = 1;
  std::deque<Confirmation> confirmations_;
  std::optional<std::uint64_t> last_consumed_detector_frame_;
  std::optional<CoastProbeCandidate> coast_probe_candidate_;
  std::uint64_t last_frame_id_ = 0;
  std::int64_t last_timestamp_ms_ = 0;
  SearchPlan active_plan_{};
  int stable_frames_ = 0;
  std::int64_t last_recent_update_ms_ = 0;
  std::uint64_t last_template_transaction_id_ = 0;
  std::optional<std::uint64_t> staged_template_slot_id_;
  std::optional<TemplateTransitionRequest> pending_template_transition_;
  std::shared_ptr<RecoveryAcceptance> pending_recovery_acceptance_;
  bool recent_probation_ = false;
  bool recovery_probation_ = false;
  bool weak_vehicle_probation_ = false;
  int weak_vehicle_split_frames_ = 0;
  int trial_trim_direction_ = 0;
  int trial_consistent_frames_ = 0;
  int trial_offset_axis_ = 0;
  bool rollback_pending_ = false;
  bool resume_search_after_rollback_ = false;
  std::optional<BBox> rollback_recent_crop_;
  bool recovery_conflict_seen_ = false;
  bool conflict_detector_refresh_sent_ = false;
  int probation_reliable_frames_ = 0;
  int recovery_probation_detector_hits_ = 0;
  std::optional<std::uint64_t> last_recovery_probation_detector_source_;
  std::optional<std::int64_t> last_recovery_probation_detector_ms_;
  int consecutive_unreliable_frames_ = 0;
  std::size_t hold_remaining_frames_ = 0;
  std::size_t occlusion_coast_age_frames_ = 0;
  std::size_t occlusion_suspicion_frames_ = 0;
  bool hold_used_for_loss_ = false;
  std::optional<ScaleReference> frozen_scale_reference_;
  std::uint64_t detector_eligibility_generation_ = 0;
  // Within one initialized session only coast entry advances eligibility.
  // Keep that interval so late completions retain their invalidation reason
  // after coast expiry/recovery, without retaining an unbounded generation set.
  std::uint64_t detector_session_generation_ = 0;
  bool motion_search_active_ = false;
  bool initialized_ = false;
  bool frame_open_ = false;
};

float bbox_iou(const BBox& first, const BBox& second);

}  // namespace nanotrack
