// Compile the actual callback against the SDK ABI. Only RKNN model factories
// are omitted from this host executable; tracker/detector outputs are fixtures.
#include "../adapters/a8/native-lib_impl.cpp"

namespace {
int failures = 0;
void check(bool condition, const char* message) {
  if (!condition) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}

class FixtureTracker final : public nanotrack::ShortTermTracker {
 public:
  bool missing = false, fail_infer = false, fail_init = false;
  nanotrack::BBox box{};
  nanotrack::SearchPlan last_plan{};
  int calls = 0;
  void initialize(const nanotrack::ImageView&, const nanotrack::BBox& b) override {
    if (fail_init) throw std::runtime_error("fixture initialization failure");
    box = b;
  }
  std::vector<nanotrack::TrackerObservation> infer(const nanotrack::ImageView&,
      const nanotrack::SearchPlan& p, nanotrack::TemplateHeadExecution& h) override {
    ++calls; last_plan = p;
    if (fail_infer) throw std::runtime_error("fixture inference failure");
    h = {true, false, false, false};
    if (missing) return {};
    return {{p.frame_id, p.timestamp_ms, p.predicted_bbox,
        {.95F, .94F, 12.F, 16.F, .25F}, nanotrack::TemplateKind::kRecent,
        static_cast<std::uint64_t>(calls)}};
  }
  void commit_bbox(const nanotrack::BBox& b) override { box = b; }
  void restore_bbox(const nanotrack::BBox& b) noexcept override { box = b; }
  void prepare_recent(const nanotrack::ImageView&, const nanotrack::BBox&, std::uint64_t) override {}
  bool commit_recent(std::uint64_t) noexcept override { return true; }
  bool abort_recent(std::uint64_t) noexcept override { return true; }
  void discard_staged_recent() noexcept override {}
};
class FixtureDetector final : public nanotrack::DetectorAdapter {
 public:
  bool recognized = true;
  nanotrack::BBox box{40,30,20,20};
  bool available() const override { return true; }
  bool can_submit() const override { return !pending; }
  std::optional<nanotrack::DetectorBatch> pending;
  int initialization_submissions = 0;
  void submit(
      const nanotrack::ImageView&, const nanotrack::DetectorRequest& request) override {
    if (pending) throw std::logic_error("fixture detector busy");
    if (request.purpose == nanotrack::DetectorRequestPurpose::kInitialization)
      ++initialization_submissions;
    nanotrack::DetectorBatch b;
    b.source_frame_id = request.frame_id; b.source_timestamp_ms = request.timestamp_ms;
    b.request_id = 1; b.generation = request.generation; b.purpose = request.purpose;
    if (recognized) b.candidates = {{box, .95F, 2}};
    pending = b;
  }
  std::optional<nanotrack::DetectorBatch> poll() override {
    auto result = pending;
    pending.reset();
    return result;
  }
};

cv::Mat shift(const cv::Mat& image, double x, double y) {
  cv::Mat result;
  const cv::Mat transform = (cv::Mat_<double>(2,3) << 1,0,x,0,1,y);
  cv::warpAffine(image, result, transform, image.size(), cv::INTER_LINEAR, cv::BORDER_WRAP);
  return result;
}
void camera_tests(const cv::Mat& base) {
  nanotrack_adapter::CameraInput c;
  c.configure(false,200);
  check(!c.begin(base,0) && !c.update(base,50), "disabled camera supplies no sample");
  c.configure(true,200);
  auto first = c.begin(base,0);
  check(first && first->valid && first->x == 0, "initial reference is valid with zero offset");
  auto p = c.update(shift(base,10,-4),50);
  check(p && p->valid && std::abs(p->x-10)<.6 && std::abs(p->y+4)<.6,
        "camera translation has correct sign in original frame pixels");
  auto epoch = p->epoch;
  p = c.update(base,251);
  check(!p->valid && p->epoch != epoch, "gap over 200 ms breaks camera continuity");
  p = c.update(base,251);
  check(!p->valid, "duplicate timestamp cannot provide motion");
  p = c.update(base,250);
  check(!p->valid, "backward timestamp cannot provide motion");
  c.clear(); p = c.update(base,300);
  check(!p->valid, "clear does not reconnect a stale reference");
  check(c.update(base,350)->valid, "registration rebuilds after a cleared reference");
  auto invalid = c.update(cv::Mat::zeros(base.size(),base.type()),400);
  check(!invalid->valid, "textureless image invalidates registration");
  auto renewed = c.begin(base,450);
  check(renewed->valid && renewed->epoch != first->epoch && renewed->x == 0,
        "new click resets accumulated displacement and epoch");
  check(!c.update(cv::Mat{},500)->valid, "empty image is rejected without propagating OpenCV error");
  cv::Mat large;
  cv::resize(base,large,cv::Size(640,360),0,0,cv::INTER_NEAREST);
  c.begin(large,600);
  p = c.update(shift(large,12,-6),650);
  check(p->valid && std::abs(p->x-12)<1. && std::abs(p->y+6)<1.,
        "thumbnail displacement is rescaled to input dimensions");
  check(!c.update(base,700)->valid, "resolution switch cannot join coordinate systems");
  cv::Mat owned = base.clone(); c.begin(owned,800); owned.setTo(cv::Scalar::all(0));
  check(c.update(base,850)->valid, "camera reference does not alias caller buffer");
}
void status_and_output_tests() {
  AlgorithmContext context; context.frame_width=320; context.frame_height=180;
  AI_TRACK_INFO info{}; RECT_SIZE display{};
  nanotrack::RuntimeFrameResult result;
  result.output.tracking_bbox = result.output.display_bbox = result.plan.predicted_bbox = {40,30,20,20};
  for (auto phase : {nanotrack::TrackingPhase::kTracking,
                    nanotrack::TrackingPhase::kSuspected, nanotrack::TrackingPhase::kSearching}) {
    for (bool pending : {false,true}) for (bool valid : {false,true}) {
      result.output.tracking_phase=phase; result.initialization_seed_unverified=pending;
      result.output.control_valid=valid;
      check(nanotrack_adapter::host_tracking_available(result) ==
          (phase!=nanotrack::TrackingPhase::kSearching),
          "phase alone determines host availability regardless of seed flag/control_valid");
      set_frame_outputs(context,info,display,result);
      check(info.track_box_result.rect[0].x==40 && info.track_box_result.rect[0].width==20,
            "internal seed flag neither clears nor moves control output");
      check(display.x==40 && display.width==20, "display remains independent of seed flag");
    }
  }
}
void callback_tests(cv::Mat& rgb, bool fused_enabled=true) {
  auto context=std::make_unique<AlgorithmContext>();
  auto tracker=std::make_unique<FixtureTracker>(); auto* tracker_ptr=tracker.get();
  auto detector=std::make_unique<FixtureDetector>(); auto* detector_ptr=detector.get();
  context->tracker=std::move(tracker); context->detector=std::move(detector);
  nanotrack::ControllerConfig config;
  config.detector_aligned_initialization_enabled=true;
  config.tracking_instance_guide_enabled=true;
  config.tracking_instance_guide_prefetch_enabled=true;
  config.stable_frames_for_update=999;
  context->runtime=std::make_unique<nanotrack::LongTermRuntime>(config,
      *context->tracker,*context->detector,nanotrack::TargetClassRuntimeConfig{-1,9,{}});
  context->camera_fused_enabled=fused_enabled;
  context->frame_width=rgb.cols; context->frame_height=rgb.rows;
  context->frame_stride=rgb.step;
  context->camera_input.configure(true,200);
  const auto log=std::filesystem::temp_directory_path()/
      ("nt-a8-callback-"+std::to_string(getpid())+".csv");
  context->frame_log.open(log);
  g_context=std::move(context);
  AI_TRACK_INFO info{}; RECT_SIZE display{};
  info.platform_type=RK_A8; info.rgb_img_size={rgb.cols,rgb.rows};
  info.init_track_box={40,30,20,20}; info.cmd=STATE_INIT_TRACK;
  check(do_tracker_detector(rgb.data,&info,&display), "INIT success keeps true acknowledgement");
  check(detector_ptr->initialization_submissions == 1 && !detector_ptr->pending,
        "A8 initialization consumes exactly one asynchronously submitted detection");
  check(g_context->runtime->last_initialization().detector_aligned_seed,
        "callback really takes the detector-defined seed path");
  check(display.width>0, "initial display remains available");
  info.cmd=STATE_DO_TRACK;
  check(g_context->frame_preprocessor.fused_used()==(fused_enabled && rgb.cols==3840),
        "actual callback selects configured fused path");
  cv::Mat expected;cv::cvtColor(rgb,expected,cv::COLOR_RGB2BGR);
  check(cv::norm(expected,g_context->bgr_frame,cv::NORM_INF)==0,"actual callback BGR pixels unchanged");
  const int delta=rgb.cols==3840 ? 12 : 10;
  auto moved=shift(rgb,delta,0);
  check(do_tracker_detector(moved.data,&info,&display), "first accepted tracking frame returns true");
  check(std::abs(tracker_ptr->last_plan.predicted_bbox.x-(40+delta))<1.,
        "actual callback supplies initial and per-frame motion to instance crop guidance");
  check(info.track_box_result.rect[0].width>0, "accepted callback emits control box");
  tracker_ptr->fail_infer=true;
  check(!do_tracker_detector(moved.data,&info,&display) && display.width==0,
        "callback exception retains original false/cleared-output behavior");
  tracker_ptr->fail_infer=false;
  do_tracker_detector(moved.data,&info,&display);
  check(std::string(g_context->camera_input.reason())=="INPUT_DISCONTINUITY",
        "exception prevents stale registration from surviving into next callback");
  info.rgb_img_size.width++;
  check(!do_tracker_detector(moved.data,&info,&display), "invalid frame contract rejected");
  info.rgb_img_size.width--;
  do_tracker_detector(moved.data,&info,&display);
  check(std::string(g_context->camera_input.reason())=="INPUT_DISCONTINUITY",
        "invalid frame contract invalidates camera continuity");
  info.cmd=STATE_TRACK_CANCEL;
  check(!do_tracker_detector(nullptr,&info,&display) && !g_context->task_active && display.width==0,
        "cancel works without image and clears tracking outputs");
  info.cmd=STATE_DO_TRACK; int calls=tracker_ptr->calls;
  check(!do_tracker_detector(rgb.data,&info,&display) && tracker_ptr->calls==calls,
        "DO_TRACK cannot revive cancelled task");
  info.cmd=STATE_INIT_TRACK;
  // A centered 32x64 target has only 0.125 IoU with the usual 128x128 click.
  info.init_track_box={16,16,128,128};
  detector_ptr->box={64,48,32,64};
  check(do_tracker_detector(rgb.data,&info,&display), "new click after cancel initializes normally");
  check(g_context->runtime->last_initialization().detector_aligned_seed &&
        tracker_ptr->box.x==64 && tracker_ptr->box.y==48 &&
        tracker_ptr->box.width==32 && tracker_ptr->box.height==64 &&
        info.init_track_box.width==128 && info.init_track_box.height==128,
        "A8 seeds the tracker with the small detection and preserves the original click");
  info.is_ir_change_mode=true;
  check(!do_tracker_detector(nullptr,&info,&display) && !g_context->task_active,
        "sensor switch clears session without needing image");
  info.is_ir_change_mode=false;
  tracker_ptr->fail_init=true;
  check(!do_tracker_detector(rgb.data,&info,&display) && !g_context->task_active,
        "failed initialization does not leave an active task");
  tracker_ptr->fail_init=false; detector_ptr->recognized=false;
  check(do_tracker_detector(rgb.data,&info,&display) &&
      !g_context->runtime->last_initialization().detector_aligned_seed,
      "UNKNOWN initialization preserves original handshake");
  info.cmd=STATE_DO_TRACK;
  check(do_tracker_detector(rgb.data,&info,&display), "UNKNOWN still tracks without instance guide");
  tracker_ptr->missing=true;
  check(!do_tracker_detector(rgb.data,&info,&display), "missing observation/search returns false");
  g_context.reset(); std::filesystem::remove(log);
}
}  // namespace
int main() {
  cv::setNumThreads(1);
  check(std::string(accepted_path_name(nanotrack::AcceptedObservationPath::kPairedTrackletReanchor)) ==
            "paired_tracklet_reanchor", "A8 logging must name the v17 reanchor path");
  cv::Mat base(180,320,CV_8UC3); cv::RNG rng(143);
  rng.fill(base,cv::RNG::UNIFORM,0,255);
  {
    nanotrack_adapter::SynchronousCameraWorker worker;
    int calls=0;bool threw=false;
    worker.run([&] { ++calls; });
    try { worker.run([] { throw std::runtime_error("probe"); }); }
    catch(const std::runtime_error&) { threw=true; }
    for(int i=0;i<200;++i) worker.run([&] { ++calls; });
    check(threw && calls==201,"camera worker waits, propagates errors and remains reusable");
  }
  {
    nanotrack_adapter::CameraInput serial,overlap;
    serial.configure(true,200,true,false);overlap.configure(true,200,true,true);
    serial.begin(base,0);overlap.begin(base,0);
    cv::Mat rgb;cv::cvtColor(base,rgb,cv::COLOR_BGR2RGB);
    check(overlap.prepare_rgb(rgb,33,false),"camera overlaps only within the same callback");
    bool rejected=false;
    try { overlap.prepare_rgb(rgb,34,false); } catch(const std::logic_error&) { rejected=true; }
    auto a=serial.update(base,33),b=overlap.finish_rgb();
    check(rejected && a->valid==b->valid && std::abs(a->x-b->x)<1e-9 &&
          std::abs(a->y-b->y)<1e-9 && serial.response()==overlap.response(),
          "RGB overlap is equivalent and never queues another frame");
    overlap.prepare_rgb(rgb,66,false);overlap.clear();
    rgb.setTo(cv::Scalar::all(0));
    check(std::string(overlap.reason())=="CLEARED",
          "cancel/exception cleanup drains borrowed input before return");
    check(overlap.prepare_rgb(rgb,99,true) && overlap.finish_rgb().has_value(),
          "camera remains reusable after pending-frame cancellation");
  }
  camera_tests(base);
  status_and_output_tests();
  callback_tests(base);
  cv::Mat large;cv::resize(base,large,{3840,2160},0,0,cv::INTER_NEAREST);
  callback_tests(large,true);
  callback_tests(large,false);
  return failures?1:0;
}
