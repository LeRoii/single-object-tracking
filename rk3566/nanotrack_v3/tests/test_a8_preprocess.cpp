#include "frame_preprocessor.hpp"
#include <iostream>
#include <stdexcept>
using nanotrack_adapter::CameraInput;
using nanotrack_adapter::FramePreprocessor;
void require(bool b,const char* why){if(!b)throw std::runtime_error(why);}
void exact(const cv::Mat& a,const cv::Mat& b){require(a.size()==b.size()&&a.type()==b.type()&&cv::norm(a,b,cv::NORM_INF)==0,"pixels differ");}
int main(){try{
  cv::setNumThreads(1);
  cv::Mat small(180,320,CV_8UC3),base;cv::RNG rng(3524);rng.fill(small,cv::RNG::UNIFORM,0,256);
  cv::resize(small,base,{3840,2160},0,0,cv::INTER_NEAREST);
  CameraInput a,b;a.configure(true,200);b.configure(true,200);
  FramePreprocessor old,fused;cv::Mat ba,bb;
  cpu_set_t before,after;sched_getaffinity(0,sizeof(before),&before);
  const std::int64_t times[]={0,33,66,300,300,299,330,363,396,429,462,495};
  for(int n=0;n<12;++n){
    cv::Mat rgb;
    cv::Mat transform=(cv::Mat_<double>(2,3)<<1,0,n*12,0,1,-n*12);
    cv::warpAffine(base,rgb,transform,base.size(),cv::INTER_NEAREST,cv::BORDER_WRAP);
    if(n==7){a.clear();b.clear();}
    if(n==8)rgb.setTo(cv::Scalar::all(0));
    if(n==10)cv::resize(rgb,rgb,{1920,1080},0,0,cv::INTER_AREA);
    bool init=n==0||n==9;
    // Also switch from precomputed to original and back within one epoch.
    bool enable=n!=5;
    auto sa=old.run(a,rgb,ba,times[n],init,false,true,true);
    auto sb=fused.run(b,rgb,bb,times[n],init,enable,true,true);
    exact(ba,bb);exact(a.diagnostic_gray(),b.diagnostic_gray());
    require(sa->valid==sb->valid&&sa->epoch==sb->epoch,"validity/epoch differ");
    require(std::abs(sa->x-sb->x)<1e-9&&std::abs(sa->y-sb->y)<1e-9&&a.response()==b.response(),"motion differs");
    require(std::string(a.reason())==b.reason(),"continuity reason differs");
    require(fused.fused_used()==(enable&&n!=10),"selection wrong");
    require(!fused.affinity_error(),"affinity failed");
    if(n==1)require(std::abs(sb->x-12)<.6&&std::abs(sb->y+12)<.6,"motion not in 4K pixel units");
  }
  // Disable prerequisites individually: preserve original behavior and BGR bytes.
  for(int mode=0;mode<3;++mode){
    b.configure(mode!=0,200,true,mode!=1);
    auto sample=fused.run(b,base,bb,600,true,true,true,mode!=2);
    require(!fused.fused_used(),"disabled prerequisite did not fall back");
    if(mode==0)require(!sample,"disabled camera returned motion");
    cv::Mat expected;cv::cvtColor(base,expected,cv::COLOR_RGB2BGR);exact(bb,expected);
  }
  // Old pending input must be drained even if color conversion throws.
  b.configure(true,200);bool threw=false;
  try{fused.run(b,cv::Mat{},bb,700,false,true,true,true);}catch(const cv::Exception&){threw=true;}
  require(threw&&std::string(b.reason())=="CLEARED","exception failed to clear continuity");
  require(!fused.run(b,base,bb,733,false,true,true,true)->valid,"exception preserved stale reference");
  require(fused.run(b,base,bb,766,false,true,true,true)->valid,"retry failed");
  sched_getaffinity(0,sizeof(after),&after);require(CPU_EQUAL(&before,&after),"caller affinity changed");
  std::cout<<"PASS A8 fused/original pixels, motion, epoch, gap, cancel, retry, mode switches, resolution, disable gates\n";
  return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
