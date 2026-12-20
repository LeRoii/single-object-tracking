// Concurrent NanoTrack/YOLO video diagnostic. No display, camera commands or pod I/O.
// A single worker is shared across all episodes. Never wait inside process_frame.
#include "controller_config.hpp"
#include "long_term_runtime.hpp"
#include "nanotrack_v3.hpp"
#include "sha256.hpp"
#include "yolo_rknn_engine.hpp"
#include "../adapters/a8/control_rect.hpp"
#include "../adapters/a8/host_tracking_status.hpp"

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
constexpr const char* vehicle_v8_sha = "e9e01ec914696b9c01e8e4fec134ae4c4b0ed8b9852848d136a28af0995ef1d6";
constexpr const char* vehicle_v81_sha = "f72bbb7af846aa78fa82f247d1aadee5f9ade0a6609af3070408211e3a20e417";
constexpr const char* vehicle_v82_sha = "8c69e54528dd0a7c236d61a488a2e41b4569219f7d240a3f61b9eef1961a5928";
constexpr const char* vehicle_v83_sha = "8c4312291a8a090077e1e0352399af3223627671564a2efb6b201cef88adc1cb";
constexpr const char* vehicle_v84_sha = "8fc4d65b8da3758bcdf4b749369faa9c8a876458998cda02fa6f3bc3c05ddb52";
constexpr const char* seq_seeds = "c324e14a4f82cc7a6cf49f825a92a3ec9b945ce0ac0767d180b307be785aaee2";
// The MOV headers include samples not delivered by the decoder. Require
// the complete decoded sequence used by the historical fixed-ROI replays.
struct Sequence {
  int number, width, height, count, period_us;
  const char* sha;
};
constexpr Sequence sequences[] = {
    {1, 1280, 720, 2877, 33333, "1b9c01cf41397ea8ae59c46d7ebb54e6b4449b47e36cc70f349285d7fc242c51"},
    {2, 1920, 1080, 2664, 33333, "4d6b96e88bce8eefde5f4ba5e1660129642cd4a961fbfbaa4f53b8453732a808"},
    {3, 1920, 1080, 2477, 33333, "7bcc7d703342604f541b6d2b97aa95d9883ea3d09190289dfa5337095fb4cc8f"},
    {4, 1920, 1080, 708, 33333, "23b94bd249e8109b4a3e61ec22c395147b0aad983bb4f7f0ae92a7bdad1bc6e6"},
    {5, 1280, 720, 478, 33333, "372aa446b266449e4737007baed8eab764fc2a6325f97a65d46e4fb83e3790ba"},
    {6, 1280, 720, 999, 33333, "a126d01a076e2c99487c182eab8486636cc970e314b09e33b2faaa83024d12ab"},
    {7, 2340, 1080, 3364, 41509, "88f46c47169f452e92c5e210be105c7dbd6fdcda1f48a16fdf2e0012b0cd6fe9"},
};

std::string target_name(int index, const Sequence* seq) {
  if (seq) return "seq" + std::to_string(seq->number);
  const std::string number = std::to_string(index + 1);
  return "car_" + std::string(3 - number.size(), '0') + number;
}
constexpr const char* staged_manifest_sha = "82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254";

std::int64_t micros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}

// The runtime may poll before submitting a request, after inference, or both.
// Track all returned batches, not only the one retained in frame diagnostics.
class Concurrent final : public DetectorAdapter {
 public:
  explicit Concurrent(std::unique_ptr<DetectorEngine> engine, bool host, std::uint64_t delay_id)
      : detector_(std::move(engine), {host ? std::vector<int>{} : std::vector<int>{4, 5, 6, 7}, true}),
        delay_id_(delay_id) {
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
    // Offline fault injection: keep one result in the worker until frame +2.
    if (delay_id_ && !calls.empty() && !calls.back().returned &&
        calls.back().request.frame_id == delay_id_ && frame_ < delay_id_ + 2)
      return std::nullopt;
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
  const std::uint64_t delay_id_;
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
  BBox control;
  bool retained, trimmed, blended;
  bool guard, shrink_supported;
  bool suspected_crop, larger_crop, shrink_blended;
  bool control_eased, tracking_eased, refreshed;
  bool tight, fit, host_available;
  nanotrack_adapter::ControlRect rect;
  BBox display;
  std::optional<BBox> support;
  float vx, vy;
  std::int64_t velocity_age;
  std::optional<ResponseMetrics> recent;
  std::optional<BBox> decoded;

  VehicleDiagnostic(const RuntimeFrameResult& r, bool tight_config, int width, int height)
      : gate(r.output.motion_gate_reason), change(r.output.state_change_reason),
        recovery(r.output.recovery_reason), transition(r.output.template_transition_reason),
        action(r.output.template_action), result(r.output.template_transition_result),
        selected(r.output.selected_template), present(r.output.observation_present),
        valid(r.output.observation_valid), authorized(r.output.motion_control_authorized),
        reused(r.template_heads.safe_reused_recent),
        transaction(r.output.template_transition ? r.output.template_transition->transaction_id : 0),
        prediction(r.plan.motion_predicted_bbox), control(r.output.control_bbox),
        retained(r.vehicle_coast_retained), trimmed(r.output.weak_recovery_trail_trimmed),
        blended(r.vehicle_coast_blended), guard(r.plan.suspected_detector_guard),
        shrink_supported(r.plan.vehicle_shrink_supported),
        suspected_crop(r.suspected_detector_crop_applied), larger_crop(r.full_object_crop_applied),
        shrink_blended(r.vehicle_shrink_blended), control_eased(r.vehicle_control_eased),
        tracking_eased(r.vehicle_tracking_eased), refreshed(r.suspected_crop_refreshed),
        tight(r.vehicle_tight_output), fit(r.vehicle_shrink_fit),
        host_available(nanotrack_adapter::host_tracking_available(r)),
        rect(nanotrack_adapter::control_rect(r, tight_config, width, height)),
        display(r.output.display_bbox), support(r.output.recovery_support_reference),
        vx(r.plan.motion_velocity_x), vy(r.plan.motion_velocity_y), velocity_age(r.plan.motion_velocity_age_ms) {
    for (const auto& obs : r.observations) {
      if (obs.template_kind != TemplateKind::kRecent) continue;
      recent = obs.metrics;
      decoded = obs.decoded_bbox;
      break;
    }
  }

  void write(int index, int frame, const std::string& target) const {
    std::cout << "VEHICLE_DIAG id=" << index*frames+frame+1 << " frame=" << frame
              << " target=" << target
              << " motion_gate_reason=" << gate << " state_change_reason=" << change
              << " recovery_reason=" << recovery << " template_transition_reason=" << transition
              << " template_action=" << to_string(action) << " template_transition_result=" << to_string(result)
              << " selected_template=" << to_string(selected) << " observation_present=" << present
              << " observation_valid=" << valid << " motion_control_authorized=" << authorized
              << " safe_reused_recent=" << reused
              << " template_transaction=" << transaction
              << " coast_retained=" << retained << " trail_trimmed=" << trimmed
              << " coast_blended=" << blended
              << " guard=" << guard << " shrink_supported=" << shrink_supported
              << " suspected_crop=" << suspected_crop << " larger_crop=" << larger_crop
              << " shrink_blended=" << shrink_blended
              << " control_eased=" << control_eased << " tracking_eased=" << tracking_eased
              << " crop_refreshed=" << refreshed
              << " tight_output=" << tight << " shrink_fit=" << fit
              << " host_available=" << host_available << " rect0_eased=" << rect.eased
              << " rect0_x=" << rect.x << " rect0_y=" << rect.y
              << " rect0_w=" << rect.width << " rect0_h=" << rect.height
              << " display_x=" << display.x << " display_y=" << display.y
              << " display_w=" << display.width << " display_h=" << display.height
              << " velocity_x=" << vx << " velocity_y=" << vy << " velocity_age_ms=" << velocity_age
              << " control_x=" << control.x << " control_y=" << control.y
              << " control_w=" << control.width << " control_h=" << control.height
              << " prediction_x=" << prediction.x << " prediction_y=" << prediction.y
              << " prediction_w=" << prediction.width << " prediction_h=" << prediction.height;
    if (support)
      std::cout << " support_x=" << support->x << " support_y=" << support->y
                << " support_w=" << support->width << " support_h=" << support->height;
    if (recent)
      std::cout << " recent_score=" << recent->raw_score << " recent_peak_margin=" << recent->peak_margin;
    if (decoded)
      std::cout << " recent_width=" << decoded->width << " recent_height=" << decoded->height
                << " recent_x=" << decoded->x << " recent_y=" << decoded->y;
    std::cout << '\n';
  }
};

void episode(int index, const std::string& path, const BBox& seed, LongTermRuntime& runtime,
             Concurrent& detector, const ControllerConfig& cfg,
             bool paced = false, bool vehicle = false, const Sequence* seq = nullptr) {
  const int count = seq ? seq->count : frames;
  const std::string target = target_name(index, seq);
  cv::VideoCapture cap(path);
  cv::Mat image;
  std::vector<Sample> samples;
  samples.reserve(count);
  std::vector<VehicleDiagnostic> diagnostics;
  if (vehicle) diagnostics.reserve(count-1);
  for (int i = 0; i < count; ++i) {
    if (!cap.read(image) || image.type() != CV_8UC3 ||
        image.rows != (seq ? seq->height : 1080) || image.cols != (seq ? seq->width : 1920))
      throw std::runtime_error("unexpected video frame");
    const ImageView view{image.data, image.cols, image.rows, image.step[0], 3};
    const auto id = static_cast<std::uint64_t>(index*frames+i+1);
    // Pace by acquisition, never deliver an artificial burst after a slow frame.
    if (paced && !samples.empty()) {
      const auto delay = samples.back().begin + (seq ? seq->period_us : 33333) - micros();
      if (delay > 0) std::this_thread::sleep_for(std::chrono::microseconds(delay));
    }
    const auto begin = micros();
    const auto ts = begin/1000;
    if (!samples.empty() && ts <= samples.back().begin/1000)
      throw std::runtime_error("non-increasing timestamps");
    detector.begin(id, ts);
    if (i == 0) {
      const auto init = runtime.initialize(view, seed, id, ts);
      if ((seq ? init.batch.has_value() : !init.batch) || !init.detector_error.empty())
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
      if (vehicle) diagnostics.emplace_back(result, cfg.road3_vehicle_tight_output, image.cols, image.rows);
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
                << " target=" << target << " adopted=" << s.adopted << " class=" << s.class_id;
    std::cout << '\n';
  }
  for (std::size_t j = 0; j < diagnostics.size(); ++j)
    diagnostics[j].write(index, static_cast<int>(j)+1, target);
  std::cout.flush();
}
}  // namespace

int main(int argc, char** argv) {
  try {
    const Sequence* seq = nullptr;
    if ((argc == 11 || argc == 13) && std::string(argv[9]) == "--offline-seq") {
      for (const auto& item : sequences)
        if (std::to_string(item.number) == argv[10]) seq = &item;
    }
    std::uint64_t delay_id = 0;
    if (argc == 13) {
      if (!seq || seq->number != 1 || std::string(argv[11]) != "--delay-frame")
        throw std::invalid_argument("delay injection requires offline seq1");
      const auto frame = std::stoul(argv[12]);
      if (!frame || frame >= 2875 || std::to_string(frame) != argv[12])
        throw std::invalid_argument("invalid zero-based delay frame");
      delay_id = frame + 1;
    }
    const bool paced = seq || (argc == 10 && std::string(argv[9]) == "--offline-30hz");
    if (argc != 9 && !paced)
      throw std::invalid_argument("expected video seeds tracker-dir controller model manifest labels rounds [--offline-30hz | --offline-seq 1..7]");
    const auto actual_controller_sha = sha256_file(argv[4]);
    const bool vehicle = paced && ((!seq && actual_controller_sha == vehicle_v6_sha) ||
                                   actual_controller_sha == vehicle_v7_sha ||
                                   actual_controller_sha == vehicle_v8_sha ||
                                   actual_controller_sha == vehicle_v81_sha ||
                                   actual_controller_sha == vehicle_v82_sha ||
                                   actual_controller_sha == vehicle_v83_sha ||
                                   actual_controller_sha == vehicle_v84_sha);
    const auto video = sha256_file(argv[1]), seed_hash = sha256_file(argv[2]);
    if (video != (seq ? seq->sha : video_sha) || seed_hash != (seq ? seq_seeds : seeds_sha) ||
        (!vehicle && (seq || actual_controller_sha != controller_sha)))
      throw std::invalid_argument("wrong video, seeds or controller");
    if (vehicle && sha256_file(argv[6]) != staged_manifest_sha)
      throw std::invalid_argument("vehicle replay requires the original staged Road3 manifest");
    std::ifstream input(argv[2]);
    std::vector<BBox> seeds(seq ? 7 : 10);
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
    if (seq) classes.requested_class_id = 2;  // Preserve the original fixed vehicle seed.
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
              << " video=" << video << " controller=" << actual_controller_sha << " seeds=" << seed_hash
              << " opencv=" << CV_VERSION << " rounds=" << rounds << " host=" << host
              << " stale_ms=" << controller.detector_stale_ms << " camera=off";
    if (paced) std::cout << " pod=1 tracker=" << sha256_file(std::string(argv[3])+"/manifest.json");
    if (seq) std::cout << " sequence=" << seq->number << " pace_us=" << seq->period_us;
    if (delay_id) std::cout << " delay_id=" << delay_id;
    std::cout << "\nASYNC_RUNTIME " << engine->api_version() << '\n'
              << "ASYNC_DRIVER " << engine->driver_version() << '\n';
    Concurrent detector(std::move(engine), host, delay_id);
    // Runtime and tracker share a template transaction sequence. Reinitialize
    // them together for each target so stale IDs are never issued again.
    LongTermRuntime runtime(controller, tracker, detector, classes);
    // Warm up one complete trajectory before the ten-car rounds.
    if (!paced) episode(0, argv[1], seeds.front(), runtime, detector, controller);
    if (seq) {
      episode(0, argv[1], seeds[seq->number-1], runtime, detector, controller, true, true, seq);
    } else {
      for (int i = 0; i < rounds*10; ++i)
        episode(i+!paced, argv[1], seeds[i%10], runtime, detector, controller, paced, vehicle);
    }
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) throw std::runtime_error("resource read failed");
    std::cout << "ASYNC_END frames=" << (seq ? seq->count : frames*(rounds*10+!paced))
              << " maxrss_kib=" << usage.ru_maxrss << std::endl;
    return std::cout ? 0 : 1;
  } catch (const std::exception& e) {
    std::cerr << "concurrent replay failed: " << e.what() << '\n';
    return 1;
  }
}
