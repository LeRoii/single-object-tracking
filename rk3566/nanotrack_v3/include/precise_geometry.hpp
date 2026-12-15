#pragma once

// Match the official NanoTracker crop and recurrence without rounding the
// position and size to a display box between frames.
#include "tracker_math.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace nanotrack::precise {

struct State {
  double center_x;
  double center_y;
  double width;
  double height;
};

struct Observation {
  State state;
  float score;
  ResponseMetrics metrics;
};

inline double padded_size(double width, double height) {
  const double pad = 0.5 * (width + height);
  return std::sqrt((width + pad) * (height + pad));
}

inline double change(double ratio) { return std::max(ratio, 1.0 / ratio); }

inline int python_round(double value) {
  return static_cast<int>(std::nearbyint(value));
}

// Both geometry paths use the same integer window, but have different
// position rounding and border color rules. Keep the full image out of the
// temporary allocation even if a single pixel crosses the boundary.
inline cv::Mat crop_window(const cv::Mat& frame, int x, int y, int size,
                           int output_size, const cv::Scalar& border) {
  const cv::Rect window(x, y, size, size);
  const cv::Rect visible = window & cv::Rect(0, 0, frame.cols, frame.rows);
  cv::Mat patch;
  if (visible.empty()) {
    patch = cv::Mat(size, size, frame.type(), border);
  } else if (visible == window) {
    patch = frame(window);
  } else {
    const int top = visible.y - y;
    const int left = visible.x - x;
    cv::copyMakeBorder(frame(visible), patch, top, size - top - visible.height,
                       left, size - left - visible.width, cv::BORDER_CONSTANT, border);
  }
  if (size != output_size) {
    cv::resize(patch, patch, cv::Size(output_size, output_size), 0, 0, cv::INTER_LINEAR);
  } else if (visible == window) {
    patch = patch.clone();
  }
  if (!patch.isContinuous()) patch = patch.clone();
  return patch;
}

inline cv::Mat crop(const cv::Mat& frame, double cx, double cy, int output_size,
                    int original_size, const cv::Scalar& channel_average) {
  const double half = (original_size + 1.0) / 2.0;
  const int xmin = static_cast<int>(std::floor(cx - half + 0.5));
  const int ymin = static_cast<int>(std::floor(cy - half + 0.5));
  cv::Scalar truncated;
  for (int channel = 0; channel < 3; ++channel) {
    truncated[channel] = static_cast<std::uint8_t>(channel_average[channel]);
  }
  return crop_window(frame, xmin, ymin, original_size, output_size, truncated);
}

inline Observation decode(const std::vector<float>& cls, const std::vector<float>& loc,
                   const State& state, double scale_z,
                   int frame_width, int frame_height) {
  constexpr int grid = 15;
  constexpr int count = grid * grid;
  constexpr int stride = 16;
  constexpr double penalty_k = 0.138;
  constexpr double window_influence = 0.455;
  constexpr double update_rate = 0.348;
  if (cls.size() != count * 2 || loc.size() != count * 4) {
    throw std::runtime_error("head output dimensions changed");
  }
  const double target_size = padded_size(state.width * scale_z,
                                         state.height * scale_z);
  const double target_ratio = state.width / state.height;
  const double pi = std::acos(-1.0);
  std::vector<float> response(count);
  int best_index = 0;
  double best_pscore = -std::numeric_limits<double>::infinity();
  float best_score = 0.0F;
  double best_penalty = 0.0;
  float best_cx = 0.0F, best_cy = 0.0F;
  float best_width = 0.0F, best_height = 0.0F;
  for (int index = 0; index < count; ++index) {
    const float maximum = std::max(cls[index], cls[count + index]);
    const float background = std::exp(cls[index] - maximum);
    const float foreground = std::exp(cls[count + index] - maximum);
    const float score = foreground / (background + foreground);
    const int row = index / grid;
    const int column = index % grid;
    const float point_x = static_cast<float>(-grid / 2 * stride + column * stride);
    const float point_y = static_cast<float>(-grid / 2 * stride + row * stride);
    const float x1 = point_x - loc[index];
    const float y1 = point_y - loc[count + index];
    const float x2 = point_x + loc[2 * count + index];
    const float y2 = point_y + loc[3 * count + index];
    const float width = x2 - x1;
    const float height = y2 - y1;
    if (width <= 0 || height <= 0) throw std::runtime_error("invalid head bbox");
    const double size_change = change(padded_size(width, height) / target_size);
    const double ratio_change = change(target_ratio /
                                        (static_cast<double>(width) / height));
    const double penalty = std::exp(-(size_change * ratio_change - 1.0) * penalty_k);
    const double hann_y = 0.5 * (1.0 - std::cos(2.0 * pi * row / (grid - 1)));
    const double hann_x = 0.5 * (1.0 - std::cos(2.0 * pi * column / (grid - 1)));
    const double pscore = penalty * score * (1.0 - window_influence) +
                          hann_x * hann_y * window_influence;
    if (!std::isfinite(pscore) || !std::isfinite(width) || !std::isfinite(height)) {
      throw std::runtime_error("non-finite head response");
    }
    response[index] = static_cast<float>(pscore);
    if (pscore > best_pscore) {
      best_index = index;
      best_pscore = pscore;
      best_score = score;
      best_penalty = penalty;
      best_cx = (x1 + x2) * 0.5F;
      best_cy = (y1 + y2) * 0.5F;
      best_width = width;
      best_height = height;
    }
  }
  const double learning_rate = best_penalty * best_score * update_rate;
  State updated{
      std::clamp(state.center_x + best_cx / scale_z, 0.0,
                 static_cast<double>(frame_width)),
      std::clamp(state.center_y + best_cy / scale_z, 0.0,
                 static_cast<double>(frame_height)),
      std::clamp(state.width * (1.0 - learning_rate) +
                     best_width / scale_z * learning_rate,
                 10.0, static_cast<double>(frame_width)),
      std::clamp(state.height * (1.0 - learning_rate) +
                     best_height / scale_z * learning_rate,
                 10.0, static_cast<double>(frame_height)),
  };
  return {updated, best_score, measure_response(response, grid, best_index, best_score)};
}

}  // namespace nanotrack::precise
