// Host-only RKNN API fixture. Uses the actual manifest, adapter and deployment
// engine, with synthetic tensor data. Never link these symbols into production.
#include "detector_manifest.hpp"
#include "yolo_rknn_engine.hpp"

#include <opencv2/core.hpp>
#include <rknn_api.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace nanotrack;
enum class Fault { none, fp_identity, init, layout, quantization, run, outputs, size, release };
struct Fixture {
  Fault fault;
  int side;
  int classes;
  bool quantized;
  bool alive = false;
  int inputs = 0;
  int runs = 0;
  int gets = 0;
  int releases = 0;
  int destroys = 0;
  std::vector<std::vector<float>> maps{};
  int heads() const { return classes == 9 ? 3 : 2; }
  int grid(int index) const { return side / (8 << (index / heads())); }
  int channels(int index) const {
    const int branch = index % heads();
    return branch == 0 ? 64 : branch == 1 ? classes : 1;
  }
};
Fixture f{};

void require(bool ok, const char* message) {
  if (!ok) throw std::logic_error(message);
}
bool active(rknn_context c) { return c == 1 && f.alive; }
}  // namespace

extern "C" {
int rknn_init(rknn_context* c, void* data, uint32_t size, uint32_t flags, rknn_init_extend* ext) {
  if (!data || !size || flags || ext || f.alive) return -1;
  *c = 1;
  f.alive = true;
  return f.fault == Fault::init ? -2 : 0;
}

int rknn_destroy(rknn_context c) {
  ++f.destroys;
  if (!active(c)) return -1;
  f.alive = false;
  return 0;
}

int rknn_query(rknn_context c, rknn_query_cmd cmd, void* data, uint32_t size) {
  if (!active(c)) return -1;
  if (cmd == RKNN_QUERY_SDK_VERSION && size == sizeof(rknn_sdk_version)) {
    auto* v = static_cast<rknn_sdk_version*>(data);
    std::strcpy(v->api_version, "mock-api");
    std::strcpy(v->drv_version, "mock-driver");
    return 0;
  }
  if (cmd == RKNN_QUERY_IN_OUT_NUM && size == sizeof(rknn_input_output_num)) {
    auto* counts = static_cast<rknn_input_output_num*>(data);
    counts->n_input = 1;
    counts->n_output = 3 * f.heads();
    return 0;
  }
  if (size != sizeof(rknn_tensor_attr)) return -1;
  auto& a = *static_cast<rknn_tensor_attr*>(data);
  a.n_dims = 4;
  a.dims[0] = 1;
  a.type = f.quantized ? RKNN_TENSOR_INT8 : RKNN_TENSOR_FLOAT16;
  a.qnt_type = f.quantized ? RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC : RKNN_TENSOR_QNT_NONE;
  a.zp = f.quantized ? -128 : 0;
  a.scale = f.quantized ? 1.F / 255.F : 0.F;
  if (f.fault == Fault::fp_identity) {
    a.qnt_type = RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC;
    a.scale = 1.F;
  }
  if (cmd == RKNN_QUERY_INPUT_ATTR && a.index == 0) {
    a.fmt = RKNN_TENSOR_NHWC;
    a.dims[1] = a.dims[2] = f.side;
    a.dims[3] = 3;
  } else if (cmd == RKNN_QUERY_OUTPUT_ATTR && a.index < unsigned(3 * f.heads())) {
    a.fmt = RKNN_TENSOR_NCHW;
    a.dims[1] = f.channels(a.index);
    a.dims[2] = a.dims[3] = f.grid(a.index);
    if (a.index == 1) {
      if (f.fault == Fault::layout) a.fmt = RKNN_TENSOR_NHWC;
      if (f.fault == Fault::quantization) {
        a.scale = 0.F;
        a.qnt_type = RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC;
      }
    }
  } else {
    return -1;
  }
  a.n_elems = a.dims[1] * a.dims[2] * a.dims[3];
  a.size = a.n_elems * (f.quantized ? 1 : 2);
  return 0;
}

int rknn_inputs_set(rknn_context c, uint32_t n, rknn_input in[]) {
  ++f.inputs;
  if (!active(c) || n != 1 || in->index != 0 || in->type != RKNN_TENSOR_UINT8 ||
      in->pass_through || in->fmt != RKNN_TENSOR_NHWC || !in->buf ||
      in->size != unsigned(f.side * f.side * 3)) return -1;
  const auto* rgb = static_cast<const uint8_t*>(in->buf);
  // Wide, offset source ROI with a color change in the middle and padded rows.
  for (int y = 0; y < f.side; ++y) {
    for (int x = 0; x < f.side; ++x) {
      const auto* p = rgb + (y * f.side + x) * 3;
      if (y < f.side / 4 || y >= 3 * f.side / 4) {
        if (p[0] != 114 || p[1] != 114 || p[2] != 114) return -2;
      } else if (x < f.side / 2 - 2) {
        if (p[0] != 31 || p[1] != 19 || p[2] != 7) return -3;
      } else if (x >= f.side / 2 + 2) {
        if (p[0] != 99 || p[1] != 47 || p[2] != 13) return -4;
      }
    }
  }
  return 0;
}

int rknn_run(rknn_context c, rknn_run_extend* ext) {
  ++f.runs;
  return active(c) && !ext && f.inputs == f.runs && f.fault != Fault::run ? 0 : -1;
}

int rknn_outputs_get(rknn_context c, uint32_t n, rknn_output out[], rknn_output_extend* ext) {
  ++f.gets;
  if (!active(c) || ext || n != unsigned(3 * f.heads()) || f.fault == Fault::outputs) return -1;
  f.maps.resize(n);
  for (uint32_t i = 0; i < n; ++i) {
    if (out[i].index != i || !out[i].want_float || out[i].is_prealloc) return -2;
    const int grid = f.grid(i);
    const int cells = grid * grid;
    auto& map = f.maps[i];
    map.assign(cells * f.channels(i), 0.F);
    if (i < unsigned(f.heads())) {
      const int pos = (grid / 2) * grid + grid / 2;
      if (i == 0) {
        for (int k = 0; k < 4; ++k) map[(k * 16 + 4) * cells + pos] = 32.F;
      } else {
        map[(i == 1 ? cells : 0) + pos] = .75F;
      }
    }
    out[i].buf = map.data();
    out[i].size = map.size() * sizeof(float);
  }
  if (f.fault == Fault::size) --out[1].size;
  return 0;
}

int rknn_outputs_release(rknn_context c, uint32_t n, rknn_output out[]) {
  ++f.releases;
  if (!active(c) || n != f.maps.size()) return -1;
  for (uint32_t i = 0; i < n; ++i) if (out[i].buf != f.maps[i].data()) return -2;
  f.maps.clear();
  return f.fault == Fault::release ? -3 : 0;
}
}  // extern "C"

namespace {
void exercise(const YoloRknnEngineConfig& cfg, const detector_manifest::DetectorManifest& m,
              Fault fault, const std::string& error, int releases) {
  f = Fixture{fault, m.input_size, m.class_count, m.quantized};
  try {
    YoloRknnEngine engine(cfg);
    require(engine.api_version() == "mock-api" && engine.driver_version() == "mock-driver" &&
            engine.model_sha256() == m.model_sha256 && engine.labels_sha256() == m.labels_sha256 &&
            engine.output_tensor_descriptions().size() == m.outputs.size(), "wrong identity");
    cv::Mat scene(281, 443, CV_8UC3, cv::Scalar(1, 2, 3));
    scene(cv::Rect(45, 63, 160, 160)).setTo(cv::Scalar(7, 19, 31));
    scene(cv::Rect(205, 63, 160, 160)).setTo(cv::Scalar(13, 47, 99));
    ImageView frame{scene.data, scene.cols, scene.rows, scene.step[0], 3};
    DetectorRequest request{};
    request.roi = {45.F, 63.F, 320.F, 160.F};
    for (auto purpose : {DetectorRequestPurpose::kInitialization,
                         DetectorRequestPurpose::kSearchRecovery}) {
      request.purpose = purpose;
      const auto result = engine.infer(frame, request);
      require(result.candidates.size() == 1, "unexpected detection count");
      const auto& candidate = result.candidates[0];
      const auto& box = candidate.bbox;
      const float unit = 320.F / m.input_size;
      require(candidate.class_id == 1 && candidate.confidence == .75F &&
              std::fabs(box.x - (205.F - 28.F * unit)) < .001F &&
              std::fabs(box.y - (143.F - 28.F * unit)) < .001F &&
              std::fabs(box.width - 64.F * unit) < .001F &&
              std::fabs(box.height - 64.F * unit) < .001F, "incorrect restored box");
    }
    require(error.empty() && f.inputs == 2 && f.gets == 2, "expected engine failure");
  } catch (const std::runtime_error& e) {
    if (error.empty() || std::string(e.what()).find(error) == std::string::npos) throw;
  }
  require(!f.alive && f.destroys == 1 && f.releases == releases && f.maps.empty(),
          "unexpected cleanup count");
  if (fault == Fault::init || fault == Fault::layout || fault == Fault::quantization) {
    require(f.inputs == 0, "inference after failed initialization");
  }
  if (fault == Fault::run) require(f.gets == 0, "output after failed run");
}
}  // namespace

int main(int argc, char** argv) {
  try {
    require(argc == 2, "expected detector-manifest.json");
    cv::setNumThreads(1);
    YoloRknnEngineConfig cfg;
    cfg.manifest_path = argv[1];
    const auto dir = std::filesystem::path(cfg.manifest_path).parent_path();
    const auto m = detector_manifest::load_manifest(cfg);
    require(m.class_count == 3 || m.class_count == 9, "need Road3 or VisDrone9");
    cfg.model_path = (dir / m.model_file).string();
    cfg.labels_path = (dir / m.labels_file).string();
    exercise(cfg, m, Fault::none, "", 2);
    if (!m.quantized) exercise(cfg, m, Fault::fp_identity, "", 2);
    exercise(cfg, m, Fault::init, "stage=init ", 0);
    exercise(cfg, m, Fault::layout, "rank/layout mismatch", 0);
    exercise(cfg, m, Fault::quantization, m.quantized ? "invalid 8-bit affine" : "expected FP", 0);
    exercise(cfg, m, Fault::run, "stage=run ", 0);
    exercise(cfg, m, Fault::outputs, "stage=outputs_get ", 0);
    exercise(cfg, m, Fault::size, "float output size mismatch", 1);
    exercise(cfg, m, Fault::release, "stage=outputs_release ", 1);
    std::cout << "host-mock-only passed=" << (m.quantized ? 8 : 9) << " classes=" << m.class_count
              << " side=" << m.input_size << " quantized=" << m.quantized
              << " model=" << m.model_sha256 << '\n';
  } catch (const std::exception& e) {
    std::cerr << "mock probe failed: " << e.what() << '\n';
    return 1;
  }
}
