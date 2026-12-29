// x86-only test doubles for constructor metadata. Any attempt to infer aborts.
// Linked to an isolated adapter copy. Never included in the SDK or deployed.
#include "native-lib.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

namespace {
int live_models;
bool bad_detector;
using Shape = std::array<unsigned, 4>;
const std::vector<Shape> shapes[] = {
    {}, {{1,127,127,3},{1,96,8,8}}, {{1,255,255,3},{1,96,16,16}},
    {{1,8,8,96},{1,16,16,96},{1,2,15,15},{1,4,15,15}},
    {{1,640,640,3},{1,64,80,80},{1,3,80,80},{1,64,40,40},
     {1,3,40,40},{1,64,20,20},{1,3,20,20}}};
}  // namespace

extern "C" {
int rknn_init(rknn_context* context, void* bytes, uint32_t n, uint32_t, rknn_init_extend*) {
  if (!bytes) return -1;
  switch (n) {
    case 1353140: *context = 1; break;
    case 1401270: *context = 2; break;
    case 1042827: *context = 3; break;
    case 4142112: *context = 4; break;
    default: return -1;
  }
  ++live_models;
  return 0;
}
int rknn_destroy(rknn_context) { --live_models; return 0; }
int rknn_query(rknn_context id, rknn_query_cmd cmd, void* result, uint32_t bytes) {
  if (id < 1 || id > 4) return -1;
  const unsigned inputs = id == 3 ? 2U : 1U;
  if (cmd == RKNN_QUERY_SDK_VERSION && bytes == sizeof(rknn_sdk_version)) {
    auto& v = *static_cast<rknn_sdk_version*>(result);
    std::strcpy(v.api_version,"HOST_FIXTURE");
    std::strcpy(v.drv_version,"NO_DRIVER");
    return 0;
  }
  if (cmd == RKNN_QUERY_IN_OUT_NUM && bytes == sizeof(rknn_input_output_num)) {
    *static_cast<rknn_input_output_num*>(result) =
        {inputs, static_cast<unsigned>(shapes[id].size()) - inputs};
    return 0;
  }
  if ((cmd != RKNN_QUERY_INPUT_ATTR && cmd != RKNN_QUERY_OUTPUT_ATTR) ||
      bytes != sizeof(rknn_tensor_attr)) return -1;
  auto& t = *static_cast<rknn_tensor_attr*>(result);
  const bool input = cmd == RKNN_QUERY_INPUT_ATTR;
  const auto& shape = shapes[id].at(t.index + (input ? 0 : inputs));
  t.fmt = input ? RKNN_TENSOR_NHWC : RKNN_TENSOR_NCHW;
  t.type = id == 4 ? RKNN_TENSOR_INT8 : RKNN_TENSOR_FLOAT16;
  t.qnt_type = id == 4 ? RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC : RKNN_TENSOR_QNT_NONE;
  t.scale = 1.F;
  t.n_dims = 4;
  t.n_elems = 1;
  std::strcpy(t.name,"HOST_FIXTURE");
  std::copy(shape.begin(),shape.end(),t.dims);
  if (id == 4 && input && bad_detector) t.dims[1] = t.dims[2] = 416;
  for (unsigned i = 0; i != 4; ++i) t.n_elems *= t.dims[i];
  t.size = t.n_elems * (id == 4 ? 1 : 2);
  return 0;
}
int rknn_inputs_set(rknn_context, uint32_t, rknn_input[]) { std::abort(); }
int rknn_run(rknn_context,rknn_run_extend*) { std::abort(); }
int rknn_outputs_get(rknn_context, uint32_t, rknn_output[], rknn_output_extend*) { std::abort(); }
int rknn_outputs_release(rknn_context, uint32_t, rknn_output[]) { std::abort(); }
}

int main() {
  AI_TRACK_INFO info{};
  info.platform_type = RK_A8;
  info.rgb_img_size = {3840,2160};
  for (int i = 0; i < 2; ++i) {
    if (!tracker_detector_init(&info) || info.is_bad_vis_model || live_models != 4 ||
        std::strcmp(info.eo_model_ver, "Road3-RC1")) return 1;
  }
  // A model that reports the wrong spatial size must not publish AI_READY.
  bad_detector = true;
  if (tracker_detector_init(&info) || !info.is_bad_vis_model || live_models ||
      info.eo_model_ver[0]) return 2;
  info.cmd = STATE_DO_TRACK;
  RECT_SIZE show{1,1,20,20};
  if (do_tracker_detector(nullptr,&info,&show) || show.width) return 3;
  std::cout << "HOST_FIXTURE ONLY: init, re-init and rejection passed, no inference\n";
}
