#pragma once

#include "phase_camera_motion.hpp"

namespace nanotrack_adapter {

// Per tracking session. It owns only small grayscale reference images, never
// the caller's RGB buffer. Cumulative displacement is in full-frame pixels.
class CameraInput {
 public:
  void configure(bool enabled, std::int64_t max_gap_ms) {
    enabled_ = enabled;
    max_gap_ms_ = max_gap_ms;
    clear();
  }

  void clear() noexcept {
    last_time_.reset();
    reason_ = "CLEARED";
  }

  std::optional<nanotrack::CameraTranslation> begin(const cv::Mat& bgr,
                                                  std::int64_t time) {
    clear();
    if (!enabled_) { reason_ = "DISABLED"; return std::nullopt; }
    motion_.reset(bgr);
    motion_.response = motion_.elapsed_ms = 0.;
    last_time_ = time;
    size_ = bgr.size();
    auto reference = motion_.reference();
    reason_ = reference.valid ? "INITIAL_REFERENCE" : "INVALID_REFERENCE";
    return reference;
  }

  std::optional<nanotrack::CameraTranslation> update(const cv::Mat& bgr,
                                                   std::int64_t time) {
    if (!enabled_) { reason_ = "DISABLED"; return std::nullopt; }
    if (!last_time_ || time <= *last_time_ || time - *last_time_ > max_gap_ms_ ||
        size_ != bgr.size()) {
      // Establish the next reference, but reject this sample: joining an old
      // detector position to this new coordinate epoch would be incorrect.
      auto reference = begin(bgr, time);
      reference->valid = false;
      reason_ = "INPUT_DISCONTINUITY";
      return reference;
    }
    auto sample = motion_.update(bgr);
    last_time_ = time;
    reason_ = sample.valid ? "REGISTERED" : "REGISTRATION_INVALID";
    return sample;
  }

  bool enabled() const { return enabled_; }
  double response() const { return motion_.response; }
  double elapsed_ms() const { return motion_.elapsed_ms; }
  const char* reason() const { return reason_; }

 private:
  nanotrack::PhaseCameraMotion motion_;
  bool enabled_ = false;
  std::int64_t max_gap_ms_ = 200;
  std::optional<std::int64_t> last_time_;
  cv::Size size_;
  const char* reason_ = "DISABLED";
};

}  // namespace nanotrack_adapter
