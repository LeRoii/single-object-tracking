#include "camera_search_motion.hpp"
#include <iostream>
#include <limits>

using namespace nanotrack;
int failures = 0;
void check(bool ok, const char* message) {
  if (!ok) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
bool near(double a, double b) { return std::abs(a - b) < .001; }
CameraSearchMotion history() {
  CameraSearchMotion h;
  for (int i = 0; i <= 10; ++i) {
    // Scene accelerates; target travels at +10/-5 px/s relative to it.
    const double cx = .5 * i * i, cy = -i * i;
    h.advance(i * 100, CameraTranslation{7, cx, cy, true}, 250);
    h.observe({float(100 + i + cx), float(200 - .5 * i + cy), 20, 30});
  }
  return h;
}
int main() {
  auto h = history();
  check(!h.prediction(640,480), "no hint outside search");
  h.begin_search();
  h.advance(1100, CameraTranslation{7, 60, -120, true}, 250);
  auto p = h.prediction(640,480);
  check(p && near(p->bbox.x,171) && near(p->bbox.y,74.5), "causal stabilized trajectory includes current camera movement");
  check(p && near(p->velocity_x,110) && near(p->velocity_y,-205) &&
        p->source_timestamp_ms==1000 && p->timestamp_ms==1100,
        "velocity reporting and evidence age use correct reference");
  check(!h.observe({500,400,200,50}), "frozen prediction does not report an admitted sample");
  h.begin_search();
  h.advance(1200, CameraTranslation{7, 70, -130, true}, 250);
  p = h.prediction(640,480);
  check(p && near(p->bbox.x,182) && near(p->bbox.y,64) && near(p->bbox.width,20), "search cannot refresh target velocity or size");
  h.advance(1300, CameraTranslation{7, 500, -500, true}, 250);
  // This large instantaneous scene jump also invalidates the speed bound.
  check(!h.prediction(640,480), "implausible image speed cannot supply hint");
  h.advance(1400, CameraTranslation{7, 500, -500, true}, 250);
  p=h.prediction(640,480);
  check(p && near(p->bbox.y,0) && near(p->bbox.height,30), "image edge translation preserves box dimensions");
  check(p && p->unclipped_bbox && near(p->unclipped_bbox->y,-307) &&
        near(p->unclipped_bbox->height,30),
        "diagnostic retains the actual off-frame extent independently of the search crop");
  check(!h.prediction(0,480), "invalid image size has no hint");
  for (int variant=0;variant<6;++variant) {
    auto b=history(); b.begin_search();
    switch (variant) {
      case 0: b.advance(1100,std::nullopt,250); break;
      case 1: b.advance(1100,CameraTranslation{7,0,0,false},250); break;
      case 2: b.advance(1100,CameraTranslation{8,0,0,true},250); break;
      case 3: b.advance(1300,CameraTranslation{7,0,0,true},250); break;
      case 4: b.advance(1000,CameraTranslation{7,0,0,true},250); break;
      case 5: b.advance(1100,CameraTranslation{7,std::numeric_limits<double>::quiet_NaN(),0,true},250); break;
    }
    check(!b.prediction(640,480), "missing/invalid/new-epoch/gap/time reset breaks target history");
    b.advance(1400,CameraTranslation{9,0,0,true},250);
    b.begin_search();
    check(!b.prediction(640,480), "restored camera alone cannot restore old target history");
  }
  h=history(); h.begin_search(); h.end_search();
  check(!h.prediction(640,480), "reacquisition clears frozen model");
  h=history(); h.begin_search(); h.clear();
  check(!h.prediction(640,480), "initialization clears all history");
  CameraSearchMotion diagnostic;
  check(!diagnostic.observe({100,100,20,20}), "no camera means no admitted sample");
  diagnostic.advance(0,CameraTranslation{1,0,0,true},250);
  check(diagnostic.observe({100,100,20,20}), "valid observation reports actual admission");
  check(!diagnostic.observe({100,100,20,20}), "duplicate timestamp cannot report another sample");
  CameraSearchMotion short_history;
  for(int i=0;i<4;++i) { short_history.advance(i*30,CameraTranslation{1,0,0,true},250);short_history.observe({100,100,20,20}); }
  short_history.begin_search();
  check(!short_history.prediction(640,480), "four nearly simultaneous points cannot estimate velocity");
  return failures ? 1 : 0;
}
