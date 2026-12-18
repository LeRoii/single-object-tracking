// No board, host camera commands or control I/O. Models run in ONNX Runtime.
// The controller receives detections after a fixed number of video frames.
#include "controller_config.hpp"
#include "detector_manifest.hpp"
#include "long_term_runtime.hpp"
#include "nanotrack_v3.hpp"
#include "phase_camera_motion.hpp"
#include "tracking_log.hpp"
#include "yolo_detector_adapter.hpp"
#include "yolo_rknn_engine.hpp"

#include <opencv2/videoio.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
using namespace nanotrack;
namespace fs = std::filesystem;

class FixedDelay final : public DetectorAdapter {
 public:
  FixedDelay(std::unique_ptr<DetectorEngine> engine, int frames)
      : worker_(std::move(engine)), delay_(frames) {}

  bool available() const override { return worker_.available(); }
  bool can_submit() const override { return !pending_ && worker_.can_submit(); }
  void begin_frame(std::uint64_t frame) { frame_ = frame; }

  void submit(const ImageView& image, const DetectorRequest& request) override {
    try {
      if (!can_submit() || request.frame_id != frame_)
        throw std::logic_error("busy or wrong frame");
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
      due_ = frame_ + (request.purpose == DetectorRequestPurpose::kInitialization ? 0 : delay_);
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
  const int delay_;
  bool failed_ = false;
  std::uint64_t frame_ = 0, due_ = 0, submitted_ = 0, received_ = 0;
  std::optional<DetectorBatch> pending_;
};

void replay(char** argv, bool camera_enabled) {
  const std::string model_dir = argv[1];
  auto controller = load_controller_config(argv[2]);
  YoloRknnEngineConfig cfg;
  cfg.model_path = argv[3];
  cfg.manifest_path = argv[4];
  cfg.labels_path = argv[5];
  const BBox seed{std::stof(argv[7]), std::stof(argv[8]), std::stof(argv[9]), std::stof(argv[10])};
  const int delay = std::stoi(argv[11]);
  if ((delay != 1 && delay != 2) || fs::path(cfg.model_path).extension() != ".onnx" ||
      fs::exists(argv[12]) || detector_manifest::load_manifest(cfg).quantized)
    throw std::invalid_argument("only a new host ONNX run with 1 or 2 frames of delay is allowed");
  cv::setNumThreads(1);
  cv::VideoCapture capture(argv[6]);
  if (!capture.isOpened()) throw std::runtime_error("video open failed");
  MonotonicVideoClock clock(capture.get(cv::CAP_PROP_FPS));
  NanoTrackV3 tracker(model_dir);
  auto engine = std::make_unique<YoloRknnEngine>(cfg);
  if (engine->api_version() != "ONNXRuntime" || engine->driver_version() != "x86 CPU")
    throw std::runtime_error("host ONNX bridge expected");
  TargetClassRuntimeConfig classes;
  classes.class_count = engine->labels().size();
  classes.match_config.detector_profile = engine->detector_profile();
  controller.detector_vocabulary = engine->detector_profile().vocabulary;
  FixedDelay detector(std::move(engine), delay);
  LongTermRuntime runtime(controller, tracker, detector, classes);
  PhaseCameraMotion motion;
  std::ofstream file(argv[12]);
  file.exceptions(std::ios::failbit | std::ios::badbit);
  file << tracking_csv_header() << '\n';
  cv::Mat frame;
  int i = 0;
  while (capture.read(frame)) {
    if (i >= 271 || frame.type() != CV_8UC3) throw std::runtime_error("unexpected video frame");
    const auto ts = clock.next(capture.get(cv::CAP_PROP_POS_MSEC));
    const ImageView image{frame.data, frame.cols, frame.rows, frame.step[0], 3};
    detector.begin_frame(i);
    if (i == 0) {
      if (camera_enabled) motion.reset(frame);
      const auto init = runtime.initialize(image, seed, i, ts, {},
          camera_enabled && controller.tracking_instance_guide_enabled
              ? std::optional<CameraTranslation>(motion.reference()) : std::nullopt);
      if (!init.detector_error.empty() || !init.batch)
        throw std::runtime_error("initial detector failed: " + init.detector_error);
      file << tracking_csv_row(make_initial_log_row(i, ts, seed, true, detector.can_submit(),
          controller.detector_target_mode, init.target_class, init.display_bbox)) << '\n';
      std::cout << "HOST_INIT seed=" << init.tracker_seed_reason
                << " adopted=" << init.detector_aligned_seed << '\n';
    } else {
      std::optional<CameraTranslation> camera;
      if (camera_enabled) camera = motion.update(frame);
      if (!motion.error.empty()) throw std::runtime_error(motion.error);
      // The current runtime computes its own lower-band evidence.
      const auto result = runtime.process_frame(image, i, ts, false, camera);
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
  if (i != 271 || !detector.submitted()) throw std::runtime_error("incomplete replay");
  std::cout << "HOST_END frames=" << i << " delay=" << delay << " camera=" << camera_enabled
            << " submitted=" << detector.submitted() << " delivered=" << detector.received() << '\n';
}
}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 13 && !(argc == 14 && std::string(argv[13]) == "--camera-off"))
      throw std::invalid_argument(
          "expected tracker-dir controller.conf model.onnx manifest labels video x y w h delay csv [--camera-off]");
    replay(argv, argc == 13);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "host replay failed: " << e.what() << '\n';
    return 1;
  }
}
