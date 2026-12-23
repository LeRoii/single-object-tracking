#pragma once

#include "adaptive_display_box.hpp"
#include "corroborated_motion.hpp"
#include "continuous_instance_guide.hpp"
#include "detector_adapter.hpp"
#include "detector_track_identity.hpp"
#include "long_term_controller.hpp"
#include "short_term_tracker.hpp"
#include "vehicle_end.hpp"
#include "vehicle_passage.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace nanotrack {

struct TargetClassRuntimeConfig {
  int requested_class_id = -1;
  // Zero means no verified labels/manifest has been supplied. Automatic
  // initialization stays UNKNOWN and does not invoke the detector in that case.
  std::size_t class_count = 0;
  TargetClassMatchConfig match_config{};
};

enum class InitializationClassMode {
  kConfigured,
  kClickedDetector,
  kUnknown,
};

// The default preserves CLI initialization. Interactive selection can reuse
// its one full-frame detector result without submitting a second request.
struct InitializationClassSelection {
  InitializationClassMode mode = InitializationClassMode::kConfigured;
  std::optional<DetectorBlockingResult> detection;
  std::size_t selected_candidate_index = 0;
  std::string detector_error;
  // Only an explicit box drawn on the target conveys its visible extent.
  // Point clicks (including the A8 adapter's request) retain their semantics.
  bool measured_roi = false;
};

struct TargetClassInitializationResult {
  std::uint64_t initialization_index = 0;
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  BBox original_roi{};
  bool measured_roi = false;
  BBox tracker_seed_bbox{};  // Whole object for control and evaluation.
  std::optional<BBox> local_template_bbox;
  std::string tracker_seed_reason = "DISABLED";
  bool detector_aligned_seed = false;
  bool preserved_vehicle_end = false;
  int requested_class_id = -1;
  std::optional<std::uint64_t> request_id;
  std::optional<DetectorBatch> batch;
  TargetClassState target_class{};
  DetectorTiming detector_timing{};
  // Wall-clock wait for an asynchronous initialization class result.
  float detector_ms = 0.0F;
  std::string detector_error;
  BBox display_bbox{};
};

enum class TemplateSlotRevocationReason {
  kFrameAborted,
  kFrameApplicationFailed,
  kReinitialized,
};

struct TemplateSlotRevocation {
  std::uint64_t slot_id = 0;
  TemplateSlotRevocationReason reason = TemplateSlotRevocationReason::kFrameAborted;
};

const char* to_string(TemplateSlotRevocationReason reason);

struct RuntimeFrameResult {
  bool tracking_safe_retry = false;
  bool suspected_detector_crop_applied = false;
  bool suspected_crop_refreshed = false;
  bool suspected_detector_crop_confirmed = false;
  bool raw_pair_detector_presence = false;
  bool visual_raw_pair_crop_refreshed = false;
  std::optional<BBox> suspected_detector_crop_bbox;
  bool full_object_crop_applied = false;
  bool full_object_crop_confirmed = false;
  bool full_object_tracker_reanchored = false;
  int full_object_crop_hits = 0;
  std::optional<BBox> full_object_crop_proposal;
  std::optional<BBox> full_object_crop_inference;
  bool instance_guide_applied = false;
  bool instance_guide_prefetched = false;
  std::optional<BBox> instance_guide_proposal;
  std::optional<BBox> instance_guide_crop;
  const char* instance_guide_reason = "DISABLED";
  const char* instance_guide_update = "NONE";
  std::uint64_t instance_guide_source = 0;
  std::int64_t instance_guide_age_ms = -1;
  bool initialization_seed_unverified = false;
  std::optional<BBox> vehicle_width_crop;
  bool vehicle_receding_crop = false;
  bool vehicle_focused_crop = false;
  std::optional<BBox> patch_crop;
  float patch_score = 0;
  std::size_t vehicle_color_excluded = 0;
  std::size_t contrast_excluded = 0;
  std::optional<BBox> contrast_crop;
  bool contrast_focus = false;
  bool transverse_crop = false;
  bool vehicle_entry_eased = false;
  bool painted_extent_fitted = false;
  bool rapid_patch_applied = false;
  std::optional<BBox> neutral_crop;
  bool end_tracking = false;
  std::optional<BBox> end_crop;
  std::size_t identity_tracks = 0;
  std::size_t identity_consistent_tracks = 0;
  std::size_t identity_votes = 0;
  std::size_t identity_foreign_tracks = 0;
  std::size_t identity_excluded_observations = 0;
  std::size_t identity_excluded_detections = 0;
  SearchPlan plan{};
  std::vector<TrackerObservation> observations;
  TemplateHeadExecution template_heads;
  std::optional<TemplateSlotRevocation> template_slot_revocation;
  ControllerOutput output{};
  DetectorDiagnostics detector{};
  bool suspected_detector_guard_applied = false;
  std::optional<BBox> display_guard_candidate_bbox;
  bool display_guard_reanchored = false;
  bool guard_confirmation_continued = false;
  bool guard_stream_active = false;
  bool guard_batch_received = false;
  bool guard_batch_fresh = false;
  bool guard_short_gap_bridge = false;
  bool guard_reused_display = false;
  bool guard_trace_continuous = false;
  bool guard_source_observation_found = false;
  int guard_matching_candidates = 0;
  std::optional<float> guard_best_source_iou;
  std::optional<float> guard_best_current_iou;
  std::optional<float> guard_best_aligned_iou;
  std::optional<float> guard_best_confidence;
  bool detector_size_output_applied = false;
  bool detector_size_output_retained = false;
  bool detector_center_output_applied = false;
  bool search_output_smoothed = false;
  bool vehicle_coast_retained = false;
  bool vehicle_coast_blended = false;
  bool vehicle_shrink_blended = false;
  bool vehicle_control_eased = false;
  bool vehicle_tracking_eased = false;
  bool vehicle_tight_output = false;
  bool vehicle_shrink_fit = false;
  bool vehicle_resume_eased = false;
  bool vehicle_outline_fitted = false;
  std::optional<BBox> vehicle_shrink_outline;
  std::optional<BBox> vehicle_growth_outline;
  struct OutlineSample {
    BBox box;
    std::int64_t source_ms;
  };
  std::optional<OutlineSample> vehicle_refresh;
  bool vehicle_turn_fitted = false;
  bool vehicle_center_adjusted = false;
  bool recovery_state_restored = false;
  bool recovery_rollback_camera_applied = false;
  bool camera_history_clipped = false;
  bool camera_history_response_held = false;
  std::optional<BBox> camera_history_response_held_bbox;
  // Exact runtime input and actual admitted sample, for reproducible coasting
  // diagnostics. Published tracking/control boxes may differ from this sample.
  std::optional<CameraTranslation> camera_translation;
  std::optional<BBox> camera_history_sample_bbox;
  std::optional<BBox> camera_unclipped_bbox;
  bool camera_visible_extent_applied = false;
  bool camera_prediction_outside_view = false;
  bool detector_tracking_size_confirmed = false;
  bool detector_verified_scale_applied = false;
  bool visual_probe_ran = false;
  bool visual_probe_deferred_pending_detector = false;
  bool visual_probe_hit = false;
  bool visual_probe_tracklet_supported_hit = false;
  bool visual_probe_target_corrob = false;
  bool visual_probe_pair_presence = false;
  bool visual_probe_decoded_pair_presence = false;
  bool visual_probe_weak_pair_presence = false;
  bool visual_probe_decoded_pair_corrob = false;
  int visual_probe_nearby_candidates = 0;
  std::optional<float> visual_probe_nearest_distance_px;
  std::optional<float> visual_probe_nearest_confidence;
  std::optional<BBox> visual_probe_nearest_bbox;
  std::optional<float> visual_probe_nearest_iou_recent;
  std::optional<float> visual_probe_brightness_ratio;
  std::optional<BBox> visual_local_probe_crop;
  std::vector<TrackerObservation> visual_local_probe_observations;
  std::vector<TrackerObservation> visual_primary_observations;
  float visual_local_probe_ms = 0.0F;
  std::string visual_local_probe_error;
  bool visual_local_verified = false;
  bool visual_local_crop_reused = false;
  int suspected_detector_guard_hits = 0;
  std::optional<float> suspected_detector_guard_confidence;
  // Time through planning and early detector submission. Zero if tracker skipped.
  float before_tracker_ms = 0.0F;
  float tracker_ms = 0.0F;
  float runtime_ms = 0.0F;
  bool tracker_skipped = false;
  TargetClassState target_class{};
  AdaptiveDisplayDiagnostics adaptive_display{};
  // Set by the caller only for the paused initialization-frame presentation.
  std::optional<TargetClassInitializationResult> initialization;
};

// Publication only. Never used for tracker geometry, detector validation,
// motion updates or permission to control.
class VehicleScaleTransition {
 public:
  void apply(RuntimeFrameResult& result, FrameSize size, std::int64_t max_dt_ms,
             bool tight_output = false);

 private:
  struct Sample {
    std::uint64_t frame;
    std::int64_t ms;
    BBox control, tracking;
    bool growth, shrink;
    int fit_direction = 0;
    BBox display;
  };
  std::optional<Sample> previous_;
  std::int64_t growth_until_ = 0, return_until_ = 0;
};

// A8 ignores the intermediate takeover frames. Track its last eligible
// center separately from the per-frame motion path and the visible extent.
class VehicleResumeFit {
 public:
  void apply(RuntimeFrameResult& result, FrameSize size, const ControllerConfig& config);

 private:
  std::optional<BBox> turn_outline(const RuntimeFrameResult& result, FrameSize size,
                                   const ControllerConfig& config);
  std::optional<RuntimeFrameResult::OutlineSample> refresh_;
  float turn_vx_ = 0, turn_vy_ = 0;
  bool contracting_ = false;
  bool paired_ = false;
  bool previous_turn_ = false;
  std::int64_t center_until_ = 0;
  std::int64_t last_coast_ms_ = 0;
  std::optional<std::uint64_t> frame_;
  std::int64_t ms_ = 0, command_ms_ = 0, resume_until_ = 0, shrink_until_ = 0;
  std::int64_t growth_until_ = 0;
  bool takeover_ = false;
  std::optional<BBox> command_, display_, tracking_, published_;
};

class LongTermRuntime {
 public:
  LongTermRuntime(const ControllerConfig& config,
                  ShortTermTracker& tracker,
                  DetectorAdapter& detector,
                  const TargetClassRuntimeConfig& target_class_config = {});

  TargetClassInitializationResult initialize(const ImageView& image,
                                             const BBox& initial_bbox,
                                             std::uint64_t frame_id,
                                             std::int64_t timestamp_ms,
                                             InitializationClassSelection selection = {},
                                             const std::optional<CameraTranslation>& initial_camera = std::nullopt);
  RuntimeFrameResult process_frame(const ImageView& image,
                                   std::uint64_t frame_id,
                                   std::int64_t timestamp_ms,
                                   bool lower_band_crossing = false,
                                   const std::optional<CameraTranslation>& camera = std::nullopt
#ifdef NANOTRACK_HOST_DISPLAY_CADENCE
                                   , std::optional<float> display_sample_ms = std::nullopt
#endif
                                   );

  // After returning a revocation-bearing frame, processing and reinitialization
  // wait until the writer acknowledges that exact slot.
  bool acknowledge_template_slot_revocation(std::uint64_t slot_id) noexcept;

  const LongTermController& controller() const { return controller_; }
  const TargetClassInitializationResult& last_initialization() const {
    return last_initialization_;
  }

 private:
  TemplateTransitionResult apply_template_transition(
      const ImageView& image, const TemplateTransitionRequest& request);
  void abandon_staged_recent(
      std::optional<TemplateSlotRevocationReason> reason = std::nullopt) noexcept;
  static void validate_image(const ImageView& image);
  std::optional<BBox> fresh_shrink_crop(const DetectorBatch& batch, const BBox& predicted,
                                        std::uint64_t frame, std::int64_t now, FrameSize size) const;

  ShortTermTracker& tracker_;
  DetectorAdapter& detector_;
  LongTermController controller_;
  AdaptiveDisplayBox adaptive_display_;
  TargetClassRuntimeConfig target_class_config_;
  TargetClassInitializationResult last_initialization_{};
  bool detector_configured_ = false;
  bool initialized_ = false;
  bool initialization_seed_pending_ = false;
  // Only actual accepted post-initialization motion evidence can seed coasting.
  bool vehicle_motion_verified_ = false;
  std::optional<std::uint64_t> vehicle_previous_frame_;
  std::int64_t vehicle_previous_ms_ = 0;
  void publish_vehicle_prediction(RuntimeFrameResult& result, FrameSize size);
  struct VehicleCoastBlend {
    std::optional<std::uint64_t> frame;
    std::int64_t ms = 0;
    std::optional<BBox> candidate;
    float dx = 0, dy = 0;
    float width = 0, height = 0;
  } vehicle_coast_blend_, vehicle_shrink_blend_;
  VehicleScaleTransition vehicle_transition_;
  VehicleResumeFit vehicle_resume_fit_;
  bool vehicle_waiting_for_observation_ = false;
  bool blend_vehicle_coast(RuntimeFrameResult& result, std::optional<BBox> candidate,
                           FrameSize size, VehicleCoastBlend& state);
  bool frame_open_ = false;
  std::optional<std::uint64_t> staged_template_slot_id_;
  std::optional<TemplateSlotRevocation> pending_template_slot_revocation_;
  bool revocation_waiting_for_ack_ = false;
  float visual_suspect_bright_ratio_ = 0.0F;
  bool lower_band_visibility_veto_ = false;
  float visual_suspect_min_confidence_ = 0.40F;
  float visual_suspect_max_center_px_ = 30.0F;
  int visual_suspect_consecutive_frames_ = 2;
  std::deque<float> trusted_brightness_;
  std::optional<std::uint64_t> last_visual_hit_frame_;
  int visual_hit_streak_ = 0;
  bool visual_streak_ambiguous_ = false;
  struct VisualSearchHint {
    BBox bbox{};
    std::uint64_t source_frame_id = 0;
    std::int64_t source_timestamp_ms = 0;
  };
  std::optional<VisualSearchHint> pending_visual_hint_;
  bool visual_request_pending_ = false;
  struct GuardObservation {
    std::uint64_t frame_id = 0;
    BBox recent_bbox{};
    std::optional<VisualSearchHint> edge_support = std::nullopt;
    std::int64_t timestamp_ms = 0;
  };
  std::deque<GuardObservation> guard_observations_;
  DetectorTrackIdentity detector_identity_;
  ContinuousInstanceGuide instance_guide_;
  bool instance_guide_seed_pending_ = false;
  std::optional<std::int64_t> last_guard_request_ms_;
  std::optional<std::uint64_t> last_guard_batch_frame_id_;
  std::optional<std::int64_t> last_guard_source_ms_;
  struct GuardConfirmation {
    std::uint64_t frame_id;
    std::int64_t timestamp_ms;
  };
  std::optional<GuardConfirmation> pending_guard_confirmation_;
  std::optional<BBox> last_guard_candidate_bbox_;
  std::optional<BBox> published_tracking_bbox_;
  std::optional<BBox> last_published_output_bbox_;
  bool search_output_smoothing_active_ = false;
  float published_center_offset_x_ = 0.0F;
  float published_center_offset_y_ = 0.0F;
  std::optional<BBox> last_supported_published_bbox_;
  std::optional<std::int64_t> last_published_support_ms_;
  std::optional<BBox> pending_tracking_size_candidate_;
  int tracking_size_candidate_hits_ = 0;
  std::optional<BBox> confirmed_tracking_size_candidate_;
  std::optional<std::int64_t> confirmed_tracking_size_source_ms_;
  std::optional<std::int64_t> last_detector_scale_source_ms_;
  std::optional<std::int64_t> last_detector_scale_applied_ms_;
  std::optional<std::uint64_t> last_tracking_size_batch_frame_id_;
  struct FullObjectCropSupport {
    BBox detector_bbox{};
    BBox tracker_bbox{};
    std::int64_t timestamp_ms = 0;
  };
  std::optional<BBox> pending_full_object_crop_;
  std::optional<std::int64_t> pending_full_object_crop_ms_;
  int full_object_crop_hits_ = 0;
  std::optional<FullObjectCropSupport> confirmed_full_object_crop_;
  std::optional<std::uint64_t> last_full_object_crop_batch_frame_id_;
  std::optional<BBox> pending_suspected_detector_crop_;
  std::optional<std::uint64_t> pending_suspected_detector_source_;
  std::optional<std::int64_t> pending_suspected_detector_ms_;
  std::optional<BBox> confirmed_suspected_detector_crop_;
  std::optional<std::int64_t> confirmed_suspected_detector_ms_;
  std::optional<float> last_guard_confidence_;
  struct DetectorMotionSupport {
    std::int64_t timestamp_ms = 0;
    BBox tracking_bbox{};
  };
  std::optional<DetectorMotionSupport> last_display_motion_support_;
  CorroboratedMotionHistory corroborated_motion_history_;
  CameraSearchMotion camera_search_motion_;
  std::optional<CameraSearchMotion> recovery_camera_rollback_;
  int guard_hits_ = 0;
  bool guard_stream_active_ = false;
  std::optional<std::int64_t> appearance_hold_ms_;
  // Independent of the tracker's templates. Only committed, clean frames
  // can enter this small history. No image storage survives a callback.
  struct AppearanceReference {
    std::array<float, 16> luma{};
    std::array<float, 3> color{};
    float contrast = 0;
  };
  static std::optional<AppearanceReference> sample_appearance(
      const ImageView& image, const BBox& box) noexcept;
  bool contradicts_history(const AppearanceReference& candidate, bool prolonged) const noexcept;
  std::array<AppearanceReference, 4> unknown_history_{};
  std::size_t unknown_history_count_ = 0;
  std::size_t unknown_history_next_ = 0;
  std::int64_t unknown_history_ms_ = 0;
  VehiclePatch vehicle_patch_;
  PaintedExtent painted_extent_;
  VehicleEntry vehicle_entry_;
  std::optional<NeutralMotionGuide> neutral_guide_;
  VehicleEntryBlend vehicle_entry_blend_;
  VehicleWidthSupport vehicle_width_;
  VehicleColorHistory vehicle_colors_;
  VehicleContrast vehicle_contrast_;
  VehicleEnd vehicle_end_;
  std::optional<VehicleEnd> recovery_end_rollback_;
  bool guard_protection_active_ = false;
  int guarded_visual_misses_ = 0;
  TrackingPhase previous_output_phase_ = TrackingPhase::kInvalid;
};

}  // namespace nanotrack
