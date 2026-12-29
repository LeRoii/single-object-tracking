// No board, host camera commands or control I/O. NanoTrack runs in ONNX Runtime.
// The controller receives detections after a reproducible sequence of frame delays.
#include "controller_config.hpp"
#include "../road3_sequences.hpp"
#include "detector_manifest.hpp"
#include "long_term_runtime.hpp"
#include "nanotrack_v3.hpp"
#include "phase_camera_motion.hpp"
#include "sha256.hpp"
#include "simulator.hpp"
#include "tracking_log.hpp"
#include "yolo_detector_adapter.hpp"
#include "yolo_rknn_engine.hpp"

#include <opencv2/videoio.hpp>

#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <vector>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace {
using namespace nanotrack;
namespace fs = std::filesystem;

class FixedDelay final : public DetectorAdapter {
 public:
  FixedDelay(std::unique_ptr<DetectorEngine> engine, std::string schedule, bool trace)
      : worker_(std::move(engine)), schedule_(std::move(schedule)), trace_(trace) {}

  bool available() const override { return worker_.available(); }
  bool can_submit() const override { return !pending_ && worker_.can_submit(); }
  void begin_frame(std::uint64_t frame) { frame_ = frame; }

  void submit(const ImageView& image, const DetectorRequest& request) override {
    try {
      if (!can_submit() || request.frame_id != frame_)
        throw std::logic_error("busy or wrong frame");
      if (trace_)
        std::cout << "HOST_ROI " << frame_ << ' ' << request.roi.width << ' '
                  << request.roi.height << ' ' << static_cast<int>(request.purpose) << '\n';
      worker_.submit(image, request);
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (!(pending_ = worker_.poll())) {
        if (!available() || std::chrono::steady_clock::now() >= deadline)
          throw std::runtime_error("worker unavailable or timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      if (pending_->source_frame_id != request.frame_id ||
          pending_->source_timestamp_ms != request.timestamp_ms ||
          pending_->purpose != request.purpose || pending_->generation != request.generation)
        throw std::runtime_error("wrong detector response");
      ++submitted_;
      // The synchronous initialization never advances the asynchronous cycle.
      if (request.purpose == DetectorRequestPurpose::kInitialization) {
        due_ = frame_;
      } else {
        due_ = frame_ + (schedule_[next_delay_] - '0');
        next_delay_ = (next_delay_ + 1) % schedule_.size();
      }
    } catch (...) {
      failed_ = true;
      throw;
    }
  }

  std::optional<DetectorBatch> poll() override {
    if (!pending_ || frame_ < due_) return std::nullopt;
    if (frame_ != due_) {
      failed_ = true;
      throw std::logic_error("controller missed scheduled delivery");
    }
    ++received_;
    if (trace_) {
      for (const auto& c : pending_->candidates)
        std::cout << "HOST_BOX " << frame_ << ' ' << pending_->source_frame_id << ' '
                  << c.class_id << ' ' << c.confidence << ' ' << c.bbox.x << ' '
                  << c.bbox.y << ' ' << c.bbox.width << ' ' << c.bbox.height << '\n';
    }
    return std::exchange(pending_, std::nullopt);
  }

  void check() const {
    if (failed_ || !available() || received_ + pending_.has_value() != submitted_ ||
        (pending_ && frame_ >= due_))
      throw std::runtime_error("incomplete detector history");
  }
  std::uint64_t submitted() const { return submitted_; }
  std::uint64_t received() const { return received_; }

 private:
  YoloDetectorAdapter worker_;
  const std::string schedule_;
  std::size_t next_delay_ = 0;
  const bool trace_;
  bool failed_ = false;
  std::uint64_t frame_ = 0, due_ = 0, submitted_ = 0, received_ = 0;
  std::optional<DetectorBatch> pending_;
};

struct FrameTiming {
  std::int64_t timestamp_ms;
  float runtime_ms;
};

// Recorded costs drive the display refresh policy only. The CSV continues
// to report actual inference and execution costs. Frame IDs are absolute.
std::vector<FrameTiming> read_timing(const char* path, int first, int count) {
  std::ifstream input(path);
  if (!input) throw std::invalid_argument("cannot read cadence file");
  std::vector<FrameTiming> timing;
  std::string line;
  for (int index = 0; index < count; ++index) {
    if (!std::getline(input, line)) throw std::invalid_argument("missing cadence row");
    std::istringstream row(line);
    std::int64_t id = 0;
    FrameTiming frame{};
    std::string extra;
    if (!(row >> id >> frame.timestamp_ms >> frame.runtime_ms) || row >> extra ||
        id != std::int64_t(first) + index || frame.timestamp_ms < 0 ||
        !std::isfinite(frame.runtime_ms) ||
        (index == 0 ? frame.runtime_ms != 0.F :
         (frame.runtime_ms <= 0.F || frame.timestamp_ms <= timing.back().timestamp_ms)))
      throw std::invalid_argument("invalid cadence row " + std::to_string(index + 1));
    timing.push_back(frame);
  }
  if (std::getline(input, line) || !input.eof()) throw std::invalid_argument("cadence length mismatch");
  return timing;
}

int frame_number(std::string_view text) {
  int value = 0;
  const auto* end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc{} || result.ptr != end || value < 0)
    throw std::invalid_argument("invalid frame number");
  return value;
}

void replay(char** argv, bool camera_enabled, bool simulate, bool keep_seed, bool fixed_car,
            const road3_sequences::Sequence* seq, bool clip, const char* cadence) {
  const std::string model_dir = argv[1];
  auto controller = load_controller_config(argv[2]);
  YoloRknnEngineConfig cfg;
  cfg.model_path = argv[3];
  cfg.manifest_path = argv[4];
  cfg.labels_path = argv[5];
  const BBox seed{std::stof(argv[7]), std::stof(argv[8]), std::stof(argv[9]), std::stof(argv[10])};
  const std::string schedule = argv[11];
  const bool cycle = clip && !schedule.empty() && schedule.size() <= 64 &&
      schedule.find_first_not_of("123456") == std::string::npos;
  if (seq) {
    const auto& expected = road3_sequences::seeds[seq->number - 1];
    if (seed.x != expected[0] || seed.y != expected[1] || seed.width != expected[2] ||
        seed.height != expected[3] || sha256_file(argv[6]) != seq->sha)
      throw std::invalid_argument("sequence video or historical seed mismatch");
  }
  const bool seq1 = seq && seq->number == 1;
  const int first = clip ? frame_number(argv[15]) : 0;
  const int expected_frames = clip ? frame_number(argv[16]) : seq ? seq->count : 271;
  if (!expected_frames) throw std::invalid_argument("empty clip");
  const auto timing = cadence ? read_timing(cadence, first, expected_frames) : std::vector<FrameTiming>{};
  if (cadence) std::cout << "HOST_CADENCE rows=" << timing.size() << " absolute_ids=1\n";
  const auto manifest = detector_manifest::load_manifest(cfg);
  if ((!cycle && schedule != "1" && schedule != "2" && !(seq1 && schedule == "alternate")) ||
      fs::exists(argv[12]) ||
      fs::path(cfg.model_path).extension() != (simulate ? ".rknn" : ".onnx") ||
      (!simulate && manifest.quantized))
    throw std::invalid_argument("invalid model, delay or existing host output");
  cv::setNumThreads(1);
  cv::VideoCapture capture(argv[6]);
  if (!capture.isOpened()) throw std::runtime_error("video open failed");
  // The MOV header may include leading empty edits. Count decoded frames
  // instead of seeking by the (sometimes inflated) frame index.
  if (clip) {
    const double fps = capture.get(cv::CAP_PROP_FPS);
    if (!std::isfinite(fps) || std::abs(fps - 30.) > 0.01)
      throw std::invalid_argument("expected 30 Hz clip");
    for (int skip = 0; skip < first; ++skip)
      if (!capture.grab()) throw std::runtime_error("clip starts beyond end");
  }
  MonotonicVideoClock clock(capture.get(cv::CAP_PROP_FPS));
  NanoTrackV3 tracker(model_dir);
  std::unique_ptr<DetectorEngine> engine;
  if (simulate) {
    detector_manifest::verify_files(cfg, manifest);
    std::cout << "HOST_TOOLKIT in_memory=1 side=" << manifest.input_size
              << " classes=" << manifest.class_count << std::endl;
    engine = std::make_unique<road3_host::Simulator>(manifest);
  } else {
    auto onnx = std::make_unique<YoloRknnEngine>(cfg);
    if (onnx->api_version() != "ONNXRuntime" || onnx->driver_version() != "x86 CPU")
      throw std::runtime_error("host ONNX bridge expected");
    engine = std::move(onnx);
  }
  TargetClassRuntimeConfig classes;
  classes.class_count = manifest.class_count;
  classes.match_config.detector_profile = manifest.profile;
  // Host-only ablations. Do not change the controller file, detection
  // vocabulary or rules for verifying a later observation.
  if (keep_seed || fixed_car) {
    if (!controller.detector_aligned_initialization_enabled ||
        controller.tracking_instance_guide_enabled ||
        (manifest.class_count != 3 && manifest.class_count != 9))
      throw std::runtime_error("unexpected isolation profile");
    controller.detector_aligned_initialization_enabled = false;
    if (fixed_car) classes.requested_class_id = 2;
  }
  controller.detector_vocabulary = manifest.profile.vocabulary;
  controller.detector_profile = manifest.profile;
  FixedDelay detector(std::move(engine), schedule == "alternate" ? "12" : schedule, clip);
  LongTermRuntime runtime(controller, tracker, detector, classes);
  PhaseCameraMotion motion;
  std::ofstream file(argv[12]);
  file.exceptions(std::ios::failbit | std::ios::badbit);
  file << tracking_csv_header() << '\n';
  cv::Mat frame;
  int i = 0;
  while ((!clip || i < expected_frames) && capture.read(frame)) {
    if (i >= expected_frames || frame.type() != CV_8UC3 ||
        (seq && (frame.cols != seq->width || frame.rows != seq->height)))
      throw std::runtime_error("unexpected video frame");
    const auto fid = cadence ? std::uint64_t(first) + i : std::uint64_t(i);
    const auto ts = cadence ? timing[i].timestamp_ms :
                    clip ? std::int64_t(i) * 33333 / 1000 :
                    seq ? std::int64_t(i) * seq->period_us / 1000 :
                          clock.next(capture.get(cv::CAP_PROP_POS_MSEC));
    const ImageView image{frame.data, frame.cols, frame.rows, frame.step[0], 3};
    detector.begin_frame(fid);
    if (i == 0) {
      if (clip) {
        if (!(seed.x >= 0 && seed.y >= 0 && seed.width > 0 && seed.height > 0 &&
              seed.x + seed.width <= frame.cols && seed.y + seed.height <= frame.rows))
          throw std::invalid_argument("seed outside clip");
        std::cout << "HOST_CLIP first=" << first << " count=" << expected_frames
                  << " width=" << frame.cols << " height=" << frame.rows << '\n';
      }
      if (camera_enabled) motion.reset(frame);
      InitializationClassSelection selection;
      selection.measured_roi = clip;
      const auto init = runtime.initialize(image, seed, fid, ts, selection,
          camera_enabled && (controller.tracking_instance_guide_enabled || controller.road3_distinct_end_tracking)
              ? std::optional<CameraTranslation>(motion.reference()) : std::nullopt);
      if (!init.detector_error.empty() || init.batch.has_value() == fixed_car)
        throw std::runtime_error("initial detector failed: " + init.detector_error);
      if (keep_seed || fixed_car) {
        const auto& b = init.tracker_seed_bbox;
        if (init.detector_aligned_seed || b.x != seed.x || b.y != seed.y ||
            b.width != seed.width || b.height != seed.height ||
            (fixed_car && (init.target_class.status != TargetClassStatus::kFixed ||
                           init.target_class.target_class_id != 2 || detector.submitted() != 0)))
          throw std::runtime_error("incorrect isolated initialization");
        std::cout << "HOST_ISOLATION seed=measured class=" << (fixed_car ? "fixed-car" : "automatic")
                  << " requests=" << detector.submitted() << std::endl;
      }
      // Keep local templates out of the whole-object evaluation.
      if (init.local_template_bbox) {
        const auto& b = *init.local_template_bbox;
        std::cout << "HOST_LOCAL_TEMPLATE x=" << b.x << " y=" << b.y
                  << " width=" << b.width << " height=" << b.height << std::endl;
      }
      file << tracking_csv_row(make_initial_log_row(fid, ts, init.tracker_seed_bbox, true, detector.can_submit(),
          controller.detector_target_mode, init.target_class, init.display_bbox)) << '\n';
      std::cout << "HOST_INIT seed=" << init.tracker_seed_reason
                << " adopted=" << init.detector_aligned_seed << std::endl;
    } else {
      std::optional<CameraTranslation> camera;
      if (camera_enabled) camera = motion.update(frame);
      if (!motion.error.empty()) throw std::runtime_error(motion.error);
      // The current runtime computes its own lower-band evidence.
      const auto result = runtime.process_frame(image, fid, ts, false, camera,
          cadence ? std::optional<float>{timing[i].runtime_ms} : std::nullopt);
      // Preserve float round trips and pass the actual publication flags to
      // test_a8_adapter --replay-outputs. CSV alone cannot reconstruct these.
      const auto& o = result.output;
      if (clip) {
        if (o.recovery_passage_fitted)
          std::cout << "HOST_PASSAGE_FIT " << fid << '\n';
        if (result.vehicle_width_crop) {
          const auto b = *result.vehicle_width_crop;
          std::cout << "HOST_WIDTH_CROP " << fid << ' ' << b.x << ' ' << b.y << ' '
                    << b.width << ' ' << b.height << '\n';
        }
        if (result.patch_crop) {
          const BBox b = *result.patch_crop;
          std::cout << "HOST_PATCH " << fid << ' ' << result.patch_score << ' '
                    << b.x << ' ' << b.y << ' ' << b.width << ' ' << b.height << '\n';
        }
        std::cout << "HOST_PASS " << fid << ' ' << result.plan.vehicle_appearance_mismatch
                  << ' ' << result.identity_excluded_detections << ' '
                  << result.identity_excluded_observations << ' '
                  << result.vehicle_color_excluded << ' ' << bool(result.plan.vehicle_patch);
        if (o.recovery_support_reference) {
          const auto b = *o.recovery_support_reference;
          std::cout << ' ' << b.x << ' ' << b.y << ' ' << b.width << ' ' << b.height;
        }
        std::cout << '\n';
      }
      if (result.vehicle_turn_fitted)
        std::cout << "HOST_TURN frame=" << fid << '\n';
      if (result.vehicle_center_adjusted)
        std::cout << "HOST_CENTER frame=" << fid << '\n';
      if (result.vehicle_resume_eased || result.vehicle_outline_fitted)
        std::cout << "HOST_FIT frame=" << fid << " resume=" << result.vehicle_resume_eased
                  << " outline=" << result.vehicle_outline_fitted << '\n';
      std::cout << "HOST_A8 " << fid << ' ' << result.target_class.target_class_id.value_or(-1)
                << ' ' << to_string(o.tracking_phase) << ' ' << to_string(o.control_source)
                << ' ' << o.accepted << ' ' << o.control_valid << ' ' << o.reacquired << ' '
                << o.observation_present << ' ' << o.observation_valid << ' '
                << result.vehicle_control_eased << std::setprecision(9);
      for (auto b : {o.tracking_bbox, o.control_bbox, o.display_bbox})
        std::cout << ' ' << b.x << ' ' << b.y << ' ' << b.width << ' ' << b.height;
      std::cout << '\n';
      if (seq1 && (result.full_object_crop_hits || result.full_object_crop_applied ||
                   result.suspected_detector_crop_applied || result.vehicle_shrink_blended ||
                   result.vehicle_control_eased || result.vehicle_tracking_eased)) {
        std::cout << "HOST_SCALE frame=" << fid << " hits=" << result.full_object_crop_hits
                  << " larger=" << result.full_object_crop_applied
                  << " suspect=" << result.suspected_detector_crop_applied
                  << " blend=" << result.vehicle_shrink_blended
                  << " control_eased=" << result.vehicle_control_eased
                  << " tracking_eased=" << result.vehicle_tracking_eased << '\n';
      }
      if ((seq1 || clip) && result.plan.tracking_phase == TrackingPhase::kSuspected) {
        std::cout << "HOST_SUSPECT frame=" << fid << " guard=" << result.plan.suspected_detector_guard
                  << " hits=" << result.suspected_detector_guard_hits
                  << " shrink_supported=" << result.plan.vehicle_shrink_supported
                  << " crop=" << result.plan.response_continuity_crop
                  << " age_ms=" << result.plan.motion_velocity_age_ms
                  << " gate=" << result.output.motion_gate_reason << '\n';
      }
      if (!result.detector.error.empty()) throw std::runtime_error(result.detector.error);
      file << tracking_csv_row(make_tracking_log_row(result)) << '\n';
      if (result.template_slot_revocation) {
        file.flush();
        if (!runtime.acknowledge_template_slot_revocation(result.template_slot_revocation->slot_id))
          throw std::runtime_error("slot acknowledgment failed");
      }
    }
    detector.check();
    ++i;
  }
  file.close();
  if (!file || i != expected_frames || (!fixed_car && !detector.submitted())) throw std::runtime_error("incomplete replay");
  std::cout << "HOST_END frames=" << i << " delay=" << schedule << " camera=" << camera_enabled
            << " submitted=" << detector.submitted() << " delivered=" << detector.received() << '\n';
}
}  // namespace

int main(int argc, char** argv) {
  try {
    const bool toolkit = argc == 15 && std::string(argv[14]) == "--toolkit";
    const bool cadence = argc == 18 && std::string(argv[14]) == "--cadence30";
    const bool clip = cadence || (argc == 17 && std::string(argv[14]) == "--clip30");
    const bool keep_seed = argc == 15 && std::string(argv[14]) == "--keep-seed";
    const road3_sequences::Sequence* seq = nullptr;
    if (argc == 15)
      for (const auto& item : road3_sequences::sequences)
        if ("--seq" + std::to_string(item.number) == argv[14]) seq = &item;
    const bool fixed_car = seq || (argc == 15 && std::string(argv[14]) == "--fixed-car");
    if (argc != 13 && !((argc == 14 || toolkit || keep_seed || fixed_car || clip) &&
                        std::string(argv[13]) == "--camera-off"))
      throw std::invalid_argument(
          "expected tracker-dir controller.conf model manifest labels video x y w h "
          "delay(1|2|alternate for seq1|cycle of 1..6 for clip30) csv "
          "[--camera-off [--toolkit|--keep-seed|--fixed-car|--seq1..--seq7|--clip30 first count|"
          "--cadence30 first count timing.txt]]");
    replay(argv, argc == 13, toolkit, keep_seed, fixed_car, seq, clip, cadence ? argv[17] : nullptr);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "host replay failed: " << e.what() << '\n';
    return 1;
  }
}
