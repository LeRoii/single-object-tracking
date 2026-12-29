#include "controller_config.hpp"
#include "long_term_types.hpp"
#include "response_baseline.hpp"
#include "target_class.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

#define private public
#include "long_term_controller.hpp"
#undef private
#include "resolved_controller_fixture.hpp"
#include "debug_telemetry.hpp"
#include "interactive_debug_overlay.hpp"
#include "tracking_log.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <tuple>

namespace {

int failures = 0;

void expect_true(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void expect_near(float actual, float expected, float tolerance,
                 const std::string& message) {
  expect_true(std::fabs(actual - expected) <= tolerance,
              message + " actual=" + std::to_string(actual) +
                  " expected=" + std::to_string(expected));
}

nanotrack::TrackerObservation reliable_observation(
    const nanotrack::SearchPlan& plan,
    nanotrack::TemplateKind kind,
    const nanotrack::BBox& bbox,
    std::uint64_t token = 1) {
  return nanotrack::TrackerObservation{
      plan.frame_id,
      plan.timestamp_ms,
      bbox,
      nanotrack::ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F},
      kind,
      token};
}

nanotrack::TrackerObservation rejected_observation(
    const nanotrack::SearchPlan& plan,
    nanotrack::TemplateKind kind,
    const nanotrack::BBox& bbox,
    std::uint64_t token = 1) {
  return nanotrack::TrackerObservation{
      plan.frame_id,
      plan.timestamp_ms,
      bbox,
      nanotrack::ResponseMetrics{0.20F, 0.20F, 1.0F, 1.0F, 0.01F},
      kind,
      token};
}

nanotrack::TrackerObservation weak_observation(
    const nanotrack::SearchPlan& plan,
    nanotrack::TemplateKind kind,
    const nanotrack::BBox& bbox,
    std::uint64_t token = 1) {
  return nanotrack::TrackerObservation{
      plan.frame_id,
      plan.timestamp_ms,
      bbox,
      nanotrack::ResponseMetrics{0.60F, 0.58F, 6.0F, 5.0F, 0.05F},
      kind,
      token};
}

std::vector<nanotrack::TrackerObservation> reliable_pair(
    const nanotrack::SearchPlan& plan,
    const nanotrack::BBox& bbox,
    std::uint64_t token) {
  return {
      reliable_observation(plan, nanotrack::TemplateKind::kAnchor, bbox, token),
      reliable_observation(plan, nanotrack::TemplateKind::kRecent, bbox, token),
  };
}

nanotrack::ControllerOutput reject_frame(nanotrack::LongTermController& controller,
                                         std::uint64_t frame_id,
                                         std::int64_t timestamp_ms,
                                         bool detector_available = false) {
  const nanotrack::SearchPlan plan =
      controller.begin_frame(frame_id, timestamp_ms, detector_available);
  return controller.finish_frame(plan, {}, std::nullopt);
}

// Removing probe scheduling, allowing one-template hits, or committing a search
// box must fail these real controller fixtures.
void start_probe_coast(nanotrack::LongTermController& controller) {
  using namespace nanotrack;
  const BBox stable{60, 40, 20, 20};
  controller.initialize(stable, 0, 0, {240, 160}, make_fixed_target_class(0, true));
  for (int id = 1; id <= 8; ++id) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    controller.finish_frame(plan, reliable_pair(plan, stable, id), std::nullopt);
  }
  const auto plan = controller.begin_frame(9, 360, true);
  expect_true(controller.finish_frame(plan,
      reliable_pair(plan, BBox{63, 40, 14, 20}, 9), std::nullopt)
      .occlusion_hold_triggered, "probe fixture enters coast at age one");
}

nanotrack::SearchPlan probe_plan(nanotrack::LongTermController& controller, int age) {
  return controller.begin_frame(8 + age, 320 + age * 40, true);
}

void advance_probe_coast(nanotrack::LongTermController& controller, int first, int last) {
  for (int age = first; age <= last; ++age) {
    const auto plan = probe_plan(controller, age);
    controller.finish_frame(plan, {}, std::nullopt);
  }
}

void test_scene_translation_requires_reliable_tracking() {
  using namespace nanotrack;
  const BBox seed{100, 70, 50, 50};
  const auto run = [&](SceneSupport support, float dx, float apce, bool mismatch, bool prior) {
    ControllerConfig config;
    config.reliable_psr = 4.2F;
    config.weak_psr = 4.0F;
    config.reliable_apce = 8.0F;
    config.reliable_peak_margin = 0.04F;
    config.weak_peak_margin = 0.02F;
    ResolvedControllerFixture c(config);
    c.initialize(seed, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    for (int i = 1; i <= 20; ++i) {
      auto plan = c.begin_frame(i, i * 33, false);
      auto clean = reliable_observation(plan, TemplateKind::kRecent, seed, i);
      clean.metrics = {0.999F, 0.94F, 8.5F, 18.0F, 0.6F};
      c.finish_frame(plan, {clean}, std::nullopt);
    }
    auto plan = c.begin_frame(21, 693, false);
    auto obs = reliable_observation(plan, TemplateKind::kRecent, seed, 21);
    obs.bbox.x += dx;
    obs.metrics = {0.999F, 0.91F, 5.7F, apce, 0.3F};
    if (prior) obs.prior_visual_bbox = seed;
    obs.scene_support = support;
    obs.appearance_unconfirmed = mismatch;
    return c.finish_frame(plan, {obs}, std::nullopt);
  };
  const auto pan = run(SceneSupport::kTranslation, 45, 15, false, true);
  expect_true(pan.accepted && pan.scene_support == SceneSupport::kTranslation && !pan.reacquired &&
              pan.tracking_phase == TrackingPhase::kTracking,
              "a verified translation preserves the reliable Recent observation");
  expect_true(!run(SceneSupport::kNone, 45, 15, false, true).accepted &&
              !run(SceneSupport::kPosition, 45, 15, false, true).accepted &&
              !run(SceneSupport::kTranslation, 45, 15, false, false).accepted,
              "high response alone and a stale scene are insufficient");
  expect_true(!run(SceneSupport::kTranslation, 45, 10, false, true).accepted &&
              !run(SceneSupport::kTranslation, 45, 15, true, true).accepted &&
              !run(SceneSupport::kTranslation, 150, 15, false, true).accepted,
              "a pan cannot bypass response, appearance or hard geometry failures");
}

void test_appearance_hold() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.uncertain_ms = 120;
  const BBox initial{100, 70, 60, 50};
  ResolvedControllerFixture controller(config);
  const auto restart = [&] {
    controller.initialize(initial, 0, 0, {640, 480}, make_fixed_target_class(2, true));
  };
  const auto step = [&](std::uint64_t frame, bool hold, BBox box) {
    auto plan = controller.begin_frame(frame, frame * 40, false);
    auto obs = reliable_observation(plan, TemplateKind::kRecent, box, frame);
    obs.appearance_unconfirmed = hold;
    return controller.finish_frame(plan, {obs}, std::nullopt);
  };
  restart();
  auto result = step(1, true, initial);
  expect_true(result.tracking_phase == TrackingPhase::kSuspected &&
                  !result.accepted && !result.control_valid &&
                  result.control_source == ControlSource::kNone &&
                  !result.template_transition && result.observation_present,
              "unconfirmed region has no trusted control or template update");
  expect_true(result.appearance_hold && !controller.unaccepted_since_ms_,
              "a reliable appearance hold must not advance detector recovery");
  result = step(2, false, initial);
  expect_true(result.tracking_phase == TrackingPhase::kTracking &&
                  result.accepted && result.control_valid,
              "appearance confirmation releases without a duplicate delay");
  restart();
  for (int i = 1; i <= 3; ++i) {
    result = step(i, true, initial);
    expect_true(!result.accepted && !result.control_valid,
                "a sustained visual hold cannot authorize control");
  }
  result = step(4, true, initial);
  expect_true(!result.accepted && result.tracking_phase == TrackingPhase::kSearching,
              "unconfirmed appearance expires at the uncertainty limit");
  restart();
  result = step(1, true, {540, 380, 60, 50});
  expect_true(!result.accepted && result.tracking_phase == TrackingPhase::kSearching,
              "the visual hold cannot mask a hard geometry failure");
  config.recognized_response_continuity_grace_enabled = true;
  ResolvedControllerFixture grace(config);
  grace.initialize(initial, 0, 0, {640, 480}, make_fixed_target_class(2, true));
  const auto plan = grace.begin_frame(1, 40, false);
  auto rejected = rejected_observation(plan, TemplateKind::kRecent, initial);
  rejected.appearance_unconfirmed = true;
  result = grace.finish_frame(plan, {rejected}, std::nullopt);
  expect_true(!result.accepted && result.tracking_phase == TrackingPhase::kSearching,
              "an unconfirmed rejected region cannot extend the provisional crop");
}

void test_external_observation_and_control_contract() {
  using namespace nanotrack;
  expect_true(std::string(to_string(TrackingPhase::kTracking)) == "TRACKING" &&
                  std::string(to_string(TrackingPhase::kSearching)) == "SEARCHING" &&
                  std::string(to_string(TrackingPhase::kInvalid)) == "INVALID",
              "tracking phases have stable external names");
  expect_true(std::string(to_string(ControlSource::kNone)) == "NONE" &&
                  std::string(to_string(ControlSource::kObservation)) == "OBSERVATION" &&
                  std::string(to_string(ControlSource::kMotionSearch)) == "MOTION_SEARCH",
              "control sources have stable external names");

  ControllerConfig config;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  config.accepted_center_smoothing_alpha = 0.5F;
  ResolvedControllerFixture controller(config);
  const BBox initial{100, 70, 100, 80};
  controller.initialize(initial, 0, 0, {400, 300});

  auto plan = controller.begin_frame(1, 40, false);
  expect_true(plan.tracking_phase == TrackingPhase::kTracking &&
                  !plan.observation_valid &&
                  plan.control_source == ControlSource::kNone,
              "pre-inference tracking plan does not claim an observation");
  const BBox observed{120, 70, 100, 80};
  auto output = controller.finish_frame(
      plan, reliable_pair(plan, observed, 1), std::nullopt);
  expect_true(output.accepted && output.observation_valid && output.control_valid &&
                  output.tracking_phase == TrackingPhase::kTracking &&
                  output.control_source == ControlSource::kObservation,
              "accepted tracker evidence publishes observation control");
  expect_true(output.tracking_bbox.x == output.control_bbox.x &&
                  output.tracking_bbox.y == output.control_bbox.y &&
                  output.tracking_bbox.width == output.control_bbox.width &&
                  output.tracking_bbox.height == output.control_bbox.height &&
                  output.tracking_bbox.x != output.display_bbox.x &&
                  output.bbox.x == output.display_bbox.x &&
                  output.bbox.y == output.display_bbox.y,
              "tracking/control box stays real while display smoothing is independent");

  plan = controller.begin_frame(2, 80, false);
  output = controller.finish_frame(plan, {}, std::nullopt);
  expect_true(!output.accepted && !output.observation_valid && !output.control_valid &&
                  output.tracking_phase == TrackingPhase::kSearching &&
                  output.control_source == ControlSource::kNone,
              "legacy rejected observation explicitly reports search without authorization");

  ControllerConfig coast_config;
  coast_config.occlusion_reference_window = 3;
  ResolvedControllerFixture coast(coast_config);
  const BBox stable{40, 30, 20, 20};
  coast.initialize(stable, 0, 0, {160, 120});
  for (std::uint64_t id = 1; id <= 3; ++id) {
    const auto stable_plan = coast.begin_frame(id, id * 40, false);
    coast.finish_frame(stable_plan, reliable_pair(stable_plan, stable, id),
                       std::nullopt);
  }
  const auto trigger_plan = coast.begin_frame(4, 160, false);
  const auto trigger = coast.finish_frame(
      trigger_plan,
      {weak_observation(trigger_plan, TemplateKind::kAnchor,
                        BBox{43, 33, 14, 14})},
      std::nullopt);
  expect_true(trigger.occlusion_hold_triggered && !trigger.observation_valid &&
                  trigger.control_valid &&
                  trigger.tracking_phase == TrackingPhase::kSearching &&
                  trigger.control_source == ControlSource::kMotionSearch,
              "authorized occlusion motion publishes search control without observation");
  const auto coast_plan = coast.begin_frame(5, 200, false);
  expect_true(coast_plan.tracking_phase == TrackingPhase::kSearching &&
                  !coast_plan.observation_valid &&
                  coast_plan.control_source == ControlSource::kMotionSearch,
              "coast search plan exposes its intended motion-control source");
  const auto coast_output = coast.finish_frame(coast_plan, {}, std::nullopt);
  expect_true(coast_output.control_valid && !coast_output.observation_valid &&
                  coast_output.control_source == ControlSource::kMotionSearch,
              "coast frame keeps observation and control validity separate");

  ControllerOutput invalid = coast_output;
  invalid.accepted = false;
  invalid.observation_valid = true;
  bool rejected_invalid_semantics = false;
  try {
    LongTermController::validate_output_semantics(invalid);
  } catch (const std::logic_error&) {
    rejected_invalid_semantics = true;
  }
  expect_true(rejected_invalid_semantics,
              "semantic validator rejects observation validity without acceptance");
}

void test_accepted_scale_deadband_smoothing_and_compatibility() {
  using namespace nanotrack;
  ControllerConfig config;
  config.max_accepted_scale_step_ratio = 0.05F;
  config.accepted_scale_deadband_ratio = 0.02F;
  config.accepted_scale_smoothing_alpha = 0.10F;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  ResolvedControllerFixture controller(config);
  controller.initialize(BBox{100, 70, 100, 80}, 0, 0, {400, 300});

  auto plan = controller.begin_frame(1, 40, false);
  auto output = controller.finish_frame(
      plan, reliable_pair(plan, BBox{99, 70.8F, 102, 78.4F}, 1), std::nullopt);
  expect_true(output.accepted && output.control_valid,
              "reliable deadband observation remains accepted");
  expect_near(output.bbox.width, 100.0F, 1e-5F,
              "exact two-percent width growth remains inside the deadband");
  expect_near(output.bbox.height, 80.0F, 1e-5F,
              "exact two-percent height shrink remains inside the deadband");
  expect_near(output.bbox.x + 0.5F * output.bbox.width, 150.0F, 1e-5F,
              "deadband preserves the raw horizontal center");
  expect_near(output.bbox.y + 0.5F * output.bbox.height, 110.0F, 1e-5F,
              "deadband preserves the raw vertical center");

  ResolvedControllerFixture rounded_boundary(config);
  rounded_boundary.initialize(BBox{100, 70, 60, 60}, 0, 0, {400, 300});
  plan = rounded_boundary.begin_frame(1, 40, false);
  output = rounded_boundary.finish_frame(
      plan, reliable_pair(plan, BBox{99.4F, 70, 61.2F, 60}, 20),
      std::nullopt);
  expect_near(output.bbox.width, 60.0F, 1e-5F,
              "float-rounded exact two-percent growth remains in the deadband");
  plan = rounded_boundary.begin_frame(2, 80, false);
  output = rounded_boundary.finish_frame(
      plan, reliable_pair(plan, BBox{100.6F, 70, 58.8F, 60}, 21),
      std::nullopt);
  expect_near(output.bbox.width, 60.0F, 1e-5F,
              "float-rounded exact two-percent shrink remains in the deadband");

  plan = rounded_boundary.begin_frame(3, 120, false);
  output = rounded_boundary.finish_frame(
      plan, reliable_pair(plan, BBox{99.3999F, 70, 61.2002F, 60}, 22),
      std::nullopt);
  expect_true(output.bbox.width > 60.0F,
              "growth just outside the rounded deadband starts smoothing");
  ResolvedControllerFixture rounded_shrink(config);
  rounded_shrink.initialize(BBox{100, 70, 60, 60}, 0, 0, {400, 300});
  plan = rounded_shrink.begin_frame(1, 40, false);
  output = rounded_shrink.finish_frame(
      plan, reliable_pair(plan, BBox{100.6001F, 70, 58.7998F, 60}, 23),
      std::nullopt);
  expect_true(output.bbox.width < 60.0F,
              "shrink just outside the rounded deadband starts smoothing");

  plan = controller.begin_frame(2, 80, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, BBox{98.5F, 69, 103, 82}, 2), std::nullopt);
  expect_near(output.bbox.width, 100.3F, 1e-4F,
              "width just outside the deadband begins a smoothed update");
  expect_near(output.bbox.height, 80.2F, 1e-4F,
              "height just outside the deadband begins a smoothed update");

  ResolvedControllerFixture growth(config);
  growth.initialize(BBox{100, 70, 100, 80}, 0, 0, {400, 300});
  plan = growth.begin_frame(1, 40, false);
  output = growth.finish_frame(
      plan, reliable_pair(plan, BBox{75, 30, 150, 160}, 3), std::nullopt);
  expect_near(output.bbox.width, 100.5F, 1e-4F,
              "five-percent outer width target is smoothed to a half-percent step");
  expect_near(output.bbox.height, 80.4F, 1e-4F,
              "five-percent outer height target is smoothed to a half-percent step");
  expect_near(output.bbox.x + 0.5F * output.bbox.width, 150.0F, 1e-5F,
              "large growth preserves the raw horizontal center");
  expect_near(output.bbox.y + 0.5F * output.bbox.height, 110.0F, 1e-5F,
              "large growth preserves the raw vertical center");

  ResolvedControllerFixture shrink(config);
  shrink.initialize(BBox{100, 70, 100, 80}, 0, 0, {400, 300});
  plan = shrink.begin_frame(1, 40, false);
  output = shrink.finish_frame(
      plan, reliable_pair(plan, BBox{125, 90, 50, 40}, 4), std::nullopt);
  expect_near(output.bbox.width, 99.5F, 1e-4F,
              "large shrink is smoothed to a half-percent width step");
  expect_near(output.bbox.height, 79.6F, 1e-4F,
              "large shrink is smoothed to a half-percent height step");

  float previous_width = 100.5F;
  for (int frame = 2; frame <= 200; ++frame) {
    plan = growth.begin_frame(frame, frame * 40, false);
    output = growth.finish_frame(
        plan, reliable_pair(plan, BBox{75, 30, 150, 160}, frame + 10),
        std::nullopt);
    expect_true(output.bbox.width + 1e-5F >= previous_width &&
                    output.bbox.width - previous_width <=
                        previous_width * 0.005F + 1e-4F,
                "persistent growth converges monotonically within the half-percent cap");
    previous_width = output.bbox.width;
  }
  expect_true(std::fabs(output.bbox.width - 150.0F) / output.bbox.width <=
                  0.020001F,
              "persistent real scale change converges until it reaches the deadband");

  ResolvedControllerFixture edge(config);
  edge.initialize(BBox{100, 70, 100, 80}, 0, 0, {400, 300});
  plan = edge.begin_frame(1, 40, false);
  output = edge.finish_frame(
      plan, reliable_pair(plan, BBox{0, 0, 20, 20}, 1), std::nullopt);
  expect_true(output.accepted && output.bbox.x == 0.0F && output.bbox.y == 0.0F &&
                  output.bbox.x + output.bbox.width <= 400.0F &&
                  output.bbox.y + output.bbox.height <= 300.0F,
              "smoothed scale remains frame-safe through the centering helper");

  config.max_accepted_scale_step_ratio = 1.0F;
  config.accepted_scale_deadband_ratio = 0.0F;
  config.accepted_scale_smoothing_alpha = 1.0F;
  ResolvedControllerFixture unrestricted(config);
  unrestricted.initialize(BBox{40, 30, 20, 10}, 0, 0, {240, 160});
  plan = unrestricted.begin_frame(1, 40, false);
  output = unrestricted.finish_frame(
      plan, reliable_pair(plan, BBox{70, 50, 60, 40}, 1), std::nullopt);
  expect_true(output.accepted && output.bbox.width == 60.0F &&
                  output.bbox.height == 40.0F,
              "scale-step ratio one preserves legacy unrestricted acceptance");
}

nanotrack::ControllerConfig temporal_scale_config() {
  nanotrack::ControllerConfig config;
  config.max_accepted_scale_step_ratio = 0.05F;
  config.accepted_scale_deadband_ratio = 0.02F;
  config.accepted_scale_smoothing_alpha = 0.10F;
  config.accepted_scale_median_window_frames = 5;
  config.accepted_scale_direction_confirm_frames = 3;
  config.accepted_scale_output_hysteresis_px = 0.75F;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  return config;
}

nanotrack::ControllerOutput accept_scale_frame(
    nanotrack::LongTermController& controller, int frame,
    const nanotrack::BBox& bbox, std::uint64_t token = 1) {
  const auto plan = controller.begin_frame(frame, frame * 40, false);
  return controller.finish_frame(plan, reliable_pair(plan, bbox, token),
                                 std::nullopt);
}

void test_temporal_scale_window_direction_and_hysteresis() {
  using namespace nanotrack;
  const ControllerConfig config = temporal_scale_config();
  ResolvedControllerFixture delayed(config);
  delayed.initialize(BBox{200, 150, 200, 100}, 0, 0, {1000, 600});
  const BBox growth{100, 150, 400, 100};
  ControllerOutput output;
  for (int frame = 1; frame <= 6; ++frame) {
    output = accept_scale_frame(delayed, frame, growth, frame);
    expect_near(output.bbox.width, 200.0F, 1e-5F,
                "window fill and first two full-window directions hold scale");
  }
  output = accept_scale_frame(delayed, 7, growth, 7);
  expect_near(output.bbox.width, 201.0F, 1e-5F,
              "third consecutive full-window growth median advances one pixel");
  expect_near(output.bbox.x + 0.5F * output.bbox.width, 300.0F, 1e-5F,
              "temporal filtering preserves the accepted raw center");

  ResolvedControllerFixture alternating(config);
  alternating.initialize(BBox{100, 80, 100, 48}, 0, 0, {500, 300});
  for (int frame = 1; frame <= 20; ++frame) {
    const float height = frame % 2 == 0 ? 48.0F : 49.0F;
    output = accept_scale_frame(
        alternating, frame, BBox{100, 104.0F - 0.5F * height, 100, height},
        100 + frame);
    expect_near(output.bbox.height, 48.0F, 1e-5F,
                "alternating 48/49 accepted heights do not chatter");
  }

  ControllerConfig boundary = config;
  boundary.accepted_scale_median_window_frames = 1;
  boundary.accepted_scale_direction_confirm_frames = 1;
  boundary.accepted_scale_deadband_ratio = 0.0F;
  ResolvedControllerFixture just_inside(boundary);
  just_inside.initialize(BBox{100, 80, 149, 80}, 0, 0, {600, 400});
  output = accept_scale_frame(just_inside, 1, BBox{24.5F, 80, 300, 80});
  expect_near(output.bbox.width, 149.0F, 1e-5F,
              "filtered movement just inside 0.75 pixels holds emitted size");

  ResolvedControllerFixture exact_boundary(boundary);
  exact_boundary.initialize(BBox{100, 80, 150, 80}, 0, 0, {600, 400});
  output = accept_scale_frame(exact_boundary, 1, BBox{25, 80, 300, 80});
  expect_near(output.bbox.width, 151.0F, 1e-5F,
              "exact 0.75-pixel boundary advances one emitted pixel");

  ControllerConfig zero_hysteresis = config;
  zero_hysteresis.accepted_scale_output_hysteresis_px = 0.0F;
  ResolvedControllerFixture monotonic(zero_hysteresis);
  monotonic.initialize(BBox{100, 80, 100, 80}, 0, 0, {600, 400});
  float previous = 100.0F;
  for (int frame = 1; frame <= 40; ++frame) {
    output = accept_scale_frame(monotonic, frame, BBox{50, 80, 200, 80});
    expect_true(output.bbox.width + 1e-5F >= previous,
                "zero-hysteresis temporal growth cannot reverse");
    previous = output.bbox.width;
  }
}

void test_temporal_scale_persistence_and_state_isolation() {
  using namespace nanotrack;
  const ControllerConfig config = temporal_scale_config();
  ResolvedControllerFixture sustained(config);
  sustained.initialize(BBox{200, 150, 200, 160}, 0, 0, {1000, 700});
  float previous_width = 200.0F;
  float previous_height = 160.0F;
  ControllerOutput output;
  for (int frame = 1; frame <= 600; ++frame) {
    const BBox raw{100, 190, 400, 80};
    output = accept_scale_frame(sustained, frame, raw, frame);
    expect_true(output.bbox.width + 1e-5F >= previous_width &&
                    output.bbox.width - previous_width <= 1.00001F &&
                    output.bbox.height <= previous_height + 1e-5F &&
                    previous_height - output.bbox.height <= 1.00001F,
                "persistent scale change moves monotonically by at most one pixel");
    expect_near(output.bbox.x + 0.5F * output.bbox.width, 300.0F, 1e-5F,
                "persistent width response preserves raw center");
    expect_near(output.bbox.y + 0.5F * output.bbox.height, 230.0F, 1e-5F,
                "persistent height response preserves raw center");
    previous_width = output.bbox.width;
    previous_height = output.bbox.height;
  }
  expect_true(output.bbox.width > 200.0F && output.bbox.height < 160.0F,
              "persistent growth and shrink evidence eventually changes output");
  expect_true(std::fabs(output.bbox.width - 400.0F) <= 400.0F * 0.02F + 0.75F &&
                  std::fabs(output.bbox.height - 80.0F) <= 80.0F * 0.02F + 0.75F,
              "persistent scale evidence converges through emission backlog");

  ResolvedControllerFixture frozen(config);
  frozen.initialize(BBox{200, 150, 200, 100}, 0, 0, {1000, 600});
  const BBox growth{100, 150, 400, 100};
  for (int frame = 1; frame <= 4; ++frame) {
    accept_scale_frame(frozen, frame, growth, frame);
  }
  auto gap_plan = frozen.begin_frame(5, 200, false);
  output = frozen.finish_frame(gap_plan, {}, std::nullopt);
  expect_true(!output.accepted, "fixture creates a nonaccepted scale gap");
  frozen.loss_start_ms_.reset();
  frozen.mode_ = TrackingMode::kTracking;
  for (int frame = 6; frame <= 8; ++frame) {
    output = accept_scale_frame(frozen, frame, growth, frame);
    expect_near(output.bbox.width, frame < 8 ? 200.0F : 201.0F, 1e-5F,
                "nonaccepted gap adds no sample and preserves prior history");
  }

  ResolvedControllerFixture aborted(config);
  aborted.initialize(BBox{200, 150, 200, 100}, 0, 0, {1000, 600});
  for (int frame = 1; frame <= 4; ++frame) {
    accept_scale_frame(aborted, frame, growth, 20 + frame);
  }
  const auto abort_plan = aborted.begin_frame(5, 200, false);
  (void)abort_plan;
  aborted.abort_frame();
  for (int frame = 6; frame <= 8; ++frame) {
    output = accept_scale_frame(aborted, frame, growth, 30 + frame);
    expect_near(output.bbox.width, frame < 8 ? 200.0F : 201.0F, 1e-5F,
                "aborted frame adds no sample and preserves prior history");
  }

  ResolvedControllerFixture recovery(config);
  recovery.initialize(BBox{200, 150, 200, 100}, 0, 0, {1000, 600});
  for (int frame = 1; frame <= 6; ++frame) {
    accept_scale_frame(recovery, frame, growth, 50 + frame);
  }
  reject_frame(recovery, 7, 280);
  accept_scale_frame(recovery, 8, growth, 58);
  output = accept_scale_frame(recovery, 9, growth, 59);
  expect_true(output.accepted && !output.reacquired,
              "short confirmation returns to tracking without a recovery reset");
  expect_near(output.bbox.width, 201.0F, 1e-5F,
              "short confirmation preserves accepted scale history");

  ControllerConfig compatibility = config;
  compatibility.max_accepted_scale_step_ratio = 1.0F;
  compatibility.accepted_scale_deadband_ratio = 0.0F;
  compatibility.accepted_scale_smoothing_alpha = 1.0F;
  compatibility.accepted_scale_median_window_frames = 1;
  compatibility.accepted_scale_direction_confirm_frames = 1;
  compatibility.accepted_scale_output_hysteresis_px = 0.0F;
  ResolvedControllerFixture direct(compatibility);
  direct.initialize(BBox{40, 30, 20, 10}, 0, 0, {240, 160});
  output = accept_scale_frame(direct, 1, BBox{70, 50, 60, 40});
  expect_true(output.bbox.width == 60.0F && output.bbox.height == 40.0F,
              "1/1/0 temporal settings emit raw accepted dimensions exactly");
}

nanotrack::ControllerConfig center_filter_config() {
  nanotrack::ControllerConfig config;
  config.accepted_center_smoothing_alpha = 0.35F;
  config.accepted_center_max_correction_ratio = 0.25F;
  config.max_center_distance = 100.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  config.max_reacquisition_center_distance = 100.0F;
  return config;
}

float center_x(const nanotrack::BBox& bbox) {
  return bbox.x + 0.5F * bbox.width;
}

float center_y(const nanotrack::BBox& bbox) {
  return bbox.y + 0.5F * bbox.height;
}

void test_motion_aware_accepted_center_filter() {
  using namespace nanotrack;
  const BBox initial{80, 80, 40, 40};

  ControllerConfig compatibility = center_filter_config();
  compatibility.accepted_center_smoothing_alpha = 1.0F;
  compatibility.accepted_center_max_correction_ratio = 0.0F;
  ResolvedControllerFixture direct(compatibility);
  direct.initialize(initial, 0, 0, {400, 300});
  auto plan = direct.begin_frame(1, 40, false);
  const BBox direct_raw{110, 70, 40, 40};
  auto output = direct.finish_frame(
      plan, reliable_pair(plan, direct_raw, 1), std::nullopt);
  expect_true(output.accepted && output.selected_observation_bbox.has_value(),
              "accepted output retains the selected raw bbox");
  expect_near(center_x(output.bbox), 130.0F, 1e-5F,
              "1/0 center compatibility emits the exact raw horizontal center");
  expect_near(center_y(output.bbox), 90.0F, 1e-5F,
              "1/0 center compatibility emits the exact raw vertical center");
  expect_near(output.center_innovation_x, 30.0F, 1e-5F,
              "compatibility diagnostics retain raw horizontal innovation");
  expect_near(output.center_correction_x, 30.0F, 1e-5F,
              "compatibility diagnostics report the full applied correction");
  expect_true(!output.center_correction_limited,
              "zero correction ratio disables limiting");

  ResolvedControllerFixture alternating(center_filter_config());
  alternating.initialize(initial, 0, 0, {400, 300});
  float previous_final = center_x(initial);
  float maximum_final_step = 0.0F;
  for (int frame = 1; frame <= 12; ++frame) {
    plan = alternating.begin_frame(frame, frame * 40, false);
    const float raw_center = frame % 2 == 0 ? 80.0F : 120.0F;
    const BBox raw{raw_center - 20.0F, 80, 40, 40};
    output = alternating.finish_frame(
        plan, reliable_pair(plan, raw, 10 + frame), std::nullopt);
    maximum_final_step =
        std::max(maximum_final_step, std::fabs(center_x(output.bbox) - previous_final));
    previous_final = center_x(output.bbox);
  }
  expect_true(maximum_final_step < 10.0F,
              "motion-aware blend materially reduces alternating forty-pixel raw steps");

  ResolvedControllerFixture exact_limit(center_filter_config());
  exact_limit.initialize(initial, 0, 0, {400, 300});
  plan = exact_limit.begin_frame(1, 40, false);
  output = exact_limit.finish_frame(
      plan, reliable_pair(plan, BBox{90, 80, 40, 40}, 30), std::nullopt);
  expect_near(output.center_innovation_x, 10.0F, 1e-5F,
              "exact limit fixture has a ten-pixel innovation");
  expect_near(output.center_correction_x, 3.5F, 1e-5F,
              "exact limit applies alpha after preserving the full innovation");
  expect_true(!output.center_correction_limited,
              "innovation exactly at the target-relative limit is not clipped");

  ResolvedControllerFixture over_limit(center_filter_config());
  over_limit.initialize(initial, 0, 0, {400, 300});
  plan = over_limit.begin_frame(1, 40, false);
  output = over_limit.finish_frame(
      plan, reliable_pair(plan, BBox{90.001F, 80, 40, 40}, 31),
      std::nullopt);
  expect_near(center_x(output.tracking_bbox), 110.001F, 1e-4F,
              "tracking state follows the accepted raw center without display limiting");
  expect_near(center_y(output.tracking_bbox), 100.0F, 1e-5F,
              "tracking state preserves the accepted raw vertical center");
  expect_true(output.control_bbox.x == output.tracking_bbox.x &&
                  output.control_bbox.y == output.tracking_bbox.y &&
                  output.control_bbox.width == output.tracking_bbox.width &&
                  output.control_bbox.height == output.tracking_bbox.height,
              "authorized control box uses the fast tracking state");
  expect_true(output.display_bbox.x == output.bbox.x &&
                  output.display_bbox.y == output.bbox.y &&
                  output.display_bbox.width == output.bbox.width &&
                  output.display_bbox.height == output.bbox.height,
              "legacy bbox remains the smoothed display box");
  expect_true(center_x(output.display_bbox) < center_x(output.tracking_bbox),
              "display smoothing cannot slow the tracking feedback state");
  expect_near(output.center_innovation_x, 10.001F, 1e-4F,
              "over-limit diagnostics retain the unbounded raw innovation");
  expect_near(output.center_correction_x, 3.5F, 1e-4F,
              "over-limit innovation is isotropically bounded before blending");
  expect_near(output.center_correction_y, 0.0F, 1e-5F,
              "horizontal limiting does not invent vertical correction");
  expect_true(output.center_correction_limited,
              "just-over-boundary innovation reports limiting");
  expect_true(output.accepted_observation_path ==
                  AcceptedObservationPath::kDirect,
              "ordinary reliable tracking reports the direct acceptance path");

  ResolvedControllerFixture diagonal(center_filter_config());
  diagonal.initialize(initial, 0, 0, {400, 300});
  plan = diagonal.begin_frame(1, 40, false);
  output = diagonal.finish_frame(
      plan, reliable_pair(plan, BBox{96, 92, 40, 40}, 32), std::nullopt);
  expect_true(output.center_correction_limited,
              "large diagonal innovation activates one vector-magnitude bound");
  expect_near(std::hypot(output.center_correction_x, output.center_correction_y),
              3.5F, 1e-4F,
              "isotropic correction magnitude equals alpha times the ten-pixel bound");
  expect_near(output.center_correction_x / output.center_correction_y,
              8.0F / 6.0F, 1e-4F,
              "isotropic limiting preserves innovation direction");

  ResolvedControllerFixture moving(center_filter_config());
  moving.initialize(initial, 0, 0, {500, 300});
  float moving_center = center_x(initial);
  for (int frame = 1; frame <= 8; ++frame) {
    plan = moving.begin_frame(frame, frame * 40, false);
    const float raw_center = 100.0F + 5.0F * frame;
    output = moving.finish_frame(
        plan,
        reliable_pair(plan, BBox{raw_center - 20.0F, 80, 40, 40}, 40 + frame),
        std::nullopt);
    expect_true(center_x(output.bbox) > moving_center,
                "persistent same-direction measurements advance every accepted frame");
    moving_center = center_x(output.bbox);
  }
  expect_true(moving_center > 110.0F,
              "motion-aware filtering follows sustained target motion with bounded lag");

  ResolvedControllerFixture tiny(center_filter_config());
  tiny.initialize(BBox{50, 50, 1, 1}, 0, 0, {100, 100});
  plan = tiny.begin_frame(1, 40, false);
  output = tiny.finish_frame(
      plan, reliable_pair(plan, BBox{51, 51, 1, 1}, 60), std::nullopt);
  expect_true(std::isfinite(output.bbox.x) && std::isfinite(output.bbox.y) &&
                  output.bbox.width == 1.0F && output.bbox.height == 1.0F,
              "one-pixel target produces a finite positive bounded correction");

  ResolvedControllerFixture edge(center_filter_config());
  edge.initialize(BBox{90, 90, 10, 10}, 0, 0, {100, 100});
  plan = edge.begin_frame(1, 40, false);
  output = edge.finish_frame(
      plan, reliable_pair(plan, BBox{0, 0, 10, 10}, 61), std::nullopt);
  expect_true(output.bbox.x >= 0.0F && output.bbox.y >= 0.0F &&
                  output.bbox.x + output.bbox.width <= 100.0F &&
                  output.bbox.y + output.bbox.height <= 100.0F,
              "center state estimation remains frame-safe near an image edge");

  ResolvedControllerFixture isolated(center_filter_config());
  isolated.initialize(initial, 0, 0, {400, 300});
  plan = isolated.begin_frame(1, 40, false);
  output = isolated.finish_frame(
      plan,
      {rejected_observation(plan, TemplateKind::kAnchor, BBox{130, 80, 40, 40})},
      std::nullopt);
  expect_true(!output.accepted && !output.selected_observation_bbox.has_value() &&
                  output.center_correction_x == 0.0F &&
                  output.center_correction_y == 0.0F &&
                  isolated.current_bbox().x == initial.x,
              "rejected observations cannot apply or publish a center correction");
  isolated.begin_frame(2, 80, false);
  isolated.abort_frame();
  expect_true(isolated.current_bbox().x == initial.x &&
                  isolated.current_bbox().y == initial.y,
              "aborting an open frame cannot mutate the accepted center state");

  ResolvedControllerFixture short_confirmation(center_filter_config());
  short_confirmation.initialize(initial, 0, 0, {400, 300});
  reject_frame(short_confirmation, 1, 40);
  const BBox short_confirmed_raw{120, 80, 40, 40};
  plan = short_confirmation.begin_frame(2, 80, false);
  output = short_confirmation.finish_frame(
      plan, reliable_pair(plan, short_confirmed_raw, 68), std::nullopt);
  expect_true(!output.accepted,
              "first reliable short-gap hit only enters confirmation");
  plan = short_confirmation.begin_frame(3, 120, false);
  output = short_confirmation.finish_frame(
      plan, reliable_pair(plan, short_confirmed_raw, 69), std::nullopt);
  expect_true(output.accepted && !output.reacquired &&
                  output.center_correction_limited &&
                  output.accepted_observation_path ==
                      AcceptedObservationPath::kShortConfirmation,
              "short uncertain confirmation remains on the bounded center path");
  expect_true(center_x(output.bbox) < center_x(short_confirmed_raw) &&
                  center_x(output.bbox) > center_x(initial),
              "short uncertain confirmation blends instead of snapping to raw center");
  plan = short_confirmation.begin_frame(4, 160, false);
  output = short_confirmation.finish_frame(
      plan, reliable_pair(plan, short_confirmed_raw, 70), std::nullopt);
  expect_true(output.accepted && !output.reacquired &&
                  short_confirmation.confirmations_.empty(),
              "short confirmation clears loss state for ordinary direct tracking");

  ResolvedControllerFixture recovery(center_filter_config());
  recovery.initialize(initial, 0, 0, {400, 300});
  reject_frame(recovery, 1, 40);
  recovery.motion_.velocity_x_ = 100.0F;
  const BBox recovered_raw{120, 80, 40, 40};
  plan = recovery.begin_frame(2, 240, false);
  expect_true(plan.mode == TrackingMode::kLocalRecovery,
              "stale-motion recovery fixture reaches local recovery");
  output = recovery.finish_frame(
      plan, reliable_pair(plan, recovered_raw, 70), std::nullopt);
  expect_true(!output.accepted,
              "first reliable recovery hit only enters confirmation");
  plan = recovery.begin_frame(3, 280, false);
  output = recovery.finish_frame(
      plan, reliable_pair(plan, recovered_raw, 71), std::nullopt);
  expect_true(output.accepted && output.reacquired &&
                  output.accepted_observation_path ==
                      AcceptedObservationPath::kLocalOrDeeperRecovery,
              "second consistent recovery hit confirms reacquisition");
  expect_near(center_x(output.bbox), center_x(recovered_raw), 1e-5F,
              "confirmed reacquisition uses the raw center instead of stale prediction");
  expect_near(center_y(output.bbox), center_y(recovered_raw), 1e-5F,
              "confirmed reacquisition resets both center coordinates from raw evidence");
}

void test_ordinary_recovery_uses_fixed_center_gate() {
  using namespace nanotrack;
  ControllerConfig config;
  config.max_reacquisition_center_distance = 0.75F;
  config.max_center_distance = 1.50F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  ResolvedControllerFixture controller(config);
  const BBox stable{40, 40, 20, 20};
  const BBox in_view_recovery{48, 40, 20, 20};
  const BBox center_jump{56, 40, 20, 20};
  controller.initialize(stable, 0, 0, {240, 160});

  auto output = reject_frame(controller, 1, 40);
  expect_true(!output.accepted && !output.control_valid,
              "recovery fixture first enters an unaccepted interval");
  auto plan = controller.begin_frame(2, 80, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, in_view_recovery, 2), std::nullopt);
  expect_true(!output.accepted && controller.confirmations_.size() == 1 &&
                  output.normalized_center_residual <= 0.453F,
              "observed in-view residual can enter ordinary confirmation");

  plan = controller.begin_frame(3, 120, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, center_jump, 3), std::nullopt);
  expect_true(!output.accepted && controller.confirmations_.empty() &&
                  output.quality == QualityLevel::kReliable &&
                  output.normalized_center_residual > 0.75F,
              "fixed center gate clears a reliable but displaced recovery hit");

  plan = controller.begin_frame(4, 160, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, in_view_recovery, 4), std::nullopt);
  expect_true(!output.accepted && controller.confirmations_.size() == 1,
              "first good hit after a center jump starts a fresh queue");
  plan = controller.begin_frame(5, 200, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, in_view_recovery, 5), std::nullopt);
  expect_true(output.accepted && !output.reacquired && output.control_valid,
              "two fresh in-view hits complete short confirmation without reset");

  ResolvedControllerFixture template_conflict(config);
  template_conflict.initialize(stable, 0, 0, {240, 160});
  plan = template_conflict.begin_frame(1, 40, false);
  const std::vector<TrackerObservation> conflicting{
      reliable_observation(plan, TemplateKind::kAnchor, center_jump, 9),
      reliable_observation(plan, TemplateKind::kRecent,
                           BBox{40, 60, 20, 20}, 9)};
  output = template_conflict.finish_frame(plan, conflicting, std::nullopt);
  expect_true(!output.accepted && template_conflict.confirmations_.empty() &&
                  output.normalized_center_residual > 0.75F,
              "template-conflict confirmation also uses the fixed center gate");

  config.max_reacquisition_center_distance = 0.0F;
  ResolvedControllerFixture compatibility(config);
  compatibility.initialize(stable, 0, 0, {240, 160});
  reject_frame(compatibility, 1, 40);
  for (int frame : {2, 3}) {
    plan = compatibility.begin_frame(frame, frame * 40, false);
    output = compatibility.finish_frame(
        plan, reliable_pair(plan, center_jump, frame), std::nullopt);
  }
  expect_true(output.accepted && !output.reacquired,
              "zero sentinel preserves the confirmation gate without forcing reset");
}

void test_loss_freezes_scale_and_recovery_uses_limited_bbox() {
  using namespace nanotrack;
  ControllerConfig config;
  config.uncertain_ms = 80;
  config.max_accepted_scale_step_ratio = 0.05F;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  ResolvedControllerFixture controller(config);
  controller.initialize(BBox{40, 30, 20, 10}, 0, 0, {240, 160});

  auto plan = controller.begin_frame(1, 40, false);
  auto output = controller.finish_frame(
      plan, reliable_pair(plan, BBox{50, 40, 40, 20}, 1), std::nullopt);
  expect_near(output.bbox.width, 21.0F, 1e-5F,
              "fixture establishes a limited last accepted width");
  expect_true(controller.motion_.velocity_width_ != 0.0F &&
                  controller.motion_.velocity_height_ != 0.0F,
              "fixture establishes nonzero scale velocity before loss");

  plan = controller.begin_frame(2, 80, false);
  const float first_predicted_center_x =
      plan.predicted_bbox.x + 0.5F * plan.predicted_bbox.width;
  output = controller.finish_frame(plan, {}, std::nullopt);
  expect_true(!output.accepted && !output.control_valid &&
                  controller.motion_.scale_frozen(),
              "first unaccepted frame freezes motion scale without authorizing control");
  expect_near(output.bbox.width, 21.0F, 1e-5F,
              "first unaccepted output restores the last accepted width");
  expect_near(output.bbox.height, 10.5F, 1e-5F,
              "first unaccepted output restores the last accepted height");
  expect_near(output.bbox.x + 0.5F * output.bbox.width,
              first_predicted_center_x, 1e-5F,
              "scale freeze retains the motion-predicted center");

  plan = controller.begin_frame(3, 120, false);
  const float second_predicted_center_x =
      plan.predicted_bbox.x + 0.5F * plan.predicted_bbox.width;
  output = controller.finish_frame(plan, {}, std::nullopt);
  expect_near(output.bbox.width, 21.0F, 1e-5F,
              "repeated recovery prediction keeps frozen width");
  expect_near(output.bbox.height, 10.5F, 1e-5F,
              "repeated recovery prediction keeps frozen height");
  expect_true(std::fabs(second_predicted_center_x - first_predicted_center_x) >
                  1e-5F,
              "frozen scale does not freeze center motion");

  const BBox recovery_observation{80, 55, 40, 30};
  plan = controller.begin_frame(4, 160, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, recovery_observation, 4), std::nullopt);
  expect_true(!output.accepted && controller.confirmations_.size() == 1 &&
                  controller.motion_.scale_frozen(),
              "first reliable recovery hit remains unaccepted and frozen");
  expect_near(output.bbox.width, 21.0F, 1e-5F,
              "unconfirmed enlarged-crop scale cannot change final width");

  plan = controller.begin_frame(5, 200, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, recovery_observation, 5), std::nullopt);
  expect_true(output.accepted && output.reacquired && output.control_valid &&
                  !controller.motion_.scale_frozen(),
              "second consistent recovery hit accepts and unfreezes stabilized scale");
  expect_near(output.bbox.width, 22.05F, 1e-4F,
              "accepted recovery width is limited to five percent");
  expect_near(output.bbox.height, 11.025F, 1e-4F,
              "accepted recovery height is limited to five percent");
  expect_near(output.bbox.x + 0.5F * output.bbox.width, 100.0F, 1e-5F,
              "accepted recovery keeps the observed horizontal center");
  expect_near(output.bbox.y + 0.5F * output.bbox.height, 70.0F, 1e-5F,
              "accepted recovery keeps the observed vertical center");
  expect_true(controller.current_bbox_.x == output.tracking_bbox.x &&
                  controller.current_bbox_.y == output.tracking_bbox.y &&
                  controller.current_bbox_.width == output.tracking_bbox.width &&
                  controller.current_bbox_.height == output.tracking_bbox.height &&
                  controller.motion_.current_bbox().x == output.tracking_bbox.x &&
                  controller.motion_.current_bbox().y == output.tracking_bbox.y &&
                  controller.motion_.current_bbox().width == output.tracking_bbox.width &&
                  controller.motion_.current_bbox().height == output.tracking_bbox.height,
              "accepted recovery installs the fast tracking box into controller and motion state");
}

void test_suspicion_event_pulses_are_single_shot() {
  using namespace nanotrack;
  ResolvedControllerFixture controller{ControllerConfig{}};
  DebugTelemetry telemetry(1000);
  const BBox stable{60, 40, 20, 20};
  controller.initialize(stable, 0, 0, {240, 160}, make_fixed_target_class(0, true));
  const auto process = [&](const std::vector<TrackerObservation>& observations,
                           const SearchPlan& plan) {
    RuntimeFrameResult frame;
    frame.plan = plan;
    frame.observations = observations;
    frame.output = controller.finish_frame(plan, observations, std::nullopt);
    const auto events = telemetry.frame_events(frame, 1, false);
    std::size_t starts = 0, clears = 0;
    for (const auto& event : events) {
      starts += event.find("event=occlusion_suspicion_start ") != std::string::npos;
      clears += event.find("event=occlusion_suspicion_clear ") != std::string::npos;
    }
    return std::make_tuple(frame.output, starts, clears);
  };
  for (int id = 1; id <= 8; ++id) {
    auto plan = controller.begin_frame(id, id * 40, false);
    process(reliable_pair(plan, stable, id), plan);
  }
  auto plan = controller.begin_frame(9, 360, false);
  auto [trigger, starts, clears] = process(reliable_pair(plan, BBox{63, 40, 14, 20}, 9), plan);
  expect_true(trigger.occlusion_hold_triggered && trigger.occlusion_suspicion_started &&
                  starts == 1 && clears == 0,
              "severe trigger emits exactly one suspicion start at age one");
  for (int age = 2; age <= 12; ++age) {
    plan = probe_plan(controller, age);
    auto [output, frame_starts, frame_clears] = process({}, plan);
    expect_true(output.occlusion_coast_age_frames == static_cast<std::size_t>(age) &&
                    output.control_valid && !output.occlusion_suspicion_started &&
                    frame_starts == 0 && frame_clears == 0,
                "each hold frame keeps motion control without repeating pulses");
  }
  for (int id = 21; id <= 23; ++id) {
    plan = controller.begin_frame(id, id * 40, false);
    auto observations = std::vector<TrackerObservation>{
        weak_observation(plan, TemplateKind::kAnchor, stable, id),
        weak_observation(plan, TemplateKind::kRecent, stable, id)};
    auto [output, frame_starts, frame_clears] = process(observations, plan);
    expect_true(output.mode == TrackingMode::kLocalRecovery &&
                    !output.occlusion_suspicion_started && frame_starts == 0 &&
                    frame_clears == 0 &&
                    output.occlusion_reference_width == 20 &&
                    output.occlusion_trigger_reason == OcclusionTriggerReason::kSevereWidth,
                "selected recovery observations preserve reference without replaying pulses");
  }

  ResolvedControllerFixture clean{ControllerConfig{}};
  DebugTelemetry clean_telemetry(1000);
  clean.initialize(stable, 0, 0, {240, 160}, make_fixed_target_class(0, true));
  for (int id = 1; id <= 12; ++id) {
    auto clean_plan = clean.begin_frame(id, id * 40, false);
    const auto bbox = id == 9 ? BBox{60.4F, 40, 19.2F, 20} : stable;
    auto observations = reliable_pair(clean_plan, bbox, id);
    RuntimeFrameResult frame;
    frame.plan = clean_plan;
    frame.observations = observations;
    frame.output = clean.finish_frame(clean_plan, observations, std::nullopt);
    const auto events = clean_telemetry.frame_events(frame, 1, false);
    std::size_t clear_count = 0;
    for (const auto& event : events)
      clear_count += event.find("event=occlusion_suspicion_clear ") != std::string::npos;
    expect_true(clear_count == static_cast<std::size_t>(id == 11) &&
                    frame.output.occlusion_suspicion_cleared == (id == 11),
                "normal clean observations emit the clear pulse exactly once");
    if (id == 11) {
      expect_true(!clean.occlusion_decision_.suspicion_cleared,
                  "published clear pulse is consumed from the retained decision");
    }
  }
}

void test_coast_generation_provenance() {
  using namespace nanotrack;
  ResolvedControllerFixture controller(ControllerConfig{});
  start_probe_coast(controller);  // Generation 0 was invalidated by coast.
  advance_probe_coast(controller, 2, 4);
  auto plan = probe_plan(controller, 5);
  controller.finish_frame(plan, reliable_pair(plan, {60, 40, 20, 20}, 13), std::nullopt);
  plan = probe_plan(controller, 6);
  expect_true(controller.finish_frame(plan, reliable_pair(plan, {60, 40, 20, 20}, 14),
                                      std::nullopt).reacquired,
              "provenance fixture recovers before a second coast");
  for (int frame = 15; frame <= 22; ++frame) {
    plan = controller.begin_frame(frame, frame * 40, false);
    controller.finish_frame(plan, reliable_pair(plan, {60, 40, 20, 20}, frame), std::nullopt);
  }
  plan = controller.begin_frame(23, 920, false);
  expect_true(controller.finish_frame(plan, reliable_pair(plan, {63, 40, 14, 20}, 23),
                                      std::nullopt).occlusion_hold_triggered,
              "second coast invalidates generation one without forgetting generation zero");
  std::uint64_t frame = 24;
  for (std::uint64_t generation : {0, 1, 99}) {
    plan = controller.begin_frame(frame, frame * 40, false);
    // Feed stale and forged identities: coast provenance must beat age/frame
    // mismatch, while an unrelated future generation stays GENERATION_INVALIDATED.
    DetectorBatch batch{1, 1, {{{60, 40, 20, 20}, 0.99F, 0}}};
    batch.generation = generation;
    const auto output = controller.finish_frame(plan, {}, batch);
    expect_true(output.detector_candidate_diagnostics[0].rejection ==
                    (generation == 99 ? DetectorCandidateRejection::kGenerationInvalidated :
                                        DetectorCandidateRejection::kHoldInvalidated) &&
                    output.detector_candidates_queued == 0,
                "coast provenance survives earlier recovery and multiple coast generations: " +
                    std::to_string(generation) + " got " +
                    to_string(output.detector_candidate_diagnostics[0].rejection));
    ++frame;
  }
  controller.initialize({60, 40, 20, 20}, 30, 1200, {240, 160},
                        make_fixed_target_class(0, true));
  for (std::uint64_t generation : {0, 1, 2}) {
    plan = controller.begin_frame(31 + generation, 1240 + generation * 40, false);
    DetectorBatch batch{1, 1, {{{60, 40, 20, 20}, 0.99F, 0}}};
    batch.generation = generation;
    const auto output = controller.finish_frame(plan, {}, batch);
    expect_true(output.detector_candidate_diagnostics[0].rejection ==
                    DetectorCandidateRejection::kGenerationInvalidated &&
                    output.detector_candidates_queued == 0 && !output.control_valid,
                "explicit reinitialize takes precedence over old coast provenance");
  }
}

void test_coast_probe_schedule_and_isolation() {
  using namespace nanotrack;
  ControllerConfig config;
  ResolvedControllerFixture missed(config);
  start_probe_coast(missed);
  for (int age = 2; age <= 12; ++age) {
    const auto plan = probe_plan(missed, age);
    const auto expected = age == 5 || age == 10
        ? OcclusionProbeType::kSearch : OcclusionProbeType::kNone;
    expect_true(plan.occlusion_probe_type == expected &&
                    plan.run_tracker == (age == 5 || age == 10) &&
                    !plan.request_detector && !plan.detector_request &&
                    plan.motion_control_authorized &&
                    plan.predicted_bbox.x == 60 && plan.predicted_bbox.width == 20,
                "misses schedule search only at ages five and ten from frozen motion");
    const auto output = missed.finish_frame(plan, {}, std::nullopt);
    expect_true(output.occlusion_probe_type == expected && output.control_valid &&
                    !output.accepted && !output.reacquired &&
                    output.hypothesis_source == HypothesisSource::kMotion,
                "missed probes retain motion control and report their type");
  }

  // A pending recent template and an off-center hit expose any accidental
  // normal-acceptance, motion-correction, or template/reference update path.
  ResolvedControllerFixture isolated(config);
  start_probe_coast(isolated);
  isolated.recent_probation_ = true;
  isolated.probation_reliable_frames_ = 1;
  const auto recent_update = isolated.last_recent_update_ms_;
  const auto reference_widths = isolated.occlusion_evidence_.stable_widths_;
  const auto reference_heights = isolated.occlusion_evidence_.stable_heights_;
  const auto reference_peaks = isolated.occlusion_evidence_.stable_peak_margins_;
  const auto evidence_previous = isolated.occlusion_evidence_.previous_bbox_;
  advance_probe_coast(isolated, 2, 4);
  auto plan = probe_plan(isolated, 5);
  auto output = isolated.finish_frame(
      plan, reliable_pair(plan, BBox{62, 39, 22, 22}, 13), std::nullopt);
  expect_true(output.occlusion_probe_type == OcclusionProbeType::kSearch &&
                  output.occlusion_probe_confirmation_hits == 1 &&
                  output.occlusion_probe_confirmation_required == 2 &&
                  output.bbox.x == 60 && output.bbox.width == 20 &&
                  !output.accepted && !output.reacquired && output.control_valid &&
                  output.motion_control_authorized &&
                  output.template_action == TemplateAction::kNone &&
                  isolated.current_bbox().x == 60 &&
                  isolated.recent_probation_ && isolated.probation_reliable_frames_ == 1 &&
                  isolated.last_recent_update_ms_ == recent_update &&
                  isolated.occlusion_evidence_.stable_widths_ == reference_widths &&
                  isolated.occlusion_evidence_.stable_heights_ == reference_heights &&
                  isolated.occlusion_evidence_.stable_peak_margins_ == reference_peaks &&
                  isolated.occlusion_evidence_.previous_bbox_->width == evidence_previous->width &&
                  isolated.occlusion_decision_.reference_width == std::optional<float>(20),
              "search stores one hit without changing control, templates or reference");
  expect_near(isolated.motion_.velocity_x_, 0, 1e-6F,
              "search does not correct motion velocity");
  plan = probe_plan(isolated, 6);
  expect_true(plan.occlusion_probe_type == OcclusionProbeType::kConfirm &&
                  plan.run_tracker && !plan.request_detector &&
                  plan.predicted_bbox.x == 60,
              "search schedules immediate next-frame confirm without moving the search center");
  output = isolated.finish_frame(plan, {}, std::nullopt);
  expect_true(!output.accepted && output.control_valid && output.bbox.x == 60 &&
                  output.template_action == TemplateAction::kNone &&
                  isolated.recent_probation_ && isolated.probation_reliable_frames_ == 1 &&
                  output.occlusion_probe_confirmation_hits == 0,
              "failed confirmation discards the hit without any acceptance effects");
  for (int age = 7; age <= 10; ++age) {
    plan = probe_plan(isolated, age);
    expect_true(plan.occlusion_probe_type == (age == 10 ? OcclusionProbeType::kSearch
                                                       : OcclusionProbeType::kNone),
                "failed confirm returns to the original five-frame schedule");
    isolated.finish_frame(plan, {}, std::nullopt);
  }

  for (int interval : {1, 4, 12, 300}) {
    ControllerConfig configured;
    configured.occlusion_probe_interval_frames = interval;
    ResolvedControllerFixture controller(configured);
    start_probe_coast(controller);
    for (int age = 2; age <= 12; ++age) {
      plan = probe_plan(controller, age);
      const bool search = interval == 1 ||
          (interval == 4 && (age == 4 || age == 8 || age == 12)) ||
          (interval == 12 && age == 12);
      expect_true(plan.run_tracker == search && plan.occlusion_probe_type ==
                      (search ? OcclusionProbeType::kSearch : OcclusionProbeType::kNone) &&
                      !plan.request_detector,
                  "probe schedule honors configured intervals within the twelve-frame cap");
      controller.finish_frame(plan, {}, std::nullopt);
    }
  }

  ControllerConfig final_search_config;
  final_search_config.occlusion_probe_interval_frames = 12;
  ResolvedControllerFixture final_search(final_search_config);
  start_probe_coast(final_search);
  advance_probe_coast(final_search, 2, 11);
  plan = probe_plan(final_search, 12);
  output = final_search.finish_frame(plan,
      reliable_pair(plan, BBox{63, 40, 20, 20}, 20), std::nullopt);
  expect_true(!output.accepted && output.control_valid &&
                  output.occlusion_probe_confirmation_hits == 1 &&
                  !final_search.coast_probe_candidate_,
              "a search hit on the last authorized age cannot extend the coast budget");
  plan = probe_plan(final_search, 13);
  output = final_search.finish_frame(plan,
      reliable_pair(plan, BBox{63, 40, 20, 20}, 21), std::nullopt);
  expect_true(plan.occlusion_probe_type == OcclusionProbeType::kNone &&
                  !plan.motion_control_authorized && !output.accepted && !output.control_valid,
              "age thirteen needs fresh ordinary confirmation after a last-age search hit");
}

void test_coast_probe_gates_and_recovery() {
  using namespace nanotrack;
  const BBox stable{60, 40, 20, 20};
  // Each missing per-frame gate must prevent both a search candidate and a
  // confirmation, even though the other frame is a perfect dual-template hit.
  for (bool on_confirm : {false, true}) {
    for (int failure = 0; failure < 8; ++failure) {
      ResolvedControllerFixture controller{ControllerConfig{}};
      start_probe_coast(controller);
      advance_probe_coast(controller, 2, 4);
      auto plan = probe_plan(controller, 5);
      if (on_confirm) {
        controller.finish_frame(plan, reliable_pair(plan, stable, 13), std::nullopt);
        plan = probe_plan(controller, 6);
      }
      expect_true(plan.run_tracker && plan.occlusion_probe_type ==
                      (on_confirm ? OcclusionProbeType::kConfirm : OcclusionProbeType::kSearch),
                  "per-frame negative fixture exercises an actual search or confirm probe");
      auto observations = reliable_pair(plan, stable, plan.frame_id);
      switch (failure) {
        case 0: observations.erase(observations.begin()); break;
        case 1: observations.pop_back(); break;
        case 2: observations[0] = weak_observation(plan, TemplateKind::kAnchor,
                                                   stable, plan.frame_id); break;
        case 3: observations[1] = weak_observation(plan, TemplateKind::kRecent,
                                                   stable, plan.frame_id); break;
        case 4: observations[1].bbox.x = 78; break; // template IoU < 0.30
        case 5:
          observations = reliable_pair(plan, BBox{160, 40, 20, 20}, plan.frame_id);
          break; // motion center gate
        case 6:
          observations = reliable_pair(plan, BBox{52, 32, 36, 36}, plan.frame_id);
          break; // motion area gate
        case 7:
          observations = reliable_pair(plan, BBox{55, 45, 30, 10}, plan.frame_id);
          break; // motion aspect gate
      }
      const auto output = controller.finish_frame(plan, observations, std::nullopt);
      expect_true(output.occlusion_probe_rejection != "NONE" &&
                      output.occlusion_probe_motion_bbox.has_value() &&
                      (failure == 0 || failure == 1 || output.occlusion_probe_bbox.has_value()),
                  "rejected probe exposes its reason and available observation and motion boxes");
      if (failure == 2) expect_true(!output.occlusion_probe_anchor_score_gate.value_or(true), "weak anchor exposes score gate");
      if (failure == 3) expect_true(!output.occlusion_probe_recent_score_gate.value_or(true), "weak recent exposes score gate");
      if (failure == 3) {
        RuntimeFrameResult frame;
        frame.plan = plan;
        frame.output = output;
        frame.observations = observations;
        const auto overlay = make_interactive_debug_overlay(frame);
        bool saw_recent = false;
        for (const auto& box : overlay.boxes) {
          if (box.label.find("COAST ") != std::string::npos &&
              box.label.find("RECENT") != std::string::npos) {
            saw_recent = box.label.find("selected_quality=RELIABLE") != std::string::npos &&
                         box.label.find("anchor=1 recent=0") != std::string::npos &&
                         box.label.find(" quality=RELIABLE") == std::string::npos;
          }
        }
        expect_true(saw_recent, "bad recent overlay labels selected quality and both template gates truthfully");
      }
      if (failure == 4) expect_true(!output.occlusion_probe_template_gate.value_or(true), "template disagreement exposes gate");
      if (failure == 5) expect_true(!output.occlusion_probe_anchor_center_gate.value_or(true), "motion center rejection exposes gate");
      if (failure == 6) expect_true(!output.occlusion_probe_anchor_area_gate.value_or(true), "motion area rejection exposes gate");
      if (failure == 7) expect_true(!output.occlusion_probe_anchor_aspect_gate.value_or(true), "motion aspect rejection exposes gate");
      expect_true(!output.accepted && !output.reacquired && output.control_valid &&
                      output.bbox.x == 60 && output.bbox.width == 20 &&
                      output.template_action == TemplateAction::kNone &&
                      output.occlusion_probe_confirmation_hits == 0,
                  "all per-frame probe gates are mandatory on search and confirm");
      plan = probe_plan(controller, on_confirm ? 7 : 6);
      expect_true(plan.occlusion_probe_type == OcclusionProbeType::kNone && !plan.run_tracker,
                  "failed per-frame gates cannot leave a pending confirm");
      controller.finish_frame(plan, {}, std::nullopt);
    }
  }

  struct GeometryCase { BBox search; BBox confirm; bool loose_iou; };
  const GeometryCase inconsistent[] = {
      {{56.6F, 40, 20, 20}, {63.4F, 40, 20, 20}, false}, // IoU .493, center .34
      {{60, 40, 20, 20}, {67.1F, 40, 20, 20}, true}, // center .355
      {{62.5F, 42.5F, 15, 15}, stable, false}, // area log 0.575
      {{61, 39, 18, 22}, {59, 41, 22, 18}, false}, // aspect log 0.401
  };
  for (const auto& geometry : inconsistent) {
    ControllerConfig config;
    if (geometry.loose_iou) config.occlusion_confirmation_iou = 0.30F;
    // Deliberately loosen detector gates: coast must use its own four defaults.
    config.detector_confirmation_iou = 0.10F;
    config.detector_confirmation_center_distance = 2.0F;
    config.detector_confirmation_max_area_log_change = 2.0F;
    config.detector_confirmation_max_aspect_log_change = 2.0F;
    ResolvedControllerFixture controller(config);
    start_probe_coast(controller);
    advance_probe_coast(controller, 2, 4);
    auto plan = probe_plan(controller, 5);
    auto output = controller.finish_frame(plan,
        reliable_pair(plan, geometry.search, 13), std::nullopt);
    expect_true(output.occlusion_probe_rejection == "NONE" &&
                    output.occlusion_probe_template_gate.value_or(false) &&
                    output.occlusion_probe_anchor_reliable.value_or(false) &&
                    output.occlusion_probe_recent_reliable.value_or(false),
                "search success exposes evaluated gates");
    expect_true(output.occlusion_probe_confirmation_hits == 1,
                "cross-frame fixture first passes every per-frame search gate");
    plan = probe_plan(controller, 6);
    output = controller.finish_frame(plan,
        reliable_pair(plan, geometry.confirm, 14), std::nullopt);
    expect_true(output.occlusion_probe_rejection == "CONFIRM_GEOMETRY" &&
                    output.occlusion_probe_cross_gate.has_value() &&
                    !*output.occlusion_probe_cross_gate,
                "confirm mismatch exposes cross-frame gate failure");
    expect_true(output.quality == QualityLevel::kReliable && output.template_iou == 1 &&
                    !output.accepted && !output.reacquired &&
                    output.mode == TrackingMode::kOcclusionHold && output.bbox.x == 60 &&
                    output.occlusion_probe_confirmation_hits == 0,
                "different nearby boxes fail the independent coast cross-frame gates");
  }

  for (int search_age : {5, 10}) {
    ResolvedControllerFixture controller{ControllerConfig{}};
    start_probe_coast(controller);
    advance_probe_coast(controller, 2, search_age - 1);
    auto plan = probe_plan(controller, search_age);
    controller.finish_frame(plan, reliable_pair(plan, BBox{63, 40, 20, 20}, 100),
                            std::nullopt);
    // The next processed frame may skip decoded IDs and timestamps; coast ages
    // count completed controller frames, not numeric frame-ID differences.
    plan = controller.begin_frame(100, 5000, true);
    expect_true(plan.occlusion_probe_type == OcclusionProbeType::kConfirm &&
                    plan.occlusion_coast_age_frames == static_cast<std::size_t>(search_age + 1) &&
                    !plan.request_detector && plan.run_tracker,
                "ages six and eleven confirm on the next processed frame despite timestamp gaps");
    const auto output = controller.finish_frame(plan,
        reliable_pair(plan, BBox{64, 40, 20, 20}, 101), std::nullopt);
    expect_true(output.occlusion_reference_source == OcclusionReferenceSource::kFullStableMedian &&
                    output.occlusion_reference_width == 20 && output.occlusion_reference_height == 20 &&
                    output.occlusion_trigger_reason == OcclusionTriggerReason::kSevereWidth,
                "recovery output retains pre-reset coast reference and reason");
    RuntimeFrameResult event_frame;
    event_frame.plan = plan;
    event_frame.output = output;
    DebugTelemetry telemetry;
    auto previous = event_frame;
    previous.output.mode = TrackingMode::kOcclusionHold;
    telemetry.frame_events(previous, 1, false);
    const auto events = telemetry.frame_events(event_frame, 1, false);
    bool event_snapshot = false;
    for (const auto& event : events) {
      if (event.find("event=occlusion_reacquired") != std::string::npos &&
          event.find("reference_source=FULL_STABLE_MEDIAN") != std::string::npos &&
          event.find("reference_width=20.000") != std::string::npos &&
          event.find("reference_height=20.000") != std::string::npos &&
          event.find("trigger_reason=SEVERE_WIDTH") != std::string::npos) event_snapshot = true;
    }
    const auto row = make_tracking_log_row(event_frame);
    expect_true(event_snapshot && row.occlusion_reference_width == 20 &&
                    row.occlusion_trigger_reason == OcclusionTriggerReason::kSevereWidth,
                "real controller recovery retains reference and reason in event and CSV row");
    expect_true(output.occlusion_probe_rejection == "NONE" &&
                    output.occlusion_probe_cross_gate.value_or(false),
                "confirmed recovery exposes successful cross-frame gate");
    expect_true(output.accepted && output.reacquired && output.control_valid &&
                    output.accepted_observation_path ==
                        AcceptedObservationPath::kOcclusionProbeRecovery &&
                    !output.motion_control_authorized &&
                    output.mode == TrackingMode::kTracking && output.bbox.x == 64 &&
                    output.occlusion_probe_type == OcclusionProbeType::kConfirm &&
                    output.occlusion_probe_confirmation_hits == 2 &&
                    output.occlusion_probe_confirmation_required == 2 &&
                    controller.hold_remaining_frames_ == 0 &&
                    controller.occlusion_coast_age_frames_ == 0 &&
                    !controller.hold_used_for_loss_ && !controller.loss_start_ms_ &&
                    !controller.motion_.scale_frozen() &&
                    !controller.frozen_scale_reference_ &&
                    controller.confirmations_.empty() && controller.detector_candidates_.empty() &&
                    !controller.active_detector_candidate_,
                "only a validated second hit exits coast and clears recovery state");
    expect_near(controller.motion_.velocity_x_, 0, 1e-6F,
                "confirmed recovery reinitializes motion rather than correcting it");
    expect_true(!controller.occlusion_decision_.reference_width &&
                    !controller.occlusion_decision_.suspicion_active,
                "confirmed recovery clears old stable reference and seeds only the new box");
    plan = controller.begin_frame(101, 5040, true);
    expect_true(plan.mode == TrackingMode::kTracking && plan.predicted_bbox.x == 64 &&
                    plan.occlusion_probe_type == OcclusionProbeType::kNone &&
                    plan.occlusion_coast_age_frames == 0 && !plan.request_detector,
                "confirmed box becomes the next-frame motion center with no stale probe");
    controller.finish_frame(plan, reliable_pair(plan, BBox{64, 40, 20, 20}, 102), std::nullopt);
  }
}

void test_coast_probe_stale_identity_and_reset() {
  using namespace nanotrack;
  for (bool on_confirm : {false, true}) {
    for (int mismatch = 0; mismatch < 3; ++mismatch) {
      ResolvedControllerFixture controller{ControllerConfig{}};
      start_probe_coast(controller);
      advance_probe_coast(controller, 2, 4);
      auto plan = probe_plan(controller, 5);
      if (on_confirm) {
        controller.finish_frame(plan, reliable_pair(plan, BBox{60, 40, 20, 20}, 13),
                                std::nullopt);
        plan = probe_plan(controller, 6);
      }
      auto observations = reliable_pair(plan, BBox{60, 40, 20, 20}, plan.frame_id);
      if (mismatch == 0) --observations[0].frame_id;
      if (mismatch == 1) --observations[0].timestamp_ms;
      if (mismatch == 2) ++observations[1].search_token;
      bool threw = false;
      try { controller.finish_frame(plan, observations, std::nullopt); }
      catch (const std::invalid_argument&) { threw = true; }
      expect_true(threw, "stale probe frame/timestamp or mismatched template token is rejected");
      expect_true(!controller.frame_open_ && controller.hold_remaining_frames_ == 0,
                  "invalid probe identity aborts the failed coast session without an output");
      plan = probe_plan(controller, on_confirm ? 7 : 6);
      expect_true(plan.occlusion_probe_type != OcclusionProbeType::kConfirm &&
                      !plan.motion_control_authorized,
                  "invalid probe identity cannot survive as a pending candidate");
      controller.finish_frame(plan, {}, std::nullopt);
    }
  }

  ResolvedControllerFixture reset{ControllerConfig{}};
  start_probe_coast(reset);
  advance_probe_coast(reset, 2, 4);
  auto plan = probe_plan(reset, 5);
  reset.finish_frame(plan, reliable_pair(plan, BBox{60, 40, 20, 20}, 13), std::nullopt);
  const auto old_confirm = probe_plan(reset, 6);
  reset.initialize(BBox{100, 60, 30, 30}, 14, 560, {240, 160});
  bool threw = false;
  try { reset.finish_frame(old_confirm,
      reliable_pair(old_confirm, BBox{60, 40, 20, 20}, 14), std::nullopt); }
  catch (const std::logic_error&) { threw = true; }
  plan = reset.begin_frame(15, 600, true);
  expect_true(threw && plan.mode == TrackingMode::kTracking &&
                  plan.occlusion_probe_type == OcclusionProbeType::kNone &&
                  plan.predicted_bbox.x == 100 && !plan.motion_control_authorized,
              "same-frame reinitialize discards the pending probe and old open plan");
  reset.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture duplicate{ControllerConfig{}};
  start_probe_coast(duplicate);
  advance_probe_coast(duplicate, 2, 4);
  plan = probe_plan(duplicate, 5);
  duplicate.finish_frame(plan, reliable_pair(plan, BBox{60, 40, 20, 20}, 13), std::nullopt);
  threw = false;
  try { duplicate.finish_frame(plan, {}, std::nullopt); }
  catch (const std::logic_error&) { threw = true; }
  plan = probe_plan(duplicate, 6);
  expect_true(threw && !duplicate.coast_probe_candidate_ &&
                  plan.occlusion_probe_type == OcclusionProbeType::kNone,
              "a duplicate stale result discards the search candidate even with no open frame");
  duplicate.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture stale_plan{ControllerConfig{}};
  start_probe_coast(stale_plan);
  advance_probe_coast(stale_plan, 2, 4);
  plan = probe_plan(stale_plan, 5);
  stale_plan.finish_frame(plan, reliable_pair(plan, BBox{60, 40, 20, 20}, 13),
                          std::nullopt);
  const auto active_confirm = probe_plan(stale_plan, 6);
  threw = false;
  try { stale_plan.finish_frame(plan, reliable_pair(plan, BBox{60, 40, 20, 20}, 13),
                                std::nullopt); }
  catch (const std::logic_error&) { threw = true; }
  expect_true(threw && !stale_plan.frame_open_ && stale_plan.hold_remaining_frames_ == 0,
              "a stale search plan cannot retain or complete the active confirm session");
  if (!stale_plan.frame_open_) {
    plan = stale_plan.begin_frame(active_confirm.frame_id + 1, active_confirm.timestamp_ms + 40, false);
    expect_true(!plan.motion_control_authorized && plan.occlusion_probe_type == OcclusionProbeType::kNone,
                "the frame after a stale plan has no probe or coast authorization");
    stale_plan.finish_frame(plan, {}, std::nullopt);
  }
}

// These cases catch class-gate bypasses, mutable session state, and rejection
// precedence changes without relying on detector or rendering test doubles.
void test_target_class_recovery_request_gate() {
  using namespace nanotrack;
  const BBox roi{40, 30, 20, 20};
  const FrameSize frame{200, 120};
  const auto established = establish_target_class(roi, frame, {{roi, 0.9F, 2}}, 3, {});
  for (const TargetClassState& state : {
           make_unknown_target_class(TargetClassReason::kNoMatch),
           make_unknown_target_class(TargetClassReason::kAmbiguous),
           make_unknown_target_class(TargetClassReason::kDetectorError),
           make_unknown_target_class(TargetClassReason::kDetectorUnavailable),
           make_fixed_target_class(2, false), make_fixed_target_class(2, true), established}) {
    ResolvedControllerFixture controller(ControllerConfig{});
    controller.initialize(roi, 0, 0, frame, state);
    reject_frame(controller, 1, 100);
    struct Step { std::int64_t ms; TrackingMode mode; bool request; };
    const Step steps[] = {
        {299, TrackingMode::kUncertain, false},
        {300, TrackingMode::kLocalRecovery, false},
        {1099, TrackingMode::kLocalRecovery, false},
        {1100, TrackingMode::kAssistedRecovery, true},
        {1599, TrackingMode::kAssistedRecovery, false},
        {1600, TrackingMode::kAssistedRecovery, true},
        {3099, TrackingMode::kAssistedRecovery, true},
        {3100, TrackingMode::kLost, false},
        {3600, TrackingMode::kLost, true}};
    std::uint64_t id = 2;
    for (const auto& step : steps) {
      const auto plan = controller.begin_frame(id++, step.ms, true);
      const bool expected = state.target_class_allows_recovery && step.request;
      expect_true(plan.mode == step.mode && plan.request_detector == expected &&
                      plan.detector_request.has_value() == expected,
                  "recovery request uses session class eligibility and existing interval at " +
                      std::to_string(step.ms) + " ms for " + to_string(state.status));
      const auto output = controller.finish_frame(plan, {}, std::nullopt);
      expect_true(!output.control_valid && !output.accepted && !output.reacquired &&
                      output.detector_candidates_queued == 0,
                  "request gating never creates a candidate or authorizes control");
    }
    if (!state.target_class_allows_recovery)
      expect_true(!controller.last_detector_request_ms_ && !controller.last_detector_request_frame_,
                  "disabled recovery leaves detector request history empty");
  }
}

void test_target_class_gate() {
  using namespace nanotrack;
  const BBox roi{40, 30, 20, 20};
  const FrameSize frame{200, 120};
  ControllerConfig config;
  config.detector_max_candidates = 1;
  const TargetClassState unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const TargetClassState fixed = make_fixed_target_class(2, true);
  TargetClassState established = fixed;
  established.status = TargetClassStatus::kEstablished;
  established.reason = TargetClassReason::kUniqueMatch;
  for (const TargetClassState& state : {unknown, fixed, established,
                                       make_fixed_target_class(2, false)}) {
    ResolvedControllerFixture controller(config);
    controller.initialize(roi, 0, 0, frame, state);
    reject_frame(controller, 1, 100);
    const SearchPlan plan = controller.begin_frame(2, 1100, true);
    expect_true(plan.request_detector == state.target_class_allows_recovery &&
                    plan.hypothesis_source == HypothesisSource::kMotion,
                "only eligible initialized classes schedule recovery detector work");
    // Ingestion remains independently guarded even if an old worker completion
    // has a matching request identity. Disabled sessions cannot create this
    // request themselves; seed only its identity to exercise the ingestion gate.
    if (!state.target_class_allows_recovery) {
      controller.last_detector_request_frame_ = 2;
      controller.last_detector_request_ms_ = 1100;
    }
    DetectorBatch batch{2, 1100, {{roi, 0.9F, 2}, {roi, 0.99F, 3},
                                  {roi, 0.8F, -1}}};
    batch.generation = controller.detector_eligibility_generation_;
    batch.request_id = 9001;  // Adapter identity is independent of generation.
    const ControllerOutput output = controller.finish_frame(plan, {}, batch);
    const bool enabled = state.target_class_allows_recovery;
    expect_true(output.detector_status == DetectorBatchStatus::kAccepted &&
                    output.detector_candidates_queued == (enabled ? 1U : 0U) &&
                    !output.accepted && !output.reacquired && !output.control_valid &&
                    output.hypothesis_source == HypothesisSource::kMotion &&
                    !output.detector_candidate_id,
                "batch reception and class matching never authorize control or a current-frame probe");
    expect_true(output.target_class.status == state.status &&
                    output.target_class.target_class_id == state.target_class_id &&
                    output.target_class.target_class_allows_recovery == enabled,
                "every output carries the immutable initialization class");
    const auto& match = output.detector_candidate_diagnostics[0];
    const auto& mismatch = output.detector_candidate_diagnostics[1];
    const auto& invalid = output.detector_candidate_diagnostics[2];
    expect_true(match.class_disposition == (enabled ? DetectorClassDisposition::kMatch
                                                   : DetectorClassDisposition::kTargetUnknown) &&
                    match.queued == enabled &&
                    match.rejection == (enabled ? DetectorCandidateRejection::kNone
                                                : DetectorCandidateRejection::kTargetClassUnknown),
                "only a permitted matching class enters the queue");
    expect_true(mismatch.class_disposition == (enabled ? DetectorClassDisposition::kMismatch
                                                      : DetectorClassDisposition::kTargetUnknown) &&
                    !mismatch.queued && !mismatch.candidate_id && mismatch.drawable &&
                    mismatch.rejection == (enabled ? DetectorCandidateRejection::kClassMismatch
                                                   : DetectorCandidateRejection::kTargetClassUnknown),
                "mismatch or UNKNOWN remains drawable and cannot acquire a candidate identity");
    expect_true(invalid.class_disposition == DetectorClassDisposition::kInvalidClass &&
                    invalid.rejection == DetectorCandidateRejection::kInvalid &&
                    !invalid.queued && !invalid.batch_eligible && invalid.drawable,
                "negative class remains drawable geometry but is structurally invalid");
    const SearchPlan next = controller.begin_frame(3, 1140, false);
    expect_true((next.hypothesis_source == HypothesisSource::kDetector) == enabled,
                "UNKNOWN and mismatched classes never become detector probes");
    controller.finish_frame(next, {}, std::nullopt);
  }

  for (const TargetClassState& state : {unknown, fixed, established}) {
    ResolvedControllerFixture controller(config);
    controller.initialize(roi, 0, 0, frame, state);
    reject_frame(controller, 1, 100);
    const auto plan = controller.begin_frame(2, 1100, true);
    if (!state.target_class_allows_recovery) {
      controller.last_detector_request_frame_ = 2;
      controller.last_detector_request_ms_ = 1100;
    }
    DetectorBatch batch{2, 1100, {{roi, 0.99F, 3}}};
    batch.generation = controller.detector_eligibility_generation_;
    const auto output = controller.finish_frame(plan, {}, batch);
    expect_true(output.detector_status == DetectorBatchStatus::kAccepted &&
                    output.detector_candidates_queued == 0 &&
                    !output.accepted && !output.control_valid,
                "all-class-suppressed batch is accepted with zero queued candidates");
    const auto next = controller.begin_frame(3, 1140, false);
    expect_true(next.hypothesis_source == HypothesisSource::kMotion &&
                    !next.detector_candidate_id &&
                    output.target_class.target_class_id == state.target_class_id,
                "all mismatches cannot create a probe or change the session class");
    controller.finish_frame(next, {}, std::nullopt);
  }

  // Every structural rejection must dominate class/position/capacity failures;
  // class disposition must still be available even when the batch is rejected.
  for (const TargetClassState& state : {unknown, fixed}) {
    for (int stage = 0; stage < 6; ++stage) {
      ResolvedControllerFixture controller(config);
      controller.initialize(roi, 0, 0, frame, state);
      reject_frame(controller, 1, 100);
      SearchPlan request = controller.begin_frame(2, 1100, true);
      if (!state.target_class_allows_recovery) {
        controller.last_detector_request_frame_ = 2;
        controller.last_detector_request_ms_ = 1100;
      }
      controller.finish_frame(request, {}, std::nullopt);
      SearchPlan plan = controller.begin_frame(3, stage <= 2 ? 1300 : 1140, false);
      DetectorBatch batch{2, 1100, {{BBox{160, 70, 20, 20}, 0.9F, 3},
                                    {BBox{-1, 0, 20, 20}, 0.9F, 2},
                                    {roi, 0.9F, -1}}};
      batch.generation = controller.detector_eligibility_generation_;
      if (stage == 0) --batch.generation;
      if (stage <= 1) batch.source_frame_id = 999;
      // Inject HOLD at this public boundary to exercise simultaneous causes;
      // reachable HOLD entry/exit is covered independently below and in replay.
      if (stage <= 3) plan.mode = TrackingMode::kOcclusionHold;
      if (stage == 5) batch.candidates[0].class_id = 2;
      const auto output = controller.finish_frame(plan, {}, batch);
      const DetectorCandidateRejection expected[] = {
          DetectorCandidateRejection::kGenerationInvalidated,
          DetectorCandidateRejection::kFrameMismatch,
          DetectorCandidateRejection::kStale,
          DetectorCandidateRejection::kHoldInvalidated,
          state.target_class_allows_recovery ? DetectorCandidateRejection::kClassMismatch
                                            : DetectorCandidateRejection::kTargetClassUnknown,
          state.target_class_allows_recovery ? DetectorCandidateRejection::kPositionRejected
                                            : DetectorCandidateRejection::kTargetClassUnknown};
      const auto& candidate = output.detector_candidate_diagnostics[0];
      expect_true(candidate.rejection == expected[stage] && !candidate.queued &&
                      !output.control_valid,
                  "structural, HOLD, class and position rejection priority stage " + std::to_string(stage));
      expect_true(candidate.class_disposition == (!state.target_class_allows_recovery
                      ? DetectorClassDisposition::kTargetUnknown
                      : stage == 5 ? DetectorClassDisposition::kMatch
                                   : DetectorClassDisposition::kMismatch),
                  "class disposition stays orthogonal to structural rejection");
      expect_true(output.detector_candidate_diagnostics[1].rejection ==
                      DetectorCandidateRejection::kInvalid &&
                      output.detector_candidate_diagnostics[2].rejection ==
                          DetectorCandidateRejection::kInvalid &&
                      output.detector_candidate_diagnostics[2].class_disposition ==
                          DetectorClassDisposition::kInvalidClass,
                  "invalid geometry and class outrank all other rejection causes");
    }
  }

  ResolvedControllerFixture controller(config);
  TargetClassState caller_state = fixed;
  controller.initialize(roi, 0, 0, frame, caller_state);
  caller_state.target_class_id = 3;
  reject_frame(controller, 1, 100);
  auto plan = controller.begin_frame(2, 1100, true);
  DetectorBatch batch{2, 1100, {{roi, 0.9F, 2}, {BBox{41, 30, 20, 20}, 0.8F, 2}}};
  batch.generation = plan.detector_request->generation;
  auto output = controller.finish_frame(plan, {}, batch);
  expect_true(output.target_class.target_class_id == 2 &&
                  output.detector_candidates_queued == 1 &&
                  output.detector_candidate_diagnostics[1].class_disposition == DetectorClassDisposition::kMatch &&
                  output.detector_candidate_diagnostics[1].rejection == DetectorCandidateRejection::kCapacityRejected,
              "controller copies class state and applies capacity only after class/position");
  plan = controller.begin_frame(3, 1140, false);
  output = controller.finish_frame(plan, reliable_pair(plan, plan.predicted_bbox, 3), std::nullopt);
  expect_true(output.detector_candidate_locked && output.detector_confirmation_hits == 1 &&
                  !output.control_valid,
              "matching class still requires anchor/recent and a second confirmation");
  const auto generation = batch.generation;
  controller.initialize(roi, 3, 1140, frame, unknown);
  controller.initialize(roi, 3, 1140, frame, unknown);
  expect_true(controller.confirmations_.empty() && !controller.active_detector_candidate_ &&
                  controller.detector_candidates_.empty(),
              "same-frame reinitialize atomically clears all recovery state");
  reject_frame(controller, 4, 1180);
  plan = controller.begin_frame(5, 2180, true);
  expect_true(!plan.request_detector && !plan.detector_request &&
                  controller.detector_eligibility_generation_ == generation + 2 &&
                  plan.hypothesis_source == HypothesisSource::kMotion,
              "each same-frame reinitialize advances eligibility generation");
  batch.source_frame_id = 5;
  batch.source_timestamp_ms = 2180;
  output = controller.finish_frame(plan, {}, batch);
  expect_true(output.target_class.status == TargetClassStatus::kUnknown &&
                  output.detector_candidate_diagnostics[0].rejection == DetectorCandidateRejection::kGenerationInvalidated &&
                  output.detector_candidate_diagnostics[0].class_disposition == DetectorClassDisposition::kTargetUnknown &&
                  !output.control_valid && output.detector_candidates_queued == 0,
              "old generation cannot re-enter a newly UNKNOWN session");

  ControllerConfig hold_config = config;
  hold_config.occlusion_reference_window = 3;
  for (const auto& state : {unknown, fixed}) {
    ResolvedControllerFixture holding(hold_config);
    holding.initialize(roi, 0, 0, frame, state);
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const auto reliable_plan = holding.begin_frame(id, id * 40, false);
      holding.finish_frame(reliable_plan, reliable_pair(reliable_plan, roi, id), std::nullopt);
    }
    auto trigger_plan = holding.begin_frame(4, 160, false);
    DetectorBatch old_batch{1, 40, {{roi, 0.9F, 3}}};
    old_batch.generation = std::numeric_limits<std::uint64_t>::max();
    const auto trigger = holding.finish_frame(trigger_plan,
        {weak_observation(trigger_plan, TemplateKind::kAnchor, BBox{43, 33, 14, 14})}, old_batch);
    expect_true(trigger.occlusion_hold_triggered &&
                    trigger.detector_candidate_diagnostics[0].rejection ==
                        DetectorCandidateRejection::kGenerationInvalidated &&
                    trigger.detector_candidate_diagnostics[0].class_disposition ==
                        (state.target_class_allows_recovery ? DetectorClassDisposition::kMismatch
                                                           : DetectorClassDisposition::kTargetUnknown) &&
                    trigger.control_valid && trigger.motion_control_authorized &&
                    trigger.occlusion_coast_age_frames == 1,
                "same-frame HOLD preserves earlier structural rejection and class disposition");
  }
}

void test_time_based_motion_search_control() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.motion_search_confidence_ms = 180;
  config.motion_max_speed_diagonals_per_s = 0.75F;
  config.motion_max_acceleration_diagonals_per_s2 = 3.0F;
  config.motion_scale_rate_limit_per_s = 0.30F;
  config.search_probe_interval_ms = 80;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  ResolvedControllerFixture controller(config);
  controller.initialize(BBox{40, 30, 20, 20}, 0, 0, {240, 160});

  auto plan = controller.begin_frame(1, 40, false);
  auto output = controller.finish_frame(
      plan, reliable_pair(plan, BBox{44, 30, 20, 20}, 1), std::nullopt);
  expect_true(output.accepted, "motion-search fixture learns from accepted motion");
  plan = controller.begin_frame(2, 80, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, BBox{48, 30, 20, 20}, 2), std::nullopt);
  expect_true(output.accepted, "motion-search fixture has two accepted samples");

  const auto generation_before = controller.detector_eligibility_generation_;
  plan = controller.begin_frame(3, 120, false);
  const BBox predicted_at_entry = plan.motion_predicted_bbox;
  output = controller.finish_frame(
      plan,
      {rejected_observation(plan, TemplateKind::kAnchor,
                            BBox{180, 100, 5, 5}, 3)},
      std::nullopt);
  expect_true(!output.accepted && !output.observation_valid &&
                  output.control_valid && output.motion_control_authorized &&
                  output.tracking_phase == TrackingPhase::kSearching &&
                  output.control_source == ControlSource::kMotionSearch &&
                  output.tracking_bbox.x == predicted_at_entry.x &&
                  output.control_bbox.x == predicted_at_entry.x,
              "first rejected observation enters SEARCHING with motion control");
  expect_true(controller.detector_eligibility_generation_ ==
                      generation_before + 1 &&
                  controller.confirmations_.empty() &&
                  controller.detector_candidates_.empty(),
              "search entry invalidates old recovery work exactly once");

  plan = controller.begin_frame(4, 200, false);
  expect_true(plan.tracking_phase == TrackingPhase::kSearching &&
                  plan.control_source == ControlSource::kMotionSearch &&
                  plan.motion_control_authorized,
              "confident search plan advertises motion control");
  output = controller.finish_frame(plan, {}, std::nullopt);
  expect_true(output.control_valid && output.motion_control_authorized &&
                  controller.detector_eligibility_generation_ ==
                      generation_before + 1,
              "continued search remains authorized without repeating invalidation");

  plan = controller.begin_frame(5, 301, false);
  expect_true(plan.motion_control_authorized && !plan.motion_prediction_confident,
              "search stays authorized after prediction confidence decays");
  output = controller.finish_frame(plan, {}, std::nullopt);
  expect_true(output.control_valid && output.motion_control_authorized &&
                  output.tracking_phase == TrackingPhase::kSearching &&
                  output.control_source == ControlSource::kMotionSearch,
              "decayed prediction continues bounded search control");

  plan = controller.begin_frame(6, 334, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 6), std::nullopt);
  expect_true(!output.accepted && output.control_valid &&
                  output.control_source == ControlSource::kMotionSearch,
              "first visual return remains confirmation-only while search control continues");
  plan = controller.begin_frame(7, 367, false);
  output = controller.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 7), std::nullopt);
  expect_true(output.accepted && output.control_valid &&
                  output.control_source == ControlSource::kObservation &&
                  !controller.motion_.prediction_confident(367),
              "confirmed visual recovery ends motion search and restores observation control");

  ControllerConfig occlusion_config = config;
  occlusion_config.occlusion_reference_window = 3;
  ResolvedControllerFixture partial_occlusion(occlusion_config);
  const BBox stable{60, 40, 20, 20};
  partial_occlusion.initialize(stable, 0, 0, {240, 160});
  for (std::uint64_t frame = 1; frame <= 3; ++frame) {
    plan = partial_occlusion.begin_frame(frame, frame * 40, false);
    output = partial_occlusion.finish_frame(
        plan, reliable_pair(plan, stable, frame), std::nullopt);
  }
  plan = partial_occlusion.begin_frame(4, 160, false);
  output = partial_occlusion.finish_frame(
      plan, reliable_pair(plan, BBox{63, 40, 14, 20}, 4), std::nullopt);
  expect_true(!output.accepted && !output.occlusion_hold_triggered &&
                  output.control_valid && output.motion_control_authorized &&
                  output.control_source == ControlSource::kMotionSearch &&
                  output.tracking_bbox.width == stable.width,
              "reliable partial-occlusion collapse starts time-based search without committing scale");
}

void test_unified_recovery_candidate_cleanup() {
  using namespace nanotrack;
  const BBox initial{40, 30, 20, 20};
  ControllerConfig config;
  config.motion_search_enabled = true;
  ResolvedControllerFixture controller(config);
  for (int disruption = 0; disruption < 6; ++disruption) {
    controller.initialize(initial, 0, 0, {240, 160});
    controller.finish_frame(controller.begin_frame(1, 40, false), {}, std::nullopt);
    auto plan = controller.begin_frame(2, 80, false);
    const auto seeded = controller.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, initial, 2)},
        std::nullopt);
    expect_true(seeded.recovery_candidate_key &&
                    seeded.recovery_confirmation_hits == 1 && !seeded.accepted,
                "cleanup fixture starts with one verified hit");

    std::uint64_t next_frame = 3;
    std::int64_t next_time = 120;
    if (disruption == 0) {
      plan = controller.begin_frame(next_frame, next_time, false);
      expect_true(plan.recovery_probe == seeded.recovery_candidate_key,
                  "selected hit is used for one search center");
      controller.abort_frame();
    } else if (disruption == 1) {
      plan = controller.begin_frame(next_frame, next_time, false);
      auto malformed = reliable_observation(plan, TemplateKind::kRecent, initial, 3);
      ++malformed.frame_id;
      bool threw = false;
      try {
        controller.finish_frame(plan, {malformed}, std::nullopt);
      } catch (const std::invalid_argument&) {
        threw = true;
      }
      expect_true(threw, "malformed observation invalidates the active probe");
    } else if (disruption == 2) {
      next_frame = 5;
    } else if (disruption == 3) {
      next_time = 80 + config.motion_max_dt_ms + 1;
    } else if (disruption == 4) {
      bool threw = false;
      try {
        controller.begin_frame(2, 90, false);
      } catch (const std::invalid_argument&) {
        threw = true;
      }
      expect_true(threw, "a repeated frame cannot open a probe");
    } else {
      controller.initialize(initial, 0, 0, {240, 160});
      controller.finish_frame(controller.begin_frame(1, 40, false), {}, std::nullopt);
      next_frame = 2;
      next_time = 80;
    }

    plan = controller.begin_frame(next_frame, next_time, false);
    const auto fresh = controller.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, initial, next_frame)},
        std::nullopt);
    expect_true(!plan.recovery_probe && !fresh.accepted &&
                    fresh.recovery_confirmation_hits == 1 &&
                    fresh.recovery_candidate_key != seeded.recovery_candidate_key,
                "abort, exception, gap, stale frame and reset require a fresh identity and two new hits");
  }

  ResolvedControllerFixture anchor_only(config);
  anchor_only.initialize(initial, 0, 0, {240, 160});
  anchor_only.finish_frame(anchor_only.begin_frame(1, 40, false), {}, std::nullopt);
  for (std::uint64_t frame : {2U, 3U}) {
    const auto plan = anchor_only.begin_frame(frame, frame * 40, false);
    const auto out = anchor_only.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kAnchor, initial, frame)},
        std::nullopt);
    expect_true(!out.recovery_candidate_key && !out.accepted,
                "an anchor-only observation cannot seed or confirm unified search");
  }

  ResolvedControllerFixture stale(config);
  stale.initialize(initial, 0, 0, {240, 160}, make_fixed_target_class(0, true));
  stale.finish_frame(stale.begin_frame(1, 40, false), {}, std::nullopt);
  auto plan = stale.begin_frame(2, 80, true);
  const auto request = *plan.detector_request;
  stale.finish_frame(plan, {}, std::nullopt);
  plan = stale.begin_frame(3, 200, false);
  const auto seeded = stale.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, initial, 3)},
      std::nullopt);
  plan = stale.begin_frame(4, 240, false);
  DetectorBatch batch{request.frame_id, request.timestamp_ms,
                      {{initial, 0.9F, 0}}};
  batch.generation = request.generation;
  const auto expired = stale.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, initial, 4)}, batch);
  expect_true(expired.detector_status == DetectorBatchStatus::kStale &&
                  !expired.accepted && expired.recovery_confirmation_hits == 0 &&
                  expired.recovery_candidate_key != seeded.recovery_candidate_key,
              "a stale completion cannot carry either candidate or detector history through the frame");
}

void test_road3_recovery_verifies_weak_fallback() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.detector_interval_ms = 20;
  config.detector_candidate_max_center_ratio = .05F;
  config.detector_max_candidates = 2;
  config.recovery_requires_detector_support = true;
  config.detector_profile.vocabulary = config.detector_vocabulary = DetectorVocabulary::kRoad3;
  config.detector_profile.staged = true;
  ResolvedControllerFixture controller(config);
  const BBox target{100, 100, 40, 40};
  const BBox rival{145, 100, 40, 40};
  controller.initialize(target, 0, 0, {400, 300}, make_fixed_target_class(2, true));
  reject_frame(controller, 1, 40);
  auto plan = controller.begin_frame(2, 80, true);
  DetectorBatch batch{2, 80, {{target, .25F, 2}, {target, .249F, 2},
                             {rival, .60F, 2}, {target, .99F, 1}}};
  if (plan.detector_request) batch.generation = plan.detector_request->generation;
  const auto seed = controller.finish_frame(plan, {}, batch);
  const auto& diagnostics = seed.detector_candidate_diagnostics;
  expect_true(diagnostics.size() == 4 && diagnostics[0].queued &&
                  diagnostics[1].rejection == DetectorCandidateRejection::kLowConfidence &&
                  diagnostics[2].queued &&
                  diagnostics[3].rejection == DetectorCandidateRejection::kClassMismatch &&
                  !seed.accepted && seed.control_source != ControlSource::kObservation,
              "both Road3 tiers enter search but below-floor and wrong-class proposals cannot");
  plan = controller.begin_frame(3, 120, false);
  expect_true(plan.recovery_probe && plan.detector_candidate_confidence == .60F &&
                  plan.predicted_bbox.x == rival.x && plan.detector_same_class_ambiguous,
              "a distant strong proposal receives the first probe without motion priority");
  const auto failed = controller.finish_frame(
      plan, {rejected_observation(plan, TemplateKind::kRecent, rival, 3),
             rejected_observation(plan, TemplateKind::kSafe, rival, 3)}, std::nullopt);
  expect_true(!failed.accepted && failed.recovery_confirmation_hits == 0 &&
                  failed.control_source != ControlSource::kObservation,
              "a high detector score cannot substitute for NanoTrack verification");
  plan = controller.begin_frame(4, 160, false);
  expect_true(plan.recovery_probe && plan.detector_candidate_confidence == .25F &&
                  plan.predicted_bbox.x == target.x && plan.detector_same_class_ambiguous,
              "failure of the strong proposal lets the weak alternative use the next crop");
  const auto weak_key = plan.recovery_probe;
  const auto first = controller.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, target, 4),
             reliable_observation(plan, TemplateKind::kSafe, target, 4)}, std::nullopt);
  expect_true(!first.accepted && first.recovery_candidate_key == weak_key &&
                  first.recovery_confirmation_hits == 1 &&
                  first.control_source != ControlSource::kObservation,
              "the first weak-proposal visual hit cannot complete recovery");
  plan = controller.begin_frame(5, 200, false);
  const auto verified = controller.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, target, 5),
             reliable_observation(plan, TemplateKind::kSafe, target, 5)}, std::nullopt);
  expect_true(verified.accepted && verified.recovery_candidate_key == weak_key &&
                  verified.recovery_confirmation_hits == 2 &&
                  verified.control_source == ControlSource::kObservation,
              "two consistent tracker frames can confirm the original weak proposal");
}

void test_road3_recovery_extent_guard() {
  using namespace nanotrack;
  enum class Case { Tall, Wide, Disabled, Rider, Stale, Uncertain, Edge, AreaOnly, AxisOnly, Zoom };
  for (const auto variant : {Case::Tall, Case::Wide, Case::Disabled, Case::Rider, Case::Stale,
                             Case::Uncertain, Case::Edge, Case::AreaOnly, Case::AxisOnly, Case::Zoom}) {
    ControllerConfig cfg;
    cfg.detector_target_mode = DetectorTargetMode::kFullObject;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.road3_vehicle_recovery_extent_guard = variant != Case::Disabled;
    cfg.motion_search_enabled = true;
    cfg.recovery_requires_detector_support = true;
    cfg.recovery_confirmation_required = 3;
    cfg.recovery_restore_initial_aspect = true;
    const int label = variant == Case::Rider ? 1 : 2;
    const BBox prior{125, 125, 50, 50};
    const BBox decoded = variant == Case::Zoom ? BBox{109, 98, 82, 104} :
                         variant == Case::AreaOnly ? BBox{115, 100, 70, 100} :
                         variant == Case::AxisOnly ? BBox{125, 95, 50, 110} :
                         variant == Case::Wide ? BBox{92, 116, 116, 68} :
                         BBox{116, 92, 68, 116};
    // Probe and clamped tracker boxes are ordinary. Only the decoded
    // Recent extent exposes the excessive scale before aspect restoration.
    ResolvedControllerFixture c(cfg);
    c.initialize(prior, 0, 0, {400, 300}, make_fixed_target_class(label, true));
    reject_frame(c, 1, 40);
    auto plan = c.begin_frame(2, 80, true);
    DetectorBatch batch{2, 80, {{prior, .90F, label}}};
    if (plan.detector_request) batch.generation = plan.detector_request->generation;
    c.finish_frame(plan, {}, batch);
    for (int i = 3; i <= 5; ++i) {
      plan = c.begin_frame(i, 40 * i, false);
      plan.motion_predicted_bbox = prior;
      plan.motion_prediction_confident = variant != Case::Uncertain;
      plan.motion_velocity_age_ms = variant == Case::Stale ? cfg.motion_search_confidence_ms + 1 : 80;
      auto recent = reliable_observation(plan, TemplateKind::kRecent, prior, i);
      recent.decoded_bbox = decoded;
      if (variant == Case::Edge) recent.edge_clip = TrackerObservation::EdgeClip{decoded, prior, true};
      const auto out = c.finish_frame(plan, {recent}, std::nullopt);
      const auto tag = " extent case " + std::to_string(static_cast<int>(variant));
      if (i < 5) {
        expect_true(!out.accepted && out.recovery_confirmation_hits == std::size_t(i - 2),
                    "three hits still required" + tag);
      } else if (variant == Case::Tall || variant == Case::Wide) {
        expect_true(!out.accepted && !out.reacquired && !out.template_transition &&
                    std::string(out.recovery_reason) == "VEHICLE_RECOVERY_EXTENT_CONFLICT" &&
                    !out.search_hint && c.recovery_candidates_.size() == 0,
                    "excessive decoded extent resets confirmation before STAGE" + tag);
        plan = c.begin_frame(6, 240, false);
        const auto next = c.finish_frame(plan, reliable_pair(plan, prior, 6), std::nullopt);
        expect_true(!next.accepted && !next.template_transition,
                    "one tracker frame cannot reuse old detector support" + tag);
      } else {
        expect_true(out.accepted && out.reacquired && out.template_transition,
                    "ordinary verification remains available" + tag);
      }
    }
  }
}

void test_road3_weak_recovery_refinement() {
  using namespace nanotrack;
  enum class Case { Forward, Reverse, Sideways, Strong, StrongTrim, StrongAmbiguous, Disabled, Slow, Stale, Zoom, Camera };
  for (const auto variant : {Case::Forward, Case::Reverse, Case::Sideways, Case::Strong,
                             Case::StrongTrim, Case::StrongAmbiguous,
                             Case::Disabled, Case::Slow, Case::Stale, Case::Zoom, Case::Camera}) {
    ControllerConfig cfg;
    cfg.detector_target_mode = DetectorTargetMode::kFullObject;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.road3_vehicle_weak_recovery_refine = variant != Case::Disabled;
    cfg.road3_vehicle_tight_output = variant == Case::StrongTrim || variant == Case::StrongAmbiguous;
    cfg.motion_search_enabled = true;
    cfg.recovery_requires_detector_support = true;
    const bool horizontal = variant == Case::Sideways;
    const BBox prior{100, 100, 40, 40};
    const BBox measured = variant == Case::Zoom ? BBox{94, 94, 52, 52} :
                          horizontal ? BBox{90, 100, 60, 40} : BBox{100, 90, 40, 60};
    ResolvedControllerFixture c(cfg);
    c.initialize(prior, 0, 0, {400, 300}, make_fixed_target_class(2, true));
    reject_frame(c, 1, 40);
    auto plan = c.begin_frame(2, 80, true);
    const bool strong = variant == Case::Strong || cfg.road3_vehicle_tight_output;
    DetectorBatch batch{2, 80, {{measured, strong ? .7F : .45F, 2}}};
    if (plan.detector_request) batch.generation = plan.detector_request->generation;
    expect_true(!c.finish_frame(plan, {}, batch).accepted, "a weak extent cannot bypass verification");
    for (int i = 3; i <= 4; ++i) {
      plan = c.begin_frame(i, 40 * i, false);
      plan.motion_predicted_bbox = prior;
      plan.motion_prediction_confident = true;
      plan.motion_velocity_age_ms = variant == Case::Stale ? cfg.motion_search_confidence_ms + 1 : 80;
      plan.motion_velocity_x = horizontal ? 20.F : 0.F;
      plan.motion_velocity_y = horizontal ? 0.F : variant == Case::Reverse ? -20.F :
                               variant == Case::Slow ? 1.F : 20.F;
      plan.camera_motion_applied = variant == Case::Camera;
      plan.detector_same_class_ambiguous = variant == Case::StrongAmbiguous;
      auto pair = reliable_pair(plan, measured, i);
      for (auto& obs : pair) obs.decoded_bbox = measured;
      const auto out = c.finish_frame(plan, pair, std::nullopt);
      expect_true(out.reacquired == (i == 4) && out.accepted == (i == 4),
                  "refinement keeps the recovery confirmation window");
      if (i == 3) continue;
      const bool refine = variant == Case::Forward || variant == Case::Reverse || horizontal ||
                          variant == Case::StrongTrim;
      const BBox expected = !refine ? measured : horizontal ? BBox{110, 100, 40, 40}
          : BBox{100, variant == Case::Reverse ? 90.F : 110.F, 40, 40};
      expect_true(out.weak_recovery_trail_trimmed == refine && out.template_transition &&
                  bbox_iou(out.template_transition->bbox, expected) > .999F &&
                  bbox_iou(c.current_bbox(), expected) > .999F &&
                  bbox_iou(out.control_bbox, expected) > .999F &&
                  bbox_iou(out.tracking_bbox, expected) > .999F,
                  "template, motion and published extent share recovery geometry case " +
                      std::to_string(static_cast<int>(variant)));
    }
  }
}

void test_road3_weak_recovery_trial_offset() {
  using namespace nanotrack;
  const BBox target{100, 100, 40, 40};
  enum class Trial { Legacy, Converged, Reversed, Ambiguous, FailedAbort, WeakMargin, Unsettled, Clipped };
  const auto run = [&](bool guard, int id, float confidence, int offset_frames,
                       Trial trial_type = Trial::Legacy) {
    ControllerConfig config;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    config.detector_profile.vocabulary = config.detector_vocabulary = DetectorVocabulary::kRoad3;
    config.detector_profile.staged = true;
    config.road3_vehicle_weak_template_guard = guard;
    config.road3_vehicle_resume_fit = trial_type != Trial::Legacy;
    if (trial_type == Trial::WeakMargin) config.reliable_peak_margin = .04F;
    config.motion_search_enabled = true;
    config.recovery_requires_detector_support = true;
    config.recent_probation_frames = 3;
    ResolvedControllerFixture controller(config);
    controller.initialize(target, 0, 0, {400, 300}, make_fixed_target_class(id, true));
    reject_frame(controller, 1, 40);
    auto plan = controller.begin_frame(2, 80, true);
    DetectorBatch batch{2, 80, {{target, confidence, id}}};
    if (plan.detector_request) batch.generation = plan.detector_request->generation;
    expect_true(!controller.finish_frame(plan, {}, batch).accepted,
                "a detector cannot directly stage a recovery template");
    for (int i = 3; i <= 4; ++i) {
      plan = controller.begin_frame(i, i * 40, false);
      const auto out = controller.finish_frame(plan, {
          reliable_observation(plan, TemplateKind::kRecent, target, i),
          reliable_observation(plan, TemplateKind::kSafe, target, i)}, std::nullopt);
      expect_true(out.accepted == (i == 4) && out.reacquired == (i == 4),
                  "weak trial policy must retain the original verification budget");
    }
    const bool guarded = guard && id == 2 && confidence < .60F;
    expect_true(controller.weak_vehicle_probation_ == guarded,
                "guard binds only to a verified weak vehicle slot");
    if (guarded) {
      controller.recovery_probation_detector_hits_ = 1;
      controller.last_recovery_probation_detector_source_ = 2;
    }
    for (int i = 0; i < 5 && controller.has_template_probation(); ++i) {
      plan = controller.begin_frame(5 + i, (5 + i) * 40, false);
      BBox staged = target;
      staged.y -= i < offset_frames ? 7.F : 0.F;
      if (trial_type == Trial::Reversed && i == 1) staged.y = target.y + 7.F;
      if (trial_type == Trial::Ambiguous && i == 1) plan.detector_same_class_ambiguous = true;
      if (trial_type == Trial::Unsettled && i == 2) plan.motion_predicted_bbox.y += 6.F;
      auto trial = reliable_observation(plan, TemplateKind::kStaged, staged, i + 5);
      trial.metrics.raw_score = .9999F;
      auto recent = reliable_observation(plan, TemplateKind::kRecent, target, i + 5);
      if (trial_type == Trial::WeakMargin && i == 1) recent.metrics.peak_margin = .075F;
      if (trial_type == Trial::Clipped && i == 1) trial.decoded_bbox = BBox{0,93,40,40};
      auto out = controller.LongTermController::finish_frame(plan, {recent, trial}, std::nullopt);
      if (out.template_transition) {
        const bool failed = trial_type == Trial::FailedAbort;
        if (failed) {
          auto forged = out;
          forged.template_transition->retain_recent = false;
          expect_true(out.template_transition->retain_recent &&
              !controller.publish_template_transition(forged, TemplateTransitionResult::kApplied),
              "a mismatched discard acknowledgement cannot retain a track");
        }
        expect_true(controller.publish_template_transition(out, failed ?
            TemplateTransitionResult::kTrackerRejected : TemplateTransitionResult::kApplied),
            "acknowledge the exact staged slot once");
      }
      if (guarded && i < offset_frames) {
        expect_true(out.selected_template == TemplateKind::kRecent &&
                        out.template_action != TemplateAction::kCommitRecent &&
                        controller.probation_reliable_frames_ == 0 &&
                        controller.recovery_probation_detector_hits_ == 0,
                    "strong but displaced trial cannot teach committed Recent");
        if (i == 2 && trial_type == Trial::Converged) {
          expect_true(out.template_action == TemplateAction::kRollbackRecent &&
              out.template_transition->retain_recent && out.accepted && !out.reacquired &&
              out.observation_valid && out.control_source == ControlSource::kObservation &&
              std::string(out.recovery_reason) == "RECOVERY_RETAINED_RECENT" &&
              controller.recovery_rollback_.empty() && !controller.resume_search_after_rollback_,
              "discard only the displaced trial after three converged Recent observations");
        } else if (i == 2) {
          expect_true(out.template_action == TemplateAction::kRollbackRecent &&
                          !out.accepted && out.tracking_phase == TrackingPhase::kSearching &&
                          out.control_source != ControlSource::kObservation,
                      "persistent weak trial offset restores pre-recovery search");
        } else {
          expect_true(out.accepted && out.tracking_bbox.y == target.y &&
                          std::string(out.recovery_reason) == "WEAK_RECOVERY_TEMPLATE_OFFSET",
                      "reliable committed head keeps the current position during offset");
        }
      } else {
        const int clean = i + 1 - (guarded ? offset_frames : 0);
        expect_true(out.selected_template == TemplateKind::kStaged && out.accepted &&
                        (out.template_action == TemplateAction::kCommitRecent) == (clean == 3),
                    "a full clean window is needed after an isolated offset");
      }
    }
    expect_true(!controller.has_template_probation() && !controller.weak_vehicle_probation_ &&
                    controller.weak_vehicle_split_frames_ == 0,
                "commit and rollback retire weak slot metadata");
  };
  run(true, 2, .45F, 3);
  for (auto trial : {Trial::Converged, Trial::Reversed, Trial::Ambiguous, Trial::FailedAbort,
                     Trial::WeakMargin, Trial::Unsettled, Trial::Clipped})
    run(true, 2, .45F, 3, trial);
  run(true, 2, .45F, 1);
  run(true, 2, .60F, 3);
  run(false, 2, .45F, 3);
  run(true, 0, .35F, 3);
}

void test_fresh_detector_anchor_survives_unconfirmed_tracker_offset() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.detector_interval_ms = 20;
  config.detector_candidate_max_center_ratio = 1.0F;
  config.search_reacquisition_min_age_ms = 0;
  config.recovery_confirmation_required = 3;
  ResolvedControllerFixture controller(config);
  const BBox initial{100, 100, 40, 40};
  const BBox detector_box{102, 102, 40, 40};
  controller.initialize(initial, 0, 0, {400, 300}, make_fixed_target_class(2, true));
  reject_frame(controller, 1, 40);
  auto plan = controller.begin_frame(2, 80, true);
  expect_true(plan.detector_request.has_value(),
              "detector anchor fixture requests a candidate after loss");
  DetectorBatch batch{2, 80, {{detector_box, 0.9F, 2}}};
  if (plan.detector_request) batch.generation = plan.detector_request->generation;
  controller.finish_frame(plan, {}, batch);

  plan = controller.begin_frame(3, 120, false);
  expect_true(plan.recovery_probe && plan.predicted_bbox.x == detector_box.x &&
                  plan.predicted_bbox.y == detector_box.y,
              "fresh detector supplies the first confirmation crop");
  const BBox offset{96, 96, 40, 40};
  const auto output = controller.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, offset, 3),
             reliable_observation(plan, TemplateKind::kSafe, offset, 3)},
      std::nullopt);
  expect_true(!output.accepted && output.recovery_confirmation_hits == 1,
              "one offset tracker response cannot authorize recovery");

  plan = controller.begin_frame(4, 160, false);
  expect_true(plan.recovery_probe && plan.predicted_bbox.x == detector_box.x &&
                  plan.predicted_bbox.y == detector_box.y &&
                  plan.search_hint &&
                  plan.search_hint->projected_bbox.x == detector_box.x &&
                  plan.search_hint->projected_bbox.y == detector_box.y,
              "unconfirmed tracker offset does not drag the next crop away from detector");
  controller.abort_frame();

  ResolvedControllerFixture small_offset(config);
  small_offset.initialize(initial, 0, 0, {400, 300}, make_fixed_target_class(2, true));
  reject_frame(small_offset, 1, 40);
  plan = small_offset.begin_frame(2, 80, true);
  if (plan.detector_request) batch.generation = plan.detector_request->generation;
  small_offset.finish_frame(plan, {}, batch);
  plan = small_offset.begin_frame(3, 120, false);
  const BBox near_tracker{101, 101, 40, 40};
  small_offset.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, near_tracker, 3),
             reliable_observation(plan, TemplateKind::kSafe, near_tracker, 3)},
      std::nullopt);
  plan = small_offset.begin_frame(4, 160, false);
  expect_true(plan.recovery_probe && plan.predicted_bbox.x == near_tracker.x &&
                  plan.predicted_bbox.y == near_tracker.y,
              "small tracker offset retains the existing crop center");
  small_offset.abort_frame();
}

void test_subtarget_probe_abort_does_not_advance_cursor() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kSubtarget;
  config.detector_subtarget_max_probes = 2;
  config.detector_interval_ms = 20;
  ResolvedControllerFixture controller(config);
  controller.initialize({40, 30, 20, 20}, 0, 0, {400, 240}, make_fixed_target_class(0, true));
  controller.finish_frame(controller.begin_frame(1, 20, false), {}, std::nullopt);

  const auto seed = [&](const SearchPlan& plan) {
    expect_true(plan.detector_request.has_value(), "abort fixture has an eligible seed");
    DetectorBatch batch{plan.frame_id, plan.timestamp_ms, {{{110, 60, 100, 80}, 0.9F, 0}}};
    if (plan.detector_request) batch.generation = plan.detector_request->generation;
    controller.finish_frame(plan, {}, batch);
  };
  seed(controller.begin_frame(2, 40, true));
  const auto planned = controller.begin_frame(3, 60, false);
  const auto* candidate = planned.recovery_probe
      ? controller.recovery_candidates_.find(*planned.recovery_probe) : nullptr;
  expect_true(candidate && candidate->subtarget_probes_attempted == 0 &&
                  planned.detector_probe_index == 0,
              "opening an eligible subtarget frame plans without consuming the cursor");
  controller.abort_frame();
  const auto retry = controller.begin_frame(3, 60, true);
  expect_true(!retry.recovery_probe, "aborted candidate cannot replay on the retried frame");
  seed(retry);
  const auto fresh = controller.begin_frame(4, 80, false);
  expect_true(fresh.recovery_probe && fresh.recovery_probe != planned.recovery_probe &&
                  fresh.detector_probe_index == 0,
              "the fresh seed starts at the initial offset after abort");
  controller.abort_frame();
}

void test_atomic_search_reacquisition_and_template_probation() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.motion_search_confidence_ms = 1000;
  config.recent_probation_frames = 2;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  ControllerConfig delayed_recovery = config;
  delayed_recovery.search_reacquisition_min_age_ms = 100;
  ResolvedControllerFixture minimum_age(delayed_recovery);
  const BBox initial{40, 30, 20, 20};
  minimum_age.initialize(initial, 0, 0, {240, 160});
  reject_frame(minimum_age, 1, 40);
  for (std::uint64_t frame : {2U, 3U}) {
    auto early_plan = minimum_age.begin_frame(frame, frame * 40, false);
    const auto early = minimum_age.finish_frame(
        early_plan,
        {reliable_observation(early_plan, TemplateKind::kRecent,
                              early_plan.predicted_bbox, frame)},
        std::nullopt);
    expect_true(!early.accepted && !early.search_hint,
                "visual confirmations before minimum search age cannot seed recovery");
  }
  for (std::uint64_t frame : {4U, 5U}) {
    auto mature_plan = minimum_age.begin_frame(frame, frame * 40, false);
    const auto mature = minimum_age.finish_frame(
        mature_plan,
        {reliable_observation(mature_plan, TemplateKind::kRecent,
                              mature_plan.predicted_bbox, frame)},
        std::nullopt);
    expect_true((frame == 4 && !mature.accepted && mature.search_hint) ||
                    (frame == 5 && mature.accepted && mature.reacquired),
                "mature search still requires two consistent visual confirmations");
  }
  ResolvedControllerFixture controller(config);
  controller.initialize(initial, 0, 0, {240, 160});
  auto output = reject_frame(controller, 1, 40);
  const BBox committed_before = controller.current_bbox();

  auto plan = controller.begin_frame(2, 80, false);
  output = controller.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent,
                            plan.predicted_bbox, 2)},
      std::nullopt);
  expect_true(!output.accepted && output.control_valid &&
                  output.template_action == TemplateAction::kNone &&
                  controller.current_bbox().x == committed_before.x,
              "one recent hit remains shadow-only with motion control");

  plan = controller.begin_frame(3, 120, false);
  const BBox confirmed = plan.predicted_bbox;
  output = controller.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, confirmed, 3)},
      std::nullopt);
  expect_true(output.accepted && output.reacquired &&
                  output.accepted_observation_path ==
                      AcceptedObservationPath::kSearchReacquisition &&
                  output.control_source == ControlSource::kObservation &&
                  output.template_action == TemplateAction::kStageRecent &&
                  controller.current_bbox().x == confirmed.x &&
                  !controller.motion_search_active_,
              "second identity-consistent recent hit commits atomically and stages recent probation");

  plan = controller.begin_frame(4, 160, false);
  output = controller.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, 4),
       reliable_observation(plan, TemplateKind::kStaged, plan.predicted_bbox, 4)},
      std::nullopt);
  expect_true(output.accepted && !output.reacquired &&
                  output.template_action == TemplateAction::kNone,
              "first post-commit reliable probation frame does not commit recent");
  plan = controller.begin_frame(5, 200, false);
  output = controller.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, 5),
       reliable_observation(plan, TemplateKind::kStaged, plan.predicted_bbox, 5)},
      std::nullopt);
  expect_true(output.accepted && !output.reacquired &&
                  output.template_action == TemplateAction::kCommitRecent,
              "configured reliable probation frames commit recent exactly once");

  ResolvedControllerFixture rollback_probation(config);
  rollback_probation.initialize(initial, 0, 0, {240, 160});
  reject_frame(rollback_probation, 1, 40);
  for (std::uint64_t frame : {2U, 3U}) {
    plan = rollback_probation.begin_frame(frame, frame * 40, false);
    output = rollback_probation.finish_frame(
        plan,
        {reliable_observation(plan, TemplateKind::kRecent,
                              plan.predicted_bbox, frame)},
        std::nullopt);
  }
  expect_true(output.template_action == TemplateAction::kStageRecent,
              "atomic search recovery stages a probationary recent template");
  plan = rollback_probation.begin_frame(4, 160, false);
  output = rollback_probation.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent,
                            plan.predicted_bbox, 4),
       rejected_observation(plan, TemplateKind::kStaged,
                            plan.predicted_bbox, 4)},
      std::nullopt);
  expect_true(!output.accepted &&
                  output.tracking_phase == TrackingPhase::kSearching &&
                  output.template_action == TemplateAction::kRollbackRecent,
              "recovery probation failure rolls back and resumes search");

  ControllerConfig strict_probation = config;
  strict_probation.detector_confirmation_iou = 0.50F;
  strict_probation.template_agreement_iou = 0.80F;
  ResolvedControllerFixture threshold_split(strict_probation);
  threshold_split.initialize(initial, 0, 0, {240, 160});
  reject_frame(threshold_split, 1, 40);
  for (std::uint64_t frame : {2U, 3U}) {
    plan = threshold_split.begin_frame(frame, frame * 40, false);
    output = threshold_split.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, initial, frame)},
        std::nullopt);
  }
  expect_true(output.template_action == TemplateAction::kStageRecent,
              "strict probation fixture stages a candidate after two valid observations");
  plan = threshold_split.begin_frame(4, 160, false);
  BBox recent_shifted = initial;
  BBox staged_shifted = initial;
  recent_shifted.x += 2;
  staged_shifted.x += 6;
  output = threshold_split.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, recent_shifted, 4),
       reliable_observation(plan, TemplateKind::kStaged, staged_shifted, 4)},
      std::nullopt);
  expect_true(output.template_iou > 0.66F && output.template_iou < 0.67F &&
                  output.accepted && output.trusted_for_state_update &&
                  output.tracking_phase == TrackingPhase::kTracking &&
                  output.selected_template == TemplateKind::kStaged &&
                  output.template_action == TemplateAction::kNone &&
                  threshold_split.current_bbox().x == staged_shifted.x &&
                  threshold_split.last_trusted_timestamp_ms_ == 160,
              "reliable staged recovery survives one divergent recent response");
  plan = threshold_split.begin_frame(5, 200, false);
  expect_true(plan.tracking_phase == TrackingPhase::kTracking &&
                  plan.template_run_mode == TemplateRunMode::kStagedAndRecent &&
                  !plan.recovery_probe,
              "recovery probation keeps recent and staged heads active");
  recent_shifted.x += 8;
  auto staged_dip = reliable_observation(
      plan, TemplateKind::kStaged, plan.predicted_bbox, 5);
  staged_dip.metrics.peak_margin = 0.01F;
  output = threshold_split.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, recent_shifted, 5),
       staged_dip},
      std::nullopt);
  expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                  output.selected_template == TemplateKind::kStaged &&
                  output.observation_present && !output.accepted &&
                  output.control_valid,
              "an isolated staged response dip remains tentative");
  expect_true(output.template_action == TemplateAction::kNone,
              "a tentative staged response does not request rollback");
  expect_true(output.template_probation_active,
              "a tentative staged response preserves recovery probation");
  plan = threshold_split.begin_frame(6, 240, false);
  expect_true(plan.template_run_mode == TemplateRunMode::kStagedAndRecent,
              "tentative staged control retains staged mode, actual=" +
                  std::to_string(static_cast<int>(plan.template_run_mode)));
  threshold_split.abort_frame();

  ResolvedControllerFixture off_probe(config);
  off_probe.initialize(initial, 0, 0, {240, 160});
  reject_frame(off_probe, 1, 40);
  plan = off_probe.begin_frame(2, 80, false);
  output = off_probe.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, initial, 2)},
      std::nullopt);
  expect_true(!output.accepted && output.recovery_confirmation_hits == 1,
              "first independent NanoTrack recovery hit awaits confirmation");
  plan = off_probe.begin_frame(3, 120, false);
  expect_true(plan.recovery_probe.has_value(),
              "first NanoTrack hit becomes the next recovery probe");
  const BBox evolved{43.5F, 27.5F, 25.0F, 25.0F};
  expect_true(!off_probe.recovery_candidates_.geometry_consistent(
                  plan.predicted_bbox, evolved),
              "fixture is outside strict probe geometry");
  output = off_probe.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, evolved, 3)},
      std::nullopt);
  expect_true(!output.recovery_conflict,
              "temporally associated off-probe hit is not an identity conflict");
  expect_true(output.recovery_confirmation_hits == 2,
              "temporally associated off-probe hit preserves the tracklet");
  expect_true(output.accepted && output.reacquired,
              "second temporally associated NanoTrack hit commits recovery");
  expect_true(std::string(output.recovery_reason) == "RECOVERY_STAGED",
              std::string("off-probe recovery reason, actual=") +
                  output.recovery_reason);

  ResolvedControllerFixture disagreement(config);
  disagreement.initialize(initial, 0, 0, {240, 160});
  reject_frame(disagreement, 1, 40);
  plan = disagreement.begin_frame(2, 80, false);
  output = disagreement.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, 2)},
      std::nullopt);
  plan = disagreement.begin_frame(3, 120, false);
  output = disagreement.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent,
                            plan.predicted_bbox, 3),
       reliable_observation(plan, TemplateKind::kSafe,
                            BBox{180, 100, 20, 20}, 3)},
      std::nullopt);
  expect_true(!output.accepted && output.control_valid && output.recovery_conflict &&
                  output.template_action == TemplateAction::kNone,
              "reliable recent/safe disagreement keeps both hypotheses out of control");
  expect_true(disagreement.recovery_conflict_seen_,
              "identity conflict persists as evidence for this loss episode");

  ResolvedControllerFixture expired(config);
  expired.initialize(initial, 0, 0, {240, 160});
  reject_frame(expired, 1, 40);
  plan = expired.begin_frame(2, 80, false);
  expired.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent,
                            plan.predicted_bbox, 2)},
      std::nullopt);
  plan = expired.begin_frame(5, 200, false);
  output = expired.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent,
                            plan.predicted_bbox, 5)},
      std::nullopt);
  expect_true(!output.accepted && !output.reacquired,
              "second hit outside confirmation window cannot commit");
}

void test_off_center_recovery_motion_audit() {
  using namespace nanotrack;
  const BBox initial{40, 30, 20, 20};
  for (const bool far : {false, true}) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    config.recovery_motion_audit_enabled = true;
    config.recovery_confirmation_required = 3;
    config.max_center_distance = 10.0F;
    const BBox candidate = far ? BBox{75, 50, 20, 20} : initial;
    ResolvedControllerFixture controller(config);
    controller.initialize(initial, 0, 0, {240, 160});
    reject_frame(controller, 1, 40);
    auto plan = controller.begin_frame(2, 80, false);
    controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kDetector, candidate, 0.9F,
        plan.timestamp_ms, 2, false, 0.0F);
    auto output = controller.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, candidate, 2),
         reliable_observation(plan, TemplateKind::kSafe, candidate, 2)}, std::nullopt);
    expect_true(!output.accepted, "first candidate hit remains provisional");
    plan = controller.begin_frame(3, 120, false);
    expect_true(plan.recovery_motion_audit == far,
                "only an off-center detector-supported hit triggers the audit");
    if (!far) {
      controller.abort_frame();
      continue;
    }
    expect_true(plan.hypothesis_source == HypothesisSource::kMotion &&
                    plan.recovery_probe && plan.search_hint && !plan.search_hint->used,
                "motion audit preserves candidate identity without using its crop");
    expect_near(plan.predicted_bbox.x, plan.motion_predicted_bbox.x, 0.001F,
                "audit uses independent motion center");
    expect_true(!controller.recovery_motion_audited_candidate_,
                "planning alone must not count as a completed motion audit");
    output = controller.finish_frame(plan, {}, std::nullopt);
    expect_true(controller.recovery_motion_audited_candidate_ == plan.recovery_probe,
                "completed audit records the inspected candidate");
    expect_true(!output.accepted, "empty motion audit cannot authorize recovery");
    plan = controller.begin_frame(4, 160, false);
    expect_true(!plan.recovery_motion_audit && plan.recovery_probe &&
                    plan.hypothesis_source == HypothesisSource::kDetector,
                "missing motion evidence does not permanently veto a distant candidate");
    controller.abort_frame();
    expect_true(!controller.recovery_motion_audited_candidate_ &&
                    controller.recovery_candidates_.size() == 0,
                "abort invalidates both recovery evidence and audit history");
  }
}

void test_motion_audit_survives_detector_metadata_expiry() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.recovery_motion_audit_enabled = true;
  config.recovery_conflict_requires_detector = true;
  config.recovery_confirmation_required = 3;
  config.max_center_distance = 10.0F;
  ResolvedControllerFixture controller(config);
  const BBox initial{40, 30, 20, 20};
  const BBox candidate{75, 50, 20, 20};
  controller.initialize(initial, 0, 0, {240, 160});
  reject_frame(controller, 1, 40);
  for (std::uint64_t frame : {2U, 3U, 4U}) {
    const auto plan = controller.begin_frame(frame, frame * 40, false);
    if (frame == 2) {
      controller.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
          candidate, 0.9F, plan.timestamp_ms, 2, false, 0.0F);
    }
    std::vector<TrackerObservation> observations;
    if (frame == 4) {
      observations = {reliable_observation(plan, TemplateKind::kRecent, candidate, frame),
                      reliable_observation(plan, TemplateKind::kSafe, candidate, frame)};
    }
    const auto output = controller.finish_frame(plan, observations, std::nullopt);
    expect_true(!output.accepted, "late first tracker hit cannot commit recovery");
  }
  const auto plan = controller.begin_frame(5, 200, false);
  const auto* probe = plan.recovery_probe
      ? controller.recovery_candidates_.find(*plan.recovery_probe) : nullptr;
  expect_true(probe && !probe->from(RecoveryCandidateSource::kDetector) &&
                  probe->has_detector_supported_hit(),
              "expired detector metadata preserves its tracker-supported handoff");
  expect_true(plan.recovery_motion_audit &&
                  plan.hypothesis_source == HypothesisSource::kMotion,
              "detector metadata expiry must not bypass the independent audit");
  controller.abort_frame();
}

void test_far_recovery_needs_verified_detector_triad() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.recovery_requires_detector_support = true;
  config.recovery_confirmation_required = 3;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  const BBox initial{40, 30, 20, 20};
  const BBox returned{125, 90, 20, 20};
  ResolvedControllerFixture controller(config);
  controller.initialize(initial, 0, 0, {240, 160});
  reject_frame(controller, 1, 40);
  ControllerOutput output;
  for (std::uint64_t frame : {2U, 3U, 4U}) {
    const auto plan = controller.begin_frame(frame, frame * 40, false);
    if (frame == 2) {
      const auto detector_key = controller.recovery_candidates_.observe(
          RecoveryCandidateSource::kDetector, returned, 0.9F,
          plan.timestamp_ms, 2, false, 0.0F);
      expect_true(detector_key.has_value(), "returning detector candidate is queued");
    }
    output = controller.finish_frame(
        plan,
        {reliable_observation(plan, TemplateKind::kRecent, returned, frame),
         reliable_observation(plan, TemplateKind::kSafe, returned, frame)},
        std::nullopt);
    if (frame < 4) {
      expect_true(!output.accepted && !output.reacquired,
                  "distant candidate remains provisional before three tracker hits");
    }
  }
  expect_true(output.accepted && output.reacquired &&
                  output.selected_template == TemplateKind::kRecent &&
                  output.control_source == ControlSource::kObservation,
              "unique detector and three agreeing tracker hits override stale motion center");

  ResolvedControllerFixture exited(config);
  const BBox edge{40, 140, 20, 20};
  const BBox other_car{45, 60, 20, 20};
  exited.initialize(edge, 0, 0, {240, 160});
  reject_frame(exited, 1, 40);
  for (std::uint64_t frame : {2U, 3U, 4U}) {
    const auto plan = exited.begin_frame(frame, frame * 40, false);
    if (frame == 2) {
      exited.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
                                          other_car, 0.9F, plan.timestamp_ms,
                                          2, false, 0.0F);
    }
    output = exited.finish_frame(
        plan,
        {reliable_observation(plan, TemplateKind::kRecent, other_car, frame),
         reliable_observation(plan, TemplateKind::kSafe, other_car, frame)},
        std::nullopt);
  }
  expect_true(!output.accepted && !output.reacquired,
              "interior object cannot replace a target that coasted at the image edge");
}

void test_exit_recovery_accounts_for_displacement_along_boundary() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.recovery_requires_detector_support = true;
  config.recovery_confirmation_required = 3;
  config.max_center_distance = 10.0F;
  const std::vector<std::pair<BBox, BBox>> jumps{
      {{40,140,20,20}, {150,137,20,20}},
      {{40,0,20,20}, {150,3,20,20}},
      {{0,40,20,20}, {3,120,20,20}},
      {{220,40,20,20}, {217,120,20,20}},
      {{40,140,20,20}, {44,138,20,20}}};
  for (std::size_t index=0; index<jumps.size(); ++index) {
    ResolvedControllerFixture controller(config);
    controller.initialize(jumps[index].first,0,0,{240,160});
    reject_frame(controller,1,40);
    bool accepted=false;
    for (std::uint64_t frame : {2U,3U,4U}) {
      const auto plan=controller.begin_frame(frame,frame*40,false);
      if (frame==2) controller.recovery_candidates_.observe(
          RecoveryCandidateSource::kDetector,jumps[index].second,.9F,
          plan.timestamp_ms,2,false,0.0F);
      const auto output=controller.finish_frame(plan,
          {reliable_observation(plan,TemplateKind::kRecent,jumps[index].second,frame),
           reliable_observation(plan,TemplateKind::kSafe,jumps[index].second,frame)},
          std::nullopt);
      accepted=accepted || output.reacquired;
    }
    expect_true(accepted==(index==4),
                "large inward boundary jump is rejected on every edge; nearby return remains eligible");
  }
}

void test_current_raw_triad_restarts_only_verified_alias() {
  using namespace nanotrack;
  using Source = RecoveryCandidateSource;
  for (int scenario = 0; scenario < 7; ++scenario) {
    ControllerConfig cfg;
    cfg.detector_max_candidates = 3;
    cfg.recovery_confirmation_required = 3;
    cfg.detector_confirmation_iou = .5F;
    cfg.detector_confirmation_center_distance = .35F;
    cfg.detector_confirmation_max_area_log_change = .5F;
    cfg.detector_confirmation_max_aspect_log_change = .4F;
    cfg.detector_stale_ms = 150;
    cfg.motion_search_enabled = true;
    ResolvedControllerFixture controller(cfg);
    const BBox trusted{977,712,31,35};
    controller.initialize(trusted,0,0,{1920,1080},
        scenario == 3 ? make_unknown_target_class(TargetClassReason::kNoMatch) :
                        make_fixed_target_class(2,true));
    controller.loss_start_ms_ = 0;
    auto& aliases = controller.recovery_candidates_;
    const BBox old_detector{969.613403F,732.647095F,31.205383F,29.188293F};
    const BBox r226{969.694458F,727.207886F,32.371277F,29.613525F};
    const BBox s226{970.021973F,728.747803F,32.620728F,30.411377F};
    const BBox r227{969.203308F,726.863770F,32.991821F,30.791016F};
    const BBox s227{969.552612F,728.725708F,33.189758F,31.648682F};
    const BBox r228{968.229980F,726.029358F,32.677246F,31.930847F};
    const BBox s228{968.447510F,727.090393F,32.941223F,32.574585F};
    const BBox detector{966.519409F,723.125549F,40.062012F,43.151733F};
    const BBox r229{964.485107F,723.034668F,38.587280F,42.374390F};
    const BBox s229{965.074707F,723.799194F,39.229492F,43.250122F};
    aliases.expire(225, 7500, 1);
    const auto old = aliases.observe(Source::kDetector, old_detector, .8F, 7433, 2);
    expect_true(old && aliases.focus_detector(*old), "alias fixture focuses old detection");
    aliases.expire(226, 7533, 1);
    aliases.observe(Source::kRecent, r226);
    aliases.observe(Source::kSafe, s226);
    aliases.expire(227, 7567, 1);
    aliases.observe(Source::kRecent, r227);
    aliases.observe(Source::kSafe, s227, 0.F, std::nullopt, std::nullopt, true);
    aliases.expire(228, 7600, 1);
    const auto fresh = aliases.observe(Source::kDetector, detector, .8F, 7500, 2,
                                       true, 0.F, std::nullopt);
    expect_true(fresh && fresh != old, "new shape gets a distinct detector key");
    if (scenario != 6) {
      aliases.observe(Source::kRecent, r228);
      aliases.observe(Source::kSafe, s228);
      expect_true(aliases.conflicted() && aliases.conflict_trace() &&
             std::string(aliases.conflict_trace()->origin) == "MULTIPLE_ASSOCIATIONS",
             "recorded raw geometry reproduces association conflict");
    }
    aliases.expire(229, 7633, 1);

    SearchPlan plan;
    plan.frame_id = 229;
    plan.timestamp_ms = 7633;
    plan.predicted_bbox = detector;
    plan.motion_predicted_bbox = scenario == 2 ? BBox{800,600,31,35} : trusted;
    plan.recovery_probe = fresh;
    plan.recovery_motion_audit = scenario == 4;
    auto r = reliable_observation(plan,TemplateKind::kRecent,detector);
    auto safe = reliable_observation(plan,TemplateKind::kSafe,detector);
    r.decoded_bbox = r229;
    safe.decoded_bbox = scenario == 5 ? BBox{1100,700,40,43} : s229;
    if (scenario == 1) safe.metrics.psr = 0.F;
    ControllerOutput output;
    const auto recovered = controller.confirm_recovery_candidate(plan,
        controller.evaluate(r,plan),controller.evaluate(safe,plan),output);
    expect_true(output.recovery_alias_restarted == ((scenario == 0 || scenario == 6)),
                "runtime restart needs two reliable raw heads, known class and nearby nonaudit probe");
    expect_true(!recovered && !output.accepted && !output.reacquired &&
                    controller.current_bbox_.x == trusted.x,
                "alias restart cannot accept, stage or move trusted geometry by itself");
    if ((scenario == 0 || scenario == 6)) {
      expect_true(output.recovery_confirmation_hits == 1 && !output.recovery_conflict,
                  "runtime observes only one new verification after retirement");
      RuntimeFrameResult result;
      result.output = output;
      expect_true(make_tracking_log_row(result,"before").note.find("RECOVERY_ALIAS_RESTART") != std::string::npos,
                  "actual runtime restart is recorded in frame diagnostics");
    }
  }
}

void test_near_detector_triad_recovers_changed_target_aspect() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.recovery_requires_detector_support = true;
  config.recovery_confirmation_required = 3;
  config.detector_max_candidates = 2;
  config.recent_visibility_height_ratio = 0.98F;
  config.recent_visibility_center_residual = 0.04F;
  const FrameSize frame{500, 350};
  const BBox committed{100, 100, 60, 120};
  const BBox target{130, 140, 120, 60};
  ResolvedControllerFixture controller(config);
  controller.initialize(committed, 0, 0, frame);
  reject_frame(controller, 1, 40);
  auto plan = controller.begin_frame(2, 80, false);
  const auto detector_key = controller.recovery_candidates_.observe(
      RecoveryCandidateSource::kDetector, target, 0.90F, 80, 2, false, 0.01F);
  controller.recovery_candidates_.observe(
      RecoveryCandidateSource::kDetector, {310, 50, 50, 50},
      0.85F, 80, 2, false, 0.60F);
  controller.recovery_candidates_.observe(
      RecoveryCandidateSource::kDetector, {390, 50, 50, 50},
      0.80F, 80, 2, false, 0.80F);
  expect_true(detector_key && controller.recovery_candidates_.conflicted(),
              "unrelated detector overflow is retained as ambiguity");
  controller.finish_frame(plan, {}, std::nullopt);
  ControllerOutput output;
  for (std::uint64_t id : {3U, 4U}) {
    plan = controller.begin_frame(id, id * 40, false);
    expect_true(plan.recovery_probe == detector_key,
                "nearest detector remains the active recovery probe");
    auto recent = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, target, id),
        committed, frame);
    auto safe = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kSafe, target, id),
        committed, frame);
    expect_true(recent.decoded_bbox && recent.bbox.height > target.height,
                "ordinary committed-box clamp hides the new target aspect");
    output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    if (id == 3) {
      expect_true(!output.accepted && output.recovery_triad_eligible &&
                      output.recovery_triad_focused,
                  "first detector-supported decoded pair remains provisional");
    }
  }
  expect_true(output.accepted && output.reacquired &&
                  output.selected_template == TemplateKind::kRecent &&
                  output.recovery_conflict == false &&
                  std::fabs(output.tracking_bbox.height - target.height) < 1.0F,
              "second fresh NanoTrack pair recovers the new aspect without detector control");
  plan = controller.begin_frame(5, 200, false);
  const BBox committed_after_recovery = controller.current_bbox();
  const BBox settled{
      committed_after_recovery.x + 8.0F,
      committed_after_recovery.y + 2.0F,
      committed_after_recovery.width,
      committed_after_recovery.height * 0.96F};
  output = controller.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kRecent, settled, 5),
       reliable_observation(plan, TemplateKind::kStaged, settled, 5)},
      std::nullopt);
  expect_true(output.accepted && output.template_probation_active &&
                  output.selected_template == TemplateKind::kStaged,
              "fresh staged and recent agreement survives post-recovery height settling");

  ResolvedControllerFixture distant(config);
  distant.initialize(committed, 0, 0, frame);
  reject_frame(distant, 1, 40);
  plan = distant.begin_frame(2, 80, false);
  const BBox other{270, 140, 120, 60};
  distant.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
                                       other, 0.95F, 80, 2, false, 0.01F);
  distant.finish_frame(plan, {}, std::nullopt);
  for (std::uint64_t id : {3U, 4U}) {
    plan = distant.begin_frame(id, id * 40, false);
    const auto recent = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, other, id),
        committed, frame);
    const auto safe = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kSafe, other, id),
        committed, frame);
    output = distant.finish_frame(plan, {recent, safe}, std::nullopt);
  }
  expect_true(!output.accepted && !output.reacquired,
              "a distant lookalike cannot use detector recentering to bypass the old box clamp");

  const FrameSize edge_frame{500, 260};
  const BBox edge_committed{100, 100, 60, 120};
  const BBox edge_target{100, 180, 120, 80};
  ResolvedControllerFixture edge(config);
  edge.initialize(edge_committed, 0, 0, edge_frame);
  reject_frame(edge, 1, 40);
  plan = edge.begin_frame(2, 80, false);
  edge.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
                                    edge_target, 0.95F, 80, 2, false, 0.01F);
  edge.finish_frame(plan, {}, std::nullopt);
  for (std::uint64_t id : {3U, 4U}) {
    plan = edge.begin_frame(id, id * 40, false);
    auto recent = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, edge_target, id),
        edge_committed, edge_frame);
    auto safe = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kSafe, edge_target, id),
        edge_committed, edge_frame);
    output = edge.finish_frame(plan, {recent, safe}, std::nullopt);
  }
  expect_true(!output.accepted && !output.reacquired &&
                  !output.recovery_triad_eligible,
              "clipped detector box cannot rebase a full-object recovery size");
}

void test_conflicted_recovery_needs_matching_detector_evidence() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.max_center_distance = 10.0F;
  config.recovery_conflict_requires_detector = true;
  const BBox target{40, 30, 20, 20};

  ResolvedControllerFixture conflicted(config);
  conflicted.initialize(target, 0, 0, {240, 160}, make_fixed_target_class(2, true));
  reject_frame(conflicted, 1, 40);
  conflicted.recovery_conflict_seen_ = true;
  ControllerOutput output;
  for (std::uint64_t frame : {2U, 3U}) {
    const auto plan = conflicted.begin_frame(frame, frame * 40, false);
    output = conflicted.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, target, frame)},
        std::nullopt);
  }
  expect_true(!output.accepted && output.recovery_confirmation_hits >= 2 &&
                  !output.reacquired,
              "two tracker hits after identity conflict cannot alone authorize recovery");
  auto plan = conflicted.begin_frame(4, 160, false);
  const auto detector_key = conflicted.recovery_candidates_.observe(
      RecoveryCandidateSource::kDetector, target, 0.8F,
      plan.timestamp_ms, 2, false, 0.0F);
  expect_true(detector_key.has_value(),
              "matching detector evidence joins the live tracker hypothesis");
  output = conflicted.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, target, 4)},
      std::nullopt);
  expect_true(output.accepted && output.reacquired &&
                  output.selected_template == TemplateKind::kRecent,
              "same-candidate detector evidence allows NanoTrack-verified recovery");

  ResolvedControllerFixture clean(config);
  clean.initialize(target, 0, 0, {240, 160});
  reject_frame(clean, 1, 40);
  for (std::uint64_t frame : {2U, 3U}) {
    plan = clean.begin_frame(frame, frame * 40, false);
    output = clean.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, target, frame)},
        std::nullopt);
  }
  expect_true(output.accepted && output.reacquired,
              "conflict-free tracker recovery retains its two-hit path");

  ResolvedControllerFixture refresh(config);
  refresh.initialize(target, 0, 0, {240, 160}, make_fixed_target_class(2, true));
  reject_frame(refresh, 1, 40);
  plan = refresh.begin_frame(2, 80, false);
  refresh.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, target, 2)},
      std::nullopt);
  refresh.recovery_conflict_seen_ = true;
  refresh.last_detector_request_ms_ = 80;
  plan = refresh.begin_frame(3, 120, true);
  expect_true(plan.request_detector && refresh.conflict_detector_refresh_sent_,
              "first post-conflict tracker hit expedites one detector request");
  refresh.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, target, 3)},
      std::nullopt);
  plan = refresh.begin_frame(4, 160, true);
  expect_true(!plan.request_detector,
              "the conflict refresh cannot bypass the interval twice");
  refresh.abort_frame();

  ResolvedControllerFixture no_conflict_refresh(config);
  no_conflict_refresh.initialize(target, 0, 0, {240, 160},
                                 make_fixed_target_class(2, true));
  reject_frame(no_conflict_refresh, 1, 40);
  plan = no_conflict_refresh.begin_frame(2, 80, false);
  no_conflict_refresh.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kRecent, target, 2)},
      std::nullopt);
  no_conflict_refresh.last_detector_request_ms_ = 80;
  plan = no_conflict_refresh.begin_frame(3, 120, true);
  expect_true(!plan.request_detector,
              "conflict-free tracker hit cannot bypass detector cadence");
  no_conflict_refresh.abort_frame();
}

void test_unknown_class_tracker_only_recovery() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.recovery_requires_detector_support = true;
  config.recovery_conflict_requires_detector = true;
  config.recovery_confirmation_required = 3;
  config.search_reacquisition_min_age_ms = 400;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  const BBox target{40, 30, 20, 20};
  auto established = make_fixed_target_class(2, true);
  established.status = TargetClassStatus::kEstablished;
  for (const auto& state : {make_unknown_target_class(TargetClassReason::kNoMatch),
                            make_fixed_target_class(2, true), established}) {
    for (bool past_conflict : {false, true}) {
      ResolvedControllerFixture controller(config);
      controller.initialize(target, 0, 0, {240, 160}, state);
      reject_frame(controller, 1, 40);
      controller.recovery_conflict_seen_ = past_conflict;
      auto plan = controller.begin_frame(2, 80, true);
      auto output = controller.finish_frame(plan,
          {reliable_observation(plan, TemplateKind::kRecent, target, 2)}, std::nullopt);
      expect_true(!output.accepted && !output.reacquired,
                  "unknown recovery still respects minimum search age");
      for (std::uint64_t id : {3U, 4U, 5U}) {
        plan = controller.begin_frame(id, 440 + (id - 3) * 40, true);
        if (state.status == TargetClassStatus::kUnknown)
          expect_true(!plan.request_detector, "unknown recovery needs no detector request");
        output = controller.finish_frame(plan,
            {reliable_observation(plan, TemplateKind::kRecent, target, id),
             reliable_observation(plan, TemplateKind::kSafe, target, id)}, std::nullopt);
        const bool should_recover = id == 5 && state.status == TargetClassStatus::kUnknown;
        expect_true(output.accepted == should_recover && output.reacquired == should_recover,
                    "only UNKNOWN bypasses detector support after three tracker confirmations");
        if (should_recover) expect_true(!controller.unaccepted_since_ms_,
            "successful recovery transaction clears old waiting credit");
        if (should_recover)
          expect_true(output.observation_valid && output.control_valid &&
                          output.accepted_observation_path == AcceptedObservationPath::kSearchReacquisition,
                      "tracker-only recovery publishes verified observation and control");
      }
    }
  }

  ResolvedControllerFixture ambiguous(config);
  ambiguous.initialize(target, 0, 0, {240, 160},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  reject_frame(ambiguous, 1, 40);
  for (std::uint64_t id : {2U, 3U, 4U, 5U}) {
    const auto plan = ambiguous.begin_frame(id, 440 + (id - 2) * 40, false);
    const auto output = ambiguous.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, target, id),
         reliable_observation(plan, TemplateKind::kSafe, {60, 30, 20, 20}, id)}, std::nullopt);
    expect_true(output.recovery_conflict && !output.accepted && !output.reacquired,
                "UNKNOWN never bypasses an active identity conflict");
  }
  for (std::uint64_t id : {6U, 7U, 8U}) {
    const auto plan = ambiguous.begin_frame(id, 1000 + (id - 6) * 40, false);
    const auto output = ambiguous.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, target, id),
         reliable_observation(plan, TemplateKind::kSafe, target, id)}, std::nullopt);
    expect_true(output.reacquired == (id == 8) && output.accepted == (id == 8),
                "expired UNKNOWN conflict requires three fresh tracker hits without detector");
  }
}

void test_recovery_probation_cleanup() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.recent_probation_frames = 1;
  config.template_bridge_min_stable_frames = 1;  // Ignored migration fields.
  config.template_bridge_max_duration_ms = 200;
  const BBox initial{40, 30, 20, 20};

  for (int disruption = 0; disruption < 3; ++disruption) {
    ResolvedControllerFixture controller(config);
    controller.initialize(initial, 0, 0, {240, 160});
    controller.finish_frame(controller.begin_frame(1, 40, false), {}, std::nullopt);
    ControllerOutput output;
    for (std::uint64_t frame : {2U, 3U}) {
      const auto plan = controller.begin_frame(frame, frame * 40, false);
      output = controller.finish_frame(
          plan, {reliable_observation(plan, TemplateKind::kRecent, initial, frame)},
          std::nullopt);
    }
    expect_true(output.template_action == TemplateAction::kStageRecent,
                "cleanup fixture staged a recovered observation");
    std::int64_t retry_time = 120 + config.motion_max_dt_ms + 1;
    if (disruption == 1) {
      retry_time = 160;
      const auto plan = controller.begin_frame(4, retry_time, false);
      expect_true(plan.template_run_mode == TemplateRunMode::kStagedAndRecent,
                  "staged and recent are used only while probation is live");
      controller.abort_frame();
    }
    if (disruption == 2) {
      controller.initialize(initial, 0, 0, {240, 160});
      const auto reset = controller.begin_frame(1, 40, false);
      output = controller.finish_frame(
          reset, {reliable_observation(reset, TemplateKind::kRecent, initial, 1)},
          std::nullopt);
      expect_true(reset.template_run_mode == TemplateRunMode::kRecentOnly &&
                      !reset.recovery_probe && output.accepted &&
                      output.template_action == TemplateAction::kNone,
                  "reinitialization cannot resume an earlier recovery probation");
      continue;
    }
    const auto plan = controller.begin_frame(4, retry_time, false);
    expect_true(plan.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                    !plan.recovery_probe,
                "gap or abort cannot replay a staged template or a recovery probe");
    output = controller.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, initial, 4)},
        std::nullopt);
    expect_true(!output.accepted && !output.recovery_candidate_key &&
                    output.template_action == TemplateAction::kRollbackRecent,
                "abandoned staging requests one rollback and fresh search");
    const auto fresh = controller.begin_frame(5, retry_time + 40, false);
    output = controller.finish_frame(
        fresh, {reliable_observation(fresh, TemplateKind::kRecent, initial, 5)},
        std::nullopt);
    expect_true(!output.accepted && output.recovery_confirmation_hits == 1 &&
                    output.template_action == TemplateAction::kNone,
                "a fresh search starts without prior verification or repeated rollback");
  }
}

}  // namespace

namespace {

void test_recent_safe_tentative_tracking() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.occlusion_min_reference_samples = 3;
  config.suspicion_enter_ms = 80;
  config.suspicion_clear_ms = 80;
  config.uncertain_ms = 120;
  config.motion_search_confidence_ms = 180;
  config.stable_frames_for_update = 50;
  config.accepted_center_max_correction_ratio = 0.10F;
  const BBox initial{70, 50, 30, 30};
  const BBox shifted{77, 50, 30, 30};
  const ResponseMetrics healthy{0.98F, 0.96F, 20, 30, 0.28F};
  const ResponseMetrics degraded{0.98F, 0.96F, 11, 16, 0.15F};
  const auto track = [&](LongTermController& controller, std::uint64_t id,
                         const BBox& bbox, const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent, bbox);
    observation.metrics = metrics;
    std::vector<TrackerObservation> observations{observation};
    if (plan.template_run_mode == TemplateRunMode::kRecentAndSafe) {
      observations.push_back(rejected_observation(
          plan, TemplateKind::kSafe, initial));
    }
    return controller.finish_frame(plan, observations, std::nullopt);
  };

  ResolvedControllerFixture clears(config);
  ResolvedControllerFixture expires(config);
  ResolvedControllerFixture collapses(config);
  for (auto* controller : {&clears, &expires, &collapses}) {
    controller->initialize(initial, 0, 0, {320, 240});
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const BBox moving{initial.x + static_cast<float>(id), initial.y, 30, 30};
      const auto out = track(*controller, id, moving, healthy);
      expect_true(out.accepted && out.trusted_for_state_update && out.observation_present,
                  "ordinary recent-only observations are direct and trusted");
    }
    const auto trusted = controller->motion_.snapshot(120);
    float previous_control_x = controller->current_bbox().x;
    for (std::uint64_t id = 4; id <= 6; ++id) {
      const auto out = track(*controller, id, shifted, degraded);
      expect_true(out.mode == (id == 6 ? TrackingMode::kSuspected
                                      : TrackingMode::kTracking),
                  "stable-size, high-score response degradation waits for the enter gate");
      expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                      !out.accepted && !out.trusted_for_state_update &&
                      out.observation_present && out.control_valid &&
                      out.control_source == ControlSource::kObservation &&
                      out.template_action == TemplateAction::kNone &&
                      out.tracking_bbox.x == shifted.x && out.tracking_bbox.width == 30,
                  "tentative output carries the exact recent observation without accepting it");
      expect_true(out.control_bbox.x >= previous_control_x &&
                      out.control_bbox.x <= previous_control_x + 3.001F &&
                      out.control_bbox.x <= shifted.x,
                  "tentative control applies the existing center correction limit per output");
      previous_control_x = out.control_bbox.x;
      const auto saved = controller->motion_.snapshot(120);
      expect_true(saved.bbox.x == trusted.bbox.x &&
                      saved.velocity_x == trusted.velocity_x &&
                      saved.acceleration_x == trusted.acceleration_x &&
                      controller->stable_frames_ == 0 &&
                      controller->response_baseline_.evaluate(healthy).reference->psr == 20,
                  "tentative frames preserve trusted motion and response history but reset template stability");
      expect_true(controller->shadow_motion_.has_value() &&
                      controller->shadow_motion_->snapshot(id*40).acceleration_x==0.0F &&
                      controller->shadow_motion_->snapshot(id*40).acceleration_y==0.0F &&
                      controller->shadow_motion_->snapshot(id*40).scale_velocity_width==0.0F &&
                      controller->shadow_motion_->snapshot(id*40).scale_velocity_height==0.0F,
                  "unaccepted shadow predictions do not integrate old correction acceleration or scale rates");

    }
  }

  for (std::uint64_t id : {7U, 8U, 9U}) {
    const auto out = track(clears, id, shifted, healthy);
    expect_true(out.accepted == (id == 9) &&
                    out.mode == (id == 9 ? TrackingMode::kTracking : TrackingMode::kSuspected),
                "clean recent must meet the clear gate even when safe is weak");
  }
  expect_true(clears.stable_frames_ == 1,
              "stable template history restarts after tentative recovery clears");
  expect_true(clears.begin_frame(10, 400, false).template_run_mode ==
                  TemplateRunMode::kRecentOnly,
              "clear returns to the single recent head");

  for (std::uint64_t id : {7U, 8U, 9U}) {
    const auto out = track(expires, id, shifted, degraded);
    expect_true(out.control_valid,
                "tentative and search states keep bounded control active");
    if (id == 8) {
      expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                      out.observation_present &&
                      out.control_source == ControlSource::kObservation,
                  "tentative control keeps publishing and driving from recent observation");
    }
    if (id == 9) {
      expect_true(out.tracking_phase == TrackingPhase::kSearching &&
                      out.motion_search_age_ms == 0 && !out.observation_present,
                  "continuous degradation escalates without renewing control");
    }
  }
  const auto search_plan = expires.begin_frame(10, 400, false);
  expect_true(search_plan.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                  search_plan.motion_control_authorized,
              "search runs recent and safe with bounded motion control");

  const auto suspect_plan = collapses.begin_frame(7, 280, false);
  expect_true(suspect_plan.template_run_mode == TemplateRunMode::kRecentAndSafe,
              "suspected requests safe for diagnostics");
  const auto collapse = collapses.finish_frame(suspect_plan,
      {rejected_observation(suspect_plan, TemplateKind::kRecent, initial),
       reliable_observation(suspect_plan, TemplateKind::kSafe, initial)}, std::nullopt);
  expect_true(collapse.tracking_phase == TrackingPhase::kSearching &&
                  collapse.control_source == ControlSource::kMotionSearch &&
                  !collapse.accepted && !collapse.observation_present,
              "collapsed recent escalates even if safe is strong");
}

void test_visible_dual_head_stays_provisional() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.suspicion_enter_ms = 1;
  config.uncertain_ms = 80;
  config.stable_frames_for_update = 50;
  config.reliable_psr = 4.2F;
  config.weak_psr = 4.0F;
  config.reliable_peak_margin = .04F;
  config.weak_peak_margin = .02F;
  const BBox target{100, 80, 80, 60};
  const ResponseMetrics healthy{.98F, .96F, 18.0F, 25.0F, .25F};
  const ResponseMetrics lower{.98F, .96F, 4.8F, 12.0F, .12F};
  for (bool disagree : {false, true}) {
    ResolvedControllerFixture controller(config);
    controller.initialize(target, 0, 0, {400, 300},
                          make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= 7; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, target, id);
      recent.metrics = id <= 3 ? healthy : lower;
      std::vector<TrackerObservation> observations{recent};
      if (plan.template_run_mode == TemplateRunMode::kRecentAndSafe) {
        auto safe = reliable_observation(plan, TemplateKind::kSafe,
            disagree && id == 7 ? BBox{190, 80, 80, 60} : target, id);
        safe.metrics = lower;
        observations.push_back(safe);
      }
      const auto output = controller.finish_frame(plan, observations, std::nullopt);
      if (id != 7) continue;
      expect_true(disagree ? output.tracking_phase == TrackingPhase::kSearching :
                             output.tracking_phase == TrackingPhase::kSuspected &&
                                 output.observation_present && !output.accepted &&
                                 !output.trusted_for_state_update,
                  "agreed strong heads retain provisional tracking at timeout; separated heads search");
      if (!disagree) {
        expect_true(controller.current_bbox().x == target.x &&
                        controller.begin_frame(8, 320, false).tentative_visual_crop.has_value(),
                    "dual-head hold preserves trusted box and follows the visual crop");
      }
    }
  }
}

void test_safe_head_rescues_partial_recent_dip() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.suspicion_enter_ms = 1;
  config.uncertain_ms = 120;
  config.stable_frames_for_update = 50;
  config.reliable_psr = 4.2F;
  config.weak_psr = 4.0F;
  config.reliable_peak_margin = .04F;
  config.weak_peak_margin = .02F;
  const BBox target{100, 80, 80, 60};
  const ResponseMetrics healthy{.98F, .96F, 18.0F, 25.0F, .25F};
  for (bool deep_collapse : {false, true}) {
    ResolvedControllerFixture controller(config);
    controller.initialize(target, 0, 0, {400, 300},
                          make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, target, id);
      recent.metrics = healthy;
      expect_true(controller.finish_frame(plan, {recent}, std::nullopt).accepted,
                  "safe rescue fixture establishes a trusted target");
    }
    for (std::uint64_t id = 4; id <= 5; ++id) {
      const auto dip_plan = controller.begin_frame(id, id * 40, false);
      auto dip = reliable_observation(dip_plan, TemplateKind::kRecent, target, id);
      dip.metrics = {.98F, .96F, 4.1F, 10.0F, .03F};
      expect_true(controller.finish_frame(dip_plan, {dip}, std::nullopt).tracking_phase ==
                      TrackingPhase::kSuspected,
                  "response dip enters the provisional state");
    }
    const auto plan = controller.begin_frame(6, 240, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, target, 6);
    recent.metrics = deep_collapse
        ? ResponseMetrics{.20F, .20F, 1.0F, 1.0F, .01F}
        : ResponseMetrics{.70F, .68F, 4.0F, 10.0F, .03F};
    auto safe = reliable_observation(plan, TemplateKind::kSafe,
                                     BBox{110, 80, 80, 60}, 6);
    safe.metrics = {.96F, .94F, 5.0F, 13.0F, .10F};
    const auto output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    if (deep_collapse) {
      expect_true(output.tracking_phase == TrackingPhase::kSearching &&
                      !output.observation_present,
                  "deep Recent collapse cannot be masked by a Safe head");
    } else {
      expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                      output.selected_template == TemplateKind::kSafe &&
                      output.observation_present && !output.accepted &&
                      !output.trusted_for_state_update &&
                      controller.current_bbox().x == target.x,
                  "strong nearby Safe head carries a moderate Recent dip without learning");
      expect_true(controller.begin_frame(7, 280, false).tentative_visual_crop.has_value(),
                  "Safe rescue follows its provisional visual box on the next frame");
    }
  }
}

void test_suspected_tracklet_hold_requires_safe_continuity() {
  using namespace nanotrack;
  const BBox target{100, 80, 80, 60};
  const ResponseMetrics healthy{.98F, .96F, 18.0F, 25.0F, .25F};
  for (int scenario = 0; scenario < 21; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.suspected_tracklet_hold_enabled = scenario != 0;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 40;
    config.stable_frames_for_update = 50;
    config.reliable_psr = 4.2F;
    config.weak_psr = 4.0F;
    config.weak_peak_margin = 0.02F;
    ResolvedControllerFixture controller(config);
    controller.initialize(target, 0, 0, {400, 300},
                          make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, target, id);
      recent.metrics = healthy;
      expect_true(controller.finish_frame(plan, {recent}, std::nullopt).accepted,
                  "tracklet fixture establishes a trusted target");
    }
    for (std::uint64_t id = 4; id <= 5; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      if (id == 5) {
        expect_true(plan.template_run_mode ==
                        (scenario == 0 ? TemplateRunMode::kRecentOnly
                                       : TemplateRunMode::kRecentAndSafe),
                    "published suspicion schedules Safe before internal mode changes");
      }
      auto recent = reliable_observation(plan, TemplateKind::kRecent, target, id);
      recent.metrics = {.98F, .96F, 4.1F, 10.0F, .03F};
      expect_true(controller.finish_frame(plan, {recent}, std::nullopt)
                      .tracking_phase == TrackingPhase::kSuspected,
                  "tracklet fixture enters SUSPECTED without learning");
    }
    auto plan = controller.begin_frame(6, 240, false);
    if (scenario == 4) plan.visual_occlusion_search = true;
    if (scenario == 5) plan.predicted_bbox = {270, 80, 80, 60};
    auto recent = reliable_observation(plan, TemplateKind::kRecent,
        scenario == 5 || (scenario >= 9 && scenario != 13 && scenario < 18)
            ? BBox{102, 82, 80, 60} : BBox{10, 190, 80, 60}, 6);
    recent.metrics = scenario == 18 || scenario == 19 || scenario == 20
        ? ResponseMetrics{scenario == 19 ? .90F : .79F, .77F,
                          scenario == 20 ? 3.2F : 4.3F, 11.7F, .15F}
        : scenario == 16 || scenario == 17
        ? ResponseMetrics{.864F, .84F, 3.667F,
                          scenario == 17 ? 7.0F : 9.204F, .073F}
        : scenario >= 14
        ? ResponseMetrics{.83F, .81F, scenario == 15 ? 2.9F : 3.11F,
                          7.82F, .084F}
        : scenario == 11 || scenario == 12
        ? ResponseMetrics{.95F, .93F, 4.3F, 11.0F, .08F}
        : scenario == 13
            ? ResponseMetrics{.59F, .57F, 3.0F, 7.5F, .001F}
        : scenario == 3 || scenario == 5
        ? ResponseMetrics{.90F, .88F, 5.0F, 13.0F, .10F}
        : scenario >= 6 && scenario != 10
            ? ResponseMetrics{.10F, .08F, 3.0F, 7.0F, .01F}
            : ResponseMetrics{.45F, .43F, 3.0F, 7.0F, .01F};
    auto safe = reliable_observation(plan, TemplateKind::kSafe,
        scenario == 2 ? BBox{260, 80, 80, 60}
        : scenario == 11 || scenario == 12 ? BBox{104, 102, 80, 60}
                      : BBox{104, 82, 80, 60}, 6);
    safe.metrics = scenario == 18 || scenario == 19 || scenario == 20
        ? ResponseMetrics{scenario == 20 ? .85F : .94F, .92F,
                          scenario == 20 ? 5.3F : 4.5F, 11.8F, .11F}
        : scenario == 16 || scenario == 17
        ? ResponseMetrics{.789F, .77F, 3.227F, 7.879F, .028F}
        : scenario >= 14
        ? ResponseMetrics{.88F, .86F, 3.27F, 8.25F, .108F}
        : scenario == 11 || scenario == 12
        ? ResponseMetrics{.70F, .68F, scenario == 12 ? 3.0F : 4.1F,
                          10.0F, .01F}
        : scenario == 6 || scenario == 9 || scenario == 10
            ? ResponseMetrics{.65F, .63F, 4.1F, 10.0F, .05F}
        : scenario == 7
            ? ResponseMetrics{.50F, .48F, 4.1F, 10.0F, .05F}
            : scenario == 8
                ? ResponseMetrics{.65F, .63F, 3.9F, 10.0F, .05F}
                : ResponseMetrics{.90F, .88F, 5.0F, 13.0F, .10F};
    const auto output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    if (scenario == 1 || scenario == 5 || scenario == 6 ||
        scenario == 9 || scenario == 13 || scenario == 14 || scenario == 16) {
      expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                      output.selected_template ==
                          (scenario == 16 ? TemplateKind::kRecent : TemplateKind::kSafe) &&
                      output.observation_present && !output.accepted &&
                      !output.trusted_for_state_update &&
                      std::string(output.motion_gate_reason) ==
                          "SUSPECTED_TRACKLET_HOLD" &&
                      controller.current_bbox().x == target.x,
                  "continuous pair holds a split or lagging prediction provisionally: scenario=" +
                      std::to_string(scenario) + " phase=" +
                      std::to_string(static_cast<int>(output.tracking_phase)) +
                      " selected=" +
                      std::to_string(static_cast<int>(output.selected_template)) +
                      " present=" + std::to_string(output.observation_present) +
                      " accepted=" + std::to_string(output.accepted) +
                      " reason=" + output.motion_gate_reason);
      expect_true(controller.begin_frame(7, 280, false).tentative_visual_crop.has_value(),
                  "held Safe head supplies the next provisional crop");
    } else if (scenario == 18 || scenario == 20) {
      expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                      output.selected_template == TemplateKind::kSafe &&
                      output.observation_present && !output.accepted &&
                      !output.trusted_for_state_update &&
                      std::string(output.motion_gate_reason) ==
                          "SUSPECTED_SAFE_SPATIAL_RESCUE",
                  "strong continuous Safe rescues a spatially broken Recent peak");
      expect_true(controller.begin_frame(7, 280, false).tentative_visual_crop.has_value(),
                  "spatial Safe rescue carries its crop for one frame");
    } else if (scenario == 11) {
      expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                      output.selected_template == TemplateKind::kRecent &&
                      output.observation_present && !output.accepted &&
                      !output.trusted_for_state_update &&
                      std::string(output.motion_gate_reason) ==
                          "SUSPECTED_TRACKLET_HOLD",
                  "strong continuous Recent stays provisional with a weaker agreeing Safe: " +
                      std::to_string(static_cast<int>(output.tracking_phase)) + "/" +
                      std::to_string(static_cast<int>(output.selected_template)) + "/" +
                      output.motion_gate_reason);
    } else {
      expect_true(output.tracking_phase == TrackingPhase::kSearching &&
                      !output.observation_present,
                  "disabled hold, distant Safe, strong divergent Recent or visual occlusion still searches: " +
                      std::to_string(scenario));
    }
  }
}

void test_recent_safe_single_metric_dip_is_tentative() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.occlusion_min_reference_samples = 3;
  config.suspicion_enter_ms = 80;
  config.suspicion_clear_ms = 80;
  config.uncertain_ms = 120;
  config.stable_frames_for_update = 50;
  ResolvedControllerFixture controller(config);
  const BBox bbox{70, 50, 30, 30};
  const ResponseMetrics healthy{0.98F, 0.96F, 20, 30, 0.28F};
  controller.initialize(bbox, 0, 0, {320, 240});
  for (std::uint64_t id = 1; id <= 3; ++id) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, bbox);
    recent.metrics = healthy;
    expect_true(controller.finish_frame(plan, {recent}, std::nullopt).accepted,
                "healthy recent seeds the trusted response baseline");
  }

  auto plan = controller.begin_frame(4, 160, false);
  auto margin_dip = reliable_observation(plan, TemplateKind::kRecent, bbox);
  margin_dip.metrics = healthy;
  margin_dip.metrics.peak_margin = 0.018F;
  auto output = controller.finish_frame(plan, {margin_dip}, std::nullopt);
  expect_true(output.tracking_phase == TrackingPhase::kSuspected,
              "an isolated peak-margin dip enters SUSPECTED");
  expect_true(output.mode == TrackingMode::kTracking,
              "a pre-entry isolated dip retains tracking mode");
  expect_true(output.observation_present && !output.accepted &&
                  !output.trusted_for_state_update,
              "an isolated dip is visible but cannot update trusted state");
  expect_true(output.control_valid &&
                  output.control_source == ControlSource::kObservation,
              "an isolated dip retains bounded observation control");
  expect_true(std::string(output.state_change_reason) == "RESPONSE_DEGRADED",
              std::string("an isolated dip records response degradation, actual=") +
                  output.state_change_reason);
  expect_true(output.template_action == TemplateAction::kNone,
              "an isolated dip does not update templates");

  plan = controller.begin_frame(5, 200, false);
  auto recovered = reliable_observation(plan, TemplateKind::kRecent, bbox);
  recovered.metrics = healthy;
  output = controller.finish_frame(plan, {recovered}, std::nullopt);
  expect_true(output.tracking_phase == TrackingPhase::kTracking && output.accepted &&
                  output.trusted_for_state_update && output.control_valid,
              "one healthy frame clears an isolated pre-entry response dip");
}

void test_single_weak_metric_entry_waits_for_safe() {
  using namespace nanotrack;
  const BBox target{70, 50, 40, 35};
  const ResponseMetrics healthy{.98F, .96F, 8.0F, 18.0F, .25F};
  for (int scenario = 0; scenario < 6; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.suspected_tracklet_hold_enabled = scenario != 0;
    config.stable_frames_for_update = 99;
    config.reliable_psr = 4.2F;
    config.weak_psr = 4.0F;
    config.reliable_peak_margin = 0.04F;
    config.weak_peak_margin = 0.02F;
    ResolvedControllerFixture controller(config);
    controller.initialize(target, 0, 0, {320, 240},
                          make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, target, id);
      recent.metrics = healthy;
      expect_true(controller.finish_frame(plan, {recent}, std::nullopt).accepted,
                  "single metric fixture establishes a trusted target");
    }
    const auto plan = controller.begin_frame(4, 160, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent,
        scenario == 2 ? BBox{145, 50, 40, 35} : target, 4);
    recent.metrics = scenario >= 4
        ? ResponseMetrics{scenario == 4 ? .5025F : .40F, .48F,
                          5.81F, 15.38F, .286F}
        : ResponseMetrics{.66F, .64F, scenario == 3 ? 3.5F : 5.7F,
                          17.0F, .019F};
    const auto output = controller.finish_frame(plan, {recent}, std::nullopt);
    if (scenario == 1 || scenario == 4) {
      expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                      output.observation_present && !output.accepted &&
                      !output.trusted_for_state_update &&
                      std::string(output.motion_gate_reason) ==
                          "SINGLE_METRIC_ENTRY_HOLD",
                  "one weak metric with continuous geometry waits for Safe");
      const auto next = controller.begin_frame(5, 200, false);
      expect_true(next.template_run_mode == TemplateRunMode::kRecentAndSafe,
                  "provisional entry schedules the independent Safe head");
      auto still_weak = reliable_observation(next, TemplateKind::kRecent, target, 5);
      still_weak.metrics = recent.metrics;
      expect_true(controller.finish_frame(next, {still_weak}, std::nullopt)
                      .tracking_phase == TrackingPhase::kSearching,
                  "the single-frame hold cannot persist without Safe evidence");
    } else {
      expect_true(output.tracking_phase == TrackingPhase::kSearching &&
                      !output.observation_present,
                  "disabled hold, spatial jump or two weak metrics still search");
    }
  }
}

void test_tentative_visual_crop_preserves_trusted_geometry() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.stable_frames_for_update = 99;
  config.reliable_psr = 8;
  config.weak_psr = 4;
  const BBox bbox{70, 50, 30, 30};
  const BBox shifted{76, 50, 32, 30};
  const ResponseMetrics healthy{0.98F, 0.96F, 20, 30, 0.28F};
  const ResponseMetrics degraded{0.98F, 0.96F, 11, 16, 0.15F};
  const auto seed = [&](LongTermController& controller, bool known) {
    controller.initialize(bbox, 0, 0, {320, 240}, known
        ? make_fixed_target_class(2, false)
        : make_unknown_target_class(TargetClassReason::kNoMatch));
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, bbox);
      recent.metrics = healthy;
      controller.finish_frame(plan, {recent}, std::nullopt);
    }
  };
  const auto dip = [&](LongTermController& controller, const BBox& box,
                       const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(4, 160, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, box);
    recent.metrics = metrics;
    return controller.finish_frame(plan, {recent}, std::nullopt);
  };
  ResolvedControllerFixture follows(config);
  seed(follows, true);
  const auto tentative = dip(follows, shifted, degraded);
  expect_true(!tentative.accepted && tentative.observation_present &&
                  tentative.template_action == TemplateAction::kNone,
              "a coherent response dip remains provisional");
  const auto plan = follows.begin_frame(5, 200, false);
  expect_true(plan.tentative_visual_crop.has_value(),
              "next crop may follow an adjacent reliable provisional observation");
  if (plan.tentative_visual_crop) {
    const auto& crop = *plan.tentative_visual_crop;
    expect_near(crop.x + crop.width / 2, shifted.x + shifted.width / 2, 1e-5F,
                "temporary crop follows the visual center");
    expect_true(crop.width == bbox.width && crop.height == bbox.height,
                "temporary crop keeps trusted dimensions");
  }
  expect_true(plan.predicted_bbox.x == bbox.x &&
                  plan.motion_predicted_bbox.x == bbox.x &&
                  follows.current_bbox().x == bbox.x &&
                  follows.last_trusted_timestamp_ms_ == 120,
              "crop hint cannot move prediction, trusted box or trusted timestamp");
  auto same_visual = reliable_observation(plan, TemplateKind::kRecent, shifted);
  const auto evaluated = follows.evaluate(same_visual, plan);
  expect_true(evaluated.center_residual > 0.2F,
              "geometry gates still measure displacement from independent prediction");
  same_visual.bbox = {82, 50, 30, 30};
  same_visual.metrics = degraded;
  expect_true(!follows.finish_frame(plan, {same_visual}, std::nullopt).accepted,
              "following a temporary crop does not authorize its next observation");
  const auto next_visual = follows.begin_frame(6, 240, false);
  expect_true(next_visual.tentative_visual_crop &&
                  next_visual.tentative_visual_crop->x == 82 &&
                  next_visual.motion_predicted_bbox.x == bbox.x &&
                  follows.last_trusted_timestamp_ms_ == 120,
              "a continuous visual chain can move while trusted motion remains frozen");
  follows.abort_frame();

  ResolvedControllerFixture translating(config);
  seed(translating, true);
  // A small diagonal translation is temporally continuous even when its
  // intersection drops below the same-frame candidate-association IoU.
  const BBox diagonal{77.5F, 53.75F, 30, 30};
  expect_true(bbox_iou(bbox, diagonal) < config.detector_confirmation_iou,
              "translation fixture distinguishes temporal and overlap gates");
  dip(translating, diagonal, degraded);
  expect_true(translating.begin_frame(5, 200, false).tentative_visual_crop.has_value(),
              "ordinary temporal translation does not require same-frame overlap");
  translating.abort_frame();

  for (int negative = 0; negative != 7; ++negative) {
    ResolvedControllerFixture controller(config);
    seed(controller, negative != 0);
    auto metrics = degraded;
    if (negative == 1) metrics.psr = 6;
    dip(controller, negative == 2 ? BBox{90, 50, 30, 30} : shifted, metrics);
    if (negative == 3) controller.recent_probation_ = true;
    if (negative == 4) controller.motion_search_active_ = true;
    if (negative == 6) controller.config_.detector_target_mode = DetectorTargetMode::kSubtarget;
    const auto next = controller.begin_frame(negative == 5 ? 6 : 5, 200, false);
    expect_true(!next.tentative_visual_crop,
                "unknown, weak, spatial jump, probation, search, frame gap and subtarget cannot seed a crop");
    controller.abort_frame();
  }
  ResolvedControllerFixture stale(config);
  seed(stale, true);
  dip(stale, shifted, degraded);
  const auto delayed = stale.begin_frame(5, 160 + config.motion_max_dt_ms + 1, false);
  expect_true(!delayed.tentative_visual_crop, "stale visual crop cannot survive a time gap");
  stale.abort_frame();
  stale.initialize(bbox, 5, 1000, {320, 240}, make_fixed_target_class(2, false));
  expect_true(!stale.begin_frame(6, 1040, false).tentative_visual_crop,
              "reinitialization removes the previous temporary crop");
}

void test_paired_tentative_crop_recovers_lagging_scale() {
  using namespace nanotrack;
  const BBox trusted{70, 50, 30, 30};
  const BBox visual{70, 45, 45, 40};
  const ResponseMetrics healthy{.98F, .96F, 20.0F, 30.0F, .28F};
  const ResponseMetrics degraded{.98F, .96F, 11.0F, 16.0F, .15F};
  for (int scenario = 0; scenario < 6; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.suspected_tracklet_hold_enabled = scenario != 0;
    config.reliable_psr = scenario >= 3 ? 12.0F : 8.0F;
    config.weak_psr = 4.0F;
    config.stable_frames_for_update = 99;
    ResolvedControllerFixture controller(config);
    controller.initialize(trusted, 0, 0, {320, 240},
                          make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= 3; ++id) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, trusted, id);
      recent.metrics = healthy;
      expect_true(controller.finish_frame(plan, {recent}, std::nullopt).accepted,
                  "paired crop fixture establishes a trusted target");
    }
    auto plan = controller.begin_frame(4, 160, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, visual, 4);
    recent.metrics = degraded;
    expect_true(controller.finish_frame(plan, {recent}, std::nullopt)
                    .tracking_phase == TrackingPhase::kSuspected,
                "larger visual observation starts a provisional episode");
    plan = controller.begin_frame(5, 200, false);
    const BBox next_visual = scenario == 5 ? BBox{77, 50, 33, 30} : visual;
    recent = reliable_observation(plan, TemplateKind::kRecent, next_visual, 5);
    recent.metrics = degraded;
    auto safe = reliable_observation(plan, TemplateKind::kSafe, next_visual, 5);
    safe.metrics = scenario == 2 || scenario == 4
        ? ResponseMetrics{.20F, .18F, 3.0F, 5.0F, .01F} : degraded;
    const auto output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                    !output.accepted && !output.trusted_for_state_update,
                "paired crop keeps the growing observation provisional");
    expect_true((std::string(output.motion_gate_reason) ==
                     "SUSPECTED_PAIRED_CROP") == (scenario == 1),
                "paired crop records its source without authorizing motion");
    expect_true((std::string(output.motion_gate_reason) ==
                     "SUSPECTED_PAIRED_TRACKLET_CROP") ==
                    (scenario == 3 || scenario == 5),
                "two continuous weak heads preserve a crop without trusted learning");
    const auto next = controller.begin_frame(6, 240, false);
    expect_true(next.tentative_visual_crop.has_value() ==
                    (scenario == 1 || scenario == 3 || scenario == 5),
                "a reliable extent or continuous weak pair can seed a crop: scenario=" +
                    std::to_string(scenario) + " eligible=" +
                    std::to_string(controller.tentative_control_ &&
                                   controller.tentative_control_->crop_eligible) +
                    " motion=" + std::to_string(controller.motion_search_active_) +
                    " mode=" + std::to_string(static_cast<int>(controller.mode_)));
    if (next.tentative_visual_crop && scenario == 1) {
      expect_near(next.tentative_visual_crop->width, visual.width, 1e-4F,
                  "only two reliable heads can widen the next provisional crop");
      expect_near(next.tentative_visual_crop->height, visual.height, 1e-4F,
                  "paired crop applies the same bounded height rule");
    }
    expect_true(controller.current_bbox().width == trusted.width &&
                    next.motion_predicted_bbox.width == trusted.width,
                "a provisional crop never learns trusted scale or motion");
    controller.abort_frame();
  }
}

void test_stable_paired_decoded_crop_shrinks_only_inference() {
  using namespace nanotrack;
  const BBox trusted{100, 80, 240, 135};
  const BBox provisional{170, 100, 180, 101};
  const BBox decoded{210, 120, 101, 80};
  for (int scenario = 0; scenario < 4; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.suspected_tracklet_hold_enabled = scenario != 3;
    ResolvedControllerFixture controller(config);
    controller.initialize(trusted, 0, 0, {640, 480},
                          make_fixed_target_class(2, true));
    controller.tentative_control_.emplace();
    auto& tentative = *controller.tentative_control_;
    tentative.bbox = trusted;
    tentative.timestamp_ms = 160;
    tentative.observation_bbox = provisional;
    tentative.frame_id = 4;
    tentative.crop_eligible = true;
    tentative.paired_decoded_crop = scenario == 2
        ? BBox{210, 120, 220, 120} : decoded;
    tentative.paired_decoded_streak = scenario == 1 ? 1 : 2;
    const auto plan = controller.begin_frame(5, 200, false);
    expect_true(plan.tentative_visual_crop.has_value(),
                "a fresh known-target provisional tracklet supplies a crop");
    if (plan.tentative_visual_crop) {
      const bool should_shrink = scenario == 0;
      expect_near(plan.tentative_visual_crop->width,
                  should_shrink ? decoded.width : trusted.width, 1e-4F,
                  "only two enabled and smaller decoded pair observations shrink crop width");
      expect_near(plan.tentative_visual_crop->height,
                  should_shrink ? decoded.height : trusted.height, 1e-4F,
                  "decoded pair crop does not resize the trusted prediction");
    }
    expect_near(plan.predicted_bbox.width, trusted.width, 1e-4F,
                "decoded pair crop leaves predicted width independent");
    expect_near(controller.current_bbox().width, trusted.width, 1e-4F,
                "decoded pair crop cannot accept a new trusted size");
    controller.abort_frame();
  }
}

void test_detector_verified_tracker_pair_shrinks_stale_box() {
  using namespace nanotrack;
  const BBox stale{40, 40, 120, 80};
  const BBox target{85, 60, 30, 35};
  const auto run = [&](bool supported, bool split_safe) {
    ControllerConfig config;
    config.stable_frames_for_update = 999;
    ResolvedControllerFixture controller(config);
    controller.initialize(stale, 0, 0, {320, 240},
                          make_fixed_target_class(2, true));
    controller.shadow_motion_.emplace(controller.motion_);
    controller.shadow_motion_->initialize(BBox{180, 100, 120, 80}, 0,
                                          320, 240);
    auto plan = controller.begin_frame(1, 40, true);
    plan.tracking_phase = TrackingPhase::kSuspected;
    if (supported) plan.visual_pair_shrink_reanchor_bbox = target;
    auto recent = reliable_observation(plan, TemplateKind::kRecent, stale);
    auto safe = reliable_observation(plan, TemplateKind::kSafe, stale);
    recent.decoded_bbox = target;
    safe.decoded_bbox = split_safe ? BBox{180, 60, 30, 35} : target;
    const auto output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    const BBox state = controller.current_bbox();
    bool next_crop_on_target = false;
    if (supported && !split_safe) {
      const auto next = controller.begin_frame(2, 80, false);
      next_crop_on_target =
          std::fabs(next.predicted_bbox.x - target.x) < 5.0F &&
          std::fabs(next.predicted_bbox.y - target.y) < 5.0F;
      controller.abort_frame();
    }
    return std::tuple{output, state, next_crop_on_target};
  };
  const auto [supported, supported_box, next_crop_on_target] = run(true, false);
  expect_true(supported.accepted && supported.control_valid &&
                  supported.tracking_phase == TrackingPhase::kTracking &&
                  supported_box.x == target.x &&
                  supported_box.y == target.y &&
                  supported_box.width == target.width &&
                  supported_box.height == target.height &&
                  next_crop_on_target &&
                  std::string(supported.motion_gate_reason) ==
                      "VISUAL_PAIR_SHRINK_REANCHOR",
              "detector-corroborated tracker pair releases a stale oversized box");
  const auto [unsupported, unsupported_box, ignored1] = run(false, false);
  expect_true(!unsupported.accepted || unsupported_box.width > target.width,
              "tracker pair alone does not release the stale scale");
  const auto [split, split_box, ignored2] = run(true, true);
  expect_true(!split.accepted || split_box.width > target.width,
              "divergent Safe head cannot authorize a shrink reanchor");
}

void test_fresh_detector_pair_releases_gradual_scale_lag() {
  using namespace nanotrack;
  const BBox stale{40, 40, 120, 80};
  const BBox target{52, 48, 95, 60};
  const auto run = [&](bool detector_confirmed, bool split_safe) {
    ControllerConfig config;
    config.stable_frames_for_update = 999;
    ResolvedControllerFixture controller(config);
    controller.initialize(stale, 0, 0, {320, 240},
                          make_fixed_target_class(2, true));
    auto plan = controller.begin_frame(1, 40, true);
    plan.tracking_phase = TrackingPhase::kSuspected;
    if (detector_confirmed) plan.detector_pair_shrink_reanchor_bbox = target;
    auto recent = reliable_observation(plan, TemplateKind::kRecent, stale);
    auto safe = reliable_observation(plan, TemplateKind::kSafe, stale);
    recent.decoded_bbox = target;
    safe.decoded_bbox = split_safe ? BBox{180, 60, 95, 60} : target;
    const auto output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    return std::pair{output, controller.current_bbox()};
  };
  const auto [confirmed, accepted_box] = run(true, false);
  expect_true(confirmed.accepted && accepted_box.width == target.width &&
                  accepted_box.height == target.height &&
                  std::string(confirmed.motion_gate_reason) ==
                      "DETECTOR_PAIR_SHRINK_REANCHOR",
              "fresh detector and two agreeing heads release a moderate size lag");
  const auto [unconfirmed, old_box] = run(false, false);
  expect_true(!unconfirmed.accepted || old_box.width > target.width,
              "tracker heads alone cannot override the old size reference");
  const auto [split, split_box] = run(true, true);
  expect_true(std::string(split.motion_gate_reason) !=
                  "DETECTOR_PAIR_SHRINK_REANCHOR",
              "split tracker heads cannot release the old size reference");
}

void test_reused_response_cannot_rescue_sustained_drift() {
  using namespace nanotrack;
  const BBox seed{90, 60, 40, 40};
  const BBox far{124, 60, 40, 40};
  const ResponseMetrics healthy{.99F, .96F, 20, 30, .45F};
  const ResponseMetrics weak_shape{.98F, .96F, 11, 16, .14F};
  for (int scenario = 0; scenario < 5; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.suspected_tracklet_hold_enabled = scenario == 4;
    config.stable_frames_for_update = 99;
    ResolvedControllerFixture controller(config);
    controller.initialize(seed, 0, 0, {320, 240}, make_fixed_target_class(2, true));
    for (int i = 1; i <= 3; ++i) controller.response_baseline_.observe_trusted(healthy);
    controller.suspected_since_ms_ = 40;
    controller.response_degraded_since_ms_ = 40;
    const BBox prior = scenario == 1 ? BBox{118, 60, 40, 40} : far;
    LongTermController::TentativeControl tentative{prior, 80};
    tentative.frame_id = 2;
    tentative.observation_bbox = prior;
    tentative.motion_trace.push_back({prior, seed, 80});
    controller.tentative_control_ = tentative;
    const auto plan = controller.begin_frame(3, 120, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, far);
    recent.metrics = weak_shape;
    if (scenario == 3) recent.metrics.apce = healthy.apce;
    auto safe = recent;
    safe.template_kind = TemplateKind::kSafe;
    safe.paired_reanchor_eligible = scenario == 2;
    const auto out = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    expect_true((out.tracking_phase == TrackingPhase::kSearching) ==
                    (scenario == 0 || scenario == 4),
                "only a reused response with two motion outliers and joint degradation "
                "forces search: " + std::to_string(scenario));
  }
}

void test_one_frame_shape_hold() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.recognized_response_continuity_grace_enabled = true;
  const BBox seed{80, 60, 40, 40};
  for (int scenario = 0; scenario < 7; ++scenario) {
    ResolvedControllerFixture controller(config);
    controller.initialize(seed, 0, 0, {320, 240}, make_fixed_target_class(2, true));
    for (int i = 1; i <= 3; ++i) {
      const auto plan = controller.begin_frame(i, i * 33, false);
      controller.finish_frame(plan, {reliable_observation(plan, TemplateKind::kRecent, seed)},
                              std::nullopt);
    }
    const auto plan = controller.begin_frame(scenario == 5 ? 5 : 4,
                                             scenario == 6 ? 499 : 132, false);
    auto observation = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, {76, 66, 48, 28}),
        seed, {320, 240});
    if (scenario != 1) observation.prior_visual_bbox = BBox{77, 65, 46, 30};
    if (scenario == 2) observation.appearance_unconfirmed = true;
    if (scenario == 3) observation.prior_visual_bbox->x += 25;
    if (scenario == 4) observation.prior_visual_bbox->width = 47.8F;
    const auto out = controller.finish_frame(plan, {observation}, std::nullopt);
    if (scenario == 0) {
      expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                      !out.control_valid && !out.accepted && !out.trusted_for_state_update &&
                      !out.motion_update_valid && !out.template_transition &&
                      std::string(out.motion_gate_reason) == "ADJACENT_SHAPE_HOLD",
                  "a continuous aspect change may only keep the provisional crop");
      const auto next = controller.begin_frame(5, 165, false);
      const auto lost = controller.finish_frame(next, {}, std::nullopt);
      expect_true(lost.tracking_phase == TrackingPhase::kSearching,
                  "a missing response after the hold goes to search");
    } else {
      expect_true(out.tracking_phase == TrackingPhase::kSearching,
                  "missing continuity must not excuse collapse");
    }
  }
}

void test_clipped_edge_keeps_a_bounded_size_reference() {
  using namespace nanotrack;
  const BBox target{60, 120, 40, 40};
  const FrameSize size{240, 160};
  ControllerConfig config;
  config.reliable_psr = 8;
  config.reliable_apce = 8;
  config.reliable_peak_margin = .04F;
  config.motion_scale_rate_limit_per_s = 0.5F;
  config.occlusion_shrink_step_ratio = 0.97F;
  ResolvedControllerFixture controller(config);
  controller.initialize(target, 0, 0, size, make_fixed_target_class(2, true));
  auto plan = controller.begin_frame(1, 33, false);
  auto quality = [&](BBox raw, BBox prior, bool evidence, bool weak = false,
                     bool truncated = false) {
    const auto visible = clip_bbox(raw, size.width, size.height);
    auto recent = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, visible), target, size);
    if (weak) recent.metrics.psr = 4.0F;
    if (evidence) recent.edge_clip = TrackerObservation::EdgeClip{raw, prior, truncated};
    return controller.evaluate(recent, plan).quality;
  };
  const BBox raw{60, 134, 40, 36};
  const BBox prior{60, 131, 40, 29};
  expect_true(quality(raw, prior, false) == QualityLevel::kRejected,
              "ordinary collapse remains rejected without clipping evidence");
  expect_true(quality(raw, prior, true) == QualityLevel::kReliable,
              "same edge and reliable response can explain visible height loss");
  expect_true(quality(raw, {60, 130, 40, 29}, true) == QualityLevel::kRejected,
              "a previous box one pixel away from the edge cannot relax the gate");
  expect_true(quality({60, 134, 40, 26}, prior, true) == QualityLevel::kRejected,
              "touching the boundary without truncation does not explain collapse");
  expect_true(quality({60, 139, 40, 32}, {60, 137, 40, 23}, true) ==
                  QualityLevel::kRejected, "successive clipping retains an absolute floor");
  expect_true(quality({65, 134, 28, 36}, {65, 131, 28, 29}, true) ==
                  QualityLevel::kRejected, "bottom clipping cannot excuse width collapse");
  expect_true(quality({60, 140, 40, 32}, {60, 137, 40, 23}, true, false, true) ==
                  QualityLevel::kReliable, "half the scaled extent is still visible");
  expect_true(quality({60, 141, 40, 32}, {60, 137, 40, 23}, true, false, true) ==
                  QualityLevel::kRejected, "less than half the scaled extent is insufficient");
  expect_true(quality({60, 141, 36, 32}, {60, 137, 38, 23}, true, false, true) ==
                  QualityLevel::kReliable, "coherent scale loss reduces the implied height");
  expect_true(quality({60, 141, 36, 32}, {60, 137, 42, 23}, true, false, true) ==
                  QualityLevel::kRejected, "one smaller width cannot explain both frames");
  expect_true(quality({60, 140, 40, 32}, {60, 132, 40, 28}, true, false, true) ==
                  QualityLevel::kRejected, "the adjacent height floor still applies");
  const BBox widening{57, 139, 46, 32};
  expect_true(quality(widening, {58, 137, 44, 23}, true, false, true) ==
                  QualityLevel::kReliable, "bounded growth during sustained truncation");
  expect_true(quality(widening, {58, 138.8F, 44, 21.2F}, true, false, true) ==
                  QualityLevel::kRejected, "a stalled edge cannot borrow that growth bound");
  expect_true(quality({57, 140, 46, 32}, {58, 137, 44, 23}, true, false, true) ==
                  QualityLevel::kRejected, "still require half the rate-limited extent");
  expect_true(quality(raw, prior, true, true) == QualityLevel::kRejected,
              "a weak score cannot use clipped-edge continuity");
  for (int i = 0; i < 3; ++i)
    controller.response_baseline_.observe_trusted({.99F, .95F, 10, 12, .2F});
  expect_true(quality({60, 143, 36, 32}, {60, 142, 38, 18}, true, false, true) ==
                  QualityLevel::kReliable, "strong adjacent views can measure their own extent");
  expect_true(quality({60, 145, 36, 32}, {60, 143, 38, 17}, true, false, true) ==
                  QualityLevel::kRejected, "measured center beyond the edge must fail");
  expect_true(quality({60, 149, 36, 20}, {60, 148, 38, 12}, true, false, true) ==
                  QualityLevel::kRejected, "very small fragments must fail even with healthy PSR");
  plan.tracking_phase = TrackingPhase::kSuspected;
  expect_true(quality(raw, prior, true) == QualityLevel::kRejected,
              "suspected tracking cannot use clipped-edge continuity");
}

void test_three_strong_pairs_reanchor_suspected_tracklet() {
  using namespace nanotrack;
  const BBox trusted{70, 50, 30, 30};
  const BBox visual{70, 45, 45, 40};
  const ResponseMetrics baseline{.98F, .96F, 20, 30, .50F};
  const ResponseMetrics paired{.98F, .96F, 11, 16, .15F};
  for (int scenario = 0; scenario != 7; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.suspected_tracklet_hold_enabled = scenario != 0;
    config.reliable_psr = 8.0F;
    config.reliable_apce = 8.0F;
    config.reliable_peak_margin = .04F;
    config.uncertain_ms = 500;
    config.stable_frames_for_update = 99;
    ResolvedControllerFixture controller(config);
    controller.initialize(trusted, 0, 0, {320, 240},
                          make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= 3; ++id) {
      auto plan = controller.begin_frame(id, id * 40, false);
      auto recent = reliable_observation(plan, TemplateKind::kRecent, trusted, id);
      recent.metrics = baseline;
      expect_true(controller.finish_frame(plan, {recent}, std::nullopt).accepted,
                  "trusted baseline is established before paired reanchor");
    }
    for (std::uint64_t id = 4; id <= 7; ++id) {
      auto plan = controller.begin_frame(id, id * 40, false);
      if (scenario == 5 && id == 7)
        plan.full_object_tracker_reanchor_bbox = BBox{64, 33, 58, 64};
      auto recent = reliable_observation(plan, TemplateKind::kRecent, visual, id);
      recent.metrics = paired;
      std::vector<TrackerObservation> observations{recent};
      if (id > 4) {
        auto safe = reliable_observation(plan, TemplateKind::kSafe,
            scenario == 2 && id == 7 ? BBox{180, 45, 45, 40} : visual, id);
        safe.metrics = scenario == 3
            ? ResponseMetrics{.75F, .74F, 4.0F, 10.0F, .08F}
            : scenario == 4
            ? ResponseMetrics{.50F, .48F, 2.5F, 5.0F, .01F}
            : paired;
        if (scenario == 6) safe.paired_reanchor_eligible = false;
        observations.push_back(safe);
      }
      const auto output = controller.finish_frame(plan, observations, std::nullopt);
      if (id < 7) {
        expect_true(!output.accepted &&
                        output.tracking_phase == TrackingPhase::kSuspected,
                    "fewer than three strong pairs stay provisional");
      } else if (scenario == 1 || scenario == 3 || scenario == 5) {
        expect_true(output.accepted && !output.reacquired &&
                        output.tracking_phase == TrackingPhase::kTracking &&
                        output.accepted_observation_path ==
                            AcceptedObservationPath::kPairedTrackletReanchor &&
                        output.motion_update_valid &&
                        std::string(output.motion_gate_reason) ==
                            (scenario == 5
                                ? "SUSPECTED_PAIRED_FULL_OBJECT_REANCHOR"
                                : "SUSPECTED_PAIRED_REANCHOR") &&
                        (scenario != 5 ||
                         (std::abs(controller.current_bbox().width - 58.0F) < 0.01F &&
                          std::abs(controller.current_bbox().height - 64.0F) < 0.01F)),
                    "three continuous corroborated pairs update trusted motion");
      } else {
        expect_true(!output.accepted ||
                        output.accepted_observation_path !=
                            AcceptedObservationPath::kPairedTrackletReanchor,
                    "disabled rule, reused or spatially split Safe cannot reanchor");
      }
    }
  }
}

void test_joint_response_recovery_needs_both_metrics() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.suspicion_enter_ms = 100;
  config.uncertain_ms = 200;
  const BBox bbox{70, 50, 30, 30};
  const ResponseMetrics healthy{0.98F, 0.96F, 20, 30, 0.28F};
  const ResponseMetrics sharp_drop{0.98F, 0.96F, 14, 20, 0.28F};
  const ResponseMetrics partial_recovery{0.98F, 0.96F, 15.5F, 23, 0.28F};
  const ResponseMetrics apce_recovered{0.98F, 0.96F, 15.5F, 30, 0.28F};
  const auto observe = [&](LongTermController& controller, std::uint64_t id,
                           const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, bbox);
    recent.metrics = metrics;
    return controller.finish_frame(plan, {recent}, std::nullopt);
  };
  ResolvedControllerFixture waiting(config);
  ResolvedControllerFixture clears(config);
  for (auto* controller : {&waiting, &clears}) {
    controller->initialize(bbox, 0, 0, {320, 240});
    for (std::uint64_t id = 1; id <= 3; ++id) {
      expect_true(observe(*controller, id, healthy).accepted,
                  "clean response seeds the trusted baseline");
    }
    const auto drop = observe(*controller, 4, sharp_drop);
    expect_true(drop.tracking_phase == TrackingPhase::kSuspected && !drop.accepted,
                "joint response drop starts a tentative episode");
  }
  const auto partial = observe(waiting, 5, partial_recovery);
  expect_true(partial.tracking_phase == TrackingPhase::kSuspected && !partial.accepted &&
                  partial.observation_present,
              "both response measures still below recovery midpoint retain suspicion");
  const auto restored = observe(waiting, 6, healthy);
  expect_true(restored.tracking_phase == TrackingPhase::kTracking && restored.accepted,
              "a fully recovered response clears the pre-entry tentative episode");
  const auto isolated = observe(clears, 5, apce_recovered);
  expect_true(isolated.tracking_phase == TrackingPhase::kTracking && isolated.accepted,
              "one recovered response measure avoids extending a transient dip");
}

void test_sustained_dual_response_loss_stops_trusted_observations() {
  using namespace nanotrack;
  ControllerConfig config;
  config.occlusion_reference_window = 8;
  config.stable_frames_for_update = 99;
  config.reliable_psr = 4.2F;
  config.reliable_apce = 8.0F;
  config.reliable_peak_margin = 0.04F;
  config.weak_psr = 4.0F;
  config.weak_peak_margin = 0.02F;
  ResolvedControllerFixture controller(config);
  const BBox bbox{70, 50, 30, 30};
  controller.initialize(bbox, 0, 0, {320, 240});
  const auto track = [&](std::uint64_t id, float psr, float apce) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, bbox);
    recent.metrics = ResponseMetrics{0.98F, 0.96F, psr, apce, 0.25F};
    return controller.finish_frame(plan, {recent}, std::nullopt);
  };
  for (std::uint64_t id = 1; id <= 24; ++id) {
    expect_true(track(id, 8.0F, 20.0F).accepted,
                "clean observations establish both response histories");
  }
  for (std::uint64_t id = 25; id <= 30; ++id) {
    expect_true(track(id, 7.0F, 17.0F).accepted,
                "modest decline remains trusted while the short reference adapts");
  }
  const auto one_metric = track(31, 5.5F, 19.0F);
  expect_true(one_metric.accepted &&
                  one_metric.tracking_phase == TrackingPhase::kTracking,
              "one long-history metric decline cannot suppress a visible target");
  const auto both = track(32, 5.5F, 13.0F);
  expect_true(!both.accepted && both.observation_present &&
                  both.tracking_phase == TrackingPhase::kSuspected &&
                  !both.trusted_for_state_update,
              "sustained PSR and APCE loss blocks a trusted update before short history catches it");
}

void test_car_partial_visibility_needs_shrink_and_motion() {
  using namespace nanotrack;
  ControllerConfig config;
  config.recent_visibility_height_ratio = 0.98F;
  config.recent_visibility_center_residual = 0.04F;
  config.stable_frames_for_update = 99;
  const BBox initial{70, 50, 30, 30};
  const auto run = [&](int class_id, const BBox& box, bool decoded) {
    ResolvedControllerFixture controller(config);
    controller.initialize(initial, 0, 0, {320, 240},
                          make_fixed_target_class(class_id, false));
    const auto plan = controller.begin_frame(1, 40, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent, box);
    if (decoded) observation.decoded_bbox = box;
    return controller.finish_frame(plan, {observation}, std::nullopt);
  };
  const BBox shrink_only{70, 50, 30, 29};
  const BBox motion_only{72, 50, 30, 30};
  const BBox combined{72, 50, 30, 29};
  expect_true(run(2, shrink_only, true).accepted &&
                  run(2, motion_only, true).accepted,
              "height noise or center motion alone cannot suppress a car observation");
  const auto partial = run(2, combined, true);
  expect_true(!partial.accepted && partial.observation_present &&
                  partial.tracking_phase == TrackingPhase::kSuspected &&
                  !partial.trusted_for_state_update,
              "car raw height shrink with center deviation is provisional");
  expect_true(run(0, combined, true).accepted &&
                  run(2, combined, false).accepted,
              "other classes and observations without decoded geometry retain their contract");
}

void test_search_uses_last_clean_response_motion_trend() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 50;
  config.suspicion_clear_ms = 100;
  config.motion_alpha = 1.0F;
  config.motion_beta = 0.5F;
  config.motion_max_speed_diagonals_per_s = 10.0F;
  config.motion_max_acceleration_diagonals_per_s2 = 100.0F;
  ResolvedControllerFixture controller(config);
  const ResponseMetrics healthy{0.98F, 0.96F, 20.0F, 30.0F, 0.60F};
  controller.initialize({100, 80, 20, 20}, 0, 0, {400, 300});

  for (std::uint64_t id = 1; id <= 4; ++id) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto observation = reliable_observation(
        plan, TemplateKind::kRecent,
        {100.0F - 2.0F * static_cast<float>(id),
         80.0F + 2.0F * static_cast<float>(id), 20, 20});
    observation.metrics = healthy;
    expect_true(controller.finish_frame(plan, {observation}, std::nullopt).accepted,
                "clean left-down observations establish a search trend");
  }
  const MotionSnapshot clean = *controller.search_motion_reference_;
  expect_true(clean.velocity_x < 0.0F && clean.velocity_y > 0.0F,
              "fixture retains the clean left-down trend");

  auto plan = controller.begin_frame(5, 200, false);
  BBox reversed = plan.predicted_bbox;
  reversed.x += 4.0F;
  reversed.y -= 4.0F;
  auto degraded = reliable_observation(plan, TemplateKind::kRecent, reversed);
  degraded.metrics = healthy;
  degraded.metrics.peak_margin = 0.30F;
  const auto accepted_degraded =
      controller.finish_frame(plan, {degraded}, std::nullopt);
  expect_true(accepted_degraded.accepted &&
                  accepted_degraded.motion_update_valid &&
                  controller.search_motion_reference_held_,
              "a relative response drop freezes only the search-motion reference");

  plan = controller.begin_frame(6, 240, false);
  auto collapsed = rejected_observation(plan, TemplateKind::kRecent,
                                        plan.predicted_bbox);
  collapsed.metrics.raw_score = 0.10F;
  const auto searching = controller.finish_frame(plan, {collapsed}, std::nullopt);
  expect_true(searching.tracking_phase == TrackingPhase::kSearching &&
                  searching.motion_velocity_x < 0.0F &&
                  searching.motion_velocity_y > 0.0F &&
                  searching.motion_acceleration_x == 0.0F &&
                  searching.motion_acceleration_y == 0.0F,
              "search starts from the clean trend without extrapolating acceleration");
}

void test_search_rejects_unverified_velocity_reversal() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  ResolvedControllerFixture controller(config);
  controller.initialize({100, 80, 20, 20}, 0, 0, {400, 300});
  auto plan = controller.begin_frame(1, 40, false);
  controller.search_motion_reference_->velocity_x = 0.0F;
  controller.search_motion_reference_->velocity_y = 10.0F;
  controller.search_motion_reference_held_ = false;
  controller.motion_.velocity_x_ = 0.0F;
  controller.motion_.velocity_y_ = -10.0F;
  auto lost = rejected_observation(plan, TemplateKind::kRecent,
                                   plan.predicted_bbox);
  lost.metrics.raw_score = 0.10F;
  const auto searching = controller.finish_frame(plan, {lost}, std::nullopt);
  expect_true(searching.tracking_phase == TrackingPhase::kSearching &&
                  searching.motion_velocity_y == 10.0F &&
                  searching.motion_acceleration_y == 0.0F,
              "search restores last accepted direction after open-loop reversal");

  ResolvedControllerFixture accelerating(config);
  accelerating.initialize({100, 80, 20, 20}, 0, 0, {400, 300});
  plan = accelerating.begin_frame(1, 40, false);
  accelerating.search_motion_reference_->velocity_x = 10.0F;
  accelerating.search_motion_reference_->velocity_y = 5.0F;
  accelerating.motion_.velocity_x_ = 10.0F;
  accelerating.motion_.velocity_y_ = 5.0F;
  accelerating.motion_.acceleration_x_ = 20.0F;
  accelerating.motion_.acceleration_y_ = -10.0F;
  lost = rejected_observation(plan, TemplateKind::kRecent, plan.predicted_bbox);
  lost.metrics.raw_score = 0.10F;
  const auto coasting = accelerating.finish_frame(plan, {lost}, std::nullopt);
  expect_true(coasting.tracking_phase == TrackingPhase::kSearching &&
                  coasting.motion_velocity_x == 10.0F &&
                  coasting.motion_velocity_y == 5.0F &&
                  coasting.motion_acceleration_x == 0.0F &&
                  coasting.motion_acceleration_y == 0.0F,
              "search clears residual acceleration even without a velocity reversal");
}

void test_search_preserves_held_trend_without_full_vector_reversal() {
  using namespace nanotrack;
  for (int variant : {0,1,2}) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.search_preserve_held_trend_enabled = variant!=0;
    ResolvedControllerFixture controller(config);
    controller.initialize({100,80,20,20},0,0,{400,300});
    controller.motion_.velocity_x_ = 10.0F;
    controller.motion_.velocity_y_ = 20.0F;
    MotionSnapshot reference;
    reference.velocity_x = -10.0F;
    reference.velocity_y = 30.0F;
    controller.search_motion_reference_ = reference;
    controller.search_motion_reference_held_ = variant!=2;
    const auto output=reject_frame(controller,1,40);
    const bool use_reference=variant==1;
    expect_true(output.search_entry_motion && output.search_entry_reference &&
                    output.search_entry_uses_reference==use_reference &&
                    output.search_entry_reference_held==(variant!=2),
                "search records whether the protected reference was actually used");
    expect_near(output.motion_velocity_x,use_reference ? -10.0F : 10.0F,1e-5F,
                "held trend can protect one velocity component despite a positive 2D dot product");
    expect_near(output.motion_velocity_y,use_reference ? 30.0F : 20.0F,1e-5F,
                "unheld or disabled reference does not replace the current trend");
    expect_true(output.motion_acceleration_x==0 && output.motion_acceleration_y==0,
                "search never extrapolates last-frame acceleration");
  }
}

void test_motion_input_freeze_and_reanchor() {
  using namespace nanotrack;
  ControllerConfig config;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 50;
  config.suspicion_clear_ms = 80;
  ResolvedControllerFixture controller(config);
  const ResponseMetrics healthy{0.98F, 0.96F, 20.0F, 30.0F, 0.60F};
  controller.initialize({100, 80, 20, 20}, 0, 0, {400, 300});
  const auto observe = [&](std::uint64_t id, float offset, float margin) {
    const auto plan = controller.begin_frame(id, static_cast<std::int64_t>(id) * 50, false);
    if (controller.motion_freeze_since_ms_) {
      expect_true(plan.predicted_bbox.x == controller.current_bbox_.x &&
                      plan.predicted_bbox.y == controller.current_bbox_.y,
                  "frozen motion leaves NanoTrack centered on its accepted observation");
    }
    BBox bbox = plan.predicted_bbox;
    bbox.x += offset;
    auto observation = reliable_observation(plan, TemplateKind::kRecent, bbox);
    observation.metrics = healthy;
    observation.metrics.peak_margin = margin;
    return controller.finish_frame(plan, {observation}, std::nullopt);
  };
  for (std::uint64_t id = 1; id <= 4; ++id) {
    const auto clean = observe(id, 0.25F, healthy.peak_margin);
    expect_true(clean.accepted && clean.motion_update_valid &&
                    clean.motion_correction_applied && !clean.motion_input_frozen,
                "clean observations update motion normally");
  }
  const auto single_risk = observe(5, 2.0F, 0.55F);
  expect_true(single_risk.accepted && single_risk.motion_update_valid &&
                  !single_risk.motion_input_frozen,
              "one response and innovation risk does not freeze motion");
  const auto clean_turn = observe(6, -2.0F, healthy.peak_margin);
  expect_true(clean_turn.accepted && clean_turn.motion_update_valid &&
                  !clean_turn.motion_input_frozen,
              "clean response permits a normal turn despite high innovation");
  const auto risk = observe(7, 1.5F, 0.55F);
  expect_true(risk.accepted && risk.motion_update_valid &&
                  !risk.motion_input_frozen,
              "first sustained risk is recorded without freezing");
  const auto second_risk = observe(8, 2.0F, 0.55F);
  expect_true(second_risk.accepted && second_risk.motion_update_valid &&
                  !second_risk.motion_input_frozen,
              "two response drops remain insufficient for motion freeze");
  const auto frozen = observe(9, 2.5F, 0.55F);
  expect_true(frozen.accepted && frozen.tracking_phase == TrackingPhase::kTracking &&
                  frozen.control_valid && !frozen.motion_update_valid &&
                  !frozen.motion_correction_applied && frozen.motion_freeze_started &&
                  frozen.motion_input_frozen,
              std::string("persistent combined risk freezes only motion correction; reason=") +
                  frozen.motion_gate_reason + " streak=" +
                  std::to_string(controller.motion_risk_streak_) + " residual=" +
                  std::to_string(frozen.normalized_center_residual));
  const MotionSnapshot trusted = *controller.motion_last_clean_trend_;
  for (std::uint64_t id = 10; id <= 15; ++id) {
    const auto held = observe(id, 0.5F, 0.55F);
    const MotionSnapshot now = controller.motion_.snapshot(id * 50);
    expect_true(held.accepted && !held.motion_update_valid &&
                    held.motion_input_frozen && now.acceleration_x == 0.0F &&
                    now.acceleration_y == 0.0F,
                "long freeze predicts with bounded constant velocity");
    expect_near(now.velocity_x, trusted.velocity_x, 1e-5F,
                "frozen motion retains the last clean horizontal trend");
  }
  const auto first_clean = observe(16, 0.5F, healthy.peak_margin);
  const auto second_clean = observe(17, 0.5F, healthy.peak_margin);
  const auto reanchored = observe(18, 0.5F, healthy.peak_margin);
  expect_true(first_clean.motion_input_frozen && second_clean.motion_input_frozen &&
                  reanchored.motion_freeze_cleared && reanchored.motion_update_valid &&
                  !reanchored.motion_correction_applied && !reanchored.motion_input_frozen,
              "continuous clean evidence reanchors without beta correction");
  const MotionSnapshot resumed = controller.motion_.snapshot(900);
  expect_near(resumed.velocity_x, trusted.velocity_x, 1e-5F,
              "reanchor preserves the pre-freeze velocity");
  expect_true(resumed.acceleration_x == 0.0F && resumed.acceleration_y == 0.0F,
              "reanchor clears acceleration");
  const auto corrected = observe(19, 0.5F, healthy.peak_margin);
  expect_true(corrected.motion_correction_applied,
              "ordinary correction resumes after reanchor");
  controller.initialize({100, 80, 20, 20}, 20, 1000, {400, 300});
  expect_true(!controller.motion_freeze_since_ms_ &&
                  controller.motion_residual_history_.empty(),
              "reinitialization clears motion-gate state");
  controller.motion_freeze_since_ms_ = 1000;
  const auto interrupted = controller.begin_frame(21, 1050, false);
  (void)interrupted;
  controller.abort_frame();
  expect_true(!controller.motion_freeze_since_ms_ &&
                  !controller.motion_frozen_response_reference_,
              "frame interruption clears the motion-input freeze");
  controller.motion_freeze_since_ms_ = 1000;
  controller.motion_frozen_response_reference_ = ResponseReference{20, 30, 0.6F};
  auto recovery = std::make_shared<LongTermController::RecoveryAcceptance>(config);
  recovery->bbox = {102, 82, 20, 20};
  recovery->display_bbox = recovery->bbox;
  recovery->motion.initialize(recovery->bbox, 1050, 400, 300);
  controller.pending_recovery_acceptance_ = recovery;
  controller.last_timestamp_ms_ = 1050;
  controller.pending_template_transition_ = TemplateTransitionRequest{
      1, TemplateAction::kStageRecent, recovery->bbox, true, 1};
  ControllerOutput recovered_output;
  recovered_output.timestamp_ms = 1050;
  recovered_output.motion_input_frozen = true;
  recovered_output.motion_update_valid = true;
  recovered_output.template_transition = controller.pending_template_transition_;
  expect_true(controller.publish_template_transition(
                  recovered_output, TemplateTransitionResult::kApplied),
              "confirmed recovery transition applies the reset");
  expect_true(!controller.motion_freeze_since_ms_ &&
                  !controller.motion_frozen_response_reference_ &&
                  controller.motion_last_clean_trend_ &&
                  recovered_output.motion_freeze_cleared &&
                  recovered_output.motion_freeze_age_ms == 50 &&
                  !recovered_output.motion_input_frozen &&
                  std::string(recovered_output.motion_gate_reason) == "REACQUIRED",
              "confirmed reacquisition starts with a fresh motion-input gate");
}

void test_recent_safe_transient_and_probation() {
  using namespace nanotrack;
  ControllerConfig config;
  config.suspicion_enter_ms = 80;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 4;
  config.recent_update_interval_ms = 1;
  config.recent_probation_frames = 2;
  ResolvedControllerFixture controller(config);
  const BBox bbox{70, 50, 30, 30};
  const ResponseMetrics healthy{0.98F, 0.96F, 20, 30, 0.28F};
  const ResponseMetrics degraded{0.98F, 0.96F, 11, 16, 0.15F};
  const ResponseMetrics stronger{0.98F, 0.96F, 40, 60, 0.40F};
  controller.initialize(bbox, 0, 0, {320, 240});
  const auto track = [&](std::uint64_t id, const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent, bbox);
    recent.metrics = metrics;
    std::vector<TrackerObservation> observations{recent};
    if (id == 9 || id == 10 || id == 14 || id == 15) {
      expect_true(plan.template_run_mode == TemplateRunMode::kStagedAndRecent,
                  "probation requests only staged and recent heads");
      auto staged = recent;
      staged.template_kind = TemplateKind::kStaged;
      observations.push_back(staged);
    }
    return controller.finish_frame(plan, observations, std::nullopt);
  };
  for (std::uint64_t id = 1; id <= 3; ++id) track(id, healthy);
  const auto spike = track(4, degraded);
  expect_true(spike.mode == TrackingMode::kTracking &&
                  spike.tracking_phase == TrackingPhase::kSuspected &&
                  !spike.accepted && spike.template_action == TemplateAction::kNone,
              "an isolated degraded sample freezes learning before the enter duration");
  const auto clears = track(5, healthy);
  expect_true(clears.accepted && clears.mode == TrackingMode::kTracking &&
                  clears.template_action == TemplateAction::kNone &&
                  controller.stable_frames_ == 1,
              "one clean observation clears the pending entry but cannot stage");
  expect_true(track(6, healthy).template_action == TemplateAction::kNone &&
                  track(7, healthy).template_action == TemplateAction::kNone &&
                  track(8, healthy).template_action == TemplateAction::kStageRecent,
              "recent staging requires four consecutive trusted frames after a tentative sample");
  expect_true(track(9, stronger).template_action == TemplateAction::kNone &&
                  track(10, stronger).template_action == TemplateAction::kCommitRecent &&
                  controller.response_baseline_.evaluate(healthy).reference->psr == 20,
              "staged probation leaves the trusted response baseline untouched");

  auto multi_metric_collapse = healthy;
  multi_metric_collapse.raw_score = 0.6F;
  multi_metric_collapse.peak_margin = 0.01F;
  const auto searching = track(11, multi_metric_collapse);
  expect_true(searching.tracking_phase == TrackingPhase::kSearching &&
                  searching.mode != TrackingMode::kSuspected,
              "multiple absolute response failures enter search without softening");
  expect_true(!track(12, healthy).accepted && track(13, healthy).accepted &&
                  !controller.response_baseline_.evaluate(healthy).reference,
              "recovery from short search also requires a fresh response baseline");
  expect_true(track(14, healthy).template_action == TemplateAction::kNone &&
                  track(15, healthy).template_action == TemplateAction::kCommitRecent,
              "recovery probation uses staged/recent and commits once after two clean frames");
  track(16, healthy);
  track(17, healthy);
  expect_true(!controller.response_baseline_.evaluate(healthy).reference,
              "recovery and probation hits cannot count as ordinary baseline samples");
  track(18, healthy);
  expect_true(controller.response_baseline_.evaluate(healthy).reference.has_value(),
              "response gating resumes after a fresh ordinary minimum");
}

void test_production_observation_preserves_collapse() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.stable_frames_for_update = 1;
  config.recent_update_interval_ms = 1;
  ResolvedControllerFixture controller(config);
  const FrameSize frame{400, 300};
  const BBox committed{50, 50, 100, 100};
  controller.initialize(committed, 0, 0, frame);
  const auto plan = controller.begin_frame(1, 40, false);
  const auto decoded = reliable_observation(
      plan, TemplateKind::kRecent, {95, 95, 10, 10});
  const auto bounded = constrain_tracker_observation(decoded, committed, frame);
  expect_true(bounded.bbox.width == 75 && bounded.bbox.height == 75 &&
                  bounded.decoded_bbox && bounded.decoded_bbox->width == 10,
              "production geometry preserves pre-clamp collapse alongside bounded bbox");
  const auto out = controller.finish_frame(plan, {bounded}, std::nullopt);
  expect_true(!out.accepted && !out.observation_present &&
                  out.tracking_phase == TrackingPhase::kSearching &&
                  out.template_action == TemplateAction::kNone &&
                  controller.current_bbox().width == 100,
              "production-clamped high-response collapse cannot update bbox or stage");
}

void test_degraded_motion_conflict_stops_tentative_control() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 50;
  config.suspicion_enter_ms = 80;
  config.uncertain_ms = 200;
  config.suspicion_clear_ms = 80;
  config.max_center_distance = 1.5F;
  config.occlusion_motion_residual_threshold = .75F;
  const BBox trusted{140, 90, 100, 100};
  const ResponseMetrics healthy{.98F, .96F, 20, 30, .28F};
  const ResponseMetrics degraded{.98F, .96F, 11, 16, .15F};
  for (int scenario = 0; scenario < 5; ++scenario) {
    ResolvedControllerFixture controller(config);
    controller.initialize(trusted, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    const auto track = [&](std::uint64_t id, BBox box, ResponseMetrics metrics) {
      const auto plan = controller.begin_frame(id, id * 40, false);
      auto observation = reliable_observation(plan, TemplateKind::kRecent, box);
      observation.metrics = metrics;
      return controller.finish_frame(plan, {observation}, std::nullopt);
    };
    for (std::uint64_t id = 1; id <= 3; ++id)
      expect_true(track(id, trusted, healthy).accepted, "motion conflict fixture is trusted");
    const auto prior = track(4, trusted, scenario == 2 ? healthy : degraded);
    expect_true(prior.accepted == (scenario == 2), "fixture establishes prior degradation only when requested");
    if (scenario == 0) {
      controller.begin_frame(5, 200, false);
      controller.abort_frame();
    }
    BBox observed = trusted;
    observed.x += scenario == 1 ? 10.0F : 90.0F;
    const auto output = track(scenario == 4 ? 6 : 5, observed,
                              scenario == 3 ? healthy : degraded);
    if (scenario == 0) {
      expect_true(!output.accepted && !output.observation_present &&
                      output.tracking_phase == TrackingPhase::kSearching &&
                      output.control_source == ControlSource::kMotionSearch &&
                      output.tentative_motion_conflict,
                  "continued response degradation plus motion conflict stops tentative observation control immediately");
      expect_near(output.control_bbox.x, trusted.x, .001F,
                  "conflicting tentative observation cannot move the trusted stationary control center");
      expect_true(controller.current_bbox().x == trusted.x,
                  "conflict does not commit a neighboring object as trusted geometry");
    } else if (scenario == 3) {
      expect_true(output.accepted && output.tracking_phase == TrackingPhase::kTracking,
                  "clean response clears a dip that has not reached the suspicion enter time");
    } else {
      expect_true(output.tracking_phase == TrackingPhase::kSuspected &&
                      output.observation_present && !output.accepted,
                  "nearby degradation, a first dip, or an observation gap retains ordinary hysteresis");
    }
  }
  // A stale motion prediction may lag a smooth, correct recent trace.
  // Absolute prediction residual alone must not replace that trace with coast.
  ResolvedControllerFixture moving(config);
  moving.initialize(trusted, 0, 0, {640, 480}, make_fixed_target_class(2, true));
  for (std::uint64_t id = 1; id <= 7; ++id) {
    const auto plan = moving.begin_frame(id, id * 40, false);
    BBox box = trusted;
    if (id >= 4) box.x += static_cast<float>(id - 3) * 20.0F;
    auto observation = reliable_observation(plan, TemplateKind::kRecent, box);
    observation.metrics = id < 4 ? healthy : degraded;
    const auto out = moving.finish_frame(plan, {observation}, std::nullopt);
    if (id >= 4) {
      expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                      out.observation_present && !out.tentative_motion_conflict,
                  "a continuous recent trace retains hysteresis despite growing prediction residual");
      expect_near(out.tracking_bbox.x, box.x, .001F,
                  "continuous tentative trace is not replaced by a lagging prediction");
    }
  }
}

void test_tentative_episode_detects_cumulative_motion_conflict() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 50;
  config.suspicion_enter_ms = 80;
  config.uncertain_ms = 200;
  config.suspicion_clear_ms = 80;
  config.max_center_distance = 1.5F;
  config.occlusion_motion_residual_threshold = .75F;
  const BBox trusted{140, 90, 100, 100};
  const ResponseMetrics healthy{.98F, .96F, 20, 30, .28F};
  const ResponseMetrics degraded{.98F, .96F, 11, 16, .15F};
  for (int scenario = 0; scenario < 5; ++scenario) {
    ResolvedControllerFixture controller(config);
    controller.initialize(trusted, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    for (std::uint64_t id = 1; id <= (scenario == 4 ? 9U : 6U); ++id) {
      const auto frame_id = id + (scenario == 2 && id >= 6 ? 1 : 0);
      auto plan = controller.begin_frame(frame_id, frame_id * 40, false);
      BBox box = trusted;
      if (id >= 4) {
        const float shift = static_cast<float>(id - 4) * (scenario == 4 ? 20.0F : 40.0F);
        box.x += shift;
        if (scenario == 1) {
          // A persistent offset from a moving prediction is not a new drift.
          box.x += 80.0F;
          plan.predicted_bbox.x += shift;
          plan.motion_predicted_bbox.x += shift;
        }
      }
      if (scenario == 3 && id == 6) plan.suspected_detector_guard = true;
      auto observation = reliable_observation(plan, TemplateKind::kRecent, box);
      observation.metrics = id < 4 ? healthy : degraded;
      const auto out = controller.finish_frame(plan, {observation}, std::nullopt);
      if (id < 4) expect_true(out.accepted, "cumulative fixture establishes trusted history");
      else if (id < 6) expect_true(!out.tentative_motion_conflict,
                                   "each individual tentative step stays below jump threshold");
      else if (scenario == 0) {
        expect_true(out.tentative_motion_conflict && !out.observation_present &&
                        !out.accepted && out.tracking_phase == TrackingPhase::kSearching,
                    "multiple small steps away from motion cannot jointly escape the tentative identity gate");
        expect_near(controller.current_bbox().x, trusted.x, .001F,
                    "cumulative conflict preserves trusted target geometry");
      } else {
        expect_true(!out.tentative_motion_conflict && out.observation_present,
                    "predicted translation, a frame gap, or fresh detector support avoids cumulative rejection");
      }
    }
  }
}

void test_recovery_shape_window_restarts_before_acceptance() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.search_reacquisition_min_age_ms = 0;
  config.recovery_confirmation_required = 3;
  config.recovery_requires_detector_support = false;
  config.recovery_conflict_requires_detector = false;
  config.max_area_log_change = 1.0F;
  config.stable_frames_for_update = 50;
  const BBox initial{100, 100, 50, 50};
  ResolvedControllerFixture controller(config);
  controller.initialize(initial, 0, 0, {640, 480}, make_fixed_target_class(2, true));
  auto plan = controller.begin_frame(1, 33, false);
  auto output = controller.finish_frame(plan,
      {rejected_observation(plan, TemplateKind::kRecent, initial)}, std::nullopt);
  expect_true(output.tracking_phase == TrackingPhase::kSearching,
              "shape fixture starts ordinary recovery");
  for (std::uint64_t frame = 2; frame <= 6; ++frame) {
    const float size = frame == 2 ? 50.0F : frame == 3 ? 60.0F : 70.0F;
    const BBox box{125-size/2, 125-size/2, size, size};
    plan = controller.begin_frame(frame, frame*33, false);
    output = controller.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, box),
         rejected_observation(plan, TemplateKind::kSafe, initial)}, std::nullopt);
    expect_true(output.accepted == (frame == 6),
                "cumulative size drift cannot commit before the replacement window confirms");
    if (frame == 4) {
      expect_true(output.recovery_shape_window_reset && output.recovery_confirmation_hits == 1 &&
                      output.tracking_phase == TrackingPhase::kSearching,
                  "controller reports the actual shape-window reset and retains search");
      expect_true(controller.current_bbox().width == initial.width,
                  "rejected cumulative size drift preserves trusted tracker state");
    }
  }
}

void test_tentative_control_envelopes() {
  using namespace nanotrack;
  ControllerConfig config;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 50;
  config.max_accepted_scale_step_ratio = 0.05F;
  config.motion_scale_rate_limit_per_s = 0.50F;
  config.motion_max_speed_diagonals_per_s = 0.03F;
  config.accepted_center_max_correction_ratio = 0.01F;
  const FrameSize frame{400, 300};
  const BBox initial{0, 50, 100, 100};
  const ResponseMetrics healthy{0.98F, 0.96F, 20, 30, 0.28F};
  const ResponseMetrics degraded{0.98F, 0.96F, 11, 16, 0.15F};
  const auto track = [&](LongTermController& controller, std::uint64_t id,
                         std::int64_t time, BBox bbox, ResponseMetrics metrics) {
    const auto plan = controller.begin_frame(id, time, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent, bbox);
    observation.metrics = metrics;
    return controller.finish_frame(plan, {observation}, std::nullopt);
  };
  const auto check_step = [&](const BBox& previous, const ControllerOutput& out,
                              float elapsed_s) {
    const auto& next = out.control_bbox;
    expect_true(out.tracking_phase == TrackingPhase::kSuspected && out.control_valid,
                "fixture emits authorized tentative control");
    expect_true(next.x >= 0 && next.y >= 0 && next.x + next.width <= frame.width &&
                    next.y + next.height <= frame.height,
                "the final tentative control box fits in-frame");
    const float scale_limit = std::min(0.05F, 0.50F * elapsed_s);
    expect_true(std::fabs(next.width / previous.width - 1.0F) <= scale_limit + 1e-6F &&
                    std::fabs(next.height / previous.height - 1.0F) <= scale_limit + 1e-6F,
                "consecutive tentative dimensions meet the per-step and elapsed-rate limits");
    const float dx = next.x + next.width / 2 - previous.x - previous.width / 2;
    const float dy = next.y + next.height / 2 - previous.y - previous.height / 2;
    const float center_limit = config.accepted_center_max_correction_ratio *
                               std::sqrt(next.width * next.height);
    const float speed_limit = config.motion_max_speed_diagonals_per_s *
                              std::hypot(frame.width, frame.height) * elapsed_s;
    expect_true(std::hypot(dx, dy) <= std::min(center_limit, speed_limit) + 1e-5F,
                "the final clipped center meets the correction and elapsed-speed limits");
  };
  for (const BBox trusted : {initial, BBox{130, 80, 100, 100}}) {
    ResolvedControllerFixture controller(config);
    controller.initialize(trusted, 0, 0, frame);
    for (std::uint64_t id = 1; id <= 3; ++id) {
      track(controller, id, id * 40, trusted, healthy);
    }
    const BBox first = trusted.x == 0 ? BBox{0, 50, 110, 100}
                                     : BBox{135, 85, 90, 90};
    const BBox second = trusted.x == 0 ? BBox{0, 50, 90, 100}
                                      : BBox{125, 75, 110, 110};
    const auto previous = track(controller, 4, 220, first, degraded);
    check_step(trusted, previous, 0.100F);
    expect_true(trusted.x == 0 ? previous.control_bbox.width > 100
                               : previous.control_bbox.width < 100,
                "the feasible control width moves toward the observed width");
    const auto next = track(controller, 5, 221, second, degraded);
    check_step(previous.control_bbox, next, 0.001F);
    if (trusted.x != 0) {
      expect_true(next.control_bbox.width > previous.control_bbox.width,
                  "the elapsed-time bound permits a small scale reversal");
    }
    expect_true(next.tracking_bbox.width == second.width &&
                    controller.current_bbox().width == 100,
                "the control envelope preserves observation output and trusted geometry");
  }
}

void test_recent_safe_rolling_scale() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_scale_rate_limit_per_s = 0.50F;
  config.max_accepted_scale_step_ratio = 0.08F;
  config.stable_frames_for_update = 99;
  ResolvedControllerFixture controller(config);
  controller.initialize({150, 60, 20, 20}, 0, 0, {180, 120});
  float previous_width = 20.0F;
  for (std::uint64_t id = 1; id <= 14; ++id) {
    const auto plan = controller.begin_frame(id, id * 100, false);
    const float width = 20.0F + static_cast<float>(id);
    const BBox recent{180 - width, 60, width, width};
    const auto out = controller.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, recent),
         rejected_observation(plan, TemplateKind::kSafe, plan.predicted_bbox)},
        std::nullopt);
    expect_true(out.accepted && out.selected_template == TemplateKind::kRecent &&
                    out.tracking_bbox.width <= previous_width * 1.05F + 0.001F &&
                    out.tracking_bbox.x + out.tracking_bbox.width <= 180.0F,
                "trusted recent keeps tracking with weak safe under rolling rate and edge limits");
    previous_width = out.tracking_bbox.width;
  }
  expect_true(previous_width > 20.0F * 1.33F,
              "gradual scale grows beyond the permanent initialization envelope");
  auto plan = controller.begin_frame(15, 1500, false);
  const BBox collapsed{164, 74, 3, 3};
  const auto out = controller.finish_frame(plan,
      {reliable_observation(plan, TemplateKind::kRecent, collapsed)}, std::nullopt);
  expect_true(!out.accepted && out.tracking_bbox.width >= previous_width * 0.75F,
              "a high-response scale collapse does not become trusted");

  MotionEstimator motion(config);
  motion.initialize({150, 60, 20, 20}, 0, 180, 120);
  motion.velocity_width_ = -10.0F;
  const auto predicted = motion.predict(100);
  const auto snapshot = motion.snapshot(100);
  expect_near(predicted.width, 19.0F, 1e-6F, "prediction uses the prior scale rate");
  expect_near(snapshot.scale_velocity_width, -9.5F, 1e-6F,
              "scale velocity stays bounded by the newly projected width");
}

}  // namespace

void test_early_detector_validation_is_independent() {
  using namespace nanotrack;
  const auto run = [](bool enabled, std::int64_t delay, bool disagree,
                      bool audit = false, bool replace = false) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.detector_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.search_reacquisition_min_age_ms = delay;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    config.recovery_requires_detector_support = true;
    config.recovery_confirmation_required = 3;
    config.early_detector_validation_enabled = enabled;
    config.recovery_motion_audit_enabled = audit;
    ResolvedControllerFixture controller(config);
    const BBox seed{100, 80, 20, 20};
    controller.initialize(seed, 0, 0, {400, 300}, make_fixed_target_class(2, true));
    reject_frame(controller, 1, 40);
    const auto request = controller.begin_frame(2, 80, true);
    expect_true(request.detector_request.has_value(), "detector request after loss");
    if (!request.detector_request) return;
    DetectorBatch batch;
    batch.source_frame_id = request.frame_id;
    batch.source_timestamp_ms = request.timestamp_ms;
    batch.generation = request.detector_request->generation;
    batch.candidates = {{seed, 0.90F, 2}};
    const auto initial = controller.finish_frame(request, {}, batch);
    expect_true(!initial.accepted && !initial.reacquired, "detector alone cannot recover");
    for (std::uint64_t id : {3U, 4U}) {
      const auto plan = controller.begin_frame(id, id * 40, replace && id == 4);
      std::optional<DetectorBatch> refresh;
      if (replace && id == 4) {
        expect_true(plan.detector_request.has_value(), "fixture requests a second detection");
        if (!plan.detector_request) return;
        batch.source_frame_id = plan.frame_id;
        batch.source_timestamp_ms = plan.timestamp_ms;
        batch.generation = plan.detector_request->generation;
        refresh = batch;
      }
      expect_true(plan.recovery_probe.has_value(), "fresh detector probe retained");
      const BBox other{200, 80, 20, 20};
      const auto out = controller.finish_frame(plan, {
          reliable_observation(plan, TemplateKind::kRecent, seed, id),
          reliable_observation(plan, TemplateKind::kSafe, disagree ? other : seed, id)},
          refresh);
      if (id == 3) {
        const auto* probe = plan.recovery_probe ?
            controller.recovery_candidates_.find(*plan.recovery_probe) : nullptr;
        expect_true(probe && !probe->hits() && !out.search_hint &&
                    !out.reacquired && !out.accepted && !out.recovery_confirmation_hits,
                    "unconfirmed early hit cannot alter public probe history");
        expect_true(controller.early_verification_.has_value() ==
                        (enabled && !audit && !disagree && delay <= 230),
                    "only an eligible agreement seeds private verification");
      } else {
        const bool expected = enabled && !audit && !replace && !disagree && delay == 200;
        expect_true(out.reacquired == expected && out.accepted == expected,
                    "only two consecutive matches in the early window can recover");
        if (delay == 120)
          expect_true(out.recovery_confirmation_hits == 1,
                      "the first mature hit cannot inherit a provisional hit");
      }
    }
  };
  run(false, 200, false);
  run(true, 200, true);
  run(true, 400, false);
  run(true, 120, false);
  run(true, 200, false, true);
  run(true, 200, false, false, true);
  run(true, 200, false);
}

void test_frozen_motion_single_near_detector_probe() {
  using namespace nanotrack;
  const auto inspect = [](bool frozen) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.detector_interval_ms = 40;
    ResolvedControllerFixture controller(config);
    controller.initialize({100, 80, 20, 20}, 0, 0, {400, 300},
                          make_fixed_target_class(2, true));
    reject_frame(controller, 1, 40);
    const auto plan = controller.begin_frame(2, 80, true);
    expect_true(plan.motion_prediction_confident && plan.detector_request,
                "near-detector fixture has a confident detector search");
    if (!plan.detector_request) return;
    if (frozen) controller.motion_freeze_since_ms_ = 40;
    DetectorBatch batch;
    batch.source_frame_id = plan.detector_request->frame_id;
    batch.source_timestamp_ms = plan.detector_request->timestamp_ms;
    batch.generation = plan.detector_request->generation;
    batch.candidates = {{BBox{105, 80, 20, 20}, 0.80F, 2}};
    if (frozen) batch.candidates.push_back(
        DetectorCandidate{BBox{150, 80, 20, 20}, 0.90F, 2});
    const auto result = controller.finish_frame(plan, {}, batch);
    expect_true(result.detector_candidate_diagnostics[0].queued &&
                    controller.recovery_candidates_.focused_detector_.has_value() == frozen &&
                    (!frozen || (result.detector_candidate_diagnostics[1].rejection ==
                                      DetectorCandidateRejection::kPositionRejected &&
                                  !result.detector_candidate_diagnostics[1].queued)) &&
                    !result.accepted && !result.observation_valid,
                "only frozen trusted motion focuses the sole near detector seed");
    if (frozen) {
      const auto next = controller.begin_frame(3, 120, false);
      expect_true(next.recovery_probe &&
                      next.recovery_probe->source == RecoveryCandidateSource::kDetector &&
                      next.hypothesis_source == HypothesisSource::kDetector,
                  "focused detector receives a tracker probe on the next frame");
      controller.abort_frame();
    }
  };
  inspect(true);
  inspect(false);
}

void test_confident_motion_gate_expires_without_authorizing_detector() {
  using namespace nanotrack;
  for (const int variant : {0,1,2}) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.recovery_confident_motion_gate_enabled = variant!=0;
    config.detector_interval_ms = 40;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    ResolvedControllerFixture controller(config);
    controller.initialize({100,80,20,20},0,0,{400,300},make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    const std::uint64_t request_frame = variant==2 ? 28 : 2;
    for (std::uint64_t f=2;f<request_frame;++f) reject_frame(controller,f,f*40);
    const auto plan=controller.begin_frame(request_frame,request_frame*40,true);
    expect_true(plan.detector_request && plan.motion_prediction_confident==(variant!=2),
                "fixture spans confident and expired motion search");
    if (!plan.detector_request) {controller.abort_frame();continue;}
    DetectorBatch batch;
    batch.source_frame_id=plan.detector_request->frame_id;
    batch.source_timestamp_ms=plan.detector_request->timestamp_ms;
    batch.generation=plan.detector_request->generation;
    batch.candidates={{{105,80,20,20},.8F,2},{{150,80,20,20},.95F,2}};
    const auto output=controller.finish_frame(plan,{},batch);
    const auto& distant=output.detector_candidate_diagnostics[1];
    expect_true((distant.rejection==DetectorCandidateRejection::kPositionRejected)==(variant==1),
                "far detector is held only while the opt-in motion prediction is confident");
    expect_true(!output.accepted && !output.reacquired && !output.observation_valid,
                "near detector never directly authorizes recovery");
    if (variant==1) {
      const auto next=controller.begin_frame(request_frame+1,(request_frame+1)*40,false);
      expect_true(next.recovery_probe && next.detector_candidate_region &&
                      next.detector_candidate_region->x==105,
                  "near candidate receives the next independent tracker verification");
      controller.abort_frame();
    }
  }
}

void test_clipped_boxes_pause_ordinary_template_learning() {
  using namespace nanotrack;
  const BBox edges[] = {{0,30,20,20},{40,0,20,20},{180,30,20,20},{40,100,20,20}};
  const BBox interiors[] = {{2,30,20,20},{40,2,20,20},{178,30,20,20},{40,98,20,20}};
  for (int side=0;side<4;++side) {
    ControllerConfig config;
    config.stable_frames_for_update = 1;
    config.recent_update_interval_ms = 1;
    ResolvedControllerFixture controller(config);
    controller.initialize(edges[side],0,0,{200,120},make_fixed_target_class(2,true));
    auto plan=controller.begin_frame(1,40,false);
    const auto clipped=controller.finish_frame(plan,
        {reliable_observation(plan,TemplateKind::kRecent,edges[side],1)},std::nullopt);
    expect_true(clipped.accepted && clipped.observation_valid &&
                    clipped.template_learning_paused_clipped &&
                    clipped.template_action==TemplateAction::kNone,
                "each image edge pauses learning without withdrawing valid tracking");

    ResolvedControllerFixture pending(config);
    pending.initialize(interiors[side],0,0,{200,120},make_fixed_target_class(2,true));
    plan=pending.begin_frame(1,40,false);
    const auto staged=pending.finish_frame(plan,
        {reliable_observation(plan,TemplateKind::kRecent,interiors[side],1)},std::nullopt);
    expect_true(staged.accepted && staged.template_action==TemplateAction::kStageRecent &&
                    !staged.template_learning_paused_clipped,
                "fully visible near-edge object can still stage an ordinary update");
    plan=pending.begin_frame(2,80,false);
    const auto boundary=pending.finish_frame(plan,
        {reliable_observation(plan,TemplateKind::kRecent,edges[side],2),
         reliable_observation(plan,TemplateKind::kStaged,edges[side],2)},std::nullopt);
    expect_true(boundary.accepted && boundary.template_learning_paused_clipped &&
                    boundary.template_action==TemplateAction::kRollbackRecent,
                "clipped validation rolls back ordinary probation while keeping tracking");
  }
}

void test_recovery_keeps_detector_support_geometry() {
  using namespace nanotrack;
  using Source=RecoveryCandidateSource;
  const BBox detector{983.062561F,432.180878F,35.247620F,40.860168F};
  const BBox motions[]={{985.543396F,439.342285F,30.040319F,29.920321F},
                       {985.395325F,438.854858F,30.040319F,29.920321F},
                       {985.655334F,437.215363F,30.040319F,29.920321F}};
  const BBox raws[]={{981.162109F,423.387878F,40.349854F,45.070038F},
                    {969.956421F,414.764526F,47.021545F,51.332825F},
                    {969.220764F,412.523315F,47.004639F,51.775970F}};
  for (int scenario=0;scenario<4;++scenario) {
    ControllerConfig cfg;
    cfg.motion_search_enabled=true;
    cfg.recovery_requires_detector_support=true;
    cfg.recovery_confirmation_required=3;
    cfg.detector_stale_ms=150;
    cfg.search_reacquisition_min_age_ms=0;
    ResolvedControllerFixture c(cfg);
    c.initialize(motions[0],0,0,{1920,1080},scenario==2 ?
        make_unknown_target_class(TargetClassReason::kNoMatch) : make_fixed_target_class(2,true));
    c.loss_start_ms_=0;
    auto& table=c.recovery_candidates_;
    table.expire(167,5567,1);
    const auto key=table.observe(Source::kDetector,detector,.9F,5467,2);
    std::optional<LongTermController::EvaluatedObservation> confirmed;
    ControllerOutput out;
    for (unsigned i=0;i<3;++i) {
      const auto f=168+i;table.expire(f,5600+i*33,1);
      SearchPlan plan;plan.frame_id=f;plan.timestamp_ms=5600+i*33;
      plan.predicted_bbox=i==0?detector:raws[i-1];
      plan.motion_predicted_bbox=motions[i];plan.recovery_probe=key;
      if (scenario==3) {
        plan.motion_predicted_bbox.x+=8.F*i;
        plan.predicted_bbox=i==0?detector:raws[0];
        if(i>0) plan.predicted_bbox.x+=8.F*(i-1);
      }
      BBox raw=(scenario==1 && i==2)?BBox{979,426,42,46}:raws[i];
      if(scenario==3) { raw=raws[0];raw.x+=8.F*i; }
      const auto r=reliable_observation(plan,TemplateKind::kRecent,raw,f);
      const auto safe=reliable_observation(plan,TemplateKind::kSafe,raw,f);
      out=ControllerOutput{};
      confirmed=c.confirm_recovery_candidate(plan,c.evaluate(r,plan),c.evaluate(safe,plan),out);
      if (i<2) expect_true(!confirmed,"support geometry fixture retains ordinary multi-frame verification");
    }
    if (scenario==0) {
      expect_true(!confirmed && std::string(out.recovery_reason)=="RECOVERY_SUPPORT_CENTER_DISAGREEMENT",
                  "three coherent heads cannot borrow old detector support for inflated displaced recovery");
      expect_true(c.current_bbox_.x==motions[0].x && c.last_trusted_timestamp_ms_==0,
                  "rejected support drift cannot change trusted geometry or motion");
      expect_true(out.recovery_support_reference && out.recovery_support_frame==168,
                  "support diagnostic names the actual bound verification frame");
      if (out.recovery_support_reference)
        expect_near(out.recovery_support_reference->width,detector.width,.001F,
                    "support anchor preserves detector extent rather than inflated tracker extent");
      RuntimeFrameResult result;result.output=out;
      expect_true(make_tracking_log_row(result,"").note.find("RECOVERY_SUPPORT_REFERENCE(frame=168;bbox=")!=std::string::npos,
                  "recovery diagnostics retain the projected detector reference");
    } else {
      expect_true(confirmed.has_value(),"compatible center, independent motion translation and unknown path retain recovery");
    }
  }
}

void test_known_recovery_waits_for_usable_head_geometry_agreement() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.search_reacquisition_min_age_ms = 0;
  config.recovery_confirmation_required = 3;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  const BBox target{80,60,20,20};
  const BBox different{92,60,20,20};
  for (int scenario=0; scenario<4; ++scenario) {
    ResolvedControllerFixture controller(config);
    controller.initialize(target,0,0,{400,300}, scenario==3 ?
        make_unknown_target_class(TargetClassReason::kNoMatch) : make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    ControllerOutput output;
    for (std::uint64_t f=2; f<=4; ++f) {
      const auto plan=controller.begin_frame(f,f*40,false);
      std::vector<TrackerObservation> observations{
          reliable_observation(plan,TemplateKind::kRecent,target,f)};
      if (f==4) {
        auto safe=reliable_observation(plan,TemplateKind::kSafe,
            scenario==1 ? target : different,f);
        safe.metrics.peak_margin=scenario==2 ? 0.0F : .06F;
        observations.push_back(safe);
      }
      output=controller.finish_frame(plan,observations,std::nullopt);
    }
    if (scenario==0) {
      expect_true(!output.accepted && output.template_action==TemplateAction::kNone &&
                      output.recovery_confirmation_hits==3,
                  "three single-head hits cannot ignore current usable conflicting geometry");
      const auto plan=controller.begin_frame(5,200,false);
      output=controller.finish_frame(plan,
          {reliable_observation(plan,TemplateKind::kRecent,target,5),
           reliable_observation(plan,TemplateKind::kSafe,target,5)},std::nullopt);
      expect_true(output.reacquired && output.accepted,
                  "fresh agreeing heads recover without a persistent conflict latch");
    } else {
      expect_true(output.reacquired && output.accepted,
                  "aligned weak evidence, rejected alternative, and unknown paths keep existing gates");
    }
  }
}

void test_recovery_probation_cannot_learn_persistent_head_disagreement() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.search_reacquisition_min_age_ms = 0;
  config.recovery_confirmation_required = 2;
  config.stable_frames_for_update = 1000;
  config.recent_probation_frames = 2;
  const BBox original{80,60,20,20};
  const BBox displaced{95,60,20,20};
  for (int scenario = 0; scenario < 3; ++scenario) {
    ResolvedControllerFixture controller(config);
    controller.initialize(original,0,0,{400,300});
    reject_frame(controller,1,40);
    ControllerOutput output;
    for (std::uint64_t f : {2U,3U}) {
      auto plan=controller.begin_frame(f,f*40,false);
      output=controller.finish_frame(plan,
          {reliable_observation(plan,TemplateKind::kRecent,original,f)},std::nullopt);
    }
    expect_true(output.reacquired && output.template_action==TemplateAction::kStageRecent,
                "divergent recovery fixture first confirms and stages a target");
    for (std::uint64_t f=4;f<=12;++f) {
      auto plan=controller.begin_frame(f,f*40,false);
      plan.suspected_detector_guard = scenario==0;
      auto recent = reliable_observation(plan,TemplateKind::kRecent,
          scenario==1 && f>=5 ? original : displaced,f);
      if (scenario==2) recent.metrics.psr=config.weak_psr;
      output=controller.finish_frame(plan,
          {recent,reliable_observation(plan,TemplateKind::kStaged,original,f)},std::nullopt);
      if (scenario==0 || (scenario==1 && f==4)) {
        expect_true(!output.accepted && !output.trusted_for_state_update &&
                        controller.last_trusted_timestamp_ms_==
                            (output.template_action==TemplateAction::kRollbackRecent ? 0 : 120),
                    "conflicting reliable Recent cannot let staged learn provisional identity");
      }
      if (scenario==0 && f==12) {
        expect_true(output.tracking_phase==TrackingPhase::kSearching &&
                        output.template_action==TemplateAction::kRollbackRecent,
                    "persistent recovery disagreement exhausts the existing uncertainty budget");
      }
      if (scenario==1 && f==6) {
        expect_true(output.accepted && output.template_action==TemplateAction::kCommitRecent,
                    "transient disagreement clears and two agreeing frames can commit");
        break;
      }
      if (scenario==2) {
        expect_true(output.accepted && output.selected_template==TemplateKind::kStaged,
                    "a weak old head alone cannot veto reliable recovered tracking");
        break;
      }
    }
  }
  ResolvedControllerFixture corroborated(config);
  corroborated.initialize(original,0,0,{400,300});
  reject_frame(corroborated,1,40);
  ControllerOutput supported;
  for (std::uint64_t f : {2U,3U}) {
    auto plan=corroborated.begin_frame(f,f*40,false);
    supported=corroborated.finish_frame(plan,
        {reliable_observation(plan,TemplateKind::kRecent,original,f)},std::nullopt);
  }
  expect_true(supported.reacquired &&
                  supported.template_action==TemplateAction::kStageRecent,
              "detector-corroborated probation fixture stages confirmed recovery");
  for (std::uint64_t f : {4U,5U,6U}) {
    auto plan=corroborated.begin_frame(f,f*40,false);
    plan.recovery_probation_detector_source_frame_id = f==6 ? 5U : 2U;
    auto old=weak_observation(plan,TemplateKind::kRecent,original,f);
    old.metrics.apce=12.0F;
    supported=corroborated.finish_frame(plan,
        {old,reliable_observation(plan,TemplateKind::kStaged,original,f)},std::nullopt);
    expect_true(supported.accepted &&
                    supported.selected_template==TemplateKind::kStaged &&
                    supported.recovery_probation_detector_support,
                "recovered staged head remains authoritative while old Recent is weak");
    if (f==5) {
      expect_true(supported.recovery_probation_detector_hits==1 &&
                      supported.template_action==TemplateAction::kNone,
                  "repeated use of one detector source cannot commit probation");
    }
  }
  expect_true(supported.recovery_probation_detector_hits==2 &&
                  supported.recovery_probation_detector_commit &&
                  supported.template_action==TemplateAction::kCommitRecent &&
                  std::string(supported.template_transition_reason)==
                      "DETECTOR_CORROBORATED_PROBATION",
              "two independent detector confirmations commit the accepted staged head");
}

void test_clipped_tracking_does_not_lower_response_reference() {
  using namespace nanotrack;
  const BBox edges[]={{0,30,20,20},{40,0,20,20},{180,30,20,20},{40,100,20,20}};
  const BBox interiors[]={{2,30,20,20},{40,2,20,20},{178,30,20,20},{40,98,20,20}};
  for (int side=0;side<4;++side) {
    ControllerConfig config;
    config.stable_frames_for_update=1000;
    ResolvedControllerFixture controller(config);
    controller.initialize(interiors[side],0,0,{200,120},make_fixed_target_class(2,true));
    const auto window=static_cast<std::uint64_t>(config.occlusion_reference_window);
    for (std::uint64_t f=1;f<=3*window;++f) {
      const bool clipped=f>window && f<=2*window;
      auto plan=controller.begin_frame(f,f*40,false);
      auto observation=reliable_observation(plan,TemplateKind::kRecent,
          clipped?edges[side]:interiors[side],f);
      if (f>window) {observation.metrics.psr=9.0F;observation.metrics.apce=11.0F;}
      const auto output=controller.finish_frame(plan,{observation},std::nullopt);
      expect_true(output.accepted && output.observation_valid,
                  "mild edge response change can keep tracking without teaching the baseline");
      expect_true(output.response_baseline_paused_clipped==clipped,
                  "baseline learning follows actual edge clipping on all four sides");
      if (f==2*window || f==3*window) {
        const auto baseline=controller.response_baseline_.evaluate(observation.metrics);
        expect_true(baseline.reference.has_value(),"clean pre-edge response reference is retained");
        if (baseline.reference) expect_near(baseline.reference->psr,
            f==2*window?10.0F:9.0F,1e-6F,
            "clipped responses preserve the reference; returning inside resumes adaptation");
      }
    }
  }
}

void test_corroborated_probe_scale_is_independent_of_candidate_origin() {
  using namespace nanotrack;
  for (int variant=0;variant<3;++variant) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.search_reacquisition_min_age_ms = 0;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    config.detector_search_scale = 1.5F;
    config.search_uncertain = 2.0F;
    config.search_local_initial = 2.0F;
    ResolvedControllerFixture controller(config);
    controller.initialize({100,80,20,20},0,0,{400,300},make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    const auto before = controller.begin_frame(2,80,false);
    const BBox candidate{105,80,20,20};
    if (variant==0) controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kDetector,candidate,.9F,80,2,false);
    controller.recovery_candidates_.observe(RecoveryCandidateSource::kRecent,candidate);
    controller.recovery_candidates_.observe(RecoveryCandidateSource::kSafe,candidate);
    if (variant!=0) controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kDetector,variant==1?candidate:BBox{150,80,20,20},.9F,80,2,false);
    controller.finish_frame(before,{},std::nullopt);
    const auto probe = controller.begin_frame(3,120,false);
    expect_true(probe.recovery_probe.has_value(), "origin fixture retains a live probe");
    expect_true(probe.predicted_bbox.x==candidate.x && probe.predicted_bbox.y==candidate.y,
                "crop geometry is identical for both candidate creation orders");
    expect_true(probe.search_scale==(variant==2?2.0F:1.5F) &&
                    probe.hypothesis_source==(variant==2?HypothesisSource::kMotion:HypothesisSource::kDetector),
                "fresh matching detector selects local scale regardless of candidate origin");
    expect_true(!probe.observation_valid && probe.control_source != ControlSource::kObservation,
                "crop scale does not grant observation authorization");
    controller.abort_frame();
  }
}

void test_unknown_assisted_search_rechecks_motion_center() {
  using namespace nanotrack;
  for (int variant = 0; variant < 4; ++variant) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.guarded_visual_tracking_enabled = variant != 1;
    config.unknown_response_grace_ms = variant == 2 ? 0 : 1500;
    config.local_recovery_ms = 1000;
    config.search_probe_interval_ms = 100;
    config.search_local_initial = 2;
    config.search_assisted = 4;
    ResolvedControllerFixture controller(config);
    controller.initialize({100, 80, 20, 20}, 0, 0, {400, 300}, variant == 3
        ? make_fixed_target_class(2, true) : make_unknown_target_class(TargetClassReason::kNoMatch));
    reject_frame(controller, 1, 40);
    for (int i = 1; i <= 18; ++i) {
      const auto plan = controller.begin_frame(i + 1, 40 + i * 100, false);
      if (i >= 10) {
        const bool revisit = variant == 0 && (i == 13 || i == 17);
        expect_true(plan.search_scale == (revisit ? 2.F : 4.F),
                    "only guarded unclassified losses revisit the smaller motion crop");
      }
      const auto output = controller.finish_frame(plan, {}, std::nullopt);
      expect_true(!output.accepted && !output.reacquired,
                  "a search scale change supplies no evidence of recovery");
    }
  }
}

void test_paired_tracker_probe_uses_local_crop_without_detector_authority() {
  using namespace nanotrack;
  for (int variant=0;variant<16;++variant) {
    ControllerConfig config;
    config.motion_search_enabled=true;
    config.guarded_visual_tracking_enabled = variant >= 12;
    config.unknown_response_grace_ms = variant == 15 ? 0 : 1500;
    config.search_reacquisition_min_age_ms=0;
    config.detector_target_mode=variant==2?DetectorTargetMode::kSubtarget:DetectorTargetMode::kFullObject;
    config.detector_search_scale=1.5F;
    config.search_uncertain=config.search_local_initial=2.0F;
    config.recovery_requires_detector_support=true;
    ResolvedControllerFixture controller(config);
    const BBox initial{variant==8?2.F:100.F,80,20,20};
    controller.initialize(initial,0,0,{400,300},(variant==1 || variant>=12)
        ?make_unknown_target_class(TargetClassReason::kNoMatch):make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    auto plan=controller.begin_frame(2,80,false);
    const BBox box{variant==8?0.F:(variant==5 || variant==13)?140.F:105.F,80,20,20};
    controller.recovery_candidates_.observe(RecoveryCandidateSource::kRecent,box,
        0.F,std::nullopt,std::nullopt,variant!=7);
    if (variant!=3) controller.recovery_candidates_.observe(RecoveryCandidateSource::kSafe,
        variant==4?BBox{115,80,20,20}:box);
    if (variant==9 || variant==14) controller.recovery_candidates_.mark_identity_conflict();
    if (variant==10) controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kDetector,{155,80,20,20},.9F,80,2,false);
    controller.finish_frame(plan,{},std::nullopt);
    const auto frame=variant==6?4U:3U;
    plan=controller.begin_frame(frame,variant==11?500:120,false);
    expect_true(plan.recovery_paired_tracker_probe==(variant==0 || variant==12),
                "paired tracker crop eligibility is explicit in the frame plan");
    expect_true((plan.search_scale==1.5F)==(variant==0),
                "only a unique adjacent verified pair near motion uses local tracker verification");
    expect_true((plan.search_scale==1.F)==(variant==12),
                "guarded unknown checks the unique near candidate at tracking scale");
    expect_true(!plan.observation_valid && plan.control_source!=ControlSource::kObservation,
                "local tracker crop is not an accepted observation");
    if (variant==0) {
      const auto key=plan.recovery_probe;
      expect_true(key && !controller.recovery_candidates_.find(*key)->has_detector_supported_hit(),
                  "paired crop must not invent detector support");
      const BBox grown{104,79,22,22};
      const auto output=controller.finish_frame(plan,
          {reliable_observation(plan,TemplateKind::kRecent,grown,3),
           reliable_observation(plan,TemplateKind::kSafe,grown,3)},std::nullopt);
      expect_true(!output.accepted && !output.reacquired && controller.last_trusted_timestamp_ms_==0,
                  "tracker-only local verification cannot authorize a known target without required detector evidence");
      plan=controller.begin_frame(4,160,false);
      expect_near(plan.predicted_bbox.width,20.F,1e-5F,
                  "paired tracker crop holds the first live verification extent");
      expect_near(plan.predicted_bbox.x+plan.predicted_bbox.width*.5F,115.F,1e-5F,
                  "held crop extent follows the last verified center independently");
      const auto third=controller.finish_frame(plan,
          {reliable_observation(plan,TemplateKind::kRecent,grown,4),
           reliable_observation(plan,TemplateKind::kSafe,grown,4)},std::nullopt);
      expect_true(!third.accepted && !third.reacquired && controller.last_trusted_timestamp_ms_==0,
                  "three paired tracker hits still need real detector support");
    } else controller.finish_frame(plan,{},std::nullopt);
  }
}

void test_supported_probe_keeps_local_crop_after_detector_expiry() {
  using namespace nanotrack;
  for (int variant=0;variant<4;++variant) {
    const bool supported=variant!=0;
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.search_reacquisition_min_age_ms = 0;
    config.detector_target_mode = variant==2 ? DetectorTargetMode::kSubtarget
                                           : DetectorTargetMode::kFullObject;
    config.recovery_motion_audit_enabled = variant==3;
    config.detector_search_scale = 1.5F;
    config.search_uncertain = config.search_local_initial = 2.0F;
    ResolvedControllerFixture controller(config);
    controller.initialize({100,80,20,20},0,0,{400,300},make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    auto plan=controller.begin_frame(2,80,false);
    const BBox candidate{variant==3?130.0F:105.0F,80,20,20};
    const auto key=controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kRecent,candidate);
    if (supported) controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kDetector,candidate,.9F,0,2,false);
    controller.recovery_candidates_.observe(RecoveryCandidateSource::kSafe,candidate);
    controller.finish_frame(plan,{},std::nullopt);

    plan=controller.begin_frame(3,160,false);
    const auto* retained=key?controller.recovery_candidates_.find(*key):nullptr;
    expect_true(retained && !retained->from(RecoveryCandidateSource::kDetector),
                "expired detector metadata is removed even while tracker hit is live");
    expect_true(plan.recovery_probe==key && plan.hypothesis_source==HypothesisSource::kMotion,
                "candidate identity survives without claiming a fresh detector hypothesis");
    expect_near(plan.search_scale,variant<=1?1.5F:2.0F,1e-6F,
                "supported or paired full-object verification stays local; subtarget and motion audit retain their scale");
    expect_true(plan.recovery_motion_audit==(variant==3),
                "explicit motion audit still inspects the motion hypothesis");
    expect_true(!plan.observation_valid && plan.control_source!=ControlSource::kObservation,
                "keeping the crop never authorizes an observation");
    const auto result=controller.finish_frame(plan,{},std::nullopt);
    expect_true(!result.accepted && !result.reacquired,
                "local crop cannot confirm a missing tracker observation");
    plan=controller.begin_frame(4,200,false);
    controller.finish_frame(plan,{},std::nullopt);
    plan=controller.begin_frame(5,240,false);
    expect_true(!plan.recovery_probe && plan.search_scale==2.0F,
                "expired tracker evidence restores ordinary motion search");
    controller.abort_frame();
  }
}

void test_recovery_probe_does_not_amplify_provisional_scale() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.search_reacquisition_min_age_ms = 0;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.recovery_requires_detector_support = true;
  config.recovery_confirmation_required = 3;
  ResolvedControllerFixture controller(config);
  const FrameSize frame{400, 300};
  const BBox committed{100, 80, 20, 20};
  controller.initialize(committed, 0, 0, frame, make_fixed_target_class(2, true));
  reject_frame(controller, 1, 40);
  auto plan = controller.begin_frame(2, 80, false);
  controller.recovery_candidates_.observe(
      RecoveryCandidateSource::kDetector, {105, 80, 20, 20}, .9F, 0, 2, false);
  controller.finish_frame(plan, {}, std::nullopt);
  ControllerOutput output;
  for (std::uint64_t id = 3; id <= 5; ++id) {
    plan = controller.begin_frame(id, id * 40, false);
    if (id == 5) {
      expect_near(plan.predicted_bbox.width, 22.0F, .001F,
                  "unconfirmed scale growth cannot enlarge the next verification crop repeatedly");
      expect_near(plan.predicted_bbox.x + .5F * plan.predicted_bbox.width, 117.0F, .001F,
                  "fixed verification extent still follows the latest candidate center");
      expect_true(!plan.observation_valid,
                  "retaining a crop extent does not publish a target observation");
    }
    const float size = 22.0F + 2.0F * static_cast<float>(id - 3);
    const float center_x = 115.0F + 2.0F * static_cast<float>(id - 3);
    const BBox observed{center_x - size / 2, 90.0F - size / 2, size, size};
    const auto recent = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, observed, id), committed, frame);
    const auto safe = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kSafe, observed, id), committed, frame);
    output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
    if (id < 5) expect_true(!output.accepted, "crop extent cannot bypass confirmation hits");
  }
  expect_true(output.accepted && output.reacquired,
              "three consistent fresh observations still authorize recovery");
  expect_near(output.tracking_bbox.width, 26.0F, .001F,
              "confirmed output can learn the observed size independently of the crop extent");
}

void test_supported_probe_keeps_verified_shape_after_detector_expiry() {
  using namespace nanotrack;
  for (int variant = 0; variant < 5; ++variant) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.search_reacquisition_min_age_ms = 0;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    config.recovery_requires_detector_support = true;
    config.recovery_confirmation_required = 3;
    ResolvedControllerFixture controller(config);
    const FrameSize frame{400, 300};
    const BBox committed{100, 80, 20, 20};
    const BBox observed{90, 70, 40, 40};
    controller.initialize(committed, 0, 0, frame, make_fixed_target_class(2, true));
    reject_frame(controller, 1, 40);
    auto plan = controller.begin_frame(2, 80, false);
    const auto key = controller.recovery_candidates_.observe(
        RecoveryCandidateSource::kDetector, observed, .9F, 0, 2, false);
    controller.finish_frame(plan, {}, std::nullopt);
    ControllerOutput output;
    for (std::uint64_t id = 3; id <= (variant == 4 ? 6U : 5U); ++id) {
      plan = controller.begin_frame(id, id * 40, false);
      if (variant == 4 && (id == 4 || id == 5)) {
        controller.finish_frame(plan, {}, std::nullopt);
        continue;
      }
      auto raw = observed;
      if (variant == 3 && id > 3) raw = {70, 50, 80, 80};
      auto recent = constrain_tracker_observation(
          reliable_observation(plan, TemplateKind::kRecent, raw, id), committed, frame);
      auto safe = constrain_tracker_observation(
          reliable_observation(plan, TemplateKind::kSafe,
              variant == 2 && id > 3 ? BBox{145, 70, 40, 40} : raw, id), committed, frame);
      if (variant == 1 && id == 3) {
        recent.metrics.raw_score = safe.metrics.raw_score = .1F;
      }
      output = controller.finish_frame(plan, {recent, safe}, std::nullopt);
      if (id == 3 && variant != 1) {
        expect_true(!output.accepted && output.recovery_confirmation_hits == 1,
                    "first detector-supported shape is provisional and counts once");
      }
      if (id == 4 && variant == 0) {
        const auto* candidate = key ? controller.recovery_candidates_.find(*key) : nullptr;
        expect_true(candidate && !candidate->from(RecoveryCandidateSource::kDetector),
                    "shape continuity does not keep expired detector metadata alive");
        expect_true(!output.accepted && output.recovery_confirmation_hits == 2 &&
                        output.recovery_supported_shape_continuity,
                    "second fresh pair preserves the same candidate and still waits");
        expect_true(candidate && candidate->detector_supported_hit_frame == 3,
                    "shape continuity does not renew the original detector support hit");
      }
    }
    expect_true((output.accepted && output.reacquired) == (variant == 0),
                "only the supported consistent pair completes the original three-hit window");
    if (variant == 4) expect_true(!output.recovery_supported_shape_continuity,
                                 "expired verification cannot retain the provisional shape reference");
    if (variant == 0) expect_near(output.tracking_bbox.width, observed.width, 1e-4F,
                                 "confirmed shape does not snap back to the old committed width");
  }
}

void test_tracker_pair_can_admit_off_motion_detector() {
  using namespace nanotrack;
  for (const bool enabled : {false, true}) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.search_reacquisition_min_age_ms = 0;
    config.recovery_confident_motion_gate_enabled = true;
    config.recovery_tracker_supported_detector_enabled = enabled;
    config.recovery_requires_detector_support = true;
    config.recovery_confirmation_required = 3;
    config.detector_interval_ms = 40;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    ResolvedControllerFixture controller(config);
    controller.initialize({100,80,20,20},0,0,{400,300},make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    const BBox visual{135,80,20,20};
    const auto visual_plan = controller.begin_frame(2,80,false);
    const auto visual_output = controller.finish_frame(visual_plan,
        {reliable_observation(visual_plan,TemplateKind::kRecent,visual,2),
         reliable_observation(visual_plan,TemplateKind::kSafe,visual,2)},std::nullopt);
    expect_true(!visual_output.accepted && visual_output.recovery_confirmation_hits == 1,
                "paired visual proposal awaits detector and temporal verification");
    const auto plan = controller.begin_frame(3,120,true);
    expect_true(plan.detector_request.has_value(), "paired visual fixture requests detection");
    if (!plan.detector_request) {controller.abort_frame();continue;}
    DetectorBatch batch;
    batch.source_frame_id=3;
    batch.source_timestamp_ms=120;
    batch.generation=plan.detector_request->generation;
    batch.candidates={{visual,.9F,2},{{135,80,20,20},.99F,1},{{170,80,20,20},.9F,2}};
    const auto output=controller.finish_frame(plan,{},batch);
    expect_true(output.detector_position_valid_count==static_cast<std::size_t>(enabled) &&
                    output.detector_tracker_supported_admissions==static_cast<std::size_t>(enabled),
                "paired tracker admits only matching detection when enabled");
    expect_true(output.detector_candidate_diagnostics[1].rejection ==
                    DetectorCandidateRejection::kClassMismatch &&
                output.detector_candidate_diagnostics[2].rejection ==
                    DetectorCandidateRejection::kPositionRejected,
                "tracker admission preserves class and unrelated motion rejection");
    expect_true(!output.accepted && !output.reacquired && !output.observation_valid,
                "tracker-supported detector admission alone never authorizes control");
    if (enabled) {
      ControllerOutput recovered;
      for (std::uint64_t frame=4;frame<=6;++frame) {
        const auto next=controller.begin_frame(frame,frame*40,true);
        std::optional<DetectorBatch> refresh;
        if (next.detector_request) {
          refresh = DetectorBatch{};
          refresh->source_frame_id = frame;
          refresh->source_timestamp_ms = frame*40;
          refresh->generation = next.detector_request->generation;
          refresh->candidates = {{visual,.9F,2}};
        }
        recovered=controller.finish_frame(next,
            {reliable_observation(next,TemplateKind::kRecent,visual,frame),
             reliable_observation(next,TemplateKind::kSafe,visual,frame)},refresh);
        if (recovered.reacquired) break;
      }
      expect_true(recovered.reacquired && recovered.accepted,
                  "fresh tracker verification can complete off-motion recovery");
    }
  }
}

void test_motion_gate_grows_without_authorizing_recovery() {
  using namespace nanotrack;
  const auto check = [](bool enabled, std::int64_t age, float distance,
                        bool admitted, std::int64_t search_start = 40) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.recovery_confident_motion_gate_enabled = true;
    config.recovery_motion_gate_growth_enabled = enabled;
    config.motion_search_confidence_ms = 2500;
    config.detector_interval_ms = 40;
    config.detector_target_mode = DetectorTargetMode::kFullObject;
    ResolvedControllerFixture controller(config);
    controller.initialize({100,80,20,20},0,0,{400,300},make_fixed_target_class(2,true));
    reject_frame(controller,1,search_start);
    const auto plan=controller.begin_frame(2,search_start+age,true);
    expect_true(plan.detector_request.has_value() && plan.motion_search_age_ms==age,
                "growing-gate fixture retains actual elapsed search time");
    if (!plan.detector_request) {controller.abort_frame();return;}
    DetectorBatch batch;
    batch.source_frame_id=2;
    batch.source_timestamp_ms=search_start+age;
    batch.generation=plan.detector_request->generation;
    batch.candidates={{{100+distance*std::hypot(20.0F,20.0F),80,20,20},.9F,2}};
    const auto output=controller.finish_frame(plan,{},batch);
    expect_true(output.detector_position_valid_count==static_cast<std::size_t>(admitted),
                "motion candidate radius follows elapsed confidence age, enable="+
                std::to_string(enabled)+" age="+std::to_string(age)+
                " distance="+std::to_string(distance));
    expect_true(!output.accepted && !output.reacquired && !output.observation_valid,
                "a growing search radius never grants detector-only acceptance");
  };
  check(false,700,.62F,false);
  check(true,40,.62F,false);
  check(true,433,.75F,false);
  check(true,433,.55F,true);
  check(true,700,.62F,true);
  check(true,2400,.95F,true);
  check(true,2400,1.01F,false);
  check(true,2600,1.01F,true);
  check(false,40,.62F,false,800);
  check(true,40,.62F,true,800);
  check(true,40,1.01F,true,2600);
}

void test_verified_recovery_blends_fresh_detector_center() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_target_mode = DetectorTargetMode::kFullObject;
  config.recovery_requires_detector_support = true;
  config.recovery_confirmation_required = 2;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  ResolvedControllerFixture controller(config);
  controller.initialize({40, 30, 20, 20}, 0, 0, {240, 160});
  reject_frame(controller, 1, 40);
  ControllerOutput output;
  for (std::uint64_t frame : {2U, 3U}) {
    const auto plan = controller.begin_frame(frame, frame * 40, false);
    if (frame == 2) {
      const auto detector_key = controller.recovery_candidates_.observe(
          RecoveryCandidateSource::kDetector, {125, 90, 20, 20}, 0.9F,
          plan.timestamp_ms, 2, false, 0.0F);
      expect_true(detector_key.has_value(), "fresh full-object detector seeds recovery");
    }
    const BBox tracked{130, 90, 20, 20};
    output = controller.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, tracked, frame),
         reliable_observation(plan, TemplateKind::kSafe, tracked, frame)},
        std::nullopt);
    if (frame == 2) {
      expect_true(!output.accepted && !output.reacquired &&
                      !output.recovery_detector_center_fused,
                  "one detector-supported tracker hit cannot authorize control");
    }
  }
  expect_true(output.accepted && output.reacquired &&
                  output.recovery_detector_center_fused &&
                  output.selected_observation_bbox.has_value(),
              "detector center is used only after tracker-verified recovery");
  if (output.accepted && output.selected_observation_bbox) {
    expect_near(output.selected_observation_bbox->x, 130.0F, 0.01F,
                "raw NanoTrack observation stays traceable");
    expect_near(output.tracking_bbox.x, 127.5F, 0.01F,
                "accepted center is the midpoint of tracker and detector");
    expect_near(output.control_bbox.x, output.tracking_bbox.x, 0.01F,
                "verified blended center is the control box center");
  }

  ResolvedControllerFixture near(config);
  near.initialize({40, 30, 20, 20}, 0, 0, {240, 160});
  reject_frame(near, 1, 40);
  for (std::uint64_t frame : {2U, 3U}) {
    const auto plan = near.begin_frame(frame, frame * 40, false);
    if (frame == 2) {
      near.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
                                        {125, 90, 20, 20}, 0.9F,
                                        plan.timestamp_ms, 2, false, 0.0F);
    }
    const BBox tracked{128, 90, 20, 20};
    output = near.finish_frame(plan,
        {reliable_observation(plan, TemplateKind::kRecent, tracked, frame),
         reliable_observation(plan, TemplateKind::kSafe, tracked, frame)},
        std::nullopt);
  }
  expect_true(output.accepted && output.reacquired &&
                  !output.recovery_detector_center_fused,
              "small detector-tracker center difference keeps NanoTrack output");
  if (output.accepted) {
    expect_near(output.tracking_bbox.x, 128.0F, 0.01F,
                "deadband leaves accepted tracker center unchanged");
  }
}

void test_verified_support_center_survives_detector_metadata_expiry() {
  using namespace nanotrack;
  for (int variant=0; variant<10; ++variant) {
    ControllerConfig config;
    config.motion_search_enabled=true;
    config.search_reacquisition_min_age_ms=0;
    config.detector_target_mode=variant==2 ? DetectorTargetMode::kSubtarget
                                         : DetectorTargetMode::kFullObject;
    config.recovery_requires_detector_support=true;
    config.recovery_confirmation_required=3;
    config.detector_stale_ms=150;
    config.max_center_distance=10.F;
    config.max_area_log_change=10.F;
    config.max_aspect_log_change=10.F;
    ResolvedControllerFixture controller(config);
    const BBox detection{variant==8?0.F:100.F,100,40,40};
    controller.initialize(detection,0,0,{400,300},variant==1
        ?make_unknown_target_class(TargetClassReason::kNoMatch):make_fixed_target_class(2,true));
    reject_frame(controller,1,40);
    ControllerOutput output;
    BBox final_box{};
    for (std::uint64_t f=2; f<=4; ++f) {
      auto plan=controller.begin_frame(f,f==2?80:f==3?160:variant==9?500:200,false);
      if (f==2 && variant!=3) controller.recovery_candidates_.observe(
          RecoveryCandidateSource::kDetector,detection,.9F,0,2,false);
      if (f==4 && variant==4) plan.motion_predicted_bbox.y+=8.F;
      BBox measured=f==2?detection:f==3?BBox{98.75F,92,42.5F,42.5F}:
          BBox{97.5F,variant==4?92.F:variant==5?95.5F:84.F,45,45};
      if (variant==8) measured.x=0;
      final_box=measured;
      if (f==4 && variant==6) {
        controller.recovery_candidates_.mark_identity_conflict();
      }
      auto safe=reliable_observation(plan,TemplateKind::kSafe,measured,f);
      if (f==4 && variant==7) safe.bbox.x+=30.F;
      output=controller.finish_frame(plan,
          {reliable_observation(plan,TemplateKind::kRecent,measured,f),safe},std::nullopt);
      if (f<4) expect_true(!output.accepted && !output.recovery_detector_center_fused,
                           "detector support cannot bypass the original three-hit recovery gate");
      if (f==3 && variant==0) {
        const auto* candidate=controller.recovery_candidates_.select_probe();
        expect_true(candidate && !candidate->from(RecoveryCandidateSource::kDetector) &&
                        candidate->has_detector_supported_hit(),
                    "fixture retains verified support after detector metadata expires");
      }
    }
    const bool fused=variant==0 || variant==4;
    expect_true(output.recovery_detector_center_fused==fused,
                "only a confirmed known full object uses the live bounded support center");
    if (fused) {
      expect_true(output.accepted && output.reacquired && output.recovery_support_reference &&
                      output.selected_observation_bbox,
                  "support-center correction follows recovery authorization and preserves the raw box");
      expect_near(output.tracking_bbox.y+.5F*output.tracking_bbox.height,
                  variant==4?121.25F:113.25F,.001F,
                  "bounded support corrects the high center with independent motion translation");
      expect_near(output.tracking_bbox.width,final_box.width,.001F,
                  "center fusion does not replace tracker dimensions");
      expect_near(output.control_bbox.y,output.tracking_bbox.y,.001F,
                  "control and tracking use the same verified corrected center");
    }
    if (variant==3 || variant==6 || variant==7 || variant==9)
      expect_true(!output.accepted && !output.reacquired,
                  "missing support or conflicting heads cannot be rescued by center fusion");
  }
}

void test_unknown_response_grace() {
  using namespace nanotrack;
  ControllerConfig config;
  config.unknown_response_grace_ms = 800;
  config.suspicion_clear_ms = 100;
  config.motion_max_dt_ms = 200;
  config.stable_frames_for_update = 50;
  const BBox initial{100, 80, 30, 30};
  const BBox moved{103, 80, 30, 30};
  const ResponseMetrics multi_drop{0.802246F, 0.80F, 2.650636F, 6.066662F, 0.036895F};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const auto run = [&](ResolvedControllerFixture& controller, std::uint64_t id,
                       std::int64_t timestamp, const ResponseMetrics& metrics) {
    auto plan = controller.begin_frame(id, timestamp, false);
    auto obs = reliable_observation(plan, TemplateKind::kRecent, moved, id);
    obs.metrics = metrics;
    return controller.finish_frame(plan, {obs}, std::nullopt);
  };

  ResolvedControllerFixture holds(config);
  holds.initialize(initial, 0, 0, {400, 300}, unknown);
  const auto first = run(holds, 1, 40, multi_drop);
  expect_true(first.tracking_phase == TrackingPhase::kSuspected &&
                  first.unknown_grace_active && !first.accepted &&
                  first.observation_present && !first.trusted_for_state_update &&
                  first.tracking_bbox.x == moved.x &&
                  holds.current_bbox().x == initial.x,
              "26730 multi-metric event is temporary UNKNOWN evidence, not trusted state");
  auto next = holds.begin_frame(2, 80, false);
  expect_near(next.predicted_bbox.x, moved.x, 0.01F,
              "UNKNOWN grace moves the next crop center at trusted size");
  expect_near(next.predicted_bbox.width, initial.width, 0.01F,
              "UNKNOWN grace preserves last trusted crop size");
  auto obs = reliable_observation(next, TemplateKind::kRecent, moved, 2);
  obs.metrics = multi_drop;
  holds.finish_frame(next, {obs}, std::nullopt);
  for (std::uint64_t id = 3; id <= 21; ++id) {
    const auto out = run(holds, id, static_cast<std::int64_t>(id * 40), multi_drop);
    if (id < 21) {
      expect_true(out.unknown_grace_active && !out.accepted,
                  "UNKNOWN grace persists until 800 ms from first decline");
    } else {
      expect_true(out.tracking_phase == TrackingPhase::kSearching &&
                      std::string(out.unknown_grace_exit_reason) == "TIMEOUT",
                  "UNKNOWN grace expires at 800 ms");
    }
  }

  ResolvedControllerFixture recovers(config);
  recovers.initialize(initial, 0, 0, {400, 300}, unknown);
  run(recovers, 1, 40, multi_drop);
  const ResponseMetrics healthy{0.98F, 0.96F, 10.0F, 12.0F, 0.20F};
  expect_true(run(recovers, 2, 80, healthy).unknown_grace_active,
              "one reliable response cannot clear grace");
  run(recovers, 3, 120, multi_drop);
  expect_true(run(recovers, 4, 160, healthy).unknown_grace_active &&
                  run(recovers, 5, 200, healthy).unknown_grace_active,
              "intermittent reliable response does not renew or clear the budget");
  const auto recovered = run(recovers, 6, 280, healthy);
  expect_true(recovered.accepted && !recovered.reacquired &&
                  std::string(recovered.unknown_grace_exit_reason) == "RECOVERED",
              "100 ms continuous reliable evidence restores ordinary tracking");

  ResolvedControllerFixture intermittent(config);
  intermittent.initialize(initial, 0, 0, {400, 300}, unknown);
  run(intermittent, 1, 40, multi_drop);
  for (std::uint64_t id = 2; id <= 21; ++id) {
    const auto metrics = id % 3 == 0 ? healthy : multi_drop;
    const auto out = run(intermittent, id, static_cast<std::int64_t>(id * 40), metrics);
    if (id == 21) {
      expect_true(out.tracking_phase == TrackingPhase::kSearching &&
                      std::string(out.unknown_grace_exit_reason) == "TIMEOUT",
                  "isolated reliable frames cannot renew the original 800 ms deadline");
    }
  }

  ResolvedControllerFixture floor(config);
  floor.initialize(initial, 0, 0, {400, 300}, unknown);
  run(floor, 1, 40, multi_drop);
  auto low = multi_drop;
  low.raw_score = 0.54F;
  expect_true(std::string(run(floor, 2, 80, low).unknown_grace_exit_reason) ==
                  "SCORE_FLOOR",
              "raw score below weak_score exits grace");
  ResolvedControllerFixture gap(config);
  gap.initialize(initial, 0, 0, {400, 300}, unknown);
  run(gap, 1, 40, multi_drop);
  const auto interrupted = run(gap, 2, 250, multi_drop);
  expect_true(interrupted.tracking_phase == TrackingPhase::kSearching &&
                  std::string(interrupted.unknown_grace_exit_reason) == "INPUT_GAP",
              "input gap above motion_max_dt_ms exits grace");

  ResolvedControllerFixture missing(config);
  missing.initialize(initial, 0, 0, {400, 300}, unknown);
  run(missing, 1, 40, multi_drop);
  auto missing_plan = missing.begin_frame(2, 80, false);
  const auto absent = missing.finish_frame(missing_plan, {}, std::nullopt);
  expect_true(absent.tracking_phase == TrackingPhase::kSearching &&
                  std::string(absent.unknown_grace_exit_reason) == "NO_OBSERVATION",
              "missing observation exits grace");
  missing.initialize(initial, 3, 120, {400, 300}, unknown);
  expect_true(!missing.unknown_grace_since_ms_ && !missing.unknown_grace_bbox_,
              "a new click clears provisional state");

  ResolvedControllerFixture geometry(config);
  geometry.initialize(initial, 0, 0, {400, 300}, unknown);
  run(geometry, 1, 40, multi_drop);
  auto far_plan = geometry.begin_frame(2, 80, false);
  auto far = reliable_observation(far_plan, TemplateKind::kRecent,
                                  {350, 250, 30, 30}, 2);
  far.metrics = multi_drop;
  const auto invalid = geometry.finish_frame(far_plan, {far}, std::nullopt);
  expect_true(invalid.tracking_phase == TrackingPhase::kSearching &&
                  std::string(invalid.unknown_grace_exit_reason) == "GEOMETRY",
              "position geometry failure exits grace");

  ResolvedControllerFixture single(config);
  single.initialize(initial, 0, 0, {400, 300}, unknown);
  auto one_drop = healthy;
  one_drop.psr = 3.8F;
  expect_true(run(single, 1, 40, one_drop).unknown_grace_active,
              "one response-quality drop enters UNKNOWN grace");
  auto retry = single.begin_frame(2, 80, false);
  const auto saved_grace_start = single.unknown_grace_since_ms_;
  const auto saved_temporary = single.unknown_grace_bbox_;
  single.abort_frame();
  expect_true(single.unknown_grace_since_ms_ == saved_grace_start &&
                  single.unknown_grace_bbox_.has_value() &&
                  saved_temporary.has_value() &&
                  single.unknown_grace_bbox_->x == saved_temporary->x,
              "aborted frame restores the prior provisional state without adding a sample");
  retry = single.begin_frame(2, 80, false);
  auto shrunk = reliable_observation(retry, TemplateKind::kRecent,
                                     {103, 80, 1, 1}, 2);
  shrunk.metrics = multi_drop;
  const auto collapsed = single.finish_frame(retry, {shrunk}, std::nullopt);
  expect_true(collapsed.tracking_phase == TrackingPhase::kSearching &&
                  std::string(collapsed.unknown_grace_exit_reason) == "GEOMETRY",
              "abnormal shrink exits grace");

  for (const auto& state : {make_fixed_target_class(2, true), unknown}) {
    ControllerConfig baseline = config;
    baseline.unknown_response_grace_ms = 0;
    ResolvedControllerFixture old_policy(baseline);
    old_policy.initialize(initial, 0, 0, {400, 300}, state);
    const auto old = run(old_policy, 1, 40, multi_drop);
    expect_true(old.tracking_phase == TrackingPhase::kSearching &&
                    !old.unknown_grace_active,
                "disabled grace preserves old immediate-search behavior");
  }
  ResolvedControllerFixture known(config);
  known.initialize(initial, 0, 0, {400, 300}, make_fixed_target_class(2, true));
  expect_true(run(known, 1, 40, multi_drop).tracking_phase == TrackingPhase::kSearching,
              "known target retains old response-quality policy");
}

void test_unknown_grace_independent_recovery_timing() {
  using namespace nanotrack;
  ControllerConfig config;
  config.unknown_response_grace_ms = 1200;
  config.unknown_response_recovery_ms = 60;
  config.suspicion_clear_ms = 100;
  config.stable_frames_for_update = 50;
  const BBox target{100, 80, 30, 30};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const ResponseMetrics weak{0.80F, 0.78F, 3.0F, 6.0F, 0.03F};
  const ResponseMetrics strong{0.98F, 0.96F, 10.0F, 12.0F, 0.20F};
  const auto step = [&](ResolvedControllerFixture& controller, std::uint64_t id,
                        std::int64_t timestamp, const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(id, timestamp, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent, target, id);
    observation.metrics = metrics;
    return controller.finish_frame(plan, {observation}, std::nullopt);
  };

  ResolvedControllerFixture recovered(config);
  recovered.initialize(target, 0, 0, {400, 300}, unknown);
  expect_true(step(recovered, 1, 40, weak).unknown_grace_active,
              "UNKNOWN quality dip enters the 1200 ms grace");
  expect_true(step(recovered, 2, 70, strong).unknown_grace_active &&
                  step(recovered, 3, 100, strong).unknown_grace_active,
              "30 ms of continuous reliable response cannot clear 60 ms grace recovery");
  const auto restored = step(recovered, 4, 130, strong);
  expect_true(restored.accepted && !restored.unknown_grace_active &&
                  std::string(restored.unknown_grace_exit_reason) == "RECOVERED",
              "60 ms of continuous reliable response clears UNKNOWN grace without changing general suspicion timing");

  ResolvedControllerFixture expires(config);
  expires.initialize(target, 0, 0, {400, 300}, unknown);
  for (std::uint64_t id = 1; id <= 31; ++id) {
    const auto out = step(expires, id, static_cast<std::int64_t>(id * 40),
                          id % 3 == 0 ? strong : weak);
    if (id < 31) {
      expect_true(out.unknown_grace_active,
                  "intermittent reliable frames do not renew the 1200 ms deadline");
    } else {
      expect_true(out.tracking_phase == TrackingPhase::kSearching &&
                      std::string(out.unknown_grace_exit_reason) == "TIMEOUT" &&
                      out.unknown_grace_age_ms == 1200,
                  "UNKNOWN grace expires at 1200 ms without a 60 ms recovery run");
    }
  }
}

void test_unknown_ordinary_probation_grace_and_search_anchor() {
  using namespace nanotrack;
  ControllerConfig config;
  config.unknown_response_grace_ms = 800;
  config.stable_frames_for_update = 1;
  config.recent_update_interval_ms = 1;
  config.motion_search_enabled = true;
  const FrameSize frame{3840, 2160};
  const BBox trusted{1898, 1076, 119, 129};
  const BBox recent_box{1898, 1076, 119, 129};
  const BBox staged_box{1908, 1080, 119, 129};
  // The committed head's metrics reproduce the decisive 31458 response dip.
  const ResponseMetrics dipped{0.997704F, 0.99F, 6.005731F,
                               16.639647F, 0.036033F};
  const auto run_trial = [&](const ControllerConfig& policy,
                             const TargetClassState& target,
                             ResponseMetrics recent_metrics,
                             BBox recent_position,
                             BBox staged_position) {
    ResolvedControllerFixture controller(policy);
    controller.initialize(trusted, 0, 0, frame, target);
    auto plan = controller.begin_frame(1, 40, false);
    auto staged_request = controller.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kRecent, trusted)},
        std::nullopt);
    expect_true(staged_request.template_action == TemplateAction::kStageRecent &&
                    controller.recent_probation_,
                "ordinary trial fixture stages a real template transaction");
    plan = controller.begin_frame(2, 80, false);
    auto recent = reliable_observation(plan, TemplateKind::kRecent,
                                       recent_position, 2);
    recent.metrics = recent_metrics;
    const auto output = controller.finish_frame(
        plan, {recent, reliable_observation(plan, TemplateKind::kStaged,
                                            staged_position, 2)},
        std::nullopt);
    return std::make_tuple(output, controller.current_bbox());
  };

  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  auto [held, held_trusted] = run_trial(config, unknown, dipped,
                                       recent_box, staged_box);
  expect_true(held.tracking_phase == TrackingPhase::kSuspected &&
                  held.unknown_grace_active && !held.accepted &&
                  held.template_action == TemplateAction::kRollbackRecent &&
                  held.tracking_bbox.x == recent_box.x &&
                  held_trusted.x == trusted.x,
              "31458 ordinary trial keeps agreeing UNKNOWN observation temporarily and rolls back staged");

  auto low_score = dipped;
  low_score.raw_score = 0.54F;
  const auto [floor, floor_trusted] = run_trial(config, unknown, low_score,
                                               recent_box, staged_box);
  expect_true(floor.tracking_phase == TrackingPhase::kSearching &&
                  std::string(floor.unknown_grace_exit_reason) == "SCORE_FLOOR",
              "ordinary trial still enforces raw-score floor");
  const auto [conflict, conflict_trusted] = run_trial(
      config, unknown, dipped, recent_box, BBox{2300, 1076, 119, 129});
  expect_true(conflict.tracking_phase == TrackingPhase::kSearching &&
                  !conflict.unknown_grace_active,
              "ordinary trial position conflict cannot enter grace");
  const auto [geometry, geometry_trusted] = run_trial(
      config, unknown, dipped, BBox{2400, 1076, 119, 129},
      BBox{2405, 1080, 119, 129});
  expect_true(geometry.tracking_phase == TrackingPhase::kSearching &&
                  !geometry.unknown_grace_active,
              "ordinary trial still enforces motion-relative geometry");
  const auto [known, known_trusted] = run_trial(
      config, make_fixed_target_class(2, true), dipped, recent_box, staged_box);
  expect_true(known.tracking_phase == TrackingPhase::kSearching,
              "known target retains ordinary trial behavior");
  ControllerConfig disabled = config;
  disabled.unknown_response_grace_ms = 0;
  const auto [off, off_trusted] = run_trial(disabled, unknown, dipped,
                                           recent_box, staged_box);
  expect_true(off.tracking_phase == TrackingPhase::kSearching,
              "disabled UNKNOWN grace retains ordinary trial behavior");

  ResolvedControllerFixture reanchor(config);
  reanchor.initialize(trusted, 0, 0, frame, unknown);
  reanchor.motion_.initialize(BBox{2642, 1269, 119, 129}, 0,
                              frame.width, frame.height);
  const auto lost = reject_frame(reanchor, 1, 40);
  expect_true(lost.tracking_phase == TrackingPhase::kSearching &&
                  std::string(lost.motion_gate_reason) ==
                      "SEARCH_REANCHORED_LAST_TRUSTED",
              "stale UNKNOWN motion estimate is reanchored at search entry");
  expect_near(lost.tracking_bbox.x, trusted.x, 0.01F,
              "first search output uses last trusted position");
  const auto next = reanchor.begin_frame(2, 80, false);
  expect_near(next.predicted_bbox.x, trusted.x, 0.01F,
              "next search crop remains at last trusted position");
  reanchor.abort_frame();
}

void test_unknown_stable_response_recovery() {
  using namespace nanotrack;
  ControllerConfig config;
  config.unknown_response_grace_ms = 1500;
  config.unknown_response_recovery_ms = 60;
  config.unknown_response_stable_recovery_ms = 120;
  config.unknown_search_seed_min_ms = 120;
  config.stable_frames_for_update = 50;
  config.reliable_psr = 4.2F;
  config.weak_psr = 4.0F;
  config.reliable_peak_margin = 0.04F;
  config.weak_peak_margin = 0.02F;
  const BBox target{100, 80, 30, 30};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const ResponseMetrics weak_margin{0.95F, 0.94F, 5.4F, 15.0F, 0.03F};
  const ResponseMetrics clean_margin{0.95F, 0.94F, 5.4F, 15.0F, 0.09F};
  const ResponseMetrics relative_dip{0.95F, 0.94F, 5.4F, 15.0F, 0.06F};
  const ResponseMetrics sequence[] = {
      weak_margin, clean_margin, weak_margin, relative_dip, clean_margin};
  const auto seed_reference = [&](ResolvedControllerFixture& controller) {
    for (int i = 0; i < config.occlusion_reference_window; ++i) {
      controller.response_baseline_.observe_trusted(
          {0.95F, 0.94F, 5.7F, 16.0F, 0.10F});
    }
  };
  const auto step = [&](ResolvedControllerFixture& controller, int id,
                        const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent,
                                            target, id);
    observation.metrics = metrics;
    return controller.finish_frame(plan, {observation}, std::nullopt);
  };

  ResolvedControllerFixture candidate(config);
  candidate.initialize(target, 0, 0, {400, 300}, unknown);
  seed_reference(candidate);
  for (int id = 1; id < 5; ++id) {
    const auto out = step(candidate, id, sequence[id - 1]);
    expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                    !out.accepted && out.unknown_grace_active,
                "an isolated clean peak cannot prematurely end UNKNOWN grace");
  }
  const auto recovered = step(candidate, 5, sequence[4]);
  expect_true(recovered.accepted && !recovered.reacquired &&
                  std::string(recovered.unknown_grace_exit_reason) ==
                      "RECOVERED_STABLE_RESPONSE" &&
                  recovered.unknown_grace_stable_ms == 160 &&
                  recovered.unknown_grace_peak_clean_frames == 2,
              "two clean peaks plus stable geometry recover despite intermittent margin dips");

  ControllerConfig previous = config;
  previous.unknown_response_stable_recovery_ms = 0;
  previous.unknown_search_seed_min_ms = 0;
  ResolvedControllerFixture baseline(previous);
  baseline.initialize(target, 0, 0, {400, 300}, unknown);
  seed_reference(baseline);
  for (int id = 1; id <= 5; ++id) {
    const auto out = step(baseline, id, sequence[id - 1]);
    if (id == 5) {
      expect_true(out.unknown_grace_active && !out.accepted,
                  "turning off both fixes preserves the old recovery behavior");
    }
  }

  ResolvedControllerFixture disagreement(config);
  disagreement.initialize(target, 0, 0, {400, 300}, unknown);
  seed_reference(disagreement);
  for (int id = 1; id < 5; ++id) {
    step(disagreement, id, sequence[id - 1]);
  }
  const auto conflict_plan = disagreement.begin_frame(5, 200, false);
  auto recent = reliable_observation(conflict_plan, TemplateKind::kRecent,
                                     target, 5);
  recent.metrics = clean_margin;
  auto safe = reliable_observation(conflict_plan, TemplateKind::kSafe,
                                   {120, 80, 30, 30}, 5);
  safe.metrics = clean_margin;
  const auto conflicted = disagreement.finish_frame(conflict_plan,
      {recent, safe}, std::nullopt);
  expect_true(conflicted.tracking_phase == TrackingPhase::kSuspected &&
                  !conflicted.accepted && !disagreement.unknown_grace_trace_,
              "disagreeing reliable Safe head vetoes stable UNKNOWN recovery");

  ResolvedControllerFixture known_candidate(config);
  ResolvedControllerFixture known_baseline(previous);
  const auto fixed = make_fixed_target_class(2, true);
  known_candidate.initialize(target, 0, 0, {400, 300}, fixed);
  known_baseline.initialize(target, 0, 0, {400, 300}, fixed);
  seed_reference(known_candidate);
  seed_reference(known_baseline);
  for (int id = 1; id <= 5; ++id) {
    const auto on = step(known_candidate, id, sequence[id - 1]);
    const auto off = step(known_baseline, id, sequence[id - 1]);
    expect_true(on.tracking_phase == off.tracking_phase &&
                    on.accepted == off.accepted &&
                    on.tracking_bbox.x == off.tracking_bbox.x,
                "known-class tracking is unchanged by UNKNOWN-only fixes");
  }
}

void test_unknown_provisional_search_seed() {
  using namespace nanotrack;
  ControllerConfig config;
  config.unknown_response_grace_ms = 200;
  config.unknown_response_stable_recovery_ms = 0;
  config.unknown_search_seed_min_ms = 120;
  config.stable_frames_for_update = 50;
  config.motion_search_enabled = true;
  config.reliable_psr = 4.2F;
  config.weak_psr = 4.0F;
  config.reliable_peak_margin = 0.04F;
  config.weak_peak_margin = 0.02F;
  const BBox trusted{100, 80, 30, 30};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const ResponseMetrics weak_margin{0.95F, 0.94F, 5.4F, 15.0F, 0.03F};
  const ResponseMetrics clean_margin{0.95F, 0.94F, 5.4F, 15.0F, 0.09F};
  const auto step = [&](ResolvedControllerFixture& controller, int id,
                        const ResponseMetrics& metrics) {
    const auto plan = controller.begin_frame(id, id * 40, false);
    auto observation = reliable_observation(
        plan, TemplateKind::kRecent,
        BBox{100.0F + 12.0F * id, 80, 30, 30}, id);
    observation.metrics = metrics;
    return controller.finish_frame(plan, {observation}, std::nullopt);
  };
  ResolvedControllerFixture candidate(config);
  candidate.initialize(trusted, 0, 0, {400, 300}, unknown);
  for (int id = 1; id <= 4; ++id) {
    const auto out = step(candidate, id, id == 2 ? clean_margin : weak_margin);
    expect_true(out.unknown_grace_active && !out.accepted,
                "spatially coherent weak-margin observations remain provisional");
  }
  const auto saved_trace = candidate.unknown_grace_trace_;
  candidate.begin_frame(5, 200, false);
  candidate.abort_frame();
  expect_true(candidate.unknown_grace_trace_.has_value() && saved_trace &&
                  candidate.unknown_grace_trace_->bbox.x == saved_trace->bbox.x &&
                  candidate.unknown_grace_trace_->frames == saved_trace->frames,
              "aborted frame restores provisional search evidence");
  step(candidate, 5, weak_margin);
  const auto lost = step(candidate, 6, weak_margin);
  expect_true(lost.tracking_phase == TrackingPhase::kSearching &&
                  !lost.accepted &&
                  std::string(lost.unknown_grace_exit_reason) == "TIMEOUT" &&
                  std::string(lost.motion_gate_reason) ==
                      "SEARCH_REANCHORED_GRACE_TRACE" &&
                  lost.unknown_grace_stable_ms == 200,
              "UNKNOWN timeout seeds search from a sustained provisional trace");
  expect_near(lost.tracking_bbox.x, 172.0F, 0.01F,
              "search starts at the recent provisional position");
  expect_near(candidate.current_bbox().x, trusted.x, 0.01F,
              "provisional search seed never commits a trusted observation");
  auto next = candidate.begin_frame(7, 280, false);
  expect_near(next.predicted_bbox.x, 172.0F, 0.01F,
              "next search crop remains near the provisional trace");
  candidate.abort_frame();
  candidate.initialize(trusted, 8, 320, {400, 300}, unknown);
  expect_true(!candidate.unknown_grace_trace_,
              "new click clears provisional search evidence");

  ResolvedControllerFixture hard_failure(config);
  hard_failure.initialize(trusted, 0, 0, {400, 300}, unknown);
  for (int id = 1; id <= 5; ++id) {
    step(hard_failure, id, id == 2 ? clean_margin : weak_margin);
  }
  auto floor = weak_margin;
  floor.raw_score = 0.54F;
  const auto rejected = step(hard_failure, 6, floor);
  expect_true(rejected.tracking_phase == TrackingPhase::kSearching &&
                  std::string(rejected.unknown_grace_exit_reason) == "SCORE_FLOOR" &&
                  std::string(rejected.motion_gate_reason) !=
                      "SEARCH_REANCHORED_GRACE_TRACE" &&
                  !hard_failure.unknown_grace_trace_,
              "hard score failure cannot reuse a provisional search seed");

  ResolvedControllerFixture interrupted(config);
  interrupted.initialize(trusted, 0, 0, {400, 300}, unknown);
  for (int id = 1; id <= 5; ++id) {
    step(interrupted, id, id == 2 ? clean_margin : weak_margin);
  }
  const auto gap_plan = interrupted.begin_frame(6, 450, false);
  auto gap_observation = reliable_observation(
      gap_plan, TemplateKind::kRecent, {172, 80, 30, 30}, 6);
  gap_observation.metrics = weak_margin;
  const auto gap = interrupted.finish_frame(gap_plan,
      {gap_observation}, std::nullopt);
  expect_true(gap.tracking_phase == TrackingPhase::kSearching &&
                  std::string(gap.unknown_grace_exit_reason) == "INPUT_GAP" &&
                  std::string(gap.motion_gate_reason) !=
                      "SEARCH_REANCHORED_GRACE_TRACE",
              "input gap hard exit cannot use the provisional search seed");
}

void test_unknown_grace_observed_response_patterns() {
  using namespace nanotrack;
  ControllerConfig config;
  config.unknown_response_grace_ms = 1500;
  config.unknown_response_recovery_ms = 60;
  config.unknown_response_stable_recovery_ms = 120;
  config.unknown_search_seed_min_ms = 120;
  config.reliable_psr = 4.2F;
  config.weak_psr = 4.0F;
  config.reliable_peak_margin = 0.04F;
  config.weak_peak_margin = 0.02F;
  config.stable_frames_for_update = 50;
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  struct Sample {
    float x;
    float y;
    float score;
    float psr;
    float apce;
    float margin;
  };
  const auto run = [&](const BBox& initial,
                       const ResponseMetrics& reference,
                       const std::vector<Sample>& samples) {
    ResolvedControllerFixture controller(config);
    controller.initialize(initial, 0, 0, {3840, 2160}, unknown);
    for (int i = 0; i < config.occlusion_reference_window; ++i) {
      controller.response_baseline_.observe_trusted(reference);
    }
    ControllerOutput output;
    for (std::size_t i = 0; i < samples.size(); ++i) {
      const auto plan = controller.begin_frame(i + 1, (i + 1) * 40, false);
      const auto& sample = samples[i];
      auto observation = reliable_observation(plan, TemplateKind::kRecent,
          {sample.x, sample.y, 128, 128}, i + 1);
      observation.metrics = {sample.score, 0.95F, sample.psr,
                             sample.apce, sample.margin};
      output = controller.finish_frame(plan, {observation}, std::nullopt);
      if (i + 1 < samples.size()) {
        expect_true(output.unknown_grace_active && !output.accepted,
                    "observed response event stays provisional until corroborated");
      }
    }
    return output;
  };
  // Response metrics and positions are from pod run 5768, fifth click frames
  // 966-972 and sixth click frames 1049-1053. This is an observation-event
  // fixture, not a replay of the saved 4K images or servo behavior.
  const auto fifth = run({1832, 1026, 128, 128},
      {0.95F, 0.94F, 5.686291F, 16.057356F, 0.101624F},
      {{1832.102F, 1025.850F, 0.870487F, 5.077776F, 14.538689F, 0.023077F},
       {1836.833F, 1017.141F, 0.958809F, 5.210990F, 15.881196F, 0.039383F},
       {1834.949F, 1026.743F, 0.963643F, 5.669362F, 16.162535F, 0.088248F},
       {1839.540F, 1017.242F, 0.907722F, 5.184151F, 16.034981F, 0.027614F},
       {1837.134F, 1026.662F, 0.959837F, 5.563218F, 15.820706F, 0.069950F},
       {1839.206F, 1015.337F, 0.943243F, 5.002119F, 15.113911F, 0.041262F},
       {1838.741F, 1026.336F, 0.981040F, 5.684579F, 15.808685F, 0.101392F}});
  expect_true(fifth.accepted &&
                  std::string(fifth.unknown_grace_exit_reason) ==
                      "RECOVERED_STABLE_RESPONSE",
              "fifth-click response pattern can clear UNKNOWN grace without extending 1500 ms");

  const auto sixth = run({1920, 971, 128, 128},
      {0.99F, 0.99F, 7.590561F, 20.354029F, 0.228539F},
      {{1920.084F, 971.517F, 0.994820F, 6.096973F, 18.378151F, 0.025252F},
       {1923.064F, 964.739F, 0.999392F, 6.958699F, 17.377211F, 0.144089F},
       {1919.509F, 959.857F, 0.999651F, 7.217295F, 17.733030F, 0.330901F},
       {1914.932F, 967.807F, 0.999312F, 6.576555F, 16.542660F, 0.135543F},
       {1910.073F, 965.460F, 0.999521F, 6.855650F, 17.086241F, 0.305656F}});
  expect_true(sixth.accepted &&
                  std::string(sixth.unknown_grace_exit_reason) ==
                      "RECOVERED_STABLE_RESPONSE",
              "sixth-click alternating peak margin can clear UNKNOWN grace: accepted=" +
                  std::to_string(sixth.accepted) + " reason=" +
                  sixth.unknown_grace_exit_reason + " stable=" +
                  std::to_string(sixth.unknown_grace_stable_ms) + " peaks=" +
                  std::to_string(sixth.unknown_grace_peak_clean_frames));
}


void test_unknown_two_metric_entry() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.unknown_response_grace_ms = 1500;
  cfg.unknown_response_recovery_ms = 60;
  cfg.unknown_suspect_min_failed_metrics = 2;
  cfg.reliable_psr = 4.2F;
  cfg.weak_psr = 4.0F;
  cfg.reliable_apce = 8.0F;
  cfg.reliable_peak_margin = 0.04F;
  cfg.weak_peak_margin = 0.02F;
  const BBox target{100,80,30,30};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const ResponseMetrics clean{0.95F,0.94F,8.0F,18.0F,0.30F};
  const auto step = [&](ResolvedControllerFixture& c, int id,
                        const ResponseMetrics& metrics, BBox box) {
    auto plan=c.begin_frame(id,id*40,false);
    auto obs=reliable_observation(plan,TemplateKind::kRecent,box,id);
    obs.metrics=metrics;
    return c.finish_frame(plan,{obs},std::nullopt);
  };
  for (int mask=1;mask<16;++mask) {
    ResolvedControllerFixture c(cfg); c.initialize(target,0,0,{400,300},unknown);
    auto m=clean;
    if(mask&1)m.raw_score=0.70F;
    if(mask&2)m.psr=3.9F;
    if(mask&4)m.apce=3.0F;
    if(mask&8)m.peak_margin=0.001F;
    int count=0; for(int bit=1;bit<=8;bit<<=1)count+=(mask&bit)!=0;
    auto out=step(c,1,m,target);
    expect_true(out.unknown_failed_metric_count==count,"distinct metric count");
    expect_true(count==1 ? out.accepted && out.tracking_phase==TrackingPhase::kTracking && out.unknown_learning_paused : !out.accepted && out.unknown_grace_active && out.tracking_phase==TrackingPhase::kSuspected,"single accepted, multiple suspected");
  }
  ResolvedControllerFixture c(cfg); c.initialize(target,0,0,{400,300},unknown);
  for(int i=0;i<24;++i)c.response_baseline_.observe_trusted(clean);
  auto single=clean; single.psr=3.9F; // Absolute + relative PSR is ONE metric.
  for(int id=1;id<=60;++id) {
    auto out=step(c,id,single,{100.0F+id*.1F,80,30,30});
    expect_true(out.accepted && out.unknown_learning_paused && !out.unknown_grace_active && out.unknown_failed_metric_count==1 && out.template_action==TemplateAction::kNone,"single failure follows for >1500ms without learning");
    expect_true(out.quality!=QualityLevel::kReliable,"do not relabel low response reliable");
    RuntimeFrameResult logged; logged.output=out;
    const auto row=make_tracking_log_row(logged,"existing");
    expect_true(row.note.find("existing;UNKNOWN_RESPONSE_VOTE(abs=2;rel=2;failed=1;learning_paused=1)")!=std::string::npos,"existing note and deduplicated failure telemetry retained");
  }
  auto reference=c.response_baseline_.evaluate(single).reference;
  expect_true(reference && reference->psr==8.0F && c.stable_frames_==0,"single failures cannot poison baseline or stage template");
  auto two=single; two.peak_margin=0.25F; // Relative-only second metric.
  auto entered=step(c,61,two,target);
  expect_true(entered.unknown_grace_active && entered.unknown_failed_metric_count==2,"absolute and relative distinct failures share entry rule");
  auto held=step(c,62,single,target);
  expect_true(held.unknown_grace_active && !held.accepted,"one good metric cannot reset active grace");
  for(int id=63;id<=99;++id)step(c,id,two,target);
  auto lost=step(c,100,two,target);
  expect_true(lost.tracking_phase==TrackingPhase::kSearching,"two failures expire original 1500ms budget");
  c.initialize(target,0,0,{400,300},unknown);
  auto floor=single; floor.raw_score=.54F;
  expect_true(std::string(step(c,1,floor,target).unknown_grace_exit_reason)=="SCORE_FLOOR","raw floor unchanged");
  c.initialize(target,0,0,{400,300},unknown);
  expect_true(std::string(step(c,1,single,{300,80,30,30}).unknown_grace_exit_reason)=="GEOMETRY","position hard gate unchanged");
  c.initialize(target,0,0,{400,300},unknown);
  expect_true(std::string(step(c,1,single,{100,80,20,30}).unknown_grace_exit_reason)=="GEOMETRY","shrink hard gate unchanged");
  c.initialize(target,0,0,{400,300},unknown);
  auto p=c.begin_frame(1,40,false);
  expect_true(c.finish_frame(p,{},std::nullopt).tracking_phase==TrackingPhase::kSearching,"missing observation still searches");
  c.initialize(target,0,0,{400,300},unknown);
  auto both=clean;both.psr=3.9F;both.apce=3.0F;
  step(c,1,both,target);
  p=c.begin_frame(2,300,false);auto obs=reliable_observation(p,TemplateKind::kRecent,target);obs.metrics=clean;
  expect_true(std::string(c.finish_frame(p,{obs},std::nullopt).unknown_grace_exit_reason)=="INPUT_GAP","grace input gap unchanged");
  c.initialize(target,0,0,{400,300},unknown);
  step(c,1,both,target);
  step(c,2,clean,target);step(c,3,clean,target);
  expect_true(step(c,4,clean,target).accepted,"60ms continuous recovery retained");
  c.initialize(target,0,0,{400,300},unknown);
  for(int i=0;i<24;++i)c.response_baseline_.observe_trusted(clean);
  auto relative=clean;relative.psr=5.8F;relative.apce=12.0F;
  auto relout=step(c,1,relative,target);
  expect_true(relout.unknown_absolute_failure_mask==0 && relout.unknown_failed_metric_count==2 && relout.unknown_grace_active,"two relative failures trigger without absolute failures");
  // Known classes and the disabled grace switch keep the baseline decisions.
  for(int kind=0;kind<3;++kind) {
    auto candidate=cfg;
    if(kind==2)candidate.unknown_response_grace_ms=0;
    auto baseline=candidate;baseline.unknown_suspect_min_failed_metrics=1;
    auto cls=kind==2?unknown:make_fixed_target_class(0,true);
    if(kind==1)cls.status=TargetClassStatus::kEstablished;
    ResolvedControllerFixture old(baseline), now(candidate);
    old.initialize(target,0,0,{400,300},cls);now.initialize(target,0,0,{400,300},cls);
    for(int id=1;id<=25;++id) {
      auto m=id%4==0?both:single;
      const auto a=step(old,id,m,target), b=step(now,id,m,target);
      expect_true(a.mode==b.mode && a.accepted==b.accepted && a.template_action==b.template_action && a.tracking_bbox.x==b.tracking_bbox.x && a.tracking_bbox.width==b.tracking_bbox.width && !b.unknown_learning_paused,"known/disabled policy parity");
    }
  }
  auto trial=cfg;trial.stable_frames_for_update=1;trial.recent_update_interval_ms=1;
  for(bool conflict:{false,true}) {
    ResolvedControllerFixture t(trial);t.initialize(target,0,0,{400,300},unknown);
    expect_true(step(t,1,clean,target).template_action==TemplateAction::kStageRecent,"stage fixture");
    auto plan=t.begin_frame(2,80,false);
    auto recent=reliable_observation(plan,TemplateKind::kRecent,target);recent.metrics=single;
    auto staged=reliable_observation(plan,TemplateKind::kStaged,conflict?BBox{180,80,30,30}:target);staged.metrics=clean;
    auto out=t.finish_frame(plan,{recent,staged},std::nullopt);
    expect_true(out.template_action==TemplateAction::kRollbackRecent && !t.recent_probation_,"single failure rolls back pending learning");
    expect_true(conflict ? out.tracking_phase==TrackingPhase::kSearching : out.accepted && out.unknown_learning_paused,"template geometry conflict remains hard");
  }
  // Aborting a frame must not leave a new suspicion timer behind.
  c.initialize(target,0,0,{400,300},unknown);
  p=c.begin_frame(1,40,false);auto invalid=reliable_observation(p,TemplateKind::kRecent,target);
  invalid.metrics=both;
  try {c.finish_frame(p,{invalid,invalid},std::nullopt);} catch(const std::invalid_argument&) {}
  expect_true(!c.unknown_grace_since_ms_,"aborted vote does not leave grace timer");
  expect_true(step(c,1,single,target).accepted,"retry accepts single failure");

}


void test_unknown_two_metric_recovery_and_search_continuity() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.unknown_response_grace_ms = 200;
  cfg.unknown_response_recovery_ms = 60;
  cfg.unknown_search_seed_min_ms = 120;
  cfg.template_agreement_iou = .5F;
  cfg.unknown_suspect_min_failed_metrics = 2;
  cfg.unknown_response_stable_recovery_ms = 120;
  cfg.stable_frames_for_update = 100;
  cfg.motion_search_enabled = true;
  cfg.reliable_psr = 4.2F;
  cfg.weak_psr = 4.0F;
  cfg.reliable_apce = 8.0F;
  cfg.reliable_peak_margin = 0.04F;
  cfg.weak_peak_margin = 0.02F;
  const BBox target{100,80,30,30};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const ResponseMetrics clean{.95F,.94F,8,18,.30F};
  const ResponseMetrics two{.95F,.94F,3.5F,7,.30F};
  const ResponseMetrics single{.95F,.94F,3.5F,18,.30F};
  auto step = [&](ResolvedControllerFixture& c, int id, const ResponseMetrics& m,
                  BBox box, bool conflict=false) {
    auto p=c.begin_frame(id,id*40,false);
    auto obs=reliable_observation(p,TemplateKind::kRecent,box,id);obs.metrics=m;
    std::vector<TrackerObservation> observations{obs};
    if(conflict) observations.push_back(reliable_observation(p,TemplateKind::kSafe,{box.x+15,80,30,30},id));
    return c.finish_frame(p,observations,std::nullopt);
  };
  // Every single failing dimension may recover; absolute+relative is one vote.
  for(int bit=1;bit<=8;bit<<=1) {
    ResolvedControllerFixture c(cfg);c.initialize(target,0,0,{400,300},unknown);
    for(int i=0;i<24;++i)c.response_baseline_.observe_trusted(clean);
    step(c,1,two,target);
    auto one=clean;
    if(bit==1)one.raw_score=.70F;
    if(bit==2)one.psr=3.5F;
    if(bit==4)one.apce=7;
    if(bit==8)one.peak_margin=.01F;
    expect_true(step(c,2,one,target).unknown_grace_active,"one sample cannot clear grace");
    expect_true(step(c,3,one,target).unknown_grace_active,"40ms cannot clear 60ms recovery");
    auto out=step(c,4,one,target);
    expect_true(out.accepted && out.unknown_learning_paused &&
                    out.tracking_phase==TrackingPhase::kTracking &&
                    std::string(out.unknown_grace_exit_reason)=="RECOVERED_TWO_METRIC" &&
                    out.template_action==TemplateAction::kNone,
                "single-metric recovery follows position without learning");
    expect_true(c.stable_frames_==0 && !c.unknown_search_trace_,"recovery resets trace and learning streak");
    auto baseline=c.response_baseline_.evaluate(one).reference;
    expect_true(baseline && baseline->psr==8 && baseline->apce==18 && baseline->peak_margin==.30F,
                "single-failure recovery cannot poison baseline");
  }
  ResolvedControllerFixture interrupted(cfg);interrupted.initialize(target,0,0,{400,300},unknown);
  step(interrupted,1,two,target);step(interrupted,2,single,target);
  step(interrupted,3,two,target);step(interrupted,4,single,target);step(interrupted,5,two,target);
  auto expired=step(interrupted,6,single,target);
  expect_true(expired.tracking_phase==TrackingPhase::kSearching &&
                  std::string(expired.unknown_grace_exit_reason)=="TIMEOUT",
              "isolated one-failure frames do not renew 200ms budget");
  // The legacy stable-response shortcut cannot bypass a second relative failure.
  ResolvedControllerFixture relative(cfg);relative.initialize(target,0,0,{400,300},unknown);
  for(int i=0;i<24;++i)relative.response_baseline_.observe_trusted(clean);
  auto rel=clean;rel.psr=5.8F;rel.peak_margin=.20F;
  for(int id=1;id<=5;++id)expect_true(step(relative,id,rel,target).unknown_grace_active,"two relative failures cannot recover via alternate rule");
  expect_true(step(relative,6,rel,target).tracking_phase==TrackingPhase::kSearching,"relative two-failure timeout");
  // Recovery-level scores are not required to place a SEARCH crop.
  ResolvedControllerFixture c(cfg);c.initialize(target,0,0,{400,300},unknown);
  for(int id=1;id<=5;++id) {
    auto out=step(c,id,two,{100.0F+id*3,80,30,30});
    expect_true(out.unknown_grace_active && !out.accepted && out.template_action==TemplateAction::kNone,"weak trace is provisional");
  }
  const auto before=c.unknown_search_trace_;
  c.begin_frame(6,240,false);c.abort_frame();
  expect_true(before && c.unknown_search_trace_ && c.unknown_search_trace_->frames==before->frames &&
                  c.unknown_search_trace_->bbox.x==before->bbox.x,"abort restores search trace");
  auto out=step(c,6,two,{118,80,30,30});
  expect_true(out.tracking_phase==TrackingPhase::kSearching && !out.accepted && !out.reacquired &&
                  std::string(out.motion_gate_reason)=="SEARCH_REANCHORED_GRACE_TRACE",
              "timeout searches continuous weak observations, never declares recovery");
  expect_near(out.tracking_bbox.x,118,.01F,"search does not jump back to initial x=100");
  expect_near(c.current_bbox().x,100,.01F,"search seed does not commit trusted bbox");
  auto next=c.begin_frame(7,280,false);
  expect_near(next.predicted_bbox.x,118,.01F,"next search crop uses seed");c.abort_frame();
  c.initialize(target,0,0,{400,300},unknown);
  expect_true(!c.unknown_search_trace_,"new click clears search trace");
  // Missing/invalid/ambiguous geometry and input gaps cannot reuse a stale trace.
  for(int fault=0;fault<5;++fault) {
    c.initialize(target,0,0,{400,300},unknown);
    for(int id=1;id<=5;++id)step(c,id,two,{100.0F+id*3,80,30,30});
    ControllerOutput failed;
    if(fault==0) {auto p=c.begin_frame(6,240,false);failed=c.finish_frame(p,{},std::nullopt);}
    if(fault==1) {auto m=two;m.raw_score=.54F;failed=step(c,6,m,{118,80,30,30});}
    if(fault==2) failed=step(c,6,two,{300,80,30,30});
    if(fault==3) {auto p=c.begin_frame(6,450,false);auto obs=reliable_observation(p,TemplateKind::kRecent,{118,80,30,30});obs.metrics=two;failed=c.finish_frame(p,{obs},std::nullopt);}
    if(fault==4) failed=step(c,6,two,{118,80,30,30},true);
    expect_true(failed.tracking_phase==TrackingPhase::kSearching &&
                    std::string(failed.motion_gate_reason)!="SEARCH_REANCHORED_GRACE_TRACE" &&
                    !c.unknown_search_trace_,"hard failure or safe conflict cannot seed search fault="+std::to_string(fault));
  }
  auto off=cfg;off.unknown_search_seed_min_ms=0;
  ResolvedControllerFixture disabled(off);disabled.initialize(target,0,0,{400,300},unknown);
  for(int id=1;id<=5;++id)step(disabled,id,two,{100.0F+id*3,80,30,30});
  expect_true(std::string(step(disabled,6,two,{118,80,30,30}).motion_gate_reason)!="SEARCH_REANCHORED_GRACE_TRACE","search seed switch off retained");
}


void test_4768_response_events_search_location() {
  using namespace nanotrack;
  // Captured metrics, timestamps and centers from run manual-limit-0-162-4768,
  // frames 145..195; fixed 128x128 boxes isolate response/seed policy.
  // This is an observation-event regression, NOT image or raw-geometry replay.
  struct Event { std::int64_t ms; float score, peak, psr, apce, margin, x, y; };
  const Event events[] = {
    {183050, 0.979784F, 0.965654F, 6.362811F, 18.632545F, 0.069713F, 3587.673095F, 612.019593F},
    {183111, 0.999169F, 0.970436F, 7.042240F, 19.229528F, 0.182711F, 3585.620605F, 606.150665F},
    {183169, 0.999136F, 0.960322F, 6.707219F, 17.712112F, 0.200032F, 3582.203613F, 606.825287F},
    {183207, 0.995505F, 0.991995F, 5.341125F, 14.130881F, 0.150553F, 3570.593262F, 618.380218F},
    {183245, 0.989347F, 0.983485F, 5.403189F, 14.621182F, 0.140317F, 3557.630615F, 629.105652F},
    {183282, 0.993747F, 0.940549F, 4.822944F, 12.688972F, 0.171790F, 3508.865967F, 654.018433F},
    {183319, 0.962568F, 0.967902F, 4.877440F, 13.546349F, 0.061699F, 3480.508545F, 657.628570F},
    {183350, 0.993436F, 0.929120F, 4.964982F, 13.071945F, 0.172982F, 3435.553223F, 678.781403F},
    {183381, 0.900530F, 0.921430F, 4.195019F, 11.339211F, 0.046796F, 3415.589356F, 700.926330F},
    {183414, 0.912202F, 0.922292F, 4.009970F, 10.448754F, 0.126011F, 3358.492676F, 705.875031F},
    {183447, 0.963472F, 0.926512F, 4.444378F, 11.834739F, 0.146511F, 3307.222779F, 711.296051F},
    {183480, 0.957397F, 0.917870F, 4.100801F, 10.667705F, 0.146971F, 3257.039185F, 734.937042F},
    {183514, 0.887302F, 0.904820F, 4.488099F, 12.062373F, 0.117577F, 3200.981567F, 741.539185F},
    {183549, 0.928279F, 0.901360F, 4.205832F, 10.998777F, 0.122858F, 3148.010620F, 767.038391F},
    {183582, 0.921570F, 0.839488F, 3.512019F, 8.852178F, 0.050444F, 3072.064087F, 769.656464F},
    {183614, 0.835215F, 0.881114F, 3.698291F, 9.396825F, 0.100397F, 3016.715332F, 775.329559F},
    {183647, 0.978814F, 0.843491F, 4.527738F, 11.957208F, 0.100475F, 2940.012817F, 795.632080F},
    {183680, 0.806777F, 0.863316F, 3.802504F, 9.708063F, 0.073432F, 2886.427856F, 798.832794F},
    {183714, 0.831896F, 0.795561F, 4.026729F, 10.540221F, 0.115672F, 2803.615356F, 824.599671F},
    {183747, 0.912748F, 0.856478F, 4.157039F, 10.929807F, 0.166134F, 2719.102174F, 822.367461F},
    {183781, 0.915658F, 0.842907F, 3.454042F, 8.531586F, 0.113865F, 2643.202881F, 844.071442F},
    {183817, 0.946941F, 0.839736F, 4.039795F, 10.451530F, 0.136090F, 2565.256348F, 843.728912F},
    {183848, 0.803328F, 0.835005F, 2.985966F, 6.998049F, 0.056206F, 2521.844116F, 873.149231F},
    {183881, 0.913136F, 0.761050F, 3.668737F, 9.180239F, 0.062408F, 2409.725587F, 859.547211F},
    {183914, 0.842604F, 0.884163F, 2.855547F, 6.684698F, 0.039743F, 2408.942139F, 846.464936F},
    {183950, 0.889481F, 0.821829F, 3.694999F, 9.263009F, 0.096379F, 2339.735596F, 836.201477F},
    {183983, 0.805785F, 0.830236F, 2.644177F, 5.935658F, 0.054224F, 2306.622437F, 819.607513F},
    {184016, 0.765287F, 0.815060F, 2.641358F, 5.938473F, 0.048614F, 2264.375610F, 837.453430F},
    {184050, 0.698844F, 0.795821F, 2.273237F, 4.892012F, 0.019923F, 2216.648682F, 826.937988F},
    {184081, 0.763043F, 0.813223F, 2.336686F, 5.052275F, 0.022384F, 2174.527955F, 845.051544F},
    {184115, 0.740784F, 0.819475F, 2.330031F, 5.065371F, 0.023014F, 2128.706421F, 836.126617F},
    {184149, 0.830594F, 0.846002F, 2.435628F, 5.360813F, 0.052491F, 2085.026856F, 856.712525F},
    {184182, 0.816845F, 0.834515F, 2.593158F, 5.798341F, 0.100426F, 2045.331299F, 871.015228F},
    {184215, 0.858778F, 0.863255F, 2.719011F, 6.158961F, 0.059081F, 2012.343994F, 856.956635F},
    {184248, 0.935405F, 0.870471F, 2.958400F, 6.820524F, 0.127081F, 1981.230652F, 873.133300F},
    {184281, 0.914367F, 0.873221F, 2.824074F, 6.413503F, 0.113345F, 1951.030945F, 889.152436F},
    {184317, 0.937840F, 0.895144F, 3.192798F, 7.523058F, 0.134359F, 1912.799927F, 909.029785F},
    {184349, 0.927757F, 0.923203F, 3.172513F, 7.584979F, 0.067179F, 1914.835266F, 895.097107F},
    {184382, 0.950273F, 0.911086F, 3.152322F, 7.447253F, 0.120788F, 1874.934875F, 921.021484F},
    {184415, 0.950869F, 0.944921F, 3.462235F, 8.620594F, 0.080563F, 1875.190674F, 919.482117F},
    {184448, 0.936110F, 0.928466F, 3.379165F, 8.245376F, 0.123910F, 1864.974548F, 939.107544F},
    {184483, 0.930521F, 0.926703F, 3.512040F, 8.713310F, 0.107717F, 1854.411865F, 933.473846F},
    {184515, 0.946695F, 0.929924F, 3.023612F, 7.139421F, 0.083652F, 1848.022400F, 934.422668F},
    {184548, 0.922482F, 0.919379F, 3.063864F, 7.370431F, 0.079507F, 1878.214416F, 926.820526F},
    {184583, 0.935935F, 0.933425F, 3.312863F, 8.032754F, 0.143507F, 1869.368164F, 948.855286F},
    {184615, 0.933915F, 0.936180F, 3.442736F, 8.483337F, 0.104298F, 1859.246460F, 944.040467F},
    {184648, 0.924073F, 0.905665F, 3.277839F, 7.891243F, 0.066437F, 1846.620850F, 943.697937F},
    {184682, 0.957873F, 0.904020F, 4.157117F, 10.768084F, 0.047511F, 1832.892944F, 961.276124F},
    {184715, 0.979668F, 0.901994F, 3.147870F, 7.537784F, 0.003678F, 1805.527648F, 968.807403F},
    {184751, 0.969843F, 0.958025F, 3.619673F, 9.205346F, 0.078650F, 1788.004455F, 972.386017F},
    {184784, 0.973944F, 0.962596F, 3.652763F, 9.154176F, 0.134287F, 1799.173339F, 971.476593F},
  };
  ControllerConfig cfg;
  cfg.unknown_suspect_min_failed_metrics=2;
  cfg.unknown_response_grace_ms=1500;
  cfg.unknown_response_recovery_ms=60;
  cfg.unknown_response_stable_recovery_ms=120;
  cfg.unknown_search_seed_min_ms=120;
  cfg.template_agreement_iou=.5F;
  cfg.motion_search_enabled=true;
  cfg.stable_frames_for_update=100;
  cfg.reliable_score=.8F;cfg.reliable_psr=4.2F;cfg.reliable_apce=8;cfg.reliable_peak_margin=.04F;
  cfg.weak_score=.55F;cfg.weak_psr=4;cfg.weak_apce=4;cfg.weak_peak_margin=.02F;
  cfg.response_psr_drop_ratio=.25F;cfg.response_apce_drop_ratio=.30F;
  ResolvedControllerFixture c(cfg);
  c.initialize({3582,610,128,128},144,182880,{3840,2160},make_unknown_target_class(TargetClassReason::kNoMatch));
  ControllerOutput out;
  int frame=145;
  for(const auto& e:events) {
    auto p=c.begin_frame(frame,e.ms,false);
    auto obs=reliable_observation(p,TemplateKind::kRecent,{e.x,e.y,128,128},frame);
    obs.metrics={e.score,e.peak,e.psr,e.apce,e.margin};
    out=c.finish_frame(p,{obs},std::nullopt);
    if(frame==150)expect_true(out.unknown_grace_active && out.unknown_failed_metric_count==2,"4768 relative two-metric entry retained");
    ++frame;
  }
  expect_true(out.tracking_phase==TrackingPhase::kSearching && !out.accepted &&
                  std::string(out.unknown_grace_exit_reason)=="TIMEOUT" &&
                  std::string(out.motion_gate_reason)=="SEARCH_REANCHORED_GRACE_TRACE",
              "4768 sustained two-plus failures still time out but retain search continuity");
  expect_near(out.tracking_bbox.x,events[50].x,.01F,"4768 search center stays at latest provisional center");
  expect_true(c.current_bbox().x>3400,"4768 search seed does not rewrite trusted state");
}

void test_road3_vehicle_occlusion_guard() {
  using namespace nanotrack;
  ControllerConfig cfg;
  expect_true(!cfg.road3_vehicle_occlusion_guard &&
                  !default_controller_config("visible").road3_vehicle_occlusion_guard,
              "vehicle occlusion protection requires explicit opt-in");
  cfg.motion_search_enabled = true;
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.road3_vehicle_occlusion_guard = true;
  const BBox box{100, 90, 60, 50};
  const ResponseMetrics clean{.999F, .94F, 10.F, 18.F, .50F};
  const ResponseMetrics degraded{.98F, .94F, 10.F, 18.F, .20F};
  const auto initialize = [&](ResolvedControllerFixture& c, int class_id, int history) {
    c.initialize(box, 0, 0, {640, 480}, make_fixed_target_class(class_id, true));
    for (int id = 1; id <= history; ++id) {
      const auto plan = c.begin_frame(id, id * 40, false);
      auto obs = reliable_observation(plan, TemplateKind::kRecent, box, id);
      obs.metrics = clean;
      expect_true(c.finish_frame(plan, {obs}, std::nullopt).accepted,
                  "vehicle guard fixture establishes a clean trusted baseline");
    }
  };
  const auto run = [&](ControllerConfig config, int class_id, ResponseMetrics metrics,
                       std::optional<float> height, bool warm = true, bool edge = false) {
    ResolvedControllerFixture c(config);
    const int history = warm ? config.occlusion_reference_window : 0;
    initialize(c, class_id, history);
    const int id = history + 1;
    const auto plan = c.begin_frame(id, id * 40, false);
    // The bounded observation retains its height. Only the raw decoder sees the collapse.
    auto obs = reliable_observation(plan, TemplateKind::kRecent, {102, 90, 60, 50}, id);
    obs.metrics = metrics;
    if (height) obs.decoded_bbox = BBox{102, 115 - *height / 2, 60, *height};
    if (edge) obs.edge_clip = TrackerObservation::EdgeClip{box, box, true};
    const auto out = c.finish_frame(plan, {obs}, std::nullopt);
    if (std::string(out.motion_gate_reason) == "VEHICLE_EXTENT_RESPONSE_DROP") {
      const auto ref = c.response_baseline_.evaluate(metrics).reference;
      expect_true(!out.accepted && out.observation_present && !out.observation_valid &&
                      out.tracking_phase == TrackingPhase::kSuspected && !out.reacquired &&
                      !out.control_valid && out.control_source == ControlSource::kNone,
                  "a suspected vehicle crop cannot authorize control or reacquisition");
      expect_true(!out.trusted_for_state_update && !out.motion_update_valid &&
                      !out.motion_correction_applied && !out.template_transition &&
                      out.template_action == TemplateAction::kNone &&
                      c.last_trusted_timestamp_ms_ == history * 40 &&
                      c.current_bbox().x == box.x && c.current_bbox().height == box.height &&
                      ref && ref->peak_margin == clean.peak_margin,
                  "a suspected vehicle crop preserves trusted motion, size, response and template");
    }
    return out;
  };

  // All three thresholds are strict. Exercise every subset with the other
  // signals exactly on the boundary, including score .99 and height 45/50.
  for (int mask = 0; mask < 8; ++mask) {
    auto metrics = degraded;
    if (!(mask & 1)) metrics.raw_score = .99F;
    if (!(mask & 2)) metrics.peak_margin = .40F;
    const auto out = run(cfg, 2, metrics, mask & 4 ? 44.F : 45.F);
    expect_true(mask == 7 ? std::string(out.motion_gate_reason) == "VEHICLE_EXTENT_RESPONSE_DROP"
                          : out.accepted && out.tracking_phase == TrackingPhase::kTracking,
                "vehicle guard requires score, peak and height jointly, mask=" + std::to_string(mask));
  }
  auto disabled = cfg;
  disabled.road3_vehicle_occlusion_guard = false;
  auto unstaged = cfg;
  unstaged.detector_profile.staged = false;
  auto subtarget = cfg;
  subtarget.detector_target_mode = DetectorTargetMode::kSubtarget;
  expect_true(run(disabled, 2, degraded, 42.F).accepted &&
                  run(unstaged, 2, degraded, 42.F).accepted &&
                  run(subtarget, 2, degraded, 42.F).accepted &&
                  run(cfg, 1, degraded, 42.F).accepted &&
                  run(cfg, 0, degraded, 42.F).accepted,
              "guard only changes staged Road3 full-vehicle tracking");
  expect_true(run(cfg, 2, degraded, std::nullopt).accepted &&
                  run(cfg, 2, degraded, 42.F, false).accepted &&
                  run(cfg, 2, degraded, 42.F, true, true).accepted,
              "guard needs a trusted baseline and an unclipped decoder observation");

  const ResponseMetrics weak{.95F, .90F, 6.2F, 6.5F, .05F};
  const auto guarded = run(cfg, 2, weak, 50.F);
  const auto legacy = run(disabled, 2, weak, 50.F);
  expect_true(guarded.tracking_phase == TrackingPhase::kSuspected &&
                  !guarded.control_valid && guarded.control_source == ControlSource::kNone &&
                  legacy.tracking_phase == TrackingPhase::kSuspected &&
                  legacy.control_valid && legacy.control_source == ControlSource::kObservation,
              "opt-in guard also blocks ordinary tentative vehicle observations from control");

  // A shrinking vehicle may keep two strong, spatially consistent responses.
  // The same degradation must neither reanchor the pair nor restart the timer.
  cfg.suspected_tracklet_hold_enabled = true;
  cfg.suspected_detector_guard_enabled = true;
  cfg.uncertain_ms = 200;
  enum class Hold { kSingle, kPaired, kGuardAtTimeout, kAppearance };
  for (auto test : {Hold::kSingle, Hold::kPaired, Hold::kGuardAtTimeout, Hold::kAppearance}) {
    ResolvedControllerFixture c(cfg);
    const int history = cfg.occlusion_reference_window;
    initialize(c, 2, history);
    for (int elapsed = 0; elapsed <= cfg.uncertain_ms; elapsed += 40) {
      const int id = history + 1 + elapsed / 40;
      auto plan = c.begin_frame(id, id * 40, false);
      if (test == Hold::kGuardAtTimeout && elapsed == cfg.uncertain_ms)
        plan.suspected_detector_guard = true;
      auto recent = reliable_observation(plan, TemplateKind::kRecent, box, id);
      recent.metrics = degraded;
      recent.appearance_unconfirmed = test == Hold::kAppearance;
      recent.decoded_bbox = BBox{100, 94, 60, 42};
      std::vector<TrackerObservation> heads{recent};
      if (test != Hold::kSingle) {
        auto safe = recent;
        safe.appearance_unconfirmed = false;
        safe.template_kind = TemplateKind::kSafe;
        heads.push_back(safe);
      }
      const auto out = c.finish_frame(plan, heads, std::nullopt);
      const bool expired = elapsed == cfg.uncertain_ms;
      expect_true(!out.accepted && !out.trusted_for_state_update &&
                      !out.template_transition && out.control_source != ControlSource::kObservation &&
                      c.last_trusted_timestamp_ms_ == history * 40 &&
                      (expired ? out.tracking_phase == TrackingPhase::kSearching
                               : out.tracking_phase == TrackingPhase::kSuspected && !out.control_valid),
                  "case " + std::to_string(static_cast<int>(test)) +
                      " vehicle extent loss must enter search at timeout, elapsed=" +
                      std::to_string(elapsed));
    }
  }
}

void test_passage_fit_after_confirmation() {
  using namespace nanotrack;
  enum Case { Fit, Weak, Disabled, NoPassage, Ordinary, Stale, Disrupted, Camera, Ambiguous, Rider,
              Conflict };
  for (int scenario = Fit; scenario <= Conflict; ++scenario) {
    ControllerConfig cfg;
    cfg.detector_target_mode = DetectorTargetMode::kFullObject;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.road3_vehicle_passage = scenario != NoPassage;
    cfg.road3_vehicle_occlusion_guard = cfg.recovery_requires_detector_support = true;
    cfg.motion_search_enabled = true;
    expect_true(!cfg.road3_vehicle_passage_fit, "passage fitting is opt-in");
    cfg.road3_vehicle_passage_fit = scenario != Disabled;
    const BBox prior{110, 100, 80, 40};
    // The larger pair exceeds the normal area log-change limit (0.50).
    const BBox measured = scenario == Conflict ? BBox{102, 92, 96, 56} : BBox{102, 93, 96, 54};
    const int id = scenario == Rider ? 1 : 2;
    const auto tag = " passage fit " + std::to_string(scenario);
    ResolvedControllerFixture c(cfg);
    c.initialize(prior, 0, 0, {400, 300}, make_fixed_target_class(id, true));
    reject_frame(c, 1, 40);
    auto plan = c.begin_frame(2, 80, true);
    DetectorBatch batch{2, 80, {{prior, scenario == Weak ? .45F : .80F, id}}};
    if (plan.detector_request) batch.generation = plan.detector_request->generation;
    expect_true(!c.finish_frame(plan, {}, batch).accepted, "detector alone cannot fit" + tag);
    if (scenario != Ordinary) c.vehicle_passage_start_ = c.loss_start_ms_;
    for (int i = 3; i <= 4; ++i) {
      plan = c.begin_frame(i, i * 40, false);
      plan.motion_prediction_confident = true;
      plan.motion_predicted_bbox = prior;
      plan.motion_search_age_ms = scenario == Stale ? 1201 : 80;
      plan.vehicle_history_interrupted = scenario == Disrupted;
      plan.camera_motion_applied = scenario == Camera;
      plan.detector_same_class_ambiguous = scenario == Ambiguous;
      auto pair = reliable_pair(plan, measured, i);
      const auto out = c.finish_frame(plan, pair, std::nullopt);
      if (i == 3) {
        expect_true(!out.accepted && !out.recovery_passage_fitted && !out.template_transition,
                    "first tracker hit cannot change the crop" + tag);
        continue;
      }
      if (scenario == Conflict) {
        expect_true(!out.accepted && !out.reacquired && !out.recovery_passage_fitted &&
                        !out.template_transition && std::string(out.recovery_reason) == "IDENTITY_CONFLICT",
                    "never repair a rejected identity into a recovery");
        continue;
      }
      const bool fit = scenario == Fit || scenario == Weak;
      const BBox expected = fit ? prior : measured;
      expect_true(out.accepted && out.reacquired && out.recovery_confirmation_hits == 2 &&
                      out.recovery_passage_fitted == fit && out.template_transition &&
                      bbox_iou(out.template_transition->bbox, expected) > .999F &&
                      bbox_iou(c.current_bbox(), expected) > .999F &&
                      bbox_iou(out.control_bbox, expected) > .999F &&
                      bbox_iou(out.tracking_bbox, expected) > .999F,
                  "fit only a supported passage and share the staged crop" + tag);
    }
  }
}

void test_passage_recovery_gates() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.motion_search_enabled = true;
  cfg.recent_probation_frames = 3;
  cfg.reliable_peak_margin = .04F;
  cfg.weak_peak_margin = .02F;
  cfg.motion_search_confidence_ms = 1000;
  const BBox box{100, 90, 80, 40};
  // Inject a held passage into an isolated two-hit controller fixture.
  // Production class gating is checked separately by test_road3_vehicle_passage.
  enum Scenario { Normal, Strip, Merged, Recover, Early, Split, Camera, Stationary, Transverse };
  for (int scenario = Normal; scenario <= Transverse; ++scenario) {
    ResolvedControllerFixture c(cfg);
    c.initialize(box, 0, 0, {640, 480});
    reject_frame(c, 1, 40);
    c.vehicle_passage_start_ = c.loss_start_ms_;
    c.vehicle_transverse_ = scenario == Transverse;
    for (int i = 2; i <= 3; ++i) {
      auto plan = c.begin_frame(i, 40 * i, false);
      plan.motion_prediction_confident = true;
      plan.motion_search_age_ms = (i - 1) * 40;
      auto obs = reliable_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, i);
      if (scenario == Transverse) {
        plan.motion_velocity_x = 250.F;
        plan.motion_velocity_y = 10.F;
        obs.decoded_bbox = BBox{110, 123, 80, 40};
      }
      if (scenario == Strip) obs.decoded_bbox = BBox{108, 90, 64, 40};
      if (scenario == Merged) obs.decoded_bbox = BBox{60, 80, 160, 60};
      const auto out = c.finish_frame(plan, {obs}, std::nullopt);
      if (i == 2) {
        expect_true(!out.reacquired && !out.accepted, "one match cannot establish a passage");
      } else if (scenario == Transverse) {
        expect_true(!out.reacquired && !out.accepted && !out.template_transition &&
                        !out.search_hint && !out.recovery_confirmation_hits &&
                        std::string(out.recovery_reason) == "VEHICLE_PASSAGE_TRANSVERSE",
                    "a high score off the trajectory clears provisional confirmation");
      } else if (scenario == Strip || scenario == Merged) {
        expect_true(!out.reacquired && !out.accepted && !out.template_transition &&
                        std::string(out.recovery_reason) == (scenario == Strip
                            ? "VEHICLE_PASSAGE_PARTIAL" : "VEHICLE_PASSAGE_MERGED"),
                    "reject a partial or merged raw extent despite consistent bounded boxes");
      } else {
        expect_true(out.reacquired && out.accepted && c.recovery_probation_,
                    "ordinary confirmation still stages a template");
      }
    }
    if (scenario == Strip || scenario == Merged || scenario == Transverse) continue;
    if (!c.recovery_probation_ || c.recovery_rollback_.empty()) continue;
    c.recovery_rollback_.front().search_reference = MotionSnapshot{};
    if (scenario == Stationary)
      c.recovery_rollback_.front().search_reference->velocity_x = 250.F;
    for (int i = 4; i <= 6; ++i) {
      auto plan = c.begin_frame(i, 40 * i, false);
      auto a = reliable_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, i);
      auto b = reliable_observation(plan, TemplateKind::kStaged, plan.predicted_bbox, i);
      const bool weak = scenario == Early || (i == 6 && scenario != Normal && scenario != Stationary);
      if (weak) b.metrics.peak_margin = .03F;
      if (i == 6 && scenario == Split) b.bbox.x += 40;
      if (i == 6 && scenario == Camera) plan.vehicle_history_interrupted = true;
      const auto out = c.finish_frame(plan, {a, b}, std::nullopt);
      if (i < 6 && !weak) {
        expect_true(out.accepted && !out.template_transition, "hold a provisional template");
        continue;
      }
      if (scenario == Normal) {
        expect_true(out.accepted && out.template_action == TemplateAction::kNone && c.recovery_probation_,
                    "defer promotion while displacement remains unverified");
      } else if (scenario == Recover) {
        expect_true(out.accepted && !out.reacquired && out.selected_template == TemplateKind::kRecent &&
                        out.template_action == TemplateAction::kRollbackRecent &&
                        out.template_transition && out.template_transition->retain_recent,
                    "discard a weak trial after repeated reliable agreement without losing recent");
      } else if (scenario != Stationary) {
        expect_true(!out.accepted && !out.observation_valid && !out.reacquired &&
                        out.tracking_phase == TrackingPhase::kSuspected &&
                        out.template_action == TemplateAction::kNone && !out.template_transition,
                    "early, split or discontinuous trial cannot authorize the recent head");
      } else {
        expect_true(!out.accepted && out.tracking_phase == TrackingPhase::kSearching &&
                        out.template_action == TemplateAction::kRollbackRecent &&
                        out.template_transition && !out.template_transition->retain_recent &&
                        std::string(out.motion_gate_reason) == "VEHICLE_PASSAGE_STALLED",
                    "roll back a stalled trial and restore the pre-passage search");
      }
      break;
    }
  }
}

void test_vehicle_shortening() {
  using namespace nanotrack;
  ControllerConfig config;
  config.detector_profile.vocabulary = config.detector_vocabulary = DetectorVocabulary::kRoad3;
  config.detector_profile.staged = true;
  config.road3_vehicle_occlusion_guard = config.road3_vehicle_passage = true;
  config.recovery_requires_detector_support = config.motion_search_enabled = true;
  config.stable_frames_for_update = 100;
  expect_true(!config.road3_vehicle_extent_motion, "rear-motion recovery must be opt-in");
  for (int n = 0; n < 5; ++n) {
    auto cfg = config;
    cfg.road3_vehicle_extent_motion = n != 1;
    if (n == 4) cfg.motion_search_confidence_ms = 250;
    ResolvedControllerFixture c(cfg);
    const BBox seed{280, 90, 100, 50};
    c.initialize(seed, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    for (int id = 1; id <= 36; ++id) {
      const auto plan = c.begin_frame(id, id * 40, false);
      auto obs = reliable_observation(plan, TemplateKind::kRecent, seed, id);
      obs.metrics = {.999F, .96F, 12.F, 20.F, .50F};
      expect_true(c.finish_frame(plan, {obs}, std::nullopt).accepted, "warm vehicle baseline");
    }
    c.vehicle_history_.clear();
    for (int i = 0; i < 36; ++i) {
      const float width = 100 - 2.F * std::max(0, i - 28);
      c.vehicle_history_.observe((i + 1) * 40, {64.F + 6 * i, 90, width, 50});
    }
    auto plan = c.begin_frame(37, 1480, false);
    plan.vehicle_history_interrupted = n == 2;
    plan.vehicle_camera_input = n == 3;
    auto obs = reliable_observation(plan, TemplateKind::kRecent, seed, 37);
    obs.metrics = {.999F, .96F, 12.F, 17.F, .50F};
    obs.decoded_bbox = BBox{280, 90, 70, 50};
    const auto out = c.finish_frame(plan, {obs}, std::nullopt);
    if (n) {
      expect_true(!c.vehicle_passage_start_ && !c.vehicle_rear_motion_,
                  "disabled, interrupted, camera and stale histories do not start a passage");
      continue;
    }
    expect_true(!out.accepted && !out.reacquired && !out.observation_valid &&
                !out.motion_update_valid && !out.template_transition &&
                out.tracking_phase == TrackingPhase::kSearching &&
                std::string(out.motion_gate_reason) == "VEHICLE_REAR_MOTION" &&
                c.vehicle_rear_motion_ && c.search_motion_reference_ &&
                c.search_motion_reference_->velocity_evidence_timestamp_ms == 1120,
                "trailing geometry only supplies a search, without refreshing evidence");
    c.initialize(seed, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    expect_true(!c.vehicle_rear_motion_, "new target clears the previous motion hypothesis");
  }
}

void test_road3_vehicle_passage() {
  using namespace nanotrack;
  ControllerConfig config;
  config.detector_profile.vocabulary = config.detector_vocabulary = DetectorVocabulary::kRoad3;
  config.detector_profile.staged = true;
  config.road3_vehicle_occlusion_guard = true;
  config.recovery_requires_detector_support = config.motion_search_enabled = true;
  expect_true(!config.vehicle_passage_enabled(2), "passage is opt-in");
  config.road3_vehicle_passage = true;
  expect_true(config.vehicle_passage_enabled(2) && !config.vehicle_passage_enabled(0) &&
                  !config.vehicle_passage_enabled(1) && !config.vehicle_passage_enabled({}),
              "passage applies only to a recognized vehicle");
  config.recovery_requires_detector_support = false;
  expect_true(!config.vehicle_passage_enabled(2), "passage cannot bypass the detector");
  config.recovery_requires_detector_support = true;
  config.stable_frames_for_update = 100;
  {
    auto cfg = config;
    cfg.road3_vehicle_exit_guard = true;
    cfg.road3_vehicle_occlusion_trend = true;
    ResolvedControllerFixture c(cfg);
    const BBox edge{0, 90, 260, 80};
    SearchPlan plan;
    c.initialize(edge, 0, 0, {960, 480}, make_fixed_target_class(2, true));
    expect_true(!c.can_publish_prediction(plan, true), "do not coast a clipped vehicle");
    plan.camera_motion_applied = true;
    expect_true(c.can_publish_prediction(plan, true) && !c.can_publish_prediction(plan, false),
                "a camera projection requires fresh velocity");
    plan.camera_motion_applied = false;
    c.initialize(edge, 0, 0, {960, 480}, make_unknown_target_class(TargetClassReason::kNoMatch));
    expect_true(c.can_publish_prediction(plan, true), "do not classify a click by its geometry");
    plan.unclassified_long_roi = true;
    expect_true(!c.can_publish_prediction(plan, true), "measured long boxes can veto a prediction");
    plan.unclassified_long_roi = false;
    c.initialize(edge, 0, 0, {960, 480}, make_fixed_target_class(1, true));
    expect_true(c.can_publish_prediction(plan, true), "leave the rider path alone");
    c.initialize({350, 90, 260, 80}, 0, 0, {960, 480}, make_fixed_target_class(2, true));
    expect_true(c.can_publish_prediction(plan, true) && !c.can_publish_prediction(plan, false),
                "an interior prediction must be confident");
    ResolvedControllerFixture base(config);
    cfg.road3_vehicle_exit_margin = true;
    ResolvedControllerFixture margin(cfg);
    margin.initialize({350, 90, 260, 80}, 0, 0, {960, 480}, make_fixed_target_class(2, true));
    for (const auto& p : {BBox{1, 90, 260, 80}, BBox{699, 90, 260, 80},
                          BBox{11, 90, 100, 80}, BBox{849, 90, 100, 80}, BBox{}}) {
      plan.motion_predicted_bbox = p;
      expect_true(!margin.can_publish_prediction(plan, true) && c.can_publish_prediction(plan, true),
                  "block clipped predictions and narrow edge fragments only when enabled");
    }
    for (const auto& p : {BBox{13, 90, 100, 80}, BBox{3, 90, 100, 50}, BBox{2, 90, 260, 80}}) {
      plan.motion_predicted_bbox = p;
      expect_true(margin.can_publish_prediction(plan, true), "retain interior predictions");
    }
    plan.motion_predicted_bbox = {0, 90, 260, 80};
    plan.camera_motion_applied = true;
    expect_true(margin.can_publish_prediction(plan, true), "do not replace camera projection policy");
    base.initialize(edge, 0, 0, {960, 480}, make_fixed_target_class(2, true));
    expect_true(base.can_publish_prediction(plan, false), "historical configuration is unchanged");
  }
  for (const BBox edge : {BBox{0, 70, 80, 40}, BBox{720, 70, 80, 40},
                          BBox{120, 0, 80, 40}, BBox{120, 440, 80, 40}}) {
    ResolvedControllerFixture c(config);
    c.initialize(edge, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    expect_true(c.trusted_box_at_boundary(), "edge cannot supply a passage history");
    reject_frame(c, 1, 40);
    expect_true(c.trusted_box_at_boundary(), "a search must remember the last accepted edge");
  }
  for (int scenario = 0; scenario < 5; ++scenario) {
    ResolvedControllerFixture c(config);
    const BBox edge{0, 90, 100, 50};
    c.initialize(edge, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    for (int id = 1; id <= 10; ++id) {
      auto p = c.begin_frame(id, id * 40, false);
      auto obs = reliable_observation(p, TemplateKind::kRecent, edge, id);
      expect_true(c.finish_frame(p, {obs}, std::nullopt).accepted, "warm edge history");
    }
    for (int i = 0; i < 5; ++i)
      c.vehicle_exit_.observe({48.F - 12 * i, 90, 100, 50}, 240 + 40 * i, -300, 0, 800);
    const auto id = scenario == 1 ? 12 : 11;
    auto plan = c.begin_frame(id, id * 40, false);
    plan.camera_motion_applied = scenario == 2;
    plan.vehicle_camera_input = scenario == 3;
    auto obs = reliable_observation(plan, TemplateKind::kRecent, edge, id);
    obs.metrics = {.999F, .96F, 12.F, 20.F, .50F};
    obs.decoded_bbox = scenario == 4 ? BBox{0, 90, 70, 50} : BBox{0, 130, 100, 50};
    const auto out = c.finish_frame(plan, {obs}, std::nullopt);
    if (!scenario) {
      expect_true(!out.accepted && !out.control_valid && !out.observation_valid &&
                      !out.motion_control_authorized && !out.template_transition &&
                      std::string(out.motion_gate_reason) == "VEHICLE_LATERAL_EXIT" &&
                      c.vehicle_exit_.at_edge(),
                  "a lane jump after exit cannot be used for prediction, learning or control");
      c.initialize(edge, 0, 0, {800, 480}, make_fixed_target_class(2, true));
      expect_true(!c.vehicle_exit_.at_edge(), "do not inherit an older target's exit");
    } else {
      expect_true(std::string(out.motion_gate_reason) != "VEHICLE_LATERAL_EXIT" &&
                      (scenario == 4 || !c.vehicle_exit_.at_edge()),
                  "gap, camera input or a shrinking visible portion are separate cases");
    }
  }
  for (int scenario = 0; scenario < 5; ++scenario) {
    auto cfg = config;
    cfg.road3_vehicle_crossing_guard = scenario != 1;
    ResolvedControllerFixture c(cfg);
    const BBox box{280, 90, 100, 50};
    c.initialize(box, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    for (int id = 1; id <= 20; ++id)
      c.vehicle_history_.observe(id * 40, {80.F + 10 * (id - 1), 90, 100, 50});
    auto plan = c.begin_frame(1, 840, false);
    plan.vehicle_camera_input = scenario == 2;
    plan.vehicle_history_interrupted = scenario == 3;
    auto obs = reliable_observation(plan, TemplateKind::kRecent, box, 1);
    obs.decoded_bbox = BBox{280, 135, 100, 50};
    ControllerOutput response;
    response.response_psr_relative_delta = -.35F;
    response.response_apce_relative_delta = scenario == 4 ? -.08F : -.35F;
    bool rear = false, transverse = false, entry = false;
    const auto fit = c.vehicle_passage(plan, obs, response, rear, transverse, entry);
    expect_true(!rear && !entry && transverse == (scenario == 0) && fit.has_value() == (scenario == 0),
                "a cross-track switch requires stable history, a dual response dip and no camera");
  }
  for (int scenario = 0; scenario < 6; ++scenario) {
    auto cfg = config;
    if (scenario == 1) cfg.road3_vehicle_passage = false;
    ResolvedControllerFixture c(cfg);
    const BBox box{280, 90, 100, 50};
    c.initialize(box, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    for (int id = 1; id <= 20; ++id) {
      const auto plan = c.begin_frame(id, id * 40, false);
      auto obs = reliable_observation(plan, TemplateKind::kRecent, box, id);
      obs.metrics = {.999F, .96F, 12.F, 20.F, .50F};
      expect_true(c.finish_frame(plan, {obs}, std::nullopt).accepted, "warm response history");
    }
    // Isolate the passage decision from ordinary box and response smoothing.
    c.vehicle_history_.clear();
    for (int i = 0; i < 20; ++i)
      c.vehicle_history_.observe((i + 1) * 40,
          {120.F + 10 * (i < 16 ? i : 16), 90, 100, 50});
    auto plan = c.begin_frame(21 + (scenario == 2), 840, false);
    plan.vehicle_history_interrupted = scenario == 3;
    if (scenario == 4) plan.camera_motion_applied = true;
    auto obs = reliable_observation(plan, TemplateKind::kRecent, box, 21);
    obs.metrics = {.999F, .94F, 10.F, 16.F, .45F};
    if (scenario != 5) obs.decoded_bbox = box;
    const auto out = c.finish_frame(plan, {obs}, std::nullopt);
    if (scenario != 0) {
      expect_true(!c.vehicle_passage_start_ && std::string(out.motion_gate_reason) != "VEHICLE_PASSAGE",
                  "disabled, discontinuous, camera or missing raw input prevents takeover");
      continue;
    }
    expect_true(!out.accepted && !out.reacquired && !out.observation_valid &&
                    !out.motion_update_valid && !out.template_transition &&
                    out.tracking_phase == TrackingPhase::kSearching &&
                    c.vehicle_passage_start_ == 840 && c.loss_start_ms_ == 840 &&
                    c.search_motion_reference_ &&
                    c.search_motion_reference_->velocity_evidence_timestamp_ms == 680,
                "a partial high score triggers search without an observation or new velocity evidence");
    auto probe = c.begin_frame(22, 880, false);
    expect_true(c.following_passage(probe, 800), "the new loss uses the trusted trajectory");
    probe.vehicle_history_interrupted = true;
    expect_true(!c.following_passage(probe, 800), "camera or gap cancels the trajectory gate");
    c.finish_frame(probe, {}, std::nullopt);
    expect_true(!c.vehicle_passage_start_ && !c.vehicle_history_.trend(920),
                "history is invalidated by a discontinuous search frame");
    c.initialize(box, 0, 0, {800, 480}, make_fixed_target_class(2, true));
    expect_true(!c.vehicle_passage_start_ && !c.vehicle_clean_trend_ && !c.vehicle_transverse_, "clear previous target state");
  }
}

void test_road3_vehicle_fragment_history() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.motion_search_enabled = true;
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.road3_vehicle_occlusion_guard = true;
  cfg.road3_vehicle_high_score_guard = true;
  cfg.stable_frames_for_update = 50;
  const BBox box{100, 90, 60, 50};
  const ResponseMetrics clean{.9999F, .94F, 10.F, 20.F, .50F};
  const auto boundary = [&](int test) {
    auto config = cfg;
    config.road3_vehicle_fragment_entry_guard = true;
    config.road3_vehicle_border_strip_guard = test != 2;
    config.road3_vehicle_tight_output = test >= 10 && test != 12;
    config.road3_vehicle_resume_fit = test >= 13;
    ResolvedControllerFixture c(config);
    // At the edge the public box is clipped, but the frozen predictor
    // retains the pre-occlusion height.
    const BBox seed = test < 6 || test >= 10 ? BBox{100, 452, 60, 28} : box;
    c.initialize(seed, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    const int warm = config.occlusion_reference_window;
    for (int i = 1; i <= warm; ++i) {
      const auto p = c.begin_frame(i, i * 40, false);
      auto sample = reliable_observation(p, TemplateKind::kRecent, seed, i);
      sample.metrics = clean;
      expect_true(c.finish_frame(p, {sample}, std::nullopt).accepted, "warm road3 recovery");
    }
    const int id = warm + 1, ts = id * 40;
    auto plan = c.begin_frame(id, ts, false);
    auto obs = reliable_observation(plan, TemplateKind::kRecent, seed, id);
    obs.metrics = clean;
    if (test < 6) {
      plan.motion_predicted_bbox = {100, 430, 60, 50};
      c.motion_freeze_since_ms_ = ts - config.uncertain_ms + (test == 3);
      c.motion_frozen_response_reference_ = ResponseReference{10, 20, .50F};
      obs.metrics.raw_score = test == 5 ? .99F : .98F;
      obs.metrics.peak_margin = .12F;
      obs.decoded_bbox = BBox{94, test == 4 ? 440.F : 453.F, test == 0 ? 72.F : 63.F, 27};
      const auto out = c.finish_frame(plan, {obs}, std::nullopt);
      if (test < 2) {
        expect_true(!out.accepted && !out.template_transition && !out.motion_update_valid &&
                        out.tracking_phase == TrackingPhase::kSearching &&
                        std::string(out.motion_gate_reason) == "VEHICLE_BORDER_FRAGMENT",
                    "reject sustained flattened border strip before reanchoring");
      } else if (test == 5) {
        expect_true(out.accepted, "border alone cannot suppress a valid observation");
      } else {
        expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                        std::string(out.motion_gate_reason) == "VEHICLE_EXTENT_RESPONSE_DROP",
                    "an unconfirmed strip retains the original tentative response path");
      }
      return;
    }
    if (test >= 13) {
      c.motion_freeze_since_ms_ = ts - config.uncertain_ms;
      c.motion_frozen_response_reference_ = ResponseReference{10, 20, .50F};
      for (int j = 0; j < 3; ++j) {
        auto p = j ? c.begin_frame(id+j, ts+j*40, false) : plan;
        p.motion_predicted_bbox = {100, 430, 60, 50};
        auto sample = reliable_observation(p, TemplateKind::kRecent, seed, p.frame_id);
        sample.metrics = clean;
        sample.metrics.peak_margin = test == 14 ? .06F : .11F;
        sample.decoded_bbox = BBox{test == 15 ? 110.F : 96.F, 453, 68, 27};
        if (test != 16)
          sample.edge_clip = TrackerObservation::EdgeClip{BBox{sample.decoded_bbox->x,453,68,44}, seed, true};
        const auto out = c.finish_frame(p, {sample}, std::nullopt);
        if (test != 13 || j == 2) {
          expect_true(!out.accepted && std::string(out.motion_gate_reason) == "VEHICLE_BORDER_FRAGMENT",
                      "weak, shifted or persistent edge evidence still enters search");
          return;
        }
        expect_true(out.accepted && !out.template_transition && !out.motion_update_valid,
                    "short aligned edge clipping preserves the observation without learning");
      }
    }
    if (test >= 10) {
      const auto strip = [&](SearchPlan p) {
        p.motion_predicted_bbox = {100, 430, 60, 50};
        auto sample = reliable_observation(p, TemplateKind::kRecent, seed, p.frame_id);
        sample.metrics = clean;
        sample.metrics.peak_margin = .08F;
        sample.decoded_bbox = BBox{94, 453, 72, 27};
        return c.finish_frame(p, {sample}, std::nullopt);
      };
      const auto first = strip(plan);
      expect_true(std::string(first.motion_gate_reason) != "VEHICLE_BORDER_FRAGMENT",
                  "one edge response cannot confirm a strip");
      const int next = id + (test == 11 ? 2 : 1);
      const auto second = strip(c.begin_frame(next, next * 40, false));
      expect_true((std::string(second.motion_gate_reason) == "VEHICLE_BORDER_FRAGMENT") == (test == 10) &&
                      (test != 10 || (!second.accepted && !second.template_transition &&
                                      !second.motion_update_valid &&
                                      second.tracking_phase == TrackingPhase::kSearching &&
                                      second.control_source == ControlSource::kMotionSearch)),
                  "adjacent ambiguous high-score edge strips require tight guard " + std::to_string(test));
      return;
    }
    c.vehicle_extent_.previous.fill(box);
    c.vehicle_extent_.count = 3;
    c.vehicle_extent_.last_peak_drop = true;
    c.vehicle_extent_.deferred_search = test == 7;
    c.unaccepted_since_ms_ = ts - config.uncertain_ms;
    plan.tracking_phase = TrackingPhase::kSuspected;
    plan.visual_local_verified = test != 8;
    plan.motion_velocity_age_ms = test == 9 ? config.motion_search_confidence_ms + 1 : 40;
    obs.decoded_bbox = BBox{100, 93, 60, 44};
    obs.metrics.peak_margin = .42F;
    const auto out = c.finish_frame(plan, {obs}, std::nullopt);
    expect_true(!out.accepted && !out.template_transition && !out.motion_update_valid &&
                    (test == 6 ? out.tracking_phase == TrackingPhase::kSuspected &&
                                     c.vehicle_extent_.deferred_search && !out.control_valid
                               : out.tracking_phase == TrackingPhase::kSearching),
                "defer a tentative local probe at most once with fresh motion " + std::to_string(test));
  };
  for (int test = 0; test < 17; ++test) boundary(test);
  enum class Case { kFragment, kTentative, kOff, kStable, kWider, kOnePeak,
                    kLowerApce, kFrameGap, kTimeGap, kMissing, kEdge,
                    kTrial, kGeometrySearch, kVisualSearch };
  const auto run = [&](Case scenario) {
    auto config = cfg;
    if (scenario == Case::kOff) config.road3_vehicle_high_score_guard = false;
    ResolvedControllerFixture c(config);
    c.initialize(box, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    const int warm = config.occlusion_reference_window;
    for (int id = 1; id <= warm; ++id) {
      const auto plan = c.begin_frame(id, id * 40, false);
      auto obs = reliable_observation(plan, TemplateKind::kRecent, box, id);
      obs.metrics = clean;
      expect_true(c.finish_frame(plan, {obs}, std::nullopt).accepted,
                  "fragment test warms the response reference without raw extents");
    }
    // Hold the bounded tracker box constant. The decoder alone sees a
    // shrinking strip with a strong score and two weaker peak margins.
    for (int i = 0; i < 4; ++i) {
      const bool last = i == 3;
      const int id = warm + i + 1 + (last && scenario == Case::kFrameGap);
      const auto timestamp = (warm + i + 1) * 40 +
          (last && scenario == Case::kTimeGap ? config.motion_max_dt_ms : 0);
      if (last && scenario == Case::kTrial) c.recent_probation_ = true;
      auto plan = c.begin_frame(id, timestamp, false);
      if (last && scenario == Case::kVisualSearch) plan.visual_occlusion_search = true;
      if (scenario == Case::kTentative) {
        if (i == 2) plan.visual_local_verified = true;
        if (last) plan.suspected_detector_guard = true;
      }
      auto obs = reliable_observation(plan, TemplateKind::kRecent, box, id);
      obs.metrics = clean;
      if (last || (i == 2 && scenario != Case::kOnePeak)) obs.metrics.peak_margin = .42F;
      if (last && scenario == Case::kLowerApce) obs.metrics.apce = 19.F;
      const float width = i == 1 && scenario == Case::kWider ? 65.F : 60.F;
      const float height = scenario == Case::kStable ? 50.F : 50.F - i * 2.F;
      obs.decoded_bbox = BBox{130 - width / 2, 115 - height / 2, width, height};
      if (i == 1 && scenario == Case::kMissing) obs.decoded_bbox.reset();
      if (i == 1 && scenario == Case::kEdge) obs.decoded_bbox->x = 2.F;
      if (last && scenario == Case::kGeometrySearch) obs.bbox.x = 440;
      std::vector<TrackerObservation> heads{obs};
      if (last && scenario == Case::kTrial) {
        heads.push_back(obs);
        heads.back().template_kind = TemplateKind::kStaged;
      }
      const auto out = c.finish_frame(plan, heads, std::nullopt);
      const bool fragment = std::string(out.motion_gate_reason) == "VEHICLE_FRAGMENT_HISTORY";
      if (!last) {
        expect_true(!fragment && (scenario == Case::kTentative && i == 2
                        ? out.tracking_phase == TrackingPhase::kSuspected : out.accepted),
                    "fragment protection needs four contiguous raw observations");
      } else if (scenario == Case::kFragment || scenario == Case::kTentative) {
        expect_true(fragment && !out.accepted && !out.trusted_for_state_update &&
                        !out.motion_update_valid && !out.control_valid && !out.template_transition &&
                        out.tracking_phase == TrackingPhase::kSuspected &&
                        c.last_trusted_timestamp_ms_ == (warm + (scenario == Case::kTentative ? 2 : 3)) * 40,
                    "high-score fragments cannot reanchor, steer or train the tracker");
      } else if (scenario == Case::kGeometrySearch || scenario == Case::kVisualSearch) {
        expect_true(!fragment && !out.accepted && out.tracking_phase == TrackingPhase::kSearching,
                    "the history guard cannot downgrade an existing search to suspicion");
      } else {
        expect_true(!fragment && out.accepted,
                    "ordinary acceptance remains available in fragment counterexample " +
                        std::to_string(static_cast<int>(scenario)));
      }
    }
  };
  for (const auto test : {Case::kFragment, Case::kTentative, Case::kOff, Case::kStable,
                          Case::kWider, Case::kOnePeak, Case::kLowerApce, Case::kFrameGap,
                          Case::kTimeGap, Case::kMissing, Case::kEdge, Case::kTrial,
                          Case::kGeometrySearch, Case::kVisualSearch}) run(test);

  // Test the spread predicate separately. A sudden change from 60x50 to
  // 72x30 can independently fail the tracker's size and aspect gates.
  const auto spread = [&](bool frozen, bool repeated, float margin) {
    ResolvedControllerFixture c(cfg);
    c.initialize(box, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    const auto plan = c.begin_frame(1, 40, false);
    auto obs = reliable_observation(plan, TemplateKind::kRecent, box, 1);
    obs.metrics = clean;
    obs.metrics.peak_margin = margin;
    obs.decoded_bbox = BBox{94, 100, 72, 30};
    const ResponseReference ref{10, 20, .50F};
    c.vehicle_extent_.previous = {box, box, repeated ? *obs.decoded_bbox : box};
    c.vehicle_extent_.count = 3;
    if (frozen) {
      c.motion_freeze_since_ms_ = 0;
      c.motion_frozen_response_reference_ = ref;
    }
    return c.vehicle_fragment(plan, obs, ref);
  };
  expect_true(spread(true, true, .2F), "a frozen spreading strip is suspicious even at high score");
  expect_true(!spread(false, true, .2F) && !spread(true, false, .2F) &&
              !spread(true, true, .25F), "spread requires freeze, repetition and peak loss");
}

void test_road3_vehicle_shrink_continuity() {
  using namespace nanotrack;
  enum class Case { kContinuous, kOff, kPresenceOnly, kMissingExtent, kRawJump, kBoxJump,
                    kFlattened, kTooWide, kTooShort, kTooNarrow, kNoStrongMatch,
                    kNoVelocity, kStaleVelocity, kStaleTrust };
  const BBox box{100, 90, 60, 50};
  const auto run = [&](Case test) {
    ControllerConfig cfg;
    cfg.motion_search_enabled = true;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.suspected_detector_guard_enabled = true;
    cfg.road3_vehicle_occlusion_guard = true;
    cfg.road3_vehicle_high_score_guard = true;
    cfg.road3_vehicle_shrink_continuity = test != Case::kOff;
    cfg.stable_frames_for_update = 50;
    cfg.uncertain_ms = 200;
    if (test == Case::kStaleTrust) cfg.motion_search_confidence_ms = cfg.uncertain_ms + 40;
    ResolvedControllerFixture c(cfg);
    c.initialize(box, 0, 0, {640, 480}, make_fixed_target_class(2, true));
    const int warm = cfg.occlusion_reference_window;
    for (int id = 1; id <= warm; ++id) {
      auto plan = c.begin_frame(id, id * 40, false);
      auto obs = reliable_observation(plan, TemplateKind::kRecent, box, id);
      obs.metrics = {.9999F, .94F, 10.F, 20.F, .50F};
      expect_true(c.finish_frame(plan, {obs}, std::nullopt).accepted, "warm vehicle shrink reference");
    }
    // At 200 ms the decoded height falls below 90% of the frozen prediction.
    // The bounded observation and raw extent are independent continuity checks.
    const int expiry = cfg.uncertain_ms / 40;
    const bool timeout = test == Case::kStaleVelocity || test == Case::kStaleTrust;
    const int last = expiry + (test == Case::kContinuous ? 3 : timeout ? 1 : 0);
    for (int i = 0; i <= last; ++i) {
      const int id = warm + 1 + i;
      const std::string label = " case=" + std::to_string(static_cast<int>(test)) +
                                " frame=" + std::to_string(id);
      auto plan = c.begin_frame(id, id * 40, false);
      plan.suspected_detector_presence = true;
      plan.suspected_detector_guard = test != Case::kPresenceOnly || i != last;
      plan.vehicle_shrink_supported = plan.suspected_detector_guard &&
          test != Case::kNoStrongMatch && !(test == Case::kContinuous && i == last);
      plan.motion_velocity_age_ms = 40;
      if (test == Case::kStaleVelocity && i >= expiry)
        plan.motion_velocity_age_ms = cfg.motion_search_confidence_ms + (i - expiry);
      auto obs = reliable_observation(plan, TemplateKind::kRecent, box, id);
      obs.metrics = {.65F, .60F, 10.F, 20.F, .20F};
      float w = 52.F - i, h = 49.F - i;
      if (test == Case::kTooNarrow) w = 29;
      if (test == Case::kTooShort) { w = 36; h = 32; }
      if (i == expiry) {
        if (test == Case::kFlattened) { w = 56; h = 40; }
        if (test == Case::kTooWide) w = .95F * box.width;
        if (test == Case::kBoxJump) obs.bbox.x += 18;
        if (test == Case::kNoVelocity) plan.motion_velocity_age_ms = -1;
      }
      // After two probes the Recent score can dip below the weak floor.
      // Allow modest aspect changes, then remove only the strong raw match.
      if (test == Case::kContinuous && i >= expiry + 2) {
        w = 50;
        h = 40;
        obs.metrics.raw_score = .30F;
      }
      if (test != Case::kMissingExtent || i != expiry - 1) {
        obs.decoded_bbox = BBox{130 - w / 2, 115 - h / 2, w, h};
        // One agreeing pair cannot compensate for a jump two frames back.
        if (test == Case::kRawJump && i == expiry - 2) obs.decoded_bbox->x += 16;
      }
      const auto out = c.finish_frame(plan, {obs}, std::nullopt);
      expect_true(!out.accepted && !out.observation_valid && !out.trusted_for_state_update &&
                      !out.motion_update_valid && !out.motion_correction_applied &&
                      !out.template_transition && out.template_action == TemplateAction::kNone &&
                      c.last_trusted_timestamp_ms_ == warm * 40,
                  "shrink evidence never trains or updates trusted state" + label);
      if (i == last) {
        expect_true(out.tracking_phase == TrackingPhase::kSearching &&
                        std::string(out.motion_gate_reason) == "VEHICLE_EXTENT_RESPONSE_DROP",
                    "search immediately when shrink evidence fails or expires" + label);
      } else {
        const bool probe = std::string(out.motion_gate_reason) == "VEHICLE_SHRINK_PROBE";
        expect_true(out.tracking_phase == TrackingPhase::kSuspected && !out.control_valid &&
                        probe == (i >= expiry) && c.unaccepted_since_ms_ == (warm + 1) * 40,
                    "keep a provisional crop without restarting the timer" + label);
        if (probe) {
          const auto ref = c.response_baseline_.evaluate(obs.metrics).reference;
          expect_true(c.tentative_control_ && c.tentative_control_->crop_eligible &&
                          out.observation_present && !out.reacquired &&
                          out.control_source == ControlSource::kNone &&
                          ref && ref->peak_margin == .50F && c.current_bbox().height == box.height,
                      "preserve the local crop only, never learn the weak response" + label);
        }
      }
    }
  };
  for (auto test : {Case::kContinuous, Case::kOff, Case::kPresenceOnly, Case::kMissingExtent,
                    Case::kRawJump, Case::kBoxJump, Case::kFlattened, Case::kTooWide,
                    Case::kTooShort, Case::kTooNarrow, Case::kNoStrongMatch, Case::kNoVelocity,
                    Case::kStaleVelocity, Case::kStaleTrust}) run(test);
}

void test_recognized_response_entry_threshold() {
  using namespace nanotrack;
  expect_true(default_controller_config("visible").recognized_suspect_min_failed_metrics == 3,
              "recognized targets use three distinct response failures by default");
  const BBox box{100, 80, 30, 30};
  const ResponseMetrics clean{0.95F, 0.94F, 8.0F, 18.0F, 0.30F};
  const auto step = [&](ResolvedControllerFixture& c, int id,
                        const ResponseMetrics& metrics, BBox observed) {
    auto plan = c.begin_frame(id, id * 40, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent,
                                             observed, id);
    observation.metrics = metrics;
    return c.finish_frame(plan, {observation}, std::nullopt);
  };
  for (int threshold = 1; threshold <= 3; ++threshold) {
    ControllerConfig cfg;
    cfg.recognized_suspect_min_failed_metrics = threshold;
    cfg.reliable_psr = 4.2F;
    cfg.weak_psr = 4.0F;
    cfg.reliable_apce = 8.0F;
    cfg.reliable_peak_margin = 0.04F;
    cfg.weak_peak_margin = 0.02F;
    auto established = make_fixed_target_class(2, true);
    established.status = TargetClassStatus::kEstablished;
    for (const auto& target : {make_fixed_target_class(2, true), established}) {
      for (int mask = 0; mask < 16; ++mask) {
        ResolvedControllerFixture c(cfg);
        c.initialize(box, 0, 0, {400, 300}, target);
        auto m = clean;
        if (mask & 1) m.raw_score = 0.70F;
        if (mask & 2) m.psr = 4.1F;
        if (mask & 4) m.apce = 7.0F;
        if (mask & 8) m.peak_margin = 0.03F;
        int count = 0;
        for (int bit = 1; bit <= 8; bit <<= 1) count += (mask & bit) != 0;
        auto out = step(c, 1, m, box);
        const TrackingPhase expected_phase = count < threshold
            ? TrackingPhase::kTracking
            : threshold == 1 && count > 1
                ? TrackingPhase::kSearching : TrackingPhase::kSuspected;
        expect_true(out.accepted == (count < threshold) &&
                        out.tracking_phase == expected_phase,
                    "recognized absolute-response entry follows configured vote count");
        if (count > 0 && count < threshold) {
          expect_true(out.quality == QualityLevel::kWeak &&
                          c.stable_frames_ == 0 &&
                          !c.response_baseline_.evaluate(m).reference,
                      "subthreshold recognized response preserves weak quality and pauses learning");
        }
      }
    }
    if (threshold == 3) {
      ResolvedControllerFixture c(cfg);
      c.initialize(box, 0, 0, {400, 300}, make_fixed_target_class(2, true));
      auto one = clean; one.psr = 4.1F;
      for (int id = 1; id <= 30; ++id) {
        auto out = step(c, id, one, box);
        expect_true(out.accepted && c.stable_frames_ == 0,
                    "persistent single metric failure does not build learning history");
      }
      auto two = one; two.apce = 7.0F;
      c.response_baseline_.observe_trusted(clean);
      for (int i = 1; i < cfg.occlusion_reference_window; ++i)
        c.response_baseline_.observe_trusted(clean);
      auto relative = step(c, 31, two, box);
      expect_true(relative.accepted &&
                      relative.tracking_phase == TrackingPhase::kTracking &&
                      c.stable_frames_ == 0,
                  "two absolute/relative failures remain direct but pause learning");
      auto three = two; three.peak_margin = 0.03F;
      auto entered = step(c, 32, three, box);
      expect_true(!entered.accepted &&
                      entered.tracking_phase == TrackingPhase::kSuspected,
                  "three distinct response failures enter SUSPECTED");
      c.initialize(box, 0, 0, {400, 300}, make_fixed_target_class(2, true));
      auto weak_floor = one; weak_floor.raw_score = 0.54F;
      expect_true(!step(c, 1, weak_floor, box).accepted,
                  "weak score floor cannot be bypassed by recognized vote count");
      c.initialize(box, 0, 0, {400, 300}, make_fixed_target_class(2, true));
      expect_true(!step(c, 1, one, {300, 80, 30, 30}).accepted,
                  "geometry rejection cannot be bypassed by recognized vote count");
    }
  }
}

void test_recognized_apce_only_acute_dip_and_9323_metrics() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.recognized_suspect_min_failed_metrics = 3;
  const BBox box{100, 80, 30, 30};
  const ResponseMetrics clean{0.999F, 0.97F, 8.2F, 18.5F, 0.47F};
  const auto run = [&](ResponseMetrics metrics) {
    ResolvedControllerFixture c(cfg);
    c.initialize(box, 0, 0, {400, 300}, make_fixed_target_class(2, true));
    for (int i = 0; i < cfg.occlusion_min_reference_samples; ++i)
      c.response_baseline_.observe_trusted(clean);
    const auto plan = c.begin_frame(1, 40, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent, box, 1);
    observation.metrics = metrics;
    const auto result = c.finish_frame(plan, {observation}, std::nullopt);
    return std::make_pair(result, c.stable_frames_);
  };
  const auto margin_dip = run({0.999684F, 0.970609F, 5.949154F,
                               17.131416F, 0.009363F});
  expect_true(margin_dip.first.accepted &&
                  margin_dip.first.tracking_phase == TrackingPhase::kTracking &&
                  margin_dip.first.quality == QualityLevel::kWeak &&
                  margin_dip.second == 0,
              "9323 PSR plus margin drop retains recognized target without learning");
  const auto psr_dip = run({0.999F, 0.97F, 3.5F, 18.5F, 0.47F});
  expect_true(psr_dip.first.accepted && psr_dip.second == 0,
              "single acute PSR dip does not enter SUSPECTED");
  const auto apce_floor = run({0.999F, 0.97F, 8.2F, 3.5F, 0.47F});
  expect_true(!apce_floor.first.accepted &&
                  apce_floor.first.tracking_phase == TrackingPhase::kSuspected,
              "single APCE floor failure remains an acute SUSPECTED trigger");
  const auto apce_relative = run({0.999F, 0.97F, 8.2F, 12.0F, 0.47F});
  expect_true(!apce_relative.first.accepted &&
                  apce_relative.first.tracking_phase == TrackingPhase::kSuspected,
              "single severe APCE relative drop remains an acute SUSPECTED trigger");
  const auto score_floor = run({0.50F, 0.50F, 8.2F, 18.5F, 0.47F});
  expect_true(!score_floor.first.accepted,
              "raw-score floor remains a hard failure");
}

void test_unknown_three_metric_entry_and_recovery() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.unknown_response_grace_ms = 1500;
  cfg.unknown_response_recovery_ms = 60;
  cfg.unknown_suspect_min_failed_metrics = 3;
  cfg.reliable_score = 0.80F;
  cfg.reliable_psr = 4.2F;
  cfg.weak_psr = 4.0F;
  cfg.reliable_apce = 8.0F;
  cfg.reliable_peak_margin = 0.04F;
  const BBox box{100, 80, 30, 30};
  const ResponseMetrics clean{0.95F, 0.94F, 8.0F, 18.0F, 0.30F};
  const auto unknown = make_unknown_target_class(TargetClassReason::kNoMatch);
  const auto step = [&](ResolvedControllerFixture& c, int id,
                        const ResponseMetrics& metrics, BBox observed) {
    auto plan = c.begin_frame(id, id * 40, false);
    auto observation = reliable_observation(plan, TemplateKind::kRecent,
                                             observed, id);
    observation.metrics = metrics;
    return c.finish_frame(plan, {observation}, std::nullopt);
  };
  for (int mask = 0; mask < 16; ++mask) {
    ResolvedControllerFixture c(cfg);
    c.initialize(box, 0, 0, {400, 300}, unknown);
    auto metrics = clean;
    if (mask & 1) metrics.raw_score = 0.70F;
    if (mask & 2) metrics.psr = 3.9F;
    if (mask & 4) metrics.apce = 3.0F;
    if (mask & 8) metrics.peak_margin = 0.001F;
    int count = 0;
    for (int bit = 1; bit <= 8; bit <<= 1) count += (mask & bit) != 0;
    const auto output = step(c, 1, metrics, box);
    expect_true(output.unknown_failed_metric_count == count,
                "three-vote policy counts distinct failed metrics");
    expect_true(count < 3
                    ? output.accepted &&
                          output.tracking_phase == TrackingPhase::kTracking &&
                          output.unknown_learning_paused == (count > 0)
                    : !output.accepted && output.unknown_grace_active &&
                          output.tracking_phase == TrackingPhase::kSuspected,
                "three-vote policy enters SUSPECTED only at three failures");
  }
  ResolvedControllerFixture c(cfg);
  c.initialize(box, 0, 0, {400, 300}, unknown);
  auto three = clean;
  three.raw_score = 0.70F;
  three.psr = 3.9F;
  three.apce = 3.0F;
  auto two = three;
  two.apce = clean.apce;
  expect_true(step(c, 1, three, box).unknown_grace_active,
              "three failures begin grace");
  expect_true(step(c, 2, two, box).unknown_grace_active &&
                  step(c, 3, two, box).unknown_grace_active,
              "two-failure recovery still needs a continuous interval");
  const auto recovered = step(c, 4, two, box);
  expect_true(recovered.accepted && recovered.unknown_learning_paused &&
                  std::string(recovered.unknown_grace_exit_reason) ==
                      "RECOVERED_THREE_METRIC",
              "two failing metrics recover after 60 ms but pause learning");
  c.initialize(box, 0, 0, {400, 300}, unknown);
  auto floor = two;
  floor.raw_score = 0.54F;
  expect_true(std::string(step(c, 1, floor, box).unknown_grace_exit_reason) ==
                  "SCORE_FLOOR",
              "raw score floor remains a hard gate");
  c.initialize(box, 0, 0, {400, 300}, unknown);
  expect_true(std::string(step(c, 1, two, {300, 80, 30, 30})
                  .unknown_grace_exit_reason) == "GEOMETRY",
              "geometry remains a hard gate");
}

void test_camera_search_hint_is_provisional_and_consistent() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.motion_search_enabled = true;
  cfg.recovery_requires_detector_support = true;
  cfg.recovery_confident_motion_gate_enabled = true;
  cfg.recovery_motion_gate_growth_enabled = true;
  ResolvedControllerFixture controller(cfg);
  controller.initialize({40,40,20,20},0,0,{640,480},make_fixed_target_class(2,true));
  SearchMotionHint hint{{140,90,20,20},0,40,10,-5};
  auto plan=controller.begin_frame(1,40,false,hint);
  expect_true(!plan.camera_motion_applied, "camera does not replace ordinary tracking prediction");
  controller.finish_frame(plan,{},std::nullopt);
  hint.timestamp_ms=80;
  plan=controller.begin_frame(2,80,false,hint);
  expect_true(plan.camera_motion_applied && plan.motion_velocity_age_ms==80 &&
              plan.motion_prediction_confident && plan.predicted_bbox.x==140 &&
              plan.motion_predicted_bbox.y==90,
              "camera hint supplies search crop and motion reference with original age");
  auto out=controller.finish_frame(plan,{},std::nullopt);
  expect_true(!out.accepted && !out.observation_valid && !out.reacquired,
              "camera hint never becomes a tracker observation");
  expect_true(out.tracking_bbox.x==140 && out.control_bbox.y==90 &&
              out.motion_velocity_x==10 && out.motion_velocity_y==-5,
              "unaccepted output uses same camera motion geometry and velocity");
  hint.timestamp_ms=120;
  plan=controller.begin_frame(3,120,false,hint);
  expect_true(plan.camera_motion_applied, "camera applies before aborted search");
  controller.abort_frame();
  plan=controller.begin_frame(3,120,false);
  expect_true(!plan.camera_motion_applied && plan.motion_predicted_bbox.x<100,
              "hint does not overwrite the ordinary motion estimator or rollback checkpoint");
  controller.finish_frame(plan,{},std::nullopt);
  hint.timestamp_ms=160;
  hint.source_timestamp_ms=-cfg.motion_search_confidence_ms;
  plan=controller.begin_frame(4,160,false,hint);
  expect_true(!plan.camera_motion_applied &&
                  plan.motion_predicted_bbox.x < 100,
              "an old target velocity cannot redirect search from a current camera frame");
  controller.abort_frame();
}

void test_search_wait_includes_continuous_unaccepted_frames() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled=true;
  config.occlusion_min_reference_samples=3;
  config.suspicion_enter_ms=80;
  config.suspicion_clear_ms=80;
  config.uncertain_ms=120;
  config.search_reacquisition_min_age_ms=400;
  config.stable_frames_for_update=50;
  config.recovery_requires_detector_support=true;
  config.recovery_confirmation_required=3;
  const BBox box{70,50,30,30};
  const ResponseMetrics healthy{.98F,.96F,20,30,.28F};
  const ResponseMetrics degraded{.98F,.96F,11,16,.15F};
  auto track=[&](ResolvedControllerFixture& controller,std::uint64_t id,const ResponseMetrics& metrics) {
    const auto plan=controller.begin_frame(id,id*40,false);
    auto recent=reliable_observation(plan,TemplateKind::kRecent,box,id);
    recent.metrics=metrics;
    std::vector<TrackerObservation> observations{recent};
    if(plan.template_run_mode==TemplateRunMode::kRecentAndSafe)
      observations.push_back(rejected_observation(plan,TemplateKind::kSafe,box,id));
    return controller.finish_frame(plan,observations,std::nullopt);
  };
  ResolvedControllerFixture controller(config);
  controller.initialize(box,0,0,{320,240},make_fixed_target_class(2,true));
  for(std::uint64_t id=1;id<=3;++id) expect_true(track(controller,id,healthy).accepted,
      "wait fixture starts with accepted observations");
  for(std::uint64_t id=4;id<=9;++id) {
    const auto out=track(controller,id,degraded);
    expect_true(!out.accepted && (id<9 ? out.tracking_phase==TrackingPhase::kSuspected :
        out.tracking_phase==TrackingPhase::kSearching),"wait fixture has continuous rejection before search");
  }
  expect_true(!controller.search_reacquisition_eligible(559) &&
              controller.search_reacquisition_eligible(560),
              "400ms wait starts at the first unaccepted frame, not again at SEARCH");
  for(std::uint64_t id=10;id<=14;++id) {
    const auto plan=controller.begin_frame(id,id*40,false);
    const auto out=controller.finish_frame(plan,{},std::nullopt);
    expect_true(!out.accepted && !out.reacquired,"elapsed wait alone never accepts a target");
    expect_true(out.recovery_wait_credit_ms==200,"diagnostic reports pre-search time only");
  }
  controller.initialize(box,19,760,{320,240},make_fixed_target_class(2,true));
  reject_frame(controller,20,800);
  expect_true(!controller.search_reacquisition_eligible(1199) &&
              controller.search_reacquisition_eligible(1200),
              "reinitialization and direct SEARCH retain the original 400ms wait");

  ResolvedControllerFixture cleared(config);
  cleared.initialize(box,0,0,{320,240},make_fixed_target_class(2,true));
  for(std::uint64_t id=1;id<=3;++id) track(cleared,id,healthy);
  for(std::uint64_t id=4;id<=6;++id) track(cleared,id,degraded);
  for(std::uint64_t id=7;id<=9;++id) {
    const auto out=track(cleared,id,healthy);
    if(id==9) expect_true(out.accepted,"healthy tracking clears the tentative episode");
  }
  reject_frame(cleared,10,400);
  expect_true(!cleared.search_reacquisition_eligible(799) &&
              cleared.search_reacquisition_eligible(800),
              "a real accepted observation clears all earlier waiting credit");

  for (bool apply : {false,true}) {
    LongTermController staged(config);
    staged.initialize(box,0,0,{320,240});
    ControllerOutput out;
    for(std::uint64_t id=1;id<=16;++id) {
      const auto plan=staged.begin_frame(id,id*40,false);
      std::vector<TrackerObservation> observations;
      if(id<=9) {
        auto recent=reliable_observation(plan,TemplateKind::kRecent,box,id);
        recent.metrics=id<=3?healthy:degraded;
        observations.push_back(recent);
      } else if(id>=14) {
        observations={reliable_observation(plan,TemplateKind::kRecent,box,id),
                      reliable_observation(plan,TemplateKind::kSafe,box,id)};
      }
      out=staged.finish_frame(plan,observations,std::nullopt);
    }
    expect_true(out.template_transition && out.reacquired,
                "credit fixture reaches a pending recovery transaction");
    expect_true(staged.publish_template_transition(out,apply ? TemplateTransitionResult::kApplied :
                      TemplateTransitionResult::kPrepareFailed),"fixture resolves recovery transaction");
    expect_true(apply ? !staged.unaccepted_since_ms_ : staged.search_reacquisition_eligible(640),
                "only successful recovery clears waiting credit; failed prepare retains it");
  }

  for(int variant=0;variant<3;++variant) {
    ResolvedControllerFixture gap(config);
    gap.initialize(box,0,0,{320,240},make_fixed_target_class(2,true));
    for(std::uint64_t id=1;id<=3;++id) track(gap,id,healthy);
    for(std::uint64_t id=4;id<=9;++id) track(gap,id,degraded);
    const auto plan=gap.begin_frame(variant==1 ? 11 : 10,
        variant==2 ? 360+config.motion_max_dt_ms+1 : 400,false);
    gap.abort_frame();
    expect_true(gap.search_reacquisition_eligible(560)==(variant==0),
                "ordinary abort retains completed evidence; frame/time gaps discard only extra credit");
  }
}

void test_detector_focus_preserves_verified_pair() {
  using namespace nanotrack;
  const BBox box{70, 50, 30, 30};
  for (bool focus_by_motion : {false, true}) {
    for (int current_response = 0; current_response < 3; ++current_response) {
      ControllerConfig config;
      config.motion_search_enabled = true;
      config.search_reacquisition_min_age_ms = 0;
      config.recovery_confident_motion_gate_enabled = focus_by_motion;
      config.detector_interval_ms = 40;
      config.recovery_confirmation_required = 3;
      config.recovery_requires_detector_support = true;
      config.stable_frames_for_update = 50;
      ResolvedControllerFixture controller(config);
      controller.initialize(box, 0, 0, {320, 240}, make_fixed_target_class(2, true));
      reject_frame(controller, 1, 40);
      for (std::uint64_t id = 2; id <= 4; ++id) {
        const auto plan = controller.begin_frame(id, id * 40, id == 4);
        std::optional<DetectorBatch> batch;
        if (id == 4) {
          expect_true(plan.detector_request.has_value(), "focus fixture requests a fresh detector");
          if (!plan.detector_request) { controller.abort_frame(); break; }
          batch = DetectorBatch{};
          batch->source_frame_id = plan.detector_request->frame_id;
          batch->source_timestamp_ms = plan.detector_request->timestamp_ms;
          batch->generation = plan.detector_request->generation;
          batch->candidates = {{box, .9F, 2}};
        }
        std::vector<TrackerObservation> observations;
        if (id < 4 || current_response == 0) observations = {
            reliable_observation(plan, TemplateKind::kRecent, box, id),
            reliable_observation(plan, TemplateKind::kSafe, box, id)};
        else if (current_response == 2) observations = {
            rejected_observation(plan, TemplateKind::kRecent, box, id),
            rejected_observation(plan, TemplateKind::kSafe, box, id)};
        const auto out = controller.finish_frame(plan, observations, batch);
        expect_true(out.accepted == (id == 4 && current_response == 0),
            "only fresh NanoTrack evidence may complete the corroborated visual history");
        if (id == 4 && current_response == 0) {
          expect_true(out.reacquired && out.recovery_focus_retained_hits == 2,
              "controller reports two retained hits and a newly verified recovery");
          RuntimeFrameResult result;
          result.plan = plan;
          result.output = out;
          expect_true(make_tracking_log_row(result).note.find(
              "RECOVERY_FOCUS_CONTINUITY(hits=2)") != std::string::npos,
              "frame evidence records the actual retained focus history");
        }
      }
    }
  }
}

void test_recognized_response_continuity_grace() {
  using namespace nanotrack;
  const BBox initial{100, 80, 80, 60};
  ControllerConfig config;
  config.recognized_response_continuity_grace_enabled = true;
  config.motion_search_enabled = true;
  config.suspicion_enter_ms = 100;
  config.uncertain_ms = 200;
  config.stable_frames_for_update = 50;
  ResolvedControllerFixture controller(config);
  controller.initialize(initial, 0, 0, {400, 300},
                        make_fixed_target_class(2, false));
  const auto first = controller.begin_frame(1, 40, false);
  const BBox continuous{102, 81, 78, 58};
  const auto held = controller.finish_frame(first,
      {rejected_observation(first, TemplateKind::kRecent, continuous, 1)},
      std::nullopt);
  expect_true(held.tracking_phase == TrackingPhase::kSuspected &&
                  !held.accepted && !held.control_valid &&
                  std::string(held.motion_gate_reason) ==
                      "RESPONSE_CONTINUITY_GRACE",
              "continuous rejected response remains provisional without control");
  const auto second = controller.begin_frame(2, 80, false);
  expect_true(second.tentative_visual_crop.has_value() &&
                  std::fabs(second.tentative_visual_crop->width -
                            continuous.width) < 0.01F,
              "grace follows the continuous visual crop and extent");
  const auto recovered = controller.finish_frame(second,
      {reliable_observation(second, TemplateKind::kRecent, continuous, 2),
       reliable_observation(second, TemplateKind::kSafe, continuous, 2)},
      std::nullopt);
  expect_true(recovered.tracking_phase != TrackingPhase::kSearching,
              "recovered response does not enter search after one provisional frame");

  ResolvedControllerFixture weak_recovery(config);
  weak_recovery.initialize(initial, 0, 0, {400, 300},
                           make_fixed_target_class(2, false));
  auto weak_plan = weak_recovery.begin_frame(1, 40, false);
  weak_recovery.finish_frame(weak_plan,
      {rejected_observation(weak_plan, TemplateKind::kRecent, continuous, 1)},
      std::nullopt);
  ControllerOutput reanchored;
  for (std::uint64_t id = 2; id <= 6; ++id) {
    weak_plan = weak_recovery.begin_frame(id, id * 40, false);
    weak_plan.predicted_bbox = {300, 80, 80, 60};
    auto recent = weak_observation(weak_plan, TemplateKind::kRecent,
                                   continuous, id);
    auto safe = weak_observation(weak_plan, TemplateKind::kSafe,
                                 continuous, id);
    recent.metrics.apce = safe.metrics.apce = 12.0F;
    reanchored = weak_recovery.finish_frame(weak_plan, {recent, safe},
                                             std::nullopt);
    if (id < 6) {
      expect_true(reanchored.tracking_phase == TrackingPhase::kSuspected &&
                      !reanchored.accepted && !reanchored.control_valid,
                  "weak recovery remains provisional before five frames");
    }
  }
  expect_true(reanchored.accepted && reanchored.control_valid &&
                  std::string(reanchored.motion_gate_reason) ==
                      "RESPONSE_CONTINUITY_REANCHOR",
              "five continuous weak responses reanchor frozen motion");
  weak_plan = weak_recovery.begin_frame(7, 280, false);
  auto post_reanchor = weak_observation(weak_plan, TemplateKind::kRecent,
                                         continuous, 7);
  post_reanchor.metrics.apce = 12.0F;
  post_reanchor.metrics.psr = 10.0F;
  post_reanchor.metrics.peak_margin = 0.20F;
  const auto resumed = weak_recovery.finish_frame(weak_plan,
      {post_reanchor}, std::nullopt);
  expect_true(resumed.accepted && resumed.control_valid &&
                  resumed.tracking_phase == TrackingPhase::kTracking,
              "weak response after reanchor follows ordinary tracking policy"
              " accepted=" + std::to_string(resumed.accepted) +
              " phase=" + std::to_string(static_cast<int>(resumed.tracking_phase)) +
              " quality=" + std::to_string(static_cast<int>(resumed.quality)) +
              " reason=" + resumed.motion_gate_reason);

  const auto run_size_reanchor = [&](bool use_raw_size) {
    ControllerConfig size_config = config;
    size_config.motion_scale_rate_limit_per_s = 0.1F;
    size_config.response_continuity_reanchor_raw_size_enabled = use_raw_size;
    ResolvedControllerFixture size_controller(size_config);
    const BBox large_initial{100, 80, 120, 90};
    const BBox smaller_visible{105, 83.75F, 110, 82.5F};
    size_controller.initialize(large_initial, 0, 0, {400, 300},
                               make_fixed_target_class(2, false));
    auto size_plan = size_controller.begin_frame(1, 40, false);
    size_controller.finish_frame(size_plan,
        {rejected_observation(size_plan, TemplateKind::kRecent,
                              smaller_visible, 1)}, std::nullopt);
    ControllerOutput result;
    for (std::uint64_t id = 2; id <= 6; ++id) {
      size_plan = size_controller.begin_frame(id, id * 40, false);
      size_plan.predicted_bbox = {300, 80, 80, 60};
      auto recent = weak_observation(size_plan, TemplateKind::kRecent,
                                     smaller_visible, id);
      auto safe = weak_observation(size_plan, TemplateKind::kSafe,
                                   smaller_visible, id);
      recent.metrics.apce = safe.metrics.apce = 12.0F;
      result = size_controller.finish_frame(size_plan, {recent, safe},
                                            std::nullopt);
    }
    expect_true(result.accepted && std::string(result.motion_gate_reason) ==
                                   "RESPONSE_CONTINUITY_REANCHOR",
                "size test reaches the response-continuity reanchor: accepted=" +
                std::to_string(result.accepted) + " reason=" +
                result.motion_gate_reason + " width=" +
                std::to_string(result.tracking_bbox.width));
    return result.tracking_bbox.width;
  };
  const float clamped_width = run_size_reanchor(false);
  const float raw_width = run_size_reanchor(true);
  expect_true(clamped_width > 112.0F && std::fabs(raw_width - 110.0F) < 0.01F,
              "opt-in response reanchor uses the confirmed visual extent"
              " while the default retains the trusted-size clamp: clamped=" +
              std::to_string(clamped_width) + " raw=" +
              std::to_string(raw_width));

  ControllerConfig moderate_config = config;
  moderate_config.recognized_response_continuity_grace_ms = 60;
  ResolvedControllerFixture moderate(moderate_config);
  moderate.initialize(initial, 0, 0, {400, 300},
                      make_fixed_target_class(2, false));
  auto moderate_plan = moderate.begin_frame(1, 40, false);
  moderate.finish_frame(moderate_plan,
      {rejected_observation(moderate_plan, TemplateKind::kRecent,
                            continuous, 1)}, std::nullopt);
  moderate_plan = moderate.begin_frame(2, 120, false);
  auto moderate_recent = weak_observation(moderate_plan,
      TemplateKind::kRecent, continuous, 2);
  moderate_recent.metrics.apce = 12.0F;
  const auto held_after_grace = moderate.finish_frame(moderate_plan,
      {moderate_recent}, std::nullopt);
  expect_true(held_after_grace.tracking_phase == TrackingPhase::kSuspected &&
                  !held_after_grace.accepted &&
                  !held_after_grace.control_valid,
              "moderate continuous response keeps only the visual crop after grace");
  moderate_plan = moderate.begin_frame(3, 160, false);
  auto shifted_recent = rejected_observation(moderate_plan,
      TemplateKind::kRecent, BBox{102, 91, 78, 58}, 3);
  shifted_recent.metrics.raw_score = 0.40F;
  shifted_recent.metrics.psr = 4.0F;
  shifted_recent.metrics.apce = 12.0F;
  shifted_recent.metrics.peak_margin = 0.03F;
  const auto shifted = moderate.finish_frame(moderate_plan,
      {shifted_recent}, std::nullopt);
  expect_true(shifted.tracking_phase == TrackingPhase::kSuspected &&
                  !shifted.control_valid,
              "a moderate adjacent visual step does not force motion search"
              " phase=" + std::to_string(static_cast<int>(shifted.tracking_phase)) +
              " reason=" + shifted.motion_gate_reason);

  ResolvedControllerFixture occluded(config);
  occluded.initialize(initial, 0, 0, {400, 300},
                      make_fixed_target_class(2, false));
  auto plan = occluded.begin_frame(1, 40, false);
  plan.visual_occlusion_search = true;
  const auto veto = occluded.finish_frame(plan,
      {rejected_observation(plan, TemplateKind::kRecent, continuous, 1)},
      std::nullopt);
  expect_true(veto.tracking_phase == TrackingPhase::kSearching,
              "visual occlusion evidence vetoes response continuity grace");

  ResolvedControllerFixture sustained(config);
  sustained.initialize(initial, 0, 0, {400, 300},
                       make_fixed_target_class(2, false));
  ControllerOutput prolonged;
  for (std::uint64_t id = 1; id <= 8; ++id) {
    const auto next = sustained.begin_frame(id, id * 40, false);
    prolonged = sustained.finish_frame(next,
        {rejected_observation(next, TemplateKind::kRecent, continuous, id),
         rejected_observation(next, TemplateKind::kSafe, continuous, id)},
        std::nullopt);
    if (id < 8) {
      expect_true(prolonged.tracking_phase == TrackingPhase::kSuspected &&
                      !prolonged.control_valid,
                  "bounded grace keeps prolonged rejection control-invalid");
    }
  }
  expect_true(prolonged.tracking_phase == TrackingPhase::kSearching,
              "prolonged rejected response exhausts continuity grace");

  ResolvedControllerFixture jumped(config);
  jumped.initialize(initial, 0, 0, {400, 300},
                    make_fixed_target_class(2, false));
  const auto jump_plan = jumped.begin_frame(1, 40, false);
  const auto jump = jumped.finish_frame(jump_plan,
      {rejected_observation(jump_plan, TemplateKind::kRecent,
                            BBox{280, 80, 80, 60}, 1)},
      std::nullopt);
  expect_true(jump.tracking_phase == TrackingPhase::kSearching,
              "a spatially separate response cannot borrow continuity grace");
}

void test_unknown_square_seed_alignment() {
  using namespace nanotrack;
  ControllerConfig cfg;
  cfg.guarded_visual_tracking_enabled = true;
  cfg.unknown_response_grace_ms = 1500;
  cfg.unknown_response_recovery_ms = 60;
  cfg.unknown_suspect_min_failed_metrics = 3;
  cfg.motion_scale_rate_limit_per_s = 0.5F;
  cfg.recent_update_interval_ms = 5000;
  const FrameSize frame{640, 480};
  const auto centered = [](float w, float h) {
    return BBox{320 - w / 2, 240 - h / 2, w, h};
  };
  const auto seed = centered(128, 128);
  const auto first = centered(144.67F, 111.50F);
  const auto prior = centered(157.86F, 98.85F);
  const auto raw = centered(167.12F, 89.77F);
  const auto step = [&](ResolvedControllerFixture& c, int id, int ms, BBox box,
                        std::optional<BBox> previous, float score = 0.999F,
                        bool appearance_hold = false, bool edge = false) {
    const auto plan = c.begin_frame(id, 10000 + ms, false);
    auto obs = constrain_tracker_observation(
        reliable_observation(plan, TemplateKind::kRecent, box, id), c.current_bbox(), frame);
    obs.metrics.raw_score = score;
    obs.prior_visual_bbox = previous;
    obs.appearance_unconfirmed = appearance_hold;
    if (edge) obs.edge_clip = TrackerObservation::EdgeClip{box, prior};
    return c.finish_frame(plan, {obs}, std::nullopt);
  };
  const auto prepare = [&](ResolvedControllerFixture& c, bool transpose = false) {
    const auto orient = [&](BBox b) { return transpose ? centered(b.height, b.width) : b; };
    c.initialize(seed, 0, 10000, frame);
    expect_true(step(c, 1, 67, orient(first), {}).accepted &&
                step(c, 2, 99, orient(prior), orient(first)).accepted,
                "square seed accepts initial smooth measurements");
  };
  for (const float minimum : {0.10F, 0.12F}) {
    auto policy = cfg;
    policy.reliable_peak_margin = minimum;
    ResolvedControllerFixture c(policy);
    c.initialize(seed, 0, 10000, frame);
    step(c, 1, 67, first, {});
    for (int i = 0; i < 24; ++i)
      c.response_baseline_.observe_trusted(ResponseMetrics{0.99F, 0.90F, 10.F, 12.F, 0.30F});
    const auto dip = step(c, 2, 99, prior, first);
    expect_true(dip.accepted && dip.unknown_relative_failure_mask == 8 &&
                    dip.unknown_absolute_failure_mask == 0 && dip.unknown_learning_paused &&
                    !dip.template_transition && c.square_seed_ &&
                    c.square_seed_->previous_reliable == (minimum == 0.10F),
                "only an isolated relative dip with twice the absolute margin can support shape");
  }
  for (const bool transpose : {false, true}) {
    ResolvedControllerFixture c(cfg);
    prepare(c, transpose);
    const auto next = transpose ? centered(raw.height, raw.width) : raw;
    const auto prev = transpose ? centered(prior.height, prior.width) : prior;
    const auto corrected = step(c, 3, 130, next, prev);
    expect_true(corrected.accepted && !corrected.reacquired && corrected.control_valid &&
                    corrected.quality == QualityLevel::kReliable &&
                    corrected.unknown_learning_paused && !corrected.template_transition &&
                    std::string(corrected.motion_gate_reason) == "INITIAL_SHAPE_ALIGNED",
                "only the strong recent observation can align the seed");
    expect_near(c.current_bbox().width, prev.width, 0.01F, "use confirmed width");
    expect_near(c.current_bbox().height, prev.height, 0.01F, "use confirmed height");
    expect_true(c.square_seed_ && !c.square_seed_->previous_reliable,
                "a correction cannot immediately authorize another correction");
    RuntimeFrameResult logged;
    logged.output = corrected;
    expect_true(make_tracking_log_row(logged).note.find(
                    "UNKNOWN_GEOMETRY(reason=INITIAL_SHAPE_ALIGNED;ref_w=") != std::string::npos,
                "alignment retains the pre-update reference");
    for (int i = 4; i <= 34; ++i) {
      const auto out = step(c, i, 130 + (i - 3) * 33, next, next);
      expect_true(out.accepted && out.tracking_phase == TrackingPhase::kTracking,
                  "shape remains stable after the seed window");
    }
    expect_true(!c.square_seed_, "the initial window expires");
    const auto lost = step(c, 35, 1186, centered(44, 44), next);
    expect_true(!lost.accepted && lost.tracking_phase == TrackingPhase::kSearching,
                "subsequent collapse remains a hard failure");
  }

  {
    ResolvedControllerFixture c(cfg);
    c.initialize(seed, 0, 10000, frame);
    const BBox narrow[] = {seed, centered(111, 146), centered(96, 162),
                           centered(84, 174), centered(76, 184), centered(69, 191)};
    for (int i = 1; i <= 5; ++i) {
      const auto out = step(c, i, i * 33, narrow[i], narrow[i - 1]);
      expect_true(out.accepted &&
                      ((i == 3 || i == 5) ==
                       (std::string(out.motion_gate_reason) == "INITIAL_SHAPE_ALIGNED")),
                  "elongated seed requires fresh evidence between bounded steps");
    }
    expect_true(!c.square_seed_, "second correction exhausts the seed");
    c.initialize(seed, 0, 10000, frame);
    for (int i = 1; i < 5; ++i) step(c, i, i * 33, narrow[i], narrow[i - 1]);
    const auto collapsed = step(c, 5, 165, centered(63, 193), narrow[4]);
    expect_true(!collapsed.accepted && collapsed.tracking_phase == TrackingPhase::kSearching,
                "even a second correction cannot accept a fragment below the area floor");
  }

  for (const std::string risk : {"missing", "jump", "appearance", "edge", "score", "scale_limit",
                                 "fragment", "gap", "expired", "unguarded", "one_axis",
                                 "unreliable_prior", "sudden", "non_square"}) {
    auto config = cfg;
    if (risk == "unguarded") config.guarded_visual_tracking_enabled = false;
    if (risk == "scale_limit") config.max_accepted_scale_step_ratio = 0.10F;
    ResolvedControllerFixture c(config);
    c.initialize(risk == "non_square" ? centered(124, 128) : seed, 0, 10000, frame);
    const bool expired = risk == "expired";
    if (expired) {
      for (int i = 1; i <= 12; ++i) step(c, i, i * 33, seed, seed);
    }
    const int offset = expired ? 12 : 0;
    const int delay = expired ? 396 : 0;
    step(c, offset + 1, delay + 67, first, {});
    step(c, offset + 2, delay + 99, prior, first,
         risk == "unreliable_prior" ? 0.75F : 0.999F);
    auto next = raw;
    if (risk == "jump") next.x += 60;
    if (risk == "fragment") next = centered(80, 80);
    if (risk == "one_axis") next = centered(156, 89);
    if (risk == "sudden") next = centered(181, 67);
    const auto out = step(c, offset + (risk == "gap" ? 4 : 3), delay + 130, next,
                          risk == "missing" ? std::nullopt : std::optional<BBox>(prior),
                          risk == "score" ? 0.91F : 0.999F,
                          risk == "appearance", risk == "edge");
    expect_true(!out.accepted && out.tracking_phase == TrackingPhase::kSearching &&
                    std::string(out.unknown_grace_exit_reason) == "GEOMETRY",
                "keep geometry rejection for " + risk);
    if (risk == "missing") {
      RuntimeFrameResult logged;
      logged.output = out;
      expect_true(make_tracking_log_row(logged).note.find(
                      "UNKNOWN_GEOMETRY(reason=RAW_HEIGHT;ref_w=") != std::string::npos,
                  "record the failed dimension separately from the bounded box");
    }
  }
}

void test_guarded_seed_undershoot() {
  using namespace nanotrack;
  for (int variant = 0; variant < 6; ++variant) {
    ControllerConfig cfg;
    cfg.guarded_visual_tracking_enabled = true;
    cfg.motion_search_enabled = true;
    cfg.motion_scale_rate_limit_per_s = .5F;
    cfg.unknown_response_grace_ms = 1500;
    cfg.unknown_response_recovery_ms = 60;
    cfg.unknown_suspect_min_failed_metrics = 3;
    cfg.weak_psr = 4;
    cfg.reliable_psr = 4.2F;
    ResolvedControllerFixture c(cfg);
    const FrameSize frame{640, 480};
    const auto box = [](float w, float h) { return BBox{320-w/2, 240-h/2, w, h}; };
    c.initialize(box(128, 128), 0, 0, frame);
    auto previous = box(128, 128);
    const auto step = [&](int i, const BBox& raw, float psr) {
      auto plan = c.begin_frame(i, i*33, false);
      auto obs = constrain_tracker_observation(
          reliable_observation(plan, TemplateKind::kRecent, raw, i), c.current_bbox(), frame);
      obs.metrics.raw_score = 0.99F;
      obs.metrics.psr = psr;
      obs.prior_visual_bbox = previous;
      previous = raw;
      return c.finish_frame(plan, {obs}, std::nullopt);
    };
    const bool marginal_psr = variant == 4;
    const auto first = step(1, box(128, 112), 4.6F);
    const auto second = step(2, box(marginal_psr ? 148 : 125, 96), 4.6F);
    expect_true(first.accepted && second.accepted, "continuous reliable seed history");
    const auto raw = variant == 2 ? box(135, 68) : variant == 3 ? box(122, 84) :
                     marginal_psr ? box(160, 90) : box(136, 84);
    const auto out = step(3, raw, variant == 5 ? 3.8F : marginal_psr ? 4.1F : 4.6F);
    if (variant == 2 || variant == 3 || variant == 5) {
      expect_true(out.tracking_phase == TrackingPhase::kSearching,
                  "large collapse, both sides shrinking or low PSR must still search");
      continue;
    }
    expect_true(out.tracking_phase == TrackingPhase::kSuspected &&
                    !out.accepted && !out.control_valid && !out.motion_update_valid &&
                    out.unknown_learning_paused && !out.template_transition &&
                    !c.square_seed_ && c.last_trusted_timestamp_ms_ == 66,
                "first mild undershoot gets one untrusted frame with frozen history");
    const auto next = step(4, variant == 1 ? box(128, 110) : raw, 4.6F);
    if (variant == 1) {
      expect_true(next.accepted && !next.reacquired,
                  "a rebound continues the initial track");
    } else {
      expect_true(!next.accepted && next.tracking_phase == TrackingPhase::kSearching,
                  "a second undershoot must not rearm the hold");
    }
  }
}

void test_guarded_recovery_scale_and_identity() {
  using namespace nanotrack;
  for (int variant = 0; variant < 6; ++variant) {
    ControllerConfig cfg;
    cfg.guarded_visual_tracking_enabled = variant != 4;
    cfg.motion_search_enabled = true;
    cfg.search_reacquisition_min_age_ms = 0;
    cfg.unknown_response_grace_ms = 1500;
    cfg.recovery_confirmation_required = 3;
    cfg.search_local_initial = cfg.search_uncertain = 2;
    ResolvedControllerFixture c(cfg);
    const BBox initial{300, 200, 60, 60};
    c.initialize(initial, 0, 0, {800, 600});
    reject_frame(c, 1, 40);
    const bool distant = variant >= 2;
    c.recovery_conflict_seen_ = variant != 3;
    for (int i = 2; i <= 4; ++i) {
      const auto ms = i * 40 + (distant ? 3200 : 0);
      const auto plan = c.begin_frame(i, ms, false,
          SearchMotionHint{initial, distant ? 0 : ms - 40, ms});
      if (!distant && i == 4) {
        expect_true(plan.recovery_probe_shape_held == (variant == 0) &&
                        plan.search_scale == (variant == 0 ? 1.F : 2.F),
                    "only saturation on both axes requests the trusted extent");
        if (variant == 0) {
          expect_near(plan.predicted_bbox.width, initial.width, 0.01F, "trusted width");
          expect_near(plan.predicted_bbox.x + 30, 388, 0.01F, "retain proposed center");
          expect_true(!plan.observation_valid, "narrowing alone never authorizes control");
        }
        c.finish_frame(plan, {}, std::nullopt);
        break;
      }
      const auto raw = distant ? BBox{435, 200, 60, 60}
                               : BBox{343, 185, 90, variant == 0 ? 90.F : 60.F};
      auto recent = constrain_tracker_observation(
          reliable_observation(plan, TemplateKind::kRecent, raw, i), initial, {800, 600});
      auto safe = recent;
      safe.template_kind = TemplateKind::kSafe;
      if (distant) {
        safe.metrics.psr = 3.9F;
        if (variant != 5) {
          safe.bbox.y += 40;
          safe.decoded_bbox->y += 40;
        }
      }
      const auto out = c.finish_frame(plan, {recent, safe}, std::nullopt);
      if (!distant || i < 4) continue;
      if (variant == 2) {
        expect_true(!out.accepted && !out.reacquired && !out.search_hint &&
                        c.recovery_candidates_.size() == 0 &&
                        std::string(out.recovery_reason) == "DISTANT_RECOVERY_HEAD_SPLIT",
                    "a distant split after conflict must clear the confirmation chain");
      } else {
        expect_true(out.reacquired, "preserve agreement, disabled and no-conflict controls");
      }
    }
  }
}


void test_crowded_detector_recovery() {
  using namespace nanotrack;
  enum class Case { kAmbiguous, kIndependent, kUnique, kNearby, kSameShape,
                    kNoConflict, kFreshMotion, kDisabled };
  for (auto variant : {Case::kAmbiguous, Case::kIndependent, Case::kUnique, Case::kNearby,
                       Case::kSameShape, Case::kNoConflict, Case::kFreshMotion, Case::kDisabled}) {
    ControllerConfig cfg;
    cfg.guarded_visual_tracking_enabled = variant != Case::kDisabled;
    cfg.motion_search_enabled = true;
    cfg.recovery_requires_detector_support = true;
    cfg.recovery_confirmation_required = 3;
    ResolvedControllerFixture c(cfg);
    const FrameSize frame{800, 600};
    const BBox previous{170, 170, 60, 60};
    const float width = variant == Case::kSameShape ? 60.F : 100.F;
    const float x = variant == Case::kNearby ? 208.F : 252.F;
    const BBox target{x - 0.5F * width, 170, width, 60};
    c.initialize(previous, 0, 0, frame, make_fixed_target_class(2, true));
    reject_frame(c, 1, 40);
    const int start = variant == Case::kFreshMotion ? 80 : 1500;
    auto plan = c.begin_frame(2, start, false);
    c.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
                                   target, 0.42F, start, 2, false, 0.01F);
    if (variant != Case::kUnique)
      c.recovery_candidates_.observe(RecoveryCandidateSource::kDetector,
                                     {420, 260, 60, 60}, 0.72F, start, 2, false, 0.9F);
    c.finish_frame(plan, {}, std::nullopt);
    c.recovery_conflict_seen_ = variant != Case::kNoConflict;
    ControllerOutput result;
    for (int i = 3; i <= 4; ++i) {
      plan = c.begin_frame(i, start + (i - 2) * 33, false);
      auto recent = constrain_tracker_observation(
          reliable_observation(plan, TemplateKind::kRecent, target, i), previous, frame);
      auto safe = recent;
      safe.template_kind = TemplateKind::kSafe;
      safe.paired_reanchor_eligible = variant == Case::kIndependent;
      result = c.finish_frame(plan, {recent, safe}, std::nullopt);
      if (i == 3) expect_true(!result.accepted, "one detector match cannot authorize recovery");
    }
    if (variant == Case::kAmbiguous) {
      expect_true(!result.accepted && !result.reacquired && !result.search_hint &&
                      !result.template_transition && c.recovery_candidates_.size() == 0 &&
                      std::string(result.recovery_reason) == "AMBIGUOUS_DETECTOR_SHAPE",
                  "a duplicate head cannot confirm a displaced new shape among neighbors");
    } else {
      expect_true(result.reacquired, "retain verified detector recovery for control case " +
                                      std::to_string(static_cast<int>(variant)));
    }
  }
}

void test_rollback_recent_probe() {
  using namespace nanotrack;
  enum class Case { kMiss, kHit, kFrameGap, kTimeGap, kAbort };
  for (auto variant : {Case::kMiss, Case::kHit, Case::kFrameGap, Case::kTimeGap, Case::kAbort}) {
    ControllerConfig cfg;
    cfg.guarded_visual_tracking_enabled = true;
    cfg.motion_search_enabled = true;
    cfg.unknown_response_grace_ms = 1500;
    cfg.suspicion_enter_ms = 40;
    cfg.uncertain_ms = 80;
    ResolvedControllerFixture c(cfg);
    const BBox prior{100, 100, 60, 60};
    const BBox staged{153, 100, 60, 60};
    const BBox recent{180, 100, 60, 60};
    c.initialize(prior, 0, 0, {640, 480});
    reject_frame(c, 1, 40);
    ControllerOutput out;
    for (int i = 2; i <= 3; ++i) {
      const auto plan = c.begin_frame(i, 1500 + i * 40, false);
      out = c.finish_frame(plan, {reliable_observation(plan, TemplateKind::kRecent, staged, i),
                                  reliable_observation(plan, TemplateKind::kSafe, staged, i)},
                           std::nullopt);
    }
    expect_true(out.reacquired, "prepare staged trial");
    for (int i = 4; i <= 7; ++i) {
      const auto plan = c.begin_frame(i, 1500 + i * 40, false);
      out = c.finish_frame(plan, {reliable_observation(plan, TemplateKind::kRecent, recent, i),
                                  reliable_observation(plan, TemplateKind::kStaged, staged, i)},
                           std::nullopt);
    }
    expect_true(!out.accepted && out.template_action == TemplateAction::kRollbackRecent &&
                    out.recovery_probation_geometry_conflict && c.current_bbox().x == prior.x,
                "a prolonged split must still roll back both template and motion");
    if (variant == Case::kAbort) c.abort_frame();
    const int gap = variant == Case::kFrameGap ? 2 : 1;
    const int ms = variant == Case::kTimeGap ? 2100 : 1780 + gap * 40;
    const bool eligible = variant == Case::kMiss || variant == Case::kHit;
    auto plan = c.begin_frame(7 + gap, ms, false);
    expect_true(plan.rollback_recent_probe == eligible &&
                    plan.predicted_bbox.x == (eligible ? recent.x : prior.x) &&
                    plan.motion_predicted_bbox.x == prior.x && !plan.observation_valid,
                "only the adjacent crop may follow recent after rollback");
    if (variant == Case::kHit) {
      const auto verify = [&] {
        return c.finish_frame(plan,
            {reliable_observation(plan, TemplateKind::kRecent, recent, plan.frame_id),
             reliable_observation(plan, TemplateKind::kSafe, recent, plan.frame_id)},
            std::nullopt);
      };
      out = verify();
      expect_true(!out.accepted && !out.reacquired && !out.template_transition,
                  "a hit on the private crop cannot inherit old confirmations");
      plan = c.begin_frame(9, ms + 40, false);
      out = verify();
      expect_true(out.reacquired && out.template_action == TemplateAction::kStageRecent,
                  "fresh hits can start a new probation");
      continue;
    }
    out = c.finish_frame(plan, {}, std::nullopt);
    expect_true(!out.accepted && !out.reacquired && out.control_bbox.x == prior.x,
                "crop does not authorize or recenter control");
    plan = c.begin_frame(8 + gap, ms + 40, false);
    expect_true(!plan.rollback_recent_probe && plan.predicted_bbox.x == prior.x,
                "a failed rollback probe is consumed exactly once");
    c.finish_frame(plan, {}, std::nullopt);
  }
}

int main() {
  test_crowded_detector_recovery();
  test_rollback_recent_probe();

  test_guarded_seed_undershoot();
  test_guarded_recovery_scale_and_identity();
  test_unknown_square_seed_alignment();
  test_recognized_response_continuity_grace();
  test_detector_focus_preserves_verified_pair();
  test_search_wait_includes_continuous_unaccepted_frames();
  test_camera_search_hint_is_provisional_and_consistent();
  test_road3_vehicle_occlusion_guard();
  test_road3_vehicle_passage();
  test_vehicle_shortening();
  test_passage_fit_after_confirmation();
  test_passage_recovery_gates();
  test_road3_vehicle_fragment_history();
  test_road3_vehicle_shrink_continuity();
  test_recognized_response_entry_threshold();
  test_recognized_apce_only_acute_dip_and_9323_metrics();
  test_unknown_three_metric_entry_and_recovery();
  test_4768_response_events_search_location();
  test_unknown_two_metric_recovery_and_search_continuity();
  test_unknown_two_metric_entry();
  test_unknown_response_grace();
  test_unknown_grace_independent_recovery_timing();
  test_unknown_ordinary_probation_grace_and_search_anchor();
  test_unknown_stable_response_recovery();
  test_unknown_provisional_search_seed();
  test_unknown_grace_observed_response_patterns();
  test_recent_safe_tentative_tracking();
  test_visible_dual_head_stays_provisional();
  test_safe_head_rescues_partial_recent_dip();
  test_suspected_tracklet_hold_requires_safe_continuity();
  test_recent_safe_single_metric_dip_is_tentative();
  test_single_weak_metric_entry_waits_for_safe();
  test_joint_response_recovery_needs_both_metrics();
  test_tentative_visual_crop_preserves_trusted_geometry();
  test_paired_tentative_crop_recovers_lagging_scale();
  test_stable_paired_decoded_crop_shrinks_only_inference();
  test_detector_verified_tracker_pair_shrinks_stale_box();
  test_fresh_detector_pair_releases_gradual_scale_lag();
  test_reused_response_cannot_rescue_sustained_drift();
  test_one_frame_shape_hold();
  test_clipped_edge_keeps_a_bounded_size_reference();
  test_three_strong_pairs_reanchor_suspected_tracklet();
  test_sustained_dual_response_loss_stops_trusted_observations();
  test_car_partial_visibility_needs_shrink_and_motion();
  test_search_uses_last_clean_response_motion_trend();
  test_search_rejects_unverified_velocity_reversal();
  test_search_preserves_held_trend_without_full_vector_reversal();
  test_motion_input_freeze_and_reanchor();
  test_recent_safe_transient_and_probation();
  test_recent_safe_rolling_scale();
  test_production_observation_preserves_collapse();
  test_degraded_motion_conflict_stops_tentative_control();
  test_tentative_episode_detects_cumulative_motion_conflict();
  test_recovery_shape_window_restarts_before_acceptance();
  test_tentative_control_envelopes();
  using namespace nanotrack;
  test_scene_translation_requires_reliable_tracking();
  test_appearance_hold();
  test_external_observation_and_control_contract();
  test_accepted_scale_deadband_smoothing_and_compatibility();
  test_temporal_scale_window_direction_and_hysteresis();
  test_temporal_scale_persistence_and_state_isolation();
  test_motion_aware_accepted_center_filter();
  test_ordinary_recovery_uses_fixed_center_gate();
  test_loss_freezes_scale_and_recovery_uses_limited_bbox();
  test_target_class_recovery_request_gate();
  test_coast_generation_provenance();
  test_suspicion_event_pulses_are_single_shot();
  test_coast_probe_schedule_and_isolation();
  test_coast_probe_gates_and_recovery();
  test_coast_probe_stale_identity_and_reset();

  test_target_class_gate();
  test_time_based_motion_search_control();
  test_unified_recovery_candidate_cleanup();
  test_road3_recovery_verifies_weak_fallback();
  test_road3_recovery_extent_guard();
  test_road3_weak_recovery_refinement();
  test_road3_weak_recovery_trial_offset();
  test_fresh_detector_anchor_survives_unconfirmed_tracker_offset();
  test_early_detector_validation_is_independent();
  test_frozen_motion_single_near_detector_probe();
  test_confident_motion_gate_expires_without_authorizing_detector();
  test_clipped_boxes_pause_ordinary_template_learning();
  {
    RuntimeFrameResult trace_result;
    RecoveryConflictTrace trace;
    trace.origin = "MULTIPLE_ASSOCIATIONS";
    trace.frame_id = 17;
    trace.source = RecoveryCandidateSource::kSafe;
    trace.observation = RecoveryCandidateEvidence{BBox{10,20,30,40},17,680};
    RecoveryCandidate candidate;
    candidate.key = RecoveryCandidateKey{RecoveryCandidateSource::kDetector,2,3};
    candidate.evidence[0] = RecoveryCandidateEvidence{BBox{11,21,30,40},16,640};
    candidate.verifications[2] = candidate.evidence[0];
    trace.candidates[0] = candidate;
    trace_result.output.recovery_conflict_trace = trace;
    const auto logged = make_tracking_log_row(trace_result, "existing");
    expect_true(logged.note.find("RECOVERY_CONFLICT_TRACE(origin=MULTIPLE_ASSOCIATIONS;frame=17;source=SAFE;observed=10.000000,20.000000,30.000000,40.000000;c0=DETECTOR,2,3;c0_hits=1;c0_RECENT=16,11.000000,21.000000,30.000000,40.000000)") != std::string::npos,
                "conflict telemetry preserves frame, source, candidate identities and geometry");
  }
  test_recovery_keeps_detector_support_geometry();
  test_known_recovery_waits_for_usable_head_geometry_agreement();
  test_recovery_probation_cannot_learn_persistent_head_disagreement();
  test_clipped_tracking_does_not_lower_response_reference();
  test_corroborated_probe_scale_is_independent_of_candidate_origin();
  test_unknown_assisted_search_rechecks_motion_center();
  test_paired_tracker_probe_uses_local_crop_without_detector_authority();
  test_supported_probe_keeps_local_crop_after_detector_expiry();
  test_recovery_probe_does_not_amplify_provisional_scale();
  test_supported_probe_keeps_verified_shape_after_detector_expiry();
  test_tracker_pair_can_admit_off_motion_detector();
  test_motion_gate_grows_without_authorizing_recovery();
  test_verified_recovery_blends_fresh_detector_center();
  test_verified_support_center_survives_detector_metadata_expiry();
  test_subtarget_probe_abort_does_not_advance_cursor();
  test_atomic_search_reacquisition_and_template_probation();
  test_off_center_recovery_motion_audit();
  test_motion_audit_survives_detector_metadata_expiry();
  test_far_recovery_needs_verified_detector_triad();
  test_exit_recovery_accounts_for_displacement_along_boundary();
  test_current_raw_triad_restarts_only_verified_alias();
  test_near_detector_triad_recovers_changed_target_aspect();
  test_conflicted_recovery_needs_matching_detector_evidence();
  test_unknown_class_tracker_only_recovery();
  test_recovery_probation_cleanup();

  const auto expect_enum_name = [](auto value, const char* expected) {
    expect_true(std::string(to_string(value)) == expected,
                std::string("stable coast enum name: ") + expected);
  };
  expect_enum_name(OcclusionReferenceSource::kNone, "NONE");
  expect_enum_name(OcclusionReferenceSource::kPartialStableMedian,
                   "PARTIAL_STABLE_MEDIAN");
  expect_enum_name(OcclusionReferenceSource::kFullStableMedian,
                   "FULL_STABLE_MEDIAN");
  expect_enum_name(OcclusionTriggerReason::kNone, "NONE");
  expect_enum_name(OcclusionTriggerReason::kSevereWidth, "SEVERE_WIDTH");
  expect_enum_name(OcclusionTriggerReason::kSevereHeight, "SEVERE_HEIGHT");
  expect_enum_name(OcclusionTriggerReason::kGradualWidthTemplate,
                   "GRADUAL_WIDTH_TEMPLATE");
  expect_enum_name(OcclusionTriggerReason::kGradualWidthPeak, "GRADUAL_WIDTH_PEAK");
  expect_enum_name(OcclusionTriggerReason::kGradualWidthMotion,
                   "GRADUAL_WIDTH_MOTION");
  expect_enum_name(OcclusionTriggerReason::kGradualHeightTemplate,
                   "GRADUAL_HEIGHT_TEMPLATE");
  expect_enum_name(OcclusionTriggerReason::kGradualHeightPeak,
                   "GRADUAL_HEIGHT_PEAK");
  expect_enum_name(OcclusionTriggerReason::kGradualHeightMotion,
                   "GRADUAL_HEIGHT_MOTION");
  expect_enum_name(OcclusionProbeType::kNone, "NONE");
  expect_enum_name(OcclusionProbeType::kSearch, "SEARCH");
  expect_enum_name(OcclusionProbeType::kConfirm, "CONFIRM");

  SearchPlan coast_plan;
  expect_true(coast_plan.occlusion_coast_age_frames == 0 &&
                  coast_plan.occlusion_probe_type == OcclusionProbeType::kNone &&
                  !coast_plan.motion_control_authorized,
              "unset coast plans do not authorize motion control or probes");
  coast_plan.occlusion_coast_age_frames = 10;
  coast_plan.occlusion_probe_type = OcclusionProbeType::kSearch;
  coast_plan.motion_control_authorized = true;
  const SearchPlan copied_coast_plan = coast_plan;
  expect_true(copied_coast_plan.occlusion_coast_age_frames == 10 &&
                  copied_coast_plan.occlusion_probe_type == OcclusionProbeType::kSearch &&
                  copied_coast_plan.motion_control_authorized,
              "search plan preserves coast age, probe and motion authorization");

  ControllerOutput coast_output;
  expect_true(coast_output.occlusion_reference_source == OcclusionReferenceSource::kNone &&
                  !coast_output.occlusion_suspicion_active &&
                  !coast_output.occlusion_suspicion_started &&
                  !coast_output.occlusion_suspicion_cleared &&
                  coast_output.occlusion_suspicion_frames == 0 &&
                  coast_output.occlusion_clean_frames == 0 &&
                  coast_output.occlusion_width_shrink_frames == 0 &&
                  coast_output.occlusion_height_shrink_frames == 0 &&
                  !coast_output.occlusion_severe_evidence &&
                  !coast_output.occlusion_gradual_evidence &&
                  !coast_output.occlusion_template_evidence &&
                  !coast_output.occlusion_peak_margin_evidence &&
                  !coast_output.occlusion_motion_residual_evidence &&
                  coast_output.occlusion_trigger_reason == OcclusionTriggerReason::kNone &&
                  coast_output.occlusion_coast_age_frames == 0 &&
                  coast_output.occlusion_probe_type == OcclusionProbeType::kNone &&
                  coast_output.occlusion_probe_confirmation_hits == 0 &&
                  coast_output.occlusion_probe_confirmation_required == 0 &&
                  !coast_output.motion_control_authorized,
              "unset coast diagnostics have no evidence or control authority");
  coast_output.occlusion_reference_source = OcclusionReferenceSource::kFullStableMedian;
  coast_output.occlusion_suspicion_active = true;
  coast_output.occlusion_suspicion_started = true;
  coast_output.occlusion_suspicion_cleared = true;
  coast_output.occlusion_suspicion_frames = 4;
  coast_output.occlusion_clean_frames = 1;
  coast_output.occlusion_width_shrink_frames = 2;
  coast_output.occlusion_height_shrink_frames = 3;
  coast_output.occlusion_severe_evidence = true;
  coast_output.occlusion_gradual_evidence = true;
  coast_output.occlusion_template_evidence = true;
  coast_output.occlusion_peak_margin_evidence = true;
  coast_output.occlusion_motion_residual_evidence = true;
  coast_output.occlusion_trigger_reason = OcclusionTriggerReason::kGradualWidthMotion;
  coast_output.occlusion_coast_age_frames = 11;
  coast_output.occlusion_probe_type = OcclusionProbeType::kConfirm;
  coast_output.occlusion_probe_confirmation_hits = 1;
  coast_output.occlusion_probe_confirmation_required = 2;
  coast_output.motion_control_authorized = true;
  const ControllerOutput copied_coast_output = coast_output;
  expect_true(copied_coast_output.occlusion_reference_source == OcclusionReferenceSource::kFullStableMedian &&
                  copied_coast_output.occlusion_suspicion_active &&
                  copied_coast_output.occlusion_suspicion_started &&
                  copied_coast_output.occlusion_suspicion_cleared &&
                  copied_coast_output.occlusion_suspicion_frames == 4 &&
                  copied_coast_output.occlusion_clean_frames == 1 &&
                  copied_coast_output.occlusion_width_shrink_frames == 2 &&
                  copied_coast_output.occlusion_height_shrink_frames == 3 &&
                  copied_coast_output.occlusion_severe_evidence &&
                  copied_coast_output.occlusion_gradual_evidence &&
                  copied_coast_output.occlusion_template_evidence &&
                  copied_coast_output.occlusion_peak_margin_evidence &&
                  copied_coast_output.occlusion_motion_residual_evidence &&
                  copied_coast_output.occlusion_trigger_reason == OcclusionTriggerReason::kGradualWidthMotion &&
                  copied_coast_output.occlusion_coast_age_frames == 11 &&
                  copied_coast_output.occlusion_probe_type == OcclusionProbeType::kConfirm &&
                  copied_coast_output.occlusion_probe_confirmation_hits == 1 &&
                  copied_coast_output.occlusion_probe_confirmation_required == 2 &&
                  copied_coast_output.motion_control_authorized,
              "controller output preserves all explicit coast diagnostic values");

  expect_true(std::string(to_string(TrackingMode::kOcclusionHold)) ==
                  "OCCLUSION_HOLD",
              "occlusion hold has a stable external mode name");
  SearchPlan hold_plan;
  hold_plan.mode = TrackingMode::kOcclusionHold;
  hold_plan.run_tracker = false;
  hold_plan.hold_remaining_frames = 11;
  const SearchPlan copied_hold_plan = hold_plan;
  expect_true(copied_hold_plan.mode == TrackingMode::kOcclusionHold &&
                  !copied_hold_plan.run_tracker &&
                  copied_hold_plan.hold_remaining_frames == 11,
              "search plan carries the explicit hold execution contract");

  ControllerOutput hold_output;
  expect_true(!hold_output.occlusion_hold_triggered &&
                  hold_output.occlusion_hold_remaining_frames == 0 &&
                  !hold_output.occlusion_reference_width &&
                  !hold_output.occlusion_reference_height &&
                  !hold_output.occlusion_width_ratio &&
                  !hold_output.occlusion_height_ratio,
              "unset hold diagnostics remain distinguishable from zero ratios");
  hold_output.occlusion_hold_triggered = true;
  hold_output.occlusion_hold_remaining_frames = 12;
  hold_output.occlusion_reference_width = 20.0F;
  hold_output.occlusion_reference_height = 30.0F;
  hold_output.occlusion_width_ratio = 0.65F;
  hold_output.occlusion_height_ratio = 0.90F;
  const ControllerOutput copied_hold_output = hold_output;
  expect_true(copied_hold_output.occlusion_hold_triggered &&
                  copied_hold_output.occlusion_hold_remaining_frames == 12 &&
                  copied_hold_output.occlusion_reference_width == 20.0F &&
                  copied_hold_output.occlusion_reference_height == 30.0F &&
                  copied_hold_output.occlusion_width_ratio == 0.65F &&
                  copied_hold_output.occlusion_height_ratio == 0.90F,
              "controller output preserves explicit hold diagnostic values");

  DetectorCandidateDiagnostic diagnostic;
  expect_true(!diagnostic.center_ratio && !diagnostic.candidate_id &&
                  !diagnostic.batch_eligible && !diagnostic.position_gate_pass &&
                  !diagnostic.queued && !diagnostic.drawable &&
                  diagnostic.rejection == DetectorCandidateRejection::kNone,
              "candidate diagnostics default to unevaluated and unqueued");
  diagnostic.candidate = DetectorCandidate{BBox{1, 2, 3, 4}, 0.85F, 7};
  diagnostic.center_ratio = 0.12F;
  diagnostic.candidate_id = 42;
  diagnostic.batch_eligible = true;
  diagnostic.position_gate_pass = true;
  diagnostic.queued = true;
  diagnostic.drawable = true;
  for (DetectorCandidateRejection rejection : {
           DetectorCandidateRejection::kNone,
           DetectorCandidateRejection::kInvalid,
           DetectorCandidateRejection::kFrameMismatch,
           DetectorCandidateRejection::kStale,
           DetectorCandidateRejection::kHoldInvalidated,
           DetectorCandidateRejection::kPositionRejected,
           DetectorCandidateRejection::kCapacityRejected}) {
    diagnostic.rejection = rejection;
    const DetectorCandidateDiagnostic copied = diagnostic;
    expect_true(copied.candidate.bbox.x == 1.0F &&
                    copied.candidate.bbox.y == 2.0F &&
                    copied.candidate.bbox.width == 3.0F &&
                    copied.candidate.bbox.height == 4.0F &&
                    copied.candidate.confidence == 0.85F &&
                    copied.candidate.class_id == 7 &&
                    copied.center_ratio == 0.12F && copied.candidate_id == 42 &&
                    copied.batch_eligible && copied.position_gate_pass &&
                    copied.queued && copied.drawable && copied.rejection == rejection,
                "candidate diagnostics retain payload, flags, and rejection reason");
  }

  ControllerConfig config;
  ResolvedControllerFixture boundaries(config);
  boundaries.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  ControllerOutput output = reject_frame(boundaries, 1, 100);
  expect_true(output.mode == TrackingMode::kUncertain && !output.control_valid,
              "first rejected frame enters uncertain with invalid control");

  SearchPlan plan = boundaries.begin_frame(2, 299, false);
  expect_true(plan.mode == TrackingMode::kUncertain,
              "199 ms loss remains uncertain");
  expect_near(plan.search_scale, 1.5F, 1e-6F, "uncertain search scale");
  boundaries.finish_frame(plan, {}, std::nullopt);

  plan = boundaries.begin_frame(3, 300, false);
  expect_true(plan.mode == TrackingMode::kLocalRecovery,
              "200 ms loss enters local recovery");
  expect_near(plan.search_scale, 2.0F, 1e-6F, "early local search scale");
  boundaries.finish_frame(plan, {}, std::nullopt);

  plan = boundaries.begin_frame(4, 1099, false);
  expect_true(plan.mode == TrackingMode::kLocalRecovery,
              "999 ms loss remains local recovery");
  expect_near(plan.search_scale, 3.0F, 1e-6F, "late local search scale");
  boundaries.finish_frame(plan, {}, std::nullopt);

  plan = boundaries.begin_frame(5, 1100, false);
  expect_true(plan.mode == TrackingMode::kAssistedRecovery,
              "1000 ms loss enters assisted recovery");
  expect_near(plan.search_scale, 4.0F, 1e-6F, "assisted search scale");
  boundaries.finish_frame(plan, {}, std::nullopt);

  plan = boundaries.begin_frame(6, 3099, false);
  expect_true(plan.mode == TrackingMode::kAssistedRecovery,
              "2999 ms loss remains assisted recovery");
  boundaries.finish_frame(plan, {}, std::nullopt);
  plan = boundaries.begin_frame(7, 3100, false);
  expect_true(plan.mode == TrackingMode::kLost,
              "3000 ms loss enters lost");
  expect_near(plan.search_scale, 4.0F, 1e-6F, "lost search remains bounded");
  boundaries.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture normal(config);
  normal.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  plan = normal.begin_frame(1, 40, false);
  output = normal.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kAnchor, plan.predicted_bbox)},
      std::nullopt);
  expect_true(output.accepted && output.control_valid &&
                  output.mode == TrackingMode::kTracking,
              "reliable normal tracking commits immediately");

  output = reject_frame(normal, 2, 80);
  expect_true(!output.accepted && output.mode == TrackingMode::kUncertain,
              "rejected observation does not commit");
  plan = normal.begin_frame(3, 120, false);
  output = normal.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kAnchor, plan.predicted_bbox)},
      std::nullopt);
  expect_true(!output.control_valid && !output.accepted,
              "first recovery candidate remains unconfirmed");
  plan = normal.begin_frame(4, 160, false);
  output = normal.finish_frame(
      plan, {reliable_observation(plan, TemplateKind::kAnchor, plan.predicted_bbox)},
      std::nullopt);
  expect_true(output.control_valid && output.accepted && !output.reacquired,
              "second consistent short-gap candidate resumes tracking without reset");

  ResolvedControllerFixture conflict(config);
  conflict.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  plan = conflict.begin_frame(1, 40, false);
  const BBox anchor_box = plan.predicted_bbox;
  const BBox recent_box{anchor_box.x + 15.0F, anchor_box.y,
                        anchor_box.width, anchor_box.height};
  output = conflict.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kAnchor, anchor_box, 9),
       reliable_observation(plan, TemplateKind::kRecent, recent_box, 9)},
      std::nullopt);
  expect_true(!output.control_valid && !output.accepted &&
                  output.selected_template == TemplateKind::kAnchor,
              "high-score template conflict prefers anchor but requires confirmation");
  expect_true(output.template_iou < config.template_agreement_iou,
              "template conflict reports low IoU");

  ResolvedControllerFixture recent_only(config);
  recent_only.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  plan = recent_only.begin_frame(1, 40, false);
  output = recent_only.finish_frame(
      plan,
      {rejected_observation(plan, TemplateKind::kAnchor, plan.predicted_bbox, 10),
       reliable_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, 10)},
      std::nullopt);
  expect_true(!output.control_valid,
              "recent-only reliable response cannot directly control");

  ResolvedControllerFixture detector_controller(config);
  detector_controller.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(1, true));
  reject_frame(detector_controller, 1, 100);
  plan = detector_controller.begin_frame(2, 1100, true);
  expect_true(plan.request_detector,
              "assisted recovery schedules first detector request");
  expect_true(
      plan.detector_request &&
          plan.detector_request->max_candidates ==
          std::numeric_limits<std::size_t>::max(),
      "detector postprocess does not cap by confidence before position gating");
  DetectorBatch mismatched{999, 1100, {{BBox{10, 10, 20, 20}, 0.9F, 1}}};
  output = detector_controller.finish_frame(plan, {}, mismatched);
  expect_true(output.detector_status == DetectorBatchStatus::kFrameMismatch,
              "mismatched detector request frame is rejected");

  plan = detector_controller.begin_frame(3, 1200, true);
  expect_true(!plan.request_detector,
              "detector requests are limited to once per 500 ms");
  detector_controller.finish_frame(plan, {}, std::nullopt);

  ControllerConfig lock_config = config;
  lock_config.detector_candidate_max_center_ratio = 1.0F;
  ResolvedControllerFixture candidate_lock(lock_config);
  candidate_lock.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(candidate_lock, 1, 100);
  plan = candidate_lock.begin_frame(2, 1100, true);
  DetectorBatch lock_batch{
      2, 1100,
      {{BBox{20, 20, 30, 40}, 0.95F, 0},
       {BBox{120, 20, 30, 40}, 0.90F, 1}}};
  output = candidate_lock.finish_frame(plan, {}, lock_batch);
  expect_true(output.detector_candidates_queued == 1 &&
                  output.detector_candidate_diagnostics[1].rejection == DetectorCandidateRejection::kClassMismatch,
              "only matching whole-object candidates queue before verification");

  plan = candidate_lock.begin_frame(3, 1140, false);
  const std::optional<std::uint64_t> locked_id = plan.detector_candidate_id;
  expect_true(locked_id.has_value() &&
                  plan.detector_target_mode == DetectorTargetMode::kFullObject &&
                  plan.detector_candidate_region.has_value(),
              "detector plan exposes candidate identity, mode, and source region");
  expect_near(plan.predicted_bbox.width, 30.0F, 1e-6F,
              "whole-object mode uses detector target width");
  output = candidate_lock.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 31), std::nullopt);
  expect_true(!output.control_valid && output.detector_candidate_locked &&
                  output.detector_confirmation_hits == 1 &&
                  output.detector_confirmation_attempts == 1,
              "first agreeing NanoTrack pair locks but cannot control");

  plan = candidate_lock.begin_frame(4, 1640, true);
  expect_true(plan.detector_candidate_id == locked_id &&
                  plan.detector_candidate_locked &&
                  plan.detector_probe_index == 0 && plan.request_detector,
              "locked candidate survives while a new detector request is submitted");
  DetectorBatch replacement{
      4, 1640, {{BBox{130, 60, 20, 20}, 0.99F, 0}}};
  output = candidate_lock.finish_frame(plan, {}, replacement);
  expect_true(!output.control_valid && output.detector_candidate_locked &&
                  output.detector_confirmation_attempts == 2 &&
                  output.detector_confirmation_hits == 1,
              "one miss in the locked three-frame window remains invalid");

  plan = candidate_lock.begin_frame(5, 1680, false);
  expect_true(plan.detector_candidate_id == locked_id,
              "new batch cannot replace a candidate under confirmation");
  output = candidate_lock.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 32), std::nullopt);
  expect_true(output.control_valid && output.accepted && output.reacquired &&
                  output.accepted_observation_path ==
                      AcceptedObservationPath::kDetectorRecovery &&
                  output.detector_confirmation_hits == 2 &&
                  output.detector_confirmation_attempts == 3,
              "two agreeing hits in three locked frames reacquire");

  ResolvedControllerFixture same_class_ambiguity(lock_config);
  same_class_ambiguity.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(same_class_ambiguity, 1, 100);
  plan = same_class_ambiguity.begin_frame(2, 1100, true);
  DetectorBatch ambiguous_batch{
      2, 1100,
      {{BBox{20, 20, 30, 40}, 0.95F, 0},
       {BBox{50, 20, 30, 40}, 0.90F, 0}}};
  same_class_ambiguity.finish_frame(plan, {}, ambiguous_batch);
  plan = same_class_ambiguity.begin_frame(3, 1140, false);
  expect_true(plan.detector_same_class_candidates == 2 &&
                  plan.detector_same_class_ambiguous,
              "same-class alternatives are exposed as ambiguous");
  output = same_class_ambiguity.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 33), std::nullopt);
  expect_true(!output.control_valid && !output.detector_candidate_locked,
              "same-class alternatives cannot establish a detector lock");
  plan = same_class_ambiguity.begin_frame(4, 1180, false);
  output = same_class_ambiguity.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 34), std::nullopt);
  expect_true(!output.control_valid && !output.reacquired,
              "same-class ambiguity cannot pass two-of-three confirmation");

  ControllerConfig subtarget_config = config;
  subtarget_config.detector_target_mode = DetectorTargetMode::kSubtarget;
  subtarget_config.detector_candidate_max_center_ratio = 1.0F;
  ResolvedControllerFixture subtarget(subtarget_config);
  subtarget.initialize(BBox{40, 30, 20, 10}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(subtarget, 1, 100);
  plan = subtarget.begin_frame(2, 1100, true);
  DetectorBatch region_batch{
      2, 1100, {{BBox{20, 10, 100, 90}, 0.95F, 0}}};
  subtarget.finish_frame(plan, {}, region_batch);
  plan = subtarget.begin_frame(3, 1140, false);
  const std::optional<std::uint64_t> subtarget_id = plan.detector_candidate_id;
  expect_true(plan.detector_target_mode == DetectorTargetMode::kSubtarget &&
                  plan.detector_candidate_region.has_value() &&
                  plan.detector_candidate_region->x == 20.0F &&
                  plan.detector_candidate_region->y == 10.0F &&
                  plan.detector_candidate_region->width == 100.0F &&
                  plan.detector_candidate_region->height == 90.0F &&
                  plan.detector_probe_index == 0,
              "subtarget probe identifies its enclosing detector region");
  expect_near(plan.predicted_bbox.width, 20.0F, 1e-6F,
              "subtarget probe preserves target width");
  expect_near(plan.predicted_bbox.height, 10.0F, 1e-6F,
              "subtarget probe preserves target height");
  expect_near(plan.search_scale, subtarget_config.detector_search_scale, 1e-6F,
              "subtarget probe uses bounded detector search scale");
  subtarget.finish_frame(plan, {}, std::nullopt);
  plan = subtarget.begin_frame(4, 1180, false);
  expect_true(plan.detector_candidate_id == subtarget_id &&
                  plan.detector_probe_index == 1 &&
                  (plan.predicted_bbox.x != 20.0F ||
                   plan.predicted_bbox.y != 10.0F),
              "failed subtarget probe advances within the same candidate");
  subtarget.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture edge_subtarget(subtarget_config);
  edge_subtarget.initialize(BBox{40, 30, 20, 10}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(edge_subtarget, 1, 100);
  plan = edge_subtarget.begin_frame(2, 1100, true);
  DetectorBatch edge_region_batch{
      2, 1100, {{BBox{0, 0, 30, 60}, 0.95F, 0}}};
  edge_subtarget.finish_frame(plan, {}, edge_region_batch);
  for (std::uint64_t frame = 3; frame <= 5; ++frame) {
    plan = edge_subtarget.begin_frame(frame, 1020 + frame * 40, false);
    edge_subtarget.finish_frame(plan, {}, std::nullopt);
  }
  plan = edge_subtarget.begin_frame(6, 1260, false);
  expect_true(plan.detector_probe_index == 3,
              "edge subtarget test reaches the left-side probe");
  expect_near(plan.predicted_bbox.width, 20.0F, 1e-6F,
              "edge subtarget probe preserves width by shifting inside frame");
  expect_near(plan.predicted_bbox.height, 10.0F, 1e-6F,
              "edge subtarget probe preserves height by shifting inside frame");
  expect_true(plan.predicted_bbox.x >= 0.0F && plan.predicted_bbox.y >= 0.0F,
              "edge subtarget probe stays inside frame");
  edge_subtarget.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture opposite_edge_subtarget(subtarget_config);
  opposite_edge_subtarget.initialize(BBox{40, 30, 20, 30}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(opposite_edge_subtarget, 1, 100);
  plan = opposite_edge_subtarget.begin_frame(2, 1100, true);
  DetectorBatch opposite_edge_batch{
      2, 1100, {{BBox{170, 90, 30, 30}, 0.95F, 0}}};
  opposite_edge_subtarget.finish_frame(plan, {}, opposite_edge_batch);
  for (std::uint64_t frame = 3; frame <= 4; ++frame) {
    plan = opposite_edge_subtarget.begin_frame(
        frame, 1020 + static_cast<std::int64_t>(frame) * 40, false);
    opposite_edge_subtarget.finish_frame(plan, {}, std::nullopt);
  }
  plan = opposite_edge_subtarget.begin_frame(5, 1220, false);
  expect_true(plan.detector_probe_index == 2 &&
                  plan.predicted_bbox.y + plan.predicted_bbox.height <= 120.0F,
              "bottom probe shifts inside frame without shrinking geometry");
  expect_near(plan.predicted_bbox.height, 30.0F, 1e-6F,
              "bottom probe preserves subtarget height");
  opposite_edge_subtarget.finish_frame(plan, {}, std::nullopt);
  plan = opposite_edge_subtarget.begin_frame(6, 1260, false);
  opposite_edge_subtarget.finish_frame(plan, {}, std::nullopt);
  plan = opposite_edge_subtarget.begin_frame(7, 1300, false);
  expect_true(plan.detector_probe_index == 4 &&
                  plan.predicted_bbox.x + plan.predicted_bbox.width <= 200.0F,
              "right probe shifts inside frame without shrinking geometry");
  expect_near(plan.predicted_bbox.width, 20.0F, 1e-6F,
              "right probe preserves subtarget width");
  opposite_edge_subtarget.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture strict_initial_geometry(lock_config);
  strict_initial_geometry.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(strict_initial_geometry, 1, 100);
  plan = strict_initial_geometry.begin_frame(2, 1100, true);
  DetectorBatch strict_initial_batch{
      2, 1100, {{BBox{50, 30, 20, 20}, 0.95F, 0}}};
  strict_initial_geometry.finish_frame(plan, {}, strict_initial_batch);
  plan = strict_initial_geometry.begin_frame(3, 1140, false);
  const BBox oversized_first{plan.predicted_bbox.x - 5.0F,
                             plan.predicted_bbox.y - 5.0F, 30.0F, 30.0F};
  output = strict_initial_geometry.finish_frame(
      plan, reliable_pair(plan, oversized_first, 40), std::nullopt);
  expect_true(!output.control_valid && !output.detector_candidate_locked &&
                  output.detector_confirmation_hits == 0,
              "excess geometry drift cannot establish the first detector lock");

  ResolvedControllerFixture strict_geometry(lock_config);
  strict_geometry.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(strict_geometry, 1, 100);
  plan = strict_geometry.begin_frame(2, 1100, true);
  DetectorBatch strict_batch{
      2, 1100, {{BBox{50, 30, 20, 20}, 0.95F, 0}}};
  strict_geometry.finish_frame(plan, {}, strict_batch);
  plan = strict_geometry.begin_frame(3, 1140, false);
  output = strict_geometry.finish_frame(
      plan, reliable_pair(plan, plan.predicted_bbox, 41), std::nullopt);
  expect_true(output.detector_candidate_locked && !output.control_valid,
              "strict geometry test establishes one locked hit");
  plan = strict_geometry.begin_frame(4, 1180, false);
  const BBox oversized{plan.predicted_bbox.x - 5.0F,
                       plan.predicted_bbox.y - 5.0F, 30.0F, 30.0F};
  output = strict_geometry.finish_frame(
      plan, reliable_pair(plan, oversized, 42), std::nullopt);
  expect_true(!output.control_valid &&
                  output.detector_confirmation_hits == 1 &&
                  output.detector_confirmation_attempts == 2,
              "excess detector-origin area drift cannot count as confirmation");

  ResolvedControllerFixture detector_identity(config);
  detector_identity.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_fixed_target_class(0, true));
  reject_frame(detector_identity, 1, 100);
  plan = detector_identity.begin_frame(2, 1100, true);
  expect_true(plan.request_detector,
              "identity test schedules a detector request");
  DetectorBatch wrong_timestamp{
      2, 1099, {{BBox{10, 10, 20, 20}, 0.9F, 0}}};
  output = detector_identity.finish_frame(plan, {}, wrong_timestamp);
  expect_true(output.detector_status == DetectorBatchStatus::kFrameMismatch &&
                  output.detector_candidates_queued == 0,
              "detector result must preserve both frame and timestamp identity");
  plan = detector_controller.begin_frame(4, 1600, true);
  expect_true(plan.request_detector, "detector interval permits next request");
  detector_controller.finish_frame(plan, {}, std::nullopt);
  plan = detector_controller.begin_frame(5, 1800, false);
  DetectorBatch stale{4, 1600, {{BBox{10, 10, 20, 20}, 0.9F, 1}}};
  output = detector_controller.finish_frame(plan, {}, stale);
  expect_true(output.detector_status == DetectorBatchStatus::kStale,
              "detector batch older than 150 ms is rejected");

  plan = detector_controller.begin_frame(6, 2100, true);
  expect_true(plan.request_detector, "later detector request is scheduled");
  DetectorBatch valid{6,
                      2100,
                      {{BBox{10, 30, 20, 20}, 0.7F, 1},
                       {BBox{30, 30, 20, 20}, 0.95F, 1},
                       {BBox{50, 30, 20, 20}, 0.8F, 1},
                       {BBox{70, 30, 20, 20}, 0.99F, 1}}};
  output = detector_controller.finish_frame(plan, {}, valid);
  expect_true(output.detector_status == DetectorBatchStatus::kAccepted &&
                  output.detector_candidates_queued == 3,
              "valid detector batch is confidence-sorted and capped at three");
  plan = detector_controller.begin_frame(7, 2140, true);
  expect_true(plan.hypothesis_source == HypothesisSource::kDetector,
              "next frame verifies one queued detector hypothesis");
  expect_true(plan.detector_candidate_class_id == std::optional<int>(1) &&
                  plan.detector_candidate_confidence ==
                      std::optional<float>(0.95F),
              "nearest detector hypothesis preserves candidate identity for audit logs");
  expect_near(plan.predicted_bbox.x, 30.0F, 1e-6F,
              "nearer detector candidate outranks a farther high-confidence box");
  detector_controller.finish_frame(plan, {}, std::nullopt);

  const FrameSize gate_frame{200, 120};
  const BBox gate_initial{40, 30, 20, 20};
  const float frame_diagonal = std::hypot(
      static_cast<float>(gate_frame.width),
      static_cast<float>(gate_frame.height));

  ResolvedControllerFixture boundary_gate(config);
  boundary_gate.initialize(gate_initial, 0, 0, gate_frame,
      make_fixed_target_class(0, true));
  reject_frame(boundary_gate, 1, 100);
  plan = boundary_gate.begin_frame(2, 1100, true);
  const BBox exact_boundary{
      gate_initial.x + 0.15F * frame_diagonal,
      gate_initial.y, gate_initial.width, gate_initial.height};
  DetectorBatch exact_boundary_batch{
      2, 1100, {{exact_boundary, 0.70F, 0}}};
  output = boundary_gate.finish_frame(plan, {}, exact_boundary_batch);
  expect_true(output.detector_status == DetectorBatchStatus::kAccepted &&
                  output.detector_position_valid_count == 1 &&
                  output.detector_position_rejected_count == 0 &&
                  output.detector_candidates_queued == 1,
              "candidate exactly at the 0.15 center-ratio boundary is admitted");
  plan = boundary_gate.begin_frame(3, 1140, false);
  expect_true(plan.hypothesis_source == HypothesisSource::kDetector &&
                  plan.detector_candidate_center_ratio.has_value(),
              "admitted boundary candidate becomes a detector hypothesis");
  expect_near(*plan.detector_candidate_center_ratio, 0.15F, 1e-5F,
              "active detector hypothesis exposes its normalized center distance");
  boundary_gate.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture rejected_gate(config);
  rejected_gate.initialize(gate_initial, 0, 0, gate_frame,
      make_fixed_target_class(0, true));
  reject_frame(rejected_gate, 1, 100);
  plan = rejected_gate.begin_frame(2, 1100, true);
  const BBox just_over_boundary{
      gate_initial.x + 0.15001F * frame_diagonal,
      gate_initial.y, gate_initial.width, gate_initial.height};
  DetectorBatch rejected_batch{
      2, 1100, {{just_over_boundary, 0.99F, 0}}};
  output = rejected_gate.finish_frame(plan, {}, rejected_batch);
  expect_true(output.detector_status ==
                      DetectorBatchStatus::kPositionRejected &&
                  output.detector_position_valid_count == 0 &&
                  output.detector_position_rejected_count == 1 &&
                  output.detector_candidates_queued == 0 &&
                  !output.accepted && !output.reacquired &&
                  !output.control_valid,
              "otherwise-valid candidate just over the hard gate is rejected safely");
  expect_true(std::string(to_string(output.detector_status)) ==
                  "POSITION_REJECTED",
              "position-only rejection has a distinct auditable status");
  plan = rejected_gate.begin_frame(3, 1140, false);
  expect_true(plan.hypothesis_source == HypothesisSource::kMotion &&
                  !plan.detector_candidate_id.has_value(),
              "position-rejected batch cannot create a later detector hypothesis");
  rejected_gate.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture mixed_gate(config);
  mixed_gate.initialize(gate_initial, 0, 0, gate_frame,
      make_fixed_target_class(0, true));
  reject_frame(mixed_gate, 1, 100);
  plan = mixed_gate.begin_frame(2, 1100, true);
  DetectorBatch mixed_batch{
      2, 1100,
      {{BBox{50, 30, 20, 20}, 0.70F, 0},
       {BBox{70, 30, 20, 20}, 0.99F, 0},
       {BBox{120, 30, 20, 20}, 1.00F, 0}}};
  output = mixed_gate.finish_frame(plan, {}, mixed_batch);
  expect_true(output.detector_status == DetectorBatchStatus::kAccepted &&
                  output.detector_position_valid_count == 2 &&
                  output.detector_position_rejected_count == 1 &&
                  output.detector_candidates_queued == 2,
              "mixed batch reports pre-cap position admission and rejection counts");
  plan = mixed_gate.begin_frame(3, 1140, false);
  expect_near(plan.predicted_bbox.x, 50.0F, 1e-6F,
              "near lower-confidence candidate is verified before farther candidate");
  expect_true(plan.detector_candidate_confidence ==
                  std::optional<float>(0.70F),
              "distance ordering takes priority over detector confidence");
  mixed_gate.finish_frame(plan, {}, std::nullopt);

  ResolvedControllerFixture lost_gate(config);
  lost_gate.initialize(gate_initial, 0, 0, gate_frame,
      make_fixed_target_class(0, true));
  reject_frame(lost_gate, 1, 100);
  plan = lost_gate.begin_frame(2, 3100, true);
  expect_true(plan.mode == TrackingMode::kLost,
              "strict gate test reaches LOST without relaxing policy");
  DetectorBatch lost_far_batch{
      2, 3100, {{BBox{120, 30, 20, 20}, 0.99F, 0}}};
  output = lost_gate.finish_frame(plan, {}, lost_far_batch);
  expect_true(output.detector_status ==
                      DetectorBatchStatus::kPositionRejected &&
                  output.detector_position_rejected_count == 1 &&
                  !output.control_valid,
              "LOST uses the same strict position gate and cannot authorize control");

  ControllerConfig template_config = config;
  ResolvedControllerFixture templates(template_config);
  templates.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  for (int index = 1; index <= 15; ++index) {
    plan = templates.begin_frame(static_cast<std::uint64_t>(index), index * 100,
                                 false);
    output = templates.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kAnchor,
                                    plan.predicted_bbox)},
        std::nullopt);
  }
  expect_true(output.template_action == TemplateAction::kStageRecent,
              "15 stable frames and one second stage recent template");
  for (int index = 16; index <= 18; ++index) {
    plan = templates.begin_frame(static_cast<std::uint64_t>(index), index * 100,
                                 false);
    output = templates.finish_frame(
        plan,
        {reliable_observation(plan, TemplateKind::kAnchor,
                              plan.predicted_bbox, index),
         reliable_observation(plan, TemplateKind::kRecent,
                              plan.predicted_bbox, index)},
        std::nullopt);
  }
  expect_true(output.template_action == TemplateAction::kCommitRecent,
              "three reliable probation frames commit recent template");

  ResolvedControllerFixture rollback(config);
  rollback.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  for (int index = 1; index <= 15; ++index) {
    plan = rollback.begin_frame(static_cast<std::uint64_t>(index), index * 100,
                                false);
    output = rollback.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kAnchor,
                                    plan.predicted_bbox)},
        std::nullopt);
  }
  output = reject_frame(rollback, 16, 1600);
  expect_true(output.template_action == TemplateAction::kRollbackRecent,
              "loss during probation rolls recent template back");

  ResolvedControllerFixture degraded_recent(config);
  degraded_recent.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  for (int index = 1; index <= 15; ++index) {
    plan = degraded_recent.begin_frame(static_cast<std::uint64_t>(index),
                                       index * 100, false);
    output = degraded_recent.finish_frame(
        plan, {reliable_observation(plan, TemplateKind::kAnchor,
                                    plan.predicted_bbox)},
        std::nullopt);
  }
  plan = degraded_recent.begin_frame(16, 1600, false);
  output = degraded_recent.finish_frame(
      plan,
      {reliable_observation(plan, TemplateKind::kAnchor, plan.predicted_bbox, 16),
       rejected_observation(plan, TemplateKind::kRecent, plan.predicted_bbox, 16)},
      std::nullopt);
  expect_true(output.template_action == TemplateAction::kRollbackRecent,
              "probation rolls back when staged recent degrades despite reliable anchor");

  ResolvedControllerFixture bounded(config);
  bounded.initialize(BBox{40, 30, 20, 20}, 0, 0, FrameSize{200, 120},
      make_unknown_target_class(TargetClassReason::kNoMatch));
  reject_frame(bounded, 1, 40);
  for (int index = 2; index <= 10001; ++index) {
    plan = bounded.begin_frame(static_cast<std::uint64_t>(index), index * 40,
                               false);
    output = bounded.finish_frame(plan, {}, std::nullopt);
  }
  expect_true(output.mode == TrackingMode::kLost && !output.control_valid &&
                  output.detector_candidates_queued == 0,
              "long detector-free loss remains bounded and invalid");

  // A correction-before-evidence bug would move the coast center/velocity,
  // commit a template update, and accept the collapsed visual box.
  ControllerConfig coast_config = config;
  coast_config.stable_frames_for_update = 9;
  coast_config.recent_update_interval_ms = 1;
  const BBox stable{60, 40, 20, 20};
  const FrameSize coast_frame{240, 160};
  const auto seed = [&](LongTermController& controller, int count = 8) {
    controller.initialize(stable, 0, 0, coast_frame,
                          make_fixed_target_class(0, true));
    for (int frame = 1; frame <= count; ++frame) {
      const SearchPlan tick = controller.begin_frame(frame, frame * 40, false);
      expect_true(controller.finish_frame(
          tick, reliable_pair(tick, stable, frame), std::nullopt).accepted,
          "stable observations establish the target");
    }
  };
  const auto collapse = [&](LongTermController& controller, int frame,
                            std::int64_t timestamp) {
    const SearchPlan tick = controller.begin_frame(frame, timestamp, true);
    return controller.finish_frame(
        tick, reliable_pair(tick, BBox{66, 40, 14, 20}, frame), std::nullopt);
  };

  ResolvedControllerFixture direct(coast_config);
  seed(direct);
  plan = direct.begin_frame(9, 360, true);
  MotionEstimator untouched = direct.motion_;
  const BBox predicted_before_trigger = direct.motion_.current_bbox();
  const BBox accepted_before_trigger = direct.current_bbox();
  const auto generation_before = direct.detector_eligibility_generation_;
  output = direct.finish_frame(
      plan, reliable_pair(plan, BBox{66, 40, 14, 20}, 9), std::nullopt);
  expect_true(plan.mode == TrackingMode::kTracking &&
                  output.mode == TrackingMode::kOcclusionHold &&
                  output.quality == QualityLevel::kReliable &&
                  output.occlusion_hold_triggered &&
                  output.occlusion_trigger_reason == OcclusionTriggerReason::kSevereWidth &&
                  output.occlusion_coast_age_frames == 1 &&
                  output.occlusion_hold_remaining_frames == 12 &&
                  !output.accepted && output.control_valid &&
                  output.motion_control_authorized &&
                  output.hypothesis_source == HypothesisSource::kMotion,
              "RELIABLE severe width triggers directly and authorizes coast age one");
  expect_near(output.bbox.x, predicted_before_trigger.x, 1e-5F,
              "trigger uses the motion center rather than the collapsed observation");
  expect_near(output.bbox.width, 20, 1e-5F, "trigger freezes the stable width");
  expect_near(direct.current_bbox().x, accepted_before_trigger.x, 1e-5F,
              "trigger never commits the abnormal tracker bbox");
  expect_true(output.template_action == TemplateAction::kNone &&
                  !direct.recent_probation_ &&
                  direct.detector_eligibility_generation_ == generation_before + 1 &&
                  direct.confirmations_.empty() &&
                  direct.detector_candidates_.empty() &&
                  !direct.active_detector_candidate_ &&
                  direct.loss_start_ms_ == std::optional<std::int64_t>(360),
              "trigger precedes template effects and clears loss eligibility");
  untouched.freeze_scale(20, 20);
  const BBox next_expected = untouched.predict(400);
  plan = direct.begin_frame(10, 400, true);
  expect_near(plan.predicted_bbox.x, next_expected.x, 1e-5F,
              "trigger does not correct motion position or velocity");
  direct.finish_frame(plan, {}, std::nullopt);

  // A staged template must not be committed or rolled back by a trigger.
  ResolvedControllerFixture probation(coast_config);
  seed(probation);
  plan = probation.begin_frame(9, 360, false);
  output = probation.finish_frame(plan, reliable_pair(plan, stable, 9), std::nullopt);
  expect_true(output.template_action == TemplateAction::kStageRecent,
              "fixture has a staged recent template");
  output = collapse(probation, 10, 400);
  expect_true(output.occlusion_hold_triggered &&
                  output.template_action == TemplateAction::kNone &&
                  probation.recent_probation_ && probation.probation_reliable_frames_ == 0,
              "trigger cannot commit or roll back a staged template");

  for (bool start_uncertain : {false, true}) {
    ResolvedControllerFixture gradual(coast_config);
    seed(gradual);
    int frame = 9;
    if (start_uncertain) {
      plan = gradual.begin_frame(frame, frame * 40, true);
      output = gradual.finish_frame(
          plan, {rejected_observation(plan, TemplateKind::kAnchor, stable)}, std::nullopt);
      expect_true(output.mode == TrackingMode::kUncertain && !output.control_valid,
                  "ordinary one-frame quality loss enters uncertain");
      ++frame;
    }
    plan = gradual.begin_frame(frame, frame * 40, true);
    expect_true(plan.run_tracker && !plan.request_detector,
                "tracking and uncertain continue per-frame NanoTrack without detector");
    auto pair = reliable_pair(plan, BBox{61, 40, 18, 20}, frame);
    for (auto& observation : pair) observation.metrics.peak_margin = 0.16F;
    output = gradual.finish_frame(plan, pair, std::nullopt);
    expect_true(!output.occlusion_hold_triggered &&
                    output.occlusion_suspicion_active &&
                    output.occlusion_reference_width == std::optional<float>(20),
                "first shrink freezes the stable reference before accepting smaller scale");
    ++frame;
    plan = gradual.begin_frame(frame, frame * 40, true);
    pair = reliable_pair(plan, BBox{62, 40, 16, 20}, frame);
    for (auto& observation : pair) observation.metrics.peak_margin = 0.16F;
    output = gradual.finish_frame(plan, pair, std::nullopt);
    expect_true(output.occlusion_hold_triggered &&
                    output.occlusion_trigger_reason == OcclusionTriggerReason::kGradualWidthPeak &&
                    output.occlusion_width_shrink_frames == 2 &&
                    output.occlusion_reference_width == std::optional<float>(20) &&
                    output.bbox.width == 20 && output.control_valid,
                "two shrinking RELIABLE frames with peak drop trigger from tracking or uncertain");
  }

  // A missing frame must not join shrinking observations into one consecutive
  // run, but two real adjacent shrink steps after the gap may still trigger.
  ResolvedControllerFixture interrupted_shrink(coast_config);
  seed(interrupted_shrink);
  plan = interrupted_shrink.begin_frame(9, 360, false);
  interrupted_shrink.finish_frame(
      plan, reliable_pair(plan, BBox{61, 40, 18, 20}, 9), std::nullopt);
  output = reject_frame(interrupted_shrink, 10, 400);
  expect_true(output.occlusion_suspicion_active &&
                  output.occlusion_width_shrink_frames == 0 &&
                  output.occlusion_height_shrink_frames == 0 &&
                  output.occlusion_clean_frames == 0 &&
                  output.occlusion_reference_width == std::optional<float>(20) &&
                  !output.occlusion_width_ratio && !output.occlusion_height_ratio &&
                  !output.occlusion_severe_evidence && !output.occlusion_gradual_evidence,
              "empty frame preserves frozen reference but interrupts evidence continuity");
  plan = interrupted_shrink.begin_frame(11, 440, false);
  auto after_gap = reliable_pair(plan, BBox{62, 40, 16, 20}, 11);
  for (auto& observation : after_gap) observation.metrics.peak_margin = 0.16F;
  output = interrupted_shrink.finish_frame(plan, after_gap, std::nullopt);
  expect_true(!output.occlusion_hold_triggered && !output.control_valid &&
                  output.occlusion_width_shrink_frames == 0 &&
                  output.occlusion_peak_margin_evidence,
              "width18 empty width16 cannot trigger a nonconsecutive gradual coast");
  for (int frame : {12, 13}) {
    plan = interrupted_shrink.begin_frame(frame, frame * 40, false);
    const BBox shrinking = frame == 12 ? BBox{62.5F, 40, 15, 20}
                                      : BBox{62.8F, 40, 14.4F, 20};
    output = interrupted_shrink.finish_frame(
        plan, {weak_observation(plan, TemplateKind::kAnchor, shrinking)}, std::nullopt);
    expect_true(output.occlusion_hold_triggered == (frame == 13) &&
                    output.occlusion_width_shrink_frames ==
                        static_cast<std::size_t>(frame - 11) &&
                    output.occlusion_reference_width == std::optional<float>(20),
                "two adjacent shrink steps after the new baseline can trigger using frozen reference");
  }

  // Geometry disagreement is evidence even when the second template is weak;
  // a lone recent template does not constitute anchor/recent disagreement.
  for (bool weak_disagreeing_recent : {false, true}) {
    ResolvedControllerFixture template_evidence(coast_config);
    seed(template_evidence);
    for (int frame : {9, 10}) {
      plan = template_evidence.begin_frame(frame, frame * 40, false);
      const BBox shrinking = frame == 9 ? BBox{61, 40, 18, 20}
                                       : BBox{62, 40, 16, 20};
      std::vector<TrackerObservation> observations;
      if (weak_disagreeing_recent) {
        observations = {reliable_observation(plan, TemplateKind::kAnchor, shrinking),
                        weak_observation(plan, TemplateKind::kRecent, BBox{90, 40, 20, 20})};
      } else {
        observations = {reliable_observation(plan, TemplateKind::kRecent, shrinking)};
      }
      output = template_evidence.finish_frame(plan, observations, std::nullopt);
    }
    expect_true(output.occlusion_template_evidence == weak_disagreeing_recent &&
                    output.occlusion_hold_triggered == weak_disagreeing_recent,
                "template evidence requires actual anchor/recent bbox disagreement");
  }

  for (int sample_count : {2, 3, 7, 8}) {
    ResolvedControllerFixture partial(coast_config);
    seed(partial, sample_count);
    output = collapse(partial, sample_count + 1, (sample_count + 1) * 40);
    expect_true(output.occlusion_hold_triggered == (sample_count >= 3),
                "severe trigger needs at least three stable samples");
    if (sample_count >= 3) {
      expect_true(output.occlusion_reference_source ==
                      (sample_count == 8 ? OcclusionReferenceSource::kFullStableMedian
                                         : OcclusionReferenceSource::kPartialStableMedian),
                  "trigger publishes partial or full reference provenance");
    }
  }

  // Frame count governs coast; the resumed state is independently time-driven.
  const std::int64_t irregular_offsets[] =
      {0, 1, 7, 100, 101, 1000, 1001, 1020, 5000, 5100, 9000, 9001, 12000};
  for (std::int64_t gap : {1, 40, 1000}) {
    ResolvedControllerFixture bounded_coast(coast_config);
    seed(bounded_coast);
    output = collapse(bounded_coast, 9, 360);
    int valid_ages = output.control_valid ? 1 : 0;
    for (int age = 2; age <= 12; ++age) {
      const std::int64_t timestamp = 360 +
          (gap == 1000 ? irregular_offsets[age - 1] : (age - 1) * gap);
      plan = bounded_coast.begin_frame(8 + age, timestamp, true);
      expect_true(plan.mode == TrackingMode::kOcclusionHold &&
                      plan.run_tracker == (age == 5 || age == 10) && !plan.request_detector &&
                      !plan.detector_request && plan.motion_control_authorized &&
                      plan.occlusion_coast_age_frames == static_cast<std::size_t>(age) &&
                      plan.hold_remaining_frames == static_cast<std::size_t>(13 - age),
                  "ages two through twelve plan frozen motion with periodic probes and no detector");
      DetectorBatch old_batch{1, 40, {{stable, 0.99F, 0}}, 0};
      output = bounded_coast.finish_frame(
          plan, {reliable_observation(plan, TemplateKind::kAnchor,
                                      BBox{66, 40, 14, 20}, 8 + age)}, old_batch);
      valid_ages += output.control_valid ? 1 : 0;
      expect_true(output.control_valid && output.motion_control_authorized &&
                      !output.accepted && output.bbox.width == 20 &&
                      output.bbox.height == 20 &&
                      output.occlusion_coast_age_frames == static_cast<std::size_t>(age) &&
                      output.template_action == TemplateAction::kNone &&
                      output.detector_candidates_queued == 0,
                  "single-template observations and stale detector boxes cannot replace coast control");
    }
    expect_true(valid_ages == 12, "inclusive coast authorizes exactly twelve frames");
    plan = bounded_coast.begin_frame(
        21, 360 + (gap == 1000 ? irregular_offsets[12] : 12 * gap), true);
    const TrackingMode expected = gap == 1 ? TrackingMode::kUncertain
        : gap == 40 ? TrackingMode::kLocalRecovery : TrackingMode::kLost;
    expect_true(plan.mode == expected && plan.run_tracker &&
                    !plan.motion_control_authorized &&
                    plan.occlusion_coast_age_frames == 0 &&
                    plan.predicted_bbox.width == 20 && plan.predicted_bbox.height == 20,
                "age thirteen resumes the elapsed-time mode with frozen search scale");
    output = bounded_coast.finish_frame(plan, {}, std::nullopt);
    expect_true(!output.control_valid && !output.motion_control_authorized,
                "age thirteen revokes coast even with detector work enabled");
  }

  // A trigger clears already queued hypotheses and pending NanoTrack confirmation.
  ResolvedControllerFixture pending(coast_config);
  seed(pending);
  pending.confirmations_.push_back({8, stable});
  pending.detector_candidates_.push_back({1, {stable, 0.99F, 0}, 0, {stable}, 1});
  output = collapse(pending, 9, 360);
  expect_true(output.occlusion_hold_triggered && pending.confirmations_.empty() &&
                  pending.detector_candidates_.empty(),
              "coast trigger clears pending confirmations and detector candidates");

  // Explicit reselect works with an open trigger frame, mid coast and pending loss.
  for (int reset_age : {0, 1, 6, 13}) {
    ResolvedControllerFixture reset(coast_config);
    seed(reset);
    if (reset_age == 0) {
      reset.begin_frame(9, 360, false);
    } else {
      collapse(reset, 9, 360);
      for (int age = 2; age <= reset_age; ++age)
        reject_frame(reset, 8 + age, 360 + (age - 1) * 40);
    }
    reset.initialize(BBox{20, 20, 30, 30}, 50, 5000, coast_frame,
                     make_fixed_target_class(0, true));
    expect_true(!reset.loss_start_ms_ && !reset.motion_.scale_frozen() &&
                    reset.confirmations_.empty() && reset.detector_candidates_.empty(),
                "reselect clears loss, frozen scale and pending recovery");
    plan = reset.begin_frame(51, 5040, true);
    output = reset.finish_frame(plan, reliable_pair(plan, BBox{26, 20, 18, 30}, 51),
                                std::nullopt);
    expect_true(plan.mode == TrackingMode::kTracking &&
                    plan.occlusion_coast_age_frames == 0 &&
                    !plan.motion_control_authorized &&
                    !output.occlusion_hold_triggered && !output.occlusion_reference_width,
                "reselect discards old evidence and coast authorization");
  }

  ControllerConfig same_frame_config = coast_config;
  same_frame_config.occlusion_hold_frames = 1;
  ResolvedControllerFixture same_frame_batch(same_frame_config);
  same_frame_batch.initialize(stable, 0, 0, coast_frame,
                              make_fixed_target_class(0, true));
  reject_frame(same_frame_batch, 1, 40);
  plan = same_frame_batch.begin_frame(2, 1100, true);
  const DetectorRequest previous_request = *plan.detector_request;
  same_frame_batch.finish_frame(plan, {}, std::nullopt);
  for (int frame = 3; frame <= 11; ++frame) {
    plan = same_frame_batch.begin_frame(frame, 1176 + frame, false);
    same_frame_batch.finish_frame(plan, reliable_pair(plan, stable, frame), std::nullopt);
  }
  plan = same_frame_batch.begin_frame(12, 1188, false);
  DetectorBatch late_batch{previous_request.frame_id,
                          previous_request.timestamp_ms,
                          {{stable, 0.99F, 0}}, previous_request.generation};
  output = same_frame_batch.finish_frame(
      plan, reliable_pair(plan, BBox{66, 40, 14, 20}, 12), late_batch);
  expect_true(output.occlusion_hold_triggered && output.control_valid &&
                  output.detector_status == DetectorBatchStatus::kAccepted &&
                  output.detector_candidates_queued == 0 &&
                  output.detector_candidate_diagnostics.size() == 1 &&
                  !output.detector_candidate_diagnostics[0].queued &&
                  output.detector_candidate_diagnostics[0].rejection ==
                      DetectorCandidateRejection::kHoldInvalidated,
              "coast invalidates a still-fresh candidate ingested on its trigger frame");
  plan = same_frame_batch.begin_frame(13, 5000, true);
  expect_true(plan.hypothesis_source == HypothesisSource::kMotion &&
                  plan.detector_request->generation == previous_request.generation + 1,
              "post-coast detector requests use the incremented generation");
  late_batch.source_frame_id = plan.frame_id;
  late_batch.source_timestamp_ms = plan.timestamp_ms;
  output = same_frame_batch.finish_frame(plan, {}, late_batch);
  expect_true(!output.control_valid && output.detector_candidates_queued == 0 &&
                  output.detector_candidate_diagnostics[0].rejection ==
                      DetectorCandidateRejection::kHoldInvalidated,
              "pre-coast generations remain ineligible after the coast budget expires");

  ResolvedControllerFixture abandoned(coast_config);
  seed(abandoned);
  collapse(abandoned, 9, 360);
  abandoned.begin_frame(10, 400, false);
  abandoned.abort_frame();
  plan = abandoned.begin_frame(11, 440, false);
  expect_true(plan.mode == TrackingMode::kUncertain &&
                  !plan.motion_control_authorized && plan.run_tracker,
              "aborting an unfinished coast frame immediately ends its authorization");
  abandoned.finish_frame(plan, {}, std::nullopt);

  // Finite out-of-frame predictions are clipped before control is authorized.
  ResolvedControllerFixture clipped(coast_config);
  seed(clipped);
  collapse(clipped, 9, 360);
  clipped.motion_.velocity_x_ = 100000;
  plan = clipped.begin_frame(10, 400, true);
  output = clipped.finish_frame(plan, {}, std::nullopt);
  expect_true(output.control_valid && output.bbox.x >= 0 &&
                  output.bbox.x + output.bbox.width <= coast_frame.width &&
                  output.bbox.width == 20,
              "finite off-frame motion is safely clipped at frozen scale");

  for (float bad_velocity : {std::numeric_limits<float>::quiet_NaN(),
                             std::numeric_limits<float>::infinity()}) {
    ResolvedControllerFixture invalid_motion(coast_config);
    seed(invalid_motion);
    collapse(invalid_motion, 9, 360);
    invalid_motion.motion_.velocity_x_ = bad_velocity;
    bool threw = false;
    bool produced_output = false;
    try {
      plan = invalid_motion.begin_frame(10, 400, true);
      invalid_motion.finish_frame(plan, {}, std::nullopt);
      produced_output = true;
    } catch (const std::runtime_error&) {
      threw = true;
    }
    expect_true(threw && !produced_output && !invalid_motion.frame_open_ &&
                    invalid_motion.hold_remaining_frames_ == 0,
                "non-finite motion aborts the frame with no output and revokes coast");
    invalid_motion.initialize(stable, 20, 800, coast_frame);
    output = reject_frame(invalid_motion, 21, 840);
    expect_true(!output.control_valid,
                "motion exception cannot leave control authority after reinitialization");
  }

  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "long-term controller tests passed\n";
  return 0;
}
