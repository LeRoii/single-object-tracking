#include "detector_track_identity.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

using namespace nanotrack;

namespace {
void check(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}
BBox target(int frame) { return {float(40+frame),30,20,20}; }
BBox other(int frame) { return {float(90+frame),30,20,20}; }
DetectorBatch batch(int frame) {
  DetectorBatch b;
  b.source_frame_id=frame;
  b.source_timestamp_ms=frame*100/3;
  b.candidates={{target(frame),.8F,2},{other(frame),.9F,2}};
  return b;
}
DetectorTrackIdentity established(bool observed=true) {
  DetectorTrackIdentity identity;
  identity.reset({240,120},2);
  for (int f:{0,3,6}) {
    if (observed) identity.observe_accepted(f,f*100/3,target(f));
    check(identity.ingest(batch(f),f*100/3+100),"delayed source observations must associate");
  }
  identity.begin_search(240);
  return identity;
}
}  // namespace

int main() {
  try {
    auto identity=established();
    check(identity.should_request(240),"recognized target requests identity evidence");
    identity.mark_requested(240);
    check(!identity.should_request(439) && identity.should_request(440),
          "identity requests are bounded to five per second independently of display");
    check(identity.foreign_count()==1,"one established non-target identity");
    check(identity.foreign_track(other(7),240).has_value(),"moving known neighbor excluded");
    check(!identity.foreign_track(target(7),240),"target cannot become foreign");
    check(!identity.foreign_track(other(12),400),"stale prediction cannot veto");
    check(!identity.ingest(batch(3),240),"out-of-order source rejected");
    check(!identity.ingest(batch(6),240),"duplicate source rejected");
    check(!identity.ingest(batch(9),280),"future source rejected");
    check(!identity.ingest(batch(9),500),"stale batch rejected");
    check(identity.foreign_count()==1,"invalid batches preserve prior identity state");
    auto missing=batch(9);
    missing.candidates.erase(missing.candidates.begin());
    check(identity.ingest(missing,330),"partial detection batch accepted");
    check(identity.foreign_track(other(10),330).has_value(),"target dropout does not transfer its identity to neighbor");
    check(!identity.foreign_track(target(10),330),"unobserved target is not a phantom neighbor");
    auto interrupted=established();
    interrupted.begin_search(560);
    check(interrupted.foreign_count()==1 && !interrupted.foreign_track(other(17),560),
          "a pre-loss refresh gap retains identity history but cannot veto stale geometry");
    interrupted.ingest(batch(18),630);
    check(interrupted.foreign_track(other(19),630).has_value(),
          "fresh post-loss observation can corroborate the established neighbor");
    interrupted=established();
    interrupted.begin_search(560);
    interrupted.ingest(batch(24),830);
    check(!interrupted.foreign_track(other(25),830),
          "long missing intervals revoke ownership even when geometry agrees");
    auto fresh=batch(12);
    fresh.candidates.push_back({{180,80,20,20},.9F,2});
    identity.ingest(fresh,430);
    check(!identity.foreign_track({180,80,20,20},430),"newly appearing object has no pre-loss identity");
    identity.end_search();
    check(!identity.foreign_track(other(13),430),"search exit clears exclusions");
    // A previous false recovery must not turn the original target into a
    // blacklisted neighbor once its votes age out of the short history.
    auto switched=established();
    switched.end_search();
    for(int f=9;f<=48;f+=3) {
      switched.observe_accepted(f,f*100/3,other(f));
      switched.ingest(batch(f),f*100/3+10);
    }
    switched.begin_search(1640);
    check(!switched.foreign_track(target(49),1640),
          "a previously associated target identity can never be reclassified as a neighbor");
    identity=established();
    auto crossing=batch(9);
    crossing.candidates.push_back({{100,30,20,20},.9F,2});
    identity.ingest(crossing,330);
    identity.ingest(batch(12),430);
    check(!identity.foreign_track(other(13),430),
          "an ambiguous association cannot later regain foreign identity without new evidence");
    check(established(false).foreign_count()==0,"no accepted target association means no veto");
    identity=established();
    auto wrong=batch(9);
    wrong.candidates[1].class_id=1;
    identity.ingest(wrong,330);
    check(!identity.foreign_track(other(10),330),"wrong class cannot update a known neighbor");
    auto empty=batch(12);empty.candidates.clear();identity.ingest(empty,430);
    check(!identity.foreign_track(other(13),430),"empty frame cannot veto from an unobserved prediction");
    identity=established();
    auto overflow=batch(9);overflow.candidates.assign(513,DetectorCandidate{other(9),.9F,2});
    check(!identity.ingest(overflow,330) && identity.foreign_count()==0,
          "overflow discards exclusion evidence rather than assigning partial ownership");
    identity.reset({240,120},-1);
    check(!identity.should_request(0),"unknown class cannot request identity detection");
    check(!identity.ingest(batch(0),0),"unknown class has no detector identity veto");
    identity.reset({240,120},2);
    auto invalid=batch(0);invalid.candidates[0].bbox.width=std::numeric_limits<float>::quiet_NaN();
    invalid.candidates[1].confidence=std::numeric_limits<float>::infinity();
    identity.ingest(invalid,0);
    check(identity.track_count()==0,"nonfinite evidence ignored");
    // Both cars lie equally close to the claimed target. It must not establish
    // a target ID whose opposite would then be falsely blacklisted.
    identity.reset({240,120},2);
    for(int f:{0,3,6}) {
      auto b=batch(f);b.candidates[1].bbox={float(50+f),30,20,20};
      identity.observe_accepted(f,f*100/3,{float(45+f),30,20,20});
      identity.ingest(b,f*100/3+10);
    }
    identity.begin_search(240);
    check(identity.foreign_count()==0,"ambiguous source matches cannot establish exclusion identities");
  } catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';return 1;
  }
  std::cout<<"detector identity tests passed\n";
}
