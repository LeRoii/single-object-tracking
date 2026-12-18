// Host-only validation of the same OpenCV manifest reader and RKNN attribute
// checks used by the engine. No initialization, load, or board inference.
#include "../src/yolo_rknn_engine.cpp"

int main(int argc, char** argv) {
  using namespace nanotrack;
  try {
    if (argc == 2) {
      YoloRknnEngineConfig config;
      config.manifest_path = argv[1];
      const auto manifest = load_manifest(config);
      const auto root = std::filesystem::path(config.manifest_path).parent_path();
      const auto model = root / manifest.model_file;
      const auto labels = root / manifest.labels_file;
      if (std::filesystem::file_size(model) != manifest.model_size ||
          sha256_file(model.string()) != manifest.model_sha256 ||
          sha256_file(labels.string()) != manifest.labels_sha256 ||
          road3_labels(read_labels(labels.string())) !=
              (manifest.profile.vocabulary == DetectorVocabulary::kRoad3))
        throw std::runtime_error("identity mismatch");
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
    attr.type = RKNN_TENSOR_INT8;
    attr.qnt_type = RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC;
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
