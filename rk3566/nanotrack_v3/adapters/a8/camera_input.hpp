#pragma once

#include "phase_camera_motion.hpp"
#include "camera_worker.hpp"

namespace nanotrack_adapter {

// Per tracking session. It owns only small grayscale reference images, never
// the caller's RGB buffer. Cumulative displacement is in full-frame pixels.
class CameraInput {
 public:
  ~CameraInput() { drain(); }
  void configure(bool enabled, std::int64_t max_gap_ms, bool fast_resize = true,
                 bool worker = true) {
    enabled_ = enabled;
    worker_enabled_ = worker;
    motion_.set_fast_resize(fast_resize);
    motion_.set_parallel_resize(worker);
    max_gap_ms_ = max_gap_ms;
    clear();
  }

  void clear() noexcept {
    drain();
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

  // Begin current-frame registration while the callback converts RGB to BGR.
  // finish_rgb/drain must complete before the caller releases its input buffer.
  bool prepare_rgb(const cv::Mat& rgb, std::int64_t time, bool initialize) {
    if (!enabled_ || !worker_enabled_) return false;
    if (pending_) throw std::logic_error("camera frame already pending");
    pending_start_ = std::chrono::steady_clock::now();
    pending_result_.reset();
    worker_.submit([this,rgb,time,initialize] {
      motion_.set_input_rgb(true);
      try { pending_result_ = initialize ? begin_impl(rgb,time) : update_impl(rgb,time); }
      catch (...) { motion_.set_input_rgb(false); throw; }
      motion_.set_input_rgb(false);
    });
    pending_ = true;
    return true;
  }
  std::optional<nanotrack::CameraTranslation> finish_rgb() {
    if (!pending_) throw std::logic_error("no camera frame pending");
    try { worker_.wait(); } catch (...) { pending_=false; throw; }
    pending_ = false;
    dispatch_ms_ = std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-pending_start_).count();
    return pending_result_;
  }

  // Synchronous, same-frame precomputed full-frame RGB thumbnail. Shares the
  // exact continuity state with the original path; no stale thumbnail is kept.
  std::optional<nanotrack::CameraTranslation> process_rgb_small(
      const cv::Mat& small, cv::Size source_size, std::int64_t time, bool initialize) {
    if (pending_) throw std::logic_error("camera frame already pending");
    return compute([&]() -> std::optional<nanotrack::CameraTranslation> {
      if (!enabled_) { reason_="DISABLED"; return std::nullopt; }
      const bool discontinuity=!last_time_ || time<=*last_time_ ||
          time-*last_time_>max_gap_ms_ || size_!=source_size;
      nanotrack::CameraTranslation sample;
      if (initialize || discontinuity) {
        motion_.reset_rgb_small(small,source_size);
        sample=motion_.reference();
        reason_=sample.valid ? "INITIAL_REFERENCE" : "INVALID_REFERENCE";
        if (!initialize) { sample.valid=false;reason_="INPUT_DISCONTINUITY"; }
      } else {
        sample=motion_.update_rgb_small(small,source_size);
        reason_=sample.valid ? "REGISTERED" : "REGISTRATION_INVALID";
      }
      last_time_=time;size_=source_size;
      return sample;
    });
  }

 private:
  void drain() noexcept {
    if (pending_) { try { worker_.wait(); } catch (...) {} pending_=false; }
  }
  std::optional<nanotrack::CameraTranslation> begin_impl(const cv::Mat& bgr,
                                                       std::int64_t time) {
    last_time_.reset();
    reason_ = "CLEARED";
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
  const cv::Mat& diagnostic_gray() const { return motion_.diagnostic_gray(); }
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
  bool pending_ = false;
  std::chrono::steady_clock::time_point pending_start_;
  std::optional<nanotrack::CameraTranslation> pending_result_;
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
