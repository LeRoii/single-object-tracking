// Offline full-frame detector evidence, without a tracker or ground truth.
#include "yolo_rknn_engine.hpp"

#include <opencv2/videoio.hpp>

#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cerr << "Usage: yolo_frame_replay MODEL MANIFEST LABELS VIDEO OUTPUT.csv\n";
    return 2;
  }
  try {
    nanotrack::YoloRknnEngineConfig config;
    config.model_path = argv[1];
    config.manifest_path = argv[2];
    config.labels_path = argv[3];
    // Same thresholds as the deployed interactive detector. Keep all classes
    // and rank order; downstream analyses must explicitly select their class.
    config.confidence_threshold = 0.25F;
    config.nms_threshold = 0.45F;
    config.class_id = -1;
    nanotrack::YoloRknnEngine engine(config);
    cv::VideoCapture video(argv[4]);
    if (!video.isOpened()) throw std::runtime_error("cannot open video");
    std::ofstream output(argv[5]);
    if (!output) throw std::runtime_error("cannot open output");
    output << "frame,rank,class_id,confidence,x,y,width,height,candidate_count,total_ms\n"
           << std::fixed << std::setprecision(6);
    std::uint64_t frame_id = 0;
    cv::Mat frame;
    while (video.read(frame)) {
      const nanotrack::ImageView image{frame.data, frame.cols, frame.rows,
          frame.step, frame.channels()};
      const nanotrack::DetectorRequest request{frame_id,
          static_cast<std::int64_t>(frame_id * 1000 / 30),
          {0.0F, 0.0F, static_cast<float>(frame.cols), static_cast<float>(frame.rows)},
          1000, 0, nanotrack::DetectorRequestPurpose::kDisplayRefresh};
      const auto result = engine.infer(image, request);
      if (result.candidates.empty()) {
        output << frame_id << ",-1,-1,0,0,0,0,0,0," << result.timing.total_ms << '\n';
      }
      std::size_t rank = 0;
      for (const auto& candidate : result.candidates) {
        const auto& b = candidate.bbox;
        output << frame_id << ',' << rank++ << ',' << candidate.class_id << ','
               << candidate.confidence << ',' << b.x << ',' << b.y << ','
               << b.width << ',' << b.height << ',' << result.candidates.size()
               << ',' << result.timing.total_ms << '\n';
      }
      if (!output) throw std::runtime_error("cannot write output");
      ++frame_id;
      if (frame_id % 30 == 0) {
        output.flush();
        std::cout << "frames=" << frame_id << std::endl;
      }
    }
    if (frame_id == 0 || !output) throw std::runtime_error("no frames or output failure");
    output.flush();
    if (!output) throw std::runtime_error("cannot flush output");
    std::cout << "complete frames=" << frame_id << " model=" << engine.model_sha256()
              << " manifest=" << engine.manifest_sha256() << " labels=" << engine.labels_sha256()
              << " api=" << engine.api_version() << " driver=" << engine.driver_version() << '\n';
  } catch (const std::exception& error) {
    std::cerr << "ERROR: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
