// This test never constructs models or accesses the production directory.
// Verify the actual exported init error branches using an existing context.
#include "../adapters/a8/native-lib_impl.cpp"

int main() {
  AI_TRACK_INFO info{};
  info.rgb_img_size = {1920, 1080};
  auto reject = [&](bool null_info) {
    g_context = std::make_unique<AlgorithmContext>();
    g_context->task_active = true;
    info.is_bad_vis_model = false;
    info.eo_model_ver[0] = 'X';
    info.track_box_result.rect[0] = {5, 5, 12, 15};
    const bool init = tracker_detector_init(null_info ? nullptr : &info);
    if (init || g_context) return false;
    if (!null_info && (!info.is_bad_vis_model || info.eo_model_ver[0] ||
                       info.track_box_result.rect[0].width)) return false;
    RECT_SIZE show{5, 5, 12, 15};
    info.cmd = STATE_DO_TRACK;
    return !do_tracker_detector(nullptr, &info, &show) &&
           !info.track_box_result.rect[0].width && !show.width;
  };
  if (::setenv("AI_CONTROL_LIMIT", "1", 1) != 0) return 1;
  info.platform_type = RK_A6;
  if (!reject(true) || !reject(false)) return 2;
  info.platform_type = RK_A8;
  info.is_ir_model = true;
  if (!reject(false)) return 3;
  info.is_ir_model = false;
  if (!reject(false)) return 4;
  std::cout << "OK: null, platform, IR and inherited environment reject stale context\n";
  return 0;
}
