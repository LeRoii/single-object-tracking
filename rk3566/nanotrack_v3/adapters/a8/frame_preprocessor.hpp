#pragma once
#include "camera_input.hpp"
#include "camera_fused_preprocess.hpp"

namespace nanotrack_adapter {
// No change to caller affinity or borrowed-buffer lifetime. Always finishes
// every job before returning or propagating an exception.
class FramePreprocessor {
 public:
  std::optional<nanotrack::CameraTranslation> run(CameraInput& camera,
      const cv::Mat& rgb, cv::Mat& bgr, std::int64_t time, bool initialize,
      bool fused_enabled, bool overlap_enabled, bool fast_resize) {
    const auto start=Clock::now();fused_ms_=0;total_ms_=0;
    used_=fused_enabled && camera.enabled() && camera.worker_enabled() &&
        fast_resize && rgb.type()==CV_8UC3 && rgb.size()==cv::Size(3840,2160);
    try {
      std::optional<nanotrack::CameraTranslation> result;
      if (used_) {
        fused_.run(rgb,bgr,small_);
        fused_ms_=elapsed(start);
        result=camera.process_rgb_small(small_,rgb.size(),time,initialize);
      } else {
        const bool pending=overlap_enabled && camera.prepare_rgb(rgb,time,initialize);
        cv::cvtColor(rgb,bgr,cv::COLOR_RGB2BGR);
        result=pending ? camera.finish_rgb() :
            (initialize ? camera.begin(bgr,time) : camera.update(bgr,time));
      }
      total_ms_=elapsed(start);return result;
    } catch (...) { camera.clear();total_ms_=elapsed(start);throw; }
  }
  bool fused_used() const {return used_;}
  double fused_ms() const {return fused_ms_;}
  double total_ms() const {return total_ms_;}
  int affinity_error() const {return used_ && !fused_.affinities_ok() ? 1 : 0;}
 private:
  using Clock=std::chrono::steady_clock;
  static double elapsed(Clock::time_point t) {
    return std::chrono::duration<double,std::milli>(Clock::now()-t).count();
  }
  nanotrack::FusedCameraPreprocess fused_{4,false};
  cv::Mat small_;
  bool used_=false;
  double fused_ms_=0,total_ms_=0;
};
}  // namespace nanotrack_adapter
