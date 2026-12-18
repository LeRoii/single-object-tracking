// Host-only validation of the same OpenCV manifest reader and RKNN attribute
// checks used by the engine. No initialization, load, or board inference.
#include "cli.hpp"
#include "detector_manifest.hpp"

#include <iostream>

int main(int argc, char** argv) {
  using namespace nanotrack;
  using namespace nanotrack::detector_manifest;
  try {
    if (argc > 1) {
      YoloRknnEngineConfig config;
      if (argc == 2) {
        config.manifest_path = argv[1];
      } else {
        std::vector<std::string> args(argv, argv + argc);
        auto options = parse_options(args);
        validate_input_paths(options);
        if (!options.interactive || options.sensor != "visible" || options.detector_class_id != -1 ||
            options.detector_confidence != .25F || options.detector_nms != .45F ||
            options.target_class_min_roi_coverage != .50F ||
            options.target_class_max_center_ratio != .60F ||
            options.target_class_ambiguity_margin != .10F)
          throw std::runtime_error("unexpected interactive options");
        config.model_path = options.detector_model;
        config.labels_path = options.detector_labels;
        config.manifest_path = options.detector_manifest;
      }
      const auto manifest = load_manifest(config);
      if (argc == 2) {
        const auto root = std::filesystem::path(config.manifest_path).parent_path();
        config.model_path = (root / manifest.model_file).string();
        config.labels_path = (root / manifest.labels_file).string();
      }
      verify_files(config, manifest);
      std::cout << manifest.model_file << " quantized=" << manifest.quantized
                << " classes=" << manifest.class_count << " input=" << manifest.input_size
                << " maps=" << manifest.outputs.size() << '\n';
      return 0;
    }
    const auto rejects = [](const rknn_tensor_attr& attr, bool quantized) {
      try {
        validate_model_tensor(attr, quantized, "fixture");
      } catch (const std::runtime_error&) {
        return true;
      }
      return false;
    };
    rknn_tensor_attr attr{};
    attr.type = RKNN_TENSOR_FLOAT16;
    attr.qnt_type = RKNN_TENSOR_QNT_NONE;
    if (rejects(attr, false) || !rejects(attr, true)) return 1;
    attr.qnt_type = RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC;
    attr.scale = 1.F;
    if (rejects(attr, false) || !rejects(attr, true)) return 9;
    attr.zp = 1;
    if (!rejects(attr, false)) return 10;
    attr.zp = 0;
    attr.scale = .5F;
    if (!rejects(attr, false)) return 11;
    attr.type = RKNN_TENSOR_INT8;
    attr.zp = -128;
    attr.scale = 1.0F / 255.0F;
    if (rejects(attr, true) || !rejects(attr, false)) return 2;
    attr.zp = 128;
    if (!rejects(attr, true)) return 3;
    attr.type = RKNN_TENSOR_UINT8;
    if (rejects(attr, true)) return 4;
    attr.scale = std::numeric_limits<float>::quiet_NaN();
    if (!rejects(attr, true)) return 5;
    attr.scale = 0;
    if (!rejects(attr, true)) return 6;
    attr.scale = 1;
    attr.qnt_type = RKNN_TENSOR_QNT_DFP;
    if (!rejects(attr, true)) return 7;
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 8;
  }
}
