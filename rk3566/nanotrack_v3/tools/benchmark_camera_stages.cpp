// Isolated camera benchmark; never opens camera/serial devices or runs a tracker.
// Input is a BGR PPM image or deterministic synthetic 4K texture. Input loading
// and synthetic shifts are outside the measured region. Baseline and optimized
// paths alternate order; CSV contains both stage timing and registration output.
#include "phase_camera_motion.hpp"
#include "camera_input.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sched.h>
#include <string>

int main(int argc, char** argv) {
  if (argc > 1) cv::setNumThreads(std::stoi(argv[1]));
  cv::Mat base;
  if (argc > 2) {
    std::ifstream in(argv[2], std::ios::binary);
    std::string magic; int w, h, max;
    in >> magic >> w >> h >> max; in.get();
    if (!in || magic != "P6" || w <= 0 || h <= 0 || max != 255) return 2;
    base.create(h, w, CV_8UC3);
    in.read(reinterpret_cast<char*>(base.data), base.total() * 3);
    if (!in) return 3;
  } else {
    base.create(2160,3840,CV_8UC3);
    cv::RNG rng(123);rng.fill(base,cv::RNG::UNIFORM,0,255);
  }
  std::cerr << "opencv=" << CV_VERSION << " threads=" << cv::getNumThreads()
            << " cpu=" << sched_getcpu() << " input=" << base.cols << 'x' << base.rows << '\n';
  nanotrack::PhaseCameraMotion camera[2];
  camera[0].set_fast_resize(false);camera[1].set_fast_resize(true);
  camera[0].reset(base);camera[1].reset(base);
  nanotrack_adapter::CameraInput worker;worker.configure(true,200,true,true);worker.begin(base,0);
  nanotrack_adapter::CameraInput overlap;overlap.configure(true,200,true,true);overlap.begin(base,0);
  cv::Mat rgb,restored,warm;
  // Match the app: its OpenCV pool is created before the callback thread is pinned.
  cv::cvtColor(base,warm,cv::COLOR_BGR2RGB);
  if(argc>3) { cpu_set_t cpus;CPU_ZERO(&cpus);CPU_SET(std::stoi(argv[3]),&cpus);
    if(sched_setaffinity(0,sizeof(cpus),&cpus)!=0)return 6; }
  cpu_set_t before; sched_getaffinity(0,sizeof(before),&before);
  nanotrack::CameraAreaResize resize;
  std::cout << "frame,mode,cpu,resize_ms,gray_ms,prepare_ms,phase_ms,total_ms,response,dx,dy,valid,pixel_max_error\n";
  for (int i=0;i<45;++i) {
    cv::Mat frame;
    const cv::Mat transform=(cv::Mat_<double>(2,3)<<1,0,12*(i%7),0,1,12*(i%5));
    cv::warpAffine(base,frame,transform,base.size(),cv::INTER_NEAREST,cv::BORDER_WRAP);
    cv::Mat a,b;resize.resize(frame,a,false);resize.resize(frame,b,true);
    double difference=cv::norm(a,b,cv::NORM_INF);
    for (int j=0;j<2;++j) {
      int m=(i+j)%2;auto result=camera[m].update(frame);const auto& c=camera[m];
      std::cout << std::setprecision(12) << i << ',' << m << ',' << sched_getcpu() << ','
                << c.resize_ms << ',' << c.gray_ms << ',' << c.prepare_ms << ',' << c.phase_ms << ','
                << c.elapsed_ms << ',' << c.response << ',' << result.x << ',' << result.y << ','
                << result.valid << ',' << difference << '\n';
    }
    auto result=worker.update(frame,(i+1)*33);
    std::cout << i << ",2," << worker.worker_cpu() << ',' << worker.resize_ms() << ','
              << worker.gray_ms() << ',' << worker.prepare_ms() << ',' << worker.phase_ms() << ','
              << worker.dispatch_ms() << ',' << worker.response() << ',' << result->x << ','
              << result->y << ',' << result->valid << ',' << difference << '\n';
    cv::cvtColor(frame,rgb,cv::COLOR_BGR2RGB);
    overlap.prepare_rgb(rgb,(i+1)*33,false);
    cv::cvtColor(rgb,restored,cv::COLOR_RGB2BGR);
    auto ov=overlap.finish_rgb();
    std::cout << i << ",3," << overlap.worker_cpu() << ',' << overlap.resize_ms() << ','
              << overlap.gray_ms() << ',' << overlap.prepare_ms() << ',' << overlap.phase_ms() << ','
              << overlap.dispatch_ms() << ',' << overlap.response() << ',' << ov->x << ','
              << ov->y << ',' << ov->valid << ',' << difference << '\n';
    cpu_set_t after;sched_getaffinity(0,sizeof(after),&after);
    if (!CPU_EQUAL(&before,&after) || worker.worker_affinity_error()!=0) return 5;
    if (difference != 0) return 4;
  }
}
