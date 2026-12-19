#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace nanotrack {

// A numeric ID by itself does not identify a rider. In both previous
// vocabularies ID 1 was bicycle, without a required rider.
enum class DetectorVocabulary { kLegacy, kRoad3 };
enum class DetectorRequestPurpose { kNone, kSearchRecovery, kInitialization, kDisplayRefresh,
                                    kVisualOcclusion, kSuspectedValidation };

inline bool road3_labels(const std::vector<std::string>& labels) {
  return labels.size() == 3 && labels[0] == "person" &&
         labels[1] == "rider" && labels[2] == "vehicle";
}

inline bool supports_detector_refresh(DetectorVocabulary vocabulary, int id) {
  return id == 0 || id == 2 || (vocabulary == DetectorVocabulary::kRoad3 && id == 1);
}

struct DetectorProfile {
  DetectorVocabulary vocabulary = DetectorVocabulary::kLegacy;
  std::array<float, 3> candidate{{0.25F, 0.25F, 0.25F}};
  std::array<float, 3> initialization{{0.50F, 0.50F, 0.50F}};
  std::array<float, 3> recovery{{0.25F, 0.25F, 0.25F}};
  bool staged = false;
  std::array<float, 3> assistance{{.25F, .25F, .30F}};
  std::array<float, 3> recovery_strong{{.40F, .50F, .60F}};

  bool tiered_recovery() const { return staged && vocabulary == DetectorVocabulary::kRoad3; }

  int recovery_tier(int id, float score) const {
    if (!tiered_recovery() || id < 0 || id >= 3 || !std::isfinite(score) ||
        score > 1.F || score < recovery[id]) return 0;
    return score >= recovery_strong[id] ? 2 : 1;
  }

  void validate() const {
    if (staged && !tiered_recovery())
      throw std::invalid_argument("staged detection requires Road3");
    for (std::size_t i = 0; i < 3; ++i) {
      if (staged && (!std::isfinite(assistance[i]) || assistance[i] < .001F ||
          assistance[i] >= 1 || !std::isfinite(recovery_strong[i]) ||
          recovery_strong[i] <= recovery[i] || recovery_strong[i] >= 1))
        throw std::invalid_argument("invalid Road3 assistance or strong recovery confidence");
      // Keep all >0.5 contenders in the batch for click ambiguity checks,
      // even if their class has a stricter initialization threshold.
      if (!std::isfinite(candidate[i]) || candidate[i] < .001F || candidate[i] > .50F ||
          !std::isfinite(initialization[i]) || initialization[i] < .50F ||
          initialization[i] >= 1 || !std::isfinite(recovery[i]) ||
          recovery[i] < .25F || recovery[i] >= 1) {
        throw std::invalid_argument("invalid Road3 detector confidence thresholds");
      }
    }
  }

  std::vector<float> detection_floors(DetectorRequestPurpose purpose) const {
    if (vocabulary != DetectorVocabulary::kRoad3) return {};
    if (staged) {
      // Initialization must retain all >.50 contenders for point ambiguity.
      // The stricter per-class adoption threshold is applied by target_class.
      switch (purpose) {
        case DetectorRequestPurpose::kInitialization: return std::vector<float>(3, .50F);
        case DetectorRequestPurpose::kDisplayRefresh:
        case DetectorRequestPurpose::kVisualOcclusion:
        case DetectorRequestPurpose::kSuspectedValidation:
          return {assistance.begin(), assistance.end()};
        case DetectorRequestPurpose::kSearchRecovery:
          return {recovery.begin(), recovery.end()};
        case DetectorRequestPurpose::kNone: return {candidate.begin(), candidate.end()};
      }
    }
    std::vector<float> floors(candidate.begin(), candidate.end());
    if (purpose == DetectorRequestPurpose::kSearchRecovery) {
      for (std::size_t i = 0; i < floors.size(); ++i)
        floors[i] = std::max(floors[i], recovery[i]);
    }
    return floors;
  }
};

}  // namespace nanotrack
