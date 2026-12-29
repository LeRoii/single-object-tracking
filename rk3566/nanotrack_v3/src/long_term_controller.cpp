#include "long_term_controller.hpp"
#include "detector_crop.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace nanotrack {
namespace {

constexpr std::int64_t kSeedWindowMs = 500;
constexpr float kPositionGateEpsilon = 1e-6F;
constexpr float kDominantNearestCandidateRatio = 2.0F / 3.0F;

bool finite_bbox(const BBox& bbox) {
  return std::isfinite(bbox.x) && std::isfinite(bbox.y) &&
         std::isfinite(bbox.width) && std::isfinite(bbox.height);
}

bool touches_image_boundary(const BBox& box, FrameSize size) {
  return box.x <= 1.0F || box.y <= 1.0F ||
      box.x + box.width >= size.width - 1.0F ||
      box.y + box.height >= size.height - 1.0F;
}

// A clipped target can shrink faster than its smoothed size. Require
// continuity and retain an absolute floor even through a long exit.
bool consistent_edge_clip(const TrackerObservation::EdgeClip& evidence,
                          const BBox& decoded, const BBox& trusted, FrameSize size,
                          float accepted_growth, float shrink_step, bool stable_response) {
  const auto& prior = evidence.prior_visible;
  const auto& raw = evidence.uncut;
  if (bbox_iou(decoded, prior) < 0.60F) return false;
  const auto clipped = clip_bbox(raw, size.width, size.height);
  if (clipped.x != decoded.x || clipped.y != decoded.y ||
      clipped.width != decoded.width || clipped.height != decoded.height) return false;
  const bool horizontal = (raw.x < 0 && prior.x == 0) ||
      (raw.x + raw.width > size.width && prior.x + prior.width == size.width);
  const bool vertical = (raw.y < 0 && prior.y == 0) ||
      (raw.y + raw.height > size.height && prior.y + prior.height == size.height);
  const auto limited = constrain_tracker_observation_dimensions(prior, trusted, size);
  BBox reference = trusted;
  if (horizontal) reference.width = std::min(reference.width, limited.width);
  if (vertical) reference.height = std::min(reference.height, limited.height);
  const auto bounded = constrain_tracker_observation_dimensions(decoded, reference, size);
  if (decoded.width >= bounded.width && decoded.height >= bounded.height) return true;

  // For two actual truncations on just one side, the intact dimension
  // measures scale. Average both frames to reduce single-frame jitter.
  // At least half of the inferred full extent must remain in the image.
  if (!evidence.prior_truncated || vertical == horizontal) return false;
  const auto adjacent = constrain_tracker_observation_dimensions(decoded, prior, size);
  if (decoded.width < adjacent.width || decoded.height < adjacent.height) return false;
  // A receding sliver can appear wider as the response absorbs background.
  // Only while the clipped axis is still contracting, bound inferred growth
  // by the rate that tracking would allow. A stall loses this evidence.
  const bool receding = vertical ? decoded.height <= shrink_step * prior.height
                                 : decoded.width <= shrink_step * prior.width;
  const auto intact = [&](float now, float last, float reference) {
    const float average = 0.5F * (now + last);
    if (!receding || now <= last || last <= reference) return average;
    return std::min(average, reference * (1.0F + accepted_growth));
  };
  // The inferred extent can be stale after a scale change. With a
  // healthy response, allow jitter on the clipped axis while the intact
  // axis shrinks. Retain half the measured extent and at least one
  // third of the inferred extent so a contracting crop cannot ratchet
  // all the way down to a sliver.
  const bool continuous = stable_response && bbox_iou(decoded, prior) >= 0.75F;
  if (vertical) {
    if (decoded.width < bounded.width || decoded.x <= 0 || prior.x <= 0 ||
        decoded.x + decoded.width >= size.width || prior.x + prior.width >= size.width)
      return false;
    const float width = intact(decoded.width, prior.width, trusted.width);
    if (decoded.height * trusted.width >= 0.5F * width * trusted.height) return true;
    return continuous && decoded.width < prior.width &&
           decoded.height * 2 >= raw.height &&
           3 * decoded.height * trusted.width >= width * trusted.height;
  }
  if (decoded.height < bounded.height || decoded.y <= 0 || prior.y <= 0 ||
      decoded.y + decoded.height >= size.height || prior.y + prior.height >= size.height)
    return false;
  const float height = intact(decoded.height, prior.height, trusted.height);
  if (decoded.width * trusted.height >= 0.5F * height * trusted.width) return true;
  return continuous && decoded.height < prior.height &&
         decoded.width * 2 >= raw.width &&
         3 * decoded.width * trusted.height >= height * trusted.width;
}

bool contains_center(const BBox& region, const BBox& bbox) {
  const float x = bbox.x + 0.5F * bbox.width;
  const float y = bbox.y + 0.5F * bbox.height;
  return x >= region.x && y >= region.y &&
         x <= region.x + region.width && y <= region.y + region.height;
}

bool valid_candidate(const DetectorCandidate& candidate, FrameSize frame_size) {
  const BBox& bbox = candidate.bbox;
  return finite_bbox(bbox) && bbox.x >= 0.0F && bbox.y >= 0.0F &&
         bbox.width > 0.0F && bbox.height > 0.0F &&
         bbox.x + bbox.width <= frame_size.width &&
         bbox.y + bbox.height <= frame_size.height &&
         std::isfinite(candidate.confidence) && candidate.confidence >= 0.0F &&
         candidate.confidence <= 1.0F;
}

float normalized_center_distance(const BBox& first, const BBox& second) {
  const float first_x = first.x + 0.5F * first.width;
  const float first_y = first.y + 0.5F * first.height;
  const float second_x = second.x + 0.5F * second.width;
  const float second_y = second.y + 0.5F * second.height;
  const float scale = std::sqrt(std::max(1.0F, second.width * second.height));
  return std::hypot(first_x - second_x, first_y - second_y) / scale;
}

float frame_normalized_center_distance(const BBox& first,
                                       const BBox& second,
                                       FrameSize frame_size) {
  const float first_x = first.x + 0.5F * first.width;
  const float first_y = first.y + 0.5F * first.height;
  const float second_x = second.x + 0.5F * second.width;
  const float second_y = second.y + 0.5F * second.height;
  const float frame_diagonal = std::hypot(
      static_cast<float>(frame_size.width),
      static_cast<float>(frame_size.height));
  return std::hypot(first_x - second_x, first_y - second_y) /
         frame_diagonal;
}

float area_log_delta(const BBox& first, const BBox& second) {
  const float ratio = (first.width * first.height) /
                      std::max(1e-6F, second.width * second.height);
  return std::fabs(std::log(ratio));
}

float aspect_log_delta(const BBox& first, const BBox& second) {
  const float first_aspect = first.width / std::max(1e-6F, first.height);
  const float second_aspect = second.width / std::max(1e-6F, second.height);
  return std::fabs(std::log(first_aspect / second_aspect));
}

int quality_rank(QualityLevel value) {
  switch (value) {
    case QualityLevel::kReliable: return 2;
    case QualityLevel::kWeak: return 1;
    case QualityLevel::kRejected: return 0;
  }
  return 0;
}

BBox centered_box(float center_x, float center_y, const BBox& reference,
                  FrameSize frame_size) {
  const float max_x = static_cast<float>(frame_size.width) - reference.width;
  const float max_y = static_cast<float>(frame_size.height) - reference.height;
  return BBox{std::clamp(center_x - 0.5F * reference.width, 0.0F, max_x),
              std::clamp(center_y - 0.5F * reference.height, 0.0F, max_y),
              reference.width, reference.height};
}

}  // namespace

float bbox_iou(const BBox& first, const BBox& second) {
  if (!finite_bbox(first) || !finite_bbox(second) || first.width <= 0.0F ||
      first.height <= 0.0F || second.width <= 0.0F || second.height <= 0.0F) {
    return 0.0F;
  }
  const float left = std::max(first.x, second.x);
  const float top = std::max(first.y, second.y);
  const float right = std::min(first.x + first.width, second.x + second.width);
  const float bottom = std::min(first.y + first.height, second.y + second.height);
  const float intersection =
      std::max(0.0F, right - left) * std::max(0.0F, bottom - top);
  const float union_area = first.width * first.height +
                           second.width * second.height - intersection;
  return union_area > 0.0F ? intersection / union_area : 0.0F;
}

LongTermController::LongTermController(const ControllerConfig& config)
    : config_(config), motion_(config), response_baseline_(config),
      recovery_candidates_(config), occlusion_evidence_(config) {}

void LongTermController::initialize(const BBox& initial_bbox,
                                    std::uint64_t frame_id,
                                    std::int64_t timestamp_ms,
                                    FrameSize frame_size,
                                    const TargetClassState& target_class) {
  if (frame_size.width <= 0 || frame_size.height <= 0) {
    throw std::invalid_argument("controller frame size must be positive");
  }
  validate_bbox(initial_bbox, frame_size.width, frame_size.height);
  if (initialized_) ++detector_eligibility_generation_;
  detector_session_generation_ = detector_eligibility_generation_;
  frame_size_ = frame_size;
  target_class_ = target_class;
  current_bbox_ = initial_bbox;
  initial_bbox_ = initial_bbox;
  square_seed_.reset();
  if (config_.guarded_visual_tracking_enabled && config_.unknown_response_grace_ms > 0 &&
      target_class.status == TargetClassStatus::kUnknown &&
      initial_bbox.width == initial_bbox.height &&
      !touches_image_boundary(initial_bbox, frame_size_)) {
    square_seed_ = SquareSeed{timestamp_ms};
  }
  display_bbox_ = initial_bbox;
  reset_scale_state(initial_bbox);
  motion_.initialize(initial_bbox, timestamp_ms, frame_size.width, frame_size.height);
  reset_motion_input_gate();
  motion_last_clean_trend_ = motion_.snapshot(timestamp_ms);
  mode_ = TrackingMode::kTracking;
  last_output_mode_ = mode_;
  last_output_phase_ = TrackingPhase::kTracking;
  prediction_checkpoint_.reset();
  shadow_motion_.reset();
  tentative_control_.reset();
  vehicle_extent_ = {};
  vehicle_history_.clear();
  vehicle_exit_ = {};
  vehicle_boundary_ = {};
  vehicle_passage_start_.reset();
  vehicle_clean_trend_.reset();
  vehicle_rear_motion_ = false;
  vehicle_transverse_ = false;
  response_baseline_.reset_after_recovery();
  clear_suspicion();
  clear_unknown_grace();
  search_motion_reference_ = motion_.snapshot(timestamp_ms);
  search_motion_reference_held_ = false;
  search_motion_clean_since_ms_.reset();
  last_trusted_timestamp_ms_ = timestamp_ms;
  legacy_anchor_observations_ = false;
  recent_safe_observations_ = false;
  loss_start_ms_.reset();
  unaccepted_since_ms_.reset();
  recovery_conflict_seen_ = false;
  conflict_detector_refresh_sent_ = false;
  last_detector_request_ms_.reset();
  last_detector_request_frame_.reset();
  last_detector_request_motion_bbox_.reset();
  detector_candidates_.clear();
  active_detector_candidate_.reset();
  next_detector_candidate_id_ = 1;
  confirmations_.clear();
  recovery_candidates_.clear();
  early_verification_.reset();
  recovery_motion_audited_candidate_.reset();
  last_consumed_detector_frame_.reset();
  coast_probe_candidate_.reset();
  last_frame_id_ = frame_id;
  last_timestamp_ms_ = timestamp_ms;
  stable_frames_ = 0;
  last_recent_update_ms_ = timestamp_ms;
  pending_template_transition_.reset();
  pending_recovery_acceptance_.reset();
  recovery_rollback_.clear();
  staged_template_slot_id_.reset();
  recent_probation_ = false;
  recovery_probation_ = false;
  weak_vehicle_probation_ = false;
  weak_vehicle_split_frames_ = 0;
  trial_trim_direction_ = trial_consistent_frames_ = trial_offset_axis_ = 0;
  rollback_pending_ = false;
  resume_search_after_rollback_ = false;
  rollback_recent_crop_.reset();
  probation_reliable_frames_ = 0;
  recovery_probation_detector_hits_ = 0;
  last_recovery_probation_detector_source_.reset();
  last_recovery_probation_detector_ms_.reset();
  occlusion_evidence_.reset();
  occlusion_decision_ = {};
  occlusion_suspicion_frames_ = 0;
  occlusion_coast_age_frames_ = 0;
  consecutive_unreliable_frames_ = 0;
  hold_remaining_frames_ = 0;
  hold_used_for_loss_ = false;
  frozen_scale_reference_.reset();
  motion_search_active_ = false;
  initialized_ = true;
  frame_open_ = false;
}

TrackingMode LongTermController::mode_for_timestamp(
    std::int64_t timestamp_ms) const {
  if (!loss_start_ms_) {
    return suspected_since_ms_ ? TrackingMode::kSuspected : TrackingMode::kTracking;
  }
  const std::int64_t elapsed = timestamp_ms - *loss_start_ms_;
  if (elapsed < config_.uncertain_ms) return TrackingMode::kUncertain;
  if (elapsed < config_.local_recovery_ms) return TrackingMode::kLocalRecovery;
  if (elapsed < config_.assisted_recovery_ms) {
    return TrackingMode::kAssistedRecovery;
  }
  if (config_.motion_search_enabled) {
    return TrackingMode::kAssistedRecovery;
  }
  return TrackingMode::kLost;
}

float LongTermController::search_scale_for(TrackingMode mode,
                                           std::int64_t timestamp_ms) const {
  switch (mode) {
    case TrackingMode::kTracking:
    case TrackingMode::kSuspected: return config_.search_tracking;
    case TrackingMode::kUncertain: return config_.search_uncertain;
    case TrackingMode::kLocalRecovery: {
      const std::int64_t elapsed = timestamp_ms - *loss_start_ms_;
      const std::int64_t midpoint =
          (config_.uncertain_ms + config_.local_recovery_ms) / 2;
      return elapsed < midpoint ? config_.search_local_initial
                                : config_.search_local_late;
    }
    case TrackingMode::kAssistedRecovery: return config_.search_assisted;
    case TrackingMode::kLost: return config_.search_lost;
    case TrackingMode::kOcclusionHold: return config_.search_local_initial;
  }
  return config_.search_lost;
}

SearchPlan LongTermController::begin_frame(std::uint64_t frame_id,
                                           std::int64_t timestamp_ms,
                                           bool detector_ready,
                                           const std::optional<SearchMotionHint>& camera_hint) {
  if (!initialized_) throw std::logic_error("controller is not initialized");
  if (frame_open_) throw std::logic_error("previous controller frame is unfinished");
  if (pending_template_transition_) {
    resolve_template_transition(pending_template_transition_->transaction_id, false);
  }
  if (frame_id <= last_frame_id_ || timestamp_ms <= last_timestamp_ms_) {
    if (uses_unified_recovery()) {
      invalidate_unified_recovery();
      cancel_probation();
    }
    throw std::invalid_argument(frame_id <= last_frame_id_
        ? "frame id must be strictly increasing"
        : "frame timestamp must be strictly increasing");
  }
  // Missing frames cannot supply the extra pre-search waiting credit. The
  // existing SEARCH timer still follows its own elapsed-time contract.
  if (frame_id - last_frame_id_ > 1 ||
      timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms) {
    unaccepted_since_ms_.reset();
  }
  // Only the adjacent search frame can consume this untrusted crop.
  const auto rollback_crop = std::exchange(rollback_recent_crop_, std::nullopt);
  if (unknown_grace_since_ms_ &&
      timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms) {
    unknown_grace_gap_pending_ = true;
  }
  if (uses_unified_recovery()) {
    if (frame_id - last_frame_id_ > 2 ||
        static_cast<std::uint64_t>(timestamp_ms) -
                static_cast<std::uint64_t>(last_timestamp_ms_) >
            static_cast<std::uint64_t>(config_.motion_max_dt_ms)) {
      invalidate_unified_recovery();
      cancel_probation();
    }
    if (resume_search_after_rollback_) {
      if (!loss_start_ms_) {
        loss_start_ms_ = last_timestamp_ms_;
        last_detector_request_ms_.reset();
        if (config_.motion_search_enabled) {
          motion_.begin_search(last_timestamp_ms_);
          motion_search_active_ = true;
        }
      }
      if (!rollback_pending_) resume_search_after_rollback_ = false;
    }
    recovery_candidates_.expire(frame_id, timestamp_ms,
                                detector_eligibility_generation_);
  }

  const TrackingMode timestamp_mode = mode_for_timestamp(timestamp_ms);
  const bool use_camera_hint = camera_hint && config_.motion_search_enabled &&
      hold_remaining_frames_ == 0 &&
      (timestamp_mode != TrackingMode::kTracking || motion_search_active_) &&
      camera_hint->timestamp_ms == timestamp_ms &&
      camera_hint->source_timestamp_ms <= timestamp_ms &&
      // A current camera registration cannot make an old target velocity
      // reliable again after a long recovery probation or search.
      timestamp_ms - camera_hint->source_timestamp_ms <=
          config_.motion_search_confidence_ms &&
      std::isfinite(camera_hint->velocity_x) && std::isfinite(camera_hint->velocity_y);
  BBox motion_predicted;
  MotionEstimator& predictor = shadow_motion_ ? *shadow_motion_ : motion_;
  try {
    prediction_checkpoint_.emplace(capture_prediction_checkpoint());
    // MotionEstimator clips finite predictions while retaining the frozen size.
    // Internal prediction failures abort this frame; no output may authorize it.
    motion_predicted = predictor.predict(timestamp_ms);
    if (use_camera_hint) motion_predicted = camera_hint->bbox;
    validate_bbox(motion_predicted, frame_size_.width, frame_size_.height);
  } catch (...) {
    restore_prediction_checkpoint();
    hold_remaining_frames_ = 0;
    occlusion_coast_age_frames_ = 0;
    coast_probe_candidate_.reset();
    active_detector_candidate_.reset();
    if (uses_unified_recovery()) {
      invalidate_unified_recovery();
      cancel_probation();
    }
    motion_search_active_ = false;
    motion_.end_search();
    shadow_motion_.reset();
    tentative_control_.reset();
    clear_suspicion();
    reset_motion_input_gate();
    mode_ = mode_for_timestamp(timestamp_ms);
    throw;
  }
  if (hold_remaining_frames_ > 0) {
    mode_ = TrackingMode::kOcclusionHold;
    SearchPlan plan;
    plan.frame_id = frame_id;
    plan.timestamp_ms = timestamp_ms;
    plan.mode = mode_;
    plan.tracking_phase = TrackingPhase::kSearching;
    plan.observation_valid = false;
    plan.control_source = ControlSource::kMotionSearch;
    plan.motion_predicted_bbox = motion_predicted;
    plan.predicted_bbox = motion_predicted;
    plan.search_scale = search_scale_for(timestamp_mode, timestamp_ms);
    plan.hypothesis_source = HypothesisSource::kMotion;
    plan.detector_target_mode = config_.detector_target_mode;
    plan.hold_remaining_frames = hold_remaining_frames_;
    plan.occlusion_coast_age_frames = occlusion_coast_age_frames_ + 1;
    // Confirmation belongs to the immediately next processed frame. Decoded
    // frame IDs and timestamps need not be consecutive.
    if (coast_probe_candidate_ && coast_probe_candidate_->frame_id != last_frame_id_)
      coast_probe_candidate_.reset();
    if (coast_probe_candidate_) {
      plan.occlusion_probe_type = OcclusionProbeType::kConfirm;
    } else if (plan.occlusion_coast_age_frames %
                   static_cast<std::size_t>(config_.occlusion_probe_interval_frames) == 0) {
      plan.occlusion_probe_type = OcclusionProbeType::kSearch;
    }
    plan.run_tracker = plan.occlusion_probe_type != OcclusionProbeType::kNone;
    plan.motion_control_authorized = true;
    const MotionSnapshot snapshot = motion_.snapshot(timestamp_ms);
    plan.motion_search_age_ms = loss_start_ms_
        ? timestamp_ms - *loss_start_ms_ : 0;
    plan.motion_velocity_age_ms = snapshot.velocity_evidence_timestamp_ms
        ? timestamp_ms - *snapshot.velocity_evidence_timestamp_ms : -1;
    plan.motion_prediction_confident = true;
    plan.motion_velocity_x = snapshot.velocity_x;
    plan.motion_velocity_y = snapshot.velocity_y;
    plan.motion_acceleration_x = snapshot.acceleration_x;
    plan.motion_acceleration_y = snapshot.acceleration_y;
    plan.motion_scale_velocity_width = snapshot.scale_velocity_width;
    plan.motion_scale_velocity_height = snapshot.scale_velocity_height;
    active_plan_ = plan;
    frame_open_ = true;
    return plan;
  }

  coast_probe_candidate_.reset();
  mode_ = timestamp_mode;
  BBox predicted = motion_predicted;
  if (unknown_grace_since_ms_ && unknown_grace_bbox_ &&
      !unknown_grace_gap_pending_ && mode_ == TrackingMode::kSuspected) {
    const auto& temporary = *unknown_grace_bbox_;
    predicted = centered_box(temporary.x + 0.5F * temporary.width,
                             temporary.y + 0.5F * temporary.height,
                             current_bbox_, frame_size_);
  }
  // Keep NanoTrack's next crop tied to the last accepted visual box while the
  // independent motion state coasts. This does not correct motion derivatives.
  if (motion_freeze_since_ms_ && mode_ == TrackingMode::kTracking &&
      !motion_search_active_) {
    predicted = current_bbox_;
  }
  HypothesisSource source = HypothesisSource::kMotion;
  const bool recovery_uses_detector = config_.motion_search_enabled
      ? motion_search_active_
      : mode_ == TrackingMode::kAssistedRecovery || mode_ == TrackingMode::kLost;
  const bool unified = uses_unified_recovery();
  const bool legacy_detector = recovery_uses_detector && !unified;
  if (legacy_detector && !active_detector_candidate_) {
    activate_next_detector_candidate();
  }
  if (legacy_detector && active_detector_candidate_) {
    ActiveDetectorCandidate& active = *active_detector_candidate_;
    if (!active.locked && active.next_probe >= active.queued.probes.size()) {
      active_detector_candidate_.reset();
      activate_next_detector_candidate();
    }
  }
  if (legacy_detector && active_detector_candidate_) {
    ActiveDetectorCandidate& active = *active_detector_candidate_;
    predicted = active.locked ? active.locked_bbox
                              : active.queued.probes[active.next_probe++];
    source = HypothesisSource::kDetector;
  }
  SearchPlan plan;
  if (!motion_search_active_ && !recent_probation_ &&
      (mode_ == TrackingMode::kTracking || mode_ == TrackingMode::kSuspected) &&
      target_class_.status != TargetClassStatus::kUnknown &&
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      tentative_control_ && tentative_control_->crop_eligible &&
      tentative_control_->frame_id + 1 == frame_id &&
      timestamp_ms - tentative_control_->timestamp_ms <= config_.motion_max_dt_ms) {
    const auto& visual = tentative_control_->observation_bbox;
    BBox extent = current_bbox_;
    BBox crop_center = visual;
    if (tentative_control_->response_continuity_crop) extent = visual;
    if (config_.suspected_tracklet_hold_enabled &&
        tentative_control_->paired_extent_verified) {
      // Two independent heads agreed on this provisional size. Let the next
      // crop see the whole object even if trusted scale has lagged behind,
      // while capping feedback from a growing decoded box.
      extent.width = std::min(std::max(extent.width, visual.width),
                              2.0F * extent.width);
      extent.height = std::min(std::max(extent.height, visual.height),
                               2.0F * extent.height);
    }
    if (config_.suspected_tracklet_hold_enabled &&
        tentative_control_->paired_decoded_streak >= 2 &&
        tentative_control_->paired_decoded_crop &&
        tentative_control_->paired_decoded_crop->width < 0.85F * current_bbox_.width &&
        tentative_control_->paired_decoded_crop->height < 0.85F * current_bbox_.height) {
      // A stable pair can keep finding a much smaller visible object while
      // the last accepted size remains frozen. Use that pair only to place
      // the next inference crop; prediction and acceptance still use the
      // independent trusted geometry.
      crop_center = *tentative_control_->paired_decoded_crop;
      extent = crop_center;
    }
    plan.tentative_visual_crop = centered_box(
        crop_center.x + 0.5F * crop_center.width,
        crop_center.y + 0.5F * crop_center.height,
        extent, frame_size_);
    plan.response_continuity_crop =
        tentative_control_->response_continuity_crop;
  }
  const bool can_plan_probe = unified && loss_start_ms_ &&
      (config_.detector_target_mode != DetectorTargetMode::kSubtarget ||
       search_reacquisition_eligible(timestamp_ms));
  const RecoveryCandidate* probe = can_plan_probe ? recovery_candidates_.select_probe() : nullptr;
  bool detector_anchored_probe = false;
  const bool guarded_unknown = target_class_.status == TargetClassStatus::kUnknown &&
      config_.guarded_visual_tracking_enabled && config_.unknown_response_grace_ms > 0 &&
      config_.motion_search_enabled;
  const bool paired_tracker_probe = [&] {
    if (!probe || probe->subtarget_carrier || probe->has_detector_supported_hit() ||
        probe->key.source == RecoveryCandidateSource::kDetector ||
        (target_class_.status == TargetClassStatus::kUnknown && !guarded_unknown) ||
        config_.detector_target_mode != DetectorTargetMode::kFullObject ||
        recovery_candidates_.size() != 1 || recovery_candidates_.detector_count() != 0 ||
        recovery_candidates_.conflicted() || probe->hits() == 0) return false;
    const auto& recent = probe->from(RecoveryCandidateSource::kRecent);
    const auto& safe = probe->from(RecoveryCandidateSource::kSafe);
    if (!recent || !safe || !recent->tracker_verified || !safe->tracker_verified ||
        recent->frame_id + 1 != frame_id || safe->frame_id != recent->frame_id ||
        safe->timestamp_ms != recent->timestamp_ms || timestamp_ms <= recent->timestamp_ms ||
        timestamp_ms - recent->timestamp_ms > config_.motion_max_dt_ms ||
        touches_image_boundary(recent->bbox, frame_size_) ||
        touches_image_boundary(safe->bbox, frame_size_) ||
        !recovery_candidates_.geometry_consistent(recent->bbox, safe->bbox)) return false;
    const auto near_motion = [&](const BBox& box) {
      return std::hypot(box.x + .5F * box.width - motion_predicted.x - .5F * motion_predicted.width,
                        box.y + .5F * box.height - motion_predicted.y - .5F * motion_predicted.height)
          <= .5F * std::hypot(motion_predicted.width, motion_predicted.height);
    };
    return near_motion(recent->bbox) && near_motion(safe->bbox);
  }();
  if (probe) {
    const auto& detector = probe->from(RecoveryCandidateSource::kDetector);
    const auto& tracker = probe->from(RecoveryCandidateSource::kRecent);
    bool anchor_detector = false;
    if (detector && tracker &&
        config_.detector_target_mode == DetectorTargetMode::kFullObject) {
      const auto center_distance = [](const BBox& first, const BBox& second) {
        return std::hypot(first.x + 0.5F * first.width -
                              second.x - 0.5F * second.width,
                          first.y + 0.5F * first.height -
                              second.y - 0.5F * second.height);
      };
      const float tracker_drift = center_distance(
          tracker->bbox, detector->bbox) /
          std::hypot(detector->bbox.width, detector->bbox.height);
      const float detector_motion_distance = center_distance(
          detector->bbox, motion_predicted) /
          std::hypot(motion_predicted.width, motion_predicted.height);
      // A fresh detection can prevent an unconfirmed tracker offset from
      // moving the crop, but only near the held motion hypothesis. Small
      // offsets keep the tracker crop to avoid changing stable recovery paths.
      anchor_detector = tracker_drift >= 0.1F &&
          detector_motion_distance <= 0.5F;
    }
    detector_anchored_probe = anchor_detector;
    predicted = anchor_detector ? detector->bbox : probe->preferred_evidence().bbox;
    if (!anchor_detector && !probe->subtarget_carrier &&
        config_.detector_target_mode == DetectorTargetMode::kFullObject &&
        (probe->has_detector_supported_hit() || paired_tracker_probe)) {
      const auto first_hit = std::find_if(probe->verifications.begin(),
          probe->verifications.end(), [](const auto& hit) { return hit.has_value(); });
      if (first_hit != probe->verifications.end() &&
          (predicted.width != (*first_hit)->bbox.width ||
           predicted.height != (*first_hit)->bbox.height)) {
        // Keep the confirmation crop's extent independent of provisional
        // decoded scale. Feeding each larger box back into the next crop can
        // amplify scale without new identity evidence. The live hit window
        // bounds this reference; current observations still set accepted size.
        predicted = centered_box(predicted.x + 0.5F * predicted.width,
                                 predicted.y + 0.5F * predicted.height,
                                 (*first_hit)->bbox, frame_size_);
        plan.recovery_probe_shape_held = true;
      }
    }
    if (detector && probe->subtarget_carrier &&
        !probe->from(RecoveryCandidateSource::kRecent) &&
        !probe->from(RecoveryCandidateSource::kSafe)) {
      const auto probes = detector_probes(*probe->subtarget_carrier);
      const auto index = std::min(probe->subtarget_probes_attempted, probes.size() - 1);
      predicted = probes[index];
      plan.detector_probe_index = index;
      plan.subtarget_probe_is_final = index + 1 == probes.size();
    }
    // Use the evidence supporting this crop, not the order in which the
    // candidate was created. A tracker-first candidate later corroborated
    // by a fresh detector needs the same local verification scale as an
    // otherwise identical detector-first candidate.
    if (probe->key.source == RecoveryCandidateSource::kDetector ||
        (detector && recovery_candidates_.geometry_consistent(detector->bbox, predicted))) {
      source = HypothesisSource::kDetector;
    }
  }

  // A detector-centered crop can make both heads repeatedly prefer the same
  // neighboring object. Before continuing its confirmation, inspect the held
  // motion center once with the ordinary search crop. This is another tracker
  // observation, not detector authorization or a permanent distance veto.
  if (probe && config_.recovery_motion_audit_enabled && probe->hits() > 0 &&
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      probe->has_detector_supported_hit() &&
      recovery_motion_audited_candidate_ != probe->key) {
    const auto& box = probe->preferred_evidence().bbox;
    const float distance = std::hypot(
        box.x + 0.5F * box.width - motion_predicted.x - 0.5F * motion_predicted.width,
        box.y + 0.5F * box.height - motion_predicted.y - 0.5F * motion_predicted.height);
    if (distance > 0.5F * std::hypot(motion_predicted.width, motion_predicted.height)) {
      predicted = motion_predicted;
      source = HypothesisSource::kMotion;
      detector_anchored_probe = false;
      plan.recovery_motion_audit = true;
      plan.recovery_probe_shape_held = false;
    }
  }

  plan.frame_id = frame_id;
  plan.timestamp_ms = timestamp_ms;
  plan.mode = mode_;
  // The output phase can become SUSPECTED one frame before the timer-driven
  // internal mode changes. Run the frozen Safe head on that very next frame,
  // otherwise a second response dip can enter search without any crosscheck.
  const bool recent_suspicion_pending =
      config_.suspected_tracklet_hold_enabled &&
      mode_ == TrackingMode::kTracking && !motion_search_active_ &&
      last_output_phase_ == TrackingPhase::kSuspected;
  if (mode_ == TrackingMode::kSuspected || recent_suspicion_pending) {
    plan.tracking_phase = TrackingPhase::kSuspected;
    // Recovery probation evaluates Staged, including during a response dip.
    // Replacing it with Safe would turn the next frame into a missing-head
    // failure and make it impossible for the staged response to recover.
    plan.template_run_mode = recent_probation_ ? TemplateRunMode::kStagedAndRecent
                                               : TemplateRunMode::kRecentAndSafe;
  } else if (mode_ == TrackingMode::kTracking && !motion_search_active_) {
    plan.tracking_phase = TrackingPhase::kTracking;
    plan.template_run_mode = recent_probation_ ? TemplateRunMode::kStagedAndRecent
                                               : TemplateRunMode::kRecentOnly;
  } else {
    plan.tracking_phase = TrackingPhase::kSearching;
    plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
  }
  // A plan is created before tracker inference and therefore never claims a
  // current-frame visual observation or observation-derived control.
  plan.observation_valid = false;
  plan.motion_control_authorized = search_control_live(timestamp_ms);
  plan.control_source = plan.motion_control_authorized
                            ? ControlSource::kMotionSearch
                            : ControlSource::kNone;
  const MotionSnapshot motion_snapshot = predictor.snapshot(timestamp_ms);
  plan.motion_search_age_ms = motion_snapshot.search_age_ms;
  plan.motion_velocity_age_ms = motion_snapshot.velocity_evidence_timestamp_ms
      ? timestamp_ms - *motion_snapshot.velocity_evidence_timestamp_ms : -1;
  plan.motion_prediction_confident =
      motion_snapshot.prediction_confident;
  plan.motion_velocity_x = motion_snapshot.velocity_x;
  plan.motion_velocity_y = motion_snapshot.velocity_y;
  plan.motion_acceleration_x = motion_snapshot.acceleration_x;
  plan.motion_acceleration_y = motion_snapshot.acceleration_y;
  plan.motion_scale_velocity_width =
      motion_snapshot.scale_velocity_width;
  plan.motion_scale_velocity_height =
      motion_snapshot.scale_velocity_height;
  if (use_camera_hint) {
    plan.camera_motion_applied = true;
    plan.motion_velocity_age_ms = timestamp_ms - camera_hint->source_timestamp_ms;
    plan.motion_prediction_confident =
        plan.motion_velocity_age_ms <= config_.motion_search_confidence_ms &&
        plan.motion_search_age_ms <= config_.motion_search_confidence_ms;
    plan.motion_velocity_x = camera_hint->velocity_x;
    plan.motion_velocity_y = camera_hint->velocity_y;
    plan.motion_acceleration_x = plan.motion_acceleration_y = 0.0F;
    plan.motion_scale_velocity_width = plan.motion_scale_velocity_height = 0.0F;
  }
  plan.motion_predicted_bbox = motion_predicted;
  plan.predicted_bbox = predicted;
  // A detector-supported tracker hit remains a local verification hypothesis
  // for its existing confirmation window. Aging out detector metadata must
  // not enlarge the next crop while that same live tracklet is being checked.
  // This retains no detector metadata and grants no observation authorization.
  const bool verified_local_probe = probe &&
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      !plan.recovery_motion_audit && !recovery_candidates_.conflicted() &&
      probe->has_detector_supported_hit();
  // A unique current tracker pair has already localized a provisional object.
  // Verify it locally while awaiting detector evidence; enlarging that crop
  // can feed decoded scale growth back into the next search. This grants no
  // detector support, identity confirmation, or observation authorization.
  plan.recovery_paired_tracker_probe = paired_tracker_probe && !plan.recovery_motion_audit;
  plan.search_scale = source == HypothesisSource::kDetector || verified_local_probe ||
                          plan.recovery_paired_tracker_probe
                          ? config_.detector_search_scale
                          : search_scale_for(mode_, timestamp_ms);
  // A localized UNKNOWN candidate has no detector box to correct a
  // large-search bias. Neither local crop bypasses confirmation.
  if (guarded_unknown && rollback_crop && !probe && !plan.recovery_motion_audit &&
      loss_start_ms_ && source == HypothesisSource::kMotion &&
      !plan.motion_prediction_confident && frame_id == last_frame_id_ + 1 &&
      timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms &&
      normalized_center_distance(*rollback_crop, motion_predicted) > 1.0F) {
    // The restored motion may still extrapolate from before the occlusion.
    // Test Recent once at the committed size. This never changes motion,
    // control or the required number of fresh recovery hits.
    plan.predicted_bbox = centered_box(rollback_crop->x + 0.5F * rollback_crop->width,
                                       rollback_crop->y + 0.5F * rollback_crop->height,
                                       motion_predicted, frame_size_);
    plan.search_scale = std::min(plan.search_scale, config_.search_local_initial);
    plan.rollback_recent_probe = true;
  } else if (guarded_unknown && plan.recovery_paired_tracker_probe) {
    plan.search_scale = 1.0F;
  } else if (guarded_unknown && probe && !plan.recovery_motion_audit &&
             config_.detector_target_mode == DetectorTargetMode::kFullObject &&
             recovery_candidates_.size() == 1 && !recovery_candidates_.conflicted() &&
             !probe->has_detector_supported_hit() && !probe->subtarget_carrier &&
             probe->key.source != RecoveryCandidateSource::kDetector &&
             probe->preferred_evidence().frame_id + 1 == frame_id &&
             timestamp_ms - probe->preferred_evidence().timestamp_ms <= config_.motion_max_dt_ms &&
             plan.motion_prediction_confident && probe->hits() >= 2 &&
             plan.search_scale >= config_.search_local_initial &&
             predicted.width >= 1.30F * motion_predicted.width &&
             predicted.height >= 1.30F * motion_predicted.height &&
             !touches_image_boundary(predicted, frame_size_)) {
    // Both sides are near the 1.33x clamp. Check the proposed center at
    // the last trusted scale before allowing a wide crop to teach a template.
    plan.predicted_bbox = centered_box(predicted.x + .5F * predicted.width,
                                       predicted.y + .5F * predicted.height,
                                       motion_predicted, frame_size_);
    plan.recovery_probe_shape_held = true;
    plan.search_scale = 1.0F;
  } else if (guarded_unknown && mode_ == TrackingMode::kAssistedRecovery &&
             loss_start_ms_ && !probe && source == HypothesisSource::kMotion &&
             config_.detector_target_mode == DetectorTargetMode::kFullObject &&
             !recovery_candidates_.conflicted()) {
    // A permanently enlarged search can shrink the target below a useful
    // size on the feature map. Revisit the motion center for one short
    // interval out of four, never interrupting a live verification.
    const auto assisted_ms = timestamp_ms - *loss_start_ms_ - config_.local_recovery_ms;
    if ((assisted_ms / config_.search_probe_interval_ms) % 4 == 3)
      plan.search_scale = std::min(plan.search_scale, config_.search_local_initial);
  }
  plan.hypothesis_source = source;
  plan.detector_target_mode = config_.detector_target_mode;
  if (probe) {
    plan.recovery_probe = probe->key;
    if (probe->hits() > 0) {
      plan.search_hint = search_hint_for(*probe);
      plan.search_hint->used = !plan.recovery_motion_audit;
      if (detector_anchored_probe) {
        const auto& detector = *probe->from(RecoveryCandidateSource::kDetector);
        plan.search_hint->source_frame_id = detector.frame_id;
        plan.search_hint->source_timestamp_ms = detector.timestamp_ms;
        plan.search_hint->projected_bbox = detector.bbox;
      }
    }
    const auto& detector = probe->from(RecoveryCandidateSource::kDetector);
    if (detector) {
      plan.detector_candidate_id = probe->key.id;
      plan.detector_candidate_region = probe->subtarget_carrier.value_or(detector->bbox);
      plan.detector_candidate_class_id = detector->detector_class_id;
      plan.detector_candidate_confidence = detector->confidence;
      plan.detector_candidate_center_ratio = frame_normalized_center_distance(
          *plan.detector_candidate_region, motion_predicted, frame_size_);
      plan.detector_same_class_candidates = recovery_candidates_.detector_count();
      plan.detector_same_class_ambiguous = recovery_candidates_.conflicted();
      plan.detector_candidate_locked = probe->hits() > 0;
      if (!plan.subtarget_probe_is_final.has_value() && probe->subtarget_probes_attempted > 0) {
        plan.detector_probe_index = probe->subtarget_probes_attempted - 1;
      }
    }
  }
  if (active_detector_candidate_ && legacy_detector &&
      source == HypothesisSource::kDetector) {
    const ActiveDetectorCandidate& active = *active_detector_candidate_;
    plan.detector_candidate_id = active.queued.id;
    plan.detector_candidate_region = active.queued.candidate.bbox;
    plan.detector_candidate_class_id = active.queued.candidate.class_id;
    plan.detector_candidate_confidence = active.queued.candidate.confidence;
    plan.detector_candidate_center_ratio = active.queued.center_ratio;
    plan.detector_same_class_candidates =
        active.queued.same_class_candidates;
    plan.detector_same_class_ambiguous = active.queued.same_class_ambiguous;
    plan.detector_candidate_locked = active.locked;
    plan.detector_probe_index = active.locked ? active.locked_probe_index
                                              : active.next_probe - 1;
  }
  const auto* conflict_probe = recovery_candidates_.select_probe();
  const bool conflict_refresh_ready =
      config_.recovery_conflict_requires_detector && recovery_conflict_seen_ &&
      !conflict_detector_refresh_sent_ && conflict_probe &&
      conflict_probe->hits() > 0 &&
      !conflict_probe->from(RecoveryCandidateSource::kDetector);
  const bool interval_ready = conflict_refresh_ready ||
      !last_detector_request_ms_ ||
      timestamp_ms - *last_detector_request_ms_ >= config_.detector_interval_ms;
  if (detector_ready && recovery_uses_detector && interval_ready &&
      !rollback_pending_ && target_class_.target_class_allows_recovery) {
    plan.request_detector = true;
    plan.detector_request = DetectorRequest{
        frame_id,
        timestamp_ms,
        detector_crop_roi(plan.predicted_bbox, frame_size_.width,
                          frame_size_.height),
        std::numeric_limits<std::size_t>::max(),
        detector_eligibility_generation_};
    last_detector_request_ms_ = timestamp_ms;
    last_detector_request_frame_ = frame_id;
    last_detector_request_motion_bbox_ = motion_predicted;
    if (conflict_refresh_ready) conflict_detector_refresh_sent_ = true;
  }
  active_plan_ = plan;
  frame_open_ = true;
  return plan;
}

void LongTermController::abort_frame() noexcept {
  rollback_recent_crop_.reset();
  if (pending_template_transition_) {
    resolve_template_transition(pending_template_transition_->transaction_id, false);
  }
  if (!frame_open_) {
    pending_recovery_acceptance_.reset();
    return;
  }
  pending_recovery_acceptance_.reset();
  if (uses_unified_recovery()) invalidate_unified_recovery();
  cancel_probation();
  frame_open_ = false;
  restore_prediction_checkpoint();
  reset_motion_input_gate();
  if (config_.vehicle_passage_enabled(target_class_.target_class_id) ||
      config_.road3_vehicle_occlusion_trend) {
    vehicle_history_.clear();
    vehicle_boundary_.clear();
    vehicle_clean_trend_.reset();
  }
  if (active_plan_.mode == TrackingMode::kOcclusionHold) {
    hold_remaining_frames_ = 0;
    occlusion_coast_age_frames_ = 0;
    coast_probe_candidate_.reset();
    mode_ = mode_for_timestamp(active_plan_.timestamp_ms);
  }
}

void LongTermController::rollback_frame_application(
    LongTermController&& checkpoint) noexcept {
  static_assert(std::is_nothrow_move_assignable_v<LongTermController>);
  const auto transaction_high_water_mark = last_template_transaction_id_;
  *this = std::move(checkpoint);
  last_template_transaction_id_ = transaction_high_water_mark;
  abort_frame();
  discard_template_probation();
}

void LongTermController::publish_occlusion_evidence(ControllerOutput& output) {
  const auto& decision = occlusion_decision_;
  output.occlusion_reference_source = decision.reference_source;
  output.occlusion_reference_width = decision.reference_width;
  output.occlusion_reference_height = decision.reference_height;
  output.occlusion_width_ratio = decision.width_ratio;
  output.occlusion_height_ratio = decision.height_ratio;
  output.occlusion_suspicion_active = decision.suspicion_active;
  output.occlusion_suspicion_started = decision.suspicion_started;
  output.occlusion_suspicion_cleared = decision.suspicion_cleared;
  output.occlusion_suspicion_frames = occlusion_suspicion_frames_;
  output.occlusion_clean_frames = static_cast<std::size_t>(decision.clean_frames);
  output.occlusion_width_shrink_frames =
      static_cast<std::size_t>(decision.width_shrink_frames);
  output.occlusion_height_shrink_frames =
      static_cast<std::size_t>(decision.height_shrink_frames);
  output.occlusion_severe_evidence = decision.severe_evidence;
  output.occlusion_gradual_evidence = decision.gradual_evidence;
  output.occlusion_template_evidence = decision.template_evidence;
  output.occlusion_peak_margin_evidence = decision.peak_margin_evidence;
  output.occlusion_motion_residual_evidence = decision.motion_residual_evidence;
  output.occlusion_trigger_reason = decision.trigger_reason;
  // The reference and reason persist through coast and recovery; event pulses
  // belong only to the output frame on which they were first published.
  occlusion_decision_.suspicion_started = false;
  occlusion_decision_.suspicion_cleared = false;
}

void LongTermController::validate_output_semantics(
    const ControllerOutput& output) {
  if (output.tracking_phase == TrackingPhase::kInvalid) {
    throw std::logic_error("controller output has no tracking phase");
  }
  if (output.trusted_for_state_update != output.accepted ||
      (output.trusted_for_state_update && !output.observation_present)) {
    throw std::logic_error("trusted output requires an accepted observation");
  }
  if (output.motion_update_valid &&
      (!output.accepted || !output.observation_present ||
       output.tracking_phase != TrackingPhase::kTracking)) {
    throw std::logic_error(
        "motion update requires an accepted tracking observation");
  }
  if (output.observation_valid != output.accepted) {
    throw std::logic_error(
        "observation validity must match accepted tracker evidence");
  }
  if (output.control_valid ==
      (output.control_source == ControlSource::kNone)) {
    throw std::logic_error(
        "control validity must agree with a non-NONE control source");
  }
  if (output.tracking_phase == TrackingPhase::kTracking &&
      (!output.observation_valid || !output.control_valid ||
       output.control_source != ControlSource::kObservation)) {
    throw std::logic_error(
        "TRACKING requires accepted observation-derived control");
  }
  if (output.tracking_phase == TrackingPhase::kSuspected &&
      (!output.observation_present || output.trusted_for_state_update)) {
    throw std::logic_error("SUSPECTED requires a tentative observation");
  }
  if (output.tracking_phase == TrackingPhase::kSearching &&
      output.observation_present) {
    throw std::logic_error("SEARCHING cannot claim a valid observation");
  }
  if (output.control_source == ControlSource::kObservation &&
      (!output.observation_present ||
       (output.tracking_phase != TrackingPhase::kTracking &&
        output.tracking_phase != TrackingPhase::kSuspected))) {
    throw std::logic_error("OBSERVATION control requires a current observation");
  }
  if (output.control_source == ControlSource::kMotionSearch &&
      (output.tracking_phase != TrackingPhase::kSearching ||
       output.observation_valid || !output.motion_control_authorized)) {
    throw std::logic_error(
        "MOTION_SEARCH requires authorized observation-free search");
  }
}

void LongTermController::finalize_output_semantics(ControllerOutput& output) {
  if (output.accepted) {
    output.tracking_phase = TrackingPhase::kTracking;
    output.observation_valid = true;
    output.observation_present = true;
    output.trusted_for_state_update = true;
    output.control_source = ControlSource::kObservation;
  } else if (output.observation_present) {
    output.motion_update_valid = false;
    output.tracking_phase = TrackingPhase::kSuspected;
    output.control_source = output.control_valid ? ControlSource::kObservation
                                                 : ControlSource::kNone;
  } else {
    output.motion_update_valid = false;
    output.tracking_phase = TrackingPhase::kSearching;
    output.observation_valid = false;
    output.control_source = output.control_valid && output.motion_control_authorized
                                ? ControlSource::kMotionSearch
                                : ControlSource::kNone;
  }
  validate_output_semantics(output);
}

// A square click is a crop, not evidence of the object's aspect ratio.
// Only the uninterrupted initial track may use two adjacent raw observations
// to distinguish smooth shape adaptation from a sudden loss of extent.
bool LongTermController::can_align_initial_shape(
    const SearchPlan& plan, const EvaluatedObservation& recent) const {
  const auto& obs = recent.observation;
  if (!square_seed_ || !square_seed_->previous_reliable ||
      plan.timestamp_ms - square_seed_->timestamp_ms >= kSeedWindowMs ||
      plan.frame_id != last_frame_id_ + 1 ||
      plan.timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms ||
      plan.tracking_phase != TrackingPhase::kTracking || loss_start_ms_ ||
      recent_probation_ || recovery_probation_ || motion_freeze_since_ms_ ||
      plan.visual_occlusion_search || plan.detector_candidate_id || plan.recovery_probe ||
      unknown_grace_since_ms_ || unknown_grace_gap_pending_ ||
      obs.template_kind != TemplateKind::kRecent || !obs.prior_visual_bbox ||
      obs.edge_clip || obs.appearance_unconfirmed || obs.metrics.raw_score < 0.95F ||
      recent.center_residual > 0.15F) return false;

  using Axis = SquareSeed::ShortAxis;
  const auto axis = square_seed_->aligned_axis;
  const auto& raw = *obs.decoded_bbox;
  const auto& prior = *obs.prior_visual_bbox;
  // On a second step, check the size we would actually adopt. Even then
  // the raw observation must retain at least 75% of the initial area.
  const auto& extent = axis == Axis::kUnset ? raw : prior;
  if (touches_image_boundary(prior, frame_size_) || touches_image_boundary(raw, frame_size_) ||
      bbox_iou(prior, raw) < 0.65F || normalized_center_distance(raw, prior) > 0.15F ||
      area_log_delta(raw, prior) > 0.10F || aspect_log_delta(raw, prior) > 0.30F ||
      raw.width * raw.height < 0.75F * initial_bbox_.width * initial_bbox_.height ||
      area_log_delta(extent, initial_bbox_) > 0.25F ||
      area_log_delta(extent, current_bbox_) > 0.20F ||
      std::fabs(prior.width / current_bbox_.width - 1) > config_.max_accepted_scale_step_ratio ||
      std::fabs(prior.height / current_bbox_.height - 1) > config_.max_accepted_scale_step_ratio ||
      aspect_log_delta(prior, plan.predicted_bbox) > config_.max_aspect_log_change)
    return false;

  // Both axes must already have moved in opposite directions before
  // this frame. A shrinking fragment or one noisy side does not qualify.
  const auto adapting = [](float shorter, float longer, float prev_short, float prev_long,
                           float ref_short, float ref_long) {
    return shorter < prev_short && prev_short <= 0.90F * ref_short &&
           longer > prev_long && prev_long >= 1.05F * ref_long;
  };
  const bool narrow = adapting(raw.width, raw.height, prior.width, prior.height,
                               current_bbox_.width, current_bbox_.height);
  const bool flat = adapting(raw.height, raw.width, prior.height, prior.width,
                             current_bbox_.height, current_bbox_.width);
  if (!(narrow && axis != Axis::kHeight) && !(flat && axis != Axis::kWidth))
    return false;
  const auto response = response_baseline_.evaluate(obs.metrics);
  // Peak separation can fluctuate while remaining well above the floor.
  return !response.psr_drop && !response.apce_drop &&
         (!response.peak_margin_drop ||
          obs.metrics.peak_margin >= 2.0F * config_.reliable_peak_margin);
}

LongTermController::EvaluatedObservation LongTermController::evaluate(
    const TrackerObservation& observation,
    const SearchPlan& plan) const {
  if (observation.frame_id != plan.frame_id ||
      observation.timestamp_ms != plan.timestamp_ms) {
    throw std::invalid_argument("tracker observation frame identity mismatch");
  }
  validate_bbox(observation.bbox, frame_size_.width, frame_size_.height);
  const ResponseMetrics& metrics = observation.metrics;
  const float values[] = {metrics.raw_score, metrics.penalized_peak, metrics.psr,
                          metrics.apce, metrics.peak_margin};
  for (const float value : values) {
    if (!std::isfinite(value)) {
      throw std::invalid_argument("tracker observation metrics must be finite");
    }
  }

  EvaluatedObservation result;
  result.observation = observation;
  result.center_residual =
      normalized_center_distance(observation.bbox, plan.predicted_bbox);
  result.area_log_change = area_log_delta(observation.bbox, plan.predicted_bbox);
  result.aspect_log_change = aspect_log_delta(observation.bbox, plan.predicted_bbox);
  // The motion checkpoint is deliberately frozen during a response dip. Its
  // geometry can become stale even while the provisional visual tracklet is
  // continuous. Judge only the quality gate against that adjacent visual
  // reference; retain the real motion residual above for conflict checks.
  const bool visual_geometry_reference =
      config_.recognized_response_continuity_grace_enabled &&
      observation.template_kind == TemplateKind::kRecent &&
      plan.tracking_phase == TrackingPhase::kSuspected &&
      plan.response_continuity_crop &&
      !plan.visual_occlusion_search && !recent_probation_ &&
      !recovery_probation_ && tentative_control_ &&
      tentative_control_->response_continuity_crop &&
      tentative_control_->crop_eligible &&
      tentative_control_->frame_id + 1 == plan.frame_id &&
      plan.timestamp_ms - tentative_control_->timestamp_ms <=
          config_.motion_max_dt_ms;
  const BBox& quality_reference = visual_geometry_reference
      ? tentative_control_->observation_bbox : plan.predicted_bbox;
  result.center_gate =
      normalized_center_distance(observation.bbox, quality_reference) <=
      (visual_geometry_reference ? 0.20F :
       config_.max_center_distance * plan.search_scale);
  result.area_gate = area_log_delta(observation.bbox, quality_reference) <=
      (visual_geometry_reference ? 0.20F : config_.max_area_log_change);
  result.aspect_gate = aspect_log_delta(observation.bbox, quality_reference) <=
      (visual_geometry_reference ? 0.15F : config_.max_aspect_log_change);
  result.score_gate = metrics.raw_score >= config_.reliable_score &&
                      metrics.psr >= config_.reliable_psr &&
                      metrics.apce >= config_.reliable_apce &&
                      metrics.peak_margin >= config_.reliable_peak_margin;
  const bool hard_gate = result.center_gate && result.area_gate &&
      result.aspect_gate &&
      (!visual_geometry_reference ||
       bbox_iou(observation.bbox, quality_reference) >= 0.60F);
  bool decoded_collapse = false;
  if (observation.decoded_bbox) {
    const auto& decoded = *observation.decoded_bbox;
    const BBox& decoded_size_reference = visual_geometry_reference
        ? tentative_control_->observation_bbox : current_bbox_;
    const auto bounded = constrain_tracker_observation_dimensions(
        decoded, decoded_size_reference, frame_size_);
    decoded_collapse = decoded.width < bounded.width || decoded.height < bounded.height;
    if (decoded_collapse && hard_gate && result.score_gate &&
        can_align_initial_shape(plan, result)) {
      result.align_initial_shape = true;
      decoded_collapse = false;
    }
    if (decoded_collapse && hard_gate && result.score_gate && observation.edge_clip &&
        observation.template_kind == TemplateKind::kRecent &&
        plan.frame_id == last_frame_id_ + 1 &&
        plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms &&
        plan.tracking_phase == TrackingPhase::kTracking && !loss_start_ms_ &&
        !plan.visual_occlusion_search && !recent_probation_ && !recovery_probation_) {
      const auto response = response_baseline_.evaluate(metrics);
      using Support = TrackerObservation::EdgeClip::Support;
      const auto support = observation.edge_clip->support;
      const bool supported = support == Support::kStrong && !response.apce_drop &&
          !observation.appearance_unconfirmed &&
          bbox_iou(decoded, observation.edge_clip->prior_visible) >= 0.75F;
      // A weak match can withhold the extra extent allowance. It must
      // never veto a normal tracker measurement on its own.
      const auto& motion = plan.motion_predicted_bbox;
      // Require both loss of one axis and loss of overall visible area.
      // One fluctuating dimension alone is common at the image edge.
      const bool small_fragment = observation.edge_clip->prior_truncated &&
          decoded.width < motion.width && decoded.height < motion.height &&
          3 * decoded.width * decoded.height < motion.width * motion.height &&
          (decoded.width * 2 < motion.width || decoded.height * 2 < motion.height);
      const bool stable = response.reference && support != Support::kWeak &&
          (!small_fragment || !response.psr_drop || supported) && !response.apce_drop &&
          !observation.appearance_unconfirmed;
      // Once both dimensions recede and less than half one predicted
      // side is left, a collapsing peak no longer supports continuation.
      const bool fading = response.psr_drop && !supported;
      decoded_collapse = (small_fragment && fading) || !consistent_edge_clip(
          *observation.edge_clip, decoded, decoded_size_reference, frame_size_,
          std::min(config_.max_accepted_scale_step_ratio,
                   config_.motion_scale_rate_limit_per_s * trusted_elapsed_seconds(plan.timestamp_ms)),
          config_.occlusion_shrink_step_ratio, stable);
    }
  }
  if (!hard_gate || decoded_collapse) {
    result.quality = QualityLevel::kRejected;
  } else if (result.score_gate) {
    result.quality = QualityLevel::kReliable;
  } else if (observation.template_kind == TemplateKind::kRecent &&
             (plan.mode == TrackingMode::kTracking ||
              plan.mode == TrackingMode::kSuspected) &&
             !loss_start_ms_ && !recent_probation_ && !recovery_probation_ &&
             target_class_.status != TargetClassStatus::kUnknown &&
             config_.recognized_suspect_min_failed_metrics > 1 &&
             metrics.raw_score >= config_.reliable_score &&
             metrics.apce >= config_.reliable_apce &&
             (metrics.psr < config_.weak_psr ||
              metrics.peak_margin < config_.weak_peak_margin)) {
    // A PSR or margin collapse counts toward the recognized vote, including
    // when both collapse. APCE and raw-score floors retain their hard gates.
    result.quality = QualityLevel::kWeak;
  } else if (metrics.raw_score >= config_.weak_score &&
             metrics.psr >= config_.weak_psr &&
             metrics.apce >= config_.weak_apce &&
             metrics.peak_margin >= config_.weak_peak_margin) {
    result.quality = QualityLevel::kWeak;
  } else {
    result.quality = QualityLevel::kRejected;
  }
  return result;
}

void LongTermController::clear_suspicion() noexcept {
  response_degraded_since_ms_.reset();
  suspected_since_ms_.reset();
  response_clean_since_ms_.reset();
}

void LongTermController::clear_unknown_grace() noexcept {
  unknown_grace_since_ms_.reset();
  unknown_grace_reliable_since_ms_.reset();
  unknown_grace_bbox_.reset();
  unknown_grace_trace_.reset();
  unknown_search_trace_.reset();
  unknown_grace_gap_pending_ = false;
}

void LongTermController::promote_shadow_prediction() noexcept {
  if (shadow_motion_) {
    motion_ = std::move(*shadow_motion_);
    shadow_motion_.reset();
  }
}

LongTermController::PredictionCheckpoint
LongTermController::capture_prediction_checkpoint() const {
  return PredictionCheckpoint{
        motion_, shadow_motion_, tentative_control_, response_degraded_since_ms_,
        suspected_since_ms_, response_clean_since_ms_, unknown_grace_since_ms_,
        unknown_grace_reliable_since_ms_, unknown_grace_bbox_, unknown_grace_trace_,
        unknown_search_trace_,
        unknown_grace_gap_pending_, motion_residual_history_,
        motion_recent_residuals_,
        motion_freeze_since_ms_, motion_clean_since_ms_,
        motion_frozen_response_reference_, motion_last_clean_trend_,
        motion_risk_streak_, motion_response_drop_since_ms_, mode_, vehicle_extent_, vehicle_exit_, vehicle_boundary_};
}

void LongTermController::restore_recovery_state() noexcept {
  if (recovery_rollback_.empty()) return;
  auto& saved = recovery_rollback_.front();
  prediction_checkpoint_ = std::move(saved.prediction);
  restore_prediction_checkpoint();
  // Roll back the observation, not elapsed time. Never carry a
  // provisional box into the original motion or exit estimator.
  vehicle_boundary_.update(saved.prediction_ms, vehicle_exit_);
  response_baseline_ = std::move(saved.response_baseline);
  occlusion_evidence_ = std::move(saved.occlusion_evidence);
  occlusion_decision_ = saved.occlusion_decision;
  width_scale_state_ = std::move(saved.width_scale);
  height_scale_state_ = std::move(saved.height_scale);
  current_bbox_ = saved.bbox;
  display_bbox_ = saved.display_bbox;
  last_trusted_timestamp_ms_ = saved.trusted_ms;
  loss_start_ms_ = saved.loss_start_ms;
  unaccepted_since_ms_ = saved.unaccepted_since_ms;
  search_motion_reference_ = saved.search_reference;
  search_motion_reference_held_ = saved.search_reference_held;
  search_motion_clean_since_ms_ = saved.search_clean_since_ms;
  motion_search_active_ = saved.motion_search_active;
  recovery_conflict_seen_ = saved.recovery_conflict_seen;
  hold_used_for_loss_ = saved.hold_used;
  hold_remaining_frames_ = saved.hold_remaining;
  occlusion_coast_age_frames_ = saved.coast_age;
  occlusion_suspicion_frames_ = saved.suspicion_frames;
  frozen_scale_reference_ = saved.frozen_scale;
  recovery_rollback_.clear();
  mode_ = mode_for_timestamp(last_timestamp_ms_);
  last_detector_request_ms_.reset();
  conflict_detector_refresh_sent_ = false;
  confirmations_.clear();
  active_detector_candidate_.reset();
  detector_candidates_.clear();
  coast_probe_candidate_.reset();
}

void LongTermController::restore_prediction_checkpoint() noexcept {
  if (!prediction_checkpoint_) return;
  auto& checkpoint = *prediction_checkpoint_;
  motion_ = std::move(checkpoint.motion);
  shadow_motion_ = std::move(checkpoint.shadow_motion);
  vehicle_extent_ = checkpoint.vehicle_extent;
  vehicle_exit_ = checkpoint.vehicle_exit;
  vehicle_boundary_ = checkpoint.vehicle_boundary;
  tentative_control_ = checkpoint.tentative_control;
  response_degraded_since_ms_ = checkpoint.degraded_since_ms;
  suspected_since_ms_ = checkpoint.suspected_since_ms;
  response_clean_since_ms_ = checkpoint.clean_since_ms;
  unknown_grace_since_ms_ = checkpoint.unknown_grace_since_ms;
  unknown_grace_reliable_since_ms_ = checkpoint.unknown_grace_reliable_since_ms;
  unknown_grace_bbox_ = checkpoint.unknown_grace_bbox;
  unknown_grace_trace_ = checkpoint.unknown_grace_trace;
  unknown_search_trace_ = checkpoint.unknown_search_trace;
  unknown_grace_gap_pending_ = checkpoint.unknown_grace_gap_pending;
  motion_residual_history_ = std::move(checkpoint.motion_residual_history);
  motion_recent_residuals_ = std::move(checkpoint.motion_recent_residuals);
  motion_freeze_since_ms_ = checkpoint.motion_freeze_since_ms;
  motion_clean_since_ms_ = checkpoint.motion_clean_since_ms;
  motion_frozen_response_reference_ = checkpoint.motion_frozen_response_reference;
  motion_last_clean_trend_ = checkpoint.motion_last_clean_trend;
  motion_risk_streak_ = checkpoint.motion_risk_streak;
  motion_response_drop_since_ms_ = checkpoint.motion_response_drop_since_ms;
  mode_ = checkpoint.mode;
  prediction_checkpoint_.reset();
}

void LongTermController::complete_frame(const SearchPlan& plan,
                                        ControllerOutput& output, bool retain_recent) {
  // Advance the uncorrected original trajectory at each completed frame;
  // probation can outlast motion_max_dt_ms. Never train it on trial boxes.
  if (!recovery_rollback_.empty() && plan.timestamp_ms > recovery_rollback_.front().prediction_ms) {
    auto& saved = recovery_rollback_.front();
    // Clipping at the image edge interrupts the appearance history,
    // but must not erase the exit gate if the provisional track fails.
    if (plan.frame_id != last_frame_id_ + 1 ||
        plan.timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms ||
        plan.vehicle_camera_input || plan.camera_motion_applied) {
      saved.prediction.vehicle_boundary.clear();
      if (saved.prediction.vehicle_exit.forecast_only()) saved.prediction.vehicle_exit = {};
    }
    saved.prediction.motion.predict(plan.timestamp_ms);
    if (saved.prediction.shadow_motion)
      saved.prediction.shadow_motion->predict(plan.timestamp_ms);
    saved.prediction_ms = plan.timestamp_ms;
  }
  if (plan.recovery_motion_audit) recovery_motion_audited_candidate_ = plan.recovery_probe;
  output.motion_input_frozen = motion_freeze_since_ms_.has_value();
  if (motion_freeze_since_ms_) {
    output.motion_freeze_age_ms = plan.timestamp_ms - *motion_freeze_since_ms_;
    if (!output.accepted && std::string(output.motion_gate_reason) == "NONE") {
      output.motion_gate_reason = "FROZEN_NO_ACCEPTED_OBSERVATION";
    }
  }
  const bool vehicle = config_.vehicle_passage_enabled(target_class_.target_class_id);
  // Retain the runtime's measured-ROI evidence for a later stage failure.
  active_plan_.unclassified_long_roi = plan.unclassified_long_roi;
  const bool unsafe_coast = output.motion_control_authorized && !output.observation_present &&
      !can_publish_prediction(plan, output.motion_prediction_confident);
  if (!output.accepted && ((plan.vehicle_hidden() && vehicle) || unsafe_coast)) {
    output.control_valid = false;
    output.motion_control_authorized = false;
  }
  finalize_output_semantics(output);
  if (output.tracking_phase != TrackingPhase::kSuspected) tentative_control_.reset();
  if (output.tracking_phase == TrackingPhase::kSuspected) {
    if (last_output_phase_ != TrackingPhase::kSuspected) {
      output.state_change_reason = "RESPONSE_DEGRADED";
    } else if (last_output_mode_ != output.mode) {
      output.state_change_reason = "SUSPICION_ENTERED";
    } else {
      output.state_change_reason = "SUSPICION_CONTINUES";
    }
  } else if (output.accepted && last_output_phase_ == TrackingPhase::kSuspected) {
    output.state_change_reason = "SUSPICION_CLEARED";
  } else if (output.accepted && last_output_phase_ == TrackingPhase::kSearching) {
    output.state_change_reason = "OBSERVATION_CONFIRMED";
  } else if (output.tracking_phase == TrackingPhase::kSearching &&
             last_output_phase_ != TrackingPhase::kSearching) {
    output.state_change_reason = last_output_phase_ == TrackingPhase::kSuspected
        ? "SUSPICION_ESCALATED" : "OBSERVATION_LOST";
  } else if (output.mode != last_output_mode_) {
    output.state_change_reason = "SEARCH_MODE_CHANGED";
  }
  output.template_probation_active = recent_probation_;
  if (output.template_action != TemplateAction::kNone) {
    if (last_template_transaction_id_ == std::numeric_limits<std::uint64_t>::max()) {
      throw std::overflow_error("template transaction IDs exhausted");
    }
    const auto id = ++last_template_transaction_id_;
    const bool stage = output.template_action == TemplateAction::kStageRecent;
    const bool recovery = stage ? pending_recovery_acceptance_ != nullptr
                                : recovery_probation_ || resume_search_after_rollback_;
    const auto slot = stage ? id : staged_template_slot_id_.value();
    pending_template_transition_ = TemplateTransitionRequest{
        id, output.template_action, output.tracking_bbox, recovery, slot, retain_recent};
    output.template_transition = pending_template_transition_;
    output.template_transition_result = TemplateTransitionResult::kPending;
    switch (output.template_action) {
      case TemplateAction::kStageRecent:
        output.template_transition_reason = recovery ? "RECOVERY_CONFIRMED" : "STABLE_TRACKING";
        break;
      case TemplateAction::kCommitRecent:
        output.template_transition_reason = output.recovery_probation_detector_commit
            ? "DETECTOR_CORROBORATED_PROBATION" : "PROBATION_PASSED";
        break;
      case TemplateAction::kRollbackRecent:
        output.template_transition_reason = retain_recent ? "DISCARD_OFFSET_TRIAL" :
            rollback_pending_ ? "FRAME_INVALIDATED" : "PROBATION_REJECTED";
        break;
      case TemplateAction::kNone: break;
    }
  }
  if (!pending_recovery_acceptance_) {
    last_output_mode_ = output.mode;
    last_output_phase_ = output.tracking_phase;
  }
  if (output.recovery_conflict) recovery_conflict_seen_ = true;
  // A pending recovery is provisional until the tracker applies its template.
  // Keep the elapsed waiting time if preparation/commit subsequently fails.
  if (!pending_recovery_acceptance_) {
    if (output.accepted ||
        (output.tracking_phase != TrackingPhase::kSuspected &&
         output.tracking_phase != TrackingPhase::kSearching)) {
      unaccepted_since_ms_.reset();
    } else if (!unaccepted_since_ms_ &&
               (output.quality != QualityLevel::kReliable || !output.appearance_hold)) {
      // Appearance alone can veto a reliable response, but that veto
      // must not move the detector's confirmation window forward.
      unaccepted_since_ms_ = plan.timestamp_ms;
    }
  }
  if (loss_start_ms_ && unaccepted_since_ms_) {
    output.recovery_wait_credit_ms = std::max<std::int64_t>(
        0, *loss_start_ms_ - *unaccepted_since_ms_);
  }
  prediction_checkpoint_.reset();
  if (square_seed_) {
    if (!output.accepted || output.tracking_phase != TrackingPhase::kTracking ||
        output.accepted_observation_path != AcceptedObservationPath::kDirect ||
        output.selected_template != TemplateKind::kRecent ||
        plan.timestamp_ms - square_seed_->timestamp_ms >= kSeedWindowMs ||
        plan.frame_id != last_frame_id_ + 1 ||
        plan.timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms) {
      square_seed_.reset();
    } else {
      // A relative margin dip alone can pause learning even when every
      // absolute response metric is reliable. Permit geometry corroboration
      // only with ample peak separation, never on the alignment frame.
      const bool isolated_margin = output.unknown_absolute_failure_mask == 0 &&
          output.unknown_relative_failure_mask == 8 && !output.unknown_geometry_reason &&
          output.selected_metrics.raw_score >= 0.95F &&
          output.selected_metrics.peak_margin >= 2 * config_.reliable_peak_margin;
      square_seed_->previous_reliable = output.quality == QualityLevel::kReliable &&
          (!output.unknown_learning_paused || isolated_margin);
    }
  }
  const bool classified_vehicle = config_.vehicle_passage_enabled(target_class_.target_class_id);
  if (classified_vehicle || (plan.unclassified_long_roi && config_.road3_vehicle_occlusion_trend)) {
    const bool interrupted = plan.vehicle_history_interrupted || plan.camera_motion_applied ||
        plan.frame_id != last_frame_id_ + 1 ||
        plan.timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms;
    const bool continuous = !plan.camera_motion_applied && !plan.vehicle_camera_input &&
        plan.frame_id == last_frame_id_ + 1 &&
        plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms;
    const bool clean = output.accepted && output.observation_valid &&
        output.accepted_observation_path == AcceptedObservationPath::kDirect &&
        output.quality == QualityLevel::kReliable && !output.motion_input_frozen;
    const bool measured_long = config_.road3_vehicle_exit_guard && plan.unclassified_long_roi &&
        config_.passage_profile_enabled() && target_class_.status == TargetClassStatus::kUnknown &&
        initial_bbox_.width > 2.5F * initial_bbox_.height;
    if ((!classified_vehicle && !measured_long) || !continuous) vehicle_boundary_.clear();
    else if (clean) {
      const auto observed = output.selected_observation_bbox.value_or(output.tracking_bbox);
      if (config_.road3_vehicle_exit_guard && !vehicle_exit_.at_edge() &&
          !output.reacquired && !recent_probation_ && !recovery_probation_) {
        vehicle_boundary_.approach(observed, plan.timestamp_ms, plan.motion_velocity_x,
                                   plan.motion_velocity_y, frame_size_);
      }
      // The smoothed width can lag a real edge contraction by several frames.
      vehicle_boundary_.observe(vehicle_boundary_.direct() ? observed : output.tracking_bbox,
                                plan.timestamp_ms);
    }
    if ((!classified_vehicle && !measured_long) || !continuous || output.reacquired ||
        (!vehicle_exit_.forecast_only() && output.template_action == TemplateAction::kRollbackRecent)) {
      vehicle_exit_ = {};
    } else if (clean) {
      vehicle_exit_.observe(output.tracking_bbox, plan.timestamp_ms, plan.motion_velocity_x,
                            plan.motion_velocity_y, frame_size_.width);
    } else if (!vehicle_exit_.at_edge()) {
      // Only a completed approach survives missing observations in search.
      vehicle_exit_ = {};
    }
    if (interrupted) {
      vehicle_passage_start_.reset();
      vehicle_rear_motion_ = false;
      vehicle_transverse_ = false;
    }
    if (interrupted || !output.accepted || output.reacquired) vehicle_clean_trend_.reset();
    if (output.accepted && !output.reacquired && output.observation_valid &&
        output.tracking_phase == TrackingPhase::kTracking &&
        output.accepted_observation_path == AcceptedObservationPath::kDirect &&
        output.quality == QualityLevel::kReliable && output.selected_template == TemplateKind::kRecent &&
        !recent_probation_ && !recovery_probation_ && !motion_freeze_since_ms_ &&
        !interrupted && !touches_image_boundary(output.tracking_bbox, frame_size_))
      vehicle_history_.observe(plan.timestamp_ms, output.tracking_bbox);
    else
      vehicle_history_.clear();
  }
  last_frame_id_ = plan.frame_id;
  last_timestamp_ms_ = plan.timestamp_ms;
  frame_open_ = false;
}

const char* to_string(TemplateTransitionResult result) {
  switch (result) {
    case TemplateTransitionResult::kNone: return "NONE";
    case TemplateTransitionResult::kPending: return "PENDING";
    case TemplateTransitionResult::kApplied: return "APPLIED";
    case TemplateTransitionResult::kPrepareFailed: return "PREPARE_FAILED";
    case TemplateTransitionResult::kTrackerRejected: return "TRACKER_REJECTED";
  }
  return "UNKNOWN";
}

void LongTermController::reset_template_probation() noexcept {
  staged_template_slot_id_.reset();
  recent_probation_ = false;
  recovery_probation_ = false;
  weak_vehicle_probation_ = false;
  weak_vehicle_split_frames_ = 0;
  trial_trim_direction_ = trial_consistent_frames_ = trial_offset_axis_ = 0;
  rollback_pending_ = false;
  probation_reliable_frames_ = 0;
  recovery_probation_detector_hits_ = 0;
  last_recovery_probation_detector_source_.reset();
  last_recovery_probation_detector_ms_.reset();
  stable_frames_ = 0;
}

void LongTermController::discard_template_probation() noexcept {
  if (!staged_template_slot_id_) return;
  resume_search_after_rollback_ |= recovery_probation_;
  restore_recovery_state();
  reset_template_probation();
  if (uses_unified_recovery()) invalidate_unified_recovery();
}

bool LongTermController::resolve_template_transition(
    std::uint64_t transaction_id, bool applied) noexcept {
  if (!pending_template_transition_ ||
      pending_template_transition_->transaction_id != transaction_id) return false;

  const auto request = *pending_template_transition_;
  if (!applied || !request.recovery || request.action != TemplateAction::kRollbackRecent)
    rollback_recent_crop_.reset();
  pending_template_transition_.reset();
  if (request.action == TemplateAction::kStageRecent && applied) {
    if (request.recovery) apply_recovery_acceptance();
    staged_template_slot_id_ = request.template_slot_id;
    recent_probation_ = true;
    recovery_probation_ = request.recovery;
    response_baseline_.freeze();
    probation_reliable_frames_ = 0;
    stable_frames_ = 0;
  } else {
    reset_template_probation();
    if ((request.action == TemplateAction::kCommitRecent || request.retain_recent) && applied) {
      recovery_rollback_.clear();
      last_recent_update_ms_ = last_timestamp_ms_;
    } else if (request.recovery) {
      restore_recovery_state();
      invalidate_unified_recovery();
      response_baseline_.freeze();
      if (request.action != TemplateAction::kStageRecent) {
        resume_search_after_rollback_ = true;
      }
    }
  }
  pending_recovery_acceptance_.reset();
  return true;
}

bool LongTermController::publish_template_transition(
    ControllerOutput& output, TemplateTransitionResult result) noexcept {
  if (!output.template_transition || !pending_template_transition_ ||
      result == TemplateTransitionResult::kNone || result == TemplateTransitionResult::kPending) {
    return false;
  }
  const auto& request = *output.template_transition;
  if (request.action != pending_template_transition_->action ||
      request.retain_recent != pending_template_transition_->retain_recent ||
      request.template_slot_id != pending_template_transition_->template_slot_id ||
      request.recovery != pending_template_transition_->recovery) return false;
  const bool applied = result == TemplateTransitionResult::kApplied;
  const auto freeze_since = motion_freeze_since_ms_;
  if (!resolve_template_transition(request.transaction_id, applied)) return false;

  output.template_transition_result = result;
  output.template_transition_applied = applied;
  output.template_probation_active = recent_probation_;
  if (request.recovery && request.action == TemplateAction::kStageRecent) {
    if (applied) {
      if (output.motion_input_frozen) {
        output.motion_freeze_cleared = true;
        output.motion_freeze_age_ms =
            output.timestamp_ms - freeze_since.value_or(output.timestamp_ms);
        output.motion_input_frozen = false;
        output.motion_gate_reason = "REACQUIRED";
      }
      output.mode = mode_;
      output.recovery_reason = "RECOVERY_STAGED";
      output.state_change_reason = "OBSERVATION_CONFIRMED";
    } else {
      const auto& motion_bbox = active_plan_.motion_predicted_bbox;
      output.mode = mode_;
      output.accepted = false;
      output.reacquired = false;
      output.observation_valid = false;
      output.observation_present = false;
      output.trusted_for_state_update = false;
      output.accepted_observation_path = AcceptedObservationPath::kDirect;
      output.tracking_phase = TrackingPhase::kSearching;
      output.tracking_bbox = motion_bbox;
      output.display_bbox = motion_bbox;
      output.control_bbox = motion_bbox;
      output.bbox = motion_bbox;
      output.motion_control_authorized = search_control_live(output.timestamp_ms) &&
          can_publish_prediction(active_plan_, output.motion_prediction_confident);
      output.control_valid = output.motion_control_authorized;
      output.control_source = output.control_valid ? ControlSource::kMotionSearch
                                                   : ControlSource::kNone;
      output.selected_observation_bbox.reset();
      output.center_innovation_x = output.center_innovation_y = 0.0F;
      output.center_correction_x = output.center_correction_y = 0.0F;
      output.center_correction_limited = false;
      output.state_change_reason = "RECOVERY_PREPARE_FAILED";
      output.recovery_reason = "RECOVERY_PREPARE_FAILED";
      last_output_mode_ = output.mode;
      last_output_phase_ = output.tracking_phase;
    }
  } else if (request.recovery) {
    if (request.retain_recent && applied) {
      output.recovery_reason = "RECOVERY_RETAINED_RECENT";
      return true;
    }
    if (request.action != TemplateAction::kCommitRecent || !applied) {
      // Standalone controller users also receive restored search semantics.
      // Runtime additionally republishes with its current camera registration.
      const auto& predictor = shadow_motion_ ? *shadow_motion_ : motion_;
      const auto snapshot = predictor.snapshot(output.timestamp_ms);
      output.mode = mode_;
      output.accepted = output.reacquired = false;
      output.observation_valid = output.observation_present = false;
      output.trusted_for_state_update = output.motion_update_valid = false;
      output.accepted_observation_path = AcceptedObservationPath::kDirect;
      output.tracking_phase = TrackingPhase::kSearching;
      output.tracking_bbox = output.display_bbox = output.control_bbox =
          output.bbox = predictor.current_bbox();
      output.selected_observation_bbox.reset();
      output.motion_control_authorized = search_control_live(output.timestamp_ms) &&
          can_publish_prediction(active_plan_, snapshot.prediction_confident);
      output.control_valid = output.motion_control_authorized;
      output.control_source = output.control_valid ? ControlSource::kMotionSearch
                                                   : ControlSource::kNone;
      output.motion_search_age_ms = snapshot.search_age_ms;
      output.motion_prediction_confident = snapshot.prediction_confident;
      output.motion_velocity_x = snapshot.velocity_x;
      output.motion_velocity_y = snapshot.velocity_y;
      output.motion_input_frozen = motion_freeze_since_ms_.has_value();
      output.motion_freeze_age_ms = motion_freeze_since_ms_
          ? output.timestamp_ms - *motion_freeze_since_ms_ : 0;
      output.state_change_reason = "RECOVERY_STATE_RESTORED";
      last_output_mode_ = output.mode;
      last_output_phase_ = output.tracking_phase;
    }
    if (request.action == TemplateAction::kCommitRecent) {
      output.recovery_reason = applied ? "RECOVERY_COMMITTED" : "RECOVERY_COMMIT_REJECTED";
    } else {
      output.recovery_reason = "RECOVERY_PROBATION_REJECTED";
    }
  }
  return true;
}

float LongTermController::trusted_elapsed_seconds(std::int64_t timestamp_ms) const {
  return static_cast<float>(
      std::min(timestamp_ms - last_trusted_timestamp_ms_, config_.motion_max_dt_ms)) /
      1000.0F;
}

bool LongTermController::trusted_control_live(std::int64_t timestamp_ms) const {
  return timestamp_ms - last_trusted_timestamp_ms_ <= config_.motion_search_confidence_ms;
}

bool LongTermController::can_publish_prediction(const SearchPlan& plan, bool confident) const {
  if (!config_.road3_vehicle_exit_guard || !config_.passage_profile_enabled()) return true;
  const bool measured = plan.unclassified_long_roi && config_.road3_vehicle_occlusion_trend &&
      target_class_.status == TargetClassStatus::kUnknown;
  if (!measured && !config_.vehicle_passage_enabled(target_class_.target_class_id)) return true;
  if (config_.road3_vehicle_exit_margin && !plan.camera_motion_applied) {
    const auto& b = plan.motion_predicted_bbox;
    if (!finite_bbox(b) || b.width <= 0 || b.height <= 0) return false;
    // A clipped long vehicle can contract to a small, seemingly interior
    // fragment while its motion estimate still points out of the frame.
    const float margin = std::min(b.x, frame_size_.width - b.x - b.width);
    const bool fragment = initial_bbox_.width > 2.5F * initial_bbox_.height &&
        b.width < .45F * initial_bbox_.width && b.width < 1.30F * b.height;
    if (margin <= 1.F || (fragment && margin <= .12F * b.width)) return false;
  }
  return confident && !vehicle_exit_.at_edge() &&
      (plan.camera_motion_applied || !trusted_box_at_boundary());
}

bool LongTermController::search_control_live(std::int64_t timestamp_ms) const {
  return config_.motion_search_enabled && motion_search_active_ && !vehicle_exit_.at_edge() &&
         mode_for_timestamp(timestamp_ms) != TrackingMode::kLost;
}

LongTermController::RecentDisposition LongTermController::assess_recent(
    const SearchPlan& plan, const EvaluatedObservation& recent,
    const ResponseBaselineEvaluation& response, ControllerOutput& output) {
  if (plan.visual_occlusion_search) return RecentDisposition::kSearch;
  const auto& observation = recent.observation;
  const auto& metrics = observation.metrics;
  const BBox& size_reference = plan.response_continuity_crop &&
      tentative_control_ ? tentative_control_->observation_bbox : current_bbox_;
  const auto bounded = constrain_tracker_observation_dimensions(
      observation.bbox, size_reference, frame_size_);
  if (observation.bbox.width < bounded.width ||
      observation.bbox.height < bounded.height) {
    return RecentDisposition::kSearch;
  }
  if (plan.visual_local_verified &&
      recent.quality == QualityLevel::kReliable &&
      recent.center_gate && recent.area_gate && recent.aspect_gate &&
      !output.recovery_probation_geometry_conflict) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
    return RecentDisposition::kTentative;
  }

  const int reliable_failures =
      static_cast<int>(metrics.raw_score < config_.reliable_score) +
      static_cast<int>(metrics.psr < config_.reliable_psr) +
      static_cast<int>(metrics.apce < config_.reliable_apce) +
      static_cast<int>(metrics.peak_margin < config_.reliable_peak_margin);
  const int weak_failures =
      static_cast<int>(metrics.raw_score < config_.weak_score) +
      static_cast<int>(metrics.psr < config_.weak_psr) +
      static_cast<int>(metrics.apce < config_.weak_apce) +
      static_cast<int>(metrics.peak_margin < config_.weak_peak_margin);
  const bool isolated_response_dip =
      reliable_failures == 1 && weak_failures <= 1;
  const bool recognized = target_class_.status != TargetClassStatus::kUnknown;
  const bool recognized_voting = recognized &&
      config_.recognized_suspect_min_failed_metrics > 1;
  const bool long_dual_drop = response_baseline_.sustained_dual_drop(metrics);
  const int recognized_response_mask =
      (metrics.raw_score < config_.reliable_score ? 1 : 0) |
      (metrics.psr < config_.reliable_psr || response.psr_drop || long_dual_drop ? 2 : 0) |
      (metrics.apce < config_.reliable_apce || response.apce_drop || long_dual_drop ? 4 : 0) |
      (metrics.peak_margin < config_.reliable_peak_margin ||
       response.peak_margin_drop ? 8 : 0);
  int recognized_response_failures = 0;
  for (int bit = 1; bit <= 8; bit <<= 1)
    recognized_response_failures += (recognized_response_mask & bit) != 0;
  const bool acute_apce_dip = recognized_voting &&
      recognized_response_failures == 1 &&
      (metrics.apce < config_.weak_apce || response.apce_drop);
  const bool acute_isolated_dip = recognized_voting
      ? acute_apce_dip : isolated_response_dip;
  // Only weak (not rejected) observations may continue below the configured
  // entry count. Hard quality, geometry and visual-occlusion exits stay intact.
  const bool recognized_below_entry = recognized_voting &&
      recognized_response_failures > 0 &&
      recognized_response_failures < config_.recognized_suspect_min_failed_metrics &&
      recent.quality == QualityLevel::kWeak;
  // Two independent detector hits can preserve a geometrically sound Recent
  // observation while its response dips. Keep it tentative: the detector does
  // not authorize a trusted motion or template update.
  const bool detector_supported_tentative = plan.suspected_detector_guard &&
      recognized && !output.recovery_probation_geometry_conflict &&
      !plan.visual_occlusion_search &&
      recent.quality != QualityLevel::kReliable &&
      recent.center_gate && recent.area_gate && recent.aspect_gate;
  if (detector_supported_tentative) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
    return RecentDisposition::kTentative;
  }
  if (plan.suspected_detector_presence && !plan.suspected_detector_guard &&
      recognized && !output.recovery_probation_geometry_conflict &&
      !plan.visual_occlusion_search && recent.center_gate &&
      recent.area_gate && recent.aspect_gate) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
    return RecentDisposition::kTentative;
  }
  if (plan.suspected_detector_pending && recognized &&
      !output.recovery_probation_geometry_conflict && !plan.visual_occlusion_search &&
      recent.center_gate && recent.area_gate && recent.aspect_gate) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
    return RecentDisposition::kTentative;
  }
  // A single weak response metric must not discard a spatially continuous
  // known target before the frozen Safe head has run. A small raw-score dip
  // also qualifies when all three response-shape metrics remain reliable.
  // Keep exactly this entry frame provisional; the next SUSPECTED frame uses
  // the ordinary two-head gates and can still search if the target is gone.
  const bool isolated_raw_dip =
      metrics.raw_score < config_.weak_score &&
      metrics.raw_score >= 0.80F * config_.weak_score &&
      metrics.psr >= config_.reliable_psr &&
      metrics.apce >= config_.reliable_apce &&
      metrics.peak_margin >= config_.reliable_peak_margin;
  const bool isolated_shape_dip =
      metrics.raw_score >= config_.weak_score &&
      metrics.psr >= 0.75F * config_.weak_psr &&
      metrics.apce >= config_.reliable_apce &&
      metrics.peak_margin > 0.0F;
  if (config_.suspected_tracklet_hold_enabled && recognized &&
      plan.tracking_phase == TrackingPhase::kTracking &&
      !recent_probation_ && !recovery_probation_ &&
      recent.quality == QualityLevel::kRejected && weak_failures == 1 &&
      (isolated_raw_dip || isolated_shape_dip) &&
      recent.center_gate && recent.area_gate && recent.aspect_gate &&
      bbox_iou(current_bbox_, observation.bbox) >= 0.50F &&
      normalized_center_distance(current_bbox_, observation.bbox) <= 0.25F &&
      area_log_delta(current_bbox_, observation.bbox) <= 0.30F &&
      aspect_log_delta(current_bbox_, observation.bbox) <= 0.20F) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
    output.motion_gate_reason = "SINGLE_METRIC_ENTRY_HOLD";
    return RecentDisposition::kTentative;
  }
  // The committed scale can lag a continuous change in aspect. Keep the
  // next visual crop for one frame only, without trusting this measurement.
  if (recognized && config_.recognized_response_continuity_grace_enabled &&
      plan.tracking_phase == TrackingPhase::kTracking && !tentative_control_ &&
      !recent_probation_ && !recovery_probation_ && !suspected_since_ms_ &&
      observation.template_kind == TemplateKind::kRecent &&
      plan.frame_id == last_frame_id_ + 1 &&
      plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms &&
      !observation.appearance_unconfirmed && observation.prior_visual_bbox &&
      observation.decoded_bbox && recent.quality == QualityLevel::kRejected &&
      recent.score_gate && recent.center_gate && recent.area_gate && recent.aspect_gate &&
      response.reference && !response.psr_drop && !response.apce_drop) {
    const auto& prior = *observation.prior_visual_bbox;
    const auto& next = *observation.decoded_bbox;
    // Opposite signs alone turn subpixel jitter on the intact side
    // into evidence for a change in aspect. Require comparable changes.
    const float dw = next.width - prior.width;
    const float dh = next.height - prior.height;
    const float smaller = std::min(std::fabs(dw), std::fabs(dh));
    const float larger = std::max(std::fabs(dw), std::fabs(dh));
    if (!touches_image_boundary(prior, frame_size_) &&
        !touches_image_boundary(next, frame_size_) &&
        dw * dh < 0 && smaller >= 1.0F && 2 * smaller >= larger &&
        bbox_iou(prior, next) >= 0.75F && aspect_log_delta(prior, next) <= 0.15F &&
        recent.center_residual <= 0.20F) {
      response_clean_since_ms_.reset();
      if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
      suspected_since_ms_ = plan.timestamp_ms;
      output.motion_gate_reason = "ADJACENT_SHAPE_HOLD";
      return RecentDisposition::kTentative;
    }
  }
  // A single response collapse is not enough to move the next search crop
  // away from a geometrically continuous Recent observation. This is only a
  // provisional crop seed: it cannot authorize control, motion, or learning.
  const bool continuous_provisional =
      !observation.appearance_unconfirmed &&
      config_.recognized_response_continuity_grace_enabled && recognized &&
      (recent.quality == QualityLevel::kRejected ||
       (plan.tracking_phase == TrackingPhase::kSuspected &&
        tentative_control_ && tentative_control_->response_continuity_crop)) &&
      (plan.tracking_phase == TrackingPhase::kTracking ||
       plan.tracking_phase == TrackingPhase::kSuspected) &&
      !recent_probation_ && !recovery_probation_ &&
      !output.recovery_probation_geometry_conflict &&
      [&] {
        const bool adjacent_visual = tentative_control_ &&
            tentative_control_->crop_eligible &&
            tentative_control_->frame_id + 1 == plan.frame_id &&
            plan.timestamp_ms - tentative_control_->timestamp_ms <=
                config_.motion_max_dt_ms;
        const BBox& reference = adjacent_visual
            ? tentative_control_->observation_bbox : current_bbox_;
        return bbox_iou(reference, observation.bbox) >= 0.60F &&
            normalized_center_distance(reference, observation.bbox) <= 0.20F &&
            area_log_delta(reference, observation.bbox) <= 0.20F &&
            aspect_log_delta(reference, observation.bbox) <= 0.15F;
      }();
  // The time budget admits a deep initial dip. Once it expires, keep the
  // provisional crop only while a non-noise response and adjacent geometry
  // continue to support it. Response alone must not replace a still visible
  // tracklet with an unrelated motion-search crop.
  const bool response_after_grace =
      metrics.raw_score >= 0.5F * config_.weak_score &&
      metrics.psr >= 0.75F * config_.weak_psr &&
      metrics.apce >= config_.reliable_apce &&
      metrics.peak_margin > 0.0F;
  if (continuous_provisional &&
      (!suspected_since_ms_ ||
       plan.timestamp_ms - *suspected_since_ms_ <
           config_.recognized_response_continuity_grace_ms ||
       response_after_grace)) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
    output.motion_gate_reason = "RESPONSE_CONTINUITY_GRACE";
    return RecentDisposition::kTentative;
  }
  if (recent.quality == QualityLevel::kRejected && !acute_isolated_dip) {
    return RecentDisposition::kSearch;
  }

  const int drops = static_cast<int>(response.psr_drop) +
                    static_cast<int>(response.apce_drop) +
                    static_cast<int>(response.peak_margin_drop);
  const bool motion_inconsistent =
      recent.center_residual >= config_.occlusion_motion_residual_threshold;
  const bool response_weak = metrics.psr < config_.reliable_psr ||
                             metrics.apce < config_.reliable_apce ||
                             metrics.peak_margin < config_.reliable_peak_margin;
  // Once a response dip has made a frame tentative, two response-shape
  // measures must recover together before clearing it. Half of each configured
  // drop is the hysteresis boundary; an isolated metric dip may still clear on
  // the next clean frame. This does not change when search becomes eligible.
  const bool joint_response_not_recovered = response_degraded_since_ms_ &&
      response.reference &&
      metrics.psr < response.reference->psr *
          (1.0F - 0.5F * config_.response_psr_drop_ratio) &&
      metrics.apce < response.reference->apce *
          (1.0F - 0.5F * config_.response_apce_drop_ratio);
  // The newly staged recovery template defines a fresh size reference.
  // Applying the old tracking-height cue during its probation can turn normal
  // post-recovery aspect settling into a false occlusion signal.
  const bool partial_visibility = !recovery_probation_ &&
      target_class_.target_class_id == 2 &&
      config_.recent_visibility_height_ratio > 0.0F &&
      observation.decoded_bbox &&
      observation.decoded_bbox->height <=
          current_bbox_.height * config_.recent_visibility_height_ratio &&
      recent.center_residual >= config_.recent_visibility_center_residual;
  if (plan.suspected_detector_guard && !output.recovery_probation_geometry_conflict &&
      recent.quality == QualityLevel::kReliable &&
      (!partial_visibility || plan.visual_probe_target_corrob)) {
    clear_suspicion();
    return RecentDisposition::kDirect;
  }
  // Do not confuse a lagging motion prediction with a jump onto a neighbor:
  // the current observation must also break the preceding provisional trace.
  // Only adjacent completed frames in the same tentative episode qualify;
  // this trace is checkpointed with tentative control and never learns motion.
  const bool adjacent_tentative = tentative_control_ &&
      tentative_control_->frame_id + 1 == plan.frame_id &&
      plan.timestamp_ms - tentative_control_->timestamp_ms <= config_.motion_max_dt_ms;
  const bool observation_jump = adjacent_tentative &&
      normalized_center_distance(observation.bbox, tentative_control_->observation_bbox) >=
          config_.occlusion_motion_residual_threshold;
  bool window_drift = false;
  if (adjacent_tentative) {
    // Several small steps within the suspicion-entry interval can reach a
    // neighbor. Do not accumulate prediction lag over the entire episode:
    // smooth motion can legitimately outrun an old trusted velocity.
    for (const auto& sample : tentative_control_->motion_trace) {
      if (plan.timestamp_ms - sample.timestamp_ms > config_.suspicion_enter_ms) continue;
      BBox reference = sample.observation_bbox;
      const auto& origin = sample.motion_bbox;
      reference.x += plan.motion_predicted_bbox.x + 0.5F * plan.motion_predicted_bbox.width -
                     origin.x - 0.5F * origin.width;
      reference.y += plan.motion_predicted_bbox.y + 0.5F * plan.motion_predicted_bbox.height -
                     origin.y - 0.5F * origin.height;
      if (normalized_center_distance(observation.bbox, reference) >=
          config_.occlusion_motion_residual_threshold) {
        window_drift = true;
        break;
      }
    }
  }
  if (response_degraded_since_ms_ && motion_inconsistent &&
      (observation_jump || window_drift) &&
      (drops > 0 || response_weak)) {
    output.tentative_motion_conflict = true;
    return RecentDisposition::kSearch;
  }
  const bool recognized_entry_failure = recognized_voting &&
      recognized_response_failures >= config_.recognized_suspect_min_failed_metrics;
  const bool appearance_lost = recognized && observation.appearance_unconfirmed &&
      !recent_probation_ && !recovery_probation_ && !plan.suspected_detector_guard;
  if (appearance_lost) {
    output.appearance_hold = true;
    output.motion_gate_reason = "APPEARANCE_UNCONFIRMED";
  }
  // A dedicated appearance check already requires consecutive matches
  // before release. Avoid running a second release timer for that signal.
  if (appearance_lost && !suspected_since_ms_) {
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (plan.timestamp_ms - *response_degraded_since_ms_ >= config_.uncertain_ms)
      return RecentDisposition::kSearch;
    return RecentDisposition::kTentative;
  }
  // A fast pan can lower relative PSR and peak margin while the same
  // target and its surroundings translate coherently. Suppress only the
  // joint motion/relative-response cue, keeping independent vetoes intact.
  if (observation.scene_support != SceneSupport::kNone && observation.prior_visual_bbox &&
      observation.template_kind == TemplateKind::kRecent && !observation.edge_clip &&
      plan.tracking_phase == TrackingPhase::kTracking && recognized &&
      plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms &&
      !recent_probation_ && !recovery_probation_ && !suspected_since_ms_ &&
      !response_degraded_since_ms_ && !observation.appearance_unconfirmed &&
      recent.quality == QualityLevel::kReliable && recent.center_gate &&
      recent.area_gate && recent.aspect_gate && recent.area_log_change < 0.10F &&
      recent.aspect_log_change < 0.10F && metrics.raw_score >= 0.98F &&
      !response.apce_drop && !response_weak && !long_dual_drop) {
    output.scene_support = observation.scene_support;
  }
  const bool degraded = appearance_lost || (acute_isolated_dip && !recognized_below_entry) ||
                        recognized_entry_failure ||
                        (!recognized_voting && (drops >= 2 || long_dual_drop)) ||
                        partial_visibility || joint_response_not_recovered ||
                        output.recovery_probation_geometry_conflict ||
                        (motion_inconsistent && (drops > 0 || response_weak) &&
                         output.scene_support != SceneSupport::kTranslation);
  if (degraded || (suspected_since_ms_ && recent.quality != QualityLevel::kReliable)) {
    response_clean_since_ms_.reset();
    if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
    if (!suspected_since_ms_ &&
        plan.timestamp_ms - *response_degraded_since_ms_ >= config_.suspicion_enter_ms) {
      suspected_since_ms_ = plan.timestamp_ms;
    }
    // Reuse the uncertainty budget after entering SUSPECTED. An intervening
    // clean sample restarts the duration of continuous degradation.
    if (suspected_since_ms_ &&
        plan.timestamp_ms - std::max(*suspected_since_ms_, *response_degraded_since_ms_) >=
            config_.uncertain_ms) {
      return RecentDisposition::kSearch;
    }
    return RecentDisposition::kTentative;
  }

  response_degraded_since_ms_.reset();
  if (recognized_below_entry && !suspected_since_ms_) {
    return RecentDisposition::kDirect;
  }
  if (recent.quality != QualityLevel::kReliable) return RecentDisposition::kSearch;
  if (!suspected_since_ms_) return RecentDisposition::kDirect;
  if (!response_clean_since_ms_) response_clean_since_ms_ = plan.timestamp_ms;
  if (plan.timestamp_ms - *response_clean_since_ms_ < config_.suspicion_clear_ms) {
    return RecentDisposition::kTentative;
  }
  return RecentDisposition::kDirect;
}

LongTermController::RecentDisposition LongTermController::assess_unknown_grace(
    const SearchPlan& plan, const EvaluatedObservation& recent,
    const std::optional<EvaluatedObservation>& safe,
    const ResponseBaselineEvaluation& response, ControllerOutput& output) {
  // This path is selected only for an UNKNOWN initialization and an ordinary
  // committed recent template. A geometry hold never accepts the measurement.
  const auto& observation = recent.observation;
  const auto& metrics = observation.metrics;
  const auto bounded = constrain_tracker_observation_dimensions(
      observation.bbox, current_bbox_, frame_size_);
  const auto& raw = observation.decoded_bbox ? *observation.decoded_bbox : observation.bbox;
  const auto raw_bound = constrain_tracker_observation_dimensions(raw, current_bbox_, frame_size_);
  const char* geometry_failure =
      !recent.center_gate ? "CENTER" :
      !recent.area_gate ? "AREA" :
      !recent.aspect_gate ? "ASPECT" :
      observation.bbox.width < bounded.width ? "WIDTH" :
      observation.bbox.height < bounded.height ? "HEIGHT" :
      !recent.align_initial_shape && raw.width < raw_bound.width ? "RAW_WIDTH" :
      !recent.align_initial_shape && raw.height < raw_bound.height ? "RAW_HEIGHT" : nullptr;
  // A mild one-sided undershoot can precede a rebound. Keep one
  // untrusted observation only. complete_frame consumes the square seed
  // on this non-acceptance, so repeated shrinkage cannot extend the hold.
  if (geometry_failure && square_seed_ && square_seed_->previous_reliable &&
      square_seed_->aligned_axis == SquareSeed::ShortAxis::kUnset &&
      plan.timestamp_ms - square_seed_->timestamp_ms < kSeedWindowMs &&
      plan.tracking_phase == TrackingPhase::kTracking && !unknown_grace_since_ms_ &&
      !unknown_grace_gap_pending_ && !loss_start_ms_ && !motion_freeze_since_ms_ &&
      !plan.visual_occlusion_search && !plan.recovery_probe && !plan.detector_candidate_id &&
      !recent_probation_ && !recovery_probation_ && !safe &&
      plan.frame_id == last_frame_id_ + 1 &&
      plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms &&
      recent.center_gate && recent.area_gate && recent.aspect_gate &&
      recent.center_residual <= 0.10F && metrics.raw_score >= 0.95F &&
      metrics.psr >= config_.weak_psr && metrics.apce >= config_.reliable_apce &&
      metrics.peak_margin >= config_.reliable_peak_margin &&
      !response.psr_drop && !response.apce_drop &&
      !observation.edge_clip && !observation.appearance_unconfirmed &&
      observation.decoded_bbox && observation.prior_visual_bbox &&
      observation.bbox.width >= bounded.width && observation.bbox.height >= bounded.height) {
    const auto& prior = *observation.prior_visual_bbox;
    const bool narrow = raw.width < raw_bound.width;
    const float short_ratio = narrow ? raw.width / current_bbox_.width
                                     : raw.height / current_bbox_.height;
    const bool growing = narrow ? raw.height >= 1.05F * prior.height
                                : raw.width >= 1.05F * prior.width;
    const float area_ratio = raw.width * raw.height / (initial_bbox_.width * initial_bbox_.height);
    // With a marginal PSR require the full area floor. With an intact
    // response allow a small area undershoot, without accepting it.
    const bool marginal_psr = metrics.psr < config_.reliable_psr &&
        area_ratio >= 0.75F && area_ratio <= 1.0F;
    const bool marginal_area = recent.score_gate && area_ratio >= 0.65F && area_ratio < 0.75F;
    if (short_ratio >= 2.F / 3 && short_ratio < 0.75F && growing &&
        (marginal_psr || marginal_area) &&
        !touches_image_boundary(prior, frame_size_) && !touches_image_boundary(raw, frame_size_) &&
        bbox_iou(prior, raw) >= 0.70F && area_log_delta(raw, prior) <= 0.10F &&
        aspect_log_delta(raw, prior) <= 0.30F) {
      suspected_since_ms_ = plan.timestamp_ms;
      output.unknown_geometry_reason = "INITIAL_SHAPE_HOLD";
      output.unknown_geometry_reference = current_bbox_;
      output.motion_gate_reason = "ADJACENT_SHAPE_HOLD";
      output.unknown_learning_paused = true;
      return RecentDisposition::kTentative;
    }
  }
  if (plan.visual_occlusion_search || unknown_grace_gap_pending_ ||
      metrics.raw_score < config_.weak_score || geometry_failure) {
    output.unknown_grace_exit_reason = unknown_grace_gap_pending_ ? "INPUT_GAP" :
        plan.visual_occlusion_search ? "VISUAL_OCCLUSION" :
        metrics.raw_score < config_.weak_score ? "SCORE_FLOOR" : "GEOMETRY";
    if (geometry_failure) {
      output.unknown_geometry_reason = geometry_failure;
      output.unknown_geometry_reference = current_bbox_;
    }
    clear_unknown_grace();
    return RecentDisposition::kSearch;
  }

  if (config_.unknown_suspect_min_failed_metrics >= 2) {
    output.unknown_response_vote_enabled = true;
    output.unknown_absolute_failure_mask =
        (metrics.raw_score < config_.reliable_score ? 1 : 0) |
        (metrics.psr < config_.reliable_psr ? 2 : 0) |
        (metrics.apce < config_.reliable_apce ? 4 : 0) |
        (metrics.peak_margin < config_.reliable_peak_margin ? 8 : 0);
    const bool long_dual_drop = response_baseline_.sustained_dual_drop(metrics);
    output.unknown_relative_failure_mask =
        (response.psr_drop || long_dual_drop ? 2 : 0) |
        (response.apce_drop || long_dual_drop ? 4 : 0) |
        (response.peak_margin_drop ? 8 : 0);
    const int failures = output.unknown_absolute_failure_mask |
                         output.unknown_relative_failure_mask;
    for (int bit = 1; bit <= 8; bit <<= 1)
      output.unknown_failed_metric_count += (failures & bit) != 0;
    // Entry only: an existing grace episode still needs its timed recovery.
    // Absolute and relative failures of the same metric contribute one vote.
    if (!unknown_grace_since_ms_ &&
        output.unknown_failed_metric_count < config_.unknown_suspect_min_failed_metrics) {
      output.unknown_learning_paused = output.unknown_failed_metric_count > 0;
      clear_suspicion();
      return RecentDisposition::kDirect;
    }
  }
  const RecentDisposition ordinary = assess_recent(plan, recent, response, output);
  const bool strict_reliable = recent.quality == QualityLevel::kReliable &&
      !response.psr_drop && !response.apce_drop &&
      !response.peak_margin_drop &&
      !response_baseline_.sustained_dual_drop(metrics) &&
      (!response.reference ||
       metrics.psr >= response.reference->psr *
           (1.0F - 0.5F * config_.response_psr_drop_ratio) ||
       metrics.apce >= response.reference->apce *
           (1.0F - 0.5F * config_.response_apce_drop_ratio));
  if (!unknown_grace_since_ms_) {
    if (ordinary == RecentDisposition::kDirect &&
        !output.unknown_response_vote_enabled) return ordinary;
    unknown_grace_since_ms_ = plan.timestamp_ms;
  }
  output.unknown_grace_age_ms = plan.timestamp_ms - *unknown_grace_since_ms_;
  // The other response measures and box continuity corroborate an isolated
  // peak-margin fluctuation. A second reliable head may veto disagreement;
  // a reused Recent head does not provide independent identity evidence.
  const bool safe_conflict = plan.unknown_appearance_mismatch ||
      (safe && safe->quality == QualityLevel::kReliable &&
       bbox_iou(safe->observation.bbox, observation.bbox) <
           config_.template_agreement_iou);
  // Recovery uses the same DISTINCT metric vote as entry, with the existing
  // continuous recovery duration. Any failed metric still prohibits learning.
  const bool reliable = output.unknown_response_vote_enabled
      ? output.unknown_failed_metric_count <
            config_.unknown_suspect_min_failed_metrics && !safe_conflict
      : strict_reliable && !plan.unknown_appearance_mismatch;
  // Search location evidence is separate from reliable response evidence.
  // Hard gates above already passed; require continuous geometric agreement,
  // but do not require recovery-level scores merely to choose where to search.
  if (output.unknown_response_vote_enabled && !safe_conflict) {
    const bool continues = unknown_search_trace_ &&
        plan.timestamp_ms - unknown_search_trace_->last_ms <= config_.motion_max_dt_ms &&
        bbox_iou(unknown_search_trace_->bbox, observation.bbox) >=
            config_.template_agreement_iou;
    if (!continues) {
      unknown_search_trace_ = UnknownGraceTrace{observation.bbox,
          plan.timestamp_ms, plan.timestamp_ms, 0, 0};
    }
    unknown_search_trace_->bbox = observation.bbox;
    unknown_search_trace_->last_ms = plan.timestamp_ms;
    ++unknown_search_trace_->frames;
  } else {
    unknown_search_trace_.reset();
  }
  const bool stable_response =
      metrics.raw_score >= config_.reliable_score &&
      metrics.psr >= config_.reliable_psr &&
      metrics.apce >= config_.reliable_apce &&
      metrics.peak_margin >= config_.weak_peak_margin &&
      !response.psr_drop && !response.apce_drop && !safe_conflict &&
      !response_baseline_.sustained_dual_drop(metrics);
  if (stable_response) {
    const bool continues = unknown_grace_trace_ &&
        plan.timestamp_ms - unknown_grace_trace_->last_ms <= config_.motion_max_dt_ms &&
        bbox_iou(unknown_grace_trace_->bbox, observation.bbox) >=
            config_.template_agreement_iou;
    if (!continues) {
      unknown_grace_trace_ = UnknownGraceTrace{observation.bbox,
          plan.timestamp_ms, plan.timestamp_ms, 0, 0};
    }
    unknown_grace_trace_->bbox = observation.bbox;
    unknown_grace_trace_->last_ms = plan.timestamp_ms;
    ++unknown_grace_trace_->frames;
    if (metrics.peak_margin >= config_.reliable_peak_margin &&
        !response.peak_margin_drop) {
      ++unknown_grace_trace_->peak_clean_frames;
    }
  } else if (output.unknown_grace_age_ms < config_.unknown_response_grace_ms) {
    unknown_grace_trace_.reset();
  }
  if (unknown_grace_trace_) {
    output.unknown_grace_stable_ms =
        unknown_grace_trace_->last_ms - unknown_grace_trace_->since_ms;
    output.unknown_grace_peak_clean_frames =
        unknown_grace_trace_->peak_clean_frames;
  }
  if (reliable) {
    if (!unknown_grace_reliable_since_ms_)
      unknown_grace_reliable_since_ms_ = plan.timestamp_ms;
    output.unknown_grace_reliable_ms =
        plan.timestamp_ms - *unknown_grace_reliable_since_ms_;
    if (output.unknown_grace_reliable_ms >= config_.unknown_response_recovery_ms) {
      output.unknown_grace_exit_reason = output.unknown_response_vote_enabled
          ? (config_.unknown_suspect_min_failed_metrics == 3
                 ? "RECOVERED_THREE_METRIC" : "RECOVERED_TWO_METRIC")
          : "RECOVERED";
      output.unknown_learning_paused = output.unknown_response_vote_enabled &&
          output.unknown_failed_metric_count > 0;
      clear_unknown_grace();
      clear_suspicion();
      return RecentDisposition::kDirect;
    }
  } else {
    unknown_grace_reliable_since_ms_.reset();
  }
  // One weak peak-margin sample no longer erases a sustained, spatially
  // coherent run. Require two separate clean-margin frames before trusting
  // the alternative recovery path; all ordinary hard gates remain active.
  if (!output.unknown_response_vote_enabled &&
      config_.unknown_response_stable_recovery_ms > 0 && stable_response &&
      recent.quality == QualityLevel::kReliable && unknown_grace_trace_ &&
      unknown_grace_trace_->frames >= 3 &&
      output.unknown_grace_stable_ms >=
          config_.unknown_response_stable_recovery_ms &&
      unknown_grace_trace_->peak_clean_frames >= 2) {
    output.unknown_grace_exit_reason = "RECOVERED_STABLE_RESPONSE";
    clear_unknown_grace();
    clear_suspicion();
    return RecentDisposition::kDirect;
  }
  // Keep the next frame in the ordinary tracking path, even if assess_recent
  // rejected multiple response metrics immediately.
  if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
  if (output.unknown_grace_age_ms >= config_.unknown_response_grace_ms) {
    output.unknown_grace_exit_reason = "TIMEOUT";
    return RecentDisposition::kSearch;
  }
  output.unknown_grace_active = true;
  unknown_grace_bbox_ = observation.bbox;
  return RecentDisposition::kTentative;
}

BBox LongTermController::bound_recent_scale(const BBox& bbox,
                                           std::int64_t timestamp_ms) const {
  const float dt = trusted_elapsed_seconds(timestamp_ms);
  const float step = std::min(config_.max_accepted_scale_step_ratio,
                              config_.motion_scale_rate_limit_per_s * dt);
  const BBox bounded = constrain_tracker_observation_dimensions(
      bbox, current_bbox_, frame_size_);
  return constrain_bbox_dimensions(
      bounded, current_bbox_, std::max(0.5F, 1.0F - step), 1.0F + step,
      frame_size_.width, frame_size_.height);
}

BBox LongTermController::constrain_tentative_control(
    const BBox& observation, std::int64_t timestamp_ms) const {
  const auto previous = tentative_control_.value_or(
      TentativeControl{current_bbox_, last_trusted_timestamp_ms_});
  const double seconds = static_cast<double>(std::min(
      timestamp_ms - previous.timestamp_ms, config_.motion_max_dt_ms)) / 1000.0;
  const double step = std::min(
      static_cast<double>(config_.max_accepted_scale_step_ratio),
      config_.motion_scale_rate_limit_per_s * seconds);
  const double minimum_width = previous.bbox.width * std::max(0.5, 1.0 - step);
  const double minimum_height = previous.bbox.height * std::max(0.5, 1.0 - step);
  const double previous_x = previous.bbox.x + 0.5 * previous.bbox.width;
  const double previous_y = previous.bbox.y + 0.5 * previous.bbox.height;
  double dx = observation.x + 0.5 * observation.width - previous_x;
  double dy = observation.y + 0.5 * observation.height - previous_y;
  const double diagonal = std::hypot(frame_size_.width, frame_size_.height);
  const double speed_limit =
      config_.motion_max_speed_diagonals_per_s * diagonal * seconds;
  const double correction_ratio = config_.accepted_center_max_correction_ratio;
  double center_limit = speed_limit;
  if (correction_ratio > 0.0) {
    // Any feasible final size is at least this large, including at the edge.
    center_limit = std::min(center_limit,
                            correction_ratio * std::sqrt(minimum_width * minimum_height));
  }
  const double distance = std::hypot(dx, dy);
  if (distance > center_limit) {
    dx *= center_limit / distance;
    dy *= center_limit / distance;
  }

  // This rectangle contains the preceding center, so projecting onto it
  // cannot increase the displacement. Fit the dimensions at that center.
  const double x = std::clamp(previous_x + dx, 0.5 * minimum_width,
                              frame_size_.width - 0.5 * minimum_width);
  const double y = std::clamp(previous_y + dy, 0.5 * minimum_height,
                              frame_size_.height - 0.5 * minimum_height);
  const double available_width = 2.0 * std::min(x, frame_size_.width - x);
  const double available_height = 2.0 * std::min(y, frame_size_.height - y);
  const double maximum_width = previous.bbox.width * (1.0 + step);
  const double maximum_height = previous.bbox.height * (1.0 + step);
  const auto bounded = constrain_tracker_observation_dimensions(
      observation, current_bbox_, frame_size_);
  const auto fit_dimension = [](float observed, double minimum, double maximum,
                                double available) {
    const double upper = std::max(minimum, std::min(maximum, available));
    float size = static_cast<float>(
        std::clamp(static_cast<double>(observed), minimum, upper));
    if (size < minimum) size = std::nextafter(size, std::numeric_limits<float>::infinity());
    if (size > upper) size = std::nextafter(size, 0.0F);
    return size;
  };
  const float width = fit_dimension(bounded.width, minimum_width, maximum_width,
                                    available_width);
  const float height = fit_dimension(bounded.height, minimum_height, maximum_height,
                                     available_height);
  const BBox result = centered_box(static_cast<float>(x), static_cast<float>(y),
                                   BBox{0.0F, 0.0F, width, height}, frame_size_);
  const double emitted_distance = std::hypot(
      result.x + 0.5 * result.width - previous_x,
      result.y + 0.5 * result.height - previous_y);
  // A float conversion or the final frame clip can move the center or size.
  // Keep the preceding box if the emitted geometry cannot satisfy the limits.
  if (emitted_distance > speed_limit ||
      (correction_ratio > 0.0 &&
       emitted_distance > correction_ratio * std::sqrt(
           static_cast<double>(result.width) * result.height)) ||
      result.width < minimum_width || result.width > maximum_width ||
      result.height < minimum_height || result.height > maximum_height) {
    return previous.bbox;
  }
  return result;
}

bool LongTermController::trusted_box_at_boundary() const {
  return touches_image_boundary(current_bbox_, frame_size_);
}

// A newly cut template can lose peak separation near a road sign while
// both heads agree on the original target. Keep the committed head only
// when it remains reliable. This cannot establish a new hit.
bool LongTermController::can_discard_passage_trial(
    const SearchPlan& plan, const EvaluatedObservation& recent,
    const EvaluatedObservation& staged, const ControllerOutput& output) const {
  if (!vehicle_passage_start_ || recovery_rollback_.empty() ||
      recovery_rollback_.front().loss_start_ms != vehicle_passage_start_ ||
      plan.timestamp_ms - *vehicle_passage_start_ > config_.motion_search_confidence_ms ||
      plan.vehicle_history_interrupted || plan.camera_motion_applied ||
      plan.vehicle_trial_veto || plan.detector_same_class_ambiguous ||
      plan.vehicle_appearance_mismatch || plan.visual_occlusion_search ||
      motion_freeze_since_ms_ || rollback_pending_ ||
      probation_reliable_frames_ < std::max(2, config_.recent_probation_frames - 1))
    return false;
  const auto& a = recent.observation;
  const auto& b = staged.observation;
  return recent.quality == QualityLevel::kReliable && staged.quality == QualityLevel::kWeak &&
      !a.appearance_unconfirmed && !b.appearance_unconfirmed && !a.edge_clip && !b.edge_clip &&
      !output.recovery_probation_geometry_conflict && output.template_iou >= .80F &&
      bbox_iou(a.bbox, plan.motion_predicted_bbox) >= .65F &&
      a.metrics.peak_margin >= std::max(.08F, config_.reliable_peak_margin) &&
      b.metrics.peak_margin >= config_.weak_peak_margin &&
      b.metrics.peak_margin < config_.reliable_peak_margin &&
      b.metrics.raw_score >= config_.reliable_score && b.metrics.psr >= config_.reliable_psr &&
      b.metrics.apce >= config_.reliable_apce;
}

// A response arriving just before expiry cannot wait in the candidate table
// for the next frame. It may guide this frame's crop, never grant a hit.
bool LongTermController::can_probe_vehicle_return(const SearchPlan& plan, bool contrast) const {
  if (!config_.road3_vehicle_return_probe ||
      !config_.vehicle_passage_enabled(target_class_.target_class_id) ||
      !(contrast || plan.vehicle_wide_context || target_class_.class_only_match) ||
      !uses_unified_recovery() || !search_reacquisition_eligible(plan.timestamp_ms) ||
      plan.tracking_phase != TrackingPhase::kSearching || !plan.motion_prediction_confident ||
      plan.vehicle_history_interrupted || plan.vehicle_camera_input || plan.camera_motion_applied ||
      plan.visual_occlusion_search || plan.tentative_visual_crop || plan.recovery_motion_audit ||
      recovery_probation_ || recent_probation_ || plan.detector_request ||
      !last_detector_request_motion_bbox_ || !last_detector_request_ms_ ||
      !last_detector_request_frame_ || last_consumed_detector_frame_ == last_detector_request_frame_ ||
      plan.frame_id != last_frame_id_ + 1 || plan.timestamp_ms <= last_timestamp_ms_ ||
      *last_detector_request_ms_ > last_timestamp_ms_ ||
      *last_detector_request_frame_ > last_frame_id_) return false;
  const auto age = plan.timestamp_ms - *last_detector_request_ms_;
  const auto interval = plan.timestamp_ms - last_timestamp_ms_;
  return interval <= config_.motion_max_dt_ms && age <= config_.detector_stale_ms &&
         ((contrast && config_.road3_vehicle_contrast_probe) ||
          config_.detector_stale_ms - age < interval);
}

// A new detection may have returned after an unrelated probe was chosen.
// Match the precise cropped region to the admitted detector and both raw
// tracker outputs. The existing staged verifier applies all ordinary gates.
std::optional<RecoveryCandidateKey> LongTermController::vehicle_return_key(
    const SearchPlan& plan, const EvaluatedObservation& recent, const EvaluatedObservation& safe,
    const ControllerOutput& output) const {
  if (!config_.road3_vehicle_return_probe || !target_class_.class_only_match ||
      !config_.vehicle_passage_enabled(target_class_.target_class_id) ||
      !plan.vehicle_return_crop || plan.recovery_motion_audit || !plan.motion_prediction_confident ||
      output.detector_status != DetectorBatchStatus::kAccepted ||
      !last_detector_request_frame_ || !last_detector_request_ms_ ||
      last_consumed_detector_frame_ != last_detector_request_frame_ ||
      !recent.observation.decoded_bbox || !safe.observation.decoded_bbox) return std::nullopt;
  const auto key = recovery_candidates_.unique_detector_agreement(
      *recent.observation.decoded_bbox, *safe.observation.decoded_bbox);
  const auto* candidate = key ? recovery_candidates_.find(*key) : nullptr;
  if (!candidate || candidate->subtarget_carrier) return std::nullopt;
  const auto& detector = candidate->from(RecoveryCandidateSource::kDetector);
  // The table records admission frame and original observation time.
  if (!detector || detector->detector_tier != 2 || detector->frame_id != plan.frame_id ||
      detector->timestamp_ms != *last_detector_request_ms_ ||
      detector->detector_class_id != target_class_.target_class_id ||
      bbox_iou(*plan.vehicle_return_crop, detector->bbox) < .999F) return std::nullopt;
  return key;
}

bool LongTermController::following_passage(
    const SearchPlan& plan, std::int64_t max_age_ms) const {
  return vehicle_passage_start_ && vehicle_passage_start_ == loss_start_ms_ &&
      plan.motion_prediction_confident && !plan.camera_motion_applied &&
      !plan.vehicle_history_interrupted && plan.motion_search_age_ms >= 0 &&
      plan.motion_search_age_ms <= max_age_ms;
}

std::optional<MotionSnapshot> LongTermController::vehicle_passage(
    const SearchPlan& plan, const TrackerObservation& recent,
    const ControllerOutput& output, bool& rear_motion, bool& transverse,
    bool& entry) {
  if (!uses_unified_recovery() || motion_search_active_ || motion_freeze_since_ms_ ||
      shadow_motion_ || plan.camera_motion_applied || plan.vehicle_history_interrupted ||
      plan.visual_occlusion_search || recent_probation_ || recovery_probation_ ||
      plan.tracking_phase != TrackingPhase::kTracking || recent.edge_clip ||
      !recent.decoded_bbox || !output.response_psr_relative_delta ||
      !output.response_apce_relative_delta ||
      touches_image_boundary(*recent.decoded_bbox, frame_size_)) return std::nullopt;
  const float psr = *output.response_psr_relative_delta;
  const float apce = *output.response_apce_relative_delta;
  // Unknown elongated ROIs can supply geometry only. Do not borrow a
  // vehicle class, colour match, detector recovery or control permission.
  const bool unclassified = !config_.vehicle_passage_enabled(target_class_.target_class_id);
  // A user box retained for class-only association can expose the
  // trailing end more reliably than an old diagonal extrapolation.
  const bool entry_enabled = config_.road3_vehicle_occlusion_trend &&
      config_.road3_vehicle_entry_guard && !unclassified && !plan.vehicle_camera_input;
  const bool prefer_rear = entry_enabled && target_class_.class_only_match;
  const auto occluded = [&]() -> std::optional<MotionSnapshot> {
    if (!config_.road3_vehicle_occlusion_trend || plan.vehicle_camera_input ||
        (unclassified && !plan.unclassified_long_roi)) return std::nullopt;
    auto fit = vehicle_history_.occluded_trend(
        plan.timestamp_ms, *recent.decoded_bbox, psr, apce, plan.vehicle_appearance_mismatch,
        unclassified, config_.road3_vehicle_long_return && config_.road3_vehicle_long_body,
        config_.road3_vehicle_contraction_guard);
    if (!fit || touches_image_boundary(fit->bbox, frame_size_) || !fit->velocity_evidence_timestamp_ms ||
        plan.timestamp_ms - *fit->velocity_evidence_timestamp_ms > config_.motion_search_confidence_ms)
      return std::nullopt;
    // Freeze the pre-occlusion size and narrow the first search. Both
    // actions remain subject to the normal staged verification.
    rear_motion = transverse = true;
    return fit;
  };
  if (!prefer_rear) {
    if (auto fit = occluded()) return fit;
  }
  if (unclassified) return std::nullopt;
  if (entry_enabled && plan.vehicle_entry) {
    if (auto fit = vehicle_history_.entering(plan.timestamp_ms, *recent.decoded_bbox,
                                            psr, apce, *plan.vehicle_entry)) {
      if (!touches_image_boundary(fit->bbox, frame_size_) &&
          plan.timestamp_ms - *fit->velocity_evidence_timestamp_ms <= config_.motion_search_confidence_ms) {
        entry = rear_motion = transverse = true;
        return fit;
      }
    }
  }
  auto passage = vehicle_history_.passage(
      plan.timestamp_ms, *recent.decoded_bbox, psr, apce, plan.vehicle_appearance_mismatch);
  if (!plan.vehicle_appearance_mismatch && psr > -.15F && apce > -.10F) {
    if (const auto trend = vehicle_history_.trend(plan.timestamp_ms)) {
      vehicle_clean_trend_ = trend;
      vehicle_trend_ms_ = plan.timestamp_ms;
    }
  } else if (!passage && plan.vehicle_appearance_mismatch && vehicle_clean_trend_ &&
             psr < -.20F && apce < -.15F &&
             output.response_peak_margin_absolute_delta.value_or(0) < -.15F &&
             plan.timestamp_ms - vehicle_trend_ms_ <= 650) {
    // A different vehicle may take over gradually. Reuse the most recent
    // clean fit only while it still overlaps the last accepted location.
    passage = vehicle_clean_trend_;
    const float dt = (plan.timestamp_ms - vehicle_trend_ms_) * .001F;
    passage->bbox.x += passage->velocity_x * dt;
    passage->bbox.y += passage->velocity_y * dt;
    if (bbox_iou(passage->bbox, current_bbox_) < .25F) passage.reset();
  }
  if (config_.road3_vehicle_return_probe && target_class_.class_only_match &&
      !plan.vehicle_camera_input && !plan.vehicle_appearance_mismatch &&
      plan.motion_predicted_bbox.width > 1.45F * initial_bbox_.width &&
      std::abs(plan.motion_velocity_x) > 1.3F * plan.motion_predicted_bbox.width &&
      std::abs(plan.motion_velocity_y) < .55F * std::abs(plan.motion_velocity_x)) {
    // A broadening side view can briefly weaken the peak before any
    // occlusion. Do not freeze that early velocity as the whole search.
    const auto& raw = *recent.decoded_bbox;
    const auto& pred = plan.motion_predicted_bbox;
    if (passage && raw.height >= .98F * pred.height && (psr > -.20F || apce > -.15F))
      passage.reset();
    if (psr < -.20F && apce < -.18F && raw.height < .98F * pred.height &&
        (raw.width * pred.height > 1.08F * raw.height * pred.width ||
         (psr < -.30F && apce < -.25F))) {
      if (auto fit = vehicle_history_.trailing_edge(plan.timestamp_ms, raw, plan.motion_velocity_x)) {
        passage = fit;
      }
    }
  }
  // Prefer the fit using the visible rear over extrapolating an older
  // diagonal path towards a parallel neighbour.
  if (prefer_rear && !passage) {
    if (auto fit = occluded()) return fit;
  }
  if (!passage && config_.road3_vehicle_crossing_guard && !plan.vehicle_camera_input &&
      !plan.vehicle_appearance_mismatch && psr < -.20F && apce < -.20F) {
    // Both vehicles may score well. A sudden jump *across* a stable
    // direction of travel can indicate a response on the next lane.
    const auto& predicted = plan.motion_predicted_bbox;
    const auto trend = vehicle_history_.trend(plan.timestamp_ms);
    if (trend && bbox_iou(trend->bbox, predicted) > .55F &&
        crosses_vehicle_path(*recent.decoded_bbox, predicted, trend->velocity_x,
                             trend->velocity_y, .70F)) {
      passage = trend;
      transverse = true;
    }
  }
  if (!passage && config_.road3_vehicle_lane_guard && plan.vehicle_lane_risk &&
      !plan.vehicle_camera_input && psr < -.13F && apce < -.11F) {
    if (const auto fit = vehicle_history_.trend(plan.timestamp_ms)) {
      const auto& b = fit->bbox;
      const auto& raw = *recent.decoded_bbox;
      const float u = std::abs(fit->velocity_x);
      if (b.width > 1.10F * initial_bbox_.width && u > 2.7F * b.width &&
          std::abs(fit->velocity_y) < .25F * u && raw.width < .90F * b.width &&
          raw.height > b.height && raw.height < 1.4F * b.height &&
          bbox_iou(b, raw) > .38F)
        passage = fit;
    }
  }
  if (!passage && config_.road3_vehicle_overlap_guard && config_.road3_vehicle_lane_guard &&
      plan.vehicle_lane_risk && !plan.vehicle_camera_input)
    passage = vehicle_history_.overlapping(plan.timestamp_ms, *recent.decoded_bbox, initial_bbox_);
  if (!passage && config_.road3_vehicle_extent_motion && !plan.vehicle_camera_input &&
      initial_bbox_.width > 1.45F * initial_bbox_.height) {
    using Policy = VehicleMotionHistory::ExtentPolicy;
    const auto policy = !config_.road3_vehicle_long_body ? Policy::kOriginal
        : plan.vehicle_wide_context ? Policy::kWide : Policy::kTimed;
    passage = vehicle_history_.shortening(plan.timestamp_ms, *recent.decoded_bbox, apce, policy);
    rear_motion = passage.has_value();
  }
  if (passage && (touches_image_boundary(passage->bbox, frame_size_) ||
                  !passage->velocity_evidence_timestamp_ms ||
                  plan.timestamp_ms - *passage->velocity_evidence_timestamp_ms >
                      config_.motion_search_confidence_ms))
    return std::nullopt;
  return passage;
}

// A high score can persist on a textured strip. Compare the decoder extent
// before smoothing against three adjacent samples, including tentative ones.
// These samples never become trusted motion or template measurements.
bool LongTermController::vehicle_fragment(const SearchPlan& plan,
                                         const TrackerObservation& recent,
                                         const ResponseReference& reference) {
  auto& history = vehicle_extent_;
  if (plan.frame_id != last_frame_id_ + 1 ||
      plan.timestamp_ms - last_timestamp_ms_ > config_.motion_max_dt_ms)
    history = {};
  const auto& b = *recent.decoded_bbox;
  if (!finite_bbox(b) || b.width <= 0 || b.height <= 0 ||
      b.x <= 2 || b.y <= 2 || b.x + b.width >= frame_size_.width - 2 ||
      b.y + b.height >= frame_size_.height - 2) {
    history = {};
    return false;
  }
  const auto& m = recent.metrics;
  const bool peak_drop = m.peak_margin + .05F < reference.peak_margin;
  bool fragment = false;
  if (history.count == history.previous.size()) {
    float narrow = b.width, wide = b.width;
    for (const auto& prev : history.previous) {
      narrow = std::min(narrow, prev.width);
      wide = std::max(wide, prev.width);
    }
    const bool shrinking_strip = m.raw_score >= .99F && peak_drop && history.last_peak_drop &&
        reference.apce > 0 && m.apce >= .99F * reference.apce &&
        b.height < .90F * plan.motion_predicted_bbox.height &&
        b.height < .90F * history.previous.front().height && wide < 1.05F * narrow;
    // During an existing motion freeze the response can spread along the
    // occluder. Guard against a sustained aspect collapse even if detector
    // corroboration would otherwise permit the fragment to reanchor.
    const auto& predicted = plan.motion_predicted_bbox;
    const auto flattened = [&](const BBox& box) {
      return box.height < .65F * predicted.height && box.width > 1.10F * predicted.width;
    };
    const bool spreading_strip = motion_freeze_since_ms_ && motion_frozen_response_reference_ &&
        m.peak_margin < .5F * motion_frozen_response_reference_->peak_margin &&
        flattened(b) && flattened(history.previous.back());
    fragment = shrinking_strip || spreading_strip;
    std::rotate(history.previous.begin(), history.previous.begin() + 1,
                history.previous.end());
    --history.count;
  }
  history.previous[history.count++] = b;
  history.last_peak_drop = peak_drop;
  return fragment;
}

void LongTermController::publish_tentative(
    const SearchPlan& plan, const EvaluatedObservation& recent,
    ControllerOutput& output, bool corroborated_visual_crop,
    bool paired_extent_verified, bool paired_tracklet_crop,
    bool paired_strong_verified,
    std::optional<BBox> paired_decoded_crop) {
  // A provisional response breaks the run of trusted frames needed before
  // extracting a new recent template, even when it never starts full search.
  stable_frames_ = 0;
  motion_risk_streak_ = 0;
  motion_response_drop_since_ms_.reset();
  motion_recent_residuals_.clear();
  motion_clean_since_ms_.reset();
  if (!shadow_motion_) {
    shadow_motion_.emplace(std::move(motion_));
    motion_ = prediction_checkpoint_.value().motion;
  }
  // No new accepted measurement supports continued acceleration or scale
  // growth. Keep the trusted checkpoint untouched while the provisional
  // predictor coasts at constant translation velocity.
  shadow_motion_->freeze_open_loop_dynamics();
  response_baseline_.freeze();

  const auto& bbox = recent.observation.bbox;
  output.selected_template = recent.observation.template_kind;
  output.selected_observation_bbox = bbox;
  output.selected_metrics = recent.observation.metrics;
  output.quality = recent.quality;
  output.normalized_center_residual = recent.center_residual;
  output.area_log_change = recent.area_log_change;
  output.aspect_log_change = recent.aspect_log_change;
  output.tracking_bbox = bbox;
  output.control_bbox = constrain_tentative_control(bbox, plan.timestamp_ms);
  const bool continues_episode = tentative_control_ &&
      tentative_control_->frame_id + 1 == plan.frame_id &&
      plan.timestamp_ms - tentative_control_->timestamp_ms <= config_.motion_max_dt_ms;
  const auto& crop_reference = continues_episode && tentative_control_->crop_eligible
      ? tentative_control_->observation_bbox : current_bbox_;
  const bool response_continuity_crop =
      config_.recognized_response_continuity_grace_enabled &&
      recent.observation.template_kind == TemplateKind::kRecent &&
      (std::string(output.motion_gate_reason) == "RESPONSE_CONTINUITY_GRACE" ||
       (continues_episode && tentative_control_->response_continuity_crop &&
        bbox_iou(tentative_control_->observation_bbox, bbox) >= 0.60F));
  const bool crop_eligible = !recent_probation_ &&
      (recent.observation.template_kind == TemplateKind::kRecent ||
       (corroborated_visual_crop &&
        recent.observation.template_kind == TemplateKind::kSafe)) &&
      (recent.quality == QualityLevel::kReliable ||
       corroborated_visual_crop ||
       response_continuity_crop ||
       (plan.suspected_detector_guard && recent.center_gate &&
        recent.area_gate && recent.aspect_gate)) &&
      (recovery_candidates_.temporally_consistent(crop_reference, bbox) ||
       paired_extent_verified || paired_tracklet_crop ||
       response_continuity_crop);
  std::vector<TentativeMotionSample> motion_trace;
  if (continues_episode) motion_trace = tentative_control_->motion_trace;
  motion_trace.erase(motion_trace.begin(), std::find_if(
      motion_trace.begin(), motion_trace.end(), [&](const TentativeMotionSample& sample) {
        return plan.timestamp_ms - sample.timestamp_ms <= config_.suspicion_enter_ms;
      }));
  motion_trace.push_back({bbox, plan.motion_predicted_bbox, plan.timestamp_ms});
  const std::size_t decoded_streak = paired_decoded_crop
      ? 1 + (continues_episode && tentative_control_->paired_decoded_crop &&
             bbox_iou(*tentative_control_->paired_decoded_crop,
                      *paired_decoded_crop) >= 0.50F
             ? tentative_control_->paired_decoded_streak : 0)
      : 0;
  const auto& metrics = recent.observation.metrics;
  const bool recovery_response = response_continuity_crop &&
      recent.quality != QualityLevel::kRejected &&
      metrics.raw_score >= config_.weak_score &&
      metrics.psr >= config_.weak_psr &&
      metrics.apce >= config_.reliable_apce &&
      metrics.peak_margin >= config_.weak_peak_margin;
  const std::size_t recovery_streak = recovery_response
      ? 1 + (continues_episode && tentative_control_->response_continuity_crop
                 ? tentative_control_->response_continuity_recovery_streak : 0)
      : 0;
  tentative_control_ = TentativeControl{output.control_bbox, plan.timestamp_ms,
                                        bbox, plan.frame_id, std::move(motion_trace),
                                        crop_eligible, paired_extent_verified,
                                        paired_strong_verified
                                            ? 1 + (continues_episode
                                                ? tentative_control_->paired_strong_streak : 0)
                                            : 0,
                                        paired_decoded_crop, decoded_streak,
                                        response_continuity_crop, recovery_streak};
  output.display_bbox = stabilize_accepted_center(
      plan, bbox, output.control_bbox, false, output);
  output.bbox = output.display_bbox;
  output.observation_present = true;
  output.control_valid = config_.motion_search_enabled ||
                         trusted_control_live(plan.timestamp_ms);
  if ((config_.road3_vehicle_occlusion_guard &&
       config_.staged_vehicle(target_class_.target_class_id)) ||
      response_continuity_crop || recent.observation.appearance_unconfirmed ||
      std::string(output.motion_gate_reason) == "ADJACENT_SHAPE_HOLD")
    output.control_valid = false;
  mode_ = mode_for_timestamp(plan.timestamp_ms);
  output.mode = mode_;
  if (recent_probation_ && !recovery_probation_) {
    output.template_action = TemplateAction::kRollbackRecent;
  }
}

bool LongTermController::add_confirmation(std::uint64_t frame_id,
                                          const BBox& bbox) {
  confirmations_.push_back(Confirmation{frame_id, bbox});
  while (!confirmations_.empty() &&
         frame_id - confirmations_.front().frame_id >=
             static_cast<std::uint64_t>(config_.confirmation_window)) {
    confirmations_.pop_front();
  }
  int consistent = 0;
  for (const Confirmation& candidate : confirmations_) {
    const bool spatially_consistent =
        bbox_iou(candidate.bbox, bbox) >= config_.template_agreement_iou ||
        normalized_center_distance(candidate.bbox, bbox) <= 0.5F;
    const bool shape_consistent =
        area_log_delta(candidate.bbox, bbox) <= config_.max_area_log_change &&
        aspect_log_delta(candidate.bbox, bbox) <= config_.max_aspect_log_change;
    if (spatially_consistent && shape_consistent) ++consistent;
  }
  return consistent >= config_.confirmation_required;
}

bool LongTermController::uses_unified_recovery() const noexcept {
  return config_.motion_search_enabled || recent_safe_observations_;
}

bool LongTermController::search_reacquisition_eligible(
    std::int64_t timestamp_ms) const noexcept {
  if (!loss_start_ms_ || rollback_pending_) return false;
  const auto waiting_since = std::min(
      *loss_start_ms_, unaccepted_since_ms_.value_or(*loss_start_ms_));
  return timestamp_ms - waiting_since >= config_.search_reacquisition_min_age_ms;
}

void LongTermController::invalidate_unified_recovery() noexcept {
  recovery_candidates_.clear();
  early_verification_.reset();
  recovery_motion_audited_candidate_.reset();
  ++detector_eligibility_generation_;
  last_detector_request_frame_.reset();
  last_detector_request_motion_bbox_.reset();
  last_consumed_detector_frame_.reset();
}

void LongTermController::cancel_probation() noexcept {
  if (!recent_probation_) return;
  rollback_pending_ = true;
  resume_search_after_rollback_ = recovery_probation_;
  recent_probation_ = false;
  recovery_probation_ = false;
  weak_vehicle_probation_ = false;
  weak_vehicle_split_frames_ = 0;
  trial_trim_direction_ = trial_consistent_frames_ = trial_offset_axis_ = 0;
  probation_reliable_frames_ = 0;
  stable_frames_ = 0;
}

SearchHint LongTermController::search_hint_for(
    const RecoveryCandidate& candidate) const {
  const auto& evidence = candidate.preferred_evidence();
  const auto& first_hit = candidate.verifications[0]
      ? candidate.verifications[0] : candidate.verifications[1];
  SearchHint hint;
  hint.candidate_id = candidate.key.id;
  hint.source_frame_id = evidence.frame_id;
  hint.source_timestamp_ms = evidence.timestamp_ms;
  hint.projected_bbox = evidence.bbox;
  hint.generation = candidate.key.generation;
  hint.first_hit_frame = first_hit ? first_hit->frame_id : 0;
  hint.confirmation_count = candidate.hits();
  return hint;
}

std::optional<LongTermController::EvaluatedObservation>
LongTermController::confirm_recovery_candidate(
    const SearchPlan& plan,
    const std::optional<EvaluatedObservation>& recent,
    const std::optional<EvaluatedObservation>& safe,
    ControllerOutput& output) {
  if (config_.vehicle_passage_enabled(target_class_.target_class_id) &&
      plan.vehicle_appearance_mismatch) {
    early_verification_.reset();
    output.search_hint.reset();
    output.recovery_reason = "VEHICLE_APPEARANCE_MISMATCH";
    return std::nullopt;
  }
  if (plan.unknown_appearance_mismatch &&
      target_class_.status == TargetClassStatus::kUnknown) {
    // Neither alias may advance confirmation or keep the next crop
    // locked on a contradictory candidate.
    recovery_candidates_.clear();
    early_verification_.reset();
    output.search_hint.reset();
    output.recovery_reason = "UNKNOWN_APPEARANCE_MISMATCH";
    return std::nullopt;
  }
  if (search_reacquisition_eligible(plan.timestamp_ms)) {
    early_verification_.reset();
    if (plan.vehicle_return_crop && recent && safe) {
      if (const auto key = vehicle_return_key(plan, *recent, *safe, output)) {
        auto aligned = plan;
        aligned.recovery_probe = key;
        aligned.hypothesis_source = HypothesisSource::kDetector;
        aligned.predicted_bbox = *plan.vehicle_return_crop;
        aligned.search_scale = 1.F;
        output.vehicle_return_aligned = true;
        return verify_recovery_candidate(recovery_candidates_, aligned, recent, safe, output);
      }
    }
    return verify_recovery_candidate(recovery_candidates_, plan, recent, safe, output);
  }

  // Keep unconfirmed early hits out of normal probe selection and the
  // regular confirmation window. Only a complete, consecutive verification
  // of the same still-live detector proposal can end the wait.
  output.recovery_reason = "SEARCH_MIN_AGE";
  // Motion audit schedules a separate crop after a public hit. Private
  // hits cannot request that crop, so preserve the complete audit path.
  if (!config_.early_detector_validation_enabled || config_.recovery_motion_audit_enabled)
    return std::nullopt;
  auto previous = std::move(early_verification_);
  early_verification_.reset();
  if (!loss_start_ms_ || rollback_pending_ ||
      config_.detector_target_mode != DetectorTargetMode::kFullObject ||
      !target_class_.target_class_id || !config_.recovery_requires_detector_support ||
      !plan.recovery_probe || plan.recovery_probe->source != RecoveryCandidateSource::kDetector ||
      recovery_candidates_.size() != 1 || recovery_candidates_.conflicted() ||
      !recent || !safe) return std::nullopt;
  const auto start = std::min(*loss_start_ms_, unaccepted_since_ms_.value_or(*loss_start_ms_));
  const auto remaining = config_.search_reacquisition_min_age_ms - (plan.timestamp_ms - start);
  if (remaining > config_.detector_stale_ms) return std::nullopt;
  const auto* probe = recovery_candidates_.find(*plan.recovery_probe);
  if (!probe) return std::nullopt;
  const auto& evidence = probe->from(RecoveryCandidateSource::kDetector);
  if (!evidence || evidence->detector_class_id != target_class_.target_class_id ||
      plan.timestamp_ms < evidence->timestamp_ms ||
      plan.timestamp_ms - evidence->timestamp_ms > config_.detector_stale_ms) return std::nullopt;
  const auto agrees = [&](const EvaluatedObservation& result) {
    const auto& o = result.observation;
    return result.score_gate && bbox_iou(o.decoded_bbox.value_or(o.bbox), evidence->bbox)
        >= config_.detector_confirmation_iou;
  };
  if (!agrees(*recent) || !agrees(*safe)) return std::nullopt;

  if (previous && previous->frame_id + 1 == plan.frame_id &&
      previous->detector_frame_id == evidence->frame_id) {
    previous->candidates.expire(plan.frame_id, plan.timestamp_ms, detector_eligibility_generation_);
    if (previous->candidates.find(probe->key)) early_verification_ = std::move(previous);
  }
  if (!early_verification_)
    early_verification_ = EarlyVerification{recovery_candidates_, plan.frame_id, evidence->frame_id};
  early_verification_->frame_id = plan.frame_id;
  auto& trial = early_verification_->candidates;
  auto trial_output = output;
  auto result = verify_recovery_candidate(trial, plan, recent, safe, trial_output);
  if (trial_output.recovery_conflict || !trial_output.recovery_triad_focused ||
      trial_output.recovery_candidate_key != plan.recovery_probe ||
      trial_output.recovery_confirmation_hits == 0) {
    early_verification_.reset();
    return std::nullopt;
  }
  if (!result || !trial.triad_confirmed(probe->key)) return std::nullopt;
  recovery_candidates_ = std::move(trial);
  early_verification_.reset();
  output = std::move(trial_output);
  return result;
}

std::optional<LongTermController::EvaluatedObservation>
LongTermController::verify_recovery_candidate(
    RecoveryCandidateTable& candidates,
    const SearchPlan& plan,
    const std::optional<EvaluatedObservation>& recent,
    const std::optional<EvaluatedObservation>& safe,
    ControllerOutput& output) {
  const auto* planned_candidate = plan.recovery_probe
      ? candidates.find(*plan.recovery_probe) : nullptr;
  if (plan.recovery_probe && !planned_candidate) {
    if (output.search_hint) output.search_hint->rejection = SearchHintRejection::kExpired;
    output.recovery_reason = "PROBE_EXPIRED";
    return std::nullopt;
  }
  // A later association may reallocate the candidate table.
  std::optional<BBox> carrier;
  if (planned_candidate) carrier = planned_candidate->subtarget_carrier;
  const bool probe_verified = planned_candidate && planned_candidate->hits() > 0;
  const auto reliable_in_carrier = [&](const std::optional<EvaluatedObservation>& observation) {
    if (!carrier || !observation ||
        !contains_center(*carrier, observation->observation.bbox)) {
      return false;
    }
    if (observation->quality == QualityLevel::kReliable) return true;
    if (!observation->score_gate || !observation->area_gate || !observation->aspect_gate) {
      return false;
    }
    // Evaluate the same response and shape gates without letting the planned
    // part's center hide contradictory evidence from another part.
    auto recentered = plan;
    const auto& bbox = observation->observation.bbox;
    recentered.predicted_bbox = centered_box(
        bbox.x + 0.5F * bbox.width, bbox.y + 0.5F * bbox.height,
        plan.predicted_bbox, frame_size_);
    return evaluate(observation->observation, recentered).quality == QualityLevel::kReliable;
  };
  const bool carrier_disagreement = reliable_in_carrier(recent) && reliable_in_carrier(safe) &&
      !candidates.geometry_consistent(recent->observation.bbox, safe->observation.bbox);
  const bool probe_conflict = carrier_disagreement;
  std::optional<RecoveryCandidateKey> triad_key;
  output.recovery_recent_quality = recent ? to_string(recent->quality) : "NONE";
  output.recovery_safe_quality = safe ? to_string(safe->quality) : "NONE";
  std::optional<EvaluatedObservation> detector_recentered_recent;
  std::optional<EvaluatedObservation> detector_recentered_safe;
  if (config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      planned_candidate && recent && safe) {
    const auto& detector = planned_candidate->from(RecoveryCandidateSource::kDetector);
    if (detector) {
      const auto& box = detector->bbox;
      const auto& motion = plan.motion_predicted_bbox;
      // A box clipped by the image boundary cannot establish a new
      // full-object size or aspect, even if both heads find the visible part.
      const bool detector_fully_visible =
          box.x > 1.0F && box.y > 1.0F &&
          box.x + box.width < frame_size_.width - 1.0F &&
          box.y + box.height < frame_size_.height - 1.0F;
      const float distance = std::hypot(
          box.x + 0.5F * box.width - motion.x - 0.5F * motion.width,
          box.y + 0.5F * box.height - motion.y - 0.5F * motion.height);
      const auto decoded = [](const EvaluatedObservation& observation) -> BBox {
        return observation.observation.decoded_bbox.value_or(
            observation.observation.bbox);
      };
      const BBox recent_raw = decoded(*recent);
      const BBox safe_raw = decoded(*safe);
      const auto inside_frame = [&](const BBox& raw) {
        return std::isfinite(raw.x) && std::isfinite(raw.y) &&
            std::isfinite(raw.width) && std::isfinite(raw.height) &&
            raw.x >= 0.0F && raw.y >= 0.0F &&
            raw.width > 0.0F && raw.height > 0.0F &&
            raw.x + raw.width <= frame_size_.width &&
            raw.y + raw.height <= frame_size_.height;
      };
      // A legitimate change in viewpoint can make both decoded heads much
      // flatter than the old committed box. The ordinary size clamp then
      // rejects them even when a unique nearby detector agrees with both.
      // Keep the old clamp for every other path, and require fresh NanoTrack
      // confirmation before this detector-supported hypothesis can commit.
      if (detector_fully_visible && inside_frame(recent_raw) &&
          inside_frame(safe_raw) &&
          distance <= 0.5F * std::hypot(motion.width, motion.height)) {
        auto recentered = plan;
        recentered.predicted_bbox = box;
        const auto evaluate_decoded = [&](const EvaluatedObservation& source)
            -> std::optional<EvaluatedObservation> {
          auto observation = source.observation;
          observation.bbox = decoded(source);
          observation.decoded_bbox.reset();
          auto evaluated = evaluate(observation, recentered);
          if (evaluated.quality != QualityLevel::kReliable) return std::nullopt;
          return evaluated;
        };
        detector_recentered_recent = evaluate_decoded(*recent);
        detector_recentered_safe = evaluate_decoded(*safe);
        bool unique_agreement = candidates.unique_detector_agreement(
            recent_raw, safe_raw) == plan.recovery_probe;
        if (detector_recentered_recent && detector_recentered_safe &&
            target_class_.status != TargetClassStatus::kUnknown && !plan.recovery_motion_audit) {
          // Current raw heads have passed the original response/shape gates
          // at a nearby, fully visible detection. Resolve only a recorded
          // duplicate history before or after alias conflict, resetting every
          // verification before this frame. This may invalidate planned_candidate;
          // it
          // is not used again on the successful recentered path.
          output.recovery_alias_restarted = candidates.restart_aliased_triad(
              *plan.recovery_probe, recent_raw, safe_raw);
          unique_agreement = unique_agreement || output.recovery_alias_restarted;
        }
        if (!unique_agreement || !detector_recentered_recent || !detector_recentered_safe) {
          detector_recentered_recent.reset();
          detector_recentered_safe.reset();
        } else {
          output.template_iou = bbox_iou(recent_raw, safe_raw);
        }
      }
    }
  }
  // A detector-supported decoded shape remains the candidate's reference
  // while its original verification hit is live. Expiring detector metadata
  // must not switch the same object back to the old committed size clamp.
  // This cannot create or renew detector support: the original hit still
  // expires in the ordinary confirmation window.
  if (!detector_recentered_recent &&
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      planned_candidate && !plan.recovery_motion_audit &&
      !planned_candidate->from(RecoveryCandidateSource::kDetector) &&
      planned_candidate->has_detector_supported_hit() &&
      !candidates.conflicted() && recent && safe) {
    const auto& reference = planned_candidate->preferred_evidence().bbox;
    const BBox recent_raw = recent->observation.decoded_bbox.value_or(recent->observation.bbox);
    const BBox safe_raw = safe->observation.decoded_bbox.value_or(safe->observation.bbox);
    if (!touches_image_boundary(recent_raw, frame_size_) &&
        !touches_image_boundary(safe_raw, frame_size_) &&
        candidates.geometry_consistent(reference, recent_raw) &&
        candidates.geometry_consistent(reference, safe_raw) &&
        candidates.geometry_consistent(recent_raw, safe_raw)) {
      auto reference_plan = plan;
      reference_plan.predicted_bbox = reference;
      auto recent_observation = recent->observation;
      auto safe_observation = safe->observation;
      recent_observation.bbox = recent_raw;
      safe_observation.bbox = safe_raw;
      recent_observation.decoded_bbox.reset();
      safe_observation.decoded_bbox.reset();
      auto evaluated_recent = evaluate(recent_observation, reference_plan);
      auto evaluated_safe = evaluate(safe_observation, reference_plan);
      if (evaluated_recent.quality == QualityLevel::kReliable &&
          evaluated_safe.quality == QualityLevel::kReliable) {
        detector_recentered_recent = evaluated_recent;
        detector_recentered_safe = evaluated_safe;
        output.template_iou = bbox_iou(recent_raw, safe_raw);
        output.recovery_supported_shape_continuity = true;
      }
    }
  }
  const auto& recovery_recent = detector_recentered_recent ? detector_recentered_recent : recent;
  const auto& recovery_safe = detector_recentered_safe ? detector_recentered_safe : safe;
  output.recovery_triad_eligible =
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      recovery_recent && recovery_safe &&
      recovery_recent->quality == QualityLevel::kReliable &&
      recovery_safe->quality == QualityLevel::kReliable;
  if (output.recovery_triad_eligible) {
    triad_key = candidates.focus_triad(
        recovery_recent->observation.bbox, recovery_safe->observation.bbox);
  }
  output.recovery_triad_focused = triad_key.has_value();
  // Only override a duplicate tracker-only candidate when the detector is
  // also near the motion hypothesis. A distant three-way match may be a
  // different object after the target has left the scene.
  std::optional<RecoveryCandidateKey> motion_near_triad_key;
  if (triad_key) {
    const auto* focused = candidates.find(*triad_key);
    const auto& detector = focused->from(RecoveryCandidateSource::kDetector);
    const auto& motion = plan.motion_predicted_bbox;
    const auto& box = detector->bbox;
    const float distance = std::hypot(
        box.x + 0.5F * box.width - motion.x - 0.5F * motion.width,
        box.y + 0.5F * box.height - motion.y - 0.5F * motion.height);
    if (distance <= 0.5F * std::hypot(motion.width, motion.height)) {
      motion_near_triad_key = triad_key;
    }
  }
  const auto observe = [&](RecoveryCandidateSource source,
                           const std::optional<EvaluatedObservation>& observation) {
    if (!observation) return std::optional<RecoveryCandidateKey>{};
    const BBox& bbox = observation->observation.bbox;
    const bool consistent_with_probe = !plan.recovery_probe ||
        candidates.geometry_consistent(plan.predicted_bbox, bbox);
    if (!consistent_with_probe && carrier && !probe_verified && contains_center(*carrier, bbox)) {
      // This response may be a different part of the same detector region.
      // Wait for a matching offset probe before admitting it as evidence.
      return std::optional<RecoveryCandidateKey>{};
    }
    // An off-probe hit can reveal a competing identity at the motion center
    // even if the chosen probe had a narrower crop than the general search.
    if (observation->quality != QualityLevel::kReliable) {
      if (consistent_with_probe || !plan.recovery_probe)
        return std::optional<RecoveryCandidateKey>{};
      auto motion_plan = plan;
      motion_plan.predicted_bbox = plan.motion_predicted_bbox;
      motion_plan.search_scale = search_scale_for(plan.mode, plan.timestamp_ms);
      if (evaluate(observation->observation, motion_plan).quality != QualityLevel::kReliable)
        return std::optional<RecoveryCandidateKey>{};
    }
    return candidates.observe(source, bbox, 0.0F, std::nullopt,
        std::nullopt, !carrier_disagreement,
        frame_normalized_center_distance(bbox, plan.motion_predicted_bbox, frame_size_),
        std::nullopt, motion_near_triad_key, plan.motion_predicted_bbox);
  };
  const auto recent_key = observe(RecoveryCandidateSource::kRecent, recovery_recent);
  const auto safe_key = observe(RecoveryCandidateSource::kSafe, recovery_safe);
  if (config_.detector_profile.tiered_recovery() && plan.run_tracker &&
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      plan.hypothesis_source == HypothesisSource::kDetector &&
      plan.recovery_probe && !plan.recovery_motion_audit &&
      recent && safe && !recent_key && !safe_key) {
    candidates.defer_unverified_detector(*plan.recovery_probe);
  }
  if (probe_conflict) candidates.mark_identity_conflict("PROBE_DISAGREEMENT");
  if (triad_key && recent_key == triad_key && safe_key == triad_key) {
    candidates.observe_triad(*triad_key);
  }
  output.recovery_triad_rejoined_sources = candidates.triad_rejoined_sources();
  output.recovery_shape_window_reset = candidates.shape_window_reset();
  output.recovery_focus_retained_hits = candidates.focus_retained_hits();
  output.recovery_conflict = probe_conflict || candidates.conflicted();
  output.recovery_conflict_trace = candidates.conflict_trace();
  output.recovery_conflict_cause = probe_conflict ? "PROBE_DISAGREEMENT" :
      candidates.conflict_cause();
  const auto motion_center_aligned = [&](const std::optional<EvaluatedObservation>& observation) {
    if (!observation) return false;
    const auto& box = observation->observation.bbox;
    const auto& predicted = plan.motion_predicted_bbox;
    const float distance = std::hypot(
        box.x + 0.5F * box.width - predicted.x - 0.5F * predicted.width,
        box.y + 0.5F * box.height - predicted.y - 0.5F * predicted.height);
    return distance <= config_.recovery_dual_template_max_motion_diagonals *
        std::hypot(predicted.width, predicted.height);
  };
  const auto reverses_clipped_exit = [&](const BBox& bbox) {
    // Once the last trusted box and coast prediction both touch an image
    // boundary, a large jump back into the image is a new identity hypothesis.
    // NanoTrack agreement on that interior object cannot establish that the
    // original target returned after leaving the field of view.
    const auto& old = current_bbox_;
    const auto& predicted = plan.motion_predicted_bbox;
    const float limit = 0.5F * std::hypot(predicted.width, predicted.height);
    const float old_x = old.x + 0.5F * old.width;
    const float old_y = old.y + 0.5F * old.height;
    const float new_x = bbox.x + 0.5F * bbox.width;
    const float new_y = bbox.y + 0.5F * bbox.height;
    const auto at_left = [](const BBox& box) { return box.x <= 1.0F; };
    const auto at_top = [](const BBox& box) { return box.y <= 1.0F; };
    const auto at_right = [&](const BBox& box) {
      return box.x + box.width >= frame_size_.width - 1.0F;
    };
    const auto at_bottom = [&](const BBox& box) {
      return box.y + box.height >= frame_size_.height - 1.0F;
    };
    // Include displacement along the edge: a neighboring object can be far
    // sideways while only slightly farther inside the image. A per-axis
    // distance limit would incorrectly accept that large identity jump.
    const bool large_jump = std::hypot(new_x - old_x, new_y - old_y) > limit;
    return large_jump &&
        ((at_left(old) && at_left(predicted) && new_x > old_x) ||
         (at_right(old) && at_right(predicted) && new_x < old_x) ||
         (at_top(old) && at_top(predicted) && new_y > old_y) ||
         (at_bottom(old) && at_bottom(predicted) && new_y < old_y));
  };
  // UNKNOWN sessions cannot schedule class-matched detector recovery. Requiring
  // detector evidence here would deadlock an otherwise verified tracker-only
  // candidate, including after an old conflict has expired. Current conflicts,
  // confirmation counts and geometry gates below still apply to every class.
  const bool known_target_class = target_class_.status != TargetClassStatus::kUnknown;
  const auto can_confirm = [&](const std::optional<RecoveryCandidateKey>& key) {
    if (output.recovery_conflict || !key ||
        (!candidates.confirmed(*key) &&
         !candidates.triad_confirmed(*key)))
      return false;
    const auto* candidate = candidates.find(*key);
    if (candidate && reverses_clipped_exit(candidate->preferred_evidence().bbox))
      return false;
    // A motion prediction held through occlusion can lag a returning target.
    // Three independent tracker hits at the unique detector region, with
    // fresh Recent/Safe agreement, are stronger evidence than that stale
    // center. The detector box itself still cannot authorize control.
    const bool verified_detector_triad = candidate &&
        candidate->hits() >= static_cast<std::size_t>(config_.recovery_confirmation_required) &&
        candidate->has_detector_supported_hit() &&
        candidates.triad_confirmed(*key) &&
        recent_key == key && safe_key == key;
    return candidate &&
        !(config_.detector_target_mode == DetectorTargetMode::kFullObject &&
          recent_key == key && safe_key == key &&
          !motion_center_aligned(recovery_recent) && !motion_center_aligned(recovery_safe) &&
          !verified_detector_triad) &&
        (!known_target_class || !config_.recovery_requires_detector_support ||
         candidate->has_detector_supported_hit()) &&
        (!known_target_class || !config_.recovery_conflict_requires_detector || !recovery_conflict_seen_ ||
         candidate->has_detector_supported_hit());
  };
  const bool recent_confirmed = can_confirm(recent_key);
  const bool safe_confirmed = can_confirm(safe_key);
  const auto* candidate = recent_confirmed ? candidates.find(*recent_key) :
      safe_confirmed ? candidates.find(*safe_key) : candidates.select_probe();
  if (candidate) {
    output.recovery_candidate_key = candidate->key;
    output.recovery_confirmation_hits = candidate->hits();
    if (candidate->hits() > 0) {
      output.search_hint = search_hint_for(*candidate);
      output.search_hint->used = candidate->key == plan.recovery_probe &&
          !plan.recovery_motion_audit;
    }
    if (candidate->from(RecoveryCandidateSource::kDetector)) {
      output.detector_candidate_id = candidate->key.id;
      output.detector_same_class_candidates = candidates.detector_count();
      output.detector_same_class_ambiguous = output.recovery_conflict;
      output.detector_candidate_locked = candidate->hits() > 0;
      output.detector_confirmation_hits = candidate->hits();
    }
  }
  if (output.recovery_conflict) {
    output.recovery_reason = "IDENTITY_CONFLICT";
    if (output.search_hint) output.search_hint->rejection = SearchHintRejection::kConflict;
    return std::nullopt;
  }
  if (recent_confirmed || safe_confirmed) {
    // Weak does not mean absent: an independently decoded, usable response
    // at a different location contradicts committing a new object template.
    // Wait for current geometry agreement, without latching an identity
    // conflict or throwing away the already verified temporal history.
    if (known_target_class && config_.detector_target_mode == DetectorTargetMode::kFullObject &&
        recovery_recent && recovery_safe &&
        recovery_recent->quality != QualityLevel::kRejected &&
        recovery_safe->quality != QualityLevel::kRejected &&
        !candidates.geometry_consistent(
            recovery_recent->observation.bbox, recovery_safe->observation.bbox)) {
      output.recovery_reason = "RECOVERY_HEAD_GEOMETRY_DISAGREEMENT";
      return std::nullopt;
    }
    // At a distant location after an identity conflict, a second peak
    // can be just below the PSR floor yet strongly favor another object.
    // Never let a clipped extent conceal that split. Discard the hit chain
    // without permanently locking out tracker-only recovery.
    if (!known_target_class && config_.guarded_visual_tracking_enabled &&
        config_.unknown_response_grace_ms > 0 && recovery_conflict_seen_ &&
        config_.detector_target_mode == DetectorTargetMode::kFullObject &&
        !plan.motion_prediction_confident && recovery_recent && recovery_safe) {
      const auto& a = recovery_recent->observation;
      const auto& b = recovery_safe->observation;
      const auto& first = a.decoded_bbox ? *a.decoded_bbox : a.bbox;
      const auto& second = b.decoded_bbox ? *b.decoded_bbox : b.bbox;
      const auto supported_peak = [&](const ResponseMetrics& metrics) {
        return metrics.raw_score >= config_.reliable_score &&
            metrics.apce >= config_.reliable_apce &&
            metrics.peak_margin >= config_.weak_peak_margin;
      };
      if (!motion_center_aligned(recent_confirmed ? recovery_recent : recovery_safe) &&
          supported_peak(a.metrics) && supported_peak(b.metrics) &&
          !candidates.geometry_consistent(first, second)) {
        candidates.clear();
        output.search_hint.reset();
        output.recovery_reason = "DISTANT_RECOVERY_HEAD_SPLIT";
        return std::nullopt;
      }
    }
    // A live detector-supported hit is identity evidence for its own region,
    // not for every later shape reached by a gradual tracker-only drift.
    // Compare centers after independent motion translation. Normal changes
    // of size remain governed by the existing multi-hit shape window, not
    // by overlap or fixed size relative to an older detector frame.
    const auto& selected = recent_confirmed ? recovery_recent : recovery_safe;
    if (known_target_class && config_.detector_target_mode == DetectorTargetMode::kFullObject &&
        candidate && selected && candidate->has_detector_supported_hit()) {
      const auto reference = candidates.supported_geometry_reference(
          candidate->key, plan.motion_predicted_bbox);
      if (reference) {
        output.recovery_support_reference = reference;
        output.recovery_support_frame = candidate->detector_supported_hit_frame;
        const BBox raw = selected->observation.decoded_bbox.value_or(selected->observation.bbox);
        const auto& motion = plan.motion_predicted_bbox;
        // Repeated peaks may include a neighbouring object. Compare Recent's
        // decoded extent before aspect restoration against independent motion,
        // never the detector-centred probe. Near-uniform growth can be real
        // perspective change or zoom. Require a large aspect change as well.
        if (config_.road3_vehicle_recovery_extent_guard &&
            config_.staged_vehicle(target_class_.target_class_id) && recent_confirmed &&
            plan.motion_prediction_confident && plan.motion_velocity_age_ms >= 0 &&
            plan.motion_velocity_age_ms <= config_.motion_search_confidence_ms &&
            !selected->observation.edge_clip && !touches_image_boundary(raw, frame_size_) &&
            !touches_image_boundary(motion, frame_size_) &&
            !touches_image_boundary(*reference, frame_size_) &&
            (raw.width > 2.0F * motion.width || raw.height > 2.0F * motion.height) &&
            (raw.width * motion.height > 1.5F * raw.height * motion.width ||
             raw.height * motion.width > 1.5F * raw.width * motion.height) &&
            raw.width * raw.height > 2.2F * motion.width * motion.height) {
          candidates.clear();
          output.search_hint.reset();
          output.detector_candidate_locked = false;
          output.detector_confirmation_hits = output.recovery_confirmation_hits = 0;
          output.recovery_reason = "VEHICLE_RECOVERY_EXTENT_CONFLICT";
          return std::nullopt;
        }
        // A reused Safe response is only one appearance match. In a
        // crowded search after an identity conflict it cannot justify both
        // a displaced center and a new aspect on a different vehicle.
        if (config_.guarded_visual_tracking_enabled && recovery_conflict_seen_ &&
            !plan.motion_prediction_confident && recovery_safe &&
            !recovery_safe->observation.paired_reanchor_eligible &&
            std::max(plan.detector_same_class_candidates, candidates.detector_count()) > 1 &&
            normalized_center_distance(raw, motion) > 0.75F &&
            aspect_log_delta(raw, motion) > config_.detector_confirmation_max_aspect_log_change &&
            aspect_log_delta(*reference, motion) > config_.detector_confirmation_max_aspect_log_change) {
          candidates.clear();
          output.search_hint.reset();
          output.recovery_reason = "AMBIGUOUS_DETECTOR_SHAPE";
          return std::nullopt;
        }
        if (normalized_center_distance(raw, *reference) >
            config_.detector_confirmation_center_distance) {
          output.recovery_reason = "RECOVERY_SUPPORT_CENTER_DISAGREEMENT";
          return std::nullopt;
        }
      }
    }
    // Same-class cars in another lane cannot replace a long vehicle
    // within a short, uninterrupted disappearance.
    if (selected && config_.road3_vehicle_long_return && config_.road3_vehicle_occlusion_trend &&
        config_.road3_vehicle_long_body && config_.vehicle_passage_enabled(target_class_.target_class_id) &&
        !plan.camera_motion_applied && !plan.vehicle_camera_input && !plan.vehicle_history_interrupted &&
        plan.motion_prediction_confident && plan.motion_search_age_ms >= 0 &&
        plan.motion_search_age_ms <= 1800 && !trusted_box_at_boundary()) {
      const auto& ref = plan.motion_predicted_bbox;
      const auto raw = selected->observation.decoded_bbox.value_or(selected->observation.bbox);
      if (ref.width > 2.F * ref.height && ref.width > 300.F && initial_bbox_.width > 2.F * initial_bbox_.height &&
          raw.width < .50F * ref.width && raw.height < .80F * ref.height &&
          std::abs(ref.y + .5F * ref.height - raw.y - .5F * raw.height) > .65F * ref.height) {
        output.recovery_reason = "VEHICLE_CROSS_LANE_CONTRACTION";
        return std::nullopt;
      }
    }
    // A high score can correspond to the visible end of a vehicle behind
    // a pole. Wait for its shape to recover before cutting a new template.
    if (selected && following_passage(plan, 1800)) {
      const BBox raw = selected->observation.decoded_bbox.value_or(selected->observation.bbox);
      const auto& motion = plan.motion_predicted_bbox;
      if (vehicle_transverse_ && !plan.vehicle_camera_input &&
          plan.motion_search_age_ms < 850 &&
          std::abs(plan.motion_velocity_x) > 1.2F * motion.width &&
          std::abs(plan.motion_velocity_y) < .48F * std::abs(plan.motion_velocity_x) &&
          crosses_vehicle_path(raw, motion, plan.motion_velocity_x, plan.motion_velocity_y, .65F)) {
        // Prevent a high-scoring response on the neighbour from supplying
        // the first half of a subsequent confirmation.
        candidates.clear();
        output.search_hint.reset();
        output.detector_candidate_locked = false;
        output.detector_confirmation_hits = output.recovery_confirmation_hits = 0;
        output.recovery_reason = "VEHICLE_PASSAGE_TRANSVERSE";
        return std::nullopt;
      }
      // A merged vehicle and its occluder can grow almost uniformly.
      // A similar aspect alone does not establish a plausible scale.
      if (raw.width > 1.65F * motion.width && raw.height > 1.35F * motion.height) {
        output.recovery_reason = "VEHICLE_PASSAGE_MERGED";
        return std::nullopt;
      }
      if (config_.road3_vehicle_long_return && config_.road3_vehicle_occlusion_trend &&
          config_.road3_vehicle_long_body && config_.vehicle_passage_enabled(target_class_.target_class_id) &&
          !plan.vehicle_camera_input && motion.width >= 300.F && motion.width > 1.85F * motion.height &&
          raw.width < .56F * motion.width &&
          raw.width * motion.height < .65F * raw.height * motion.width) {
        output.recovery_reason = "VEHICLE_LONG_BODY_FRAGMENT";
        return std::nullopt;
      }
      if (config_.road3_vehicle_overlap_guard && plan.vehicle_patch_fit && plan.vehicle_patch &&
          !plan.vehicle_camera_input && plan.motion_search_age_ms <= 800 &&
          std::abs(plan.motion_velocity_x) > 2.F * motion.width &&
          std::abs(raw.x - motion.x + .5F * (raw.width - motion.width)) > .30F * motion.width &&
          bbox_iou(raw, motion) < .48F) {
        output.recovery_reason = "VEHICLE_LANE_OFFSET";
        return std::nullopt;
      }
      const bool narrow = raw.width < .85F * motion.width;
      const bool distorted = raw.width < motion.width &&
          raw.width * motion.height < .78F * raw.height * motion.width;
      if ((plan.motion_search_age_ms <= 800 && (narrow || distorted)) ||
          (narrow && raw.height < .70F * motion.height)) {
        output.recovery_reason = "VEHICLE_PASSAGE_PARTIAL";
        return std::nullopt;
      }
    }
    const auto return_age = known_target_class ? config_.detector_stale_ms : 0;
    if (selected && !vehicle_exit_.permits_return(selected->observation.bbox, plan.timestamp_ms,
                                                  return_age)) {
      output.recovery_reason = "VEHICLE_EXIT_UNCONFIRMED";
      return std::nullopt;
    }
    output.recovery_reason = "RECOVERY_CONFIRMED";
    return selected;
  }
  output.recovery_reason = candidate ? "AWAITING_CONFIRMATION" : "NO_ELIGIBLE_CANDIDATE";
  return std::nullopt;
}

std::vector<BBox> LongTermController::detector_probes(
    const BBox& region) const {
  if (config_.detector_target_mode == DetectorTargetMode::kFullObject) {
    return {region};
  }

  static constexpr float kProbeCoordinates[][2] = {
      {0.50F, 0.50F}, {0.50F, 0.20F}, {0.50F, 0.80F},
      {0.20F, 0.50F}, {0.80F, 0.50F}, {0.20F, 0.20F},
      {0.80F, 0.20F}, {0.20F, 0.80F}, {0.80F, 0.80F},
  };
  std::vector<BBox> probes;
  probes.reserve(config_.detector_subtarget_max_probes);
  for (const auto& coordinate : kProbeCoordinates) {
    if (probes.size() >= config_.detector_subtarget_max_probes) break;
    const float center_x = region.x + coordinate[0] * region.width;
    const float center_y = region.y + coordinate[1] * region.height;
    const BBox probe = centered_box(center_x, center_y, current_bbox_, frame_size_);
    const bool duplicate = std::any_of(
        probes.begin(), probes.end(), [&](const BBox& existing) {
          return std::fabs(existing.x - probe.x) < 1e-4F &&
                 std::fabs(existing.y - probe.y) < 1e-4F;
        });
    if (!duplicate) probes.push_back(probe);
  }
  return probes;
}

void LongTermController::activate_next_detector_candidate() {
  if (active_detector_candidate_ || detector_candidates_.empty()) return;
  ActiveDetectorCandidate active;
  active.queued = std::move(detector_candidates_.front());
  detector_candidates_.pop_front();
  active_detector_candidate_ = std::move(active);
  confirmations_.clear();
}

bool LongTermController::detector_confirmation_consistent(
    const BBox& bbox) const {
  if (!active_detector_candidate_ ||
      active_detector_candidate_->confirmation_boxes.empty()) {
    return true;
  }
  const BBox& reference =
      active_detector_candidate_->confirmation_boxes.front();
  return detector_geometry_consistent(reference, bbox);
}

bool LongTermController::detector_geometry_consistent(
    const BBox& reference, const BBox& bbox) const {
  return bbox_iou(reference, bbox) >= config_.detector_confirmation_iou &&
         normalized_center_distance(bbox, reference) <=
             config_.detector_confirmation_center_distance &&
         area_log_delta(bbox, reference) <=
             config_.detector_confirmation_max_area_log_change &&
         aspect_log_delta(bbox, reference) <=
             config_.detector_confirmation_max_aspect_log_change;
}

void LongTermController::reset_scale_state(const BBox& bbox) {
  width_scale_state_ = DimensionScaleState{};
  width_scale_state_.filtered = bbox.width;
  width_scale_state_.emitted = bbox.width;
  height_scale_state_ = DimensionScaleState{};
  height_scale_state_.filtered = bbox.height;
  height_scale_state_.emitted = bbox.height;
}

void LongTermController::reset_scale_evidence(DimensionScaleState& state) {
  state.samples.clear();
  state.direction = 0;
  state.confirmations = 0;
}

BBox LongTermController::stabilize_accepted_bbox(
    const BBox& observation, DimensionScaleState& width_state,
    DimensionScaleState& height_state) const {
  const float ratio = config_.max_accepted_scale_step_ratio;
  const float deadband = config_.accepted_scale_deadband_ratio;
  const float alpha = config_.accepted_scale_smoothing_alpha;
  const bool compatibility_mode =
      config_.accepted_scale_median_window_frames == 1 &&
      config_.accepted_scale_direction_confirm_frames == 1 &&
      config_.accepted_scale_output_hysteresis_px == 0.0F;
  const auto legacy_dimension = [&](float observed, float current,
                                    float frame_limit,
                                    DimensionScaleState& state) {
    if (ratio >= 1.0F && deadband == 0.0F && alpha >= 1.0F) {
      state.samples.clear();
      state.samples.push_back(observed);
      state.filtered = observed;
      state.emitted = observed;
      state.direction = 0;
      state.confirmations = 0;
      return observed;
    }
    const float allowance = current * deadband;
    float emitted = current;
    if (observed < current - allowance || observed > current + allowance) {
      const float target = std::clamp(
          observed, current * (1.0F - ratio),
          std::min(frame_limit, current * (1.0F + ratio)));
      emitted = current + alpha * (target - current);
    }
    state.samples.clear();
    state.samples.push_back(observed);
    state.filtered = emitted;
    state.emitted = emitted;
    state.direction = 0;
    state.confirmations = 0;
    return emitted;
  };
  const auto temporal_dimension = [&](float observed, float frame_limit,
                                      DimensionScaleState& state) {
    const auto emit_toward_filtered = [&]() {
      const float hysteresis = config_.accepted_scale_output_hysteresis_px;
      const float delta = state.filtered - state.emitted;
      if (std::fabs(delta) < hysteresis) return state.emitted;
      const float step = hysteresis > 0.5F
          ? (delta > 0.0F ? 1.0F : delta < 0.0F ? -1.0F : 0.0F)
          : std::clamp(delta, -1.0F, 1.0F);
      state.emitted = std::clamp(state.emitted + step,
                                 std::numeric_limits<float>::epsilon(),
                                 frame_limit);
      return state.emitted;
    };
    state.samples.push_back(observed);
    const auto window = static_cast<std::size_t>(
        config_.accepted_scale_median_window_frames);
    while (state.samples.size() > window) state.samples.pop_front();
    if (state.samples.size() < window) return state.emitted;

    std::vector<float> ordered(state.samples.begin(), state.samples.end());
    const auto middle = ordered.begin() + ordered.size() / 2;
    std::nth_element(ordered.begin(), middle, ordered.end());
    const float median = *middle;
    const float allowance = state.filtered * deadband;
    if (median >= state.filtered - allowance &&
        median <= state.filtered + allowance) {
      state.direction = 0;
      state.confirmations = 0;
      return emit_toward_filtered();
    }

    const int direction = median > state.filtered ? 1 : -1;
    if (direction != state.direction) {
      state.direction = direction;
      state.confirmations = 1;
    } else if (state.confirmations <
               config_.accepted_scale_direction_confirm_frames) {
      ++state.confirmations;
    }
    if (state.confirmations <
        config_.accepted_scale_direction_confirm_frames) {
      return state.emitted;
    }

    const float target = std::clamp(
        median, state.filtered * (1.0F - ratio),
        std::min(frame_limit, state.filtered * (1.0F + ratio)));
    state.filtered += alpha * (target - state.filtered);
    return emit_toward_filtered();
  };

  float width;
  float height;
  if (compatibility_mode) {
    width = legacy_dimension(observation.width, current_bbox_.width,
                             static_cast<float>(frame_size_.width), width_state);
    height = legacy_dimension(observation.height, current_bbox_.height,
                              static_cast<float>(frame_size_.height), height_state);
  } else {
    width = temporal_dimension(observation.width,
                               static_cast<float>(frame_size_.width), width_state);
    height = temporal_dimension(observation.height,
                                static_cast<float>(frame_size_.height), height_state);
  }
  const float center_x = observation.x + 0.5F * observation.width;
  const float center_y = observation.y + 0.5F * observation.height;
  return centered_box(center_x, center_y, BBox{0.0F, 0.0F, width, height},
                      frame_size_);
}

BBox LongTermController::stabilize_accepted_center(
    const SearchPlan& plan, const BBox& observation, const BBox& scaled_bbox,
    bool reacquired, ControllerOutput& output) const {
  output.selected_observation_bbox = observation;
  const float predicted_center_x =
      plan.motion_predicted_bbox.x + 0.5F * plan.motion_predicted_bbox.width;
  const float predicted_center_y =
      plan.motion_predicted_bbox.y + 0.5F * plan.motion_predicted_bbox.height;
  const float observed_center_x = observation.x + 0.5F * observation.width;
  const float observed_center_y = observation.y + 0.5F * observation.height;
  output.center_innovation_x = observed_center_x - predicted_center_x;
  output.center_innovation_y = observed_center_y - predicted_center_y;

  const float display_center_x =
      display_bbox_.x + 0.5F * display_bbox_.width;
  const float display_center_y =
      display_bbox_.y + 0.5F * display_bbox_.height;
  float bounded_x = observed_center_x - display_center_x;
  float bounded_y = observed_center_y - display_center_y;
  if (!reacquired && config_.accepted_center_max_correction_ratio > 0.0F) {
    const float maximum = config_.accepted_center_max_correction_ratio *
                          std::sqrt(scaled_bbox.width * scaled_bbox.height);
    const float magnitude = std::hypot(bounded_x, bounded_y);
    if (magnitude > maximum) {
      const float factor = maximum / magnitude;
      bounded_x *= factor;
      bounded_y *= factor;
      output.center_correction_limited = true;
    }
  }

  const float alpha = reacquired ? 1.0F
                                 : config_.accepted_center_smoothing_alpha;
  const float requested_center_x = display_center_x + alpha * bounded_x;
  const float requested_center_y = display_center_y + alpha * bounded_y;
  const BBox stabilized = centered_box(
      requested_center_x, requested_center_y,
      BBox{0.0F, 0.0F, scaled_bbox.width, scaled_bbox.height}, frame_size_);
  output.center_correction_x =
      stabilized.x + 0.5F * stabilized.width - display_center_x;
  output.center_correction_y =
      stabilized.y + 0.5F * stabilized.height - display_center_y;
  return stabilized;
}

// After an occlusion both a detector and the tracker can include
// background behind the moving vehicle. Preserve their measured leading
// edge only when both agree and growth is limited to the direction of
// travel. A uniform scale change or stale direction is not such evidence.
static bool trim_recovery_trail(BBox& box, const BBox& support,
                                     const SearchPlan& plan) {
  const auto& prior = plan.motion_predicted_bbox;
  const bool vertical = std::fabs(plan.motion_velocity_y) > std::fabs(plan.motion_velocity_x);
  const float speed = vertical ? plan.motion_velocity_y : plan.motion_velocity_x;
  float& size = vertical ? box.height : box.width;
  float& origin = vertical ? box.y : box.x;
  const float length = vertical ? prior.height : prior.width;
  const float breadth = vertical ? prior.width : prior.height;
  const float cross = vertical ? box.width : box.height;
  const float supported = vertical ? support.height : support.width;
  const float leading_edge = (vertical ? support.y : support.x) +
                             (speed > 0 ? supported : 0.F);
  if (std::fabs(speed) < .25F * length ||
      size < 1.30F * length || size > 1.80F * length ||
      cross < .80F * breadth || cross > 1.20F * breadth ||
      supported < 1.15F * length ||
      std::fabs(leading_edge - (origin + (speed > 0 ? size : 0.F))) > .25F * length)
    return false;
  if (speed > 0) origin += size - length;
  size = length;
  return true;
}

void LongTermController::defer_recovery_acceptance(
    const SearchPlan& plan, const EvaluatedObservation& selected,
    ControllerOutput& output) {
  recovery_rollback_.clear();
  recovery_rollback_.push_back(RecoveryRollback{
      capture_prediction_checkpoint(), response_baseline_, occlusion_evidence_,
      occlusion_decision_, width_scale_state_, height_scale_state_, current_bbox_,
      display_bbox_, last_trusted_timestamp_ms_, plan.timestamp_ms, loss_start_ms_,
      unaccepted_since_ms_, search_motion_reference_, search_motion_reference_held_,
      search_motion_clean_since_ms_, motion_search_active_, recovery_conflict_seen_,
      hold_used_for_loss_, hold_remaining_frames_, occlusion_coast_age_frames_,
      occlusion_suspicion_frames_, frozen_scale_reference_, plan.timestamp_ms, 0});
  auto recovery = std::make_shared<RecoveryAcceptance>(config_);
  BBox bbox = selected.observation.bbox;
  const bool passage_shape = following_passage(plan, 1800) && output.recovery_support_reference;
  if (passage_shape) {
    const auto& prior = plan.motion_predicted_bbox;
    const auto& support = *output.recovery_support_reference;
    // A partially visible roof can stretch into a road sign. Preserve
    // perspective changes supported by both the tracker and detector.
    if (bbox.width > 1.25F * prior.width && bbox.width > 1.20F * support.width &&
        support.width < 1.25F * prior.width && support.height < 1.20F * prior.height &&
        bbox_iou(bbox, support) > .5F && !touches_image_boundary(support, frame_size_)) {
      bbox = centered_box(.5F * (bbox.x + support.x) + .25F * (bbox.width + support.width),
                          .5F * (bbox.y + support.y) + .25F * (bbox.height + support.height),
                          BBox{0, 0, support.width, support.height}, frame_size_);
      output.recovery_detector_center_fused = output.recovery_supported_center_fused = true;
    }
  }
  if (!passage_shape && config_.recovery_restore_initial_aspect &&
      target_class_.target_class_id &&
      supports_detector_refresh(config_.detector_vocabulary, *target_class_.target_class_id)) {
    const float initial_aspect = initial_bbox_.width / initial_bbox_.height;
    if (bbox.width / bbox.height > 1.15F * initial_aspect) {
      const float restored_height = std::min(
          bbox.width / initial_aspect, bbox.height * 1.35F);
      bbox = centered_box(bbox.x + 0.5F * bbox.width,
                          bbox.y + 0.5F * bbox.height,
                          BBox{0.0F, 0.0F, bbox.width, restored_height}, frame_size_);
    }
  }
  bool verified_support_reference = false;
  bool strong_support = false;
  // Recovery has already passed all tracker, identity and support gates.
  // The bounded support reference remains attached to a live verified hit
  // after raw detector metadata expires. Its center is translated by the
  // independent motion hypothesis; it must not follow tentative tracker drift.
  // Fuse centers only, preserving the existing half-tolerance deadband and
  // equal weighting. A clipped detector envelope is not a full-object center.
  if (config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      output.recovery_candidate_key) {
    const auto* candidate = recovery_candidates_.find(*output.recovery_candidate_key);
    const bool weak_vehicle = config_.staged_vehicle(target_class_.target_class_id) && candidate &&
        candidate->has_detector_supported_hit() && candidate->supported_detector_tier == 1;
    recovery->weak_vehicle = config_.road3_vehicle_weak_template_guard && weak_vehicle;
    std::optional<BBox> center_reference;
    if (target_class_.status != TargetClassStatus::kUnknown && candidate &&
        candidate->has_detector_supported_hit() && output.recovery_support_reference &&
        !touches_image_boundary(*output.recovery_support_reference, frame_size_) &&
        !touches_image_boundary(bbox, frame_size_) &&
        normalized_center_distance(bbox, *output.recovery_support_reference) <=
            config_.detector_confirmation_center_distance) {
      center_reference = output.recovery_support_reference;
      verified_support_reference = true;
      strong_support = candidate->supported_detector_tier == 2;
    } else {
      // Preserve the original fresh-detector path for existing callers,
      // including UNKNOWN sessions without a projected support reference.
      const auto* detector = candidate &&
          candidate->from(RecoveryCandidateSource::kDetector)
          ? &*candidate->from(RecoveryCandidateSource::kDetector) : nullptr;
      if (candidate && candidate->has_detector_supported_hit() && detector &&
          detector->frame_id <= plan.frame_id &&
          detector->timestamp_ms <= plan.timestamp_ms &&
          plan.timestamp_ms - detector->timestamp_ms <= config_.detector_stale_ms &&
          recovery_candidates_.geometry_consistent(bbox, detector->bbox)) {
        center_reference = detector->bbox;
      }
    }
    if (center_reference && normalized_center_distance(bbox, *center_reference) >=
            0.5F * config_.detector_confirmation_center_distance) {
      const float tracker_cx = bbox.x + 0.5F * bbox.width;
      const float tracker_cy = bbox.y + 0.5F * bbox.height;
      const float detector_cx = center_reference->x + 0.5F * center_reference->width;
      const float detector_cy = center_reference->y + 0.5F * center_reference->height;
      bbox = centered_box(0.5F * (tracker_cx + detector_cx),
                          0.5F * (tracker_cy + detector_cy), bbox, frame_size_);
      output.recovery_detector_center_fused = true;
      output.recovery_supported_center_fused = verified_support_reference;
    }
    // Detector confidence measures class evidence, not edge accuracy. A
    // strong hit can have the same trailing smear as a weak one. Keep
    // probation and the strength of the candidate unchanged.
    const bool strong_vehicle = config_.road3_vehicle_tight_output &&
        config_.staged_vehicle(target_class_.target_class_id) && candidate &&
        candidate->has_detector_supported_hit() && candidate->supported_detector_tier == 2;
    const auto strong_trail = [&]() {
      if (!strong_vehicle || !selected.observation.decoded_bbox) return false;
      const auto& raw = *selected.observation.decoded_bbox;
      const auto& prior = plan.motion_predicted_bbox;
      const bool vertical = std::abs(plan.motion_velocity_y) > std::abs(plan.motion_velocity_x);
      const float length = vertical ? prior.height : prior.width;
      const float breadth = vertical ? prior.width : prior.height;
      const float cross = vertical ? raw.width : raw.height;
      return (vertical ? raw.height : raw.width) >= 1.30F * length &&
          cross >= .90F * breadth && cross <= 1.10F * breadth;
    };
    if (config_.road3_vehicle_weak_recovery_refine && (weak_vehicle || strong_trail()) &&
        verified_support_reference && plan.motion_prediction_confident &&
        plan.motion_velocity_age_ms >= 0 &&
        plan.motion_velocity_age_ms <= config_.motion_search_confidence_ms &&
        !plan.camera_motion_applied && !plan.detector_same_class_ambiguous &&
        !selected.observation.edge_clip && !touches_image_boundary(plan.motion_predicted_bbox, frame_size_) &&
        bbox.height == selected.observation.bbox.height &&
        trim_recovery_trail(bbox, *center_reference, plan)) {
      // When fusion pulled the leading edge backwards, recover only the
      // distance independently supported by the decoder and projected box.
      if (config_.road3_vehicle_tight_output && selected.observation.decoded_bbox) {
        const auto& raw = *selected.observation.decoded_bbox;
        const bool vertical = std::abs(plan.motion_velocity_y) > std::abs(plan.motion_velocity_x);
        const bool positive = (vertical ? plan.motion_velocity_y : plan.motion_velocity_x) > 0;
        const float len = vertical ? bbox.height : bbox.width;
        const auto edge = [vertical, positive](const BBox& b) {
          const float start = vertical ? b.y : b.x;
          return positive ? start + (vertical ? b.height : b.width) : -start;
        };
        const float advance = std::min(edge(raw), edge(*center_reference)) - edge(bbox);
        if (advance > 0 && advance <= .10F*len &&
            std::abs(edge(raw) - edge(*center_reference)) <= .20F*len) {
          auto adjusted = bbox;
          (vertical ? adjusted.y : adjusted.x) += positive ? advance : -advance;
          if (!touches_image_boundary(adjusted, frame_size_)) bbox = adjusted;
        }
      }
      output.selected_observation_bbox = selected.observation.bbox;
      output.weak_recovery_trail_trimmed = true;
      if (config_.road3_vehicle_resume_fit && config_.road3_vehicle_weak_template_guard) {
        const bool vertical = std::abs(plan.motion_velocity_y) > std::abs(plan.motion_velocity_x);
        const float speed = vertical ? plan.motion_velocity_y : plan.motion_velocity_x;
        recovery->trim_direction = (vertical ? 2 : 1) * (speed > 0.F ? 1 : -1);
      }
    }
  }
  // Remove vertical spill only when verified detector support and an
  // independent, still trusted trajectory agree on the same lane.
  if (following_passage(plan, 800) && output.recovery_support_reference &&
      !touches_image_boundary(bbox, frame_size_)) {
    const auto& prior = plan.motion_predicted_bbox;
    const auto& support = *output.recovery_support_reference;
    const float sy = support.y + .5F * support.height;
    const float py = prior.y + .5F * prior.height;
    if (std::abs(sy - py) <= .10F * prior.height && bbox_iou(support, prior) >= .50F &&
        std::abs(sy - bbox.y - .5F * bbox.height) >= .10F * prior.height &&
        bbox.height >= 1.05F * prior.height) {
      const BBox extent{0, 0, std::min(bbox.width, 1.2F * prior.width), prior.height};
      bbox = centered_box(bbox.x + .5F * bbox.width, sy, extent, frame_size_);
      output.recovery_detector_center_fused = output.recovery_supported_center_fused = true;
    }
  }
  // Preserve the precedence of the existing edge, trail and lane rules.
  // Fit the first confirmed crop before it seeds motion, scale and STAGED.
  if (config_.road3_vehicle_passage_fit &&
      config_.vehicle_passage_enabled(target_class_.target_class_id) &&
      verified_support_reference &&
      !output.weak_recovery_trail_trimmed && !plan.detector_same_class_ambiguous &&
      !selected.observation.edge_clip && !touches_image_boundary(bbox, frame_size_) &&
      !touches_image_boundary(plan.motion_predicted_bbox, frame_size_)) {
    const auto& ref = *output.recovery_support_reference;
    std::optional<BBox> fitted;
    if (following_passage(plan, 1200))
      fitted = fit_vehicle_return(bbox, plan.motion_predicted_bbox, ref,
                                  output.recovery_detector_center_fused);
    if (!fitted && config_.road3_vehicle_long_body && plan.vehicle_wide_context &&
        vehicle_rear_motion_ && following_passage(plan, 1800)) {
      fitted = fit_long_vehicle_return(bbox, plan.motion_predicted_bbox, ref,
                                      output.recovery_detector_center_fused);
      if (fitted && touches_image_boundary(*fitted, frame_size_)) fitted.reset();
    }
    if (!fitted && config_.road3_vehicle_long_return && config_.road3_vehicle_occlusion_trend &&
        config_.road3_vehicle_long_body && vehicle_transverse_ && vehicle_rear_motion_ &&
        !plan.vehicle_camera_input && following_passage(plan, 1450)) {
      // A vertical occluder and a neighbouring lane can be included in
      // a single tall response. Correct only after independent support
      // agrees with the frozen extent and the accepted location.
      const auto& prior = plan.motion_predicted_bbox;
      if (prior.width > 2.4F * prior.height && prior.width > 300.F &&
          bbox.height > 1.28F * prior.height && bbox.width < 1.45F * prior.width &&
          ref.height > .85F * prior.height && ref.height < 1.35F * prior.height &&
          ref.width > .73F * prior.width && ref.width < 1.2F * prior.width &&
          bbox_iou(prior, ref) > .42F && bbox_iou(bbox, ref) > .42F) {
        const float w = .5F * (ref.width + prior.width);
        const float h = prior.height;
        fitted = BBox{ref.x + .5F * (ref.width - w), ref.y + .5F * (ref.height - h), w, h};
        if (touches_image_boundary(*fitted, frame_size_)) fitted.reset();
      }
    }
    if (!fitted && config_.road3_vehicle_occlusion_trend && config_.road3_vehicle_long_body &&
        !vehicle_transverse_ && vehicle_rear_motion_ && !plan.vehicle_camera_input &&
        following_passage(plan, 1250)) {
      // The trailer and detector can both include a tall occluder. Keep
      // the old height only when length and position still agree.
      const auto& prior = plan.motion_predicted_bbox;
      if (prior.width >= 1.8F * prior.height && bbox.height >= 1.18F * prior.height &&
          ref.height >= 1.08F * prior.height && ref.width <= 1.05F * prior.width &&
          bbox_iou(ref, prior) > .50F && bbox_iou(bbox, prior) > .45F) {
        const float w = .5F * (prior.width + ref.width);
        const float y = .5F * (prior.y + ref.y) + .25F * (ref.height - prior.height);
        fitted = BBox{.5F * (prior.x + ref.x), y, w, prior.height};
        if (touches_image_boundary(*fitted, frame_size_)) fitted.reset();
      }
    }
    if (fitted) {
      bbox = *fitted;
      output.recovery_passage_fitted = true;
      output.recovery_detector_center_fused = output.recovery_supported_center_fused = true;
    }
  }
  // Adjust the first already-verified strong return only. A coasting
  // patch, a tentative peak or weak support cannot change the seed.
  if (config_.road3_vehicle_overlap_guard && strong_support && plan.vehicle_patch &&
      following_passage(plan, 1650) &&
      config_.road3_vehicle_lane_guard && plan.vehicle_patch_fit &&
      !plan.vehicle_camera_input && !plan.detector_same_class_ambiguous &&
      !output.weak_recovery_trail_trimmed && !output.recovery_passage_fitted &&
      !selected.observation.edge_clip && verified_support_reference &&
      !touches_image_boundary(*plan.vehicle_patch, frame_size_) &&
      !touches_image_boundary(plan.motion_predicted_bbox, frame_size_) &&
      bbox_iou(*plan.vehicle_patch, bbox) > .35F &&
      bbox_iou(*plan.vehicle_patch, *output.recovery_support_reference) > .24F &&
      bbox_iou(*plan.vehicle_patch, plan.motion_predicted_bbox) > .55F &&
      std::abs(plan.motion_velocity_x) > 1.F * plan.motion_predicted_bbox.width &&
      std::abs(plan.motion_velocity_x) < 2.40F * plan.motion_predicted_bbox.width) {
    const auto& q = *plan.vehicle_patch;
    const auto mix = [](float a, float b) { return .15F * a + .85F * b; };
    bbox = {mix(bbox.x, q.x), mix(bbox.y, q.y), mix(bbox.width, q.width),
            mix(bbox.height, q.height)};
    output.selected_observation_bbox = selected.observation.bbox;
    output.recovery_patch_fitted = true;
  }
  recovery_rollback_.front().stage_x = bbox.x + .5F * bbox.width;
  recovery->bbox = bbox;
  recovery->display_bbox = stabilize_accepted_center(plan, bbox, bbox, true, output);
  if (output.recovery_detector_center_fused)
    output.selected_observation_bbox = selected.observation.bbox;
  recovery->motion.initialize(bbox, plan.timestamp_ms, frame_size_.width, frame_size_.height);
  if (following_passage(plan, config_.motion_search_confidence_ms) &&
      !touches_image_boundary(bbox, frame_size_)) {
    // A confirmed long-body return can lack detector support. Continue
    // only a closely aligned, independently fitted trajectory. Holding
    // the snapshot preserves its original velocity evidence timestamp.
    const float overlap = bbox_iou(plan.motion_predicted_bbox, bbox);
    const bool aligned_roi = config_.road3_vehicle_occlusion_trend &&
        plan.unclassified_long_roi && vehicle_transverse_ && vehicle_rear_motion_ &&
        !plan.vehicle_camera_input && !plan.unknown_appearance_mismatch && overlap >= .65F;
    if (aligned_roi || (output.recovery_support_reference && overlap >= .30F))
      recovery->motion.hold_trusted_trend(motion_.snapshot(plan.timestamp_ms));
  }
  recovery->occlusion_decision = recovery->occlusion_evidence.observe(
      OcclusionEvidenceInput{bbox, bbox, selected.observation.metrics, true, false, false});
  recovery->width_scale.filtered = recovery->width_scale.emitted = bbox.width;
  recovery->height_scale.filtered = recovery->height_scale.emitted = bbox.height;
  output.tracking_bbox = bbox;
  output.display_bbox = recovery->display_bbox;
  output.control_bbox = bbox;
  output.bbox = output.display_bbox;
  pending_recovery_acceptance_ = std::move(recovery);
  output.accepted = true;
  output.reacquired = true;
  output.motion_update_valid = true;
  output.control_valid = true;
  output.accepted_observation_path = AcceptedObservationPath::kSearchReacquisition;
  output.template_action = TemplateAction::kStageRecent;
  output.mode = TrackingMode::kTracking;
  output.motion_control_authorized = false;
}

void LongTermController::apply_recovery_acceptance() noexcept {
  auto& recovery = *pending_recovery_acceptance_;
  weak_vehicle_probation_ = recovery.weak_vehicle;
  weak_vehicle_split_frames_ = 0;
  trial_trim_direction_ = recovery.trim_direction;
  trial_consistent_frames_ = trial_offset_axis_ = 0;
  static_assert(std::is_nothrow_move_assignable_v<MotionEstimator>);
  static_assert(std::is_nothrow_move_assignable_v<OcclusionEvidenceTracker>);
  static_assert(std::is_nothrow_move_assignable_v<DimensionScaleState>);
  motion_ = std::move(recovery.motion);
  occlusion_evidence_ = std::move(recovery.occlusion_evidence);
  occlusion_decision_ = recovery.occlusion_decision;
  width_scale_state_ = std::move(recovery.width_scale);
  height_scale_state_ = std::move(recovery.height_scale);
  current_bbox_ = recovery.bbox;
  display_bbox_ = recovery.display_bbox;
  last_trusted_timestamp_ms_ = last_timestamp_ms_;
  unaccepted_since_ms_.reset();
  motion_search_active_ = false;
  loss_start_ms_.reset();
  recovery_conflict_seen_ = false;
  conflict_detector_refresh_sent_ = false;
  hold_used_for_loss_ = false;
  hold_remaining_frames_ = 0;
  occlusion_coast_age_frames_ = 0;
  coast_probe_candidate_.reset();
  frozen_scale_reference_.reset();
  occlusion_suspicion_frames_ = 0;
  response_baseline_.reset_after_recovery();
  reset_motion_input_gate();
  motion_last_clean_trend_ = motion_.snapshot(last_timestamp_ms_);
  search_motion_reference_ = motion_.snapshot(last_timestamp_ms_);
  search_motion_reference_held_ = false;
  search_motion_clean_since_ms_.reset();
  confirmations_.clear();
  active_detector_candidate_.reset();
  detector_candidates_.clear();
  invalidate_unified_recovery();
  mode_ = TrackingMode::kTracking;
  last_output_mode_ = mode_;
  last_output_phase_ = TrackingPhase::kTracking;
  consecutive_unreliable_frames_ = 0;
}

void LongTermController::reset_motion_input_gate() noexcept {
  motion_residual_history_.clear();
  motion_recent_residuals_.clear();
  motion_freeze_since_ms_.reset();
  motion_clean_since_ms_.reset();
  motion_frozen_response_reference_.reset();
  motion_last_clean_trend_.reset();
  motion_risk_streak_ = 0;
  motion_response_drop_since_ms_.reset();
}

bool LongTermController::motion_input_allows_correction(
    const SearchPlan& plan, const EvaluatedObservation& selected,
    const ResponseBaselineEvaluation& response, ControllerOutput& output) {
  if (selected.observation.template_kind != TemplateKind::kRecent) {
    motion_risk_streak_ = 0;
    return !motion_freeze_since_ms_;
  }
  if (plan.suspected_detector_guard &&
      selected.quality == QualityLevel::kReliable) {
    if (plan.visual_probe_target_corrob && motion_last_clean_trend_) {
      // The detector corroborates the position, not the velocity of a
      // shrinking Recent observation. Reanchor the crop at that observation
      // while carrying forward the last clean trajectory.
      const MotionSnapshot trend = *motion_last_clean_trend_;
      if (motion_freeze_since_ms_) {
        output.motion_freeze_age_ms = plan.timestamp_ms - *motion_freeze_since_ms_;
        output.motion_freeze_cleared = true;
        reset_motion_input_gate();
      } else {
        motion_risk_streak_ = 0;
        motion_response_drop_since_ms_.reset();
      }
      motion_.reanchor_preserving_velocity(output.tracking_bbox,
                                           trend, plan.timestamp_ms);
      motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
      output.motion_update_valid = true;
      output.motion_gate_reason = "VISUAL_TARGET_REANCHOR";
      return false;
    }
    if (motion_freeze_since_ms_ && !motion_last_clean_trend_) return false;
    if (motion_freeze_since_ms_) {
      output.motion_freeze_age_ms = plan.timestamp_ms - *motion_freeze_since_ms_;
      motion_.reanchor_preserving_velocity(output.tracking_bbox,
          *motion_last_clean_trend_, plan.timestamp_ms);
      reset_motion_input_gate();
      motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
      output.motion_update_valid = true;
      output.motion_freeze_cleared = true;
      output.motion_gate_reason = "DETECTOR_SUPPORTED_REANCHOR";
      return false;
    }
    motion_risk_streak_ = 0;
    motion_response_drop_since_ms_.reset();
    output.motion_gate_reason = "DETECTOR_SUPPORTED_RECENT";
    return true;
  }
  if (!response.reference && !motion_frozen_response_reference_) {
    motion_residual_history_.push_back(selected.center_residual);
    if (motion_residual_history_.size() >
        static_cast<std::size_t>(config_.occlusion_reference_window)) {
      motion_residual_history_.erase(motion_residual_history_.begin());
    }
    motion_risk_streak_ = 0;
    motion_response_drop_since_ms_.reset();
    return !motion_freeze_since_ms_;
  }
  const auto& metrics = selected.observation.metrics;
  const ResponseReference& reference = motion_frozen_response_reference_
      ? *motion_frozen_response_reference_ : *response.reference;
  const bool psr_drop = reference.psr > 0.0F &&
      metrics.psr <= reference.psr * (1.0F - config_.response_psr_drop_ratio);
  const bool apce_drop = reference.apce > 0.0F &&
      metrics.apce <= reference.apce * (1.0F - config_.response_apce_drop_ratio);
  const bool margin_drop = metrics.peak_margin < reference.peak_margin &&
      reference.peak_margin - metrics.peak_margin >= config_.occlusion_peak_margin_drop;
  const int drops = static_cast<int>(psr_drop) + static_cast<int>(apce_drop) +
                    static_cast<int>(margin_drop);
  if (motion_freeze_since_ms_) {
    if (drops != 0) {
      motion_clean_since_ms_.reset();
      output.motion_gate_reason = "FROZEN_RESPONSE_DEGRADED";
    } else {
      if (!motion_clean_since_ms_) motion_clean_since_ms_ = plan.timestamp_ms;
      output.motion_gate_reason = "FROZEN_CLEAN_PENDING";
      if (plan.timestamp_ms - *motion_clean_since_ms_ >= config_.suspicion_clear_ms) {
        output.motion_freeze_age_ms = plan.timestamp_ms - *motion_freeze_since_ms_;
        motion_.reanchor_preserving_velocity(output.tracking_bbox,
            *motion_last_clean_trend_, plan.timestamp_ms);
        reset_motion_input_gate();
        motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
        output.motion_update_valid = true;
        output.motion_freeze_cleared = true;
        output.motion_gate_reason = "REANCHORED";
      }
    }
    return false;
  }
  bool innovation_outlier = false;
  if (motion_residual_history_.size() >=
      static_cast<std::size_t>(config_.occlusion_min_reference_samples)) {
    std::vector<float> sorted(motion_residual_history_.begin(),
                              motion_residual_history_.end());
    std::sort(sorted.begin(), sorted.end());
    const float median = sorted[sorted.size() / 2];
    innovation_outlier = selected.center_residual > 2.0F * median;
  }
  if (drops == 0) motion_response_drop_since_ms_.reset();
  else if (!motion_response_drop_since_ms_) {
    motion_response_drop_since_ms_ = plan.timestamp_ms;
  }
  motion_recent_residuals_.push_back(selected.center_residual);
  if (motion_recent_residuals_.size() > 3) {
    motion_recent_residuals_.erase(motion_recent_residuals_.begin());
  }
  const bool innovation_rising = motion_recent_residuals_.size() == 3 &&
      motion_recent_residuals_[0] < motion_recent_residuals_[1] &&
      motion_recent_residuals_[1] < motion_recent_residuals_[2];
  const float box_scale = std::sqrt(std::max(1.0F,
      plan.predicted_bbox.width * plan.predicted_bbox.height));
  const float elapsed_s = static_cast<float>(std::min(
      plan.timestamp_ms - last_timestamp_ms_, config_.motion_max_dt_ms)) / 1000.0F;
  const float predicted_travel =
      std::hypot(plan.motion_velocity_x, plan.motion_velocity_y) * elapsed_s;
  const bool innovation_exceeds_travel =
      selected.center_residual * box_scale >
      3.0F * std::max(predicted_travel, 0.01F * box_scale);
  if (drops > 0 && innovation_outlier) {
    ++motion_risk_streak_;
    output.motion_gate_reason = "RESPONSE_AND_INNOVATION_RISK";
  } else {
    motion_risk_streak_ = 0;
    if (drops > 0) output.motion_gate_reason = "RESPONSE_RISK_ONLY";
    else if (innovation_outlier) output.motion_gate_reason = "INNOVATION_RISK_ONLY";
  }
  if (motion_response_drop_since_ms_ &&
      plan.timestamp_ms - *motion_response_drop_since_ms_ >=
          config_.suspicion_enter_ms &&
      motion_risk_streak_ >= 2 &&
      innovation_rising && innovation_exceeds_travel &&
      motion_last_clean_trend_ && response.reference) {
    motion_freeze_since_ms_ = plan.timestamp_ms;
    motion_frozen_response_reference_ = *response.reference;
    search_motion_reference_ = *motion_last_clean_trend_;
    search_motion_reference_held_ = true;
    search_motion_clean_since_ms_.reset();
    motion_.hold_trusted_trend(*motion_last_clean_trend_);
    output.motion_freeze_started = true;
    output.motion_gate_reason = "FREEZE_PERSISTENT_RESPONSE_AND_INNOVATION";
    return false;
  }
  if (drops == 0) {
    motion_residual_history_.push_back(selected.center_residual);
    if (motion_residual_history_.size() >
        static_cast<std::size_t>(config_.occlusion_reference_window)) {
      motion_residual_history_.erase(motion_residual_history_.begin());
    }
  }
  return true;
}

void LongTermController::accept_observation(
    const SearchPlan& plan, const EvaluatedObservation& selected,
    AcceptedObservationPath acceptance_path, ControllerOutput& output,
    const ResponseBaselineEvaluation& response,
    bool response_continuity_reanchor) {
  const bool paired_reanchor =
      acceptance_path == AcceptedObservationPath::kPairedTrackletReanchor;
  const bool full_object_reanchor =
      plan.full_object_tracker_reanchor_bbox &&
      selected.observation.template_kind == TemplateKind::kRecent &&
      selected.quality == QualityLevel::kReliable &&
      (acceptance_path == AcceptedObservationPath::kDirect || paired_reanchor);
  const auto shrink_reanchor_bbox = plan.detector_pair_shrink_reanchor_bbox
      ? plan.detector_pair_shrink_reanchor_bbox
      : plan.visual_pair_shrink_reanchor_bbox;
  const bool visual_shrink_reanchor =
      shrink_reanchor_bbox &&
      std::fabs(selected.observation.bbox.x - shrink_reanchor_bbox->x) < 0.01F &&
      std::fabs(selected.observation.bbox.y - shrink_reanchor_bbox->y) < 0.01F &&
      std::fabs(selected.observation.bbox.width - shrink_reanchor_bbox->width) < 0.01F &&
      std::fabs(selected.observation.bbox.height - shrink_reanchor_bbox->height) < 0.01F &&
      selected.observation.template_kind == TemplateKind::kRecent &&
      selected.quality == QualityLevel::kReliable &&
      acceptance_path == AcceptedObservationPath::kDirect;
  const bool reacquired =
      acceptance_path != AcceptedObservationPath::kDirect &&
      acceptance_path != AcceptedObservationPath::kShortConfirmation &&
      !paired_reanchor;
  DimensionScaleState next_width = width_scale_state_;
  DimensionScaleState next_height = height_scale_state_;
  if (reacquired || paired_reanchor) {
    reset_scale_evidence(next_width);
    reset_scale_evidence(next_height);
  }
  BBox scaled_bbox = stabilize_accepted_bbox(
      selected.observation.bbox, next_width, next_height);
  if (!legacy_anchor_observations_ &&
      selected.observation.template_kind == TemplateKind::kRecent) {
    const bool verified_response_reanchor = paired_reanchor &&
        response_continuity_reanchor &&
        config_.response_continuity_reanchor_raw_size_enabled;
    if (!verified_response_reanchor)
      scaled_bbox = bound_recent_scale(scaled_bbox, plan.timestamp_ms);
    next_width.emitted = scaled_bbox.width;
    next_height.emitted = scaled_bbox.height;
  }
  const bool align_initial_shape = selected.align_initial_shape &&
      acceptance_path == AcceptedObservationPath::kDirect;
  if (align_initial_shape) {
    // Trust only the previous accepted extent, confirmed by this frame.
    // Keep the current center and the usual single-step dimension limits.
    const auto prior = constrain_tracker_observation_dimensions(
        *selected.observation.prior_visual_bbox, current_bbox_, frame_size_);
    scaled_bbox = centered_box(scaled_bbox.x + 0.5F * scaled_bbox.width,
                               scaled_bbox.y + 0.5F * scaled_bbox.height,
                               prior, frame_size_);
    reset_scale_evidence(next_width);
    reset_scale_evidence(next_height);
    next_width.filtered = next_width.emitted = scaled_bbox.width;
    next_height.filtered = next_height.emitted = scaled_bbox.height;
    // An elongated target may need a second bounded step. It must earn
    // another reliable frame first and cannot reverse the short axis.
    using Axis = SquareSeed::ShortAxis;
    if (square_seed_->aligned_axis == Axis::kUnset) {
      square_seed_->aligned_axis = prior.width < current_bbox_.width
          ? Axis::kWidth : Axis::kHeight;
    } else {
      square_seed_.reset();
    }
    output.unknown_geometry_reason = "INITIAL_SHAPE_ALIGNED";
    output.unknown_geometry_reference = current_bbox_;
    output.unknown_learning_paused = true;
  }
  if (plan.visual_probe_target_corrob && plan.visual_probe_reanchor_bbox &&
      selected.observation.template_kind == TemplateKind::kRecent &&
      acceptance_path == AcceptedObservationPath::kDirect) {
    // The two tracker heads and detector established the full visible extent.
    // Seed the next crop from that extent; keeping the old size-limited box
    // here immediately recreates the small-crop failure on the next frame.
    scaled_bbox = *plan.visual_probe_reanchor_bbox;
    reset_scale_evidence(next_width);
    reset_scale_evidence(next_height);
    next_width.filtered = next_width.emitted = scaled_bbox.width;
    next_height.filtered = next_height.emitted = scaled_bbox.height;
  }
  if (full_object_reanchor) {
    // The confirmed detector crop exposed the complete object, but the new
    // geometry is the mean of two reliable NanoTrack decoded heads. Release
    // the previous small-box size limiter so the next search stays on it.
    scaled_bbox = *plan.full_object_tracker_reanchor_bbox;
    reset_scale_evidence(next_width);
    reset_scale_evidence(next_height);
    next_width.filtered = next_width.emitted = scaled_bbox.width;
    next_height.filtered = next_height.emitted = scaled_bbox.height;
  }
  if (visual_shrink_reanchor) {
    scaled_bbox = *shrink_reanchor_bbox;
    reset_scale_evidence(next_width);
    reset_scale_evidence(next_height);
    next_width.filtered = next_width.emitted = scaled_bbox.width;
    next_height.filtered = next_height.emitted = scaled_bbox.height;
  }
  const bool detector_verified_scale =
      plan.detector_verified_scale_bbox &&
      selected.observation.template_kind == TemplateKind::kRecent &&
      selected.quality == QualityLevel::kReliable &&
      acceptance_path == AcceptedObservationPath::kDirect;
  if (detector_verified_scale) {
    scaled_bbox = *plan.detector_verified_scale_bbox;
    reset_scale_evidence(next_width);
    reset_scale_evidence(next_height);
    next_width.filtered = next_width.emitted = scaled_bbox.width;
    next_height.filtered = next_height.emitted = scaled_bbox.height;
  }
  output.tracking_bbox = scaled_bbox;
  output.display_bbox = stabilize_accepted_center(
      plan, selected.observation.bbox, scaled_bbox, reacquired, output);
  output.control_bbox = output.tracking_bbox;
  output.bbox = output.display_bbox;
  output.accepted = true;
  output.control_valid = true;
  output.reacquired = reacquired;
  output.accepted_observation_path = acceptance_path;
  // Any accepted observation closes an exhausted coast episode. A true
  // reacquisition additionally resets its evidence and motion state below.
  hold_used_for_loss_ = false;
  hold_remaining_frames_ = 0;
  occlusion_coast_age_frames_ = 0;
  coast_probe_candidate_.reset();
  frozen_scale_reference_.reset();
  if (loss_start_ms_ || paired_reanchor) response_baseline_.reset_after_recovery();
  if (reacquired || paired_reanchor ||
      (!legacy_anchor_observations_ && loss_start_ms_)) {
    if (motion_freeze_since_ms_) {
      output.motion_freeze_cleared = true;
      output.motion_freeze_age_ms = plan.timestamp_ms - *motion_freeze_since_ms_;
      output.motion_gate_reason = "REACQUIRED";
    }
    motion_.initialize(output.tracking_bbox, plan.timestamp_ms,
                       frame_size_.width, frame_size_.height);
    reset_motion_input_gate();
    motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
    output.motion_update_valid = true;
    occlusion_evidence_.reset();
    occlusion_suspicion_frames_ = 0;
    occlusion_decision_ = occlusion_evidence_.observe(OcclusionEvidenceInput{
        output.tracking_bbox, output.tracking_bbox,
        selected.observation.metrics, true, false, false});
  } else {
    if (detector_verified_scale || align_initial_shape) {
      const MotionSnapshot trend = motion_last_clean_trend_.value_or(
          motion_.snapshot(plan.timestamp_ms));
      motion_.reanchor_preserving_velocity(output.tracking_bbox, trend,
                                           plan.timestamp_ms);
      reset_motion_input_gate();
      motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
      output.motion_update_valid = true;
      output.motion_gate_reason = align_initial_shape
          ? "INITIAL_SHAPE_ALIGNED" : "DETECTOR_VERIFIED_SCALE";
    } else if (visual_shrink_reanchor) {
      // A long tentative episode may have no matching motion prediction.
      // Its large-box velocity is also a poor seed for the verified small
      // tracker box, so restart motion at the two-head position.
      motion_.initialize(output.tracking_bbox, plan.timestamp_ms,
                         frame_size_.width, frame_size_.height);
      reset_motion_input_gate();
      motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
      output.motion_update_valid = true;
      output.motion_gate_reason = plan.detector_pair_shrink_reanchor_bbox
          ? "DETECTOR_PAIR_SHRINK_REANCHOR" : "VISUAL_PAIR_SHRINK_REANCHOR";
    } else if (full_object_reanchor) {
      const MotionSnapshot trend = motion_last_clean_trend_.value_or(
          motion_.snapshot(plan.timestamp_ms));
      if (motion_freeze_since_ms_) {
        output.motion_freeze_cleared = true;
        output.motion_freeze_age_ms =
            plan.timestamp_ms - *motion_freeze_since_ms_;
      }
      motion_.reanchor_preserving_velocity(output.tracking_bbox, trend,
                                           plan.timestamp_ms);
      reset_motion_input_gate();
      motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
      output.motion_update_valid = true;
      output.motion_gate_reason = "FULL_OBJECT_TRACKER_REANCHOR";
    } else if (motion_input_allows_correction(plan, selected, response, output)) {
      motion_.correct(output.tracking_bbox, plan.timestamp_ms);
      output.motion_update_valid = true;
      output.motion_correction_applied = true;
      if (plan.suspected_detector_guard ||
          (!response.psr_drop && !response.apce_drop &&
           !response.peak_margin_drop)) {
        motion_last_clean_trend_ = motion_.snapshot(plan.timestamp_ms);
      }
    }
  }
  motion_.end_search();
  motion_search_active_ = false;
  width_scale_state_ = std::move(next_width);
  height_scale_state_ = std::move(next_height);
  current_bbox_ = output.tracking_bbox;
  last_trusted_timestamp_ms_ = plan.timestamp_ms;
  display_bbox_ = output.display_bbox;
  loss_start_ms_.reset();
  recovery_conflict_seen_ = false;
  conflict_detector_refresh_sent_ = false;
  confirmations_.clear();
  active_detector_candidate_.reset();
  detector_candidates_.clear();
  if (uses_unified_recovery() && reacquired) invalidate_unified_recovery();
  mode_ = TrackingMode::kTracking;
  output.mode = mode_;
  ++stable_frames_;
  consecutive_unreliable_frames_ = 0;
  // As in ordinary recovery, an old staged recent template cannot be
  // committed using evidence from a different tracking episode.
  if (reacquired && recent_probation_) {
    output.template_action = TemplateAction::kRollbackRecent;
  }
}

LongTermController::DetectorIngestResult
LongTermController::ingest_detector_batch(
    const SearchPlan& plan,
    const std::optional<DetectorBatch>& batch) {
  DetectorIngestResult result;
  if (!batch) return result;

  result.diagnostics.reserve(batch->candidates.size());
  for (const DetectorCandidate& candidate : batch->candidates) {
    DetectorCandidateDiagnostic diagnostic;
    diagnostic.candidate = candidate;
    diagnostic.drawable = valid_candidate(candidate, frame_size_);
    if (candidate.class_id < 0) {
      diagnostic.class_disposition = DetectorClassDisposition::kInvalidClass;
    } else if (target_class_.status == TargetClassStatus::kUnknown ||
               !target_class_.target_class_allows_recovery ||
               !target_class_.target_class_id || *target_class_.target_class_id < 0) {
      diagnostic.class_disposition = DetectorClassDisposition::kTargetUnknown;
    } else {
      diagnostic.class_disposition = candidate.class_id == *target_class_.target_class_id
          ? DetectorClassDisposition::kMatch : DetectorClassDisposition::kMismatch;
    }
    if (!diagnostic.drawable || candidate.class_id < 0) {
      diagnostic.rejection = DetectorCandidateRejection::kInvalid;
    }
    result.diagnostics.push_back(diagnostic);
  }

  const auto reject_eligible_candidates =
      [&](DetectorCandidateRejection rejection) {
        for (DetectorCandidateDiagnostic& diagnostic : result.diagnostics) {
          if (diagnostic.rejection != DetectorCandidateRejection::kInvalid) {
            diagnostic.rejection = rejection;
          }
        }
      };

  const bool unified = uses_unified_recovery();
  if (batch->generation != detector_eligibility_generation_) {
    const bool invalidated_by_coast = !unified &&
        batch->generation >= detector_session_generation_ &&
        batch->generation < detector_eligibility_generation_;
    reject_eligible_candidates(invalidated_by_coast
        ? DetectorCandidateRejection::kHoldInvalidated
        : DetectorCandidateRejection::kGenerationInvalidated);
    result.status = DetectorBatchStatus::kInvalid;
    return result;
  }
  if (!last_detector_request_frame_ || !last_detector_request_ms_ ||
      (unified && batch->source_frame_id == last_consumed_detector_frame_) ||
      batch->source_frame_id != *last_detector_request_frame_ ||
      batch->source_timestamp_ms != *last_detector_request_ms_) {
    reject_eligible_candidates(DetectorCandidateRejection::kFrameMismatch);
    result.status = DetectorBatchStatus::kFrameMismatch;
    return result;
  }
  const std::int64_t age = plan.timestamp_ms - batch->source_timestamp_ms;
  if (age < 0 || age > config_.detector_stale_ms) {
    reject_eligible_candidates(DetectorCandidateRejection::kStale);
    result.status = DetectorBatchStatus::kStale;
    if (unified) {
      invalidate_unified_recovery();
      recovery_candidates_.expire(plan.frame_id, plan.timestamp_ms,
                                  detector_eligibility_generation_);
    }
    return result;
  }
  if (plan.mode == TrackingMode::kOcclusionHold) {
    reject_eligible_candidates(DetectorCandidateRejection::kHoldInvalidated);
    result.status = DetectorBatchStatus::kInvalid;
    return result;
  }
  if (unified) {
    if (!loss_start_ms_) {
      reject_eligible_candidates(DetectorCandidateRejection::kGenerationInvalidated);
      result.status = DetectorBatchStatus::kInvalid;
      return result;
    }
    last_consumed_detector_frame_ = batch->source_frame_id;
  }
  struct PositionedCandidate {
    std::size_t diagnostic_index = 0;
    float center_ratio = 0.0F;
    int tier = 0;
  };
  std::vector<PositionedCandidate> positioned;
  std::size_t geometry_valid_count = 0;
  std::size_t class_valid_count = 0;
  positioned.reserve(batch->candidates.size());
  for (std::size_t index = 0; index < batch->candidates.size(); ++index) {
    const DetectorCandidate& candidate = batch->candidates[index];
    DetectorCandidateDiagnostic& diagnostic = result.diagnostics[index];
    if (diagnostic.rejection == DetectorCandidateRejection::kInvalid) continue;
    ++geometry_valid_count;
    diagnostic.batch_eligible = true;
    if (diagnostic.class_disposition == DetectorClassDisposition::kTargetUnknown) {
      diagnostic.rejection = DetectorCandidateRejection::kTargetClassUnknown;
      continue;
    }
    if (diagnostic.class_disposition == DetectorClassDisposition::kMismatch) {
      diagnostic.rejection = DetectorCandidateRejection::kClassMismatch;
      continue;
    }
    const int tier = config_.detector_profile.tiered_recovery()
        ? config_.detector_profile.recovery_tier(candidate.class_id, candidate.confidence)
        : 1;
    if (tier == 0) {
      diagnostic.rejection = DetectorCandidateRejection::kLowConfidence;
      continue;
    }
    ++class_valid_count;
    const BBox request_motion = last_detector_request_motion_bbox_.value_or(
        plan.motion_predicted_bbox);
    const float request_center_x =
        request_motion.x + 0.5F * request_motion.width;
    const float request_center_y =
        request_motion.y + 0.5F * request_motion.height;
    const float current_center_x =
        plan.motion_predicted_bbox.x + 0.5F * plan.motion_predicted_bbox.width;
    const float current_center_y =
        plan.motion_predicted_bbox.y + 0.5F * plan.motion_predicted_bbox.height;
    BBox projected = candidate.bbox;
    projected.x += current_center_x - request_center_x;
    projected.y += current_center_y - request_center_y;
    projected = clip_bbox(projected, frame_size_.width, frame_size_.height);
    if (projected.width <= 0.0F || projected.height <= 0.0F) {
      diagnostic.rejection = DetectorCandidateRejection::kPositionRejected;
      ++result.position_rejected_count;
      continue;
    }
    diagnostic.projected_bbox = projected;
    const float center_ratio = frame_normalized_center_distance(
        projected, plan.motion_predicted_bbox, frame_size_);
    diagnostic.center_ratio = center_ratio;
    const float center_distance = std::hypot(
        projected.x + 0.5F * projected.width - current_center_x,
        projected.y + 0.5F * projected.height - current_center_y);
    // Translation uncertainty grows since the velocity was observed, including
    // time spent frozen before search began. Retain
    // the narrow initial identity gate, then expand it smoothly to one box
    // diagonal over the existing prediction-confidence horizon. Candidate
    // admission still requires independent tracker confirmation below.
    const float elapsed_fraction = config_.recovery_motion_gate_growth_enabled
        ? std::clamp(static_cast<float>(std::max(
                         plan.motion_search_age_ms, plan.motion_velocity_age_ms)) /
                         static_cast<float>(std::max<std::int64_t>(
                             1, config_.motion_search_confidence_ms)), 0.0F, 1.0F)
        : 0.0F;
    const float confident_motion_limit = 0.5F * (1.0F + elapsed_fraction) * std::hypot(
        plan.motion_predicted_bbox.width, plan.motion_predicted_bbox.height);
    const bool position_allowed = unified
        ? (!plan.motion_prediction_confident ||
           (!motion_freeze_since_ms_ && !config_.recovery_confident_motion_gate_enabled) ||
           center_distance <= confident_motion_limit + kPositionGateEpsilon)
        : center_ratio <=
              config_.detector_candidate_max_center_ratio + kPositionGateEpsilon;
    const bool tracker_supported = !position_allowed && unified &&
        (config_.recovery_tracker_supported_detector_enabled ||
         (config_.vehicle_passage_enabled(target_class_.target_class_id) &&
          plan.vehicle_patch && !plan.vehicle_history_interrupted && !plan.camera_motion_applied &&
          bbox_iou(projected, *plan.vehicle_patch) > .55F)) &&
        config_.detector_target_mode == DetectorTargetMode::kFullObject &&
        recovery_candidates_.tracker_agreement(projected).has_value();
    if (position_allowed || tracker_supported) {
      if (tracker_supported) ++result.tracker_supported_admissions;
      diagnostic.position_gate_pass = true;
      positioned.push_back(PositionedCandidate{index, center_ratio, tier});
    } else {
      diagnostic.rejection = DetectorCandidateRejection::kPositionRejected;
      ++result.position_rejected_count;
    }
  }
  if (geometry_valid_count == 0) {
    result.status = DetectorBatchStatus::kInvalid;
    return result;
  }
  if (class_valid_count == 0) {
    result.status = DetectorBatchStatus::kAccepted;
    return result;
  }
  result.position_valid_count = positioned.size();
  if (positioned.empty()) {
    result.status = DetectorBatchStatus::kPositionRejected;
    return result;
  }
  std::sort(positioned.begin(), positioned.end(),
            [&](const PositionedCandidate& first,
                const PositionedCandidate& second) {
    if (first.center_ratio != second.center_ratio) {
      return first.center_ratio < second.center_ratio;
    }
    return result.diagnostics[first.diagnostic_index].candidate.confidence >
           result.diagnostics[second.diagnostic_index].candidate.confidence;
  });
  // Check spatial dominance against the actual nearest two detections. A
  // stronger but distant box gets a probe, never the nearest-box privilege.
  const auto nearest = positioned.front();
  const auto second_distance = positioned.size() > 1 ? positioned[1].center_ratio : 0.0F;
  if (config_.detector_profile.tiered_recovery()) {
    std::stable_partition(positioned.begin(), positioned.end(),
                          [](const PositionedCandidate& item) { return item.tier == 2; });
  }
  const bool nearest_first = positioned.front().diagnostic_index == nearest.diagnostic_index;
  if (unified) {
    // A near detection with a clear spatial lead gets a short NanoTrack
    // verification window. Other priority detections remain alternatives;
    // distant overflow cannot veto that verification without tracker evidence.
    const bool separated_by_motion_gate =
        positioned.size() > 1 &&
        nearest.center_ratio <= 0.6F * config_.detector_candidate_max_center_ratio &&
        second_distance > 1.25F * config_.detector_candidate_max_center_ratio;
    const bool very_near_with_separated_rival =
        positioned.size() > 1 &&
        nearest.center_ratio <= 0.35F * config_.detector_candidate_max_center_ratio &&
        second_distance > config_.detector_candidate_max_center_ratio;
    const bool dominant_near_detector = nearest_first && plan.motion_prediction_confident &&
        positioned.size() > 1 &&
        nearest.center_ratio <= config_.detector_candidate_max_center_ratio &&
        (second_distance - nearest.center_ratio >
             config_.detector_candidate_max_center_ratio ||
         separated_by_motion_gate || very_near_with_separated_rival);
    const std::size_t considered = dominant_near_detector
        ? std::min(positioned.size(), config_.detector_max_candidates)
        : positioned.size();
    std::vector<std::optional<RecoveryCandidateKey>> keys(positioned.size());
    for (std::size_t index = 0; index < considered; ++index) {
      const auto& item = positioned[index];
      auto& diagnostic = result.diagnostics[item.diagnostic_index];
      DetectorCandidate candidate = diagnostic.candidate;
      candidate.bbox = *diagnostic.projected_bbox;
      std::optional<BBox> subtarget_region;
      BBox probe = candidate.bbox;
      if (config_.detector_target_mode == DetectorTargetMode::kSubtarget) {
        subtarget_region = candidate.bbox;
        probe = centered_box(candidate.bbox.x + 0.5F * candidate.bbox.width,
                             candidate.bbox.y + 0.5F * candidate.bbox.height,
                             current_bbox_, frame_size_);
      }
      keys[index] = recovery_candidates_.observe(
          RecoveryCandidateSource::kDetector, probe, candidate.confidence,
          batch->source_timestamp_ms, candidate.class_id, false, item.center_ratio,
          subtarget_region);
    }
    // A confident motion gate may leave one detector hypothesis. It still
    // needs fresh Recent/Safe verification; being nearest cannot authorize
    // control. Once prediction confidence expires, ordinary wide search resumes.
    const bool sole_motion_gated_detector =
        (motion_freeze_since_ms_ || config_.recovery_confident_motion_gate_enabled) &&
        plan.motion_prediction_confident && positioned.size() == 1;
    if ((dominant_near_detector || sole_motion_gated_detector) && keys.front()) {
      recovery_candidates_.focus_detector(*keys.front());
    }
    for (std::size_t index = 0; index < positioned.size(); ++index) {
      auto& diagnostic = result.diagnostics[positioned[index].diagnostic_index];
      const auto* retained = keys[index] ? recovery_candidates_.find(*keys[index]) : nullptr;
      if (retained && retained->from(RecoveryCandidateSource::kDetector)) {
        diagnostic.queued = true;
        diagnostic.candidate_id = retained->key.id;
      } else {
        diagnostic.rejection = DetectorCandidateRejection::kCapacityRejected;
      }
    }
    result.status = DetectorBatchStatus::kAccepted;
    return result;
  }
  if (positioned.size() > config_.detector_max_candidates) {
    for (std::size_t index = config_.detector_max_candidates;
         index < positioned.size(); ++index) {
      result.diagnostics[positioned[index].diagnostic_index].rejection =
          DetectorCandidateRejection::kCapacityRejected;
    }
    positioned.resize(config_.detector_max_candidates);
  }
  const bool dominant_nearest_candidate = nearest_first && positioned.size() >= 2 &&
      nearest.center_ratio <= kDominantNearestCandidateRatio * second_distance;
  detector_candidates_.clear();
  for (std::size_t positioned_index = 0;
       positioned_index < positioned.size(); ++positioned_index) {
    const PositionedCandidate& positioned_candidate = positioned[positioned_index];
    DetectorCandidateDiagnostic& diagnostic =
        result.diagnostics[positioned_candidate.diagnostic_index];
    DetectorCandidate candidate = diagnostic.candidate;
    candidate.bbox = *diagnostic.projected_bbox;
    QueuedDetectorCandidate queued;
    queued.id = next_detector_candidate_id_++;
    queued.candidate = candidate;
    queued.center_ratio = positioned_candidate.center_ratio;
    queued.same_class_candidates = static_cast<std::size_t>(std::count_if(
        positioned.begin(), positioned.end(),
        [&](const PositionedCandidate& other) {
          return result.diagnostics[other.diagnostic_index]
                     .candidate.class_id == candidate.class_id;
        }));
    queued.same_class_ambiguous =
        queued.same_class_candidates > 1 &&
        !(positioned_index == 0 && dominant_nearest_candidate);
    queued.source_frame_id = batch->source_frame_id;
    queued.source_timestamp_ms = batch->source_timestamp_ms;
    queued.generation = batch->generation;
    queued.probes = detector_probes(candidate.bbox);
    if (!queued.probes.empty()) {
      diagnostic.candidate_id = queued.id;
      diagnostic.queued = true;
      detector_candidates_.push_back(std::move(queued));
    } else {
      diagnostic.rejection = DetectorCandidateRejection::kCapacityRejected;
    }
  }
  result.status = DetectorBatchStatus::kAccepted;
  return result;
}

ControllerOutput LongTermController::finish_frame(
    const SearchPlan& plan,
    const std::vector<TrackerObservation>& observations,
    const std::optional<DetectorBatch>& detector_batch) try {
  // Consume the candidate before validating input: stale plans or malformed
  // template/frame identities must never retain a hit for a later confirm.
  const auto pending_coast_candidate = coast_probe_candidate_;
  coast_probe_candidate_.reset();
  if (!frame_open_ || plan.frame_id != active_plan_.frame_id ||
      plan.timestamp_ms != active_plan_.timestamp_ms) {
    if (pending_template_transition_) {
      resolve_template_transition(pending_template_transition_->transaction_id, false);
    }
    if (!frame_open_ && uses_unified_recovery()) {
      invalidate_unified_recovery();
      cancel_probation();
    }
    throw std::logic_error("finish_frame does not match active search plan");
  }
  ControllerOutput output;
  output.frame_id = plan.frame_id;
  output.target_class = target_class_;
  output.timestamp_ms = plan.timestamp_ms;
  output.mode = plan.mode;
  output.bbox = plan.predicted_bbox;
  output.tracking_bbox = plan.predicted_bbox;
  output.display_bbox = plan.predicted_bbox;
  output.control_bbox = plan.predicted_bbox;
  output.search_scale = plan.search_scale;
  output.hypothesis_source = plan.hypothesis_source;
  output.detector_candidate_id = plan.detector_candidate_id;
  output.detector_same_class_candidates =
      plan.detector_same_class_candidates;
  output.detector_same_class_ambiguous =
      plan.detector_same_class_ambiguous;
  output.detector_candidate_locked = plan.detector_candidate_locked;
  output.detector_probe_index = plan.detector_probe_index;
  output.search_hint = plan.search_hint;
  if (rollback_pending_) output.template_action = TemplateAction::kRollbackRecent;
  output.motion_search_age_ms = plan.motion_search_age_ms;
  output.motion_prediction_confident = plan.motion_prediction_confident;
  output.motion_velocity_x = plan.motion_velocity_x;
  output.motion_velocity_y = plan.motion_velocity_y;
  output.motion_acceleration_x = plan.motion_acceleration_x;
  output.motion_acceleration_y = plan.motion_acceleration_y;
  output.motion_scale_velocity_width = plan.motion_scale_velocity_width;
  output.motion_scale_velocity_height = plan.motion_scale_velocity_height;

  std::optional<EvaluatedObservation> anchor;
  std::optional<EvaluatedObservation> recent;
  std::optional<EvaluatedObservation> safe;
  std::optional<EvaluatedObservation> staged;
  std::optional<std::uint64_t> token;
  for (const TrackerObservation& observation : observations) {
    // Skipped coast frames retain their existing observation-isolation contract.
    if (plan.mode == TrackingMode::kOcclusionHold && !plan.run_tracker) break;
    if (token && observation.search_token != *token) {
      throw std::invalid_argument("template observations must share one search token");
    }
    token = observation.search_token;
    EvaluatedObservation evaluated = evaluate(observation, plan);
    const auto record = [&](std::optional<EvaluatedObservation>& slot) {
      if (slot) throw std::invalid_argument("duplicate template observation");
      slot = evaluated;
    };
    switch (observation.template_kind) {
      case TemplateKind::kAnchor: record(anchor); break;
      case TemplateKind::kRecent: record(recent); break;
      case TemplateKind::kSafe: record(safe); break;
      case TemplateKind::kStaged: record(staged); break;
    }
  }

  ResponseBaselineEvaluation response;
  if (recent) {
    const auto& metrics = recent->observation.metrics;
    response = response_baseline_.evaluate(metrics);
    output.trusted_response_reference = response.reference;
    if (const auto& reference = response.reference) {
      if (reference->psr > 0.0F) {
        output.response_psr_relative_delta = (metrics.psr - reference->psr) / reference->psr;
      }
      if (reference->apce > 0.0F) {
        output.response_apce_relative_delta = (metrics.apce - reference->apce) / reference->apce;
      }
      output.response_peak_margin_absolute_delta = metrics.peak_margin - reference->peak_margin;
    }
  }

  if (anchor) {
    legacy_anchor_observations_ = true;
    promote_shadow_prediction();
    clear_suspicion();
  }
  if (!anchor && (recent || safe) && !legacy_anchor_observations_) {
    recent_safe_observations_ = true;
    if (loss_start_ms_ && plan.vehicle_appearance_mismatch &&
        config_.vehicle_passage_enabled(target_class_.target_class_id))
      recovery_candidates_.clear();
    recovery_candidates_.expire(plan.frame_id, plan.timestamp_ms,
                                detector_eligibility_generation_);
  }
  if (plan.run_tracker && plan.recovery_probe && plan.subtarget_probe_is_final.has_value() &&
      search_reacquisition_eligible(plan.timestamp_ms)) {
    recovery_candidates_.advance_subtarget_probe(
        *plan.recovery_probe, plan.predicted_bbox, plan.detector_probe_index,
        *plan.subtarget_probe_is_final);
  }
  const DetectorIngestResult ingest_result =
      ingest_detector_batch(plan, detector_batch);
  output.detector_status = ingest_result.status;
  output.detector_position_valid_count =
      ingest_result.position_valid_count;
  output.detector_position_rejected_count =
      ingest_result.position_rejected_count;
  output.detector_candidate_diagnostics = ingest_result.diagnostics;
  output.detector_tracker_supported_admissions = ingest_result.tracker_supported_admissions;

  const bool ordinary_recent =
      (!legacy_anchor_observations_ || recovery_probation_) && !loss_start_ms_ &&
      (plan.mode == TrackingMode::kTracking || plan.mode == TrackingMode::kSuspected);
  bool high_score_fragment = false;
  const bool adjacent = plan.frame_id == last_frame_id_ + 1 &&
      plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms;
  const bool measured_exit = config_.road3_vehicle_exit_guard && plan.unclassified_long_roi &&
      config_.road3_vehicle_occlusion_trend && config_.passage_profile_enabled() &&
      target_class_.status == TargetClassStatus::kUnknown && initial_bbox_.width > 2.5F * initial_bbox_.height;
  const bool lateral_guard = config_.vehicle_passage_enabled(target_class_.target_class_id) || measured_exit;
  if (lateral_guard && (!adjacent || plan.camera_motion_applied || plan.vehicle_camera_input)) {
    vehicle_exit_ = {};
    vehicle_boundary_.clear();
  }
  const bool overdue = lateral_guard && vehicle_boundary_.update(plan.timestamp_ms, vehicle_exit_);
  if (measured_exit && loss_start_ms_ && vehicle_exit_.at_edge()) {
    // An unclassified ROI has no class-matched detector. Only a sequence
    // of fresh, agreeing tracker observations moving back from this edge
    // may lift the extra veto. Ordinary confirmation is still required.
    std::optional<BBox> inward;
    if (recent && safe && !plan.unknown_appearance_mismatch &&
        recent->quality == QualityLevel::kReliable && safe->quality == QualityLevel::kReliable &&
        bbox_iou(recent->observation.bbox, safe->observation.bbox) >= .65F)
      inward = recent->observation.bbox;
    vehicle_exit_.tracker_sample(plan.timestamp_ms, inward, config_.motion_max_dt_ms);
  } else if (lateral_guard && loss_start_ms_ && vehicle_exit_.at_edge() && detector_batch &&
      detector_batch->purpose == DetectorRequestPurpose::kSearchRecovery) {
    // Retain only fresh, unambiguous, class-matched strong evidence.
    // This never contributes a tracker hit, authorizes control or moves a crop.
    std::optional<BBox> unique;
    for (const auto& d : ingest_result.diagnostics) {
      if (ingest_result.status != DetectorBatchStatus::kAccepted || !d.batch_eligible ||
          !d.position_gate_pass || d.class_disposition != DetectorClassDisposition::kMatch)
        continue;
      const auto& c = d.candidate;
      if (unique || config_.detector_profile.recovery_tier(c.class_id, c.confidence) != 2) {
        unique.reset();
        break;
      }
      unique = c.bbox;
    }
    vehicle_exit_.detector_sample(detector_batch->source_timestamp_ms, unique,
                                  config_.detector_stale_ms);
  }
  const bool lateral_jump = lateral_guard && ordinary_recent && (overdue || (recent &&
      vehicle_exit_.conflicts(recent->observation.decoded_bbox.value_or(recent->observation.bbox),
                              output.response_psr_relative_delta.value_or(0.F),
                              output.response_apce_relative_delta.value_or(0.F))));
  const int previous_strip = adjacent ? vehicle_extent_.pending_border_strip : 0;
  const auto previous_grace = adjacent ? vehicle_extent_.border_grace_frames : 0U;
  vehicle_extent_.pending_border_strip = 0;
  vehicle_extent_.border_grace_frames = 0;
  if (config_.road3_vehicle_high_score_guard && config_.road3_vehicle_occlusion_guard &&
      config_.staged_vehicle(target_class_.target_class_id) && ordinary_recent &&
      recent && response.reference && !recent_probation_ && !recovery_probation_ &&
      !plan.visual_occlusion_search && !recent->observation.edge_clip &&
      recent->observation.decoded_bbox) {
    high_score_fragment = vehicle_fragment(plan, recent->observation, *response.reference);
  } else {
    vehicle_extent_ = {};
  }
  // Border clipping alone is normal. After a sustained motion freeze, a
  // flattened, widening response at that same border can follow background
  // even after the target leaves. Do not reanchor or keep steering by it.
  const bool texture_occlusion = lateral_guard && plan.vehicle_hidden();
  const bool border_fragment = lateral_jump || texture_occlusion || [&] {
    if (!config_.road3_vehicle_fragment_entry_guard || !config_.road3_vehicle_high_score_guard ||
        !config_.road3_vehicle_occlusion_guard || !config_.staged_vehicle(target_class_.target_class_id) ||
        !ordinary_recent || !recent || !recent->observation.decoded_bbox ||
        plan.visual_occlusion_search || recent_probation_ || recovery_probation_)
      return false;
    const auto& b = *recent->observation.decoded_bbox;
    const auto& p = plan.motion_predicted_bbox;
    const auto& m = recent->observation.metrics;
    const bool top = b.y <= 1 && p.y <= 1;
    const bool bottom = b.y + b.height >= frame_size_.height - 1 &&
                        p.y + p.height >= frame_size_.height - 1;
    if (!top && !bottom) return false;
    // A high raw score can keep the motion estimator live on a sliver
    // of background. Require the same distorted edge on adjacent frames.
    const bool guard = config_.road3_vehicle_tight_output && config_.road3_vehicle_border_strip_guard;
    if (guard && top != bottom && m.peak_margin < .10F &&
        b.height < .60F * p.height && b.width > 1.10F * p.width) {
      vehicle_extent_.pending_border_strip = top ? -1 : 1;
      if (previous_strip == vehicle_extent_.pending_border_strip) return true;
    }
    if (!motion_freeze_since_ms_ || !motion_frozen_response_reference_ ||
        plan.timestamp_ms - *motion_freeze_since_ms_ < config_.uncertain_ms)
      return false;
    if (guard && m.raw_score < .98F && m.peak_margin < .18F &&
        b.height < .50F * p.height && b.width >= .80F * p.width)
      return true;
    // A detector correction can widen the reference before the target
    // disappears. If both the peak and the raw score have also decayed,
    // a flat strip as wide as the prediction is already unreliable.
    const bool fading_strip = config_.road3_vehicle_border_strip_guard &&
        m.raw_score < .99F && b.width >= p.width;
    const bool relative_drop = m.peak_margin < .30F * motion_frozen_response_reference_->peak_margin &&
        (b.height < .35F * p.height ||
         (b.height < .60F * p.height && (b.width > 1.10F * p.width || fading_strip)));
    // A tall frozen prediction can exaggerate the loss of height as a
    // vehicle leaves the image. Defer only this relative-margin veto for
    // up to two aligned observations. The hard strip guards above win.
    const auto& clip = recent->observation.edge_clip;
    if (relative_drop && guard && config_.road3_vehicle_resume_fit && adjacent &&
        clip && clip->prior_truncated && clip->support != TrackerObservation::EdgeClip::Support::kWeak &&
        previous_grace < 2 && top != bottom && last_output_phase_ == TrackingPhase::kTracking &&
        plan.tracking_phase == TrackingPhase::kTracking && !plan.detector_same_class_ambiguous &&
        !recent->observation.appearance_unconfirmed && recent->quality == QualityLevel::kReliable &&
        m.raw_score >= .99F && m.peak_margin >= std::max(.08F, config_.reliable_peak_margin) &&
        b.height >= .50F * p.height && b.width <= 1.20F * p.width &&
        (top ? clip->prior_visible.y <= 1 :
               clip->prior_visible.y + clip->prior_visible.height >= frame_size_.height - 1) &&
        bbox_iou(clip->prior_visible, b) >= .75F &&
        std::abs(b.x-clip->prior_visible.x + .5F*(b.width-clip->prior_visible.width)) <= .10F*p.width) {
      vehicle_extent_.border_grace_frames = previous_grace + 1;
      return false;
    }
    return relative_drop;
  }();
  const auto shrink_reanchor_bbox = plan.detector_pair_shrink_reanchor_bbox
      ? plan.detector_pair_shrink_reanchor_bbox
      : plan.visual_pair_shrink_reanchor_bbox;
  if (ordinary_recent && !high_score_fragment && !border_fragment &&
      plan.tracking_phase == TrackingPhase::kSuspected &&
      shrink_reanchor_bbox && recent && safe &&
      target_class_.status != TargetClassStatus::kUnknown &&
      !recent_probation_ && !recovery_probation_ &&
      !plan.visual_occlusion_search &&
      recent->observation.decoded_bbox && safe->observation.decoded_bbox) {
    const BBox& paired = *shrink_reanchor_bbox;
    const auto shaped = [&](const EvaluatedObservation& head) {
      const auto& metrics = head.observation.metrics;
      return metrics.raw_score >= config_.reliable_score &&
          metrics.psr >= config_.reliable_psr &&
          metrics.apce >= config_.reliable_apce &&
          metrics.peak_margin >= config_.reliable_peak_margin &&
          bbox_iou(*head.observation.decoded_bbox, paired) >= 0.75F;
    };
    if (shaped(*recent) && shaped(*safe) &&
        bbox_iou(*recent->observation.decoded_bbox,
                 *safe->observation.decoded_bbox) >= 0.80F &&
        current_bbox_.width >=
            (plan.detector_pair_shrink_reanchor_bbox ? 1.20F : 2.0F) * paired.width &&
        current_bbox_.height >=
            (plan.detector_pair_shrink_reanchor_bbox ? 1.20F : 2.0F) * paired.height) {
      TrackerObservation tracker_box = recent->observation;
      tracker_box.bbox = paired;
      tracker_box.decoded_bbox = paired;
      auto verified = evaluate(tracker_box, plan);
      verified.quality = QualityLevel::kReliable;
      output.quality = verified.quality;
      output.selected_template = TemplateKind::kRecent;
      output.selected_metrics = tracker_box.metrics;
      output.template_iou = bbox_iou(*recent->observation.decoded_bbox,
                                     *safe->observation.decoded_bbox);
      output.normalized_center_residual = verified.center_residual;
      output.area_log_change = verified.area_log_change;
      output.aspect_log_change = verified.aspect_log_change;
      // Ordinary acceptance promotes the tentative shadow prediction before
      // clearing suspicion. This early, detector-verified branch instead
      // discards that stale large-box shadow and seeds motion from the pair.
      shadow_motion_.reset();
      clear_suspicion();
      clear_unknown_grace();
      response_baseline_.freeze();
      accept_observation(plan, verified, AcceptedObservationPath::kDirect,
                         output, response);
      stable_frames_ = 0;
      complete_frame(plan, output);
      return output;
    }
  }
  std::optional<MotionSnapshot> passage;
  bool entry = false;
  bool rear_motion = false;
  bool transverse = false;
  std::optional<BBox> unknown_grace_search_seed;
  const auto& probation_template =
      legacy_anchor_observations_ && !recovery_probation_ ? anchor : staged;
  const bool probation_templates_agree =
      probation_template && recent &&
      probation_template->quality == QualityLevel::kReliable &&
      recent->quality == QualityLevel::kReliable &&
      bbox_iou(probation_template->observation.bbox, recent->observation.bbox) >=
          config_.template_agreement_iou;
  std::optional<EvaluatedObservation> selected;
  bool recognized_learning_paused = false;
  bool force_confirmation = false;
  bool paired_tracklet_reanchor = false;
  bool response_continuity_reanchor = false;
  bool detector_paired_safe_reanchor = false;
  bool weak_vehicle_split = false;
  bool discard_weak_trial = false;
  int split_axis = 0;
  bool retain_recent = false;
  if (ordinary_recent) {
    selected = recent;
    const auto& other = staged ? staged : safe;
    if (recent && other) {
      output.template_iou = bbox_iou(recent->observation.bbox, other->observation.bbox);
    }
    const bool probation_geometry_allows_acceptance = !recent_probation_ ||
        (probation_templates_agree &&
         recovery_candidates_.geometry_consistent(
             probation_template->observation.bbox, recent->observation.bbox));
    // An ordinary update is speculative: a low-quality staged response must
    // not veto the still-reliable committed recent template. Assess recent
    // through the normal gates; the disagreement below will roll back staged.
    // Keep recovery probation, missing observations and reliable-head geometry
    // conflicts on their existing paths.
    const bool ordinary_trial_quality_failure =
        recent_probation_ && !recovery_probation_ && recent && staged &&
        recent->quality == QualityLevel::kReliable &&
        staged->quality != QualityLevel::kReliable;
    // A speculative staged template cannot veto an UNKNOWN target merely
    // because the committed recent head has a response-quality dip. The
    // heads must still agree on position; assess_unknown_grace retains the
    // raw-score floor and geometry hard gates and rolls the trial back.
    const bool ordinary_trial_recent_grace =
        recent_probation_ && !recovery_probation_ &&
        config_.unknown_response_grace_ms > 0 &&
        target_class_.status == TargetClassStatus::kUnknown && recent && staged &&
        recent->quality != QualityLevel::kReliable &&
        staged->quality == QualityLevel::kReliable &&
        output.template_iou >= config_.template_agreement_iou &&
        recovery_candidates_.geometry_consistent(
            staged->observation.bbox, recent->observation.bbox);
    // An ordinary staged update must not turn a single near-threshold PSR
    // dip into a lost target when the committed and staged heads still locate
    // the same object. Keep the committed head for this frame; the trial slot
    // is rolled back unless both heads become reliable again.
    const bool ordinary_trial_recent_psr_grace =
        recent_probation_ && !recovery_probation_ && recent && staged &&
        target_class_.status != TargetClassStatus::kUnknown &&
        plan.tracking_phase == TrackingPhase::kTracking &&
        !plan.visual_occlusion_search &&
        recent->quality == QualityLevel::kWeak &&
        staged->quality == QualityLevel::kReliable &&
        recent->center_gate && recent->area_gate && recent->aspect_gate &&
        staged->center_gate && staged->area_gate && staged->aspect_gate &&
        recent->observation.metrics.raw_score >= config_.reliable_score &&
        recent->observation.metrics.psr >= config_.weak_psr &&
        recent->observation.metrics.psr < config_.reliable_psr &&
        recent->observation.metrics.apce >= config_.reliable_apce &&
        recent->observation.metrics.peak_margin >= config_.reliable_peak_margin &&
        output.template_iou >= std::max(0.70F, config_.template_agreement_iou) &&
        bbox_iou(current_bbox_, recent->observation.bbox) >= 0.70F &&
        recovery_candidates_.geometry_consistent(
            staged->observation.bbox, recent->observation.bbox);
    RecentDisposition disposition = RecentDisposition::kSearch;
    if (!recent && unknown_grace_since_ms_) {
      output.unknown_grace_exit_reason = "NO_OBSERVATION";
    }
    if (recovery_probation_) {
      // The staged recovery template has already passed the two-hit identity
      // gate. Keep it authoritative while recent proves it can follow the same
      // object; one divergent recent response must not discard the confirmed
      // recovery immediately.
      if (staged) {
        selected = staged;
        // The recovered template remains provisional until it agrees with a
        // reliable committed head. A real spatial split is uncertainty, even
        // when staged's response is strong; it must not teach trusted motion
        // indefinitely while the commit counter merely stays at zero.
        if (recent && recent->quality == QualityLevel::kReliable) {
          output.recovery_probation_geometry_reason = recovery_candidates_.geometry_failure(
              staged->observation.bbox, recent->observation.bbox);
          output.recovery_probation_geometry_conflict =
              output.recovery_probation_geometry_reason != nullptr;
        }
        // A template cut from a weak recovery can lock strongly onto the
        // wrong part of an oversized vehicle box. Even a large IoU may hide
        // an offset on one axis. Use the committed head only if BOTH heads
        // still pass the original agreement and geometry checks.
        if ((weak_vehicle_probation_ || trial_trim_direction_) && probation_geometry_allows_acceptance &&
            recent && !recent->observation.appearance_unconfirmed &&
            !recent->observation.edge_clip && !staged->observation.edge_clip) {
          const auto& a = recent->observation.bbox;
          const auto& b = staged->observation.bbox;
          const float dx = (a.x - b.x + .5F * (a.width - b.width)) / std::min(a.width, b.width);
          const float dy = (a.y - b.y + .5F * (a.height - b.height)) / std::min(a.height, b.height);
          const bool vertical = std::abs(dy) > std::abs(dx);
          const float offset = vertical ? dy : dx;
          split_axis = (vertical ? 2 : 1) * (offset > 0.F ? 1 : -1);
          // After a measured trailing smear, compare leading and trailing
          // edges separately. The center alone can hide lengthening behind
          // the car. Do not extend this exception to ordinary strong hits.
          const float length = vertical ? a.height : a.width;
          const float excess = ((vertical ? b.height : b.width) - length) / length;
          const bool trailing = split_axis == trial_trim_direction_ && excess >= 0.F &&
              excess <= .30F && std::abs(offset) >= .075F &&
              std::abs(offset) + .5F * excess >= .12F &&
              std::abs(vertical ? dx : dy) < .10F;
          const bool displaced =
              std::abs(a.x - b.x + .5F*(a.width - b.width)) > .15F * std::min(a.width,b.width) ||
              std::abs(a.y - b.y + .5F*(a.height - b.height)) > .15F * std::min(a.height,b.height);
          weak_vehicle_split = (weak_vehicle_probation_ && displaced) || trailing;
          if (weak_vehicle_split) {
            selected = recent;
            // Neither a prior good trial frame nor earlier detector support
            // counts across this split. Retain the source watermark so a
            // repeated detector batch cannot be counted a second time.
            probation_reliable_frames_ = 0;
            recovery_probation_detector_hits_ = 0;
          }
        }
        if (recent && adjacent && can_discard_passage_trial(plan, *recent, *staged, output)) {
          selected = recent;
          discard_weak_trial = true;
        }
        disposition = assess_recent(plan, *selected, response, output);
        if (!weak_vehicle_split || disposition != RecentDisposition::kDirect) {
          weak_vehicle_split_frames_ = 0;
          trial_consistent_frames_ = trial_offset_axis_ = 0;
        }
      }
    } else if (recent && (probation_geometry_allows_acceptance ||
                          ordinary_trial_quality_failure ||
                          ordinary_trial_recent_grace ||
                          ordinary_trial_recent_psr_grace)) {
      disposition = config_.unknown_response_grace_ms > 0 &&
                            target_class_.status == TargetClassStatus::kUnknown
          ? assess_unknown_grace(plan, *recent, safe, response, output)
          : assess_recent(plan, *recent, response, output);
      recognized_learning_paused =
          target_class_.status != TargetClassStatus::kUnknown &&
          disposition == RecentDisposition::kDirect &&
          (recent->quality == QualityLevel::kWeak || response.psr_drop ||
           response.apce_drop || response.peak_margin_drop);
    }
    bool corroborated_visual_crop = false;
    const bool paired_tracklet_crop = [&] {
      if (!config_.suspected_tracklet_hold_enabled || !recent || !safe ||
          plan.tracking_phase != TrackingPhase::kSuspected ||
          target_class_.status == TargetClassStatus::kUnknown ||
          recent_probation_ || recovery_probation_ ||
          plan.visual_occlusion_search || output.tentative_motion_conflict ||
          !tentative_control_ ||
          tentative_control_->frame_id + 1 != plan.frame_id ||
          plan.timestamp_ms <= tentative_control_->timestamp_ms ||
          plan.timestamp_ms - tentative_control_->timestamp_ms >
              config_.motion_max_dt_ms) return false;
      const auto& previous = tentative_control_->observation_bbox;
      const auto& recent_box = recent->observation.bbox;
      const auto& safe_box = safe->observation.bbox;
      const auto& recent_metrics = recent->observation.metrics;
      const auto& safe_metrics = safe->observation.metrics;
      const auto size_valid = [&](const EvaluatedObservation& head) {
        const auto& box = head.observation.bbox;
        const auto bounded = constrain_tracker_observation_dimensions(
            box, current_bbox_, frame_size_);
        return box.width >= bounded.width && box.height >= bounded.height;
      };
      const auto continuous = [&](const BBox& box) {
        return bbox_iou(previous, box) >= 0.25F &&
            normalized_center_distance(previous, box) <= 0.50F &&
            area_log_delta(previous, box) <= 1.10F &&
            aspect_log_delta(previous, box) <= 0.40F;
      };
      return bbox_iou(recent_box, safe_box) >= 0.50F &&
          continuous(recent_box) && continuous(safe_box) &&
          size_valid(*recent) && size_valid(*safe) &&
          std::max(recent_metrics.raw_score, safe_metrics.raw_score) >=
              config_.reliable_score &&
          recent_metrics.raw_score >= config_.weak_score &&
          safe_metrics.raw_score >= config_.weak_score &&
          recent_metrics.psr >= 0.75F * config_.weak_psr &&
          safe_metrics.psr >= 0.75F * config_.weak_psr &&
          recent_metrics.apce >= 0.90F * config_.reliable_apce &&
          safe_metrics.apce >= 0.90F * config_.reliable_apce &&
          recent_metrics.peak_margin >= config_.weak_peak_margin &&
          safe_metrics.peak_margin >= config_.weak_peak_margin;
    }();
    if (disposition == RecentDisposition::kTentative && paired_tracklet_crop)
      corroborated_visual_crop = true;
    if (recent && safe && !recent_probation_ && !recovery_probation_ &&
        target_class_.status != TargetClassStatus::kUnknown &&
        !plan.visual_occlusion_search && !output.tentative_motion_conflict) {
      // A repeated response cannot corroborate a drifting tracklet. Check
      // two adjacent residuals so a single turn can still be followed.
      if (!safe->observation.paired_reanchor_eligible &&
          plan.tracking_phase == TrackingPhase::kSuspected &&
          response.psr_drop && response.apce_drop &&
          recent->center_residual >= config_.occlusion_motion_residual_threshold &&
          tentative_control_ && tentative_control_->frame_id + 1 == plan.frame_id &&
          plan.timestamp_ms - tentative_control_->timestamp_ms <= config_.motion_max_dt_ms &&
          !tentative_control_->motion_trace.empty()) {
        const auto& prior = tentative_control_->motion_trace.back();
        if (normalized_center_distance(prior.observation_bbox, prior.motion_bbox) >=
            config_.occlusion_motion_residual_threshold) {
          output.tentative_motion_conflict = true;
          disposition = RecentDisposition::kSearch;
        }
      }
      const float agreement = bbox_iou(recent->observation.bbox,
                                      safe->observation.bbox);
      const bool safe_geometry = safe->center_gate && safe->area_gate &&
          safe->aspect_gate;
      // A strong frozen template can carry a partially degraded Recent head,
      // but a deep Recent collapse or a spatially separate Safe head cannot.
      if (disposition == RecentDisposition::kTentative && safe_geometry &&
          safe->quality == QualityLevel::kReliable &&
          recent->quality != QualityLevel::kReliable &&
          recent->observation.metrics.raw_score >= config_.weak_score &&
          safe->observation.metrics.raw_score -
                  recent->observation.metrics.raw_score >=
              0.5F * (config_.reliable_score - config_.weak_score) &&
          agreement >= std::max(0.5F, config_.template_agreement_iou)) {
        selected = safe;
        corroborated_visual_crop = true;
      }
      // Relative response loss alone cannot prove the target disappeared when
      // independent templates still agree on a strong, geometrically valid
      // observation. Continue provisionally without learning motion/template.
      if (disposition == RecentDisposition::kSearch && safe_geometry &&
          safe->observation.paired_reanchor_eligible &&
          recent->quality != QualityLevel::kRejected &&
          recent->center_gate && recent->area_gate && recent->aspect_gate &&
          agreement >= std::max(0.5F, config_.template_agreement_iou) &&
          recent->observation.metrics.raw_score >= config_.reliable_score &&
          recent->observation.metrics.psr >= 0.8F * config_.weak_psr &&
          recent->observation.metrics.apce >= config_.reliable_apce &&
          recent->observation.metrics.peak_margin >= config_.weak_peak_margin &&
          safe->observation.metrics.raw_score >= config_.weak_score &&
          safe->observation.metrics.psr >= 0.8F * config_.weak_psr &&
          safe->observation.metrics.apce >= config_.reliable_apce &&
          safe->observation.metrics.peak_margin >= config_.weak_peak_margin) {
        const auto safe_bounded = constrain_tracker_observation_dimensions(
            safe->observation.bbox, current_bbox_, frame_size_);
        const bool safe_size_valid =
            safe->observation.bbox.width >= safe_bounded.width &&
            safe->observation.bbox.height >= safe_bounded.height;
        const bool safe_decoded_valid = !safe->observation.decoded_bbox || [&] {
          const auto& decoded = *safe->observation.decoded_bbox;
          const auto bounded = constrain_tracker_observation_dimensions(
              decoded, current_bbox_, frame_size_);
          return decoded.width >= bounded.width &&
                 decoded.height >= bounded.height;
        }();
        if (safe_size_valid && safe_decoded_valid) {
          disposition = RecentDisposition::kTentative;
          corroborated_visual_crop = true;
        }
      }
    }
    bool tracklet_hold_used = false;
    bool safe_spatial_rescue_used = false;
    // In SUSPECTED, a lagging motion model can reject a continuous tracklet.
    // The frozen Safe head may carry a collapsing Recent response, or confirm
    // a stronger Recent response on the same nearby object. Two strong but
    // spatially separate heads remain an identity conflict. This never learns
    // trusted motion or a template, and visual occlusion remains a hard veto.
    if (config_.suspected_tracklet_hold_enabled &&
        disposition == RecentDisposition::kSearch && recent && safe &&
        safe->observation.paired_reanchor_eligible &&
        plan.tracking_phase == TrackingPhase::kSuspected &&
        target_class_.status != TargetClassStatus::kUnknown &&
        !recent_probation_ && !recovery_probation_ &&
        !plan.visual_occlusion_search && tentative_control_ &&
        tentative_control_->frame_id + 1 == plan.frame_id &&
        plan.timestamp_ms > tentative_control_->timestamp_ms &&
        plan.timestamp_ms - tentative_control_->timestamp_ms <=
            config_.motion_max_dt_ms) {
      const auto& previous = tentative_control_->observation_bbox;
      const auto& safe_box = safe->observation.bbox;
      const auto& safe_metrics = safe->observation.metrics;
      const auto& recent_metrics = recent->observation.metrics;
      const float agreement = bbox_iou(recent->observation.bbox, safe_box);
      const bool paired = agreement >=
              std::max(0.40F, config_.template_agreement_iou) &&
          recent_metrics.raw_score >= config_.weak_score &&
          recent_metrics.psr >= 0.75F * config_.weak_psr &&
          recent_metrics.apce >= config_.weak_apce &&
          recent_metrics.peak_margin >= config_.weak_peak_margin;
      const bool recent_response_split =
          (recent_metrics.raw_score < config_.weak_score ||
           (recent_metrics.psr < config_.weak_psr &&
            recent_metrics.apce < config_.reliable_apce &&
            recent_metrics.peak_margin < config_.weak_peak_margin)) &&
          safe_metrics.raw_score - recent_metrics.raw_score >=
              0.5F * (config_.reliable_score - config_.weak_score);
      const bool strong_safe_response =
          safe_metrics.raw_score >= config_.reliable_score &&
          safe_metrics.psr >= 0.8F * config_.weak_psr &&
          safe_metrics.apce >= config_.reliable_apce &&
          safe_metrics.peak_margin >= config_.weak_peak_margin;
      const bool emergency_safe_response =
          recent_metrics.raw_score < 0.5F * config_.weak_score &&
          safe_metrics.raw_score >= config_.weak_score &&
          safe_metrics.raw_score - recent_metrics.raw_score >=
              config_.reliable_score - config_.weak_score &&
          safe_metrics.psr >= config_.weak_psr &&
          safe_metrics.apce >= config_.reliable_apce &&
          safe_metrics.peak_margin >= config_.weak_peak_margin;
      const bool continuous = bbox_iou(previous, safe_box) >= 0.25F &&
          normalized_center_distance(previous, safe_box) <= 0.50F &&
          area_log_delta(previous, safe_box) <=
              std::min(0.50F, config_.max_area_log_change) &&
          aspect_log_delta(previous, safe_box) <=
              std::min(0.40F, config_.max_aspect_log_change);
      const auto bounded = constrain_tracker_observation_dimensions(
          safe_box, current_bbox_, frame_size_);
      const bool size_valid = safe_box.width >= bounded.width &&
                              safe_box.height >= bounded.height &&
          (!safe->observation.decoded_bbox || [&] {
            const auto& decoded = *safe->observation.decoded_bbox;
            const auto decoded_bound = constrain_tracker_observation_dimensions(
                decoded, current_bbox_, frame_size_);
            return decoded.width >= decoded_bound.width &&
                   decoded.height >= decoded_bound.height;
          }());
      const auto& recent_box = recent->observation.bbox;
      const bool recent_continuous =
          bbox_iou(previous, recent_box) >= 0.25F &&
          normalized_center_distance(previous, recent_box) <= 0.50F &&
          area_log_delta(previous, recent_box) <=
              std::min(0.50F, config_.max_area_log_change) &&
          aspect_log_delta(previous, recent_box) <=
              std::min(0.40F, config_.max_aspect_log_change);
      const auto recent_bounded = constrain_tracker_observation_dimensions(
          recent_box, current_bbox_, frame_size_);
      const bool recent_size_valid =
          recent_box.width >= recent_bounded.width &&
          recent_box.height >= recent_bounded.height;
      // A strong Recent response can continue provisionally when a weaker
      // frozen Safe head agrees on the same nearby object. The Safe head is
      // corroboration, not a replacement for the stronger Recent position.
      const bool corroborated_recent = agreement >= 0.40F &&
          recent_continuous && recent_size_valid && continuous && size_valid &&
          recent->center_gate && recent->area_gate && recent->aspect_gate &&
          recent_metrics.raw_score >= config_.reliable_score &&
          recent_metrics.psr >= config_.weak_psr &&
          recent_metrics.apce >= config_.reliable_apce &&
          recent_metrics.peak_margin >= config_.weak_peak_margin &&
          safe_metrics.raw_score >= config_.weak_score &&
          safe_metrics.psr >= 0.8F * config_.weak_psr &&
          safe_metrics.apce >= config_.reliable_apce &&
          safe_metrics.peak_margin > 0.0F;
      // A high Recent score can still be a false peak after a sudden jump to
      // the background. Keep a stronger Safe response on the previous visual
      // tracklet provisional for one more frame, without accepting motion.
      const bool recent_spatial_break =
          bbox_iou(previous, recent_box) < 0.15F &&
          normalized_center_distance(previous, recent_box) > 0.50F &&
          bbox_iou(previous, safe_box) >= 0.30F &&
          (safe_metrics.raw_score - recent_metrics.raw_score >=
               0.5F * (config_.reliable_score - config_.weak_score) ||
           (safe_metrics.psr >= config_.reliable_psr &&
            safe_metrics.psr - recent_metrics.psr >=
                0.5F * config_.weak_psr));
      const bool rescued_safe =
          (strong_safe_response || emergency_safe_response) && continuous &&
          size_valid && (paired || recent_response_split || recent_spatial_break);
      // When both independent templates keep the same adjacent visual
      // tracklet, a small response-shape dip on each head is not evidence that
      // the object disappeared. Require a reliable raw score on at least one
      // head and a nontrivial shape response on both; do not learn from it.
      const bool corroborated_pair = paired_tracklet_crop &&
          recent_continuous && continuous && recent_size_valid && size_valid &&
          agreement >= 0.50F;
      if (corroborated_recent || rescued_safe || corroborated_pair) {
        selected = corroborated_recent ? recent : rescued_safe ? safe :
            recent_metrics.raw_score >= safe_metrics.raw_score ? recent : safe;
        if (selected->quality == QualityLevel::kRejected)
          selected->quality = QualityLevel::kWeak;
        disposition = RecentDisposition::kTentative;
        corroborated_visual_crop = true;
        tracklet_hold_used = true;
        safe_spatial_rescue_used = !corroborated_recent &&
            recent_spatial_break && !paired && !recent_response_split;
      }
    }
    if (disposition == RecentDisposition::kTentative &&
        plan.suspected_detector_guard && recent && safe &&
        plan.tracking_phase == TrackingPhase::kSuspected &&
        !plan.visual_occlusion_search && !recent_probation_ &&
        !recovery_probation_ && !output.tentative_motion_conflict &&
        tentative_control_ &&
        tentative_control_->frame_id + 1 == plan.frame_id &&
        recent->quality != QualityLevel::kReliable &&
        safe->quality == QualityLevel::kReliable &&
        recent->center_gate && recent->area_gate && recent->aspect_gate &&
        safe->center_gate && safe->area_gate && safe->aspect_gate &&
        recent->observation.metrics.raw_score >= config_.weak_score &&
        recent->observation.metrics.psr >= config_.weak_psr &&
        recent->observation.metrics.apce >= config_.reliable_apce &&
        recent->observation.metrics.peak_margin >= config_.weak_peak_margin &&
        bbox_iou(recent->observation.bbox, safe->observation.bbox) >= 0.75F &&
        bbox_iou(tentative_control_->observation_bbox,
                 recent->observation.bbox) >= 0.50F &&
        bbox_iou(tentative_control_->observation_bbox,
                 safe->observation.bbox) >= 0.50F) {
      // Both tracker templates still follow the same recent tracklet, and two
      // independent detector batches confirm its location. The reliable Safe
      // response, rather than the detector box, supplies the accepted sample.
      selected = safe;
      disposition = RecentDisposition::kDirect;
      detector_paired_safe_reanchor = true;
    }
    if (lateral_jump || texture_occlusion) {
      output.motion_gate_reason = lateral_jump ? "VEHICLE_LATERAL_EXIT" :
          plan.vehicle_patch_hidden ? "VEHICLE_PATCH_OCCLUSION" : "VEHICLE_STATIONARY_OCCLUSION";
      disposition = RecentDisposition::kSearch;
      response_continuity_reanchor = false;
    } else if (border_fragment && disposition != RecentDisposition::kSearch) {
      output.motion_gate_reason = "VEHICLE_BORDER_FRAGMENT";
      disposition = RecentDisposition::kSearch;
    }
    const bool long_roi = plan.unclassified_long_roi && config_.road3_vehicle_occlusion_trend &&
        (current_bbox_.width > 1.45F * initial_bbox_.width ||
         (config_.road3_vehicle_body_seed && initial_bbox_.width > 2.5F * initial_bbox_.height));
    if ((lateral_guard || long_roi) && !lateral_jump && !texture_occlusion &&
        !plan.vehicle_history_interrupted && adjacent && recent) {
      passage = vehicle_passage(plan, recent->observation, output, rear_motion, transverse, entry);
      const bool patch_conflict = plan.vehicle_patch && !recent_probation_ &&
          !recovery_probation_ && !plan.camera_motion_applied &&
          bbox_iou(*plan.vehicle_patch, recent->observation.bbox) < .45F;
      if (passage || patch_conflict) {
        disposition = RecentDisposition::kSearch;
        response_continuity_reanchor = false;
        output.motion_gate_reason = patch_conflict ? "VEHICLE_PATCH_CONFLICT" :
            entry ? "VEHICLE_FAST_ENTRY" :
            transverse && rear_motion ? "VEHICLE_OCCLUSION_TREND" :
            transverse ? "VEHICLE_TRANSVERSE_JUMP" :
            rear_motion ? "VEHICLE_REAR_MOTION" :
            plan.vehicle_appearance_mismatch ? "VEHICLE_COLOR_PASSAGE" : "VEHICLE_PASSAGE";
      }
    }
    // Occlusion can leave a high score on the visible fragment. Once both
    // extent and peak separation collapse, a second template viewing the
    // same fragment must not reanchor the track. Never downgrade a search.
    if (config_.road3_vehicle_occlusion_guard &&
        config_.staged_vehicle(target_class_.target_class_id) &&
        disposition != RecentDisposition::kSearch && recent && response.reference &&
        !recent_probation_ && !recovery_probation_ && !plan.visual_occlusion_search &&
        !recent->observation.edge_clip && recent->observation.decoded_bbox &&
        (high_score_fragment ||
         (recent->observation.metrics.raw_score < .99F &&
          recent->observation.metrics.peak_margin + .10F < response.reference->peak_margin &&
          recent->observation.decoded_bbox->height < .90F * plan.motion_predicted_bbox.height))) {
      output.motion_gate_reason = high_score_fragment ? "VEHICLE_FRAGMENT_HISTORY"
                                                     : "VEHICLE_EXTENT_RESPONSE_DROP";
      // The joint failure also counts when appearance alone would not start
      // the timer. A detector guard clearing suspicion cannot restart it.
      if (!unaccepted_since_ms_) unaccepted_since_ms_ = plan.timestamp_ms;
      // A late high score may arrive as an occluder clears. If the tracker
      // was going to keep probing locally anyway, veto the observation but
      // allow one more probe before escalating. Never grant a direct accept
      // or postpone a search already required by independent evidence.
      const bool expired = plan.timestamp_ms - *unaccepted_since_ms_ >= config_.uncertain_ms;
      // A receding vehicle can shrink past the fixed height gate while
      // waiting for the normal paired reanchor. Keep the local crop only while
      // the detector corroborates a continuous, non-flattening tracker box.
      // This does not reset the timer, validate a measurement or train.
      const auto& raw = *recent->observation.decoded_bbox;
      const auto& predicted = plan.motion_predicted_bbox;
      const bool shrink_probe = config_.road3_vehicle_shrink_continuity &&
          !high_score_fragment && !border_fragment && expired &&
          plan.tracking_phase == TrackingPhase::kSuspected &&
          plan.vehicle_shrink_supported && !output.tentative_motion_conflict &&
          trusted_control_live(plan.timestamp_ms) && plan.motion_velocity_age_ms >= 0 &&
          plan.motion_velocity_age_ms <= config_.motion_search_confidence_ms &&
          raw.width < .95F * predicted.width &&
          raw.width * predicted.height < 1.10F * raw.height * predicted.width &&
          raw.height >= .65F * predicted.height && raw.width >= .50F * predicted.width &&
          tentative_control_ && tentative_control_->frame_id + 1 == plan.frame_id &&
          plan.timestamp_ms - tentative_control_->timestamp_ms <= config_.motion_max_dt_ms &&
          bbox_iou(tentative_control_->observation_bbox, recent->observation.bbox) >= .60F &&
          vehicle_extent_.count == vehicle_extent_.previous.size() &&
          bbox_iou(vehicle_extent_.previous.front(), raw) >= .60F;
      const bool probe_once = config_.road3_vehicle_fragment_entry_guard &&
          high_score_fragment && expired && !vehicle_extent_.deferred_search &&
          disposition == RecentDisposition::kTentative &&
          plan.tracking_phase == TrackingPhase::kSuspected &&
          trusted_control_live(plan.timestamp_ms) && plan.motion_velocity_age_ms >= 0 &&
          plan.motion_velocity_age_ms <= config_.motion_search_confidence_ms;
      if (expired && !probe_once && !shrink_probe) {
        disposition = RecentDisposition::kSearch;
      } else {
        if (shrink_probe) output.motion_gate_reason = "VEHICLE_SHRINK_PROBE";
        vehicle_extent_.deferred_search |= probe_once;
        if (!response_degraded_since_ms_) response_degraded_since_ms_ = plan.timestamp_ms;
        if (!suspected_since_ms_) suspected_since_ms_ = plan.timestamp_ms;
        response_clean_since_ms_.reset();
        publish_tentative(plan, *recent, output, false, false, false, false, std::nullopt);
        complete_frame(plan, output);
        return output;
      }
    }
    if (disposition == RecentDisposition::kDirect) vehicle_extent_.deferred_search = false;
    if (disposition == RecentDisposition::kTentative) {
      const bool paired_extent_verified =
          config_.suspected_tracklet_hold_enabled && recent && safe &&
          selected && selected->observation.template_kind == TemplateKind::kRecent &&
          plan.tracking_phase == TrackingPhase::kSuspected &&
          !plan.visual_occlusion_search && !recent_probation_ &&
          !recovery_probation_ && tentative_control_ &&
          tentative_control_->frame_id + 1 == plan.frame_id &&
          recent->quality == QualityLevel::kReliable &&
          safe->quality == QualityLevel::kReliable &&
          bbox_iou(recent->observation.bbox, safe->observation.bbox) >= 0.5F &&
          bbox_iou(tentative_control_->observation_bbox,
                   recent->observation.bbox) >= 0.25F &&
          bbox_iou(tentative_control_->observation_bbox,
                   safe->observation.bbox) >= 0.25F &&
          area_log_delta(recent->observation.bbox, current_bbox_) <= 1.1F &&
          aspect_log_delta(recent->observation.bbox, current_bbox_) <= 0.4F;
      // The frozen reference can remain above both heads after a sustained
      // appearance change. A continuous Recent head with reliable absolute
      // response and an independent, geometrically agreeing Safe head is
      // enough to reanchor after three frames. The weaker Safe head must
      // still pass the paired tracklet's shape and continuity floors.
      const bool paired_strong_verified =
          paired_tracklet_crop && safe->observation.paired_reanchor_eligible &&
          !plan.visual_local_verified && selected &&
          selected->observation.template_kind == TemplateKind::kRecent &&
          bbox_iou(recent->observation.bbox, safe->observation.bbox) >= 0.70F &&
          recent->quality == QualityLevel::kReliable &&
          recent->observation.metrics.raw_score >= config_.reliable_score &&
          safe->observation.metrics.raw_score >=
              0.75F * config_.reliable_score &&
          recent->observation.metrics.psr >= config_.reliable_psr &&
          recent->observation.metrics.apce >= config_.reliable_apce &&
          recent->observation.metrics.peak_margin >=
              config_.reliable_peak_margin;
      // A response-continuity episode already established adjacent visual
      // geometry through the dip. Two consecutive strong paired frames can
      // then reanchor the stale motion checkpoint; ordinary episodes still
      // require three.
      paired_tracklet_reanchor = paired_strong_verified &&
          tentative_control_->paired_strong_streak >=
              (tentative_control_->response_continuity_crop ? 1 : 2);
      // The frozen motion checkpoint must not force search after a sustained
      // appearance change if five adjacent, spatially continuous frames have
      // recovered the weak response floors and the requested template outputs
      // agree. Safe may reuse Recent, so the temporal sequence is the binding
      // evidence here. Available only after the control-invalid episode.
      response_continuity_reanchor =
          config_.recognized_response_continuity_grace_enabled &&
          tentative_control_ && recent && safe &&
          tentative_control_->response_continuity_crop &&
          tentative_control_->response_continuity_recovery_streak >= 4 &&
          selected && selected->observation.template_kind == TemplateKind::kRecent &&
          recent->quality != QualityLevel::kRejected &&
          !plan.visual_occlusion_search &&
          bbox_iou(tentative_control_->observation_bbox,
                   recent->observation.bbox) >= 0.60F &&
          bbox_iou(recent->observation.bbox, safe->observation.bbox) >= 0.75F &&
          recent->center_gate && recent->area_gate && recent->aspect_gate &&
          recent->observation.metrics.raw_score >= config_.weak_score &&
          recent->observation.metrics.psr >= config_.weak_psr &&
          recent->observation.metrics.apce >= config_.reliable_apce &&
          recent->observation.metrics.peak_margin >= config_.weak_peak_margin &&
          safe->observation.metrics.raw_score >= config_.weak_score &&
          safe->observation.metrics.psr >= config_.weak_psr &&
          safe->observation.metrics.apce >= config_.reliable_apce &&
          safe->observation.metrics.peak_margin >= config_.weak_peak_margin;
      paired_tracklet_reanchor = paired_tracklet_reanchor ||
          response_continuity_reanchor;
      if (!paired_tracklet_reanchor) {
        std::optional<BBox> paired_decoded_crop;
        if (paired_tracklet_crop && recent && safe &&
            recent->observation.decoded_bbox &&
            safe->observation.decoded_bbox &&
            recent->observation.metrics.raw_score >= config_.reliable_score &&
            safe->observation.metrics.raw_score >= config_.reliable_score &&
            recent->observation.metrics.psr >= config_.weak_psr &&
            safe->observation.metrics.psr >= config_.weak_psr) {
          const BBox& a = *recent->observation.decoded_bbox;
          const BBox& b = *safe->observation.decoded_bbox;
          const auto within_frame = [&](const BBox& raw) {
            return raw.x >= 0.0F && raw.y >= 0.0F &&
                raw.width > 0.0F && raw.height > 0.0F &&
                raw.x + raw.width <= frame_size_.width &&
                raw.y + raw.height <= frame_size_.height &&
                raw.width >= 0.35F * current_bbox_.width &&
                raw.height >= 0.35F * current_bbox_.height;
          };
          if (within_frame(a) && within_frame(b) && bbox_iou(a, b) >= 0.70F) {
            paired_decoded_crop = BBox{
                0.5F * (a.x + b.x), 0.5F * (a.y + b.y),
                0.5F * (a.width + b.width), 0.5F * (a.height + b.height)};
          }
        }
        publish_tentative(plan, *selected, output, corroborated_visual_crop,
                          paired_extent_verified, paired_tracklet_crop,
                          paired_strong_verified, paired_decoded_crop);
        if (safe_spatial_rescue_used)
          output.motion_gate_reason = "SUSPECTED_SAFE_SPATIAL_RESCUE";
        else if (tracklet_hold_used)
          output.motion_gate_reason = "SUSPECTED_TRACKLET_HOLD";
        else if (paired_extent_verified &&
                 (recent->observation.bbox.width > current_bbox_.width ||
                  recent->observation.bbox.height > current_bbox_.height))
          output.motion_gate_reason = "SUSPECTED_PAIRED_CROP";
        else if (paired_tracklet_crop && corroborated_visual_crop)
          output.motion_gate_reason = "SUSPECTED_PAIRED_TRACKLET_CROP";
        complete_frame(plan, output);
        return output;
      }
    }
    if (disposition == RecentDisposition::kSearch && selected) {
      selected->quality = QualityLevel::kRejected;
      // A prior direct decision may have allowed acceptance without learning.
      // It cannot override a subsequent vehicle search decision.
      if (config_.road3_vehicle_occlusion_guard &&
          config_.staged_vehicle(target_class_.target_class_id))
        recognized_learning_paused = false;
    }
    const auto& search_trace = output.unknown_response_vote_enabled
        ? unknown_search_trace_ : unknown_grace_trace_;
    if (config_.unknown_search_seed_min_ms > 0 && recent &&
        std::string(output.unknown_grace_exit_reason) == "TIMEOUT" &&
        search_trace && search_trace->frames >= 3 &&
        (output.unknown_response_vote_enabled || search_trace->peak_clean_frames >= 1) &&
        search_trace->last_ms - search_trace->since_ms >=
            config_.unknown_search_seed_min_ms &&
        plan.timestamp_ms - search_trace->last_ms <= config_.motion_max_dt_ms &&
        bbox_iou(search_trace->bbox, recent->observation.bbox) >=
            config_.template_agreement_iou) {
      const auto& candidate = search_trace->bbox;
      unknown_grace_search_seed = centered_box(
          candidate.x + 0.5F * candidate.width,
          candidate.y + 0.5F * candidate.height,
          current_bbox_, frame_size_);
    }
    if (unknown_grace_since_ms_ &&
        std::string(output.unknown_grace_exit_reason) == "NONE") {
      output.unknown_grace_exit_reason = "TRACKING_GATE";
    }
    promote_shadow_prediction();
    clear_suspicion();
    clear_unknown_grace();
  } else if (anchor && recent) {
    output.template_iou = bbox_iou(anchor->observation.bbox, recent->observation.bbox);
    if (anchor->quality == QualityLevel::kReliable &&
        recent->quality == QualityLevel::kReliable) {
      if (output.template_iou < config_.template_agreement_iou) {
        selected = anchor;
        force_confirmation = true;
      } else {
        selected = anchor->observation.metrics.raw_score >=
                           recent->observation.metrics.raw_score
                       ? anchor
                       : recent;
      }
    } else if (anchor->quality == QualityLevel::kReliable) {
      selected = anchor;
    } else if (recent->quality == QualityLevel::kReliable) {
      selected = recent;
      force_confirmation = true;
    } else {
      selected = quality_rank(anchor->quality) >= quality_rank(recent->quality)
                     ? anchor
                     : recent;
    }
  } else if (anchor) {
    selected = anchor;
  } else if (recent) {
    selected = recent;
    if (recent->quality == QualityLevel::kReliable) force_confirmation = true;
  }

  if (plan.mode == TrackingMode::kOcclusionHold) {
    output.motion_control_authorized = plan.motion_control_authorized;
    output.control_valid = output.motion_control_authorized;
    output.occlusion_coast_age_frames = plan.occlusion_coast_age_frames;
    output.occlusion_hold_remaining_frames = plan.hold_remaining_frames;
    output.occlusion_probe_type = plan.occlusion_probe_type;
    publish_occlusion_evidence(output);
    output.occlusion_suspicion_started = false;
    output.occlusion_suspicion_cleared = false;
    if (selected) {
      output.quality = selected->quality;
      output.selected_template = selected->observation.template_kind;
      output.selected_metrics = selected->observation.metrics;
      output.normalized_center_residual = selected->center_residual;
      output.area_log_change = selected->area_log_change;
      output.aspect_log_change = selected->aspect_log_change;
    }
    const bool probe_hit = selected && anchor && recent &&
        anchor->quality == QualityLevel::kReliable &&
        recent->quality == QualityLevel::kReliable &&
        output.template_iou >= config_.template_agreement_iou;
    if (plan.occlusion_probe_type != OcclusionProbeType::kNone) {
      output.occlusion_probe_motion_bbox = plan.motion_predicted_bbox;
      if (selected) output.occlusion_probe_bbox = selected->observation.bbox;
      if (anchor) output.occlusion_probe_anchor_reliable = anchor->quality == QualityLevel::kReliable;
      if (recent) output.occlusion_probe_recent_reliable = recent->quality == QualityLevel::kReliable;
      if (anchor) {
        output.occlusion_probe_anchor_score_gate = anchor->score_gate;
        output.occlusion_probe_anchor_center_gate = anchor->center_gate;
        output.occlusion_probe_anchor_area_gate = anchor->area_gate;
        output.occlusion_probe_anchor_aspect_gate = anchor->aspect_gate;
      }
      if (recent) {
        output.occlusion_probe_recent_score_gate = recent->score_gate;
        output.occlusion_probe_recent_center_gate = recent->center_gate;
        output.occlusion_probe_recent_area_gate = recent->area_gate;
        output.occlusion_probe_recent_aspect_gate = recent->aspect_gate;
      }
      if (anchor && recent)
        output.occlusion_probe_template_gate = output.template_iou >= config_.template_agreement_iou;
      if (!anchor || !recent) output.occlusion_probe_rejection = "MISSING_TEMPLATE";
      else if (anchor->quality != QualityLevel::kReliable ||
               recent->quality != QualityLevel::kReliable)
        output.occlusion_probe_rejection = "QUALITY_OR_MOTION_GEOMETRY";
      else if (!*output.occlusion_probe_template_gate)
        output.occlusion_probe_rejection = "TEMPLATE_AGREEMENT";
      if (plan.occlusion_probe_type == OcclusionProbeType::kConfirm && probe_hit) {
        if (!pending_coast_candidate || pending_coast_candidate->frame_id != last_frame_id_) {
          output.occlusion_probe_rejection = "MISSING_CANDIDATE";
        } else {
          const auto& reference = pending_coast_candidate->bbox;
          const auto& bbox = selected->observation.bbox;
          output.occlusion_probe_cross_iou = bbox_iou(reference, bbox) >= config_.occlusion_confirmation_iou;
          output.occlusion_probe_cross_center = normalized_center_distance(bbox, reference) <= config_.occlusion_confirmation_center_distance;
          output.occlusion_probe_cross_area = area_log_delta(bbox, reference) <= config_.occlusion_confirmation_max_area_log_change;
          output.occlusion_probe_cross_aspect = aspect_log_delta(bbox, reference) <= config_.occlusion_confirmation_max_aspect_log_change;
          output.occlusion_probe_cross_gate = *output.occlusion_probe_cross_iou &&
              *output.occlusion_probe_cross_center && *output.occlusion_probe_cross_area &&
              *output.occlusion_probe_cross_aspect;
          if (!*output.occlusion_probe_cross_gate) output.occlusion_probe_rejection = "CONFIRM_GEOMETRY";
        }
      }
    }
    if (plan.occlusion_probe_type != OcclusionProbeType::kNone)
      output.occlusion_probe_confirmation_required = 2;
    if (plan.occlusion_probe_type == OcclusionProbeType::kSearch && probe_hit) {
      coast_probe_candidate_ = CoastProbeCandidate{plan.frame_id, selected->observation.bbox};
      output.occlusion_probe_confirmation_hits = 1;
    } else if (plan.occlusion_probe_type == OcclusionProbeType::kConfirm && probe_hit &&
               output.occlusion_probe_cross_gate.value_or(false)) {
      accept_observation(plan, *selected,
                         AcceptedObservationPath::kOcclusionProbeRecovery,
                         output, response);
      output.motion_control_authorized = false;
      output.occlusion_hold_remaining_frames = 0;
      output.occlusion_probe_confirmation_hits = 2;
      complete_frame(plan, output);
      return output;
    }
    // No observation-side effects are allowed before two consistent hits.
    occlusion_coast_age_frames_ = plan.occlusion_coast_age_frames;
    if (hold_remaining_frames_ > 0) --hold_remaining_frames_;
    if (hold_remaining_frames_ == 0) coast_probe_candidate_.reset();
    mode_ = hold_remaining_frames_ > 0 ? TrackingMode::kOcclusionHold
                                      : mode_for_timestamp(plan.timestamp_ms);
    complete_frame(plan, output);
    return output;
  }

  bool accepted = false;
  AcceptedObservationPath acceptance_path = AcceptedObservationPath::kDirect;
  const bool detector_verification_active =
      plan.hypothesis_source == HypothesisSource::kDetector ||
      active_detector_candidate_.has_value();
  const bool hold_source_mode =
      plan.mode == TrackingMode::kTracking ||
      plan.mode == TrackingMode::kUncertain ||
      plan.mode == TrackingMode::kLocalRecovery;
  if (!ordinary_recent &&
      selected && !hold_used_for_loss_) {
    // Only normal, accepted tracking observations may enter stable history.
    // Confirmation and all motion/template effects happen after evidence.
    const bool directly_accepted =
        selected->quality == QualityLevel::kReliable && !loss_start_ms_ &&
        plan.mode == TrackingMode::kTracking && !force_confirmation &&
        !detector_verification_active;
    occlusion_decision_ = occlusion_evidence_.observe(OcclusionEvidenceInput{
        selected->observation.bbox, plan.motion_predicted_bbox,
        selected->observation.metrics, directly_accepted,
        anchor && recent && output.template_iou < config_.template_agreement_iou,
        detector_verification_active});
    occlusion_suspicion_frames_ = occlusion_decision_.suspicion_active
        ? occlusion_suspicion_frames_ + 1 : 0;
  } else if (!selected || ordinary_recent) {
    occlusion_decision_ = occlusion_evidence_.observe_gap();
  }
  publish_occlusion_evidence(output);
  if (!uses_unified_recovery() && !ordinary_recent && selected &&
      !hold_used_for_loss_ && hold_source_mode &&
      !detector_verification_active && occlusion_decision_.triggered) {
    const ScaleReference reference{*occlusion_decision_.reference_width,
                                   *occlusion_decision_.reference_height};
    motion_.freeze_scale(reference.width, reference.height);
    validate_bbox(motion_.current_bbox(), frame_size_.width, frame_size_.height);
    frozen_scale_reference_ = reference;
    // A configuration retained for compatibility may exceed twelve; it cannot
    // expand the control authorization ceiling.
    const auto budget = static_cast<std::size_t>(
        std::min(12, config_.occlusion_hold_frames));
    occlusion_coast_age_frames_ = 1;
    hold_remaining_frames_ = budget - 1;
    hold_used_for_loss_ = true;
    loss_start_ms_ = plan.timestamp_ms;
    recovery_conflict_seen_ = false;
    conflict_detector_refresh_sent_ = false;
    ++detector_eligibility_generation_;
    confirmations_.clear();
    coast_probe_candidate_.reset();
    detector_candidates_.clear();
    active_detector_candidate_.reset();
    stable_frames_ = 0;
    mode_ = TrackingMode::kOcclusionHold;
    output.mode = mode_;
    output.quality = selected->quality;
    output.selected_template = selected->observation.template_kind;
    output.selected_metrics = selected->observation.metrics;
    output.normalized_center_residual = selected->center_residual;
    output.area_log_change = selected->area_log_change;
    output.aspect_log_change = selected->aspect_log_change;
    output.tracking_bbox = motion_.current_bbox();
    output.display_bbox = output.tracking_bbox;
    output.control_bbox = output.tracking_bbox;
    output.bbox = output.display_bbox;
    output.hypothesis_source = HypothesisSource::kMotion;
    output.motion_control_authorized = true;
    output.control_valid = true;
    output.occlusion_hold_triggered = true;
    output.occlusion_coast_age_frames = 1;
    output.occlusion_hold_remaining_frames = budget;
    output.occlusion_consecutive_unreliable_frames =
        selected->quality == QualityLevel::kReliable
            ? 0 : static_cast<std::size_t>(consecutive_unreliable_frames_ + 1);
    output.occlusion_observation_width = selected->observation.bbox.width;
    output.occlusion_observation_height = selected->observation.bbox.height;
    for (auto& diagnostic : output.detector_candidate_diagnostics) {
      if (!diagnostic.batch_eligible) continue;
      diagnostic.batch_eligible = false;
      diagnostic.position_gate_pass = false;
      diagnostic.queued = false;
      diagnostic.candidate_id.reset();
      diagnostic.rejection = DetectorCandidateRejection::kHoldInvalidated;
    }
    complete_frame(plan, output);
    return output;
  }
  const bool candidate_search_path = uses_unified_recovery() && loss_start_ms_;
  if (candidate_search_path) {
    if (recent && safe) {
      output.template_iou = bbox_iou(recent->observation.bbox, safe->observation.bbox);
    }
    selected = confirm_recovery_candidate(plan, recent, safe, output);
    if (selected) {
      accepted = true;
      acceptance_path = AcceptedObservationPath::kSearchReacquisition;
    }
  }
  if (selected) {
    output.quality = selected->quality;
    output.selected_template = selected->observation.template_kind;
    output.selected_metrics = selected->observation.metrics;
    output.normalized_center_residual = selected->center_residual;
    output.area_log_change = selected->area_log_change;
    output.aspect_log_change = selected->aspect_log_change;
    if (ordinary_recent) {
      accepted = selected->quality == QualityLevel::kReliable ||
                 response_continuity_reanchor ||
                 output.unknown_learning_paused || recognized_learning_paused;
      if (paired_tracklet_reanchor && accepted)
        acceptance_path = AcceptedObservationPath::kPairedTrackletReanchor;
    } else if (!candidate_search_path && selected->quality == QualityLevel::kReliable &&
        !(config_.motion_search_enabled && occlusion_decision_.triggered) &&
        plan.hypothesis_source != HypothesisSource::kDetector) {
      const bool recovery = loss_start_ms_.has_value() ||
                            plan.mode != TrackingMode::kTracking ||
                            force_confirmation;
      if (!recovery) {
        accepted = true;
      } else {
        const bool fixed_center_gate =
            config_.max_reacquisition_center_distance == 0.0F ||
            selected->center_residual <=
                config_.max_reacquisition_center_distance;
        if (!fixed_center_gate) {
          confirmations_.clear();
        } else if (add_confirmation(plan.frame_id,
                                    selected->observation.bbox)) {
          accepted = true;
          acceptance_path =
              plan.mode == TrackingMode::kLocalRecovery ||
                      plan.mode == TrackingMode::kAssistedRecovery ||
                      plan.mode == TrackingMode::kLost
                  ? AcceptedObservationPath::kLocalOrDeeperRecovery
                  : AcceptedObservationPath::kShortConfirmation;
        }
      }
    }
  }

  const bool detector_plan =
      !uses_unified_recovery() && plan.hypothesis_source == HypothesisSource::kDetector &&
      plan.detector_candidate_id && active_detector_candidate_ &&
      active_detector_candidate_->queued.id == *plan.detector_candidate_id;
  bool discard_active_detector = false;
  if (detector_plan) {
    ActiveDetectorCandidate& active = *active_detector_candidate_;
    const bool templates_agree =
        anchor && anchor->quality == QualityLevel::kReliable &&
        (!recent || recent->quality != QualityLevel::kReliable ||
         output.template_iou >= config_.template_agreement_iou);
    if (!active.locked) {
      if (!plan.detector_same_class_ambiguous && selected && templates_agree &&
          selected->quality == QualityLevel::kReliable &&
          detector_geometry_consistent(plan.predicted_bbox,
                                       selected->observation.bbox)) {
        active.locked = true;
        active.locked_probe_index = plan.detector_probe_index;
        active.locked_bbox = selected->observation.bbox;
        active.confirmation_attempts = 1;
        active.confirmation_boxes = {selected->observation.bbox};
      } else if (active.next_probe >= active.queued.probes.size()) {
        discard_active_detector = true;
      }
    } else {
      ++active.confirmation_attempts;
      if (selected && templates_agree &&
          selected->quality == QualityLevel::kReliable &&
          detector_confirmation_consistent(selected->observation.bbox)) {
        active.locked_bbox = selected->observation.bbox;
        active.confirmation_boxes.push_back(selected->observation.bbox);
      }
    }
    output.detector_candidate_locked = active.locked;
    output.detector_confirmation_attempts = active.confirmation_attempts;
    output.detector_confirmation_hits = active.confirmation_boxes.size();
    if (active.locked &&
        active.confirmation_boxes.size() >=
            static_cast<std::size_t>(config_.confirmation_required)) {
      accepted = true;
      acceptance_path = AcceptedObservationPath::kDetectorRecovery;
    } else if (active.locked &&
               active.confirmation_attempts >=
                   static_cast<std::size_t>(config_.confirmation_window)) {
      discard_active_detector = true;
    }
  }

  if (accepted && acceptance_path == AcceptedObservationPath::kSearchReacquisition) {
    defer_recovery_acceptance(plan, *selected, output);
  } else if (accepted) {
    accept_observation(plan, *selected, acceptance_path, output, response,
                       response_continuity_reanchor);
    if (detector_paired_safe_reanchor)
      output.motion_gate_reason = "DETECTOR_PAIRED_SAFE_REANCHOR";
    if (paired_tracklet_reanchor)
      output.motion_gate_reason = response_continuity_reanchor
          ? "RESPONSE_CONTINUITY_REANCHOR"
          : plan.full_object_tracker_reanchor_bbox
          ? "SUSPECTED_PAIRED_FULL_OBJECT_REANCHOR"
          : "SUSPECTED_PAIRED_REANCHOR";
    if (recognized_learning_paused) stable_frames_ = 0;
    const bool response_degraded = response.psr_drop || response.apce_drop ||
                                   response.peak_margin_drop;
    if (plan.suspected_detector_guard) {
      search_motion_reference_ = motion_.snapshot(plan.timestamp_ms);
      search_motion_reference_held_ = false;
      search_motion_clean_since_ms_.reset();
    } else if (response_degraded) {
      search_motion_reference_held_ = true;
      search_motion_clean_since_ms_.reset();
    } else if (search_motion_reference_held_) {
      if (!search_motion_clean_since_ms_) {
        search_motion_clean_since_ms_ = plan.timestamp_ms;
      }
      if (plan.timestamp_ms - *search_motion_clean_since_ms_ >=
          config_.suspicion_clear_ms) {
        search_motion_reference_ = motion_.snapshot(plan.timestamp_ms);
        search_motion_reference_held_ = false;
        search_motion_clean_since_ms_.reset();
      }
    } else {
      search_motion_reference_ = motion_.snapshot(plan.timestamp_ms);
    }
    if (ordinary_recent && !recent_probation_) {
      // Edge-censored samples cannot redefine an established response
      // reference. Otherwise a slow disappearance lowers the reference along
      // with the response and can normalize tracking the remaining background.
      // A target initialized at the edge still needs its initial reference;
      // preserve that ordinary minimum-sample bootstrap.
      output.response_baseline_paused_clipped =
          response.reference &&
          (touches_image_boundary(output.tracking_bbox, frame_size_) ||
          touches_image_boundary(selected->observation.decoded_bbox.value_or(
              selected->observation.bbox), frame_size_));
      if (output.response_baseline_paused_clipped) response_baseline_.freeze();
      else response_baseline_.resume_tracking();
      if (!output.response_baseline_paused_clipped &&
          !plan.suspected_detector_guard && !output.unknown_learning_paused &&
          !recognized_learning_paused) {
        response_baseline_.observe_trusted(selected->observation.metrics);
      }
    }
  } else {
    motion_risk_streak_ = 0;
    motion_response_drop_since_ms_.reset();
    motion_recent_residuals_.clear();
    motion_clean_since_ms_.reset();
    response_baseline_.freeze();
    const bool starting_search = !loss_start_ms_;
    if (starting_search && ordinary_recent &&
        target_class_.status == TargetClassStatus::kUnknown &&
        config_.unknown_response_grace_ms > 0 &&
        (unknown_grace_search_seed ||
         normalized_center_distance(motion_.current_bbox(), current_bbox_) >
             config_.max_center_distance)) {
      // A coherent recent trace seeds search without becoming trusted control
      // or a template update. Hard failures retain the last-trusted fallback.
      motion_.initialize(unknown_grace_search_seed.value_or(current_bbox_), plan.timestamp_ms,
                         frame_size_.width, frame_size_.height);
      search_motion_reference_.reset();
      search_motion_reference_held_ = false;
      search_motion_clean_since_ms_.reset();
      output.motion_gate_reason = unknown_grace_search_seed
          ? "SEARCH_REANCHORED_GRACE_TRACE"
          : "SEARCH_REANCHORED_LAST_TRUSTED";
    }
    if (starting_search) {
      vehicle_passage_start_.reset();
      vehicle_rear_motion_ = false;
      vehicle_transverse_ = false;
    }
    if (passage) {
      vehicle_passage_start_ = plan.timestamp_ms;
      vehicle_rear_motion_ = rear_motion;
      vehicle_transverse_ = transverse;
      if (entry) {
        output.vehicle_fast_entry = true;
        vehicle_boundary_.predict(*passage, plan.timestamp_ms, frame_size_);
      }
      // Search only. No observation, template update or extra control time.
      motion_.reanchor_preserving_velocity(passage->bbox, *passage, plan.timestamp_ms);
      search_motion_reference_ = *passage;
      search_motion_reference_held_ = true;
    }
    const auto& search_size = vehicle_passage_start_ && search_motion_reference_held_ &&
        search_motion_reference_ && (passage || vehicle_passage_start_ == loss_start_ms_) &&
        (vehicle_rear_motion_ ||
         (config_.road3_vehicle_return_probe && target_class_.class_only_match) ||
         std::abs(search_motion_reference_->velocity_x) < search_motion_reference_->bbox.width)
        ? search_motion_reference_->bbox : current_bbox_;
    motion_.freeze_scale(search_size.width, search_size.height);
    output.tracking_bbox = plan.camera_motion_applied
        ? plan.motion_predicted_bbox : motion_.current_bbox();
    output.display_bbox = output.tracking_bbox;
    output.control_bbox = output.tracking_bbox;
    output.bbox = output.display_bbox;
    ++consecutive_unreliable_frames_;
    if (starting_search) loss_start_ms_ = plan.timestamp_ms;
    if (starting_search) recovery_conflict_seen_ = false;
    if (starting_search) conflict_detector_refresh_sent_ = false;
    mode_ = mode_for_timestamp(plan.timestamp_ms);
    output.mode = mode_;
    if (starting_search && uses_unified_recovery()) {
      invalidate_unified_recovery();
      last_detector_request_ms_.reset();
      confirmations_.clear();
      coast_probe_candidate_.reset();
      detector_candidates_.clear();
      active_detector_candidate_.reset();
    }
    if (config_.motion_search_enabled && !motion_search_active_) {
      const MotionSnapshot current_motion = motion_.snapshot(plan.timestamp_ms);
      const float trend_dot = search_motion_reference_
          ? current_motion.velocity_x * search_motion_reference_->velocity_x +
                current_motion.velocity_y * search_motion_reference_->velocity_y
          : 0.0F;
      // A noisy final acceleration can reverse the open-loop velocity before
      // search begins. The last accepted trend is safer than extrapolating
      // that reversal, even if no separate motion freeze was triggered.
      const bool use_reference = search_motion_reference_ &&
          (trend_dot < 0.0F ||
           (config_.search_preserve_held_trend_enabled && search_motion_reference_held_));
      output.search_entry_motion = current_motion;
      output.search_entry_reference = search_motion_reference_;
      output.search_entry_reference_held = search_motion_reference_held_;
      output.search_entry_uses_reference = use_reference;
      // A held reference also protects against one corrupted component or a
      // collapse in speed; neither necessarily reverses the 2D dot product.
      if (use_reference) {
        motion_.begin_search(plan.timestamp_ms, *search_motion_reference_);
      } else {
        motion_.begin_search(plan.timestamp_ms);
      }
      motion_search_active_ = true;
    }
    if (config_.motion_search_enabled && motion_search_active_) {
      const MotionSnapshot snapshot = motion_.snapshot(plan.timestamp_ms);
      output.motion_search_age_ms = snapshot.search_age_ms;
      output.motion_prediction_confident = snapshot.prediction_confident;
      output.motion_velocity_x = snapshot.velocity_x;
      output.motion_velocity_y = snapshot.velocity_y;
      output.motion_acceleration_x = snapshot.acceleration_x;
      output.motion_acceleration_y = snapshot.acceleration_y;
      output.motion_scale_velocity_width = snapshot.scale_velocity_width;
      output.motion_scale_velocity_height = snapshot.scale_velocity_height;
    }
    if (plan.camera_motion_applied) {
      output.motion_prediction_confident = plan.motion_prediction_confident;
      output.motion_velocity_x = plan.motion_velocity_x;
      output.motion_velocity_y = plan.motion_velocity_y;
      output.motion_acceleration_x = output.motion_acceleration_y = 0.0F;
      output.motion_scale_velocity_width = output.motion_scale_velocity_height = 0.0F;
    }
    output.motion_control_authorized = search_control_live(plan.timestamp_ms);
    output.control_valid = output.motion_control_authorized;
    output.accepted = false;
    stable_frames_ = 0;
  }

  if (!accepted && discard_active_detector) {
    active_detector_candidate_.reset();
    confirmations_.clear();
  }

  const bool clipped_learning_sample = accepted &&
      (touches_image_boundary(output.tracking_bbox, frame_size_) ||
       (selected && touches_image_boundary(selected->observation.decoded_bbox.value_or(
           selected->observation.bbox), frame_size_)));

  if (accepted && acceptance_path ==
                      AcceptedObservationPath::kSearchReacquisition) {
    // The commit frame stages the confirmed target. Probation evidence starts
    // on subsequent ordinary tracking frames, never on the reacquisition hit.
  } else if (rollback_pending_) {
    // The committed heads ran this frame. Retire the abandoned staged slot
    // before a subsequent frame can request a new stage.
  } else if (clipped_learning_sample && !recovery_probation_) {
    // A boundary crop contains only part of the object. Continue tracking it,
    // but do not learn a new ordinary template from that incomplete sample or
    // promote a pending ordinary update using clipped validation frames.
    output.template_learning_paused_clipped = true;
    stable_frames_ = 0;
    if (recent_probation_) output.template_action = TemplateAction::kRollbackRecent;
  } else if (output.unknown_learning_paused) {
    stable_frames_ = 0;
    if (recent_probation_) output.template_action = TemplateAction::kRollbackRecent;
  } else if (recent_probation_) {
    const bool corroborated_staged = recovery_probation_ && accepted &&
        !output.reacquired && !force_confirmation &&
        output.quality == QualityLevel::kReliable &&
        output.selected_template == TemplateKind::kStaged &&
        !output.recovery_probation_geometry_conflict &&
        staged && recent &&
        bbox_iou(staged->observation.bbox, recent->observation.bbox) >= 0.70F &&
        recent->observation.metrics.psr >= config_.weak_psr &&
        recent->observation.metrics.apce >= config_.reliable_apce &&
        recent->observation.metrics.peak_margin >= config_.weak_peak_margin &&
        plan.recovery_probation_detector_source_frame_id;
    if (corroborated_staged) {
      const auto source = *plan.recovery_probation_detector_source_frame_id;
      if (!last_recovery_probation_detector_source_ ||
          source > *last_recovery_probation_detector_source_) {
        if (!last_recovery_probation_detector_ms_ ||
            plan.timestamp_ms - *last_recovery_probation_detector_ms_ > 500)
          recovery_probation_detector_hits_ = 0;
        ++recovery_probation_detector_hits_;
        last_recovery_probation_detector_source_ = source;
        last_recovery_probation_detector_ms_ = plan.timestamp_ms;
      }
      output.recovery_probation_detector_support = true;
    }
    output.recovery_probation_detector_hits = recovery_probation_detector_hits_;
    if (discard_weak_trial) {
      output.template_action = TemplateAction::kRollbackRecent;
      retain_recent = accepted && !force_confirmation && !clipped_learning_sample &&
          output.motion_update_valid && output.selected_template == TemplateKind::kRecent &&
          acceptance_path == AcceptedObservationPath::kDirect;
    } else if (weak_vehicle_split && accepted) {
      output.recovery_reason = weak_vehicle_probation_ ? "WEAK_RECOVERY_TEMPLATE_OFFSET" :
                                                         "TRIMMED_RECOVERY_TEMPLATE_OFFSET";
      const float overlap = bbox_iou(recent->observation.bbox, plan.motion_predicted_bbox);
      const bool corroborated = config_.road3_vehicle_resume_fit && !clipped_learning_sample &&
          !plan.vehicle_trial_veto && !touches_image_boundary(plan.motion_predicted_bbox, frame_size_) &&
          !touches_image_boundary(staged->observation.bbox, frame_size_) &&
          !touches_image_boundary(staged->observation.decoded_bbox.value_or(staged->observation.bbox),
                                  frame_size_) &&
          !force_confirmation && !plan.detector_same_class_ambiguous && !plan.camera_motion_applied &&
          !plan.visual_occlusion_search && !output.recovery_probation_geometry_conflict &&
          !staged->observation.appearance_unconfirmed && !motion_freeze_since_ms_ &&
          output.motion_update_valid && output.selected_template == TemplateKind::kRecent &&
          acceptance_path == AcceptedObservationPath::kDirect &&
          plan.frame_id == last_frame_id_ + 1 &&
          plan.timestamp_ms - last_timestamp_ms_ <= config_.motion_max_dt_ms &&
          overlap >= .60F && output.template_iou >= .45F &&
          recent->observation.metrics.peak_margin >= std::max(.08F, config_.reliable_peak_margin);
      if (!corroborated || split_axis != trial_offset_axis_) trial_consistent_frames_ = 0;
      if (corroborated) ++trial_consistent_frames_;
      trial_offset_axis_ = split_axis;
      if (++weak_vehicle_split_frames_ >= config_.recent_probation_frames) {
        output.template_action = TemplateAction::kRollbackRecent;
        // Keep the existing committed head only after an uninterrupted
        // window of reliable, converged observations. Never promote Staged.
        retain_recent = trial_consistent_frames_ >= std::max(3, config_.recent_probation_frames) &&
                        overlap >= .80F;
      }
    } else if (accepted && probation_templates_agree &&
        output.quality == QualityLevel::kReliable && !output.reacquired &&
        !force_confirmation) {
      ++probation_reliable_frames_;
      if (probation_reliable_frames_ >= config_.recent_probation_frames) {
        output.template_action = TemplateAction::kCommitRecent;
      }
    } else if (corroborated_staged &&
               recovery_probation_detector_hits_ >= 2) {
      output.template_action = TemplateAction::kCommitRecent;
      output.recovery_probation_detector_commit = true;
    } else if (recovery_probation_ && accepted && staged &&
               output.selected_template == TemplateKind::kStaged) {
      // A reliable staged head keeps the recovered target alive, but recent
      // disagreement contributes no evidence toward committing recent.
      probation_reliable_frames_ = 0;
    } else {
      output.template_action = TemplateAction::kRollbackRecent;
    }
  } else if (accepted && !output.reacquired && !force_confirmation &&
             stable_frames_ >= config_.stable_frames_for_update &&
             plan.timestamp_ms - last_recent_update_ms_ >=
                 config_.recent_update_interval_ms) {
    output.template_action = TemplateAction::kStageRecent;
  }

  // A new template can have a sharp peak on a stationary pole. Do not
  // promote it until movement is consistent with the held trajectory.
  if (recovery_probation_ && !recovery_rollback_.empty() && vehicle_passage_start_ &&
      !plan.vehicle_history_interrupted && !plan.camera_motion_applied &&
      accepted && !output.reacquired) {
    const auto& saved = recovery_rollback_.front();
    const auto elapsed = plan.timestamp_ms - saved.stage_ms;
    if (saved.loss_start_ms == vehicle_passage_start_ && saved.search_reference &&
        elapsed >= 0 && elapsed <= 350 &&
        plan.timestamp_ms - *vehicle_passage_start_ <= config_.motion_search_confidence_ms) {
      const float vx = saved.search_reference->velocity_x;
      const float expected = std::abs(vx) * elapsed * .001F;
      const float actual = std::copysign(1.F, vx) *
          (output.tracking_bbox.x + .5F * output.tracking_bbox.width - saved.stage_x);
      if (expected >= .30F * saved.bbox.width && actual < .35F * expected) {
        output.template_action = TemplateAction::kRollbackRecent;
        retain_recent = false;
        output.recovery_probation_detector_commit = false;
        output.motion_gate_reason = "VEHICLE_PASSAGE_STALLED";
      } else if (elapsed < 250 && expected < saved.bbox.width &&
                 output.template_action == TemplateAction::kCommitRecent) {
        output.template_action = TemplateAction::kNone;
        output.recovery_probation_detector_commit = false;
      }
    }
  }
  // A split between two strong, overlapping heads can outlast the
  // probation budget. Discard Staged and its history as usual. Keep only
  // Recent's position for a possible one-frame search crop after rollback.
  if (output.template_action == TemplateAction::kRollbackRecent &&
      recovery_probation_ && !rollback_pending_ && config_.guarded_visual_tracking_enabled &&
      config_.unknown_response_grace_ms > 0 && target_class_.status == TargetClassStatus::kUnknown &&
      config_.detector_target_mode == DetectorTargetMode::kFullObject &&
      output.recovery_probation_geometry_conflict && recent && staged &&
      recent->quality == QualityLevel::kReliable && staged->quality == QualityLevel::kReliable &&
      !recent->observation.appearance_unconfirmed && !plan.visual_occlusion_search &&
      bbox_iou(recent->observation.bbox, staged->observation.bbox) >= 0.25F &&
      !touches_image_boundary(recent->observation.bbox, frame_size_)) {
    rollback_recent_crop_ = recent->observation.bbox;
  }
  output.detector_candidates_queued = uses_unified_recovery()
      ? recovery_candidates_.detector_count() : detector_candidates_.size();
  complete_frame(plan, output, retain_recent);
  return output;
} catch (...) {
  // Keep the frame open until it has a complete result so malformed probe
  // identities and validation errors revoke coast just like inference errors.
  abort_frame();
  throw;
}

}  // namespace nanotrack
