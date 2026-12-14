#pragma once

#include "long_term_runtime.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>

namespace nanotrack {

// A short-lived search prediction. It must not modify the controller's
// motion history, tracker geometry, template slots or recovery evidence.
class LocalSearch {
 public:
  struct Match {
    BBox box;
    double score;
    double margin;
    bool confirmed;
    bool part_consensus = false;
    bool history_consensus = false;
  };

  explicit LocalSearch(const ControllerConfig& config, bool parts = false,
                          bool history = false)
      : max_age_ms_(config.local_recovery_ms),
        consistency_(config.occlusion_confirmation_iou),
        radius_(config.occlusion_motion_residual_threshold), parts_(parts),
        history_(history) {}

  void reset() {
    references_.clear();
    pending_.reset();
    last_frame_.reset();
  }

  std::optional<Match> update(const cv::Mat& frame, const RuntimeFrameResult& result) {
    const auto& out = result.output;
    if (last_frame_ && out.frame_id != *last_frame_ + 1) reset();
    last_frame_ = out.frame_id;
    const auto previous = pending_;
    pending_.reset();
    if (out.reacquired || result.target_class.target_class_id != 2 ||
        out.tracking_phase == TrackingPhase::kInvalid) {
      reset();
      return std::nullopt;
    }
    if (out.tracking_phase == TrackingPhase::kTracking && out.accepted &&
        out.quality == QualityLevel::kReliable && out.selected_template == TemplateKind::kRecent) {
      for (const auto& o : result.observations) {
        if (o.template_kind != TemplateKind::kRecent || !o.decoded_bbox ||
            o.frame_id != out.frame_id || o.appearance_unconfirmed || o.edge_clip) continue;
        const auto& box = *o.decoded_bbox;
        const cv::Rect area(cvRound(box.x), cvRound(box.y), cvRound(box.width), cvRound(box.height));
        if (area.width < 8 || area.height < 8 || (area & cv::Rect(cv::Point(), frame.size())) != area)
          break;
        cv::Mat patch, gray;
        cv::resize(frame(area), patch, {32, 32});
        cv::cvtColor(patch, gray, cv::COLOR_BGR2GRAY);
        if (references_.size() == kHistory) references_.pop_front();
        references_.push_back({out.timestamp_ms, std::move(gray)});
        break;
      }
      return std::nullopt;
    }
    if (out.tracking_phase != TrackingPhase::kSearching || out.accepted ||
        !out.motion_prediction_confident || references_.size() != kHistory ||
        out.timestamp_ms < references_.back().time ||
        out.timestamp_ms - references_.back().time > max_age_ms_ ||
        references_.back().time - references_.front().time > max_age_ms_)
      return std::nullopt;

    const auto& motion = result.plan.motion_predicted_bbox;
    if (!(motion.width >= 8 && motion.height >= 8 && motion.width <= frame.cols / 3.0F &&
          motion.height <= frame.rows / 3.0F)) return std::nullopt;
    const cv::Rect area(cvRound(motion.x - motion.width), cvRound(motion.y - motion.height),
                        cvRound(3 * motion.width), cvRound(3 * motion.height));
    if ((area & cv::Rect(cv::Point(), frame.size())) != area) return std::nullopt;
    cv::Mat patch, grid;
    cv::resize(frame(area), patch, {96, 96});
    cv::cvtColor(patch, grid, cv::COLOR_BGR2GRAY);
    const auto& recent = references_[kHistory - 8].gray;
    const auto& older = references_.front().gray;
    auto match = locate(grid, recent, older, area, motion, radius_, {4, 4, 24, 24}, false);
    if (match) {
      match->confirmed = previous && bbox_iou(*previous, match->box) >= consistency_;
      pending_ = match->box;
    }
    // During emergence the leading part can be recognizable while the
    // rest is still hidden. Do not replace an established whole-core match.
    if (parts_ && !(match && match->confirmed)) {
      const float vx = out.motion_velocity_x, vy = out.motion_velocity_y;
      const float speed = std::hypot(vx, vy);
      if (!(speed > 0)) return match;
      const auto directional = [&]() -> std::optional<Match> {
        const bool vertical = std::fabs(vy) > std::fabs(vx);
        const cv::Rect front = vertical ? cv::Rect{4, vy > 0 ? 16 : 4, 24, 12}
                                        : cv::Rect{vx > 0 ? 16 : 4, 4, 12, 24};
        const cv::Rect middle = vertical ? cv::Rect{8, 4, 16, 24} : cv::Rect{4, 8, 24, 16};
        auto leading = locate(grid, recent, older, area, motion, radius_, front, true);
        if (!leading) return std::nullopt;
        auto center = locate(grid, recent, older, area, motion, radius_, middle, true);
        if (!center || bbox_iou(leading->box, center->box) < consistency_ ||
            (match && bbox_iou(match->box, center->box) < consistency_)) return std::nullopt;
        const float dx = center->box.x - motion.x, dy = center->box.y - motion.y;
        const float distance = std::hypot(dx, dy);
        if (distance <= 0 || dx * vx + dy * vy < 0.8F * distance * speed) return std::nullopt;
        center->confirmed = true;
        center->part_consensus = true;
        center->score = std::min(center->score, leading->score);
        center->margin = std::min(center->margin, leading->margin);
        // The fallback may locate a prediction on this frame only. It cannot
        // count as either of the two consecutive whole-core confirmations.
        return center;
      };
      if (auto part = directional()) return part;
      if (history_) {
        if (auto backup = history_match(grid, area, motion, vx, vy, match)) return backup;
      }
    }
    return match;
  }

  static void publish(const Match& match, RuntimeFrameResult& result, cv::Size frame) {
    auto& out = result.output;
    if (!match.confirmed || out.accepted || out.tracking_phase != TrackingPhase::kSearching)
      return;
    const auto center = [&](const BBox& old) {
      const auto& b = match.box;
      return clip_bbox({b.x + (b.width - old.width) / 2, b.y + (b.height - old.height) / 2,
                        old.width, old.height}, frame.width, frame.height);
    };
    out.tracking_bbox = center(out.tracking_bbox);
    out.display_bbox = center(out.display_bbox);
    out.bbox = out.display_bbox;
    result.adaptive_display.source = DisplayBoxSource::kSearchAppearance;
  }

 private:
  // Near an occlusion the most recent sample can already be contaminated.
  // Two disjoint pairs of earlier samples must independently locate the same
  // unique peak. This evidence never becomes a temporal hit in pending_.
  std::optional<Match> history_match(const cv::Mat& grid, cv::Rect area, const BBox& motion,
                                     float vx, float vy, const std::optional<Match>& current) const {
    const auto pair = [&](int a, int b) {
      return locate(grid, references_[kHistory - a].gray, references_[kHistory - b].gray,
                    area, motion, radius_, {4, 4, 24, 24}, false);
    };
    auto first = pair(12, 18);
    if (!first || (current && bbox_iou(first->box, current->box) < consistency_))
      return std::nullopt;
    const auto second = pair(9, 15);
    if (!second || bbox_iou(first->box, second->box) < consistency_) return std::nullopt;
    const float du = (first->box.x - second->box.x) * 96.0F / area.width;
    const float dv = (first->box.y - second->box.y) * 96.0F / area.height;
    if (std::hypot(du, dv) > 4.0F) return std::nullopt;
    const float dx = first->box.x - motion.x, dy = first->box.y - motion.y;
    const float dist = std::hypot(dx, dy), dot = dx * vx + dy * vy;
    const double score = std::min(first->score, second->score);
    // A change of direction needs stronger matches close to the motion
    // estimate. Never move the prediction against the velocity.
    if (!(dot > 0) || (dot < 0.8F * dist * std::hypot(vx, vy) &&
        (score < 0.70 || dist > 0.5F * std::hypot(motion.width, motion.height))))
      return std::nullopt;
    first->score = score;
    first->margin = std::min(first->margin, second->margin);
    first->confirmed = true;
    first->history_consensus = true;
    return first;
  }

  static std::optional<Match> locate(const cv::Mat& grid, const cv::Mat& recent,
                                     const cv::Mat& older, cv::Rect area,
                                     const BBox& motion, float radius, cv::Rect core,
                                     bool partial) {
    // Require both historical target cores to support the same location.
    cv::Mat a, b;
    cv::Point p, q;
    cv::matchTemplate(grid, recent(core), a, cv::TM_CCOEFF_NORMED);
    cv::matchTemplate(grid, older(core), b, cv::TM_CCOEFF_NORMED);
    cv::minMaxLoc(a, nullptr, nullptr, nullptr, &p);
    cv::minMaxLoc(b, nullptr, nullptr, nullptr, &q);
    if (cv::norm(p - q) > 4) return std::nullopt;
    cv::Mat scores;
    if (partial) cv::addWeighted(a, 0.5, b, 0.5, 0, scores);
    else cv::min(a, b, scores);
    cv::Point peak;
    double score, runner;
    cv::minMaxLoc(scores, nullptr, &score, nullptr, &peak);
    if (partial && (std::min(a.at<float>(peak), b.at<float>(peak)) < 0.50F ||
                    cv::norm(p - peak) > 4 || cv::norm(q - peak) > 4)) return std::nullopt;
    if (score < 0.60) return std::nullopt;
    // A distinct peak at least half an object away indicates ambiguity.
    for (int y = 0; y < scores.rows; ++y) {
      auto* row = scores.ptr<float>(y);
      for (int x = 0; x < scores.cols; ++x) {
        const int dx = x - peak.x, dy = y - peak.y;
        if (dx * dx + dy * dy < 16 * 16) row[x] = -1;
      }
    }
    cv::minMaxLoc(scores, nullptr, &runner);
    if (score - runner < 0.10) return std::nullopt;
    BBox box{area.x + (peak.x + 16 - core.x) * area.width / 96.0F - motion.width / 2,
             area.y + (peak.y + 16 - core.y) * area.height / 96.0F - motion.height / 2,
             motion.width, motion.height};
    if (std::hypot(box.x - motion.x, box.y - motion.y) >
        radius * std::hypot(motion.width, motion.height)) return std::nullopt;
    return Match{box, score, score - runner, false};
  }

  struct Reference {
    std::int64_t time;
    cv::Mat gray;
  };
  static constexpr std::size_t kHistory = 18;
  std::deque<Reference> references_;
  std::optional<std::uint64_t> last_frame_;
  std::optional<BBox> pending_;
  std::int64_t max_age_ms_;
  float consistency_;
  float radius_;
  bool parts_;
  bool history_;
};

}  // namespace nanotrack
