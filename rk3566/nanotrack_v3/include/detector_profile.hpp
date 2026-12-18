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

  void validate() const {
    for (std::size_t i = 0; i < 3; ++i) {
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

  std::vector<float> detection_floors(bool search) const {
    if (vocabulary != DetectorVocabulary::kRoad3) return {};
    std::vector<float> floors(candidate.begin(), candidate.end());
    if (search) {
      for (std::size_t i = 0; i < floors.size(); ++i)
        floors[i] = std::max(floors[i], recovery[i]);
    }
    return floors;
  }
};

}  // namespace nanotrack
