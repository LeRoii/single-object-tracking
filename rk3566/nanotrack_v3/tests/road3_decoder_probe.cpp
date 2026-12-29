// Read host-generated float tensors in ONNX/SDK order and invoke the real decoder.
// No runtime library is linked. A row reports detections for one 416x416 ROI.
#include "yolov8_postprocess.hpp"

#include <array>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace nanotrack;

struct Map {
  std::vector<float> storage;
  YoloTensorView read(int channels, int grid) {
    storage.resize(channels * grid * grid);
    const auto bytes = storage.size() * sizeof(float);
    if (!std::cin.read(reinterpret_cast<char*>(storage.data()), bytes))
      throw std::runtime_error("truncated tensor");
    YoloTensorView view;
    view.data = storage.data();
    view.byte_size = bytes;
    view.shape = {1, channels, grid, grid};
    return view;
  }
};
}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 3) throw std::invalid_argument("expect input side and class count");
    const int side = std::stoi(argv[1]);
    const int classes = std::stoi(argv[2]);
    if ((side != 416 && side != 512 && side != 640) || (classes != 3 && classes != 9))
      throw std::invalid_argument("wrong detector profile");
    YoloV8DecodeOptions opts;
    opts.input_width = opts.input_height = side;
    opts.max_candidates = std::numeric_limits<std::size_t>::max();
    if (classes == 3) opts.class_thresholds.assign(3, .25F);
    // Use a nonzero origin and restore to the same local ROI for comparison.
    LetterboxTransform transform{{225.F, 117.F, 416.F, 416.F}, 1920, 1080, side / 416.F, 0.F, 0.F};
    std::cout << std::setprecision(9);
    std::array<Map, 9> maps;
    while (std::cin.peek() != EOF) {
      std::vector<YoloV8ScaleTensors> scales;
      for (int i = 0; i < 3; ++i) {
        const int grid = side / (8 << i);
        YoloV8ScaleTensors s;
        s.box = maps[i * 3].read(64, grid);
        s.classes = maps[i * 3 + 1].read(classes, grid);
        if (classes == 9) s.score_sum = maps[i * 3 + 2].read(1, grid);
        scales.push_back(s);
      }
      const auto out = decode_yolov8(scales, opts, transform);
      std::cout << out.size();
      for (const auto& candidate : out) {
        const auto& b = candidate.bbox;
        const float x = b.x - transform.roi.x, y = b.y - transform.roi.y;
        std::cout << ' ' << candidate.class_id << ' ' << candidate.confidence << ' '
                  << x << ' ' << y << ' ' << x+b.width << ' ' << y+b.height;
      }
      std::cout << std::endl;
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
