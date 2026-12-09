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

  void reset(const cv::Mat& frame) { reset_impl(frame,frame.size(),false); }
  // Already reduced full-frame RGB; retain ORIGINAL dimensions for motion units.
  void reset_rgb_small(const cv::Mat& small, cv::Size source_size) {
    reset_impl(small,source_size,true);
  }
  CameraTranslation update(const cv::Mat& frame) {
    return update_impl(frame,frame.size(),false);
  }
  CameraTranslation update_rgb_small(const cv::Mat& small, cv::Size source_size) {
    return update_impl(small,source_size,true);
  }

 private:
  void reset_impl(const cv::Mat& frame, cv::Size source_size, bool rgb_small) {
    const auto start = Clock::now();
    reset_timing();
    ++offset_.epoch;
    offset_.x = offset_.y = 0.0;
    offset_.valid = false;
    error.clear();
    previous_.release();
    size_ = source_size;
    try { previous_ = gray(frame,rgb_small); }
    catch (const cv::Exception& e) { error = e.what(); }
    elapsed_ms = milliseconds(start, Clock::now());
  }

 public:
  CameraTranslation reference() const {
    auto result=offset_; result.valid=!previous_.empty(); return result;
  }

 private:
  CameraTranslation update_impl(const cv::Mat& frame, cv::Size source_size, bool rgb_small) {
    const auto start = std::chrono::steady_clock::now();
    reset_timing();
    error.clear();
    offset_.valid = false;
    try {
      cv::Mat current = gray(frame,rgb_small);
      if (!previous_.empty() && source_size == size_) {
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
          offset_.x += shift.x * source_size.width / 320.0;
          offset_.y += shift.y * source_size.height / 180.0;
          offset_.valid = true;
        }
      }
      previous_ = std::move(current);
      size_ = source_size;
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

 public:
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
  cv::Mat gray(const cv::Mat& frame, bool rgb_small) {
    const auto start = Clock::now();
    cv::Mat small, gray8, result;
    if (rgb_small) {
      CV_Assert(frame.type()==CV_8UC3 && frame.size()==cv::Size(320,180));
      small=frame;
    } else fast_resize_used = area_resize_.resize(frame, small, fast_resize_);
    const auto resized = Clock::now();
    resize_ms = milliseconds(start, resized);
    if (small.channels() == 1) gray8 = small;
    else cv::cvtColor(small, gray8, (input_rgb_ || rgb_small) ? cv::COLOR_RGB2GRAY : cv::COLOR_BGR2GRAY);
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
