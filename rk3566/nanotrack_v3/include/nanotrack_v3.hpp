#pragma once

#include "recent_safe_templates.hpp"
#include "rknn_model.hpp"
#include "short_term_tracker.hpp"
#include "tracker_math.hpp"
#include "native_geometry.hpp"
#include "recovery_growth.hpp"
#include "local_search.hpp"
#include "edge_prediction.hpp"

#include <opencv2/core.hpp>

#include <memory>
#include <string>
#include <vector>

namespace nanotrack {

class NanoTrackV3 final : public ShortTermTracker {
 public:
  explicit NanoTrackV3(const std::string& model_dir);
  void initialize(const cv::Mat& frame, const BBox& bbox);
  void configure_visual_tracking(const ControllerConfig& config) override;
  void finish_visual_tracking(const ImageView& image, RuntimeFrameResult& result) override;
  void initialize(const ImageView& image, const BBox& bbox) override;
  std::vector<TrackerObservation> infer(const ImageView& image,
                                        const SearchPlan& plan,
                                        TemplateHeadExecution& heads) override;
  void commit_bbox(const BBox& bbox) override;
  void restore_bbox(const BBox& bbox) noexcept override;
  void prepare_recent(const ImageView& image, const BBox& bbox,
                      std::uint64_t transaction_id) override;
  bool commit_recent(std::uint64_t transaction_id) noexcept override;
  bool abort_recent(std::uint64_t transaction_id) noexcept override;
  void discard_staged_recent() noexcept override;
  const std::string& api_version() const { return template_model_->api_version(); }
  const std::string& driver_version() const { return template_model_->driver_version(); }

 private:
  cv::Mat crop(const cv::Mat& frame, float center_x, float center_y,
               int output_size, int original_size,
               const cv::Scalar& padding_color) const;
  void validate_model_interfaces();
  std::vector<float> extract_template_feature(const cv::Mat& frame,
                                              const BBox& bbox,
                                              const cv::Scalar& padding_color);
  std::vector<std::vector<float>> run_head_tensors(
      const std::vector<float>& template_feature,
      const std::vector<float>& search_feature);
  std::optional<NativeGeometry> native_geometry_;
  std::optional<LocalSearch> local_search_;
  std::optional<EdgePrediction> edge_prediction_;
  std::optional<RecoveryGrowth> recovery_growth_;
  cv::Mat mat_view(const ImageView& image) const;

  std::unique_ptr<RknnModel> template_model_;
  std::unique_ptr<RknnModel> search_model_;
  std::unique_ptr<RknnModel> head_model_;
  RecentSafeTemplates templates_;
  BBox committed_bbox_{};
  TrackerConfig config_{};
  cv::Scalar channel_average_{};
  int frame_width_ = 0;
  int frame_height_ = 0;
  std::uint64_t search_token_ = 0;
  bool initialized_ = false;
};

}  // namespace nanotrack
