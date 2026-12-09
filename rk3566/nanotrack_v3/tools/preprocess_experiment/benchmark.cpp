#include "fused.hpp"
#include "camera_input.hpp"
#include <fstream>
#include <iostream>
#include <iomanip>
#include <chrono>
#include <cstdlib>
using Clock=std::chrono::steady_clock;
double ms(Clock::time_point a) {return std::chrono::duration<double,std::milli>(Clock::now()-a).count();}
void exact(const cv::Mat& a,const cv::Mat& b,const char* why) {
  if(a.size()!=b.size() || a.type()!=b.type() || cv::norm(a,b,cv::NORM_INF)!=0) throw std::runtime_error(why);
}
struct Case {
  explicit Case(int k,bool tiled):kind(k),fused(std::max(1,k-1),tiled) {
    camera.configure(true,200,true,true);phase.set_input_rgb(true);
  }
  void run(const cv::Mat& rgb,int frame) {
    const auto start=Clock::now();color_ms=pre_ms=0;
    if(kind<2) {
      camera.prepare_rgb(rgb,frame*33,frame==0);
      auto color=[&]{auto t=Clock::now();cv::cvtColor(rgb,bgr,cv::COLOR_RGB2BGR);color_ms=ms(t);};
      if(kind==1) worker.submit(color);else color();
      result=*camera.finish_rgb();if(kind==1) worker.wait();
      response=camera.response();phase_ms=camera.phase_ms();resize_ms=camera.resize_ms();
      gray=camera.diagnostic_gray();camera_ms=camera.elapsed_ms();
      if(camera.worker_affinity_error() || (kind==1 && worker.affinity_error()))
        throw std::runtime_error("affinity failed");
    } else {
      auto t=Clock::now();fused.run(rgb,bgr,small);pre_ms=ms(t);
      worker.run([&]{if(frame==0) {phase.reset(small);result=phase.reference();}
                    else result=phase.update(small);});
      result.x*=12;result.y*=12;response=phase.response;
      gray=phase.diagnostic_gray();phase_ms=phase.phase_ms;resize_ms=phase.resize_ms;
      camera_ms=phase.elapsed_ms;
      if(!fused.affinities_ok() || worker.affinity_error()) throw std::runtime_error("affinity failed");
    }
    total_ms=ms(start);
  }
  int kind;preprocess_experiment::Fused fused;
  nanotrack_adapter::CameraInput camera;nanotrack::PhaseCameraMotion phase;
  nanotrack::SynchronousCameraWorker worker;
  nanotrack::CameraTranslation result;
  cv::Mat bgr,small,gray;
  double total_ms=0,color_ms=0,pre_ms=0,phase_ms=0,resize_ms=0,camera_ms=0,response=0;
};
int main(int argc,char** argv) {try {
  if(argc<2) throw std::runtime_error("usage: benchmark fixture.ppm [frames=60] [rounds=3] [cvthreads=8] [kernel=streamed|tiled]");
  int frames=argc>2?std::stoi(argv[2]):60, rounds=argc>3?std::stoi(argv[3]):3,threads=argc>4?std::stoi(argv[4]):8;
  if(frames<10 || rounds<1 || threads<1) throw std::runtime_error("invalid count");
  std::string kernel=argc>5?argv[5]:"streamed";
  if(kernel!="streamed" && kernel!="tiled")throw std::runtime_error("invalid kernel");
  cv::setNumThreads(threads);
  std::ifstream in(argv[1],std::ios::binary);std::string magic;int w,h,max;
  in>>magic>>w>>h>>max;in.get();
  if(!in || magic!="P6" || w!=3840 || h!=2160 || max!=255) throw std::runtime_error("expected 4K P6");
  cv::Mat stored(h,w,CV_8UC3);in.read(reinterpret_cast<char*>(stored.data),stored.total()*3);
  if(!in) throw std::runtime_error("truncated PPM");
  // Historical fixture P6 payload is BGR bytes; convert to the RGB host input.
  cv::Mat source;cv::cvtColor(stored,source,cv::COLOR_BGR2RGB);
  cv::Mat warm;cv::resize(source,warm,{320,180},0,0,cv::INTER_AREA);
  cpu_set_t original;sched_getaffinity(0,sizeof(original),&original);
#if defined(__aarch64__)
  cpu_set_t little;CPU_ZERO(&little);CPU_SET(2,&little);
  if(sched_setaffinity(0,sizeof(little),&little)) throw std::runtime_error("caller CPU2 pin failed");
#endif
  cpu_set_t caller_mask;sched_getaffinity(0,sizeof(caller_mask),&caller_mask);
  std::cerr<<"opencv="<<CV_VERSION<<" cv_threads="<<cv::getNumThreads()<<" caller_cpu="<<sched_getcpu()
           <<" kernel="<<kernel<<" fixture=BGR_P6_to_RGB workers_mask=4..7 warmup_frames=6 phase_full_frame=320x180\n";
  std::cout<<"round,frame,case,order,total_ms,color_ms,fused_ms,camera_ms,resize_ms,phase_ms,x,y,response,valid,epoch,pixel_diff\n";
  std::cout<<std::setprecision(12);
  for(int round=0;round<rounds;++round) {
    std::vector<std::unique_ptr<Case>> cases;for(int k=0;k<6;++k)cases.emplace_back(new Case(k,kernel=="tiled"));
    for(int frame=0;frame<frames+6;++frame) {
      // Synthetic translated sequence of the approved real frame, not recorded motion.
      // Include zero, positive/negative and larger displacements; all generation is untimed.
      double dx=36*std::sin(frame*.19),dy=24*std::cos(frame*.23);
      cv::Mat rgb,affine=(cv::Mat_<double>(2,3)<<1,0,dx,0,1,dy);
      cv::warpAffine(source,rgb,affine,source.size(),cv::INTER_NEAREST,cv::BORDER_REFLECT_101);
      int order[6];for(int j=0;j<6;++j){int k=(j+frame+round)%6;order[k]=j;cases[k]->run(rgb,frame);}
      cpu_set_t after;sched_getaffinity(0,sizeof(after),&after);
      if(!CPU_EQUAL(&caller_mask,&after))throw std::runtime_error("caller affinity changed");
      if(frame==0) {
        std::cerr<<"round="<<round<<" baseline_camera_cpu="<<cases[0]->camera.worker_cpu()
          <<" moved_color_cpu="<<cases[1]->worker.cpu();
        for(int k=2;k<6;++k) { std::cerr<<" fused"<<k-1<<"_cpus=";
          for(int j=0;j<k-1;++j)std::cerr<<cases[k]->fused.cpu(j)<<':' ; }
        std::cerr<<'\n';
      }
      cv::Mat eb,es,eg,ef;
      cv::cvtColor(rgb,eb,cv::COLOR_RGB2BGR);cv::resize(rgb,es,{320,180},0,0,cv::INTER_AREA);
      cv::cvtColor(es,eg,cv::COLOR_RGB2GRAY);eg.convertTo(ef,CV_32F);
      auto& base=*cases[0];
      for(int k=0;k<6;++k) {
        auto& c=*cases[k];exact(c.bgr,eb,"BGR pixels");exact(c.gray,ef,"gray pixels");
        if(k>=2)exact(c.small,es,"RGB AREA pixels");
        if(c.result.valid!=base.result.valid || c.result.epoch!=base.result.epoch ||
           std::abs(c.result.x-base.result.x)>1e-8 || std::abs(c.result.y-base.result.y)>1e-8 ||
           std::abs(c.response-base.response)>1e-10) throw std::runtime_error("registration mismatch");
        if(frame>=6)std::cout<<round<<','<<frame<<','<<k<<','<<order[k]<<','<<c.total_ms<<','<<c.color_ms
          <<','<<c.pre_ms<<','<<c.camera_ms<<','<<c.resize_ms<<','<<c.phase_ms<<','<<c.result.x<<','<<c.result.y
          <<','<<c.response<<','<<c.result.valid<<','<<c.result.epoch<<",0\n";
      }
    }
  }
  sched_setaffinity(0,sizeof(original),&original);
  std::cerr<<"PASS full BGR / thumbnail / gray byte equality and registration <=1e-8px for every frame\n";
  return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}}
