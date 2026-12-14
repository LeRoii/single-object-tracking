#include "nanotrack_v3.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <utility>

namespace nanotrack {
namespace {

std::size_t tensor_elements(const rknn_tensor_attr& attr) {
  return static_cast<std::size_t>(attr.n_elems);
}

int rounded_positive(float value) {
  if (!std::isfinite(value) || value <= 0.0F) {
    throw std::runtime_error("crop size is not finite and positive");
  }
  return static_cast<int>(std::floor(value + 0.5F));
}

std::vector<float> feature_for_nhwc_input(const std::vector<float>& nchw,
                                          const rknn_tensor_attr& input) {
  if (input.fmt != RKNN_TENSOR_NHWC || input.n_dims != 4 || input.dims[0] != 1) {
    throw std::runtime_error("head feature input must be rank-4 NHWC with batch size one");
  }
  return nchw_to_nhwc(nchw, static_cast<int>(input.dims[3]),
                      static_cast<int>(input.dims[1]),
                      static_cast<int>(input.dims[2]));
}

}  // namespace

NanoTrackV3::NanoTrackV3(const std::string& model_dir) {
  namespace fs = std::filesystem;
  template_model_ = std::make_unique<RknnModel>(
      (fs::path(model_dir) / "template_backbone.rknn").string());
  search_model_ = std::make_unique<RknnModel>(
      (fs::path(model_dir) / "search_backbone.rknn").string());
  head_model_ =
      std::make_unique<RknnModel>((fs::path(model_dir) / "head.rknn").string());
  validate_model_interfaces();
}

void NanoTrackV3::configure_visual_tracking(const ControllerConfig& config) {
  native_geometry_.reset();
  local_search_.reset();
  edge_prediction_.reset();
  recovery_growth_.reset();
  if (!config.guarded_visual_tracking_enabled) return;
  auto& geometry = native_geometry_.emplace();
  geometry.guard_weak_jumps(config.weak_psr, config.occlusion_motion_residual_threshold);
  geometry.enable_measured_shape(config);
  geometry.enable_appearance(config, true);
  local_search_.emplace(config, true, true);
  edge_prediction_.emplace(config);
}

void NanoTrackV3::finish_visual_tracking(const ImageView& image, RuntimeFrameResult& result) {
  if (!native_geometry_) return;
  recovery_growth_.reset();
  native_geometry_->finish(result.output, result.observations, committed_bbox_,
                           {frame_width_, frame_height_});
  const auto frame = mat_view(image);
  // These provisional boxes cannot confirm a recovery or authorize control.
  if (const auto match = local_search_->update(frame, result))
    local_search_->publish(*match, result, frame.size());
  edge_prediction_->update(result, {frame_width_, frame_height_});
}

void NanoTrackV3::validate_model_interfaces() {
  if (template_model_->inputs().size() != 1 || template_model_->outputs().size() != 1 ||
      search_model_->inputs().size() != 1 || search_model_->outputs().size() != 1 ||
      head_model_->inputs().size() != 2 || head_model_->outputs().size() != 2) {
    throw std::runtime_error("unexpected NanoTrack V3 RKNN input/output counts");
  }
  const std::size_t template_elements = tensor_elements(template_model_->outputs()[0]);
  const std::size_t search_elements = tensor_elements(search_model_->outputs()[0]);
  if (tensor_elements(head_model_->inputs()[0]) != template_elements ||
      tensor_elements(head_model_->inputs()[1]) != search_elements) {
    throw std::runtime_error("backbone feature sizes do not match head input metadata");
  }
  const std::size_t cls_elements = tensor_elements(head_model_->outputs()[0]);
  const std::size_t loc_elements = tensor_elements(head_model_->outputs()[1]);
  if (cls_elements % 2 != 0 || loc_elements != 2 * cls_elements) {
    throw std::runtime_error("head output channel counts are not classification=2 and box=4");
  }
  const std::size_t positions = cls_elements / 2;
  const int output_size = static_cast<int>(std::lround(std::sqrt(positions)));
  if (static_cast<std::size_t>(output_size * output_size) != positions) {
    throw std::runtime_error("head classification output is not a square grid");
  }
  config_.output_size = output_size;
  config_.stride = 16;
  config_.penalty_k = 0.138F;
  config_.window_influence = 0.455F;
  config_.learning_rate = 0.348F;
}

cv::Mat NanoTrackV3::crop(const cv::Mat& frame, float center_x, float center_y,
                          int output_size, int original_size,
                          const cv::Scalar& padding_color) const {
  const float half = (original_size + 1.0F) / 2.0F;
  int xmin = static_cast<int>(std::floor(center_x - half + 0.5F));
  int ymin = static_cast<int>(std::floor(center_y - half + 0.5F));
  int xmax = xmin + original_size - 1;
  int ymax = ymin + original_size - 1;
  const int left = std::max(0, -xmin);
  const int top = std::max(0, -ymin);
  const int right = std::max(0, xmax - frame.cols + 1);
  const int bottom = std::max(0, ymax - frame.rows + 1);
  xmin += left;
  xmax += left;
  ymin += top;
  ymax += top;

  cv::Mat padded;
  if (left || top || right || bottom) {
    cv::copyMakeBorder(frame, padded, top, bottom, left, right,
                       cv::BORDER_CONSTANT, padding_color);
  } else {
    padded = frame;
  }
  cv::Mat patch = padded(cv::Rect(xmin, ymin, xmax - xmin + 1, ymax - ymin + 1));
  if (patch.cols != output_size || patch.rows != output_size) {
    cv::resize(patch, patch, cv::Size(output_size, output_size), 0, 0,
               cv::INTER_LINEAR);
  } else {
    patch = patch.clone();
  }
  if (!patch.isContinuous()) patch = patch.clone();
  return patch;
}

void NanoTrackV3::initialize(const cv::Mat& frame, const BBox& bbox) {
  if (frame.empty() || frame.type() != CV_8UC3) {
    throw std::invalid_argument("initial frame must be a non-empty 8-bit BGR image");
  }
  validate_bbox(bbox, frame.cols, frame.rows);
  const cv::Scalar channel_average = cv::mean(frame);
  templates_.initialize(extract_template_feature(frame, bbox, channel_average));
  frame_width_ = frame.cols;
  frame_height_ = frame.rows;
  committed_bbox_ = bbox;
  recovery_growth_.reset();
  if (native_geometry_) native_geometry_->initialize(bbox);
  channel_average_ = channel_average;
  search_token_ = 0;
  initialized_ = true;
}

std::vector<float> NanoTrackV3::extract_template_feature(
    const cv::Mat& frame, const BBox& bbox, const cv::Scalar& padding_color) {
  validate_bbox(bbox, frame.cols, frame.rows);
  const float center_x = bbox.x + (bbox.width - 1.0F) / 2.0F;
  const float center_y = bbox.y + (bbox.height - 1.0F) / 2.0F;
  const float context_width = bbox.width + 0.5F * (bbox.width + bbox.height);
  const float context_height = bbox.height + 0.5F * (bbox.width + bbox.height);
  const int original_size = rounded_positive(std::sqrt(context_width * context_height));
  cv::Mat patch;
  if (native_geometry_) {
    patch = precise::crop(frame, bbox.x + (bbox.width - 1.0) / 2.0,
                          bbox.y + (bbox.height - 1.0) / 2.0, 127,
                          precise::python_round(precise::padded_size(bbox.width, bbox.height)),
                          padding_color);
  } else
  {
    patch = crop(frame, center_x, center_y, 127, original_size, padding_color);
  }
  auto outputs = template_model_->run(
      {{patch.data, patch.total() * patch.elemSize(), RKNN_TENSOR_UINT8,
        RKNN_TENSOR_NHWC}});
  if (outputs.size() != 1 || outputs[0].empty()) {
    throw std::runtime_error("template backbone returned no feature tensor");
  }
  return feature_for_nhwc_input(outputs[0], head_model_->inputs()[0]);
}

std::vector<std::vector<float>> NanoTrackV3::run_head_tensors(
    const std::vector<float>& template_feature,
    const std::vector<float>& search_feature) {
  auto head_outputs = head_model_->run(
      {{template_feature.data(), template_feature.size() * sizeof(float),
        RKNN_TENSOR_FLOAT32, RKNN_TENSOR_NHWC},
       {search_feature.data(), search_feature.size() * sizeof(float),
        RKNN_TENSOR_FLOAT32, RKNN_TENSOR_NHWC}});
  if (head_outputs.size() != 2) {
    throw std::runtime_error("head returned an unexpected output count");
  }
  return head_outputs;
}

cv::Mat NanoTrackV3::mat_view(const ImageView& image) const {
  if (image.data == nullptr || image.width <= 0 || image.height <= 0 ||
      image.channels != 3 ||
      image.stride_bytes < static_cast<std::size_t>(image.width * 3)) {
    throw std::invalid_argument("NanoTrack image view must be valid BGR8");
  }
  return cv::Mat(image.height, image.width, CV_8UC3,
                 const_cast<std::uint8_t*>(image.data), image.stride_bytes);
}

void NanoTrackV3::initialize(const ImageView& image, const BBox& bbox) {
  initialize(mat_view(image), bbox);
}

std::vector<TrackerObservation> NanoTrackV3::infer(const ImageView& image,
                                                   const SearchPlan& plan,
                                                   TemplateHeadExecution& heads) {
  if (!initialized_) throw std::logic_error("tracker has not been initialized");
  const cv::Mat frame = mat_view(image);
  if (frame.empty() || frame.type() != CV_8UC3 || frame.cols != frame_width_ ||
      frame.rows != frame_height_) {
    throw std::invalid_argument("tracking frame must match the initialized BGR frame size");
  }
  validate_bbox(plan.predicted_bbox, frame_width_, frame_height_);
  BBox crop_reference = plan.tentative_visual_crop
      ? *plan.tentative_visual_crop : plan.predicted_bbox;
  if (native_geometry_ && native_geometry_->guarded()) {
    if (const auto crop = RecoveryGrowth::verification_crop(plan, {frame_width_, frame_height_}))
      crop_reference = *crop;
  }
  validate_bbox(crop_reference, frame_width_, frame_height_);
  if (!std::isfinite(plan.search_scale) || plan.search_scale < 1.0F) {
    throw std::invalid_argument("search scale must be finite and at least one");
  }
  TrackerState reference_state{
      crop_reference.x + (crop_reference.width - 1.0F) / 2.0F,
      crop_reference.y + (crop_reference.height - 1.0F) / 2.0F,
      crop_reference.width,
      crop_reference.height};
  const float context_width = reference_state.width +
                              0.5F * (reference_state.width + reference_state.height);
  const float context_height = reference_state.height +
                               0.5F * (reference_state.width + reference_state.height);
  const float size_z = std::sqrt(context_width * context_height);
  const float base_scale_z = 127.0F / size_z;
  const float padding = ((255.0F - 127.0F) / 2.0F) / base_scale_z;
  const int original_size = rounded_positive(
      (size_z + 2.0F * padding) * plan.search_scale);
  const float effective_scale_z = 255.0F / static_cast<float>(original_size);
  cv::Mat patch;
  if (native_geometry_) recovery_growth_ = RecoveryGrowth::from(plan);
  const bool native = native_geometry_ && native_geometry_->eligible(plan);
  double native_scale = 0.0;
  precise::State proposal{};
  if (native) {
    const auto& state = native_geometry_->state();
    const double size = precise::padded_size(state.width, state.height);
    native_scale = 127.0 / size;
    patch = precise::crop(frame, state.center_x, state.center_y, 255,
                          precise::python_round(size * 255.0 / 127.0), channel_average_);
  } else
  {
    patch = crop(frame, reference_state.center_x, reference_state.center_y,
                 255, original_size, channel_average_);
  }

  auto search_outputs = search_model_->run(
      {{patch.data, patch.total() * patch.elemSize(), RKNN_TENSOR_UINT8,
        RKNN_TENSOR_NHWC}});
  if (search_outputs.size() != 1 || search_outputs[0].empty()) {
    throw std::runtime_error("search backbone returned no feature tensor");
  }
  const std::vector<float> search_feature =
      feature_for_nhwc_input(search_outputs[0], head_model_->inputs()[1]);
  const std::uint64_t token = search_token_ + 1;
  std::vector<TrackerObservation> observations;
  heads = {};
  run_template_heads(
      templates_, plan.template_run_mode,
      [&](const RecentSafeTemplates::Feature& feature) -> std::optional<DecodeResult> {
        const auto tensors = run_head_tensors(feature, search_feature);
        if (native) {
          const auto decoded = precise::decode(tensors[0], tensors[1], native_geometry_->state(),
                                                native_scale, frame_width_, frame_height_);
          proposal = decoded.state;
          const auto box = clip_bbox(NativeGeometry::extent(proposal),
                                     frame_width_, frame_height_);
          if (box.width <= 0.0F || box.height <= 0.0F) return std::nullopt;
          return DecodeResult{box, {box.x + box.width * 0.5F, box.y + box.height * 0.5F,
                                    box.width, box.height}, decoded.score, decoded.metrics};
        }
        return try_decode_head(tensors[0], tensors[1], reference_state,
                               config_, effective_scale_z, frame_width_, frame_height_);
      },
      [&](TemplateKind kind, const std::optional<DecodeResult>& decoded) {
        switch (kind) {
          case TemplateKind::kRecent: heads.recent = true; break;
          case TemplateKind::kSafe:
            heads.safe_reused_recent = templates_.recent_matches_safe();
            heads.safe = !heads.safe_reused_recent;
            break;
          case TemplateKind::kStaged: heads.staged = true; break;
          case TemplateKind::kAnchor: break;
        }
        if (decoded) {
          if (native && kind == TemplateKind::kRecent)
            native_geometry_->propose(plan.frame_id, token, proposal);
          const BBox& size_reference = plan.response_continuity_crop &&
              plan.tentative_visual_crop ? *plan.tentative_visual_crop
                                         : committed_bbox_;
          observations.push_back(constrain_tracker_observation(
              TrackerObservation{plan.frame_id, plan.timestamp_ms, decoded->bbox,
                                 decoded->metrics, kind, token},
              size_reference, FrameSize{frame_width_, frame_height_}));
          if (native && kind == TemplateKind::kRecent) {
            observations.back().prior_visual_bbox = native_geometry_->prior_visual_bbox();
            observations.back().edge_clip = native_geometry_->edge_clip(
                proposal, frame_width_, frame_height_);
            observations.back().appearance_unconfirmed =
                native_geometry_->appearance_unconfirmed(frame, decoded->bbox, plan.frame_id);
            observations.back().scene_support = native_geometry_->scene_support(frame);
          }
          if (native && native_geometry_->guarded() && kind == TemplateKind::kSafe &&
              heads.safe_reused_recent)
            observations.back().paired_reanchor_eligible = false;
        }
      });
  search_token_ = token;
  if (native) {
    for (const auto& observation : observations) {
      if (!native_geometry_->reject_weak_jump(plan, observation, heads.safe_reused_recent))
        continue;
      heads.excluded_search_token = token;
      break;
    }
  }
  return observations;
}

void NanoTrackV3::commit_bbox(const BBox& bbox) {
  if (!initialized_) throw std::logic_error("tracker has not been initialized");
  validate_bbox(bbox, frame_width_, frame_height_);
  committed_bbox_ = bbox;
}

void NanoTrackV3::restore_bbox(const BBox& bbox) noexcept {
  committed_bbox_ = bbox;
}

void NanoTrackV3::prepare_recent(const ImageView& image, const BBox& bbox,
                                std::uint64_t transaction_id) {
  if (!initialized_) throw std::logic_error("tracker has not been initialized");
  if (templates_.pending_transaction_id()) {
    throw std::logic_error("a template transaction is already pending");
  }
  const cv::Mat frame = mat_view(image);
  if (frame.cols != frame_width_ || frame.rows != frame_height_) {
    throw std::invalid_argument("template frame size changed");
  }
  auto feature = extract_template_feature(frame, bbox, channel_average_);
  if (recovery_growth_)
    recovery_growth_->blend(bbox, {frame_width_, frame_height_}, templates_.recent(), feature);
  recovery_growth_.reset();
  templates_.prepare(std::move(feature), transaction_id);
}

bool NanoTrackV3::commit_recent(std::uint64_t transaction_id) noexcept {
  return templates_.commit(transaction_id);
}

bool NanoTrackV3::abort_recent(std::uint64_t transaction_id) noexcept {
  return templates_.abort(transaction_id);
}

void NanoTrackV3::discard_staged_recent() noexcept {
  if (const auto id = templates_.pending_transaction_id()) templates_.abort(*id);
}

}  // namespace nanotrack
