// Replay the exact automatic-class and seed gates. Only the detector batch
// and inert tracker are fixtures. A fixed batch is not a re-crop per click.
#include "long_term_runtime.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace nanotrack;

class BatchSource final : public DetectorAdapter {
 public:
  std::vector<DetectorCandidate> boxes;
  bool available() const override { return true; }
  bool can_submit() const override { return !pending_; }
  void submit(const ImageView&, const DetectorRequest& request) override {
    if (pending_ || request.purpose != DetectorRequestPurpose::kInitialization)
      throw std::logic_error("unexpected detector request");
    DetectorBatch batch;
    batch.request_id = request.frame_id;
    batch.source_frame_id = request.frame_id;
    batch.source_timestamp_ms = request.timestamp_ms;
    batch.purpose = request.purpose;
    batch.candidates = boxes;
    pending_ = std::move(batch);
  }
  std::optional<DetectorBatch> poll() override {
    auto value = std::move(pending_);
    pending_.reset();
    return value;
  }

 private:
  std::optional<DetectorBatch> pending_;
};

class SeedOnly final : public ShortTermTracker {
 public:
  void initialize(const ImageView&, const BBox& box) override { seed = box; }
  std::vector<TrackerObservation> infer(const ImageView&, const SearchPlan&,
                                         TemplateHeadExecution&) override {
    throw std::logic_error("unexpected tracking in click probe");
  }
  void commit_bbox(const BBox&) override {}
  void restore_bbox(const BBox&) noexcept override {}
  void prepare_recent(const ImageView&, const BBox&, std::uint64_t) override {}
  bool commit_recent(std::uint64_t) noexcept override { return false; }
  bool abort_recent(std::uint64_t) noexcept override { return false; }
  void discard_staged_recent() noexcept override {}
  BBox seed{};
};

void replay() {
  // Translate the 416 crop into a larger frame so a click near a crop
  // boundary still has an unclipped 128x128 initialization box.
  constexpr int offset = 208;
  std::vector<std::uint8_t> pixels(832*832*3, 114);
  ImageView image{pixels.data(), 832, 832, 832*3, 3};
  ControllerConfig config;
  config.detector_aligned_initialization_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.detector_vocabulary = DetectorVocabulary::kRoad3;
  TargetClassRuntimeConfig target;
  target.class_count = 3;
  auto& profile = target.match_config.detector_profile;
  profile.vocabulary = config.detector_vocabulary;
  for (auto& v : profile.initialization)
    if (!(std::cin >> v)) throw std::runtime_error("expected three thresholds");
  profile.validate();
  SeedOnly tracker;
  BatchSource detector;
  LongTermRuntime runtime(config, tracker, detector, target);
  int n = 0;
  std::uint64_t sequence = 0;
  while (std::cin >> n) {
    float cx, cy;
    if (n < 0 || n > 10000 || !(std::cin >> cx >> cy))
      throw std::runtime_error("invalid click");
    detector.boxes.clear();
    for (int i = 0; i < n; ++i) {
      DetectorCandidate c;
      float left, top, right, bottom;
      if (!(std::cin >> c.class_id >> c.confidence >> left >> top >> right >> bottom) ||
          c.class_id < 0 || c.class_id >= 3 || c.confidence < 0 || c.confidence > 1 ||
          left < 0 || top < 0 || right <= left || bottom <= top || right > 416 || bottom > 416)
        throw std::runtime_error("invalid detection");
      c.bbox = {offset+left, offset+top, right-left, bottom-top};
      detector.boxes.push_back(c);
    }
    const BBox roi{offset+cx-64, offset+cy-64, 128, 128};
    ++sequence;
    const auto result = runtime.initialize(image, roi, sequence, sequence*40);
    const auto& chosen = result.target_class.selected_candidate;
    if (!result.detector_error.empty() || !result.batch || result.batch->candidates.size() != detector.boxes.size() ||
        (result.detector_aligned_seed && !chosen) ||
        result.tracker_seed_bbox.x != tracker.seed.x || result.tracker_seed_bbox.y != tracker.seed.y ||
        result.tracker_seed_bbox.width != tracker.seed.width || result.tracker_seed_bbox.height != tracker.seed.height)
      throw std::runtime_error("inconsistent initialization");
    std::cout << sequence << ' ' << (result.detector_aligned_seed ? 1 : 0)
              << ' ' << (chosen ? static_cast<int>(chosen->original_index) : -1)
              << ' ' << result.tracker_seed_reason << '\n';
  }
  if (sequence == 0 || !std::cin.eof()) throw std::runtime_error("empty or invalid input");
}
}  // namespace

int main() {
  try {
    replay();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
