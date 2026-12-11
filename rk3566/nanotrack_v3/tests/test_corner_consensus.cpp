#include "../tools/corner_experiment/consensus.hpp"
#include <iostream>
using namespace corner_experiment;
cv::Mat translate(const cv::Mat& a,double x,double y){cv::Mat b;cv::Mat m=(cv::Mat_<double>(2,3)<<1,0,x,0,1,y);cv::warpAffine(a,b,m,a.size(),cv::INTER_LINEAR,cv::BORDER_CONSTANT);return b;}
int main(){cv::setNumThreads(1);int failures=0;auto check=[&](bool b,const char*s){if(!b){std::cerr<<s<<'\n';++failures;}};
 std::array<cv::Mat,5>a,b;cv::RNG rng(42);
 for(auto&im:a){im.create(180,320,CV_8U);rng.fill(im,cv::RNG::UNIFORM,0,255);}
 auto shifted=[&]{b[0]=translate(a[0],1,-1);for(int i=1;i<5;++i)b[i]=translate(a[i],4,-4);};shifted();
 Consensus two;Config c;c.votes=3;Consensus three(c);
 for(auto*r:{&two,&three}){auto o=r->run(a,b);check(!o.fallback&&o.output.valid&&cv::norm(o.output.d-cv::Point2d(12,-12))<1.,"textured common translation accepted at original scale");}
 auto blank=a;for(int i=1;i<5;++i)blank[i]=cv::Mat(180,320,CV_8U,cv::Scalar(180));auto out=two.run(blank,blank);check(out.fallback&&out.reason==std::string("INSUFFICIENT_TEXTURE"),"smooth corners use full reference");
 cv::Mat edge=cv::Mat::zeros(180,320,CV_8U);edge.colRange(160,320).setTo(255);auto t=texture(edge);check(t.ratio<.05,"single oriented edge is not two-dimensional texture");
 shifted();b[2]=translate(a[2],-20,0);b[3]=translate(a[3],0,20);b[4]=translate(a[4],20,0);out=two.run(a,b);check(out.fallback,"conflicting valid motions fall back");
 auto low=a;low[3]=cv::Mat::zeros(180,320,CV_8U);low[4]=cv::Mat::zeros(180,320,CV_8U);auto lowb=low;lowb[0]=translate(low[0],1,-1);lowb[1]=translate(low[1],4,-4);lowb[2]=translate(low[2],4,-4);
 check(!two.run(low,lowb).fallback&&three.run(low,lowb).fallback,"two versus three independent supports");
 low[0]=cv::Mat::zeros(180,320,CV_8U);lowb=low;lowb[1]=cv::Mat::zeros(180,320,CV_8U);lowb[2]=lowb[1];out=two.run(low,lowb);check(out.fallback&&!out.output.valid,"invalid fallback remains invalid");
 shifted();auto before=a[1].clone();two.run(a,b);check(cv::norm(before,a[1],cv::NORM_INF)==0,"phase window never mutates retained images");
 return failures?1:0;}
