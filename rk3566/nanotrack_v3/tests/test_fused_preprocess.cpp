#include "../tools/preprocess_experiment/fused.hpp"
#include "camera_area_resize.hpp"
#include <iostream>
#include <stdexcept>
using preprocess_experiment::Fused;
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
void equal(const cv::Mat& a,const cv::Mat& b,const char* why) {
  require(a.size()==b.size() && a.type()==b.type() && cv::norm(a,b,cv::NORM_INF)==0,why);
}
int main() { try {
  cpu_set_t before,after;sched_getaffinity(0,sizeof(before),&before);
  cv::Mat backing(2164,3848,CV_8UC3),rgb=backing(cv::Rect(3,2,3840,2160));
  cv::RNG rng(7351);rng.fill(backing,cv::RNG::UNIFORM,0,256);
  for(int pattern=0;pattern<5;++pattern) {
    if(pattern==1) rgb.setTo(cv::Scalar(0,255,173));
    if(pattern==2) rgb.setTo(cv::Scalar(255,255,255));
    if(pattern==3) rgb.setTo(cv::Scalar(0,0,0));
    if(pattern==4) { // Exercise every possible 12x12 sum, including rounding ties.
      for(int y=0;y<2160;++y) for(int x=0;x<3840;++x) for(int c=0;c<3;++c) {
        int sum=((y/12*320+x/12)+c*12347)%36721;
        rgb.ptr<unsigned char>(y)[x*3+c]=sum/144+((y%12*12+x%12)<sum%144);
      }
    }
    auto saved=backing.clone();cv::Mat expected,small,oldsmall,gray;
    cv::cvtColor(rgb,expected,cv::COLOR_RGB2BGR);cv::resize(rgb,small,{320,180},0,0,cv::INTER_AREA);
    nanotrack::CameraAreaResize old;old.set_parallel(true);old.resize(rgb,oldsmall);
    equal(small,oldsmall,"current AREA != OpenCV");cv::cvtColor(small,gray,cv::COLOR_RGB2GRAY);
    for(int kernel=0;kernel<2;++kernel) for(int n=1;n<=4;++n) {
      Fused f(n,kernel==1);cv::Mat got,thumb,g;
      require(f.run(rgb,got,thumb),"not specialized");
      equal(got,expected,"BGR mismatch");equal(thumb,small,"AREA mismatch");
      cv::cvtColor(thumb,g,cv::COLOR_RGB2GRAY);equal(g,gray,"gray mismatch");
      equal(backing,saved,"modified input/padding");require(f.affinities_ok(),"worker affinity failed");
      f.run(rgb,got,thumb);equal(got,expected,"reuse mismatch");
    }
  }
  Fused f(2);cv::Mat odd(67,101,CV_8UC3);rng.fill(odd,cv::RNG::UNIFORM,0,256);
  cv::Mat b,s,eb,es;require(!f.run(odd,b,s),"fallback expected");
  cv::cvtColor(odd,eb,cv::COLOR_RGB2BGR);cv::resize(odd,es,{320,180},0,0,cv::INTER_AREA);
  equal(b,eb,"fallback BGR");equal(s,es,"fallback AREA");
  bool rejected=false;try {f.run(odd,odd,s);} catch(const std::invalid_argument&){rejected=true;}
  require(rejected,"alias not rejected");
  sched_getaffinity(0,sizeof(after),&after);require(CPU_EQUAL(&before,&after),"caller affinity changed");
  std::cout<<"PASS kernels=streamed,tiled patterns=5 workers=1..4 all_sums=0..36720 strided/reuse/fallback/alias/input/affinity exact\n";
  return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; } }
