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
constexpr const char* vehicle_v6_sha = "2e35228ba84d179771c28318f8fe5fbc3539a1fe961820a9651ab30ca89f3399";
constexpr const char* vehicle_v7_sha = "865fe11b65f01dd5780d1ff50ad1ba5491acc5e8ba7869f7ae35b6a3d172826d";
constexpr const char* staged_manifest_sha = "82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254";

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

// Keep diagnostic I/O outside the callbacks. The public tracking box and
// control source are already recorded on ASYNC_FRAME with the same id.
struct VehicleDiagnostic {
  const char *gate, *change, *recovery, *transition;
  TemplateAction action;
  TemplateTransitionResult result;
  TemplateKind selected;
  bool present, valid, authorized, reused;
  std::uint64_t transaction;
  BBox prediction;
  std::optional<ResponseMetrics> recent;
  std::optional<BBox> decoded;

  explicit VehicleDiagnostic(const RuntimeFrameResult& r)
      : gate(r.output.motion_gate_reason), change(r.output.state_change_reason),
        recovery(r.output.recovery_reason), transition(r.output.template_transition_reason),
        action(r.output.template_action), result(r.output.template_transition_result),
        selected(r.output.selected_template), present(r.output.observation_present),
        valid(r.output.observation_valid), authorized(r.output.motion_control_authorized),
        reused(r.template_heads.safe_reused_recent),
        transaction(r.output.template_transition ? r.output.template_transition->transaction_id : 0),
        prediction(r.plan.motion_predicted_bbox) {
    for (const auto& obs : r.observations) {
      if (obs.template_kind != TemplateKind::kRecent) continue;
      recent = obs.metrics;
      decoded = obs.decoded_bbox;
      break;
    }
  }

  void write(int index, int frame) const {
    std::cout << "VEHICLE_DIAG id=" << index*frames+frame+1 << " frame=" << frame
              << " target=car_" << std::setfill('0') << std::setw(3) << index+1 << std::setfill(' ')
              << " motion_gate_reason=" << gate << " state_change_reason=" << change
              << " recovery_reason=" << recovery << " template_transition_reason=" << transition
              << " template_action=" << to_string(action) << " template_transition_result=" << to_string(result)
              << " selected_template=" << to_string(selected) << " observation_present=" << present
              << " observation_valid=" << valid << " motion_control_authorized=" << authorized
              << " safe_reused_recent=" << reused
              << " template_transaction=" << transaction
              << " prediction_x=" << prediction.x << " prediction_y=" << prediction.y
              << " prediction_w=" << prediction.width << " prediction_h=" << prediction.height;
    if (recent)
      std::cout << " recent_score=" << recent->raw_score << " recent_peak_margin=" << recent->peak_margin;
    if (decoded)
      std::cout << " recent_width=" << decoded->width << " recent_height=" << decoded->height;
    std::cout << '\n';
  }
};

void episode(int index, const std::string& path, const BBox& seed, LongTermRuntime& runtime,
             Concurrent& detector, const ControllerConfig& cfg,
             bool paced = false, bool vehicle = false) {
  cv::VideoCapture cap(path);
  cv::Mat image;
  std::vector<Sample> samples;
  samples.reserve(frames);
  std::vector<VehicleDiagnostic> diagnostics;
  if (vehicle) diagnostics.reserve(frames-1);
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
      if (vehicle) diagnostics.emplace_back(result);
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
  for (std::size_t j = 0; j < diagnostics.size(); ++j)
    diagnostics[j].write(index, static_cast<int>(j)+1);
  std::cout.flush();
}
}  // namespace

int main(int argc, char** argv) {
  try {
    const bool paced = argc == 10 && std::string(argv[9]) == "--offline-30hz";
    if (argc != 9 && !paced)
      throw std::invalid_argument("expected video seeds tracker-dir controller model manifest labels rounds [--offline-30hz]");
    // The unpaced benchmark retains its original fixed controller. Only
    // the offline vehicle comparison can use the two extra profiles.
    const auto actual_controller_sha = sha256_file(argv[4]);
    const bool vehicle = paced && (actual_controller_sha == vehicle_v6_sha ||
                                   actual_controller_sha == vehicle_v7_sha);
    if (sha256_file(argv[1]) != video_sha || sha256_file(argv[2]) != seeds_sha ||
        (actual_controller_sha != controller_sha && !vehicle))
      throw std::invalid_argument("wrong video, seeds or controller");
    if (vehicle && sha256_file(argv[6]) != staged_manifest_sha)
      throw std::invalid_argument("vehicle replay requires the original staged Road3 manifest");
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
    if (vehicle && (engine->manifest_sha256() != staged_manifest_sha ||
                    !engine->detector_profile().tiered_recovery() ||
                    sha256_file(argv[4]) != actual_controller_sha))
      throw std::runtime_error("vehicle replay profile changed");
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
              << " video=" << video_sha << " controller=" << actual_controller_sha << " seeds=" << seeds_sha
              << " opencv=" << CV_VERSION << " rounds=" << rounds << " host=" << host
              << " stale_ms=" << controller.detector_stale_ms << " camera=off";
    if (paced) std::cout << " pod=1 tracker=" << sha256_file(std::string(argv[3])+"/manifest.json");
    std::cout << "\nASYNC_RUNTIME " << engine->api_version() << '\n'
              << "ASYNC_DRIVER " << engine->driver_version() << '\n';
    Concurrent detector(std::move(engine), host);
    // Runtime and tracker share a template transaction sequence. Reinitialize
    // them together for each target so stale IDs are never issued again.
    LongTermRuntime runtime(controller, tracker, detector, classes);
    // Warm up one complete trajectory before the ten-car rounds.
    if (!paced) episode(0, argv[1], seeds.front(), runtime, detector, controller);
    for (int i = 0; i < rounds*10; ++i)
      episode(i+!paced, argv[1], seeds[i%10], runtime, detector, controller, paced, vehicle);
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
