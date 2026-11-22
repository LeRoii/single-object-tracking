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
  return failures?1:0;
}
