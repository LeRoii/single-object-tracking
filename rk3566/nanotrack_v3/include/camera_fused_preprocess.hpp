#pragma once
// Pixel-identical fused RGB->BGR and full-frame AREA preprocessing.
// Streamed kernel is the A8 candidate; tiled remains an explicit experiment.
#include "camera_compute_worker.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <array>
#include <vector>
#include <memory>
#include <algorithm>
#include <cstdint>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nanotrack {
class FusedCameraPreprocess {
 public:
  explicit FusedCameraPreprocess(int threads, bool tiled = false) : count_(threads), tiled_(tiled) {
    if (threads < 1 || threads > 4) throw std::invalid_argument("threads must be 1..4");
    for (int i=0;i<count_;++i) workers_.emplace_back(new nanotrack::SynchronousCameraWorker);
  }
  // RGB source is read-only; output matrices must be distinct from the source.
  // All jobs finish before returning (also on exceptions).
  bool run(const cv::Mat& rgb, cv::Mat& bgr, cv::Mat& small) {
    if (rgb.empty() || rgb.type()!=CV_8UC3) throw std::invalid_argument("expected RGB8");
    if ((!bgr.empty() && bgr.datastart==rgb.datastart) ||
        (!small.empty() && small.datastart==rgb.datastart) || &bgr==&small ||
        (!bgr.empty() && !small.empty() && bgr.datastart==small.datastart))
      throw std::invalid_argument("aliased buffers");
    bgr.create(rgb.size(),CV_8UC3);small.create(180,320,CV_8UC3);
    if (rgb.cols!=3840 || rgb.rows!=2160) {
      workers_[0]->run([&] { cv::cvtColor(rgb,bgr,cv::COLOR_RGB2BGR);
        cv::resize(rgb,small,{320,180},0,0,cv::INTER_AREA); });
      return false;
    }
    int submitted=0;std::exception_ptr error;
    try {
      for (int i=0;i<count_;++i) {
        workers_[i]->submit([&,i] {
          if(tiled_) rows(rgb,bgr,small,180*i/count_,180*(i+1)/count_,scratch_[i]);
          else rows_streamed(rgb,bgr,small,180*i/count_,180*(i+1)/count_,scratch_[i]);
        });
        ++submitted;
      }
    } catch (...) { error=std::current_exception(); }
    for(int i=0;i<submitted;++i) {
      try { workers_[i]->wait(); } catch (...) { if(!error) error=std::current_exception(); }
    }
    if(error) std::rethrow_exception(error);
    return true;
  }
  bool affinities_ok() const {
    for(const auto& w:workers_) if(w->affinity_error()) return false;
    return true;
  }
  int cpu(int i) const { return workers_.at(i)->cpu(); }
 private:
  using Scratch=std::array<std::uint16_t,3840*3>;
  static void rows(const cv::Mat& rgb,cv::Mat& bgr,cv::Mat& small,int first,int end,Scratch& scratch) {
#if defined(__aarch64__)
    (void)scratch;
    // Four AREA cells share one 48-pixel-wide strip. Hold vertical sums in
    // registers for all twelve rows instead of loading/storing a 23 KiB array
    // on each source row. 48 is divisible by both the 12-pixel cell and SIMD16.
    constexpr float scale=1.f/144.f;
    for(int y=first;y<end;++y) for(int x=0;x<3840;x+=48) {
      uint16x8_t acc[3][6];
      #pragma GCC unroll 3
      for(int c=0;c<3;++c) {
        #pragma GCC unroll 6
        for(int a=0;a<6;++a)acc[c][a]=vdupq_n_u16(0);
      }
      for(int dy=0;dy<12;++dy) {
        const auto* src=rgb.ptr<unsigned char>(y*12+dy)+x*3;
        auto* dst=bgr.ptr<unsigned char>(y*12+dy)+x*3;
        #pragma GCC unroll 3
        for(int g=0;g<3;++g) {
          auto v=vld3q_u8(src+g*48);
          #pragma GCC unroll 3
          for(int c=0;c<3;++c) {
            acc[c][g*2]=vaddw_u8(acc[c][g*2],vget_low_u8(v.val[c]));
            acc[c][g*2+1]=vaddw_u8(acc[c][g*2+1],vget_high_u8(v.val[c]));
          }
          auto r=v.val[0];v.val[0]=v.val[2];v.val[2]=r;vst3q_u8(dst+g*48,v);
        }
      }
      alignas(16) std::uint16_t vertical[3][48];
      #pragma GCC unroll 3
      for(int c=0;c<3;++c) {
        #pragma GCC unroll 6
        for(int a=0;a<6;++a)vst1q_u16(vertical[c]+a*8,acc[c][a]);
      }
      auto* out=small.ptr<unsigned char>(y)+x/12*3;
      for(int cell=0;cell<4;++cell) for(int c=0;c<3;++c) {
        const auto* p=vertical[c]+cell*12;
        unsigned sum=vaddlvq_u16(vld1q_u16(p))+vaddlv_u16(vld1_u16(p+8));
        out[cell*3+c]=cv::saturate_cast<unsigned char>(sum*scale);
      }
    }
#else
    rows_streamed(rgb,bgr,small,first,end,scratch);
#endif
  }
  static void rows_streamed(const cv::Mat& rgb,cv::Mat& bgr,cv::Mat& small,int first,int end,Scratch& scratch) {
    constexpr float scale=1.f/144.f;
    for(int y=first;y<end;++y) {
      scratch.fill(0);
      for(int dy=0;dy<12;++dy) {
        const auto* src=rgb.ptr<unsigned char>(y*12+dy);
        auto* dst=bgr.ptr<unsigned char>(y*12+dy);
#if defined(__aarch64__)
        for(int x=0;x<3840;x+=16) {
          auto v=vld3q_u8(src+x*3);
          for(int c=0;c<3;++c) {
            auto* p=scratch.data()+3840*c+x;
            vst1q_u16(p,vaddw_u8(vld1q_u16(p),vget_low_u8(v.val[c])));
            vst1q_u16(p+8,vaddw_u8(vld1q_u16(p+8),vget_high_u8(v.val[c])));
          }
          auto r=v.val[0];v.val[0]=v.val[2];v.val[2]=r;
          vst3q_u8(dst+x*3,v);
        }
#else
        for(int x=0;x<3840;++x) for(int c=0;c<3;++c) {
          scratch[3840*c+x]+=src[x*3+c];dst[x*3+2-c]=src[x*3+c];
        }
#endif
      }
      auto* out=small.ptr<unsigned char>(y);
      for(int x=0;x<320;++x) for(int c=0;c<3;++c) {
        const auto* p=scratch.data()+3840*c+x*12;
        unsigned sum=0;
#if defined(__aarch64__)
        sum=vaddlvq_u16(vld1q_u16(p))+vaddlv_u16(vld1_u16(p+8));
#else
        for(int dx=0;dx<12;++dx) sum+=p[dx];
#endif
        out[x*3+c]=cv::saturate_cast<unsigned char>(sum*scale);
      }
    }
  }
  int count_;
  bool tiled_;
  std::array<Scratch,4> scratch_{};
  std::vector<std::unique_ptr<nanotrack::SynchronousCameraWorker>> workers_;
};
}
