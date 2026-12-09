#include "corner_capture.hpp"
#include <iostream>
#include <unistd.h>
using nanotrack_adapter::CornerCapture;
int main() {
  const auto root=std::filesystem::temp_directory_path()/("corner-capture-test-"+std::to_string(getpid()));
  std::filesystem::remove_all(root);
  cv::Mat storage(2164,3844,CV_8UC3);cv::RNG rng(17);rng.fill(storage,cv::RNG::UNIFORM,0,256);
  auto rgb=storage(cv::Rect(2,2,3840,2160));const auto original=rgb.clone();
  cv::Mat full(180,320,CV_32F,cv::Scalar(79));
  CornerCapture::Meta m;m.initial=true;m.frame=1;m.time_ms=1000;m.epoch=2;m.valid=true;
  {
    CornerCapture capture;CornerCapture::Limits limits;limits.frames=1;limits.episodes=1;
    capture.configure(root.string(),limits);capture.capture(rgb,full,m);
    // Caller-owned noncontiguous RGB is immediately overwritten; writer must
    // retain the original pixels and never access this memory asynchronously.
    rgb.setTo(cv::Scalar(0,0,0));full.setTo(0);
    m.initial=false;m.frame=2;m.time_ms=1033;capture.capture(rgb,full,m);
    m.initial=true;m.frame=3;capture.capture(rgb,full,m);capture.finish();
  }
  std::ifstream f(root/"e01_s001_f00000001.pgm",std::ios::binary);std::string magic;int w=0,h=0,max=0;
  f>>magic>>w>>h>>max;f.get();cv::Mat image(h,w,CV_8U);f.read((char*)image.data,image.total());
  int fail=0;auto check=[&](bool ok,const char* name){if(!ok){++fail;std::cerr<<name<<'\n';}};
  check(magic=="P5"&&w==960&&h==580&&max==255&&bool(f),"valid complete PGM");
  check(cv::norm(image(cv::Rect(0,40,320,180)),cv::Mat(180,320,CV_8U,cv::Scalar(79)),cv::NORM_INF)==0,"full thumbnail owned");
  for(int c=0;c<4;++c){
    cv::Mat gray,color,small;
    cv::cvtColor(original(cv::Rect((c%2)?3520:0,(c/2)?1980:0,320,180)),gray,cv::COLOR_RGB2GRAY);
    int a=1+c;check(cv::norm(gray,image(cv::Rect((a%3)*320,40+(a/3)*180,320,180)),cv::NORM_INF)==0,"direct corner coordinates/ownership");
    cv::resize(original(cv::Rect((c%2)?2880:0,(c/2)?1620:0,960,540)),color,{320,180},0,0,cv::INTER_AREA);
    cv::cvtColor(color,small,cv::COLOR_RGB2GRAY);a=5+c;
    check(cv::norm(small,image(cv::Rect((a%3)*320,40+(a/3)*180,320,180)),cv::NORM_INF)==0,"resize before gray exactly retained");
  }
  int pgms=0;for(auto& entry:std::filesystem::directory_iterator(root)) if(entry.path().extension()==".pgm") ++pgms;
  check(pgms==1,"frame and episode limits");
  {CornerCapture c;CornerCapture::Limits l;l.bytes=1;c.configure((root/"budget").string(),l);m.frame=4;c.capture(original,full,m);c.finish();}
  check(!std::filesystem::exists(root/"budget/e01_s001_f00000004.pgm"),"byte budget blocks image");
  {CornerCapture c;c.configure((root/"invalid").string());c.capture(cv::Mat(10,10,CV_8UC3),full,m);c.finish();}
  std::filesystem::remove_all(root);
  return fail?1:0;
}
