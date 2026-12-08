#pragma once

#include "phase_camera_motion.hpp"
#include "camera_worker.hpp"

namespace nanotrack_adapter {

// Per tracking session. It owns only small grayscale reference images, never
// the caller's RGB buffer. Cumulative displacement is in full-frame pixels.
class CameraInput {
 public:
  void configure(bool enabled, std::int64_t max_gap_ms, bool fast_resize = true,
                 bool worker = true) {
    enabled_ = enabled;
    worker_enabled_ = worker;
    motion_.set_fast_resize(fast_resize);
    max_gap_ms_ = max_gap_ms;
    clear();
  }

  void clear() noexcept {
    last_time_.reset();
    reason_ = "CLEARED";
  }

  std::optional<nanotrack::CameraTranslation> begin(const cv::Mat& bgr,
                                                  std::int64_t time) {
    return compute([&] { return begin_impl(bgr,time); });
  }

  std::optional<nanotrack::CameraTranslation> update(const cv::Mat& bgr,
                                                   std::int64_t time) {
    return compute([&] { return update_impl(bgr,time); });
  }

 private:
  std::optional<nanotrack::CameraTranslation> begin_impl(const cv::Mat& bgr,
                                                       std::int64_t time) {
    clear();
    if (!enabled_) { reason_ = "DISABLED"; return std::nullopt; }
    motion_.reset(bgr);

    last_time_ = time;
    size_ = bgr.size();
    auto reference = motion_.reference();
    reason_ = reference.valid ? "INITIAL_REFERENCE" : "INVALID_REFERENCE";
    return reference;
  }

  std::optional<nanotrack::CameraTranslation> update_impl(const cv::Mat& bgr,
                                                   std::int64_t time) {
    if (!enabled_) { reason_ = "DISABLED"; return std::nullopt; }
    if (!last_time_ || time <= *last_time_ || time - *last_time_ > max_gap_ms_ ||
        size_ != bgr.size()) {
      // Establish the next reference, but reject this sample: joining an old
      // detector position to this new coordinate epoch would be incorrect.
      auto reference = begin_impl(bgr, time);
      reference->valid = false;
      reason_ = "INPUT_DISCONTINUITY";
      return reference;
    }
    auto sample = motion_.update(bgr);
    last_time_ = time;
    reason_ = sample.valid ? "REGISTERED" : "REGISTRATION_INVALID";
    return sample;
  }

 public:
  double dispatch_ms() const { return dispatch_ms_; }
  bool worker_enabled() const { return worker_enabled_; }
  int worker_cpu() const { return worker_enabled_ ? worker_.cpu() : sched_getcpu(); }
  int worker_affinity_error() const { return worker_enabled_ ? worker_.affinity_error() : 0; }
  bool enabled() const { return enabled_; }
  double response() const { return motion_.response; }
  double elapsed_ms() const { return motion_.elapsed_ms; }
  double resize_ms() const { return motion_.resize_ms; }
  double gray_ms() const { return motion_.gray_ms; }
  double prepare_ms() const { return motion_.prepare_ms; }
  double phase_ms() const { return motion_.phase_ms; }
  bool fast_resize_used() const { return motion_.fast_resize_used; }
  const char* reason() const { return reason_; }

 private:
  template<class F> std::optional<nanotrack::CameraTranslation> compute(F function) {
    const auto start = std::chrono::steady_clock::now();
    std::optional<nanotrack::CameraTranslation> result;
    if (enabled_ && worker_enabled_) worker_.run([&] { result = function(); });
    else result = function();
    dispatch_ms_ = std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-start).count();
    return result;
  }
  bool worker_enabled_ = true;
  double dispatch_ms_ = 0.;
  SynchronousCameraWorker worker_;
  nanotrack::PhaseCameraMotion motion_;
  bool enabled_ = false;
  std::int64_t max_gap_ms_ = 200;
  std::optional<std::int64_t> last_time_;
  cv::Size size_;
  const char* reason_ = "DISABLED";
};

}  // namespace nanotrack_adapter
