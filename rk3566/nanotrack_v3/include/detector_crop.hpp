#pragma once

#include "long_term_types.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nanotrack {

constexpr int kDetectorCropSide = 416;

inline BBox detector_crop_roi(float center_x, float center_y,
                              int frame_width, int frame_height,
                              int side = kDetectorCropSide) {
  if (frame_width <= 0 || frame_height <= 0 || side <= 0 ||
      !std::isfinite(center_x) || !std::isfinite(center_y))
    throw std::invalid_argument("invalid detector crop center or frame size");
  const int width = std::min(frame_width, side);
  const int height = std::min(frame_height, side);
  const int left = std::clamp(static_cast<int>(std::lround(center_x - width * 0.5F)),
                              0, frame_width - width);
  const int top = std::clamp(static_cast<int>(std::lround(center_y - height * 0.5F)),
                             0, frame_height - height);
  return BBox{float(left), float(top), float(width), float(height)};
}

inline BBox detector_crop_roi(const BBox& candidate,
                              int frame_width, int frame_height,
                              int side = kDetectorCropSide) {
  return detector_crop_roi(candidate.x + candidate.width * 0.5F,
                           candidate.y + candidate.height * 0.5F,
                           frame_width, frame_height, side);
}

// The detector still sees its configured tensor size. Keep the original
// source window for point clicks and for boxes with generous context.
inline int vehicle_detector_side(const BBox& measured) {
  if (!std::isfinite(measured.width) || !std::isfinite(measured.height) ||
      measured.height <= 0 || measured.width < 320.F || measured.width < 2.F * measured.height)
    return kDetectorCropSide;
  // Twice the measured length, rounded up to 128 px. Cap the copy cost.
  return 128 * static_cast<int>(std::ceil(std::min(measured.width, 640.F) / 64.F));
}

}  // namespace nanotrack
