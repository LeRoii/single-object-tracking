// Host-only link check using the real SDK header. No device or model use.
// The seven entry points deliberately abort if a test reaches inference.
#include "native-lib.h"
#include <cstdlib>
#include <iostream>

extern "C" {
int rknn_init(rknn_context*, void*, uint32_t, uint32_t, rknn_init_extend*) { std::abort(); }
int rknn_destroy(rknn_context) { std::abort(); }
int rknn_query(rknn_context, rknn_query_cmd, void*, uint32_t) { std::abort(); }
int rknn_inputs_set(rknn_context, uint32_t, rknn_input[]) { std::abort(); }
int rknn_run(rknn_context, rknn_run_extend*) { std::abort(); }
int rknn_outputs_get(rknn_context, uint32_t, rknn_output[], rknn_output_extend*) { std::abort(); }
int rknn_outputs_release(rknn_context, uint32_t, rknn_output[]) { std::abort(); }
}

int main() {
  AI_TRACK_INFO info{};
  info.platform_type = RK_A8;
  info.rgb_img_size = {1920, 1080};
  info.track_box_result.rect[0] = {1, 1, 100, 100};
  RECT_SIZE show{1, 1, 50, 50};
  if (::setenv("AI_CONTROL_LIMIT", "1", 1) != 0 ||
      tracker_detector_init(&info) || !info.is_bad_vis_model ||
      do_tracker_detector(nullptr, &info, &show) || show.width ||
      info.track_box_result.rect[0].width || sr_model_init(nullptr) ||
      sr_infer_frame(nullptr, {}, nullptr, {})) return 1;
  std::cout << "OK: production static link on x86, four C symbols, no RKNN calls\n";
  return 0;
}
