// Offline only: no RKNN, servo, camera input or device connection.
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <fstream>
#include <sstream>
#include <iostream>
#include <vector>
#include <cmath>
#include <limits>
#include <algorithm>

std::vector<std::string> split(const std::string& line) {
  std::vector<std::string> out;std::stringstream s(line);std::string field;
  while(std::getline(s,field,','))out.push_back(field);return out;
}
cv::Mat pgm(const std::string& path) {
  std::ifstream f(path,std::ios::binary);std::string magic;int w=0,h=0,max=0;
  f>>magic>>w>>h>>max;f.get();
  if(magic!="P5" || w!=960 || h!=580 || max!=255)throw std::runtime_error("invalid mosaic: "+path);
  cv::Mat image(h,w,CV_8U);f.read((char*)image.data,image.total());
  if(!f)throw std::runtime_error("incomplete mosaic: "+path);return image;
}
cv::Mat tile(const cv::Mat& mosaic,int i) {return mosaic(cv::Rect((i%3)*320,40+(i/3)*180,320,180));}
double overlap(double dx,double dy,double w,double h) {
  return std::max(0.,w-std::abs(dx))*std::max(0.,h-std::abs(dy))/(w*h);
}
struct Measurement {double dx,dy,response,texture,ncc;bool gate;};
Measurement measure(const cv::Mat& a,const cv::Mat& b,double expected_x,double expected_y) {
  cv::Mat af,bf,window;a.convertTo(af,CV_32F);b.convertTo(bf,CV_32F);
  cv::createHanningWindow(window,a.size(),CV_32F);double response=0;
  const auto shift=cv::phaseCorrelate(af,bf,window,&response);
  cv::Scalar mean,sd;cv::meanStdDev(b,mean,sd);
  double ncc=std::numeric_limits<double>::quiet_NaN();
  if(std::isfinite(expected_x)&&std::isfinite(expected_y)&&std::abs(expected_x)<a.cols&&std::abs(expected_y)<a.rows) {
    const int dx=std::lround(expected_x),dy=std::lround(expected_y),w=a.cols-std::abs(dx),h=a.rows-std::abs(dy);
    if(w>8&&h>8) {
      cv::Mat x,y;a(cv::Rect(std::max(0,-dx),std::max(0,-dy),w,h)).convertTo(x,CV_32F);
      b(cv::Rect(std::max(0,dx),std::max(0,dy),w,h)).convertTo(y,CV_32F);
      x-=cv::mean(x)[0];y-=cv::mean(y)[0];const double denom=cv::norm(x)*cv::norm(y);
      if(denom>0)ncc=x.dot(y)/denom;
    }
  }
  const bool gate=sd[0]>=1&&std::isfinite(response)&&response>=.15&&std::isfinite(shift.x)&&std::isfinite(shift.y)&&std::hypot(shift.x,shift.y)<=.15*std::hypot(320,180);
  return {shift.x,shift.y,response,sd[0],ncc,gate};
}
int main(int argc,char**argv) try {
  if(argc==2&&std::string(argv[1])=="--self-test") {
    cv::Mat a(180,320,CV_8U);cv::RNG rng(7);rng.fill(a,cv::RNG::UNIFORM,0,255);
    cv::Mat b;cv::Mat transform=(cv::Mat_<double>(2,3)<<1,0,12,0,1,-6);
    cv::warpAffine(a,b,transform,a.size(),cv::INTER_NEAREST,cv::BORDER_CONSTANT);
    auto r=measure(a,b,12,-6);
    if(std::abs(r.dx-12)>.5||std::abs(r.dy+6)>.5||r.ncc<.999||!r.gate) return 1;
    if(std::abs(overlap(120,0,320,180)-.625)>1e-9 || overlap(321,0,320,180)!=0) return 2;
    auto bad=measure(cv::Mat::zeros(a.size(),CV_8U),cv::Mat::zeros(a.size(),CV_8U),0,0);
    return bad.gate?3:0;
  }
  if(argc!=2) {std::cerr<<"usage: analyze_corner_capture RUN/debug/corners > pairs.csv\n";return 2;}
  std::string directory=argv[1];std::ifstream input(directory+"/capture.csv");
  if(!input)throw std::runtime_error("missing capture.csv");
  std::string line;std::getline(input,line);std::vector<std::string> previous;cv::Mat prev;
  std::cout<<"episode,previous_frame,frame,dt_ms,adjacent,full_comparable,corner,crop_width,crop_height,full_dx,full_dy,overlap_from_full,crop_dx,crop_dy,response,texture,current_gate,delta_from_full,ncc_at_full_shift\n";
  const char* names[]={"TL","TR","BL","BR"};
  while(std::getline(input,line)) {
    auto v=split(line);if(v.size()!=16||v[0]!="1")throw std::runtime_error("invalid capture row");
    if(v[15].find('/')!=std::string::npos||v[15].find("..")!=std::string::npos)throw std::runtime_error("invalid image filename");
    auto image=pgm(directory+"/"+v[15]);
    if(!previous.empty()&&v[1]==previous[1]) {
      const auto dt=std::stoll(v[4])-std::stoll(previous[4]);
      bool adjacent=std::stoll(v[2])==std::stoll(previous[2])+1&&std::stoll(v[3])==std::stoll(previous[3])+1&&dt>0&&dt<=200;
      bool comparable=adjacent&&v[7]==previous[7]&&v[8]=="1"&&previous[8]=="1"&&v[5]==previous[5]&&v[6]==previous[6];
      double dx=std::numeric_limits<double>::quiet_NaN(),dy=dx;
      if(comparable){dx=std::stod(v[9])-std::stod(previous[9]);dy=std::stod(v[10])-std::stod(previous[10]);}
      for(int i=1;i<=8;++i) {
        const int scale=i<=4?1:3;const int corner=(i-1)%4;
        auto r=measure(tile(prev,i),tile(image,i),dx/scale,dy/scale);
        double frac=comparable?overlap(dx,dy,320*scale,180*scale):std::numeric_limits<double>::quiet_NaN();
        std::cout<<v[1]<<','<<previous[3]<<','<<v[3]<<','<<dt<<','<<adjacent<<','<<comparable<<','<<names[corner]<<','<<320*scale<<','<<180*scale<<','<<dx<<','<<dy<<','<<frac<<','<<r.dx*scale<<','<<r.dy*scale<<','<<r.response<<','<<r.texture<<','<<r.gate<<','<<std::hypot(r.dx*scale-dx,r.dy*scale-dy)<<','<<r.ncc<<'\n';
      }
    }
    previous=v;prev=image;
  }
  return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
