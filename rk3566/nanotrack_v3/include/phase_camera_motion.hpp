#pragma once

#include "camera_search_motion.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <chrono>
#include <string>

namespace nanotrack {

// Optional translation-only image registration. Full-frame texture represents
// background motion; parallax/large foregrounds remain experimental limits.
class PhaseCameraMotion {
 public:
  void reset(const cv::Mat& frame) {
    ++offset_.epoch;
    offset_.x = offset_.y = 0.0;
    offset_.valid = false;
    error.clear();
    previous_.release();
    size_ = frame.size();
    try { previous_ = gray(frame); }
    catch (const cv::Exception& e) { error = e.what(); }
  }

  CameraTranslation reference() const {
    auto result=offset_; result.valid=!previous_.empty(); return result;
  }

  CameraTranslation update(const cv::Mat& frame) {
    const auto start = std::chrono::steady_clock::now();
    response = 0.0;
    error.clear();
    offset_.valid = false;
    try {
      cv::Mat current = gray(frame);
      if (!previous_.empty() && frame.size() == size_) {
        if (window_.empty()) cv::createHanningWindow(window_, current.size(), CV_32F);
        // phaseCorrelate may window its inputs in place: retain unwindowed
        // grayscale frames so the previous image isn't windowed twice.
        cv::Mat old_copy = previous_.clone(), new_copy = current.clone();
        cv::Scalar mean, deviation;
        cv::meanStdDev(current, mean, deviation);
        const auto shift = cv::phaseCorrelate(old_copy, new_copy, window_, &response);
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

  double response = 0.0;
  double elapsed_ms = 0.0;
  std::string error;

 private:
  static cv::Mat gray(const cv::Mat& frame) {
    cv::Mat small, gray8, result;
    cv::resize(frame, small, cv::Size(320, 180), 0, 0, cv::INTER_AREA);
    if (small.channels() == 1) gray8 = small;
    else cv::cvtColor(small, gray8, cv::COLOR_BGR2GRAY);
    gray8.convertTo(result, CV_32F);
    return result;
  }
  CameraTranslation offset_{};
  cv::Mat previous_, window_;
  cv::Size size_;
};

}  // namespace nanotrack
