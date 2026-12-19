#pragma once

// Shared by native initialization and the host preflight. This parser never
// creates an RKNN context and needs no runtime library.
#include "rknn_target.hpp"
#include "sha256.hpp"
#include "yolo_rknn_engine.hpp"

#include <rknn_api.h>
#include <opencv2/core.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace nanotrack::detector_manifest {

inline constexpr int kPadValue = 114;

struct TensorContract {
  std::string name;
  std::string role;
  std::vector<std::int64_t> shape;
  std::string dtype;
  std::string layout;
};

struct DetectorManifest {
  DetectorProfile profile{};
  bool quantized = false;
  int input_size = 0;
  std::string target_platform;
  std::string model_file;
  std::string model_sha256;
  std::uintmax_t model_size = 0;
  std::string labels_file;
  std::string labels_sha256;
  int class_count = 0;
  int dfl_bins = 0;
  std::vector<TensorContract> outputs;
};

inline std::vector<std::string> read_labels(const std::string& path) {
  std::ifstream stream(path);
  if (!stream) throw std::runtime_error("cannot open detector labels: " + path);
  std::vector<std::string> labels;
  std::string line;
  while (std::getline(stream, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) {
      throw std::runtime_error("detector labels contain an empty line: " + path);
    }
    labels.push_back(line);
  }
  if (!stream.eof() || labels.empty()) {
    throw std::runtime_error("detector labels are empty or unreadable: " + path);
  }
  return labels;
}

inline cv::FileNode require_node(const cv::FileNode& parent,
                                 const std::string& key,
                                 const std::string& context) {
  const cv::FileNode node = parent[key];
  if (node.empty()) {
    throw std::runtime_error("detector manifest missing " + context + "." + key);
  }
  return node;
}

inline std::string read_string(const cv::FileNode& parent,
                               const std::string& key,
                               const std::string& context) {
  const cv::FileNode node = require_node(parent, key, context);
  std::string value;
  node >> value;
  if (value.empty()) {
    throw std::runtime_error("detector manifest " + context + "." + key +
                             " must be a non-empty string");
  }
  return value;
}

inline int read_int(const cv::FileNode& parent,
                    const std::string& key,
                    const std::string& context) {
  const cv::FileNode node = require_node(parent, key, context);
  if (!node.isInt()) throw std::runtime_error("expected integer " + context + "." + key);
  int value = 0;
  node >> value;
  return value;
}

inline bool read_bool(const cv::FileNode& parent,
                      const std::string& key,
                      const std::string& context) {
  const int value = read_int(parent, key, context);
  if (value != 0 && value != 1) {
    throw std::runtime_error("detector manifest " + context + "." + key +
                             " must be boolean");
  }
  return value != 0;
}

inline std::vector<std::int64_t> read_shape(const cv::FileNode& parent,
                                            const std::string& context) {
  const cv::FileNode shape = require_node(parent, "shape", context);
  if (!shape.isSeq() || shape.size() != 4) {
    throw std::runtime_error("detector manifest " + context +
                             ".shape must contain four dimensions");
  }
  std::vector<std::int64_t> result;
  for (const cv::FileNode& dimension : shape) {
    if (!dimension.isInt()) throw std::runtime_error("expected integer tensor dimensions");
    int value = 0;
    dimension >> value;
    if (value <= 0) {
      throw std::runtime_error("detector manifest tensor dimensions must be positive");
    }
    result.push_back(value);
  }
  return result;
}

inline void require_float_triplet(const cv::FileNode& conversion,
                                  const std::string& key,
                                  float expected) {
  const cv::FileNode outer = require_node(conversion, key, "conversion");
  if (!outer.isSeq() || outer.size() != 1 || !outer[0].isSeq() ||
      outer[0].size() != 3) {
    throw std::runtime_error("detector manifest conversion." + key +
                             " must be a nested RGB triplet");
  }
  for (const cv::FileNode& item : outer[0]) {
    if (!item.isInt() && !item.isReal()) throw std::runtime_error("expected numeric " + key);
    float value = 0.0F;
    item >> value;
    if (!std::isfinite(value) || std::fabs(value - expected) > 1e-6F) {
      throw std::runtime_error("detector manifest conversion." + key +
                               " has an unexpected value");
    }
  }
}

inline void require_hash(const cv::FileNode& parent, const std::string& key) {
  const auto value = read_string(parent, key, "identity");
  if (value.size() != 64 ||
      value.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
    throw std::runtime_error("invalid detector identity " + key);
}

inline void read_floors(const cv::FileNode& parent, const std::string& key,
                        std::array<float, 3>& values) {
  const auto seq = require_node(parent, key, "thresholds");
  if (!seq.isSeq() || seq.size() != values.size())
    throw std::runtime_error("Road3 thresholds must have three entries");
  for (int i = 0; i < 3; ++i) {
    if (!seq[i].isReal() && !seq[i].isInt())
      throw std::runtime_error("invalid Road3 confidence");
    seq[i] >> values[i];
  }
}

inline DetectorManifest load_manifest(const YoloRknnEngineConfig& config) {
  cv::FileStorage storage(config.manifest_path,
                          cv::FileStorage::READ | cv::FileStorage::FORMAT_JSON);
  if (!storage.isOpened()) {
    throw std::runtime_error("cannot open detector manifest: " +
                             config.manifest_path);
  }
  const cv::FileNode root = storage.root();
  if (read_int(root, "schema_version", "manifest") != 1) {
    throw std::runtime_error("detector manifest schema_version must be 1");
  }
  if (read_bool(root, "calibrated", "manifest")) {
    throw std::runtime_error("detector manifest calibrated must be false");
  }
  if (read_string(root, "deployment_status", "manifest") !=
      "function_only_board_unverified") {
    throw std::runtime_error("detector manifest deployment_status is unsupported");
  }

  const cv::FileNode artifact = require_node(root, "artifact", "manifest");
  const cv::FileNode labels = require_node(root, "labels", "manifest");
  const cv::FileNode conversion = require_node(root, "conversion", "manifest");
  const cv::FileNode input = require_node(root, "input", "manifest");
  DetectorManifest manifest;
  manifest.model_file = read_string(artifact, "file", "artifact");
  manifest.model_sha256 = read_string(artifact, "sha256", "artifact");
  const int model_size = read_int(artifact, "size_bytes", "artifact");
  if (model_size <= 0) {
    throw std::runtime_error("detector manifest artifact.size_bytes must be positive");
  }
  manifest.model_size = static_cast<std::uintmax_t>(model_size);
  manifest.labels_file = read_string(labels, "file", "labels");
  manifest.labels_sha256 = read_string(labels, "sha256", "labels");
  manifest.class_count = read_int(root, "class_count", "manifest");
  manifest.dfl_bins = read_int(root, "dfl_bins", "manifest");
  if (manifest.class_count <= 0 || manifest.dfl_bins <= 1 ||
      manifest.dfl_bins > std::numeric_limits<int>::max()/4 ||
      read_int(labels, "count", "labels") != manifest.class_count) {
    throw std::runtime_error("detector manifest class or DFL count is invalid");
  }

  manifest.target_platform =
      read_string(conversion, "target_platform", "conversion");
  if (!is_supported_rknn_target(manifest.target_platform)) {
    throw std::runtime_error("detector manifest target_platform is unsupported: " +
                             manifest.target_platform);
  }
  manifest.quantized = read_bool(conversion, "quantized", "conversion");
  if (!root["profile"].empty()) {
    if (read_string(root, "profile", "manifest") != "road3_v1" ||
        manifest.target_platform != "rk3588" || manifest.class_count != 3 ||
        manifest.dfl_bins != 16)
      throw std::runtime_error("invalid Road3 detector profile");
    auto& profile = manifest.profile;
    profile.vocabulary = DetectorVocabulary::kRoad3;
    const auto thresholds = require_node(root, "thresholds", "manifest");
    read_floors(thresholds, "candidate", profile.candidate);
    read_floors(thresholds, "initialization", profile.initialization);
    read_floors(thresholds, "recovery", profile.recovery);
    if (!thresholds["assistance"].empty() || !thresholds["recovery_strong"].empty()) {
      read_floors(thresholds, "assistance", profile.assistance);
      read_floors(thresholds, "recovery_strong", profile.recovery_strong);
      profile.staged = true;
    }
    if (thresholds.size() != (profile.staged ? 5U : 3U))
      throw std::runtime_error("unexpected Road3 thresholds");
    profile.validate();
    const auto training = require_node(root, "training", "manifest");
    if (!training["selection_sha256"].empty())
      require_hash(training, "selection_sha256");
    for (const auto key : {"checkpoint", "config", "dataset_audit"})
      require_hash(require_node(training, key, "training"), "sha256");
    if (manifest.quantized) {
      const auto ptq = require_node(conversion, "ptq", "conversion");
      if (read_string(ptq, "source", "ptq") != "train" || read_int(ptq, "count", "ptq") != 1000)
        throw std::runtime_error("expected 1000 training crops for Road3 PTQ");
      for (const auto key : {"train_sha256", "samples_sha256", "list_sha256"})
        require_hash(ptq, key);
    }
  } else if (manifest.quantized || !root["thresholds"].empty()) {
    throw std::runtime_error("quantization and class thresholds require Road3");
  }
  if (!manifest.quantized && !conversion["ptq"].empty()) {
    throw std::runtime_error("FP model declares PTQ data");
  }
  require_float_triplet(conversion, "mean_values", 0.0F);
  require_float_triplet(conversion, "std_values", 255.0F);

  const auto input_shape = read_shape(input, "input");
  if (input_shape[0] != 1 || input_shape[1] != input_shape[2] ||
      input_shape[1] < 32 || input_shape[1] % 32 != 0 ||
      input_shape[3] != 3 ||
      read_string(input, "dtype", "input") != "uint8" ||
      read_string(input, "layout", "input") != "NHWC" ||
      read_string(input, "color_order", "input") != "RGB" ||
      read_int(input, "pad_value", "input") != kPadValue) {
    throw std::runtime_error(
        "detector manifest input must be square RGB UINT8 NHWC with pad 114");
  }
  manifest.input_size = static_cast<int>(input_shape[1]);

  const cv::FileNode outputs = require_node(root, "outputs", "manifest");
  if (!outputs.isSeq() || (outputs.size() != 6 && outputs.size() != 9)) {
    throw std::runtime_error("detector manifest must declare six or nine outputs");
  }
  const bool score_sum = outputs.size() == 9;
  if (manifest.profile.vocabulary == DetectorVocabulary::kRoad3 &&
      (score_sum || (manifest.input_size != 416 && manifest.input_size != 512 &&
                     manifest.input_size != 640)))
    throw std::runtime_error("expected six Road3 maps at side 416, 512 or 640");
  std::size_t output_index = 0;
  for (const int stride : {8, 16, 32}) {
    const int grid = manifest.input_size / stride;
    const std::vector<std::pair<std::string, int>> roles = score_sum
        ? std::vector<std::pair<std::string, int>>{
              {"box_s" + std::to_string(stride), 4 * manifest.dfl_bins},
              {"class_s" + std::to_string(stride), manifest.class_count},
              {"score_sum_s" + std::to_string(stride), 1}}
        : std::vector<std::pair<std::string, int>>{
              {"box_s" + std::to_string(stride), 4 * manifest.dfl_bins},
              {"class_s" + std::to_string(stride), manifest.class_count}};
    for (const auto& role : roles) {
      const cv::FileNode node = outputs[static_cast<int>(output_index)];
      TensorContract tensor;
      tensor.name = read_string(node, "name", "outputs");
      tensor.role = read_string(node, "role", "outputs");
      tensor.shape = read_shape(node, "outputs");
      tensor.dtype = read_string(node, "dtype", "outputs");
      tensor.layout = read_string(node, "layout", "outputs");
      if (tensor.role != role.first ||
          (manifest.profile.vocabulary == DetectorVocabulary::kRoad3 && tensor.name != tensor.role) ||
          tensor.shape !=
              std::vector<std::int64_t>({1, role.second, grid, grid}) ||
          tensor.dtype != "float32" || tensor.layout != "NCHW") {
        throw std::runtime_error("detector manifest output contract mismatch at " +
                                 role.first);
      }
      manifest.outputs.push_back(std::move(tensor));
      ++output_index;
    }
  }
  return manifest;
}

inline void validate_model_tensor(const rknn_tensor_attr& attr, bool quantized,
                                  const std::string& role) {
  if (!quantized) {
    // RK3588 runtime 2.1.0 also describes FP16 ports with an identity
    // affine transform. Check the physical type before accepting that case.
    const bool identity_affine =
        attr.qnt_type == RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC &&
        attr.zp == 0 && attr.scale == 1.F;
    if ((attr.type != RKNN_TENSOR_FLOAT32 && attr.type != RKNN_TENSOR_FLOAT16) ||
        (attr.qnt_type != RKNN_TENSOR_QNT_NONE && !identity_affine))
      throw std::runtime_error("expected FP tensor for " + role);
    return;
  }
  const bool signed_type = attr.type == RKNN_TENSOR_INT8;
  if ((!signed_type && attr.type != RKNN_TENSOR_UINT8) ||
      attr.qnt_type != RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC ||
      !std::isfinite(attr.scale) || attr.scale <= 0 ||
      attr.zp < (signed_type ? -128 : 0) || attr.zp > (signed_type ? 127 : 255))
    throw std::runtime_error("invalid 8-bit affine tensor for " + role);
}

inline std::vector<std::string> verify_files(const YoloRknnEngineConfig& config,
                                             const DetectorManifest& manifest) {
  const std::filesystem::path model_path(config.model_path);
  const std::filesystem::path labels_path(config.labels_path);
  if (model_path.filename() != manifest.model_file ||
      labels_path.filename() != manifest.labels_file) {
    throw std::runtime_error("detector artifact filenames do not match manifest");
  }
  if (!std::filesystem::is_regular_file(model_path) ||
      std::filesystem::file_size(model_path) != manifest.model_size) {
    throw std::runtime_error("detector model size does not match manifest");
  }
  const auto model_sha256 = sha256_file(config.model_path);
  const auto labels_sha256 = sha256_file(config.labels_path);
  if (model_sha256 != manifest.model_sha256) {
    throw std::runtime_error("detector model SHA-256 does not match manifest");
  }
  if (labels_sha256 != manifest.labels_sha256) {
    throw std::runtime_error("detector labels SHA-256 does not match manifest");
  }
  auto labels = read_labels(config.labels_path);
  if (road3_labels(labels) != (manifest.profile.vocabulary == DetectorVocabulary::kRoad3))
    throw std::runtime_error("Road3 detector labels do not match profile");
  if (labels.size() != static_cast<std::size_t>(manifest.class_count)) {
    throw std::runtime_error("detector labels count does not match manifest");
  }
  if (config.class_id >= manifest.class_count) {
    throw std::invalid_argument("detector class filter exceeds manifest class count");
  }
  return labels;
}

}  // namespace nanotrack::detector_manifest
