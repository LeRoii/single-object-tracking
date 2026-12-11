// Host replay only: verifies unchanged thumbnails/registration on a video
// interval upscaled to 4K. This is not native 4K sensor or tracking acceptance.
#include "phase_camera_motion.hpp"
#include <opencv2/videoio.hpp>
#include <iomanip>
#include <iostream>
int main(int argc,char**argv) {
 if(argc!=5) return 2;
 cv::VideoCapture cap(argv[1]);if(!cap.isOpened())return 3;
 cap.set(cv::CAP_PROP_POS_MSEC,std::stod(argv[2])*1000);
 int count=std::stoi(argv[3]);bool upscale=std::stoi(argv[4]);
 nanotrack::PhaseCameraMotion baseline,candidate;baseline.set_fast_resize(false);candidate.set_parallel_resize(true);
 nanotrack::CameraAreaResize resize;resize.set_parallel(true);cv::Mat image;
 std::cout<<"frame,pixel_max_error,valid_equal,shift_error,response_error,baseline_ms,candidate_ms\n";
 for(int n=0;n<count;++n){
  if(!cap.read(image))return 4;
  cv::Mat frame=image(cv::Rect(0,120,2216,1248));
  if(upscale){cv::Mat tmp;cv::resize(frame,tmp,{3840,2160});frame=tmp;}
  cv::Mat a,b;resize.resize(frame,a,false);resize.resize(frame,b,true);
  double pixels=cv::norm(a,b,cv::NORM_INF);
  if(n==0){baseline.reset(frame);candidate.reset(frame);}
  auto x=baseline.update(frame),y=candidate.update(frame);
  double shift=std::hypot(x.x-y.x,x.y-y.y),response=std::abs(baseline.response-candidate.response);
  std::cout<<std::setprecision(12)<<n<<','<<pixels<<','<<(x.valid==y.valid)<<','<<shift<<','<<response<<','<<baseline.elapsed_ms<<','<<candidate.elapsed_ms<<'\n';
  if(pixels!=0 || x.valid!=y.valid || shift>1e-9 || response>1e-9)return 5;
 }
}
