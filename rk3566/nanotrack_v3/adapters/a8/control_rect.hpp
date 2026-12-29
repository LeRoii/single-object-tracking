#pragma once

#include "long_term_runtime.hpp"
#include "tracker_math.hpp"

#include <algorithm>
#include <cmath>

namespace nanotrack_adapter {

// Integer geometry shared by the A8 callback and the offline replay. The
// optional host-error limiter runs separately, after this conversion.
struct ControlRect {
  int x, y, width, height;
  bool eased = false;
};

inline ControlRect rounded_rect(const nanotrack::BBox& input, int width, int height) {
  const auto b = nanotrack::clip_bbox(input, width, height);
  const int left = std::clamp(static_cast<int>(std::lround(b.x)), 0, width - 1);
  const int top = std::clamp(static_cast<int>(std::lround(b.y)), 0, height - 1);
  const int right = std::clamp(static_cast<int>(std::lround(b.x + b.width)), left + 1, width);
  const int bottom = std::clamp(static_cast<int>(std::lround(b.y + b.height)), top + 1, height);
  return {left, top, right - left, bottom - top};
}

inline ControlRect control_rect(const nanotrack::RuntimeFrameResult& result,
                                bool tight_output, int width, int height) {
  const auto& out = result.output;
  // Preserve the tracking/prediction path unless the runtime explicitly
  // smoothed a verified observation. A detector proposal cannot set this.
  const bool eased = tight_output && result.vehicle_control_eased &&
      result.target_class.target_class_id == 2 && out.accepted && out.control_valid &&
      out.observation_present && out.observation_valid && !out.reacquired &&
      out.tracking_phase == nanotrack::TrackingPhase::kTracking &&
      out.control_source == nanotrack::ControlSource::kObservation;
  auto rect = rounded_rect(eased ? out.control_bbox : out.tracking_bbox, width, height);
  rect.eased = eased;
  return rect;
}

}  // namespace nanotrack_adapter
