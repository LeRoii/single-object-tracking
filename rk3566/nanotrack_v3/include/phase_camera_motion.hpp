#pragma once

#include "camera_search_motion.hpp"
#include "camera_area_resize.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <chrono>
#include <string>

namespace nanotrack {

// Optional translation-only image registration. Full-frame texture represents
// background motion; parallax/large foregrounds remain experimental limits.
class PhaseCameraMotion {
 public:
  void set_parallel_resize(bool parallel) { area_resize_.set_parallel(parallel); }
  void set_input_rgb(bool rgb) { input_rgb_ = rgb; }
  void set_fast_resize(bool enabled) { fast_resize_ = enabled; }

  void reset(const cv::Mat& frame) {
    const auto start = Clock::now();
    reset_timing();
    ++offset_.epoch;
    offset_.x = offset_.y = 0.0;
    offset_.valid = false;
    error.clear();
    previous_.release();
    size_ = frame.size();
    try { previous_ = gray(frame); }
    catch (const cv::Exception& e) { error = e.what(); }
    elapsed_ms = milliseconds(start, Clock::now());
  }

  CameraTranslation reference() const {
    auto result=offset_; result.valid=!previous_.empty(); return result;
  }

  CameraTranslation update(const cv::Mat& frame) {
    const auto start = std::chrono::steady_clock::now();
    reset_timing();
    error.clear();
    offset_.valid = false;
    try {
      cv::Mat current = gray(frame);
      if (!previous_.empty() && frame.size() == size_) {
        const auto prepare_start = Clock::now();
        if (window_.empty()) cv::createHanningWindow(window_, current.size(), CV_32F);
        // phaseCorrelate may window its inputs in place: retain unwindowed
        // grayscale frames so the previous image isn't windowed twice.
        cv::Mat old_copy = previous_.clone(), new_copy = current.clone();
        cv::Scalar mean, deviation;
        cv::meanStdDev(current, mean, deviation);
        const auto phase_start = Clock::now();
        prepare_ms = milliseconds(prepare_start, phase_start);
        const auto shift = cv::phaseCorrelate(old_copy, new_copy, window_, &response);
        phase_ms = milliseconds(phase_start, Clock::now());
        if (deviation[0] >= 1.0 && std::isfinite(response) && response >= .15 &&
            std::isfinite(shift.x) && std::isfinite(shift.y) &&
            std::hypot(shift.x, shift.y) <= .15 * std::hypot(320, 180)) {
          offset_.x += shift.x * frame.cols / 320.0;
          offset_.y += shift.y * frame.rows / 180.0;
          offset_.valid = true;
        }
      }
      previous_ = std::move(current);
      size_ = frame.size();
    } catch (const cv::Exception& e) {
      error = e.what();
      previous_.release();
    }
    if (!offset_.valid) {
      ++offset_.epoch;
      offset_.x = offset_.y = 0.0;
    }
    elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    return offset_;
  }

  const cv::Mat& diagnostic_gray() const { return previous_; }

  double response = 0.0;
  double elapsed_ms = 0.0;
  double resize_ms = 0.0, gray_ms = 0.0, prepare_ms = 0.0, phase_ms = 0.0;
  bool fast_resize_used = false;
  std::string error;

 private:
  using Clock = std::chrono::steady_clock;
  static double milliseconds(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
  }
  void reset_timing() {
    response = elapsed_ms = resize_ms = gray_ms = prepare_ms = phase_ms = 0.;
    fast_resize_used = false;
  }
  cv::Mat gray(const cv::Mat& frame) {
    const auto start = Clock::now();
    cv::Mat small, gray8, result;
    fast_resize_used = area_resize_.resize(frame, small, fast_resize_);
    const auto resized = Clock::now();
    resize_ms = milliseconds(start, resized);
    if (small.channels() == 1) gray8 = small;
    else cv::cvtColor(small, gray8, input_rgb_ ? cv::COLOR_RGB2GRAY : cv::COLOR_BGR2GRAY);
    gray8.convertTo(result, CV_32F);
    gray_ms = milliseconds(resized, Clock::now());
    return result;
  }
  bool input_rgb_ = false;
  bool fast_resize_ = true;
  CameraAreaResize area_resize_;
  CameraTranslation offset_{};
  cv::Mat previous_, window_;
  cv::Size size_;
};

}  // namespace nanotrack
