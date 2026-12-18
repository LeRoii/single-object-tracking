#pragma once

// Only the x86 replay uses this engine. Its parent process owns the live
// Toolkit simulator. The real tracker and detector worker exercise their
// normal frame crops and consume the same logical float maps as on device.
#include "detector_manifest.hpp"
#include "yolov8_postprocess.hpp"

#include <opencv2/imgproc.hpp>

#include <cerrno>
#include <cstdint>
#include <stdexcept>
#include <unistd.h>

namespace road3_host {

class Simulator final : public nanotrack::RoiDetectorEngine {
 public:
  explicit Simulator(nanotrack::detector_manifest::DetectorManifest manifest)
      : manifest_(std::move(manifest)) {
    if (manifest_.target_platform != "rk3588" ||
        (manifest_.input_size != 512 && manifest_.input_size != 640) ||
        (manifest_.class_count != 3 && manifest_.class_count != 9))
      throw std::invalid_argument("unsupported host simulator parameters");
    for (const auto& spec : manifest_.outputs) {
      std::size_t count = 1;
      for (auto dim : spec.shape) count *= dim;
      maps_.emplace_back(count);
    }
  }

  nanotrack::DetectorEngineResult infer_crop(const nanotrack::DetectorCropView& crop,
                                              const nanotrack::DetectorRequest& request) override {
    using namespace nanotrack;
    const auto& src = crop.pixels;
    if (src.width != 416 || src.height != 416 || src.channels != 3)
      throw std::runtime_error("expected a 416px BGR crop");
    const int size = manifest_.input_size;
    cv::Mat resized;
    const cv::Mat bgr(416, 416, CV_8UC3, const_cast<std::uint8_t*>(src.data), src.stride_bytes);
    cv::resize(bgr, resized, cv::Size(size, size), 0., 0., cv::INTER_LINEAR);
    cv::Mat rgb;
    cv::cvtColor(resized, rgb, cv::COLOR_BGR2RGB);
    if (!rgb.isContinuous()) throw std::runtime_error("expected packed RGB");
    const std::string header = "SIM_REQUEST " + std::to_string(request.frame_id) + " " +
        std::to_string(crop.left) + " " + std::to_string(crop.top) + " " +
        std::to_string(static_cast<int>(request.purpose)) + "\n";
    send_all(header.data(), header.size());
    send_all(rgb.data, rgb.total()*rgb.elemSize());
    for (auto& array : maps_) receive(array.data(), array.size()*sizeof(float));

    const auto step = maps_.size()/3;
    std::vector<YoloV8ScaleTensors> scales;
    for (std::size_t i = 0; i < maps_.size(); i += step) {
      YoloV8ScaleTensors scale;
      scale.box = view(i);
      scale.classes = view(i+1);
      if (step == 3) scale.score_sum = view(i+2);
      scales.push_back(scale);
    }
    YoloV8DecodeOptions opts;
    opts.input_width = opts.input_height = size;
    opts.max_candidates = request.max_candidates;
    opts.class_thresholds = manifest_.profile.detection_floors(
        request.purpose == DetectorRequestPurpose::kSearchRecovery);
    LetterboxTransform tr{{static_cast<float>(crop.left), static_cast<float>(crop.top), 416.F, 416.F},
                          crop.frame.width, crop.frame.height, size / 416.F, 0.F, 0.F};
    auto d = decode_yolov8_with_stats(scales, opts, tr);
    return {std::move(d.candidates), d.raw_candidate_count, d.filtered_candidate_count, {}};
  }

 private:
  static void send_all(const void* data, std::size_t n) {
    const auto* p = static_cast<const char*>(data);
    while (n) {
      const auto k = ::write(STDOUT_FILENO, p, n);
      if (k < 0 && errno == EINTR) continue;
      if (k <= 0) throw std::runtime_error("simulator write failed");
      p += k;
      n -= k;
    }
  }

  static void receive(void* data, std::size_t n) {
    auto* p = static_cast<char*>(data);
    while (n) {
      const auto k = ::read(STDIN_FILENO, p, n);
      if (k < 0 && errno == EINTR) continue;
      if (k <= 0) throw std::runtime_error("truncated simulator response");
      p += k;
      n -= k;
    }
  }

  nanotrack::YoloTensorView view(std::size_t i) const {
    nanotrack::YoloTensorView v;
    v.data = maps_[i].data();
    v.byte_size = maps_[i].size()*sizeof(float);
    v.shape = manifest_.outputs[i].shape;
    return v;
  }
  nanotrack::detector_manifest::DetectorManifest manifest_;
  std::vector<std::vector<float>> maps_;
};
}  // namespace road3_host
