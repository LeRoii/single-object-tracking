#include "cli.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect_true(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

template <typename Function>
void expect_throws(Function function, const std::string& message) {
  try {
    function();
    expect_true(false, message);
  } catch (const std::exception&) {
  }
}

void write_text_file(const std::filesystem::path& path,
                     const std::string& contents) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream stream(path);
  stream << contents;
}

}  // namespace

int main() {
  using namespace nanotrack;

  const std::vector<std::string> valid{
      "nanotrack_v3",      "--video",        "/tmp/input.mp4",
      "--bbox",            "244,161,74,70",  "--model-dir",
      "/tmp/models",       "--output-video", "/tmp/output.avi",
      "--output-boxes",    "/tmp/output.csv", "--max-frames",
      "120",               "--start-frame",  "160",
      "--end-frame",       "340",            "--output-size",
      "1920x1080"};
  const Options options = parse_options(valid);
  expect_true(options.replay_fps == 0.0, "replay pacing is opt-in");
  expect_true(!options.synchronous_detector,
              "detector scheduling remains asynchronous by default");
  {
    auto command = valid;
    command.insert(command.end(), {"--detector-model", "/tmp/detector.rknn",
                                   "--detector-manifest", "/tmp/detector.json",
                                   "--detector-labels", "/tmp/labels.txt",
                                   "--synchronous-detector"});
    expect_true(parse_options(command).synchronous_detector,
                "replay can opt into synchronous detector timing");
    auto duplicate = command;
    duplicate.push_back("--synchronous-detector");
    expect_throws([&] { parse_options(duplicate); }, "duplicate sync flag rejected");
    command.push_back("--interactive");
    expect_true(parse_options(command).synchronous_detector,
                "interactive display can opt into current-frame detection");
    auto missing_model = valid;
    missing_model.push_back("--synchronous-detector");
    expect_throws([&] { parse_options(missing_model); },
                  "sync mode requires a real detector model");
  }
  expect_true(!options.camera_motion, "camera motion is opt-in");
  for (const std::string setting : {"true", "false", "yes", "1", "", "TRUE"}) {
    auto command=valid; command.insert(command.end(), {"--camera-motion", setting});
    if (setting=="true" || setting=="false") {
      expect_true(parse_options(command).camera_motion == (setting=="true"), "camera switch parsed");
    } else expect_throws([&] {parse_options(command);}, "reject invalid camera switch");
  }

  for (const std::string fps : {"0", "0.1", "10", "29.97", "30", "1000"}) {
    auto command = valid;
    command.insert(command.end(), {"--replay-fps", fps});
    expect_true(parse_options(command).replay_fps == std::stod(fps),
                "accept valid replay frame rate " + fps);
  }
  for (const std::string fps : {"-1", "0.01", "1001", "nan", "inf", "30junk", ""}) {
    auto command = valid;
    command.insert(command.end(), {"--replay-fps", fps});
    expect_throws([&] { parse_options(command); }, "reject invalid replay fps " + fps);
  }
  {
    auto command = valid;
    command.insert(command.end(), {"--interactive", "--replay-fps", "30"});
    expect_throws([&] { parse_options(command); }, "GUI playback has its own pacing");
  }
  expect_true(options.video == "/tmp/input.mp4", "video argument");
  expect_true(options.bbox.x == 244.0F && options.bbox.height == 70.0F,
              "bbox argument");
  expect_true(options.model_dir == "/tmp/models", "model-dir argument");
  expect_true(options.max_frames == 120, "max-frames argument");
  expect_true(options.start_frame == 160 && options.end_frame == 340,
              "inclusive frame range arguments");
  expect_true(options.output_width == 1920 && options.output_height == 1080,
              "output-size argument");
  expect_true(options.target_class_min_roi_coverage == 0.50F &&
                  options.target_class_max_center_ratio == 0.60F &&
                  options.target_class_ambiguity_margin == 0.10F,
              "omitted target class settings use uncalibrated match defaults");

  for (const auto& setting : std::vector<std::pair<std::string, std::string>>{
           {"--target-class-min-roi-coverage", "1"},
           {"--target-class-max-center-ratio", "2"},
           {"--target-class-ambiguity-margin", "0"},
           {"--target-class-ambiguity-margin", "1"}}) {
    auto command = valid;
    command.insert(command.end(), {setting.first, setting.second});
    try {
      parse_options(command);
    } catch (const std::exception& error) {
      expect_true(false, setting.first + " accepts boundary " + setting.second +
                             ": " + error.what());
    }
  }

  std::vector<std::string> interactive = valid;
  const auto bbox_position =
      std::find(interactive.begin(), interactive.end(), "--bbox");
  interactive.erase(bbox_position, bbox_position + 2);
  interactive.push_back("--interactive");
  const Options interactive_options = parse_options(interactive);
  expect_true(interactive_options.interactive,
              "interactive flag enables board GUI mode");
  expect_true(!interactive_options.has_bbox,
              "interactive mode permits mouse initialization without bbox");

  const Options interactive_without_outputs = parse_options(
      {"nanotrack_v3", "--video", "/tmp/input.mp4", "--model-dir",
       "/tmp/models", "--interactive"});
  expect_true(interactive_without_outputs.output_video.empty() &&
                  interactive_without_outputs.output_boxes.empty(),
              "interactive mode defaults to no saved video or CSV");

  expect_throws(
      [&] {
        std::vector<std::string> missing_bbox = valid;
        const auto position =
            std::find(missing_bbox.begin(), missing_bbox.end(), "--bbox");
        missing_bbox.erase(position, position + 2);
        parse_options(missing_bbox);
      },
      "headless mode still requires bbox");

  expect_throws(
      [&] {
        std::vector<std::string> missing_outputs = valid;
        for (const std::string& option : {"--output-video", "--output-boxes"}) {
          const auto position =
              std::find(missing_outputs.begin(), missing_outputs.end(), option);
          missing_outputs.erase(position, position + 2);
        }
        parse_options(missing_outputs);
      },
      "headless mode still requires output paths");

  std::vector<std::string> interactive_with_bbox = valid;
  interactive_with_bbox.push_back("--interactive");
  const Options interactive_bbox_options =
      parse_options(interactive_with_bbox);
  expect_true(interactive_bbox_options.interactive &&
                  interactive_bbox_options.has_bbox,
              "interactive mode may initialize from a supplied bbox");
  expect_true(interactive_bbox_options.click_fallback_bbox_width == 64 &&
                  interactive_bbox_options.click_fallback_bbox_height == 64,
              "interactive click fallback defaults to 64x64");
  expect_true(interactive_bbox_options.click_detector_min_bbox_width == 36 &&
                  interactive_bbox_options.click_detector_min_bbox_height == 36,
              "detector click tracking bbox has a 36x36 minimum");
  for (const std::string& size : {"0x64", "64x0", "-1x64", "64", "64x999999999999"}) {
    auto invalid = interactive_with_bbox;
    invalid.push_back("--click-fallback-bbox-size");
    invalid.push_back(size);
    expect_throws([&] { parse_options(invalid); },
                  "invalid click fallback dimensions must fail");
  }
  auto custom = interactive_with_bbox;
  custom.push_back("--click-fallback-bbox-size");
  custom.push_back("80x96");
  const Options custom_click = parse_options(custom);
  expect_true(custom_click.click_fallback_bbox_width == 80 &&
                  custom_click.click_fallback_bbox_height == 96 &&
                  custom_click.bbox.width == interactive_bbox_options.bbox.width,
              "click fallback size is configurable without changing --bbox");
  auto detector_min = interactive_with_bbox;
  detector_min.push_back("--click-detector-min-bbox-size");
  detector_min.push_back("40x44");
  const Options configured_detector_min = parse_options(detector_min);
  expect_true(configured_detector_min.click_detector_min_bbox_width == 40 &&
                  configured_detector_min.click_detector_min_bbox_height == 44 &&
                  configured_detector_min.bbox.width == interactive_bbox_options.bbox.width,
              "detector click minimum is configurable without changing --bbox");
  detector_min.back() = "0x44";
  expect_throws([&] { parse_options(detector_min); },
                "invalid detector click minimum must fail");

  std::vector<std::string> long_term = valid;
  long_term.insert(long_term.end(),
                   {"--controller-config", "/tmp/controller.conf",
                    "--sensor", "infrared",
                    "--session-metadata", "/tmp/session.json"});
  const Options long_term_options = parse_options(long_term);
  expect_true(long_term_options.controller_config == "/tmp/controller.conf",
              "controller-config argument");
  expect_true(long_term_options.sensor == "infrared",
              "infrared sensor argument");
  expect_true(long_term_options.session_metadata == "/tmp/session.json",
              "session metadata argument");
  expect_true(parse_options(valid).sensor == "visible",
              "legacy command defaults to visible sensor");
  const Options legacy_options = parse_options(valid);
  expect_true(legacy_options.detector_model.empty() &&
                  legacy_options.detector_manifest.empty() &&
                  legacy_options.detector_labels.empty() &&
                  legacy_options.detector_class_id == -1 &&
                  std::fabs(legacy_options.detector_confidence - 0.25F) <
                      1e-6F &&
                  std::fabs(legacy_options.detector_nms - 0.45F) < 1e-6F,
              "legacy command keeps detector disabled with bring-up defaults");

  std::vector<std::string> detector_command = valid;
  detector_command.insert(
      detector_command.end(),
      {"--detector-model", "/tmp/yolov8.rknn", "--detector-manifest",
       "/tmp/detector.json", "--detector-labels", "/tmp/coco80.txt",
       "--detector-class-id", "2", "--detector-conf", "0.30",
       "--detector-nms", "0.50"});
  const Options detector_options = parse_options(detector_command);
  expect_true(detector_options.detector_model == "/tmp/yolov8.rknn" &&
                  detector_options.detector_manifest == "/tmp/detector.json" &&
                  detector_options.detector_labels == "/tmp/coco80.txt" &&
                  detector_options.detector_class_id == 2 &&
                  std::fabs(detector_options.detector_confidence - 0.30F) <
                      1e-6F &&
                  std::fabs(detector_options.detector_nms - 0.50F) < 1e-6F,
              "complete detector option set is parsed without model inspection");

  const std::filesystem::path config_root =
      "/tmp/nanotrack_v3_runtime_config_test";
  std::filesystem::remove_all(config_root);
  const std::filesystem::path config_dir = config_root / "config files";
  const std::filesystem::path full_config = config_dir / "full.conf";
  write_text_file(
      full_config,
      "video=../videos/input sample.mp4\n"
      "bbox=10,20,30,40\n"
      "model_dir=../models\n"
      "output_video=../output/debug.avi\n"
      "output_boxes=../output/debug.csv\n"
      "max_frames=120\n"
      "start_frame=5\n"
      "end_frame=124\n"
      "output_size=428x240\n"
      "interactive=false\n"
      "camera_motion=true\n"
      "sensor=visible\n"
      "controller_config=visible-default.conf\n"
      "session_metadata=../output/session.json\n"
      "detector_model=../detector/model.rknn\n"
      "detector_manifest=../detector/manifest.json\n"
      "detector_labels=../detector/labels.txt\n"
      "detector_class_id=0\n"
      "detector_conf=0.30\n"
      "detector_nms=0.50\n"
      "target_class_min_roi_coverage=0.7\n"
      "target_class_max_center_ratio=1.2\n"
      "target_class_ambiguity_margin=0.2\n");
  const Options configured =
      parse_options({"nanotrack_v3", "--config", full_config.string()});
  expect_true(configured.camera_motion, "runtime config enables camera motion");
  expect_true(!parse_options({"nanotrack_v3", "--config", full_config.string(),
                             "--camera-motion", "false"}).camera_motion,
              "CLI can explicitly disable configured camera motion");
  expect_true(configured.target_class_min_roi_coverage == 0.7F &&
                  configured.target_class_max_center_ratio == 1.2F &&
                  configured.target_class_ambiguity_margin == 0.2F,
              "all target class thresholds map from config as numbers");
  const Options class_overrides = parse_options(
      {"nanotrack_v3", "--target-class-min-roi-coverage", "0.8",
       "--target-class-max-center-ratio", "1.5", "--config", full_config.string(),
       "--target-class-ambiguity-margin", "0.3"});
  expect_true(class_overrides.target_class_min_roi_coverage == 0.8F &&
                  class_overrides.target_class_max_center_ratio == 1.5F &&
                  class_overrides.target_class_ambiguity_margin == 0.3F,
              "CLI thresholds override config regardless of argument order");
  expect_true(configured.video ==
                  (config_root / "videos/input sample.mp4").string(),
              "config video is relative to the config directory");
  expect_true(configured.model_dir == (config_root / "models").string() &&
                  configured.controller_config ==
                      (config_dir / "visible-default.conf").string(),
              "config paths normalize relative and absolute locations");
  const std::filesystem::path adaptive_config =
      std::filesystem::path(NANOTRACK_SOURCE_DIR) / "config" /
      "rk3588-adaptive-display-debug.conf";
  const Options adaptive_options = parse_options(
      {"nanotrack_v3", "--config", adaptive_config.string()});
  expect_true(adaptive_options.interactive &&
                  adaptive_options.detector_class_id == -1 &&
                  adaptive_options.controller_config ==
                      (adaptive_config.parent_path() /
                       "visible-adaptive-display.conf").string(),
              "RK3588 adaptive profile enables automatic class selection and its new controller profile");
  expect_true(configured.has_bbox && configured.bbox.x == 10.0F &&
                  configured.bbox.height == 40.0F &&
                  configured.max_frames == 120 &&
                  configured.start_frame == 5 && configured.end_frame == 124 &&
                  configured.output_width == 428 &&
                  configured.output_height == 240 && !configured.interactive,
              "all non-path runtime values load from config");
  expect_true(configured.output_video ==
                      (config_root / "output/debug.avi").string() &&
                  configured.output_boxes ==
                      (config_root / "output/debug.csv").string() &&
                  configured.session_metadata ==
                      (config_root / "output/session.json").string(),
              "output paths load from config");
  expect_true(configured.detector_model ==
                      (config_root / "detector/model.rknn").string() &&
                  configured.detector_manifest ==
                      (config_root / "detector/manifest.json").string() &&
                  configured.detector_labels ==
                      (config_root / "detector/labels.txt").string() &&
                  configured.detector_class_id == 0 &&
                  std::fabs(configured.detector_confidence - 0.30F) < 1e-6F &&
                  std::fabs(configured.detector_nms - 0.50F) < 1e-6F,
              "detector settings load as one complete config set");

  const Options overridden = parse_options(
      {"nanotrack_v3", "--config", full_config.string(), "--video",
       "/tmp/override.mp4", "--start-frame", "7", "--interactive"});
  expect_true(overridden.video == "/tmp/override.mp4" &&
                  overridden.start_frame == 7 && overridden.interactive,
              "explicit CLI values override config values");

  const std::filesystem::path interactive_config =
      config_dir / "interactive.conf";
  write_text_file(interactive_config,
                  "video=../videos/input.mp4\n"
                  "model_dir=../models\n"
                  "interactive=true\n");
  const Options configured_interactive = parse_options(
      {"nanotrack_v3", "--config", interactive_config.string()});
  expect_true(configured_interactive.interactive &&
                  !configured_interactive.has_bbox &&
                  configured_interactive.output_video.empty() &&
                  configured_interactive.output_boxes.empty(),
              "interactive config permits mouse initialization and no outputs");

  const std::filesystem::path incomplete_detector =
      config_dir / "incomplete-detector.conf";
  write_text_file(incomplete_detector,
                  "video=../videos/input.mp4\n"
                  "model_dir=../models\n"
                  "interactive=true\n"
                  "detector_model=../detector/model.rknn\n"
                  "detector_manifest=../detector/manifest.json\n");
  expect_throws(
      [&] {
        parse_options(
            {"nanotrack_v3", "--config", incomplete_detector.string()});
      },
      "partial detector config must fail after merge");
  const Options completed_detector = parse_options(
      {"nanotrack_v3", "--config", incomplete_detector.string(),
       "--detector-labels", "/tmp/override-labels.txt"});
  expect_true(completed_detector.detector_labels ==
                  "/tmp/override-labels.txt",
              "CLI may complete a detector triplet from config");

  const std::filesystem::path headless_missing =
      config_dir / "headless-missing.conf";
  write_text_file(headless_missing,
                  "video=../videos/input.mp4\n"
                  "model_dir=../models\n"
                  "interactive=false\n");
  expect_throws(
      [&] {
        parse_options({"nanotrack_v3", "--config", headless_missing.string()});
      },
      "interactive false keeps headless bbox and output requirements");

  const std::vector<std::pair<std::string, std::string>> invalid_configs{
      {"unknown.conf", "video=input.mp4\nunknown=value\n"},
      {"duplicate.conf", "video=input.mp4\nvideo=again.mp4\n"},
      {"malformed.conf", "video input.mp4\n"},
      {"invalid-bool.conf",
       "video=input.mp4\nmodel_dir=models\ninteractive=yes\n"}};
  for (const auto& invalid : invalid_configs) {
    const std::filesystem::path path = config_dir / invalid.first;
    write_text_file(path, invalid.second);
    expect_throws(
        [&] { parse_options({"nanotrack_v3", "--config", path.string()}); },
        "invalid runtime config must fail strictly: " + invalid.first);
  }
  const std::filesystem::path click_size_config = config_dir / "click-size.conf";
  write_text_file(click_size_config,
                  "video=input.mp4\nmodel_dir=models\ninteractive=true\n"
                  "click_fallback_bbox_size=80x96\n");
  const Options configured_click =
      parse_options({"nanotrack_v3", "--config", click_size_config.string()});
  expect_true(configured_click.click_fallback_bbox_width == 80 &&
                  configured_click.click_fallback_bbox_height == 96,
              "runtime config sets click fallback dimensions");
  const std::filesystem::path detector_min_config = config_dir / "detector-min-size.conf";
  write_text_file(detector_min_config,
                  "video=input.mp4\nmodel_dir=models\ninteractive=true\n"
                  "click_detector_min_bbox_size=40x44\n");
  const Options configured_detector_min_file =
      parse_options({"nanotrack_v3", "--config", detector_min_config.string()});
  expect_true(configured_detector_min_file.click_detector_min_bbox_width == 40 &&
                  configured_detector_min_file.click_detector_min_bbox_height == 44,
              "runtime config sets detector click minimum dimensions");
  const std::filesystem::path invalid_click_size =
      config_dir / "invalid-click-size.conf";
  write_text_file(invalid_click_size,
                  "video=input.mp4\nmodel_dir=models\ninteractive=true\n"
                  "click_fallback_bbox_size=0x64\n");
  expect_throws(
      [&] { parse_options({"nanotrack_v3", "--config", invalid_click_size.string()}); },
      "invalid runtime-config click dimensions fail before playback");

  const std::filesystem::path original_working_directory =
      std::filesystem::current_path();
  std::filesystem::current_path(config_root);
  const std::filesystem::path shipped_config =
      std::filesystem::path(NANOTRACK_SOURCE_DIR) /
      "config/interactive-debug.conf";
  const Options shipped =
      parse_options({"nanotrack_v3", "--config", shipped_config.string()});
  std::filesystem::current_path(original_working_directory);
  const std::filesystem::path source_dir = NANOTRACK_SOURCE_DIR;
  expect_true(shipped.interactive && !shipped.has_bbox,
              "shipped debug config starts interactive for mouse selection");
  expect_true(shipped.video ==
                      (source_dir / "data/girl_dance.mp4").string() &&
                  shipped.model_dir == (source_dir / "models").string(),
              "shipped config resolves board paths independent of cwd");
  expect_true(shipped.output_video.empty() && shipped.output_boxes.empty() &&
                  shipped.session_metadata.empty(),
              "shipped debug config disables output persistence by default");
  expect_true(!shipped.detector_model.empty() &&
                  shipped.detector_class_id == -1,
              "shipped debug config enables automatic target class selection");
  expect_true(shipped.target_class_min_roi_coverage == 0.50F &&
                  shipped.target_class_max_center_ratio == 0.60F &&
                  shipped.target_class_ambiguity_margin == 0.10F,
              "shipped debug thresholds retain uncalibrated defaults");

  const std::filesystem::path rk3588_config =
      std::filesystem::path(NANOTRACK_SOURCE_DIR) /
      "config/rk3588-interactive-debug.conf";
  const Options rk3588 =
      parse_options({"nanotrack_v3", "--config", rk3588_config.string()});
  expect_true(rk3588.interactive && !rk3588.has_bbox,
              "RK3588 debug config starts interactive for mouse selection");
  expect_true(rk3588.click_fallback_bbox_width == 64 &&
                  rk3588.click_fallback_bbox_height == 64,
              "RK3588 debug config defines click fallback size");
  expect_true(
      rk3588.video ==
          "/home/neardi/Project/SOT/nanotrack_v3_debug_main-1bf657f/data/occ_video_1/1.mp4" &&
          rk3588.model_dir ==
          "/home/neardi/Project/SOT/nanotrack_v3_debug_main-1bf657f/models" &&
          rk3588.controller_config ==
          "/home/neardi/Project/SOT/occ-candidate-e865c78/source/rk3566/nanotrack_v3/config/visible-occlusion-calibrated.conf",
      "RK3588 debug config binds the accepted video, models, and controller");
  expect_true(
      rk3588.detector_model ==
          "/home/neardi/Project/SOT/nanotrack_v3_debug_main-1bf657f/releases/yolov8n-visdrone9-rk3588-fp16-v1/models/yolov8n-visdrone9-rk3588-fp16.rknn" &&
          rk3588.detector_manifest ==
          "/home/neardi/Project/SOT/nanotrack_v3_debug_main-1bf657f/releases/yolov8n-visdrone9-rk3588-fp16-v1/models/detector-manifest.json" &&
          rk3588.detector_labels ==
          "/home/neardi/Project/SOT/nanotrack_v3_debug_main-1bf657f/releases/yolov8n-visdrone9-rk3588-fp16-v1/models/visdrone9.txt",
      "RK3588 debug config selects the complete RK3588 detector release");
  expect_true(rk3588.max_frames == 270 &&
                  rk3588.output_width == 1920 &&
                  rk3588.output_height == 1080 &&
                  rk3588.output_video ==
                      "/tmp/rk3588-interactive-debug.avi" &&
                  rk3588.output_boxes ==
                      "/tmp/rk3588-interactive-debug.csv" &&
                  rk3588.session_metadata ==
                      "/tmp/rk3588-interactive-debug.json",
              "RK3588 debug config carries the bounded run and output settings");

  const std::filesystem::path recent_safe_candidate =
      source_dir / "config/visible-recent-safe-v1.conf";
  expect_true(std::filesystem::is_regular_file(recent_safe_candidate),
              "recent-safe profile is shipped with the CLI assets");
  const Options candidate_options = parse_options(
      {"nanotrack_v3", "--video", "/tmp/input.mp4", "--bbox", "1,2,3,4",
       "--model-dir", "/tmp/models", "--controller-config",
       recent_safe_candidate.string(), "--output-video", "/tmp/output.avi",
       "--output-boxes", "/tmp/output.csv"});
  expect_true(candidate_options.controller_config == recent_safe_candidate.string(),
              "CLI preserves the explicit recent-safe configuration path");

  struct ThresholdCase {
    const char* key;
    float Options::*field;
    std::vector<std::string> accepted;
    std::vector<std::string> rejected;
  };
  const std::vector<ThresholdCase> thresholds{
      {"target_class_min_roi_coverage", &Options::target_class_min_roi_coverage,
       {"0.0001", "0.5", "1"}, {"0", "-0.1", "1.0001"}},
      {"target_class_max_center_ratio", &Options::target_class_max_center_ratio,
       {"0.0001", "0.6", "2"}, {"0", "-0.1", "2.0001"}},
      {"target_class_ambiguity_margin", &Options::target_class_ambiguity_margin,
       {"0", "0.1", "1"}, {"-0.0001", "1.0001"}}};
  const auto threshold_config = config_dir / "threshold.conf";
  for (const auto& threshold : thresholds) {
    std::string flag = std::string("--") + threshold.key;
    std::replace(flag.begin(), flag.end(), '_', '-');
    expect_true(usage().find(flag) != std::string::npos,
                "usage documents " + flag);
    for (const auto& value : threshold.accepted) {
      auto command = valid;
      command.insert(command.end(), {flag, value});
      expect_true(parse_options(command).*threshold.field == std::stof(value),
                  flag + " preserves accepted CLI value " + value);
      write_text_file(threshold_config, std::string(threshold.key) + "=" + value + "\n");
      command = valid;
      command.insert(command.end(), {"--config", threshold_config.string()});
      expect_true(parse_options(command).*threshold.field == std::stof(value),
                  flag + " preserves accepted config value " + value);
    }
    auto rejected = threshold.rejected;
    rejected.insert(rejected.end(), {"nan", "inf", "-inf", "bad", "0.5junk"});
    for (const auto& value : rejected) {
      auto command = valid;
      command.insert(command.end(), {flag, value});
      expect_throws([&] { parse_options(command); },
                    flag + " rejects CLI value " + value);
      write_text_file(threshold_config, std::string(threshold.key) + "=" + value + "\n");
      command = valid;
      command.insert(command.end(), {"--config", threshold_config.string()});
      expect_throws([&] { parse_options(command); },
                    flag + " rejects config value " + value);
    }
    auto duplicate = valid;
    duplicate.insert(duplicate.end(), {flag, "0.5", flag, "0.7"});
    expect_throws([&] { parse_options(duplicate); }, flag + " rejects duplicates");
  }

  const std::vector<std::pair<std::string, std::string>> detector_files{
      {"--detector-model", "/tmp/yolov8.rknn"},
      {"--detector-manifest", "/tmp/detector.json"},
      {"--detector-labels", "/tmp/coco80.txt"}};
  for (int mask = 1; mask < 7; ++mask) {
    std::vector<std::string> partial = valid;
    for (int index = 0; index < 3; ++index) {
      if ((mask & (1 << index)) != 0) {
        partial.push_back(detector_files[index].first);
        partial.push_back(detector_files[index].second);
      }
    }
    expect_throws([&] { parse_options(partial); },
                  "every partial detector file combination must fail");
  }

  std::vector<std::string> unlimited = valid;
  const auto max_frames_position =
      std::find(unlimited.begin(), unlimited.end(), "--max-frames");
  unlimited.erase(max_frames_position, max_frames_position + 2);
  expect_true(parse_options(unlimited).max_frames == 0,
              "omitted max-frames means unlimited");

  const Options help = parse_options({"nanotrack_v3", "--help"});
  expect_true(help.help, "--help succeeds without required arguments");
  expect_true(usage().find("--model-dir") != std::string::npos,
              "usage names model-dir");
  expect_true(usage().find("--interactive") != std::string::npos,
              "usage documents board GUI mode");
  expect_true(usage().find("--config") != std::string::npos,
              "usage documents runtime config mode");

  expect_throws(
      [&] {
        std::vector<std::string> missing_video = valid;
        missing_video.erase(missing_video.begin() + 1, missing_video.begin() + 3);
        parse_options(missing_video);
      },
      "missing video must fail");
  expect_throws(
      [&] {
        std::vector<std::string> malformed = valid;
        const auto position = std::find(malformed.begin(), malformed.end(), "--max-frames");
        *(position + 1) = "12x";
        parse_options(malformed);
      },
      "malformed max-frames must fail");
  expect_throws(
      [&] {
        std::vector<std::string> zero = valid;
        const auto position = std::find(zero.begin(), zero.end(), "--max-frames");
        *(position + 1) = "0";
        parse_options(zero);
      },
      "explicit zero max-frames must fail");
  expect_throws(
      [&] {
        std::vector<std::string> reversed = valid;
        const auto position = std::find(reversed.begin(), reversed.end(), "--end-frame");
        *(position + 1) = "159";
        parse_options(reversed);
      },
      "end-frame before start-frame must fail");
  expect_throws(
      [&] {
        std::vector<std::string> malformed = valid;
        const auto position = std::find(malformed.begin(), malformed.end(), "--output-size");
        *(position + 1) = "1920*1080";
        parse_options(malformed);
      },
      "malformed output-size must fail");
  expect_throws(
      [&] {
        std::vector<std::string> unknown = valid;
        unknown.push_back("--unknown");
        unknown.push_back("value");
        parse_options(unknown);
      },
      "unknown option must fail");
  expect_throws(
      [&] {
        std::vector<std::string> invalid_sensor = valid;
        invalid_sensor.insert(invalid_sensor.end(), {"--sensor", "thermal"});
        parse_options(invalid_sensor);
      },
      "unknown sensor must fail");
  for (const std::string& value : {"0", "1", "nan", "inf", "bad"}) {
    expect_throws(
        [&] {
          std::vector<std::string> invalid = valid;
          invalid.insert(invalid.end(), {"--detector-conf", value});
          parse_options(invalid);
        },
        "detector confidence must be finite and in the open unit interval");
  }
  for (const std::string& value : {"0", "1", "-0.1", "nan"}) {
    expect_throws(
        [&] {
          std::vector<std::string> invalid = valid;
          invalid.insert(invalid.end(), {"--detector-nms", value});
          parse_options(invalid);
        },
        "detector NMS must be finite and in the open unit interval");
  }
  expect_throws(
      [&] {
        std::vector<std::string> invalid = valid;
        invalid.insert(invalid.end(), {"--detector-class-id", "-2"});
        parse_options(invalid);
      },
      "detector class IDs below -1 must fail");

  const std::string prefix = "/tmp/nanotrack_v3_cli_test";
  std::ofstream(prefix + ".mp4").put('x');
  std::ofstream(prefix + "_template.rknn").put('x');
  Options files = options;
  files.video = prefix + ".mp4";
  files.model_dir = prefix + "_missing_models";
  expect_throws([&] { validate_input_paths(files); },
                "missing model directory must fail");

  const std::string model_dir = prefix + "_models";
  std::filesystem::create_directories(model_dir);
  for (const char* name : {"template_backbone.rknn", "search_backbone.rknn",
                           "head.rknn", "manifest.json"}) {
    std::ofstream(model_dir + "/" + name).put('x');
  }
  files.model_dir = model_dir;
  files.controller_config = prefix + "_missing_controller.conf";
  expect_throws([&] { validate_input_paths(files); },
                "configured controller file must exist");

  files.controller_config.clear();
  files.detector_model = prefix + "_missing_detector.rknn";
  files.detector_manifest = prefix + "_missing_detector.json";
  files.detector_labels = prefix + "_missing_labels.txt";
  expect_throws([&] { validate_input_paths(files); },
                "configured detector files must exist");

  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "cli tests passed\n";
  return 0;
}
