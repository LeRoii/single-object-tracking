// Offline only. No link to libviewlink, camera, gimbal or control I/O.
#include "../adapters/a8/native-lib_impl.cpp"
#include "detector_manifest.hpp"

#include <opencv2/videoio.hpp>

#include <iomanip>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace nanotrack;

// Substitute a temporary absolute directory only in this offline executable.
// Check the original files including the real absolute paths before remapping.
ProductionDeploymentConfig preflight(const fs::path& stage, const fs::path& work) {
  road3_rc1::verify_environment();
  road3_rc1::verify_inputs(stage);
  if (!fs::create_directory(work)) throw std::runtime_error("use a fresh output directory");
  std::ifstream original(stage / "config/production-deployment.conf");
  const auto mapped = work / "offline.conf";
  std::ofstream out(mapped);
  std::string line;
  int lines = 0;
  while (std::getline(original, line)) {
    const auto pos = line.find('=');
    if (pos == std::string::npos ||
        line.find(std::string(road3_rc1::kRoot) + '/', pos) != pos + 1)
      throw std::runtime_error("unexpected production path");
    out << line.replace(pos + 1, std::string(road3_rc1::kRoot).size(), stage.string()) << '\n';
    ++lines;
  }
  out.close();
  if (!out || lines != 5) throw std::runtime_error("failed to stage paths");
  auto deployment = load_production_deployment_config(mapped.string());
  const auto config = load_controller_config(deployment.controller_config_path);
  validate_controller_config(config);
  YoloRknnEngineConfig engine;
  engine.model_path = deployment.detector_model_path;
  engine.labels_path = deployment.detector_labels_path;
  engine.manifest_path = deployment.detector_manifest_path;
  const auto manifest = detector_manifest::load_manifest(engine);
  const auto labels = detector_manifest::verify_files(engine, manifest);
  if (manifest.target_platform != "rk3588" || !manifest.quantized ||
      manifest.input_size != 640 || !road3_labels(labels) || !manifest.profile.tiered_recovery())
    throw std::runtime_error("wrong detector identity");
  const auto& p = manifest.profile;
  std::cout << "PREFLIGHT inputs_sha256=" << road3_rc1::kInputDigest
            << " rk3588=1 quantized=1 size=640 NMS=" << engine.nms_threshold << '\n';
  for (int i = 0; i < 3; ++i) {
    std::cout << "CLASS " << labels.at(i) << ' ' << p.candidate[i] << ' ' << p.initialization[i]
              << ' ' << p.assistance[i] << ' ' << p.recovery[i] << ' ' << p.recovery_strong[i] << '\n';
    if (p.recovery_tier(i, p.recovery[i]) != 1 ||
        p.recovery_tier(i, p.recovery_strong[i]) != 2 ||
        p.recovery_tier(i, std::nextafter(p.recovery[i], 0.F)) != 0)
      throw std::runtime_error("recovery tier error");
  }
  return deployment;
}

template<typename T> void print_field(const char* name, T v) {
  std::cout << "FIELD " << name << ' ' << std::boolalpha << std::setprecision(9) << v << '\n';
}
void print_field(const char* name, TemplatePolicy value) { print_field(name, to_string(value)); }
void print_field(const char* name, RecoveryPolicy value) { print_field(name, to_string(value)); }
void print_field(const char* name, DetectorTargetMode value) { print_field(name, to_string(value)); }
void dump_config(ControllerConfig config) {
#include "road3_fields.inc"
}

bool same(const RECT_SIZE& a, const RECT_SIZE& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

int run(int argc, char** argv) {
  if (argc != 3 &&
#ifdef ROAD3_OFFLINE_ONNX
      argc != 13)
#else
      argc != 10)
#endif
    throw std::invalid_argument("stage new_output [video first0 count x y w h [tracker_onnx_dir detector_onnx host_manifest]]");
  const fs::path work = fs::absolute(argv[2]);
  auto deployment = preflight(fs::absolute(argv[1]), work);
  if (argc == 3) {
    dump_config(load_controller_config(deployment.controller_config_path));
    return 0;
  }
#ifdef ROAD3_OFFLINE_ONNX
  // This translation unit is never compiled into the application. Do not
  // modify the pinned input list, the RKNN files or the original deployment.
  deployment.tracker_model_dir = argv[10];
  deployment.detector_model_path = argv[11];
  deployment.detector_manifest_path = argv[12];
  std::cout << "OFFLINE backend=ONNXRuntimeCPU production_init=0\n";
  cv::setNumThreads(1);
#else
  std::cout << "OFFLINE backend=RKNN production_init=0\n";
#endif
  const int first = std::stoi(argv[4]), count = std::stoi(argv[5]);
  cv::VideoCapture cap(argv[3]);
  const double fps = cap.get(cv::CAP_PROP_FPS);
  if (!cap.isOpened() || !(fps >= 1 && fps <= 240) || first < 0 || count < 2)
    throw std::runtime_error("invalid video or frame range");
  for (int i = 0; i < first; ++i)
    if (!cap.grab()) throw std::runtime_error("clip starts beyond video");
  cv::Mat bgr, rgb;
  if (!cap.read(bgr) || bgr.type() != CV_8UC3) throw std::runtime_error("bad first frame");
  AI_TRACK_INFO info{};
  info.platform_type = RK_A8;
  info.rgb_img_size = {bgr.cols, bgr.rows};
  info.init_track_box = {std::stoi(argv[6]), std::stoi(argv[7]), std::stoi(argv[8]), std::stoi(argv[9])};
  RECT_SIZE display{};
  g_context = make_context(&info, deployment, (work / "frames.csv").string());
  dump_config(g_context->runtime->controller().config());
  using Clock = std::chrono::steady_clock;
  auto next = Clock::now();
  for (int i = 0; i < count; ++i) {
    if (i && !cap.read(bgr)) throw std::runtime_error("short video");
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    if (!rgb.isContinuous()) throw std::runtime_error("RGB input must be packed");
    info.cmd = i ? STATE_DO_TRACK : STATE_INIT_TRACK;
    // No catch-up burst after an expensive INIT. Never skip a source frame.
    std::this_thread::sleep_until(next);
    const auto begin = Clock::now();
    const bool available = do_tracker_detector(rgb.data, &info, &display);
    const auto end = Clock::now();
    next = begin + std::chrono::microseconds(std::lround(1e6 / fps));
    const auto& rect = info.track_box_result.rect;
    if ((!i && !available) || !g_context->task_active || g_context->camera_input.enabled() ||
        g_context->control_limit_enabled || !same(display, rect[1]) || display.width <= 0 ||
        rect[0].width <= 0 || g_context->frame_id != static_cast<unsigned>(i + 1) ||
        (!i && (!same(info.init_track_box, rect[0]) ||
          !g_context->runtime->last_initialization().detector_error.empty() ||
          g_context->runtime->last_initialization().measured_roi)) ||
        cv::norm(bgr, g_context->bgr_frame, cv::NORM_INF) != 0)
      throw std::runtime_error("A8 callback contract failure at frame " + std::to_string(first+i));
    std::cout << "CALL " << first+i << ' ' << int(available) << ' '
              << std::chrono::duration_cast<std::chrono::microseconds>(end-begin).count();
    for (const auto& r : {rect[0], rect[1], display})
      std::cout << ' ' << r.x << ' ' << r.y << ' ' << r.width << ' ' << r.height;
    std::cout << '\n';
  }
  info.cmd = STATE_TRACK_CANCEL;
  if (do_tracker_detector(nullptr, &info, &display) || g_context->task_active || display.width)
    throw std::runtime_error("cancel failed");
  info.cmd = STATE_DO_TRACK;
  if (do_tracker_detector(rgb.data, &info, &display) || info.track_box_result.rect[0].width)
    throw std::runtime_error("unexpected command after cancel");
  g_context.reset();
  std::cout << "OFFLINE_END frames=" << count << " cancel=1\n";
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  try {
    return run(argc, argv);
  } catch (const std::exception& e) {
    std::cerr << "offline error: " << e.what() << '\n';
    return 1;
  }
}
