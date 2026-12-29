#include "adaptive_display_box.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect_true(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

bool close(float actual, float expected, float tolerance = 1e-4F) {
  return std::fabs(actual - expected) <= tolerance;
}

float center_x(const nanotrack::BBox& bbox) {
  return bbox.x + 0.5F * bbox.width;
}

float center_y(const nanotrack::BBox& bbox) {
  return bbox.y + 0.5F * bbox.height;
}

nanotrack::ControllerConfig config() {
  auto value = nanotrack::default_controller_config("visible");
  value.adaptive_display_enabled = true;
  value.display_detector_refresh_enabled = true;
  return value;
}

nanotrack::TargetClassState established(int class_id,
                                        const nanotrack::BBox& full_object) {
  using namespace nanotrack;
  TargetClassState state;
  state.status = TargetClassStatus::kEstablished;
  state.reason = TargetClassReason::kUniqueMatch;
  state.target_class_id = class_id;
  TargetClassCandidateMatch match;
  match.candidate = DetectorCandidate{full_object, 0.9F, class_id};
  match.clipped_bbox = full_object;
  match.eligible = true;
  state.selected_candidate = match;
  return state;
}

nanotrack::ControllerOutput tracking_output(const nanotrack::BBox& bbox) {
  using namespace nanotrack;
  ControllerOutput output;
  output.tracking_phase = TrackingPhase::kTracking;
  output.tracking_bbox = bbox;
  output.control_bbox = bbox;
  output.display_bbox = bbox;
  output.accepted = true;
  return output;
}

void test_published_axis_recovery() {
  using namespace nanotrack;
  const BBox trusted{80, 80, 20, 20};
  const auto target = established(2, trusted);
  auto cfg = config();
  expect_true(!cfg.published_axis_recovery_enabled, "axis recovery defaults off");
  cfg.published_axis_recovery_enabled = true;
  cfg.display_detector_max_interval_ms = 1000;
  cfg.display_max_size_step_ratio = 0.05F;
  AdaptiveDisplayBox display(cfg);
  display.initialize(trusted, target, {200, 200});
  DetectorBatch batch;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  batch.candidates = {DetectorCandidate{BBox{78, 78, 24, 24}, 0.9F, 2}};
  const auto confirm = [&](int frame) {
    batch.source_frame_id = frame;
    batch.source_timestamp_ms = frame * 10;
    auto output = tracking_output(trusted);
    output.frame_id = frame;
    output.timestamp_ms = batch.source_timestamp_ms;
    display.ingest(batch, output, target);
  };
  const BBox wide{76, 80, 28, 20};
  const BBox tall{80, 76, 20, 28};
  const auto project = [&](int frame, const BBox& raw, bool accepted = true) {
    auto output = tracking_output(trusted);
    output.quality = QualityLevel::kReliable;
    output.selected_template = TemplateKind::kRecent;
    output.frame_id = frame;
    output.timestamp_ms = frame * 10;
    output.accepted = accepted;
    TrackerObservation observation;
    observation.frame_id = frame;
    observation.decoded_bbox = raw;
    display.project_recovered_axis(output, &observation);
    return output;
  };
  confirm(1);
  project(2, wide);
  expect_true(project(3, wide).tracking_bbox.width == 20, "one detector hit cannot extend");
  confirm(4);
  expect_true(project(5, wide).tracking_bbox.width == 20, "ignore a single noisy response");
  const auto recovered = project(6, wide);
  expect_true(recovered.tracking_bbox.width == 24 && recovered.tracking_bbox.height == 20 &&
                  center_x(recovered.tracking_bbox) == 90 && recovered.control_bbox.width == 20 &&
                  display.current().width == 20 && recovered.display_bbox.width == 21 &&
                  recovered.bbox.width == 21 && center_x(recovered.display_bbox) == 90,
              "detector ceiling and display step preserve center and internal scale");
  expect_true(project(7, tall).tracking_bbox.height == 20, "changed axis must reconfirm");
  expect_true(project(8, {80, 79, 20, 22}).tracking_bbox.height == 22,
              "current measurement also bounds growth");
  expect_true(project(9, {76, 76, 28, 28}).tracking_bbox.height == 20,
              "two-axis scale change does not bypass scale limits");
  project(10, tall);
  expect_true(project(12, tall).tracking_bbox.height == 20, "skip discontiguous observations");
  expect_true(project(13, {80, 0, 20, 28}).tracking_bbox.height == 20, "skip clipping");
  project(14, tall);
  project(15, tall, false);
  project(16, tall);
  expect_true(project(17, tall).tracking_bbox.height == 20, "rejection expires the anchor");
  confirm(18);
  confirm(19);
  project(119, wide);
  expect_true(project(120, wide).tracking_bbox.width == 20, "anchor has a time limit");

  auto resumed = tracking_output(trusted);
  resumed.reacquired = true;
  AdaptiveDisplayDiagnostics diagnostics;
  display.update(resumed, target, diagnostics);
  confirm(121);
  confirm(122);
  project(123, wide);
  expect_true(project(124, wide).tracking_bbox.width == 20, "first recovery scale is provisional");
}

void test_visible_edge_display_only_limits_the_clipped_axis() {
  using namespace nanotrack;
  const FrameSize frame{200, 200};
  const BBox display{78, 142, 50, 55};
  const TrackerObservation::EdgeClip clip{{80, 165, 40, 54}, {80, 160, 40, 40}};
  const auto bottom = limit_clipped_display(display, clip, frame);
  expect_true(bottom.x == 78 && bottom.width == 50 && bottom.y == 165 && bottom.height == 35,
              "preserve the detector width while the bottom hides the car");
  const auto smaller = limit_clipped_display({78, 168, 50, 30}, clip, frame);
  expect_true(smaller.y == 168 && smaller.height == 30, "never enlarge a better detection");
  const auto top = limit_clipped_display({78, 1, 45, 50},
      {{80, -15, 40, 50}, {80, 0, 40, 40}}, frame);
  expect_true(top.y == 0 && top.height == 35 && top.width == 45, "top clipping");
  const auto left = limit_clipped_display({2, 32, 50, 40},
      {{-15, 30, 50, 40}, {0, 30, 40, 40}}, frame);
  expect_true(left.x == 0 && left.width == 35 && left.y == 32, "left clipping");
  const auto right = limit_clipped_display({145, 32, 50, 40},
      {{165, 30, 50, 40}, {160, 30, 40, 40}}, frame);
  expect_true(right.x == 165 && right.width == 35 && right.height == 40, "right clipping");
  const auto separate = limit_clipped_display(display,
      {{80, 165, 40, 54}, {80, 159, 40, 40}}, frame);
  expect_true(separate.height == display.height, "must continuously touch the same edge");
  const auto stationary = limit_clipped_display(display,
      {{80, 167.64F, 40, 50}, {80, 167.65F, 40, 32.35F}, true}, frame);
  expect_true(std::fabs(stationary.height - 32.36F) < 0.001F && stationary.width == 50,
              "subpixel jitter does not restore hidden height");
  const auto entering = limit_clipped_display(display,
      {{80, 167.48F, 40, 50}, {80, 167.65F, 40, 32.35F}, true}, frame);
  expect_true(entering.height == display.height, "a new visible pixel releases the cap");
  const auto first = limit_clipped_display(display,
      {{80, 167.64F, 40, 50}, {80, 167.65F, 40, 32.35F}, false}, frame);
  expect_true(first.height == display.height, "no plateau at the first clipped sample");
  const auto growing = limit_clipped_display(display,
      {{80, 162, 40, 50}, {80, 165, 40, 35}}, frame);
  expect_true(growing.height == display.height, "do not limit a target returning into view");
  auto evidence = TrackerObservation::EdgeClip{{80, 162, 40, 50}, {80, 165, 40, 35}};
  const BBox tracking{80, 150, 40, 50};
  expect_true(limit_clipped_tracking(tracking, evidence, frame).height == 50,
              "boundary contact alone does not project tracking");
  evidence.prior_truncated = true;
  const auto visible = limit_clipped_tracking(tracking, evidence, frame);
  expect_true(visible.y == 162 && visible.height == 38 && visible.x == 80 &&
                  visible.width == 40 && tracking.height == 50,
              "the visible measurement is independent of display smoothing");
}

void test_detector_envelope_and_initialization() {
  using namespace nanotrack;
  const BBox roi{80, 80, 20, 20};
  AdaptiveDisplayBox car(config());
  car.initialize(roi, established(2, BBox{70, 75, 40, 30}), FrameSize{200, 200});
  expect_true(close(car.current().x, 70.0F) && close(car.current().y, 75.0F) &&
                  close(car.current().width, 40.0F) && close(car.current().height, 30.0F),
              "car initialization uses the detector full-object box without added margins");

  AdaptiveDisplayBox person(config());
  person.initialize(roi, established(0, BBox{2, 4, 20, 80}), FrameSize{200, 200});
  expect_true(close(person.current().x, 2.0F) && close(person.current().y, 4.0F) &&
                  close(person.current().width, 20.0F) && close(person.current().height, 80.0F),
              "person initialization uses the detector box without added margins");

  AdaptiveDisplayBox fallback(config());
  fallback.initialize(roi, TargetClassState{}, FrameSize{200, 200});
  expect_true(close(fallback.current().x, roi.x) &&
                  close(fallback.current().width, roi.width),
              "unknown initialization preserves the mouse ROI");
  expect_true(!fallback.should_request(TrackingPhase::kTracking, 0, true),
              "unknown classes do not schedule display detector refreshes");
}

void test_confirmed_guard_restores_display_after_suspicion() {
  using namespace nanotrack;
  auto value = config();
  value.display_max_size_step_ratio = 0.05F;
  AdaptiveDisplayBox display(value);
  const BBox tracking{80, 80, 30, 30};
  const auto target = established(2, tracking);
  display.initialize(tracking, target, FrameSize{300, 300});
  auto output = tracking_output(tracking);
  expect_true(display.ingest_confirmed_guard(BBox{75, 75, 90, 90}, output, false),
              "confirmed guard result updates display transform");
  AdaptiveDisplayDiagnostics diagnostics;
  display.update(output, target, diagnostics);
  expect_true(display.current().width > tracking.width,
              "confirmed guard result changes display size");
  expect_true(display.ingest_confirmed_guard(BBox{82, 81, 29, 31}, output, true),
              "confirmed return from suspicion reanchors display");
  display.update(output, target, diagnostics);
  expect_true(close(display.current().width, 29.0F) &&
                  close(display.current().height, 31.0F),
              "reanchor clears the old large display transform");
  output.accepted = false;
  expect_true(!display.ingest_confirmed_guard(BBox{75, 75, 90, 90}, output, false),
              "unaccepted observation cannot update display");
}

void test_confirmation_and_search_freeze() {
  using namespace nanotrack;
  auto value = config();
  value.display_detector_blend_alpha = 1.0F;
  AdaptiveDisplayBox display(value);
  TargetClassState target = established(2, BBox{80, 80, 20, 20});
  target.selected_candidate.reset();
  const BBox tracked{80, 80, 20, 20};
  display.initialize(tracked, target, FrameSize{200, 200});
  ControllerOutput output = tracking_output(tracked);
  DetectorBatch batch;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  batch.candidates = {DetectorCandidate{BBox{70, 75, 40, 30}, 0.9F, 2}};

  display.ingest(batch, output, target);
  AdaptiveDisplayDiagnostics diagnostics;
  const BBox first = display.update(output, target, diagnostics);
  expect_true(diagnostics.correction_pending && !diagnostics.correction_applied &&
                  close(first.width, 20.0F),
              "one detector hit cannot move or resize the display box");

  DetectorBatch stale = batch;
  stale.source_frame_id = 1;
  stale.source_timestamp_ms = -1000;
  output.timestamp_ms = 1000;
  display.ingest(stale, output, target);
  expect_true(display.update(output, target, diagnostics).width <= 20.001F,
              "stale display detections are ignored");
  output.timestamp_ms = 0;
  batch.source_frame_id = 2;

  display.ingest(batch, output, target);
  const BBox second = display.update(output, target, diagnostics);
  expect_true(diagnostics.correction_applied && second.width <= 21.001F &&
                  second.height <= 21.001F,
              "two consistent hits apply correction with a five-percent size step limit");

  const BBox trusted = second;
  output.tracking_phase = TrackingPhase::kSearching;
  output.accepted = false;
  output.control_bbox = BBox{120, 100, 20, 20};
  const BBox search = display.update(output, target, diagnostics);
  expect_true(diagnostics.source == DisplayBoxSource::kSearchPredicted &&
                  close(search.width, trusted.width) &&
                  close(search.height, trusted.height) &&
                  center_x(search) > center_x(trusted),
              "search follows the predicted center while freezing trusted dimensions");
}

void test_confirmed_detector_box_has_no_extra_margin() {
  using namespace nanotrack;
  auto value = config();
  value.display_detector_blend_alpha = 1.0F;
  value.display_max_size_step_ratio = 1.0F;
  value.display_center_smoothing_alpha = 1.0F;
  AdaptiveDisplayBox display(value);
  TargetClassState target = established(2, BBox{80, 80, 40, 30});
  target.selected_candidate.reset();
  const BBox tracked{90, 85, 20, 20};
  display.initialize(tracked, target, FrameSize{200, 200});
  ControllerOutput output = tracking_output(tracked);
  DetectorBatch batch;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  batch.candidates = {DetectorCandidate{BBox{80, 80, 40, 30}, 0.9F, 2}};
  AdaptiveDisplayDiagnostics diagnostics;
  batch.source_frame_id = 1;
  display.ingest(batch, output, target);
  display.update(output, target, diagnostics);
  batch.source_frame_id = 2;
  display.ingest(batch, output, target);
  const BBox confirmed = display.update(output, target, diagnostics);
  expect_true(diagnostics.correction_applied && close(confirmed.x, 80.0F) &&
                  close(confirmed.y, 80.0F) && close(confirmed.width, 40.0F) &&
                  close(confirmed.height, 30.0F),
              "confirmed detector correction targets the unpadded detector box");
}

void test_first_full_detector_after_recovery_does_not_double_scale() {
  using namespace nanotrack;
  auto value = config();
  value.display_expire_shrink_enabled = true;
  value.display_detector_blend_alpha = 1.0F;
  value.display_max_size_step_ratio = 0.1F;
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = false;
  value.detector_stale_ms = 150;
  value.display_detection_confirmations = 2;
  AdaptiveDisplayBox display(value);
  const BBox tracked{80, 80, 40, 40};
  const BBox detector{80, 75, 50, 50};
  const auto target = established(2, tracked);
  auto output = tracking_output(tracked);
  AdaptiveDisplayDiagnostics diagnostics;
  display.initialize(tracked, target, FrameSize{240, 240});
  output.reacquired = true;
  display.update(output, target, diagnostics);
  output.reacquired = false;
  DetectorBatch batch;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  batch.candidates = {DetectorCandidate{detector, 0.9F, 2}};
  for (int i = 1; i <= 2; ++i) {
    batch.source_frame_id = i;
    batch.source_timestamp_ms = output.timestamp_ms = i * 33;
    display.ingest(batch, output, target);
    display.update(output, target, diagnostics);
  }
  output.tracking_bbox = BBox{70, 70, 60, 60};
  for (int t : {99, 132, 165, 198, 216}) {
    output.timestamp_ms = t;
    display.update(output, target, diagnostics);
  }
  expect_true(close(display.current().width, 50) && center_x(display.current()) > 100.0F,
              "a full detector envelope must not expand a second time during recovery");
  output.timestamp_ms = 217;
  display.update(output, target, diagnostics);
  expect_true(close(display.current().height, 50) && close(center_x(display.current()), 100),
              "the detector offset expires without undoing the extent correction");
  for (int i = 1; i <= 4; ++i) {
    output.timestamp_ms = 66 + value.display_detector_max_interval_ms + i * 33;
    display.update(output, target, diagnostics);
  }
  expect_true(close(display.current().width, 60),
              "the first detector cannot cap growth indefinitely");
}

void test_stale_display_shrink_is_bounded() {
  using namespace nanotrack;
  auto run = [](bool enabled, float height, bool reanchor, bool reacquired = false) {
    auto value = config();
    value.display_expire_shrink_enabled = enabled;
    value.display_detector_blend_alpha = 1.0F;
    value.display_max_size_step_ratio = 0.1F;
    value.display_center_smoothing_alpha = 1.0F;
    value.display_stability_enabled = false;
    value.detector_stale_ms = 150;
    value.display_detection_confirmations = 2;
    AdaptiveDisplayBox display(value);
    const BBox tracked{50, 50, 100, 100};
    const BBox prior{60, 60, 80, 80};
    const BBox smaller{75, 100 - height * 0.5F, 60, height};
    const auto target = established(2, prior);
    display.initialize(tracked, target, FrameSize{240, 240});
    auto output = tracking_output(tracked);
    AdaptiveDisplayDiagnostics diagnostics;
    DetectorBatch batch;
    batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
    batch.candidates = {DetectorCandidate{smaller, 0.9F, 2}};
    if (reacquired) {
      output.reacquired = true;
      display.update(output, target, diagnostics);
      output.reacquired = false;
    }
    for (int i = 1; i <= 2; ++i) {
      batch.source_frame_id = i;
      batch.source_timestamp_ms = output.timestamp_ms = i * 33;
      display.ingest(batch, output, target);
      display.update(output, target, diagnostics);
    }
    expect_true(diagnostics.correction_applied, "two fresh detector boxes confirmed");
    for (int t : {99, 132, 165, 198, 216}) {
      output.timestamp_ms = t;
      display.update(output, target, diagnostics);
    }
    expect_true(close(display.current().width, 60) && close(center_x(display.current()), 105),
                "honor the detector up to and including its last fresh timestamp");
    if (reanchor) display.reanchor_to_detector(smaller, tracked);
    for (int t : {217, 250, 283, 316, 349}) {
      output.timestamp_ms = t;
      display.update(output, target, diagnostics);
    }
    expect_true(close(center_x(display.current()), 105), "preserve the detector offset");
    return display.current();
  };
  expect_true(close(run(false, 60, false).width, 60), "disabled preserves old display");
  const auto recovered = run(true, 60, false);
  expect_true(close(recovered.width, 80) && close(recovered.height, 80),
              "stale shrink can recover only to the previous display extent");
  expect_true(close(run(true, 80, false).width, 60), "one-axis change is retained");
  expect_true(close(run(true, 60, false, true).width, 60),
              "first detector after recovery establishes scale without expiry");
  expect_true(close(run(true, 60, true).width, 60), "a new detector anchor cancels expiry");
}

void test_car_detector_center_and_size_are_display_targets() {
  using namespace nanotrack;
  auto value = config();
  value.display_detector_blend_alpha = 1.0F;
  value.display_max_size_step_ratio = 1.0F;
  value.display_center_smoothing_alpha = 1.0F;
  AdaptiveDisplayBox display(value);
  const BBox tracked{90, 85, 20, 20};
  TargetClassState target = established(2, BBox{75, 80, 40, 30});
  display.initialize(tracked, target, FrameSize{200, 200});
  expect_true(close(display.current().x, 75.0F) &&
                  close(display.current().y, 80.0F) &&
                  close(display.current().width, 40.0F) &&
                  close(display.current().height, 30.0F),
              "car initialization displays the clipped detector box, including its center");
  target.selected_candidate.reset();
  ControllerOutput output = tracking_output(tracked);
  DetectorBatch batch;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  batch.candidates = {DetectorCandidate{BBox{70, 80, 40, 30}, 0.9F, 2}};
  AdaptiveDisplayDiagnostics diagnostics;
  batch.source_frame_id = 1;
  display.ingest(batch, output, target);
  display.update(output, target, diagnostics);
  batch.source_frame_id = 2;
  display.ingest(batch, output, target);
  const BBox confirmed = display.update(output, target, diagnostics);
  expect_true(diagnostics.correction_applied &&
                  close(confirmed.x, 70.0F) &&
                  close(confirmed.y, 80.0F) &&
                  close(confirmed.width, 40.0F) &&
                  close(confirmed.height, 30.0F),
              "confirmed car refresh targets the detector box without padding");

  batch.source_frame_id = 3;
  batch.candidates = {DetectorCandidate{BBox{130, 80, 40, 30}, 0.99F, 2}};
  display.ingest(batch, output, target);
  display.update(output, target, diagnostics);
  expect_true(!diagnostics.correction_applied &&
                  close(center_x(display.current()), center_x(confirmed)),
              "a neighboring same-class car outside the tracked center cannot jump the display");
}

void test_confirmed_detector_jitter_is_smoothed() {
  using namespace nanotrack;
  auto value = config();
  value.display_detector_blend_alpha = 1.0F;
  value.display_stability_enabled = true;
  value.display_center_smoothing_alpha = 1.0F;
  const BBox tracked{400, 300, 100, 100};
  TargetClassState target = established(2, BBox{390, 295, 100, 100});
  AdaptiveDisplayBox display(value);
  display.initialize(tracked, target, FrameSize{1000, 800});
  target.selected_candidate.reset();
  ControllerOutput output = tracking_output(tracked);
  AdaptiveDisplayDiagnostics diagnostics;
  display.update(output, target, diagnostics);
  float min_center = center_x(display.current());
  float max_center = min_center;
  float min_width = display.current().width;
  float max_width = min_width;
  for (int frame = 1; frame <= 60; ++frame) {
    DetectorBatch batch;
    batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
    batch.source_frame_id = frame;
    const float sign = frame % 2 == 0 ? 1.0F : -1.0F;
    batch.candidates = {DetectorCandidate{
        BBox{390.0F + 4.0F * sign, 295.0F - 4.0F * sign,
             100.0F + 4.0F * sign, 100.0F - 4.0F * sign}, 0.9F, 2}};
    display.ingest(batch, output, target);
    const BBox shown = display.update(output, target, diagnostics);
    min_center = std::min(min_center, center_x(shown));
    max_center = std::max(max_center, center_x(shown));
    min_width = std::min(min_width, shown.width);
    max_width = std::max(max_width, shown.width);
  }
  expect_true(max_center - min_center < 5.0F && max_width - min_width < 5.0F,
              "alternating confirmed detector boxes remain visually stable");

  AdaptiveDisplayBox corrected(value);
  corrected.initialize(tracked, established(2, BBox{390, 295, 100, 100}),
                       FrameSize{1000, 800});
  corrected.update(output, target, diagnostics);
  for (int frame = 1; frame <= 40; ++frame) {
    DetectorBatch batch;
    batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
    batch.source_frame_id = frame;
    batch.candidates = {DetectorCandidate{BBox{420, 295, 100, 100}, 0.9F, 2}};
    corrected.ingest(batch, output, target);
    corrected.update(output, target, diagnostics);
  }
  expect_true(center_x(corrected.current()) > 464.0F &&
                  center_x(corrected.current()) < 471.0F,
              "persistent same-target detector center corrects the display without a jump");
}

void test_adaptive_cadence() {
  using namespace nanotrack;
  AdaptiveDisplayBox display(config());
  TargetClassState target = established(2, BBox{20, 20, 20, 20});
  display.initialize(BBox{20, 20, 20, 20}, target, FrameSize{100, 100});
  expect_true(display.should_request(TrackingPhase::kTracking, 0, true),
              "first normal-tracking display refresh is immediately eligible");
  display.mark_request_submitted(0);
  expect_true(!display.should_request(TrackingPhase::kTracking, 199, true) &&
                  display.should_request(TrackingPhase::kTracking, 200, true) &&
                  !display.should_request(TrackingPhase::kSearching, 200, true),
              "initial five-hertz cadence and SEARCH suppression are enforced");
  for (int i = 0; i < 30; ++i) display.observe_runtime(31.0F);
  expect_true(!display.should_request(TrackingPhase::kTracking, 5000, true),
              "display refresh pauses before the 33.3ms algorithm budget is exceeded");
}

void test_reacquisition_rebases_display_scale() {
  using namespace nanotrack;
  AdaptiveDisplayBox display(config());
  TargetClassState target = established(2, BBox{80, 80, 40, 40});
  const BBox original_tracker{90, 90, 20, 20};
  display.initialize(original_tracker, target, FrameSize{200, 200});
  const float old_width = display.current().width;

  ControllerOutput output = tracking_output(original_tracker);
  output.tracking_phase = TrackingPhase::kSearching;
  output.accepted = false;
  AdaptiveDisplayDiagnostics diagnostics;
  display.update(output, target, diagnostics);

  const BBox recovered_tracker{95, 95, 30, 30};
  output = tracking_output(recovered_tracker);
  output.reacquired = true;
  const BBox first = display.update(output, target, diagnostics);
  expect_true(diagnostics.source == DisplayBoxSource::kReacquisitionBlend &&
                  first.width < old_width,
              "reacquisition must not multiply the old display scale by the new tracker size");
  output.reacquired = false;
  BBox settled = first;
  for (int i = 0; i < 4; ++i) {
    settled = display.update(output, target, diagnostics);
  }
  expect_true(settled.width < 36.0F && settled.height < 37.0F &&
                  close(output.tracking_bbox.width, recovered_tracker.width),
              "reacquired display converges toward the padded new tracker without changing it");
}

void test_display_center_is_independent_of_tracking_smoothing() {
  using namespace nanotrack;
  auto value = config();
  value.accepted_center_smoothing_alpha = 0.35F;
  value.display_center_smoothing_alpha = 0.80F;
  const BBox original{80, 80, 20, 20};
  const BBox moved{100, 80, 20, 20};
  AdaptiveDisplayBox display(value);
  display.initialize(original, TargetClassState{}, FrameSize{200, 200});
  AdaptiveDisplayDiagnostics diagnostics;
  display.update(tracking_output(original), TargetClassState{}, diagnostics);
  const BBox result = display.update(tracking_output(moved), TargetClassState{}, diagnostics);
  expect_true(close(center_x(result), 106.0F) &&
                  close(result.width, 20.0F) &&
                  close(display.current().x, 96.0F),
              "display follows 80 percent of a fast tracker move without resizing");
  expect_true(close(value.accepted_center_smoothing_alpha, 0.35F),
              "display-only tuning does not change tracker center smoothing");

  ControllerOutput suspected = tracking_output(moved);
  suspected.tracking_phase = TrackingPhase::kSuspected;
  suspected.accepted = false;
  suspected.control_bbox = BBox{120, 80, 20, 20};
  const BBox suspected_box = display.update(suspected, TargetClassState{}, diagnostics);
  expect_true(close(center_x(suspected_box), 125.2F),
              "visible suspected output follows the faster display center setting");

  AdaptiveDisplayBox search_display(value);
  search_display.initialize(original, TargetClassState{}, FrameSize{200, 200});
  search_display.update(tracking_output(original), TargetClassState{}, diagnostics);
  ControllerOutput searching = suspected;
  searching.tracking_phase = TrackingPhase::kSearching;
  const BBox predicted = search_display.update(searching, TargetClassState{}, diagnostics);
  expect_true(close(center_x(predicted), 104.0F),
              "search prediction retains the original 35 percent center smoothing");
}

void test_display_stability_rejects_static_jitter_and_single_spike() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  const BBox initial{400, 300, 100, 100};
  AdaptiveDisplayBox stable(value);
  AdaptiveDisplayDiagnostics diagnostics;
  stable.initialize(initial, TargetClassState{}, FrameSize{1000, 800});
  stable.update(tracking_output(initial), TargetClassState{}, diagnostics);

  const BBox spike{470, 360, 70, 130};
  const BBox after_spike = stable.update(tracking_output(spike),
                                         TargetClassState{}, diagnostics);
  expect_true(close(center_x(after_spike), center_x(initial)) &&
                  close(after_spike.width, initial.width),
              "one-frame tracker spike cannot displace the display box");

  float min_cx = center_x(initial);
  float max_cx = min_cx;
  float min_width = initial.width;
  float max_width = min_width;
  float max_step = 0.0F;
  float previous_cx = min_cx;
  for (int frame = 0; frame < 60; ++frame) {
    const float sign = frame % 2 == 0 ? 1.0F : -1.0F;
    const BBox noisy{400 + sign * 6, 300 - sign * 6,
                     100 + sign * 8, 100 - sign * 8};
    const BBox shown = stable.update(tracking_output(noisy),
                                     TargetClassState{}, diagnostics);
    const float cx = center_x(shown);
    min_cx = std::min(min_cx, cx);
    max_cx = std::max(max_cx, cx);
    min_width = std::min(min_width, shown.width);
    max_width = std::max(max_width, shown.width);
    max_step = std::max(max_step, std::fabs(cx - previous_cx));
    previous_cx = cx;
  }
  expect_true(max_cx - min_cx < 5.0F && max_step < 4.0F &&
                  max_width - min_width < 4.0F,
              "stationary alternating center and size noise stays visually small: center_range=" +
                  std::to_string(max_cx - min_cx) + " max_step=" +
                  std::to_string(max_step) + " width_range=" +
                  std::to_string(max_width - min_width));

  value.display_stability_enabled = false;
  AdaptiveDisplayBox baseline(value);
  baseline.initialize(initial, TargetClassState{}, FrameSize{1000, 800});
  baseline.update(tracking_output(initial), TargetClassState{}, diagnostics);
  const BBox baseline_spike = baseline.update(tracking_output(spike),
                                              TargetClassState{}, diagnostics);
  expect_true(center_x(baseline_spike) - center_x(initial) > 50.0F,
              "disabled switch preserves the previous immediate center output");
}

void test_display_stability_follows_persistent_motion_and_scale() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  const BBox initial{400, 300, 100, 100};
  AdaptiveDisplayBox stable(value);
  AdaptiveDisplayDiagnostics diagnostics;
  stable.initialize(initial, TargetClassState{}, FrameSize{1000, 800});
  stable.update(tracking_output(initial), TargetClassState{}, diagnostics);
  BBox shown = initial;
  for (int frame = 1; frame <= 20; ++frame) {
    const BBox moving{400.0F + 4.0F * frame, 300, 100, 100};
    shown = stable.update(tracking_output(moving), TargetClassState{}, diagnostics);
  }
  expect_true(center_x(shown) > 510.0F && center_x(shown) <= 530.0F,
              "persistent four-pixel-per-frame motion is followed without large lag");
  for (int frame = 0; frame < 30; ++frame) {
    const BBox grown{480, 300, 120, 110};
    shown = stable.update(tracking_output(grown), TargetClassState{}, diagnostics);
  }
  expect_true(shown.width > 115.0F && shown.height > 105.0F &&
                  center_x(shown) > 535.0F,
              "persistent target scale and center changes eventually reach the display");

  ControllerOutput searching = tracking_output(BBox{480, 300, 120, 110});
  searching.tracking_phase = TrackingPhase::kSearching;
  searching.accepted = false;
  searching.control_bbox = BBox{500, 300, 120, 110};
  shown = stable.update(searching, TargetClassState{}, diagnostics);
  expect_true(diagnostics.source == DisplayBoxSource::kSearchPredicted &&
                  center_x(shown) > 540.0F && center_x(shown) < 560.0F,
              "search prediction still uses its existing display behavior");
}

void test_continuous_visual_display_motion() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  const BBox initial{400, 300, 100, 100};
  const auto target = established(2, initial);
  const auto run = [&](int direction, bool jitter, bool stale, float offset = 0.0F) {
    AdaptiveDisplayBox display(value);
    AdaptiveDisplayDiagnostics diagnostics;
    display.initialize(initial, target, {1200, 900});
    if (offset != 0.0F)
      display.reanchor_to_detector(BBox{initial.x + offset, initial.y, 100, 100}, initial);
    display.update(tracking_output(initial), target, diagnostics);
    BBox previous = initial;
    float peak = 0.0F;
    for (int i = 1; i <= 36; ++i) {
      const float move = jitter ? (i == 11 ? 70.0F : i % 2 == 0 ? 6.0F : -6.0F)
                                : direction * 4.0F * std::min(i, 30);
      const BBox box{400 + move, 300 - 0.5F * move, 100, 100};
      auto out = tracking_output(box);
      out.frame_id = i;
      out.quality = QualityLevel::kReliable;
      out.selected_template = TemplateKind::kRecent;
      TrackerObservation recent;
      recent.frame_id = stale ? i - 1 : i;
      recent.template_kind = TemplateKind::kRecent;
      recent.prior_visual_bbox = previous;
      recent.bbox = box;
      const auto shown = display.update(out, target, diagnostics, nullptr, false, &recent);
      peak = std::max(peak, std::fabs(shown.x - initial.x));
      expect_true(close(shown.width, initial.width) && close(shown.height, initial.height),
                  "centre compensation preserves the size filter");
      if (!jitter && !stale) {
        expect_true(direction * (shown.x - (box.x + offset)) <= 0.001F &&
                    direction * (shown.y - box.y) >= -0.001F,
                    "the display cannot run ahead of the current projection");
      }
      if (!jitter && i == 30) {
        const float lag = std::hypot(shown.x - (box.x + offset), shown.y - box.y);
        const bool guarded = stale || std::fabs(offset) > 10.0F;
        expect_true(guarded ? lag > 5.0F : lag < 1.0F,
                    "steady follow needs fresh adjacent evidence and nearby centres");
      }
      previous = box;
    }
    if (jitter) expect_true(peak < 5.0F, "jitter and an isolated spike do not establish motion");
  };
  run(1, false, false);
  run(-1, false, false);
  run(1, false, true);
  run(1, true, false);
  run(1, false, false, 5.0F);
  run(1, false, false, -20.0F);

  // A confirmed pan still moves the display immediately. Without that
  // evidence a genuine abrupt acceleration should cost only one frame.
  for (bool pan : {false, true}) {
    AdaptiveDisplayBox display(value);
    AdaptiveDisplayDiagnostics diagnostics;
    display.initialize(initial, target, {1200, 900});
    display.update(tracking_output(initial), target, diagnostics);
    BBox previous = initial;
    for (int i = 1; i <= 3; ++i) {
      const BBox box{400.0F + (i == 1 ? 12.0F : i == 2 ? 80.0F : 148.0F), 300, 100, 100};
      auto out = tracking_output(box);
      out.frame_id = i;
      out.quality = QualityLevel::kReliable;
      out.selected_template = TemplateKind::kRecent;
      if (pan && i >= 2) out.scene_support = SceneSupport::kTranslation;
      TrackerObservation observation;
      observation.frame_id = i;
      observation.template_kind = TemplateKind::kRecent;
      observation.prior_visual_bbox = previous;
      observation.bbox = box;
      const auto shown = display.update(out, target, diagnostics, nullptr, false, &observation);
      if (i == 2) expect_true(pan ? shown.x > 450 : shown.x < 425,
                              "only a verified pan bypasses abrupt jump confirmation");
      if (i == 3) expect_true(shown.x > 470, "continued motion releases the jump hold");
      previous = box;
    }
  }
}

void test_small_target_scene_translation() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  value.display_stability_max_center_step_ratio = 0.75F;
  const BBox initial{100, 100, 40, 40};
  AdaptiveDisplayBox display(value);
  AdaptiveDisplayDiagnostics diagnostics;
  display.initialize(initial, TargetClassState{}, FrameSize{500, 500});
  display.update(tracking_output(initial), TargetClassState{}, diagnostics);
  auto next = tracking_output({120, 100, 40, 40});
  auto ordinary = display;
  next.scene_support = SceneSupport::kPosition;
  next.selected_template = TemplateKind::kRecent;
  const auto filtered = ordinary.update(next, TargetClassState{}, diagnostics);
  expect_true(filtered.x < 120, "position support alone preserves display smoothing");
  next.scene_support = SceneSupport::kTranslation;
  auto shown = display.update(next, TargetClassState{}, diagnostics);
  expect_true(close(shown.x, 120) && close(shown.width, 40),
              "confirmed scene motion removes small-target blend lag only");
  next.tracking_bbox.x += 40;
  shown = display.update(next, TargetClassState{}, diagnostics);
  expect_true(close(shown.x, 150), "the configured maximum step is preserved");
}

void test_small_moving_target_does_not_lag() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  const BBox initial{100, 100, 40, 40};
  AdaptiveDisplayBox display(value);
  AdaptiveDisplayDiagnostics diagnostics;
  display.initialize(initial, TargetClassState{}, FrameSize{500, 500});
  display.update(tracking_output(initial), TargetClassState{}, diagnostics);
  for (int frame = 1; frame <= 12; ++frame) {
    const BBox moving{100.0F + 4.0F * frame,
                      100.0F - 3.0F * frame, 40, 40};
    const BBox shown = display.update(tracking_output(moving),
                                       TargetClassState{}, diagnostics);
    expect_true(std::fabs(center_x(shown) - center_x(moving)) < 1.5F &&
                    std::fabs(shown.y - moving.y) < 1.1F,
                "small target uses only a two-frame center blend");
  }
  float min_cx = 1000.0F;
  float max_cx = -1000.0F;
  for (int frame = 0; frame < 20; ++frame) {
    const BBox noisy{148.0F + (frame % 2 ? 6.0F : -6.0F), 64, 40, 40};
    const BBox shown = display.update(tracking_output(noisy),
                                      TargetClassState{}, diagnostics);
    if (frame >= 2) {
      min_cx = std::min(min_cx, center_x(shown));
      max_cx = std::max(max_cx, center_x(shown));
    }
  }
  expect_true(max_cx - min_cx < 4.0F,
              "small stationary target still reduces alternating center jitter");
}

void test_persistent_large_jump_is_eventually_followed() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  const BBox initial{100, 100, 100, 100};
  const BBox jumped{280, 100, 100, 100};
  AdaptiveDisplayBox display(value);
  AdaptiveDisplayDiagnostics diagnostics;
  display.initialize(initial, TargetClassState{}, FrameSize{500, 500});
  display.update(tracking_output(initial), TargetClassState{}, diagnostics);
  const BBox first = display.update(tracking_output(jumped),
                                     TargetClassState{}, diagnostics);
  expect_true(close(center_x(first), center_x(initial)),
              "one large measurement is held until another frame confirms it");
  display.update(tracking_output(jumped), TargetClassState{}, diagnostics);
  const BBox persistent = display.update(tracking_output(jumped),
                                          TargetClassState{}, diagnostics);
  expect_true(center_x(persistent) > center_x(initial) &&
                  center_x(persistent) - center_x(initial) <= 150.01F,
              "confirmed large displacement catches up in bounded steps");
  BBox settled = persistent;
  for (int frame = 0; frame < 8; ++frame)
    settled = display.update(tracking_output(jumped),
                             TargetClassState{}, diagnostics);
  expect_true(std::fabs(center_x(settled) - center_x(jumped)) < 8.0F,
              "persistent displacement reaches its target after bounded catch-up");
}

void test_fast_motion_and_suspected_recovery_have_bounded_display_steps() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  value.display_stability_max_center_step_ratio = 0.75F;
  const BBox initial{368, 1000, 128, 128};
  AdaptiveDisplayDiagnostics diagnostics;
  AdaptiveDisplayBox moving(value);
  moving.initialize(initial, TargetClassState{}, FrameSize{3840, 2160});
  moving.update(tracking_output(initial), TargetClassState{}, diagnostics);
  float prior = center_x(moving.current());
  for (int frame = 1; frame <= 20; ++frame) {
    const BBox tracked{368.0F + 70.0F * frame, 1000, 128, 128};
    const BBox shown = moving.update(tracking_output(tracked),
                                     TargetClassState{}, diagnostics);
    expect_true(center_x(shown) - prior <= 96.01F,
                "rapid motion never releases accumulated display lag in one frame");
    if (frame >= 4) {
      expect_true(center_x(tracked) - center_x(shown) < 128.1F,
                  "sustained raw motion bypasses the stale large-jump hold");
    }
    prior = center_x(shown);
  }

  AdaptiveDisplayBox recovering(value);
  recovering.initialize(initial, TargetClassState{}, FrameSize{3840, 2160});
  recovering.update(tracking_output(initial), TargetClassState{}, diagnostics);
  for (int frame = 1; frame <= 12; ++frame) {
    ControllerOutput suspected = tracking_output(
        BBox{368.0F + 70.0F * frame, 1000, 128, 128});
    suspected.tracking_phase = TrackingPhase::kSuspected;
    suspected.accepted = false;
    suspected.observation_present = true;
    suspected.control_bbox = BBox{368.0F + 30.0F * frame, 1000, 128, 128};
    const float previous = center_x(recovering.current());
    const BBox shown = recovering.update(suspected, TargetClassState{}, diagnostics);
    expect_true(center_x(shown) - previous <= 96.01F,
                "provisional display correction remains step-limited");
    if (frame >= 4) {
      expect_true(center_x(suspected.tracking_bbox) - center_x(shown) <= 128.1F,
                  "provisional display remains within one box width of observation");
    }
  }
  const float before_recovery = center_x(recovering.current());
  const BBox tracked{368.0F + 70.0F * 13.0F, 1000, 128, 128};
  const BBox first = recovering.update(tracking_output(tracked),
                                       TargetClassState{}, diagnostics);
  expect_true(center_x(first) - before_recovery <= 96.01F &&
                  center_x(first) > before_recovery,
              "SUSPECTED to TRACKING catches up without a one-frame snap");
  for (int frame = 0; frame < 30; ++frame)
    recovering.update(tracking_output(tracked), TargetClassState{}, diagnostics);
  expect_true(std::fabs(center_x(recovering.current()) - center_x(tracked)) < 8.0F,
              "display reaches the true tracking position after recovery: shown=" +
                  std::to_string(center_x(recovering.current())) +
                  " tracked=" + std::to_string(center_x(tracked)));
}

void test_recognized_suspected_retains_detector_offset() {
  using namespace nanotrack;
  auto value = config();
  value.display_detector_blend_alpha = 1.0F;
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  value.display_suspected_max_center_step_ratio = 0.15F;
  const BBox tracked{400, 300, 100, 100};
  const auto target = established(2, BBox{390, 275, 90, 80});
  AdaptiveDisplayBox display(value);
  display.initialize(tracked, target, FrameSize{1000, 800});
  AdaptiveDisplayDiagnostics diagnostics;
  const BBox before = display.update(tracking_output(tracked), target, diagnostics);

  ControllerOutput suspected = tracking_output(tracked);
  suspected.tracking_phase = TrackingPhase::kSuspected;
  suspected.accepted = false;
  suspected.observation_present = true;
  suspected.control_bbox = BBox{402, 302, 100, 100};
  const BBox first = display.update(suspected, target, diagnostics);
  expect_true(diagnostics.source == DisplayBoxSource::kSuspectedFrozen &&
                  std::fabs(center_x(first) - center_x(before)) < 5.0F &&
                  std::fabs(center_y(first) - center_y(before)) < 5.0F &&
                  close(center_x(suspected.control_bbox), 452.0F),
              "recognized tentative display retains detector offset without changing control");

  suspected.control_bbox = BBox{422, 322, 100, 100};
  const BBox second = display.update(suspected, target, diagnostics);
  expect_true(std::hypot(center_x(second) - center_x(first),
                         center_y(second) - center_y(first)) <= 15.01F,
              "recognized tentative center motion is bounded");

  ControllerOutput recovered = tracking_output(BBox{422, 322, 100, 100});
  AdaptiveDisplayBox confirmed = display;
  auto moved = tracking_output(BBox{452, 352, 100, 100});
  const auto resumed = confirmed.update(moved, target, diagnostics, nullptr, true);
  const float distance = std::hypot(center_x(resumed) - center_x(second),
                                    center_y(resumed) - center_y(second));
  expect_true(distance > 15.01F && distance <= 100.0F * value.display_stability_max_center_step_ratio &&
                  center_x(resumed) < 487.0F && close(moved.control_bbox.x, 452.0F),
              "confirmed appearance keeps smoothing and the ordinary step bound");
  const BBox third = display.update(recovered, target, diagnostics);
  expect_true(std::hypot(center_x(third) - center_x(second),
                         center_y(third) - center_y(second)) <= 15.01F &&
                  recovered.control_bbox.x == 422.0F,
              "recognized display resumes from its current position after suspicion");
  for (int i = 0; i < 8; ++i)
    display.update(recovered, target, diagnostics);
  expect_true(std::fabs(center_x(display.current()) - 457.0F) < 3.0F &&
                  std::fabs(center_y(display.current()) - 337.0F) < 3.0F,
              "recognized display converges to the detector-offset tracker position");
}

void test_narrow_tall_handle_filters_size_jitter() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  const BBox initial{100, 100, 55, 195};
  AdaptiveDisplayBox display(value);
  AdaptiveDisplayDiagnostics diagnostics;
  display.initialize(initial, TargetClassState{}, FrameSize{500, 500});
  display.update(tracking_output(initial), TargetClassState{}, diagnostics);
  float min_width = initial.width;
  float max_width = initial.width;
  for (int frame = 0; frame < 30; ++frame) {
    const float sign = frame % 2 ? 1.0F : -1.0F;
    const BBox noisy{100 + sign * 2.0F, 100,
                     55 + sign * 2.0F, 195 - sign * 3.0F};
    const BBox shown = display.update(tracking_output(noisy),
                                      TargetClassState{}, diagnostics);
    min_width = std::min(min_width, shown.width);
    max_width = std::max(max_width, shown.width);
  }
  expect_true(max_width - min_width < 2.0F,
              "long narrow textured target uses the size stability path");
}

void test_static_image_anchor_rejects_tracker_drift_and_releases_on_change() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  value.display_static_anchor_enabled = true;
  std::vector<std::uint8_t> pixels(400 * 400 * 3, 80);
  for (int y = 100; y < 200; ++y) {
    for (int x = 100; x < 200; ++x) {
      const std::uint8_t gray = x < 150 ? 20 : 220;
      for (int channel = 0; channel < 3; ++channel)
        pixels[(y * 400 + x) * 3 + channel] = gray;
    }
  }
  const ImageView image{pixels.data(), 400, 400, 400 * 3, 3};
  AdaptiveDisplayBox display(value);
  AdaptiveDisplayDiagnostics diagnostics;
  const BBox initial{100, 100, 100, 100};
  display.initialize(initial, TargetClassState{}, FrameSize{400, 400}, &image);
  float held_x = 0.0F;
  for (int frame = 0; frame < 30; ++frame) {
    const BBox drifting{100.0F + 2.0F * frame, 100, 100, 100};
    const BBox shown = display.update(tracking_output(drifting),
                                      TargetClassState{}, diagnostics, &image);
    if (frame == 20) held_x = shown.x;
    if (frame > 20) {
      expect_true(close(shown.x, held_x, 1e-3F) &&
                      diagnostics.source == DisplayBoxSource::kStaticImageAnchor,
                  "unchanged textured image holds display despite tracker drift");
    }
  }
  for (int y = 100; y < 200; ++y) {
    for (int x = 100; x < 200; ++x) {
      for (int channel = 0; channel < 3; ++channel)
        pixels[(y * 400 + x) * 3 + channel] = 100;
    }
  }
  display.update(tracking_output(BBox{160, 100, 100, 100}),
                 TargetClassState{}, diagnostics, &image);
  const BBox released = display.update(
      tracking_output(BBox{162, 100, 100, 100}),
      TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source != DisplayBoxSource::kStaticImageAnchor &&
                  released.x > held_x + 2.0F,
              "persistent visual change releases the static display anchor");

  std::fill(pixels.begin(), pixels.end(), 80);
  AdaptiveDisplayBox flat(value);
  flat.initialize(initial, TargetClassState{}, FrameSize{400, 400}, &image);
  for (int frame = 0; frame < 20; ++frame)
    flat.update(tracking_output(BBox{100.0F + 2.0F * frame, 100, 100, 100}),
                TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source != DisplayBoxSource::kStaticImageAnchor,
              "a textureless patch cannot establish an image anchor");

  for (int y = 100; y < 200; ++y) {
    for (int x = 100; x < 200; ++x) {
      const std::uint8_t gray = x < 150 ? 20 : 220;
      for (int channel = 0; channel < 3; ++channel)
        pixels[(y * 400 + x) * 3 + channel] = gray;
    }
  }
  const TargetClassState known = established(2, initial);
  AdaptiveDisplayBox classified(value);
  classified.initialize(initial, known, FrameSize{400, 400}, &image);
  for (int frame = 0; frame < 20; ++frame)
    classified.update(tracking_output(BBox{100.0F + 2.0F * frame,
                                            100, 100, 100}),
                      known, diagnostics, &image);
  expect_true(diagnostics.source != DisplayBoxSource::kStaticImageAnchor,
              "classified targets retain their existing display path");

  AdaptiveDisplayBox lost(value);
  lost.initialize(initial, TargetClassState{}, FrameSize{400, 400}, &image);
  for (int frame = 0; frame < 20; ++frame)
    lost.update(tracking_output(initial), TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source == DisplayBoxSource::kStaticImageAnchor,
              "unchanged image initially establishes an anchor");
  ControllerOutput searching = tracking_output(initial);
  searching.tracking_phase = TrackingPhase::kSearching;
  searching.accepted = false;
  lost.update(searching, TargetClassState{}, diagnostics, &image);
  for (int frame = 0; frame < 20; ++frame)
    lost.update(tracking_output(initial), TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source != DisplayBoxSource::kStaticImageAnchor,
              "searching retires the previous image anchor");
}

void test_static_image_anchor_releases_on_local_edge_motion() {
  using namespace nanotrack;
  auto value = config();
  value.display_center_smoothing_alpha = 1.0F;
  value.display_stability_enabled = true;
  value.display_static_anchor_enabled = true;
  std::vector<std::uint8_t> pixels(400 * 400 * 3, 80);
  for (int y = 100; y < 200; ++y) {
    for (int x = 100; x < 200; ++x) {
      const std::uint8_t gray = x < 150 ? 20 : 220;
      for (int channel = 0; channel < 3; ++channel)
        pixels[(y * 400 + x) * 3 + channel] = gray;
    }
  }
  const ImageView image{pixels.data(), 400, 400, 400 * 3, 3};
  const BBox initial{100, 100, 100, 100};
  AdaptiveDisplayBox display(value);
  AdaptiveDisplayDiagnostics diagnostics;
  display.initialize(initial, TargetClassState{}, FrameSize{400, 400}, &image);
  for (int frame = 0; frame < 20; ++frame)
    display.update(tracking_output(BBox{100.0F + 2.0F * frame, 100, 100, 100}),
                   TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source == DisplayBoxSource::kStaticImageAnchor,
              "unchanged edge establishes a display anchor");

  auto set_corner = [&](std::uint8_t gray) {
    for (int y = 100; y < 125; ++y) {
      for (int x = 100; x < 125; ++x) {
        for (int channel = 0; channel < 3; ++channel)
          pixels[(y * 400 + x) * 3 + channel] = gray;
      }
    }
  };
  // This patch changes 5% of the ROI mean but one spatial tile by 80 levels.
  set_corner(100);
  display.update(tracking_output(BBox{140, 100, 100, 100}),
                 TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source == DisplayBoxSource::kStaticImageAnchor,
              "one changed frame does not release the anchor");
  set_corner(20);
  display.update(tracking_output(BBox{142, 100, 100, 100}),
                 TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source == DisplayBoxSource::kStaticImageAnchor,
              "a recovered frame resets the release counter");
  set_corner(100);
  display.update(tracking_output(BBox{144, 100, 100, 100}),
                 TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source == DisplayBoxSource::kStaticImageAnchor,
              "local change requires confirmation");
  display.update(tracking_output(BBox{146, 100, 100, 100}),
                 TargetClassState{}, diagnostics, &image);
  expect_true(diagnostics.source != DisplayBoxSource::kStaticImageAnchor,
              "persistent local edge change releases the anchor");
}

}  // namespace

void test_detector_recovers_slightly_outside_tracker_center() {
  using namespace nanotrack;
  auto value = config();
  value.display_detector_blend_alpha = 1.0F;
  value.display_max_size_step_ratio = 1.0F;
  value.display_center_smoothing_alpha = 1.0F;
  AdaptiveDisplayBox display(value);
  const BBox tracked{100, 80, 40, 40};
  TargetClassState target = established(2, tracked);
  target.selected_candidate.reset();
  display.initialize(tracked, target, FrameSize{300, 200});
  ControllerOutput output = tracking_output(tracked);
  DetectorBatch batch;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  batch.candidates = {{BBox{80, 85, 35, 30}, 0.9F, 2}};
  AdaptiveDisplayDiagnostics diagnostics;
  batch.source_frame_id = 1;
  display.ingest(batch, output, target);
  display.update(output, target, diagnostics);
  batch.source_frame_id = 2;
  display.ingest(batch, output, target);
  display.update(output, target, diagnostics);
  expect_true(diagnostics.correction_applied,
              "consistent car detection can correct a displaced tracker center");
  // A second nearby car must still prevent an ambiguous correction.
  AdaptiveDisplayBox ambiguous(value);
  ambiguous.initialize(tracked, target, FrameSize{300, 200});
  batch.candidates.push_back({BBox{82, 85, 35, 30}, 0.9F, 2});
  batch.source_frame_id = 1;
  ambiguous.ingest(batch, output, target);
  ambiguous.update(output, target, diagnostics);
  batch.source_frame_id = 2;
  ambiguous.ingest(batch, output, target);
  ambiguous.update(output, target, diagnostics);
  expect_true(!diagnostics.correction_applied,
              "nearby ambiguous car detections do not correct the display");
}

void test_display_rejects_neighbor_across_short_axis() {
  using namespace nanotrack;
  const BBox truck{220, 178, 160, 184};
  const auto target = established(2, truck);
  for (bool guarded : {false, true}) {
    auto cfg = config();
    cfg.guarded_visual_tracking_enabled = guarded;
    AdaptiveDisplayBox display(cfg);
    display.initialize(truck, target, {800, 600});
    AdaptiveDisplayDiagnostics diag;
    DetectorBatch batch;
    batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
    const auto update = [&](int i, const BBox& box) {
      batch.candidates = {{box, 0.88F, 2}};
      batch.source_frame_id = i;
      batch.source_timestamp_ms = i * 40;
      auto output = tracking_output(truck);
      output.frame_id = i;
      output.timestamp_ms = i * 40;
      display.ingest(batch, output, target);
      display.update(output, target, diag);
    };
    const BBox neighbor{185, 360, 230, 126};
    update(1, neighbor);
    update(2, neighbor);
    expect_true(diag.correction_applied == !guarded,
                "two detections in the next lane cannot move a guarded display");
    const BBox aligned{183, 212, 234, 120};
    update(3, aligned);
    update(4, aligned);
    expect_true(diag.correction_applied, "a genuine aligned size change remains eligible");
  }
}

int main() {
  {
    using namespace nanotrack;
    const BBox target{50, 50, 64, 76};
    auto settings = config();
    AdaptiveDisplayBox legacy(settings);
    legacy.initialize(target, established(1, target), {220, 220});
    expect_true(!legacy.should_request(TrackingPhase::kTracking, 0, true),
                "legacy bicycle is not a rider");
    settings.detector_vocabulary = DetectorVocabulary::kRoad3;
    AdaptiveDisplayBox rider(settings);
    rider.initialize(target, established(1, target), {220, 220});
    expect_true(rider.should_request(TrackingPhase::kTracking, 0, true),
                "Road3 rider participates in generic refresh");
    expect_true(!rider.should_request(TrackingPhase::kSearching, 0, true),
                "rider obeys search/display exclusion");
  }
  test_display_rejects_neighbor_across_short_axis();

  test_published_axis_recovery();
  test_detector_recovers_slightly_outside_tracker_center();
  test_visible_edge_display_only_limits_the_clipped_axis();
  test_detector_envelope_and_initialization();
  test_confirmed_guard_restores_display_after_suspicion();
  test_confirmation_and_search_freeze();
  test_confirmed_detector_box_has_no_extra_margin();
  test_first_full_detector_after_recovery_does_not_double_scale();
  test_stale_display_shrink_is_bounded();
  test_car_detector_center_and_size_are_display_targets();
  test_confirmed_detector_jitter_is_smoothed();
  test_adaptive_cadence();
  test_reacquisition_rebases_display_scale();
  test_display_center_is_independent_of_tracking_smoothing();
  test_display_stability_rejects_static_jitter_and_single_spike();
  test_display_stability_follows_persistent_motion_and_scale();
  test_small_target_scene_translation();
  test_continuous_visual_display_motion();
  test_small_moving_target_does_not_lag();
  test_persistent_large_jump_is_eventually_followed();
  test_fast_motion_and_suspected_recovery_have_bounded_display_steps();
  test_recognized_suspected_retains_detector_offset();
  test_narrow_tall_handle_filters_size_jitter();
  test_static_image_anchor_rejects_tracker_drift_and_releases_on_change();
  test_static_image_anchor_releases_on_local_edge_motion();
  if (failures != 0) return 1;
  std::cout << "adaptive display box tests passed\n";
  return 0;
}
