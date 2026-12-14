#pragma once

#include "long_term_controller.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace nanotrack {

// Describes a single detector-led verification crop. The runtime alone
// decides whether it can request a new template and commit its slot.
struct RecoveryGrowth {
  BBox motion;
  BBox probe;

  // A detector box spanning both the occluder and the target can stretch
  // just one axis. Retain the candidate centre but sample at the trusted
  // size. The verifier still sees the original candidate and both heads.
  static std::optional<BBox> verification_crop(const SearchPlan& plan, FrameSize frame) {
    if (plan.tracking_phase != TrackingPhase::kSearching ||
        plan.detector_target_mode != DetectorTargetMode::kFullObject ||
        plan.hypothesis_source != HypothesisSource::kDetector ||
        !plan.recovery_probe || plan.recovery_probe->source != RecoveryCandidateSource::kDetector ||
        plan.recovery_motion_audit || plan.tentative_visual_crop ||
        !plan.motion_prediction_confident || plan.detector_same_class_ambiguous ||
        plan.detector_same_class_candidates != 1) return std::nullopt;
    const auto& d = plan.predicted_bbox;
    const auto& m = plan.motion_predicted_bbox;
    if (!(m.width > 0 && m.height > 0 && d.width > 0 && d.height > 0)) return std::nullopt;
    const float sx = d.width / m.width, sy = d.height / m.height;
    // A change in both dimensions may be real growth or foreshortening.
    if (std::max(sx, sy) <= 1.50F || std::fabs(std::min(sx, sy) - 1.0F) > 0.15F)
      return std::nullopt;
    const float x = d.x + 0.5F * d.width - 0.5F * m.width;
    const float y = d.y + 0.5F * d.height - 0.5F * m.height;
    if (std::hypot(x - m.x, y - m.y) >= 0.5F * std::sqrt(m.width * m.height) ||
        x < 0 || y < 0 || x + m.width > frame.width || y + m.height > frame.height)
      return std::nullopt;
    return BBox{x, y, m.width, m.height};
  }

  static std::optional<RecoveryGrowth> from(const SearchPlan& plan) {
    if (plan.tracking_phase != TrackingPhase::kSearching ||
        plan.detector_target_mode != DetectorTargetMode::kFullObject ||
        !plan.recovery_probe || plan.recovery_probe->source != RecoveryCandidateSource::kDetector ||
        !plan.search_hint || !plan.search_hint->used || plan.detector_same_class_ambiguous ||
        plan.recovery_motion_audit || plan.tentative_visual_crop) return std::nullopt;
    return RecoveryGrowth{plan.motion_predicted_bbox, plan.predicted_bbox};
  }

  bool blend(const BBox& box, FrameSize size, const std::vector<float>& recent,
             std::vector<float>& fresh) const {
    // Only a joint increase with similar aspect is evidence of scale
    // inflation. A turn or a partial crop needs its own new template.
    if (!(motion.width > 0 && motion.height > 0 &&
          probe.width > 0 && probe.height > 0 &&
          box.width > motion.width * 1.10F && box.height > motion.height * 1.10F &&
          box.x > 0 && box.y > 0 && box.x + box.width < size.width &&
          box.y + box.height < size.height) || fresh.empty() || fresh.size() != recent.size())
      return false;
    for (const auto& ref : {motion, probe}) {
      const float sx = box.width / ref.width, sy = box.height / ref.height;
      if (std::max(sx, sy) > 1.15F * std::min(sx, sy) ||
          std::max(sx, sy) > 1.5F || std::min(sx, sy) < 1.0F) return false;
    }
    double dot = 0, old_norm = 0, new_norm = 0;
    for (std::size_t i = 0; i < fresh.size(); ++i) {
      const double a = recent[i], b = fresh[i];
      dot += a * b;
      old_norm += a * a;
      new_norm += b * b;
    }
    if (!(dot > 0 && dot >= 0.5 * std::sqrt(old_norm * new_norm))) return false;
    for (std::size_t i = 0; i < fresh.size(); ++i)
      fresh[i] = 0.75F * recent[i] + 0.25F * fresh[i];
    return true;
  }
};

}  // namespace nanotrack
