#pragma once

#include "long_term_controller.hpp"
#include "precise_geometry.hpp"
#include "appearance_history.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

namespace nanotrack {

// This state drives only the next visual crop. The controller still owns
// trusted motion, template transactions, acceptance and control validity.
class NativeGeometry {
 public:
  void guard_weak_jumps(float weak_psr, float residual) {
    weak_psr_ = weak_psr;
    residual_ = residual;
  }

  void enable_measured_shape(const ControllerConfig& config) {
    measured_shape_ = true;
    shrink_step_ = config.occlusion_shrink_step_ratio;
    area_tolerance_ = config.display_max_size_step_ratio;
  }

  void enable_appearance(const ControllerConfig& config, bool sparse) {
    appearance_.emplace(config.recovery_confirmation_required,
                        sparse ? config.occlusion_gradual_dimension_ratio : 0.0F,
                        config.occlusion_shrink_step_ratio);
  }

  bool appearance_unconfirmed(const cv::Mat& frame, const BBox& box, std::uint64_t id) {
    return appearance_ && appearance_->propose(frame, box, id, guarded());
  }

  bool guarded() const noexcept { return weak_psr_.has_value(); }

  SceneSupport scene_support(const cv::Mat& frame) const {
    return guarded() && adjacent_ && appearance_ ? appearance_->scene_support(frame)
                                                : SceneSupport::kNone;
  }

  bool reject_weak_jump(const SearchPlan& plan, const TrackerObservation& recent,
                        bool safe_reused_recent) const {
    const bool adjacent_risk = joint_risk_frame_ && plan.frame_id > 0 &&
        *joint_risk_frame_ == plan.frame_id - 1;
    if (!safe_reused_recent || !weak_psr_ ||
        (!suspected_ && !adjacent_risk && plan.tracking_phase != TrackingPhase::kSuspected) ||
        recent.template_kind != TemplateKind::kRecent || recent.metrics.psr >= *weak_psr_)
      return false;
    const auto& motion = plan.motion_predicted_bbox;
    if (motion.width <= 0 || motion.height <= 0) return false;
    const auto& box = recent.bbox;
    const double x = box.x + 0.5 * box.width;
    const double y = box.y + 0.5 * box.height;
    const auto far = [&](double cx, double cy, double w, double h) {
      return std::hypot(x - cx, y - cy) >=
             residual_ * std::sqrt(std::max(1.0, w * h));
    };
    // Stale motion by itself is common on a turn. Require an abrupt jump
    // from the adjacent visual observation as well.
    return far(motion.x + motion.width * 0.5, motion.y + motion.height * 0.5,
               motion.width, motion.height) &&
           far(state_.center_x, state_.center_y, state_.width, state_.height);
  }

  void initialize(const BBox& box) noexcept {
    state_ = {box.x + (box.width - 1.0) / 2.0,
              box.y + (box.height - 1.0) / 2.0, box.width, box.height};
    pending_.reset();
    suspected_ = false;
    joint_risk_frame_.reset();
    adjacent_ = false;
    measurement_.reset();
    if (appearance_) appearance_->reset();
  }

  const precise::State& state() const { return state_; }

  static BBox extent(const precise::State& state) {
    return {static_cast<float>(state.center_x - state.width * 0.5),
            static_cast<float>(state.center_y - state.height * 0.5),
            static_cast<float>(state.width), static_cast<float>(state.height)};
  }

  std::optional<TrackerObservation::EdgeClip> edge_clip(
      const precise::State& proposal, int width, int height) const {
    if (!guarded() || !adjacent_ || proposal.center_x <= 0.0 ||
        proposal.center_y <= 0.0 || proposal.center_x >= width ||
        proposal.center_y >= height) return std::nullopt;
    const auto raw = extent(proposal);
    if (raw.x >= 0 && raw.y >= 0 && raw.x + raw.width <= width &&
        raw.y + raw.height <= height) return std::nullopt;
    const auto previous = extent(state_);
    const bool truncated = previous.x < 0 || previous.y < 0 ||
        previous.x + previous.width > width || previous.y + previous.height > height;
    return TrackerObservation::EdgeClip{raw, clip_bbox(previous, width, height), truncated};
  }

  std::optional<BBox> prior_visual_bbox() const {
    if (!guarded() || !adjacent_) return std::nullopt;
    return extent(state_);
  }

  bool eligible(const SearchPlan& plan) const {
    return plan.primary_tracking_crop && plan.search_scale == 1.0F &&
           (plan.tracking_phase == TrackingPhase::kTracking ||
            plan.tracking_phase == TrackingPhase::kSuspected) &&
           !plan.visual_occlusion_search && !plan.recovery_probe &&
           !plan.detector_candidate_id &&
           plan.template_run_mode != TemplateRunMode::kStagedAndRecent;
  }

  void propose(std::uint64_t frame, std::uint64_t token,
               const precise::State& next) noexcept {
    pending_ = Proposal{frame, token, next};
  }

  // Commit once, after process_frame succeeds. A Safe retry overwrites the
  // proposal without advancing the state. A replaced observation, search or
  // recovery uses the controller's last committed geometry instead.
  bool finish(ControllerOutput& output,
              const std::vector<TrackerObservation>& observations,
              const BBox& committed, FrameSize frame = {}) noexcept {
    const auto selected = std::find_if(observations.begin(), observations.end(), [&](const auto& o) {
      return pending_ && o.frame_id == output.frame_id && o.template_kind == TemplateKind::kRecent &&
             o.search_token == pending_->token;
    });
    const bool advance = pending_ && pending_->frame == output.frame_id &&
        output.observation_present && !output.reacquired &&
        output.selected_template == TemplateKind::kRecent &&
        (output.tracking_phase == TrackingPhase::kTracking ||
         output.tracking_phase == TrackingPhase::kSuspected) && selected != observations.end();
    if (measured_shape_) project_measured_shape(output, advance ? &*selected : nullptr, frame);
    if (advance) {
      state_ = pending_->next;
    } else {
      state_ = {committed.x + committed.width * 0.5,
                committed.y + committed.height * 0.5, committed.width, committed.height};
    }
    pending_.reset();
    // The public phase may lead the controller's internal timer by one frame.
    adjacent_ = advance && output.accepted;
    if (appearance_) appearance_->finish(advance, output.accepted);
    // Both response degradation and a motion outlier can be recorded
    // one frame before the first bad crop puts the controller in SUSPECTED.
    // Do not propagate either signal alone or across a missing frame.
    joint_risk_frame_.reset();
    if (adjacent_ && output.motion_gate_reason &&
        std::string_view(output.motion_gate_reason) == "RESPONSE_AND_INNOVATION_RISK")
      joint_risk_frame_ = output.frame_id;
    suspected_ = output.tracking_phase == TrackingPhase::kSuspected;
    return advance;
  }

 private:
  struct Measurement {
    std::uint64_t frame;
    BBox raw;
    BBox published;
  };
  bool measured_shape_ = false;
  float shrink_step_ = 1.0F;
  float area_tolerance_ = 0.0F;
  std::optional<Measurement> measurement_;

  // Only the selected direct observation may refine a published shape.
  // Keep the controller's center and the separate internal crop unchanged.
  void project_measured_shape(ControllerOutput& out, const TrackerObservation* observation,
                              FrameSize frame) {
    const auto last = measurement_;
    measurement_.reset();
    if (!observation || !observation->decoded_bbox || observation->appearance_unconfirmed ||
        !out.accepted || out.reacquired || out.tracking_phase != TrackingPhase::kTracking ||
        out.selected_template != TemplateKind::kRecent || out.quality != QualityLevel::kReliable ||
        out.accepted_observation_path != AcceptedObservationPath::kDirect) return;
    const auto& raw = *observation->decoded_bbox;
    auto& box = out.tracking_bbox;
    measurement_ = Measurement{out.frame_id, raw, box};
    if (!last || last->frame + 1 != out.frame_id) return;
    const auto& prior = last->raw;
    const auto change = [](float& origin, float& size, float next) {
      origin += 0.5F * (size - next);
      size = next;
    };
    if (observation->edge_clip && observation->edge_clip->prior_truncated) {
      if (bbox_iou(raw, prior) < 0.60F) return;
      const bool vertical = (raw.y == 0 && prior.y == 0) ||
          (raw.y + raw.height == frame.height && prior.y + prior.height == frame.height);
      const bool horizontal = (raw.x == 0 && prior.x == 0) ||
          (raw.x + raw.width == frame.width && prior.x + prior.width == frame.width);
      if (vertical == horizontal) return;
      // The visible, intact side can also shrink. Two measurements must
      // lag their respective outputs and the new one must be smaller.
      const float length = vertical ? raw.width : raw.height;
      const float before = vertical ? prior.width : prior.height;
      if (!(length < before && length < (vertical ? box.width : box.height) &&
            before < (vertical ? last->published.width : last->published.height))) return;
      // The detector envelope can have a different center. Shrinking
      // around it may remove visible content from one side of the object.
      if (vertical) change(box.x, box.width, length);
      else change(box.y, box.height, length);
      return;
    }
    const auto interior = [&](const BBox& b) {
      return b.x > 1 && b.y > 1 && b.width > 0 && b.height > 0 &&
             b.x + b.width < frame.width - 1 && b.y + b.height < frame.height - 1;
    };
    if (!interior(raw) || !interior(prior)) return;
    // When the two axes move in opposite directions at near-constant
    // area, independent rate limiting can erase an aspect change.
    const float area = raw.width * raw.height;
    const float prior_area = prior.width * prior.height;
    if (std::fabs(area - prior_area) > area_tolerance_ * prior_area) return;
    const auto opposed = [&](float narrow, float old_narrow, float limited_narrow,
                             float wide, float old_wide, float limited_wide) {
      return narrow < shrink_step_ * std::min(old_narrow, limited_narrow) &&
             wide > (2.0F - shrink_step_) * std::max(old_wide, limited_wide);
    };
    if (!opposed(raw.width, prior.width, box.width, raw.height, prior.height, box.height) &&
        !opposed(raw.height, prior.height, box.height, raw.width, prior.width, box.width)) return;
    BBox next = box;
    change(next.x, next.width, raw.width);
    change(next.y, next.height, raw.height);
    if (interior(next)) box = next;
  }

  struct Proposal {
    std::uint64_t frame;
    std::uint64_t token;
    precise::State next;
  };
  std::optional<float> weak_psr_;
  float residual_ = 0.0F;
  bool suspected_ = false;
  std::optional<std::uint64_t> joint_risk_frame_;
  bool adjacent_ = false;
  std::optional<AppearanceHistory> appearance_;
  precise::State state_{};
  std::optional<Proposal> pending_;
};

}  // namespace nanotrack
