// Native Debug detector microbenchmark only. No tracker, controller, UART or pod I/O.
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

constexpr const char* kVideo =
    "eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d";
constexpr const char* kTrace =
    "e553bb20513f750471fcbddf160b6910727d446d6eeb29dd01296491036a9718";

std::vector<BBox> trace(const std::string& path) {
  std::vector<BBox> result;
  std::ifstream input(path);
  int frame, x, y, width, height;
  while (input >> frame >> x >> y >> width >> height) {
    if (static_cast<int>(result.size()) != frame || width != 416 || height != 416 ||
        x < 0 || y < 0 || x > 1920 - width || y > 1080 - height)
      throw std::runtime_error("unexpected ROI");
    result.push_back({static_cast<float>(x), static_cast<float>(y), 416.F, 416.F});
  }
  if (!input.eof() || result.size() != 271) throw std::runtime_error("invalid ROI trace");
  return result;
}

double elapsed(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void measure(YoloDetectorAdapter& detector, const cv::Mat& image, DetectorRequest request,
             int pass, int frame, bool init) {
  const ImageView view{image.data, image.cols, image.rows, image.step[0], image.channels()};
  request.purpose = init ? DetectorRequestPurpose::kInitialization
                         : DetectorRequestPurpose::kDisplayRefresh;
  if (!detector.can_submit()) throw std::runtime_error("busy before request");
  const auto start = Clock::now();
  std::optional<DetectorBatch> batch;
  if (init) {
    auto result = await_initialization_detection(detector, view, request);
    if (!result || result->request_id != result->batch.request_id)
      throw std::runtime_error("initialization failed");
    batch = std::move(result->batch);
  } else {
    detector.submit(view, request);
    while (!(batch = detector.poll())) {
      if (elapsed(start) > 5000.) throw std::runtime_error("async timeout");
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
  }
  const double response = elapsed(start);
  if (batch->source_frame_id != request.frame_id ||
      batch->source_timestamp_ms != request.timestamp_ms || batch->generation != request.generation ||
      batch->request_id != request.frame_id || batch->purpose != request.purpose)
    throw std::runtime_error("response identity mismatch");
  const auto& timing = batch->timing;
  std::cout << "ROAD3_ROW id=" << request.frame_id << " mode=" << (init ? "init" : "async")
            << " pass=" << pass << " frame=" << frame << " raw=" << batch->raw_candidate_count
            << " kept=" << batch->candidates.size() << " total_ms=" << timing.total_ms
            << " response_ms=" << response << '\n';
}
}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 6) {
      throw std::invalid_argument("usage: road3_roi_benchmark 1.mp4 rois.txt model.rknn manifest.json labels.txt");
    }
    if (nanotrack::sha256_file(argv[1]) != kVideo || nanotrack::sha256_file(argv[2]) != kTrace)
      throw std::runtime_error("expected fixed occ_video_1 and car_001 trace");
    const auto rois = trace(argv[2]);
    nanotrack::YoloRknnEngineConfig cfg;
    cfg.model_path = argv[3];
    cfg.manifest_path = argv[4];
    cfg.labels_path = argv[5];
    auto engine = std::make_unique<nanotrack::YoloRknnEngine>(cfg);
    const bool road3 = engine->detector_profile().vocabulary ==
                       nanotrack::DetectorVocabulary::kRoad3;
    if (engine->labels().size() != (road3 ? 3U : 9U))
      throw std::invalid_argument("expected VisDrone9 or Road3");
    if (road3 && engine->detector_profile().candidate != nanotrack::DetectorProfile{}.candidate)
      throw std::invalid_argument("use fixed 0.25 candidate floors for this comparison");
    std::cout << std::fixed << std::setprecision(5)
              << "ROAD3_ID model=" << engine->model_sha256() << " manifest=" << engine->manifest_sha256()
              << " labels=" << engine->labels_sha256() << " binary=" << nanotrack::sha256_file("/proc/self/exe")
              << " video=" << kVideo << " trace=" << kTrace << " classes=" << engine->labels().size()
              << " confidence=0.25 nms=0.45 opencv=" << CV_VERSION << '\n'
              << "ROAD3_RUNTIME " << engine->api_version() << '\n'
              << "ROAD3_DRIVER " << engine->driver_version() << '\n';
    nanotrack::YoloDetectorAdapter detector(std::move(engine), {{4, 5, 6, 7}, true});
    std::uint64_t serial = 0;
    for (int pass = 0; pass < 5; ++pass) {
      cv::VideoCapture cap(argv[1]);
      cv::Mat image;
      for (int frame = 0; frame < static_cast<int>(rois.size()); ++frame) {
        if (!cap.read(image) || image.type() != CV_8UC3 || image.cols != 1920 || image.rows != 1080)
          throw std::runtime_error("unexpected decoded frame");
        // Alternate the order of two identical inputs to limit thermal bias.
        for (int slot = 0; slot < 2; ++slot) {
          ++serial;
          const nanotrack::DetectorRequest request{
              serial, static_cast<std::int64_t>(serial), rois[frame],
              std::numeric_limits<std::size_t>::max(), 0, nanotrack::DetectorRequestPurpose::kNone};
          measure(detector, image, request, pass, frame, (frame + pass + slot) % 2 != 0);
        }
      }
      if (cap.read(image)) throw std::runtime_error("extra frames");
      std::cout.flush();
    }
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) throw std::runtime_error("resource read failed");
    std::cout << "ROAD3_END requests=" << serial << " maxrss_kib=" << usage.ru_maxrss << std::endl;
    if (!std::cout) return 1;
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "road3_roi_benchmark failed: " << error.what() << '\n';
    return 1;
  }
}
