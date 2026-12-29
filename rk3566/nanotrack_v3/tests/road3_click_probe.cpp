// Replay the exact automatic-class and seed gates. Only the detector batch
// and inert tracker are fixtures. In --recrop mode check the request geometry
// against the original frame coordinates before releasing any candidates.
#include "long_term_runtime.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace nanotrack;

class BatchSource final : public DetectorAdapter {
 public:
  std::vector<DetectorCandidate> boxes;
  std::optional<BBox> expected_crop;
  bool available() const override { return true; }
  bool can_submit() const override { return !pending_; }
  void submit(const ImageView&, const DetectorRequest& request) override {
    if (pending_ || request.purpose != DetectorRequestPurpose::kInitialization)
      throw std::logic_error("unexpected detector request");
    if (expected_crop && (request.roi.x != expected_crop->x || request.roi.y != expected_crop->y ||
                          request.roi.width != 416 || request.roi.height != 416))
      throw std::logic_error("runtime requested a different detector crop");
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

void replay(bool recrop, bool legacy) {
  // Translate the 416 crop into a larger frame so a click near a crop
  // boundary still has an unclipped 128x128 initialization box.
  std::vector<std::uint8_t> pixels;
  ControllerConfig config;
  config.detector_aligned_initialization_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.detector_vocabulary = legacy ? DetectorVocabulary::kLegacy : DetectorVocabulary::kRoad3;
  TargetClassRuntimeConfig target;
  target.class_count = legacy ? 9 : 3;
  auto& profile = target.match_config.detector_profile;
  profile.vocabulary = config.detector_vocabulary;
  for (auto& v : profile.initialization)
    if (!(std::cin >> v)) throw std::runtime_error("expected three thresholds");
  profile.validate();
  if (legacy && profile.initialization != DetectorProfile{}.initialization)
    throw std::runtime_error("the nine-class reference uses the original thresholds");
  SeedOnly tracker;
  BatchSource detector;
  LongTermRuntime runtime(config, tracker, detector, target);
  int n = 0;
  std::uint64_t sequence = 0;
  while (std::cin >> n) {
    float cx, cy;
    if (n < 0 || n > 10000 || !(std::cin >> cx >> cy))
      throw std::runtime_error("invalid click");
    int width = 832, height = 832, x = 208, y = 208;
    if (recrop) {
      if (!(std::cin >> width >> height >> x >> y) ||
          width < 416 || width > 8192 || height < 416 || height > 8192 ||
          x < 0 || x > width-416 || y < 0 || y > height-416 ||
          cx < 64 || cy < 64 || cx > 352 || cy > 352)
        throw std::runtime_error("invalid source frame or crop");
      detector.expected_crop = BBox{float(x), float(y), 416.F, 416.F};
    }
    const auto bytes = static_cast<std::size_t>(width)*height*3;
    if (pixels.size() < bytes) pixels.resize(bytes, 114);
    const ImageView image{pixels.data(), width, height, static_cast<std::size_t>(width)*3, 3};
    detector.boxes.clear();
    for (int i = 0; i < n; ++i) {
      DetectorCandidate c;
      float left, top, right, bottom;
      if (!(std::cin >> c.class_id >> c.confidence >> left >> top >> right >> bottom) ||
          c.class_id < 0 || static_cast<std::size_t>(c.class_id) >= target.class_count ||
          c.confidence < 0 || c.confidence > 1 ||
          left < 0 || top < 0 || right <= left || bottom <= top || right > 416 || bottom > 416)
        throw std::runtime_error("invalid detection");
      c.bbox = {x+left, y+top, right-left, bottom-top};
      detector.boxes.push_back(c);
    }
    const BBox roi{x+cx-64, y+cy-64, 128, 128};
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

int main(int argc, char** argv) {
  try {
    const std::string mode = argc == 2 ? argv[1] : "";
    if (argc != 1 && (argc != 2 || (mode != "--recrop" && mode != "--recrop-legacy")))
      throw std::invalid_argument("usage: road3_click_probe [--recrop|--recrop-legacy]");
    replay(argc == 2, mode == "--recrop-legacy");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
