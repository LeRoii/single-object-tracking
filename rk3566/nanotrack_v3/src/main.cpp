#include "cli.hpp"
#include "phase_camera_motion.hpp"
#include "controller_config.hpp"
#include "debug_telemetry.hpp"
#include "detector_adapter.hpp"
#include "interactive_control.hpp"
#include "interactive_debug_overlay.hpp"
#include "synchronous_detector_adapter.hpp"
#include "detector_crop.hpp"
#include "long_term_runtime.hpp"
#include "nanotrack_v3.hpp"
#include "target_class_session.hpp"
#include "tracker_math.hpp"
#include "tracking_log.hpp"
#include "yolo_detector_adapter.hpp"
#include "yolo_rknn_engine.hpp"

#include <opencv2/highgui.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <utility>

namespace {

nanotrack::ImageView image_view(const cv::Mat& frame) {
  if (frame.empty() || frame.type() != CV_8UC3) {
    throw std::invalid_argument("video frame must be a non-empty BGR8 image");
  }
  return nanotrack::ImageView{frame.data, frame.cols, frame.rows, frame.step,
                              frame.channels()};
}

bool lower_occluding_band(const cv::Mat& frame, const nanotrack::BBox& bbox) {
  if (bbox.width <= 0.0F || bbox.height <= 0.0F) return false;
  const int x0 = std::clamp(static_cast<int>(std::floor(bbox.x - 2.0F * bbox.width)),
                            0, frame.cols);
  const int x1 = std::clamp(static_cast<int>(std::ceil(bbox.x + 3.0F * bbox.width)),
                            0, frame.cols);
  const int y0 = std::clamp(static_cast<int>(std::floor(bbox.y - bbox.height)),
                            0, frame.rows);
  const int y1 = std::clamp(static_cast<int>(std::ceil(bbox.y + 2.0F * bbox.height)),
                            0, frame.rows);
  if (x1 <= x0 || y1 <= y0) return false;
  cv::Mat gray;
  cv::cvtColor(frame(cv::Rect(x0, y0, x1 - x0, y1 - y0)), gray,
               cv::COLOR_BGR2GRAY);
  cv::Mat edges;
  cv::Canny(gray, edges, 70.0, 150.0);
  std::vector<cv::Vec4i> lines;
  cv::HoughLinesP(edges, lines, 1.0, CV_PI / 180.0, 45,
                  std::max(35, static_cast<int>(2.0F * bbox.width)), 12.0);
  bool lower_crossing = false;
  bool upper_crossing = false;
  for (const auto& line : lines) {
    const int dx = line[2] - line[0];
    const int dy = line[3] - line[1];
    if (std::abs(dy) > 0.1F * std::max(1, std::abs(dx)) ||
        std::hypot(static_cast<float>(dx), static_cast<float>(dy)) <
            4.0F * bbox.width ||
        std::min(line[0], line[2]) + x0 > bbox.x ||
        std::max(line[0], line[2]) + x0 < bbox.x + bbox.width) {
      continue;
    }
    const float relative_y =
        (0.5F * (line[1] + line[3]) + y0 - bbox.y) / bbox.height;
    if (relative_y >= 0.3F && relative_y <= 0.8F) upper_crossing = true;
    if (relative_y >= 1.5F && relative_y <= 1.85F) lower_crossing = true;
  }
  return lower_crossing && !upper_crossing;
}

cv::Scalar state_color(const nanotrack::ControllerOutput& output) {
  if (output.control_valid) return cv::Scalar(0, 255, 0);
  switch (output.mode) {
    case nanotrack::TrackingMode::kTracking: return cv::Scalar(0, 255, 255);
    case nanotrack::TrackingMode::kSuspected: return cv::Scalar(0, 255, 255);
    case nanotrack::TrackingMode::kUncertain: return cv::Scalar(0, 255, 255);
    case nanotrack::TrackingMode::kLocalRecovery: return cv::Scalar(0, 165, 255);
    case nanotrack::TrackingMode::kAssistedRecovery: return cv::Scalar(255, 0, 255);
    case nanotrack::TrackingMode::kLost: return cv::Scalar(0, 0, 255);
    case nanotrack::TrackingMode::kOcclusionHold: return cv::Scalar(255, 255, 0);
  }
  return cv::Scalar(0, 0, 255);
}

cv::Mat render_annotated(const cv::Mat& source,
                         const nanotrack::BBox& bbox,
                         const nanotrack::ControllerOutput& output,
                         int output_width,
                         int output_height) {
  cv::Mat rendered;
  if (source.cols != output_width || source.rows != output_height) {
    cv::resize(source, rendered, cv::Size(output_width, output_height), 0.0,
               0.0, cv::INTER_AREA);
  } else {
    rendered = source.clone();
  }
  const float scale_x = static_cast<float>(output_width) / source.cols;
  const float scale_y = static_cast<float>(output_height) / source.rows;
  const cv::Rect rectangle(
      static_cast<int>(std::lround(bbox.x * scale_x)),
      static_cast<int>(std::lround(bbox.y * scale_y)),
      std::max(1, static_cast<int>(std::lround(bbox.width * scale_x))),
      std::max(1, static_cast<int>(std::lround(bbox.height * scale_y))));
  const cv::Scalar color = state_color(output);
  cv::rectangle(rendered, rectangle, color, 2);
  const std::string label =
      std::string(output.tracking_phase == nanotrack::TrackingPhase::kSuspected
                      ? "SUSPECTED / RECENT OBSERVATION"
                      : nanotrack::to_string(output.tracking_phase)) + " " +
      nanotrack::to_string(output.quality) +
      (output.control_valid ? " CTRL" : " NO_CTRL");
  cv::putText(rendered, label,
              cv::Point(std::max(0, rectangle.x),
                        std::max(18, rectangle.y - 6)),
              cv::FONT_HERSHEY_SIMPLEX, 0.55, color, 2, cv::LINE_AA);
  return rendered;
}

cv::Mat render_display(
    const cv::Mat& source,
    const std::optional<nanotrack::RuntimeFrameResult>& result) {
  cv::Mat rendered = source.clone();
  if (result) {
    const auto& display = result->output.display_bbox;
    const cv::Rect display_rectangle(
        static_cast<int>(std::lround(display.x)),
        static_cast<int>(std::lround(display.y)),
        std::max(1, static_cast<int>(std::lround(display.width))),
        std::max(1, static_cast<int>(std::lround(display.height))));
    const cv::Scalar color = result->output.tracking_phase ==
        nanotrack::TrackingPhase::kSearching
        ? cv::Scalar(0, 0, 255) : cv::Scalar(255, 255, 255);
    cv::rectangle(rendered, display_rectangle, color, 3);
  }
  return rendered;
}

cv::Mat render_debug(const cv::Mat& source,
                     const nanotrack::RuntimeFrameResult* result,
                     std::size_t frame_id,
                     bool playing,
                     const std::vector<std::string>& labels) {
  cv::Mat rendered = source.clone();
  std::optional<nanotrack::InteractiveDebugOverlay> overlay;
  if (result) {
    overlay = nanotrack::make_interactive_debug_overlay(*result, labels);
    const auto box_color = [](nanotrack::DebugBoxKind kind) {
      switch (kind) {
        case nanotrack::DebugBoxKind::kMotionPrediction:
          return cv::Scalar(255, 255, 0);
        case nanotrack::DebugBoxKind::kDetectorCandidatePass:
          return cv::Scalar(255, 0, 255);
        case nanotrack::DebugBoxKind::kDetectorCandidateRejected:
          return cv::Scalar(128, 128, 128);
        case nanotrack::DebugBoxKind::kDetectorCandidate:
          return cv::Scalar(0, 165, 255);
        case nanotrack::DebugBoxKind::kDetectorProbe:
          return cv::Scalar(0, 165, 255);
        case nanotrack::DebugBoxKind::kNanoTrackAnchor:
          return cv::Scalar(255, 0, 0);
        case nanotrack::DebugBoxKind::kNanoTrackSafe:
        case nanotrack::DebugBoxKind::kNanoTrackStaged:
        case nanotrack::DebugBoxKind::kNanoTrackRecent:
          return cv::Scalar(0, 255, 255);
        case nanotrack::DebugBoxKind::kTentativeControl:
        case nanotrack::DebugBoxKind::kAcceptedControl:
        case nanotrack::DebugBoxKind::kSearchControlPrediction:
          return cv::Scalar(0, 255, 0);
        case nanotrack::DebugBoxKind::kSearchHint:
          return cv::Scalar(203, 192, 255);
        case nanotrack::DebugBoxKind::kCoastSearchProbe:
          return cv::Scalar(255, 0, 0);
        case nanotrack::DebugBoxKind::kCoastConfirmProbe:
          return cv::Scalar(0, 165, 255);
        case nanotrack::DebugBoxKind::kTargetClassInitializationSelected:
          return cv::Scalar(255, 255, 255);
      }
      return cv::Scalar(0, 0, 255);
    };
    for (std::size_t index = 0; index < overlay->boxes.size(); ++index) {
      const nanotrack::DebugBoxDescriptor& descriptor =
          overlay->boxes[index];
      if (!std::isfinite(descriptor.bbox.x) ||
          !std::isfinite(descriptor.bbox.y) ||
          !std::isfinite(descriptor.bbox.width) ||
          !std::isfinite(descriptor.bbox.height) ||
          descriptor.bbox.x < 0.0F || descriptor.bbox.y < 0.0F ||
          descriptor.bbox.width <= 0.0F || descriptor.bbox.height <= 0.0F) {
        continue;
      }
      const cv::Rect rectangle(
          static_cast<int>(std::lround(descriptor.bbox.x)),
          static_cast<int>(std::lround(descriptor.bbox.y)),
          std::max(1, static_cast<int>(std::lround(descriptor.bbox.width))),
          std::max(1, static_cast<int>(std::lround(descriptor.bbox.height))));
      const cv::Scalar color = box_color(descriptor.kind);
      cv::rectangle(rendered, rectangle, color, descriptor.line_thickness);
      int baseline = 0;
      const cv::Size text_size = cv::getTextSize(
          descriptor.label, cv::FONT_HERSHEY_SIMPLEX, 0.44, 1, &baseline);
      const int rows_per_column = std::max(1, (rendered.rows - 130) / 18);
      const int column = static_cast<int>(index) / rows_per_column;
      const int row = static_cast<int>(index) % rows_per_column;
      const int label_x = std::max(
          8, rendered.cols - text_size.width - 8 - column *
              std::max(180, text_size.width + 12));
      const int label_y = 80 + row * 18;
      cv::rectangle(rendered,
                    cv::Rect(label_x, label_y - text_size.height - 3,
                             text_size.width + 4,
                             text_size.height + baseline + 4),
                    cv::Scalar(0, 0, 0), cv::FILLED);
      cv::putText(rendered, descriptor.label,
                  cv::Point(label_x + 2, label_y),
                  cv::FONT_HERSHEY_SIMPLEX, 0.44, color, 1, cv::LINE_AA);
    }
    for (std::size_t index = 0; index < overlay->texts.size(); ++index) {
      const std::string& label = overlay->texts[index].label;
      int baseline = 0;
      const cv::Size text_size = cv::getTextSize(
          label, cv::FONT_HERSHEY_SIMPLEX, 0.44, 1, &baseline);
      const std::size_t display_index = overlay->boxes.size() + index;
      const int rows_per_column = std::max(1, (rendered.rows - 130) / 18);
      const int column = static_cast<int>(display_index) / rows_per_column;
      const int row = static_cast<int>(display_index) % rows_per_column;
      const int label_x = std::max(
          8, rendered.cols - text_size.width - 8 - column *
              std::max(180, text_size.width + 12));
      const int label_y = 80 + row * 18;
      cv::rectangle(rendered,
                    cv::Rect(label_x, label_y - text_size.height - 3,
                             text_size.width + 4,
                             text_size.height + baseline + 4),
                    cv::Scalar(0, 0, 0), cv::FILLED);
      cv::putText(rendered, label, cv::Point(label_x + 2, label_y),
                  cv::FONT_HERSHEY_SIMPLEX, 0.44,
                  cv::Scalar(0, 0, 139), 1, cv::LINE_AA);
    }
  }
  const std::string status =
      "frame=" + std::to_string(frame_id) +
      (playing ? " PLAY" : " PAUSE") +
      (result ? " " + std::string(nanotrack::to_string(result->output.mode)) +
                    " " + overlay->status_label
              : " NO_TARGET");
  cv::rectangle(rendered, cv::Rect(0, 0, rendered.cols, 58),
                cv::Scalar(0, 0, 0), cv::FILLED);
  const cv::Scalar status_color =
      result && overlay->control_valid ? cv::Scalar(0, 255, 0)
                                       : cv::Scalar(0, 0, 255);
  cv::putText(rendered, status, cv::Point(12, 23),
              cv::FONT_HERSHEY_SIMPLEX, 0.60, status_color, 2,
              cv::LINE_AA);
  cv::putText(rendered,
              "N/Right: step  Space: play/pause  R: select/reset  D: view  Q/Esc: quit",
              cv::Point(12, 49), cv::FONT_HERSHEY_SIMPLEX, 0.52,
              cv::Scalar(255, 255, 255), 1, cv::LINE_AA);
  const int legend_top = std::max(58, rendered.rows - 42);
  cv::rectangle(rendered, cv::Rect(0, legend_top, rendered.cols,
                                   rendered.rows - legend_top),
                cv::Scalar(0, 0, 0), cv::FILLED);
  cv::putText(rendered,
              "CYAN Motion  MAGENTA KeyDet  ORANGE ActiveDet  GREEN Control",
              cv::Point(8, legend_top + 16), cv::FONT_HERSHEY_SIMPLEX, 0.38,
              cv::Scalar(255, 255, 255), 1, cv::LINE_AA);
  cv::putText(rendered,
              "BLUE Anchor  YELLOW Recent  PINK SearchHint  WHITE SelectedInit",
              cv::Point(8, legend_top + 34), cv::FONT_HERSHEY_SIMPLEX, 0.38,
              cv::Scalar(255, 255, 255), 1, cv::LINE_AA);
  return rendered;
}

cv::Mat render_debug_video(const cv::Mat& source,
                           const nanotrack::RuntimeFrameResult& result,
                           std::size_t frame_id,
                           bool playing,
                           const std::vector<std::string>& labels,
                           int output_width,
                           int output_height) {
  cv::Mat rendered = render_debug(source, &result, frame_id, playing, labels);
  if (rendered.cols == output_width && rendered.rows == output_height) {
    return rendered;
  }
  cv::Mat resized;
  cv::resize(rendered, resized, cv::Size(output_width, output_height), 0.0,
             0.0, cv::INTER_AREA);
  return resized;
}

bool window_visible(const std::string& window_name) noexcept {
  try {
    return nanotrack::interactive_window_visible(
        cv::getWindowProperty(window_name, cv::WND_PROP_VISIBLE));
  } catch (const cv::Exception&) {
    return false;
  }
}

void destroy_window(const std::string& window_name) noexcept {
  try {
    cv::destroyWindow(window_name);
  } catch (const cv::Exception&) {
  }
}

void click_mouse_callback(int event, int x, int y, int, void* userdata) {
  if (event != cv::EVENT_LBUTTONDOWN || userdata == nullptr) return;
  *static_cast<std::optional<nanotrack::InteractiveClickPoint>*>(userdata) =
      nanotrack::InteractiveClickPoint{x, y};
}

struct ClickSelectionResult {
  std::optional<nanotrack::InteractiveClickPoint> point;
  bool window_closed = false;
};

ClickSelectionResult select_target_click(const std::string& window_name,
                                         const cv::Mat& frame) {
  constexpr int width = nanotrack::kInteractiveWindowWidth;
  constexpr int height = nanotrack::kInteractiveWindowHeight;
  const nanotrack::InteractiveRect image = nanotrack::interactive_image_rect(
      frame.cols, frame.rows, width, height);
  cv::Mat canvas(height, width, CV_8UC3, cv::Scalar(0, 0, 0));
  cv::Mat image_area = canvas(cv::Rect(image.x, image.y, image.width, image.height));
  cv::resize(frame, image_area, cv::Size(image.width, image.height),
             0, 0, cv::INTER_AREA);
  cv::rectangle(canvas, cv::Rect(0, 0, width, 30), cv::Scalar(0, 0, 0), cv::FILLED);
  cv::putText(canvas, "Click target once, Esc/C: cancel", cv::Point(12, 22),
              cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 255), 1,
              cv::LINE_AA);
  std::optional<nanotrack::InteractiveClickPoint> clicked;
  cv::setMouseCallback(window_name, click_mouse_callback, &clicked);
  ClickSelectionResult result;
  while (true) {
    cv::imshow(window_name, canvas);
    const int key = cv::waitKeyEx(20);
    if (!window_visible(window_name)) {
      result.window_closed = true;
      break;
    }
    if (key == 27 || key == 'c' || key == 'C') break;
    if (clicked) {
      result.point = nanotrack::map_interactive_click(
          clicked->x, clicked->y, frame.cols, frame.rows, width, height);
      clicked.reset();
      if (result.point) break;
    }
  }
  try { cv::setMouseCallback(window_name, nullptr, nullptr); }
  catch (const cv::Exception&) {}
  return result;
}

std::string fnv1a64_file(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) throw std::runtime_error("cannot hash file: " + path.string());
  std::uint64_t hash = 14695981039346656037ULL;
  char buffer[8192];
  while (stream) {
    stream.read(buffer, sizeof(buffer));
    const std::streamsize count = stream.gcount();
    for (std::streamsize index = 0; index < count; ++index) {
      hash ^= static_cast<unsigned char>(buffer[index]);
      hash *= 1099511628211ULL;
    }
  }
  std::ostringstream encoded;
  encoded << std::hex << std::setw(16) << std::setfill('0') << hash;
  return encoded.str();
}

std::string fnv1a64_text(const std::string& text) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const unsigned char character : text) {
    hash ^= character;
    hash *= 1099511628211ULL;
  }
  std::ostringstream encoded;
  encoded << std::hex << std::setw(16) << std::setfill('0') << hash;
  return encoded.str();
}

void write_session_metadata(const std::string& path,
                            const nanotrack::Options& options,
                            const nanotrack::ControllerConfig& config,
                            const nanotrack::NanoTrackV3& tracker,
                            const nanotrack::MonotonicVideoClock& clock,
                            double source_fps,
                            std::size_t tracked_frames,
                            const nanotrack::LatencySummary& latency,
                            const nanotrack::DetectorSessionMetadata& detector,
                            nanotrack::TrackingSessionMetadata& metadata) {
  std::ofstream stream(path);
  if (!stream) throw std::runtime_error("cannot open session metadata: " + path);
  const std::filesystem::path manifest =
      std::filesystem::path(options.model_dir) / "manifest.json";
  const std::string config_hash =
      options.controller_config.empty()
          ? fnv1a64_text(nanotrack::controller_config_identity(config))
          : fnv1a64_file(options.controller_config);
  const double finite_source_fps =
      std::isfinite(source_fps) && source_fps > 0.0 ? source_fps : 0.0;
  metadata.video = options.video;
  metadata.model_dir = options.model_dir;
  metadata.manifest_hash_algorithm = "fnv1a64";
  metadata.manifest_hash = fnv1a64_file(manifest);
  metadata.controller_config = options.controller_config.empty()
                                   ? "builtin-defaults"
                                   : options.controller_config;
  metadata.controller_config_hash_algorithm = "fnv1a64";
  metadata.controller_config_hash = config_hash;
  metadata.sensor = config.sensor;
  metadata.detector_target_mode = config.detector_target_mode;
  metadata.detector_candidate_max_center_ratio =
      config.detector_candidate_max_center_ratio;
  metadata.occlusion_hold_frames = config.occlusion_hold_frames;
  metadata.occlusion_trigger_consecutive_unreliable =
      config.occlusion_trigger_consecutive_unreliable;
  metadata.occlusion_trigger_min_dimension_ratio =
      config.occlusion_trigger_min_dimension_ratio;
  metadata.occlusion_reference_window = config.occlusion_reference_window;
  nanotrack::apply_controller_config_metadata(metadata, config);
  metadata.rknn_api_version = tracker.api_version();
  metadata.rknn_driver_version = tracker.driver_version();
  metadata.source_fps = finite_source_fps;
  metadata.replay_fps = options.replay_fps;
  metadata.camera_motion = options.camera_motion;
  metadata.fps_fallback = clock.fps_fallback();
  metadata.frame_step_ms = clock.frame_step_ms();
  metadata.reliable_score = config.reliable_score;
  metadata.reliable_psr = config.reliable_psr;
  metadata.reliable_apce = config.reliable_apce;
  metadata.reliable_peak_margin = config.reliable_peak_margin;
  metadata.uncertain_ms = config.uncertain_ms;
  metadata.local_recovery_ms = config.local_recovery_ms;
  metadata.assisted_recovery_ms = config.assisted_recovery_ms;
  metadata.tracked_frames = tracked_frames;
  metadata.latency = latency;
  metadata.detector = detector;
  stream << nanotrack::tracking_session_metadata_json(metadata);
  if (!stream) throw std::runtime_error("cannot write session metadata: " + path);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    std::vector<std::string> arguments(argv, argv + argc);
    const nanotrack::Options options = nanotrack::parse_options(arguments);
    if (options.help) {
      std::cout << nanotrack::usage();
      return 0;
    }
    nanotrack::validate_input_paths(options);
    const auto artifacts = nanotrack::resolve_tracking_artifact_paths(
        options.output_boxes, options.session_metadata, options.output_video);
    if (!artifacts.frame_json_disabled_reason.empty()) {
      std::cerr << "Frame JSON companion disabled: " << artifacts.frame_json_disabled_reason << '\n';
    }
    nanotrack::ControllerConfig controller_config =
        options.controller_config.empty()
            ? nanotrack::default_controller_config(options.sensor)
            : nanotrack::load_controller_config(options.controller_config);
    if (controller_config.sensor != options.sensor) {
      throw std::invalid_argument("--sensor does not match controller config sensor");
    }
    if (options.interactive) {
      std::cout << "DEBUG_EVENT event=startup video=" << std::quoted(options.video)
                << " controller_config="
                << std::quoted(options.controller_config.empty()
                                   ? "builtin-defaults"
                                   : options.controller_config)
                << " sensor=" << options.sensor
                << " start_frame=" << options.start_frame
                << " end_frame=" << options.end_frame
                << " max_frames=" << options.max_frames << '\n';
    }

    cv::VideoCapture capture(options.video);
    if (!capture.isOpened()) throw std::runtime_error("cannot open input video");
    for (std::size_t index = 0; index < options.start_frame; ++index) {
      if (!capture.grab()) {
        throw std::runtime_error("start frame is beyond the decodable video");
      }
    }
    cv::Mat frame;
    if (!capture.read(frame) || frame.empty()) {
      throw std::runtime_error("input video has no decodable start frame");
    }
    if (options.has_bbox) {
      nanotrack::validate_bbox(options.bbox, frame.cols, frame.rows);
    }

    const double source_fps = capture.get(cv::CAP_PROP_FPS);
    nanotrack::MonotonicVideoClock video_clock(source_fps);
    std::int64_t timestamp_ms =
        video_clock.next(capture.get(cv::CAP_PROP_POS_MSEC));
    const double output_fps =
        std::isfinite(source_fps) && source_fps > 0.0 ? source_fps : 30.0;
    const int output_width =
        options.output_width > 0 ? options.output_width : frame.cols;
    const int output_height =
        options.output_height > 0 ? options.output_height : frame.rows;
    if (options.interactive) {
      std::cout << std::fixed << std::setprecision(3)
                << "DEBUG_EVENT event=video_opened width=" << frame.cols
                << " height=" << frame.rows << " fps=" << source_fps
                << " output_width=" << output_width
                << " output_height=" << output_height << '\n';
    }
    cv::VideoWriter writer;
    std::ofstream boxes;
    nanotrack::TrackingFrameJsonWriter frame_json(artifacts);

    nanotrack::NanoTrackV3 tracker(options.model_dir);
    std::unique_ptr<nanotrack::DetectorAdapter> detector;
    nanotrack::YoloRknnEngine* yolo_engine = nullptr;
    if (options.detector_model.empty()) {
      detector = std::make_unique<nanotrack::NullDetectorAdapter>();
    } else {
      nanotrack::YoloRknnEngineConfig detector_config;
      detector_config.model_path = options.detector_model;
      detector_config.manifest_path = options.detector_manifest;
      detector_config.labels_path = options.detector_labels;
      // The requested target class gates controller recovery, never engine output.
      detector_config.class_id = -1;
      detector_config.confidence_threshold = options.detector_confidence;
      detector_config.nms_threshold = options.detector_nms;
      auto engine =
          std::make_unique<nanotrack::YoloRknnEngine>(detector_config);
      yolo_engine = engine.get();
      auto async_detector = std::make_unique<nanotrack::YoloDetectorAdapter>(
          std::move(engine));
      if (options.synchronous_detector) {
        detector = std::make_unique<nanotrack::SynchronousDetectorAdapter>(
            std::move(async_detector));
      } else {
        detector = std::move(async_detector);
      }
    }
    const std::vector<std::string> no_detector_labels;
    const auto& detector_labels =
        yolo_engine ? yolo_engine->labels() : no_detector_labels;
    const nanotrack::TargetClassRuntimeConfig target_class_config =
        nanotrack::make_target_class_runtime_config(
            options, yolo_engine ? &detector_labels : nullptr);
    nanotrack::LongTermRuntime runtime(controller_config, tracker, *detector,
                                     target_class_config);
    nanotrack::TrackingSessionMetadata session_metadata;
    session_metadata.requested_target_class_id = options.detector_class_id;
    session_metadata.engine_class_filter = -1;
    session_metadata.target_class_match_config = target_class_config.match_config;
    if (options.interactive) {
      std::cout << "DEBUG_EVENT event=runtime_ready model_dir="
                << std::quoted(options.model_dir)
                << " detector="
                << (options.detector_model.empty() ? "disabled" : "enabled")
                << " detector_model="
                << std::quoted(options.detector_model.empty()
                                   ? "none"
                                   : options.detector_model)
                << " detector_class_id=" << options.detector_class_id
                << " engine_class_filter=-1"
                << " detector_target_mode="
                << nanotrack::to_string(controller_config.detector_target_mode)
                << " calibrated=" << (controller_config.calibrated ? 1 : 0)
                << '\n';
      std::cout << "DEBUG_EVENT event=outputs video="
                << (options.output_video.empty() ? "disabled" : "enabled")
                << " boxes="
                << (options.output_boxes.empty() ? "disabled" : "enabled")
                << " metadata="
                << (options.session_metadata.empty() &&
                            options.output_boxes.empty()
                        ? "disabled"
                        : "enabled")
                << '\n';
    }

    std::vector<float> runtime_latencies;
    std::vector<float> pipeline_latencies;
    std::vector<float> tracker_latencies;
    std::size_t detector_request_count = 0;
    std::size_t detector_complete_count = 0;
    std::size_t detector_reject_count = 0;
    std::size_t detector_error_count = 0;
    std::size_t tracked_count = 0;
    std::size_t source_frame = options.start_frame;
    std::size_t initialization_count = 0;
    bool initialized = false;
    std::optional<nanotrack::RuntimeFrameResult> displayed_result;
    nanotrack::DebugTelemetry debug_telemetry(30);
    constexpr const char* kDisplayWindow = "NanoTrack Display";
    bool show_debug_view = false;
    nanotrack::InteractivePlayback playback;
    if (options.interactive) {
      cv::namedWindow(kDisplayWindow, cv::WINDOW_NORMAL);
      cv::resizeWindow(kDisplayWindow, nanotrack::kInteractiveWindowWidth,
                       nanotrack::kInteractiveWindowHeight);
      cv::moveWindow(kDisplayWindow, 0, 0);
    }
    nanotrack::PhaseCameraMotion camera_motion;
    const auto initialize_target = [&](
        const nanotrack::BBox& bbox,
        nanotrack::InitializationClassSelection selection = {}) {
      const bool reinitializing = initialized;
      if (options.interactive) {
        cv::Mat establishing = show_debug_view
            ? render_debug(frame, nullptr, source_frame, playback.playing(),
                           detector_labels)
            : render_display(frame, displayed_result);
        cv::putText(establishing, "ESTABLISHING TARGET CLASS...", cv::Point(12, 80),
                    cv::FONT_HERSHEY_SIMPLEX, 0.60, cv::Scalar(255, 255, 255),
                    2, cv::LINE_AA);
        cv::imshow(kDisplayWindow, establishing);
        // Do not pump keys here: initialization must not advance playback.
        // Actual HighGUI paint timing is a board/backend observation boundary.
      }
      std::optional<nanotrack::CameraTranslation> initial_camera;
      if (options.camera_motion && runtime.controller().config().tracking_instance_guide_enabled) {
        camera_motion.reset(frame);
        initial_camera = camera_motion.reference();
      }
      const nanotrack::TargetClassInitializationResult initialization =
          runtime.initialize(image_view(frame), bbox, source_frame, timestamp_ms,
                             std::move(selection), initial_camera);
      if (options.camera_motion && !initial_camera) camera_motion.reset(frame);
      nanotrack::record_target_class_initialization(session_metadata, initialization);
      debug_telemetry.reset();
      nanotrack::ControllerOutput initial_output;
      initial_output.frame_id = source_frame;
      initial_output.timestamp_ms = timestamp_ms;
      initial_output.mode = nanotrack::TrackingMode::kTracking;
      initial_output.quality = nanotrack::QualityLevel::kReliable;
      initial_output.bbox = initialization.display_bbox;
      initial_output.control_valid = true;
      initial_output.accepted = true;
      initial_output.motion_update_valid = true;
      initial_output.tracking_phase = nanotrack::TrackingPhase::kTracking;
      initial_output.observation_valid = true;
      initial_output.observation_present = true;
      initial_output.trusted_for_state_update = true;
      initial_output.control_source = nanotrack::ControlSource::kObservation;
      initial_output.tracking_bbox = bbox;
      initial_output.display_bbox = initialization.display_bbox;
      initial_output.control_bbox = bbox;
      initial_output.target_class = initialization.target_class;
      nanotrack::RuntimeFrameResult initial_result;
      initial_result.plan.frame_id = source_frame;
      initial_result.plan.timestamp_ms = timestamp_ms;
      initial_result.plan.motion_predicted_bbox = bbox;
      initial_result.plan.predicted_bbox = bbox;
      initial_result.plan.detector_target_mode = controller_config.detector_target_mode;
      initial_result.output = initial_output;
      initial_result.target_class = initialization.target_class;
      initial_result.adaptive_display.source = initialization.target_class.selected_candidate
          ? nanotrack::DisplayBoxSource::kDetectorInitialized
          : nanotrack::DisplayBoxSource::kTrackerPropagated;
      initial_result.adaptive_display.class_id =
          initialization.target_class.target_class_id;
      initial_result.initialization = initialization;
      displayed_result = initial_result;
      if (!initialized) {
        if (!artifacts.video.empty()) {
          writer.open(artifacts.video.string(),
                      cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), output_fps,
                      cv::Size(output_width, output_height));
          if (!writer.isOpened()) {
            throw std::runtime_error("cannot open output video writer");
          }
          if (options.interactive) {
            writer.write(render_debug_video(
                frame, initial_result, source_frame, playback.playing(),
                detector_labels, output_width, output_height));
          } else {
            writer.write(render_annotated(frame, bbox, initial_output,
                                          output_width, output_height));
          }
        }
        if (!artifacts.boxes.empty()) {
          boxes.open(artifacts.boxes);
          if (!boxes) throw std::runtime_error("cannot open output CSV");
          const auto initial_row = nanotrack::make_initial_log_row(
              source_frame, timestamp_ms, bbox, detector->available(),
              detector->available() && detector->can_submit(),
              controller_config.detector_target_mode, initialization.target_class,
              initialization.display_bbox);
          boxes << nanotrack::tracking_csv_header() << '\n';
          boxes << nanotrack::tracking_csv_row(initial_row) << '\n';
          frame_json.open();
          frame_json.append(initial_row);
        }
      }
      initialized = true;
      ++initialization_count;
      std::cout << "INITIALIZED frame=" << source_frame << " bbox=" << bbox.x
                << ',' << bbox.y << ',' << bbox.width << ',' << bbox.height
                << " count=" << initialization_count << '\n';
      for (const std::string& event :
           debug_telemetry.initialization_events(initialization, detector_labels)) {
        std::cout << event << '\n';
      }
      if (options.interactive) {
        std::cout << "DEBUG_EVENT event=target_initialized frame="
                  << source_frame << " bbox=" << bbox.x << ',' << bbox.y << ','
                  << bbox.width << ',' << bbox.height
                  << " reinitialize=" << (reinitializing ? 1 : 0)
                  << " count=" << initialization_count << '\n';
      }
    };

    if (options.has_bbox) initialize_target(options.bbox);

    if (options.interactive) {
      std::cout << "INTERACTIVE keys=N/Right(step), Space(play/pause), "
                   "R(select/reset), D(toggle display/debug), Q/Esc(quit)\n";
      std::cout << "DEBUG_EVENT event=interactive_ready playing=0 initialized="
                << (initialized ? 1 : 0) << '\n';
    }

    std::string shutdown_reason = "completed";
    auto previous_frame_start = std::chrono::steady_clock::now();
    std::cout << "REPLAY fps_cap=" << options.replay_fps
              << " timestamp_source=video catch_up=false"
              << " detector_synchronous=" << options.synchronous_detector << '\n';
    while (true) {
      const bool frame_limit_reached =
          options.max_frames && tracked_count >= options.max_frames;
      if (!options.interactive && frame_limit_reached) break;
      bool advance = !options.interactive;
      bool force_heartbeat = false;
      if (options.interactive) {
        cv::imshow(kDisplayWindow, show_debug_view
            ? render_debug(frame,
                           displayed_result ? &*displayed_result : nullptr,
                           source_frame, playback.playing(), detector_labels)
            : render_display(frame, displayed_result));
        const int key = cv::waitKeyEx(playback.playing() ? 1 : 0);
        const nanotrack::InteractiveCommand command =
            nanotrack::decode_interactive_key(key);
        advance = playback.handle_key(key);
        if (command == nanotrack::InteractiveCommand::kToggleView) {
          show_debug_view = !show_debug_view;
          std::cout << "DEBUG_EVENT event=view_changed frame=" << source_frame
                    << " view=" << (show_debug_view ? "debug" : "display") << '\n';
        }
        force_heartbeat = command == nanotrack::InteractiveCommand::kStep;
        if (command != nanotrack::InteractiveCommand::kNone) {
          std::cout << "DEBUG_EVENT event=command action="
                    << nanotrack::to_string(command)
                    << " frame=" << source_frame
                    << " playing=" << (playback.playing() ? 1 : 0) << '\n';
        }
        if (!window_visible(kDisplayWindow)) {
          shutdown_reason = "window_closed";
          break;
        }
        if (playback.take_selection_request()) {
          std::cout << "DEBUG_EVENT event=click_selection_started frame="
                    << source_frame << '\n';
          const ClickSelectionResult click =
              select_target_click(kDisplayWindow, frame);
          if (click.window_closed) {
            shutdown_reason = "selection_window_closed";
            break;
          }
          if (click.point) {
            nanotrack::InitializationClassSelection selection;
            const nanotrack::DetectorRequest request{
                source_frame, timestamp_ms,
                nanotrack::detector_crop_roi(click.point->x, click.point->y,
                                              frame.cols, frame.rows),
                std::numeric_limits<std::size_t>::max(), 0,
                nanotrack::DetectorRequestPurpose::kInitialization};
            if (detector->available() && !detector_labels.empty()) {
              try {
                selection.detection = detector->detect_blocking(image_view(frame), request);
              } catch (const std::exception& error) {
                selection.detector_error = error.what();
              } catch (...) {
                selection.detector_error = "unknown detector click error";
              }
            }
            if (!selection.detector_error.empty()) {
              std::cout << "DEBUG_EVENT event=click_detector_error frame="
                        << source_frame << " error="
                        << std::quoted(selection.detector_error) << '\n';
            }
            const std::vector<nanotrack::DetectorCandidate> empty_candidates;
            const auto& candidates = selection.detection
                ? selection.detection->batch.candidates : empty_candidates;
            const auto chosen = nanotrack::choose_interactive_click_target(
                *click.point, {frame.cols, frame.rows}, candidates,
                detector_labels.size(), options.click_fallback_bbox_width,
                options.click_fallback_bbox_height);
            selection.mode = chosen.candidate_index
                ? nanotrack::InitializationClassMode::kClickedDetector
                : nanotrack::InitializationClassMode::kUnknown;
            if (chosen.candidate_index)
              selection.selected_candidate_index = *chosen.candidate_index;
            const int selected_class = chosen.candidate_index
                ? candidates[*chosen.candidate_index].class_id : -1;
            const auto tracking_bbox = chosen.candidate_index
                ? nanotrack::minimum_detector_tracking_bbox(
                      chosen.bbox, {frame.cols, frame.rows},
                      options.click_detector_min_bbox_width,
                      options.click_detector_min_bbox_height)
                : chosen.bbox;
            std::cout << "DEBUG_EVENT event=click_selection_resolved frame="
                      << source_frame << " click=" << click.point->x << ','
                      << click.point->y << " source="
                      << (chosen.candidate_index ? "detector" : "fallback")
                      << " bbox=" << chosen.bbox.x << ',' << chosen.bbox.y
                      << ',' << chosen.bbox.width << ',' << chosen.bbox.height
                      << " tracking_bbox=" << tracking_bbox.x << ',' << tracking_bbox.y
                      << ',' << tracking_bbox.width << ',' << tracking_bbox.height
                      << " bbox_adjusted="
                      << (tracking_bbox.x != chosen.bbox.x ||
                          tracking_bbox.y != chosen.bbox.y ||
                          tracking_bbox.width != chosen.bbox.width ||
                          tracking_bbox.height != chosen.bbox.height)
                      << " class_id=" << selected_class << '\n';
            initialize_target(tracking_bbox, std::move(selection));
          } else {
            std::cout << "DEBUG_EVENT event=click_selection_cancelled frame="
                      << source_frame << '\n';
          }
          continue;
        }
        if (playback.quit_requested()) {
          shutdown_reason = "user_quit";
          break;
        }
        if (!advance) continue;
        if (frame_limit_reached) {
          playback.pause();
          std::cout << "DEBUG_EVENT event=frame_limit_reached frame="
                    << source_frame << " tracked_frames=" << tracked_count
                    << '\n';
          continue;
        }
      }
      if (source_frame >= options.end_frame) {
        shutdown_reason = "end_frame_reached";
        break;
      }
      if (options.replay_fps > 0.0) {
        // Cap admission of source frames, without changing video timestamps or
        // letting an earlier slow frame trigger a burst of catch-up frames.
        std::this_thread::sleep_until(previous_frame_start +
            std::chrono::duration<double>(1.0 / options.replay_fps));
      }
      previous_frame_start = std::chrono::steady_clock::now();
      const auto pipeline_start = previous_frame_start;
      if (!capture.read(frame)) {
        shutdown_reason = "video_exhausted";
        break;
      }
      ++source_frame;
      timestamp_ms = video_clock.next(capture.get(cv::CAP_PROP_POS_MSEC));
      if (!initialized) {
        displayed_result.reset();
        continue;
      }
      std::optional<nanotrack::CameraTranslation> camera;
      if (options.camera_motion) {
        camera = camera_motion.update(frame);
        std::cout << "CAMERA frame=" << source_frame << " valid=" << camera->valid
                  << " epoch=" << camera->epoch << " x=" << camera->x
                  << " y=" << camera->y << " response=" << camera_motion.response
                  << " ms=" << camera_motion.elapsed_ms << '\n';
        if (!camera_motion.error.empty()) {
          std::cerr << "CAMERA_ERROR frame=" << source_frame << ": "
                    << camera_motion.error << '\n';
        }
      }
      const nanotrack::RuntimeFrameResult result =
          runtime.process_frame(
              image_view(frame), source_frame, timestamp_ms,
              controller_config.lower_band_visibility_veto &&
              runtime.last_initialization().target_class.target_class_id == 2 &&
              lower_occluding_band(frame, runtime.controller().current_bbox()), camera);
      if (result.initialization_seed_unverified) {
        std::cout << "INITIAL_SEED_UNVERIFIED frame=" << source_frame
                  << " control_valid=" << result.output.control_valid << '\n';
      }
      if (runtime.controller().config().tracking_instance_guide_enabled) {
        std::cout << "INSTANCE_GUIDE frame=" << source_frame
                  << " applied=" << result.instance_guide_applied
                  << " prefetched=" << result.instance_guide_prefetched
                  << " source=" << result.instance_guide_source
                  << " age_ms=" << result.instance_guide_age_ms
                  << " reason=" << result.instance_guide_reason
                  << " update=" << result.instance_guide_update;
        if (result.instance_guide_proposal) {
          const auto& b=*result.instance_guide_proposal;
          std::cout << " proposal=" << b.x << ',' << b.y << ',' << b.width << ',' << b.height;
        }
        std::cout << '\n';
      }
      if (runtime.controller().config().detector_full_object_crop_enabled &&
          (result.full_object_crop_applied || result.full_object_crop_confirmed ||
           result.full_object_crop_hits > 0 ||
           result.full_object_tracker_reanchored)) {
        std::cout << "FULL_OBJECT_CROP frame=" << source_frame
                  << " applied=" << result.full_object_crop_applied
                  << " confirmed=" << result.full_object_crop_confirmed
                  << " reanchored=" << result.full_object_tracker_reanchored
                  << " hits=" << result.full_object_crop_hits;
        if (result.full_object_crop_proposal) {
          const auto& box = *result.full_object_crop_proposal;
          std::cout << " proposal=" << box.x << ',' << box.y << ','
                    << box.width << ',' << box.height;
        }
        std::cout << " accepted=" << result.output.accepted
                  << " phase=" << nanotrack::to_string(result.output.tracking_phase)
                  << '\n';
      }
      if (result.suspected_detector_crop_confirmed ||
          result.suspected_detector_crop_applied) {
        std::cout << "SUSPECTED_DETECTOR_CROP frame=" << source_frame
                  << " confirmed=" << result.suspected_detector_crop_confirmed
                  << " applied=" << result.suspected_detector_crop_applied;
        if (result.suspected_detector_crop_bbox) {
          const auto& box = *result.suspected_detector_crop_bbox;
          std::cout << " crop=" << box.x << ',' << box.y << ','
                    << box.width << ',' << box.height;
        }
        std::cout << " accepted=" << result.output.accepted
                  << " phase=" << nanotrack::to_string(result.output.tracking_phase)
                  << '\n';
      }
      if (result.detector_scale_probe_attempted) {
        std::cout << "DETECTOR_SCALE_PROBE frame=" << source_frame
                  << " verified=" << result.detector_scale_probe_verified
                  << " accepted=" << result.output.accepted
                  << " reason=" << result.output.motion_gate_reason << '\n';
      }
      if (result.guard_batch_received || result.visual_probe_ran ||
          result.guard_short_gap_bridge) {
        std::cout << "SUSPECT_EVIDENCE frame=" << source_frame
                  << " guard_active=" << result.guard_stream_active
                  << " guard_batch=" << result.guard_batch_received
                  << " guard_fresh=" << result.guard_batch_fresh
                  << " guard_short_gap_bridge=" << result.guard_short_gap_bridge
                  << " raw_pair_detector_presence=" << result.raw_pair_detector_presence
                  << " visual_raw_pair_crop_refreshed="
                  << result.visual_raw_pair_crop_refreshed
                  << " source_found=" << result.guard_source_observation_found
                  << " trace=" << result.guard_trace_continuous
                  << " matches=" << result.guard_matching_candidates
                  << " source_iou=" << result.guard_best_source_iou.value_or(-1.0F)
                  << " current_iou=" << result.guard_best_current_iou.value_or(-1.0F)
                  << " aligned_iou=" << result.guard_best_aligned_iou.value_or(-1.0F)
                  << " confidence=" << result.guard_best_confidence.value_or(-1.0F)
                  << " hits=" << result.suspected_detector_guard_hits
                  << " applied=" << result.suspected_detector_guard_applied
                  << " visual_probe=" << result.visual_probe_ran
                  << " visual_hit=" << result.visual_probe_hit
                  << " visual_candidates=" << result.visual_probe_nearby_candidates
                  << " visual_iou=" << result.visual_probe_nearest_iou_recent.value_or(-1.0F)
                  << " visual_confidence=" << result.visual_probe_nearest_confidence.value_or(-1.0F)
                  << " visual_corrob=" << result.visual_probe_target_corrob
                  << " visual_pair_presence=" << result.visual_probe_pair_presence
                  << " visual_weak_pair_presence=" << result.visual_probe_weak_pair_presence
                  << " decoded_pair=" << result.visual_probe_decoded_pair_corrob
                  << " accepted=" << result.output.accepted
                  << " reason=" << result.output.state_change_reason << '\n';
      }
      if (result.display_guard_candidate_bbox) {
        const auto& box = *result.display_guard_candidate_bbox;
        std::cout << "DISPLAY_GUARD_CORRECTION frame=" << source_frame
                  << " detector_bbox=" << box.x << ',' << box.y << ','
                  << box.width << ',' << box.height
                  << " tracking_bbox=" << result.output.tracking_bbox.x << ','
                  << result.output.tracking_bbox.y << ','
                  << result.output.tracking_bbox.width << ','
                  << result.output.tracking_bbox.height
                  << " snap=" << result.display_guard_reanchored << '\n';
      }
      if (result.detector.request_submitted) ++detector_request_count;
      if (result.detector.batch_received) {
        ++detector_complete_count;
        if (result.detector.batch_purpose ==
                nanotrack::DetectorRequestPurpose::kSearchRecovery &&
            result.output.detector_status !=
            nanotrack::DetectorBatchStatus::kAccepted) {
          ++detector_reject_count;
        }
      }
      if (!result.detector.error.empty()) ++detector_error_count;
      const bool tracker_timing_valid =
          std::isfinite(result.tracker_ms) &&
          (result.tracker_skipped ? result.tracker_ms == 0.0F
                                  : result.tracker_ms > 0.0F);
      if (!std::isfinite(result.runtime_ms) || result.runtime_ms <= 0.0F ||
          !tracker_timing_valid) {
        throw std::runtime_error("measured tracking latency is invalid");
      }
      if (writer.isOpened()) {
        if (options.interactive) {
          writer.write(render_debug_video(
              frame, result, source_frame, playback.playing(), detector_labels,
              output_width, output_height));
        } else {
          writer.write(render_annotated(frame, result.output.control_bbox,
                                        result.output, output_width,
                                        output_height));
        }
      }
      displayed_result = result;
      const float pipeline_ms = std::chrono::duration<float, std::milli>(
                                    std::chrono::steady_clock::now() -
                                    pipeline_start)
                                    .count();
      if (!std::isfinite(pipeline_ms) || pipeline_ms <= 0.0F) {
        throw std::runtime_error("measured pipeline latency is invalid");
      }
      runtime_latencies.push_back(result.runtime_ms);
      pipeline_latencies.push_back(pipeline_ms);
      if (!result.tracker_skipped) {
        tracker_latencies.push_back(result.tracker_ms);
      }
      ++tracked_count;
      nanotrack::TrackingLogRow log_row =
          nanotrack::make_tracking_log_row(result);
      log_row.pipeline_ms = pipeline_ms;
      bool revocation_logged = false;
      if (boxes.is_open()) {
        boxes << nanotrack::tracking_csv_row(log_row) << '\n';
        frame_json.append(log_row);
        if (result.template_slot_revocation) {
          boxes.flush();
          revocation_logged = static_cast<bool>(boxes);
        }
      }
      if (options.interactive) {
        for (const std::string& event :
             debug_telemetry.frame_events(result, pipeline_ms,
                                          force_heartbeat)) {
          std::cout << event << '\n';
        }
        if (!boxes.is_open() && result.template_slot_revocation) {
          std::cout.flush();
          revocation_logged = static_cast<bool>(std::cout);
        }
      }
      if (revocation_logged) {
        runtime.acknowledge_template_slot_revocation(result.template_slot_revocation->slot_id);
      }
    }
    if (options.interactive) {
      std::cout << "DEBUG_EVENT event=shutdown reason=" << shutdown_reason
                << " frame=" << source_frame
                << " tracked_frames=" << tracked_count
                << " initialized=" << (initialized ? 1 : 0) << '\n';
      destroy_window(kDisplayWindow);
    }
    if (writer.isOpened()) {
      writer.release();
    }
    if (boxes.is_open()) boxes.close();
    session_metadata.frame_json_file = frame_json.finish(static_cast<bool>(boxes));
    if (!initialized) {
      std::cout << "SUMMARY tracked_frames=0 initialized=0\n";
      return 0;
    }
    if (runtime_latencies.empty() && !options.interactive) {
      throw std::runtime_error("no post-initialization frame tracked");
    }
    float mean_tracker = 0.0F;
    nanotrack::LatencySummary latency;
    if (!runtime_latencies.empty()) {
      if (!tracker_latencies.empty()) {
        const float tracker_sum = std::accumulate(
            tracker_latencies.begin(), tracker_latencies.end(), 0.0F);
        mean_tracker =
            tracker_sum / static_cast<float>(tracker_latencies.size());
      }
      latency =
          nanotrack::summarize_latencies(runtime_latencies, pipeline_latencies);
    }
    nanotrack::DetectorSessionMetadata detector_metadata;
    detector_metadata.enabled = yolo_engine != nullptr;
    detector_metadata.calibrated = false;
    detector_metadata.model_path = options.detector_model;
    detector_metadata.manifest_path = options.detector_manifest;
    detector_metadata.labels_path = options.detector_labels;
    detector_metadata.class_id = -1;
    detector_metadata.confidence_threshold = options.detector_confidence;
    detector_metadata.nms_threshold = options.detector_nms;
    detector_metadata.request_count = detector_request_count;
    detector_metadata.complete_count = detector_complete_count;
    detector_metadata.reject_count = detector_reject_count;
    detector_metadata.error_count = detector_error_count;
    if (yolo_engine != nullptr) {
      detector_metadata.model_sha256 = yolo_engine->model_sha256();
      detector_metadata.manifest_sha256 = yolo_engine->manifest_sha256();
      detector_metadata.labels_sha256 = yolo_engine->labels_sha256();
      detector_metadata.input_tensor_description =
          yolo_engine->input_tensor_description();
      detector_metadata.output_tensor_descriptions =
          yolo_engine->output_tensor_descriptions();
      detector_metadata.rknn_api_version = yolo_engine->api_version();
      detector_metadata.rknn_driver_version = yolo_engine->driver_version();
    }
    if (!artifacts.metadata.empty()) {
      write_session_metadata(artifacts.metadata.string(), options, controller_config, tracker,
                             video_clock, source_fps, tracked_count, latency,
                             detector_metadata, session_metadata);
    }
    std::cout << std::fixed << std::setprecision(3)
              << "SUMMARY tracked_frames=" << tracked_count
              << " mean_tracker_ms=" << mean_tracker
              << " mean_runtime_ms=" << latency.mean_runtime_ms
              << " p50_runtime_ms=" << latency.p50_runtime_ms
              << " p95_runtime_ms=" << latency.p95_runtime_ms
              << " runtime_fps=" << latency.runtime_fps
              << " mean_pipeline_ms=" << latency.mean_pipeline_ms
              << " p50_pipeline_ms=" << latency.p50_pipeline_ms
              << " p95_pipeline_ms=" << latency.p95_pipeline_ms
              << " end_to_end_fps=" << latency.end_to_end_fps
              << " initializations=" << initialization_count
              << " calibrated=" << (controller_config.calibrated ? 1 : 0)
              << " metadata="
              << (artifacts.metadata.empty() ? "disabled" : artifacts.metadata.string()) << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "ERROR: " << error.what() << '\n';
    std::cerr << nanotrack::usage();
    return 1;
  }
}
