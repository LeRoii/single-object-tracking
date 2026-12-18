#include "yolo_rknn_engine.hpp"

#include "detector_manifest.hpp"
#include "scoped_cleanup.hpp"
#include "sha256.hpp"
#include "yolov8_postprocess.hpp"

#include <rknn_api.h>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace nanotrack {
namespace {

using detector_manifest::DetectorManifest;
using detector_manifest::TensorContract;
using detector_manifest::kPadValue;
using detector_manifest::validate_model_tensor;

bool finite_open_unit(float value) {
  return std::isfinite(value) && value > 0.0F && value < 1.0F;
}

void check_rknn(int status,
                const std::string& stage,
                const std::string& model_path) {
  if (status != 0) {
    throw std::runtime_error("RKNN stage=" + stage + " status=" +
                             std::to_string(status) + " model=" + model_path);
  }
}

std::vector<std::uint8_t> read_binary_file(const std::string& path) {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) throw std::runtime_error("cannot open detector model: " + path);
  const std::streamsize size = stream.tellg();
  if (size <= 0 ||
      static_cast<std::uint64_t>(size) >
          std::numeric_limits<std::uint32_t>::max()) {
    throw std::runtime_error("detector model size is invalid: " + path);
  }
  stream.seekg(0, std::ios::beg);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  if (!stream.read(reinterpret_cast<char*>(bytes.data()), size)) {
    throw std::runtime_error("cannot read complete detector model: " + path);
  }
  return bytes;
}

std::string tensor_description(const rknn_tensor_attr& attr) {
  std::ostringstream stream;
  stream << attr.name << ',';
  for (std::uint32_t index = 0; index < attr.n_dims; ++index) {
    if (index) stream << 'x';
    stream << attr.dims[index];
  }
  stream << ',' << get_type_string(attr.type) << ','
         << get_format_string(attr.fmt) << ",bytes=" << attr.size;
  return stream.str();
}

void print_tensor(const char* direction, const rknn_tensor_attr& attr) {
  std::cout << "YOLO_RKNN_TENSOR direction=" << direction
            << " index=" << attr.index
            << " description=" << tensor_description(attr)
            << " qnt=" << get_qnt_type_string(attr.qnt_type)
            << " zp=" << attr.zp << " scale=" << attr.scale << '\n';
}

void validate_actual_shape(const rknn_tensor_attr& attr,
                           const std::vector<std::int64_t>& expected,
                           rknn_tensor_format expected_format,
                           const std::string& role) {
  if (attr.n_dims != expected.size() || attr.fmt != expected_format) {
    throw std::runtime_error("RKNN " + role + " rank/layout mismatch: expected " +
                             get_format_string(expected_format) + ", got " +
                             get_format_string(attr.fmt));
  }
  for (std::size_t index = 0; index < expected.size(); ++index) {
    if (attr.dims[index] != static_cast<std::uint32_t>(expected[index])) {
      throw std::runtime_error("RKNN " + role +
                               " shape does not match detector manifest");
    }
  }
}

float milliseconds(std::chrono::steady_clock::duration duration) {
  return std::chrono::duration<float, std::milli>(duration).count();
}

}  // namespace

class YoloRknnEngine::Impl {
 public:
  explicit Impl(const YoloRknnEngineConfig& config) : config_(config) {
    if (config_.model_path.empty() || config_.manifest_path.empty() ||
        config_.labels_path.empty()) {
      throw std::invalid_argument("detector model, manifest, and labels are required");
    }
    if (!finite_open_unit(config_.confidence_threshold) ||
        !finite_open_unit(config_.nms_threshold) || config_.class_id < -1) {
      throw std::invalid_argument("detector thresholds or class filter are invalid");
    }

    manifest_ = detector_manifest::load_manifest(config_);
    labels_ = detector_manifest::verify_files(config_, manifest_);
    model_sha256_ = manifest_.model_sha256;
    labels_sha256_ = manifest_.labels_sha256;
    manifest_sha256_ = sha256_file(config_.manifest_path);

    model_bytes_ = read_binary_file(config_.model_path);
    try {
      check_rknn(rknn_init(&context_, model_bytes_.data(),
                           static_cast<std::uint32_t>(model_bytes_.size()), 0,
                           nullptr),
                 "init", config_.model_path);
      query_and_validate_tensors();
    } catch (...) {
      if (context_ != 0) {
        const int status = rknn_destroy(context_);
        if (status != 0) {
          std::cerr << "ERROR: RKNN stage=destroy_after_init_failure status="
                    << status << " model=" << config_.model_path << '\n';
        }
        context_ = 0;
      }
      throw;
    }
  }

  ~Impl() {
    if (context_ != 0) {
      const int status = rknn_destroy(context_);
      if (status != 0) {
        std::cerr << "ERROR: RKNN stage=destroy status=" << status
                  << " model=" << config_.model_path << '\n';
      }
    }
  }

  DetectorEngineResult infer_crop(const DetectorCropView& input_crop,
                                  const DetectorRequest& request) {
    const auto total_start = std::chrono::steady_clock::now();
    const auto& image = input_crop.pixels;
    const cv::Mat crop(image.height, image.width, CV_8UC3,
                       const_cast<std::uint8_t*>(image.data), image.stride_bytes);
    const int input_size = manifest_.input_size;
    const float scale = std::min(
        static_cast<float>(input_size) / static_cast<float>(crop.cols),
        static_cast<float>(input_size) / static_cast<float>(crop.rows));
    const int resized_width = std::clamp(
        static_cast<int>(std::lround(crop.cols * scale)), 1, input_size);
    const int resized_height = std::clamp(
        static_cast<int>(std::lround(crop.rows * scale)), 1, input_size);
    const int pad_left = (input_size - resized_width) / 2;
    const int pad_top = (input_size - resized_height) / 2;
    cv::Mat resized_bgr;
    cv::resize(crop, resized_bgr, cv::Size(resized_width, resized_height), 0.0,
               0.0, cv::INTER_LINEAR);
    cv::Mat resized_rgb;
    cv::cvtColor(resized_bgr, resized_rgb, cv::COLOR_BGR2RGB);
    cv::Mat input(input_size, input_size, CV_8UC3,
                  cv::Scalar(kPadValue, kPadValue, kPadValue));
    resized_rgb.copyTo(
        input(cv::Rect(pad_left, pad_top, resized_width, resized_height)));
    if (!input.isContinuous()) input = input.clone();
    const auto preprocess_end = std::chrono::steady_clock::now();

    rknn_input native_input{};
    native_input.index = 0;
    native_input.buf = input.data;
    native_input.size = static_cast<std::uint32_t>(input.total() * input.elemSize());
    native_input.pass_through = 0;
    native_input.type = RKNN_TENSOR_UINT8;
    native_input.fmt = RKNN_TENSOR_NHWC;
    check_rknn(rknn_inputs_set(context_, 1, &native_input), "inputs_set",
               config_.model_path);
    check_rknn(rknn_run(context_, nullptr), "run", config_.model_path);

    std::vector<rknn_output> native_outputs(output_attrs_.size());
    for (std::size_t index = 0; index < native_outputs.size(); ++index) {
      native_outputs[index] = {};
      native_outputs[index].index = static_cast<std::uint32_t>(index);
      // The SDK dequantizes exactly once. Both manifest variants describe
      // the logical float NCHW view consumed by the DFL decoder.
      native_outputs[index].want_float = 1;
      native_outputs[index].is_prealloc = 0;
    }
    check_rknn(rknn_outputs_get(context_, native_outputs.size(),
                                native_outputs.data(), nullptr),
               "outputs_get", config_.model_path);
    ScopedCleanup output_cleanup(
        [&] {
          return rknn_outputs_release(
              context_, static_cast<std::uint32_t>(native_outputs.size()),
              native_outputs.data());
        },
        [&](int status) {
          if (status != 0) {
            std::cerr << "ERROR: RKNN stage=outputs_release_fallback status="
                      << status << " model=" << config_.model_path << '\n';
          }
        });
    const auto inference_end = std::chrono::steady_clock::now();

    DetectorEngineResult result;
    try {
      std::vector<YoloV8ScaleTensors> scales;
      const std::size_t per_scale = native_outputs.size() / 3;
      for (std::size_t scale_index = 0; scale_index < 3; ++scale_index) {
        const std::size_t base = scale_index * per_scale;
        YoloV8ScaleTensors scale_tensors;
        scale_tensors.box = output_view(native_outputs[base],
                                        manifest_.outputs[base]);
        scale_tensors.classes = output_view(native_outputs[base + 1],
                                            manifest_.outputs[base + 1]);
        if (per_scale == 3) {
          scale_tensors.score_sum = output_view(
              native_outputs[base + 2], manifest_.outputs[base + 2]);
        }
        scales.push_back(std::move(scale_tensors));
      }
      YoloV8DecodeOptions options;
      options.input_width = input_size;
      options.input_height = input_size;
      options.confidence_threshold = config_.confidence_threshold;
      options.nms_threshold = config_.nms_threshold;
      options.class_id = config_.class_id;
      options.max_candidates = request.max_candidates;
      options.class_thresholds = manifest_.profile.detection_floors(
          request.purpose == DetectorRequestPurpose::kSearchRecovery);
      LetterboxTransform transform;
      transform.roi = BBox{static_cast<float>(input_crop.left),
                           static_cast<float>(input_crop.top),
                           static_cast<float>(image.width),
                           static_cast<float>(image.height)};
      transform.frame_width = input_crop.frame.width;
      transform.frame_height = input_crop.frame.height;
      transform.scale = scale;
      transform.pad_x = static_cast<float>(pad_left);
      transform.pad_y = static_cast<float>(pad_top);
      YoloV8DecodeResult decoded =
          decode_yolov8_with_stats(scales, options, transform);
      result.candidates = std::move(decoded.candidates);
      result.raw_candidate_count = decoded.raw_candidate_count;
      result.filtered_candidate_count = decoded.filtered_candidate_count;
      check_rknn(output_cleanup.release(), "outputs_release",
                 config_.model_path);
    } catch (...) {
      const std::exception_ptr original = std::current_exception();
      if (output_cleanup.armed()) {
        const int status = output_cleanup.release();
        if (status != 0) {
          std::cerr << "ERROR: RKNN stage=outputs_release_after_inference_failure status="
                    << status << " model=" << config_.model_path << '\n';
        }
      }
      std::rethrow_exception(original);
    }
    const auto postprocess_end = std::chrono::steady_clock::now();
    result.timing.preprocess_ms = milliseconds(preprocess_end - total_start);
    result.timing.inference_ms = milliseconds(inference_end - preprocess_end);
    result.timing.postprocess_ms = milliseconds(postprocess_end - inference_end);
    result.timing.total_ms = milliseconds(postprocess_end - total_start);
    return result;
  }

  const std::string& model_sha256() const { return model_sha256_; }
  const std::string& manifest_sha256() const { return manifest_sha256_; }
  const std::string& labels_sha256() const { return labels_sha256_; }
  const std::string& api_version() const { return api_version_; }
  const std::string& driver_version() const { return driver_version_; }
  const std::string& input_tensor_description() const {
    return input_tensor_description_;
  }
  const std::vector<std::string>& output_tensor_descriptions() const {
    return output_tensor_descriptions_;
  }
  const std::vector<std::string>& labels() const { return labels_; }
  const DetectorProfile& detector_profile() const { return manifest_.profile; }

 private:
  void query_and_validate_tensors() {
    rknn_sdk_version version{};
    check_rknn(rknn_query(context_, RKNN_QUERY_SDK_VERSION, &version,
                          sizeof(version)),
               "query_sdk_version", config_.model_path);
    api_version_ = version.api_version;
    driver_version_ = version.drv_version;

    rknn_input_output_num counts{};
    check_rknn(rknn_query(context_, RKNN_QUERY_IN_OUT_NUM, &counts,
                          sizeof(counts)),
               "query_input_output_count", config_.model_path);
    if (counts.n_input != 1 || counts.n_output != manifest_.outputs.size()) {
      throw std::runtime_error("RKNN input/output count does not match manifest");
    }
    input_attrs_.resize(counts.n_input);
    output_attrs_.resize(counts.n_output);
    for (std::uint32_t index = 0; index < counts.n_input; ++index) {
      input_attrs_[index] = {};
      input_attrs_[index].index = index;
      check_rknn(rknn_query(context_, RKNN_QUERY_INPUT_ATTR,
                            &input_attrs_[index], sizeof(rknn_tensor_attr)),
                 "query_input_attr[" + std::to_string(index) + "]",
                 config_.model_path);
      print_tensor("input", input_attrs_[index]);
    }
    for (std::uint32_t index = 0; index < counts.n_output; ++index) {
      output_attrs_[index] = {};
      output_attrs_[index].index = index;
      check_rknn(rknn_query(context_, RKNN_QUERY_OUTPUT_ATTR,
                            &output_attrs_[index], sizeof(rknn_tensor_attr)),
                 "query_output_attr[" + std::to_string(index) + "]",
                 config_.model_path);
      print_tensor("output", output_attrs_[index]);
    }

    const rknn_tensor_attr& input = input_attrs_.front();
    validate_actual_shape(input, {1, manifest_.input_size, manifest_.input_size, 3},
                          RKNN_TENSOR_NHWC, "input");
    validate_model_tensor(input, manifest_.quantized, "input");
    input_tensor_description_ = tensor_description(input);

    for (std::size_t index = 0; index < output_attrs_.size(); ++index) {
      const rknn_tensor_attr& output = output_attrs_[index];
      validate_actual_shape(output, manifest_.outputs[index].shape,
                            RKNN_TENSOR_NCHW,
                            manifest_.outputs[index].role);
      validate_model_tensor(output, manifest_.quantized, manifest_.outputs[index].role);
      output_tensor_descriptions_.push_back(tensor_description(output));
    }
    std::cout << "YOLO_RKNN_MODEL path=" << config_.model_path
              << " manifest=" << config_.manifest_path
              << " labels=" << config_.labels_path
              << " api=" << api_version_ << " driver=" << driver_version_
              << " target=" << manifest_.target_platform
              << " quantized=" << manifest_.quantized
              << " outputs=" << output_attrs_.size() << '\n';
  }

  YoloTensorView output_view(const rknn_output& output,
                             const TensorContract& contract) const {
    std::size_t elements = 1;
    for (const std::int64_t dimension : contract.shape) {
      elements *= static_cast<std::size_t>(dimension);
    }
    const std::size_t expected_bytes = elements * sizeof(float);
    if (output.buf == nullptr || output.size != expected_bytes) {
      throw std::runtime_error("RKNN float output size mismatch for " +
                               contract.role);
    }
    return YoloTensorView{YoloTensorType::kFloat32,
                          YoloTensorLayout::kNchw,
                          output.buf,
                          output.size,
                          contract.shape,
                          1.0F,
                          0};
  }

  YoloRknnEngineConfig config_;
  DetectorManifest manifest_;
  std::vector<std::string> labels_;
  std::vector<std::uint8_t> model_bytes_;
  rknn_context context_ = 0;
  std::vector<rknn_tensor_attr> input_attrs_;
  std::vector<rknn_tensor_attr> output_attrs_;
  std::string model_sha256_;
  std::string manifest_sha256_;
  std::string labels_sha256_;
  std::string api_version_;
  std::string driver_version_;
  std::string input_tensor_description_;
  std::vector<std::string> output_tensor_descriptions_;
};

YoloRknnEngine::YoloRknnEngine(const YoloRknnEngineConfig& config)
    : impl_(std::make_unique<Impl>(config)) {}

YoloRknnEngine::~YoloRknnEngine() = default;

DetectorEngineResult YoloRknnEngine::infer_crop(
    const DetectorCropView& crop, const DetectorRequest& request) {
  return impl_->infer_crop(crop, request);
}

const std::string& YoloRknnEngine::model_sha256() const {
  return impl_->model_sha256();
}
const std::string& YoloRknnEngine::manifest_sha256() const {
  return impl_->manifest_sha256();
}
const std::string& YoloRknnEngine::labels_sha256() const {
  return impl_->labels_sha256();
}
const std::string& YoloRknnEngine::api_version() const {
  return impl_->api_version();
}
const std::string& YoloRknnEngine::driver_version() const {
  return impl_->driver_version();
}
const std::string& YoloRknnEngine::input_tensor_description() const {
  return impl_->input_tensor_description();
}
const std::vector<std::string>&
YoloRknnEngine::output_tensor_descriptions() const {
  return impl_->output_tensor_descriptions();
}
const std::vector<std::string>& YoloRknnEngine::labels() const {
  return impl_->labels();
}

const DetectorProfile& YoloRknnEngine::detector_profile() const {
  return impl_->detector_profile();
}

}  // namespace nanotrack
