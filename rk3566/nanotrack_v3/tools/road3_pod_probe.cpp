// Standalone timing probe for a fixed, preloaded BGR workload. Never opens a camera or UART.
#include "sha256.hpp"
#include "yolo_rknn_engine.hpp"

#include <opencv2/core.hpp>
#include <rknn_api.h>

#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

// Only this diagnostic is linked with --wrap=rknn_init. Leave the application's mask alone.
extern "C" int __real_rknn_init(rknn_context*, void*, uint32_t, uint32_t, rknn_init_extend*);
extern "C" int __wrap_rknn_init(rknn_context* ctx, void* data, uint32_t n,
                                uint32_t flags, rknn_init_extend* ext) {
  const int rc = __real_rknn_init(ctx, data, n, flags, ext);
  if (rc != 0) return rc;
  const int status = rknn_set_core_mask(*ctx, RKNN_NPU_CORE_0);
  if (status != 0) {
    rknn_destroy(*ctx);
    *ctx = 0;
  }
  return status;
}

int main(int argc, char** argv) {
  using namespace nanotrack;
  try {
    if (argc != 7)
      throw std::invalid_argument("usage: probe input.bgr sha256 model manifest labels count");
    constexpr int bytes = 416 * 416 * 3;
    constexpr int crops = 50;
    const int count = std::stoi(argv[6]);
    if (count < 1 || count > 1000 || sha256_file(argv[1]) != argv[2])
      throw std::invalid_argument("bad count or input digest");
    std::vector<unsigned char> pixels(crops * bytes);
    std::ifstream in(argv[1], std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(pixels.data()), pixels.size()) || in.peek() != EOF)
      throw std::runtime_error("expected exactly 50 BGR crops");
    cv::setNumThreads(1);
    YoloRknnEngine engine({argv[3], argv[4], argv[5]});
    const auto& floors = engine.detector_profile().candidate;
    std::cout << std::fixed << std::setprecision(5)
              << "IDENTITY binary=" << sha256_file("/proc/self/exe") << " input=" << argv[2]
              << " model=" << engine.model_sha256() << " manifest=" << engine.manifest_sha256()
              << " labels=" << engine.labels_sha256() << " core=0 nms=0.45 candidates="
              << floors[0] << ',' << floors[1] << ',' << floors[2]
              << "\nAPI " << engine.api_version() << "\nDRIVER " << engine.driver_version()
              << "\nOpenCV " << cv::getVersionString() << std::endl;
    for (int i = count >= crops ? -10 : 0; i < count; ++i) {
      const int id = (i + crops) % crops;
      DetectorCropView view{{pixels.data() + id * bytes, 416, 416, 416 * 3, 3}, {416,416}, 0, 0};
      DetectorRequest request{};
      request.roi = {0, 0, 416, 416};
      request.purpose = DetectorRequestPurpose::kDisplayRefresh;
      request.max_candidates = std::numeric_limits<std::size_t>::max();
      const auto result = engine.infer_crop(view, request);
      const auto& t = result.timing;
      if (i >= 0) {
        std::cout << "ROW " << i << ' ' << id << ' ' << t.preprocess_ms << ' '
                  << t.inference_ms << ' ' << t.postprocess_ms << ' ' << t.total_ms
                  << ' ' << result.raw_candidate_count << ' ' << result.candidates.size() << '\n';
        if (i < crops)
          for (const auto& c : result.candidates)
            std::cout << "BOX " << id << ' ' << c.class_id << ' ' << c.confidence
                      << ' ' << c.bbox.x << ' ' << c.bbox.y << ' ' << c.bbox.width
                      << ' ' << c.bbox.height << '\n';
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "probe: " << e.what() << '\n';
    return 1;
  }
}
