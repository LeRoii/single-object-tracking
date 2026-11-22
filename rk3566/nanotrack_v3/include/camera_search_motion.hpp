#pragma once

#include "tracker_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace nanotrack {

// Cumulative image translation in original-frame pixels. An epoch change
// means the image registration lost continuity; offsets cannot cross epochs.
struct CameraTranslation {
  std::uint64_t epoch = 0;
  double x = 0.0;
  double y = 0.0;
  bool valid = false;
};

struct SearchMotionHint {
  BBox bbox{};
  std::int64_t source_timestamp_ms = 0;
  std::int64_t timestamp_ms = 0;
  float velocity_x = 0.0F;
  float velocity_y = 0.0F;
  // Full projected extent before translating the search crop inside the frame.
  std::optional<BBox> unclipped_bbox = std::nullopt;
};

// Estimates target translation relative to the scene from accepted, reliable,
// motion-update-valid, uncensored observations only. Search predictions never train it.
// No image/GT/target-class dependency and no observation/control authorization.
class CameraSearchMotion {
 public:
  void clear() { *this = CameraSearchMotion{}; }

  void advance(std::int64_t time, const std::optional<CameraTranslation>& camera,
               std::int64_t max_gap_ms) {
    if (!camera || !camera->valid || !std::isfinite(camera->x) ||
        !std::isfinite(camera->y)) {
      clear();
      return;
    }
    if (camera_ && (camera_->epoch != camera->epoch || time <= time_ ||
                    time - time_ > max_gap_ms)) clear();
    camera_vx_ = camera_ ? (camera->x - camera_->x) * 1000.0 / (time - time_) : 0.0;
    camera_vy_ = camera_ ? (camera->y - camera_->y) * 1000.0 / (time - time_) : 0.0;
    camera_ = camera;
    time_ = time;
  }

  bool observe(const BBox& box) {
    if (!camera_ || frozen_ || !std::isfinite(box.x) || !std::isfinite(box.y) ||
        !std::isfinite(box.width) || !std::isfinite(box.height) ||
        box.width <= 0.0F || box.height <= 0.0F) return false;
    if (!samples_.empty() && time_ <= samples_.back().time) return false;
    while (!samples_.empty() && time_ - samples_.front().time > 1000) {
      samples_.pop_front();
    }
    samples_.push_back({time_, box.x + .5 * box.width - camera_->x,
                       box.y + .5 * box.height - camera_->y, box});
    while (samples_.size() > 64) samples_.pop_front();
    return true;
  }

  void begin_search() {
    if (frozen_) return;
    frozen_ = true;
    if (!camera_ || samples_.size() < 4 || time_ - samples_.back().time > 1334) return;
    std::vector<double> xs, ys;
    for (std::size_t i = 0; i < samples_.size(); ++i) {
      for (std::size_t j = i + 1; j < samples_.size(); ++j) {
        const auto dt = samples_[j].time - samples_[i].time;
        if (dt < 267) continue;
        xs.push_back((samples_[j].x - samples_[i].x) * 1000.0 / dt);
        ys.push_back((samples_[j].y - samples_[i].y) * 1000.0 / dt);
      }
    }
    if (xs.empty()) return;
    const double vx = median(xs), vy = median(ys);
    xs.clear(); ys.clear();
    const auto& last = samples_.back();
    for (const auto& sample : samples_) {
      const double dt = (last.time - sample.time) / 1000.0;
      xs.push_back(sample.x + vx * dt);
      ys.push_back(sample.y + vy * dt);
    }
    const double x = median(xs), y = median(ys);
    // A robust fit is not useful when accepted history itself is incoherent.
    std::vector<double> residuals;
    for (std::size_t i = 0; i < xs.size(); ++i) {
      residuals.push_back(std::hypot(xs[i] - x, ys[i] - y));
    }
    if (median(residuals) > .25 * std::hypot(last.box.width, last.box.height)) return;
    model_ = Model{last.time, x, y, vx, vy, last.box};
  }

  // Keep image registration, but discard target history after reacquisition.
  void end_search() {
    samples_.clear();
    model_.reset();
    frozen_ = false;
  }

  std::optional<SearchMotionHint> prediction(int width, int height) const {
    if (width <= 0 || height <= 0 || !camera_ || !model_ || time_ < model_->time) return std::nullopt;
    const double dt = (time_ - model_->time) / 1000.0;
    const double x = model_->x + model_->vx * dt + camera_->x;
    const double y = model_->y + model_->vy * dt + camera_->y;
    const double vx = model_->vx + camera_vx_, vy = model_->vy + camera_vy_;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(vx) ||
        !std::isfinite(vy) || std::hypot(vx, vy) > std::hypot(width, height)) {
      return std::nullopt;
    }
    // Retain the trusted size, translating it to the image boundary if needed.
    const float w = std::min(model_->box.width, static_cast<float>(width));
    const float h = std::min(model_->box.height, static_cast<float>(height));
    const BBox box{static_cast<float>(std::clamp(x - .5 * w, 0.0, double(width - w))),
                   static_cast<float>(std::clamp(y - .5 * h, 0.0, double(height - h))), w, h};
    SearchMotionHint hint{box, model_->time, time_, float(vx), float(vy)};
    const BBox raw{float(x - .5 * w), float(y - .5 * h), w, h};
    if (std::isfinite(raw.x) && std::isfinite(raw.y)) hint.unclipped_bbox = raw;
    return hint;
  }

 private:
  struct Sample { std::int64_t time; double x, y; BBox box; };
  struct Model { std::int64_t time; double x, y, vx, vy; BBox box; };
  static double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const auto n = values.size();
    return n % 2 ? values[n / 2] : .5 * (values[n / 2 - 1] + values[n / 2]);
  }
  std::deque<Sample> samples_;
  std::optional<CameraTranslation> camera_;
  std::optional<Model> model_;
  std::int64_t time_ = 0;
  double camera_vx_ = 0.0, camera_vy_ = 0.0;
  bool frozen_ = false;
};

}  // namespace nanotrack
