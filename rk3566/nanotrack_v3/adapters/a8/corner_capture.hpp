#pragma once
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <sched.h>

namespace nanotrack_adapter {
// Diagnostic only. Copies borrowed pixels before return; no disk IO or crop
// registration on the callback thread. Three owned slots bound memory/backlog.
class CornerCapture {
 public:
  struct Limits { int episodes=6, frames=180; std::int64_t window_ms=6000;
    std::uint64_t bytes=640ULL*1024*1024; };
  struct Meta { std::uint64_t frame=0, epoch=0; std::int64_t time_ms=0;
    bool initial=false, valid=false; double x=0,y=0,response=0; };
  ~CornerCapture() { finish(); }
  void configure(const std::string& directory, Limits limits) {
    directory_=directory; limits_=limits;
    std::filesystem::create_directories(directory);
    // A unique run directory is mandatory: never overwrite earlier evidence.
    if (std::filesystem::exists(directory+"/capture.csv"))
      throw std::runtime_error("corner capture directory already used");
    csv_.open(directory+"/capture.csv");
    if (!csv_) throw std::runtime_error("cannot open corner capture log");
    csv_ << "schema,episode,sequence,frame,time_ms,width,height,epoch,full_valid,full_x,full_y,full_response,copy_ms,worker_ms,bytes,file\n";
    csv_.flush();
    for(auto& s:slots_) { s.raw.create(1080,1920,CV_8UC3); s.full.create(180,320,CV_8UC1); }
    enabled_=true;
    worker_=std::thread([this]{loop();});
  }
  void configure(const std::string& directory) { configure(directory,Limits{}); }
  void finish() noexcept {
    {std::lock_guard<std::mutex> lock(mutex_);stop_=true;}
    ready_.notify_one();
    if(worker_.joinable()) worker_.join();
  }
  void capture(const cv::Mat& rgb,const cv::Mat& full_gray,const Meta& m) noexcept {
    if(!enabled_ || failed_) return;
    if(m.initial) {++episode_;sequence_=0;start_=m.time_ms;}
    if(episode_==0 || episode_>limits_.episodes || sequence_>=limits_.frames ||
       m.time_ms<start_ || m.time_ms-start_>limits_.window_ms) return;
    const int sequence=++sequence_;
    const auto start=Clock::now(); int index=-1;
    auto report=[&](const char* status,double copy=0.) {
      std::fprintf(stderr,"AI_CORNER schema=1 episode=%d sequence=%d frame=%llu time_ms=%lld status=%s copy_ms=%.3f\n",
        episode_,sequence,(unsigned long long)m.frame,(long long)m.time_ms,status,copy);
    };
    if(rgb.type()!=CV_8UC3 || rgb.cols<1920 || rgb.rows<1080 ||
       full_gray.size()!=cv::Size(320,180)) { report("UNSUPPORTED_INPUT");return; }
    try {
      {std::unique_lock<std::mutex> lock(mutex_,std::try_to_lock);
        if(!lock.owns_lock()) {report("QUEUE_BUSY");return;}
        if(stop_) return;
        if(reserved_bytes_+kFileBytes>limits_.bytes) {report("BYTE_LIMIT");return;}
        for(int i=0;i<3;++i) if(slots_[i].state==0) {index=i;break;}
        if(index<0) {report("QUEUE_FULL");return;}
        slots_[index].state=1;reserved_bytes_+=kFileBytes;
      }
      auto& s=slots_[index];s.meta=m;s.episode=episode_;s.sequence=sequence;s.width=rgb.cols;s.height=rgb.rows;
      for(int c=0;c<4;++c) {
        const cv::Rect from((c%2)?rgb.cols-960:0,(c/2)?rgb.rows-540:0,960,540);
        rgb(from).copyTo(s.raw(cv::Rect((c%2)*960,(c/2)*540,960,540)));
      }
      full_gray.convertTo(s.full,CV_8U);
      s.copy_ms=ms(start);
      {std::lock_guard<std::mutex> lock(mutex_);s.state=2;}
      ready_.notify_one();report("QUEUED",ms(start));
    } catch(...) {
      if(index>=0) {std::lock_guard<std::mutex> lock(mutex_);slots_[index].state=0;}
      failed_=true;report("CAPTURE_ERROR_DISABLED");
    }
  }
  // Public for the fixture test and documented file layout. No overlay inside
  // measurement tiles; a separate 40px header carries the monotonic timestamp.
  static cv::Mat mosaic(const cv::Mat& raw,const cv::Mat& full,int episode,int sequence,const Meta& m) {
    cv::Mat out=cv::Mat::zeros(580,960,CV_8UC1);
    full.copyTo(out(cv::Rect(0,40,320,180)));
    for(int c=0;c<4;++c) {
      auto patch=raw(cv::Rect((c%2)*960,(c/2)*540,960,540));
      cv::Mat direct,small,color;
      cv::cvtColor(patch(cv::Rect((c%2)?640:0,(c/2)?360:0,320,180)),direct,cv::COLOR_RGB2GRAY);
      cv::resize(patch,color,{320,180},0,0,cv::INTER_AREA);
      cv::cvtColor(color,small,cv::COLOR_RGB2GRAY);
      const int a=1+c,b=5+c;
      direct.copyTo(out(cv::Rect((a%3)*320,40+(a/3)*180,320,180)));
      small.copyTo(out(cv::Rect((b%3)*320,40+(b/3)*180,320,180)));
    }
    char text[180];std::snprintf(text,sizeof(text),"ep=%d seq=%d frame=%llu monotonic_ms=%lld",episode,sequence,(unsigned long long)m.frame,(long long)m.time_ms);
    cv::putText(out,text,{4,16},cv::FONT_HERSHEY_SIMPLEX,.45,cv::Scalar(255),1);
    cv::putText(out,"Tiles: full | TL320 | TR320 / BL320 | BR320 | TL960 / TR960 | BL960 | BR960",{4,34},cv::FONT_HERSHEY_SIMPLEX,.40,cv::Scalar(255),1);
    return out;
  }
 private:
  using Clock=std::chrono::steady_clock;
  static double ms(Clock::time_point start) {return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
  static constexpr std::uint64_t kFileBytes=960*580+15; // P5 header below is15 bytes
  struct Slot {cv::Mat raw,full;Meta meta;int episode=0,sequence=0,width=0,height=0,state=0;double copy_ms=0;};
  void loop() noexcept {
    // Only this diagnostic writer; preserve all host/control thread affinities.
#if defined(__aarch64__)
    cpu_set_t set;CPU_ZERO(&set);for(int c=4;c<8;++c)CPU_SET(c,&set);
    const int affinity=sched_setaffinity(0,sizeof(set),&set);
    std::fprintf(stderr,"AI_CORNER_WRITER affinity_result=%d cpu=%d\n",affinity,sched_getcpu());
#endif
    for(;;) {
      int index=-1;
      {std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock,[&]{return stop_ || slots_[0].state==2 || slots_[1].state==2 || slots_[2].state==2;});
        for(int i=0;i<3;++i) if(slots_[i].state==2 && (index<0 || slots_[i].meta.frame<slots_[index].meta.frame)) index=i;
        if(index<0 && stop_) return;
        slots_[index].state=3;
      }
      auto& s=slots_[index];
      if(!failed_) try {
        const auto start=Clock::now();
        auto out=mosaic(s.raw,s.full,s.episode,s.sequence,s.meta);
        char name[100];std::snprintf(name,sizeof(name),"e%02d_s%03d_f%08llu.pgm",s.episode,s.sequence,(unsigned long long)s.meta.frame);
        const auto path=directory_+"/"+name;
        std::ofstream file(path+".tmp",std::ios::binary);
        file << "P5\n960 580\n255\n";
        file.write(reinterpret_cast<const char*>(out.data),out.total());file.close();
        if(!file) throw std::runtime_error("corner image write failed");
        std::filesystem::rename(path+".tmp",path);
        csv_.precision(12);
        csv_<<1<<','<<s.episode<<','<<s.sequence<<','<<s.meta.frame<<','<<s.meta.time_ms<<','<<s.width<<','<<s.height<<','<<s.meta.epoch<<','<<s.meta.valid<<','<<s.meta.x<<','<<s.meta.y<<','<<s.meta.response<<','<<s.copy_ms<<','<<ms(start)<<','<<kFileBytes<<','<<name<<'\n';csv_.flush();
        if(!csv_) throw std::runtime_error("corner CSV write failed");
      } catch(const std::exception& e) {failed_=true;std::fprintf(stderr,"AI_CORNER_WRITER disabled error=%s\n",e.what());}
        catch(...) {failed_=true;std::fprintf(stderr,"AI_CORNER_WRITER disabled unknown_error\n");}
      {std::lock_guard<std::mutex> lock(mutex_);s.state=0;}
    }
  }
  std::array<Slot,3> slots_;
  Limits limits_;std::string directory_;std::ofstream csv_;std::thread worker_;
  std::mutex mutex_;std::condition_variable ready_;
  bool enabled_=false,stop_=false;std::atomic<bool> failed_{false};
  int episode_=0,sequence_=0;std::int64_t start_=0;std::uint64_t reserved_bytes_=0;
};
} // namespace nanotrack_adapter
