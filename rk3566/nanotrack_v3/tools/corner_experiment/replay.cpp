#include "consensus.hpp"
#include <fstream>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <stdexcept>
#include <sched.h>

std::vector<std::string> split(const std::string& s) {std::stringstream in(s);std::string v;std::vector<std::string> out;while(std::getline(in,v,','))out.push_back(v);return out;}
cv::Mat read(const std::string& path) {
  std::ifstream f(path,std::ios::binary);std::string magic;int w=0,h=0,max=0;f>>magic>>w>>h>>max;f.get();
  if(magic!="P5"||w!=960||h!=580||max!=255)throw std::runtime_error("invalid mosaic "+path);
  cv::Mat im(h,w,CV_8U);f.read((char*)im.data,im.total());if(!f)throw std::runtime_error("truncated mosaic");return im;
}
std::array<cv::Mat,5> tiles(const cv::Mat& image) {std::array<cv::Mat,5> out;
 for(int c=0;c<5;++c){const int i=c==0?0:c+4;out[c]=image(cv::Rect((i%3)*320,40+(i/3)*180,320,180)).clone();}return out;}
struct Frame {std::vector<std::string> row;std::array<cv::Mat,5> tile;};
int main(int argc,char**argv)try {
 if(argc<2){std::cerr<<"replay DIRECTORY [passes=3] [threads=1] [cpu=-1]\n";return 2;}
 const int passes=argc>2?std::stoi(argv[2]):3,threads=argc>3?std::stoi(argv[3]):1,cpu=argc>4?std::stoi(argv[4]):-1;
 if(passes<1||threads<1||cpu>=CPU_SETSIZE)throw std::runtime_error("invalid profiling options");
 cv::setNumThreads(threads);
 // Warm OpenCV pool before setting this independent probe's calling affinity.
 cv::Mat warm(1000,1000,CV_8UC3),resized;cv::resize(warm,resized,{320,180});
 if(cpu>=0){cpu_set_t set;CPU_ZERO(&set);CPU_SET(cpu,&set);if(sched_setaffinity(0,sizeof(set),&set))throw std::runtime_error("cannot pin benchmark CPU");}
 std::string directory=argv[1],line;std::ifstream in(directory+"/capture.csv");if(!in)throw std::runtime_error("missing capture CSV");
 std::getline(in,line);std::vector<Frame> frames;
 while(std::getline(in,line)){auto row=split(line);if(row.size()!=16||row[0]!="1"||row[15].find('/')!=std::string::npos||row[15].find("..")!=std::string::npos)throw std::runtime_error("bad row");frames.push_back({row,tiles(read(directory+"/"+row[15]))});}
 corner_experiment::Config config;corner_experiment::Consensus two(config);config.votes=3;corner_experiment::Consensus three(config);
 for(int i=0;i<10 && i<int(frames.size());++i){two.run(frames[i].tile,frames[i].tile);three.run(frames[i].tile,frames[i].tile);}
 std::cerr<<"frames="<<frames.size()<<" passes="<<passes<<" cv_threads="<<cv::getNumThreads()<<" cpu="<<sched_getcpu()<<" timing=resident_gray_tiles_only; no_disk_no_4k_crop_resize\n";
 std::cout<<"pass,episode,prev_frame,frame,dt_ms,policy,reference_comparable,reference_valid,reference_dx,reference_dy,reference_response,reference_ms,fallback,output_valid,output_dx,output_dy,texture_mask,attempted,valid_mask,support_mask,reason,texture_ms,crop_ms,fallback_ms,total_ms,delta_reference,logged_dx,logged_dy";
 for(int c=0;c<4;++c)std::cout<<",t"<<c<<"_eig,t"<<c<<"_ratio,t"<<c<<"_dx,t"<<c<<"_dy,t"<<c<<"_response,t"<<c<<"_ncc";
 std::cout<<'\n'<<std::setprecision(12);
 for(int pass=0;pass<passes;++pass)for(size_t i=1;i<frames.size();++i){
  const auto&a=frames[i-1];const auto&b=frames[i];const auto dt=std::stoll(b.row[4])-std::stoll(a.row[4]);
  if(a.row[1]!=b.row[1]||std::stoll(b.row[2])!=std::stoll(a.row[2])+1||std::stoll(b.row[3])!=std::stoll(a.row[3])+1||dt<=0||dt>200||a.row[5]!=b.row[5]||a.row[6]!=b.row[6])continue;
  // full() and candidates all operate independently. Alternate evaluation
  // order per pass/frame to reduce cache-order bias. Reference never gates crops.
  corner_experiment::Shift ref;double ref_ms;corner_experiment::Result results[2];
  auto baseline=[&]{auto t=corner_experiment::Clock::now();ref=corner_experiment::full(a.tile[0],b.tile[0],two.window());ref_ms=corner_experiment::elapsed(t);};
  if((pass+i)%2)baseline();
  if((pass+i)%2){results[0]=two.run(a.tile,b.tile);results[1]=three.run(a.tile,b.tile);}else{results[1]=three.run(a.tile,b.tile);results[0]=two.run(a.tile,b.tile);baseline();}
  const bool comparable=a.row[7]==b.row[7]&&a.row[8]=="1"&&b.row[8]=="1";
  const double nan=std::numeric_limits<double>::quiet_NaN();
  for(int policy=0;policy<2;++policy){const auto&r=results[policy];std::cout<<pass<<','<<b.row[1]<<','<<a.row[3]<<','<<b.row[3]<<','<<dt<<','<<policy+2<<','<<comparable<<','<<ref.valid<<','<<ref.d.x<<','<<ref.d.y<<','<<ref.response<<','<<ref_ms<<','<<r.fallback<<','<<r.output.valid<<','<<r.output.d.x<<','<<r.output.d.y<<','<<r.texture_mask<<','<<r.attempted<<','<<r.valid_mask<<','<<r.support_mask<<','<<r.reason<<','<<r.texture_ms<<','<<r.crop_ms<<','<<r.fallback_ms<<','<<r.total_ms<<','<<(ref.valid&&r.output.valid?cv::norm(ref.d-r.output.d):nan)<<','<<(comparable?std::stod(b.row[9])-std::stod(a.row[9]):nan)<<','<<(comparable?std::stod(b.row[10])-std::stod(a.row[10]):nan);
    for(int c=0;c<4;++c) {
      std::cout<<','<<r.textures[c].minimum<<','<<r.textures[c].ratio<<','<<r.shifts[c].d.x<<','<<r.shifts[c].d.y<<','<<r.shifts[c].response<<','<<r.shifts[c].correlation;
    }
    std::cout<<'\n';
  }
 }
 return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
