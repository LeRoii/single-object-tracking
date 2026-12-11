#include "phase_camera_motion.hpp"
#include <iostream>
using namespace nanotrack;
int failures=0;
void check(bool b,const char* m) { if(!b) {std::cerr<<"FAIL: "<<m<<'\n';++failures;} }
int main() {
  cv::Mat base(180,320,CV_8UC1); cv::RNG rng(123);rng.fill(base,cv::RNG::UNIFORM,0,255);
  PhaseCameraMotion camera; camera.reset(base);
  CameraTranslation p;
  for (int i=1;i<=6;++i) {
    cv::Mat shifted; const cv::Mat transform=(cv::Mat_<double>(2,3)<<1,0,2*i,0,1,-i);
    cv::warpAffine(base,shifted,transform,base.size(),cv::INTER_LINEAR,cv::BORDER_WRAP);
    p=camera.update(shifted);
    check(p.valid && std::abs(p.x-2*i)<.6 && std::abs(p.y+i)<.6,"consecutive translations retain sign and cumulative offset");
  }
  auto old_epoch=p.epoch;
  auto bad=camera.update(cv::Mat::zeros(base.size(),CV_8UC1));
  check(!bad.valid && bad.epoch!=old_epoch,"textureless frame invalidates continuity");
  camera.reset(base);p=camera.update(base);
  check(p.valid && std::abs(p.x)<.01 && p.epoch!=old_epoch,"reset establishes a new image coordinate epoch");
  bad=camera.update(cv::Mat{});
  check(!bad.valid && !camera.error.empty(),"OpenCV failures invalidate sample without aborting tracker");
  check(!camera.update(base).valid,"first frame after failed registration only establishes reference");
  check(camera.update(base).valid,"registration rebuilds from current frames");
  cv::Mat other(base.size(),base.type());rng.fill(other,cv::RNG::UNIFORM,0,255);
  check(!camera.update(other).valid,"uncorrelated scene cut invalidates reference");
  // Exact 4K anti-aliased thumbnails including non-contiguous camera buffers.
  CameraAreaResize resize;resize.set_parallel(true);
  cv::Mat storage(2162,3844,CV_8UC3);
  auto frame=storage(cv::Rect(2,1,3840,2160));
  for (int n=0;n<3;++n) {
    rng.fill(frame,cv::RNG::UNIFORM,0,256);
    cv::Mat expected,actual;
    cv::resize(frame,expected,{320,180},0,0,cv::INTER_AREA);
    check(resize.resize(frame,actual),"4K BGR uses exact integer-area path");
    check(cv::norm(expected,actual,cv::NORM_INF)==0,"all thumbnail pixels match baseline AREA");
  }
  for (int value : {0,1,127,128,254,255}) {
    frame.setTo(cv::Scalar::all(value));cv::Mat result;resize.resize(frame,result);
    check(cv::norm(result,cv::Mat(result.size(),result.type(),cv::Scalar::all(value)),cv::NORM_INF)==0,"constant extremes retain rounding");
  }
  cv::Mat fallback,expected;
  check(!resize.resize(base,fallback),"non-4K/grayscale input retains OpenCV fallback");
  cv::resize(base,expected,{320,180},0,0,cv::INTER_AREA);
  check(cv::norm(expected,fallback,cv::NORM_INF)==0,"fallback unchanged");
  rng.fill(frame,cv::RNG::UNIFORM,0,256);
  PhaseCameraMotion original,optimized;original.set_fast_resize(false);optimized.set_parallel_resize(true);
  original.reset(frame);optimized.reset(frame);
  for(int n=1;n<=4;++n) {
    cv::Mat shifted;const cv::Mat transform=(cv::Mat_<double>(2,3)<<1,0,12*n,0,1,-12*n);
    cv::warpAffine(frame,shifted,transform,frame.size(),cv::INTER_NEAREST,cv::BORDER_WRAP);
    auto a=original.update(shifted),b=optimized.update(shifted);
    check(a.valid==b.valid && std::abs(a.x-b.x)<1e-9 && std::abs(a.y-b.y)<1e-9 &&
          std::abs(original.response-optimized.response)<1e-9,"4K registration and confidence preserved");
    check(optimized.fast_resize_used && optimized.resize_ms>0 && optimized.phase_ms>0 &&
          optimized.elapsed_ms>=optimized.resize_ms+optimized.phase_ms,"stage timings cover work");
  }
  optimized.reset(frame);
  check(optimized.resize_ms>0 && optimized.phase_ms==0 && optimized.elapsed_ms>0,
        "reference reset reports preprocessing instead of misleading zero time");
  return failures?1:0;
}
