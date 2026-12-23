#include "long_term_runtime.hpp"
#include "detector_crop.hpp"
#include "scoped_cleanup.hpp"
#include "target_class.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace nanotrack {

namespace {

// Calibrate either the detector geometry or the final tracking extent.
// Exclude detections on the full-frame boundary and very small detections.
BBox calibrated_vehicle_box(const BBox& box, FrameSize size, float scale) {
  if (scale == 1.F || box.x <= 0 || box.y <= 0 ||
      box.x + box.width >= size.width || box.y + box.height >= size.height ||
      std::min(box.width, box.height) * scale < 10.F) return box;
  const float w = box.width * scale, h = box.height * scale;
  return {box.x + .5F * (box.width - w), box.y + .5F * (box.height - h), w, h};
}

void select_initial_tracker_seed(TargetClassInitializationResult& result,
                                 const ImageView& image,
                                 const TargetClassRuntimeConfig& class_config,
                                 const ControllerConfig& config) {
  const FrameSize size{image.width, image.height};
  result.tracker_seed_bbox = result.original_roi;
  if (!config.detector_aligned_initialization_enabled) return;
  result.tracker_seed_reason = "NO_ESTABLISHED_MATCH";
  if (result.target_class.status != TargetClassStatus::kEstablished ||
      !result.target_class.selected_candidate || !result.batch) return;
  result.tracker_seed_reason = "SUBTARGET_MODE";
  if (config.detector_target_mode != DetectorTargetMode::kFullObject) return;
  result.tracker_seed_reason = "STALE_DETECTION";
  if (result.batch->source_frame_id != result.frame_id ||
      result.batch->source_timestamp_ms != result.timestamp_ms) return;
  const auto& match = *result.target_class.selected_candidate;
  const auto& box = match.clipped_bbox;
  const float cx = result.original_roi.x + result.original_roi.width * 0.5F;
  const float cy = result.original_roi.y + result.original_roi.height * 0.5F;
  const auto contains_click = [&](const BBox& candidate) {
    return cx >= candidate.x && cy >= candidate.y &&
        cx < candidate.x + candidate.width && cy < candidate.y + candidate.height;
  };
  const float confidence_floor = std::max(
      0.5F, class_config.match_config.confidence_for(match.candidate.class_id));
  result.tracker_seed_reason = "WEAK_OR_OFF_CLICK_MATCH";
  // A click specifies a point. Its ROI size need not match the object's extent.
  if (!match.eligible || match.candidate.confidence <= confidence_floor ||
      !contains_click(box)) return;

  // Class establishment chooses among classes, not instances. Two overlapping
  // cars can establish class CAR while leaving the clicked identity ambiguous.
  // Inspect the complete batch even when the interactive caller selected one.
  std::size_t instances_at_click = 0;
  for (const auto& candidate : result.batch->candidates) {
    const auto& b = candidate.bbox;
    if (candidate.class_id < 0 ||
        static_cast<std::size_t>(candidate.class_id) >= class_config.class_count ||
        !std::isfinite(candidate.confidence) ||
        candidate.confidence <= std::max(0.5F, class_config.match_config.min_confidence) ||
        !std::isfinite(b.x) || !std::isfinite(b.y) ||
        !std::isfinite(b.width) || !std::isfinite(b.height) ||
        b.width <= 0.F || b.height <= 0.F) continue;
    if (contains_click(clip_bbox(b, size.width, size.height))) ++instances_at_click;
  }
  result.tracker_seed_reason = "AMBIGUOUS_CLICK_INSTANCES";
  if (instances_at_click != 1) return;
  // A tall, narrow selection can describe the visible end of an
  // occluded vehicle. Do not silently expand it into the broadside of
  // a neighbour when the selection sits at that detection's outer edge.
  const auto& roi = result.original_roi;
  if (result.measured_roi && config.road3_vehicle_rect_seed &&
      config.vehicle_passage_enabled(match.candidate.class_id) &&
      roi.height > roi.width && box.width > 2.F * roi.width &&
      box.height > 1.5F * roi.height &&
      std::abs(cx - box.x - .5F * box.width) > .35F * box.width) {
    result.target_class.class_only_match = true;
    result.tracker_seed_reason = "VEHICLE_OFF_CENTER_EXPANSION";
    return;
  }
  if (result.measured_roi && config.road3_vehicle_body_seed && config.road3_vehicle_rect_seed &&
      config.road3_vehicle_long_body && config.vehicle_passage_enabled(match.candidate.class_id) &&
      measured_vehicle_end(image, roi, box)) {
    result.target_class.class_only_match = true;
    result.preserved_vehicle_end = true;
    result.tracker_seed_reason = "VEHICLE_SHORT_BODY";
    return;
  }
  result.tracker_seed_bbox = box;
  if (config.staged_vehicle(match.candidate.class_id)) {
    const auto calibrated = calibrated_vehicle_box(box, size, config.road3_vehicle_size_scale);
    if (contains_click(calibrated)) result.tracker_seed_bbox = calibrated;
  }
  result.detector_aligned_seed = true;
  result.tracker_seed_reason = "UNIQUE_SAME_FRAME_CLICK";
}

float bright_fraction(const ImageView& image, const BBox& box) {
  const int left = std::clamp(static_cast<int>(std::lround(box.x)), 0, image.width - 1);
  const int top = std::clamp(static_cast<int>(std::lround(box.y)), 0, image.height - 1);
  const int right = std::clamp(left + std::max(1, static_cast<int>(std::lround(box.width))),
                               left + 1, image.width);
  const int bottom = std::clamp(top + std::max(1, static_cast<int>(std::lround(box.height))),
                                top + 1, image.height);
  std::size_t bright = 0;
  for (int y = top; y < bottom; ++y) {
    const auto* row = image.data + static_cast<std::size_t>(y) * image.stride_bytes;
    for (int x = left; x < right; ++x) {
      const auto* pixel = row + static_cast<std::size_t>(x) * 3;
      const int gray = static_cast<int>(std::lround(
          0.114 * pixel[0] + 0.587 * pixel[1] + 0.299 * pixel[2]));
      bright += gray > 150;
    }
  }
  return static_cast<float>(bright) /
      static_cast<float>((right - left) * (bottom - top));
}

float median_brightness(const std::deque<float>& history) {
  std::vector<float> values(history.begin(), history.end());
  std::sort(values.begin(), values.end());
  const std::size_t middle = values.size() / 2;
  return values.size() % 2 ? values[middle] :
      0.5F * (values[middle - 1] + values[middle]);
}

std::optional<DetectorCandidate> select_tracking_size_candidate(
    const DetectorBatch& batch, const BBox& tracker_bbox,
    std::optional<int> target_class_id, const ControllerConfig& config) {
  if (config.detector_target_mode != DetectorTargetMode::kFullObject ||
      !target_class_id || !supports_detector_refresh(config.detector_vocabulary, *target_class_id)) {
    return std::nullopt;
  }
  const float cx = tracker_bbox.x + 0.5F * tracker_bbox.width;
  const float cy = tracker_bbox.y + 0.5F * tracker_bbox.height;
  const float diagonal = std::hypot(tracker_bbox.width, tracker_bbox.height);
  std::optional<DetectorCandidate> unique;
  for (const auto& candidate : batch.candidates) {
    const auto& box = candidate.bbox;
    if (candidate.class_id != *target_class_id ||
        !std::isfinite(candidate.confidence) ||
        candidate.confidence < config.suspected_detector_guard_min_confidence ||
        !std::isfinite(box.x) || !std::isfinite(box.y) ||
        !std::isfinite(box.width) || !std::isfinite(box.height) ||
        box.width <= 0.0F || box.height <= 0.0F) {
      continue;
    }
    const float candidate_cx = box.x + 0.5F * box.width;
    const float candidate_cy = box.y + 0.5F * box.height;
    const float center_distance = std::hypot(candidate_cx - cx,
                                             candidate_cy - cy);
    const float overlap = bbox_iou(box, tracker_bbox);
    // A receding target can occupy only a small central part of an oversized
    // NanoTrack box. Permit that scale evidence only when a stronger detector
    // hit contains the tracker center; the temporal two-hit gate below still
    // has to confirm the same object before published geometry changes.
    const bool centered_smaller =
        box.width < tracker_bbox.width && box.height < tracker_bbox.height &&
        candidate.confidence >=
            std::max(config.suspected_detector_guard_min_confidence, 0.5F) &&
        cx >= box.x && cx <= box.x + box.width &&
        cy >= box.y && cy <= box.y + box.height &&
        center_distance <=
            0.5F * config.detector_confirmation_center_distance * diagonal &&
        // When the tracker envelope is much larger than a centered detector
        // hit, their IoU is mostly the detector-to-tracker area ratio. Keep
        // this size-only path available down to 40% of the normal identity
        // overlap gate; center containment, confidence, uniqueness and two
        // independent detector batches still have to agree.
        overlap >= 0.4F * config.detector_confirmation_iou;
    if (cx < box.x || cx > box.x + box.width ||
        cy < box.y || cy > box.y + box.height ||
        center_distance >
            config.detector_confirmation_center_distance * diagonal ||
        // A detector box 1.5x larger in each dimension has IoU near 0.44
        // with a centered tracker box. Keep that valid scale evidence while
        // the independent center and temporal-confirmation gates protect identity.
        (overlap < 0.8F * config.detector_confirmation_iou &&
         !centered_smaller)) {
      continue;
    }
    if (unique) return std::nullopt;
    unique = candidate;
  }
  return unique;
}

struct VisualCrop {
  int left = 0;
  int top = 0;
  int side = 0;
};

VisualCrop make_visual_crop(const ImageView& image, const BBox& predicted) {
  VisualCrop crop;
  crop.side = std::min({image.width, image.height,
      std::max(120, static_cast<int>(std::lround(
          3.0F * std::max(predicted.width, predicted.height))))});
  crop.left = std::clamp(static_cast<int>(std::lround(
      predicted.x + predicted.width * 0.5F - crop.side * 0.5F)),
      0, image.width - crop.side);
  crop.top = std::clamp(static_cast<int>(std::lround(
      predicted.y + predicted.height * 0.5F - crop.side * 0.5F)),
      0, image.height - crop.side);
  return crop;
}

}  // namespace

const char* to_string(TemplateSlotRevocationReason reason) {
  switch (reason) {
    case TemplateSlotRevocationReason::kFrameAborted: return "FRAME_ABORTED";
    case TemplateSlotRevocationReason::kFrameApplicationFailed: return "FRAME_APPLICATION_FAILED";
    case TemplateSlotRevocationReason::kReinitialized: return "REINITIALIZED";
  }
  return "UNKNOWN";
}

LongTermRuntime::LongTermRuntime(const ControllerConfig& config,
                                 ShortTermTracker& tracker,
                                 DetectorAdapter& detector,
                                 const TargetClassRuntimeConfig& target_class_config)
    : tracker_(tracker),
      detector_(detector),
      controller_(config),
      adaptive_display_(config),
      target_class_config_(target_class_config),
      detector_configured_(detector.available()),
      visual_suspect_bright_ratio_(config.visual_suspect_bright_ratio),
      lower_band_visibility_veto_(config.lower_band_visibility_veto),
      visual_suspect_min_confidence_(config.visual_suspect_min_confidence),
      visual_suspect_max_center_px_(config.visual_suspect_max_center_px),
      visual_suspect_consecutive_frames_(config.visual_suspect_consecutive_frames) {}

std::optional<LongTermRuntime::AppearanceReference> LongTermRuntime::sample_appearance(
    const ImageView& image, const BBox& box) noexcept {
  // A clipped or tiny sample is not evidence of a different identity.
  if (!(box.width >= 16 && box.height >= 16 && box.x > 1 && box.y > 1 &&
        box.x + box.width < image.width - 1 && box.y + box.height < image.height - 1))
    return std::nullopt;
  AppearanceReference ref;
  for (int y = 0; y < 16; ++y) {
    const int iy = static_cast<int>(box.y + (y + 0.5F) * box.height / 16);
    const auto* row = image.data + static_cast<std::size_t>(iy) * image.stride_bytes;
    for (int x = 0; x < 16; ++x) {
      const int ix = static_cast<int>(box.x + (x + 0.5F) * box.width / 16);
      const auto* pixel = row + 3 * ix;
      for (int c = 0; c < 3; ++c) ref.color[c] += pixel[c] / 256.0F;
      ref.luma[4 * (y / 4) + x / 4] += (pixel[0] + pixel[1] + pixel[2]) / 48.0F;
    }
  }
  const float mean = (ref.color[0] + ref.color[1] + ref.color[2]) / 3;
  for (auto& tile : ref.luma) {
    tile -= mean;
    ref.contrast += tile * tile;
  }
  ref.contrast = std::sqrt(ref.contrast / ref.luma.size());
  return ref;
}

bool LongTermRuntime::contradicts_history(
    const AppearanceReference& candidate, bool prolonged) const noexcept {
  if (unknown_history_count_ < 3) return false;
  // A single compatible view is enough to leave recovery to NanoTrack.
  for (std::size_t i = 0; i < unknown_history_count_; ++i) {
    const auto& ref = unknown_history_[i];
    if (ref.contrast < 12.0F) return false;
    if (candidate.contrast <= 3.0F) continue;
    float dot = 0, error = 0, color = 0;
    for (std::size_t j = 0; j < ref.luma.size(); ++j) {
      dot += ref.luma[j] * candidate.luma[j];
      error += std::fabs(ref.luma[j] - candidate.luma[j]);
    }
    for (int c = 0; c < 3; ++c)
      color += std::fabs(ref.color[c] - candidate.color[c]);
    // Ignore brightness changes that preserve the spatial pattern.
    const bool color_change = color >= 3 * 64.0F &&
        dot < 0.5F * ref.luma.size() * ref.contrast * candidate.contrast;
    const bool reversed_pattern = prolonged && candidate.contrast >= 12.0F &&
        dot < 0 && error >= 32.0F * ref.luma.size();
    if (!color_change && !reversed_pattern) return false;
  }
  return true;
}

void LongTermRuntime::validate_image(const ImageView& image) {
  if (image.data == nullptr || image.width <= 0 || image.height <= 0 ||
      image.channels != 3 ||
      image.stride_bytes <
          static_cast<std::size_t>(image.width * image.channels)) {
    throw std::invalid_argument("runtime image must be a valid BGR8 view");
  }
}

TargetClassInitializationResult LongTermRuntime::initialize(
    const ImageView& image, const BBox& initial_bbox,
    std::uint64_t frame_id, std::int64_t timestamp_ms,
    InitializationClassSelection selection,
    const std::optional<CameraTranslation>& initial_camera) {
  if (frame_open_) throw std::logic_error("cannot initialize an open runtime frame");
  if (revocation_waiting_for_ack_) throw std::logic_error("template slot revocation has not been logged");
  validate_image(image);
  validate_bbox(initial_bbox, image.width, image.height);

  TargetClassInitializationResult result;
  result.initialization_index = last_initialization_.initialization_index + 1;
  result.frame_id = frame_id;
  result.timestamp_ms = timestamp_ms;
  result.original_roi = initial_bbox;
  result.measured_roi = selection.measured_roi &&
      selection.mode == InitializationClassMode::kConfigured &&
      target_class_config_.requested_class_id < 0;
  result.requested_class_id = target_class_config_.requested_class_id;
  result.target_class = make_unknown_target_class(TargetClassReason::kDetectorUnavailable);
  if (selection.mode != InitializationClassMode::kConfigured) {
    result.requested_class_id = -1;
    result.detector_error = std::move(selection.detector_error);
    if (selection.detection) {
      result.request_id = selection.detection->request_id;
      result.batch = std::move(selection.detection->batch);
      result.detector_timing = result.batch->timing;
    }
    if (selection.mode == InitializationClassMode::kClickedDetector) {
      if (!result.batch ||
          selection.selected_candidate_index >= result.batch->candidates.size()) {
        throw std::invalid_argument("clicked detector candidate is missing");
      }
      const DetectorCandidate& candidate =
          result.batch->candidates[selection.selected_candidate_index];
      result.target_class = establish_target_class(
          initial_bbox, FrameSize{image.width, image.height}, {candidate},
          target_class_config_.class_count, target_class_config_.match_config);
      if (!result.target_class.selected_candidate &&
          result.target_class.candidates.front().rejection !=
              TargetClassCandidateRejection::kLowConfidence) {
        throw std::invalid_argument("clicked detector candidate is invalid");
      }
      if (result.target_class.selected_candidate) {
        result.target_class.selected_candidate->original_index =
            selection.selected_candidate_index;
      }
      result.target_class.candidates.front().original_index =
          selection.selected_candidate_index;
    } else {
      result.target_class = make_unknown_target_class(
          result.detector_error.empty() ? TargetClassReason::kNoMatch
                                        : TargetClassReason::kDetectorError);
    }
  } else if (target_class_config_.requested_class_id >= 0) {
    result.target_class = make_fixed_target_class(
        target_class_config_.requested_class_id, detector_.available());
  } else if (target_class_config_.class_count > 0) {
    // The adapter owns request IDs. Initialization waits for its own worker
    // result and never borrows a recovery request or eligibility generation.
    const auto& cfg = controller_.config();
    const bool use_extent = result.measured_roi && cfg.detector_aligned_initialization_enabled &&
        cfg.road3_vehicle_long_body && cfg.passage_profile_enabled();
    const int side = use_extent ? vehicle_detector_side(initial_bbox) : kDetectorCropSide;
    const DetectorRequest request{frame_id, timestamp_ms,
        detector_crop_roi(initial_bbox, image.width, image.height, side),
        std::numeric_limits<std::size_t>::max(), 0,
        DetectorRequestPurpose::kInitialization};
    std::optional<DetectorBlockingResult> detected;
    const auto detector_start = std::chrono::steady_clock::now();
    try {
      detected = await_initialization_detection(detector_, image, request);
    } catch (const std::exception& error) {
      result.detector_error = error.what();
      result.target_class = make_unknown_target_class(TargetClassReason::kDetectorError);
    } catch (...) {
      result.detector_error = "unknown detector initialization error";
      result.target_class = make_unknown_target_class(TargetClassReason::kDetectorError);
    }
    result.detector_ms = std::chrono::duration<float, std::milli>(
        std::chrono::steady_clock::now() - detector_start).count();
    if (detected) {
      result.request_id = detected->request_id;
      result.batch = std::move(detected->batch);
      result.detector_timing = result.batch->timing;
      result.target_class = establish_target_class(
          initial_bbox, FrameSize{image.width, image.height},
          result.batch->candidates, target_class_config_.class_count,
          target_class_config_.match_config);
    }
  }

  select_initial_tracker_seed(result, image, target_class_config_, controller_.config());
  const BBox seed = result.tracker_seed_bbox;
  initialized_ = false;
  abandon_staged_recent(TemplateSlotRevocationReason::kReinitialized);
  controller_.initialize(seed, frame_id, timestamp_ms,
                         FrameSize{image.width, image.height}, result.target_class);
  adaptive_display_.initialize(seed, result.target_class,
                               FrameSize{image.width, image.height}, &image);
  result.display_bbox = adaptive_display_.current();
  tracker_.configure_visual_tracking(controller_.config());
  vehicle_end_ = {};
  recovery_end_rollback_.reset();
  const auto& config = controller_.config();
  if (config.road3_distinct_end_tracking && config.passage_profile_enabled() &&
      config.road3_vehicle_long_body && config.guarded_visual_tracking_enabled &&
      config.detector_aligned_initialization_enabled && !initial_camera &&
      result.measured_roi && result.batch && !result.detector_aligned_seed) {
    if (result.target_class.status == TargetClassStatus::kUnknown &&
        result.target_class.reason == TargetClassReason::kNoMatch) {
      vehicle_end_.initialize(image, seed, timestamp_ms, config.road3_vehicle_end_calibration
          ? VehicleEnd::Mode::kCalibrated : VehicleEnd::Mode::kOriginal);
    } else if (config.road3_vehicle_end_calibration &&
               result.target_class.status == TargetClassStatus::kEstablished &&
               config.vehicle_passage_enabled(result.target_class.target_class_id)) {
      vehicle_end_.initialize(image, seed, timestamp_ms, VehicleEnd::Mode::kClassified);
    }
  }
  painted_extent_ = {};
  if (config.road3_vehicle_body_seed && config.passage_profile_enabled() &&
      config.guarded_visual_tracking_enabled && config.road3_vehicle_occlusion_trend &&
      result.measured_roi && result.batch && !result.detector_aligned_seed &&
      result.target_class.reason == TargetClassReason::kNoMatch && !initial_camera &&
      !vehicle_end_.enabled())
    painted_extent_.initialize(image, seed);
  if (vehicle_end_.enabled()) result.local_template_bbox = vehicle_end_.local_box(seed);
  tracker_.initialize(image, result.local_template_bbox.value_or(seed));
  detector_identity_.reset(FrameSize{image.width, image.height},
      controller_.config().detector_identity_enabled
          ? result.target_class.target_class_id.value_or(-1) : -1);
  detector_identity_.observe_accepted(frame_id, timestamp_ms, initial_bbox);
  instance_guide_.clear();
  instance_guide_seed_pending_ = false;
  if (controller_.config().tracking_instance_guide_enabled) {
    auto identity_seed = result;
    auto identity_config = controller_.config();
    identity_config.detector_aligned_initialization_enabled = true;
    select_initial_tracker_seed(identity_seed, image, target_class_config_, identity_config);
    if (identity_seed.detector_aligned_seed)
      instance_guide_.initialize({image.width,image.height},
          result.target_class.target_class_id.value_or(-1), identity_seed.tracker_seed_bbox,
          frame_id,timestamp_ms,initial_camera);
    // A caller-supplied initial box can be trusted as the selected target,
    // but the first camera translation is normally available only on frame 1.
    instance_guide_seed_pending_ = !instance_guide_.active() &&
        result.target_class.target_class_id.has_value();
  }
  trusted_brightness_.clear();
  if (visual_suspect_bright_ratio_ > 0.0F || lower_band_visibility_veto_)
    trusted_brightness_.push_back(bright_fraction(image, seed));
  last_visual_hit_frame_.reset();
  visual_hit_streak_ = 0;
  visual_streak_ambiguous_ = false;
  pending_visual_hint_.reset();
  visual_request_pending_ = false;
  guard_observations_.clear();
  last_guard_request_ms_.reset();
  last_guard_batch_frame_id_.reset();
  last_guard_source_ms_.reset();
  pending_guard_confirmation_.reset();
  last_guard_candidate_bbox_.reset();
  published_tracking_bbox_.reset();
  last_published_output_bbox_.reset();
  search_output_smoothing_active_ = false;
  published_center_offset_x_ = 0.0F;
  published_center_offset_y_ = 0.0F;
  last_supported_published_bbox_.reset();
  last_published_support_ms_.reset();
  pending_tracking_size_candidate_.reset();
  tracking_size_candidate_hits_ = 0;
  confirmed_tracking_size_candidate_.reset();
  confirmed_tracking_size_source_ms_.reset();
  last_detector_scale_source_ms_.reset();
  last_detector_scale_applied_ms_.reset();
  last_tracking_size_batch_frame_id_.reset();
  pending_full_object_crop_.reset();
  pending_full_object_crop_ms_.reset();
  full_object_crop_hits_ = 0;
  confirmed_full_object_crop_.reset();
  last_full_object_crop_batch_frame_id_.reset();
  pending_suspected_detector_crop_.reset();
  pending_suspected_detector_source_.reset();
  pending_suspected_detector_ms_.reset();
  confirmed_suspected_detector_crop_.reset();
  confirmed_suspected_detector_ms_.reset();
  last_guard_confidence_.reset();
  last_display_motion_support_.reset();
  corroborated_motion_history_.clear();
  camera_search_motion_.clear();
  recovery_camera_rollback_.reset();
  guard_hits_ = 0;
  guard_stream_active_ = false;
  appearance_hold_ms_.reset();
  guard_protection_active_ = false;
  guarded_visual_misses_ = 0;
  previous_output_phase_ = TrackingPhase::kTracking;
  last_initialization_ = result;
  unknown_history_count_ = unknown_history_next_ = 0;
  vehicle_colors_ = {};
  vehicle_contrast_ = {};
  vehicle_patch_ = {};
  vehicle_entry_ = {};
  neutral_guide_.reset();
  if (config.road3_vehicle_neutral_guide && config.road3_vehicle_occlusion_trend &&
      config.passage_profile_enabled() && config.guarded_visual_tracking_enabled &&
      result.measured_roi && result.batch && !initial_camera && !vehicle_end_.enabled() &&
      ((!result.detector_aligned_seed && result.target_class.reason == TargetClassReason::kNoMatch) ||
       (result.detector_aligned_seed && config.vehicle_passage_enabled(result.target_class.target_class_id)))) {
    neutral_guide_.emplace().initialize(image, seed, timestamp_ms, config.road3_vehicle_neutral_filter);
    if (!neutral_guide_->active()) neutral_guide_.reset();
  }
  vehicle_entry_blend_ = {};
  if (config.road3_vehicle_entry_guard && config.road3_vehicle_occlusion_trend &&
      !initial_camera && !vehicle_end_.enabled() &&
      config.vehicle_passage_enabled(result.target_class.target_class_id))
    vehicle_entry_.initialize(image, seed, timestamp_ms);
  vehicle_width_ = {};
  if (controller_.config().vehicle_passage_enabled(result.target_class.target_class_id))
    vehicle_patch_.initialize(image, seed, timestamp_ms, config.road3_vehicle_stationary_guard,
                              config.road3_vehicle_overlap_guard, config.road3_vehicle_patch_guard);
  initialization_seed_pending_ = result.detector_aligned_seed;
  vehicle_motion_verified_ = false;
  vehicle_previous_frame_.reset();
  vehicle_coast_blend_ = {};
  vehicle_shrink_blend_ = {};
  vehicle_transition_ = {};
  vehicle_resume_fit_ = {};
  vehicle_waiting_for_observation_ = false;
  initialized_ = true;
  return result;
}

// Filter only the offset from this frame's motion path. Never feed it back
// into motion, search crops, controller history or template verification.
bool LongTermRuntime::blend_vehicle_coast(RuntimeFrameResult& result, std::optional<BBox> candidate,
                                         FrameSize size, VehicleCoastBlend& s) {
  const auto& cfg = controller_.config();
  const auto& plan = result.plan;
  auto& out = result.output;
  const auto& box = out.tracking_bbox;
  if (!s.frame || plan.frame_id != *s.frame + 1 || plan.timestamp_ms <= s.ms ||
      plan.timestamp_ms - s.ms > cfg.motion_max_dt_ms || result.recovery_state_restored)
    s = {};
  float dx = 0, dy = 0;
  const bool consistent = candidate && s.candidate &&
      bbox_iou(*candidate, *s.candidate) >= cfg.occlusion_confirmation_iou;
  bool opposing = false;
  if (consistent) {
    dx = candidate->x - box.x + .5F * (candidate->width - box.width);
    dy = candidate->y - box.y + .5F * (candidate->height - box.height);
    opposing = dx * s.dx + dy * s.dy < 0.F;
    if (opposing) dx = dy = 0.F;
  }
  s.frame = plan.frame_id;
  s.ms = plan.timestamp_ms;
  s.candidate = candidate;
  const float distance = std::hypot(dx - s.dx, dy - s.dy);
  const float step = .35F * std::min(box.width, box.height);
  const float gain = distance < .5F ? 1.F : std::min(.55F, step / distance);
  s.dx += gain * (dx - s.dx);
  s.dy += gain * (dy - s.dy);
  const bool shifted_center = s.dx != 0.F || s.dy != 0.F;
  const bool resizing = cfg.road3_vehicle_tight_output && cfg.road3_vehicle_scale_transition &&
      std::string_view(out.state_change_reason) == "VEHICLE_PREDICTION_TAKEOVER" &&
      !cfg.detector_full_object_crop_enabled;
  const bool fit = resizing && consistent && !opposing &&
                   result.suspected_detector_crop_applied && plan.vehicle_shrink_supported;
  // Decay a previous size correction even if the center never moved.
  // Otherwise a later pair can inherit stale dimensions across a gap.
  if (!shifted_center && !fit && !(resizing && s.width > 0.F && s.height > 0.F))
    return false;
  const auto shifted = [&](BBox b) {
    b.x += s.dx;
    b.y += s.dy;
    return clip_bbox(b, size.width, size.height);
  };
  out.tracking_bbox = shifted(box);
  out.bbox = out.display_bbox = shifted(out.display_bbox);
  // During a confirmed shrink the tracker and detector already agree on
  // the outline. Follow it before the first accepted frame. Never replace
  // the motion control box with a provisional observation.
  if (resizing) {
    const auto dim = [](float old, float value, float target) {
      const float last = old > 0.F ? old : value;
      return std::clamp(target, .90F*last, 1.10F*last);
    };
    s.width = dim(s.width, box.width, fit ? candidate->width : box.width);
    s.height = dim(s.height, box.height, fit ? candidate->height : box.height);
    if (s.width != box.width || s.height != box.height) {
      const auto& b = out.tracking_bbox;
      const BBox fitted{b.x + .5F*(b.width - s.width), b.y + .5F*(b.height - s.height),
                        s.width, s.height};
      out.tracking_bbox = out.display_bbox = out.bbox = clip_bbox(fitted, size.width, size.height);
      result.vehicle_shrink_fit = true;
    } else if (!fit) {
      s.width = s.height = 0.F;
    }
  }
  return shifted_center || result.vehicle_shrink_fit;
}

// Only supply a search region. The normal guard must still consume this
// response exactly once and verify the new NanoTrack observations.
std::optional<BBox> LongTermRuntime::fresh_shrink_crop(
    const DetectorBatch& batch, const BBox& predicted, std::uint64_t frame,
    std::int64_t now, FrameSize size) const {
  const auto& cfg = controller_.config();
  if (batch.purpose != DetectorRequestPurpose::kSuspectedValidation ||
      !pending_suspected_detector_source_ || !confirmed_suspected_detector_ms_ ||
      !confirmed_suspected_detector_crop_ ||
      pending_suspected_detector_ms_ != confirmed_suspected_detector_ms_ ||
      last_guard_batch_frame_id_ != pending_suspected_detector_source_ ||
      guard_hits_ < std::max(2, cfg.suspected_detector_guard_required_hits) ||
      batch.source_frame_id <= *pending_suspected_detector_source_ ||
      batch.source_frame_id >= frame || frame - batch.source_frame_id > 2 ||
      batch.source_timestamp_ms <= *confirmed_suspected_detector_ms_ ||
      batch.source_timestamp_ms - *confirmed_suspected_detector_ms_ > cfg.detector_stale_ms ||
      batch.source_timestamp_ms > now || now - batch.source_timestamp_ms > cfg.detector_stale_ms)
    return std::nullopt;
  auto source = std::find_if(guard_observations_.begin(), guard_observations_.end(),
      [&](const auto& s) { return s.frame_id == batch.source_frame_id; });
  if (source == guard_observations_.end() || source->timestamp_ms != batch.source_timestamp_ms ||
      guard_observations_.back().frame_id + 1 != frame) return std::nullopt;
  const auto& prior = *confirmed_suspected_detector_crop_;
  const auto& last = guard_observations_.back().recent_bbox;
  std::optional<BBox> unique;
  for (const auto& candidate : batch.candidates) {
    const auto& b = candidate.bbox;
    if (candidate.class_id != 2 || !std::isfinite(candidate.confidence) ||
        candidate.confidence < cfg.suspected_detector_guard_min_confidence ||
        !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.width) ||
        !std::isfinite(b.height) || b.width <= 0 || b.height <= 0 ||
        bbox_iou(b, source->recent_bbox) < .15F) continue;
    if (unique || candidate.confidence < .75F || b.x <= 0 || b.y <= 0 ||
        b.x + b.width >= size.width || b.y + b.height >= size.height ||
        b.width < .50F * predicted.width || b.height < .65F * predicted.height ||
        b.width >= .90F * predicted.width || b.height >= predicted.height ||
        bbox_iou(b, prior) < .55F || bbox_iou(b, last) < .55F ||
        bbox_iou(b, source->recent_bbox) < .55F) return std::nullopt;
    unique = b;
  }
  return unique;
}

// A car entering cover can lose its leading edge while the decoder grows
// sideways. Only correct a short, frozen response with a recent direction.
// The corrected public extent never trains the model or updates motion.
static int restore_vehicle_extent(RuntimeFrameResult& result, FrameSize size,
                                 int previous_direction, const BBox& previous_box) {
  auto& out = result.output;
  const auto& plan = result.plan;
  const std::string_view reason(out.motion_gate_reason);
  if (!out.motion_input_frozen || out.motion_freeze_age_ms < 0 || out.motion_freeze_age_ms > 100 ||
      (reason != "FREEZE_PERSISTENT_RESPONSE_AND_INNOVATION" &&
       reason != "FROZEN_RESPONSE_DEGRADED") ||
      out.selected_template != TemplateKind::kRecent || plan.camera_motion_applied ||
      plan.motion_velocity_age_ms < 0 || plan.motion_velocity_age_ms > 300 ||
      plan.detector_same_class_ambiguous || result.full_object_crop_applied ||
      result.suspected_detector_crop_applied || result.adaptive_display.correction_applied)
    return 0;
  const auto it = std::find_if(result.observations.begin(), result.observations.end(),
      [](const auto& v) { return v.template_kind == TemplateKind::kRecent; });
  if (it == result.observations.end() || !it->decoded_bbox || it->edge_clip) return 0;
  const BBox& measurement = *it->decoded_bbox;
  const BBox& prior = plan.motion_predicted_bbox;
  const auto inside = [&](const BBox& b) {
    return b.x > 0 && b.y > 0 && b.width >= 12 && b.height >= 12 &&
        b.x + b.width < size.width && b.y + b.height < size.height;
  };
  if (!inside(measurement) || !inside(prior) || !inside(out.tracking_bbox)) return 0;
  const bool vertical = std::abs(plan.motion_velocity_y) > std::abs(plan.motion_velocity_x);
  const float speed = vertical ? plan.motion_velocity_y : plan.motion_velocity_x;
  const int direction = (vertical ? 2 : 1) * (speed > 0 ? 1 : -1);
  // The freeze can restore an older clean velocity. Never start a correction
  // from it. Only continue a live fit on the same track and direction.
  if (plan.motion_velocity_age_ms > 150 &&
      (previous_direction != direction || out.motion_freeze_age_ms <= 0 ||
       bbox_iou(prior, previous_box) < .65F)) return 0;
  const auto axes = [vertical](BBox b) {
    if (vertical) {
      std::swap(b.x, b.y);
      std::swap(b.width, b.height);
    }
    return b;
  };
  const auto m = axes(measurement), p = axes(prior);
  if (!std::isfinite(speed) || std::abs(speed) < .25F * p.width ||
      m.width > .85F * p.width || m.width < .60F * p.width ||
      m.height < 1.04F * p.height || m.height > 1.30F * p.height ||
      std::abs(m.x - p.x + .5F*(m.width-p.width)) > .25F * p.width ||
      std::abs(m.y - p.y + .5F*(m.height-p.height)) > .25F * p.height)
    return 0;
  // Recover length from the unoccluded motion estimate. Preserve the
  // trailing edge and bound the transverse correction to ten percent.
  BBox fit = p;
  fit.x += speed > 0 ? std::clamp(m.x - p.x, 0.F, .20F * p.width) :
                        std::clamp(m.x + m.width - p.x - p.width, -.20F * p.width, 0.F);
  fit.height = p.height * std::max(.90F, p.height / m.height);
  fit.y += .5F*(p.height-fit.height);
  fit = axes(fit);
  if (!inside(fit)) return 0;
  out.tracking_bbox = out.display_bbox = out.bbox = fit;
  return direction;
}

void VehicleScaleTransition::apply(RuntimeFrameResult& result, FrameSize size,
                                   std::int64_t max_dt_ms, bool tight_output) {
  auto& out = result.output;
  const auto& plan = result.plan;
  const bool takeover = !out.accepted && out.control_source == ControlSource::kMotionSearch &&
      out.motion_control_authorized && out.motion_prediction_confident &&
      std::string_view(out.state_change_reason) == "VEHICLE_PREDICTION_TAKEOVER";
  const bool observed = out.accepted && out.observation_present && out.observation_valid &&
      out.control_source == ControlSource::kObservation && out.tracking_phase == TrackingPhase::kTracking;
  const auto interior = [&](const BBox& b) {
    return b.x > 0 && b.y > 0 && b.width > 0 && b.height > 0 &&
           b.x + b.width < size.width && b.y + b.height < size.height;
  };
  if (!out.control_valid || !(takeover || observed) || out.reacquired ||
      out.template_transition || result.recovery_state_restored ||
      result.camera_prediction_outside_view || result.camera_visible_extent_applied ||
      !interior(out.tracking_bbox) || !interior(out.control_bbox)) {
    *this = {};
    return;
  }
  const bool growth = result.full_object_crop_applied;
  const bool shrink = takeover && (result.vehicle_shrink_blended ||
                                  result.suspected_detector_crop_applied);
  const auto now = plan.timestamp_ms;
  int fit_direction = 0;
  if (!previous_ || plan.frame_id != previous_->frame + 1 ||
      now <= previous_->ms || now - previous_->ms > max_dt_ms) {
    *this = {};
  } else if (observed) {
    // Bound only the short transition after a crop change or a return from
    // an independently predicted coast. Discard residual lag at the deadline.
    const auto& prev = *previous_;
    if (tight_output && !growth && !prev.shrink && !prev.growth) {
      fit_direction = restore_vehicle_extent(result, size, prev.fit_direction, prev.tracking);
      result.vehicle_tight_output = fit_direction != 0;
    }
    if (growth != prev.growth) growth_until_ = now + 133;
    if (prev.shrink) return_until_ = now + 166;
    const bool resizing = now < growth_until_;
    const bool returning = now < return_until_;
    const bool release_display = tight_output && !resizing && growth_until_ > 0 &&
                                 now - growth_until_ < 100;
    if (resizing || returning || release_display) {
      const float dt = std::clamp((now - prev.ms) * .03F, .5F, 2.F);
      auto ease = [&](BBox& box, const BBox& last, bool center) {
        const float dx = box.x - last.x + .5F * (box.width - last.width);
        const float dy = box.y - last.y + .5F * (box.height - last.height);
        const float distance = std::hypot(dx, dy);
        const float short_axis = std::min(box.width, box.height);
        // Repeated crop changes can renew the time window faster than a
        // moving vehicle settles. Never accumulate an unbounded offset.
        const float max_lag = tight_output ? (returning ? .20F : .30F) : .40F;
        const float step = std::max(.11F * short_axis * dt, distance - max_lag * short_axis);
        const float gain = center && distance > step ? step / distance : 1.F;
        const auto extent = [&](float x, float prior) {
          return std::clamp(x, prior * (1.F - .14F * dt), prior * (1.F + .14F * dt));
        };
        const float w = extent(box.width, last.width), h = extent(box.height, last.height);
        if (gain == 1.F && w == box.width && h == box.height) return false;
        const BBox next{box.x + (gain - 1.F) * dx + .5F * (box.width - w),
                        box.y + (gain - 1.F) * dy + .5F * (box.height - h), w, h};
        if (!interior(next)) return false;
        box = next;
        return true;
      };
      // During a takeover A8 writes the published tracking rect, not the
      // internal motion estimate. Resume from the same output coordinate.
      if (resizing || returning) {
        result.vehicle_control_eased = ease(out.control_bbox,
            tight_output && prev.shrink ? prev.tracking : prev.control, true);
        result.vehicle_tracking_eased = ease(out.tracking_bbox, prev.tracking, resizing);
        // A8 uses this center only on verified, eased observations. Keep
        // the same calibrated extent on entry and exit from smoothing.
        if (tight_output && result.vehicle_control_eased) {
          auto& c = out.control_bbox;
          const auto& t = out.tracking_bbox;
          const BBox aligned{c.x + .5F*(c.width - t.width), c.y + .5F*(c.height - t.height),
                             t.width, t.height};
          if (interior(aligned)) c = aligned;
        }
      }
      if (tight_output && returning && !result.adaptive_display.correction_applied &&
          !result.full_object_crop_applied && !result.camera_history_clipped) {
        out.bbox = out.display_bbox = out.tracking_bbox;
      }
      // A switch of inference crop can displace the display transform
      // independently of both control and tracking. Limit that transient,
      // while retaining a detector-sized outline for a turning vehicle.
      if (tight_output && resizing && interior(prev.display) && interior(out.display_bbox)) {
        const auto& track = out.tracking_bbox;
        const auto& display = out.display_bbox;
        const float cx = track.x + .5F*track.width;
        const float cy = track.y + .5F*track.height;
        // Follow a stable detector outline even if the local tracker slips
        // within the object. Constrain large changes of the display itself.
        const float offset = std::hypot(display.x - prev.display.x +
                                           .5F*(display.width - prev.display.width),
                                       display.y - prev.display.y +
                                           .5F*(display.height - prev.display.height));
        const float axis = std::min(track.width, track.height);
        const float radius = offset < .14F*axis ? .35F*axis : .12F*axis;
        const float dx = display.x + .5F*display.width - cx;
        const float dy = display.y + .5F*display.height - cy;
        const float gain = radius / std::max(radius, std::hypot(dx, dy));
        const float w = std::clamp(display.width, track.width, 1.25F*track.width);
        const float h = std::clamp(display.height, track.height, 1.25F*track.height);
        BBox fit{cx + gain*dx - .5F*w, cy + gain*dy - .5F*h, w, h};
        ease(fit, prev.display, true);
        if (interior(fit)) out.bbox = out.display_bbox = fit;
      } else if (release_display && interior(prev.display) && interior(out.display_bbox)) {
        ease(out.display_bbox, prev.display, true);
        out.bbox = out.display_bbox;
      }
    }
  } else {
    // Never shift, resize or extend an unaccepted prediction.
    growth_until_ = return_until_ = 0;
  }
  previous_ = Sample{plan.frame_id, now, out.control_bbox, out.tracking_bbox, growth, shrink,
                     fit_direction, out.display_bbox};
}

// Track the outline in source time. A local head can switch between the
// whole car and its rear on consecutive frames, so do not use that jump to
// project a delayed full-object detection. This never authorizes control.
std::optional<BBox> VehicleResumeFit::turn_outline(const RuntimeFrameResult& r,
                                                 FrameSize size,
                                                 const ControllerConfig& cfg) {
  const auto now = r.plan.timestamp_ms;
  const auto inside = [&](const BBox& b) {
    return b.x > 0 && b.y > 0 && b.width >= 12 && b.height >= 12 &&
           b.x + b.width < size.width && b.y + b.height < size.height;
  };
  if (r.guard_batch_received) {
    const auto& sample = r.vehicle_refresh;
    paired_ = false;
    if (!sample || !inside(sample->box) || sample->source_ms > now ||
        now - sample->source_ms > cfg.detector_stale_ms ||
        (refresh_ && sample->source_ms <= refresh_->source_ms)) {
      refresh_.reset();
      return {};
    }
    if (refresh_) {
      const auto elapsed = sample->source_ms - refresh_->source_ms;
      const auto& a = refresh_->box;
      const auto& b = sample->box;
      if (elapsed <= cfg.motion_max_dt_ms && bbox_iou(a,b) >= .50F) {
        turn_vx_ = (b.x-a.x + .5F*(b.width-a.width)) / elapsed;
        turn_vy_ = (b.y-a.y + .5F*(b.height-a.height)) / elapsed;
        contracting_ = b.width < .96F*a.width || b.height < .96F*a.height;
        paired_ = true;
      }
    }
    refresh_ = sample;
  }
  if (!paired_ || !refresh_ || now >= growth_until_ || !display_ ||
      r.output.quality != QualityLevel::kReliable) return {};
  const auto age = now - refresh_->source_ms;
  if (age > cfg.detector_stale_ms) return {};
  auto b = refresh_->box;
  const float axis = std::min(b.width,b.height);
  const float speed = std::hypot(turn_vx_,turn_vy_);
  // When one side contracts, the apparent center can move just because
  // the outline changed. Avoid extrapolating that shift at full speed.
  const float horizon = std::min<float>(age, (contracting_ ? .035F : .14F)*axis /
                                             std::max(.001F,speed));
  b.x += horizon * turn_vx_;
  b.y += horizon * turn_vy_;
  if (!inside(b) || bbox_iou(b,*display_) < .50F ||
      bbox_iou(b,r.output.tracking_bbox) < .24F) return {};
  return b;
}

void VehicleResumeFit::apply(RuntimeFrameResult& result, FrameSize size,
                             const ControllerConfig& config) {
  auto& out = result.output;
  const auto& plan = result.plan;
  const auto now = plan.timestamp_ms;
  const bool coast = !out.accepted && out.tracking_phase == TrackingPhase::kSearching &&
      out.control_source == ControlSource::kMotionSearch && out.motion_control_authorized &&
      out.motion_prediction_confident &&
      std::string_view(out.state_change_reason) == "VEHICLE_PREDICTION_TAKEOVER";
  const bool observed = out.accepted && out.observation_valid && out.observation_present &&
      out.control_source == ControlSource::kObservation && out.tracking_phase == TrackingPhase::kTracking;
  const auto inside = [&](const BBox& b) {
    return b.width >= 12 && b.height >= 12 && b.x > 0 && b.y > 0 &&
           b.x + b.width < size.width && b.y + b.height < size.height;
  };
  // A short, contiguous wait can preserve the last command, never a
  // provisional position. The prediction itself remains unauthorized.
  const bool waiting = config.road3_vehicle_follow && takeover_ && !out.control_valid &&
      !out.accepted && out.tracking_phase == TrackingPhase::kSearching &&
      out.control_source == ControlSource::kNone && now - last_coast_ms_ <= 333 &&
      std::string_view(out.state_change_reason) == "VEHICLE_AWAITING_OBSERVATION";
  if ((!waiting && (!out.control_valid || !(coast || observed))) ||
      out.reacquired || out.template_transition ||
      result.recovery_state_restored || result.camera_prediction_outside_view ||
      result.camera_visible_extent_applied || result.camera_history_clipped ||
      plan.detector_same_class_ambiguous || result.guard_matching_candidates > 1 ||
      !result.detector.error.empty() ||
      !inside(out.tracking_bbox) || !inside(out.control_bbox)) {
    *this = {};
    return;
  }
  if (!frame_ || plan.frame_id != *frame_ + 1 || now <= ms_ || now - ms_ > config.motion_max_dt_ms)
    *this = {};
  const float dt = frame_ ? std::clamp((now - ms_) * .03F, .5F, 2.F) : 1.F;
  frame_ = plan.frame_id;
  ms_ = now;
  if (waiting) return;
  if (coast) {
    last_coast_ms_ = now;
    previous_turn_ = false;
    center_until_ = 0;
    paired_ = false;
    refresh_.reset();
    takeover_ = true;
    growth_until_ = resume_until_ = 0;
    display_ = out.display_bbox;
    tracking_ = out.tracking_bbox;
    published_ = out.tracking_bbox;
    return;
  }
  const auto tracker = out.tracking_bbox;
  auto control = result.vehicle_control_eased ? out.control_bbox : tracker;
  const auto cx = [](const BBox& b) { return b.x + .5F*b.width; };
  const auto cy = [](const BBox& b) { return b.y + .5F*b.height; };
  const auto centered = [](float x, float y, float w, float h) {
    return BBox{x - .5F*w, y - .5F*h, w, h};
  };
  const auto mix = [](BBox a, BBox b, float weight) {
    return BBox{a.x + weight*(b.x-a.x), a.y + weight*(b.y-a.y),
                a.width + weight*(b.width-a.width), a.height + weight*(b.height-a.height)};
  };
  // Only a contiguous, authorized prediction interval has an eligible
  // starting point. A true search or a large displacement invalidates it.
  if (takeover_ && command_ && now - command_ms_ <= config.motion_search_confidence_ms &&
      bbox_iou(*command_, tracker) >= .20F) {
    resume_until_ = now + 200;
    if (now < shrink_until_ || result.suspected_detector_crop_applied ||
        (out.quality == QualityLevel::kReliable &&
         std::string_view(out.motion_gate_reason) == "DETECTOR_SUPPORTED_RECENT" &&
         tracker.width < .94F * command_->width))
      shrink_until_ = now + 267;
  }
  const bool returning = takeover_;
  takeover_ = false;
  if (command_ && now < resume_until_) {
    const float dx = cx(control) - cx(*command_), dy = cy(control) - cy(*command_);
    const float distance = std::hypot(dx, dy);
    const float axis = std::min(tracker.width, tracker.height);
    float rate = .085F;
    float residual = .32F;
    if (config.road3_vehicle_follow && out.quality == QualityLevel::kReliable) {
      // Let small corrections settle gently. Recover a large remaining
      // offset faster, without spending the entire correction on step one.
      const float urgency = std::clamp((distance/axis - .11F) / .13F, 0.F, 1.F);
      const float cap = (returning ? .017F : .020F) * size.height;
      rate += urgency * std::clamp(cap/axis - rate, 0.F, .06F);
      if (returning) residual = .38F;
    }
    const float lag = std::min(residual, (resume_until_ - now) * .002F) * axis;
    const float step = std::max(rate * dt * axis, distance - lag);
    if (distance > step) {
      const auto candidate = centered(cx(*command_) + dx * step/distance,
                                      cy(*command_) + dy * step/distance,
                                      tracker.width, tracker.height);
      if (inside(candidate)) {
        control = candidate;
        result.vehicle_resume_eased = true;
      }
    }
  }
  // A fresh pair supplies an unpadded envelope. A locally tracked patch
  // after a crop switch may be much smaller than the car turning around it.
  const auto recent = std::find_if(result.observations.begin(), result.observations.end(),
      [](const auto& o) { return o.template_kind == TemplateKind::kRecent; });
  const bool valid = recent != result.observations.end() && recent->decoded_bbox &&
      !recent->edge_clip && !recent->appearance_unconfirmed && inside(*recent->decoded_bbox) &&
      out.selected_template == TemplateKind::kRecent && !result.vehicle_tight_output;
  std::optional<BBox> fit;
  if (valid && display_ && tracking_ && inside(*display_)) {
    const auto& raw = *recent->decoded_bbox;
    if (result.vehicle_shrink_outline && inside(*result.vehicle_shrink_outline) &&
        bbox_iou(raw, *result.vehicle_shrink_outline) >= .60F &&
        bbox_iou(raw, tracker) >= .60F && (result.suspected_detector_crop_applied ||
        plan.detector_pair_display_bbox || now < shrink_until_)) {
      shrink_until_ = std::max(shrink_until_, now + 200);
      fit = *result.vehicle_shrink_outline;
    } else if (now < shrink_until_ && !result.full_object_crop_applied &&
               inside(out.display_bbox) && bbox_iou(out.display_bbox, raw) >= .60F) {
      fit = out.display_bbox;
    }
    if (fit) {
      // Keep the offset from detector reanchoring without inheriting the
      // size of a stale, pre-shrink transform or applying a second .95.
      const float w = std::clamp(fit->width, .96F*raw.width, 1.06F*raw.width);
      const float h = std::clamp(fit->height, raw.height, 1.12F*raw.height);
      fit = centered(cx(*fit), cy(*fit), w, h);
    }
    if (result.full_object_crop_applied && result.full_object_crop_inference &&
        inside(*result.full_object_crop_inference) && out.quality == QualityLevel::kReliable &&
        bbox_iou(*result.full_object_crop_inference, raw) >= .55F &&
        bbox_iou(tracker, raw) >= .24F &&
        (raw.width > 1.12F*tracker.width || raw.height > 1.12F*tracker.height)) {
      fit = mix(raw, *result.full_object_crop_inference, .40F);
      growth_until_ = now + 333;
      shrink_until_ = 0;
    } else if (result.vehicle_growth_outline && inside(*result.vehicle_growth_outline) &&
               out.quality == QualityLevel::kReliable &&
               bbox_iou(*display_, *result.vehicle_growth_outline) >= .47F &&
               bbox_iou(tracker, *result.vehicle_growth_outline) >= .24F) {
      // Begin the transition at confirmation, without changing the next
      // inference crop. Single detections cannot start a new correction.
      fit = mix(*display_, *result.vehicle_growth_outline, .75F);
    } else if (!fit && now < growth_until_ && inside(out.display_bbox) &&
               bbox_iou(*display_, tracker) >= .22F) {
      // The local head can fall back onto the rear of the car when the
      // wide crop ends. Release the measured outline over a short window.
      auto prior = *display_;
      const float dx = cx(tracker) - cx(*tracking_);
      const float dy = cy(tracker) - cy(*tracking_);
      // Do not undo the wide-crop displacement on the first narrow frame.
      if (growth_until_ - now < 280) {
        prior.x += .65F * dx;
        prior.y += .65F * dy;
      }
      const float weight = std::min(.94F, (growth_until_-now) / 200.F);
      fit = mix(out.display_bbox, prior, weight);
      // A cropped head can still provide displacement but cannot veto
      // a larger extent corroborated by the display tracker.
      if (out.motion_input_frozen && growth_until_ - now > 100) {
        const auto w = std::max(fit->width, std::min(out.display_bbox.width, prior.width*1.05F));
        const auto h = std::max(fit->height, std::min(out.display_bbox.height, prior.height*1.05F));
        fit = centered(cx(*fit), cy(*fit), w, h);
      }
    }
    bool turn = false;
    if (config.road3_vehicle_follow) {
      if (const auto outline = turn_outline(result, size, config)) {
        fit = outline;
        turn = true;
        // On a narrowing silhouette ease back toward a consistent
        // NanoTrack measurement, particularly on a delayed batch.
        if (contracting_ && !result.full_object_crop_applied &&
            raw.width < .92F*fit->width && bbox_iou(*fit,raw) >= .37F)
          fit = mix(*fit, raw, .32F);
      }
    }
    if (fit) {
      const auto& prev = *display_;
      const float dx = cx(*fit)-cx(prev), dy = cy(*fit)-cy(prev);
      const float step = .105F * dt * std::min(fit->width, fit->height);
      const float gain = step / std::max(step, std::hypot(dx,dy));
      const auto extent = [&](float x, float last) {
        return std::clamp(x, last*(1.F-.12F*dt), last*(1.F+.12F*dt));
      };
      const auto next = centered(cx(prev)+gain*dx, cy(prev)+gain*dy,
                                 extent(fit->width,prev.width), extent(fit->height,prev.height));
      if (inside(next) && bbox_iou(next, tracker) >= .22F) {
        out.bbox = out.display_bbox = next;
        result.vehicle_outline_fitted = true;
        result.vehicle_turn_fitted = turn;
      }
    }
  } else {
    paired_ = false;
    refresh_.reset();
  }
  // Bound entry AND release against the previous published tracking box.
  // Its extent can differ substantially from the adaptive display history.
  const bool release = (growth_until_ && now < growth_until_ + 233) ||
                       (shrink_until_ && now < shrink_until_ + 133);
  if (valid && published_ && (result.vehicle_outline_fitted || release)) {
    const auto& last = *published_;
    const auto& target = result.vehicle_outline_fitted ? out.display_bbox : tracker;
    const auto extent = [&](float v, float p) {
      return std::clamp(v, p*(1.F-.12F*dt), p*(1.F+.12F*dt));
    };
    const float dx = cx(target)-cx(last), dy = cy(target)-cy(last);
    const float step = .13F*dt*std::min(target.width, target.height);
    const float gain = step / std::max(step, std::hypot(dx,dy));
    const auto next = centered(cx(last)+dx*gain, cy(last)+dy*gain,
                               extent(target.width,last.width), extent(target.height,last.height));
    if (inside(next) && bbox_iou(next, tracker) >= .20F &&
        (result.vehicle_outline_fitted || gain < 1.F || next.width != tracker.width ||
         next.height != tracker.height)) {
      out.tracking_bbox = next;
      result.vehicle_outline_fitted = true;
    }
  }
  // A confirmed turn can leave the verified local patch behind the body.
  // Require sustained outline support AND a reliable NanoTrack measurement.
  // Limit the offset from the verified center as well as the command step.
  if (config.road3_vehicle_follow && command_ && valid && now >= resume_until_) {
    const auto& body = out.tracking_bbox;
    const float axis = std::min(body.width,body.height);
    const bool supported = result.vehicle_turn_fitted && previous_turn_ &&
        out.quality == QualityLevel::kReliable && bbox_iou(body, *recent->decoded_bbox) >= .28F &&
        published_ && bbox_iou(*published_, body) >= .62F;
    if (supported) center_until_ = now + 133;
    if (now < center_until_) {
      const float dx = cx(body)-cx(control), dy = cy(body)-cy(control);
      const float weight = supported ? std::min(.72F, .17F*axis/std::max(1.F,std::hypot(dx,dy))) : 0.F;
      const float sx = cx(control)+weight*dx-cx(*command_);
      const float sy = cy(control)+weight*dy-cy(*command_);
      const float step = .07F*dt*axis;
      const float gain = std::min(1.F, step/std::max(1.F,std::hypot(sx,sy)));
      const float x = cx(*command_)+gain*sx, y = cy(*command_)+gain*sy;
      const float offset = std::hypot(x-cx(control), y-cy(control));
      const float limit = std::min(.20F, (center_until_-now)*.002F)*axis;
      const float scale = std::min(1.F, limit/std::max(.01F, offset));
      const auto corrected = centered(cx(control)+scale*(x-cx(control)),
                                      cy(control)+scale*(y-cy(control)),body.width,body.height);
      if (offset > .01F && inside(corrected)) {
        control = corrected;
        result.vehicle_center_adjusted = true;
      }
    }
  } else {
    center_until_ = 0;
  }
  previous_turn_ = result.vehicle_turn_fitted;
  if (result.vehicle_resume_eased || result.vehicle_outline_fitted || result.vehicle_center_adjusted) {
    const auto aligned = centered(cx(control), cy(control),
                                   out.tracking_bbox.width, out.tracking_bbox.height);
    out.control_bbox = inside(aligned) ? aligned : control;
    result.vehicle_control_eased = true;
  }
  command_ = result.vehicle_control_eased ? out.control_bbox : out.tracking_bbox;
  command_ms_ = now;
  display_ = out.display_bbox;
  tracking_ = tracker;
  published_ = out.tracking_bbox;
}

// Keep crop verification and output authority separate. A suspect visual
// response may guide the next probe, but must never steer this prediction.
void LongTermRuntime::publish_vehicle_prediction(RuntimeFrameResult& result, FrameSize size) {
  const auto& cfg = controller_.config();
  if (!cfg.road3_vehicle_motion_takeover || !cfg.road3_vehicle_occlusion_guard ||
      !cfg.motion_search_enabled || !cfg.staged_vehicle(result.target_class.target_class_id))
    return;
  const auto& plan = result.plan;
  auto& out = result.output;
  if (!vehicle_previous_frame_ || plan.frame_id != *vehicle_previous_frame_ + 1 ||
      plan.timestamp_ms <= vehicle_previous_ms_ ||
      plan.timestamp_ms - vehicle_previous_ms_ > cfg.motion_max_dt_ms ||
      out.reacquired || result.recovery_state_restored || result.initialization_seed_unverified ||
      plan.vehicle_hidden())
    vehicle_motion_verified_ = false;
  vehicle_previous_frame_ = plan.frame_id;
  vehicle_previous_ms_ = plan.timestamp_ms;
  if (out.accepted) {
    if (!out.reacquired && out.observation_valid && out.motion_update_valid &&
        out.motion_correction_applied && !controller_.recent_probation_)
      vehicle_motion_verified_ = true;
    return;
  }
  // A coast can sit one pixel inside an already clipped image boundary.
  if (controller_.vehicle_exit_.at_edge() || !vehicle_motion_verified_ ||
      !controller_.can_publish_prediction(plan, true) ||
      out.tracking_phase != TrackingPhase::kSuspected ||
      out.control_valid || out.template_transition || out.motion_update_valid ||
      !controller_.shadow_motion_ || out.mode == TrackingMode::kLost ||
      !controller_.trusted_control_live(plan.timestamp_ms) ||
      plan.motion_velocity_age_ms < 0 || plan.motion_velocity_age_ms > cfg.motion_search_confidence_ms ||
      result.camera_prediction_outside_view) return;
  const auto& box = result.camera_unclipped_bbox && plan.camera_motion_applied
      ? *result.camera_unclipped_bbox : plan.motion_predicted_bbox;
  // An edge-clamped crop is not a reliable target center for coasting.
  if (!(box.x > 0 && box.y > 0 && box.width > 0 && box.height > 0 &&
        box.x + box.width < size.width && box.y + box.height < size.height)) return;
  out.tracking_bbox = out.control_bbox = out.display_bbox = out.bbox = box;
  // Keep the public smoothing history on the coast. previous_output_phase_
  // must still record SUSPECTED for the controller and detector arbitration.
  if (cfg.road3_vehicle_coast_continuity) last_published_output_bbox_ = box;
  out.tracking_phase = TrackingPhase::kSearching;
  out.observation_present = false;
  out.selected_observation_bbox.reset();
  out.motion_search_age_ms = plan.timestamp_ms - controller_.last_trusted_timestamp_ms_;
  out.motion_prediction_confident = true;
  out.motion_control_authorized = out.control_valid = true;
  out.control_source = ControlSource::kMotionSearch;
  out.state_change_reason = "VEHICLE_PREDICTION_TAKEOVER";
  // Correct only the public tracking/display center. The control box and
  // motion predictor remain the independent coast, including on weak frames.
  if (cfg.road3_vehicle_shrink_continuity && cfg.road3_vehicle_coast_blend &&
      !plan.visual_occlusion_search && !controller_.recent_probation_ &&
      !controller_.recovery_probation_) {
    std::optional<BBox> candidate;
    const auto recent = std::find_if(result.observations.begin(), result.observations.end(),
        [](const TrackerObservation& o) { return o.template_kind == TemplateKind::kRecent; });
    if (plan.vehicle_shrink_supported && recent != result.observations.end() &&
        !recent->edge_clip && recent->decoded_bbox &&
        recent->decoded_bbox->width < .95F * box.width &&
        recent->decoded_bbox->height >= .65F * box.height &&
        recent->decoded_bbox->height <= 1.05F * box.height &&
        recent->decoded_bbox->width >= .50F * box.width &&
        std::string_view(out.motion_gate_reason) != "VEHICLE_FRAGMENT_HISTORY" &&
        std::string_view(out.motion_gate_reason) != "VEHICLE_EXTENT_RESPONSE_DROP")
      candidate = *recent->decoded_bbox;
    result.vehicle_shrink_blended = blend_vehicle_coast(result, candidate, size, vehicle_shrink_blend_);
  }
  LongTermController::validate_output_semantics(out);
}

RuntimeFrameResult LongTermRuntime::process_frame(const ImageView& image,
                                                  std::uint64_t frame_id,
                                                  std::int64_t timestamp_ms,
                                                  bool lower_band_crossing,
                                                  const std::optional<CameraTranslation>& camera
#ifdef NANOTRACK_HOST_DISPLAY_CADENCE
                                                  , std::optional<float> display_sample_ms
#endif
                                                  ) {
  if (!initialized_) throw std::logic_error("long-term runtime is not initialized");
  if (frame_open_) throw std::logic_error("previous runtime frame is unfinished");
  if (revocation_waiting_for_ack_) throw std::logic_error("template slot revocation has not been logged");
  const auto total_start = std::chrono::steady_clock::now();
  RuntimeFrameResult result;
  auto next_identity = detector_identity_;
  auto next_instance_guide = instance_guide_;
  bool next_instance_guide_seed_pending = instance_guide_seed_pending_;
  auto next_camera_motion = camera_search_motion_;
  auto next_recovery_camera = recovery_camera_rollback_;
  auto next_recovery_end = recovery_end_rollback_;
  auto next_end = vehicle_end_;
  auto next_neutral = neutral_guide_;
  result.target_class = last_initialization_.target_class;
  result.detector.configured = detector_configured_;
  bool completed = false;
  const auto slot_before_frame = staged_template_slot_id_;
  std::optional<LongTermController> application_checkpoint;
  std::optional<BBox> bbox_restore;
  const auto rollback_application = [&](std::optional<TemplateSlotRevocationReason> reason) noexcept {
    // A prepare can fail after allocating a new slot in this frame. Only a
    // slot that predated the failed frame could already be visible in the log.
    abandon_staged_recent(staged_template_slot_id_ == slot_before_frame
                              ? reason : std::nullopt);
    if (bbox_restore) {
      tracker_.restore_bbox(vehicle_end_.local_box(*bbox_restore));
      bbox_restore.reset();
    }
    if (application_checkpoint) {
      controller_.rollback_frame_application(std::move(*application_checkpoint));
      application_checkpoint.reset();
    } else {
      controller_.abort_frame();
      controller_.discard_template_probation();
    }
    if (recovery_camera_rollback_ && controller_.recovery_rollback_.empty()) {
      camera_search_motion_ = std::move(*recovery_camera_rollback_);
      recovery_camera_rollback_.reset();
      if (recovery_end_rollback_) {
        vehicle_end_ = *recovery_end_rollback_;
        recovery_end_rollback_.reset();
      }
      tracker_.restore_bbox(vehicle_end_.local_box(controller_.current_bbox()));
    }
  };
  frame_open_ = true;
  ScopedCleanup frame_cleanup(
      [&]() noexcept {
        if (!completed) {
          rollback_application(application_checkpoint
              ? TemplateSlotRevocationReason::kFrameApplicationFailed
              : TemplateSlotRevocationReason::kFrameAborted);
        }
        frame_open_ = false;
        return 0;
      },
      [](int) noexcept {});
  validate_image(image);
  result.camera_translation = camera;
  next_instance_guide.advance(frame_id,timestamp_ms,camera,controller_.config().motion_max_dt_ms);
  std::optional<DetectorBatch> prefetched_batch;
  if (controller_.config().tracking_instance_guide_enabled &&
      controller_.config().tracking_instance_guide_prefetch_enabled &&
      next_instance_guide.active() && detector_.available()) {
    try {
      prefetched_batch=detector_.poll(); // nonblocking; never wait for a worker
      if(prefetched_batch) {
        result.instance_guide_prefetched=true;
        if(prefetched_batch->source_frame_id<=frame_id)
          next_instance_guide.ingest(*prefetched_batch,timestamp_ms);
      }
    } catch(const std::exception& error) {
      result.detector.error=error.what();
    }
  }
  // Consuming a completed result can free the worker for this frame's request.
  result.detector.ready = detector_.available() && detector_.can_submit();
  next_camera_motion.advance(timestamp_ms, camera, controller_.config().motion_max_dt_ms);
  if (next_recovery_camera)
    next_recovery_camera->advance(timestamp_ms, camera, controller_.config().motion_max_dt_ms);
  if (previous_output_phase_ == TrackingPhase::kSearching) next_camera_motion.begin_search();
  const auto camera_hint = next_camera_motion.prediction(image.width, image.height);
  result.plan = controller_.begin_frame(frame_id, timestamp_ms,
                                        result.detector.ready, camera_hint);
  if (result.plan.camera_motion_applied && camera_hint) {
    result.camera_unclipped_bbox = camera_hint->unclipped_bbox;
  }
  const auto& guard_config = controller_.config();
  const bool monitor_vehicle =
      guard_config.vehicle_passage_enabled(result.target_class.target_class_id);
  // The last accepted box can stay on the image boundary throughout
  // a loss. A colour veto there could remove a competing identity and
  // make a following car appear unique. Disable appearance cues there.
  const bool discontinuity = controller_.trusted_box_at_boundary() ||
      result.plan.camera_motion_applied || camera.has_value() ||
      frame_id != controller_.last_frame_id_ + 1 ||
      timestamp_ms - controller_.last_timestamp_ms_ > guard_config.motion_max_dt_ms;
  // Keep a failed frame from changing the next crop. Publish local state
  // only after the controller and both template transactions succeed.
  auto contrast = discontinuity ? VehicleContrast{} : vehicle_contrast_;
  const bool learn_contrast = monitor_vehicle && guard_config.road3_vehicle_contrast &&
      !discontinuity;
  const bool use_contrast = learn_contrast && contrast.ready(timestamp_ms) &&
      previous_output_phase_ == TrackingPhase::kSearching &&
      result.plan.tracking_phase == TrackingPhase::kSearching &&
      controller_.following_passage(result.plan, 1700) &&
      controller_.search_reacquisition_eligible(timestamp_ms) &&
      !controller_.recent_probation_ && !controller_.recovery_probation_ &&
      !result.plan.visual_occlusion_search && !result.plan.recovery_motion_audit;
  if (!use_contrast) contrast.clear_crop();
  const auto consider_contrast = [&](const DetectorBatch& batch) {
    if (!use_contrast || controller_.last_detector_request_ms_ != batch.source_timestamp_ms ||
        controller_.last_detector_request_frame_ != batch.source_frame_id ||
        batch.source_frame_id > frame_id ||
        controller_.last_consumed_detector_frame_ == batch.source_frame_id ||
        controller_.detector_eligibility_generation_ != batch.generation ||
        !controller_.last_detector_request_motion_bbox_) return;
    contrast.consider(image, batch, guard_config.detector_profile,
                      *controller_.last_detector_request_motion_bbox_,
                      result.plan.motion_predicted_bbox, timestamp_ms, guard_config.detector_stale_ms);
  };
  std::optional<VehiclePatch> patch;
  const auto& init = last_initialization_;
  const bool classified_roi = guard_config.road3_vehicle_end_calibration &&
      guard_config.detector_aligned_initialization_enabled && init.batch &&
      init.target_class.status == TargetClassStatus::kEstablished;
  const int detector_side = monitor_vehicle && guard_config.road3_vehicle_long_body &&
      init.measured_roi && (init.detector_aligned_seed || classified_roi)
      ? vehicle_detector_side(init.original_roi) : kDetectorCropSide;
  // Never infer a vehicle class from shape alone. Use only measured
  // extents, with a completed classification attempt and a static camera.
  result.plan.unclassified_long_roi = guard_config.road3_vehicle_occlusion_trend &&
      guard_config.passage_profile_enabled() && init.measured_roi && init.batch &&
      !init.detector_aligned_seed && result.target_class.status == TargetClassStatus::kUnknown &&
      result.target_class.reason == TargetClassReason::kNoMatch &&
      init.original_roi.width >= 230.F && init.original_roi.width >= 1.9F * init.original_roi.height;
  if (monitor_vehicle || result.plan.unclassified_long_roi) {
    result.plan.vehicle_history_interrupted = discontinuity;
    result.plan.vehicle_camera_input = camera.has_value();
  }
  if (monitor_vehicle) {
    result.plan.vehicle_wide_context = detector_side > kDetectorCropSide &&
        image.width > kDetectorCropSide;
    if (!discontinuity) result.plan.vehicle_entry = vehicle_entry_.estimate(timestamp_ms);
    patch = vehicle_patch_;
    result.plan.vehicle_lane_risk = guard_config.road3_vehicle_lane_guard &&
        !discontinuity && patch->lane_risk(timestamp_ms);
    result.patch_crop = patch->advance(image, timestamp_ms, discontinuity);
    result.patch_score = patch->score();
    result.rapid_patch_applied = patch->rapid();
    if (patch->fresh()) result.plan.vehicle_patch = result.patch_crop;
    result.plan.vehicle_patch_fit = patch->fit_ready();
    if (result.plan.detector_request && controller_.vehicle_boundary_.active() &&
        !controller_.vehicle_boundary_.direct() &&
        controller_.following_passage(result.plan, 800) && !result.patch_crop && !discontinuity &&
        result.plan.detector_request->purpose == DetectorRequestPurpose::kSearchRecovery)
      result.plan.detector_request->roi = detector_crop_roi(
          result.plan.motion_predicted_bbox, image.width, image.height, std::max(detector_side, 416));
    else if (result.plan.detector_request && (result.patch_crop || detector_side != kDetectorCropSide))
      result.plan.detector_request->roi = detector_crop_roi(
          result.patch_crop.value_or(result.plan.predicted_bbox), image.width, image.height, detector_side);
  }
  const bool vehicle_scale = guard_config.road3_vehicle_shrink_continuity &&
      guard_config.staged_vehicle(result.target_class.target_class_id) &&
      !guard_config.detector_full_object_crop_enabled;
  // Expanding a small accepted patch is especially prone to including
  // another object. Keep its normal crop and require a resolved vehicle
  // before the two-hit full-object path can accumulate or apply evidence.
  const auto& predicted_size = result.plan.motion_predicted_bbox;
  const bool growth_probe = vehicle_scale &&
      std::min(predicted_size.width, predicted_size.height) >= 64.F;
  const bool guard_class = result.target_class.target_class_id &&
      supports_detector_refresh(guard_config.detector_vocabulary,
                                *result.target_class.target_class_id);
  const bool guard_stream = guard_config.suspected_detector_guard_enabled &&
      guard_class && (result.plan.tracking_phase == TrackingPhase::kSuspected ||
                      guard_stream_active_);
  result.guard_stream_active = guard_stream;

  // When the tracker covers only a part of a growing vehicle, the idle
  // display cadence can outlast a fresh crop. Request confirmation at the
  // existing guard cadence until the size discrepancy clears.
  const bool refresh_growth = growth_probe && guard_config.road3_vehicle_scale_transition &&
      guard_config.adaptive_display_enabled && guard_config.display_detector_refresh_enabled &&
      full_object_crop_hits_ > 0 && pending_full_object_crop_ms_ &&
      timestamp_ms - *pending_full_object_crop_ms_ >= guard_config.detector_interval_ms &&
      timestamp_ms - *pending_full_object_crop_ms_ <= guard_config.motion_max_dt_ms;
  std::optional<DetectorRequest> display_request;
  if (result.plan.request_detector && result.plan.detector_request) {
    result.plan.detector_request->purpose = DetectorRequestPurpose::kSearchRecovery;
    result.detector.request_frame_id =
        result.plan.detector_request->frame_id;
    result.detector.request_purpose = result.plan.detector_request->purpose;
    try {
      detector_.submit(image, *result.plan.detector_request);
      next_identity.mark_requested(timestamp_ms);
      result.detector.request_submitted = true;
    } catch (const std::exception& error) {
      result.detector.error = error.what();
    }
  } else if (!guard_stream &&
             !(visual_suspect_bright_ratio_ > 0.0F &&
               previous_output_phase_ == TrackingPhase::kSuspected) &&
             (adaptive_display_.should_request(result.plan.tracking_phase,
                                              timestamp_ms,
                                              result.detector.ready) ||
              (result.plan.tracking_phase == TrackingPhase::kTracking &&
               result.detector.ready && (refresh_growth || next_identity.should_request(timestamp_ms))))) {
    display_request = adaptive_display_.make_request(frame_id, timestamp_ms);
    // An unaligned measured ROI may need more context at recovery.
    // Keep normal refreshes at the original copy budget.
    const int refresh_side = classified_roi && !init.detector_aligned_seed
        ? kDetectorCropSide : detector_side;
    display_request->roi = detector_crop_roi(result.plan.predicted_bbox,
                                             image.width, image.height, refresh_side);
    result.detector.request_frame_id = frame_id;
    result.detector.request_purpose = display_request->purpose;
    try {
      detector_.submit(image, *display_request);
      next_identity.mark_requested(timestamp_ms);
      adaptive_display_.mark_request_submitted(timestamp_ms);
      result.detector.request_submitted = true;
    } catch (const std::exception& error) {
      result.detector.error = error.what();
    }
  }

  if (result.plan.run_tracker) {
    const auto tracker_start = std::chrono::steady_clock::now();
    result.before_tracker_ms =
        std::chrono::duration<float, std::milli>(tracker_start - total_start).count();
    auto inference_plan = result.plan;
    result.instance_guide_reason = next_instance_guide.reason();
    result.instance_guide_source = next_instance_guide.source_frame();
    result.instance_guide_age_ms = timestamp_ms-next_instance_guide.source_time();
    if (controller_.config().tracking_instance_guide_enabled &&
        result.plan.tracking_phase != TrackingPhase::kSearching &&
        result.plan.template_run_mode != TemplateRunMode::kStagedAndRecent &&
        !result.plan.visual_occlusion_search && !controller_.recovery_probation_) {
      result.instance_guide_proposal = next_instance_guide.proposal(
          timestamp_ms,controller_.config().tracking_instance_guide_max_age_ms);
      if (result.instance_guide_proposal) {
        const auto& b = *result.instance_guide_proposal;
        const auto& trusted = result.plan.predicted_bbox;
        const auto& current_crop = result.plan.tentative_visual_crop
            ? *result.plan.tentative_visual_crop : trusted;
        const float displacement = std::hypot(
            b.x+b.width/2-current_crop.x-current_crop.width/2,
            b.y+b.height/2-current_crop.y-current_crop.height/2);
        float crop_width=trusted.width,crop_height=trusted.height;
        // Small detector/tracker center differences are normal during turns.
        // Do not perturb a crop that already agrees with the original instance.
        if (displacement > .25F*std::hypot(trusted.width,trusted.height)) {
          inference_plan.predicted_bbox = clip_bbox({b.x+b.width/2-crop_width/2,
              b.y+b.height/2-crop_height/2,crop_width,crop_height},image.width,image.height);
          inference_plan.tentative_visual_crop.reset();
          result.instance_guide_crop = inference_plan.predicted_bbox;
          result.instance_guide_applied = true;
        } else {
          result.instance_guide_reason = "CENTER_AGREEMENT";
        }
      }
    }
    const bool scale_probe = vehicle_scale &&
        !result.instance_guide_applied && !controller_.recent_probation_;
    if ((guard_config.detector_full_object_crop_enabled || (scale_probe && growth_probe)) &&
        confirmed_full_object_crop_ &&
        result.plan.tracking_phase == TrackingPhase::kTracking &&
        result.plan.template_run_mode == TemplateRunMode::kRecentOnly &&
        !result.plan.visual_occlusion_search && !controller_.recovery_probation_ &&
        timestamp_ms >= confirmed_full_object_crop_->timestamp_ms &&
        timestamp_ms - confirmed_full_object_crop_->timestamp_ms <=
            (vehicle_scale ? guard_config.detector_stale_ms : 250)) {
      const auto& support = *confirmed_full_object_crop_;
      const auto& trusted = result.plan.predicted_bbox;
      const float trusted_cx = trusted.x + 0.5F * trusted.width;
      const float trusted_cy = trusted.y + 0.5F * trusted.height;
      const float detector_cx = support.detector_bbox.x +
          0.5F * support.detector_bbox.width;
      const float detector_cy = support.detector_bbox.y +
          0.5F * support.detector_bbox.height;
      const float tracker_cx = support.tracker_bbox.x +
          0.5F * support.tracker_bbox.width;
      const float tracker_cy = support.tracker_bbox.y +
          0.5F * support.tracker_bbox.height;
      const float crop_cx = trusted_cx + detector_cx - tracker_cx;
      const float crop_cy = trusted_cy + detector_cy - tracker_cy;
      const float crop_width = std::min(support.detector_bbox.width,
                                        2.5F * trusted.width);
      const float crop_height = std::min(support.detector_bbox.height,
                                         2.5F * trusted.height);
      result.full_object_crop_proposal = clip_bbox(
          {crop_cx - 0.5F * crop_width, crop_cy - 0.5F * crop_height,
           crop_width, crop_height}, image.width, image.height);
      inference_plan.predicted_bbox = *result.full_object_crop_proposal;
      inference_plan.tentative_visual_crop.reset();
      inference_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
      result.full_object_crop_inference = inference_plan.predicted_bbox;
      result.full_object_crop_applied = true;
    }
    if (controller_.config().visual_probe_tracker_recovery_enabled &&
        pending_visual_hint_ &&
        previous_output_phase_ == TrackingPhase::kSuspected &&
        frame_id > pending_visual_hint_->source_frame_id &&
        frame_id - pending_visual_hint_->source_frame_id == 1 &&
        timestamp_ms >= pending_visual_hint_->source_timestamp_ms &&
        timestamp_ms - pending_visual_hint_->source_timestamp_ms <=
            controller_.config().detector_stale_ms) {
      inference_plan.tentative_visual_crop = pending_visual_hint_->bbox;
      result.visual_local_crop_reused = true;
    }
    // During a confirmed scale change, recenter the next inference crop
    // before the frozen prediction diverges too far. Leave motion intact.
    const auto& predicted = result.plan.motion_predicted_bbox;
    const bool resize_probe = scale_probe && confirmed_suspected_detector_crop_ && [&] {
      const auto& b = *confirmed_suspected_detector_crop_;
      return (b.width < .90F * predicted.width && b.height < predicted.height &&
              b.width >= .50F * predicted.width && b.height >= .65F * predicted.height) ||
             (b.width >= 1.2F * predicted.width && b.height >= 1.2F * predicted.height &&
              b.width <= 2.F * predicted.width && b.height <= 2.F * predicted.height);
    }();
    const bool may_crop = (guard_config.detector_full_object_crop_enabled || resize_probe) &&
        confirmed_suspected_detector_crop_ && confirmed_suspected_detector_ms_ &&
        result.plan.tracking_phase == TrackingPhase::kSuspected &&
        !result.visual_local_crop_reused && !result.plan.visual_occlusion_search &&
        !controller_.recovery_probation_ && !controller_.recent_probation_ &&
        timestamp_ms >= *confirmed_suspected_detector_ms_;
    std::optional<BBox> crop;
    if (may_crop && timestamp_ms - *confirmed_suspected_detector_ms_ <= guard_config.detector_stale_ms) {
      crop = confirmed_suspected_detector_crop_;
    } else if (may_crop && resize_probe && guard_config.road3_vehicle_scale_transition &&
               guard_stream && !visual_request_pending_ && !result.detector.request_submitted &&
               result.detector.error.empty() && detector_.available()) {
      // When a second-frame response would otherwise miss this inference,
      // peek non-blockingly. Never extend the previous source's lifetime.
      try {
        if (!prefetched_batch) prefetched_batch = detector_.poll();
      } catch (const std::exception& error) {
        result.detector.error = error.what();
      }
      if (prefetched_batch) {
        crop = fresh_shrink_crop(*prefetched_batch, predicted, frame_id, timestamp_ms,
                                 {image.width, image.height});
        result.suspected_crop_refreshed = crop.has_value();
      }
    }
    if (crop) {
      // Only the NanoTrack inference crop changes. The controller retains its
      // original prediction and still has to validate both tracker heads.
      inference_plan.predicted_bbox = clip_bbox(
          *crop, image.width, image.height);
      inference_plan.tentative_visual_crop.reset();
      inference_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
      result.suspected_detector_crop_bbox = inference_plan.predicted_bbox;
      result.suspected_detector_crop_applied = true;
    }
    // Keep result.plan unchanged: original geometry and quality gates still
    // validate the observation; the detector only changes the inference crop.
    if (result.patch_crop) {
      inference_plan.predicted_bbox = *result.patch_crop;
      if (patch && patch->focus_crop()) {
        auto& b = inference_plan.predicted_bbox;
        b.x += .05F * b.width;
        b.y += .05F * b.height;
        b.width *= .90F;
        b.height *= .90F;
        result.vehicle_focused_crop = true;
      }
      inference_plan.search_scale =
          result.plan.tracking_phase == TrackingPhase::kSearching ? 1.F : 1.10F;
      inference_plan.tentative_visual_crop.reset();
    }
    if (monitor_vehicle && guard_config.road3_vehicle_extent_motion && !discontinuity &&
        result.detector.error.empty() && detector_.available() && !result.patch_crop &&
        !result.instance_guide_applied && !result.full_object_crop_applied &&
        !result.visual_local_crop_reused && !result.suspected_detector_crop_applied &&
        !controller_.recovery_probation_ && !controller_.recent_probation_ &&
        !result.plan.visual_occlusion_search && !result.plan.tentative_visual_crop &&
        result.plan.tracking_phase == TrackingPhase::kTracking &&
        result.plan.template_run_mode == TemplateRunMode::kRecentOnly) {
      if (patch && result.plan.vehicle_lane_risk) {
        result.vehicle_width_crop = patch->receding(timestamp_ms, guard_config.detector_stale_ms,
            result.plan.predicted_bbox, result.plan.motion_velocity_x, result.plan.motion_velocity_y);
        result.vehicle_receding_crop = result.vehicle_width_crop.has_value();
      }
      if (!result.vehicle_width_crop) {
        if (const auto trend = controller_.vehicle_history_.trend(timestamp_ms))
          result.vehicle_width_crop = vehicle_width_.crop(
              timestamp_ms, guard_config.detector_stale_ms, controller_.initial_bbox_,
              result.plan.predicted_bbox, *trend);
      }
      // A local crop must also bypass the native tracker's previous
      // precise extent. All acceptance gates keep the original plan.
      if (result.vehicle_width_crop)
        inference_plan.predicted_bbox = *result.vehicle_width_crop;
    }
    if (guard_config.road3_vehicle_return_probe && monitor_vehicle && !discontinuity &&
        previous_output_phase_ == TrackingPhase::kSearching &&
        !result.patch_crop && !result.vehicle_width_crop && !result.instance_guide_applied &&
        !result.suspected_detector_crop_applied && !result.visual_local_crop_reused &&
        !result.full_object_crop_applied && !visual_request_pending_ &&
        result.detector.error.empty() && detector_.available() &&
        controller_.can_probe_vehicle_return(result.plan, use_contrast)) {
      // Do not wait, resubmit, or consume another batch. The normal result
      // path below still performs class, identity, age and position checks.
      try {
        if (!prefetched_batch) prefetched_batch = detector_.poll();
      } catch (const std::exception& error) {
        result.detector.error = error.what();
      }
      if (prefetched_batch &&
          controller_.last_detector_request_ms_ == prefetched_batch->source_timestamp_ms &&
          controller_.last_detector_request_frame_ == prefetched_batch->source_frame_id &&
          controller_.detector_eligibility_generation_ == prefetched_batch->generation) {
        // Earlier contrast polling must not extend the geometric return window.
        if (controller_.can_probe_vehicle_return(result.plan, false))
          result.plan.vehicle_return_crop = vehicle_return_crop(
              *prefetched_batch, guard_config.detector_profile,
              *controller_.last_detector_request_motion_bbox_, result.plan.motion_predicted_bbox,
              {image.width, image.height});
        consider_contrast(*prefetched_batch);
        if (result.plan.vehicle_return_crop) {
          inference_plan.predicted_bbox = *result.plan.vehicle_return_crop;
          inference_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
          inference_plan.search_scale = 1.F;
        }
      }
    }
    inference_plan.primary_tracking_crop =
        !result.plan.vehicle_return_crop &&
        !result.vehicle_width_crop && !result.patch_crop && !result.instance_guide_applied &&
        !result.full_object_crop_applied &&
        !result.visual_local_crop_reused && !result.suspected_detector_crop_applied &&
        !controller_.recovery_probation_ && !controller_.recent_probation_;
    if (use_contrast && inference_plan.primary_tracking_crop &&
        result.detector.error.empty() && detector_.available() && !visual_request_pending_) {
      result.contrast_crop = contrast.crop(image, result.plan.motion_predicted_bbox,
                                           timestamp_ms, guard_config.detector_stale_ms);
      if (result.contrast_crop) {
        inference_plan.predicted_bbox = *result.contrast_crop;
        inference_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
        inference_plan.search_scale = 1.F;
        inference_plan.tentative_visual_crop.reset();
        inference_plan.primary_tracking_crop = false;
      } else if (guard_config.road3_vehicle_contrast_probe && result.plan.search_hint &&
                 result.plan.search_hint->used && result.plan.recovery_probe &&
                 !vehicle_end_.enabled()) {
        // Avoid widening a tentative search hint across the adjacent lane.
        // The motion-only audit and normal candidate tests remain intact.
        result.contrast_focus = true;
        inference_plan.predicted_bbox = result.plan.predicted_bbox;
        inference_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
        inference_plan.search_scale = 1.F;
        inference_plan.tentative_visual_crop.reset();
        inference_plan.primary_tracking_crop = false;
      }
    }
    if (controller_.vehicle_transverse_ && !discontinuity &&
        controller_.following_passage(result.plan, 1250) &&
        (result.plan.hypothesis_source == HypothesisSource::kMotion ||
         (controller_.vehicle_boundary_.active() && !controller_.vehicle_boundary_.direct() &&
          result.plan.search_hint &&
          result.plan.search_hint->used && result.plan.recovery_probe &&
          result.plan.recovery_probe->source == RecoveryCandidateSource::kDetector &&
          bbox_iou(result.plan.predicted_bbox, result.plan.motion_predicted_bbox) >= .35F)) &&
        inference_plan.primary_tracking_crop && !result.contrast_crop &&
        result.plan.tracking_phase == TrackingPhase::kSearching &&
        !result.plan.visual_occlusion_search && !result.plan.recovery_motion_audit) {
      // During a transverse jump, widening NanoTrack's motion crop
      // repeatedly centres the neighbour. Preserve detector-led probes.
      result.transverse_crop = true;
      inference_plan.predicted_bbox = result.plan.motion_predicted_bbox;
      inference_plan.tentative_visual_crop.reset();
      inference_plan.search_scale = 1.F;
      inference_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
      inference_plan.primary_tracking_crop = false;
    }
    // Only guide an otherwise ordinary search. Never override an
    // identity hypothesis, a recovery proposal or a camera correction.
    if (next_neutral && !discontinuity && inference_plan.primary_tracking_crop &&
        !result.instance_guide_applied && !result.patch_crop && !result.vehicle_width_crop &&
        !result.plan.recovery_probe && !result.plan.visual_occlusion_search &&
        !result.plan.camera_motion_applied && !result.plan.search_hint) {
      result.neutral_crop = next_neutral->advance(image, result.plan.motion_predicted_bbox, timestamp_ms);
      if (!next_neutral->active()) next_neutral.reset();
      if (result.neutral_crop) {
        inference_plan.primary_tracking_crop = false;
        inference_plan.predicted_bbox = *result.neutral_crop;
        inference_plan.search_scale = 1.F;
        inference_plan.tentative_visual_crop.reset();
      }
    } else {
      next_neutral.reset();
    }
    if (vehicle_end_.enabled()) {
      result.end_tracking = true;
      result.end_crop = next_end.search(image, result.plan.motion_predicted_bbox,
                                        timestamp_ms, discontinuity);
      if (result.end_crop) {
        inference_plan.primary_tracking_crop = false;
        inference_plan.predicted_bbox = *result.end_crop;
        inference_plan.tentative_visual_crop.reset();
        inference_plan.search_scale = std::min(inference_plan.search_scale, 1.15F);
        result.observations = tracker_.infer(image, inference_plan, result.template_heads);
        auto& obs = result.observations;
        // Convert outside remove_if. Predicates must leave their inputs untouched.
        auto kept = obs.begin();
        for (auto& o : obs) {
          if (!next_end.restore_extent(o, *result.end_crop, controller_.current_bbox(),
                                       {image.width, image.height})) continue;
          if (&o != &*kept) *kept = o;
          ++kept;
        }
        obs.erase(kept, obs.end());
      } else {
        result.tracker_skipped = true;
      }
    } else {
      result.observations = tracker_.infer(image, inference_plan, result.template_heads);
    }
    // A retry on the whole body is incompatible with a local end template.
    if (!vehicle_end_.enabled() && guard_config.tracking_safe_retry_enabled &&
        result.target_class.status != TargetClassStatus::kUnknown &&
        result.plan.tracking_phase == TrackingPhase::kTracking &&
        inference_plan.template_run_mode == TemplateRunMode::kRecentOnly &&
        !controller_.recent_probation_ && !controller_.recovery_probation_) {
      const auto recent = std::find_if(result.observations.begin(),
          result.observations.end(), [](const TrackerObservation& observation) {
            return observation.template_kind == TemplateKind::kRecent;
          });
      if (recent != result.observations.end() &&
          (recent->metrics.raw_score < guard_config.weak_score ||
           recent->metrics.psr < guard_config.weak_psr ||
           recent->metrics.apce < guard_config.weak_apce ||
           recent->metrics.peak_margin < guard_config.weak_peak_margin)) {
        auto retry_plan = inference_plan;
        retry_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
        result.observations = tracker_.infer(image, retry_plan,
                                             result.template_heads);
        result.tracking_safe_retry = true;
      }
    }
    // Confirm identity at the detector's scale without asking NanoTrack to
    // predict that scale. Its size output retains smoothing from the previous
    // large crop, whereas both response maps and centers can still identify
    // the same target. The detector must already have two independent hits.
    if (!vehicle_end_.enabled() && confirmed_tracking_size_candidate_ &&
        confirmed_tracking_size_source_ms_ &&
        (!last_detector_scale_source_ms_ ||
         *confirmed_tracking_size_source_ms_ > *last_detector_scale_source_ms_) &&
        (!last_detector_scale_applied_ms_ ||
         timestamp_ms - *last_detector_scale_applied_ms_ >= 200) &&
        result.plan.tracking_phase == TrackingPhase::kTracking &&
        !controller_.recent_probation_ && !controller_.recovery_probation_ &&
        !result.full_object_crop_applied && !result.instance_guide_applied &&
        !result.tracking_safe_retry &&
        timestamp_ms >= *confirmed_tracking_size_source_ms_ &&
        timestamp_ms - *confirmed_tracking_size_source_ms_ <=
            guard_config.detector_stale_ms) {
      const BBox& detection = *confirmed_tracking_size_candidate_;
      const BBox& trusted = controller_.current_bbox();
      const float diagonal = std::hypot(trusted.width, trusted.height);
      const auto center_distance = [](const BBox& a, const BBox& b) {
        return std::hypot(a.x + 0.5F * a.width - b.x - 0.5F * b.width,
                          a.y + 0.5F * a.height - b.y - 0.5F * b.height);
      };
      const auto original_recent = std::find_if(result.observations.begin(),
          result.observations.end(), [](const TrackerObservation& observation) {
            return observation.template_kind == TemplateKind::kRecent;
          });
      // A tiny detector hit may represent only a visible part or a different
      // car. This correction is limited to a resolvable, moderate shrink.
      if (detection.width >= 24.0F && detection.height >= 24.0F &&
          detection.width <= 0.75F * trusted.width &&
          detection.height <= 0.75F * trusted.height &&
          detection.width * detection.height >=
              0.20F * trusted.width * trusted.height &&
          center_distance(detection, trusted) <= 0.25F * diagonal &&
          original_recent != result.observations.end() &&
          center_distance(original_recent->bbox, detection) <=
              0.25F * diagonal) {
        auto probe_plan = result.plan;
        probe_plan.tentative_visual_crop = clip_bbox(
            {detection.x - 0.10F * detection.width,
             detection.y - 0.10F * detection.height,
             1.20F * detection.width, 1.20F * detection.height},
            image.width, image.height);
        probe_plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
        TemplateHeadExecution probe_heads;
        auto probe = tracker_.infer(image, probe_plan, probe_heads);
        const auto head = [&](TemplateKind kind) {
          return std::find_if(probe.begin(), probe.end(),
              [kind](const TrackerObservation& observation) {
                return observation.template_kind == kind;
              });
        };
        const auto a = head(TemplateKind::kRecent);
        const auto b = head(TemplateKind::kSafe);
        const auto reliable = [&](const TrackerObservation& observation) {
          const auto& m = observation.metrics;
          return m.raw_score >= guard_config.reliable_score &&
              m.psr >= guard_config.reliable_psr &&
              m.apce >= guard_config.reliable_apce &&
              m.peak_margin >= guard_config.reliable_peak_margin;
        };
        if (probe_heads.recent && probe_heads.safe &&
            !probe_heads.safe_reused_recent &&
            a != probe.end() && b != probe.end() &&
            reliable(*a) && reliable(*b) &&
            bbox_iou(a->bbox, b->bbox) >= 0.80F &&
            center_distance(a->bbox, b->bbox) <= 0.12F * diagonal &&
            center_distance(a->bbox, detection) <= 0.18F * diagonal &&
            center_distance(b->bbox, detection) <= 0.18F * diagonal &&
            center_distance(a->bbox, original_recent->bbox) <=
                0.18F * diagonal &&
            center_distance(b->bbox, original_recent->bbox) <=
                0.18F * diagonal) {
          // Keep the already accepted observation's center trajectory. The
          // local probe has a different crop and may shift its peak despite
          // verifying the same object.
          const float cx = original_recent->bbox.x +
                           0.5F * original_recent->bbox.width;
          const float cy = original_recent->bbox.y +
                           0.5F * original_recent->bbox.height;
          // Move internal size at most 20% per independent detector update.
          // Keep a margin around the detector envelope so a partial-object
          // detection cannot immediately collapse the next search crop.
          const float width = std::max(0.80F * trusted.width,
                                       1.15F * detection.width);
          const float height = std::max(0.80F * trusted.height,
                                        1.15F * detection.height);
          result.plan.detector_verified_scale_bbox = clip_bbox(
              {cx - 0.5F * width, cy - 0.5F * height,
               width, height}, image.width, image.height);
          // Keep the ordinary observation for controller quality and motion
          // evaluation. The local crop changes response statistics and box
          // size; substituting it can spuriously enter SEARCHING even though
          // the original observation is reliable.
        }
      }
    }
    // A missing distinctive end costs search time but skips NanoTrack.
    // runtime_ms includes the search. The CLI excludes skipped inferences
    // from the tracker average and requires exactly zero in this case.
    if (!result.tracker_skipped) {
      result.tracker_ms = std::chrono::duration<float, std::milli>(
                              std::chrono::steady_clock::now() - tracker_start)
                              .count();
    }
  } else {
    result.tracker_skipped = true;
  }
  // A scene-line crossing or dark patch is only a reason to seek more visual
  // evidence. Neither establishes that the tracker has lost its target.
  (void)lower_band_crossing;
  std::optional<DetectorBatch> visual_batch;
  if (visual_request_pending_ && !detector_.available())
    visual_request_pending_ = false;
  if (!visual_batch && visual_request_pending_) {
    try {
      if (prefetched_batch) {
        visual_batch = std::move(prefetched_batch);
        prefetched_batch.reset();
      } else if (detector_.available()) {
        visual_batch = detector_.poll();
      }
      if (visual_batch) {
        visual_request_pending_ = false;
        if (visual_batch->purpose != DetectorRequestPurpose::kVisualOcclusion) {
          prefetched_batch = std::move(visual_batch);
          visual_batch.reset();
        } else {
          result.detector.batch_received = true;
          result.detector.batch_frame_id = visual_batch->source_frame_id;
          result.detector.batch_purpose = visual_batch->purpose;
          result.detector.batch_age_ms =
              timestamp_ms - visual_batch->source_timestamp_ms;
          result.detector.raw_candidate_count = visual_batch->raw_candidate_count;
          result.detector.filtered_candidate_count = visual_batch->filtered_candidate_count;
          result.detector.timing = visual_batch->timing;
        }
      }
    } catch (const std::exception& error) {
      visual_request_pending_ = false;
      result.detector.error = error.what();
    }
  }
  const auto reliable_head = [&](const TrackerObservation& observation) {
    const auto& metrics = observation.metrics;
    return metrics.raw_score >= guard_config.reliable_score &&
        metrics.psr >= guard_config.reliable_psr &&
        metrics.apce >= guard_config.reliable_apce &&
        metrics.peak_margin >= guard_config.reliable_peak_margin;
  };
  bool visual_hit = false;
  bool visual_ambiguous = false;
  bool visual_batch_valid = false;
  bool continuous_pair = false;
  if (visual_suspect_bright_ratio_ > 0.0F &&
      previous_output_phase_ == TrackingPhase::kSuspected &&
      result.target_class.target_class_id == 2 &&
      detector_.available() && trusted_brightness_.size() >= 3) {
    const auto recent = std::find_if(result.observations.begin(),
                                     result.observations.end(),
                                     [](const TrackerObservation& observation) {
                                       return observation.template_kind == TemplateKind::kRecent;
                                     });
    const auto safe = std::find_if(result.observations.begin(),
                                   result.observations.end(),
                                   [](const TrackerObservation& observation) {
                                     return observation.template_kind == TemplateKind::kSafe;
                                   });
    continuous_pair = guard_config.suspected_tracklet_hold_enabled &&
        recent != result.observations.end() && safe != result.observations.end() &&
        reliable_head(*recent) && reliable_head(*safe) &&
        bbox_iou(recent->bbox, safe->bbox) >=
            std::max(0.5F, guard_config.template_agreement_iou) &&
        controller_.tentative_control_ &&
        controller_.tentative_control_->frame_id + 1 == frame_id &&
        timestamp_ms > controller_.tentative_control_->timestamp_ms &&
        timestamp_ms - controller_.tentative_control_->timestamp_ms <=
            guard_config.motion_max_dt_ms &&
        bbox_iou(recent->bbox,
                 controller_.tentative_control_->observation_bbox) >= 0.25F;
    const float brightness_reference = median_brightness(trusted_brightness_);
    const float observed_brightness = recent != result.observations.end()
        ? bright_fraction(image, recent->bbox) : 0.0F;
    if (recent != result.observations.end() &&
        observed_brightness < visual_suspect_bright_ratio_ * brightness_reference) {
      if (brightness_reference > 0.0F) {
        result.visual_probe_brightness_ratio = observed_brightness / brightness_reference;
      }
      // A completed visual request may inform this frame's visibility logic;
      // any new request runs in the worker for a later frame.
      if (visual_batch &&
          visual_batch->purpose == DetectorRequestPurpose::kVisualOcclusion &&
          visual_batch->source_frame_id <= frame_id &&
          timestamp_ms >= visual_batch->source_timestamp_ms &&
          timestamp_ms - visual_batch->source_timestamp_ms <=
              guard_config.detector_stale_ms) {
        const auto& detected = *visual_batch;
        visual_batch_valid = true;
        float nearest_distance = std::numeric_limits<float>::infinity();
        float nearest_confidence = 0.0F;
        int nearby_candidates = 0;
        int tracklet_candidates = 0;
        int raw_pair_candidates = 0;
        std::optional<BBox> raw_pair_candidate;
        const bool confirmed_crop_fresh =
            guard_config.detector_full_object_crop_enabled &&
            guard_config.suspected_tracklet_hold_enabled &&
            result.plan.tracking_phase == TrackingPhase::kSuspected &&
            result.suspected_detector_crop_applied &&
            confirmed_suspected_detector_crop_ &&
            confirmed_suspected_detector_ms_ &&
            timestamp_ms >= *confirmed_suspected_detector_ms_ &&
            timestamp_ms - *confirmed_suspected_detector_ms_ <=
                guard_config.detector_stale_ms;
        const bool shaped_raw_pair = confirmed_crop_fresh &&
            recent != result.observations.end() &&
            safe != result.observations.end() &&
            recent->decoded_bbox && safe->decoded_bbox &&
            bbox_iou(*recent->decoded_bbox, *safe->decoded_bbox) >= 0.70F &&
            recent->metrics.raw_score >= guard_config.weak_score &&
            safe->metrics.raw_score >= guard_config.weak_score &&
            recent->metrics.psr >= guard_config.weak_psr &&
            safe->metrics.psr >= guard_config.weak_psr &&
            recent->metrics.apce >= guard_config.reliable_apce &&
            safe->metrics.apce >= guard_config.reliable_apce &&
            recent->metrics.peak_margin >= guard_config.weak_peak_margin &&
            safe->metrics.peak_margin >= guard_config.weak_peak_margin;
        for (const auto& candidate : detected.candidates) {
          if (candidate.class_id != 2) continue;
          const float center_x = candidate.bbox.x +
              0.5F * candidate.bbox.width;
          const float center_y = candidate.bbox.y +
              0.5F * candidate.bbox.height;
          const auto& predicted = result.plan.motion_predicted_bbox;
          const float distance = std::hypot(
              center_x - predicted.x - 0.5F * predicted.width,
              center_y - predicted.y - 0.5F * predicted.height);
          const BBox mapped = candidate.bbox;
          std::optional<BBox> clipped;
          if (std::isfinite(mapped.x) && std::isfinite(mapped.y) &&
              std::isfinite(mapped.width) && std::isfinite(mapped.height) &&
              mapped.width > 0.0F && mapped.height > 0.0F) {
            const BBox candidate_box = clip_bbox(mapped, image.width, image.height);
            if (candidate_box.width > 0.0F && candidate_box.height > 0.0F)
              clipped = candidate_box;
          }
          if (continuous_pair && clipped &&
              candidate.confidence >= visual_suspect_min_confidence_ &&
              bbox_iou(*clipped, recent->bbox) >= 0.30F &&
              bbox_iou(*clipped, safe->bbox) >= 0.30F) {
            ++tracklet_candidates;
          }
          if (shaped_raw_pair && clipped &&
              std::isfinite(candidate.confidence) &&
              candidate.confidence >= 0.75F &&
              bbox_iou(*clipped, *confirmed_suspected_detector_crop_) >= 0.35F &&
              bbox_iou(*clipped, *recent->decoded_bbox) >= 0.50F &&
              bbox_iou(*clipped, *safe->decoded_bbox) >= 0.50F) {
            ++raw_pair_candidates;
            raw_pair_candidate = *clipped;
          }
          if (distance < nearest_distance) {
            nearest_distance = distance;
            nearest_confidence = candidate.confidence;
            result.visual_probe_nearest_bbox = clipped;
            result.visual_probe_nearest_confidence.reset();
            result.visual_probe_nearest_iou_recent.reset();
            if (clipped) {
              result.visual_probe_nearest_confidence = candidate.confidence;
              result.visual_probe_nearest_iou_recent =
                  bbox_iou(*clipped, recent->bbox);
            }
          }
          if (distance <= visual_suspect_max_center_px_ &&
              candidate.confidence >= visual_suspect_min_confidence_) {
            ++nearby_candidates;
          }
        }
        if (visual_batch_valid && raw_pair_candidates == 1 &&
            raw_pair_candidate &&
            (nearby_candidates == 0 ||
             (result.visual_probe_nearest_bbox &&
              bbox_iou(*result.visual_probe_nearest_bbox,
                       *raw_pair_candidate) >= 0.70F))) {
          // The asynchronous visual result sees the same object as
          // the independently confirmed crop and both decoded heads.
          // Refresh only the next NanoTrack inference crop; this does not
          // accept an observation or extend recovery candidate lifetime.
          confirmed_suspected_detector_crop_ = *raw_pair_candidate;
          confirmed_suspected_detector_ms_ = timestamp_ms;
          result.visual_raw_pair_crop_refreshed = true;
        }
        const bool motion_hit =
            visual_batch_valid &&
            nearest_distance <= visual_suspect_max_center_px_ &&
            nearest_confidence >= visual_suspect_min_confidence_;
        // A stale motion center may lag a still-visible car. A unique
        // detection overlapping two reliable, continuous tracker heads
        // remains a visual hit; neither head nor detector alone suffices.
        const bool tracklet_hit = !motion_hit && nearby_candidates == 0 &&
            tracklet_candidates == 1 && result.visual_probe_nearest_bbox &&
            result.visual_probe_nearest_confidence &&
            *result.visual_probe_nearest_confidence >=
                visual_suspect_min_confidence_ &&
            bbox_iou(*result.visual_probe_nearest_bbox, recent->bbox) >= 0.30F &&
            bbox_iou(*result.visual_probe_nearest_bbox, safe->bbox) >= 0.30F;
        visual_hit = visual_batch_valid &&
            (motion_hit || tracklet_hit || result.visual_raw_pair_crop_refreshed);
        result.visual_probe_tracklet_supported_hit =
            visual_batch_valid && tracklet_hit;
        if (result.visual_probe_tracklet_supported_hit ||
            result.visual_raw_pair_crop_refreshed)
          nearby_candidates = 1;
        visual_ambiguous = nearby_candidates > 1;
        result.visual_probe_hit = visual_hit;
        result.visual_probe_nearby_candidates = nearby_candidates;
        if (std::isfinite(nearest_distance)) {
          result.visual_probe_nearest_distance_px = nearest_distance;
        }
      }
      // The SUSPECTED guard already runs local detector requests and needs
      // consecutive fresh results. Do not let a second visual request occupy
      // its single worker or delay the guard confirmation.
      if (!guard_config.suspected_detector_guard_enabled &&
          !result.detector.request_submitted && detector_.can_submit()) {
        const auto crop = make_visual_crop(image, result.plan.motion_predicted_bbox);
        const DetectorRequest request{frame_id, timestamp_ms,
            BBox{static_cast<float>(crop.left), static_cast<float>(crop.top),
                 static_cast<float>(crop.side), static_cast<float>(crop.side)},
            100, 0, DetectorRequestPurpose::kVisualOcclusion};
        try {
          detector_.submit(image, request);
          result.detector.request_submitted = true;
          result.detector.request_frame_id = frame_id;
          result.detector.request_purpose = request.purpose;
          result.visual_probe_ran = true;
          visual_request_pending_ = true;
        } catch (const std::exception& error) {
          result.detector.error = error.what();
        }
      } else if (!guard_config.suspected_detector_guard_enabled &&
                 !result.detector.request_submitted) {
        result.visual_probe_deferred_pending_detector = true;
      }
    }
  }
  bool visual_target_corrob = false;
  if ((guard_config.visual_probe_tracker_diagnostic_enabled ||
       guard_config.visual_probe_tracker_recovery_enabled) && visual_hit &&
      !visual_ambiguous && result.visual_probe_nearest_bbox &&
      result.visual_probe_nearby_candidates == 1) {
    const auto& detection = *result.visual_probe_nearest_bbox;
    const auto& original = result.plan.predicted_bbox;
    const float width = std::max(detection.width, original.width);
    const float height = std::max(detection.height, original.height);
    const float center_x = detection.x + 0.5F * detection.width;
    const float center_y = detection.y + 0.5F * detection.height;
    result.visual_local_probe_crop = clip_bbox(
        BBox{center_x - 0.5F * width, center_y - 0.5F * height,
             width, height}, image.width, image.height);
    // This is only a hint for the next normal NanoTrack inference. No extra
    // tracker pass runs on this frame and the detector cannot authorize control.
  }
  // Clearing a suspicion needs stronger independent evidence than merely
  // detecting a nearby object during the occlusion probe.
  if (visual_hit && !visual_ambiguous && result.visual_probe_nearest_bbox &&
      result.visual_probe_nearest_confidence &&
      *result.visual_probe_nearest_confidence >=
          std::max(visual_suspect_min_confidence_, 0.5F)) {
    const auto recent = std::find_if(result.observations.begin(),
                                     result.observations.end(),
                                     [frame_id](const TrackerObservation& observation) {
                                       return observation.frame_id == frame_id &&
                                           observation.template_kind == TemplateKind::kRecent;
                                     });
    const auto safe = std::find_if(result.observations.begin(),
                                   result.observations.end(),
                                   [frame_id](const TrackerObservation& observation) {
                                     return observation.frame_id == frame_id &&
                                            observation.template_kind == TemplateKind::kSafe;
                                   });
    const auto& detection = *result.visual_probe_nearest_bbox;
    const auto center_inside_detection = [&](const BBox& box) {
      const float cx = box.x + 0.5F * box.width;
      const float cy = box.y + 0.5F * box.height;
      return cx >= detection.x && cx <= detection.x + detection.width &&
             cy >= detection.y && cy <= detection.y + detection.height;
    };
    // The committed-size limiter can shrink both tracker boxes while their
    // decoded extents still cover the visible object. Only independent,
    // reliable decoded heads that agree with each other and the detection
    // may corroborate this case; the control box is never replaced here.
    const bool decoded_pair_corrob =
        recent != result.observations.end() &&
        safe != result.observations.end() &&
        recent->decoded_bbox && safe->decoded_bbox &&
        reliable_head(*recent) && reliable_head(*safe) &&
        bbox_iou(recent->bbox, safe->bbox) >= 0.50F &&
        bbox_iou(*recent->decoded_bbox, *safe->decoded_bbox) >= 0.70F &&
        bbox_iou(detection, *recent->decoded_bbox) >= 0.50F &&
        bbox_iou(detection, *safe->decoded_bbox) >= 0.50F &&
        center_inside_detection(recent->bbox) &&
        center_inside_detection(safe->bbox);
    result.visual_probe_decoded_pair_corrob = decoded_pair_corrob;
    if (decoded_pair_corrob &&
        bbox_iou(detection, recent->bbox) <
            controller_.config().detector_confirmation_iou) {
      const auto& a = *recent->decoded_bbox;
      const auto& b = *safe->decoded_bbox;
      result.plan.visual_probe_reanchor_bbox = clip_bbox(
          BBox{0.5F * (a.x + b.x), 0.5F * (a.y + b.y),
               0.5F * (a.width + b.width), 0.5F * (a.height + b.height)},
          image.width, image.height);
    }
    if (recent != result.observations.end() &&
        controller_.motion_last_clean_trend_ &&
        (bbox_iou(detection, recent->bbox) >=
             controller_.config().detector_confirmation_iou ||
         decoded_pair_corrob) &&
        controller_.evaluate(*recent, result.plan).quality == QualityLevel::kReliable) {
      const auto response = controller_.response_baseline_.evaluate(recent->metrics);
      if (response.reference) {
        const bool jointly_degraded =
            recent->metrics.psr < response.reference->psr *
                (1.0F - 0.5F * controller_.config().response_psr_drop_ratio) &&
            recent->metrics.apce < response.reference->apce *
                (1.0F - 0.5F * controller_.config().response_apce_drop_ratio);
        // A detector can agree with a tracker response on an occluder. The
        // response peak must retain enough of its trusted distinctiveness
        // before that agreement clears a shrinking-box suspicion.
        const bool peak_distinct = response.reference->peak_margin > 0.0F &&
            recent->metrics.peak_margin >=
                0.25F * response.reference->peak_margin;
        visual_target_corrob = !jointly_degraded && peak_distinct;
      }
    }
  }
  if (visual_hit) {
    result.visual_probe_target_corrob = visual_target_corrob;
    if (!visual_target_corrob) result.plan.visual_probe_reanchor_bbox.reset();
    // A decoded Safe observation agreeing with Recent supplies an independent
    // tracker crosscheck for this visual hit. A mere request to run Safe is
    // not sufficient. The first confirmed visual hit can stop observation.
    const auto recent = std::find_if(result.observations.begin(),
                                     result.observations.end(),
                                     [frame_id](const TrackerObservation& observation) {
                                       return observation.frame_id == frame_id &&
                                           observation.template_kind == TemplateKind::kRecent;
                                     });
    const auto safe = std::find_if(result.observations.begin(),
                                   result.observations.end(),
                                   [frame_id](const TrackerObservation& observation) {
                                     return observation.frame_id == frame_id &&
                                         observation.template_kind == TemplateKind::kSafe;
                                   });
    const bool safe_crosscheck = recent != result.observations.end() &&
        safe != result.observations.end() &&
        bbox_iou(recent->bbox, safe->bbox) >= 0.5F;
    const bool confirmed_crop_match = result.visual_probe_nearest_bbox &&
        confirmed_suspected_detector_crop_ && confirmed_suspected_detector_ms_ &&
        timestamp_ms >= *confirmed_suspected_detector_ms_ &&
        timestamp_ms - *confirmed_suspected_detector_ms_ <=
            guard_config.detector_stale_ms &&
        bbox_iou(*confirmed_suspected_detector_crop_,
                 *result.visual_probe_nearest_bbox) >= 0.35F;
    const bool verified_crop_match = result.visual_probe_nearest_bbox &&
        pending_visual_hint_ &&
        frame_id > pending_visual_hint_->source_frame_id &&
        frame_id - pending_visual_hint_->source_frame_id <= 4 &&
        timestamp_ms >= pending_visual_hint_->source_timestamp_ms &&
        timestamp_ms - pending_visual_hint_->source_timestamp_ms <=
            guard_config.detector_stale_ms &&
        bbox_iou(pending_visual_hint_->bbox,
                 *result.visual_probe_nearest_bbox) >= 0.35F;
    const bool prior_visual_crop_match = confirmed_crop_match ||
        verified_crop_match;
    // The bounded controller boxes may cover only the visible rear of a
    // growing car while both decoded NanoTrack boxes and the detector still
    // cover the full car. Keep this as provisional presence only when a
    // previous independent visual crop or detector pair confirms identity.
    const bool prior_decoded_identity = result.visual_probe_nearest_bbox &&
        (prior_visual_crop_match ||
         (guard_stream_active_ &&
          guard_hits_ >= guard_config.suspected_detector_guard_required_hits &&
          last_guard_source_ms_ && timestamp_ms >= *last_guard_source_ms_ &&
          timestamp_ms - *last_guard_source_ms_ <=
              guard_config.detector_stale_ms +
                  std::min<std::int64_t>(50, guard_config.motion_max_dt_ms) &&
          last_guard_candidate_bbox_ &&
          bbox_iou(*last_guard_candidate_bbox_,
                   *result.visual_probe_nearest_bbox) >= 0.25F));
    result.visual_probe_decoded_pair_presence = prior_decoded_identity &&
        safe_crosscheck &&
        result.visual_probe_nearest_confidence &&
        *result.visual_probe_nearest_confidence >=
            visual_suspect_min_confidence_ &&
        recent->decoded_bbox && safe->decoded_bbox &&
        reliable_head(*recent) && reliable_head(*safe) &&
        bbox_iou(recent->bbox, safe->bbox) >= 0.70F &&
        bbox_iou(*recent->decoded_bbox, *safe->decoded_bbox) >= 0.70F &&
        bbox_iou(*result.visual_probe_nearest_bbox,
                 *recent->decoded_bbox) >=
            (result.visual_probe_decoded_pair_corrob ? 0.50F : 0.60F) &&
        bbox_iou(*result.visual_probe_nearest_bbox,
                 *safe->decoded_bbox) >=
            (result.visual_probe_decoded_pair_corrob ? 0.50F : 0.60F);
    if (result.visual_probe_decoded_pair_presence &&
        result.visual_probe_decoded_pair_corrob &&
        result.plan.tracking_phase == TrackingPhase::kSuspected &&
        result.target_class.status != TargetClassStatus::kUnknown &&
        !visual_ambiguous && result.visual_probe_nearby_candidates == 1 &&
        *result.visual_probe_nearest_confidence >= 0.70F &&
        bbox_iou(*recent->decoded_bbox, *safe->decoded_bbox) >= 0.80F) {
      const BBox& a = *recent->decoded_bbox;
      const BBox& b = *safe->decoded_bbox;
      const BBox& committed = controller_.current_bbox();
      const BBox tracker_pair{
          0.5F * (a.x + b.x), 0.5F * (a.y + b.y),
          0.5F * (a.width + b.width), 0.5F * (a.height + b.height)};
      const float center_dx = std::fabs(
          tracker_pair.x + 0.5F * tracker_pair.width -
          committed.x - 0.5F * committed.width);
      const float center_dy = std::fabs(
          tracker_pair.y + 0.5F * tracker_pair.height -
          committed.y - 0.5F * committed.height);
      if (committed.width >= 2.0F * tracker_pair.width &&
          committed.height >= 2.0F * tracker_pair.height &&
          center_dx <= 0.25F * committed.width &&
          center_dy <= 0.25F * committed.height) {
        result.plan.visual_pair_shrink_reanchor_bbox = clip_bbox(
            tracker_pair, image.width, image.height);
      }
    }
    // A unique car detection and two tracker heads on that same object are
    // positive visibility evidence even if Recent's absolute score has
    // dipped. Keep the result provisional; only the controller can accept a
    // tracker observation. A detector hit alone cannot veto search.
    const bool visual_pair_geometry = safe_crosscheck &&
        result.visual_probe_nearest_bbox &&
        result.visual_probe_nearest_confidence &&
        *result.visual_probe_nearest_confidence >= 0.60F &&
        bbox_iou(recent->bbox, safe->bbox) >= 0.70F &&
        bbox_iou(*result.visual_probe_nearest_bbox, recent->bbox) >= 0.50F &&
        bbox_iou(*result.visual_probe_nearest_bbox, safe->bbox) >= 0.50F;
    const bool strong_safe_presence = visual_pair_geometry &&
        recent->metrics.raw_score < guard_config.reliable_score &&
        recent->metrics.raw_score >= guard_config.weak_score &&
        safe->metrics.raw_score - recent->metrics.raw_score >=
            0.5F * (guard_config.reliable_score - guard_config.weak_score) &&
        recent->metrics.psr >= guard_config.weak_psr &&
        recent->metrics.apce >= guard_config.reliable_apce &&
        recent->metrics.peak_margin >= guard_config.weak_peak_margin &&
        reliable_head(*safe);
    // When two independent guard batches already confirmed the same object,
    // the visual probe is a third detector observation. A geometrically
    // agreeing pair of weak but shaped tracker responses is enough to keep
    // looking at that visible object for one provisional frame. This does not
    // turn either weak head or the detector into accepted control evidence.
    // Guard batches are consumed after the asynchronous visual result. Inspect
    // their previously confirmed state here; result.plan's current-frame
    // guard flag is populated later in process_frame().
    const bool prior_confirmed_guard = guard_config.suspected_detector_guard_enabled &&
        guard_stream_active_ &&
        guard_hits_ >= guard_config.suspected_detector_guard_required_hits &&
        last_guard_source_ms_ && timestamp_ms >= *last_guard_source_ms_ &&
        timestamp_ms - *last_guard_source_ms_ <=
            guard_config.detector_stale_ms +
                std::min<std::int64_t>(50, guard_config.motion_max_dt_ms) &&
        last_guard_candidate_bbox_ && last_guard_confidence_ &&
        *last_guard_confidence_ >= 0.60F &&
        result.visual_probe_nearest_bbox &&
        bbox_iou(*last_guard_candidate_bbox_,
                 *result.visual_probe_nearest_bbox) >= 0.35F;
    const bool ordinary_pair_scores =
        recent != result.observations.end() &&
        safe != result.observations.end() &&
        recent->metrics.raw_score >= 0.80F * guard_config.weak_score &&
        safe->metrics.raw_score >= guard_config.weak_score;
    const bool deep_pair_scores =
        recent != result.observations.end() &&
        safe != result.observations.end() &&
        result.visual_probe_nearest_bbox &&
        result.visual_probe_nearest_confidence &&
        *result.visual_probe_nearest_confidence >= 0.85F &&
        bbox_iou(recent->bbox, safe->bbox) >= 0.80F &&
        bbox_iou(*result.visual_probe_nearest_bbox, recent->bbox) >= 0.70F &&
        bbox_iou(*result.visual_probe_nearest_bbox, safe->bbox) >= 0.70F &&
        recent->metrics.raw_score >= 0.65F * guard_config.weak_score &&
        safe->metrics.raw_score >= 0.90F * guard_config.weak_score;
    result.visual_probe_weak_pair_presence = visual_pair_geometry &&
        (prior_confirmed_guard || prior_visual_crop_match) &&
        guard_config.suspected_tracklet_hold_enabled &&
        *result.visual_probe_nearest_confidence >= 0.80F &&
        (ordinary_pair_scores || deep_pair_scores) &&
        safe->metrics.raw_score >= recent->metrics.raw_score &&
        recent->metrics.psr >= guard_config.weak_psr &&
        safe->metrics.psr >= guard_config.weak_psr &&
        recent->metrics.apce >= guard_config.reliable_apce &&
        safe->metrics.apce >= guard_config.reliable_apce &&
        recent->metrics.peak_margin >= guard_config.weak_peak_margin &&
        safe->metrics.peak_margin >= guard_config.weak_peak_margin;
    result.visual_probe_pair_presence = strong_safe_presence ||
        result.visual_probe_weak_pair_presence ||
        result.visual_probe_decoded_pair_presence ||
        result.visual_raw_pair_crop_refreshed;
    // A detector miss or failed corroboration is inconclusive. Existing
    // observation and identity gates decide when the track must search.
    if (visual_target_corrob) {
      result.plan.suspected_detector_guard = true;
      result.plan.visual_probe_target_corrob = true;
    }
  }
  // Detector support that rescued a visible track must not keep protecting
  // it after the visual probe has failed to find nearby evidence twice in
  // consecutive SUSPECTED frames. Unprotected tracks keep the existing
  // uncertainty budget, since a detector miss alone is not proof of loss.
  if (visual_batch_valid) {
    guarded_visual_misses_ = visual_hit ? 0 : guarded_visual_misses_ + 1;
  } else {
    guarded_visual_misses_ = 0;
  }
  const auto verified_local_pair = [&](const std::vector<TrackerObservation>& observations,
                                       const BBox& crop) {
    const auto find_head = [&](TemplateKind kind) {
      return std::find_if(observations.begin(), observations.end(),
          [&](const TrackerObservation& observation) {
            return observation.template_kind == kind;
          });
    };
    const auto recent_head = find_head(TemplateKind::kRecent);
    const auto safe_head = find_head(TemplateKind::kSafe);
    if (recent_head == observations.end() || safe_head == observations.end() ||
        bbox_iou(recent_head->bbox, safe_head->bbox) < 0.5F ||
        bbox_iou(recent_head->bbox, crop) < 0.20F) return false;
    const float cx = crop.x + 0.5F * crop.width;
    const float cy = crop.y + 0.5F * crop.height;
    for (const auto* head : {&*recent_head, &*safe_head}) {
      const auto& metrics = head->metrics;
      const float distance = std::hypot(
          head->bbox.x + 0.5F * head->bbox.width - cx,
          head->bbox.y + 0.5F * head->bbox.height - cy) /
          std::sqrt(std::max(1.0F, crop.width * crop.height));
      if (distance > 0.45F ||
          metrics.raw_score < guard_config.reliable_score ||
          metrics.psr < guard_config.reliable_psr ||
          metrics.apce < guard_config.reliable_apce ||
          metrics.peak_margin < guard_config.reliable_peak_margin ||
          controller_.evaluate(*head, result.plan).quality != QualityLevel::kReliable) {
        return false;
      }
    }
    return true;
  };
  if (guard_config.visual_probe_tracker_recovery_enabled &&
      !controller_.recovery_probation_ && !controller_.recent_probation_ &&
      (!(guard_protection_active_ && guarded_visual_misses_ >= 2) ||
       continuous_pair)) {
    if (result.visual_local_crop_reused && pending_visual_hint_ &&
        verified_local_pair(result.observations,
                            pending_visual_hint_->bbox)) {
      result.visual_local_verified = true;
    }
    if (result.visual_local_verified) {
      result.plan.visual_local_verified = true;
      result.plan.visual_occlusion_search = false;
    } else if (result.visual_local_crop_reused) {
      // The detector hint changed the ordinary tracker search location. If
      // Recent and Safe do not verify it, keep their outputs for diagnostics
      // but do not let this speculative crop update tracking or control.
      result.visual_primary_observations = result.observations;
      result.observations.clear();
    }
  }
  if (guard_stream && !result.detector.request_submitted &&
      !result.plan.request_detector && result.detector.ready &&
      (!last_guard_request_ms_ ||
       timestamp_ms - *last_guard_request_ms_ >= guard_config.detector_interval_ms)) {
    BBox detector_center = result.plan.predicted_bbox;
    const auto recent_head = std::find_if(result.observations.begin(),
        result.observations.end(), [](const TrackerObservation& head) {
          return head.template_kind == TemplateKind::kRecent;
        });
    const auto safe_head = std::find_if(result.observations.begin(),
        result.observations.end(), [](const TrackerObservation& head) {
          return head.template_kind == TemplateKind::kSafe;
        });
    if (recent_head != result.observations.end() &&
        safe_head != result.observations.end() &&
        recent_head->decoded_bbox && safe_head->decoded_bbox &&
        reliable_head(*recent_head) && reliable_head(*safe_head) &&
        bbox_iou(*recent_head->decoded_bbox, *safe_head->decoded_bbox) >= 0.70F) {
      detector_center = *recent_head->decoded_bbox;
    }
    const DetectorRequest request{frame_id, timestamp_ms,
        detector_crop_roi(detector_center, image.width, image.height, detector_side),
        std::numeric_limits<std::size_t>::max(), 0,
        DetectorRequestPurpose::kSuspectedValidation};
    result.detector.request_frame_id = frame_id;
    result.detector.request_purpose = request.purpose;
    try {
      detector_.submit(image, request);
      next_identity.mark_requested(timestamp_ms);
      result.detector.request_submitted = true;
      last_guard_request_ms_ = timestamp_ms;
    } catch (const std::exception& error) {
      result.detector.error = error.what();
    }
  }
  // Poll ordinary detector work after the guard had a chance to submit.
  std::optional<DetectorBatch> detector_batch;
  if (prefetched_batch) {
    detector_batch = std::move(prefetched_batch);
  } else if (!visual_request_pending_ && detector_.available() &&
             result.detector.error.empty()) {
    try {
      detector_batch = detector_.poll();
    } catch (const std::exception& error) {
      result.detector.error = error.what();
    }
  }
  if (detector_batch) {
    result.detector.batch_received = true;
    result.detector.batch_frame_id = detector_batch->source_frame_id;
    result.detector.batch_purpose = detector_batch->purpose;
    result.detector.batch_age_ms = timestamp_ms - detector_batch->source_timestamp_ms;
    result.detector.raw_candidate_count = detector_batch->raw_candidate_count;
    result.detector.filtered_candidate_count = detector_batch->filtered_candidate_count;
    result.detector.timing = detector_batch->timing;
  }

  std::optional<DetectorBatch> recovery_batch;
  std::optional<DetectorBatch> display_batch;
  std::optional<DetectorBatch> guard_batch;
  if (detector_batch) {
    if (detector_batch->source_frame_id <= frame_id) {
      next_identity.ingest(*detector_batch, timestamp_ms);
      next_instance_guide.ingest(*detector_batch,timestamp_ms);
      result.instance_guide_update = next_instance_guide.reason();
    }
    if (detector_batch->purpose == DetectorRequestPurpose::kDisplayRefresh) {
      display_batch = detector_batch;
    } else if (detector_batch->purpose == DetectorRequestPurpose::kSearchRecovery) {
      recovery_batch = detector_batch;
    } else if (detector_batch->purpose == DetectorRequestPurpose::kSuspectedValidation) {
      guard_batch = detector_batch;
    }
  }
  // Display refresh uses the same full-frame, all-class detector output.
  // An already completed batch can corroborate a SUSPECTED track without
  // waiting for two more inference requests. It still passes every guard gate.
  // Also inspect a refresh on the frame that first becomes SUSPECTED. The
  // output-phase reset below discards its count if tracking remains normal;
  // otherwise it is the first independent hit, not lost to request timing.
  if (guard_config.suspected_detector_guard_enabled && guard_class &&
      !guard_batch && display_batch) {
    guard_batch = display_batch;
    result.guard_reused_display = true;
  }
  auto next_guard_hits = guard_hits_;
  auto next_guard_batch_frame_id = last_guard_batch_frame_id_;
  auto next_guard_source_ms = last_guard_source_ms_;
  auto next_guard_confirmation = pending_guard_confirmation_;
  auto next_guard_candidate_bbox = last_guard_candidate_bbox_;
  auto next_guard_confidence = last_guard_confidence_;
  const auto recent = std::find_if(result.observations.begin(),
      result.observations.end(), [](const TrackerObservation& observation) {
        return observation.template_kind == TemplateKind::kRecent;
      });
  const auto safe = std::find_if(result.observations.begin(),
      result.observations.end(), [](const TrackerObservation& observation) {
        return observation.template_kind == TemplateKind::kSafe;
      });
  const bool confirmed_raw_pair = [&] {
    if (!guard_config.detector_full_object_crop_enabled ||
        !guard_config.suspected_tracklet_hold_enabled ||
        result.plan.tracking_phase != TrackingPhase::kSuspected ||
        !result.suspected_detector_crop_applied ||
        !confirmed_suspected_detector_crop_ ||
        !confirmed_suspected_detector_ms_ ||
        timestamp_ms < *confirmed_suspected_detector_ms_ ||
        timestamp_ms - *confirmed_suspected_detector_ms_ >
            guard_config.detector_stale_ms ||
        recent == result.observations.end() ||
        safe == result.observations.end() ||
        !recent->decoded_bbox || !safe->decoded_bbox ||
        !guard_class || !result.detector.error.empty()) return false;
    const BBox& a = *recent->decoded_bbox;
    const BBox& b = *safe->decoded_bbox;
    const auto inside_frame = [&](const BBox& box) {
      return std::isfinite(box.x) && std::isfinite(box.y) &&
          std::isfinite(box.width) && std::isfinite(box.height) &&
          box.x >= 0.0F && box.y >= 0.0F &&
          box.width > 0.0F && box.height > 0.0F &&
          box.x + box.width <= image.width &&
          box.y + box.height <= image.height;
    };
    return inside_frame(a) && inside_frame(b) &&
        bbox_iou(a, b) >= 0.70F &&
        bbox_iou(a, *confirmed_suspected_detector_crop_) >= 0.50F &&
        bbox_iou(b, *confirmed_suspected_detector_crop_) >= 0.50F &&
        recent->metrics.raw_score >= guard_config.weak_score &&
        safe->metrics.raw_score >= guard_config.weak_score &&
        recent->metrics.psr >= guard_config.weak_psr &&
        safe->metrics.psr >= guard_config.weak_psr &&
        recent->metrics.apce >= guard_config.reliable_apce &&
        safe->metrics.apce >= guard_config.reliable_apce &&
        recent->metrics.peak_margin >= guard_config.weak_peak_margin &&
        safe->metrics.peak_margin >= guard_config.weak_peak_margin;
  }();
  const auto align_guard_box = [&](const BBox& detection, std::uint64_t source_frame)
      -> std::optional<BBox> {
    if (recent == result.observations.end() || source_frame > frame_id) return std::nullopt;
    if (source_frame == frame_id) return detection;
    auto source = std::find_if(guard_observations_.begin(), guard_observations_.end(),
        [&](const GuardObservation& observation) { return observation.frame_id == source_frame; });
    if (source == guard_observations_.end()) return std::nullopt;
    const BBox source_box = source->recent_bbox;
    auto previous = source++;
    const float minimum_overlap = guard_config.suspected_detector_guard_min_iou * 0.6F;
    for (; source != guard_observations_.end(); ++source) {
      if (source->frame_id != previous->frame_id + 1 ||
          bbox_iou(source->recent_bbox, previous->recent_bbox) < minimum_overlap) {
        return std::nullopt;
      }
      previous = source;
    }
    if (previous->frame_id + 1 != frame_id ||
        bbox_iou(previous->recent_bbox, recent->bbox) < minimum_overlap) return std::nullopt;
    BBox aligned = detection;
    aligned.x += recent->bbox.x + 0.5F * recent->bbox.width -
                 source_box.x - 0.5F * source_box.width;
    aligned.y += recent->bbox.y + 0.5F * recent->bbox.height -
                 source_box.y - 0.5F * source_box.height;
    return clip_bbox(aligned, image.width, image.height);
  };
  const DetectorCandidate* match = nullptr;
  if (guard_batch) {
    result.guard_batch_received = true;
    std::optional<BBox> source_recent;
    if (guard_batch->source_frame_id == frame_id &&
        recent != result.observations.end()) {
      source_recent = recent->bbox;
    } else {
      const auto source = std::find_if(guard_observations_.begin(),
          guard_observations_.end(), [&](const GuardObservation& observation) {
            return observation.frame_id == guard_batch->source_frame_id;
          });
      if (source != guard_observations_.end()) source_recent = source->recent_bbox;
    }
    const auto age = timestamp_ms - guard_batch->source_timestamp_ms;
    const bool fresh = guard_class && age >= 0 &&
        age <= guard_config.detector_stale_ms &&
        guard_batch->source_frame_id <= frame_id &&
        (!next_guard_batch_frame_id ||
         guard_batch->source_frame_id > *next_guard_batch_frame_id);
    int matches = 0;
    int raw_matches = 0;
    result.guard_batch_fresh = fresh;
    result.guard_source_observation_found = source_recent.has_value();
    if (fresh && source_recent && recent != result.observations.end()) {
      result.guard_trace_continuous =
          align_guard_box(*source_recent, guard_batch->source_frame_id).has_value();
      for (const auto& candidate : guard_batch->candidates) {
        const auto aligned = align_guard_box(candidate.bbox, guard_batch->source_frame_id);
        if (candidate.class_id == *result.target_class.target_class_id &&
            std::isfinite(candidate.confidence)) {
          const float source_iou = bbox_iou(candidate.bbox, *source_recent);
          if (!result.guard_best_source_iou || source_iou > *result.guard_best_source_iou) {
            result.guard_best_source_iou = source_iou;
            result.guard_best_current_iou = bbox_iou(candidate.bbox, recent->bbox);
            result.guard_best_aligned_iou = aligned
                ? std::optional<float>(bbox_iou(*aligned, recent->bbox)) : std::nullopt;
            result.guard_best_confidence = candidate.confidence;
          }
        }
        const float source_iou = bbox_iou(candidate.bbox, *source_recent);
        const float source_dx = candidate.bbox.x + 0.5F * candidate.bbox.width -
                                source_recent->x - 0.5F * source_recent->width;
        const float source_dy = candidate.bbox.y + 0.5F * candidate.bbox.height -
                                source_recent->y - 0.5F * source_recent->height;
        const float source_center = std::hypot(source_dx, source_dy) /
            std::sqrt(std::max(1.0F, source_recent->width * source_recent->height));
        const bool raw_match = confirmed_raw_pair &&
            guard_batch->source_frame_id <= frame_id &&
            frame_id - guard_batch->source_frame_id <= 2 &&
            candidate.class_id == *result.target_class.target_class_id &&
            std::isfinite(candidate.confidence) &&
            candidate.confidence >= 0.60F &&
            bbox_iou(candidate.bbox, *confirmed_suspected_detector_crop_) >= 0.35F &&
            bbox_iou(candidate.bbox, *recent->decoded_bbox) >= 0.50F &&
            bbox_iou(candidate.bbox, *safe->decoded_bbox) >= 0.50F;
        if (raw_match) ++raw_matches;
        if (candidate.class_id != *result.target_class.target_class_id ||
            !std::isfinite(candidate.confidence) ||
            candidate.confidence < guard_config.suspected_detector_guard_min_confidence ||
            (!raw_match && (source_iou < 0.15F || source_center > 0.45F ||
                            !aligned || bbox_iou(*aligned, recent->bbox) < 0.15F))) continue;
        match = &candidate;
        ++matches;
      }
    }
    next_guard_batch_frame_id = guard_batch->source_frame_id;
    result.guard_matching_candidates = matches;
    if (matches == 1) {
      if (guard_config.road3_vehicle_follow && growth_probe && result.guard_reused_display &&
          result.guard_trace_continuous && match->confidence >= .75F)
        result.vehicle_refresh = RuntimeFrameResult::OutlineSample{
            match->bbox, guard_batch->source_timestamp_ms};
      next_guard_hits = std::min(next_guard_hits + 1,
          guard_config.suspected_detector_guard_required_hits);
      next_guard_source_ms = guard_batch->source_timestamp_ms;
      next_guard_candidate_bbox = match->bbox;
      next_guard_confidence = match->confidence;
      if (guard_stream && next_guard_hits >= guard_config.suspected_detector_guard_required_hits) {
        next_guard_confirmation = GuardConfirmation{frame_id, timestamp_ms};
      } else {
        next_guard_confirmation.reset();
      }
    } else {
      next_guard_confirmation.reset();
      next_guard_hits = 0;
      next_guard_source_ms.reset();
      next_guard_candidate_bbox.reset();
      next_guard_confidence.reset();
    }
    result.raw_pair_detector_presence = confirmed_raw_pair &&
        result.guard_batch_fresh && matches == 1 && raw_matches == 1;
    if (result.raw_pair_detector_presence &&
        guard_batch->source_frame_id == frame_id && match &&
        match->confidence >= 0.75F && recent->decoded_bbox &&
        safe->decoded_bbox &&
        bbox_iou(*recent->decoded_bbox, *safe->decoded_bbox) >= 0.75F &&
        bbox_iou(match->bbox, *recent->decoded_bbox) >= 0.65F &&
        bbox_iou(match->bbox, *safe->decoded_bbox) >= 0.65F &&
        recent->decoded_bbox->width >= 1.4F * recent->bbox.width &&
        recent->decoded_bbox->height >= 1.4F * recent->bbox.height &&
        safe->decoded_bbox->width >= 1.4F * safe->bbox.width &&
        safe->decoded_bbox->height >= 1.4F * safe->bbox.height) {
      // The detector verifies identity and extent; only the two tracker
      // decoded boxes supply geometry if a later paired reanchor is accepted.
      const BBox& a = *recent->decoded_bbox;
      const BBox& b = *safe->decoded_bbox;
      result.plan.full_object_tracker_reanchor_bbox = clip_bbox(
          {0.5F * (a.x + b.x), 0.5F * (a.y + b.y),
           0.5F * (a.width + b.width), 0.5F * (a.height + b.height)},
          image.width, image.height);
    }
  }
  // A clipped NanoTrack box and an unpadded detector box both measure
  // the visible fragment. Compare those, not the internally bounded size.
  // This evidence never counts as a recovery hit or changes the crop.
  std::optional<VisualSearchHint> edge_support;
  if (guard_class && recent != result.observations.end() &&
      recent->edge_clip && recent->edge_clip->prior_truncated && recent->decoded_bbox &&
      result.plan.tracking_phase == TrackingPhase::kTracking && result.detector.error.empty()) {
    using Support = TrackerObservation::EdgeClip::Support;
    const auto& visible = *recent->decoded_bbox;
    const float minimum = guard_config.suspected_detector_guard_min_iou;
    if (guard_batch && result.guard_batch_fresh && guard_batch->source_frame_id == frame_id &&
        guard_batch->source_timestamp_ms == timestamp_ms) {
      const DetectorCandidate* unique = nullptr;
      for (const auto& candidate : guard_batch->candidates) {
        if (candidate.class_id != *result.target_class.target_class_id ||
            !std::isfinite(candidate.confidence) ||
            !(bbox_iou(candidate.bbox, visible) >= minimum)) continue;
        if (unique) {
          unique = nullptr;
          break;
        }
        unique = &candidate;
      }
      if (unique) {
        const float floor = guard_config.suspected_detector_guard_min_confidence;
        if (unique->confidence < floor) {
          recent->edge_clip->support = Support::kWeak;
        } else if (result.guard_matching_candidates == 1 && unique == match &&
                   unique->confidence >= std::max(0.5F, floor)) {
          edge_support = VisualSearchHint{unique->bbox, frame_id, timestamp_ms};
        }
      }
    } else if (!guard_batch && !guard_observations_.empty()) {
      const auto& last = guard_observations_.back();
      if (last.frame_id + 1 == frame_id && last.edge_support) {
        const auto& hint = *last.edge_support;
        const auto age = timestamp_ms - hint.source_timestamp_ms;
        if (age > 0 && age < guard_config.detector_interval_ms &&
            age <= guard_config.detector_stale_ms && bbox_iou(hint.bbox, visible) >= minimum)
          edge_support = hint;
      }
    }
    if (edge_support) recent->edge_clip->support = Support::kStrong;
  }
  if (!guard_batch) result.raw_pair_detector_presence = confirmed_raw_pair;
  const auto current_guard_box = next_guard_candidate_bbox && next_guard_batch_frame_id
      ? align_guard_box(*next_guard_candidate_bbox, *next_guard_batch_frame_id) : std::nullopt;
  std::optional<float> guard_source_iou;
  if (next_guard_candidate_bbox && next_guard_batch_frame_id) {
    const auto source = std::find_if(guard_observations_.begin(), guard_observations_.end(),
        [&](const GuardObservation& observation) {
          return observation.frame_id == *next_guard_batch_frame_id;
        });
    if (source != guard_observations_.end())
      guard_source_iou = bbox_iou(*next_guard_candidate_bbox, source->recent_bbox);
  }
  if (!guard_source_iou && result.guard_matching_candidates == 1)
    guard_source_iou = result.guard_best_source_iou;
  const bool guard_source_fresh = next_guard_source_ms &&
      timestamp_ms >= *next_guard_source_ms &&
      timestamp_ms - *next_guard_source_ms <= guard_config.detector_stale_ms;
  // A completed detector batch can age past the ordinary freshness limit one
  // frame before its asynchronous successor arrives. Carry only an already
  // confirmed, unambiguous hit through that short gap when both independent
  // tracker heads still cover the same object. The bridge is provisional and
  // does not extend the lifetime of detector candidates used for recovery.
  const bool guard_short_gap_bridge = [&] {
    if (!guard_config.suspected_tracklet_hold_enabled || !guard_stream ||
        guard_batch || !result.detector.error.empty() ||
        result.plan.tracking_phase != TrackingPhase::kSuspected ||
        next_guard_hits < guard_config.suspected_detector_guard_required_hits ||
        !next_guard_source_ms || !next_guard_confidence ||
        *next_guard_confidence < 0.60F || !guard_source_iou ||
        *guard_source_iou < guard_config.suspected_detector_guard_min_iou ||
        !current_guard_box || recent == result.observations.end() ||
        safe == result.observations.end()) return false;
    const auto age = timestamp_ms - *next_guard_source_ms;
    if (age <= guard_config.detector_stale_ms ||
        age > guard_config.detector_stale_ms +
            std::min<std::int64_t>(50, guard_config.motion_max_dt_ms)) return false;
    const auto& recent_metrics = recent->metrics;
    const auto& safe_metrics = safe->metrics;
    return bbox_iou(recent->bbox, safe->bbox) >= 0.70F &&
        bbox_iou(*current_guard_box, recent->bbox) >= 0.50F &&
        bbox_iou(*current_guard_box, safe->bbox) >= 0.50F &&
        // A just-confirmed detector trace and a strong frozen Safe response
        // can carry one deeper Recent score dip across the async gap. Keep
        // both heads' response shapes and spatial agreement mandatory.
        recent_metrics.raw_score >= 0.65F * guard_config.weak_score &&
        safe_metrics.raw_score >= 0.85F * guard_config.reliable_score &&
        recent_metrics.psr >= guard_config.weak_psr &&
        safe_metrics.psr >= guard_config.weak_psr &&
        recent_metrics.apce >= guard_config.reliable_apce &&
        safe_metrics.apce >= guard_config.reliable_apce &&
        recent_metrics.peak_margin >= guard_config.weak_peak_margin &&
        safe_metrics.peak_margin >= guard_config.weak_peak_margin;
  }();
  result.guard_short_gap_bridge = guard_short_gap_bridge;
  // Independently received fresh confirmations can arrive on a weak
  // tracker frame. Preserve that unconsumed decision for the immediately
  // following frame only; the source batch itself is never made fresh again.
  // A new miss/ambiguity above clears it, and trace/quality gates still apply.
  const bool pending_guard_frame = next_guard_confirmation &&
      frame_id > next_guard_confirmation->frame_id &&
      frame_id - next_guard_confirmation->frame_id == 1 &&
      timestamp_ms > next_guard_confirmation->timestamp_ms &&
      timestamp_ms - next_guard_confirmation->timestamp_ms <=
          std::min(guard_config.detector_stale_ms, guard_config.motion_max_dt_ms);
  // During the extra post-hold check, one detector hit alone must not
  // demote an already resumed tracker back to SUSPECTED.
  const bool appearance_follow_up = appearance_hold_ms_ &&
      previous_output_phase_ == TrackingPhase::kTracking &&
      result.plan.tracking_phase == TrackingPhase::kTracking;
  if (guard_stream && !appearance_follow_up &&
      recent != result.observations.end() && next_guard_hits == 1 &&
      guard_source_fresh && current_guard_box && guard_source_iou &&
      *guard_source_iou >= guard_config.suspected_detector_guard_min_iou &&
      bbox_iou(*current_guard_box, recent->bbox) >=
          guard_config.suspected_detector_guard_min_iou * 0.6F) {
    result.plan.suspected_detector_pending = true;
  }
  if (guard_stream && recent != result.observations.end() &&
      next_guard_hits >= guard_config.suspected_detector_guard_required_hits &&
      next_guard_candidate_bbox &&
      (guard_source_fresh || pending_guard_frame || guard_short_gap_bridge) &&
      current_guard_box && bbox_iou(*current_guard_box, recent->bbox) >= 0.15F) {
    result.plan.suspected_detector_presence = true;
    result.plan.suspected_detector_guard = guard_source_iou &&
        *guard_source_iou >= guard_config.suspected_detector_guard_min_iou &&
        bbox_iou(*current_guard_box, recent->bbox) >=
            guard_config.suspected_detector_guard_min_iou * 0.6F;
    result.guard_confirmation_continued = !guard_source_fresh && pending_guard_frame;
  }
  // The accepted internal scale can lag far behind a receding car. A
  // detector crop already confirmed by two independent batches may still
  // agree with both decoded tracker heads after the large internal box fails
  // the ordinary overlap gate. Treat that three-way agreement as presence
  // for this frame only; neither the detector crop nor the decoded boxes are
  // accepted here as control or trusted geometry.
  if (result.raw_pair_detector_presence)
    result.plan.suspected_detector_presence = true;
  const bool scale_pair = vehicle_scale && guard_stream && guard_source_fresh &&
      next_guard_hits >= std::max(2, guard_config.suspected_detector_guard_required_hits) &&
      next_guard_confidence && *next_guard_confidence >= .75F &&
      result.detector.error.empty() && current_guard_box &&
      recent != result.observations.end() && recent->decoded_bbox &&
      (guard_batch ? pending_suspected_detector_ms_ && pending_suspected_detector_crop_ &&
          guard_batch->source_timestamp_ms > *pending_suspected_detector_ms_ &&
          guard_batch->source_timestamp_ms - *pending_suspected_detector_ms_ <= guard_config.detector_stale_ms &&
          bbox_iou(*next_guard_candidate_bbox, *pending_suspected_detector_crop_) >= .35F
       : confirmed_suspected_detector_ms_ && next_guard_source_ms == confirmed_suspected_detector_ms_);
  result.plan.vehicle_shrink_supported = scale_pair &&
      bbox_iou(*current_guard_box, *recent->decoded_bbox) >= .55F;
  if (guard_config.road3_vehicle_resume_fit && result.plan.vehicle_shrink_supported)
    result.vehicle_shrink_outline = current_guard_box;
  if (guard_stream && guard_source_fresh &&
      next_guard_hits >= guard_config.suspected_detector_guard_required_hits &&
      result.guard_matching_candidates == 1 &&
      next_guard_candidate_bbox && next_guard_confidence &&
      *next_guard_confidence >= 0.75F &&
      recent != result.observations.end() && safe != result.observations.end() &&
      recent->decoded_bbox && safe->decoded_bbox &&
      reliable_head(*recent) && reliable_head(*safe)) {
    const BBox& a = *recent->decoded_bbox;
    const BBox& b = *safe->decoded_bbox;
    const BBox& detection = *next_guard_candidate_bbox;
    const BBox& trusted = controller_.current_bbox();
    if (bbox_iou(a, b) >= 0.80F &&
        bbox_iou(a, detection) >= 0.60F &&
        bbox_iou(b, detection) >= 0.60F &&
        trusted.width >= 1.20F * a.width &&
        trusted.height >= 1.20F * a.height &&
        a.width > 0.0F && a.height > 0.0F &&
        b.width > 0.0F && b.height > 0.0F) {
      result.plan.detector_pair_shrink_reanchor_bbox = clip_bbox(
          {0.5F * (a.x + b.x), 0.5F * (a.y + b.y),
           0.5F * (a.width + b.width), 0.5F * (a.height + b.height)},
          image.width, image.height);
      result.plan.detector_pair_display_bbox = detection;
    }
  }
  if (controller_.recovery_probation_ && result.guard_reused_display &&
      guard_batch && result.guard_batch_fresh &&
      result.guard_source_observation_found && result.guard_trace_continuous &&
      result.guard_matching_candidates == 1 &&
      next_guard_candidate_bbox && next_guard_confidence &&
      *next_guard_confidence >= 0.80F && result.detector.error.empty() &&
      recent != result.observations.end()) {
    const auto staged = std::find_if(result.observations.begin(),
        result.observations.end(), [](const TrackerObservation& observation) {
          return observation.template_kind == TemplateKind::kStaged;
        });
    if (staged != result.observations.end() && reliable_head(*staged) &&
        bbox_iou(recent->bbox, staged->bbox) >= 0.70F &&
        bbox_iou(*next_guard_candidate_bbox, recent->bbox) >= 0.50F &&
        bbox_iou(*next_guard_candidate_bbox, staged->bbox) >= 0.50F) {
      result.plan.recovery_probation_detector_source_frame_id =
          guard_batch->source_frame_id;
    }
  }
  result.suspected_detector_guard_hits = next_guard_hits;
  result.suspected_detector_guard_confidence = next_guard_confidence;
  if (controller_.config().detector_full_object_crop_enabled &&
      result.full_object_crop_applied && result.full_object_crop_proposal &&
      result.plan.tracking_phase == TrackingPhase::kTracking &&
      recent != result.observations.end() && recent->decoded_bbox &&
      reliable_head(*recent)) {
    const auto safe = std::find_if(result.observations.begin(),
        result.observations.end(), [](const TrackerObservation& observation) {
          return observation.template_kind == TemplateKind::kSafe;
        });
    if (safe != result.observations.end() && safe->decoded_bbox &&
        reliable_head(*safe) &&
        bbox_iou(recent->bbox, safe->bbox) >= 0.70F &&
        bbox_iou(*recent->decoded_bbox, *safe->decoded_bbox) >= 0.75F &&
        bbox_iou(*recent->decoded_bbox,
                 *result.full_object_crop_proposal) >= 0.55F &&
        bbox_iou(*safe->decoded_bbox,
                 *result.full_object_crop_proposal) >= 0.55F &&
        recent->decoded_bbox->width >= 1.4F * recent->bbox.width &&
        recent->decoded_bbox->height >= 1.4F * recent->bbox.height &&
        safe->decoded_bbox->width >= 1.4F * safe->bbox.width &&
        safe->decoded_bbox->height >= 1.4F * safe->bbox.height) {
      const auto& a = *recent->decoded_bbox;
      const auto& b = *safe->decoded_bbox;
      result.plan.full_object_tracker_reanchor_bbox = clip_bbox(
          {0.5F * (a.x + b.x), 0.5F * (a.y + b.y),
           0.5F * (a.width + b.width), 0.5F * (a.height + b.height)},
          image.width, image.height);
    }
  }
  // The finish call updates bounded tracking state in place. Keep its input
  // state until every fallible tracker callback has completed. The controller
  // already holds the pre-prediction checkpoint for the open frame.
  application_checkpoint.emplace(controller_);
  auto recovery_observations = result.observations;
  if (result.template_heads.excluded_search_token) {
    const auto token = *result.template_heads.excluded_search_token;
    recovery_observations.erase(std::remove_if(recovery_observations.begin(),
        recovery_observations.end(), [token](const TrackerObservation& observation) {
          return observation.search_token == token;
        }), recovery_observations.end());
  }
  if (previous_output_phase_ == TrackingPhase::kSearching) {
    recovery_observations.erase(std::remove_if(recovery_observations.begin(),
        recovery_observations.end(), [&](const TrackerObservation& observation) {
          return next_identity.foreign_track(observation.bbox, timestamp_ms).has_value();
        }), recovery_observations.end());
    result.identity_excluded_observations = result.observations.size() - recovery_observations.size();
    if (recovery_batch) {
      auto& candidates = recovery_batch->candidates;
      const auto count = candidates.size();
      candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
          [&](const DetectorCandidate& candidate) {
            return next_identity.foreign_track(candidate.bbox,
                recovery_batch->source_timestamp_ms).has_value();
          }), candidates.end());
      result.identity_excluded_detections = count - candidates.size();
    }
  }
  if (patch) {
    if (recent != result.observations.end() &&
        (!controller_.loss_start_ms_ || guard_config.road3_vehicle_stationary_guard))
      patch->check_departure(image, recent->decoded_bbox.value_or(recent->bbox), timestamp_ms);
    result.plan.vehicle_stationary_hidden = patch->stationary_hidden();
    result.plan.vehicle_patch_hidden = patch->contrast_loss();
    result.plan.vehicle_appearance_mismatch = result.plan.vehicle_hidden();
  }
  if (monitor_vehicle && !discontinuity && recent != result.observations.end()) {
    const auto& raw = recent->decoded_bbox.value_or(recent->bbox);
    const auto contradicts = [&](const BBox& box) {
      return vehicle_colors_.contradicts(image, box, timestamp_ms);
    };
    result.plan.vehicle_appearance_mismatch = result.plan.vehicle_hidden() ||
        contradicts(raw) ||
        (result.patch_crop && controller_.loss_start_ms_ &&
         bbox_iou(recent->bbox, *result.patch_crop) < .40F);
    // A delayed box lives in the request frame. Test both its original
    // position and the motion-compensated one. A single compatible sample
    // leaves ordinary class, geometry and verification gates in charge.
    if (recovery_batch && controller_.loss_start_ms_ &&
        controller_.last_detector_request_frame_ == recovery_batch->source_frame_id &&
        controller_.last_detector_request_ms_ == recovery_batch->source_timestamp_ms &&
        controller_.last_detector_request_motion_bbox_ &&
        timestamp_ms >= recovery_batch->source_timestamp_ms &&
        timestamp_ms - recovery_batch->source_timestamp_ms <= guard_config.detector_stale_ms) {
      const auto& before = *controller_.last_detector_request_motion_bbox_;
      const auto& now = result.plan.motion_predicted_bbox;
      auto& candidates = recovery_batch->candidates;
      const auto count = candidates.size();
      candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
          [&](const DetectorCandidate& c) {
            if (c.class_id != result.target_class.target_class_id || !contradicts(c.bbox))
              return false;
            BBox projected = c.bbox;
            projected.x += now.x - before.x + .5F * (now.width - before.width);
            projected.y += now.y - before.y + .5F * (now.height - before.height);
            return contradicts(projected);
          }), candidates.end());
      if (use_contrast &&
          controller_.detector_eligibility_generation_ == recovery_batch->generation &&
          controller_.last_consumed_detector_frame_ != recovery_batch->source_frame_id) {
        // Check uniqueness before removing opposite-contrast detections.
        consider_contrast(*recovery_batch);
        const auto before_contrast = candidates.size();
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
            [&](const DetectorCandidate& c) {
              return c.class_id == 2 &&
                  contrast.contradicts(image, c.bbox, before, now, timestamp_ms);
            }), candidates.end());
        result.contrast_excluded = before_contrast - candidates.size();
      }
      result.vehicle_color_excluded = count - candidates.size();
    }
  }
  const bool guarded_unknown = guard_config.guarded_visual_tracking_enabled &&
      guard_config.unknown_response_grace_ms > 0 &&
      result.target_class.status == TargetClassStatus::kUnknown;
  // An unclassified target cannot use vehicle identity checks or a
  // class-matched detector. During a long loss, a persistent colour
  // disappearing from both heads may veto a background-only recovery.
  const bool monitor_unknown_color = guarded_unknown && guard_config.passage_profile_enabled();
  if (guarded_unknown && result.template_heads.safe_reused_recent &&
      recent != result.observations.end() && unknown_history_count_ >= 3 &&
      (controller_.unknown_grace_since_ms_ || controller_.loss_start_ms_)) {
    const auto sample = sample_appearance(image, recent->bbox);
    const bool prolonged = controller_.unaccepted_since_ms_ &&
        timestamp_ms - *controller_.unaccepted_since_ms_ >= guard_config.unknown_response_grace_ms;
    result.plan.unknown_appearance_mismatch = sample && contradicts_history(*sample, prolonged);
  }
  if (monitor_unknown_color && !discontinuity && controller_.loss_start_ms_ &&
      (timestamp_ms - *controller_.loss_start_ms_ >= guard_config.unknown_response_grace_ms ||
       (guard_config.road3_vehicle_body_seed && result.plan.unclassified_long_roi &&
        init.original_roi.width > 2.5F * init.original_roi.height &&
        controller_.following_passage(result.plan, 1000))) &&
      recent != result.observations.end() &&
      vehicle_colors_.contradicts(image, recent->bbox, timestamp_ms, true) &&
      (result.template_heads.safe_reused_recent ||
       (safe != result.observations.end() &&
        vehicle_colors_.contradicts(image, safe->bbox, timestamp_ms, true))))
    result.plan.unknown_appearance_mismatch = true;
  if (guard_config.road3_vehicle_resume_fit && controller_.recovery_probation_)
    result.plan.vehicle_trial_veto = result.guard_matching_candidates > 1 ||
                                     !result.detector.error.empty();
  result.output =
      controller_.finish_frame(result.plan, recovery_observations, recovery_batch);
  result.detector_verified_scale_applied =
      std::string_view(result.output.motion_gate_reason) ==
      "DETECTOR_VERIFIED_SCALE";
  if (result.detector_verified_scale_applied) {
    last_detector_scale_source_ms_ = confirmed_tracking_size_source_ms_;
    last_detector_scale_applied_ms_ = timestamp_ms;
  }
  result.full_object_tracker_reanchored =
      result.output.accepted && result.plan.full_object_tracker_reanchor_bbox &&
      (std::string_view(result.output.motion_gate_reason) ==
           "FULL_OBJECT_TRACKER_REANCHOR" ||
       std::string_view(result.output.motion_gate_reason) ==
           "SUSPECTED_PAIRED_FULL_OBJECT_REANCHOR");
  result.suspected_detector_guard_applied =
      result.plan.suspected_detector_guard && result.output.accepted;
  if (result.plan.visual_occlusion_search &&
      result.output.tracking_phase == TrackingPhase::kSearching) {
    result.output.state_change_reason = "VISUAL_OCCLUSION_SEARCH";
  }
  const auto& transition = result.output.template_transition;
  const bool recovery_prepare = transition && transition->recovery &&
      transition->action == TemplateAction::kStageRecent;
  if (result.output.accepted) {
    bbox_restore = application_checkpoint->current_bbox();
    if (!recovery_prepare)
      tracker_.commit_bbox(vehicle_end_.local_box(result.output.tracking_bbox));
  }
  if (transition) {
    const auto applied = apply_template_transition(image, *transition);
    if (transition->recovery &&
        ((transition->action == TemplateAction::kRollbackRecent &&
          !(transition->retain_recent && applied == TemplateTransitionResult::kApplied)) ||
         (transition->action == TemplateAction::kCommitRecent &&
          applied == TemplateTransitionResult::kTrackerRejected))) {
      const auto rejected = *transition;
      if (!controller_.resolve_template_transition(rejected.transaction_id,
                                                   applied == TemplateTransitionResult::kApplied)) {
        throw std::logic_error("template transition acknowledgement did not match its request");
      }
      const char* reason = result.output.template_transition_reason;
      rollback_application(std::nullopt);
      tracker_.restore_bbox(vehicle_end_.local_box(controller_.current_bbox()));
      if (next_recovery_end) {
        next_end = *next_recovery_end;
        next_recovery_end.reset();
      }
      if (next_recovery_camera) {
        next_camera_motion = std::move(*next_recovery_camera);
        next_recovery_camera.reset();
      }
      const auto restored_hint = next_camera_motion.prediction(image.width, image.height);
      result.recovery_state_restored = true;
      // Evaluate an observation-free frame from the last trusted motion state.
      // This advances the timestamp once and rechecks search authorization.
      auto search = controller_.begin_frame(frame_id, timestamp_ms, false, restored_hint);
      if (guard_config.road3_vehicle_exit_guard) {
        search.unclassified_long_roi = result.plan.unclassified_long_roi;
        search.vehicle_camera_input = result.plan.vehicle_camera_input;
        search.vehicle_history_interrupted = result.plan.vehicle_history_interrupted;
      }
      result.recovery_rollback_camera_applied = search.camera_motion_applied;
      result.camera_unclipped_bbox = search.camera_motion_applied && restored_hint
          ? restored_hint->unclipped_bbox : std::nullopt;
      result.output = controller_.finish_frame(search, {}, std::nullopt);
      result.output.template_action = rejected.action;
      result.output.template_transition = rejected;
      result.output.template_transition_result = applied;
      result.output.template_transition_applied = applied == TemplateTransitionResult::kApplied;
      result.output.template_transition_reason = reason;
      result.output.state_change_reason = "RECOVERY_STATE_RESTORED";
      result.output.recovery_reason = rejected.action == TemplateAction::kCommitRecent
          ? "RECOVERY_COMMIT_REJECTED" : "RECOVERY_PROBATION_REJECTED";
    } else if (!controller_.publish_template_transition(result.output, applied)) {
      throw std::logic_error("template transition acknowledgement did not match its request");
    }
  }
  if (recovery_prepare && result.output.template_transition_applied) {
    next_recovery_camera = next_camera_motion;
    if (vehicle_end_.enabled()) next_recovery_end = vehicle_end_;
  }
  if (transition && transition->recovery &&
      (transition->action == TemplateAction::kCommitRecent || transition->retain_recent) &&
      result.output.template_transition_applied) {
    next_recovery_camera.reset();
    next_recovery_end.reset();
  }
  if (display_batch) {
    adaptive_display_.ingest(*display_batch, result.output, result.target_class);
  }
  // The guard detector already ran on this frame. Once its unique candidate
  // has independently confirmed the accepted tracker, reuse that result for
  // display even while guard requests suppress separate display refreshes.
  if (guard_batch && result.guard_batch_fresh &&
      guard_batch->source_frame_id == frame_id &&
      guard_batch->purpose == DetectorRequestPurpose::kSuspectedValidation &&
      result.guard_matching_candidates == 1 &&
      result.suspected_detector_guard_applied &&
      result.suspected_detector_guard_hits >=
          guard_config.suspected_detector_guard_required_hits &&
      next_guard_candidate_bbox && next_guard_confidence &&
      *next_guard_confidence >= 0.75F) {
    const bool snap = result.plan.tracking_phase == TrackingPhase::kSuspected &&
        result.output.tracking_phase == TrackingPhase::kTracking;
    const bool aligned = bbox_iou(*next_guard_candidate_bbox,
                                  result.output.tracking_bbox) >= 0.60F ||
        (snap && result.guard_best_current_iou &&
         *result.guard_best_current_iou >= 0.60F);
    if (aligned && adaptive_display_.ingest_confirmed_guard(
            *next_guard_candidate_bbox, result.output, snap)) {
      result.display_guard_candidate_bbox = *next_guard_candidate_bbox;
      result.display_guard_reanchored = snap;
    }
  }
  if (std::string_view(result.output.motion_gate_reason) ==
          "DETECTOR_PAIR_SHRINK_REANCHOR" &&
      result.plan.detector_pair_display_bbox) {
    adaptive_display_.reanchor_to_detector(
        *result.plan.detector_pair_display_bbox, result.output.tracking_bbox);
  }
  const bool appearance_resumed = appearance_hold_ms_ &&
      previous_output_phase_ == TrackingPhase::kSuspected &&
      timestamp_ms - *appearance_hold_ms_ <= guard_config.motion_max_dt_ms &&
      result.output.tracking_phase == TrackingPhase::kTracking &&
      result.output.accepted && !result.output.reacquired &&
      result.output.selected_template == TemplateKind::kRecent &&
      result.output.quality == QualityLevel::kReliable &&
      recent != result.observations.end() && !recent->appearance_unconfirmed;
  result.output.display_bbox = adaptive_display_.update(
      result.output, result.target_class, result.adaptive_display, &image, appearance_resumed,
      recent == result.observations.end() ? nullptr : &*recent);
  const bool reliable_edge = recent != result.observations.end() && recent->edge_clip &&
      result.output.accepted && !result.output.reacquired &&
      result.output.quality == QualityLevel::kReliable &&
      result.output.selected_template == TemplateKind::kRecent &&
      result.output.tracking_phase == TrackingPhase::kTracking;
  if (reliable_edge && controller_.config().adaptive_display_enabled) {
    result.output.display_bbox = limit_clipped_display(
        result.output.display_bbox, *recent->edge_clip, FrameSize{image.width, image.height});
  }
  result.output.bbox = result.output.display_bbox;
  // Only use the ordinary unique tracking-size candidate. A rejection,
  // an interrupted track or an invalid source revokes this independent pair.
  const bool width_support = monitor_vehicle && guard_config.road3_vehicle_extent_motion &&
      !discontinuity && result.detector.error.empty() && detector_.available() &&
      result.output.accepted && result.output.observation_valid && !result.output.reacquired &&
      result.output.accepted_observation_path == AcceptedObservationPath::kDirect &&
      result.output.tracking_phase == TrackingPhase::kTracking &&
      result.output.quality == QualityLevel::kReliable &&
      result.output.selected_template == TemplateKind::kRecent &&
      !controller_.recovery_probation_ && !controller_.recent_probation_ &&
      !result.plan.vehicle_appearance_mismatch;
  if (!width_support || (display_batch && (display_batch->source_frame_id > frame_id ||
      (last_tracking_size_batch_frame_id_ &&
       display_batch->source_frame_id <= *last_tracking_size_batch_frame_id_))))
    vehicle_width_ = {};
  // Reuse the periodic detector batch, but arbitrate tracking size separately
  // from the display envelope. Two unique, consistent full-object detections
  // can adjust the published size; NanoTrack still owns the center and crop.
  if (!result.output.accepted || result.output.reacquired ||
      result.output.tracking_phase != TrackingPhase::kTracking) {
    pending_tracking_size_candidate_.reset();
    tracking_size_candidate_hits_ = 0;
    confirmed_tracking_size_candidate_.reset();
    confirmed_tracking_size_source_ms_.reset();
  } else if (display_batch &&
             (!last_tracking_size_batch_frame_id_ ||
              display_batch->source_frame_id > *last_tracking_size_batch_frame_id_)) {
    last_tracking_size_batch_frame_id_ = display_batch->source_frame_id;
    const auto age_ms = timestamp_ms - display_batch->source_timestamp_ms;
    const auto size_detection =
        result.output.selected_template == TemplateKind::kRecent &&
        result.output.quality == QualityLevel::kReliable && age_ms >= 0 &&
        age_ms <= controller_.config().detector_stale_ms
        ? select_tracking_size_candidate(*display_batch,
            result.output.tracking_bbox, result.target_class.target_class_id,
            controller_.config()) : std::nullopt;
    const auto candidate = size_detection ? std::optional<BBox>(size_detection->bbox) : std::nullopt;
    if (width_support && display_batch->source_frame_id <= frame_id) {
      const auto time = display_batch->source_timestamp_ms;
      const bool known = display_batch->source_frame_id == frame_id ? time == timestamp_ms :
          std::any_of(guard_observations_.begin(), guard_observations_.end(), [&](const auto& p) {
            return p.frame_id == display_batch->source_frame_id && p.timestamp_ms == time;
          });
      const bool strong = known && size_detection && size_detection->confidence >= .75F &&
          size_detection->confidence <= 1.F;
      vehicle_width_.observe(timestamp_ms, time, guard_config.detector_stale_ms,
                             strong ? candidate : std::nullopt,
                             result.plan.motion_velocity_x, result.plan.motion_velocity_y);
    }
    if (candidate) {
      tracking_size_candidate_hits_ = pending_tracking_size_candidate_ &&
          bbox_iou(*pending_tracking_size_candidate_, *candidate) >=
              controller_.config().detector_confirmation_iou
          ? std::min(tracking_size_candidate_hits_ + 1,
              controller_.config().confirmation_required) : 1;
      pending_tracking_size_candidate_ = candidate;
      if (tracking_size_candidate_hits_ >=
          controller_.config().confirmation_required) {
        confirmed_tracking_size_candidate_ = candidate;
        confirmed_tracking_size_source_ms_ = display_batch->source_timestamp_ms;
        result.detector_tracking_size_confirmed = true;
      }
    } else {
      pending_tracking_size_candidate_.reset();
      tracking_size_candidate_hits_ = 0;
    }
  }
  // Keep full-object crop evidence separate from the visual display box and
  // from the stricter tracking-size gate. A tracker patch fully inside the
  // same detected object can be much smaller and off-center as the object
  // approaches the camera. Two unique detector batches may only redirect the
  // next NanoTrack inference crop; they never supply an accepted observation.
  if (guard_config.detector_full_object_crop_enabled || vehicle_scale) {
    if ((vehicle_scale && !growth_probe) ||
        !result.output.accepted || result.output.reacquired ||
        result.output.tracking_phase != TrackingPhase::kTracking ||
        result.output.selected_template != TemplateKind::kRecent) {
      pending_full_object_crop_.reset();
      pending_full_object_crop_ms_.reset();
      full_object_crop_hits_ = 0;
      confirmed_full_object_crop_.reset();
    } else if (display_batch && result.target_class.target_class_id &&
               (result.output.quality == QualityLevel::kReliable ||
                result.output.quality == QualityLevel::kWeak) &&
               (!last_full_object_crop_batch_frame_id_ ||
                display_batch->source_frame_id >
                    *last_full_object_crop_batch_frame_id_)) {
      last_full_object_crop_batch_frame_id_ = display_batch->source_frame_id;
      const auto age = timestamp_ms - display_batch->source_timestamp_ms;
      std::optional<BBox> unique;
      bool ambiguous = false;
      std::optional<BBox> source_box;
      if (display_batch->source_frame_id == frame_id &&
          recent != result.observations.end()) {
        source_box = recent->bbox;
      } else {
        const auto source = std::find_if(guard_observations_.begin(),
            guard_observations_.end(), [&](const GuardObservation& observation) {
              return observation.frame_id == display_batch->source_frame_id;
            });
        if (source != guard_observations_.end()) source_box = source->recent_bbox;
      }
      if (source_box && recent != result.observations.end() &&
          age >= 0 && age <= controller_.config().detector_stale_ms) {
        const float source_cx = source_box->x + 0.5F * source_box->width;
        const float source_cy = source_box->y + 0.5F * source_box->height;
        for (const auto& candidate : display_batch->candidates) {
          const auto& box = candidate.bbox;
          if (candidate.class_id != *result.target_class.target_class_id ||
              !std::isfinite(candidate.confidence) ||
              candidate.confidence < (vehicle_scale ? .75F : .60F) ||
              !std::isfinite(box.x) || !std::isfinite(box.y) ||
              !std::isfinite(box.width) || !std::isfinite(box.height) ||
              box.width <= 0.0F || box.height <= 0.0F ||
              box.width < (vehicle_scale ? 1.2F : 1.3F) * source_box->width ||
              box.height < (vehicle_scale ? 1.2F : 1.3F) * source_box->height ||
              source_cx < box.x || source_cx > box.x + box.width ||
              source_cy < box.y || source_cy > box.y + box.height ||
              bbox_iou(*source_box, box) < 0.15F) continue;
          const auto aligned = align_guard_box(box, display_batch->source_frame_id);
          if (!aligned ||
              bbox_iou(*aligned, result.output.tracking_bbox) < 0.12F) continue;
          if (unique) { ambiguous = true; break; }
          unique = *aligned;
        }
      }
      // A rejected batch must revoke old vehicle crop support. Time both
      // checks from acquisition so asynchronous delivery adds no lifetime.
      if (vehicle_scale) confirmed_full_object_crop_.reset();
      if (!unique || ambiguous) {
        pending_full_object_crop_.reset();
        pending_full_object_crop_ms_.reset();
        full_object_crop_hits_ = 0;
      } else {
        const auto source_ms = vehicle_scale ? display_batch->source_timestamp_ms : timestamp_ms;
        // Refresh cadence can be slower than transport, especially when the
        // display is stable. Only the new, fresh box supplies crop geometry.
        const auto pair_ms = guard_config.road3_vehicle_scale_transition
            ? std::max(guard_config.detector_stale_ms,
                       std::min(guard_config.motion_max_dt_ms, guard_config.display_detector_initial_interval_ms))
            : guard_config.detector_stale_ms;
        full_object_crop_hits_ = pending_full_object_crop_ &&
            pending_full_object_crop_ms_ &&
            (!vehicle_scale || source_ms > *pending_full_object_crop_ms_) &&
            source_ms - *pending_full_object_crop_ms_ <=
                (vehicle_scale ? pair_ms : 400) &&
            bbox_iou(*pending_full_object_crop_, *unique) >= 0.35F
            ? std::min(full_object_crop_hits_ + 1, 2) : 1;
        pending_full_object_crop_ = unique;
        pending_full_object_crop_ms_ = source_ms;
        if (full_object_crop_hits_ >= 2) {
          confirmed_full_object_crop_ = FullObjectCropSupport{
              *unique, result.output.tracking_bbox, source_ms};
          result.full_object_crop_confirmed = true;
          if (guard_config.road3_vehicle_resume_fit) result.vehicle_growth_outline = unique;
        }
      }
    }
    result.full_object_crop_hits = full_object_crop_hits_;
  }
  // Two detector-confirmed display updates bound a tracker displacement
  // without adding detector requests or feeding detector box size into motion.
  // This can replace a stale frozen velocity only when both accepted tracker
  // boxes still overlap and their measured speed is physically bounded.
  if (!result.output.accepted || result.output.reacquired ||
      result.output.tracking_phase != TrackingPhase::kTracking) {
    last_display_motion_support_.reset();
  } else if (result.adaptive_display.source == DisplayBoxSource::kDetectorConfirmed &&
             result.output.selected_template == TemplateKind::kRecent) {
    if (!controller_.config().corroborated_motion_history_enabled &&
        controller_.motion_freeze_since_ms_ &&
        controller_.motion_last_clean_trend_ &&
        last_display_motion_support_) {
      const auto& previous = *last_display_motion_support_;
      const auto& current = result.output.tracking_bbox;
      const auto& config = controller_.config();
      const auto elapsed_ms = timestamp_ms - previous.timestamp_ms;
      if (elapsed_ms > 0 && elapsed_ms <= 2 * config.detector_stale_ms &&
          bbox_iou(previous.tracking_bbox, current) >=
              config.display_detection_consistency_iou) {
        const float elapsed_s = static_cast<float>(elapsed_ms) / 1000.0F;
        const float vx = (current.x + 0.5F * current.width -
                          previous.tracking_bbox.x -
                          0.5F * previous.tracking_bbox.width) / elapsed_s;
        const float vy = (current.y + 0.5F * current.height -
                          previous.tracking_bbox.y -
                          0.5F * previous.tracking_bbox.height) / elapsed_s;
        const float diagonal = std::hypot(current.width, current.height);
        const MotionSnapshot prior_trend = *controller_.motion_last_clean_trend_;
        const float trend_dot = vx * prior_trend.velocity_x +
                                vy * prior_trend.velocity_y;
        // A direction inferred from less than one pixel of expected travel
        // over this detector-confirmed interval is below image resolution.
        const float trusted_travel =
            std::hypot(prior_trend.velocity_x, prior_trend.velocity_y) * elapsed_s;
        if (std::hypot(vx, vy) <=
                config.motion_max_speed_diagonals_per_s * diagonal &&
            (trusted_travel < 1.0F || trend_dot >= 0.0F)) {
          MotionSnapshot trend = prior_trend;
          trend.velocity_x += config.motion_alpha * (vx - trend.velocity_x);
          trend.velocity_y += config.motion_alpha * (vy - trend.velocity_y);
          trend.velocity_evidence_timestamp_ms = timestamp_ms;
          controller_.motion_.reanchor_preserving_velocity(current, trend,
                                                           timestamp_ms);
          controller_.motion_last_clean_trend_ =
              controller_.motion_.snapshot(timestamp_ms);
          controller_.search_motion_reference_ =
              *controller_.motion_last_clean_trend_;
          controller_.search_motion_reference_held_ = true;
          result.output.motion_update_valid = true;
          result.output.motion_gate_reason = "DETECTOR_CORROBORATED_TREND";
        }
      }
    }
    last_display_motion_support_ = DetectorMotionSupport{
        timestamp_ms, result.output.tracking_bbox};
  }
  // Multiple independent confirmations estimate translation without depending
  // on display selection or a noisy two-frame finite difference. A search,
  // tentative frame or explicit reinitialization breaks this observation chain.
  if (!result.output.accepted || result.output.reacquired ||
      result.output.tracking_phase != TrackingPhase::kTracking ||
      result.output.selected_template != TemplateKind::kRecent ||
      result.output.quality != QualityLevel::kReliable) {
    corroborated_motion_history_.clear();
  } else if (controller_.config().corroborated_motion_history_enabled &&
             result.detector_tracking_size_confirmed) {
    const auto velocity = corroborated_motion_history_.observe(
        timestamp_ms, result.output.tracking_bbox, controller_.config());
    if (velocity && controller_.motion_freeze_since_ms_ &&
        controller_.motion_last_clean_trend_) {
      auto trend = *controller_.motion_last_clean_trend_;
      trend.velocity_x = velocity->first;
      trend.velocity_y = velocity->second;
      trend.velocity_evidence_timestamp_ms = timestamp_ms;
      controller_.motion_.reanchor_preserving_velocity(
          result.output.tracking_bbox, trend, timestamp_ms);
      controller_.motion_last_clean_trend_ = controller_.motion_.snapshot(timestamp_ms);
      controller_.search_motion_reference_ = *controller_.motion_last_clean_trend_;
      controller_.search_motion_reference_held_ = true;
      result.output.motion_update_valid = true;
      result.output.motion_gate_reason = "DETECTOR_CORROBORATED_HISTORY";
    }
  }
  // A unique fresh detection or a consistent visual neighbourhood supports
  // the position of an already accepted Recent box. A camera pan must not
  // supply a new target velocity or refresh the age of the frozen trend.
  const bool scene_position = result.output.scene_support != SceneSupport::kNone &&
      result.output.accepted_observation_path == AcceptedObservationPath::kDirect;
  if (controller_.config().frozen_motion_position_reanchor_enabled &&
      (result.detector_tracking_size_confirmed || scene_position) &&
      controller_.motion_freeze_since_ms_ && controller_.motion_last_clean_trend_ &&
      result.output.accepted && !result.output.reacquired &&
      result.output.tracking_phase == TrackingPhase::kTracking &&
      result.output.quality == QualityLevel::kReliable &&
      result.output.selected_template == TemplateKind::kRecent &&
      std::string_view(result.output.motion_gate_reason) != "DETECTOR_CORROBORATED_TREND" &&
      std::string_view(result.output.motion_gate_reason) != "DETECTOR_CORROBORATED_HISTORY") {
    const auto trend = *controller_.motion_last_clean_trend_;
    controller_.motion_.reanchor_preserving_velocity(
        result.output.tracking_bbox, trend, timestamp_ms);
    controller_.motion_last_clean_trend_ = controller_.motion_.snapshot(timestamp_ms);
    controller_.search_motion_reference_ = *controller_.motion_last_clean_trend_;
    controller_.search_motion_reference_held_ = true;
    result.output.motion_update_valid = true;
    result.output.motion_gate_reason = result.detector_tracking_size_confirmed
        ? "DETECTOR_CORROBORATED_POSITION"
        : result.output.scene_support == SceneSupport::kTranslation
              ? "SCENE_TRANSLATION_POSITION" : "SCENE_MATCH_POSITION";
  }
  result.runtime_ms = std::chrono::duration<float, std::milli>(
                          std::chrono::steady_clock::now() - total_start)
                          .count();
#ifdef NANOTRACK_HOST_DISPLAY_CADENCE
  adaptive_display_.observe_runtime(display_sample_ms.value_or(result.runtime_ms));
#else
  adaptive_display_.observe_runtime(result.runtime_ms);
#endif
  if (visual_hit) {
    const bool consecutive = last_visual_hit_frame_ &&
        *last_visual_hit_frame_ + 1 == frame_id;
    visual_hit_streak_ = consecutive ? visual_hit_streak_ + 1 : 1;
    visual_streak_ambiguous_ = visual_ambiguous ||
        (consecutive && visual_streak_ambiguous_);
    last_visual_hit_frame_ = frame_id;
  } else {
    visual_hit_streak_ = 0;
    visual_streak_ambiguous_ = false;
    last_visual_hit_frame_.reset();
  }
  if ((visual_suspect_bright_ratio_ > 0.0F || lower_band_visibility_veto_) &&
      result.output.accepted &&
      result.output.tracking_phase == TrackingPhase::kTracking) {
    trusted_brightness_.push_back(bright_fraction(image, result.output.tracking_bbox));
    if (trusted_brightness_.size() > 8) trusted_brightness_.pop_front();
  }
  if (recent != result.observations.end()) {
    if (!result.output.accepted || result.output.reacquired ||
        result.output.selected_template != TemplateKind::kRecent)
      edge_support.reset();
    guard_observations_.push_back(GuardObservation{frame_id, recent->bbox, edge_support, timestamp_ms});
    while (guard_observations_.size() > 8) guard_observations_.pop_front();
  }
  // Keep requesting ordinary guard checks for one confirmation window
  // after a visual hold. A resumed tracker need not wait for these checks.
  if (result.output.tracking_phase == TrackingPhase::kSearching || result.output.reacquired ||
      result.suspected_detector_guard_applied) {
    appearance_hold_ms_.reset();
  } else if (guard_config.suspected_detector_guard_enabled &&
             result.output.tracking_phase == TrackingPhase::kSuspected &&
             recent != result.observations.end() && recent->appearance_unconfirmed) {
    appearance_hold_ms_ = timestamp_ms;
  }
  if (appearance_hold_ms_ && (timestamp_ms - *appearance_hold_ms_) /
      guard_config.detector_interval_ms >= guard_config.suspected_detector_guard_required_hits)
    appearance_hold_ms_.reset();
  guard_stream_active_ = result.output.tracking_phase == TrackingPhase::kSuspected ||
                         result.suspected_detector_guard_applied || appearance_hold_ms_;
  if (result.output.tracking_phase == TrackingPhase::kSearching ||
      result.output.reacquired) {
    guard_protection_active_ = false;
    guarded_visual_misses_ = 0;
  } else if (result.suspected_detector_guard_applied && result.output.accepted) {
    guard_protection_active_ = true;
  }
  if (result.output.tracking_phase == TrackingPhase::kTracking) {
    guarded_visual_misses_ = 0;
  }
  if (result.suspected_detector_guard_applied ||
      (next_guard_confirmation && frame_id > next_guard_confirmation->frame_id)) {
    next_guard_confirmation.reset();
  }
  // A unique display refresh can arrive one frame before the first tentative
  // output. Keep that fresh hit across the TRACKING -> SUSPECTED boundary so
  // the next frame may wait for independent confirmation. It never authorizes
  // an accepted observation, motion update, or detector-only recovery.
  const bool carry_entry_hit = guard_config.suspected_tracklet_hold_enabled &&
      result.guard_reused_display && result.guard_matching_candidates == 1 &&
      next_guard_hits == 1 && guard_source_fresh && current_guard_box &&
      guard_source_iou &&
      *guard_source_iou >= guard_config.suspected_detector_guard_min_iou &&
      recent != result.observations.end() &&
      bbox_iou(*current_guard_box, recent->bbox) >=
          guard_config.suspected_detector_guard_min_iou * 0.6F &&
      result.output.tracking_phase == TrackingPhase::kTracking &&
      result.output.accepted && result.output.selected_template == TemplateKind::kRecent;
  if (!guard_stream_active_ && !carry_entry_hit) {
    next_guard_confirmation.reset();
    next_guard_hits = 0;
    next_guard_source_ms.reset();
    next_guard_candidate_bbox.reset();
    next_guard_confidence.reset();
  }
  guard_hits_ = next_guard_hits;
  last_guard_batch_frame_id_ = next_guard_batch_frame_id;
  last_guard_source_ms_ = next_guard_source_ms;
  pending_guard_confirmation_ = next_guard_confirmation;
  last_guard_candidate_bbox_ = next_guard_candidate_bbox;
  last_guard_confidence_ = next_guard_confidence;
  if ((guard_config.detector_full_object_crop_enabled || vehicle_scale) &&
      result.output.tracking_phase == TrackingPhase::kSuspected &&
      guard_batch && result.guard_batch_fresh &&
      result.guard_matching_candidates == 1 && next_guard_candidate_bbox &&
      next_guard_confidence && *next_guard_confidence >= (vehicle_scale ? .75F : .60F)) {
    const BBox candidate = clip_bbox(
        *next_guard_candidate_bbox, image.width, image.height);
    const auto source_ms = vehicle_scale ? guard_batch->source_timestamp_ms : timestamp_ms;
    const bool consistent = pending_suspected_detector_crop_ &&
        pending_suspected_detector_source_ &&
        pending_suspected_detector_ms_ &&
        guard_batch->source_frame_id > *pending_suspected_detector_source_ &&
        source_ms >= *pending_suspected_detector_ms_ &&
        (!vehicle_scale || source_ms > *pending_suspected_detector_ms_) &&
        source_ms - *pending_suspected_detector_ms_ <=
            (vehicle_scale ? guard_config.detector_stale_ms : 400) &&
        bbox_iou(candidate, *pending_suspected_detector_crop_) >= 0.35F;
    pending_suspected_detector_crop_ = candidate;
    pending_suspected_detector_source_ = guard_batch->source_frame_id;
    pending_suspected_detector_ms_ = source_ms;
    // A strong tracker can occupy a consistent part of a growing vehicle.
    // The larger context is for re-inference only, never for the shrink veto.
    const bool growing = scale_pair && reliable_head(*recent) &&
        current_guard_box->width >= 1.2F * recent->decoded_bbox->width &&
        current_guard_box->height >= 1.2F * recent->decoded_bbox->height &&
        bbox_iou(*current_guard_box, *recent->decoded_bbox) >= .35F;
    if (consistent && (!vehicle_scale || result.plan.vehicle_shrink_supported || growing)) {
      confirmed_suspected_detector_crop_ = candidate;
      confirmed_suspected_detector_ms_ = source_ms;
      result.suspected_detector_crop_confirmed = true;
      result.suspected_detector_crop_bbox = candidate;
    } else {
      confirmed_suspected_detector_crop_.reset();
      confirmed_suspected_detector_ms_.reset();
    }
  } else if ((vehicle_scale && guard_batch) ||
             result.output.tracking_phase != TrackingPhase::kSuspected ||
             (guard_batch && result.guard_batch_fresh &&
              (result.guard_matching_candidates != 1 ||
               !next_guard_confidence || *next_guard_confidence < 0.60F))) {
    pending_suspected_detector_crop_.reset();
    pending_suspected_detector_source_.reset();
    pending_suspected_detector_ms_.reset();
    confirmed_suspected_detector_crop_.reset();
    confirmed_suspected_detector_ms_.reset();
  }
  // The controller and NanoTrack have already committed their own box. Only
  // the published geometry uses detector evidence corroborated by an accepted
  // Recent observation. The next search crop and visual-occlusion reference
  // continue to use the internal tracker box.
  const auto& size_config = controller_.config();
  const std::int64_t size_retention_ms = std::max(
      size_config.detector_stale_ms,
      size_config.display_detector_max_interval_ms);
  const bool retained_size_available = last_supported_published_bbox_ &&
      last_published_support_ms_ && timestamp_ms >= *last_published_support_ms_ &&
      timestamp_ms - *last_published_support_ms_ <= size_retention_ms;
  const float retained_weight = retained_size_available
      ? 1.0F - static_cast<float>(timestamp_ms - *last_published_support_ms_) /
          static_cast<float>(size_retention_ms)
      : 0.0F;
  const auto retained_dimension = [&](float raw, float confirmed) {
    return raw - retained_weight * (raw - confirmed);
  };
  if (result.output.accepted && !result.output.reacquired &&
      result.output.accepted_observation_path == AcceptedObservationPath::kDirect &&
      result.output.selected_template == TemplateKind::kRecent) {
    const BBox tracker_box = result.output.tracking_bbox;
    const BBox previous = published_tracking_bbox_.value_or(tracker_box);
    const bool guard_size_supported = result.suspected_detector_guard_applied &&
        next_guard_candidate_bbox.has_value();
    const bool tracking_size_supported = confirmed_tracking_size_candidate_ &&
        confirmed_tracking_size_source_ms_ &&
        timestamp_ms >= *confirmed_tracking_size_source_ms_ &&
        timestamp_ms - *confirmed_tracking_size_source_ms_ <=
            controller_.config().detector_stale_ms;
    // A smaller detector box may simply use a different envelope convention
    // from a well-sized tracker. Require at least a 2:1 area disagreement
    // before treating it as evidence of an oversized tracker response.
    const bool strong_shrink_evidence = tracking_size_supported &&
        confirmed_tracking_size_candidate_->width *
            confirmed_tracking_size_candidate_->height <=
            0.50F * tracker_box.width * tracker_box.height;
    const bool size_supported = guard_size_supported || tracking_size_supported;
    const bool support_recent = last_published_support_ms_ &&
        timestamp_ms >= *last_published_support_ms_ &&
        timestamp_ms - *last_published_support_ms_ <=
            controller_.config().detector_stale_ms &&
        last_supported_published_bbox_;
    BBox target = guard_size_supported ? *next_guard_candidate_bbox :
        tracking_size_supported ? *confirmed_tracking_size_candidate_ :
        support_recent ? *last_supported_published_bbox_ : tracker_box;
    const bool retained_smaller_width = !size_supported &&
        retained_size_available &&
        last_supported_published_bbox_->width < tracker_box.width;
    const bool retained_smaller_height = !size_supported &&
        retained_size_available &&
        last_supported_published_bbox_->height < tracker_box.height;
    if (retained_smaller_width) {
      target.width = retained_dimension(
          tracker_box.width, last_supported_published_bbox_->width);
    }
    if (retained_smaller_height) {
      target.height = retained_dimension(
          tracker_box.height, last_supported_published_bbox_->height);
    }
    if (tracking_size_supported && !guard_size_supported) {
      // Two sensors agree on identity, but their size estimates can still
      // differ. Give the detector half of the size correction and retain the
      // NanoTrack center and the existing per-frame scale limit.
      if (size_config.staged_vehicle(result.target_class.target_class_id))
        target = calibrated_vehicle_box(target, FrameSize{image.width, image.height},
                                        size_config.road3_vehicle_size_scale);
      target.width = 0.5F * (tracker_box.width + target.width);
      target.height = 0.5F * (tracker_box.height + target.height);
    }
    const float limit = std::min(0.10F,
        controller_.config().max_accepted_scale_step_ratio);
    const auto next_dimension = [&](float current, float raw, float detector,
                                    bool smaller_supported) {
      const float desired = smaller_supported ? detector : std::max(raw, detector);
      return std::clamp(desired, current * (1.0F - limit),
                        current * (1.0F + limit));
    };
    // Modest, corroborated differences can be applied in either direction.
    // A sudden collapse of one dimension may be an occlusion.
    const bool moderate_size = size_config.road3_vehicle_symmetric_size &&
        size_config.staged_vehicle(result.target_class.target_class_id) &&
        tracking_size_supported && !guard_size_supported &&
        target.width >= .90F * tracker_box.width && target.height >= .90F * tracker_box.height &&
        target.width <= 1.10F * tracker_box.width && target.height <= 1.10F * tracker_box.height;
    const bool smaller_width_supported = moderate_size ||
        (!guard_size_supported &&
        ((strong_shrink_evidence &&
          confirmed_tracking_size_candidate_->width < tracker_box.width) ||
         retained_smaller_width));
    const bool smaller_height_supported = moderate_size ||
        (!guard_size_supported &&
        ((strong_shrink_evidence &&
          confirmed_tracking_size_candidate_->height < tracker_box.height) ||
         retained_smaller_height));
    const float width = next_dimension(previous.width, tracker_box.width,
        target.width, smaller_width_supported);
    const float height = next_dimension(previous.height, tracker_box.height,
        target.height, smaller_height_supported);
    const float tracker_center_x = tracker_box.x + 0.5F * tracker_box.width;
    const float tracker_center_y = tracker_box.y + 0.5F * tracker_box.height;
    float desired_offset_x = 0.0F;
    float desired_offset_y = 0.0F;
    if (tracking_size_supported && !guard_size_supported) {
      const auto& detector_box = *confirmed_tracking_size_candidate_;
      const float tracker_area = tracker_box.width * tracker_box.height;
      const float detector_area = detector_box.width * detector_box.height;
      // A larger detector envelope can expose a tracker center bias caused
      // by undersizing. Equal or smaller envelopes keep the tracker center.
      // The two-hit identity gate above must already have passed.
      const float weight = std::clamp(detector_area / tracker_area - 1.0F,
                                      0.0F, 0.5F);
      desired_offset_x = weight *
          (detector_box.x + 0.5F * detector_box.width - tracker_center_x);
      desired_offset_y = weight *
          (detector_box.y + 0.5F * detector_box.height - tracker_center_y);
    }
    const float max_offset = controller_.config().accepted_center_max_correction_ratio *
        std::hypot(tracker_box.width, tracker_box.height);
    const float alpha = controller_.config().accepted_center_smoothing_alpha;
    published_center_offset_x_ = std::clamp(
        published_center_offset_x_ + alpha *
            (desired_offset_x - published_center_offset_x_),
        -max_offset, max_offset);
    published_center_offset_y_ = std::clamp(
        published_center_offset_y_ + alpha *
            (desired_offset_y - published_center_offset_y_),
        -max_offset, max_offset);
    const float center_x = tracker_center_x + published_center_offset_x_;
    const float center_y = tracker_center_y + published_center_offset_y_;
    const BBox published = clip_bbox(
        BBox{center_x - 0.5F * width, center_y - 0.5F * height,
             width, height}, image.width, image.height);
    result.detector_size_output_applied =
        std::fabs(published.width - tracker_box.width) > 0.01F ||
        std::fabs(published.height - tracker_box.height) > 0.01F;
    result.detector_size_output_retained =
        result.detector_size_output_applied &&
        (retained_smaller_width || retained_smaller_height);
    result.detector_center_output_applied =
        std::hypot(published_center_offset_x_,
                   published_center_offset_y_) > 0.01F;
    result.output.tracking_bbox = published;
    result.output.control_bbox = published;
    published_tracking_bbox_ = published;
    if (size_supported) {
      // The per-frame cap can leave the published box far from a strongly
      // corroborated smaller detector envelope. Carry that destination
      // through a short detector gap, with the existing age decay and step
      // limit, instead of remembering only the intermediate published size.
      last_supported_published_bbox_ = strong_shrink_evidence
          ? *confirmed_tracking_size_candidate_ : published;
      last_published_support_ms_ = timestamp_ms;
    }
  } else {
    const BBox tracker_box = result.output.tracking_bbox;
    const bool retained_smaller_width = !result.output.reacquired &&
        retained_size_available && published_tracking_bbox_ &&
        last_supported_published_bbox_->width < tracker_box.width;
    const bool retained_smaller_height = !result.output.reacquired &&
        retained_size_available && published_tracking_bbox_ &&
        last_supported_published_bbox_->height < tracker_box.height;
    if (retained_smaller_width || retained_smaller_height) {
      const BBox previous = *published_tracking_bbox_;
      const float limit = std::min(0.10F,
          size_config.max_accepted_scale_step_ratio);
      const auto next_dimension = [&](float current, float target) {
        return std::clamp(target, current * (1.0F - limit),
                          current * (1.0F + limit));
      };
      const float width = next_dimension(previous.width,
          retained_smaller_width ? retained_dimension(tracker_box.width,
              last_supported_published_bbox_->width) : tracker_box.width);
      const float height = next_dimension(previous.height,
          retained_smaller_height ? retained_dimension(tracker_box.height,
              last_supported_published_bbox_->height) : tracker_box.height);
      const auto resized = [&](const BBox& box) {
        return clip_bbox(BBox{box.x + 0.5F * (box.width - width),
                              box.y + 0.5F * (box.height - height),
                              width, height}, image.width, image.height);
      };
      const BBox published = resized(tracker_box);
      result.output.tracking_bbox = published;
      if (result.output.control_bbox.width > 0.0F &&
          result.output.control_bbox.height > 0.0F) {
        result.output.control_bbox = resized(result.output.control_bbox);
      }
      result.detector_size_output_applied =
          std::fabs(published.width - tracker_box.width) > 0.01F ||
          std::fabs(published.height - tracker_box.height) > 0.01F;
      result.detector_size_output_retained =
          result.detector_size_output_applied;
      published_tracking_bbox_ = published;
    } else {
      published_tracking_bbox_.reset();
      last_supported_published_bbox_.reset();
      last_published_support_ms_.reset();
    }
    published_center_offset_x_ = 0.0F;
    published_center_offset_y_ = 0.0F;
  }
  // A frozen motion predictor can be spatially separated from the most
  // recently published tracker box when search starts. Ease only the outward
  // prediction toward that independent motion hypothesis; its state, NanoTrack
  // crop, detector arbitration and recovery evidence remain untouched.
  const float search_alpha = controller_.config().search_output_smoothing_alpha;
  const bool searching = result.output.tracking_phase == TrackingPhase::kSearching &&
      !result.output.accepted && result.output.motion_input_frozen;
  const BBox internal_box = result.output.tracking_bbox;
  if (searching && search_alpha > 0.0F && last_published_output_bbox_) {
    const BBox& previous = *last_published_output_bbox_;
    const float previous_x = previous.x + 0.5F * previous.width;
    const float previous_y = previous.y + 0.5F * previous.height;
    const float internal_x = internal_box.x + 0.5F * internal_box.width;
    const float internal_y = internal_box.y + 0.5F * internal_box.height;
    if (previous_output_phase_ != TrackingPhase::kSearching) {
      const float gap = std::hypot(internal_x - previous_x, internal_y - previous_y);
      search_output_smoothing_active_ = gap > 0.25F *
          std::hypot(internal_box.width, internal_box.height);
    }
    if (search_output_smoothing_active_) {
      const float x = previous_x + search_alpha * (internal_x - previous_x);
      const float y = previous_y + search_alpha * (internal_y - previous_y);
      const BBox published = clip_bbox(
          BBox{x - 0.5F * internal_box.width, y - 0.5F * internal_box.height,
               internal_box.width, internal_box.height}, image.width, image.height);
      result.output.tracking_bbox = published;
      result.output.control_bbox = published;
      result.search_output_smoothed = true;
    }
  } else {
    search_output_smoothing_active_ = false;
  }
  // The search crop retains full target dimensions at an image boundary.
  // That translated crop is not the target's visible extent: publishing its
  // center would pull control inward as the target leaves the image. Project
  // only the outward prediction here; do not feed clipping back into motion,
  // tracker crops, candidate geometry, templates, or recovery authorization.
  if (result.output.tracking_phase == TrackingPhase::kSearching &&
      !result.output.accepted && !result.output.observation_present &&
      (result.recovery_state_restored ?
       result.recovery_rollback_camera_applied && result.output.motion_prediction_confident :
       result.plan.camera_motion_applied && result.plan.motion_prediction_confident) &&
      result.camera_unclipped_bbox) {
    const auto& raw = *result.camera_unclipped_bbox;
    const BBox visible = clip_bbox(raw, image.width, image.height);
    if (visible.width <= 0.F || visible.height <= 0.F) {
      result.output.control_valid = false;
      result.output.control_source = ControlSource::kNone;
      result.output.motion_control_authorized = false;
      // There is no current visible box. Retain the last published extent
      // as an explicitly invalid placeholder instead of making the box jump
      // back inward to the full-size search crop.
      if (last_published_output_bbox_) {
        result.output.tracking_bbox = *last_published_output_bbox_;
        result.output.control_bbox = *last_published_output_bbox_;
        result.search_output_smoothed = false;
      }
      result.camera_prediction_outside_view = true;
    } else if (raw.x < 0.F || raw.y < 0.F ||
               raw.x + raw.width > image.width || raw.y + raw.height > image.height) {
      result.output.tracking_bbox = visible;
      result.output.control_bbox = visible;
      result.search_output_smoothed = false;
      result.camera_visible_extent_applied = true;
    }
  }
  last_published_output_bbox_ = result.output.tracking_bbox;
  if (result.output.tracking_phase == TrackingPhase::kSearching &&
      previous_output_phase_ != TrackingPhase::kSearching &&
      !recovery_camera_rollback_ && !result.recovery_state_restored) {
    next_identity.begin_search(timestamp_ms);
  } else if (result.output.tracking_phase != TrackingPhase::kSearching &&
             !next_recovery_camera) {
    next_identity.end_search();
  }
  if (result.output.accepted && result.output.quality == QualityLevel::kReliable &&
      result.output.tracking_phase == TrackingPhase::kTracking && !next_recovery_camera) {
    next_identity.observe_accepted(frame_id, timestamp_ms, controller_.current_bbox());
  }
  result.identity_tracks = next_identity.track_count();
  result.identity_consistent_tracks = next_identity.consistent_count();
  result.identity_votes = next_identity.vote_count();
  result.identity_foreign_tracks = next_identity.foreign_count();
  if (result.output.reacquired ||
      (previous_output_phase_ == TrackingPhase::kSearching &&
       result.output.tracking_phase != TrackingPhase::kSearching)) {
    next_camera_motion.end_search();
  }
  if (result.output.accepted && !result.output.reacquired &&
      result.output.quality == QualityLevel::kReliable &&
      result.output.motion_update_valid &&
      result.output.tracking_phase == TrackingPhase::kTracking) {
    // A box clipped by the image edge moves/shrinks independently of the
    // full target center. Detector corroboration can validate its visible
    // portion, but cannot turn that censored center into velocity evidence.
    const auto clipped = [&](const BBox& box) {
      return box.x <= 1.0F || box.y <= 1.0F ||
          box.x + box.width >= image.width - 1.0F ||
          box.y + box.height >= image.height - 1.0F;
    };
    const bool raw_clipped = std::any_of(
        result.observations.begin(), result.observations.end(),
        [&](const TrackerObservation& observation) {
          return observation.template_kind == result.output.selected_template &&
              clipped(observation.decoded_bbox.value_or(observation.bbox));
        });
    result.camera_history_clipped = camera && camera->valid &&
        (clipped(controller_.current_bbox()) || raw_clipped);
    // Identity can remain reliable while a partial view shifts the measured
    // center. Require a stable response for camera-relative velocity training,
    // without changing this frame's observation acceptance or trusted state.
    // These deltas refer to Recent only; do not apply them to another template.
    const auto& config = controller_.config();
    const auto dropped = [](const std::optional<float>& delta, float threshold) {
      return delta && *delta < -0.5F * threshold;
    };
    const int response_drops =
        int(dropped(result.output.response_psr_relative_delta, config.response_psr_drop_ratio)) +
        int(dropped(result.output.response_apce_relative_delta, config.response_apce_drop_ratio)) +
        int(dropped(result.output.response_peak_margin_absolute_delta, config.occlusion_peak_margin_drop));
    result.camera_history_response_held = camera && camera->valid &&
        std::isfinite(camera->x) && std::isfinite(camera->y) &&
        result.output.selected_template == TemplateKind::kRecent &&
        result.output.trusted_response_reference && response_drops >= 2;
    if (result.camera_history_response_held && !result.camera_history_clipped) {
      result.camera_history_response_held_bbox = controller_.current_bbox();
    }
    if (!result.camera_history_clipped && !result.camera_history_response_held &&
        next_camera_motion.observe(controller_.current_bbox())) {
      result.camera_history_sample_bbox = controller_.current_bbox();
    }
  }
  camera_search_motion_ = std::move(next_camera_motion);
  recovery_camera_rollback_ = std::move(next_recovery_camera);
  detector_identity_ = std::move(next_identity);
  if (result.output.tracking_phase == TrackingPhase::kSearching)
    next_instance_guide.clear("SEARCHING");
  const bool detector_corroborated_rebind =
      result.detector_tracking_size_confirmed &&
      result.output.quality == QualityLevel::kReliable &&
      result.output.selected_template == TemplateKind::kRecent &&
      result.output.motion_update_valid &&
      !next_instance_guide.proposal(
          timestamp_ms, controller_.config().tracking_instance_guide_max_age_ms);
  if (controller_.config().tracking_instance_guide_enabled &&
      result.target_class.target_class_id && camera && camera->valid &&
      result.output.accepted &&
      result.output.tracking_phase == TrackingPhase::kTracking &&
      (result.output.reacquired ||
       (next_instance_guide_seed_pending &&
        frame_id <= last_initialization_.frame_id + 3) ||
       detector_corroborated_rebind)) {
    // A NanoTrack-accepted box remains the binding. Two independent detector
    // confirmations may restore a stale crop guide, but never supply its box
    // or authorize tracking/control on their own.
    const BBox& binding_box = detector_corroborated_rebind
        ? controller_.current_bbox() : result.output.tracking_bbox;
    next_instance_guide.initialize({image.width, image.height},
        *result.target_class.target_class_id, binding_box,
        frame_id, timestamp_ms, camera);
    next_instance_guide_seed_pending = false;
    if (detector_corroborated_rebind && !result.output.reacquired)
      result.instance_guide_update = "TRACKER_CORROBORATED_REBIND";
  }
  if (frame_id > last_initialization_.frame_id + 3)
    next_instance_guide_seed_pending = false;
  instance_guide_ = std::move(next_instance_guide);
  instance_guide_seed_pending_ = next_instance_guide_seed_pending;
  if (visual_suspect_bright_ratio_ > 0.0F &&
      !guard_config.suspected_detector_guard_enabled &&
      previous_output_phase_ != TrackingPhase::kSuspected &&
      result.output.tracking_phase == TrackingPhase::kSuspected &&
      result.target_class.target_class_id == 2 &&
      trusted_brightness_.size() >= 3 &&
      !result.detector.request_submitted && detector_.can_submit()) {
    const auto recent = std::find_if(result.observations.begin(),
        result.observations.end(), [](const TrackerObservation& observation) {
          return observation.template_kind == TemplateKind::kRecent;
        });
    const float reference = median_brightness(trusted_brightness_);
    if (recent != result.observations.end() &&
        bright_fraction(image, recent->bbox) <
            visual_suspect_bright_ratio_ * reference) {
      const auto crop = make_visual_crop(image, result.plan.motion_predicted_bbox);
      const DetectorRequest request{frame_id, timestamp_ms,
          BBox{static_cast<float>(crop.left), static_cast<float>(crop.top),
               static_cast<float>(crop.side), static_cast<float>(crop.side)},
          100, 0, DetectorRequestPurpose::kVisualOcclusion};
      try {
        detector_.submit(image, request);
        result.detector.request_submitted = true;
        result.detector.request_frame_id = frame_id;
        result.detector.request_purpose = request.purpose;
        result.visual_probe_ran = true;
        visual_request_pending_ = true;
      } catch (const std::exception& error) {
        result.detector.error = error.what();
      }
    }
  }
  previous_output_phase_ = result.output.tracking_phase;
  if (result.output.tracking_phase == TrackingPhase::kSuspected &&
      visual_hit && !visual_ambiguous &&
      result.visual_probe_nearby_candidates == 1 &&
      result.visual_probe_nearest_confidence &&
      *result.visual_probe_nearest_confidence >=
          std::max(visual_suspect_min_confidence_, 0.5F) &&
      result.visual_local_probe_crop &&
      verified_local_pair(result.observations, *result.visual_local_probe_crop)) {
    pending_visual_hint_ = VisualSearchHint{
        *result.visual_local_probe_crop, frame_id, timestamp_ms};
  } else {
    pending_visual_hint_.reset();
    result.visual_local_probe_crop.reset();
  }
  // Report the actual visible tracking extent only after the controller,
  // motion predictor and next crop have retained their full object scale.
  // Keep detector geometry, control output and its search history separate.
  if (reliable_edge) {
    result.output.tracking_bbox = limit_clipped_tracking(
        result.output.tracking_bbox, *recent->edge_clip, FrameSize{image.width, image.height});
  }
  if (size_config.published_axis_recovery_enabled && size_config.adaptive_display_enabled) {
    adaptive_display_.project_recovered_axis(result.output,
        recent != result.observations.end() ? &*recent : nullptr);
  }
  result.template_slot_revocation = pending_template_slot_revocation_;
  revocation_waiting_for_ack_ = result.template_slot_revocation.has_value();
  application_checkpoint.reset();
  bbox_restore.reset();
  // A detector-defined crop is an initialization hypothesis. Only a successful
  // NanoTrack acceptance can authorize its subsequent control prediction.
  // Commit this flag after all fallible frame application callbacks so a retry
  // after an exception cannot accidentally inherit verification.
  if (result.output.accepted && result.output.observation_valid)
    initialization_seed_pending_ = false;
  result.initialization_seed_unverified = initialization_seed_pending_;
  if (initialization_seed_pending_) {
    result.output.control_valid = false;
    result.output.motion_control_authorized = false;
    result.output.control_source = ControlSource::kNone;
  }
  // A fixed-scale template spanning a long articulated vehicle can coast
  // past the cab as perspective changes. Keep the wider recovery region.
  // The separate cab evidence preserved a measured full-body seed. Keep
  // its patch as a crop proposal even inside the wider detector search.
  if (patch && (!result.plan.vehicle_wide_context || init.preserved_vehicle_end) &&
      controller_.vehicle_passage_start_ == timestamp_ms &&
      controller_.search_motion_reference_)
    patch->start(*controller_.search_motion_reference_, timestamp_ms, guard_config.road3_vehicle_lane_guard);
  if (monitor_vehicle || monitor_unknown_color) {
    if (discontinuity) vehicle_colors_ = {};
    if (!discontinuity && result.output.accepted && !result.output.reacquired &&
        !result.output.unknown_learning_paused &&
        result.output.tracking_phase == TrackingPhase::kTracking &&
        result.output.accepted_observation_path == AcceptedObservationPath::kDirect &&
        result.output.quality == QualityLevel::kReliable &&
        result.output.selected_template == TemplateKind::kRecent &&
        !controller_.recent_probation_ && !controller_.recovery_probation_ &&
        !result.output.template_transition && !result.plan.vehicle_appearance_mismatch) {
      if (patch) patch->observe_stationary(result.output.tracking_bbox, timestamp_ms, image);
      if (patch && guard_config.road3_vehicle_lane_guard && display_batch &&
          display_batch->source_frame_id <= frame_id) {
        for (const auto& s : guard_observations_) {
          if (s.frame_id == display_batch->source_frame_id &&
              s.timestamp_ms == display_batch->source_timestamp_ms) {
            patch->observe_lane(*display_batch, s.recent_bbox, timestamp_ms, guard_config.detector_stale_ms);
            break;
          }
        }
      }
      vehicle_colors_.observe(image, result.output.tracking_bbox, timestamp_ms);
      if (learn_contrast)
        contrast.observe(image, result.output.tracking_bbox, timestamp_ms,
                         guard_config.road3_vehicle_contrast_probe);
    }
  }
  vehicle_contrast_ = result.recovery_state_restored ? VehicleContrast{} : contrast;
  if (vehicle_end_.enabled()) {
    // Carry a local search over the controller's confirmation interval
    // only if a compatible NanoTrack response was actually computed.
    const bool consistent = result.end_crop &&
        std::any_of(result.observations.begin(), result.observations.end(), [&](const auto& o) {
          return o.metrics.raw_score >= guard_config.reliable_score &&
              o.metrics.psr >= guard_config.reliable_psr &&
              o.metrics.apce >= guard_config.reliable_apce &&
              o.metrics.peak_margin >= guard_config.reliable_peak_margin;
        });
    if (result.recovery_state_restored) {
      next_end.miss(timestamp_ms, true);
    } else if (!consistent) {
      next_end = vehicle_end_;
      next_end.miss(timestamp_ms, discontinuity);
    }
    vehicle_end_ = next_end;
    recovery_end_rollback_ = next_recovery_end;
  }
  if (guard_config.road3_vehicle_entry_guard && guard_config.road3_vehicle_occlusion_trend &&
      monitor_vehicle && !discontinuity && result.output.accepted && !result.output.reacquired &&
      result.output.accepted_observation_path == AcceptedObservationPath::kDirect &&
      result.output.quality == QualityLevel::kReliable && !result.output.motion_input_frozen &&
      result.output.selected_template == TemplateKind::kRecent)
    vehicle_entry_.observe(image, result.output.tracking_bbox, timestamp_ms);
  else if (vehicle_entry_.active())
    vehicle_entry_ = {};
  neutral_guide_ = std::move(next_neutral);
  if (patch) vehicle_patch_ = std::move(*patch);
  // Do not let a speculative template, a response dip or an interrupted
  // application replace the last good appearance. Space views in time.
  if (guarded_unknown && result.output.accepted && !result.output.reacquired &&
      result.output.tracking_phase == TrackingPhase::kTracking &&
      result.output.accepted_observation_path == AcceptedObservationPath::kDirect &&
      result.output.quality == QualityLevel::kReliable && !result.output.unknown_learning_paused &&
      result.output.selected_template == TemplateKind::kRecent &&
      !controller_.recent_probation_ && !controller_.recovery_probation_ &&
      !result.output.template_transition &&
      (!unknown_history_count_ || timestamp_ms - unknown_history_ms_ >= 150)) {
    if (const auto ref = sample_appearance(image, result.output.tracking_bbox)) {
      unknown_history_[unknown_history_next_] = *ref;
      unknown_history_next_ = (unknown_history_next_ + 1) % unknown_history_.size();
      unknown_history_count_ = std::min(unknown_history_count_ + 1, unknown_history_.size());
      unknown_history_ms_ = timestamp_ms;
    }
  }
  completed = true;
  // The visual tracker may still restore a measured aspect ratio and
  // remember it for the next frame. Cache eligibility before that callback.
  const bool calibrate_output = size_config.road3_vehicle_output_scale != 1.F &&
      size_config.staged_vehicle(result.target_class.target_class_id) &&
      result.output.accepted && !result.output.reacquired &&
      result.output.accepted_observation_path == AcceptedObservationPath::kDirect &&
      result.output.selected_template == TemplateKind::kRecent &&
      recent != result.observations.end() && !recent->edge_clip;
  if (size_config.guarded_visual_tracking_enabled && !vehicle_end_.enabled()) {
    const auto tracking = result.output.tracking_bbox;
    const auto display = result.output.display_bbox;
    const auto source = result.adaptive_display.source;
    tracker_.finish_visual_tracking(image, result);
    // LocalSearch can temporarily move the public boxes to an appearance
    // match, then snap back to the coast on the next miss. Keep its evidence
    // but publish the existing motion path while it is trusted. An edge
    // projection has a different source and retains its visible extent.
    auto& out = result.output;
    if (size_config.road3_vehicle_coast_continuity &&
        size_config.staged_vehicle(result.target_class.target_class_id) &&
        out.tracking_phase == TrackingPhase::kSearching && !out.accepted &&
        out.control_source == ControlSource::kMotionSearch && out.control_valid &&
        out.motion_prediction_confident && out.motion_control_authorized) {
      std::optional<BBox> appearance;
      if (result.adaptive_display.source == DisplayBoxSource::kSearchAppearance) {
        appearance = out.tracking_bbox;
        out.tracking_bbox = tracking;
        out.display_bbox = out.bbox = display;
        result.adaptive_display.source = source;
        result.vehicle_coast_retained = true;
      }
      if (size_config.road3_vehicle_coast_blend && out.tracking_bbox.x == tracking.x &&
          out.tracking_bbox.y == tracking.y && out.tracking_bbox.width == tracking.width &&
          out.tracking_bbox.height == tracking.height)
        result.vehicle_coast_blended = blend_vehicle_coast(
            result, appearance, FrameSize{image.width, image.height}, vehicle_coast_blend_);
    }
  }
  publish_vehicle_prediction(result, FrameSize{image.width, image.height});
  // A8 also treats SUSPECTED as available. While the last trusted
  // approach is clipped, a tentative match cannot reopen the interface.
  // Preserve the internal tentative phase and detector cadence.
  const bool exiting = controller_.vehicle_exit_.at_edge() || result.plan.vehicle_hidden() ||
      (size_config.road3_vehicle_exit_margin && !controller_.can_publish_prediction(result.plan, true));
  const bool hold_after_coast = vehicle_scale && size_config.road3_vehicle_follow;
  if (exiting || hold_after_coast) {
    auto& out = result.output;
    if ((exiting || vehicle_waiting_for_observation_) && !out.accepted && !out.control_valid &&
        out.control_source == ControlSource::kNone &&
        out.tracking_phase == TrackingPhase::kSuspected) {
      // Keep the provisional rectangle for diagnostics. Do not advertise
      // either an observation or an authorized prediction to the caller.
      out.observation_present = false;
      out.selected_observation_bbox.reset();
      LongTermController::finalize_output_semantics(out);
      out.state_change_reason = "VEHICLE_AWAITING_OBSERVATION";
    } else {
      vehicle_waiting_for_observation_ = hold_after_coast &&
          std::string_view(out.state_change_reason) == "VEHICLE_PREDICTION_TAKEOVER";
    }
  } else {
    vehicle_waiting_for_observation_ = false;
  }
  if (calibrate_output) {
    result.output.tracking_bbox = calibrated_vehicle_box(
        result.output.tracking_bbox, FrameSize{image.width, image.height},
        size_config.road3_vehicle_output_scale);
  }
  if (vehicle_scale && size_config.road3_vehicle_scale_transition &&
      !controller_.recent_probation_ && !controller_.recovery_probation_)
    vehicle_transition_.apply(result, {image.width, image.height}, size_config.motion_max_dt_ms,
                              size_config.road3_vehicle_tight_output);
  else
    vehicle_transition_ = {};
  if (vehicle_scale && size_config.road3_vehicle_scale_transition &&
      size_config.road3_vehicle_tight_output && size_config.road3_vehicle_resume_fit &&
      !controller_.recent_probation_ && !controller_.recovery_probation_)
    vehicle_resume_fit_.apply(result, {image.width, image.height}, size_config);
  else
    vehicle_resume_fit_ = {};
  auto& out = result.output;
  if (size_config.road3_vehicle_body_seed && result.plan.unclassified_long_roi &&
      !discontinuity && out.accepted && !out.reacquired && out.observation_valid &&
      !result.recovery_state_restored && out.tracking_phase == TrackingPhase::kTracking &&
      out.quality == QualityLevel::kReliable && out.selected_template == TemplateKind::kRecent &&
      out.accepted_observation_path == AcceptedObservationPath::kDirect &&
      !controller_.recent_probation_ && !controller_.recovery_probation_) {
    if (const auto fit = painted_extent_.fit(image, out.tracking_bbox)) {
      out.tracking_bbox = out.control_bbox = *fit;
      if (result.adaptive_display.source == DisplayBoxSource::kTrackerPropagated)
        out.display_bbox = out.bbox = *fit;
      result.painted_extent_fitted = true;
    }
  }
  if (size_config.road3_vehicle_entry_guard && size_config.road3_vehicle_occlusion_trend &&
      monitor_vehicle && !discontinuity && out.control_valid && !out.reacquired &&
      !result.recovery_state_restored &&
      ((out.accepted && out.observation_valid && out.control_source == ControlSource::kObservation) ||
       (!out.accepted && out.tracking_phase == TrackingPhase::kSearching &&
        out.motion_control_authorized && out.control_source == ControlSource::kMotionSearch))) {
    const bool begin = !out.accepted && out.vehicle_fast_entry;
    const auto& published = result.vehicle_control_eased ? out.control_bbox : out.tracking_bbox;
    if (auto eased = vehicle_entry_blend_.step(published, timestamp_ms, begin,
                                              out.motion_velocity_x, out.motion_velocity_y)) {
      if (!out.accepted && eased->x > 0 && eased->y > 0 &&
          eased->x + eased->width < image.width && eased->y + eased->height < image.height) {
        out.tracking_bbox = out.control_bbox = out.display_bbox = out.bbox = *eased;
        result.vehicle_entry_eased = true;
      } else vehicle_entry_blend_ = {};
    }
  } else {
    vehicle_entry_blend_ = {};
  }
  return result;
}

bool LongTermRuntime::acknowledge_template_slot_revocation(std::uint64_t slot_id) noexcept {
  if (!revocation_waiting_for_ack_ ||
      pending_template_slot_revocation_->slot_id != slot_id) return false;
  pending_template_slot_revocation_.reset();
  revocation_waiting_for_ack_ = false;
  return true;
}

void LongTermRuntime::abandon_staged_recent(
    std::optional<TemplateSlotRevocationReason> reason) noexcept {
  if (staged_template_slot_id_) {
    if (reason) {
      // A pending undelivered revocation owns no physical slot. Once a new
      // slot is returned alongside it, the writer gate prevents further work.
      assert(!pending_template_slot_revocation_);
      pending_template_slot_revocation_ = TemplateSlotRevocation{*staged_template_slot_id_, *reason};
    }
    if (!tracker_.abort_recent(*staged_template_slot_id_)) {
      tracker_.discard_staged_recent();
    }
    staged_template_slot_id_.reset();
  }
}

TemplateTransitionResult LongTermRuntime::apply_template_transition(
    const ImageView& image, const TemplateTransitionRequest& request) {
  const auto slot = request.template_slot_id;
  auto result = TemplateTransitionResult::kTrackerRejected;
  switch (request.action) {
    case TemplateAction::kStageRecent:
      // Own the slot before extraction so even a throw after allocation is
      // cleaned up using the exact same ID.
      staged_template_slot_id_ = slot;
      try {
        tracker_.prepare_recent(image, vehicle_end_.local_box(request.bbox), slot);
      } catch (...) {
        abandon_staged_recent();
        result = TemplateTransitionResult::kPrepareFailed;
        break;
      }
      if (request.recovery) tracker_.commit_bbox(vehicle_end_.local_box(request.bbox));
      result = TemplateTransitionResult::kApplied;
      break;
    case TemplateAction::kCommitRecent:
      if (tracker_.commit_recent(slot)) {
        result = TemplateTransitionResult::kApplied;
        staged_template_slot_id_.reset();
      } else {
        if (!tracker_.abort_recent(slot)) tracker_.discard_staged_recent();
        staged_template_slot_id_.reset();
      }
      break;
    case TemplateAction::kRollbackRecent:
      if (tracker_.abort_recent(slot)) result = TemplateTransitionResult::kApplied;
      else tracker_.discard_staged_recent();
      staged_template_slot_id_.reset();
      break;
    case TemplateAction::kNone: break;
  }
  return result;
}

}  // namespace nanotrack
