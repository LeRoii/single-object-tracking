#pragma once

#include "long_term_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>

namespace nanotrack {

// Estimate the visible rectangle only. The motion and control rectangles
// represent the whole object and are deliberately left in the runtime.
class EdgePrediction {
 public:
  explicit EdgePrediction(const ControllerConfig& config)
      : limit_ms_(config.motion_max_dt_ms) {}

  bool update(RuntimeFrameResult& result, FrameSize frame) {
    auto& out = result.output;
    if (last_ && out.frame_id != *last_ + 1) clear();
    last_ = out.frame_id;
    if (out.reacquired || result.target_class.target_class_id != 2 ||
        out.recovery_conflict || out.appearance_hold) return clear();

    const auto recent = std::find_if(result.observations.begin(), result.observations.end(),
        [&](const auto& o) {
          return o.frame_id == out.frame_id && o.template_kind == TemplateKind::kRecent &&
                 o.edge_clip && o.edge_clip->prior_truncated && o.decoded_bbox &&
                 !o.appearance_unconfirmed;
        });
    if (out.accepted && out.tracking_phase == TrackingPhase::kTracking &&
        out.selected_template == TemplateKind::kRecent && out.quality == QualityLevel::kReliable &&
        recent != result.observations.end()) {
      const auto& box = *recent->decoded_bbox;
      if (projecting_ || (!history_.empty() &&
          (out.timestamp_ms <= history_.back().time ||
           !receding(history_.back().box, box, frame)))) clear();
      history_.push_back({out.timestamp_ms, box, recent->metrics.psr});
      if (history_.size() > 4) history_.pop_front();
      return false;
    }
    if (out.accepted || out.tracking_phase != TrackingPhase::kSearching ||
        !out.motion_prediction_confident || history_.size() != 4 ||
        result.adaptive_display.source != DisplayBoxSource::kSearchPredicted) return clear();

    const auto& start = history_.front();
    const auto& last = history_.back();
    const auto dt = out.timestamp_ms - last.time;
    const auto span = last.time - start.time;
    if (dt <= 0 || dt > limit_ms_ || span <= 0 || span > limit_ms_ || dt > 2 * span)
      return clear();
    if (!projecting_) {
      // The first unaccepted measurement must continue the trend and
      // stay within the preceding response range. Do not learn from it.
      if (recent == result.observations.end() ||
          !receding(last.box, *recent->decoded_bbox, frame)) return clear();
      const auto low = std::min_element(history_.begin(), history_.end(),
          [](const auto& a, const auto& b) { return a.psr < b.psr; });
      if (!(recent->metrics.psr >= low->psr)) return clear();
      projecting_ = true;
    }
    const auto predict = [ratio = static_cast<float>(dt) / span](float a, float b) {
      return b + (b - a) * ratio;
    };
    const auto& a = start.box;
    const auto& b = last.box;
    const float width = predict(a.width, b.width), height = predict(a.height, b.height);
    if (width < 0.5F * b.width || height < 0.5F * b.height) return clear();
    const BBox box = clip_bbox({predict(a.x, b.x), predict(a.y, b.y), width, height},
                               frame.width, frame.height);
    // Bound scale loss and displacement independently. IoU against
    // the old box penalizes a valid change in both at the same time.
    const float dx = box.x - b.x + 0.5F * (box.width - b.width);
    const float dy = box.y - b.y + 0.5F * (box.height - b.height);
    if (box.width * box.height < 0.5F * b.width * b.height ||
        std::hypot(dx, dy) > 0.5F * std::min(b.width, b.height)) return clear();
    out.tracking_bbox = out.display_bbox = out.bbox = box;
    return true;
  }

 private:
  struct Sample {
    std::int64_t time;
    BBox box;
    float psr;
  };

  static bool receding(const BBox& a, const BBox& b, FrameSize size) {
    if (!(b.width < a.width && b.height < a.height) || bbox_iou(a, b) < 0.60F)
      return false;
    const bool top = a.y == 0 && b.y == 0;
    const bool left = a.x == 0 && b.x == 0;
    const bool bottom = a.y + a.height == size.height && b.y + b.height == size.height;
    const bool right = a.x + a.width == size.width && b.x + b.width == size.width;
    return top + left + bottom + right == 1;
  }

  bool clear() {
    history_.clear();
    projecting_ = false;
    return false;
  }

  std::int64_t limit_ms_;
  std::optional<std::uint64_t> last_;
  std::deque<Sample> history_;
  bool projecting_ = false;
};

}  // namespace nanotrack
