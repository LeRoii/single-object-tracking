#pragma once
// Offline experiment only. Input consists of saved320x180 grayscale tiles:
// tile0 is full-frame /12, tiles1..4 are fixed960x540 corners /3.
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

namespace corner_experiment {
using Clock=std::chrono::steady_clock;
inline double elapsed(Clock::time_point t) {return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
struct Config {
  double min_eigen=4., min_ratio=.05, min_response=.25, min_ncc=.85;
  double consensus_px=12., min_overlap=.45;
  int votes=2; // compare2-of-up-to3 versus strict3; no reference-based tuning
};
struct Texture {double minimum=0,ratio=0;};
inline Texture texture(const cv::Mat& input) {
  cv::Mat small,gx,gy;cv::resize(input,small,{80,45},0,0,cv::INTER_AREA);
  cv::Sobel(small,gx,CV_32F,1,0,3,1./8);cv::Sobel(small,gy,CV_32F,0,1,3,1./8);
  const double a=cv::mean(gx.mul(gx))[0],b=cv::mean(gy.mul(gy))[0],c=cv::mean(gx.mul(gy))[0];
  const double discriminant=std::hypot(a-b,2*c);
  const double lo=std::max(0.,(a+b-discriminant)*.5),hi=(a+b+discriminant)*.5;
  return {lo,lo/(hi+1e-9)};
}
inline double ncc(const cv::Mat& a,const cv::Mat& b,const cv::Point2d& d) {
  if(!std::isfinite(d.x)||!std::isfinite(d.y)||std::abs(d.x)>=a.cols-8||std::abs(d.y)>=a.rows-8)return -1.;
  const int dx=std::lround(d.x),dy=std::lround(d.y),w=a.cols-std::abs(dx),h=a.rows-std::abs(dy);
  cv::Mat x,y;a(cv::Rect(std::max(0,-dx),std::max(0,-dy),w,h)).convertTo(x,CV_32F);
  b(cv::Rect(std::max(0,dx),std::max(0,dy),w,h)).convertTo(y,CV_32F);
  x-=cv::mean(x)[0];y-=cv::mean(y)[0];const double norm=cv::norm(x)*cv::norm(y);
  return norm>0?x.dot(y)/norm:-1.;
}
struct Shift {cv::Point2d d;double response=0,correlation=-1;bool valid=false;};
inline Shift phase(const cv::Mat& a,const cv::Mat& b,const cv::Mat& window) {
  cv::Mat x,y;a.convertTo(x,CV_32F);b.convertTo(y,CV_32F);Shift s;
  s.d=cv::phaseCorrelate(x,y,window,&s.response);return s;
}
inline Shift full(const cv::Mat& a,const cv::Mat& b,const cv::Mat& window) {
  auto s=phase(a,b,window);cv::Scalar mean,sd;cv::meanStdDev(b,mean,sd);
  s.valid=sd[0]>=1 && std::isfinite(s.response)&&s.response>=.15&&std::isfinite(s.d.x)&&std::isfinite(s.d.y)&&std::hypot(s.d.x,s.d.y)<=.15*std::hypot(320,180);
  s.d*=12.;return s;
}
struct Result {
  Shift output;bool fallback=true;int texture_mask=0,attempted=0,valid_mask=0,support_mask=0;
  const char* reason="INSUFFICIENT_TEXTURE";
  double texture_ms=0,crop_ms=0,fallback_ms=0,total_ms=0;
  std::array<Texture,4> textures{};std::array<Shift,4> shifts{};
};
class Consensus {
 public:
  explicit Consensus(Config config={}):config_(config) {cv::createHanningWindow(window_,{320,180},CV_32F);}
  Result run(const std::array<cv::Mat,5>& a,const std::array<cv::Mat,5>& b) const {
    const auto start=Clock::now();Result r;std::vector<int> order;
    for(int c=0;c<4;++c) {
      const auto old=texture(a[c+1]),now=texture(b[c+1]);
      r.textures[c]={std::min(old.minimum,now.minimum),std::min(old.ratio,now.ratio)};
      if(r.textures[c].minimum>=config_.min_eigen && r.textures[c].ratio>=config_.min_ratio) {order.push_back(c);r.texture_mask|=1<<c;}
    }
    std::stable_sort(order.begin(),order.end(),[&](int i,int j){return r.textures[i].minimum>r.textures[j].minimum;});
    r.texture_ms=elapsed(start);
    const auto crop_start=Clock::now();std::vector<int> valid;
    if(order.size()>=size_t(config_.votes)) {
      r.reason="NO_CONSENSUS";
      for(size_t k=0;k<std::min(size_t(3),order.size());++k) {
        const int c=order[k];++r.attempted;auto s=phase(a[c+1],b[c+1],window_);
        const double overlap=std::max(0.,320.-std::abs(s.d.x))*std::max(0.,180.-std::abs(s.d.y))/(320.*180.);
        // Independent of the full-frame answer. Limit periodic ambiguity and
        // require actual aligned shared texture, not just a correlation peak.
        s.valid=std::isfinite(s.response)&&s.response>=config_.min_response&&std::isfinite(s.d.x)&&std::isfinite(s.d.y)&&std::abs(s.d.x)<.45*320&&std::abs(s.d.y)<.45*180&&overlap>=config_.min_overlap;
        if(s.valid){s.correlation=ncc(a[c+1],b[c+1],s.d);s.valid=s.correlation>=config_.min_ncc;}
        s.d*=3.;r.shifts[c]=s;
        if(s.valid){valid.push_back(c);r.valid_mask|=1<<c;}
        if(valid.size()>=size_t(config_.votes)) {
          // Strict clique, not transitive chaining. Any already-seen valid
          // disagreement rejects the vote instead of silently choosing a pair.
          bool agree=true;
          for(int i:valid)for(int j:valid)if(cv::norm(r.shifts[i].d-r.shifts[j].d)>config_.consensus_px)agree=false;
          if(agree) {
            r.output.valid=true;r.output.response=1.;
            for(int i:valid){r.output.d+=r.shifts[i].d;r.support_mask|=1<<i;r.output.response=std::min(r.output.response,r.shifts[i].response);}
            r.output.d*=1./valid.size();r.fallback=false;r.reason="CORNER_CONSENSUS";break;
          }
        }
      }
    }
    r.crop_ms=elapsed(crop_start);
    if(r.fallback){const auto t=Clock::now();r.output=full(a[0],b[0],window_);r.fallback_ms=elapsed(t);}
    r.total_ms=elapsed(start);return r;
  }
  const cv::Mat& window() const{return window_;}
 private: Config config_;cv::Mat window_;
};
} // namespace corner_experiment
