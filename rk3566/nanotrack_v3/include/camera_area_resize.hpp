#pragma once

#include "camera_compute_worker.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <cstdint>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nanotrack {

// Exact integer-area reduction for the 4K BGR camera input. Keep all source
// pixels (including anti-alias averaging); do not replace AREA with sampling.
// Other dimensions/types deliberately retain the original OpenCV path.
class CameraAreaResize {
 public:
  void set_parallel(bool enabled) { parallel_ = enabled; }
  bool resize(const cv::Mat& src, cv::Mat& dst, bool enabled = true) {
    if (!enabled || src.type() != CV_8UC3 || src.cols != 3840 || src.rows != 2160) {
      cv::resize(src, dst, {320, 180}, 0, 0, cv::INTER_AREA);
      return false;
    }
    dst.create(180, 320, CV_8UC3);
    if (parallel_) {
      worker_.submit([&] { reduce_rows(src,dst,90,180); });
      try { reduce_rows(src,dst,0,90); }
      catch (...) { worker_.wait(); throw; }
      worker_.wait();
    } else reduce_rows(src,dst,0,180);
    return true;
  }
 private:
  static void reduce_rows(const cv::Mat& src,cv::Mat& dst,int first,int end) {
    constexpr float scale = 1.f / 144.f;
    for (int y = first; y < end; ++y) {
      auto* output = dst.ptr<unsigned char>(y);
      for (int x = 0; x < 320; ++x) {
        unsigned int sum[3]{};
#if defined(__aarch64__)
        uint16x8_t accum[5] = {vdupq_n_u16(0),vdupq_n_u16(0),vdupq_n_u16(0),
                               vdupq_n_u16(0),vdupq_n_u16(0)};
        const uint8x8_t zero = vdup_n_u8(0);
        for (int dy = 0; dy < 12; ++dy) {
          const auto* row = src.ptr<unsigned char>(y * 12 + dy) + x * 36;
          const uint8x16_t a = vld1q_u8(row), b = vld1q_u8(row + 16);
          accum[0] = vaddw_u8(accum[0],vget_low_u8(a));
          accum[1] = vaddw_u8(accum[1],vget_high_u8(a));
          accum[2] = vaddw_u8(accum[2],vget_low_u8(b));
          accum[3] = vaddw_u8(accum[3],vget_high_u8(b));
          accum[4] = vaddw_u8(accum[4],vext_u8(vld1_u8(row + 28),zero,4));
        }
        alignas(16) std::uint16_t vertical[40];
        for (int i=0;i<5;++i) vst1q_u16(vertical+i*8,accum[i]);
        const uint16x8x3_t first = vld3q_u16(vertical);
        const uint16x4x3_t last = vld3_u16(vertical+24);
        for (int c=0;c<3;++c) sum[c]=vaddlv_u16(vadd_u16(
            vadd_u16(vget_low_u16(first.val[c]),vget_high_u16(first.val[c])),last.val[c]));
#else
        for (int dy = 0; dy < 12; ++dy) {
          const auto* row = src.ptr<unsigned char>(y * 12 + dy) + x * 36;
          for (int dx = 0; dx < 12; ++dx)
            for (int c = 0; c < 3; ++c) sum[c] += row[dx * 3 + c];
        }
#endif
        for (int c = 0; c < 3; ++c)
          output[x * 3 + c] = cv::saturate_cast<unsigned char>(sum[c] * scale);
      }
    }
  }
  bool parallel_ = false;
  SynchronousCameraWorker worker_;
};
}  // namespace nanotrack
