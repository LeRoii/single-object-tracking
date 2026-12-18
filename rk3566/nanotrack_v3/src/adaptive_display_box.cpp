#include "adaptive_display_box.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace nanotrack {
namespace {

float center_x(const BBox& bbox) { return bbox.x + 0.5F * bbox.width; }
float center_y(const BBox& bbox) { return bbox.y + 0.5F * bbox.height; }

float intersection_over_union(const BBox& a, const BBox& b) {
  const float left = std::max(a.x, b.x);
  const float top = std::max(a.y, b.y);
  const float right = std::min(a.x + a.width, b.x + b.width);
  const float bottom = std::min(a.y + a.height, b.y + b.height);
  const float intersection = std::max(0.0F, right - left) *
                             std::max(0.0F, bottom - top);
  const float total = a.width * a.height + b.width * b.height - intersection;
  return total > 0.0F ? intersection / total : 0.0F;
}

bool valid_box(const BBox& bbox) {
  return std::isfinite(bbox.x) && std::isfinite(bbox.y) &&
         std::isfinite(bbox.width) && std::isfinite(bbox.height) &&
         bbox.width > 0.0F && bbox.height > 0.0F;
}

float median3(float a, float b, float c) {
  return std::max(std::min(a, b), std::min(std::max(a, b), c));
}

float outside_deadband(float error, float deadband, float alpha) {
  if (std::fabs(error) <= deadband) return 0.0F;
  return std::copysign(alpha * (std::fabs(error) - deadband), error);
}

std::uint8_t grayscale_at(const ImageView& image, int x, int y) {
  const auto* pixel = image.data + static_cast<std::size_t>(y) *
      image.stride_bytes + static_cast<std::size_t>(x) * 3;
  return static_cast<std::uint8_t>((114 * pixel[0] + 587 * pixel[1] +
                                    299 * pixel[2] + 500) / 1000);
}

BBox limit_clipped_extent(BBox box, const TrackerObservation::EdgeClip& clip,
                          FrameSize size, bool shrinking_only) {
  const auto& raw = clip.uncut;
  const auto& prior = clip.prior_visible;
  const auto visible = clip_bbox(raw, size.width, size.height);
  if (intersection_over_union(visible, prior) < 0.60F) return box;
  const auto limit = [shrinking_only, &clip](float origin, float length, float previous_origin,
                        float previous_length, float extent, float boundary,
                        float& position, float& dimension) {
    if (!(extent > 0 && extent < dimension)) return;
    // A subpixel oscillation of an already clipped edge must not
    // release the display cap while the visible pixel extent is unchanged.
    if (shrinking_only && extent >= previous_length &&
        (!clip.prior_truncated || std::round(extent) > std::round(previous_length))) return;
    if (origin < 0 && previous_origin == 0) {
      position = 0;
      dimension = extent;
    } else if (origin + length > boundary && previous_origin + previous_length == boundary) {
      position = boundary - extent;
      dimension = extent;
    }
  };
  limit(raw.x, raw.width, prior.x, prior.width, visible.width,
        size.width, box.x, box.width);
  limit(raw.y, raw.height, prior.y, prior.height, visible.height,
        size.height, box.y, box.height);
  return box;
}

}  // namespace

BBox limit_clipped_display(BBox display, const TrackerObservation::EdgeClip& clip,
                           FrameSize size) {
  return limit_clipped_extent(display, clip, size, true);
}

BBox limit_clipped_tracking(BBox tracking, const TrackerObservation::EdgeClip& clip,
                            FrameSize size) {
  if (!clip.prior_truncated) return tracking;
  return limit_clipped_extent(tracking, clip, size, false);
}

AdaptiveDisplayBox::AdaptiveDisplayBox(const ControllerConfig& config)
    : config_(config),
      refresh_interval_ms_(config.display_detector_initial_interval_ms) {}

void AdaptiveDisplayBox::initialize(const BBox& tracking_bbox,
                                    const TargetClassState& target_class,
                                    FrameSize frame_size,
                                    const ImageView* image) {
  frame_size_ = frame_size;
  initialized_ = true;
  initialized_from_detector_ = target_class.selected_candidate.has_value();
  first_update_ = true;
  class_id_ = target_class.target_class_id;
  pending_candidate_.reset();
  pending_confirmations_ = 0;
  correction_applied_ = false;
  reacquisition_blend_remaining_ = 0;
  last_request_ms_.reset();
  last_display_batch_frame_.reset();
  refresh_interval_ms_ = config_.display_detector_initial_interval_ms;
  refresh_paused_ = false;
  runtime_samples_.clear();
  runtime_p95_ms_ = 0.0F;
  runtime_updates_since_cadence_ = 0;
  stability_targets_.clear();
  stability_raw_targets_.clear();
  stability_pending_jump_.reset();
  stability_motion_hold_frames_ = 0;
  stability_warmup_frames_ = 0;
  recognized_return_blend_frames_ = 0;
  static_anchor_pixels_.clear();
  static_anchor_same_frames_ = 0;
  static_anchor_changed_frames_ = 0;
  static_anchor_active_ = false;
  static_anchor_retired_ = false;

  BBox envelope = tracking_bbox;
  if (target_class.selected_candidate) {
    envelope = padded(target_class.selected_candidate->clipped_bbox,
                      target_class.target_class_id);
  }
  display_bbox_ = clip_bbox(envelope, frame_size.width, frame_size.height);
  last_trusted_bbox_ = display_bbox_;
  set_transform(tracking_bbox, display_bbox_, 1.0F);
  if (config_.display_stability_enabled &&
      config_.display_static_anchor_enabled && image &&
      target_class.status == TargetClassStatus::kUnknown) {
    capture_static_anchor(*image, tracking_bbox);
  }
}

void AdaptiveDisplayBox::reanchor_to_detector(const BBox& detector_bbox,
                                               const BBox& tracking_bbox) {
  display_bbox_ = clip_bbox(detector_bbox, frame_size_.width, frame_size_.height);
  last_trusted_bbox_ = display_bbox_;
  set_transform(tracking_bbox, display_bbox_, 1.0F);
  pending_candidate_.reset();
  pending_confirmations_ = 0;
  reacquisition_blend_remaining_ = 0;
  recognized_return_blend_frames_ = 0;
  stability_targets_.clear();
  stability_raw_targets_.clear();
  stability_pending_jump_.reset();
}

bool AdaptiveDisplayBox::ingest_confirmed_guard(const BBox& detector_bbox,
                                                 const ControllerOutput& output,
                                                 bool snap) {
  if (!initialized_ || !config_.adaptive_display_enabled ||
      !output.accepted || output.tracking_phase != TrackingPhase::kTracking ||
      !valid_box(detector_bbox) || !valid_box(output.tracking_bbox)) return false;
  if (snap) {
    reanchor_to_detector(detector_bbox, output.tracking_bbox);
  } else {
    set_transform(output.tracking_bbox,
                  clip_bbox(detector_bbox, frame_size_.width, frame_size_.height),
                  config_.display_detector_blend_alpha);
    pending_candidate_.reset();
    pending_confirmations_ = 0;
  }
  correction_applied_ = true;
  return true;
}

void AdaptiveDisplayBox::capture_static_anchor(const ImageView& image,
                                                const BBox& tracking_bbox) {
  if (!image.data || image.channels != 3 ||
      image.width != frame_size_.width || image.height != frame_size_.height ||
      image.stride_bytes < static_cast<std::size_t>(image.width) * 3 ||
      !valid_box(tracking_bbox)) return;
  const int left = std::clamp(static_cast<int>(std::floor(tracking_bbox.x)),
                              0, image.width - 1);
  const int top = std::clamp(static_cast<int>(std::floor(tracking_bbox.y)),
                             0, image.height - 1);
  const int right = std::clamp(static_cast<int>(std::ceil(
      tracking_bbox.x + tracking_bbox.width)), left + 1, image.width);
  const int bottom = std::clamp(static_cast<int>(std::ceil(
      tracking_bbox.y + tracking_bbox.height)), top + 1, image.height);
  const int step = std::max(1, (std::max(right - left, bottom - top) + 63) / 64);
  double sum = 0.0;
  double squared = 0.0;
  for (int y = top; y < bottom; y += step) {
    for (int x = left; x < right; x += step) {
      const auto gray = grayscale_at(image, x, y);
      const int tile_x = std::min(3, (x - left) * 4 / (right - left));
      const int tile_y = std::min(3, (y - top) * 4 / (bottom - top));
      static_anchor_pixels_.push_back(AnchorPixel{
          x, y, gray, static_cast<std::uint8_t>(tile_y * 4 + tile_x)});
      sum += gray;
      squared += static_cast<double>(gray) * gray;
    }
  }
  const double count = static_cast<double>(static_anchor_pixels_.size());
  if (count < 64.0 || squared / count - (sum / count) * (sum / count) < 100.0)
    static_anchor_pixels_.clear();
}

bool AdaptiveDisplayBox::static_anchor_holds(
    const ImageView& image, const ControllerOutput& output) {
  if (static_anchor_pixels_.empty() || static_anchor_retired_) return false;
  if (output.reacquired || output.tracking_phase == TrackingPhase::kSearching) {
    static_anchor_retired_ = true;
    static_anchor_active_ = false;
    return false;
  }
  if (output.tracking_phase != TrackingPhase::kTracking || !output.accepted) {
    static_anchor_active_ = false;
    static_anchor_same_frames_ = 0;
    return false;
  }
  if (!image.data || image.channels != 3 || image.width != frame_size_.width ||
      image.height != frame_size_.height ||
      image.stride_bytes < static_cast<std::size_t>(image.width) * 3) {
    static_anchor_retired_ = true;
    static_anchor_active_ = false;
    return false;
  }
  std::uint64_t sum = 0;
  std::array<std::uint64_t, 16> tile_sums{};
  std::array<int, 16> tile_counts{};
  for (const AnchorPixel& sample : static_anchor_pixels_) {
    const int difference = std::abs(
        static_cast<int>(grayscale_at(image, sample.x, sample.y)) -
        static_cast<int>(sample.gray));
    sum += difference;
    tile_sums[sample.tile] += difference;
    ++tile_counts[sample.tile];
  }
  const float mean_difference = static_cast<float>(sum) /
      static_cast<float>(static_anchor_pixels_.size());
  float max_tile_difference = 0.0F;
  for (std::size_t tile = 0; tile < tile_sums.size(); ++tile) {
    if (tile_counts[tile] >= 8) {
      max_tile_difference = std::max(max_tile_difference,
          static_cast<float>(tile_sums[tile]) / tile_counts[tile]);
    }
  }
  // A narrow edge can move while the mean over its whole ROI remains low.
  // Require both global and local image content to remain at the anchor.
  if (mean_difference <= 14.0F && max_tile_difference <= 32.0F) {
    static_anchor_changed_frames_ = 0;
    ++static_anchor_same_frames_;
    if (!static_anchor_active_ && static_anchor_same_frames_ >= 15) {
      static_anchor_box_ = display_bbox_;
      static_anchor_active_ = true;
    }
  } else {
    static_anchor_same_frames_ = 0;
    static_anchor_changed_frames_ +=
        mean_difference > 20.0F || max_tile_difference > 40.0F ? 2 : 1;
    if (static_anchor_changed_frames_ >= 3) {
      static_anchor_retired_ = true;
      static_anchor_active_ = false;
    }
  }
  return static_anchor_active_;
}

bool AdaptiveDisplayBox::should_request(TrackingPhase phase,
                                        std::int64_t timestamp_ms,
                                        bool detector_ready) const {
  if (!initialized_ || !config_.adaptive_display_enabled ||
      !config_.display_detector_refresh_enabled || !detector_ready ||
      refresh_paused_ || phase != TrackingPhase::kTracking) return false;
  if (!class_id_ || !supports_detector_refresh(config_.detector_vocabulary, *class_id_)) return false;
  if (!last_request_ms_) return true;
  return timestamp_ms - *last_request_ms_ >= refresh_interval_ms_;
}

DetectorRequest AdaptiveDisplayBox::make_request(std::uint64_t frame_id,
                                                 std::int64_t timestamp_ms) const {
  return DetectorRequest{frame_id, timestamp_ms,
      BBox{0.0F, 0.0F, static_cast<float>(frame_size_.width),
           static_cast<float>(frame_size_.height)},
      std::numeric_limits<std::size_t>::max(), 0,
      DetectorRequestPurpose::kDisplayRefresh};
}

void AdaptiveDisplayBox::mark_request_submitted(std::int64_t timestamp_ms) {
  last_request_ms_ = timestamp_ms;
}

BBox AdaptiveDisplayBox::padded(const BBox& bbox,
                                std::optional<int> class_id) const {
  float padding_x = config_.display_unknown_padding_x;
  float padding_y = config_.display_unknown_padding_y;
  if (class_id && *class_id == 2) {
    padding_x = config_.display_car_padding_x;
    padding_y = config_.display_car_padding_y;
  } else if (class_id && *class_id == 0) {
    padding_x = config_.display_person_padding_x;
    padding_y = config_.display_person_padding_y;
  }
  return clip_bbox(BBox{bbox.x - bbox.width * padding_x,
                        bbox.y - bbox.height * padding_y,
                        bbox.width * (1.0F + 2.0F * padding_x),
                        bbox.height * (1.0F + 2.0F * padding_y)},
                   frame_size_.width, frame_size_.height);
}

BBox AdaptiveDisplayBox::projected(const BBox& tracking_bbox, bool expire_shrink) const {
  float width = std::clamp(tracking_bbox.width * transform_.width_ratio,
                           1.0F, static_cast<float>(frame_size_.width));
  float height = std::clamp(tracking_bbox.height * transform_.height_ratio,
                            1.0F, static_cast<float>(frame_size_.height));
  if (expire_shrink && refresh_shrink_) {
    // Never add padding or undo genuine scale changes beyond the size
    // shown before the last refresh. Keep the detector's center offset.
    width = std::max(width, std::min(tracking_bbox.width, refresh_shrink_->prior_width));
    height = std::max(height, std::min(tracking_bbox.height, refresh_shrink_->prior_height));
  }
  const float cx = center_x(tracking_bbox) + transform_.offset_x * tracking_bbox.width;
  const float cy = center_y(tracking_bbox) + transform_.offset_y * tracking_bbox.height;
  return clip_bbox(BBox{cx - 0.5F * width, cy - 0.5F * height, width, height},
                   frame_size_.width, frame_size_.height);
}

void AdaptiveDisplayBox::set_transform(const BBox& tracking_bbox,
                                       const BBox& envelope,
                                       float alpha) {
  refresh_shrink_.reset();
  extent_anchor_.reset();
  axis_lag_.reset();
  waiting_for_scale_anchor_ = false;
  recovery_envelope_.reset();
  EnvelopeTransform next;
  next.offset_x = (center_x(envelope) - center_x(tracking_bbox)) /
                  std::max(1.0F, tracking_bbox.width);
  next.offset_y = (center_y(envelope) - center_y(tracking_bbox)) /
                  std::max(1.0F, tracking_bbox.height);
  // Keep the confirmed detector center as well as its size. Class, geometry,
  // ambiguity and consecutive-detection checks run before this update.
  next.width_ratio = envelope.width / std::max(1.0F, tracking_bbox.width);
  next.height_ratio = envelope.height / std::max(1.0F, tracking_bbox.height);
  transform_.offset_x += alpha * (next.offset_x - transform_.offset_x);
  transform_.offset_y += alpha * (next.offset_y - transform_.offset_y);
  transform_.width_ratio += alpha * (next.width_ratio - transform_.width_ratio);
  transform_.height_ratio += alpha * (next.height_ratio - transform_.height_ratio);
}

std::optional<AdaptiveDisplayBox::DetectorEnvelopeCandidate>
AdaptiveDisplayBox::select_candidate(
    const DetectorBatch& batch, const BBox& tracking_bbox,
    std::optional<int> class_id) const {
  if (!class_id || !supports_detector_refresh(config_.detector_vocabulary, *class_id))
    return std::nullopt;
  const float tx = center_x(tracking_bbox);
  const float ty = center_y(tracking_bbox);
  const BBox expected = projected(tracking_bbox);
  std::optional<DetectorEnvelopeCandidate> best;
  float best_score = -1.0F;
  float runner_score = -1.0F;
  for (const DetectorCandidate& candidate : batch.candidates) {
    if (candidate.class_id != *class_id || !valid_box(candidate.bbox)) continue;
    const BBox clipped = clip_bbox(candidate.bbox, frame_size_.width, frame_size_.height);
    if (clipped.width <= 0.0F || clipped.height <= 0.0F) continue;
    const float distance = std::hypot(tx - center_x(clipped),
                                      ty - center_y(clipped));
    // The detector can be a frame behind the tracker. A slightly displaced
    // tracker center must not make the correct, shrinking object invisible.
    const float scale = std::max(24.0F,
        std::hypot(clipped.width, clipped.height));
    if (distance > 0.65F * scale) continue;
    // A wide car in the next lane can pass the diagonal distance gate
    // even when the boxes barely intersect vertically. Require a shared
    // footprint with the tracker or its previously verified envelope.
    const auto shares_axis = [](float center, float extent, float other, float size) {
      return std::fabs(center - other) <=
          0.5F * (extent + size) - 0.25F * std::min(extent, size);
    };
    const auto overlaps = [&](const BBox& prior) {
      return shares_axis(center_x(prior), prior.width, center_x(clipped), clipped.width) &&
             shares_axis(center_y(prior), prior.height, center_y(clipped), clipped.height);
    };
    if (*class_id == 2 && config_.guarded_visual_tracking_enabled &&
        config_.detector_target_mode == DetectorTargetMode::kFullObject &&
        !overlaps(tracking_bbox) && !overlaps(expected)) continue;
    const float score = 0.50F * (1.0F - distance / scale) +
                        0.30F * intersection_over_union(expected, padded(clipped, class_id)) +
                        0.20F * candidate.confidence;
    if (score > best_score) {
      runner_score = best_score;
      best_score = score;
      best = DetectorEnvelopeCandidate{candidate.bbox,
                                       padded(clipped, class_id),
                                       candidate.confidence};
    } else if (score > runner_score) {
      runner_score = score;
    }
  }
  if (best && runner_score >= 0.0F && best_score - runner_score < 0.10F) {
    return std::nullopt;
  }
  return best;
}

void AdaptiveDisplayBox::ingest(const DetectorBatch& batch,
                                const ControllerOutput& output,
                                const TargetClassState& target_class) {
  correction_applied_ = false;
  if (!initialized_ || batch.purpose != DetectorRequestPurpose::kDisplayRefresh ||
      output.tracking_phase != TrackingPhase::kTracking || !output.accepted) return;
  const std::int64_t age_ms = output.timestamp_ms - batch.source_timestamp_ms;
  if ((last_display_batch_frame_ &&
       batch.source_frame_id <= *last_display_batch_frame_) ||
      age_ms < 0 || age_ms > config_.detector_stale_ms) {
    return;
  }
  last_display_batch_frame_ = batch.source_frame_id;
  const auto candidate = select_candidate(batch, output.tracking_bbox,
                                          target_class.target_class_id);
  if (!candidate) {
    pending_candidate_.reset();
    pending_confirmations_ = 0;
    return;
  }
  if (pending_candidate_ &&
      intersection_over_union(*pending_candidate_, candidate->envelope) >=
          config_.display_detection_consistency_iou) {
    ++pending_confirmations_;
  } else {
    pending_candidate_ = candidate->envelope;
    pending_confirmations_ = 1;
  }
  if (pending_confirmations_ >= config_.display_detection_confirmations) {
    // Immediately after reacquisition the prior size belongs to the tracker
    // alone. Let the first confirmed detector establish the display scale.
    const bool have_prior = !waiting_for_scale_anchor_;
    set_transform(output.tracking_bbox, candidate->envelope,
                  config_.display_detector_blend_alpha);
    // A recovery's first detector transform establishes the new scale.
    // It cannot independently corroborate a change in that scale.
    if (config_.published_axis_recovery_enabled && have_prior &&
        pending_confirmations_ >= 2 &&
        candidate->confidence >= std::max(0.5F, config_.suspected_detector_guard_min_confidence)) {
      extent_anchor_ = ExtentAnchor{
          clip_bbox(candidate->raw, frame_size_.width, frame_size_.height),
          batch.source_timestamp_ms};
    }
    if (config_.display_expire_shrink_enabled && !have_prior &&
        std::max(transform_.width_ratio, transform_.height_ratio) >
            1.0F + config_.display_max_size_step_ratio) {
      recovery_envelope_ = candidate->envelope;
      recovery_envelope_ms_ = batch.source_timestamp_ms;
    }
    const float lower = 1.0F - config_.display_max_size_step_ratio;
    if (config_.display_expire_shrink_enabled && have_prior &&
        transform_.width_ratio < lower && transform_.height_ratio < lower &&
        candidate->envelope.width < lower * display_bbox_.width &&
        candidate->envelope.height < lower * display_bbox_.height) {
      refresh_shrink_ = RefreshShrink{batch.source_timestamp_ms,
                                      display_bbox_.width, display_bbox_.height};
    }
    pending_candidate_.reset();
    pending_confirmations_ = 0;
    correction_applied_ = true;
  }
}

void AdaptiveDisplayBox::project_recovered_axis(
    ControllerOutput& output, const TrackerObservation* recent) {
  if (!extent_anchor_) return;
  const auto previous = axis_lag_;
  axis_lag_.reset();
  const auto age = output.timestamp_ms - extent_anchor_->timestamp_ms;
  if (age < 0 || age > config_.display_detector_max_interval_ms ||
      !output.accepted || output.reacquired ||
      output.tracking_phase != TrackingPhase::kTracking) {
    extent_anchor_.reset();
    return;
  }
  if (!recent || recent->frame_id != output.frame_id || recent->edge_clip ||
      !recent->decoded_bbox || recent->appearance_unconfirmed ||
      output.quality != QualityLevel::kReliable ||
      output.accepted_observation_path != AcceptedObservationPath::kDirect ||
      output.selected_template != TemplateKind::kRecent) return;
  const auto& raw = *recent->decoded_bbox;
  const auto& box = output.tracking_bbox;
  if (!valid_box(raw) || !valid_box(box) || !valid_box(output.display_bbox) ||
      raw.x <= 1 || raw.y <= 1 || raw.x + raw.width >= frame_size_.width - 1 ||
      raw.y + raw.height >= frame_size_.height - 1) return;
  // Only restore a single lagging dimension when the other axis is stable.
  const float step = config_.display_max_size_step_ratio;
  const float dw = raw.width / box.width - 1.0F;
  const float dh = raw.height / box.height - 1.0F;
  const bool horizontal = dw > step && std::fabs(dh) <= step;
  if (!horizontal && !(dh > step && std::fabs(dw) <= step)) return;
  const auto& detector = extent_anchor_->detector;
  const float limit = horizontal ? std::min(raw.width, detector.width)
                                 : std::min(raw.height, detector.height);
  if (limit <= (horizontal ? box.width : box.height)) return;
  axis_lag_ = AxisLag{output.frame_id, horizontal,
                      horizontal ? output.display_bbox.width : output.display_bbox.height};
  if (!previous || previous->frame + 1 != output.frame_id ||
      previous->horizontal != horizontal) return;
  const auto extend = [&](BBox& target, float length) {
    float& extent = horizontal ? target.width : target.height;
    float& origin = horizontal ? target.x : target.y;
    const float edge = horizontal ? frame_size_.width : frame_size_.height;
    const float shift = (length - extent) * 0.5F;
    if (shift > 0 && origin >= shift && origin + extent + shift <= edge) {
      origin -= shift;
      extent = length;
    }
  };
  extend(output.tracking_bbox, limit);
  extend(output.display_bbox, std::min(limit, previous->displayed * (1.0F + step)));
  axis_lag_->displayed = horizontal ? output.display_bbox.width : output.display_bbox.height;
  output.bbox = output.display_bbox;
}

BBox AdaptiveDisplayBox::smooth_toward(const BBox& target, float center_alpha) {
  const float max_ratio = config_.display_max_size_step_ratio;
  const float min_width = display_bbox_.width * (1.0F - max_ratio);
  const float max_width = display_bbox_.width * (1.0F + max_ratio);
  const float min_height = display_bbox_.height * (1.0F - max_ratio);
  const float max_height = display_bbox_.height * (1.0F + max_ratio);
  const float width = std::clamp(target.width, min_width, max_width);
  const float height = std::clamp(target.height, min_height, max_height);
  const float cx = center_x(display_bbox_) +
                   center_alpha * (center_x(target) - center_x(display_bbox_));
  const float cy = center_y(display_bbox_) +
                   center_alpha * (center_y(target) - center_y(display_bbox_));
  return clip_bbox(BBox{cx - 0.5F * width, cy - 0.5F * height, width, height},
                   frame_size_.width, frame_size_.height);
}

BBox AdaptiveDisplayBox::stabilized_target(const BBox& target, bool scene_translation,
                                          bool continuous_visual) {
  // A causal three-frame median removes a solitary tracker spike. Keep the
  // first two samples at the initialized target, so the first real change
  // must persist for another frame before it moves the displayed box.
  if (stability_targets_.empty()) {
    stability_targets_.push_back(target);
    stability_targets_.push_back(target);
  }
  stability_raw_targets_.push_back(target);
  if (stability_raw_targets_.size() > 3) stability_raw_targets_.pop_front();
  bool sustained_raw_motion = false;
  if (stability_raw_targets_.size() == 3) {
    const auto& a = stability_raw_targets_[0];
    const auto& b = stability_raw_targets_[1];
    const auto& c = stability_raw_targets_[2];
    const float dx1 = center_x(b) - center_x(a);
    const float dy1 = center_y(b) - center_y(a);
    const float dx2 = center_x(c) - center_x(b);
    const float dy2 = center_y(c) - center_y(b);
    const float minimum_step = 0.10F * std::max(target.width, target.height);
    const float length1 = std::hypot(dx1, dy1);
    const float length2 = std::hypot(dx2, dy2);
    // A small jitter step followed by a much larger spike can point the
    // same way. Keep the one-frame jump confirmation in that case unless
    // the surrounding image independently confirms the translation.
    sustained_raw_motion = length1 > minimum_step && length2 > minimum_step &&
        (!continuous_visual || length2 <= 2.0F * length1) &&
        dx1 * dx2 + dy1 * dy2 > 0.5F * length1 * length2;
  }
  // A two-frame center blend is the most filtering a truly small target can
  // afford: a several-pixel delay consumes a large fraction of its area.
  // Use both dimensions so a long, narrow handle still gets size filtering.
  if (target.width * target.height < 80.0F * 80.0F) {
    const BBox& previous = stability_targets_.back();
    // Avoid an extra frame of lag on a verified pan. Keep the detector
    // projection, size filter and final maximum display step.
    const float alpha = scene_translation ? 1.0F : config_.display_stability_center_alpha;
    const float cx = center_x(previous) +
        alpha * (center_x(target) - center_x(previous));
    const float cy = center_y(previous) +
        alpha * (center_y(target) - center_y(previous));
    stability_targets_.push_back(target);
    if (stability_targets_.size() > 5) stability_targets_.pop_front();
    stability_pending_jump_.reset();
    stability_motion_hold_frames_ = 0;
    return clip_bbox(BBox{cx - 0.5F * target.width, cy - 0.5F * target.height,
                          target.width, target.height},
                     frame_size_.width, frame_size_.height);
  }
  BBox sample = target;
  const BBox& previous = stability_targets_.back();
  const bool large_jump =
      std::fabs(center_x(target) - center_x(previous)) >
          0.5F * std::max(target.width, previous.width) ||
      std::fabs(center_y(target) - center_y(previous)) >
          0.5F * std::max(target.height, previous.height);
  // A second step in the same direction confirms a held acceleration.
  // Resume the bounded fast path before the median catches up.
  const bool confirmed_motion = continuous_visual && stability_pending_jump_ &&
      sustained_raw_motion && large_jump;
  if (large_jump && !sustained_raw_motion && !scene_translation) {
    const bool confirmed = stability_pending_jump_ &&
        std::fabs(center_x(target) - center_x(*stability_pending_jump_)) <=
            0.25F * std::max(target.width, stability_pending_jump_->width) &&
        std::fabs(center_y(target) - center_y(*stability_pending_jump_)) <=
            0.25F * std::max(target.height, stability_pending_jump_->height);
    if (confirmed) {
      stability_pending_jump_.reset();
    } else {
      stability_pending_jump_ = target;
      sample = previous;
    }
  } else {
    stability_pending_jump_.reset();
  }
  stability_targets_.push_back(sample);
  if (stability_targets_.size() > 5) stability_targets_.pop_front();
  const std::size_t count = stability_targets_.size();
  const BBox& a = stability_targets_[count - 3];
  const BBox& b = stability_targets_[count - 2];
  const BBox& c = stability_targets_[count - 1];
  const float target_cx = median3(center_x(a), center_x(b), center_x(c));
  const float target_cy = median3(center_y(a), center_y(b), center_y(c));
  const float target_width = median3(a.width, b.width, c.width);
  const float target_height = median3(a.height, b.height, c.height);
  bool sustained_motion = false;
  float step_x = 0.0F, step_y = 0.0F;
  if (count == 5) {
    // The median of all pairwise slopes rejects one isolated jump and an
    // alternating left/right measurement while retaining sustained velocity.
    std::array<float, 10> slopes_x{};
    std::array<float, 10> slopes_y{};
    std::size_t index = 0;
    for (std::size_t i = 0; i < 5; ++i) {
      for (std::size_t j = i + 1; j < 5; ++j) {
        const float frames = static_cast<float>(j - i);
        slopes_x[index] = (center_x(stability_targets_[j]) -
                           center_x(stability_targets_[i])) / frames;
        slopes_y[index] = (center_y(stability_targets_[j]) -
                           center_y(stability_targets_[i])) / frames;
        ++index;
      }
    }
    std::sort(slopes_x.begin(), slopes_x.end());
    std::sort(slopes_y.begin(), slopes_y.end());
    const float velocity_x = 0.5F * (slopes_x[4] + slopes_x[5]);
    const float velocity_y = 0.5F * (slopes_y[4] + slopes_y[5]);
    // A large vehicle can move steadily without reaching the fast path.
    // Require at least a tenth of a target length over four intervals and
    // three steps agreeing with the robust slope in direction and magnitude.
    const float speed = std::hypot(velocity_x, velocity_y);
    if (continuous_visual &&
        speed >= std::max(2.0F, 0.025F * std::sqrt(sample.width * sample.height))) {
      int votes = 0;
      for (std::size_t i = 1; i < count; ++i) {
        const auto& prev = stability_targets_[i - 1];
        const auto& curr = stability_targets_[i];
        const float dx = center_x(curr) - center_x(prev);
        const float dy = center_y(curr) - center_y(prev);
        const float step = std::hypot(dx, dy);
        if (step >= 0.25F * speed && step <= 2.0F * speed &&
            dx * velocity_x + dy * velocity_y >= 0.8F * step * speed) ++votes;
      }
      if (votes >= 3) {
        step_x = velocity_x;
        step_y = velocity_y;
      }
    }
    // Bypass the strong filter only for unmistakably rapid motion. A slow
    // tracker drift on a static edge must not release a large accumulated
    // display offset in one frame.
    sustained_motion =
        std::fabs(velocity_x) > std::max(2.0F, 0.10F * display_bbox_.width) ||
        std::fabs(velocity_y) > std::max(2.0F, 0.10F * display_bbox_.height);
  }
  if (sustained_motion || scene_translation || confirmed_motion)
    stability_motion_hold_frames_ = 3;
  if (stability_motion_hold_frames_ > 0) {
    --stability_motion_hold_frames_;
    // When the image actually moves, preserve the pre-existing display path.
    // A static-scene filter must not leave a small moving target behind.
    return sample;
  }
  const float center_deadband_x = std::max(1.0F, display_bbox_.width *
      config_.display_stability_center_deadband_ratio);
  const float center_deadband_y = std::max(1.0F, display_bbox_.height *
      config_.display_stability_center_deadband_ratio);
  const float size_deadband_w = std::max(0.5F, display_bbox_.width *
      config_.display_stability_size_deadband_ratio);
  const float size_deadband_h = std::max(0.5F, display_bbox_.height *
      config_.display_stability_size_deadband_ratio);
  // Alternating measurements are likely box jitter. A consistent direction
  // across three raw frames is treated as real target motion. A large residual
  // also gets the fast path so a true jump does not remain far behind.
  const bool moving_x = (center_x(b) - center_x(a)) *
      (center_x(c) - center_x(b)) > 1.0F;
  const bool moving_y = (center_y(b) - center_y(a)) *
      (center_y(c) - center_y(b)) > 1.0F;
  const float error_x = target_cx - center_x(display_bbox_);
  const float error_y = target_cy - center_y(display_bbox_);
  const float alpha_x = moving_x || std::fabs(error_x) > 8.0F * center_deadband_x
      ? config_.display_stability_center_alpha
      : 0.20F * config_.display_stability_center_alpha;
  const float alpha_y = moving_y || std::fabs(error_y) > 8.0F * center_deadband_y
      ? config_.display_stability_center_alpha
      : 0.20F * config_.display_stability_center_alpha;
  float cx = center_x(display_bbox_) + outside_deadband(error_x, center_deadband_x, alpha_x);
  float cy = center_y(display_bbox_) + outside_deadband(error_y, center_deadband_y, alpha_y);
  if (step_x != 0.0F || step_y != 0.0F) {
    // The three-sample median represents the previous frame on a steady
    // trajectory. Follow the measured step and close old lag gradually.
    // Never extrapolate beyond the current detector projection.
    const auto follow = [](float previous, float step, float median, float measured) {
      const float limit = 0.5F * std::fabs(step);
      const float correction = std::clamp(0.25F * (median - previous), -limit, limit);
      return std::clamp(previous + step + correction,
                        std::min(previous, measured), std::max(previous, measured));
    };
    cx = follow(center_x(display_bbox_), step_x, target_cx, center_x(c));
    cy = follow(center_y(display_bbox_), step_y, target_cy, center_y(c));
  }
  const float width = display_bbox_.width + outside_deadband(
      target_width - display_bbox_.width, size_deadband_w,
      config_.display_stability_size_alpha);
  const float height = display_bbox_.height + outside_deadband(
      target_height - display_bbox_.height, size_deadband_h,
      config_.display_stability_size_alpha);
  return clip_bbox(BBox{cx - 0.5F * width, cy - 0.5F * height,
                        width, height}, frame_size_.width, frame_size_.height);
}

BBox AdaptiveDisplayBox::update(const ControllerOutput& output,
                                const TargetClassState& target_class,
                                AdaptiveDisplayDiagnostics& diagnostics,
                                const ImageView* image,
                                bool appearance_resumed,
                                const TrackerObservation* recent) {
  if (output.reacquired && output.accepted && initialized_ &&
      config_.adaptive_display_enabled &&
      valid_box(output.tracking_bbox)) {
    // The recovered tracker box can have a different scale. Reusing the old
    // tracker-to-display ratio would magnify that scale change a second time.
    pending_candidate_.reset();
    pending_confirmations_ = 0;
    correction_applied_ = false;
    set_transform(output.tracking_bbox,
                  padded(output.tracking_bbox, target_class.target_class_id),
                  1.0F);
  }
  diagnostics.class_id = target_class.target_class_id;
  diagnostics.correction_pending = pending_candidate_.has_value();
  diagnostics.correction_applied = correction_applied_;
  diagnostics.confirmation_count = pending_confirmations_;
  diagnostics.refresh_interval_ms = refresh_interval_ms_;
  diagnostics.refresh_paused = refresh_paused_;
  diagnostics.runtime_p95_ms = runtime_p95_ms_;
  if (!config_.adaptive_display_enabled || !initialized_) {
    diagnostics.source = DisplayBoxSource::kControllerFallback;
    return output.display_bbox;
  }

  // Expire downward corrections only for display. Candidate selection
  // and subsequent detector blending still use the confirmed transform.
  if (output.reacquired || output.tracking_phase == TrackingPhase::kSearching) {
    refresh_shrink_.reset();
    waiting_for_scale_anchor_ = true;
    recovery_envelope_.reset();
  }
  const bool expire_shrink = refresh_shrink_ && output.accepted &&
      output.tracking_phase == TrackingPhase::kTracking &&
      output.timestamp_ms >= refresh_shrink_->timestamp_ms &&
      output.timestamp_ms - refresh_shrink_->timestamp_ms > config_.detector_stale_ms;
  BBox target = projected(output.tracking_bbox, expire_shrink);
  if (recovery_envelope_ && output.accepted && output.tracking_phase == TrackingPhase::kTracking) {
    // A partial track can expand quickly during recovery. Don't multiply
    // that growth by the first full-object detector correction. Use the
    // detector dimensions as a temporary ceiling until the next refresh.
    const auto& anchor = *recovery_envelope_;
    const auto& box = output.tracking_bbox;
    const auto age = output.timestamp_ms - recovery_envelope_ms_;
    const auto& ceiling = age <= config_.display_detector_max_interval_ms ? anchor : box;
    const float width = std::min(target.width, ceiling.width);
    const float height = std::min(target.height, ceiling.height);
    const auto& reference = age <= config_.detector_stale_ms ? target : box;
    target = clip_bbox(BBox{center_x(reference) - 0.5F * width, center_y(reference) - 0.5F * height,
                            width, height}, frame_size_.width, frame_size_.height);
  }
  const bool recognized_display = class_id_ &&
      target_class.status != TargetClassStatus::kUnknown &&
      target_class.target_class_id == class_id_;
  if (output.reacquired || output.tracking_phase == TrackingPhase::kSearching)
    recognized_return_blend_frames_ = 0;
  if (recognized_display && output.tracking_phase == TrackingPhase::kSuspected)
    recognized_return_blend_frames_ = 3;
  const bool transition_smoothing = recognized_display &&
      (output.tracking_phase == TrackingPhase::kSuspected ||
       (output.tracking_phase == TrackingPhase::kTracking &&
        recognized_return_blend_frames_ > 0));
  // SEARCHING publishes a motion prediction. Preserve its historical
  // smoothing; TRACKING and SUSPECTED can still contain a visible moving box.
  float center_alpha = output.tracking_phase == TrackingPhase::kSearching
      ? config_.accepted_center_smoothing_alpha
      : config_.display_center_smoothing_alpha;
  if (output.tracking_phase == TrackingPhase::kSearching) {
    target = BBox{center_x(output.control_bbox) - 0.5F * last_trusted_bbox_.width,
                  center_y(output.control_bbox) - 0.5F * last_trusted_bbox_.height,
                  last_trusted_bbox_.width, last_trusted_bbox_.height};
    target = clip_bbox(target, frame_size_.width, frame_size_.height);
    diagnostics.source = DisplayBoxSource::kSearchPredicted;
  } else if (output.tracking_phase == TrackingPhase::kSuspected) {
    const float cx = center_x(output.control_bbox) +
        (recognized_display ? transform_.offset_x * output.tracking_bbox.width : 0.0F);
    const float cy = center_y(output.control_bbox) +
        (recognized_display ? transform_.offset_y * output.tracking_bbox.height : 0.0F);
    target = BBox{cx - 0.5F * last_trusted_bbox_.width,
                  cy - 0.5F * last_trusted_bbox_.height,
                  last_trusted_bbox_.width, last_trusted_bbox_.height};
    target = clip_bbox(target, frame_size_.width, frame_size_.height);
    diagnostics.source = DisplayBoxSource::kSuspectedFrozen;
  } else {
    if (output.reacquired) {
      reacquisition_blend_remaining_ = config_.display_reacquisition_blend_frames;
    }
    if (reacquisition_blend_remaining_ > 0) {
      diagnostics.source = DisplayBoxSource::kReacquisitionBlend;
      center_alpha = 1.0F /
          static_cast<float>(reacquisition_blend_remaining_);
      --reacquisition_blend_remaining_;
    } else if (first_update_ && initialized_from_detector_) {
      diagnostics.source = DisplayBoxSource::kDetectorInitialized;
    } else {
      diagnostics.source = correction_applied_
          ? DisplayBoxSource::kDetectorConfirmed
          : DisplayBoxSource::kTrackerPropagated;
    }
  }
  if (transition_smoothing)
    center_alpha = std::min(center_alpha, config_.display_stability_center_alpha);

  if (config_.display_stability_enabled &&
      output.tracking_phase == TrackingPhase::kTracking && output.accepted) {
    if (first_update_ || output.reacquired) {
      stability_targets_.clear();
      stability_raw_targets_.clear();
      stability_targets_.push_back(target);
      stability_targets_.push_back(target);
      stability_raw_targets_.push_back(target);
      stability_pending_jump_.reset();
      stability_motion_hold_frames_ = 0;
      stability_warmup_frames_ = output.reacquired ? 3 : 0;
    } else if (stability_warmup_frames_ > 0) {
      // Immediately after SUSPECTED or reacquisition, keep the original
      // responsive display path while gathering a reliable motion window.
      if (stability_targets_.empty()) stability_targets_.push_back(target);
      stability_targets_.push_back(target);
      if (stability_targets_.size() > 5) stability_targets_.pop_front();
      stability_raw_targets_.push_back(target);
      if (stability_raw_targets_.size() > 3) stability_raw_targets_.pop_front();
      --stability_warmup_frames_;
    } else {
      const bool direct = output.accepted_observation_path == AcceptedObservationPath::kDirect &&
          output.selected_template == TemplateKind::kRecent;
      const bool pan = direct && output.scene_support == SceneSupport::kTranslation;
      // With an off-centre detector transform a tracker scale change also
      // moves the projected centre. Do not accelerate that apparent motion.
      const bool continuous = direct && output.quality == QualityLevel::kReliable &&
          recognized_display && recent &&
          std::hypot(transform_.offset_x, transform_.offset_y) <= 0.10F &&
          recent->frame_id == output.frame_id && recent->template_kind == TemplateKind::kRecent &&
          recent->prior_visual_bbox && !recent->edge_clip && !recent->appearance_unconfirmed;
      target = stabilized_target(target, pan, continuous);
    }
  } else {
    stability_targets_.clear();
    stability_raw_targets_.clear();
    stability_pending_jump_.reset();
    stability_motion_hold_frames_ = 0;
    stability_warmup_frames_ = 3;
  }
  bool static_anchor_held = false;
  if (config_.display_stability_enabled &&
      config_.display_static_anchor_enabled && image &&
      static_anchor_holds(*image, output)) {
    target = static_anchor_box_;
    diagnostics.source = DisplayBoxSource::kStaticImageAnchor;
    static_anchor_held = true;
  }
  BBox next = smooth_toward(target, center_alpha);
  if (config_.display_stability_enabled &&
      !first_update_ && !output.reacquired && !static_anchor_held &&
      ((output.tracking_phase == TrackingPhase::kTracking && output.accepted) ||
       (output.tracking_phase == TrackingPhase::kSuspected &&
        output.observation_present)) &&
      (output.tracking_phase == TrackingPhase::kSuspected ||
       !stability_pending_jump_)) {
    // Keep the visible box near the current observation. In SUSPECTED this is
    // provisional evidence, so the bound applies only to display, never to
    // trusted tracker state or the host control rectangle.
    const BBox reference = projected(output.tracking_bbox);
    const float lag_x = center_x(reference) - center_x(next);
    const float lag_y = center_y(reference) - center_y(next);
    const float lag = std::hypot(lag_x, lag_y);
    const float max_lag = config_.display_stability_max_center_lag_ratio *
        std::max(reference.width, reference.height);
    if (lag > max_lag) {
      const float scale = (lag - max_lag) / lag;
      next = clip_bbox(BBox{
          next.x + lag_x * scale, next.y + lag_y * scale,
          next.width, next.height}, frame_size_.width, frame_size_.height);
    }
    // If an old backlog already exceeds that distance, approach the bound
    // over several frames rather than releasing the whole backlog at once.
    const float dx = center_x(next) - center_x(display_bbox_);
    const float dy = center_y(next) - center_y(display_bbox_);
    const float distance = std::hypot(dx, dy);
    const float max_step = config_.display_stability_max_center_step_ratio *
        std::max({display_bbox_.width, display_bbox_.height,
                  next.width, next.height});
    if (distance > max_step) {
      const float scale = max_step / distance;
      next = clip_bbox(BBox{
          center_x(display_bbox_) + dx * scale - 0.5F * next.width,
          center_y(display_bbox_) + dy * scale - 0.5F * next.height,
          next.width, next.height}, frame_size_.width, frame_size_.height);
    }
  }
  // After consecutive visual confirmations, use the normal bounded step
  // for the first accepted frame. Keep the return blend and size filters.
  const bool confirmed_step = appearance_resumed && config_.display_stability_enabled &&
      output.tracking_phase == TrackingPhase::kTracking && output.accepted &&
      !output.reacquired && !static_anchor_held && !stability_pending_jump_;
  if (transition_smoothing && !confirmed_step) {
    const float dx = center_x(next) - center_x(display_bbox_);
    const float dy = center_y(next) - center_y(display_bbox_);
    const float distance = std::hypot(dx, dy);
    const float max_step = config_.display_suspected_max_center_step_ratio *
        std::max({display_bbox_.width, display_bbox_.height,
                  next.width, next.height});
    if (distance > max_step) {
      const float scale = max_step / distance;
      next = clip_bbox(BBox{
          center_x(display_bbox_) + dx * scale - 0.5F * next.width,
          center_y(display_bbox_) + dy * scale - 0.5F * next.height,
          next.width, next.height}, frame_size_.width, frame_size_.height);
    }
  }
  if (recognized_display && output.tracking_phase == TrackingPhase::kTracking &&
      recognized_return_blend_frames_ > 0)
    --recognized_return_blend_frames_;
  display_bbox_ = next;
  if (output.tracking_phase == TrackingPhase::kTracking && output.accepted) {
    last_trusted_bbox_ = display_bbox_;
  }
  correction_applied_ = false;
  first_update_ = false;
  return display_bbox_;
}

void AdaptiveDisplayBox::observe_runtime(float runtime_ms) {
  if (!std::isfinite(runtime_ms) || runtime_ms < 0.0F) return;
  runtime_samples_.push_back(runtime_ms);
  if (runtime_samples_.size() > 60) runtime_samples_.pop_front();
  ++runtime_updates_since_cadence_;
  if (runtime_samples_.size() >= 10) {
    runtime_p95_ms_ = percentile_ms(
        std::vector<float>(runtime_samples_.begin(), runtime_samples_.end()), 0.95F);
  }
  if (runtime_updates_since_cadence_ >= 30) {
    update_cadence();
    runtime_updates_since_cadence_ = 0;
  }
}

void AdaptiveDisplayBox::update_cadence() {
  if (runtime_samples_.size() < 10) return;
  if (runtime_p95_ms_ >= config_.display_runtime_p95_pause_ms) {
    refresh_paused_ = true;
    refresh_interval_ms_ = config_.display_detector_max_interval_ms;
  } else if (runtime_p95_ms_ >= config_.display_runtime_p95_slowdown_ms) {
    refresh_paused_ = false;
    refresh_interval_ms_ = std::min(config_.display_detector_max_interval_ms,
                                    refresh_interval_ms_ * 2);
  } else if (runtime_p95_ms_ < config_.display_runtime_p95_speedup_ms) {
    refresh_paused_ = false;
    refresh_interval_ms_ = std::max(config_.display_detector_min_interval_ms,
                                    refresh_interval_ms_ / 2);
  } else {
    refresh_paused_ = false;
  }
}

}  // namespace nanotrack
