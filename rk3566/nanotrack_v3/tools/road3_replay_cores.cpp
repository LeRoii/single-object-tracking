// Linked only into the isolated offline replay with --wrap=rknn_init.
// Give both detector variants core 0 and both NanoTrack backbones/head core 1.
#include <rknn_api.h>
#include <cstdio>

extern "C" int __real_rknn_init(rknn_context*, void*, uint32_t, uint32_t, rknn_init_extend*);
extern "C" int __wrap_rknn_init(rknn_context* ctx, void* data, uint32_t n,
                                 uint32_t flags, rknn_init_extend* ext) {
  int rc = __real_rknn_init(ctx, data, n, flags, ext);
  if (rc != 0) return rc;
  rknn_input_output_num io{};
  rc = rknn_query(*ctx, RKNN_QUERY_IN_OUT_NUM, &io, sizeof(io));
  if (rc == 0) {
    const bool detector = io.n_output == 6 || io.n_output == 9;
    rc = rknn_set_core_mask(*ctx, detector ? RKNN_NPU_CORE_0 : RKNN_NPU_CORE_1);
    std::fprintf(stderr, "REPLAY_CORE inputs=%u outputs=%u core=%d rc=%d\n",
                 io.n_input, io.n_output, detector ? 0 : 1, rc);
  }
  if (rc != 0) {
    rknn_destroy(*ctx);
    *ctx = 0;
  }
  return rc;
}
