#pragma once

#include "long_term_types.hpp"

#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace nanotrack {

// Historical patches and the previous frame's surrounding context are
// committed with the selected primary observation, never with a retry.
class AppearanceHistory {
 public:
  explicit AppearanceHistory(int confirmations = 3, float shrink_ratio = 0.0F,
                                float step_ratio = 1.0F)
      : confirmations_(confirmations), shrink_ratio_(shrink_ratio), step_ratio_(step_ratio) {}

  bool propose(const cv::Mat& image, const BBox& box, std::uint64_t frame,
               bool check_translation = false) {
    pending_.reset();
    const cv::Rect roi = cv::Rect(cvRound(box.x), cvRound(box.y),
                                  cvRound(box.width), cvRound(box.height)) &
                         cv::Rect(0, 0, image.cols, image.rows);
    if (roi.width < 2 || roi.height < 2) return false;
    Sample sample;
    sample.box = box;
    cv::Mat resized, ycc;
    cv::resize(image(roi), resized, cv::Size(32, 32));
    cv::cvtColor(resized, ycc, cv::COLOR_BGR2YCrCb);
    cv::extractChannel(ycc, sample.gray, 0);
    const int bins[] = {16, 16, 16};
    const int channels[] = {0, 1, 2};
    const float range[] = {0, 256};
    const float* ranges[] = {range, range, range};
    cv::calcHist(&ycc, 1, channels, cv::Mat(), sample.histogram, 3, bins, ranges);
    sample.histogram *= 1.0F / 1024.0F;
    const bool adjacent = last_frame_ && *last_frame_ + 1 == frame;
    const bool ready = adjacent && history_.size() == kHistory;
    const bool weak_texture = ready && shrink_ratio_ > 0.0F &&
        contracted(sample, history_[kHistory - 8], history_.front()) &&
        texture_lost(sample, history_[kHistory - 8]) && texture_lost(sample, history_.front());
    const bool sparse_loss = weak_texture && prior_weak_texture_ &&
        no_correspondence(history_[kHistory - 3], sample) &&
        no_correspondence(history_[kHistory - 8], sample) &&
        no_correspondence(history_.front(), sample);
    const bool mismatch = ready && (sparse_loss || (holding_ && weak_texture) ||
        (different(sample, history_[kHistory - 8]) && different(sample, history_.front())));
    const int clean = mismatch || !adjacent ? 0 : std::min(clean_ + 1, confirmations_);
    const bool hold = adjacent && (sparse_loss || (mismatch && prior_mismatch_) ||
                                   (holding_ && clean < confirmations_));
    pending_ = Pending{std::move(sample), frame, adjacent, mismatch, clean, hold, weak_texture,
                       check_translation ? surroundings(image, box) : cv::Mat{}};
    return hold;
  }

  // A similar car can give a strong response. Require independent support
  // outside the car and compare with staying at the previous image location.
  SceneSupport scene_support(const cv::Mat& image) const {
    if (!pending_ || !pending_->adjacent || pending_->mismatch || pending_->hold ||
        prior_mismatch_ || holding_ || history_.size() != kHistory ||
        previous_context_.empty() || pending_->context.empty()) return SceneSupport::kNone;
    const auto& now = pending_->sample;
    const auto& prior = history_.back();
    const auto& a = prior.box;
    const auto& b = now.box;
    const float dx = b.x - a.x + 0.5F * (b.width - a.width);
    const float dy = b.y - a.y + 0.5F * (b.height - a.height);
    const float step = std::hypot(dx, dy) / std::sqrt(a.width * a.height);
    if (step > 1.50F ||
        std::fabs(b.width - a.width) > 0.10F * a.width ||
        std::fabs(b.height - a.height) > 0.10F * a.height) return SceneSupport::kNone;
    if (!textured(previous_context_) || !textured(pending_->context)) return SceneSupport::kNone;
    const double shifted = correlation(previous_context_, pending_->context);
    if (shifted < 0.85) return SceneSupport::kNone;
    const auto fixed = surroundings(image, a);
    if (fixed.empty() || !textured(fixed)) return SceneSupport::kNone;
    const double gain = shifted - correlation(previous_context_, fixed);
    const bool pan = step >= 0.10F && gain >= 0.10;
    // With small displacements a static background is often just as good.
    // Demand tighter appearance agreement and supply position only. Never
    // use this weaker conclusion to avoid entering suspicion or search.
    if (!pan && (step >= 0.20F || shifted < 0.90 || gain < -0.02))
      return SceneSupport::kNone;
    if (!textured(prior.gray) || !textured(now.gray) ||
        !textured(history_[kHistory - 8].gray) || !textured(history_.front().gray))
      return SceneSupport::kNone;
    const double adjacent_min = pan ? 0.85 : 0.90;
    const double history_min = pan ? 0.70 : 0.80;
    if (similarity(now.gray, prior.gray) < adjacent_min ||
        similarity(prior.gray, now.gray) < adjacent_min ||
        similarity(now.gray, history_[kHistory - 8].gray) < history_min ||
        similarity(now.gray, history_.front().gray) < history_min)
      return SceneSupport::kNone;
    return pan ? SceneSupport::kTranslation : SceneSupport::kPosition;
  }

  void finish(bool advanced, bool accepted) {
    // A pre-existing uncertainty episode must not inherit a reference
    // window built before it. During our own hold, freeze that reference.
    if (!advanced || !pending_ || (!accepted && !pending_->hold)) {
      reset();
      return;
    }
    if (!pending_->adjacent) history_.clear();
    last_frame_ = pending_->frame;
    prior_mismatch_ = pending_->mismatch;
    prior_weak_texture_ = pending_->weak_texture;
    holding_ = pending_->hold;
    clean_ = pending_->clean;
    previous_context_.release();
    if (accepted && !pending_->mismatch) {
      previous_context_ = std::move(pending_->context);
      if (history_.size() == kHistory) history_.pop_front();
      history_.push_back(std::move(pending_->sample));
    }
    pending_.reset();
  }

  void reset() {
    history_.clear();
    previous_context_.release();
    pending_.reset();
    last_frame_.reset();
    prior_mismatch_ = false;
    prior_weak_texture_ = false;
    holding_ = false;
    clean_ = 0;
  }

 private:
  struct Sample {
    cv::Mat gray;
    cv::Mat histogram;
    BBox box;
  };
  struct Pending {
    Sample sample;
    std::uint64_t frame;
    bool adjacent;
    bool mismatch;
    int clean;
    bool hold;
    bool weak_texture;
    cv::Mat context;
  };
  // Normalize a 3x neighbourhood. Exclude the inner 1.5x extent so a
  // moving target on a static background cannot corroborate its own jump.
  static cv::Mat surroundings(const cv::Mat& image, const BBox& box) {
    const int w = cvRound(box.width), h = cvRound(box.height);
    const cv::Rect region(cvRound(box.x) - w, cvRound(box.y) - h, 3 * w, 3 * h);
    if (w < 2 || h < 2 || region.x < 0 || region.y < 0 ||
        region.br().x > image.cols || region.br().y > image.rows) return {};
    cv::Mat patch, gray;
    cv::resize(image(region), patch, cv::Size(96, 96));
    cv::cvtColor(patch, gray, cv::COLOR_BGR2GRAY);
    cv::Mat ring(48, 144, CV_8U);
    gray.rowRange(0, 24).copyTo(ring(cv::Rect(0, 0, 96, 24)));
    gray.rowRange(72, 96).copyTo(ring(cv::Rect(0, 24, 96, 24)));
    gray(cv::Rect(0, 24, 24, 48)).copyTo(ring(cv::Rect(96, 0, 24, 48)));
    gray(cv::Rect(72, 24, 24, 48)).copyTo(ring(cv::Rect(120, 0, 24, 48)));
    return ring;
  }
  static bool textured(const cv::Mat& patch) {
    cv::Scalar mean, deviation;
    cv::meanStdDev(patch, mean, deviation);
    return deviation[0] >= 5.0;
  }
  static double correlation(const cv::Mat& a, const cv::Mat& b) {
    cv::Mat score;
    cv::matchTemplate(a, b, score, cv::TM_CCOEFF_NORMED);
    return score.at<float>(0, 0);
  }
  static double similarity(const cv::Mat& image, const cv::Mat& reference) {
    cv::Mat scores;
    cv::matchTemplate(image, reference(cv::Rect(5, 5, 22, 22)), scores, cv::TM_CCOEFF_NORMED);
    double best = 0;
    cv::minMaxLoc(scores, nullptr, &best);
    return best;
  }
  static bool texture_lost(const Sample& current, const Sample& prior) {
    return similarity(current.gray, prior.gray) < 0.5 &&
           similarity(prior.gray, current.gray) < 0.5;
  }
  static bool different(const Sample& current, const Sample& prior) {
    return cv::compareHist(current.histogram, prior.histogram, cv::HISTCMP_INTERSECT) < 0.5 &&
           texture_lost(current, prior);
  }
  bool contracted(const Sample& now, const Sample& a, const Sample& b) const {
    const auto& last = history_.back().box;
    // A new hold needs ongoing contraction. Once held, the reference
    // is frozen and a stationary obstruction may still cover the target.
    const auto smaller = [&](float observed, float previous, float first, float second) {
      return observed <= shrink_ratio_ * std::min(first, second) &&
             (holding_ || observed <= step_ratio_ * previous);
    };
    return smaller(now.box.width, last.width, a.box.width, b.box.width) ||
           smaller(now.box.height, last.height, a.box.height, b.box.height);
  }
  // Check only the normalized target regions. Textureless references are
  // inconclusive. One surviving corner is sufficient to veto this signal.
  static bool no_correspondence(const Sample& earlier, const Sample& current) {
    cv::Mat old_patch, patch;
    cv::resize(earlier.gray, old_patch, cv::Size(48, 48));
    cv::resize(current.gray, patch, cv::Size(48, 48));
    cv::Mat mask = cv::Mat::zeros(48, 48, CV_8U);
    mask(cv::Rect(4, 4, 40, 40)).setTo(255);
    std::vector<cv::Point2f> points, forward, back;
    cv::goodFeaturesToTrack(old_patch, points, 24, 0.015, 4, mask, 5);
    if (points.size() < 4) return false;
    std::vector<uchar> ok, reverse_ok;
    std::vector<float> error;
    const cv::TermCriteria stop(cv::TermCriteria::COUNT | cv::TermCriteria::EPS, 15, 0.03);
    const cv::Size window(13, 13);
    cv::calcOpticalFlowPyrLK(old_patch, patch, points, forward, ok, error, window, 2, stop);
    cv::calcOpticalFlowPyrLK(patch, old_patch, forward, back, reverse_ok,
                             cv::noArray(), window, 2, stop);
    for (std::size_t i = 0; i < points.size(); ++i) {
      if (ok[i] && reverse_ok[i] && error[i] <= 20.0F &&
          cv::Rect2f(0, 0, 48, 48).contains(forward[i]) &&
          cv::norm(forward[i] - points[i]) <= 12.0 &&
          cv::norm(back[i] - points[i]) <= 1.5) return false;
    }
    return true;
  }
  static constexpr std::size_t kHistory = 18;
  std::deque<Sample> history_;
  cv::Mat previous_context_;
  std::optional<Pending> pending_;
  std::optional<std::uint64_t> last_frame_;
  bool prior_mismatch_ = false;
  bool prior_weak_texture_ = false;
  int confirmations_;
  float shrink_ratio_;
  float step_ratio_;
  bool holding_ = false;
  int clean_ = 0;
};

}  // namespace nanotrack
