#pragma once

#include "controller_config.hpp"
#include "motion_estimator.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace nanotrack {

// Only feed accepted tracker centers corroborated by distinct fresh detector
// batches. This estimates velocity, never target identity or control validity.
class CorroboratedMotionHistory {
 public:
  void clear() { samples_.clear(); }

  std::optional<std::pair<float, float>> observe(
      std::int64_t timestamp_ms, const BBox& box, const ControllerConfig& config) {
    if (!samples_.empty() && timestamp_ms <= samples_.back().time) return std::nullopt;
    while (!samples_.empty() &&
           timestamp_ms - samples_.front().time > config.motion_search_confidence_ms) {
      samples_.pop_front();
    }
    samples_.push_back({timestamp_ms, box.x + box.width * .5F,
                       box.y + box.height * .5F});
    while (samples_.size() > 32) samples_.pop_front();
    if (samples_.size() < 3 || timestamp_ms - samples_.front().time <
                                  2 * config.detector_stale_ms) return std::nullopt;
    std::vector<float> xs, ys;
    for (std::size_t i = 0; i < samples_.size(); ++i) {
      for (std::size_t j = i + 1; j < samples_.size(); ++j) {
        const auto elapsed = samples_[j].time - samples_[i].time;
        if (elapsed < std::max<std::int64_t>(1, config.suspicion_clear_ms)) continue;
        xs.push_back((samples_[j].x - samples_[i].x) * 1000.0F / elapsed);
        ys.push_back((samples_[j].y - samples_[i].y) * 1000.0F / elapsed);
      }
    }
    if (xs.empty()) return std::nullopt;
    const float vx = median(xs), vy = median(ys);
    const float diagonal = std::hypot(box.width, box.height);
    if (!std::isfinite(vx) || !std::isfinite(vy) || diagonal <= 0.0F ||
        std::hypot(vx, vy) > config.motion_max_speed_diagonals_per_s * diagonal) {
      return std::nullopt;
    }
    xs.clear(); ys.clear();
    for (const auto& sample : samples_) {
      const float dt = (timestamp_ms - sample.time) / 1000.0F;
      xs.push_back(sample.x + vx * dt);
      ys.push_back(sample.y + vy * dt);
    }
    const float x = median(xs), y = median(ys);
    for (std::size_t i = 0; i < xs.size(); ++i) {
      if (std::hypot(xs[i] - x, ys[i] - y) >
          config.detector_confirmation_center_distance * diagonal) return std::nullopt;
    }
    return std::pair<float, float>{vx, vy};
  }

 private:
  struct Sample { std::int64_t time; float x; float y; };
  std::deque<Sample> samples_;
  static float median(std::vector<float> values) {
    std::sort(values.begin(), values.end());
    const auto n = values.size();
    return n % 2 ? values[n / 2] : .5F * (values[n / 2 - 1] + values[n / 2]);
  }
};

}  // namespace nanotrack
