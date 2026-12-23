#pragma once

#include "long_term_types.hpp"

#include <cstdint>
#include <optional>

namespace nanotrack {

// A measured elongated object may have a distinctive end while its middle
// and other end are almost featureless. Keep NanoTrack in the local frame
// and the controller in the original whole-object frame. Image moments
// select a search region but cannot create a tracker observation.
class VehicleEnd {
 public:
  enum class Mode { kOriginal, kCalibrated, kClassified };
  bool initialize(const ImageView& image, const BBox& seed, std::int64_t ms,
                  Mode mode = Mode::kOriginal);
  bool enabled() const { return channel_ >= 0; }
  // Deterministic, including when restoring an earlier committed bbox.
  BBox local_box(const BBox& body) const noexcept;
  // Advance a copy for one frame. Retain it only on a compatible response.
  std::optional<BBox> search(const ImageView& image, const BBox& motion,
                            std::int64_t now, bool interrupted);
  void miss(std::int64_t now, bool interrupted);
  bool restore_extent(TrackerObservation& observation, const BBox& crop,
                      const BBox& committed, FrameSize frame) const;

 private:
  BBox seed_{};
  int channel_ = -1;
  bool left_ = false, upper_ = false;
  float width_ = 0, height_ = 0;
  float area_ = 0, spread_ = 0;
  float offset_x_ = 0, offset_y_ = 0;
  // The length of a receding articulated vehicle can change faster
  // than its end. These perspective gains are experimental.
  float length_gain_ = 1.85F, height_gain_ = 1.60F;
  float scale_ = 1;
  std::int64_t seen_ms_ = 0, previous_ms_ = 0;
  float x_ = 0, y_ = 0, vx_ = 0, vy_ = 0;
  bool interrupted_ = false;
};

}  // namespace nanotrack
