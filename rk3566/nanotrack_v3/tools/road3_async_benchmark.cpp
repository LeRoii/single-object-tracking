// Concurrent NanoTrack/YOLO video diagnostic. No display, camera commands or pod I/O.
// A single worker is shared across all episodes. Never wait inside process_frame.
#include "controller_config.hpp"
#include "long_term_runtime.hpp"
#include "nanotrack_v3.hpp"
#include "sha256.hpp"
#include "yolo_rknn_engine.hpp"

#include <opencv2/videoio.hpp>
#include <sys/resource.h>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

namespace {
using namespace nanotrack;
using Clock = std::chrono::steady_clock;
constexpr int frames = 271;
constexpr const char* video_sha = "eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d";
constexpr const char* seeds_sha = "52fed467a4b9d4bd2a60e6fc285c3b6a255911ed1664fac322c3942f2e4c752b";
constexpr const char* controller_sha = "838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38";

std::int64_t micros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}

// The runtime may poll before submitting a request, after inference, or both.
// Track all returned batches, not only the one retained in frame diagnostics.
class Concurrent final : public DetectorAdapter {
 public:
  explicit Concurrent(std::unique_ptr<DetectorEngine> engine, bool host)
      : detector_(std::move(engine), {host ? std::vector<int>{} : std::vector<int>{4, 5, 6, 7}, true}) {
    calls.reserve(frames);
  }

  struct Call {
    DetectorRequest request;
    std::uint64_t returned = 0;
    std::int64_t age_ms = -1;
    bool drained = false;
  };

  void begin(std::uint64_t frame, std::int64_t time) { frame_ = frame; time_ = time; }

  bool available() const override { return detector_.available(); }
  bool can_submit() const override { return detector_.can_submit(); }

  void submit(const ImageView& image, const DetectorRequest& q) override {
    if (q.frame_id != frame_ || q.timestamp_ms != time_ || q.roi.width != 416 || q.roi.height != 416 ||
        (!calls.empty() && (!calls.back().returned || calls.back().request.frame_id >= frame_)))
      throw std::logic_error("inconsistent concurrent submission");
    detector_.submit(image, q);
    calls.push_back({q});
  }

  std::optional<DetectorBatch> poll() override {
    auto batch = detector_.poll();
    if (!batch) return batch;
    if (calls.empty()) throw std::logic_error("unsolicited result");
    auto& call = calls.back();
    const auto& req = call.request;
    if (call.returned || batch->source_frame_id != req.frame_id ||
        batch->source_timestamp_ms != req.timestamp_ms || batch->purpose != req.purpose ||
        batch->generation != req.generation || batch->request_id != ++serial_ || time_ < req.timestamp_ms)
      throw std::logic_error("wrong concurrent response");
    call.returned = frame_;
    call.age_ms = time_ - req.timestamp_ms;
    return batch;
  }

  // Account for a result completed only after the final frame separately.
  void finish() {
    if (calls.empty()) throw std::runtime_error("missing initialization");
    if (!calls.back().returned) {
      const auto start = micros();
      while (!poll()) {
        if (!available() || micros()-start > 5000000)
          throw std::runtime_error("timeout draining terminal detection");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      calls.back().drained = true;
    }
    if (!detector_.can_submit()) throw std::runtime_error("detector not idle");
    for (const auto& c : calls) {
      const auto& q = c.request;
      std::cout << "ASYNC_CALL id=" << q.frame_id << " purpose=" << static_cast<int>(q.purpose)
                << " x=" << q.roi.x << " y=" << q.roi.y
                << " returned=" << (c.drained ? 0 : c.returned)
                << " age_ms=" << (c.drained ? -1 : c.age_ms) << '\n';
    }
    calls.clear();
  }
  std::vector<Call> calls;

 private:
  YoloDetectorAdapter detector_;
  std::uint64_t serial_ = 0, frame_ = 0;
  std::int64_t time_ = 0;
};

struct Sample {
  std::int64_t begin, end;
  const char* phase;
  BBox box;
  bool accepted, observed, reacquired;
  bool control = false;
  const char* source = "NONE";
  const char* hypothesis = "NONE";
  const char* tier = "none";
  int class_id = -1;
  bool adopted = false;
};

void episode(int index, const std::string& path, const BBox& seed, NanoTrackV3& tracker,
             Concurrent& detector, const ControllerConfig& cfg, const TargetClassRuntimeConfig& classes,
             bool paced = false) {
  LongTermRuntime runtime(cfg, tracker, detector, classes);
  cv::VideoCapture cap(path);
  cv::Mat image;
  std::vector<Sample> samples;
  samples.reserve(frames);
  for (int i = 0; i < frames; ++i) {
    if (!cap.read(image) || image.type() != CV_8UC3 || image.rows != 1080 || image.cols != 1920)
      throw std::runtime_error("unexpected video frame");
    const ImageView view{image.data, image.cols, image.rows, image.step[0], 3};
    const auto id = static_cast<std::uint64_t>(index*frames+i+1);
    // Pace by acquisition, never deliver an artificial burst after a slow frame.
    if (paced && !samples.empty()) {
      const auto delay = samples.back().begin + 33333 - micros();
      if (delay > 0) std::this_thread::sleep_for(std::chrono::microseconds(delay));
    }
    const auto begin = micros();
    const auto ts = begin/1000;
    if (!samples.empty() && ts <= samples.back().begin/1000)
      throw std::runtime_error("non-increasing timestamps");
    detector.begin(id, ts);
    if (i == 0) {
      const auto init = runtime.initialize(view, seed, id, ts);
      if (!init.batch || !init.detector_error.empty())
        throw std::runtime_error("initialization failed: " + init.detector_error);
      samples.push_back({begin, micros(), "INIT", init.tracker_seed_bbox, false, false, false});
      samples.back().class_id = init.target_class.target_class_id.value_or(-1);
      samples.back().adopted = init.detector_aligned_seed;
    } else {
      const auto result = runtime.process_frame(view, id, ts, false);
      if (!result.detector.error.empty()) throw std::runtime_error(result.detector.error);
      if (result.template_slot_revocation &&
          !runtime.acknowledge_template_slot_revocation(result.template_slot_revocation->slot_id))
        throw std::runtime_error("slot acknowledgment failed");
      const auto& o = result.output;
      if (o.frame_id != id || o.timestamp_ms != ts) throw std::runtime_error("wrong frame identity");
      samples.push_back({begin, micros(), to_string(o.tracking_phase), o.tracking_bbox,
                         o.accepted, o.observation_valid, o.reacquired});
      auto& s = samples.back();
      s.control = o.control_valid;
      s.source = to_string(o.control_source);
      s.hypothesis = to_string(o.hypothesis_source);
      s.class_id = result.target_class.target_class_id.value_or(-1);
      const auto& plan = result.plan;
      if (plan.run_tracker && plan.hypothesis_source == HypothesisSource::kDetector &&
          plan.detector_candidate_class_id && plan.detector_candidate_confidence) {
        const int tier = cfg.detector_profile.recovery_tier(
            *plan.detector_candidate_class_id, *plan.detector_candidate_confidence);
        s.tier = tier == 2 ? "strong" : tier == 1 ? "weak" : "none";
      }
    }
  }
  if (cap.read(image)) throw std::runtime_error("extra frame");
  detector.finish();
  int i = 0;
  for (const auto& s : samples) {
    std::cout << "ASYNC_FRAME id=" << index*frames+(++i) << " begin_us=" << s.begin
              << " end_us=" << s.end << " phase=" << s.phase << " accepted=" << s.accepted
              << " observed=" << s.observed << " reacquired=" << s.reacquired
              << " x=" << s.box.x << " y=" << s.box.y << " w=" << s.box.width
              << " h=" << s.box.height;
    if (paced)
      std::cout << " control=" << s.control << " source=" << s.source
                << " hypothesis=" << s.hypothesis << " tier=" << s.tier
                << " target=car_" << std::setfill('0') << std::setw(3) << index+1
                << std::setfill(' ') << " adopted=" << s.adopted << " class=" << s.class_id;
    std::cout << '\n';
  }
  std::cout.flush();
}
}  // namespace

int main(int argc, char** argv) {
  try {
    const bool paced = argc == 10 && std::string(argv[9]) == "--offline-30hz";
    if (argc != 9 && !paced)
      throw std::invalid_argument("expected video seeds tracker-dir controller model manifest labels rounds [--offline-30hz]");
    if (sha256_file(argv[1]) != video_sha || sha256_file(argv[2]) != seeds_sha ||
        sha256_file(argv[4]) != controller_sha)
      throw std::invalid_argument("wrong video, seeds or controller");
    std::ifstream input(argv[2]);
    std::vector<BBox> seeds(10);
    for (auto& s : seeds)
      if (!(input >> s.x >> s.y >> s.width >> s.height))
        throw std::invalid_argument("bad initial seed");
    cv::setNumThreads(1);
    auto controller = load_controller_config(argv[4]);
    NanoTrackV3 tracker(argv[3]);
    YoloRknnEngineConfig cfg;
    cfg.model_path = argv[5];
    cfg.manifest_path = argv[6];
    cfg.labels_path = argv[7];
    auto engine = std::make_unique<YoloRknnEngine>(cfg);
    const bool host = engine->api_version() == "ONNXRuntime" && engine->driver_version() == "x86 CPU";
    if (tracker.api_version() != engine->api_version() || tracker.driver_version() != engine->driver_version())
      throw std::runtime_error("tracker and detector runtime versions disagree");
    const int rounds = std::stoi(argv[8]);
    if (paced ? (rounds != 1 || host) : (rounds < (host ? 0 : 3) || rounds > 12))
      throw std::invalid_argument("use 3-12 rounds on the development board");
    TargetClassRuntimeConfig classes;
    classes.class_count = engine->labels().size();
    classes.match_config.detector_profile = engine->detector_profile();
    controller.detector_vocabulary = engine->detector_profile().vocabulary;
    controller.detector_profile = engine->detector_profile();
    if (classes.class_count != (controller.detector_vocabulary == DetectorVocabulary::kRoad3 ? 3U : 9U)
        || controller.detector_stale_ms != 150)
      throw std::invalid_argument("unexpected vocabulary or stale timeout");
    std::cout << std::fixed << std::setprecision(6)
              << "ASYNC_ID binary=" << sha256_file("/proc/self/exe")
              << " model=" << engine->model_sha256() << " labels=" << engine->labels_sha256()
              << " manifest=" << engine->manifest_sha256() << " classes=" << classes.class_count
              << " video=" << video_sha << " controller=" << controller_sha << " seeds=" << seeds_sha
              << " opencv=" << CV_VERSION << " rounds=" << rounds << " host=" << host
              << " stale_ms=" << controller.detector_stale_ms << " camera=off";
    if (paced) std::cout << " pod=1 tracker=" << sha256_file(std::string(argv[3])+"/manifest.json");
    std::cout << "\nASYNC_RUNTIME " << engine->api_version() << '\n'
              << "ASYNC_DRIVER " << engine->driver_version() << '\n';
    Concurrent detector(std::move(engine), host);
    // Warm up one complete trajectory before the ten-car rounds.
    if (!paced) episode(0, argv[1], seeds.front(), tracker, detector, controller, classes);
    for (int i = 0; i < rounds*10; ++i)
      episode(i+!paced, argv[1], seeds[i%10], tracker, detector, controller, classes, paced);
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) throw std::runtime_error("resource read failed");
    std::cout << "ASYNC_END frames=" << frames*(rounds*10+!paced)
              << " maxrss_kib=" << usage.ru_maxrss << std::endl;
    return std::cout ? 0 : 1;
  } catch (const std::exception& e) {
    std::cerr << "concurrent replay failed: " << e.what() << '\n';
    return 1;
  }
}
