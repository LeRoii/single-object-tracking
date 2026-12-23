#include "long_term_runtime.hpp"
#include "detector_crop.hpp"
#include "target_class_session.hpp"
#include "tracking_log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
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

class FakeTracker final : public nanotrack::ShortTermTracker {
 public:
  bool reuse_safe = false;
  bool guarded_visual = false;
  std::optional<nanotrack::BBox> measured_shape;
  std::function<void(nanotrack::RuntimeFrameResult&)> on_visual_finish;
  int visual_completions = 0;
  void configure_visual_tracking(const nanotrack::ControllerConfig& config) override {
    guarded_visual = config.guarded_visual_tracking_enabled;
    visual_completions = 0;
  }
  void finish_visual_tracking(const nanotrack::ImageView&,
                              nanotrack::RuntimeFrameResult& result) override {
    ++visual_completions;
    if (measured_shape) result.output.tracking_bbox = *measured_shape;
    if (on_visual_finish) on_visual_finish(result);
  }
  void initialize(const nanotrack::ImageView&,
                  const nanotrack::BBox& bbox) override {
    ++initialize_calls;
    initialized = true;
    pending_template_id.reset();
    recent_template_generation = safe_template_generation = 0;
    committed_bbox = bbox;
    if (on_initialize) on_initialize();
  }

  std::vector<nanotrack::TrackerObservation> infer(
      const nanotrack::ImageView&,
      const nanotrack::SearchPlan& plan,
      nanotrack::TemplateHeadExecution& heads) override {
    ++infer_calls;
    inferred_plans.push_back(plan);
    if (on_infer) on_infer();
    ++search_token;
    heads = {true, plan.template_run_mode == nanotrack::TemplateRunMode::kRecentAndSafe,
             plan.template_run_mode == nanotrack::TemplateRunMode::kStagedAndRecent, false};
    if (reuse_safe && heads.safe) {
      heads.safe = false;
      heads.safe_reused_recent = true;
    }
    if (observation_override) return *observation_override;
    if (!emit_reliable && !emit_weak) return {};
    const nanotrack::ResponseMetrics metrics = emit_weak
        ? nanotrack::ResponseMetrics{0.45F, 0.40F, 2.5F, 3.0F, 0.04F}
        : nanotrack::ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F};
    const nanotrack::BBox bbox = emit_weak ? weak_bbox :
        reliable_bbox.value_or(plan.predicted_bbox);
    const auto observed_frame = invalid_observation ? plan.frame_id + 1 : plan.frame_id;
    auto secondary_template = nanotrack::TemplateKind::kAnchor;
    if (emit_recent_safe_roles) {
      secondary_template = plan.template_run_mode == nanotrack::TemplateRunMode::kStagedAndRecent
          ? nanotrack::TemplateKind::kStaged : nanotrack::TemplateKind::kSafe;
    }
    std::vector<nanotrack::TrackerObservation> observations{
        nanotrack::TrackerObservation{observed_frame, plan.timestamp_ms,
                                      bbox, metrics,
                                      secondary_template,
                                      search_token},
        nanotrack::TrackerObservation{plan.frame_id, plan.timestamp_ms,
                                      bbox, metrics,
                                      nanotrack::TemplateKind::kRecent,
                                      search_token},
    };
    if (emit_recent_safe_roles &&
        plan.template_run_mode == nanotrack::TemplateRunMode::kRecentOnly) {
      observations.erase(observations.begin());
    }
    return observations;
  }

  void commit_bbox(const nanotrack::BBox& bbox) override {
    ++commit_calls;
    if (on_commit) on_commit();
    committed_bbox = bbox;
    if (on_commit_after_write) on_commit_after_write();
  }
  void restore_bbox(const nanotrack::BBox& bbox) noexcept override {
    committed_bbox = bbox;
  }
  void prepare_recent(const nanotrack::ImageView&, const nanotrack::BBox& bbox,
                      std::uint64_t id) override {
    ++stage_calls;
    last_prepare_id = id;
    pending_template_id = id;
    staged_bbox = bbox;
    if (on_stage) on_stage();
  }
  bool commit_recent(std::uint64_t id) noexcept override {
    ++recent_commit_calls;
    last_commit_id = id;
    if (on_recent_commit) on_recent_commit();
    if (reject_commit || pending_template_id != id) return false;
    safe_template_generation = recent_template_generation;
    recent_template_generation = id;
    pending_template_id.reset();
    return true;
  }
  bool abort_recent(std::uint64_t id) noexcept override {
    ++rollback_calls;
    last_abort_id = id;
    if (on_rollback) on_rollback();
    if (reject_abort || pending_template_id != id) return false;
    pending_template_id.reset();
    return true;
  }
  void discard_staged_recent() noexcept override { pending_template_id.reset(); }

  bool reject_commit = false;
  bool reject_abort = false;
  std::optional<std::uint64_t> pending_template_id;
  std::uint64_t last_prepare_id = 0;
  std::uint64_t last_commit_id = 0;
  std::uint64_t last_abort_id = 0;
  std::uint64_t recent_template_generation = 0;
  std::uint64_t safe_template_generation = 0;
  bool initialized = false;
  bool emit_reliable = true;
  bool emit_recent_safe_roles = false;
  bool emit_weak = false;
  bool invalid_observation = false;
  std::optional<nanotrack::BBox> reliable_bbox;
  std::optional<std::vector<nanotrack::TrackerObservation>> observation_override;
  std::vector<nanotrack::SearchPlan> inferred_plans;
  nanotrack::BBox weak_bbox{43, 33, 14, 14};
  int infer_calls = 0;
  int initialize_calls = 0;
  int commit_calls = 0;
  int stage_calls = 0;
  int recent_commit_calls = 0;
  int rollback_calls = 0;
  std::uint64_t search_token = 0;
  nanotrack::BBox committed_bbox{};
  nanotrack::BBox staged_bbox{};
  std::function<void()> on_initialize;
  std::function<void()> on_infer;
  std::function<void()> on_commit;
  std::function<void()> on_commit_after_write;
  std::function<void()> on_stage;
  std::function<void()> on_recent_commit;
  std::function<void()> on_rollback;
};

class FakeDetector final : public nanotrack::DetectorAdapter {
 public:
  bool available() const override { return enabled; }
  bool can_submit() const override { return enabled && ready; }
  void submit(const nanotrack::ImageView& image,
              const nanotrack::DetectorRequest& request) override {
    if (!can_submit()) throw std::logic_error("fake detector is busy");
    ++submit_calls;
    last_request = request;
    last_image_width = image.width;
    last_image_height = image.height;
    ready = false;
    if (request.purpose == nanotrack::DetectorRequestPurpose::kInitialization) {
      if (fail_blocking) {
        fail_next_poll = true;
      } else {
        auto batch = blocking_batch.value_or(nanotrack::DetectorBatch{});
        batch.source_frame_id = request.frame_id;
        batch.source_timestamp_ms = request.timestamp_ms;
        batch.generation = request.generation;
        batch.request_id = next_request_id++;
        batch.purpose = request.purpose;
        next_batch = std::move(batch);
      }
      return;
    }
    if (complete_immediately &&
        !(request.purpose == nanotrack::DetectorRequestPurpose::kVisualOcclusion &&
          blocking_batch)) {
      nanotrack::DetectorBatch batch;
      batch.source_frame_id = request.frame_id;
      batch.source_timestamp_ms = request.timestamp_ms;
      batch.source_timestamp_ms -= source_age_ms;
      batch.generation = request.generation;
      batch.purpose = request.purpose;
      batch.candidates = automatic_candidates;
      next_batch = batch;
    }
  }
  std::optional<nanotrack::DetectorBatch> poll() override {
    ++poll_calls;
    if (fail_next_poll) {
      fail_next_poll = false;
      enabled = false;
      throw std::runtime_error("fake detector inference failed");
    }
    if (!next_batch && !ready && blocking_batch &&
        last_request.purpose == nanotrack::DetectorRequestPurpose::kVisualOcclusion) {
      auto batch = *blocking_batch;
      batch.source_frame_id = last_request.frame_id;
      batch.source_timestamp_ms = last_request.timestamp_ms;
      batch.purpose = last_request.purpose;
      // Older visual fixtures expressed boxes on the removed 640 canvas.
      // Convert their coordinates at this fake-adapter boundary.
      for (auto& candidate : batch.candidates) {
        if (candidate.bbox.x < last_image_width &&
            candidate.bbox.y < last_image_height) continue;
        const float factor = last_request.roi.width / 320.0F;
        candidate.bbox = {
            last_request.roi.x + (candidate.bbox.x - 160.0F) * factor,
            last_request.roi.y + (candidate.bbox.y - 160.0F) * factor,
            candidate.bbox.width * factor,
            candidate.bbox.height * factor};
      }
      next_batch = std::move(batch);
    }
    auto result = next_batch;
    next_batch.reset();
    if (result) ready = true;
    return result;
  }
  std::optional<nanotrack::DetectorBlockingResult> detect_blocking(
      const nanotrack::ImageView&,
      const nanotrack::DetectorRequest& request) override {
    ++blocking_calls;
    blocking_request = request;
    // Model the adapter's quiesce/consume boundary; worker details have their
    // own real-adapter tests. Nothing left here may leak into runtime polling.
    next_batch.reset();
    ready = true;
    if (fail_blocking) throw std::runtime_error("initialization inference failed");
    if (!enabled || !blocking_batch) return std::nullopt;
    auto batch = *blocking_batch;
    batch.source_frame_id = request.frame_id;
    batch.source_timestamp_ms = request.timestamp_ms;
    batch.generation = request.generation;
    batch.request_id = next_request_id++;
    batch.purpose = request.purpose;
    return nanotrack::DetectorBlockingResult{batch.request_id, batch};
  }

  bool enabled = false;
  bool ready = true;
  bool fail_next_poll = false;
  bool complete_immediately = false;
  std::int64_t source_age_ms = 0;
  std::vector<nanotrack::DetectorCandidate> automatic_candidates;
  int submit_calls = 0;
  int poll_calls = 0;
  int blocking_calls = 0;
  bool fail_blocking = false;
  std::uint64_t next_request_id = 9001;
  nanotrack::DetectorRequest last_request{};
  int last_image_width = 0;
  int last_image_height = 0;
  nanotrack::DetectorRequest blocking_request{};
  std::optional<nanotrack::DetectorBatch> next_batch;
  std::optional<nanotrack::DetectorBatch> blocking_batch;
};

bool same_bbox(const nanotrack::BBox& a, const nanotrack::BBox& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

void seed_coast(nanotrack::LongTermRuntime& runtime, FakeTracker& tracker,
                const nanotrack::ImageView& image) {
  runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
  for (int frame = 1; frame <= 8; ++frame)
    runtime.process_frame(image, frame, frame * 40);
  tracker.reliable_bbox = nanotrack::BBox{43, 30, 14, 20};
  const auto trigger = runtime.process_frame(image, 9, 360);
  expect_true(trigger.output.occlusion_hold_triggered &&
                  trigger.output.occlusion_coast_age_frames == 1 &&
                  trigger.output.control_valid && !trigger.output.accepted &&
                  tracker.commit_calls == 8 && !trigger.tracker_skipped,
              "runtime trigger runs inference but never commits collapsed observation");
  tracker.reliable_bbox.reset();
}

void test_visual_history_commit(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  FakeTracker tracker;
  NullDetectorAdapter detector;
  for (bool enabled : {true, false}) {
    ControllerConfig config;
    config.guarded_visual_tracking_enabled = enabled;
    LongTermRuntime runtime(config, tracker, detector);
    tracker.on_initialize = [&] {
      expect_true(tracker.guarded_visual == enabled && tracker.visual_completions == 0,
                  "profile is applied before seeding each visual template");
    };
    runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
    tracker.on_commit_after_write = [] { throw std::runtime_error("interrupted"); };
    bool interrupted = false;
    try { runtime.process_frame(image, 1, 40); }
    catch (const std::runtime_error&) { interrupted = true; }
    expect_true(interrupted && tracker.visual_completions == 0,
                "interrupted frame does not advance visual history");
    tracker.on_commit_after_write = {};
    const auto retry = runtime.process_frame(image, 1, 40);
    expect_true(retry.output.accepted && tracker.visual_completions == (enabled ? 1 : 0),
                "successful retry advances only the enabled visual path once");
  }
}

void test_adaptive_coast_execution(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  for (bool search_hits : {false, true}) {
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(ControllerConfig{}, tracker, detector, {0, 1, {}});
    seed_coast(runtime, tracker, image);
    for (int age = 2; age <= 12; ++age) {
      tracker.emit_reliable = search_hits && (age == 5 || age == 10);
      const auto result = runtime.process_frame(image, 8 + age, 360 + age * 211);
      const bool search = age == 5 || age == 10;
      const bool confirm = search_hits && (age == 6 || age == 11);
      expect_true(result.tracker_skipped == !(search || confirm) &&
                      result.plan.run_tracker == (search || confirm) &&
                      result.output.occlusion_probe_type == (search ? OcclusionProbeType::kSearch :
                          confirm ? OcclusionProbeType::kConfirm : OcclusionProbeType::kNone),
                  "runtime executes only controller search/confirm plans at age " + std::to_string(age));
      expect_true(result.output.occlusion_coast_age_frames == static_cast<std::size_t>(age) &&
                      result.output.control_valid && result.output.motion_control_authorized &&
                      result.output.hypothesis_source == HypothesisSource::kMotion &&
                      !result.output.accepted && !result.output.reacquired &&
                      same_bbox(result.output.bbox, BBox{40, 30, 20, 20}) &&
                      tracker.commit_calls == 8 && tracker.stage_calls == 0,
                  "unconfirmed coast keeps frozen motion control without tracker/template commits");
      expect_true(!result.plan.request_detector && !result.detector.request_submitted &&
                      detector.submit_calls == 0 && detector.poll_calls == 8 + age,
                  "coast polls once per processed frame and never submits detector work");
    }
    std::vector<std::uint64_t> actual;
    for (const auto& plan : tracker.inferred_plans)
      if (plan.frame_id >= 9) actual.push_back(plan.frame_id);
    expect_true(actual == (search_hits ? std::vector<std::uint64_t>{9, 13, 14, 18, 19} :
                                        std::vector<std::uint64_t>{9, 13, 18}),
                "exact runtime inference sequence contains trigger, search 5/10 and immediate confirms only");
    const auto expired = runtime.process_frame(image, 21, 4000);
    expect_true(!expired.tracker_skipped && !expired.output.motion_control_authorized &&
                    !expired.output.control_valid,
                "runtime cannot emit a thirteenth motion-authorized coast frame");
  }

  for (int hit_age : {5, 10}) {
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(ControllerConfig{}, tracker, detector, {0, 1, {}});
    seed_coast(runtime, tracker, image);
    RuntimeFrameResult result;
    for (int age = 2; age <= hit_age + 1; ++age) {
      tracker.emit_reliable = age >= hit_age;
      result = runtime.process_frame(image, 8 + age, 360 + age * 40);
    }
    expect_true(result.plan.occlusion_probe_type == OcclusionProbeType::kConfirm &&
                    result.output.mode == TrackingMode::kTracking && result.output.accepted &&
                    result.output.reacquired && result.output.control_valid &&
                    !result.output.motion_control_authorized && tracker.commit_calls == 9 &&
                    detector.submit_calls == 0,
                "runtime commits exactly once after successful immediate coast confirmation");
  }
}

void test_runtime_commits_stabilized_bbox(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.max_accepted_scale_step_ratio = 0.05F;
  config.accepted_scale_deadband_ratio = 0.02F;
  config.accepted_scale_smoothing_alpha = 0.10F;
  config.accepted_scale_median_window_frames = 5;
  config.accepted_scale_direction_confirm_frames = 3;
  config.accepted_scale_output_hysteresis_px = 0.75F;
  config.accepted_center_smoothing_alpha = 0.35F;
  config.accepted_center_max_correction_ratio = 0.25F;
  config.max_center_distance = 10.0F;
  config.max_area_log_change = 10.0F;
  config.max_aspect_log_change = 10.0F;
  FakeTracker tracker;
  FakeDetector detector;
  LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
  runtime.initialize(image, BBox{40, 30, 100, 48}, 0, 0);
  float previous_center = 90.0F;
  float maximum_final_center_step = 0.0F;
  for (int frame = 1; frame <= 16; ++frame) {
    const float height = frame > 8 && frame % 2 == 1 ? 49.0F : 48.0F;
    const float raw_center = frame > 8 && frame % 2 == 1 ? 80.0F : 100.0F;
    tracker.reliable_bbox =
        BBox{raw_center - 75.0F, 54.0F - 0.5F * height, 150, height};
    const RuntimeFrameResult result =
        runtime.process_frame(image, frame, frame * 40);
    expect_true(result.output.accepted && tracker.commit_calls == frame &&
                    same_bbox(tracker.committed_bbox,
                              result.output.tracking_bbox),
                "runtime commits each frame's fast tracking state");
    expect_true(same_bbox(result.output.display_bbox, result.output.bbox),
                "runtime preserves bbox as the display compatibility alias");
    const float final_center =
        result.output.bbox.x + 0.5F * result.output.bbox.width;
    maximum_final_center_step = std::max(
        maximum_final_center_step, std::fabs(final_center - previous_center));
    previous_center = final_center;
    if (frame > 8) {
      expect_true(result.output.bbox.height == 48.0F,
                  "runtime commit keeps alternating accepted height sticky");
    }
  }
  expect_true(maximum_final_center_step < 10.0F,
              "runtime commit follows stabilized center rather than alternating raw center");
  const int commits_before_reject = tracker.commit_calls;
  tracker.emit_reliable = false;
  const RuntimeFrameResult rejected = runtime.process_frame(image, 17, 680);
  expect_true(!rejected.output.accepted &&
                  tracker.commit_calls == commits_before_reject,
              "runtime cannot commit an unaccepted output");
}

void test_uncertain_runtime_cadence(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.uncertain_ms = 10000;
  config.local_recovery_ms = 20000;
  config.assisted_recovery_ms = 30000;
  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
  runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
  tracker.emit_reliable = false;
  const std::vector<std::int64_t> timestamps{1, 7, 240, 241, 2000, 7000};
  for (std::size_t i = 0; i < timestamps.size(); ++i) {
    const auto result = runtime.process_frame(image, 1 + i * 13, timestamps[i]);
    expect_true(result.output.mode == TrackingMode::kUncertain && !result.tracker_skipped &&
                    result.plan.run_tracker && tracker.infer_calls == static_cast<int>(i + 1) &&
                    detector.poll_calls == static_cast<int>(i + 1) && detector.submit_calls == 0,
                "UNCERTAIN runs tracker and polls every processed frame despite irregular gaps");
  }
}

void test_motion_search_detector_failure_isolation(
    const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.motion_search_confidence_ms = 1000;
  config.detector_interval_ms = 100;
  FakeTracker tracker;
  tracker.emit_reliable = false;
  FakeDetector detector;
  detector.enabled = true;
  LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
  runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);

  RuntimeFrameResult result = runtime.process_frame(image, 1, 40);
  expect_true(result.output.control_valid && !result.plan.request_detector,
              "runtime search entry keeps motion control before scheduling");
  detector.fail_next_poll = true;
  result = runtime.process_frame(image, 2, 80);
  expect_true(result.plan.request_detector && result.detector.request_submitted &&
                  result.detector.error == "fake detector inference failed" &&
                  result.output.control_valid &&
                  result.output.control_source == ControlSource::kMotionSearch &&
                  !result.output.accepted && tracker.commit_calls == 0 &&
                  tracker.stage_calls == 0 && tracker.rollback_calls == 0,
              "detector exception cannot interrupt motion control or mutate tracker templates");
}

void test_runtime_atomic_search_commit(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.motion_search_confidence_ms = 1000;
  config.recent_probation_frames = 2;
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  tracker.emit_reliable = false;
  FakeDetector detector;
  LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
  runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  runtime.process_frame(image, 1, 40);
  tracker.emit_reliable = true;
  RuntimeFrameResult first = runtime.process_frame(image, 2, 80);
  expect_true(!first.output.accepted && first.output.recovery_candidate_key &&
                  tracker.commit_calls == 0 && tracker.stage_calls == 0,
              "runtime first search hit performs no bbox or template commit");
  RuntimeFrameResult second = runtime.process_frame(image, 3, 120);
  expect_true(second.plan.recovery_probe == first.output.recovery_candidate_key &&
                  second.output.accepted && second.output.reacquired &&
                  second.output.accepted_observation_path ==
                      AcceptedObservationPath::kSearchReacquisition &&
                  tracker.commit_calls == 1 && tracker.stage_calls == 1 &&
                  same_bbox(tracker.committed_bbox,
                            second.output.tracking_bbox) &&
                  same_bbox(tracker.staged_bbox,
                            second.output.tracking_bbox),
              "completed runtime cleanup preserves the first hit for atomic second-hit commit");
  RuntimeFrameResult ordinary = runtime.process_frame(image, 4, 160);
  expect_true(ordinary.plan.template_run_mode == TemplateRunMode::kStagedAndRecent &&
                  ordinary.output.accepted && !ordinary.output.reacquired &&
                  tracker.commit_calls == 2 && tracker.stage_calls == 1,
              "later ordinary tracking cannot repeat the reacquired pulse or stage");
}

void test_ordinary_probation_preserves_reliable_recent(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  // Use the deployed thresholds and the failing run's response values. Only
  // shorten the update schedule so each fixture reaches ordinary probation.
  for (int scenario = 0; scenario < 6; ++scenario) {
    ControllerConfig config;
    config.reliable_psr = 4.2F;
    config.reliable_peak_margin = 0.04F;
    config.weak_psr = 4.0F;
    config.weak_peak_margin = 0.02F;
    config.stable_frames_for_update = 1;
    config.recent_update_interval_ms = 1;
    config.recent_probation_frames = 2;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
    const BBox bbox{40, 30, 20, 20};
    runtime.initialize(image, bbox, 0, 0);
    const auto prepared = runtime.process_frame(image, 1, 40);
    expect_true(prepared.output.accepted && tracker.pending_template_id &&
                    tracker.stage_calls == 1,
                "ordinary update prepares a new slot while keeping recent committed");
    const auto slot = tracker.pending_template_id;
    const auto generation = tracker.recent_template_generation;
    const ResponseMetrics reliable{0.999421F, 0.966561F, 5.595691F, 13.985470F, 0.151307F};
    ResponseMetrics trial{0.998890F, 0.945427F, 6.218279F, 18.156029F, 0.010054F};
    if (scenario == 1) trial.peak_margin = 0.03F;  // Weak new template.
    ResponseMetrics old = reliable;
    if (scenario == 2) old = trial;  // Both rejected.
    if (scenario == 3) old.peak_margin = 0.03F;  // Old only weak.
    const BBox trial_bbox = scenario == 4 ? BBox{52, 30, 20, 20} : bbox;
    if (scenario == 4) trial = reliable;  // Reliable heads disagree geometrically.
    tracker.observation_override = std::vector<TrackerObservation>{
        {2, 80, bbox, old, TemplateKind::kRecent, 2}};
    if (scenario != 5) {  // Missing staged observation remains fail-closed.
      tracker.observation_override->push_back(
          {2, 80, trial_bbox, trial, TemplateKind::kStaged, 2});
    }
    const auto result = runtime.process_frame(image, 2, 80);
    const bool keep_recent = scenario < 2;
    expect_true(result.output.accepted == keep_recent &&
                    result.output.template_action == TemplateAction::kRollbackRecent &&
                    result.output.template_transition_result == TemplateTransitionResult::kApplied &&
                    !result.output.template_probation_active &&
                    !tracker.pending_template_id && tracker.last_abort_id == slot &&
                    tracker.rollback_calls == 1 && tracker.recent_commit_calls == 0 &&
                    tracker.recent_template_generation == generation,
                "ordinary failed trial aborts only staged slot; reliable recent alone may continue");
    if (keep_recent) {
      expect_true(result.output.mode == TrackingMode::kTracking &&
                      result.output.control_valid && !result.output.reacquired &&
                      tracker.commit_calls == 2 && same_bbox(tracker.committed_bbox, bbox),
                  "rollback frame still commits reliable old-head location and keeps tracking");
      tracker.observation_override.reset();
      const auto next = runtime.process_frame(image, 3, 120);
      expect_true(next.plan.template_run_mode == TemplateRunMode::kRecentOnly &&
                      next.output.accepted && !next.output.reacquired &&
                      next.output.mode == TrackingMode::kTracking,
                  "following frame uses surviving recent without entering reacquisition");
    }
  }
}

void test_ordinary_probation_near_psr_dip(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](const BBox& staged_box, float recent_psr) {
    ControllerConfig config;
    config.reliable_psr = 4.2F;
    config.weak_psr = 4.0F;
    config.recognized_suspect_min_failed_metrics = 3;
    config.stable_frames_for_update = 1;
    config.recent_update_interval_ms = 1;
    config.recent_probation_frames = 2;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    const BBox box{40, 30, 20, 20};
    runtime.initialize(image, box, 0, 0);
    const auto prepared = runtime.process_frame(image, 1, 40);
    expect_true(prepared.output.accepted && tracker.pending_template_id,
                "probation PSR fixture stages an ordinary recent template");
    tracker.observation_override = std::vector<TrackerObservation>{
        {2, 80, box, {0.964489F, 0.90F, recent_psr, 10.940928F, 0.123009F},
         TemplateKind::kRecent, 2},
        {2, 80, staged_box, {0.999992F, 0.90F, 7.688055F, 16.0F, 0.15F},
         TemplateKind::kStaged, 2}};
    const auto frame = runtime.process_frame(image, 2, 80);
    return std::pair{frame, tracker.rollback_calls};
  };
  const BBox box{40, 30, 20, 20};
  const auto [aligned, aligned_rollback] = run(box, 4.193734F);
  expect_true(aligned.output.accepted &&
                  aligned.output.tracking_phase == TrackingPhase::kTracking &&
                  aligned.output.selected_template == TemplateKind::kRecent &&
                  aligned.output.template_action == TemplateAction::kRollbackRecent &&
                  aligned_rollback == 1,
              "aligned staged head keeps committed Recent through a single near-threshold PSR dip");
  const auto [split, split_rollback] = run(BBox{100, 30, 20, 20}, 4.193734F);
  const auto [collapsed, collapsed_rollback] = run(box, 3.9F);
  expect_true(!split.output.accepted && !collapsed.output.accepted &&
                  split_rollback == 1 && collapsed_rollback == 1,
              "spatially split staged head or below-weak PSR cannot rescue ordinary probation");
}

void test_controller_rejects_stale_transition_acknowledgements() {
  using namespace nanotrack;
  ControllerConfig config;
  config.stable_frames_for_update = 1;
  config.recent_update_interval_ms = 1;
  config.recent_probation_frames = 1;
  const BBox bbox{40, 30, 20, 20};
  const ResponseMetrics metrics{0.9F, 0.89F, 10.0F, 12.0F, 0.20F};
  LongTermController controller(config);
  controller.initialize(bbox, 0, 0, {320, 240});
  const auto first = controller.begin_frame(1, 40, false);
  const auto prepared = controller.finish_frame(
      first, {{1, 40, bbox, metrics, TemplateKind::kRecent, 1}}, std::nullopt);
  const auto stage = *prepared.template_transition;
  expect_true(prepared.template_transition_result == TemplateTransitionResult::kPending &&
                  !controller.has_template_probation() &&
                  !controller.resolve_template_transition(stage.transaction_id + 1, true),
              "a prepared request cannot advance controller probation before matching acknowledgement");
  expect_true(controller.resolve_template_transition(stage.transaction_id, true) &&
                  !controller.resolve_template_transition(stage.transaction_id, true) &&
                  controller.has_template_probation(),
              "stage acknowledgement is accepted once");
  const auto second = controller.begin_frame(2, 80, false);
  const auto terminal = controller.finish_frame(
      second, {{2, 80, bbox, metrics, TemplateKind::kRecent, 2},
               {2, 80, bbox, metrics, TemplateKind::kStaged, 2}}, std::nullopt);
  const auto commit = *terminal.template_transition;
  expect_true(commit.action == TemplateAction::kCommitRecent &&
                  commit.template_slot_id == stage.transaction_id &&
                  commit.transaction_id > stage.transaction_id &&
                  !controller.resolve_template_transition(stage.transaction_id, true) &&
                  controller.has_template_probation(),
              "delayed prepare acknowledgement cannot commit the same physical slot");
  expect_true(controller.resolve_template_transition(commit.transaction_id, true) &&
                  !controller.resolve_template_transition(commit.transaction_id, true) &&
                  !controller.has_template_probation(),
              "the matching terminal request resolves exactly once");
  const auto third = controller.begin_frame(3, 120, false);
  const auto pending = controller.finish_frame(
      third, {{3, 120, bbox, metrics, TemplateKind::kRecent, 3}}, std::nullopt);
  controller.initialize(bbox, 3, 120, {320, 240});
  expect_true(!controller.resolve_template_transition(pending.template_transition->transaction_id, true),
              "reinitialization invalidates unacknowledged work");
  const auto fresh = controller.begin_frame(4, 160, false);
  const auto new_stage = controller.finish_frame(
      fresh, {{4, 160, bbox, metrics, TemplateKind::kRecent, 4}}, std::nullopt);
  expect_true(new_stage.template_transition->transaction_id > pending.template_transition->transaction_id,
              "controller reinitialization preserves monotonically increasing request IDs");
  controller.abort_frame();
  expect_true(!controller.resolve_template_transition(new_stage.template_transition->transaction_id, true) &&
                  !controller.has_template_probation(),
              "aborted acknowledgement cannot replay on later frames");
}

void test_runtime_transition_failures(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.stable_frames_for_update = 1;
  config.recent_update_interval_ms = 1;
  config.recent_probation_frames = 1;
  config.motion_search_enabled = true;
  config.motion_search_confidence_ms = 1000;
  const BBox roi{40, 30, 20, 20};
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  NullDetectorAdapter detector;
  LongTermRuntime runtime(config, tracker, detector);
  runtime.initialize(image, roi, 0, 0);
  tracker.on_stage = [] { throw std::runtime_error("template extraction failed"); };
  auto frame = runtime.process_frame(image, 1, 40);
  expect_true(frame.output.accepted && frame.output.template_transition &&
                  !frame.output.template_transition_applied &&
                  frame.output.template_transition_result ==
                      TemplateTransitionResult::kPrepareFailed &&
                  !frame.output.template_probation_active && tracker.rollback_calls == 1 &&
                  tracker.last_abort_id == tracker.last_prepare_id,
              "failed ordinary prepare aborts its slot and publishes ordinary tracking");
  const auto failed_id = frame.output.template_transition->transaction_id;
  tracker.on_stage = {};
  frame = runtime.process_frame(image, 2, 80);
  expect_true(frame.plan.template_run_mode == TemplateRunMode::kRecentOnly &&
                  frame.output.template_transition_applied &&
                  frame.output.template_transition->transaction_id > failed_id,
              "a fresh frame may prepare a newer transaction on committed templates");
  const auto staged_id = frame.output.template_transition->transaction_id;
  tracker.reject_commit = true;
  frame = runtime.process_frame(image, 3, 120);
  expect_true(frame.output.template_transition_result == TemplateTransitionResult::kTrackerRejected &&
                  frame.output.template_transition->transaction_id > staged_id &&
                  !frame.output.template_probation_active &&
                  !tracker.pending_template_id && tracker.recent_commit_calls == 1 &&
                  tracker.last_commit_id == staged_id && tracker.last_abort_id == staged_id,
              "a false commit discards staged features and reports unapplied once");

  runtime.initialize(image, roi, 3, 120);
  frame = runtime.process_frame(image, 4, 160);
  expect_true(frame.output.template_transition->transaction_id > staged_id,
              "reinitialization preserves the transaction ID high-water mark");
  tracker.emit_reliable = false;
  tracker.reject_abort = true;
  frame = runtime.process_frame(image, 5, 200);
  expect_true(frame.output.template_transition_result == TemplateTransitionResult::kTrackerRejected &&
                  !frame.output.template_probation_active && !tracker.pending_template_id &&
                  tracker.last_abort_id == tracker.last_prepare_id,
              "a false abort is reported and physical staged state is discarded");

  runtime.initialize(image, roi, 5, 200);
  tracker.reject_abort = false;
  tracker.reject_commit = false;
  tracker.emit_reliable = true;
  const auto committed_stage = runtime.process_frame(image, 6, 240).output.template_transition;
  frame = runtime.process_frame(image, 7, 280);
  expect_true(frame.output.template_transition_applied && committed_stage &&
                  tracker.recent_template_generation == committed_stage->template_slot_id &&
                  tracker.safe_template_generation == 0,
              "successful commit rotates the previous recent feature into safe");
  tracker.emit_reliable = false;
  runtime.process_frame(image, 8, 320);
  tracker.emit_reliable = true;
  tracker.reliable_bbox = BBox{44, 30, 20, 20};
  runtime.process_frame(image, 9, 360);
  tracker.on_stage = [] { throw std::runtime_error("recovery extraction failed"); };
  frame = runtime.process_frame(image, 10, 400);
  expect_true(frame.output.template_transition && frame.output.template_transition->recovery &&
                  !frame.output.template_transition_applied && !frame.output.accepted &&
                  !frame.output.reacquired && frame.output.tracking_phase == TrackingPhase::kSearching &&
                  frame.output.control_source == ControlSource::kMotionSearch &&
                  same_bbox(runtime.controller().current_bbox(), roi) &&
                  same_bbox(tracker.committed_bbox, roi) && !tracker.pending_template_id &&
                  tracker.recent_template_generation == committed_stage->template_slot_id &&
                  tracker.safe_template_generation == 0,
              "failed recovery prepare preserves both committed templates and search authorization");
  tracker.on_stage = {};
  frame = runtime.process_frame(image, 11, 440);
  expect_true(!frame.output.accepted && frame.output.recovery_confirmation_hits == 1 &&
                  frame.plan.template_run_mode == TemplateRunMode::kRecentAndSafe,
              "recovery starts a fresh confirmation after a failed transaction");

  tracker.on_commit = [] { throw std::runtime_error("post-prepare bbox commit failed"); };
  bool bbox_commit_failed = false;
  try { runtime.process_frame(image, 12, 480); }
  catch (const std::runtime_error&) { bbox_commit_failed = true; }
  expect_true(bbox_commit_failed && !tracker.pending_template_id &&
                  !runtime.controller().has_template_probation() &&
                  tracker.last_abort_id == tracker.last_prepare_id &&
                  same_bbox(runtime.controller().current_bbox(), roi),
              "post-finish bbox failure aborts the physical slot and controller request synchronously");
  tracker.on_commit = {};
  frame = runtime.process_frame(image, 13, 520);
  expect_true(!frame.output.accepted && frame.output.recovery_confirmation_hits == 1 &&
                  frame.plan.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                  !frame.template_slot_revocation,
              "post-finish exception neither replays recovery nor revokes an unlogged new slot");

}

void test_runtime_rolls_back_finished_frames(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox roi{40, 30, 20, 20};
  const BBox moved{45, 30, 20, 20};
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.motion_search_confidence_ms = 1000;
  config.recent_probation_frames = 1;
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  NullDetectorAdapter detector;
  LongTermRuntime runtime(config, tracker, detector);
  runtime.initialize(image, roi, 0, 0);
  tracker.reliable_bbox = moved;
  tracker.on_commit = [] { throw std::runtime_error("bbox write failed"); };
  bool thrown = false;
  try { runtime.process_frame(image, 1, 40); }
  catch (const std::runtime_error&) { thrown = true; }
  expect_true(thrown && same_bbox(runtime.controller().current_bbox(), roi) &&
                  same_bbox(tracker.committed_bbox, roi),
              "ordinary bbox failure restores completed controller geometry");
  tracker.on_commit = {};
  tracker.on_commit_after_write = [] { throw std::runtime_error("bbox write failed after mutation"); };
  thrown = false;
  try { runtime.process_frame(image, 1, 40); }
  catch (const std::runtime_error&) { thrown = true; }
  expect_true(thrown && same_bbox(runtime.controller().current_bbox(), roi) &&
                  same_bbox(tracker.committed_bbox, roi),
              "post-mutation bbox failure restores both controller and tracker geometry");
  tracker.on_commit_after_write = {};
  bool retried = false;
  try { retried = runtime.process_frame(image, 1, 40).output.accepted; }
  catch (const std::exception&) {}
  expect_true(retried, "ordinary bbox failure leaves the same timestamp retryable");

  runtime.initialize(image, roi, 1, 40);
  tracker.emit_reliable = false;
  runtime.process_frame(image, 2, 80);
  tracker.emit_reliable = true;
  runtime.process_frame(image, 3, 120);
  const auto stage = runtime.process_frame(image, 4, 160);
  expect_true(stage.output.reacquired && stage.output.template_transition_applied,
              "recovery-commit fixture reaches acknowledged probation");
  const auto previous_bbox = roi;
  tracker.reliable_bbox = BBox{47, 30, 20, 20};
  tracker.reject_commit = true;
  const auto rejected = runtime.process_frame(image, 5, 200);
  expect_true(rejected.output.template_transition_result == TemplateTransitionResult::kTrackerRejected &&
                  !rejected.output.template_transition_applied && !rejected.output.accepted &&
                  !rejected.output.trusted_for_state_update &&
                  rejected.output.tracking_phase == TrackingPhase::kSearching &&
                  rejected.output.control_source == ControlSource::kMotionSearch &&
                  !tracker.pending_template_id &&
                  same_bbox(tracker.committed_bbox, previous_bbox) &&
                  same_bbox(runtime.controller().current_bbox(), previous_bbox),
              "rejected recovery commit restores the original trusted bboxes and publishes motion search");
  const auto next = runtime.process_frame(image, 6, 240);
  expect_true(next.plan.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                  !next.output.accepted && next.output.recovery_confirmation_hits == 1,
              "rejected recovery commit starts a fresh confirmation on the next frame");

  config.motion_search_confidence_ms = 35;
  FakeTracker expired_tracker;
  expired_tracker.emit_recent_safe_roles = true;
  LongTermRuntime expired_runtime(config, expired_tracker, detector);
  expired_runtime.initialize(image, roi, 0, 0);
  expired_tracker.emit_reliable = false;
  expired_runtime.process_frame(image, 1, 40);
  expired_tracker.emit_reliable = true;
  expired_runtime.process_frame(image, 2, 80);
  const auto expired_stage = expired_runtime.process_frame(image, 3, 120);
  expired_tracker.reject_commit = true;
  const auto expired_commit = expired_runtime.process_frame(image, 4, 160);
  expect_true(expired_stage.output.reacquired && !expired_commit.output.accepted &&
                  expired_commit.output.control_valid &&
                  expired_commit.output.control_source == ControlSource::kMotionSearch &&
                  expired_commit.output.template_transition_result == TemplateTransitionResult::kTrackerRejected,
              "failed recovery commit resumes bounded search without accepting observation control");
}

void test_runtime_reports_unlogged_slot_revocations(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.stable_frames_for_update = 1;
  config.recent_update_interval_ms = 1;
  config.recent_probation_frames = 1;
  const BBox bbox{40, 30, 20, 20};
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  NullDetectorAdapter detector;
  LongTermRuntime runtime(config, tracker, detector);
  runtime.initialize(image, bbox, 0, 0);
  const auto staged = runtime.process_frame(image, 1, 40);
  expect_true(staged.output.template_transition_applied &&
                  staged.output.template_transition->template_slot_id == 1,
              "revocation fixture starts with logged stage slot one");

  tracker.on_commit_after_write = [] { throw std::runtime_error("bbox write failed"); };
  bool threw = false;
  try { runtime.process_frame(image, 2, 80); }
  catch (const std::runtime_error&) { threw = true; }
  tracker.on_commit_after_write = {};
  expect_true(threw && !tracker.pending_template_id, "unlogged failure revokes physical stage");
  expect_true(!runtime.acknowledge_template_slot_revocation(1),
              "a revocation cannot be acknowledged before a row delivers it");
  const auto retry = runtime.process_frame(image, 2, 80);
  const auto row = make_tracking_log_row(retry);
  expect_true(retry.output.template_transition_applied &&
                  retry.output.template_transition->transaction_id == 3 &&
                  retry.output.template_transition->template_slot_id == 3 &&
                  retry.template_slot_revocation && retry.template_slot_revocation->slot_id == 1 &&
                  retry.template_slot_revocation->reason == TemplateSlotRevocationReason::kFrameApplicationFailed &&
                  tracking_frame_json(row).find("\"revoked_template_slot_id\":1") != std::string::npos,
              "retry records the old slot revocation alongside a fresh stage after the burned ID");
  expect_true(!runtime.acknowledge_template_slot_revocation(3),
              "acknowledging a new stage cannot consume a pending revocation");
  const auto before_rejected_frame = tracker.infer_calls;
  const auto before_rejected_commit = tracker.commit_calls;
  const auto trusted_bbox = runtime.controller().current_bbox();
  bool unacknowledged_frame_rejected = false;
  try { runtime.process_frame(image, 3, 120); }
  catch (const std::logic_error&) { unacknowledged_frame_rejected = true; }
  bool unacknowledged_reset_rejected = false;
  try { runtime.initialize(image, bbox, 2, 80); }
  catch (const std::logic_error&) { unacknowledged_reset_rejected = true; }
  expect_true(unacknowledged_frame_rejected && unacknowledged_reset_rejected &&
                  tracker.infer_calls == before_rejected_frame &&
                  tracker.commit_calls == before_rejected_commit &&
                  tracker.pending_template_id == 3 &&
                  same_bbox(runtime.controller().current_bbox(), trusted_bbox),
              "an unacknowledged revocation blocks later frames and reselection before mutation");
  expect_true(runtime.acknowledge_template_slot_revocation(1) &&
                  !runtime.acknowledge_template_slot_revocation(1),
              "successful revocation acknowledgement matches once");
  // Avoid masking the failure on the old runtime if it already consumed frame 3.
  if (!unacknowledged_frame_rejected) return;

  tracker.on_commit_after_write = [] { throw std::runtime_error("second bbox write failed"); };
  threw = false;
  try { runtime.process_frame(image, 3, 120); }
  catch (const std::runtime_error&) { threw = true; }
  tracker.on_commit_after_write = {};
  const auto later = runtime.process_frame(image, 3, 120);
  expect_true(threw && later.template_slot_revocation &&
                  later.template_slot_revocation->slot_id == 3 &&
                  later.output.template_transition_applied &&
                  later.output.template_transition->template_slot_id == 5 &&
                  !later.template_heads.staged,
              "acknowledgement makes room for the next revocation and fresh stage");
  expect_true(runtime.acknowledge_template_slot_revocation(3),
              "second revocation can be acknowledged independently");
  const auto replacement = later.output.template_transition->template_slot_id;
  runtime.initialize(image, bbox, 3, 120);
  const auto reinitialized = runtime.process_frame(image, 4, 160);
  expect_true(reinitialized.template_slot_revocation &&
                  reinitialized.template_slot_revocation->slot_id == replacement &&
                  reinitialized.template_slot_revocation->reason == TemplateSlotRevocationReason::kReinitialized,
              "reinitialization explicitly reports the revoked physical slot");
}

void test_runtime_target_class_recovery_requests(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox roi{40, 30, 20, 20};
  // Automatic initialization is tested with both a known match and no match;
  // a fixed class disabled at initialization must stay disabled even if its
  // detector becomes ready later. Status alone is not the eligibility gate.
  for (int scenario : {0, 1, 2}) {
    FakeTracker tracker;
    tracker.emit_reliable = false;
    FakeDetector detector;
    detector.enabled = scenario != 2;
    detector.complete_immediately = true;
    DetectorBatch initialization_batch;
    initialization_batch.candidates = {{scenario == 1 ? roi : BBox{150, 80, 20, 20}, 0.9F, 0}};
    detector.blocking_batch = initialization_batch;
    LongTermRuntime runtime(ControllerConfig{}, tracker, detector,
                            {scenario == 2 ? 0 : -1, 1, {}});
    const auto initialized = runtime.initialize(image, roi, 0, 0);
    const bool eligible = scenario == 1;
    expect_true(initialized.target_class.target_class_allows_recovery == eligible &&
                    initialized.target_class.status == (scenario == 0 ? TargetClassStatus::kUnknown :
                        scenario == 1 ? TargetClassStatus::kEstablished : TargetClassStatus::kFixed) &&
                    detector.blocking_calls == 0 &&
                    detector.submit_calls == (scenario == 2 ? 0 : 1),
                "initial class establishment remains independent of recovery request eligibility");
    detector.enabled = true;
    runtime.process_frame(image, 1, 100);
    const std::int64_t timestamps[] = {299, 300, 1099, 1100, 1599, 1600, 3099, 3100, 3600};
    const int known_request_counts[] = {0, 0, 0, 1, 1, 2, 3, 3, 4};
    for (std::size_t index = 0; index < 9; ++index) {
      const auto result = runtime.process_frame(image, index + 2, timestamps[index]);
      const int expected = eligible ? known_request_counts[index] : 0;
      expect_true(detector.submit_calls == expected + (scenario == 2 ? 0 : 1) &&
                      (!result.detector.request_submitted || eligible) &&
                      (!result.plan.request_detector || eligible) &&
                      detector.poll_calls == static_cast<int>(index + 2) +
                          (scenario == 2 ? 0 : 1) &&
                      tracker.infer_calls == static_cast<int>(index + 2) &&
                      !result.output.control_valid && !result.output.reacquired &&
                      !result.output.accepted && result.output.detector_candidates_queued == 0,
                  "runtime submits only eligible recovery work at unchanged cadence for scenario " +
                      std::to_string(scenario) + " at " + std::to_string(timestamps[index]) + " ms");
    }
    expect_true(detector.blocking_calls == 0,
                "recovery never repeats initialization class establishment");
  }
}

void test_late_precoast_batches(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  for (int arrival_age : {5, 12, 13, 14}) {
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(ControllerConfig{}, tracker, detector, {0, 1, {}});
    runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
    tracker.emit_reliable = false;
    runtime.process_frame(image, 1, 40);
    runtime.process_frame(image, 2, 1100);
    expect_true(detector.submit_calls == 1, "fixture owns a real pending pre-coast runtime request");
    const auto request = detector.last_request;
    tracker.emit_reliable = true;
    for (int frame = 3; frame <= 11; ++frame)
      runtime.process_frame(image, frame, 1080 + frame * 10);
    tracker.reliable_bbox = BBox{43, 30, 14, 20};
    expect_true(runtime.process_frame(image, 12, 1200).output.occlusion_hold_triggered,
                "pending request survives accepted recovery until new coast invalidates it");
    tracker.reliable_bbox.reset();
    tracker.emit_reliable = false;
    for (int age = 2; age <= arrival_age + 1; ++age) {
      if (age == arrival_age) {
        DetectorBatch batch{request.frame_id, request.timestamp_ms,
                            {{BBox{40, 30, 20, 20}, 0.99F, 0}}};
        batch.generation = request.generation;
        batch.raw_candidate_count = 7;
        batch.filtered_candidate_count = 1;
        batch.timing = DetectorTiming{1, 2, 3, 6};
        detector.next_batch = batch;
      }
      const auto result = runtime.process_frame(image, 11 + age, 1190 + age * 10);
      expect_true(result.output.detector_candidates_queued == 0 &&
                      !result.plan.detector_candidate_id &&
                      !result.output.detector_candidate_locked && !result.output.reacquired &&
                      !result.output.accepted && tracker.commit_calls == 8 &&
                      result.output.hypothesis_source == HypothesisSource::kMotion,
                  "pre-coast batch never queues, activates or authorizes recovery");
      if (age == arrival_age) {
        expect_true(result.detector.batch_received && result.detector.batch_frame_id == 2 &&
                        result.detector.raw_candidate_count == 7 &&
                        result.detector.filtered_candidate_count == 1 &&
                        result.detector.timing.total_ms == 6 &&
                        result.output.detector_candidate_diagnostics.size() == 1 &&
                        result.output.detector_candidate_diagnostics[0].drawable &&
                        !result.output.detector_candidate_diagnostics[0].batch_eligible &&
                        !result.output.detector_candidate_diagnostics[0].queued &&
                        result.output.detector_candidate_diagnostics[0].rejection ==
                            DetectorCandidateRejection::kHoldInvalidated,
                    "late pre-coast batch retains diagnostics and HOLD_INVALIDATED at age " +
                        std::to_string(age));
      }
      expect_true(age <= 12 ? result.output.motion_control_authorized && result.output.control_valid :
                             !result.output.motion_control_authorized && !result.output.control_valid,
                  "late detector completion cannot change the coast control budget");
    }
    expect_true(detector.submit_calls == 1, "no extra detector submission occurs in UNCERTAIN or coast");
  }
}

void test_probe_failure_and_same_frame_reselect(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  struct ProbeFailure { int age; };
  for (int failed_age : {5, 6, 10, 11}) {
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(ControllerConfig{}, tracker, detector, {0, 1, {}});
    seed_coast(runtime, tracker, image);
    for (int age = 2; age < failed_age; ++age) {
      tracker.emit_reliable = age == failed_age - 1;
      runtime.process_frame(image, 8 + age, 360 + age * 10);
    }
    tracker.on_infer = [=] { throw ProbeFailure{failed_age}; };
    bool surfaced = false;
    try { runtime.process_frame(image, 8 + failed_age, 360 + failed_age * 10); }
    catch (const ProbeFailure& error) { surfaced = error.age == failed_age; }
    tracker.on_infer = {};
    tracker.emit_reliable = false;
    const auto next = runtime.process_frame(image, 9 + failed_age, 370 + failed_age * 10);
    expect_true(surfaced && !next.output.motion_control_authorized && !next.output.control_valid &&
                    !next.output.reacquired && next.plan.occlusion_probe_type == OcclusionProbeType::kNone &&
                    !next.plan.detector_candidate_id && next.output.occlusion_probe_confirmation_hits == 0 &&
                    next.plan.run_tracker && !next.tracker_skipped && tracker.commit_calls == 8,
                "search/confirm inference throw surfaces error and revokes coast/candidate without poisoning next frame");
    expect_true(runtime.initialize(image, {80, 40, 10, 10}, 9 + failed_age,
                                   370 + failed_age * 10).initialization_index == 2,
                "caller can reselect cleanly after a failed probe and continuation");
  }

  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  LongTermRuntime runtime(ControllerConfig{}, tracker, detector, {0, 1, {}});
  seed_coast(runtime, tracker, image);
  RuntimeFrameResult search;
  for (int age = 2; age <= 5; ++age)
    search = runtime.process_frame(image, 8 + age, 360 + age * 10);
  expect_true(search.output.occlusion_probe_confirmation_hits == 1,
              "same-frame reselect fixture has a pending successful search probe");
  runtime.initialize(image, {80, 40, 10, 10}, 13, 410);
  detector.next_batch = DetectorBatch{13, 410, {{BBox{40, 30, 20, 20}, 0.99F, 0}}};
  tracker.emit_reliable = false;
  const auto fresh = runtime.process_frame(image, 14, 420);
  expect_true(fresh.plan.mode == TrackingMode::kTracking &&
                  fresh.plan.occlusion_probe_type == OcclusionProbeType::kNone &&
                  fresh.plan.occlusion_coast_age_frames == 0 &&
                  !fresh.output.occlusion_reference_width && !fresh.output.reacquired &&
                  !fresh.output.control_valid && fresh.output.detector_candidates_queued == 0 &&
                  fresh.output.detector_candidate_diagnostics[0].rejection ==
                      DetectorCandidateRejection::kGenerationInvalidated &&
                  same_bbox(tracker.committed_bbox, BBox{80, 40, 10, 10}),
              "same decoded-frame reselect clears old probe/reference and separately invalidates detector session");
  tracker.observation_override = search.observations;
  bool rejected = false;
  try { runtime.process_frame(image, 15, 430); }
  catch (const std::invalid_argument&) { rejected = true; }
  tracker.observation_override.reset();
  const auto continued = runtime.process_frame(image, 16, 440);
  expect_true(rejected && !continued.output.reacquired && !continued.output.control_valid &&
                  !continued.output.motion_control_authorized && tracker.commit_calls == 8,
              "old-session probe observations fail identity validation without a stale confirm or tracker commit");
}

void test_frame_lifetime(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const ControllerConfig config;
  const TargetClassRuntimeConfig target_config{4, 9, {}};
  const BBox roi{40, 30, 20, 20};
  const BBox reselected_roi{80, 40, 10, 10};
  NullDetectorAdapter detector;
  FakeTracker tracker;
  LongTermRuntime runtime(config, tracker, detector, target_config);
  runtime.initialize(image, roi, 0, 0);
  auto reject_reentrant_initialize = [&] {
    const auto index = runtime.last_initialization().initialization_index;
    const int calls = tracker.initialize_calls;
    bool rejected = false;
    try { runtime.initialize(image, reselected_roi, 1, 40); }
    catch (const std::logic_error&) { rejected = true; }
    expect_true(rejected && runtime.last_initialization().initialization_index == index &&
                    tracker.initialize_calls == calls &&
                    same_bbox(runtime.controller().current_bbox(), roi),
                "tracker commit/template callback rejects reselect until process_frame returns");
  };
  tracker.on_commit = reject_reentrant_initialize;
  runtime.process_frame(image, 1, 40);
  tracker.on_commit = {};
  expect_true(runtime.initialize(image, roi, 1, 100).initialization_index == 2,
              "reselect becomes available after commit callback frame returns");

  tracker.on_stage = reject_reentrant_initialize;
  tracker.on_recent_commit = reject_reentrant_initialize;
  for (std::uint64_t frame = 2; frame <= 19; ++frame) {
    runtime.process_frame(image, frame, frame * 100);
  }
  expect_true(tracker.stage_calls == 1 && tracker.recent_commit_calls == 1,
              "reentrant guards are exercised by reachable stage and recent-commit actions");
  expect_true(runtime.initialize(image, roi, 19, 1900).initialization_index == 3,
              "reselect becomes available after template commit frame returns");
  for (std::uint64_t frame = 20; frame <= 34; ++frame) {
    runtime.process_frame(image, frame, frame * 100);
  }
  tracker.on_rollback = reject_reentrant_initialize;
  tracker.emit_reliable = false;
  runtime.process_frame(image, 35, 3500);
  expect_true(tracker.rollback_calls == 1,
              "reentrant guard is exercised by a reachable template rollback");
  expect_true(runtime.initialize(image, roi, 35, 3500).initialization_index == 4,
              "reselect becomes available after template rollback frame returns");

  FakeTracker nested_tracker;
  LongTermRuntime nested_runtime(config, nested_tracker, detector, target_config);
  nested_runtime.initialize(image, roi, 0, 0);
  bool in_callback = false;
  nested_tracker.on_commit = [&] {
    if (in_callback) return;
    in_callback = true;
    bool rejected = false;
    try { nested_runtime.process_frame(image, 2, 80); }
    catch (const std::logic_error&) { rejected = true; }
    in_callback = false;
    expect_true(rejected, "commit callback cannot open a nested runtime frame");
  };
  nested_runtime.process_frame(image, 1, 40);
  nested_tracker.on_commit = {};
  expect_true(nested_runtime.process_frame(image, 2, 80).output.accepted,
              "rejected nested frame leaves next outer frame identity available");

  struct TrackerFailure { int id; };
  FakeTracker infer_tracker;
  LongTermRuntime infer_runtime(config, infer_tracker, detector, target_config);
  infer_runtime.initialize(image, roi, 0, 0);
  infer_tracker.on_infer = [] { throw TrackerFailure{71}; };
  bool original_infer_error = false;
  try { infer_runtime.process_frame(image, 1, 40); }
  catch (const TrackerFailure& error) { original_infer_error = error.id == 71; }
  infer_tracker.on_infer = {};
  bool controller_abandoned = false;
  try { controller_abandoned = infer_runtime.process_frame(image, 2, 80).output.accepted; }
  catch (const std::exception&) {}
  bool infer_reinitialized = false;
  try { infer_reinitialized = infer_runtime.initialize(image, roi, 2, 80).initialization_index == 2; }
  catch (const std::exception&) {}
  expect_true(original_infer_error && controller_abandoned && infer_reinitialized,
              "infer exception preserves original error and abandons runtime/controller frame");

  FakeTracker finish_tracker;
  LongTermRuntime finish_runtime(config, finish_tracker, detector, target_config);
  finish_runtime.initialize(image, roi, 0, 0);
  finish_tracker.invalid_observation = true;
  bool finish_error = false;
  try { finish_runtime.process_frame(image, 1, 40); }
  catch (const std::invalid_argument& error) {
    finish_error = std::string(error.what()) == "tracker observation frame identity mismatch";
  }
  finish_tracker.invalid_observation = false;
  bool finish_reinitialized = false;
  try { finish_reinitialized = finish_runtime.initialize(image, roi, 1, 40).initialization_index == 2; }
  catch (const std::exception&) {}
  expect_true(finish_error && finish_reinitialized && finish_tracker.commit_calls == 0,
              "finish validation exception permits immediate reinitialize without tracker commit");

  for (bool template_failure : {false, true}) {
    FakeTracker action_tracker;
    LongTermRuntime action_runtime(config, action_tracker, detector, target_config);
    action_runtime.initialize(image, roi, 0, 0);
    action_tracker.reliable_bbox = BBox{41, 30, 20, 20};
    auto fail_action = [] { throw TrackerFailure{93}; };
    if (template_failure) action_tracker.on_stage = fail_action;
    else action_tracker.on_commit = fail_action;
    bool original_action_error = false;
    try {
      for (std::uint64_t frame = 1; frame <= 15; ++frame) {
        action_runtime.process_frame(image, frame, frame * 100);
      }
    } catch (const TrackerFailure& error) { original_action_error = error.id == 93; }
    expect_true(original_action_error != template_failure &&
                    same_bbox(action_runtime.controller().current_bbox(),
                              template_failure ? BBox{41, 30, 20, 20} : roi),
                "bbox callback rolls back its frame and prepare failure retains accepted tracking");
    action_tracker.on_commit = {};
    action_tracker.on_stage = {};
    bool action_reinitialized = false;
    try { action_reinitialized = action_runtime.initialize(image, roi, 15, 1500).initialization_index == 2; }
    catch (const std::exception&) {}
    expect_true(action_reinitialized && same_bbox(action_runtime.controller().current_bbox(), roi),
                "tracker action exception releases runtime guard for manual reinitialization");
  }
}

void test_vehicle_return_probe() {
  using namespace nanotrack;
  const std::vector<std::uint8_t> pixels(1600 * 1000 * 3, 110);
  const ImageView view{pixels.data(), 1600, 1000, 1600 * 3, 3};
  const BBox narrow{570, 410, 56, 68}, neighbor{400, 380, 225, 147};
  ControllerConfig cfg;
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.detector_aligned_initialization_enabled = true;
  expect_true(!cfg.road3_vehicle_return_probe, "vehicle recovery probe defaults off");
  cfg.road3_vehicle_rect_seed = true;
  cfg.road3_vehicle_passage = cfg.road3_vehicle_occlusion_guard = true;
  cfg.motion_search_enabled = cfg.recovery_requires_detector_support = true;
  cfg.recovery_confirmation_required = 3;
  cfg.detector_interval_ms = 100;
  TargetClassRuntimeConfig classes;
  classes.class_count = 3;
  classes.match_config.detector_profile = cfg.detector_profile;
  enum class Case { kValid, kDisabled, kEarly, kStale, kGeneration, kWeak, kRival, kNoObservation };
  for (auto test : {Case::kValid, Case::kDisabled, Case::kEarly, Case::kStale,
                    Case::kGeneration, Case::kWeak, Case::kRival, Case::kNoObservation}) {
    cfg.road3_vehicle_return_probe = test != Case::kDisabled;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch batch;
    batch.candidates = {{neighbor, .9F, 2}};
    detector.blocking_batch = batch;
    LongTermRuntime runtime(cfg, tracker, detector, classes);
    InitializationClassSelection selection;
    selection.measured_roi = true;
    const auto init = runtime.initialize(view, narrow, 0, 0, selection);
    expect_true(init.target_class.class_only_match, "retain only neighbour category");
    tracker.reliable_bbox = narrow;
    int due = 0;
    const int latency = test == Case::kEarly ? 3 : test == Case::kStale ? 5 : 4;
    const bool aligned = test == Case::kValid;
    bool saw_batch = false;
    for (int i = 1; i <= 26; ++i) {
      tracker.emit_reliable = i <= 9;
      if (i == due) {
        const auto& request = detector.last_request;
        batch.source_timestamp_ms = request.timestamp_ms;
        batch.source_frame_id = request.frame_id;
        batch.generation = request.generation;
        batch.purpose = request.purpose;
        batch.candidates = {{narrow, test == Case::kWeak ? .4F : .91F, 2}};
        if (test == Case::kRival)
          batch.candidates.push_back({{591, 412, 56, 68}, .4F, 2});
        if (test == Case::kGeneration) ++batch.generation;
        detector.next_batch = batch;
      }
      if (due && i >= due && i < due + 3 && test != Case::kNoObservation) {
        TrackerObservation a{static_cast<std::uint64_t>(i), i * 33, narrow,
                             {.92F, .90F, 10.F, 12.F, .2F}, TemplateKind::kRecent, tracker.search_token + 1};
        a.decoded_bbox = narrow;
        auto b = a;
        b.template_kind = TemplateKind::kSafe;
        tracker.observation_override = std::vector<TrackerObservation>{a, b};
      } else tracker.observation_override.reset();
      const auto result = runtime.process_frame(view, i, i * 33);
      if (!due && detector.last_request.purpose == DetectorRequestPurpose::kSearchRecovery)
        due = static_cast<int>(detector.last_request.frame_id) + latency;
      const bool steer = i == due && (aligned || test == Case::kNoObservation);
      expect_true(result.plan.vehicle_return_crop.has_value() == steer &&
                      result.output.vehicle_return_aligned == (i == due && aligned),
                  "confine local search to an unambiguous response about to expire");
      if (i == due) {
        saw_batch = result.detector.batch_received;
        expect_true(!result.output.reacquired && !result.output.observation_valid &&
                        result.output.recovery_confirmation_hits <= 1,
                    "one return or detector alone must never confirm recovery");
        if (steer) {
          const auto& actual = tracker.inferred_plans.back();
          expect_true(!actual.primary_tracking_crop && actual.search_scale == 1.F &&
                          actual.template_run_mode == TemplateRunMode::kRecentAndSafe,
                      "use one two-template local crop");
        }
        if (!aligned) break;
      }
      if (due && i == due + 2) {
        expect_true(result.output.reacquired && result.output.recovery_confirmation_hits == 3 &&
                        result.output.observation_valid &&
                        result.output.control_source == ControlSource::kObservation,
                    "three different frames confirm the supported recovery");
        break;
      }
    }
    expect_true(saw_batch, "fixture must deliver a search request");
  }
}

void test_measured_vehicle_end() {
  using namespace nanotrack;
  const BBox roi{420, 300, 480, 220};
  std::vector<std::uint8_t> pixels(1600 * 1000 * 3, 100);
  for (int y = 312; y < 364; ++y)
    for (int x = 432; x < 484; ++x) pixels[(y * 1600 + x) * 3 + 1] = 205;
  const ImageView image{pixels.data(), 1600, 1000, 1600 * 3, 3};
  ControllerConfig cfg;
  expect_true(!cfg.road3_vehicle_end_calibration && !cfg.road3_vehicle_occlusion_trend &&
                  !cfg.road3_vehicle_contrast_probe, "continuity options default off");
  expect_true(!cfg.road3_distinct_end_tracking && !cfg.road3_vehicle_contrast &&
                  !cfg.road3_vehicle_crossing_guard, "occlusion options default off");
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.detector_aligned_initialization_enabled = true;
  cfg.road3_vehicle_rect_seed = cfg.road3_vehicle_long_body = true;
  cfg.road3_vehicle_passage = cfg.road3_vehicle_occlusion_guard = true;
  cfg.guarded_visual_tracking_enabled = true;
  cfg.motion_search_enabled = cfg.recovery_requires_detector_support = true;
  TargetClassRuntimeConfig classes;
  classes.class_count = 3;
  classes.match_config.detector_profile = cfg.detector_profile;
  enum Case { Disabled, Click, Fixed, Known, DetectorError, Camera, LegacyOverlap, Active, NoResponse, Offset, Calibrated, Overlap, Failure };
  for (int test = Disabled; test <= Failure; ++test) {
    cfg.road3_distinct_end_tracking = test != Disabled;
    cfg.road3_vehicle_end_calibration = test == Calibrated || test == Overlap ||
        test == Camera || test == Click || test == Known || test == DetectorError || test == Fixed;
    cfg.tracking_safe_retry_enabled = test == Overlap;
    cfg.road3_vehicle_occlusion_trend = test == Calibrated || test == Overlap;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    detector.fail_blocking = test == DetectorError;
    classes.requested_class_id = test == Fixed ? 2 : -1;
    DetectorBatch batch;
    if (test == Known) batch.candidates = {{roi, .91F, 2}};
    if (test == LegacyOverlap || test == Overlap)
      batch.candidates = {{roi, .91F, 2}, {{435, 310, 465, 210}, .63F, 2}};
    detector.blocking_batch = batch;
    LongTermRuntime runtime(cfg, tracker, detector, classes);
    InitializationClassSelection selection;
    selection.measured_roi = test != Click;
    const auto init = runtime.initialize(image, roi, 0, 0, selection,
        test == Camera ? std::optional<CameraTranslation>(CameraTranslation{}) : std::nullopt);
    const auto crop = tracker.committed_bbox;
    expect_true(init.local_template_bbox.has_value() == (test >= Active) &&
                    same_bbox(init.tracker_seed_bbox, roi) && same_bbox(init.display_bbox, roi) &&
                    (test < Active ? same_bbox(crop, roi) : crop.width < .25F * roi.width),
                "only an eligible unaligned measured rectangle may initialize a local template");
    if (test == Overlap || test == LegacyOverlap)
      expect_true(!init.detector_aligned_seed && init.target_class.target_class_id == 2 &&
                      init.tracker_seed_reason == "AMBIGUOUS_CLICK_INSTANCES",
                  "end tracking cannot bypass click ambiguity or change the class");
    if (test < Active) continue;
    TrackerObservation o{1, 33, crop, {.99F, .98F, 9.F, 20.F, .5F}, TemplateKind::kRecent, 1};
    o.decoded_bbox = crop;
    if (test == Offset) o.decoded_bbox->x += crop.width;
    if (test == NoResponse) tracker.emit_reliable = false;
    else tracker.observation_override = std::vector<TrackerObservation>{o};
    if (test == Failure) {
      tracker.on_commit_after_write = [] { throw std::runtime_error("simulated local failure"); };
      bool caught = false;
      try {
        (void)runtime.process_frame(image, 1, 33);
      } catch (const std::runtime_error&) {
        caught = true;
      }
      expect_true(caught && same_bbox(tracker.committed_bbox, crop) &&
                      same_bbox(runtime.controller().current_bbox(), roi),
                  "a failed application restores part and whole in their own coordinates");
      tracker.on_commit_after_write = {};
    }
    const auto result = runtime.process_frame(image, 1, 33);
    expect_true(result.end_tracking && !result.tracking_safe_retry && result.end_crop &&
                    !tracker.inferred_plans.empty() &&
                    !tracker.inferred_plans.back().primary_tracking_crop &&
                    tracker.inferred_plans.back().predicted_bbox.width < .25F * roi.width &&
                    tracker.visual_completions == 0, "whole-image geometry cannot replace local crop");
    expect_true(result.plan.unclassified_long_roi == (test == Calibrated),
                "only an enabled, unmatched measured ROI can use unclassified motion");
    if (test == Offset || test == NoResponse) {
      expect_true(result.observations.empty() && !result.output.accepted &&
                      !result.output.observation_valid && !result.output.template_transition,
                  "colour and incompatible responses alone never supply observations");
      continue;
    }
    expect_true(result.output.accepted && result.output.observation_valid &&
                    result.output.tracking_bbox.width > .95F * roi.width &&
                    tracker.committed_bbox.width < .25F * roi.width,
                "only whole-object geometry reaches the controller");
    const auto missed = runtime.process_frame(image, 2, 66, false, CameraTranslation{});
    expect_true(!missed.end_crop && !missed.output.observation_valid &&
                    !missed.output.accepted && missed.tracker_skipped &&
                    missed.tracker_ms == 0.F && missed.runtime_ms > 0.F,
                "a skipped local search reports only runtime, never inference latency");
  }
}

void test_measured_vehicle_roi() {
  using namespace nanotrack;
  const BBox narrow{570, 410, 56, 68}, neighbor{400, 380, 225, 147};
  const BBox trailer{600, 335, 344, 154};
  const std::vector<std::uint8_t> pixels(1600 * 1000 * 3, 110);
  const ImageView view{pixels.data(), 1600, 1000, 1600 * 3, 3};
  ControllerConfig cfg;
  expect_true(!cfg.road3_vehicle_rect_seed && !cfg.road3_vehicle_long_body,
              "measured vehicle changes are opt in");
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.detector_aligned_initialization_enabled = true;
  cfg.road3_vehicle_rect_seed = cfg.road3_vehicle_long_body = true;
  cfg.road3_vehicle_passage = cfg.road3_vehicle_occlusion_guard = true;
  cfg.motion_search_enabled = cfg.recovery_requires_detector_support = true;
  TargetClassRuntimeConfig classes;
  classes.class_count = 3;
  classes.match_config.detector_profile = cfg.detector_profile;
  auto check = [&](BBox roi, BBox candidate, int id, bool measured, int side, bool use) {
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch batch;
    batch.candidates = {{candidate, .9F, id}};
    detector.blocking_batch = batch;
    LongTermRuntime runtime(cfg, tracker, detector, classes);
    InitializationClassSelection selection;
    selection.measured_roi = measured;
    const auto init = runtime.initialize(view, roi, 0, 0, selection);
    expect_true(detector.submit_calls == 1 && detector.blocking_calls == 0 &&
                    detector.last_request.purpose == DetectorRequestPurpose::kInitialization &&
                    detector.last_request.roi.width == side && detector.last_request.roi.height == side &&
                    init.measured_roi == measured && init.detector_aligned_seed == use &&
                    init.target_class.target_class_id == id &&
                    (use || init.tracker_seed_reason == "VEHICLE_OFF_CENTER_EXPANSION") &&
                    same_bbox(tracker.committed_bbox, use ? candidate : roi),
                "apply measured extent only with compatible flags and geometry");
    const auto log = make_initial_log_row(0, 0, init.tracker_seed_bbox, true, true,
                                         cfg.detector_target_mode, init.target_class,
                                         init.display_bbox);
    expect_true(init.target_class.selected_candidate && init.target_class.class_only_match != use &&
                    same_bbox(init.display_bbox, use ? candidate : roi) &&
                    same_bbox(log.display_bbox, init.display_bbox) &&
                    (log.display_box_source == DisplayBoxSource::kDetectorInitialized) == use &&
                    (log.note.find("CLASS_ONLY_MATCH") != std::string::npos) == !use,
                "reject neighbour geometry without erasing the class match");
    tracker.reliable_bbox = tracker.committed_bbox;
    const auto result = runtime.process_frame(view, 1, 40);
    expect_true(result.plan.vehicle_wide_context == (measured && id == 2 && side > 416),
                "keep wide context only for a confirmed vehicle");
  };
  check(narrow, neighbor, 2, false, 416, true);
  check(narrow, neighbor, 2, true, 416, false);
  check(narrow, neighbor, 1, true, 416, true);
  check({482, 410, 56, 68}, neighbor, 2, true, 416, true);
  check(trailer, trailer, 2, true, 768, true);
  check(trailer, trailer, 2, false, 416, true);
  check(trailer, trailer, 0, true, 768, true);
  {
    cfg.road3_vehicle_body_seed = true;
    std::vector<std::uint8_t> cab_pixels(1600 * 1000 * 3, 110);
    const ImageView cab{cab_pixels.data(), 1600, 1000, 1600 * 3, 3};
    for (int y = 360; y < 430; ++y)
      for (int x = 880; x < 933; ++x) cab_pixels[3 * (1600 * y + x)] = 222;
    const BBox measured{600, 350, 340, 96};
    const BBox short_detection{600, 348, 264, 100};
    for (int scenario = 0; scenario < 4; ++scenario) {
      FakeTracker tracker;
      FakeDetector detector;
      detector.enabled = true;
      DetectorBatch batch;
      batch.candidates = {{short_detection, .91F, scenario == 3 ? 1 : 2}};
      detector.blocking_batch = batch;
      LongTermRuntime runtime(cfg, tracker, detector, classes);
      InitializationClassSelection selection;
      selection.measured_roi = scenario != 1;
      const auto init = runtime.initialize(scenario == 2 ? view : cab, measured, 0, 0, selection);
      const bool preserve = scenario == 0;
      expect_true(init.preserved_vehicle_end == preserve && init.detector_aligned_seed != preserve &&
                      init.target_class.class_only_match == preserve &&
                      same_bbox(tracker.committed_bbox, preserve ? measured : short_detection) &&
                      same_bbox(init.display_bbox, tracker.committed_bbox),
                  "only a measured, coloured vehicle end may override the load detection");
    }
    cfg.road3_vehicle_body_seed = false;
  }
  cfg.road3_vehicle_rect_seed = cfg.road3_vehicle_long_body = false;
  check(narrow, neighbor, 2, true, 416, true);
  check(trailer, trailer, 2, true, 416, true);
  expect_true(vehicle_detector_side({0, 0, 319, 111}) == 416 &&
                  vehicle_detector_side({0, 0, 320, 161}) == 416 &&
                  vehicle_detector_side({0, 0, 320, 160}) == 640 &&
                  vehicle_detector_side({0, 0, 740, 262}) == 1280 &&
                  vehicle_detector_side({0, 0, std::numeric_limits<float>::infinity(), 120}) == 416 &&
                  same_bbox(detector_crop_roi({1520, 850, 80, 48}, 1600, 1000, 1280),
                            {320, 0, 1280, 1000}),
              "bound wide crops and clip them to the actual input");
}

void test_vehicle_seed_calibration(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox detection{40, 30, 20, 20};
  const BBox center{45, 35, 10, 10};
  auto check = [&](BBox box, BBox click, BBox expected, int id, bool staged, float scale) {
    ControllerConfig cfg;
    cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary;
    cfg.detector_profile.staged = staged;
    cfg.detector_aligned_initialization_enabled = true;
    cfg.road3_vehicle_size_scale = scale;
    TargetClassRuntimeConfig classes;
    classes.class_count = 3;
    classes.match_config.detector_profile = cfg.detector_profile;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch batch;
    batch.candidates = {{box, .9F, id}};
    detector.blocking_batch = batch;
    LongTermRuntime runtime(cfg, tracker, detector, classes);
    const auto init = runtime.initialize(image, click, 0, 0);
    expect_true(init.detector_aligned_seed && same_bbox(init.tracker_seed_bbox, expected) &&
                    same_bbox(tracker.committed_bbox, expected) &&
                    same_bbox(runtime.controller().current_bbox(), expected) &&
                    same_bbox(init.display_bbox, box) &&
                    same_bbox(init.batch->candidates.front().bbox, box),
                "calibrate only eligible tracker geometry and preserve detector/display envelopes");
  };
  check(detection, center, {40.5F, 30.5F, 19, 19}, 2, true, .95F);
  check(detection, center, detection, 2, true, 1.F);
  check(detection, center, detection, 2, false, .95F);
  check(detection, center, detection, 0, true, .95F);
  check(detection, center, detection, 1, true, .95F);
  check(detection, {35.25F, 35, 10, 10}, detection, 2, true, .95F);
  check({0, 30, 20, 20}, {5, 35, 10, 10}, {0, 30, 20, 20}, 2, true, .95F);
  check(center, center, center, 2, true, .95F);
  ControllerConfig cfg;
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.guarded_visual_tracking_enabled = true;
  cfg.road3_vehicle_output_scale = .95F;
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  tracker.reliable_bbox = detection;
  tracker.measured_shape = BBox{38, 31, 24, 18};
  FakeDetector detector;
  LongTermRuntime runtime(cfg, tracker, detector, {2, 3, {}});
  runtime.initialize(image, detection, 0, 0);
  const auto result = runtime.process_frame(image, 1, 40);
  expect_true(tracker.visual_completions == 1 && result.output.accepted &&
                  result.output.selected_template == TemplateKind::kRecent &&
                  same_bbox(result.output.tracking_bbox, {38.6F, 31.45F, 22.8F, 17.1F}) &&
                  same_bbox(tracker.committed_bbox, detection),
              "calibrate after measured shape restoration, never before it");
}

void test_detector_aligned_initialization(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox roi{43, 33, 10, 10};
  const BBox seed{40, 30, 20, 20};
  TargetClassRuntimeConfig auto_config;
  auto_config.class_count = 9;
  for (int variant = 0; variant < 10; ++variant) {
    ControllerConfig config;
    config.detector_aligned_initialization_enabled = variant != 1;
    if (variant == 8) config.detector_target_mode = DetectorTargetMode::kSubtarget;
    auto classes = auto_config;
    if (variant == 9) classes.requested_class_id = 2;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch batch;
    batch.candidates = {{seed, .9F, 2}};
    if (variant == 2) batch.candidates.push_back({BBox{42, 32, 20, 20}, .8F, 2});
    if (variant == 3) batch.candidates[0].confidence = .5F;
    if (variant == 4) batch.candidates.clear();
    // Class match is eligible via ROI overlap, but click center is outside.
    if (variant == 5) batch.candidates[0].bbox = BBox{40, 30, 7, 20};
    // A small click inside a much larger detection still selects that instance.
    if (variant == 6) batch.candidates[0].bbox = BBox{0, 0, 200, 120};
    detector.blocking_batch = batch;
    LongTermRuntime runtime(config, tracker, detector, classes);
    InitializationClassSelection selection;
    if (variant == 7) {
      selection.mode = InitializationClassMode::kClickedDetector;
      batch.source_frame_id = 6;
      batch.source_timestamp_ms = 240;
      selection.detection = DetectorBlockingResult{9000, batch};
    }
    const auto initialized = runtime.initialize(image, roi, 7, 280, selection);
    const bool aligned = variant == 0 || variant == 6;
    const BBox expected = aligned ? batch.candidates.front().bbox : roi;
    expect_true(initialized.detector_aligned_seed == aligned &&
                    same_bbox(initialized.original_roi, roi) &&
                    same_bbox(initialized.tracker_seed_bbox, expected) &&
                    same_bbox(tracker.committed_bbox, expected) &&
                    same_bbox(runtime.controller().current_bbox(), expected),
                "unique same-frame seed or explicit fallback variant " + std::to_string(variant));
    if (aligned) {
      expect_true(same_bbox(initialized.display_bbox, expected),
                  "aligned display must not retain old click-to-detector center offset");
      tracker.emit_reliable = false;
      const auto no_observation = runtime.process_frame(image, 8, 320);
      expect_true(no_observation.initialization_seed_unverified &&
                      !no_observation.output.control_valid &&
                      !no_observation.output.motion_control_authorized &&
                      no_observation.output.control_source == ControlSource::kNone,
                  "initial detector hypothesis cannot authorize control without tracker verification");
      runtime.initialize(image, roi, 9, 360);
      tracker.emit_reliable = true;
      tracker.on_commit = [] { throw std::runtime_error("injected seed application failure"); };
      bool threw = false;
      try { runtime.process_frame(image, 10, 400); }
      catch (const std::runtime_error&) { threw = true; }
      expect_true(threw, "seed verification must reach actual frame application");
      tracker.on_commit = {};
      tracker.emit_reliable = false;
      const auto retry = runtime.process_frame(image, 10, 400);
      expect_true(retry.initialization_seed_unverified && !retry.output.control_valid,
                  "aborted acceptance cannot clear pending seed verification");
      runtime.initialize(image, roi, 11, 440);
      tracker.emit_reliable = true;
      const auto verified = runtime.process_frame(image, 12, 480);
      expect_true(verified.output.accepted && verified.output.observation_valid &&
                      !verified.initialization_seed_unverified && verified.output.control_valid,
                  "successful NanoTrack observation verifies the selected seed");
      detector.blocking_batch->candidates.clear();
      runtime.initialize(image, roi, 13, 520);
      tracker.emit_reliable = false;
      const auto reselected = runtime.process_frame(image, 14, 560);
      expect_true(!reselected.initialization_seed_unverified,
                  "new UNKNOWN selection clears old seed pending state");
    }
  }
  // Interactive single-candidate class establishment must still see other
  // instances in the original batch when deciding whether to change the crop.
  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  ControllerConfig config;
  config.detector_aligned_initialization_enabled = true;
  LongTermRuntime runtime(config, tracker, detector, auto_config);
  InitializationClassSelection clicked;
  clicked.mode = InitializationClassMode::kClickedDetector;
  DetectorBatch batch;
  batch.source_frame_id = 7; batch.source_timestamp_ms = 280;
  batch.candidates = {{seed, .9F, 2}, {BBox{42, 32, 20, 20}, .8F, 2}};
  clicked.detection = DetectorBlockingResult{9000, batch};
  const BBox large_click{8, 3, 80, 70};
  const auto ambiguous = runtime.initialize(image, large_click, 7, 280, clicked);
  expect_true(!ambiguous.detector_aligned_seed &&
                  ambiguous.tracker_seed_reason == "AMBIGUOUS_CLICK_INSTANCES" &&
                  same_bbox(tracker.committed_bbox, large_click),
              "clicked detector selection cannot hide same-class ambiguity");
  clicked.detection->batch.candidates.resize(1);
  const auto unique = runtime.initialize(image, large_click, 7, 280, clicked);
  expect_true(unique.detector_aligned_seed && same_bbox(tracker.committed_bbox, seed),
              "a single small detection under the same click seeds the tracker");
}

void test_road3_rider_initialization(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox click{43, 33, 10, 10};
  const BBox rider{40, 30, 20, 20};
  ControllerConfig config;
  config.detector_vocabulary = DetectorVocabulary::kRoad3;
  config.detector_aligned_initialization_enabled = true;
  TargetClassRuntimeConfig classes;
  classes.class_count = 3;
  auto& profile = classes.match_config.detector_profile;
  profile.vocabulary = config.detector_vocabulary;
  profile.initialization = {{.80F, .65F, .50F}};
  profile.validate();
  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  DetectorBatch batch;
  batch.candidates = {{rider, .65F, 1}};
  detector.blocking_batch = batch;
  LongTermRuntime runtime(config, tracker, detector, classes);
  const auto weak = runtime.initialize(image, click, 0, 0);
  expect_true(weak.target_class.status == TargetClassStatus::kUnknown &&
                  !weak.detector_aligned_seed && same_bbox(tracker.committed_bbox, click),
              "rider exactly at its confirmation threshold keeps the click and stays unknown");

  // The person cannot establish its class at .60. It still occupies the
  // click, even though the rider also exceeds its own confirmation floor.
  detector.blocking_batch->candidates = {{rider, .75F, 1}, {click, .60F, 0}};
  const auto overlap = runtime.initialize(image, click, 1, 40);
  expect_true(overlap.target_class.target_class_id == 1 &&
                  overlap.tracker_seed_reason == "AMBIGUOUS_CLICK_INSTANCES" &&
                  !overlap.detector_aligned_seed && same_bbox(tracker.committed_bbox, click),
              "class-specific thresholds cannot hide an overlapping person at a rider click");

  detector.blocking_batch->candidates.resize(1);
  const auto unique = runtime.initialize(image, click, 2, 80);
  expect_true(unique.target_class.target_class_id == 1 && unique.detector_aligned_seed &&
                  same_bbox(tracker.committed_bbox, rider),
              "a unique rider seeds NanoTrack with the whole rider box");
  tracker.emit_reliable = false;
  const auto unverified = runtime.process_frame(image, 3, 120);
  expect_true(unverified.initialization_seed_unverified && !unverified.output.control_valid &&
                  !unverified.output.motion_control_authorized && !unverified.output.reacquired,
              "an unverified rider seed cannot authorize control or count as recovery");
}

void test_continuous_instance_guide(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox target{40,30,20,20};
  ContinuousInstanceGuide guide;
  guide.initialize({200,100},2,target,0,0,CameraTranslation{1,0,0,true});
  guide.advance(1,50,CameraTranslation{1,50,0,true},200);
  expect_true(guide.proposal(50) && std::abs(guide.proposal(50)->x-90)<.01F,
              "guide projects camera motion without adopting a tracker position");
  DetectorBatch batch;
  batch.source_frame_id=1;batch.source_timestamp_ms=50;
  batch.candidates={{{90,30,20,20},.9F,2},{target,.9F,2}};
  guide.ingest(batch,50);
  guide.advance(2,100,CameraTranslation{1,55,0,true},200);
  expect_true(guide.proposal(100) && std::abs(guide.proposal(100)->x-95)<.01F,
              "camera displacement is not learned as object velocity");
  batch.source_frame_id=2;batch.source_timestamp_ms=99;
  guide.ingest(batch,100);
  expect_true(guide.source_frame()==1,"wrong source timestamp cannot change binding");
  batch.source_timestamp_ms=100;
  batch.candidates={{{93,30,20,20},.9F,2},{{97,30,20,20},.9F,2}};
  guide.ingest(batch,100);
  expect_true(guide.source_frame()==1 && std::string(guide.reason())=="AMBIGUOUS_INSTANCE",
              "ambiguous overlap cannot replace the independent original");
  guide.advance(3,150,CameraTranslation{2,0,0,true},200);
  expect_true(!guide.proposal(150),"camera epochs cannot be joined");
  guide.initialize({200,100},2,target,0,0,CameraTranslation{1,0,0,true});
  guide.advance(1,50,CameraTranslation{1,0,0,true},200);
  batch.source_frame_id=1;batch.source_timestamp_ms=50;
  batch.candidates={{{40,30,20,12},.95F,2}};
  guide.ingest(batch,50);
  expect_true(guide.source_frame()==0 &&
              std::string(guide.reason())=="PARTIAL_INSTANCE_DETECTION" &&
              guide.proposal(50) && guide.proposal(50)->height==20,
              "a high-overlap partial vehicle cannot shrink the independent identity");
  guide.advance(2,100,CameraTranslation{1,0,0,true},200);
  batch.source_frame_id=2;batch.source_timestamp_ms=100;
  batch.candidates={{target,.9F,2}};
  guide.ingest(batch,100);
  expect_true(guide.source_frame()==2 && guide.proposal(100)->height==20,
              "full detection can resume identity after a partial detection was ignored");
  guide.initialize({200,100},2,target,0,0,CameraTranslation{1,0,0,true});
  guide.advance(1,150,CameraTranslation{1,0,0,true},200);
  guide.advance(2,300,CameraTranslation{1,0,0,true},200);
  expect_true(guide.proposal(300) && !guide.proposal(300,150),
              "shortened freshness suppresses old projection without erasing identity");
  guide.advance(3,400,CameraTranslation{1,0,0,true},200);
  expect_true(!guide.proposal(400),"old position is not proposed during a missed batch");
  batch.source_frame_id=3;batch.source_timestamp_ms=400;batch.candidates={{target,.9F,2}};
  guide.ingest(batch,400);
  expect_true(guide.proposal(400) && guide.source_frame()==3,
              "fresh unique detection can bridge one asynchronous missing batch");
  guide.initialize({200,100},2,target,0,0,CameraTranslation{1,0,0,true});
  guide.advance(1,200,CameraTranslation{1,0,0,true},200);
  guide.advance(2,400,CameraTranslation{1,0,0,true},200);
  guide.advance(3,550,CameraTranslation{1,0,0,true},200);
  batch.source_frame_id=3;batch.source_timestamp_ms=550;
  guide.ingest(batch,550);
  expect_true(!guide.proposal(550) && std::string(guide.reason())=="ASSOCIATION_EXPIRED",
              "a late matching detection cannot revive an expired identity");
  guide.initialize({200,100},2,target,0,0,CameraTranslation{1,0,0,true});
  guide.advance(1,201,CameraTranslation{1,0,0,true},200);
  expect_true(!guide.proposal(201),"input gap clears independent association");

  ControllerConfig config;
  config.tracking_instance_guide_enabled=true;
  config.stable_frames_for_update=999;
  FakeTracker tracker;FakeDetector detector;detector.enabled=true;
  DetectorBatch initial;initial.candidates={{target,.9F,2}};
  detector.blocking_batch=initial;
  LongTermRuntime runtime(config,tracker,detector,{-1,9,{}});
  runtime.initialize(image,target,0,0,{},CameraTranslation{1,0,0,true});
  const auto near=runtime.process_frame(image,1,50,false,CameraTranslation{1,5,0,true});
  expect_true(!near.instance_guide_applied && near.output.accepted &&
              std::abs(tracker.inferred_plans.back().predicted_bbox.x-40)<.01F &&
              std::string(near.instance_guide_reason)=="CENTER_AGREEMENT",
              "small detector disagreement leaves the ordinary inference crop intact");
  runtime.initialize(image,target,0,0,{},CameraTranslation{1,0,0,true});
  const auto first=runtime.process_frame(image,1,50,false,CameraTranslation{1,10,0,true});
  expect_true(first.instance_guide_applied && first.output.accepted &&
              std::abs(tracker.inferred_plans.back().predicted_bbox.x-50)<.01F &&
              std::abs(first.plan.predicted_bbox.x-40)<.01F,
              "guide changes inference crop while original controller geometry plan remains intact");
  tracker.on_infer=[] {throw std::runtime_error("guide retry");};
  try {runtime.process_frame(image,2,100,false,CameraTranslation{1,25,0,true});}
  catch(const std::runtime_error&) {}
  tracker.on_infer={};
  const auto retried=runtime.process_frame(image,2,100,false,CameraTranslation{1,25,0,true});
  expect_true(retried.instance_guide_applied && retried.output.accepted,
              "failed inference does not commit guide history or camera epoch");
  expect_true(tracker.initialize_calls==2 && tracker.stage_calls==0,
              "guide does not reinitialize or write templates");
  tracker.emit_reliable=false;
  const auto missing=runtime.process_frame(image,3,150,false,CameraTranslation{1,15,0,true});
  expect_true(!missing.output.accepted,"detector guide alone cannot accept a frame");
  InitializationClassSelection unknown;unknown.mode=InitializationClassMode::kUnknown;
  runtime.initialize(image,target,10,500,unknown,CameraTranslation{3,0,0,true});
  tracker.emit_reliable=true;
  const auto reset=runtime.process_frame(image,11,550,false,CameraTranslation{3,5,0,true});
  expect_true(!reset.instance_guide_applied,"new unknown click clears prior instance guide");

  ControllerConfig delayed_config;
  delayed_config.tracking_instance_guide_enabled = true;
  delayed_config.stable_frames_for_update = 999;
  FakeTracker delayed_tracker;
  FakeDetector delayed_detector;
  delayed_detector.enabled = true;
  delayed_detector.blocking_batch = initial;
  LongTermRuntime delayed(delayed_config, delayed_tracker, delayed_detector,
                          {2, 9, {}});
  delayed.initialize(image, target, 0, 0);
  const auto seeded = delayed.process_frame(
      image, 1, 50, false, CameraTranslation{1, 0, 0, true});
  const auto guided = delayed.process_frame(
      image, 2, 100, false, CameraTranslation{1, 20, 0, true});
  expect_true(seeded.output.accepted &&
                  guided.instance_guide_source == 1 &&
                  guided.instance_guide_proposal.has_value(),
              "accepted first frame seeds detector crop guide when camera motion begins after initialization");

  ControllerConfig rebound_config;
  rebound_config.tracking_instance_guide_enabled = true;
  rebound_config.adaptive_display_enabled = true;
  rebound_config.display_detector_refresh_enabled = true;
  rebound_config.display_detector_min_interval_ms = 40;
  rebound_config.display_detector_initial_interval_ms = 40;
  rebound_config.confirmation_required = 2;
  rebound_config.stable_frames_for_update = 999;
  FakeTracker rebound_tracker;
  rebound_tracker.reliable_bbox = target;
  rebound_tracker.on_infer = [&] {
    const auto& plan = rebound_tracker.inferred_plans.back();
    rebound_tracker.observation_override = std::vector<TrackerObservation>{
        TrackerObservation{plan.frame_id, plan.timestamp_ms, target,
                           ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F},
                           TemplateKind::kRecent,
                           rebound_tracker.search_token + 1}};
  };
  FakeDetector rebound_detector;
  rebound_detector.enabled = true;
  rebound_detector.complete_immediately = true;
  rebound_detector.automatic_candidates = {{BBox{38, 28, 24, 24}, 0.9F, 2}};
  LongTermRuntime rebound(rebound_config, rebound_tracker, rebound_detector,
                          {2, 9, {}});
  rebound.initialize(image, target, 0, 0);
  for (int frame = 1; frame <= 4; ++frame)
    rebound.process_frame(image, frame, frame * 40);
  const auto rebound_frame = rebound.process_frame(
      image, 5, 200, false, CameraTranslation{1, 0, 0, true});
  const auto after_rebound = rebound.process_frame(
      image, 6, 240, false, CameraTranslation{1, 0, 0, true});
  expect_true(rebound_frame.detector_tracking_size_confirmed &&
                  rebound_frame.output.accepted &&
                  std::string(rebound_frame.instance_guide_update) ==
                      "TRACKER_CORROBORATED_REBIND" &&
                  after_rebound.instance_guide_source == 5 &&
                  after_rebound.instance_guide_proposal.has_value() &&
                  std::abs(after_rebound.instance_guide_proposal->width -
                           rebound.controller().current_bbox().width) < 5.0F,
              "two independent detector confirmations restore only the tracker-bound crop guide");
}

void test_detector_full_object_crop(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](bool wrong_class, bool ambiguous, bool missing_tracker = false,
                       bool same_frame = false, bool weak_response = false) {
    ControllerConfig config;
    config.detector_full_object_crop_enabled = true;
    config.reliable_psr = 5.0F;
    config.weak_psr = 4.0F;
    config.stable_frames_for_update = 999;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    tracker.reliable_bbox = BBox{60, 30, 20, 20};
    FakeDetector detector;
    detector.enabled = true;
    detector.ready = false;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    runtime.initialize(image, BBox{60, 30, 20, 20}, 0, 0);
    const auto first = runtime.process_frame(image, 1, 40);
    expect_true(first.output.accepted, "full-object crop fixture has an accepted source frame");
    tracker.on_infer = [&] {
      tracker.observation_override.reset();
      const auto& plan = tracker.inferred_plans.back();
      if (!weak_response || plan.frame_id == 4) return;
      tracker.observation_override = std::vector<TrackerObservation>{
          {plan.frame_id, plan.timestamp_ms, BBox{60, 30, 20, 20},
           ResponseMetrics{0.92F, 0.90F, 4.5F, 12.0F, 0.20F},
           TemplateKind::kRecent, tracker.search_token + 1}};
    };
    for (std::uint64_t frame = 2; frame <= 3; ++frame) {
      DetectorBatch batch;
      batch.source_frame_id = same_frame ? frame : frame - 1;
      batch.source_timestamp_ms = static_cast<std::int64_t>(batch.source_frame_id * 40);
      batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
      batch.candidates = {{BBox{30, 20, 50, 50}, 0.9F,
                           wrong_class ? 0 : 2}};
      if (ambiguous) batch.candidates.push_back(batch.candidates.front());
      detector.ready = false;
      detector.next_batch = batch;
      const auto current = runtime.process_frame(image, frame, frame * 40);
      if (weak_response)
        expect_true(current.output.accepted &&
                        current.output.quality == QualityLevel::kWeak,
                    "full-object crop fixture retains accepted weak NanoTrack evidence");
    }
    if (missing_tracker) tracker.emit_reliable = false;
    const auto guided = runtime.process_frame(image, 4, 160);
    return std::pair{guided, tracker.inferred_plans.back()};
  };
  const auto [guided, inference] = run(false, false);
  expect_true(guided.full_object_crop_applied &&
                  guided.plan.predicted_bbox.width == 20.0F &&
                  inference.predicted_bbox.width == 50.0F &&
                  inference.predicted_bbox.x == 30.0F &&
                  inference.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                  guided.output.accepted,
              "two unique full-object detections enlarge only NanoTrack inference crop");
  const auto [wrong, wrong_inference] = run(true, false);
  const auto [split, split_inference] = run(false, true);
  const auto [missing, missing_inference] = run(false, false, true);
  expect_true(!wrong.full_object_crop_applied &&
                  !split.full_object_crop_applied &&
                  wrong_inference.predicted_bbox.width == 20.0F &&
                  split_inference.predicted_bbox.width == 20.0F,
              "wrong class and ambiguous detections cannot redirect NanoTrack crop");
  expect_true(missing.full_object_crop_applied &&
                  missing_inference.predicted_bbox.width == 50.0F &&
                  !missing.output.accepted && !missing.output.observation_valid,
              "confirmed detector crop alone cannot authorize a missing tracker observation");
  const auto [same_frame, same_frame_inference] = run(false, false, false, true);
  expect_true(same_frame.full_object_crop_applied &&
                  same_frame_inference.predicted_bbox.width == 50.0F,
              "current-frame detector batches use the current NanoTrack source box");
  const auto [weak, weak_inference] = run(false, false, false, false, true);
  expect_true(weak.full_object_crop_applied &&
                  weak_inference.predicted_bbox.width == 50.0F,
              "accepted weak NanoTrack evidence can confirm an inference-only crop");
}

void test_suspected_detector_crop(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](bool enabled, bool wrong_class, bool ambiguous,
                       bool raw_pair = false, bool split_raw = false,
                       bool wrong_next = false, bool duplicate_next = false,
                       bool visual_refresh = false,
                       bool duplicate_visual = false) {
    ControllerConfig config;
    config.detector_full_object_crop_enabled = enabled;
    config.suspected_detector_guard_enabled = true;
    config.suspected_tracklet_hold_enabled = true;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.detector_stale_ms = 200;
    config.reliable_psr = 5.0F;
    config.weak_psr = 4.0F;
    config.stable_frames_for_update = 999;
    if (visual_refresh) config.visual_suspect_bright_ratio = 0.90F;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    detector.ready = false;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> local_pixels(
        static_cast<std::size_t>(image.width * image.height * 3), 200);
    const ImageView local_image{local_pixels.data(), image.width, image.height,
                                static_cast<std::size_t>(image.width * 3), 3};
    const ImageView& frame_image = visual_refresh ? local_image : image;
    const BBox large{40, 20, 100, 80};
    const BBox detected = raw_pair ? BBox{65, 40, 40, 35}
                                   : BBox{45, 30, 55, 50};
    const BBox next_detected{66, 41, 36, 31};
    runtime.initialize(frame_image, large, 0, 0);
    tracker.reliable_bbox = large;
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      tracker.observation_override.reset();
      if (plan.frame_id < 5) return;
      const ResponseMetrics weak{0.45F, 0.43F, 3.0F, 7.0F, 0.01F};
      const ResponseMetrics safe{0.90F, 0.88F, 5.0F, 13.0F, 0.10F};
      tracker.observation_override = std::vector<TrackerObservation>{
          {plan.frame_id, plan.timestamp_ms, large,
           plan.frame_id == 5 || (raw_pair && plan.frame_id == 8)
               ? ResponseMetrics{0.98F, 0.96F, 4.1F, 10.0F,
                                 raw_pair && plan.frame_id == 8 ? 0.05F : 0.03F}
                              : weak,
           TemplateKind::kRecent, tracker.search_token + 1},
          {plan.frame_id, plan.timestamp_ms, large, safe,
           TemplateKind::kSafe, tracker.search_token + 1}};
      if (raw_pair && plan.frame_id == 8) {
        (*tracker.observation_override)[0].decoded_bbox = next_detected;
        (*tracker.observation_override)[1].decoded_bbox = split_raw
            ? BBox{130, 30, 36, 31} : next_detected;
      }
    };
    for (std::uint64_t frame = 1; frame <= 5; ++frame)
      runtime.process_frame(frame_image, frame, frame * 40);
    bool confirmed = false;
    for (std::uint64_t frame = 6; frame <= 7; ++frame) {
      DetectorBatch batch;
      batch.source_frame_id = frame;
      batch.source_timestamp_ms = frame * 40;
      batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
      batch.candidates = {{detected, 0.90F, wrong_class ? 0 : 2}};
      if (ambiguous) batch.candidates.push_back(batch.candidates.front());
      detector.next_batch = batch;
      const auto current = runtime.process_frame(frame_image, frame, frame * 40);
      confirmed |= current.suspected_detector_crop_confirmed;
    }
    if (raw_pair && !visual_refresh) {
      DetectorBatch batch;
      batch.source_frame_id = 8;
      batch.source_timestamp_ms = 320;
      batch.purpose = DetectorRequestPurpose::kSuspectedValidation;
      batch.candidates = {{next_detected, 0.90F, wrong_next ? 0 : 2}};
      if (duplicate_next) batch.candidates.push_back(batch.candidates.front());
      detector.next_batch = batch;
    }
    if (visual_refresh) {
      std::fill(local_pixels.begin(), local_pixels.end(), 0);
      DetectorBatch visual;
      visual.candidates = {{BBox{256.0F, 269.333F, 96.0F, 82.667F}, 0.90F, 2}};
      if (duplicate_visual) visual.candidates.push_back(visual.candidates.front());
      detector.blocking_batch = visual;
      detector.ready = true;
    }
    const auto guided = runtime.process_frame(frame_image, 8, 320);
    return std::tuple{confirmed, guided, tracker.inferred_plans.back()};
  };
  const auto [confirmed, guided, inference] = run(true, false, false);
  expect_true(confirmed && guided.suspected_detector_crop_applied &&
                  guided.suspected_detector_crop_bbox &&
                  inference.predicted_bbox.width == 55.0F &&
                  guided.plan.predicted_bbox.width == 100.0F &&
                  !guided.output.accepted,
              "two unique detections only redirect the SUSPECTED NanoTrack crop: " +
                  std::to_string(confirmed) + "/" +
                  std::to_string(guided.suspected_detector_crop_applied) + "/" +
                  std::to_string(inference.predicted_bbox.width) + "/" +
                  std::to_string(guided.plan.predicted_bbox.width) + "/" +
                  std::to_string(guided.output.accepted));
  const auto [disabled, disabled_frame, disabled_plan] = run(false, false, false);
  const auto [wrong, wrong_frame, wrong_plan] = run(true, true, false);
  const auto [split, split_frame, split_plan] = run(true, false, true);
  expect_true(!disabled && !wrong && !split &&
                  !disabled_frame.suspected_detector_crop_applied &&
                  !wrong_frame.suspected_detector_crop_applied &&
                  !split_frame.suspected_detector_crop_applied &&
                  disabled_plan.predicted_bbox.width == 100.0F &&
                  wrong_plan.predicted_bbox.width == 100.0F &&
                  split_plan.predicted_bbox.width == 100.0F,
              "disabled, wrong-class, and ambiguous detection cannot guide crop");
  const auto [raw_confirmed, raw_guided, raw_plan] = run(true, false, false, true);
  const auto [split_confirmed, split_guided, split_raw_plan] =
      run(true, false, false, true, true);
  const auto [wrong_next_confirmed, wrong_next_guided, wrong_next_plan] =
      run(true, false, false, true, false, true);
  const auto [duplicate_next_confirmed, duplicate_next_guided, duplicate_next_plan] =
      run(true, false, false, true, false, false, true);
  const auto [visual_confirmed, visual_guided, visual_plan] =
      run(true, false, false, true, false, false, false, true);
  const auto [duplicate_visual_confirmed, duplicate_visual_guided,
              duplicate_visual_plan] =
      run(true, false, false, true, false, false, false, true, true);
  expect_true(raw_confirmed && raw_guided.suspected_detector_crop_applied &&
                  raw_guided.raw_pair_detector_presence &&
                  raw_guided.plan.suspected_detector_presence &&
                  !raw_guided.output.accepted &&
                  raw_guided.output.tracking_phase == TrackingPhase::kSuspected &&
                  raw_plan.predicted_bbox.width == 40.0F,
              "confirmed detector crop and agreeing raw heads only preserve provisional presence: " +
                  std::to_string(raw_confirmed) + "/" +
                  std::to_string(raw_guided.suspected_detector_crop_applied) + "/" +
                  std::to_string(raw_guided.raw_pair_detector_presence) + "/" +
                  std::to_string(raw_guided.plan.suspected_detector_presence) + "/" +
                  std::to_string(raw_guided.output.accepted) + "/" +
                  std::to_string(static_cast<int>(raw_guided.output.tracking_phase)) + "/" +
                  std::to_string(raw_plan.predicted_bbox.width));
  expect_true(split_confirmed && split_guided.suspected_detector_crop_applied &&
                  !split_guided.raw_pair_detector_presence &&
                  !split_guided.plan.suspected_detector_presence &&
                  split_raw_plan.predicted_bbox.width == 40.0F,
              "split raw tracker heads cannot borrow detector presence: " +
                  std::to_string(split_confirmed) + "/" +
                  std::to_string(split_guided.suspected_detector_crop_applied) + "/" +
                  std::to_string(split_guided.raw_pair_detector_presence) + "/" +
                  std::to_string(split_guided.plan.suspected_detector_presence) + "/" +
                  std::to_string(split_raw_plan.predicted_bbox.width));
  expect_true(wrong_next_confirmed && duplicate_next_confirmed &&
                  !wrong_next_guided.raw_pair_detector_presence &&
                  !duplicate_next_guided.raw_pair_detector_presence &&
                  !wrong_next_guided.plan.suspected_detector_presence &&
                  !duplicate_next_guided.plan.suspected_detector_presence &&
                  wrong_next_plan.predicted_bbox.width == 40.0F &&
                  duplicate_next_plan.predicted_bbox.width == 40.0F,
              "wrong-class or duplicate new detection cannot preserve raw-pair presence");
  expect_true(visual_confirmed && !visual_guided.visual_probe_ran &&
                  visual_guided.output.tracking_phase == TrackingPhase::kSuspected &&
                  !visual_guided.output.accepted &&
                  visual_plan.predicted_bbox.width == 40.0F,
              "guarded crop does not launch a competing visual detector request: " +
                  std::to_string(visual_confirmed) + "/" +
                  std::to_string(visual_guided.visual_probe_ran) + "/" +
                  std::to_string(visual_guided.visual_raw_pair_crop_refreshed) + "/" +
                  std::to_string(static_cast<int>(visual_guided.output.tracking_phase)) + "/" +
                  std::to_string(visual_guided.output.accepted) + "/" +
                  std::to_string(visual_plan.predicted_bbox.width) + "/" +
                  std::to_string(visual_guided.visual_probe_nearest_bbox.has_value()));
  expect_true(duplicate_visual_confirmed && !duplicate_visual_guided.visual_probe_ran &&
                  !duplicate_visual_guided.visual_raw_pair_crop_refreshed &&
                  duplicate_visual_plan.predicted_bbox.width == 40.0F,
              "guarded crop keeps its detector worker priority");
}

void test_tracking_safe_retry_opt_in(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  for (bool enabled : {false, true}) for (bool weak : {false, true}) {
    ControllerConfig config;
    config.tracking_safe_retry_enabled = enabled;
    config.stable_frames_for_update = 999;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    tracker.emit_weak = weak;
    tracker.weak_bbox = BBox{40, 30, 20, 20};
    FakeDetector detector;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
    const auto frame = runtime.process_frame(image, 1, 40);
    const bool retried = enabled && weak;
    expect_true(tracker.infer_calls == (retried ? 2 : 1) &&
                    tracker.inferred_plans.back().template_run_mode ==
                        (retried ? TemplateRunMode::kRecentAndSafe
                                 : TemplateRunMode::kRecentOnly) &&
                    frame.template_heads.safe == retried &&
                    frame.tracking_safe_retry == retried,
                "only an opt-in weak Recent retries the independent Safe head");
  }
}

void test_full_object_tracker_reanchor(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](bool aligned_safe) {
    ControllerConfig config;
    config.detector_full_object_crop_enabled = true;
    config.reliable_psr = 4.2F;
    config.weak_psr = 4.0F;
    config.stable_frames_for_update = 999;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    tracker.reliable_bbox = BBox{60, 30, 20, 20};
    FakeDetector detector;
    detector.enabled = true;
    detector.ready = false;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    const BBox small{60, 30, 20, 20};
    const BBox whole{30, 20, 50, 50};
    runtime.initialize(image, small, 0, 0);
    runtime.process_frame(image, 1, 40);
    for (std::uint64_t frame = 2; frame <= 3; ++frame) {
      DetectorBatch batch;
      batch.source_frame_id = frame - 1;
      batch.source_timestamp_ms = static_cast<std::int64_t>((frame - 1) * 40);
      batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
      batch.candidates = {{whole, 0.9F, 2}};
      detector.ready = false;
      detector.next_batch = batch;
      runtime.process_frame(image, frame, frame * 40);
    }
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      if (plan.frame_id != 4) return;
      const ResponseMetrics metrics{0.98F, 0.95F, 6.0F, 13.0F, 0.15F};
      tracker.observation_override = std::vector<TrackerObservation>{
          {4, 160, small, metrics, TemplateKind::kRecent,
           tracker.search_token + 1, whole},
          {4, 160, small, metrics, TemplateKind::kSafe,
           tracker.search_token + 1,
           aligned_safe ? whole : BBox{105, 20, 50, 50}}};
    };
    const auto frame = runtime.process_frame(image, 4, 160);
    return std::pair{frame, runtime.controller().current_bbox()};
  };
  const auto [aligned, aligned_state] = run(true);
  expect_true(aligned.full_object_crop_applied &&
                  aligned.full_object_tracker_reanchored &&
                  aligned.output.accepted &&
                  aligned.plan.full_object_tracker_reanchor_bbox &&
                  same_bbox(aligned_state, BBox{30, 20, 50, 50}) &&
                  std::string(aligned.output.motion_gate_reason) ==
                      "FULL_OBJECT_TRACKER_REANCHOR",
              "two aligned reliable decoded heads may restore the full NanoTrack crop");
  const auto [split, split_state] = run(false);
  expect_true(split.full_object_crop_applied &&
                  !split.full_object_tracker_reanchored &&
                  split.output.accepted && split_state.width < 30.0F,
              "spatially split decoded heads cannot reanchor the tracker state");
}

void test_instance_guide_prefetch(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox whole{40,30,20,20};
  for(bool enabled : {false,true}) {
    ControllerConfig config;
    config.tracking_instance_guide_enabled=true;
    config.tracking_instance_guide_prefetch_enabled=enabled;
    config.stable_frames_for_update=999;
    FakeTracker tracker;FakeDetector detector;detector.enabled=true;
    DetectorBatch initial;initial.candidates={{whole,.95F,2}};detector.blocking_batch=initial;
    LongTermRuntime runtime(config,tracker,detector,{-1,9,{}});
    runtime.initialize(image,whole,0,0,{},CameraTranslation{1,0,0,true});
    runtime.process_frame(image,1,50,false,CameraTranslation{1,0,0,true});
    DetectorBatch batch;batch.source_frame_id=1;batch.source_timestamp_ms=50;
    batch.purpose=DetectorRequestPurpose::kDisplayRefresh;
    batch.candidates={{{45,30,20,20},.95F,2}};
    detector.next_batch=batch;
    const int polls=detector.poll_calls;
    const auto result=runtime.process_frame(image,2,100,false,CameraTranslation{1,0,0,true});
    expect_true(result.instance_guide_prefetched==enabled && result.detector.batch_received &&
                result.detector.batch_frame_id==1 && detector.poll_calls==polls+1,
                "completed early batch is routed once, without a second poll or lost telemetry");
    expect_true(result.instance_guide_source==(enabled?1U:0U) &&
                result.instance_guide_age_ms==(enabled?50:100) &&
                std::abs(tracker.inferred_plans.back().predicted_bbox.x-(enabled?47.5F:40.F))<.01F,
                "prefetch uses current completed source for this inference instead of next frame");
    // With no early result, one that finishes during inference still arrives.
    tracker.on_infer=[&] {
      DetectorBatch late=batch;late.source_frame_id=2;late.source_timestamp_ms=100;
      detector.next_batch=late;
    };
    const auto late=runtime.process_frame(image,3,150,false,CameraTranslation{1,0,0,true});
    expect_true(!late.instance_guide_prefetched && late.detector.batch_received &&
                late.detector.batch_frame_id==2,
                "late completion remains usable by existing post-inference dispatch");
    tracker.on_infer={};
    InitializationClassSelection unknown;unknown.mode=InitializationClassMode::kUnknown;
    runtime.initialize(image,whole,10,500,unknown,CameraTranslation{2,0,0,true});
    const int unknown_polls=detector.poll_calls;
    const auto reset=runtime.process_frame(image,11,550,false,CameraTranslation{2,0,0,true});
    expect_true(!reset.instance_guide_prefetched && detector.poll_calls==unknown_polls+1,
                "unknown click clears guide and retains original single-poll schedule");
    if(enabled) {
      runtime.initialize(image,whole,0,0,{},CameraTranslation{3,0,0,true});
      runtime.process_frame(image,1,50,false,CameraTranslation{3,0,0,true});
      detector.next_batch=batch;
      tracker.on_infer=[] {throw std::runtime_error("prefetch rollback");};
      bool threw=false;
      try {runtime.process_frame(image,2,100,false,CameraTranslation{3,0,0,true});}
      catch(const std::runtime_error&) {threw=true;}
      tracker.on_infer={};
      const auto retry=runtime.process_frame(image,2,100,false,CameraTranslation{3,0,0,true});
      expect_true(threw && retry.instance_guide_source==0 && retry.output.accepted &&
                  !retry.instance_guide_prefetched,
                  "failed inference discards prefetched identity update and allows same-frame retry");
    }
  }
}

void test_target_class_initialization(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.uncertain_ms = 10;
  config.local_recovery_ms = 20;
  config.assisted_recovery_ms = 30;
  config.detector_interval_ms = 20;
  const BBox roi{43, 33, 10, 10};
  const std::vector<std::string> verified_labels{
      "person", "bicycle", "car", "van", "truck", "bus", "motor", "tricycle", "awning"};
  const auto auto_config = make_target_class_runtime_config(Options{}, &verified_labels);
  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  DetectorBatch batch;
  batch.candidates = {{BBox{40, 30, 20, 20}, 0.9F, 2}};
  batch.timing = DetectorTiming{1, 7, 2, 10};
  batch.raw_candidate_count = 5;
  batch.filtered_candidate_count = 1;
  detector.blocking_batch = batch;
  LongTermRuntime runtime(config, tracker, detector, auto_config);
  tracker.on_initialize = [&] {
    expect_true(same_bbox(runtime.controller().current_bbox(), roi),
                "controller receives manual ROI before tracker initializes");
  };
  const TargetClassInitializationResult initialized = runtime.initialize(image, roi, 7, 280);
  expect_true(initialized.initialization_index == 1 && initialized.frame_id == 7 &&
                  initialized.timestamp_ms == 280 && initialized.request_id == 9001 &&
                  initialized.batch && initialized.batch->request_id == 9001 &&
                  initialized.detector_timing.total_ms == 10 &&
                  initialized.detector_error.empty(),
              "auto initialization retains its own identity, batch and timing");
  expect_true(initialized.target_class.status == TargetClassStatus::kEstablished &&
                  initialized.target_class.target_class_id == 2 &&
                  initialized.target_class.target_class_allows_recovery &&
                  initialized.target_class.candidates.size() == 1,
              "unique initialization match establishes class with diagnostics");
  expect_true(same_bbox(initialized.original_roi, roi) &&
                  same_bbox(tracker.committed_bbox, roi) && tracker.commit_calls == 0 &&
                  tracker.infer_calls == 0 && detector.submit_calls == 1,
              "initialization never substitutes detector geometry or commits tracking");
  {
    FakeTracker gated_tracker;
    FakeDetector gated_detector;
    gated_detector.enabled = true;
    gated_detector.blocking_batch = batch;
    gated_detector.blocking_batch->candidates[0].confidence = 0.5F;
    LongTermRuntime gated_runtime(config, gated_tracker, gated_detector, auto_config);
    const auto rejected = gated_runtime.initialize(image, roi, 7, 280);
    expect_true(rejected.target_class.status == TargetClassStatus::kUnknown &&
                    rejected.target_class.reason == TargetClassReason::kNoMatch &&
                    rejected.target_class.candidates.size() == 1 &&
                    rejected.target_class.candidates[0].rejection ==
                        TargetClassCandidateRejection::kLowConfidence &&
                    same_bbox(rejected.display_bbox, roi) &&
                    same_bbox(gated_tracker.committed_bbox, roi),
                "low-confidence detection cannot establish class or expand display");
    gated_detector.blocking_batch->candidates[0].confidence = 0.500001F;
    const auto accepted = gated_runtime.initialize(image, roi, 8, 320);
    expect_true(accepted.target_class.status == TargetClassStatus::kEstablished &&
                    accepted.target_class.target_class_id == 2 &&
                    same_bbox(gated_tracker.committed_bbox, roi),
                "same detector geometry can establish class only above 0.5");
    gated_detector.blocking_batch->candidates[0].confidence = 0.5F;
    InitializationClassSelection clicked_low;
    clicked_low.mode = InitializationClassMode::kClickedDetector;
    clicked_low.detection = DetectorBlockingResult{9003, *gated_detector.blocking_batch};
    clicked_low.selected_candidate_index = 0;
    const auto clicked_fallback = gated_runtime.initialize(
        image, roi, 9, 360, std::move(clicked_low));
    expect_true(clicked_fallback.target_class.status == TargetClassStatus::kUnknown &&
                    clicked_fallback.target_class.candidates[0].rejection ==
                        TargetClassCandidateRejection::kLowConfidence &&
                    same_bbox(clicked_fallback.display_bbox, roi) &&
                    same_bbox(gated_tracker.committed_bbox, roi),
                "low-confidence clicked detector candidate falls back to manual ROI");
  }
  expect_true(same_bbox(detector.last_request.roi, BBox{0, 0, 200, 120}) &&
                  detector.last_request.max_candidates ==
                      std::numeric_limits<std::size_t>::max() &&
                  detector.last_request.generation == 0,
              "class initialization requests every full-frame candidate independently of generation");
  tracker.emit_reliable = false;
  auto frame = runtime.process_frame(image, 8, 290);
  expect_true(frame.target_class.target_class_id == 2 &&
                  frame.output.target_class.target_class_id == 2 &&
                  frame.output.detector_status == DetectorBatchStatus::kNone &&
                  frame.output.detector_candidates_queued == 0 &&
                  !frame.output.detector_candidate_id && !frame.output.control_valid &&
                  !frame.output.accepted && !frame.initialization && tracker.commit_calls == 0,
              "initialization batch never enters finish_frame or grants recovery identity");

  // Leave a normal async completion behind, then reselect on the same frame/time.
  const auto requested = runtime.process_frame(image, 9, 330);
  expect_true(requested.detector.request_submitted &&
                  detector.last_request.generation == 0,
              "adapter request ID does not become controller generation");
  DetectorBatch old_batch;
  old_batch.source_frame_id = 9;
  old_batch.source_timestamp_ms = 330;
  old_batch.generation = 0;
  old_batch.candidates = {{BBox{40, 30, 20, 20}, 0.9F, 2}};
  detector.next_batch = old_batch;
  detector.blocking_batch->candidates[0].class_id = 3;
  const auto reselected = runtime.initialize(image, roi, 7, 280);
  expect_true(reselected.initialization_index == 2 && reselected.request_id == 9002 &&
                  reselected.target_class.target_class_id == 3 &&
                  initialized.target_class.target_class_id == 2 &&
                  runtime.last_initialization().request_id == 9002,
              "same-frame reselect replaces class with distinct initialization identity");
  frame = runtime.process_frame(image, 8, 290);
  expect_true(!frame.detector.batch_received && !frame.output.detector_candidate_id &&
                  frame.target_class.target_class_id == 3,
              "blocking initialization consumes old async state outside the new session");
  frame = runtime.process_frame(image, 9, 330);
  expect_true(detector.last_request.generation == 1,
              "same-frame reselect advances controller generation independently");
  old_batch.candidates[0].class_id = 3;
  detector.next_batch = old_batch;
  frame = runtime.process_frame(image, 10, 340);
  expect_true(frame.output.detector_status == DetectorBatchStatus::kInvalid &&
                  frame.output.detector_candidates_queued == 0 &&
                  frame.output.detector_candidate_diagnostics.size() == 1 &&
                  !frame.output.detector_candidate_diagnostics[0].candidate_id &&
                  frame.output.detector_candidate_diagnostics[0].rejection ==
                      DetectorCandidateRejection::kGenerationInvalidated,
              "old async generation cannot enter reselected recovery even with matching class");
  DetectorBatch current_batch = old_batch;
  current_batch.source_frame_id = 11;
  current_batch.source_timestamp_ms = 350;
  current_batch.generation = 1;
  current_batch.candidates.push_back({BBox{40, 30, 20, 20}, 0.9F, 2});
  detector.next_batch = current_batch;
  frame = runtime.process_frame(image, 11, 350);
  expect_true(frame.output.detector_candidates_queued == 1 &&
                  frame.output.detector_candidate_diagnostics.size() == 2 &&
                  frame.output.detector_candidate_diagnostics[0].queued &&
                  frame.output.detector_candidate_diagnostics[1].rejection ==
                      DetectorCandidateRejection::kClassMismatch &&
                  !frame.output.accepted && !frame.output.control_valid &&
                  tracker.commit_calls == 0,
              "established runtime class gates later candidates without granting control");

  struct UnknownCase { std::vector<DetectorCandidate> candidates; TargetClassReason reason; };
  const std::vector<UnknownCase> unknown_cases{
      {{{BBox{40, 30, 20, 20}, 0.9F, 2}, {BBox{40, 30, 20, 20}, 0.9F, 3}},
       TargetClassReason::kAmbiguous},
      {{{BBox{150, 80, 20, 20}, 0.9F, 2}}, TargetClassReason::kNoMatch}};
  tracker.on_initialize = {};
  for (const auto& test : unknown_cases) {
    detector.blocking_batch->candidates = test.candidates;
    const auto unknown = runtime.initialize(image, roi, 7, 280);
    expect_true(unknown.target_class.status == TargetClassStatus::kUnknown &&
                    unknown.target_class.reason == test.reason &&
                    !unknown.target_class.target_class_allows_recovery &&
                    !unknown.target_class.target_class_id &&
                    same_bbox(tracker.committed_bbox, roi) &&
                    same_bbox(runtime.controller().current_bbox(), roi),
                "ambiguous and no-match initialization retain manual ROI with UNKNOWN");
    tracker.emit_reliable = false;
    runtime.process_frame(image, 8, 300);
    const int submits_before = detector.submit_calls;
    const auto diagnostic_request = runtime.process_frame(image, 9, 400);
    expect_true(!diagnostic_request.detector.request_submitted &&
                    !diagnostic_request.plan.request_detector &&
                    detector.submit_calls == submits_before &&
                    diagnostic_request.plan.hypothesis_source == HypothesisSource::kMotion &&
                    !diagnostic_request.output.control_valid,
                "UNKNOWN initialization suppresses recovery detector requests");
    DetectorBatch diagnostic_batch;
    diagnostic_batch.source_frame_id = detector.last_request.frame_id;
    diagnostic_batch.source_timestamp_ms = detector.last_request.timestamp_ms;
    diagnostic_batch.generation = detector.last_request.generation;
    diagnostic_batch.candidates = {{roi, 0.99F, 2}};
    detector.next_batch = diagnostic_batch;
    const auto received = runtime.process_frame(image, 10, 410);
    const auto next = runtime.process_frame(image, 11, 420);
    expect_true(received.detector.batch_received &&
                    received.output.detector_status == DetectorBatchStatus::kInvalid &&
                    received.output.detector_candidates_queued == 0 &&
                    !received.output.control_valid && !received.output.accepted &&
                    next.plan.hypothesis_source == HypothesisSource::kMotion &&
                    !next.plan.detector_candidate_id && tracker.commit_calls == 0,
                "UNKNOWN full runtime diagnostics cannot create a probe or authorize control");
  }
  tracker.emit_reliable = true;

  detector.enabled = false;
  const auto unavailable = runtime.initialize(image, roi, 7, 280);
  expect_true(unavailable.target_class.reason == TargetClassReason::kDetectorUnavailable &&
                  !unavailable.request_id && !unavailable.batch &&
                  same_bbox(tracker.committed_bbox, roi),
              "unavailable detector keeps tracker initialization working");
  // An unavailable adapter has no worker result to wait for.
  detector.fail_blocking = true;
  const auto error = runtime.initialize(image, roi, 7, 280);
  expect_true(error.target_class.reason == TargetClassReason::kDetectorUnavailable &&
                  error.detector_error.empty() &&
                  !error.target_class.target_class_allows_recovery &&
                  same_bbox(tracker.committed_bbox, roi) && tracker.commit_calls == 0,
              "unavailable detector does not block NanoTrack initialization");
  detector.enabled = true;
  expect_true(runtime.initialize(image, roi, 7, 280).target_class.reason ==
                  TargetClassReason::kDetectorError,
              "current initialization engine failure also becomes UNKNOWN");
  frame = runtime.process_frame(image, 8, 290);
  expect_true(frame.target_class.reason == TargetClassReason::kDetectorError &&
                  tracker.infer_calls > 0,
              "UNKNOWN error state propagates while normal tracker execution continues");

  TargetClassRuntimeConfig fixed_config = auto_config;
  fixed_config.requested_class_id = 4;
  for (bool available : {false, true}) {
    FakeTracker fixed_tracker;
    FakeDetector fixed_detector;
    fixed_detector.enabled = available;
    LongTermRuntime fixed_runtime(config, fixed_tracker, fixed_detector, fixed_config);
    const auto fixed = fixed_runtime.initialize(image, roi, 7, 280);
    expect_true(fixed.target_class.status == TargetClassStatus::kFixed &&
                    fixed.target_class.target_class_id == 4 &&
                    fixed.target_class.target_class_allows_recovery == available &&
                    fixed_detector.blocking_calls == 0 && !fixed.request_id && !fixed.batch &&
                    same_bbox(fixed_tracker.committed_bbox, roi) &&
                    same_bbox(fixed_runtime.controller().current_bbox(), roi) &&
                    fixed_tracker.commit_calls == 0,
                "fixed override skips detector inference and preserves original manual ROI");
  }

  FakeTracker legacy_tracker;
  FakeDetector legacy_detector;
  legacy_detector.enabled = true;
  legacy_detector.blocking_batch = batch;
  LongTermRuntime legacy_runtime(config, legacy_tracker, legacy_detector,
                                TargetClassRuntimeConfig{});
  const auto unconfigured = legacy_runtime.initialize(image, roi, 7, 280);
  expect_true(unconfigured.target_class.reason == TargetClassReason::kDetectorUnavailable &&
                  !unconfigured.target_class.target_class_allows_recovery &&
                  legacy_detector.blocking_calls == 0,
              "missing verified class count safely skips automatic inference");
  NullDetectorAdapter null_detector;
  LongTermRuntime null_runtime(config, legacy_tracker, null_detector, auto_config);
  expect_true(null_runtime.initialize(image, roi, 7, 280).target_class.reason ==
                  TargetClassReason::kDetectorUnavailable,
              "null adapter explicitly yields detector unavailable");

  FakeTracker strict_tracker;
  FakeDetector strict_detector;
  strict_detector.enabled = true;
  strict_detector.blocking_batch = batch;
  strict_detector.blocking_batch->candidates = {{BBox{45, 33, 10, 10}, 0.9F, 2}};
  TargetClassRuntimeConfig strict_config = auto_config;
  strict_config.match_config.min_roi_coverage = 0.99F;
  strict_config.match_config.max_center_ratio = 0.01F;
  LongTermRuntime strict_runtime(config, strict_tracker, strict_detector, strict_config);
  expect_true(strict_runtime.initialize(image, roi, 7, 280).target_class.reason ==
                  TargetClassReason::kNoMatch,
              "runtime passes caller match thresholds to class establishment");

  tracker.on_infer = [&] {
    bool rejected = false;
    const int calls_before = detector.blocking_calls;
    const int tracker_calls_before = tracker.initialize_calls;
    try { runtime.initialize(image, roi, 8, 290); }
    catch (const std::logic_error&) { rejected = true; }
    expect_true(rejected && detector.blocking_calls == calls_before &&
                    tracker.initialize_calls == tracker_calls_before,
                "open frame rejects initialization before detector or tracker mutation");
  };
  runtime.process_frame(image, 9, 330);
  tracker.on_infer = {};
  const auto index_before = runtime.last_initialization().initialization_index;
  const int calls_before = detector.blocking_calls;
  const int tracker_calls_before = tracker.initialize_calls;
  for (const BBox invalid : {BBox{-1, 0, 10, 10}, BBox{0, 0, 0, 10}}) {
    bool rejected = false;
    try { runtime.initialize(image, invalid, 9, 330); }
    catch (const std::invalid_argument&) { rejected = true; }
    expect_true(rejected && detector.blocking_calls == calls_before &&
                    tracker.initialize_calls == tracker_calls_before &&
                    runtime.last_initialization().initialization_index == index_before,
                "invalid ROI fails before any initialization mutation");
  }
  expect_true(runtime.initialize(image, roi, 9, 330).initialization_index == index_before + 1,
              "completed frame permits a subsequent initialization");
}

void test_click_initialization_class_modes(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  const TargetClassRuntimeConfig target_config{2, 9, {}};
  LongTermRuntime runtime(config, tracker, detector, target_config);
  const BBox clicked{40, 30, 20, 20};
  DetectorBatch batch;
  batch.candidates = {{clicked, 0.9F, 2}, {clicked, 0.8F, 5}};
  batch.timing.total_ms = 12.0F;
  InitializationClassSelection choice;
  choice.mode = InitializationClassMode::kClickedDetector;
  choice.detection = DetectorBlockingResult{77, batch};
  choice.selected_candidate_index = 1;
  const auto selected = runtime.initialize(image, clicked, 7, 280, std::move(choice));
  expect_true(selected.target_class.status == TargetClassStatus::kEstablished &&
                  selected.target_class.target_class_id == 5 &&
                  selected.target_class.selected_candidate &&
                  selected.target_class.selected_candidate->original_index == 1 &&
                  selected.request_id == 77 && selected.batch &&
                  selected.batch->candidates.size() == 2 &&
                  selected.detector_timing.total_ms == 12.0F &&
                  detector.blocking_calls == 0 &&
                  same_bbox(tracker.committed_bbox, clicked),
              "click uses its chosen detector box and class without duplicate inference");

  InitializationClassSelection fallback;
  fallback.mode = InitializationClassMode::kUnknown;
  fallback.detection = DetectorBlockingResult{78, batch};
  const auto unknown = runtime.initialize(image, BBox{60, 40, 64, 64}, 8, 320,
                                          std::move(fallback));
  expect_true(unknown.target_class.status == TargetClassStatus::kUnknown &&
                  !unknown.target_class.target_class_allows_recovery &&
                  unknown.target_class.reason == TargetClassReason::kNoMatch &&
                  unknown.request_id == 78 && detector.blocking_calls == 0,
              "no clicked candidate forces unknown even with configured class");

  InitializationClassSelection error;
  error.mode = InitializationClassMode::kUnknown;
  error.detector_error = "detector failed";
  const auto failed = runtime.initialize(image, BBox{60, 40, 64, 64}, 9, 360,
                                         std::move(error));
  expect_true(failed.target_class.reason == TargetClassReason::kDetectorError &&
                  failed.detector_error == "detector failed" &&
                  detector.blocking_calls == 0,
              "detector error still initializes fallback with unknown class");

  InitializationClassSelection invalid;
  invalid.mode = InitializationClassMode::kClickedDetector;
  invalid.detection = DetectorBlockingResult{79, batch};
  invalid.selected_candidate_index = 3;
  bool rejected = false;
  try { runtime.initialize(image, clicked, 10, 400, std::move(invalid)); }
  catch (const std::invalid_argument&) { rejected = true; }
  expect_true(rejected && runtime.last_initialization().initialization_index == 3,
              "missing clicked candidate fails before replacing active target");

  const auto configured = runtime.initialize(image, clicked, 11, 440);
  expect_true(configured.target_class.status == TargetClassStatus::kFixed &&
                  configured.target_class.target_class_id == 2 &&
                  detector.blocking_calls == 0,
              "default initialization retains configured class semantics");
}

// These fixtures catch accepting a fixed class equal to labels.size(), losing
// caller thresholds, and accidentally requiring labels with a disabled detector.
void test_target_class_session_config(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const std::vector<std::string> labels{"person", "car", "bus"};
  Options options;
  options.target_class_min_roi_coverage = 0.65F;
  options.target_class_max_center_ratio = 0.8F;
  options.target_class_ambiguity_margin = 0.25F;
  const auto automatic = make_target_class_runtime_config(options, &labels);
  expect_true(automatic.requested_class_id == -1 && automatic.class_count == 3 &&
                  automatic.match_config.min_roi_coverage == 0.65F &&
                  automatic.match_config.max_center_ratio == 0.8F &&
                  automatic.match_config.ambiguity_margin == 0.25F,
              "verified label count and CLI thresholds reach automatic runtime config");
  options.detector_class_id = 2;
  expect_true(make_target_class_runtime_config(options, &labels).requested_class_id == 2,
              "last verified label is a valid fixed target class");
  const std::vector<std::string> empty_labels;
  for (const auto* verified : {&labels, &empty_labels}) {
    options.detector_class_id = static_cast<int>(verified->size());
    bool rejected = false;
    try { (void)make_target_class_runtime_config(options, verified); }
    catch (const std::invalid_argument&) { rejected = true; }
    expect_true(rejected, "fixed target class at verified label count is rejected");
  }
  for (const auto* verified : {&labels, static_cast<const std::vector<std::string>*>(nullptr)}) {
    options.detector_class_id = -2;
    bool rejected = false;
    try { (void)make_target_class_runtime_config(options, verified); }
    catch (const std::invalid_argument&) { rejected = true; }
    expect_true(rejected, "negative target class other than automatic -1 is rejected");
  }
  options.detector_class_id = 80;
  const auto disabled = make_target_class_runtime_config(options);
  expect_true(disabled.requested_class_id == 80 && disabled.class_count == 0,
              "unconfigured detector preserves fixed semantics without verified classes");
  FakeTracker tracker;
  NullDetectorAdapter detector;
  LongTermRuntime runtime(ControllerConfig{}, tracker, detector, disabled);
  const auto initialization = runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  expect_true(initialization.target_class.status == TargetClassStatus::kFixed &&
                  initialization.target_class.target_class_id == 80 &&
                  !initialization.target_class.target_class_allows_recovery &&
                  !initialization.request_id && !initialization.batch,
              "fixed target with no detector initializes NanoTrack without detector recovery");
}

void test_tentative_recent_does_not_commit() {
  using namespace nanotrack;
  ControllerConfig config;
  config.suspicion_enter_ms = 40;
  config.occlusion_min_reference_samples = 3;
  config.stable_frames_for_update = 4;
  config.recent_update_interval_ms = 1;
  FakeTracker tracker;
  FakeDetector detector;
  LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
  std::vector<std::uint8_t> pixels(200 * 120 * 3);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  const BBox trusted{40, 30, 20, 20};
  const BBox tentative{45, 30, 20, 20};
  runtime.initialize(image, trusted, 0, 0);
  for (std::uint64_t id = 1; id <= 6; ++id) {
    const auto timestamp = static_cast<std::int64_t>(id * 40);
    const bool clean = id <= 3;
    const ResponseMetrics metrics = clean ? ResponseMetrics{0.98F, 0.96F, 20, 30, 0.28F}
                                          : ResponseMetrics{0.98F, 0.96F, 11, 16, 0.15F};
    tracker.observation_override = std::vector<TrackerObservation>{
        {id, timestamp, clean ? trusted : tentative, metrics, TemplateKind::kRecent, id}};
    if (id == 6) {
      tracker.observation_override->push_back(
          {id, timestamp, trusted, {}, TemplateKind::kSafe, id});
    }
    const auto result = runtime.process_frame(image, id, timestamp);
    if (!clean) {
      expect_true(!result.output.accepted && result.output.observation_present &&
                      !result.output.trusted_for_state_update &&
                      result.output.tracking_bbox.x == tentative.x &&
                      result.output.control_valid,
                  "runtime exposes the recent observation while controller trust is frozen");
    }
    if (id == 6) {
      expect_true(result.plan.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                      result.output.mode == TrackingMode::kSuspected,
                  "suspected run mode reaches the short-term tracker");
    }
  }
  expect_true(tracker.commit_calls == 3 && tracker.committed_bbox.x == trusted.x &&
                  tracker.stage_calls == 0 && tracker.recent_commit_calls == 0 &&
                  tracker.rollback_calls == 0,
              "tentative frames call no bbox or template learning hooks");
}

void test_suspected_inference_retry_restores_prediction() {
  using namespace nanotrack;
  ControllerConfig config;
  config.suspicion_enter_ms = 40;
  config.suspicion_clear_ms = 80;
  config.stable_frames_for_update = 50;
  FakeTracker tracker;
  FakeDetector detector;
  LongTermRuntime runtime(config, tracker, detector, {0, 1, {}});
  std::vector<std::uint8_t> pixels(200 * 120 * 3);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
  const auto supply = [&](std::uint64_t id, bool healthy) {
    const auto time = static_cast<std::int64_t>(id * 40);
    const ResponseMetrics metrics = healthy ? ResponseMetrics{0.98F, 0.96F, 20, 30, 0.28F}
                                            : ResponseMetrics{0.98F, 0.96F, 11, 16, 0.15F};
    tracker.observation_override = std::vector<TrackerObservation>{
        {id, time, {40.0F + static_cast<float>(id), 30, 20, 20},
         metrics, TemplateKind::kRecent, id}};
  };
  for (std::uint64_t id = 1; id <= 6; ++id) {
    supply(id, id <= 3 || id == 6);
    runtime.process_frame(image, id, id * 40);
  }
  supply(7, true);
  tracker.on_infer = [] { throw std::runtime_error("suspected retry fixture"); };
  bool threw = false;
  try {
    runtime.process_frame(image, 7, 280);
  } catch (const std::runtime_error& error) {
    threw = std::string(error.what()) == "suspected retry fixture";
  }
  expect_true(threw, "suspected inference failure propagates through runtime");
  const auto failed_plan = tracker.inferred_plans.back();
  tracker.on_infer = {};
  try {
    const auto retried = runtime.process_frame(image, 7, 280);
    expect_true(retried.plan.mode == TrackingMode::kSuspected &&
                    retried.plan.motion_predicted_bbox.x == failed_plan.motion_predicted_bbox.x &&
                    retried.plan.motion_velocity_x == failed_plan.motion_velocity_x &&
                    retried.output.tracking_phase == TrackingPhase::kSuspected &&
                    tracker.commit_calls == 3,
                "same-frame retry preserves prediction, suspicion and frozen learning");
    supply(8, true);
    const auto cleared = runtime.process_frame(image, 8, 320);
    expect_true(cleared.output.accepted && cleared.output.mode == TrackingMode::kTracking,
                "inference abort does not restart clean hysteresis");
  } catch (const std::exception& error) {
    expect_true(false, std::string("same-frame suspected retry failed: ") + error.what());
  }
}

}  // namespace

void test_vehicle_prediction_takeover() {
  using namespace nanotrack;
  std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  enum class Case { Normal, Disabled, Unverified, Gap, Rider, Edge, Expired,
                    Wait, Legacy };
  for (auto test : {Case::Normal, Case::Disabled, Case::Unverified, Case::Gap,
                    Case::Rider, Case::Edge, Case::Expired, Case::Wait, Case::Legacy}) {
    ControllerConfig cfg;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.motion_search_enabled = true;
    cfg.road3_vehicle_occlusion_guard = true;
    cfg.road3_vehicle_motion_takeover = test != Case::Disabled;
    // Request a Safe cross-check immediately after the first suspect output.
    cfg.suspected_tracklet_hold_enabled = true;
    cfg.recognized_suspect_min_failed_metrics = 1;
    cfg.suspicion_enter_ms = 1;
    if (test == Case::Expired) cfg.motion_search_confidence_ms = 30;
    const bool expire_after_coast = test == Case::Wait || test == Case::Legacy;
    if (expire_after_coast) {
      cfg.road3_vehicle_shrink_continuity = true;
      cfg.road3_vehicle_follow = test == Case::Wait;
      cfg.motion_search_confidence_ms = 40;
      cfg.suspicion_clear_ms = 40;
      cfg.uncertain_ms = 500;
    }
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    LongTermRuntime runtime(cfg, tracker, detector, {test == Case::Rider ? 1 : 2, 3, {}});
    const BBox seed{test == Case::Edge ? 0.F : 40.F, 30, 20, 20};
    runtime.initialize(image, seed, 0, 0);
    for (int frame = 1; frame <= 4; ++frame)
      runtime.process_frame(image, frame, frame * 40);
    if (test == Case::Unverified) runtime.initialize(image, seed, 4, 160);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      BBox shifted = plan.predicted_bbox;
      shifted.x += 2;
      tracker.observation_override = std::vector<TrackerObservation>{TrackerObservation{
          plan.frame_id, plan.timestamp_ms, shifted, ResponseMetrics{.92F, .90F, 10.F, 12.F, .04F},
          TemplateKind::kRecent, tracker.search_token + 1}};
    };
    const auto id = test == Case::Gap ? 6 : 5;
    const auto frame = runtime.process_frame(image, id, id * 40);
    const auto& out = frame.output;
    const bool takeover = std::string(out.state_change_reason) == "VEHICLE_PREDICTION_TAKEOVER";
    expect_true(takeover == (test == Case::Normal || expire_after_coast),
                "vehicle coast requires fresh, continuous trusted motion and interior vehicle, case " +
                std::to_string(static_cast<int>(test)));
    if (test != Case::Normal && !expire_after_coast) continue;
    expect_true(!out.accepted && !out.observation_present && !out.observation_valid &&
                    !out.trusted_for_state_update && !out.motion_update_valid &&
                    out.control_valid && out.motion_control_authorized &&
                    out.motion_prediction_confident && out.tracking_phase == TrackingPhase::kSearching &&
                    out.control_source == ControlSource::kMotionSearch &&
                    same_bbox(out.tracking_bbox, frame.plan.motion_predicted_bbox) &&
                    same_bbox(out.control_bbox, frame.plan.motion_predicted_bbox) &&
                    !same_bbox(out.control_bbox, frame.observations.front().bbox),
                "motion coast publishes only the independent prediction, never the suspect crop");
    const auto next = runtime.process_frame(image, id + 1, (id + 1) * 40);
    expect_true(next.plan.tracking_phase == TrackingPhase::kSuspected,
                "published motion does not advance internal recovery or clear verification");
    if (!expire_after_coast) continue;
    const auto third = runtime.process_frame(image, id + 2, (id + 2) * 40);
    for (const auto* pending : {&next, &third}) {
      const auto& o = pending->output;
      const bool wait = test == Case::Wait;
      expect_true(pending->plan.tracking_phase == TrackingPhase::kSuspected &&
                  o.tracking_phase == (wait ? TrackingPhase::kSearching : TrackingPhase::kSuspected) &&
                  (std::string(o.state_change_reason) == "VEHICLE_AWAITING_OBSERVATION") == wait &&
                  o.observation_present == !wait && (!wait || !o.selected_observation_bbox) &&
                  !o.accepted && !o.observation_valid && !o.control_valid &&
                  !o.motion_control_authorized && o.control_source == ControlSource::kNone,
                  "expired prediction cannot reopen the public phase before confirmation");
    }
    tracker.on_infer = {};
    tracker.observation_override.reset();
    const auto clean = runtime.process_frame(image, id + 3, (id + 3) * 40);
    const auto clear = runtime.process_frame(image, id + 4, (id + 4) * 40);
    expect_true(!clean.output.accepted && !clean.output.control_valid &&
                clear.output.tracking_phase == TrackingPhase::kTracking &&
                clear.output.accepted && clear.output.control_valid &&
                clear.output.observation_valid && !clear.output.reacquired &&
                clear.output.control_source == ControlSource::kObservation,
                "tracker verification reopens the phase on the same confirmation frame");
  }
}

void test_vehicle_coast_continuity() {
  using namespace nanotrack;
  const BBox seed{40, 30, 20, 20};
  std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  ControllerConfig cfg;
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.motion_search_enabled = true;
  cfg.guarded_visual_tracking_enabled = true;
  cfg.adaptive_display_enabled = true;
  cfg.road3_vehicle_occlusion_guard = true;
  cfg.road3_vehicle_motion_takeover = true;
  cfg.search_output_smoothing_alpha = .5F;
  cfg.occlusion_min_reference_samples = 3;
  cfg.stable_frames_for_update = 50;
  enum class Case { Normal, Disabled, Rider, Edge };
  for (const auto test : {Case::Normal, Case::Disabled, Case::Rider, Case::Edge}) {
    cfg.road3_vehicle_coast_continuity = test != Case::Disabled;
    FakeTracker tracker;
    FakeDetector detector;
    tracker.emit_recent_safe_roles = true;
    LongTermRuntime runtime(cfg, tracker, detector, {test == Case::Rider ? 1 : 2, 3, {}});
    runtime.initialize(image, seed, 0, 0);
    for (int i = 1; i <= 4; ++i) runtime.process_frame(image, i, i * 40);
    tracker.emit_reliable = false;
    const BBox visual{60, 40, 20, 20};
    BBox tracked, displayed, control;
    tracker.on_visual_finish = [&](RuntimeFrameResult& r) {
      tracked = r.output.tracking_bbox;
      displayed = r.output.display_bbox;
      control = r.output.control_bbox;
      r.output.tracking_bbox = r.output.display_bbox = r.output.bbox = visual;
      if (test != Case::Edge) r.adaptive_display.source = DisplayBoxSource::kSearchAppearance;
    };
    const auto r = runtime.process_frame(image, 5, 200);
    const bool keep = test == Case::Normal;
    expect_true(r.output.tracking_phase == TrackingPhase::kSearching && !r.output.accepted &&
                    r.output.control_valid && same_bbox(r.output.control_bbox, control) &&
                    r.vehicle_coast_retained == keep &&
                    same_bbox(r.output.tracking_bbox, keep ? tracked : visual) &&
                    same_bbox(r.output.display_bbox, keep ? displayed : visual) &&
                    same_bbox(r.output.bbox, r.output.display_bbox) &&
                    (!keep || r.adaptive_display.source == DisplayBoxSource::kSearchPredicted),
                "only a trusted vehicle coast overrides local appearance, case " +
                    std::to_string(static_cast<int>(test)));
  }
}

void test_vehicle_coast_blend() {
  using namespace nanotrack;
  std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  ControllerConfig cfg;
  cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
  cfg.detector_profile.staged = true;
  cfg.motion_search_enabled = cfg.guarded_visual_tracking_enabled = true;
  cfg.adaptive_display_enabled = cfg.road3_vehicle_occlusion_guard = true;
  cfg.road3_vehicle_motion_takeover = cfg.road3_vehicle_coast_continuity = true;
  cfg.road3_vehicle_coast_blend = true;
  cfg.occlusion_min_reference_samples = 3;
  cfg.stable_frames_for_update = 50;
  FakeTracker tracker;
  FakeDetector detector;
  tracker.emit_recent_safe_roles = true;
  LongTermRuntime runtime(cfg, tracker, detector, {2, 3, {}});
  runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
  for (int i = 1; i <= 4; ++i) runtime.process_frame(image, i, i * 40);
  tracker.emit_reliable = false;
  const auto coast = [&](int i, float offset) {
    BBox tracking, display, control;
    tracker.on_visual_finish = [&](RuntimeFrameResult& r) {
      tracking = r.output.tracking_bbox;
      display = r.output.display_bbox;
      control = r.output.control_bbox;
      if (!offset) return;
      r.output.tracking_bbox.x += offset;
      r.output.bbox = r.output.display_bbox = r.output.tracking_bbox;
      r.adaptive_display.source = DisplayBoxSource::kSearchAppearance;
    };
    const auto r = runtime.process_frame(image, i, i * 40);
    const float dx = r.output.tracking_bbox.x - tracking.x;
    expect_true(!r.output.accepted && r.output.control_valid &&
                    r.output.control_source == ControlSource::kMotionSearch &&
                    same_bbox(r.output.control_bbox, control) &&
                    same_bbox(r.output.bbox, r.output.display_bbox) &&
                    std::abs(r.output.display_bbox.x - display.x - dx) < .001F &&
                    r.vehicle_coast_blended == (dx != 0),
                "blend moves only public geometry on frame " + std::to_string(i));
    return dx;
  };
  expect_true(coast(5, 16) == 0, "a single appearance hit cannot shift coasting");
  const float supported = coast(6, 16);
  const float reverse = coast(7, -16);
  const float missing = coast(8, 0);
  expect_true(supported > 0 && supported <= 7.001F && reverse < supported &&
                  reverse > missing && missing > 0,
              "bound the step, then decay without reversing on a contradictory hit or miss");
  expect_true(coast(9, 16) > 0 && coast(11, 16) == 0,
              "a frame gap flushes both appearance history and the public offset");
}

void test_vehicle_takeover_smoothing_history() {
  using namespace nanotrack;
  std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  for (bool continuity : {false, true}) {
    ControllerConfig cfg;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.motion_search_enabled = true;
    cfg.road3_vehicle_occlusion_guard = true;
    cfg.road3_vehicle_motion_takeover = true;
    cfg.road3_vehicle_coast_continuity = continuity;
    cfg.search_output_smoothing_alpha = .5F;
    cfg.occlusion_min_reference_samples = 3;
    cfg.stable_frames_for_update = 50;
    FakeTracker tracker;
    FakeDetector detector;
    tracker.emit_recent_safe_roles = true;
    LongTermRuntime runtime(cfg, tracker, detector, {2, 3, {}});
    runtime.initialize(image, {40, 30, 20, 20}, 0, 0);
    // First freeze the trusted velocity, then leave a high-scoring strip
    // ten pixels away from it. Lose the observation on the following frame.
    tracker.on_infer = [&] {
      const auto& p = tracker.inferred_plans.back();
      const auto f = p.frame_id;
      auto box = p.predicted_bbox;
      const float offsets[] = {0, .25F, .25F, .25F, .25F, 2, -2, 1.5F, 2, 2.5F, 10};
      if (f > 10) {
        tracker.observation_override->clear();
        return;
      }
      box.x += offsets[f];
      const float margin = f == 10 ? .20F : (f <= 4 || f == 6 ? .60F : .55F);
      tracker.observation_override = std::vector<TrackerObservation>{
          {f, p.timestamp_ms, box, {.98F, .96F, 20.F, 30.F, margin}, TemplateKind::kRecent, f}};
      if (f == 10) {
        box.height *= .75F;
        tracker.observation_override->front().decoded_bbox = box;
      }
    };
    for (int f = 1; f <= 9; ++f) runtime.process_frame(image, f, f * 50);
    const auto coast = runtime.process_frame(image, 10, 500);
    const auto search = runtime.process_frame(image, 11, 550);
    expect_true(std::string(coast.output.state_change_reason) == "VEHICLE_PREDICTION_TAKEOVER" &&
                    search.plan.tracking_phase == TrackingPhase::kSuspected &&
                    search.output.tracking_phase == TrackingPhase::kSearching &&
                    search.output.motion_input_frozen && !search.output.accepted &&
                    search.output.control_source == ControlSource::kMotionSearch,
                "smoothing history fixture enters search from a tentative coast");
    expect_true(search.search_output_smoothed == !continuity &&
                    same_bbox(search.output.tracking_bbox, search.output.control_bbox) &&
                    (std::fabs(search.output.tracking_bbox.x - coast.output.tracking_bbox.x) < 2.F) == continuity,
                "search starts from the published coast instead of the discarded strip");
  }
}

void test_visual_suspect_gate() {
  using namespace nanotrack;
  ControllerConfig config;
  config.recognized_suspect_min_failed_metrics = 1;
  config.suspicion_enter_ms = 1;
  config.uncertain_ms = 1000;
  config.local_recovery_ms = 2000;
  config.assisted_recovery_ms = 3000;
  config.visual_suspect_bright_ratio = 0.90F;
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  FakeDetector detector;
  detector.enabled = true;
  DetectorBatch candidate_batch;
  candidate_batch.candidates.push_back(
      DetectorCandidate{BBox{265.0F, 239.0F, 54.0F, 54.0F}, 0.23F, 2});
  detector.blocking_batch = candidate_batch;
  LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
  std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  for (std::uint64_t frame = 1; frame <= 4; ++frame) {
    runtime.process_frame(image, frame, static_cast<std::int64_t>(frame * 40));
  }
  tracker.on_infer = [&] {
    const auto& plan = tracker.inferred_plans.back();
    tracker.observation_override = std::vector<TrackerObservation>{
        TrackerObservation{plan.frame_id, plan.timestamp_ms, plan.predicted_bbox,
                           ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.04F},
                           TemplateKind::kRecent, tracker.search_token + 1}};
  };
  std::fill(pixels.begin(), pixels.end(), 0);
  const auto suspect = runtime.process_frame(image, 5, 200);
  expect_true(suspect.output.tracking_phase == TrackingPhase::kSuspected &&
                  detector.blocking_calls == 0 && suspect.visual_probe_ran &&
                  detector.last_request.purpose == DetectorRequestPurpose::kVisualOcclusion &&
                  detector.last_request.roi.width == 120.0F &&
                  detector.last_request.roi.height == 120.0F,
              "SUSPECTED submits an original-image crop without a 640 canvas");
  const auto low_confidence = runtime.process_frame(image, 6, 240);
  expect_true(low_confidence.output.tracking_phase == TrackingPhase::kSuspected &&
                  low_confidence.detector.batch_purpose == DetectorRequestPurpose::kVisualOcclusion &&
                  detector.blocking_calls == 0 && low_confidence.detector.batch_received,
              "a low-confidence visual candidate cannot force SEARCHING");
  detector.blocking_batch->candidates[0].confidence = 0.80F;
  detector.blocking_batch->candidates.push_back(
      DetectorCandidate{BBox{275.0F, 239.0F, 54.0F, 54.0F}, 0.55F, 2});
  const auto ambiguous = runtime.process_frame(image, 7, 280);
  expect_true(ambiguous.output.tracking_phase == TrackingPhase::kSuspected &&
                  detector.blocking_calls == 0 && ambiguous.detector.batch_received,
              "one ambiguous visual hit remains tentative");
  const auto ambiguous_pair = runtime.process_frame(image, 8, 320);
  expect_true(ambiguous_pair.output.tracking_phase == TrackingPhase::kSuspected &&
                  detector.blocking_calls == 0 && ambiguous_pair.detector.batch_received,
              "two ambiguous visual hits cannot force an early search");
  detector.blocking_batch->candidates.pop_back();
  const auto third_hit = runtime.process_frame(image, 9, 360);
  expect_true(!third_hit.plan.visual_occlusion_search &&
                  third_hit.output.tracking_phase != TrackingPhase::kSearching,
              "visual hits alone do not force a search");

  FakeTracker unique_tracker;
  unique_tracker.emit_recent_safe_roles = true;
  FakeDetector unique_detector;
  unique_detector.enabled = true;
  DetectorBatch unique_batch;
  unique_batch.candidates.push_back(
      DetectorCandidate{BBox{265.0F, 239.0F, 54.0F, 54.0F}, 0.80F, 2});
  unique_batch.candidates.push_back(
      DetectorCandidate{BBox{370.0F, 240.0F, 40.0F, 40.0F}, 0.55F, 2});
  unique_detector.blocking_batch = unique_batch;
  LongTermRuntime unique_runtime(config, unique_tracker, unique_detector, {2, 9, {}});
  std::fill(pixels.begin(), pixels.end(), 200);
  unique_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  for (std::uint64_t frame = 1; frame <= 4; ++frame) {
    unique_runtime.process_frame(image, frame, static_cast<std::int64_t>(frame * 40));
  }
  unique_tracker.on_infer = [&] {
    const auto& plan = unique_tracker.inferred_plans.back();
    unique_tracker.observation_override = std::vector<TrackerObservation>{
        TrackerObservation{plan.frame_id, plan.timestamp_ms, plan.predicted_bbox,
                           ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.04F},
                           TemplateKind::kRecent, unique_tracker.search_token + 1}};
  };
  std::fill(pixels.begin(), pixels.end(), 0);
  const auto unique_suspect = unique_runtime.process_frame(image, 5, 200);
  const auto unique_first = unique_runtime.process_frame(image, 6, 240);
  const auto unique_second = unique_runtime.process_frame(image, 7, 280);
  expect_true(unique_suspect.output.tracking_phase == TrackingPhase::kSuspected &&
                  unique_first.output.tracking_phase == TrackingPhase::kSuspected &&
                  !unique_second.plan.visual_occlusion_search &&
                  unique_second.output.tracking_phase != TrackingPhase::kSearching,
              "a distant second detection does not prove the target is lost");

  FakeTracker crosschecked_tracker;
  crosschecked_tracker.emit_recent_safe_roles = true;
  FakeDetector crosschecked_detector;
  crosschecked_detector.enabled = true;
  DetectorBatch crosschecked_batch;
  crosschecked_batch.candidates.push_back(
      DetectorCandidate{BBox{265.0F, 239.0F, 54.0F, 54.0F}, 0.80F, 2});
  crosschecked_batch.candidates.push_back(
      DetectorCandidate{BBox{275.0F, 239.0F, 54.0F, 54.0F}, 0.55F, 2});
  crosschecked_detector.blocking_batch = crosschecked_batch;
  LongTermRuntime crosschecked_runtime(config, crosschecked_tracker,
                                      crosschecked_detector, {2, 9, {}});
  std::fill(pixels.begin(), pixels.end(), 200);
  crosschecked_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  for (std::uint64_t frame = 1; frame <= 4; ++frame) {
    crosschecked_runtime.process_frame(image, frame,
                                       static_cast<std::int64_t>(frame * 40));
  }
  crosschecked_tracker.on_infer = [&] {
    const auto& plan = crosschecked_tracker.inferred_plans.back();
    crosschecked_tracker.observation_override = std::vector<TrackerObservation>{
        TrackerObservation{plan.frame_id, plan.timestamp_ms, plan.predicted_bbox,
                           ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.04F},
                           TemplateKind::kRecent, crosschecked_tracker.search_token + 1},
        TrackerObservation{plan.frame_id, plan.timestamp_ms, plan.predicted_bbox,
                           ResponseMetrics{0.90F, 0.88F, 9.0F, 11.0F, 0.04F},
                           TemplateKind::kSafe, crosschecked_tracker.search_token + 1}};
  };
  std::fill(pixels.begin(), pixels.end(), 0);
  const auto crosschecked_suspect = crosschecked_runtime.process_frame(image, 5, 200);
  const auto crosschecked_first = crosschecked_runtime.process_frame(image, 6, 240);
  expect_true(crosschecked_suspect.output.tracking_phase == TrackingPhase::kSuspected &&
                  !crosschecked_first.plan.visual_occlusion_search &&
                  crosschecked_first.output.tracking_phase != TrackingPhase::kSearching,
              "matching Recent and Safe keep an inconclusive visual hit provisional");
}

void test_visual_probe_corrob_requires_reliable_tracker_response() {
  using namespace nanotrack;
  const auto run = [](float apce, float peak_margin,
                      float detector_confidence, bool expect_corrob,
                      bool diagnostic = false, bool local_recovery = false,
                      bool expect_local = true, bool extended_reuse = false,
                      bool expanded_decoded = false,
                      bool divergent_safe_decoded = false,
                      bool weak_recent_strong_safe = false,
                      bool weak_recent_weak_safe = false,
                      bool guard_batches = false,
                      bool borderline_recent = false,
                      bool short_guard_gap = false,
                      bool expect_decoded_provisional = false,
                      bool deep_pair = false) {
    ControllerConfig config;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.reliable_psr = 6.5F;
    config.reliable_apce = 8.0F;
    config.reliable_peak_margin = 0.02F;
    config.weak_peak_margin = 0.02F;
    config.recent_visibility_height_ratio = 0.98F;
    config.recent_visibility_center_residual = 0.04F;
    config.visual_suspect_bright_ratio = 0.90F;
    config.visual_probe_tracker_diagnostic_enabled = diagnostic;
    config.visual_probe_tracker_recovery_enabled = local_recovery;
    config.suspected_tracklet_hold_enabled = extended_reuse;
    if (guard_batches) {
      config.suspected_detector_guard_enabled = true;
      config.suspected_detector_guard_required_hits = 2;
      config.detector_stale_ms = 150;
      config.suspected_tracklet_hold_enabled = true;
      config.weak_score = 0.55F;
    }
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch batch;
    // The 120-pixel visual crop maps this canvas box back to the 20x20
    // tracker observation around (40,30).
    batch.candidates.push_back(DetectorCandidate{
        expanded_decoded ? BBox{240.0F, 213.0F, 107.0F, 107.0F}
                         : BBox{267.0F, 240.0F, 53.0F, 53.0F},
        detector_confidence, 2});
    detector.blocking_batch = batch;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
    for (std::uint64_t frame = 1; frame <= 3; ++frame)
      runtime.process_frame(image, frame, static_cast<std::int64_t>(frame * 40));
    if (guard_batches) {
      DetectorBatch guard;
      guard.source_frame_id = 3;
      guard.source_timestamp_ms = 120;
      guard.purpose = DetectorRequestPurpose::kDisplayRefresh;
      guard.candidates = {{expect_decoded_provisional
                              ? BBox{36, 26, 28, 28}
                              : BBox{40, 30, 20, 20}, 0.90F, 2}};
      detector.next_batch = guard;
    }
    runtime.process_frame(image, 4, 160);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      const ResponseMetrics metrics{0.92F, 0.90F, 7.0F, apce, peak_margin};
      const bool paired_presence =
          (weak_recent_strong_safe || weak_recent_weak_safe) && plan.frame_id >= 6;
      const ResponseMetrics recent_metrics = paired_presence
          ? ResponseMetrics{deep_pair ? 0.38F : borderline_recent ? 0.48F :
                            weak_recent_weak_safe ? 0.59F : 0.61F,
                            0.60F, 6.4F, 17.0F, 0.36F} : metrics;
      const ResponseMetrics safe_metrics = paired_presence
          ? ResponseMetrics{deep_pair ? 0.52F :
                            weak_recent_weak_safe ? 0.74F : 0.89F,
                            0.88F, 7.6F, 20.0F, 0.47F} : metrics;
      const BBox shrinking{plan.predicted_bbox.x + 2.0F, plan.predicted_bbox.y,
                           plan.predicted_bbox.width, plan.predicted_bbox.height * 0.95F};
      const bool use_expanded = expanded_decoded && plan.frame_id >= 6;
      const BBox decoded = use_expanded ? BBox{30.0F, 20.0F, 40.0F, 40.0F}
                                        : shrinking;
      const BBox safe_decoded = use_expanded && divergent_safe_decoded
                                    ? BBox{110.0F, 20.0F, 40.0F, 40.0F}
                                    : decoded;
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms, shrinking,
                             recent_metrics, TemplateKind::kRecent, tracker.search_token + 1,
                             decoded},
          TrackerObservation{plan.frame_id, plan.timestamp_ms, shrinking,
                             safe_metrics, TemplateKind::kSafe, tracker.search_token + 1,
                             safe_decoded}};
    };
    if (expanded_decoded) {
      detector.blocking_batch->candidates[0].bbox =
          BBox{267.0F, 240.0F, 53.0F, 53.0F};
    }
    std::fill(pixels.begin(), pixels.end(), 0);
    if (guard_batches) {
      DetectorBatch guard;
      guard.source_frame_id = 4;
      guard.source_timestamp_ms = 160;
      guard.purpose = DetectorRequestPurpose::kDisplayRefresh;
      guard.candidates = {{expect_decoded_provisional
                              ? BBox{36, 26, 28, 28}
                              : BBox{40, 30, 20, 20}, 0.91F, 2}};
      detector.next_batch = guard;
    }
    const auto suspect = runtime.process_frame(image, 5, 200);
    expect_true(suspect.output.tracking_phase == TrackingPhase::kSuspected,
                "response dip enters SUSPECTED before the visual probe");
    if (expanded_decoded) detector.blocking_batch = batch;
    const auto probed = runtime.process_frame(image, 6,
        short_guard_gap ? 320 : 240);
    if (guard_batches) {
      expect_true(detector.blocking_calls == 0 &&
                      !probed.visual_probe_ran &&
                      !probed.visual_probe_hit &&
                      !probed.visual_raw_pair_crop_refreshed &&
                      !probed.visual_local_probe_crop &&
                      (probed.detector.request_submitted ||
                       probed.detector.batch_received ||
                       probed.guard_stream_active),
                  "guard work remains async and does not enter the visual crop path");
      return;
    }
    expect_true(probed.visual_probe_hit,
                "same-frame detector sees the tracker-sized target");
    if (expanded_decoded) {
      expect_true(probed.visual_probe_decoded_pair_corrob ==
                      !divergent_safe_decoded,
                  "decoded extent corroboration requires both tracker heads to agree");
      if (divergent_safe_decoded) {
        expect_true(!probed.visual_probe_decoded_pair_presence,
                    "divergent decoded heads cannot establish visible presence");
      }
    }
    if (expect_decoded_provisional) {
      expect_true(probed.visual_probe_decoded_pair_presence &&
                      probed.visual_probe_pair_presence &&
                      !probed.visual_probe_target_corrob &&
                      !probed.plan.visual_occlusion_search &&
                      probed.output.tracking_phase != TrackingPhase::kSearching,
                  "confirmed detector and full decoded pair suppress only visual search");
      return;
    }
    if (weak_recent_strong_safe) {
      expect_true(probed.visual_probe_hit &&
                      probed.visual_probe_pair_presence &&
                      !probed.visual_probe_target_corrob &&
                      !probed.plan.visual_occlusion_search &&
                      probed.output.tracking_phase != TrackingPhase::kSearching,
                  "detector and strong Safe on the same weak Recent target prevent false occlusion search");
      return;
    }
    if (weak_recent_weak_safe) {
      const bool supported = guard_batches && detector_confidence >= 0.80F;
      expect_true(probed.plan.suspected_detector_guard == guard_batches &&
                      probed.visual_probe_weak_pair_presence == supported &&
                      probed.visual_probe_pair_presence == supported &&
                      !probed.plan.visual_occlusion_search &&
                      !probed.output.accepted,
                  "weak pair corroboration does not decide visual search");
      return;
    }
    expect_true(probed.visual_local_probe_observations.empty() &&
                    probed.visual_local_probe_ms == 0.0F &&
                    !probed.visual_local_verified,
                "visual detection does not run an extra tracker inference");
    if (local_recovery) {
      if (!expect_local) {
        expect_true(!probed.visual_local_probe_crop &&
                        !probed.visual_local_verified &&
                        !probed.plan.visual_occlusion_search,
                    "weak current pair or detector confidence cannot queue a crop");
        const auto continued = runtime.process_frame(image, 7, 280);
        expect_true(!continued.visual_local_crop_reused,
                    "an unsupported detector crop cannot change the next tracker search");
        return;
      }
      expect_true(probed.visual_local_probe_crop &&
                      !probed.visual_local_verified &&
                      probed.visual_primary_observations.empty() &&
                      !probed.plan.visual_occlusion_search &&
                      probed.output.tracking_phase == TrackingPhase::kSuspected &&
                      !probed.output.accepted &&
                      !probed.output.trusted_for_state_update,
                  "a detector hint with a reliable current pair remains provisional");
      detector.blocking_batch.reset();
      const auto continued = runtime.process_frame(image, 7, 280);
      expect_true(continued.visual_local_crop_reused &&
                      continued.visual_local_verified &&
                      continued.output.tracking_phase == TrackingPhase::kSuspected &&
                      !continued.output.accepted,
                  "next normal tracker inference verifies a guarded detector hint");
      if (extended_reuse) {
        const auto second = runtime.process_frame(image, 8, 310);
        const auto third = runtime.process_frame(image, 9, 340);
        const auto fourth = runtime.process_frame(image, 10, 370);
        const auto expired = runtime.process_frame(image, 11, 400);
        expect_true(!second.visual_local_crop_reused &&
                        !third.visual_local_crop_reused &&
                        !fourth.visual_local_crop_reused &&
                        !expired.visual_local_crop_reused,
                    "the search hint is consumed after one frame");
      }
      return;
    }
    if (expect_corrob) {
      expect_true(probed.visual_probe_target_corrob &&
                      probed.plan.suspected_detector_guard &&
                      !probed.plan.visual_occlusion_search &&
                      probed.output.accepted &&
                      std::string(probed.output.motion_gate_reason) ==
                          "VISUAL_TARGET_REANCHOR" &&
                      probed.output.tracking_phase == TrackingPhase::kTracking,
                  "independent detector agreement restores a reliable Recent observation");
      if (expanded_decoded) {
        expect_true(probed.output.tracking_bbox.width >= 39.0F &&
                        probed.output.tracking_bbox.height >= 39.0F &&
                        tracker.committed_bbox.width >= 39.0F,
                    "paired decoded extent seeds the next tracker crop after reanchor");
      }
    } else {
      expect_true(!probed.visual_probe_target_corrob &&
                      !probed.plan.suspected_detector_guard &&
                      !probed.plan.visual_occlusion_search,
                  "degraded response distinctiveness cannot alone force visual search");
    }
  };
  run(12.0F, 0.15F, 0.8F, true, true);
  run(12.0F, 0.15F, 0.8F, true, false, false, true, false, true);
  run(12.0F, 0.15F, 0.8F, false, false, false, true, false,
      true, true);
  run(9.0F, 0.15F, 0.8F, false);
  run(12.0F, 0.04F, 0.8F, false);
  run(12.0F, 0.15F, 0.45F, false);
  run(12.0F, 0.04F, 0.8F, false, true, true);
  run(12.0F, 0.04F, 0.8F, false, true, true, true, true);
  run(7.0F, 0.04F, 0.8F, false, true, true, false);
  run(12.0F, 0.04F, 0.45F, false, true, true, false);
  run(12.0F, 0.15F, 0.8F, false, false, false, true, false,
      false, false, true);
  run(12.0F, 0.15F, 0.85F, false, false, false, true, false,
      false, false, false, true, true);
  run(12.0F, 0.15F, 0.85F, false, false, false, true, false,
      false, false, false, true, true, true, true);
  run(12.0F, 0.15F, 0.45F, false, false, false, true, false,
      false, false, false, true, true);
  run(12.0F, 0.15F, 0.85F, false, false, false, true, false,
      false, false, false, true, false);
  run(12.0F, 0.021F, 0.85F, false, false, false, true, false,
      true, false, false, false, true, false, false, true);
  run(12.0F, 0.15F, 0.90F, false, false, false, true, false,
      false, false, false, true, true, false, false, false, true);
  run(12.0F, 0.15F, 0.90F, false, false, false, true, false,
      false, false, false, true, false, false, false, false, true);
}

void test_visual_probe_tracklet_supports_off_motion_target() {
  using namespace nanotrack;
  const auto run = [](bool trial, bool duplicate = false,
                      bool weak_safe = false, bool wrong_class = false) {
    ControllerConfig config;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.reliable_psr = 6.5F;
    config.reliable_apce = 8.0F;
    config.reliable_peak_margin = 0.02F;
    config.weak_peak_margin = 0.02F;
    config.recent_visibility_height_ratio = 0.98F;
    config.recent_visibility_center_residual = 0.01F;
    config.visual_suspect_bright_ratio = 0.90F;
    config.visual_probe_tracker_recovery_enabled = true;
    config.suspected_tracklet_hold_enabled = trial;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch initialization;
    initialization.candidates.push_back({BBox{40, 30, 100, 50}, 0.9F, 2});
    detector.blocking_batch = initialization;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    runtime.initialize(image, BBox{40, 30, 100, 50}, 0, 0);
    for (std::uint64_t frame = 1; frame <= 4; ++frame)
      runtime.process_frame(image, frame, static_cast<std::int64_t>(frame * 40));
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      const BBox box{plan.predicted_bbox.x + 2.0F, plan.predicted_bbox.y,
                     plan.predicted_bbox.width, plan.predicted_bbox.height * 0.95F};
      const ResponseMetrics strong{0.92F, 0.90F, 7.0F, 12.0F, 0.15F};
      const ResponseMetrics weak{0.92F, 0.90F, 3.0F, 12.0F, 0.15F};
      tracker.observation_override = std::vector<TrackerObservation>{
          {plan.frame_id, plan.timestamp_ms, box, strong,
           TemplateKind::kRecent, tracker.search_token + 1, box},
          {plan.frame_id, plan.timestamp_ms, box, weak_safe ? weak : strong,
           TemplateKind::kSafe, tracker.search_token + 1, box}};
    };
    std::fill(pixels.begin(), pixels.end(), 0);
    const auto suspect = runtime.process_frame(image, 5, 200);
    DetectorBatch visual;
    // For a 120-pixel visual crop, this maps to about (71,30,100,50):
    // 31 px from the motion center but overlapping both tracker heads.
    visual.candidates.push_back({BBox{269, 240, 267, 133}, 0.8F,
                                 wrong_class ? 0 : 2});
    if (duplicate) visual.candidates.push_back(visual.candidates.front());
    detector.blocking_batch = visual;
    const auto probed = runtime.process_frame(image, 6, 240);
    return std::pair{suspect, probed};
  };
  const auto supported = run(true);
  const auto disabled = run(false);
  const auto duplicate = run(true, true);
  const auto weak_safe = run(true, false, true);
  const auto wrong_class = run(true, false, false, true);
  expect_true(supported.first.output.tracking_phase == TrackingPhase::kSuspected &&
                  supported.second.visual_probe_nearest_distance_px &&
                  *supported.second.visual_probe_nearest_distance_px > 30.0F &&
                  supported.second.visual_probe_tracklet_supported_hit &&
                  supported.second.visual_probe_hit &&
                  supported.second.visual_probe_nearby_candidates == 1 &&
                  !supported.second.visual_local_verified &&
                  !supported.second.visual_local_probe_crop &&
                  supported.second.output.accepted &&
                  supported.second.output.trusted_for_state_update,
              "two continuous reliable heads and one overlapping car maintain the visible target without a stale hint: " +
                  std::to_string(supported.second.visual_probe_hit) + "/" +
                  std::to_string(supported.second.visual_probe_tracklet_supported_hit) + "/" +
                  std::to_string(supported.second.visual_probe_nearby_candidates) + "/" +
                  std::to_string(supported.second.visual_local_probe_crop.has_value()) + "/" +
                  std::to_string(supported.second.output.accepted));
  for (const auto* result : {&disabled.second, &duplicate.second,
                             &weak_safe.second, &wrong_class.second}) {
    expect_true(!result->visual_probe_tracklet_supported_hit &&
                    !result->visual_probe_hit,
                "disabled, duplicate, weak-Safe, or wrong-class detector cannot use tracklet fallback");
  }
}

void test_recovery_probation_keeps_staged_head_during_suspicion() {
  using namespace nanotrack;
  for (int scenario = 0; scenario < 2; ++scenario) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.reliable_psr = 6.5F;
    config.reliable_apce = 8.0F;
    config.reliable_peak_margin = 0.02F;
    config.weak_peak_margin = 0.02F;
    config.recent_probation_frames = 2;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    NullDetectorAdapter detector;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    const BBox roi{40, 30, 20, 20};
    runtime.initialize(image, roi, 0, 0);
    for (std::uint64_t frame = 1; frame <= 4; ++frame)
      runtime.process_frame(image, frame, frame * 40);
    tracker.emit_reliable = false;
    runtime.process_frame(image, 5, 200);
    tracker.emit_reliable = true;
    runtime.process_frame(image, 6, 240);
    const auto recovered = runtime.process_frame(image, 7, 280);
    expect_true(recovered.output.reacquired && runtime.controller().has_template_probation(),
                "staged-head fixture reaches confirmed recovery probation");
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      expect_true(plan.template_run_mode == TemplateRunMode::kStagedAndRecent,
                  "pending recovery keeps the staged head active while suspected");
      const ResponseMetrics recent{.92F, .90F, 10.0F, 12.0F, .20F};
      const ResponseMetrics staged{.92F, .90F, 7.0F, 12.0F, .01F};
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms, roi, recent,
                             TemplateKind::kRecent, tracker.search_token + 1, roi},
          TrackerObservation{plan.frame_id, plan.timestamp_ms, roi, staged,
                             TemplateKind::kStaged, tracker.search_token + 1, roi}};
    };
    runtime.process_frame(image, 8, 320);
    for (std::uint64_t frame = 9; frame <= 10; ++frame) {
      const auto probed = runtime.process_frame(image, frame, frame * 40);
      expect_true(!probed.output.accepted &&
                      probed.output.tracking_phase == TrackingPhase::kSuspected &&
                      runtime.controller().has_template_probation(),
                  "a temporary staged response dip keeps recovery probation pending");
    }
    if (scenario == 0) {
      tracker.on_infer = {};
      tracker.observation_override.reset();
      bool committed = false;
      for (std::uint64_t frame = 11; frame <= 16; ++frame) {
        const auto resumed = runtime.process_frame(image, frame, frame * 40);
        committed |= std::string(resumed.output.recovery_reason) == "RECOVERY_COMMITTED";
        expect_true(resumed.output.tracking_phase != TrackingPhase::kSearching,
                    "clean staged evidence completes probation without a visual restart");
      }
      expect_true(committed && !runtime.controller().has_template_probation(),
                  "staged confirmation remains responsible for committing recovery");
    } else if (scenario == 1) {
      bool searched = false;
      for (std::uint64_t frame = 11; frame <= 40; ++frame) {
        const auto pending = runtime.process_frame(image, frame, frame * 40);
        expect_true(!pending.output.accepted,
                    "a persistently weak staged template cannot be accepted");
        if (pending.output.tracking_phase == TrackingPhase::kSearching) {
          searched = true;
          break;
        }
      }
      expect_true(searched, "ordinary uncertainty timeout still rejects failed recovery probation");
    }
  }
}

void test_edge_support_is_current_unique_and_bounded() {
  using namespace nanotrack;
  using Support = TrackerObservation::EdgeClip::Support;
  for (int scenario = 0; scenario < 6; ++scenario) {
    ControllerConfig config;
    config.suspected_detector_guard_enabled = true;
    config.detector_interval_ms = 100;
    config.detector_stale_ms = 150;
    config.suspected_detector_guard_min_confidence = 0.35F;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    const BBox box{40, 100, 20, 20};
    runtime.initialize(image, box, 0, 0);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      TrackerObservation obs{plan.frame_id, plan.timestamp_ms, box,
          {.95F, .9F, 10, 12, .2F}, TemplateKind::kRecent, tracker.search_token + 1};
      obs.decoded_bbox = box;
      if (scenario == 5 && plan.frame_id == 2) obs.bbox = {40, 40, 20, 80};
      obs.edge_clip = TrackerObservation::EdgeClip{{40, 100, 20, 25}, box, true};
      tracker.observation_override = std::vector<TrackerObservation>{obs};
    };
    runtime.process_frame(image, 1, 40);
    DetectorBatch batch;
    batch.source_frame_id = scenario == 3 ? 1 : 2;
    batch.source_timestamp_ms = batch.source_frame_id * 40;
    batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
    batch.candidates = {{box, scenario == 1 ? .30F : .90F, 2}};
    if (scenario == 2) batch.candidates.push_back({box, .92F, 2});
    // Only the second detection matches the internal size. The first
    // alone matches the clipped box, so neither can corroborate both.
    if (scenario == 5) batch.candidates.push_back({{40, 55, 20, 60}, .92F, 2});
    detector.ready = false;
    detector.next_batch = batch;
    const auto response = [&](std::uint64_t id, std::int64_t ms) {
      const auto result = runtime.process_frame(image, id, ms);
      expect_true(!result.output.reacquired && !result.suspected_detector_guard_applied,
                  "clipped evidence cannot count as reacquisition: " +
                      std::to_string(scenario) + " frame " + std::to_string(id));
      return result.observations.at(0).edge_clip.value().support;
    };
    const bool strong = scenario == 0 || scenario == 4;
    const auto initial = strong ? Support::kStrong :
        scenario == 1 ? Support::kWeak : Support::kUnknown;
    expect_true(response(2, 80) == initial, "current unique evidence only");
    if (scenario == 5) {
      // The incompatible internal size caused a loss. Normal tracker
      // confirmation can still recover without carrying the split match.
      const auto pending = runtime.process_frame(image, 3, 120);
      const auto recovered = runtime.process_frame(image, 4, 180);
      expect_true(!pending.output.accepted && recovered.output.reacquired &&
                      !recovered.suspected_detector_guard_applied &&
                      recovered.observations.at(0).edge_clip.value().support == Support::kUnknown,
                  "normal tracker recovery after conflicting detector evidence");
      continue;
    }
    if (scenario == 4) {
      batch.source_frame_id = 3;
      batch.source_timestamp_ms = 120;
      batch.candidates.clear();
      detector.next_batch = batch;
    }
    expect_true(response(3, 120) == (scenario == 0 ? Support::kStrong : Support::kUnknown),
                "fresh miss invalidates support and weak evidence cannot carry");
    expect_true(response(4, 180) == Support::kUnknown,
                "source age expires at one interval even after a matching frame");
  }
}

void test_display_refresh_counts_on_suspicion_entry() {
  using namespace nanotrack;
  struct Case {
    DetectorVocabulary vocabulary;
    int id;
    bool enabled;
    bool initially_normal;
    bool participates;
  };
  const auto legacy = DetectorVocabulary::kLegacy;
  const auto road3 = DetectorVocabulary::kRoad3;
  for (const auto scenario : {Case{legacy, 2, false, false, false},
                              Case{legacy, 2, true, false, true},
                              Case{legacy, 2, true, true, true},
                              Case{legacy, 1, true, false, false},
                              Case{road3, 1, true, false, true},
                              Case{road3, 1, true, true, true}}) {
    const bool initially_normal = scenario.initially_normal;
    ControllerConfig config;
    config.detector_vocabulary = scenario.vocabulary;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = scenario.enabled;
    config.suspected_detector_guard_required_hits = 2;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = .04F;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.detector_interval_ms = 40;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    TargetClassRuntimeConfig classes;
    classes.class_count = scenario.vocabulary == road3 ? 3 : 9;
    classes.requested_class_id = scenario.id;
    classes.match_config.detector_profile.vocabulary = scenario.vocabulary;
    LongTermRuntime runtime(config, tracker, detector, classes);
    std::vector<std::uint8_t> pixels(200*120*3,200);
    const ImageView image{pixels.data(),200,120,200*3,3};
    runtime.initialize(image,{40,30,20,20},0,0);
    for (std::uint64_t f=1;f<=4;++f) runtime.process_frame(image,f,f*40);
    tracker.on_infer = [&] {
      const auto& plan=tracker.inferred_plans.back();
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id,plan.timestamp_ms,{40,30,20,20},
              (initially_normal && plan.frame_id==5
                  ? ResponseMetrics{.92F,.90F,10.0F,12.0F,.20F}
                  : ResponseMetrics{.92F,.90F,6.0F,12.0F,.05F}),
              TemplateKind::kRecent,tracker.search_token+1}};
    };
    DetectorBatch first;
    first.source_frame_id=4;
    first.source_timestamp_ms=160;
    first.purpose=DetectorRequestPurpose::kDisplayRefresh;
    first.candidates={{{40,30,20,20},.9F,scenario.id}};
    detector.ready=false;
    detector.next_batch=first;
    const auto entry=runtime.process_frame(image,5,200);
    expect_true(entry.output.tracking_phase==(initially_normal?TrackingPhase::kTracking:TrackingPhase::kSuspected) &&
                    !entry.suspected_detector_guard_applied && entry.output.accepted==initially_normal,
                "one refresh on entry cannot rescue a suspected observation");
    expect_true(entry.guard_reused_display == scenario.participates &&
                    entry.suspected_detector_guard_hits == static_cast<int>(scenario.participates),
                "entry refresh counts for a Road3 rider and never for legacy bicycle ID 1");
    auto second=first;
    second.source_frame_id=5;
    second.source_timestamp_ms=200;
    second.purpose=DetectorRequestPurpose::kSuspectedValidation;
    detector.ready=false;
    detector.next_batch=second;
    const auto confirmed=runtime.process_frame(image,6,240);
    expect_true(confirmed.suspected_detector_guard_applied==(scenario.participates && !initially_normal) &&
                    confirmed.output.accepted==(scenario.participates && !initially_normal),
                "two fresh hits confirm on suspicion; normal-frame counts cannot carry into a new suspicion");
  }
}

void test_detector_confirmed_safe_reanchor() {
  using namespace nanotrack;
  const auto run = [](bool matching_detector, bool aligned_safe) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = true;
    config.suspected_detector_guard_required_hits = 2;
    config.suspected_tracklet_hold_enabled = true;
    config.reliable_score = 0.80F;
    config.weak_score = 0.55F;
    config.reliable_psr = 4.2F;
    config.reliable_peak_margin = 0.04F;
    config.weak_psr = 3.0F;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.detector_interval_ms = 40;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    const BBox target{40, 30, 20, 20};
    runtime.initialize(image, target, 0, 0);
    for (std::uint64_t frame = 1; frame <= 4; ++frame)
      runtime.process_frame(image, frame, frame * 40);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms, target,
                             plan.frame_id == 5
                                 ? ResponseMetrics{0.92F, 0.90F, 6.0F, 12.0F, 0.05F}
                                 : ResponseMetrics{0.72F, 0.90F, 5.5F, 13.0F, 0.10F},
                             TemplateKind::kRecent, tracker.search_token + 1}};
      if (plan.frame_id >= 6) {
        tracker.observation_override->push_back(TrackerObservation{
            plan.frame_id, plan.timestamp_ms,
            aligned_safe ? target : BBox{100, 30, 20, 20},
            ResponseMetrics{0.91F, 0.90F, 6.0F, 14.0F, 0.15F},
            TemplateKind::kSafe, tracker.search_token + 1});
      }
    };
    DetectorBatch first;
    first.source_frame_id = 4;
    first.source_timestamp_ms = 160;
    first.purpose = DetectorRequestPurpose::kDisplayRefresh;
    first.candidates = {{target, 0.90F, matching_detector ? 2 : 0}};
    detector.ready = false;
    detector.next_batch = first;
    const auto entry = runtime.process_frame(image, 5, 200);
    DetectorBatch second = first;
    second.source_frame_id = 5;
    second.source_timestamp_ms = 200;
    second.purpose = DetectorRequestPurpose::kSuspectedValidation;
    detector.ready = false;
    detector.next_batch = second;
    const auto confirmed = runtime.process_frame(image, 6, 240);
    return std::pair{entry, confirmed};
  };
  const auto [entry, confirmed] = run(true, true);
  expect_true(entry.output.tracking_phase == TrackingPhase::kSuspected &&
                  !entry.output.accepted && confirmed.output.accepted &&
                  confirmed.output.tracking_phase == TrackingPhase::kTracking &&
                  confirmed.output.selected_template == TemplateKind::kSafe &&
                  std::string(confirmed.output.motion_gate_reason) ==
                      "DETECTOR_PAIRED_SAFE_REANCHOR" &&
                  confirmed.suspected_detector_guard_applied,
              "two detector hits and aligned NanoTrack heads may accept the reliable Safe observation");
  const auto wrong_class = run(false, true).second;
  const auto split_heads = run(true, false).second;
  expect_true(!wrong_class.output.accepted &&
                  !split_heads.output.accepted,
              "wrong-class detection or spatially split Safe head cannot reanchor");
}

void test_visual_probe_preserves_pending_guard_detection() {
  using namespace nanotrack;
  for (int variant=0;variant<3;++variant) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = true;
    config.detector_interval_ms = 40;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.visual_suspect_bright_ratio = .9F;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    detector.blocking_batch = DetectorBatch{};
    LongTermRuntime runtime(config,tracker,detector,{2,9,{}});
    std::vector<std::uint8_t> pixels(200*120*3,200);
    const ImageView image{pixels.data(),200,120,200*3,3};
    runtime.initialize(image,BBox{40,30,20,20},0,0);
    for (std::uint64_t f=1;f<=4;++f) runtime.process_frame(image,f,f*40);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id,plan.timestamp_ms,BBox{40,30,20,20},
              ResponseMetrics{.92F,.90F,10.0F,12.0F,.04F},
              TemplateKind::kRecent,tracker.search_token+1}};
    };
    const auto suspect = runtime.process_frame(image,5,200);
    expect_true(suspect.output.tracking_phase == TrackingPhase::kSuspected,
                "pending-probe fixture enters suspicion with trusted bright history");
    const auto submitted = runtime.process_frame(image,6,240);
    expect_true(submitted.detector.request_submitted && !detector.ready &&
                    detector.last_request.purpose == DetectorRequestPurpose::kSuspectedValidation,
                "runtime itself submits an asynchronous guard request");
    DetectorBatch completed;
    completed.source_frame_id = detector.last_request.frame_id;
    completed.source_timestamp_ms = detector.last_request.timestamp_ms;
    completed.generation = detector.last_request.generation;
    completed.purpose = detector.last_request.purpose;
    completed.candidates = {{BBox{40,30,20,20},.9F,2}};
    std::fill(pixels.begin(),pixels.end(),0);
    if (variant==1) detector.next_batch = completed;
    if (variant==2) detector.fail_next_poll = true;
    const auto deferred = runtime.process_frame(image,7,280);
    expect_true(detector.blocking_calls == 0 &&
                    !deferred.visual_probe_ran &&
                    (!detector.ready || deferred.detector.batch_received ||
                     !detector.enabled),
                "guard work keeps detector priority without an extra visual request");
    if (variant==2) {
      expect_true(!deferred.detector.error.empty() && !detector.enabled,
                  "pending detector failure reaches normal runtime error handling");
      continue;
    }
    RuntimeFrameResult received = deferred;
    std::uint64_t next=8;
    if (variant==0) {
      expect_true(!deferred.detector.batch_received && !detector.ready,
                  "in-flight result remains pending after a deferred local probe");
      detector.next_batch = completed;
      received = runtime.process_frame(image,8,320);
      next=9;
    }
    expect_true(received.detector.batch_frame_id==6 &&
                    received.detector.batch_purpose==DetectorRequestPurpose::kSuspectedValidation &&
                    received.suspected_detector_guard_hits==1 && detector.blocking_calls==0,
                "the original guard result is consumed and contributes one confirmation");
    const auto local=runtime.process_frame(image,next,next*40);
    expect_true(detector.blocking_calls == 0 &&
                    !local.visual_probe_ran &&
                    (local.detector.batch_received || local.detector.request_submitted ||
                     local.guard_stream_active),
                "guard continues asynchronously after its prior result is consumed");
  }
}

void test_guarded_visual_miss_revocation() {
  using namespace nanotrack;
  const auto run = [](bool guard_enabled, bool paired_heads = false) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = guard_enabled;
    config.suspected_tracklet_hold_enabled = paired_heads;
    config.suspected_detector_guard_required_hits = 2;
    config.detector_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.suspicion_enter_ms = 1;
    config.uncertain_ms = 1000;
    config.local_recovery_ms = 2000;
    config.assisted_recovery_ms = 3000;
    config.visual_suspect_bright_ratio = 0.90F;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = 0.04F;
    config.response_psr_drop_ratio = 0.20F;
    config.occlusion_peak_margin_drop = 0.05F;
    config.stable_frames_for_update = 99;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    detector.complete_immediately = true;
    detector.automatic_candidates = {{BBox{40, 30, 20, 20}, 0.80F, 2}};
    DetectorBatch initial;
    initial.candidates.push_back(
        DetectorCandidate{BBox{265, 239, 54, 54}, 0.9F, 2});
    detector.blocking_batch = initial;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      const bool degraded = plan.frame_id >= 5;
      const ResponseMetrics metrics = degraded
          ? ResponseMetrics{0.92F, 0.90F, 6.0F, 12.0F, 0.05F}
          : ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F};
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms,
                             BBox{40, 30, 20, 20}, metrics,
                             TemplateKind::kRecent, tracker.search_token + 1}};
      if (paired_heads && plan.template_run_mode == TemplateRunMode::kRecentAndSafe) {
        tracker.observation_override->push_back(
            TrackerObservation{plan.frame_id, plan.timestamp_ms,
                               BBox{40, 30, 20, 20}, metrics,
                               TemplateKind::kSafe, tracker.search_token + 1});
      }
    };
    std::vector<RuntimeFrameResult> frames;
    for (int frame = 1; frame <= 7; ++frame) {
      frames.push_back(runtime.process_frame(image, frame, frame * 40));
    }
    detector.automatic_candidates.clear();
    detector.blocking_batch = DetectorBatch{};
    std::fill(pixels.begin(), pixels.end(), 0);
    for (int frame = 8; frame <= 16; ++frame) {
      frames.push_back(runtime.process_frame(image, frame, frame * 40));
      if (frames.back().output.tracking_phase == TrackingPhase::kSearching) break;
    }
    return frames;
  };
  const auto guarded = run(true);
  expect_true(std::any_of(guarded.begin(), guarded.end(),
                  [](const RuntimeFrameResult& frame) {
                    return frame.suspected_detector_guard_applied;
                  }), "test fixture must first corroborate a visible NanoTrack target");
  expect_true(std::none_of(guarded.begin(), guarded.end(),
                  [](const RuntimeFrameResult& frame) {
                    return frame.visual_probe_ran;
                  }),
              "guarded suspicion does not submit a competing visual request");
  const auto paired = run(true, true);
  expect_true(std::none_of(paired.begin(), paired.end(),
                  [](const RuntimeFrameResult& frame) {
                    return frame.output.tracking_phase == TrackingPhase::kSearching;
                  }),
              "detector guard misses cannot veto two strong continuous tracker heads: last_phase=" +
                  std::to_string(static_cast<int>(paired.back().output.tracking_phase)) +
                  " last_visual=" +
                  std::to_string(paired.back().plan.visual_occlusion_search));
  const auto unguarded = run(false);
  expect_true(std::none_of(unguarded.begin(), unguarded.end(),
                  [](const RuntimeFrameResult& frame) {
                    return frame.plan.visual_occlusion_search;
                  }),
              "visual misses alone cannot force an unprotected track to search");
}

void test_lower_band_visibility_veto() {
  using namespace nanotrack;
  const auto run = [](float final_psr) {
    ControllerConfig config;
    config.lower_band_visibility_veto = true;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    detector.enabled = true;
    DetectorBatch initial_batch;
    initial_batch.candidates.push_back(
        DetectorCandidate{BBox{40.0F, 30.0F, 20.0F, 20.0F}, 0.9F, 2});
    detector.blocking_batch = initial_batch;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    std::vector<std::uint8_t> pixels(200 * 120 * 3, 200);
    const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
    runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
    for (std::uint64_t frame = 1; frame <= 4; ++frame) {
      runtime.process_frame(image, frame, static_cast<std::int64_t>(frame * 40));
    }
    tracker.observation_override = std::vector<TrackerObservation>{
        TrackerObservation{5, 200, BBox{40, 30, 20, 20},
                           ResponseMetrics{0.92F, 0.90F, final_psr, 12.0F, 0.20F},
                           TemplateKind::kRecent, 5}};
    std::fill(pixels.begin(), pixels.end(), 0);
    return runtime.process_frame(image, 5, 200, true);
  };
  const auto blocked = run(10.0F);
  expect_true(!blocked.plan.visual_occlusion_search &&
                  blocked.output.tracking_phase != TrackingPhase::kSearching,
              "a lower bridge band plus brightness loss does not alone reject the current-frame observation: " +
                  std::to_string(blocked.plan.visual_occlusion_search) + "/" +
                  std::to_string(static_cast<int>(blocked.output.tracking_phase)) + "/" +
                  std::to_string(blocked.output.observation_present) + "/" +
                  std::to_string(static_cast<int>(blocked.output.control_source)) + "/" +
                  std::to_string(blocked.target_class.target_class_id.value_or(-1)));
  const auto supported = run(10.5F);
  expect_true(!supported.plan.visual_occlusion_search && supported.output.accepted,
              "improved PSR prevents a scene line from forcing SEARCHING");
}

void test_delayed_display_guard_on_moving_target(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](bool broken_trace, bool missing_trace, bool wrong_class) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = true;
    config.suspected_detector_guard_required_hits = 2;
    config.stable_frames_for_update = 99;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = 0.04F;
    config.response_psr_drop_ratio = 0.20F;
    config.occlusion_peak_margin_drop = 0.05F;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    const auto box = [](std::uint64_t f) {
      return BBox{40.0F + 4.0F * static_cast<float>(f), 30, 20, 20};
    };
    runtime.initialize(image, box(0), 0, 0);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      auto observed = box(plan.frame_id);
      if (broken_trace && plan.frame_id == 7) observed.x = 130.0F;
      const ResponseMetrics metrics = plan.frame_id >= 5
          ? ResponseMetrics{0.92F, 0.90F, 6.0F, 12.0F, 0.05F}
          : ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F};
      tracker.observation_override = std::vector<TrackerObservation>{
          {plan.frame_id, plan.timestamp_ms, observed, metrics,
           TemplateKind::kRecent, tracker.search_token + 1}};
      if (missing_trace && plan.frame_id == 7) tracker.observation_override->clear();
    };
    RuntimeFrameResult last;
    for (std::uint64_t f = 1; f <= 9; ++f) {
      // Two distinct periodic detections finish three frames after capture.
      // Each is correct on its source frame; total motion exceeds the old
      // current-frame overlap gate, but adjacent observations remain coherent.
      detector.ready = false;
      if (f == 8 || f == 9) {
        DetectorBatch batch;
        batch.source_frame_id = f - 3;
        batch.source_timestamp_ms = (f - 3) * 40;
        batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
        batch.candidates = {{box(f - 3), 0.80F, wrong_class ? 0 : 2}};
        detector.next_batch = batch;
      }
      last = runtime.process_frame(image, f, f * 40);
    }
    return last;
  };
  const auto moving = run(false, false, false);
  if (!moving.suspected_detector_guard_applied) {
    std::cerr << "delayed guard fixture: " << make_tracking_log_row(moving).note
              << " phase=" << to_string(moving.output.tracking_phase)
              << " quality=" << to_string(moving.output.quality) << '\n';
  }
  expect_true(moving.suspected_detector_guard_hits == 2 &&
                  moving.suspected_detector_guard_applied && moving.output.accepted,
              "fresh display detections corroborate a continuous moving tracker trace");
  for (const auto rejected : {run(true, false, false), run(false, true, false),
                              run(false, false, true)}) {
    expect_true(!rejected.suspected_detector_guard_applied,
                "jumped, missing or wrong-class evidence cannot bridge a delayed guard");
  }
}

void test_vehicle_shrink_detector_evidence(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  enum class Case { kFresh, kDisabled, kRider, kDuplicateSource, kWeakDetector,
                    kNoRaw, kRawMismatch, kAmbiguous, kWrongClass, kDetectorError };
  for (auto test : {Case::kFresh, Case::kDisabled, Case::kRider, Case::kDuplicateSource,
                    Case::kWeakDetector, Case::kNoRaw, Case::kRawMismatch, Case::kAmbiguous,
                    Case::kWrongClass, Case::kDetectorError}) {
    const auto label = " case=" + std::to_string(static_cast<int>(test));
    ControllerConfig cfg;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.motion_search_enabled = true;
    cfg.road3_vehicle_occlusion_guard = cfg.road3_vehicle_high_score_guard = true;
    cfg.road3_vehicle_shrink_continuity = test != Case::kDisabled;
    cfg.reliable_psr = 5.F;
    cfg.reliable_peak_margin = .04F;
    cfg.suspected_detector_guard_enabled = true;
    cfg.suspected_detector_guard_required_hits = 2;
    cfg.recognized_suspect_min_failed_metrics = 1;
    cfg.stable_frames_for_update = 50;
    cfg.detector_stale_ms = 40;
    cfg.uncertain_ms = 80;
    const int target = test == Case::kRider ? 1 : 2;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(cfg, tracker, detector, {target, 3, {}});
    const BBox box{40, 30, 20, 20};
    runtime.initialize(image, box, 0, 0);
    const int warm = cfg.occlusion_reference_window;
    int step = 0;
    tracker.on_infer = [&] {
      const auto& p = tracker.inferred_plans.back();
      const ResponseMetrics clean{.9999F, .94F, 10.F, 20.F, .50F};
      const ResponseMetrics weak{step == 1 ? .92F : .30F, step == 1 ? .9F : .25F, 6.F, 20.F, .05F};
      TrackerObservation obs{p.frame_id, p.timestamp_ms, box, step <= 0 ? clean : weak,
                             TemplateKind::kRecent, tracker.search_token + 1};
      if (step > 0 && !(test == Case::kNoRaw && step == 2)) {
        // The detector overlaps the bounded box in both cases. Only the
        // decoded box distinguishes exactly 0.55 from just below the floor.
        float width = step == 1 ? 16.F : 11.F;
        if (test == Case::kRawMismatch && step == 2) width = 10.9F;
        obs.decoded_bbox = BBox{50 - width / 2, 31.5F, width, 17};
      }
      tracker.observation_override = std::vector<TrackerObservation>{obs};
    };
    for (int id = 1; id <= warm; ++id)
      expect_true(runtime.process_frame(image, id, id * 40).output.accepted, "warm shrink guard");
    const auto frame = [&](int index, bool submit) {
      step = index;
      const int id = warm + step;
      detector.ready = false;
      if (submit) {
        DetectorBatch batch;
        batch.source_frame_id = id - (step == 2 && test == Case::kDuplicateSource);
        batch.source_timestamp_ms = batch.source_frame_id * 40;
        batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
        const float confidence = step == 2 && test == Case::kWeakDetector ? .749F : .75F;
        batch.candidates = {{{40, 31.5F, 20, 17}, confidence,
                             step == 3 && test == Case::kWrongClass ? 1 : target}};
        if (step == 3 && test == Case::kAmbiguous)
          batch.candidates.push_back({{42, 31.5F, 20, 17}, .90F, target});
        detector.next_batch = batch;
      }
      return runtime.process_frame(image, id, id * 40);
    };
    const auto first = frame(1, true);
    expect_true(first.output.tracking_phase == TrackingPhase::kSuspected &&
                    first.suspected_detector_guard_hits == 1 && !first.plan.vehicle_shrink_supported,
                "one detector hit cannot carry a shrinking vehicle" + label);
    const auto second = frame(2, true);
    const bool confirmed = test == Case::kFresh || test == Case::kWrongClass ||
                           test == Case::kAmbiguous || test == Case::kDetectorError;
    expect_true(second.plan.vehicle_shrink_supported == confirmed,
                "require independent strong vehicle confirmation aligned to the decoded box" + label);
    if (!confirmed) continue;
    detector.fail_next_poll = test == Case::kDetectorError;
    const auto third = frame(3, test == Case::kAmbiguous || test == Case::kWrongClass);
    const auto& out = third.output;
    expect_true(!out.accepted && !out.trusted_for_state_update && !out.motion_update_valid &&
                    !out.template_transition && tracker.stage_calls == 0,
                "a corroborated low score cannot update the tracker" + label);
    if (test == Case::kFresh) {
      expect_true(third.plan.vehicle_shrink_supported && !third.guard_batch_received &&
                      out.tracking_phase == TrackingPhase::kSuspected && !out.control_valid &&
                      std::string(out.motion_gate_reason) == "VEHICLE_SHRINK_PROBE",
                  "fresh evidence supports only a provisional crop on a low-score frame");
      const auto expired = frame(4, false);
      expect_true(!expired.plan.vehicle_shrink_supported &&
                      expired.output.tracking_phase == TrackingPhase::kSearching,
                  "the latest confirmation cannot be reused past its source deadline");
    } else {
      expect_true(!third.plan.vehicle_shrink_supported,
                  "a detector error, wrong class or ambiguity blocks prior support" + label);
    }
  }
}

void test_vehicle_trial_discard(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  enum class Case { Keep, AbortFailed, Ambiguous, DetectorError };
  for (auto test : {Case::Keep, Case::AbortFailed, Case::Ambiguous, Case::DetectorError}) {
    ControllerConfig cfg;
    cfg.detector_target_mode = DetectorTargetMode::kFullObject;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.road3_vehicle_weak_template_guard = cfg.road3_vehicle_resume_fit = true;
    cfg.motion_search_enabled = cfg.recovery_requires_detector_support = true;
    cfg.suspected_detector_guard_enabled = true;
    cfg.recent_probation_frames = 3;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = detector.complete_immediately = true;
    const BBox box{40,30,20,20};
    detector.automatic_candidates = {{box,.45F,2}};
    tracker.emit_recent_safe_roles = true;
    tracker.reliable_bbox = box;
    tracker.emit_reliable = false;
    LongTermRuntime runtime(cfg,tracker,detector,{2,3,{}});
    runtime.initialize(image,box,0,0);
    const auto step = [&](int i) { return runtime.process_frame(image,i,i*40); };
    step(1);
    step(2);
    tracker.emit_reliable = true;
    step(3);
    auto stage = step(4);
    expect_true(stage.output.reacquired && stage.output.template_probation_active,
                "a supported vehicle starts a physical trial slot");
    tracker.reject_abort = test == Case::AbortFailed;
    RuntimeFrameResult last;
    for (int i=5; i<=7; ++i) {
      const ResponseMetrics scores{.96F,.9F,10.F,12.F,.2F};
      const auto id = static_cast<std::uint64_t>(i);
      tracker.observation_override = std::vector<TrackerObservation>{
          {id,i*40,box,scores,TemplateKind::kRecent,id},
          {id,i*40,{40,26,20,20},scores,TemplateKind::kStaged,id}};
      if (i == 6 && test == Case::Ambiguous) {
        DetectorBatch batch{5,200,{{box,.90F,2},{box,.85F,2}}};
        batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
        detector.next_batch = batch;
      }
      if (i == 6 && test == Case::DetectorError) detector.fail_next_poll = true;
      last = step(i);
      if (i == 6)
        expect_true(last.plan.vehicle_trial_veto ==
                        (test == Case::Ambiguous || test == Case::DetectorError),
                    "actual guard ambiguity or detector failure vetoes position retention");
    }
    const bool keep = test == Case::Keep;
    expect_true(last.recovery_state_restored == !keep && last.output.accepted == keep &&
                last.output.template_action == TemplateAction::kRollbackRecent &&
                !last.output.template_probation_active && !tracker.pending_template_id &&
                tracker.last_abort_id == tracker.last_prepare_id && tracker.rollback_calls == 1 &&
                tracker.recent_commit_calls == 0 && tracker.recent_template_generation == 0,
                "only successful discard with clean Recent evidence can retain tracking");
  }
}

nanotrack::RuntimeFrameResult vehicle_frame(int id, bool observed, nanotrack::BBox box) {
  using namespace nanotrack;
  RuntimeFrameResult r;
  r.plan.frame_id = id;
  r.plan.timestamp_ms = id * 33;
  auto& out = r.output;
  out.tracking_bbox = out.display_bbox = out.control_bbox = out.bbox = box;
  out.control_valid = true;
  out.observation_present = out.observation_valid = out.accepted = observed;
  out.motion_control_authorized = out.motion_prediction_confident = !observed;
  out.control_source = observed ? ControlSource::kObservation : ControlSource::kMotionSearch;
  out.tracking_phase = observed ? TrackingPhase::kTracking : TrackingPhase::kSearching;
  out.state_change_reason = observed ? "NONE" : "VEHICLE_PREDICTION_TAKEOVER";
  r.vehicle_shrink_blended = !observed;
  return r;
}

void test_vehicle_follow_return() {
  using namespace nanotrack;
  const BBox initial{100,100,200,100}, observed{130,100,200,100};
  const auto recover = [&](bool enabled, int wait, bool weak, bool ambiguous) {
    ControllerConfig cfg;
    cfg.road3_vehicle_follow = enabled;
    VehicleResumeFit resume;
    const auto publish = [&](RuntimeFrameResult& r) { resume.apply(r, {1280,720}, cfg); };
    auto last = vehicle_frame(1, true, initial);
    auto coast = vehicle_frame(2, false, {70,100,200,100});
    publish(last);
    publish(coast);
    for (int id=3; id<3+wait; ++id) {
      auto r = vehicle_frame(id, false, observed);
      auto& o = r.output;
      o.control_valid = o.motion_control_authorized = o.motion_prediction_confident = false;
      o.control_source = ControlSource::kNone;
      o.state_change_reason = "VEHICLE_AWAITING_OBSERVATION";
      r.plan.detector_same_class_ambiguous = ambiguous && id == 4;
      publish(r);
      expect_true(!o.accepted && !o.control_valid && !r.vehicle_control_eased &&
                  same_bbox(o.control_bbox, observed), "waiting never grants or fabricates control");
    }
    float first = 0, previous = initial.x;
    for (int i=0; i<=7; ++i) {
      auto r = vehicle_frame(3+wait+i, true, observed);
      r.output.quality = weak ? QualityLevel::kWeak : QualityLevel::kReliable;
      publish(r);
      const float x = r.output.control_bbox.x;
      if (i == 0) first = x;
      expect_true(same_bbox(r.output.tracking_bbox, observed) && x >= previous && x <= observed.x &&
                  (i == 0 || x-previous <= 15), "control catches up without overshooting the measurement");
      previous = x;
    }
    expect_true(previous == observed.x, "control converges by the end of the transition");
    return first;
  };
  const float old = recover(false, 0, false, false);
  const float fast = recover(true, 0, false, false);
  expect_true(fast > old && fast < initial.x + 15 && recover(true, 0, true, false) == old,
              "only reliable returns reduce lag, keeping the first step bounded");
  expect_true(recover(true, 9, false, false) == fast,
              "short wait preserves the last authorized command, not the tentative center");
  expect_true(recover(true, 11, false, false) == observed.x &&
              recover(true, 9, false, true) == observed.x,
              "a stale wait or identity ambiguity invalidates the transition history");
}

void test_vehicle_turn_outline() {
  using namespace nanotrack;
  const BBox patch{100,110,120,80}, whole{85,100,150,100};
  const auto frame = [&](int id) {
    auto r = vehicle_frame(id, true, patch);
    r.output.quality = QualityLevel::kReliable;
    r.output.selected_template = TemplateKind::kRecent;
    TrackerObservation obs{};
    obs.template_kind = TemplateKind::kRecent;
    obs.decoded_bbox = patch;
    r.observations.push_back(obs);
    return r;
  };
  enum class Case { Fresh, Disabled, NoGrowth, Duplicate, Future, Unrelated,
                    Ambiguous, Weak, Missing, Error, Clipped };
  for (auto test : {Case::Fresh, Case::Disabled, Case::NoGrowth, Case::Duplicate,
                    Case::Future, Case::Unrelated, Case::Ambiguous, Case::Weak,
                    Case::Missing, Case::Error, Case::Clipped}) {
    const auto label = " case=" + std::to_string(static_cast<int>(test));
    ControllerConfig cfg;
    cfg.road3_vehicle_follow = test != Case::Disabled;
    cfg.detector_stale_ms = 66;
    VehicleResumeFit resume;
    const auto publish = [&](RuntimeFrameResult& r) { resume.apply(r, {640,480}, cfg); };
    auto warm = frame(1);
    publish(warm);
    auto a = frame(2);
    a.full_object_crop_applied = test != Case::NoGrowth;
    a.full_object_crop_inference = a.observations.front().decoded_bbox = whole;
    a.guard_batch_received = true;
    a.vehicle_refresh = RuntimeFrameResult::OutlineSample{whole,33};
    publish(a);
    expect_true(!a.vehicle_turn_fitted, "one refresh cannot establish a turn" + label);
    auto b = frame(3);
    b.guard_batch_received = true;
    b.vehicle_refresh = RuntimeFrameResult::OutlineSample{{82,100,150,100},66};
    if (test == Case::Duplicate) b.vehicle_refresh->source_ms = 33;
    if (test == Case::Future) b.vehicle_refresh->source_ms = 100;
    if (test == Case::Unrelated) b.vehicle_refresh->box.x = 255;
    if (test == Case::Ambiguous) b.guard_matching_candidates = 2;
    if (test == Case::Weak) b.output.quality = QualityLevel::kWeak;
    if (test == Case::Missing) b.vehicle_refresh.reset();
    if (test == Case::Error) b.detector.error = "failed";
    if (test == Case::Clipped) b.vehicle_refresh->box.y = 0;
    publish(b);
    expect_true(b.vehicle_turn_fitted == (test == Case::Fresh),
                "turn projection requires two fresh, consistent, independent envelopes" + label);
    if (test != Case::Fresh) continue;
    const auto cx = [](const BBox& box) { return box.x + box.width * .5F; };
    expect_true(b.vehicle_outline_fitted && b.vehicle_control_eased &&
                cx(b.output.display_bbox) < cx(b.vehicle_refresh->box) &&
                cx(b.output.tracking_bbox) < cx(patch) && cx(b.output.control_bbox) == cx(patch) &&
                b.output.accepted && b.output.control_valid && !b.output.motion_control_authorized,
                "source-time projection moves the vehicle silhouette without steering control");
    auto snapshot = resume;
    auto fresh = frame(4);
    auto stale = frame(5);
    publish(fresh);
    publish(stale);
    expect_true(fresh.vehicle_turn_fitted && !stale.vehicle_turn_fitted,
                "a turn estimate expires from detection time, not delivery or reuse time");
    expect_true(!b.vehicle_center_adjusted && fresh.vehicle_center_adjusted &&
                fresh.output.control_valid && fresh.output.control_source == ControlSource::kObservation &&
                cx(fresh.output.control_bbox) < cx(patch) &&
                cx(fresh.output.control_bbox) > cx(fresh.output.tracking_bbox) &&
                !stale.vehicle_center_adjusted && cx(stale.output.control_bbox) == cx(patch),
                "only sustained, verified turns correct the patch center and stale input releases it");
    auto interrupted = snapshot;
    auto weak = frame(4);
    weak.output.quality = QualityLevel::kWeak;
    interrupted.apply(weak, {640,480}, cfg);
    expect_true(!weak.vehicle_center_adjusted && !weak.vehicle_turn_fitted,
                "a weak observation cannot start a center correction");
    auto lost = vehicle_frame(6, false, patch);
    resume.apply(lost, {640,480}, cfg);
    expect_true(!lost.vehicle_center_adjusted && same_bbox(lost.output.control_bbox, patch),
                "a new prediction must not inherit outline steering");
    auto miss = frame(4);
    miss.guard_batch_received = true;
    auto retry = frame(5);
    retry.guard_batch_received = true;
    retry.vehicle_refresh = RuntimeFrameResult::OutlineSample{whole,132};
    snapshot.apply(miss, {640,480}, cfg);
    snapshot.apply(retry, {640,480}, cfg);
    expect_true(!miss.vehicle_turn_fitted && !retry.vehicle_turn_fitted,
                "an empty batch invalidates history until two new updates agree");
  }
}

void test_vehicle_scale_transition() {
  using namespace nanotrack;
  const BBox coast{100, 100, 200, 100};
  const BBox seen{100, 110, 120, 80};
  const auto frame = vehicle_frame;
  VehicleScaleTransition transition;
  // Same observed/predicted/observed ordering as a long takeover. The
  // previous provisional rectangle can be close to the measured car even
  // when the actual last host-available command was far away.
  for (int variant = 0; variant < 7; ++variant) {
    VehicleResumeFit resume;
    ControllerConfig cfg;
    cfg.motion_search_confidence_ms = variant == 1 ? 100 : 2500;
    const auto publish = [&](RuntimeFrameResult& r) { resume.apply(r, {640,480}, cfg); };
    auto initial = frame(1, true, coast);
    publish(initial);
    for (int id=2; id<=67; ++id) {
      auto r = frame(id, false, coast);
      r.output.tracking_bbox.x += 50;
      if (id == 65) {
        if (variant == 2) r.output.state_change_reason = "OBSERVATION_LOST";
        if (variant == 3) r.output.control_valid = false;
        if (variant == 4) continue;
      }
      publish(r);
      expect_true(!r.vehicle_resume_eased && !r.vehicle_control_eased && !r.output.accepted &&
                  same_bbox(r.output.control_bbox, coast), "coast must not move or authorize control");
    }
    auto first = frame(68, true, {154,100,200,100});
    if (variant == 5) first.output.reacquired = true;
    if (variant == 6) first.output.template_transition = TemplateTransitionRequest{};
    publish(first);
    expect_true(first.vehicle_resume_eased == (variant == 0) &&
                first.output.tracking_bbox.x == 154 && first.output.display_bbox.x == 154,
                "only a continuous takeover may ease a verified return");
    if (variant != 0) continue;
    expect_true(first.output.control_bbox.x > 100 && first.output.control_bbox.x <= 123 &&
                first.vehicle_control_eased, "retain the last available center with bounded lag");
    float last = first.output.control_bbox.x;
    for (int id=69; id<=76; ++id) {
      auto r = frame(id, true, {154,100,200,100});
      publish(r);
      expect_true(r.output.control_bbox.x >= last && r.output.control_bbox.x <= last + 10,
                  "bounded monotone recovery without a release spike");
      last = r.output.control_bbox.x;
    }
    expect_true(last == 154, "resumed center reaches the target");
  }
  for (int variant = 0; variant < 6; ++variant) {
    VehicleResumeFit resume;
    ControllerConfig cfg;
    auto initial = frame(1, true, seen);
    resume.apply(initial,{640,480},cfg);
    auto r = frame(2, true, seen);
    r.output.quality = QualityLevel::kReliable;
    r.output.selected_template = TemplateKind::kRecent;
    const BBox measured{79,90,149,100};
    TrackerObservation obs;
    obs.template_kind = TemplateKind::kRecent;
    obs.decoded_bbox = measured;
    obs.appearance_unconfirmed = variant == 1;
    r.observations.push_back(obs);
    r.full_object_crop_applied = true;
    r.full_object_crop_inference = variant == 2 ? BBox{10,10,100,100} : measured;
    if (variant == 3) r.plan.detector_same_class_ambiguous = true;
    if (variant == 4) r.detector.error = "failed";
    if (variant == 5) r.guard_matching_candidates = 2;
    resume.apply(r,{640,480},cfg);
    expect_true(r.vehicle_outline_fitted == (variant == 0) &&
                (variant || (r.output.tracking_bbox.width > seen.width &&
                    r.output.display_bbox.width > seen.width)) &&
                std::abs(r.output.control_bbox.x + .5F*r.output.control_bbox.width - 160.F) < .001F,
                "only confirmed extent may expand a patch without steering the center");
  }
  const auto apply = [&](RuntimeFrameResult& result) { transition.apply(result, {640, 480}, 200); };
  auto prediction = frame(1, false, coast);
  prediction.output.tracking_bbox = seen;
  apply(prediction);
  expect_true(same_bbox(prediction.output.control_bbox, coast), "coast stays independent");
  float last = 200.F;
  for (int id = 2; id <= 8; ++id) {
    auto r = frame(id, true, seen);
    apply(r);
    const auto& b = r.output.control_bbox;
    const float x = b.x + .5F * b.width;
    expect_true(x >= 159.99F && x <= last && last - x <= 8.81F &&
                    same_bbox(r.output.display_bbox, seen) && r.output.control_valid &&
                    r.output.control_source == ControlSource::kObservation,
                "accepted control settles monotonically without changing display or source");
    if (id == 2) expect_true(r.vehicle_control_eased && !r.vehicle_tracking_eased &&
                           b.width > seen.width, "only the separated control needs to catch up");
    if (id == 8) expect_true(same_bbox(b, seen), "no permanent lag");
    last = x;
  }
  VehicleScaleTransition fast;
  {
    VehicleScaleTransition tight;
    auto previous = frame(1, false, coast);
    previous.output.tracking_bbox = seen;
    tight.apply(previous, {640, 480}, 200, true);
    auto restored = frame(2, true, seen);
    tight.apply(restored, {640, 480}, 200, true);
    expect_true(same_bbox(restored.output.control_bbox, seen) &&
                    same_bbox(previous.output.control_bbox, coast),
                "do not jump back to the coast when the interface already reached the car");
    auto growth = frame(3, true, BBox{140, 110, 120, 80});
    growth.output.tracking_bbox = BBox{143, 112, 114, 76};
    growth.full_object_crop_applied = true;
    tight.apply(growth, {640, 480}, 200, true);
    expect_true(growth.vehicle_control_eased && growth.output.control_bbox.width == 114 &&
                    growth.output.control_bbox.height == 76 &&
                    growth.output.control_bbox.x + 57 < 200,
                "smooth the control center without pulsing the calibrated interface extent");
  }
  for (int variant = 0; variant < 9; ++variant) {
    VehicleScaleTransition tight;
    const BBox collapsed{97, 104, 56, 38};
    const BBox prior{100, 100, 50, 50};
    auto warm = frame(0, true, prior);
    tight.apply(warm, {640, 480}, 200, true);
    auto r = frame(1, true, collapsed);
    auto& out = r.output;
    out.motion_input_frozen = true;
    out.motion_gate_reason = "FROZEN_RESPONSE_DEGRADED";
    out.selected_template = TemplateKind::kRecent;
    r.plan.motion_velocity_age_ms = 34;
    r.plan.motion_velocity_y = 30;
    r.plan.motion_predicted_bbox = prior;
    TrackerObservation obs{};
    obs.template_kind = TemplateKind::kRecent;
    obs.decoded_bbox = collapsed;
    r.observations.push_back(obs);
    switch (variant) {
      case 2: r.plan.motion_velocity_y = 0; break;
      case 3: out.motion_freeze_age_ms = 101; break;
      case 4: r.plan.detector_same_class_ambiguous = true; break;
      case 5: r.plan.camera_motion_applied = true; break;
      case 6: r.observations.front().decoded_bbox->width = 40; break;
      case 7: r.plan.motion_velocity_age_ms = 151; break;
      case 8: out.template_transition.emplace(); break;
    }
    tight.apply(r, {640, 480}, 200, variant != 1);
    expect_true(r.vehicle_tight_output == (variant == 0) &&
                    same_bbox(out.tracking_bbox, out.display_bbox) &&
                    same_bbox(out.control_bbox, collapsed) && out.accepted && out.control_valid &&
                    (variant == 0 ? out.tracking_bbox.height == prior.height &&
                                        out.tracking_bbox.width <= prior.width &&
                                        out.tracking_bbox.y == collapsed.y
                                  : same_bbox(out.tracking_bbox, collapsed)),
                "repair only a short, directional collapse without changing control authorization");
    if (variant == 0) {
      auto next = r;
      next.vehicle_tight_output = false;
      next.output.tracking_bbox = collapsed;
      next.plan.frame_id = 2;
      next.plan.timestamp_ms = 66;
      next.plan.motion_velocity_age_ms = 235;
      next.output.motion_freeze_age_ms = 33;
      auto reverse = next;
      reverse.plan.motion_velocity_y = -30;
      auto snapshot = tight;
      snapshot.apply(reverse, {640, 480}, 200, true);
      tight.apply(next, {640, 480}, 200, true);
      expect_true(next.vehicle_tight_output && !reverse.vehicle_tight_output,
                  "an older velocity can only sustain the same live direction");
    }
  }
  for (int i = 0; i < 20; ++i) {
    const BBox moving{50.F + i * 15.F, 100, 100, 100};
    auto r = frame(i + 1, true, moving);
    r.full_object_crop_applied = (i / 3) % 2 != 0;
    fast.apply(r, {640, 480}, 200);
    expect_true(std::abs(r.output.tracking_bbox.x - moving.x) <= 40.001F &&
                    std::abs(r.output.control_bbox.x - moving.x) <= 40.001F &&
                    same_bbox(r.output.display_bbox, moving),
                "repeated crop switches cannot accumulate unlimited center lag");
    if (i == 19) expect_true(r.vehicle_control_eased, "exercise repeated transitions");
  }
  auto large = frame(9, true, coast);
  large.full_object_crop_applied = true;
  apply(large);
  expect_true(large.vehicle_control_eased && large.vehicle_tracking_eased &&
                  same_bbox(large.output.control_bbox, large.output.tracking_bbox) &&
                  large.output.tracking_bbox.width < 140.F, "limit entry into a larger crop");
  auto back = frame(10, true, seen);
  apply(back);
  auto settled = frame(11, true, seen);
  apply(settled);
  expect_true(back.vehicle_control_eased &&
                  same_bbox(settled.output.control_bbox, seen), "exit respects the smaller step then settles");
  for (int i = 0; i < 9; ++i) {
    transition = {};
    auto prev = frame(1, false, coast);
    apply(prev);
    auto r = frame(2, true, seen);
    switch (i) {
      case 0: r.output.control_valid = false; break;
      case 1: r.output.reacquired = true; break;
      case 2: r.recovery_state_restored = true; break;
      case 3: r.plan.frame_id = 3; break;
      case 4: r.plan.timestamp_ms = 33; break;
      case 5: r.plan.timestamp_ms = 234; break;
      case 6: r.camera_visible_extent_applied = true; break;
      case 7: r.output.tracking_bbox.x = 0; break;
      case 8: r.output.template_transition.emplace(); break;
    }
    apply(r);
    expect_true(!r.vehicle_control_eased && !r.vehicle_tracking_eased &&
                    same_bbox(r.output.control_bbox, seen) && r.output.control_valid == (i != 0),
                "no easing through invalid control, recovery, gaps, edge or template changes");
  }
}

void test_vehicle_scale_inference_crops(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  enum class Case { kFresh, kReuseSafe, kDuplicateFrame, kDuplicateTime, kSourceGap,
                    kDelayed, kWeakFirst, kWeakSecond, kAmbiguous, kRevoke, kMissingTracker,
                    kUnrelated, kGrowing, kWeakGrowing, kBlend, kBlendOff, kFit, kCenteredFit,
                    kPortrait, kShortWidth, kShortHeight, kBelowCap, kCadence, kLate, kExpired,
                    kFaster, kFasterOff, kTooSoon,
                    kRefresh, kRefreshOff, kRefreshWeak, kRefreshAmbiguous, kRefreshWrongSource,
                    kRefreshWrongPurpose, kRefreshStale };
  const auto run = [&](bool smaller, Case test) {
    const std::string label = std::string(smaller ? " smaller" : " larger") +
                              " case=" + std::to_string(static_cast<int>(test));
    ControllerConfig cfg;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.road3_vehicle_occlusion_guard = cfg.road3_vehicle_high_score_guard = true;
    cfg.road3_vehicle_shrink_continuity = true;
    cfg.road3_vehicle_follow = test == Case::kFresh || test == Case::kWeakSecond ||
                               test == Case::kAmbiguous || test == Case::kDelayed;
    cfg.motion_search_enabled = cfg.suspected_detector_guard_enabled = true;
    cfg.suspected_detector_guard_required_hits = 2;
    cfg.recognized_suspect_min_failed_metrics = 1;
    cfg.stable_frames_for_update = 50;
    cfg.reliable_psr = 5.F;
    cfg.reliable_peak_margin = .04F;
    const bool growing = test == Case::kGrowing || test == Case::kWeakGrowing;
    const bool fitting = test == Case::kFit || test == Case::kCenteredFit;
    const bool coast = test == Case::kBlend || test == Case::kBlendOff || fitting;
    const bool refresh = test >= Case::kRefresh;
    const bool cadence = test == Case::kFaster || test == Case::kFasterOff || test == Case::kTooSoon;
    if (cadence) {
      cfg.adaptive_display_enabled = cfg.display_detector_refresh_enabled = true;
      cfg.display_detector_initial_interval_ms = cfg.display_detector_max_interval_ms = 10000;
      cfg.detector_interval_ms = test == Case::kTooSoon ? 41 : 40;
    }
    cfg.road3_vehicle_scale_transition = (cadence && test != Case::kFasterOff) ||
                                         test == Case::kCadence || test == Case::kLate ||
                                         test == Case::kExpired || (refresh && test != Case::kRefreshOff);
    if (test == Case::kLate) {
      cfg.display_detector_min_interval_ms = 40;
      cfg.display_detector_initial_interval_ms = 79;
    }
    cfg.road3_vehicle_motion_takeover = cfg.road3_vehicle_coast_continuity = coast;
    cfg.road3_vehicle_coast_blend = test == Case::kBlend || fitting;
    if (fitting) cfg.road3_vehicle_scale_transition = cfg.road3_vehicle_tight_output = true;
    cfg.detector_stale_ms = refresh ? 80 : (test == Case::kRevoke ? 80 : 40);
    // Normal tracking can accumulate enlargement evidence only from a
    // resolved vehicle. Check the short axis in both orientations.
    BBox box = smaller ? BBox{40, 30, 20, 20} : BBox{64, 28, 72, 64};
    if (test == Case::kPortrait) box = {68, 24, 64, 72};
    if (test == Case::kShortWidth) box = {68.5F, 24, 63, 72};
    if (test == Case::kShortHeight) box = {64, 28.5F, 72, 63};
    const BBox shrinking{42, 31.5F, 16, 17};
    BBox crop = smaller ? shrinking : BBox{60, 4, 104, 96};
    if (test == Case::kBelowCap) crop = {68, 13, 88, 78};
    if (growing) crop = {38, 28, 24, 24};
    if (coast) crop = {45, 31.5F, 16, 19};
    if (test == Case::kCenteredFit) crop = {42, 30.5F, 16, 19};
    FakeTracker tracker;
    tracker.reuse_safe = test == Case::kReuseSafe;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(cfg, tracker, detector, {2, 3, {}});
    runtime.initialize(image, box, 0, 0);
    const int warm = cfg.occlusion_reference_window;
    tracker.on_infer = [&] {
      const auto& p = tracker.inferred_plans.back();
      const int step = static_cast<int>(p.frame_id) - warm;
      ResponseMetrics metrics{.9999F, .94F, 10.F, 20.F, .50F};
      if (smaller && step > 0) {
        const bool strong = step == 1 || (test == Case::kGrowing && step == 2);
        metrics = {strong ? .92F : .30F, strong ? .9F : .25F, 6.F, 20.F, .05F};
      }
      TrackerObservation obs{p.frame_id, p.timestamp_ms, box, metrics,
                             TemplateKind::kRecent, tracker.search_token + 1};
      if (smaller && step > 0) obs.decoded_bbox = growing || step == 1 ? shrinking : crop;
      tracker.observation_override = std::vector<TrackerObservation>{obs};
      if (p.template_run_mode == TemplateRunMode::kRecentAndSafe) {
        obs.template_kind = TemplateKind::kSafe;
        obs.paired_reanchor_eligible = !tracker.reuse_safe;
        tracker.observation_override->push_back(obs);
      }
      if (test == Case::kMissingTracker && step == 3) tracker.observation_override->clear();
    };
    for (int id = 1; id <= warm; ++id)
      expect_true(runtime.process_frame(image, id, id * 40).output.accepted, "warm scale crop" + label);
    const auto frame = [&](int step) {
      const int id = warm + step;
      detector.ready = cadence && step == 2;
      if (step <= 2 || (step == 3 && test == Case::kRevoke)) {
        // A one-frame delivery delay makes both batches fresh on arrival.
        // Vary their source interval separately from the arrival interval.
        const bool delayed = test == Case::kDelayed || test == Case::kExpired ||
                             ((test == Case::kSourceGap || test == Case::kCadence ||
                               test == Case::kLate) && step == 1) ||
                             (test == Case::kDuplicateFrame && step == 2);
        DetectorBatch batch;
        batch.source_frame_id = id - delayed;
        batch.source_timestamp_ms = batch.source_frame_id * 40;
        if (test == Case::kDuplicateTime && step == 2) batch.source_timestamp_ms -= 40;
        batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
        const bool weak = (test == Case::kWeakFirst && step == 1) ||
                          (test == Case::kWeakSecond && step == 2) || step == 3;
        batch.candidates = {{crop, weak ? .749F : .75F, 2}};
        if (test == Case::kUnrelated && step == 1)
          batch.candidates.front().bbox.x -= .5F * crop.width;
        if (test == Case::kAmbiguous && step == 2)
          batch.candidates.push_back(batch.candidates.front());
        detector.next_batch = batch;
      }
      return runtime.process_frame(image, id, id * 40);
    };
    const auto first = frame(1);
    const auto second = frame(2);
    const bool turn_source = !smaller && cfg.road3_vehicle_follow;
    const bool turn_pair = turn_source && test != Case::kWeakSecond && test != Case::kAmbiguous;
    expect_true(first.vehicle_refresh.has_value() == turn_source &&
                second.vehicle_refresh.has_value() == turn_pair &&
                (!turn_pair || (same_bbox(second.vehicle_refresh->box, crop) &&
                                second.vehicle_refresh->source_ms ==
                                    (warm + 2 - (test == Case::kDelayed)) * 40)),
                "only a strong unique growth refresh supplies the original source time" + label);
    if (cadence) {
      expect_true(first.full_object_crop_hits == 1 && second.full_object_crop_hits == 2 &&
                      second.detector.request_submitted == (test == Case::kFaster) &&
                      !second.full_object_crop_applied,
                  "refresh only during growth, at guard cadence, without early crop" + label);
      return;
    }
    if (test == Case::kShortWidth || test == Case::kShortHeight)
      expect_true(first.output.accepted && second.output.accepted &&
                      first.full_object_crop_hits == 0 && second.full_object_crop_hits == 0,
                  "a 63-pixel short axis cannot accumulate vehicle growth hits" + label);
    const bool confirmed = refresh || test == Case::kFresh || test == Case::kReuseSafe ||
                           test == Case::kDelayed || test == Case::kRevoke ||
                           test == Case::kMissingTracker || test == Case::kGrowing || coast ||
                           test == Case::kPortrait || test == Case::kBelowCap ||
                           (!smaller && test == Case::kCadence) || test == Case::kExpired;
    expect_true(!first.suspected_detector_crop_confirmed && !first.full_object_crop_confirmed &&
                    !second.suspected_detector_crop_applied && !second.full_object_crop_applied &&
                    second.plan.vehicle_shrink_supported == (smaller && confirmed && !growing) &&
                    second.suspected_detector_crop_confirmed == (smaller && confirmed) &&
                    second.full_object_crop_confirmed == (!smaller && confirmed),
                "require two fresh independent strong matches before changing scale" + label);
    const auto third = frame(3);
    const bool applied = confirmed && test != Case::kDelayed && test != Case::kExpired;
    expect_true(third.suspected_detector_crop_applied == (smaller && applied) &&
                    third.full_object_crop_applied == (!smaller && applied) &&
                    third.plan.vehicle_shrink_supported ==
                        (smaller && applied && !growing && test != Case::kRevoke &&
                         test != Case::kMissingTracker),
                "apply the matching crop only while its source is fresh" + label);
    if (!applied) return;
    const auto& infer = tracker.inferred_plans.back();
    expect_true(same_bbox(infer.predicted_bbox, crop) &&
                    !infer.tentative_visual_crop && !infer.primary_tracking_crop &&
                    infer.template_run_mode == TemplateRunMode::kRecentAndSafe &&
                    third.template_heads.safe_reused_recent == tracker.reuse_safe &&
                    third.template_heads.safe != tracker.reuse_safe &&
                    same_bbox(third.plan.motion_predicted_bbox, box) &&
                    same_bbox(tracker.committed_bbox, box) && tracker.stage_calls == 0,
                "redirect inference only and preserve Safe reuse accounting" + label);
    if (smaller || test == Case::kMissingTracker)
      expect_true(!third.output.accepted && !third.output.observation_valid &&
                      !third.output.motion_update_valid && !third.output.template_transition,
                  "a crop cannot turn weak or missing evidence into a measurement" + label);
    if (coast) {
      // The first corroborated offset cannot move the output. Only the
      // second can shift public centers, never the commanded prediction.
      for (const auto* r : {&second, &third}) {
        const auto& out = r->output;
        const auto& prediction = r->plan.motion_predicted_bbox;
        const bool fit = r == &third && fitting;
        const bool blended = fit || (r == &third && test == Case::kBlend);
        expect_true(!out.accepted && !out.observation_valid && !out.motion_update_valid &&
                        !out.trusted_for_state_update && !out.template_transition &&
                        out.control_valid && out.control_source == ControlSource::kMotionSearch &&
                        same_bbox(out.control_bbox, prediction) &&
                        same_bbox(out.display_bbox, out.tracking_bbox) &&
                        same_bbox(out.bbox, out.display_bbox) &&
                        r->vehicle_shrink_blended == blended && r->vehicle_shrink_fit == fit &&
                        (blended ? out.tracking_bbox.x > prediction.x &&
                                       out.tracking_bbox.y > prediction.y &&
                                       out.tracking_bbox.width == (fit ? 18.F : prediction.width) &&
                                       out.tracking_bbox.height == (fit ? 19.F : prediction.height)
                                 : same_bbox(out.tracking_bbox, prediction)),
                    "two supported observations may shift only public vehicle centers" + label);
      }
    }
    if (test == Case::kMissingTracker) return;
    const auto fourth = frame(4);
    if (test == Case::kCenteredFit) {
      const auto& box = fourth.output.tracking_bbox;
      expect_true(fourth.vehicle_shrink_fit && box.width > 18.F && box.width < 20.F &&
                      std::abs(box.x + .5F*box.width - 50.F) < .001F &&
                      fourth.output.control_bbox.width == 20.F,
                  "lose support without dropping the previous centered fit in a single step");
    }
    if (refresh) {
      expect_true(fourth.suspected_detector_crop_applied, "previous pair valid through inclusive deadline");
      DetectorBatch batch;
      batch.purpose = test == Case::kRefreshWrongPurpose ? DetectorRequestPurpose::kDisplayRefresh
                                                         : DetectorRequestPurpose::kSuspectedValidation;
      batch.source_frame_id = warm + 3;
      batch.source_timestamp_ms = batch.source_frame_id * 40;
      if (test == Case::kRefreshWrongSource) ++batch.source_timestamp_ms;
      if (test == Case::kRefreshStale) --batch.source_timestamp_ms;
      BBox newer = crop;
      newer.x += 1.F;
      batch.candidates = {{newer, test == Case::kRefreshWeak ? .74F : .85F, 2}};
      if (test == Case::kRefreshAmbiguous) batch.candidates.push_back(batch.candidates.front());
      detector.next_batch = batch;
      const auto fifth = frame(5);
      const bool refreshed = test == Case::kRefresh;
      expect_true(fifth.detector.batch_received && fifth.detector.batch_frame_id == batch.source_frame_id &&
                      fifth.suspected_crop_refreshed == refreshed &&
                      fifth.suspected_detector_crop_applied == refreshed &&
                      same_bbox(fifth.plan.motion_predicted_bbox, box) &&
                      (!refreshed || (same_bbox(tracker.inferred_plans.back().predicted_bbox, newer) &&
                                     !fifth.output.accepted && !fifth.output.template_transition &&
                                     fifth.output.control_source != ControlSource::kObservation)),
                  "fresh replacement guides only inference and still reaches ordinary guard" + label);
      return;
    }
    expect_true(!fourth.suspected_detector_crop_applied && !fourth.full_object_crop_applied,
                "expiry or a weaker replacement batch revokes the crop" + label);
  };
  for (bool smaller : {false, true})
    for (auto test : {Case::kFresh, Case::kReuseSafe, Case::kDuplicateFrame, Case::kDuplicateTime,
                      Case::kSourceGap, Case::kDelayed, Case::kWeakFirst, Case::kWeakSecond,
                      Case::kAmbiguous, Case::kRevoke, Case::kMissingTracker,
                      Case::kUnrelated}) run(smaller, test);
  for (auto test : {Case::kGrowing, Case::kWeakGrowing, Case::kBlend, Case::kBlendOff,
                    Case::kFit, Case::kCenteredFit})
    run(true, test);
  for (auto test : {Case::kCadence, Case::kLate, Case::kExpired}) run(false, test);
  for (auto test : {Case::kFaster, Case::kFasterOff, Case::kTooSoon}) run(false, test);
  run(true, Case::kCadence);
  for (auto test : {Case::kRefresh, Case::kRefreshOff, Case::kRefreshWeak, Case::kRefreshAmbiguous,
                    Case::kRefreshWrongSource, Case::kRefreshWrongPurpose, Case::kRefreshStale})
    run(true, test);
  for (auto test : {Case::kPortrait, Case::kShortWidth, Case::kShortHeight, Case::kBelowCap})
    run(false, test);
}

void test_guard_confirmation_waits_one_frame_for_reliable_tracker(
    const nanotrack::ImageView& image) {
  using namespace nanotrack;
  for (int variant = 0; variant < 10; ++variant) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = true;
    config.suspected_detector_guard_required_hits = 2;
    config.detector_stale_ms = 150;
    config.stable_frames_for_update = 99;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = .04F;
    config.response_psr_drop_ratio = .20F;
    config.occlusion_peak_margin_drop = .05F;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    const auto box = [](std::uint64_t frame) {
      return BBox{40.F + 4.F * static_cast<float>(frame), 30, 20, 20};
    };
    runtime.initialize(image, box(0), 0, 0);
    int step = 0;
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      auto observed = box(plan.frame_id);
      if (variant == 5 && step == 10) observed.x = 130.F;
      ResponseMetrics metrics{.92F, .90F, 10.F, 12.F, .20F};
      if (step >= 5) metrics = {.92F, .90F, 6.F, 12.F, .05F};
      if ((step == 9 && variant != 9) || (variant == 4 && step >= 10)) metrics.psr = 4.F;
      tracker.observation_override = std::vector<TrackerObservation>{
          {plan.frame_id, plan.timestamp_ms, observed, metrics,
           TemplateKind::kRecent, tracker.search_token + 1}};
      if (variant == 8 && step == 10) tracker.observation_override->clear();
    };
    std::vector<RuntimeFrameResult> frames;
    for (step = 1; step <= 11; ++step) {
      detector.ready = false;
      const auto frame = static_cast<std::uint64_t>(step + (variant == 6 && step >= 10));
      const auto time = static_cast<std::int64_t>(step * 40 + (variant == 7 && step >= 10 ? 200 : 0));
      if ((step == 8 && variant != 1) || step == 9 || (step == 10 && variant == 3)) {
        DetectorBatch batch;
        batch.source_frame_id = step == 10 ? frame : frame - 3;
        batch.source_timestamp_ms = step == 10 ? time : (frame - 3) * 40;
        if (variant == 2 && step == 9) batch.source_timestamp_ms -= 80;
        batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
        batch.candidates = {{box(batch.source_frame_id), .80F, step == 10 ? 0 : 2}};
        detector.next_batch = batch;
      }
      frames.push_back(runtime.process_frame(image, frame, time));
    }
    if (variant == 0) {
      expect_true(frames[8].guard_batch_fresh && frames[8].suspected_detector_guard_hits == 2 &&
                      frames[8].plan.suspected_detector_guard && !frames[8].output.accepted,
                  "fresh independent confirmations wait when the current tracker is weak");
      expect_true(frames[9].suspected_detector_guard_applied && frames[9].output.accepted &&
                      frames[9].guard_confirmation_continued && !frames[9].guard_batch_fresh,
                  "the immediately following reliable observation can consume pending confirmation");
    } else {
      expect_true(!frames[9].suspected_detector_guard_applied,
                  "incomplete, stale, contradicted, weak, discontinuous or consumed confirmation cannot apply");
    }
    expect_true(!frames[10].plan.suspected_detector_guard,
                "pending confirmation never extends beyond the immediately following frame");
  }
}

void test_suspected_detector_guard(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](bool enabled, BBox detection, int class_id,
                       std::int64_t detector_age_ms,
                       bool duplicate = false, bool lose_tracker = false,
                       float* internal_width = nullptr,
                       float* committed_width = nullptr,
                       bool low_score_at_confirm = false,
                       bool low_score_at_first_hit = false) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = enabled;
    config.suspected_detector_guard_min_confidence = 0.35F;
    config.suspected_detector_guard_min_iou = 0.50F;
    config.suspected_detector_guard_required_hits = 2;
    config.detector_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = 0.04F;
    config.response_psr_drop_ratio = 0.20F;
    config.occlusion_peak_margin_drop = 0.05F;
    config.stable_frames_for_update = 99;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    detector.complete_immediately = true;
    detector.source_age_ms = detector_age_ms;
    detector.automatic_candidates = {{detection, 0.80F, class_id}};
    if (duplicate) {
      detector.automatic_candidates.push_back({detection, 0.75F, class_id});
    }
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    const BBox target{40, 30, 20, 20};
    runtime.initialize(image, target, 0, 0);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      if (lose_tracker && plan.frame_id >= 8) {
        tracker.observation_override = std::vector<TrackerObservation>{};
        return;
      }
      const bool degraded = plan.frame_id >= 5;
      auto metrics = degraded
          ? ResponseMetrics{0.92F, 0.90F, 6.0F, 12.0F, 0.05F}
          : ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F};
      if (low_score_at_confirm && plan.frame_id == 7) metrics.raw_score = 0.52F;
      if (low_score_at_first_hit && plan.frame_id == 6) metrics.raw_score = 0.52F;
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms, target,
                             metrics, TemplateKind::kRecent,
                             tracker.search_token + 1}};
    };
    std::vector<RuntimeFrameResult> frames;
    for (int frame = 1; frame <= 14; ++frame) {
      frames.push_back(runtime.process_frame(image, frame, frame * 40));
    }
    if (internal_width) *internal_width = runtime.controller().current_bbox().width;
    if (committed_width) *committed_width = tracker.committed_bbox.width;
    return frames;
  };
  const BBox target{40, 30, 20, 20};
  const auto supported = run(true, target, 2, 0);
  const auto baseline = run(false, target, 2, 0);
  const auto wrong_class = run(true, target, 0, 0);
  const auto wrong_box = run(true, BBox{110, 30, 20, 20}, 2, 0);
  const auto stale = run(true, target, 2, 200);
  const auto ambiguous = run(true, target, 2, 0, true);
  const auto no_tracker = run(true, target, 2, 0, false, true);
  const auto scale_mismatch = run(true, BBox{30, 20, 40, 40}, 2, 0);
  const auto supported_low = run(true, target, 2, 0, false, false,
                                 nullptr, nullptr, true);
  const auto supported_pending = run(true, target, 2, 0, false, false,
                                     nullptr, nullptr, false, true);
  expect_true(supported[5].guard_batch_received && supported[5].guard_batch_fresh &&
                  supported[5].guard_source_observation_found &&
                  supported[5].guard_matching_candidates == 1 &&
                  supported[5].guard_best_source_iou == 1.0F &&
                  supported[5].guard_best_current_iou == 1.0F &&
                  ambiguous[5].guard_matching_candidates == 2 &&
                  stale[5].guard_batch_received && !stale[5].guard_batch_fresh,
              "guard diagnostics distinguish agreement, ambiguity and stale evidence");
  float internal_width = 0.0F;
  float committed_width = 0.0F;
  const auto wider = run(true, BBox{38, 28, 24, 24}, 2, 0,
                         false, false, &internal_width, &committed_width);
  expect_true(supported[4].output.tracking_phase == TrackingPhase::kSuspected,
              "PSR and peak-margin drop first makes the tracker tentative");
  expect_true(supported[5].detector.request_purpose ==
                  DetectorRequestPurpose::kSuspectedValidation &&
                  supported[5].suspected_detector_guard_hits == 1 &&
                  !supported[5].suspected_detector_guard_applied,
              "first matching detector result is evidence but cannot clear suspicion");
  expect_true(supported[6].suspected_detector_guard_applied &&
                  supported[6].output.accepted &&
                  supported[6].output.tracking_phase == TrackingPhase::kTracking &&
                  supported[6].output.motion_update_valid,
              "second matching detector result permits a reliable NanoTrack observation");
  expect_true(supported_low[6].plan.suspected_detector_guard &&
                  supported_low[6].output.tracking_phase == TrackingPhase::kSuspected &&
                  !supported_low[6].output.accepted &&
                  !supported_low[6].output.trusted_for_state_update &&
                  supported_low[7].output.tracking_phase != TrackingPhase::kSearching,
              "two fresh detector hits keep a low-score Recent tentative without learning");
  expect_true(supported_pending[5].plan.suspected_detector_pending &&
                  supported_pending[5].output.tracking_phase == TrackingPhase::kSuspected &&
                  !supported_pending[5].output.accepted &&
                  supported_pending[6].plan.suspected_detector_guard,
              "one fresh match waits briefly for the second independent detector hit");
  expect_true(scale_mismatch[6].plan.suspected_detector_presence &&
                  !scale_mismatch[6].plan.suspected_detector_guard &&
                  scale_mismatch[6].output.tracking_phase == TrackingPhase::kSuspected &&
                  !scale_mismatch[6].output.accepted &&
                  !scale_mismatch[6].output.trusted_for_state_update,
              "same-center size mismatch preserves presence without accepting the tracker box");
  expect_true(supported[7].suspected_detector_guard_applied &&
                  supported[7].output.accepted,
              "fresh matching detector evidence maintains tracking through low PSR");
  expect_true(std::none_of(baseline.begin(), baseline.end(),
                  [](const RuntimeFrameResult& frame) {
                    return frame.suspected_detector_guard_applied;
                  }) &&
                  baseline.back().output.tracking_phase == TrackingPhase::kSearching,
              "disabled guard preserves the existing search transition");
  for (const auto* frames : {&wrong_class, &wrong_box, &stale, &ambiguous}) {
    expect_true(std::none_of(frames->begin(), frames->end(),
                    [](const RuntimeFrameResult& frame) {
                      return frame.suspected_detector_guard_applied;
                    }) &&
                    frames->back().output.tracking_phase == TrackingPhase::kSearching,
                "mismatched, ambiguous, or stale detector evidence cannot override low PSR");
  }
  expect_true(no_tracker[6].suspected_detector_guard_applied &&
                  !no_tracker[7].output.accepted &&
                  !no_tracker[7].suspected_detector_guard_applied,
              "detector support never authorizes control without a tracker observation");
  expect_true(wider[6].detector_size_output_applied &&
                  wider[6].output.tracking_bbox.width > target.width &&
                  wider[6].output.tracking_bbox.width <= target.width * 1.1F + 0.01F &&
                  std::fabs(wider[6].output.tracking_bbox.x +
                            0.5F * wider[6].output.tracking_bbox.width -
                            (target.x + 0.5F * target.width)) < 0.01F &&
                  std::fabs(internal_width - target.width) < 0.01F &&
                  std::fabs(committed_width - target.width) < 0.01F,
              "detector-confirmed size is published without changing the tracker crop");
  expect_true(std::none_of(wrong_class.begin(), wrong_class.end(),
                  [](const RuntimeFrameResult& frame) {
                    return frame.detector_size_output_applied;
                  }),
              "wrong-class detector cannot change published tracking dimensions");
}

void test_suspected_guard_short_gap_bridge(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox target{40, 30, 20, 20};
  const auto run = [&](bool split_safe, bool contradictory_batch,
                       bool next_batch_arrives, float gap_recent_score = 0.52F,
                       float gap_safe_score = 0.75F) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = true;
    config.suspected_tracklet_hold_enabled = true;
    config.suspected_detector_guard_required_hits = 2;
    config.detector_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = 0.04F;
    config.stable_frames_for_update = 99;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    detector.complete_immediately = true;
    // The result is already 100 ms old when consumed on its source frame.
    detector.source_age_ms = 100;
    detector.automatic_candidates = {{target, 0.80F, 2}};
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    runtime.initialize(image, target, 0, 0);
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      const bool weak = plan.frame_id >= 5;
      const ResponseMetrics recent_metrics = plan.frame_id == 7
          ? ResponseMetrics{0.62F, 0.70F, 6.0F, 12.0F, 0.05F}
          : weak ? ResponseMetrics{plan.frame_id == 9 ? gap_recent_score : 0.52F,
                                  0.70F, 6.0F, 12.0F, 0.05F}
                 : ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F};
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms, target,
                             recent_metrics, TemplateKind::kRecent,
                             tracker.search_token + 1}};
      if (plan.template_run_mode == TemplateRunMode::kRecentAndSafe) {
        const BBox safe_box = split_safe && plan.frame_id == 9
            ? BBox{110, 30, 20, 20} : target;
        const float safe_score = plan.frame_id == 7 ? 0.90F :
            plan.frame_id == 9 ? gap_safe_score : 0.75F;
        tracker.observation_override->push_back(TrackerObservation{
            plan.frame_id, plan.timestamp_ms, safe_box,
            ResponseMetrics{safe_score, 0.70F, 6.0F, 12.0F, 0.05F},
            TemplateKind::kSafe, tracker.search_token + 1});
      }
    };
    RuntimeFrameResult second_hit;
    for (int frame = 1; frame <= 7; ++frame)
      second_hit = runtime.process_frame(image, frame, frame * 40);
    expect_true(second_hit.suspected_detector_guard_hits == 2 &&
                    second_hit.output.tracking_phase == TrackingPhase::kTracking,
                "two fresh detections and a strong Safe head reanchor tracking");
    const DetectorRequest pending = detector.last_request;
    detector.next_batch.reset();
    detector.ready = false;
    const auto reentered = runtime.process_frame(image, 8, 320);
    expect_true(reentered.output.tracking_phase == TrackingPhase::kSuspected,
                "weak Recent response reenters suspicion after reanchor");
    if (contradictory_batch) {
      DetectorBatch batch;
      batch.source_frame_id = pending.frame_id + 1;
      batch.source_timestamp_ms = pending.timestamp_ms + 40;
      batch.generation = pending.generation;
      batch.purpose = pending.purpose;
      batch.candidates = {{target, 0.80F, 0}};
      detector.next_batch = batch;
    }
    const auto gap = runtime.process_frame(image, 9, 360);
    if (next_batch_arrives) {
      DetectorBatch batch;
      batch.source_frame_id = pending.frame_id + 1;
      batch.source_timestamp_ms = pending.timestamp_ms + 40;
      batch.generation = pending.generation;
      batch.purpose = pending.purpose;
      batch.candidates = {{target, 0.80F, 2}};
      detector.next_batch = batch;
    }
    auto following = runtime.process_frame(image, 10, 400);
    if (!next_batch_arrives) {
      for (int frame = 11; frame <= 15; ++frame)
        following = runtime.process_frame(image, frame, frame * 40);
    }
    return std::pair{gap, following};
  };
  const auto bridged = run(false, false, true);
  expect_true(bridged.first.guard_short_gap_bridge &&
                  bridged.first.plan.suspected_detector_guard &&
                  bridged.first.output.tracking_phase == TrackingPhase::kSuspected &&
                  !bridged.first.output.accepted &&
                  !bridged.first.output.trusted_for_state_update &&
                  bridged.second.guard_batch_fresh &&
                  bridged.second.output.tracking_phase != TrackingPhase::kSearching,
              "one weak paired frame bridges to the next independent detector batch");
  const auto deeper_dip = run(false, false, true, 0.38F, 0.72F);
  expect_true(deeper_dip.first.guard_short_gap_bridge &&
                  deeper_dip.first.plan.suspected_detector_guard &&
                  deeper_dip.first.output.tracking_phase == TrackingPhase::kSuspected &&
                  !deeper_dip.first.output.accepted &&
                  deeper_dip.second.output.tracking_phase != TrackingPhase::kSearching,
              "confirmed detector and strong Safe bridge one deeper Recent dip");
  const auto weak_pair = run(false, false, false, 0.38F, 0.60F);
  expect_true(!weak_pair.first.guard_short_gap_bridge &&
                  !weak_pair.first.plan.suspected_detector_guard &&
                  weak_pair.second.output.tracking_phase == TrackingPhase::kSearching,
              "two weak heads cannot bridge a detector gap");
  const auto expired = run(false, false, false);
  const auto split = run(true, false, false);
  const auto contradicted = run(false, true, false);
  expect_true(expired.first.guard_short_gap_bridge &&
                  !expired.second.guard_short_gap_bridge &&
                  expired.second.output.tracking_phase == TrackingPhase::kSearching,
              "bridge expires without a successor detector result");
  expect_true(!split.first.guard_short_gap_bridge &&
                  !split.first.plan.suspected_detector_guard &&
                  split.second.output.tracking_phase == TrackingPhase::kSearching,
              "split tracker heads cannot extend stale detector evidence");
  expect_true(!contradicted.first.guard_short_gap_bridge &&
                  !contradicted.first.plan.suspected_detector_guard &&
                  contradicted.first.guard_batch_received &&
                  contradicted.first.guard_matching_candidates == 0 &&
                  !contradicted.first.output.accepted,
              "wrong-class detector result cancels the short gap bridge");
}

void test_display_hit_before_suspicion(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const BBox target{40, 30, 20, 20};
  const auto run = [&](bool carry_enabled, bool duplicate = false,
                       bool wrong_class = false, bool stale = false) {
    ControllerConfig config;
    config.recognized_suspect_min_failed_metrics = 1;
    config.suspected_detector_guard_enabled = true;
    config.suspected_tracklet_hold_enabled = carry_enabled;
    config.suspected_detector_guard_min_confidence = 0.35F;
    config.suspected_detector_guard_min_iou = 0.50F;
    config.suspected_detector_guard_required_hits = 2;
    config.adaptive_display_enabled = true;
    config.display_detector_refresh_enabled = true;
    config.display_detector_min_interval_ms = 40;
    config.display_detector_initial_interval_ms = 40;
    config.detector_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.reliable_psr = 5.0F;
    config.reliable_peak_margin = 0.04F;
    config.response_psr_drop_ratio = 0.20F;
    config.occlusion_peak_margin_drop = 0.05F;
    config.stable_frames_for_update = 99;
    FakeTracker tracker;
    FakeDetector detector;
    detector.enabled = true;
    detector.complete_immediately = true;
    detector.source_age_ms = stale ? 200 : 0;
    detector.automatic_candidates = {{target, 0.80F, wrong_class ? 0 : 2}};
    if (duplicate) detector.automatic_candidates.push_back({target, 0.75F, 2});
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    runtime.initialize(image, target, 0, 0);
    int phase = 0;
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      const auto metrics = phase == 0
          ? ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F}
          : phase == 1
              ? ResponseMetrics{0.75F, 0.75F, 6.0F, 12.0F, 0.05F}
              : ResponseMetrics{0.20F, 0.20F, 6.0F, 12.0F, 0.05F};
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms, target,
                             metrics, TemplateKind::kRecent,
                             tracker.search_token + 1}};
    };
    std::vector<RuntimeFrameResult> frames;
    for (int frame = 1; frame <= 20; ++frame) {
      auto result = runtime.process_frame(image, frame, frame * 40);
      if (phase == 0 && result.guard_reused_display &&
          result.output.tracking_phase == TrackingPhase::kTracking &&
          result.guard_batch_received) {
        phase = 1;
        detector.next_batch.reset();
        detector.enabled = false;
      } else if (phase > 0) {
        ++phase;
      }
      frames.push_back(std::move(result));
      if (phase >= 5) break;
    }
    return frames;
  };
  const auto supported = run(true);
  const auto baseline = run(false);
  const auto duplicate = run(true, true);
  const auto wrong_class = run(true, false, true);
  const auto stale = run(true, false, false, true);
  for (const auto* frames : {&supported, &baseline, &duplicate, &wrong_class, &stale}) {
    expect_true(frames->size() >= 5 && (*frames)[frames->size() - 5].guard_reused_display,
                "test reaches a display batch while normal tracking is accepted");
  }
  const auto& hit = supported[supported.size() - 5];
  const auto& tentative = supported[supported.size() - 4];
  const auto& low = supported[supported.size() - 3];
  const auto& expired = supported[supported.size() - 1];
  expect_true(hit.guard_matching_candidates == 1 &&
                  hit.output.tracking_phase == TrackingPhase::kTracking &&
                  tentative.output.tracking_phase == TrackingPhase::kSuspected &&
                  low.plan.suspected_detector_pending &&
                  low.output.tracking_phase == TrackingPhase::kSuspected &&
                  !low.output.accepted && !low.output.motion_update_valid &&
                  !expired.plan.suspected_detector_pending,
              "one pre-suspicion display hit only grants time-limited tentative evidence");
  for (const auto* frames : {&baseline, &duplicate, &wrong_class, &stale}) {
    const auto& low_negative = (*frames)[frames->size() - 3];
    expect_true(!low_negative.plan.suspected_detector_pending &&
                    !low_negative.output.accepted,
                "disabled, ambiguous, wrong-class, and stale hits grant no tentative evidence");
  }
}

void test_position_verified_detector_scale(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  struct ScaleResult { int applied_count; float width; float center_x; };
  const auto run = [&](bool weak_probe, bool ambiguous_detection,
                       bool displaced_probe = false) {
    ControllerConfig config;
    config.adaptive_display_enabled = true;
    config.display_detector_refresh_enabled = true;
    config.display_detector_min_interval_ms = 40;
    config.display_detector_initial_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.detector_confirmation_iou = 0.50F;
    config.confirmation_required = 2;
    config.stable_frames_for_update = 999;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    tracker.reliable_bbox = BBox{50, 20, 80, 80};
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      tracker.observation_override.reset();
      if (!plan.tentative_visual_crop) return;
      const ResponseMetrics metrics = weak_probe
          ? ResponseMetrics{0.40F, 0.40F, 2.0F, 3.0F, 0.02F}
          : ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F};
      const BBox probe_box = displaced_probe ? BBox{100, 20, 80, 80}
                                               : BBox{60, 20, 80, 80};
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms,
                             probe_box, metrics,
                             TemplateKind::kSafe, tracker.search_token + 1},
          TrackerObservation{plan.frame_id, plan.timestamp_ms,
                             probe_box, metrics,
                             TemplateKind::kRecent, tracker.search_token + 1}};
    };
    FakeDetector detector;
    detector.enabled = true;
    detector.complete_immediately = true;
    detector.automatic_candidates = {{BBox{65, 35, 50, 50}, 0.90F, 2}};
    if (ambiguous_detection)
      detector.automatic_candidates.push_back({BBox{67, 37, 48, 48}, 0.85F, 2});
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    runtime.initialize(image, BBox{50, 20, 80, 80}, 0, 0);
    int applied_count = 0;
    float corrected_width = 0.0F;
    float corrected_center_x = 0.0F;
    for (int frame = 1; frame <= 8; ++frame) {
      const auto result = runtime.process_frame(image, frame, frame * 40);
      if (result.detector_verified_scale_applied && applied_count == 0) {
        corrected_width = runtime.controller().current_bbox().width;
        corrected_center_x = runtime.controller().current_bbox().x +
            0.5F * corrected_width;
      }
      applied_count += result.detector_verified_scale_applied;
    }
    const auto& final = runtime.controller().current_bbox();
    return ScaleResult{applied_count, applied_count ? corrected_width : final.width,
        applied_count ? corrected_center_x : final.x + 0.5F * final.width};
  };
  const auto [accepted_count, accepted_width, accepted_center] = run(false, false);
  expect_true(accepted_count == 2 && std::fabs(accepted_width - 64.0F) < 0.01F &&
                  std::fabs(accepted_center - 90.0F) < 0.01F,
              "fresh detector batches permit a later bounded correction");
  const auto weak = run(true, false);
  expect_true(weak.applied_count == 0 && weak.width >= 79.0F,
              "weak local tracker heads cannot authorize detector size");
  const auto ambiguous = run(false, true);
  expect_true(ambiguous.applied_count == 0 && ambiguous.width >= 79.0F,
              "ambiguous detections cannot authorize internal size");
  const auto displaced = run(false, false, true);
  expect_true(displaced.applied_count == 0 && displaced.width >= 79.0F,
              "strong but position-inconsistent tracker heads cannot authorize size");
}

void test_tracking_size_detector_evidence(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  const auto run = [&](std::vector<DetectorCandidate> candidates,
                       std::int64_t source_age_ms = 0,
                       bool detector_dropout = false,
                       bool degrade_third = false,
                       bool symmetric = false,
                       float output_scale = 1.F) {
    ControllerConfig config;
    config.road3_vehicle_output_scale = output_scale;
    if (symmetric) {
      config.detector_vocabulary = DetectorVocabulary::kRoad3;
      config.detector_profile.vocabulary = config.detector_vocabulary;
      config.detector_profile.staged = true;
      config.road3_vehicle_symmetric_size = true;
    }
    if (degrade_third) config.recognized_suspect_min_failed_metrics = 1;
    config.adaptive_display_enabled = true;
    config.display_detector_refresh_enabled = true;
    config.display_detector_min_interval_ms = 40;
    config.display_detector_initial_interval_ms = 40;
    config.detector_stale_ms = 150;
    config.detector_confirmation_iou = 0.50F;
    config.confirmation_required = 2;
    config.max_accepted_scale_step_ratio = 0.05F;
    config.accepted_center_smoothing_alpha = 0.35F;
    config.accepted_center_max_correction_ratio = 0.25F;
    config.stable_frames_for_update = 99;
    if (degrade_third) {
      config.suspicion_enter_ms = 1;
      config.uncertain_ms = 400;
    }
    FakeTracker tracker;
    tracker.reliable_bbox = BBox{40, 30, 20, 20};
    tracker.on_infer = [&] {
      const auto& plan = tracker.inferred_plans.back();
      tracker.observation_override = std::vector<TrackerObservation>{
          TrackerObservation{plan.frame_id, plan.timestamp_ms,
                             BBox{40, 30, 20, 20},
                             degrade_third && plan.frame_id >= 3
                                 ? ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.08F}
                                 : ResponseMetrics{0.92F, 0.90F, 10.0F, 12.0F, 0.20F},
                             TemplateKind::kRecent, tracker.search_token + 1}};
    };
    FakeDetector detector;
    detector.enabled = true;
    detector.complete_immediately = true;
    detector.source_age_ms = source_age_ms;
    detector.automatic_candidates = std::move(candidates);
    LongTermRuntime runtime(config, tracker, detector, {2, 9, {}});
    runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
    const auto first = runtime.process_frame(image, 1, 40);
    const auto second = runtime.process_frame(image, 2, 80);
    if (detector_dropout) detector.enabled = false;
    const auto third = runtime.process_frame(image, 3, 120);
    const auto fourth = runtime.process_frame(image, 4, 160);
    RuntimeFrameResult last = fourth;
    for (int frame = 5; frame <= 12; ++frame) {
      last = runtime.process_frame(image, frame, frame * 40);
    }
    return std::array<float, 18>{first.output.tracking_bbox.width,
        second.output.tracking_bbox.width,
        runtime.controller().current_bbox().width,
        tracker.committed_bbox.width,
        second.detector_tracking_size_confirmed ? 1.0F : 0.0F,
        last.output.tracking_bbox.width,
        first.output.tracking_bbox.x + 0.5F * first.output.tracking_bbox.width,
        second.output.tracking_bbox.x + 0.5F * second.output.tracking_bbox.width,
        last.output.tracking_bbox.x + 0.5F * last.output.tracking_bbox.width,
        tracker.committed_bbox.x + 0.5F * tracker.committed_bbox.width,
        third.output.tracking_bbox.width,
        third.detector_size_output_retained ? 1.0F : 0.0F,
        static_cast<float>(static_cast<int>(fourth.output.tracking_phase)),
        fourth.output.control_bbox.x + 0.5F * fourth.output.control_bbox.width,
        fourth.output.tracking_bbox.width,
        fourth.detector_size_output_retained ? 1.0F : 0.0F,
        second.output.control_bbox.width, second.output.display_bbox.width};
  };
  const auto corroborated = run({DetectorCandidate{BBox{38, 28, 24, 24}, 0.8F, 2}});
  const auto undersized_tracker = run({
      DetectorCandidate{BBox{35, 25, 30, 30}, 0.8F, 2}});
  const auto offset_detector = run({
      DetectorCandidate{BBox{39, 28, 24, 24}, 0.8F, 2}});
  const auto centered_smaller = run({
      DetectorCandidate{BBox{44, 34, 12, 12}, 0.8F, 2}});
  const auto strongly_oversized_tracker = run({
      DetectorCandidate{BBox{45.5F, 35.5F, 9.0F, 9.0F}, 0.8F, 2}});
  const auto strongly_oversized_dropout = run({
      DetectorCandidate{BBox{45.5F, 35.5F, 9.0F, 9.0F}, 0.8F, 2}},
      0, true);
  const auto modestly_smaller = run({
      DetectorCandidate{BBox{42, 32, 16, 16}, 0.8F, 2}});
  const auto symmetric = run({DetectorCandidate{BBox{41, 31, 18, 18}, .8F, 2}},
                             0, false, false, true);
  expect_true(symmetric[0] == 20.F && symmetric[1] == 19.F &&
                  symmetric[2] == 20.F && symmetric[3] == 20.F && symmetric[7] == 50.F,
              "require two fresh measurements and retain tracker crop and center");
  const auto calibrated = run({DetectorCandidate{BBox{41, 31, 18, 18}, .8F, 2}},
                              0, false, false, true, .95F);
  expect_true(calibrated[0] == 19.F && std::fabs(calibrated[1] - 18.05F) < 1e-4F &&
                  std::fabs(calibrated[5] - symmetric[5] * .95F) < 1e-4F &&
                  calibrated[2] == 20.F && calibrated[3] == 20.F &&
                  calibrated[7] == 50.F && calibrated[16] == symmetric[16] &&
                  calibrated[17] == symmetric[17],
              "output scaling cannot accumulate or feed back to crop, display or control");
  const auto legacy = run({DetectorCandidate{BBox{41, 31, 18, 18}, .8F, 2}},
                          0, false, false, false, .95F);
  expect_true(legacy[0] == 20.F && legacy[1] == 20.F,
              "legacy vehicles ignore output calibration");
  const auto shrinking_then_suspected = run({
      DetectorCandidate{BBox{44, 34, 12, 12}, 0.8F, 2}}, 0, true, true);
  expect_true(std::fabs(corroborated[0] - 20.0F) < 0.01F &&
                  corroborated[1] > 20.0F && corroborated[1] <= 21.01F &&
                  std::fabs(corroborated[2] - 20.0F) < 0.01F &&
                  std::fabs(corroborated[3] - 20.0F) < 0.01F &&
                  corroborated[4] == 1.0F &&
                  corroborated[5] > 21.0F && corroborated[5] <= 22.01F,
              "two unique detector batches adjust published size without changing the crop: " +
                  std::to_string(corroborated[0]) + "/" +
                  std::to_string(corroborated[1]) + "/" +
                  std::to_string(corroborated[2]) + "/" +
                  std::to_string(corroborated[3]) + "/" +
                  std::to_string(corroborated[4]) + "/" +
                  std::to_string(corroborated[5]));
  expect_true(undersized_tracker[4] == 1.0F &&
                  undersized_tracker[5] > 22.5F &&
                  undersized_tracker[5] <= 25.01F,
              "a centered 1.5x detector box can correct tracker undersizing");
  expect_true(std::fabs(centered_smaller[0] - 20.0F) < 0.01F &&
                  centered_smaller[4] == 1.0F &&
                  centered_smaller[1] < 20.0F &&
                  centered_smaller[1] >= 18.99F &&
                  centered_smaller[5] < centered_smaller[1] &&
                  centered_smaller[5] >= 15.99F &&
                  std::fabs(centered_smaller[2] - 20.0F) < 0.01F &&
                  std::fabs(centered_smaller[3] - 20.0F) < 0.01F &&
                  std::fabs(centered_smaller[8] - 50.0F) < 0.01F,
              "two strong centered smaller detections can shrink only the "
              "published size at the configured step limit");
  expect_true(strongly_oversized_tracker[4] == 1.0F &&
                  strongly_oversized_tracker[1] < 20.0F &&
                  std::fabs(strongly_oversized_tracker[2] - 20.0F) < 0.01F &&
                  std::fabs(strongly_oversized_tracker[3] - 20.0F) < 0.01F,
              "two centered detections at 0.20 IoU can shrink an oversized "
              "published box without changing NanoTrack's crop");
  expect_true(strongly_oversized_dropout[4] == 1.0F &&
                  strongly_oversized_dropout[5] < 15.0F &&
                  std::fabs(strongly_oversized_dropout[2] - 20.0F) < 0.01F &&
                  std::fabs(strongly_oversized_dropout[3] - 20.0F) < 0.01F,
              "confirmed detector size continues shrinking through a short "
              "dropout while NanoTrack's crop remains unchanged");
  expect_true(std::fabs(modestly_smaller[1] - 20.0F) < 0.01F &&
                  std::fabs(modestly_smaller[5] - 20.0F) < 0.01F,
              "a detector area above half the tracker area does not shrink "
              "a well-sized tracking box");
  expect_true(shrinking_then_suspected[1] < 20.0F &&
                  shrinking_then_suspected[11] == 1.0F &&
                  shrinking_then_suspected[12] ==
                      static_cast<float>(static_cast<int>(TrackingPhase::kSuspected)) &&
                  shrinking_then_suspected[10] <=
                      shrinking_then_suspected[1] * 1.05F + 0.01F &&
                  shrinking_then_suspected[14] <=
                      shrinking_then_suspected[10] * 1.05F + 0.01F &&
                  shrinking_then_suspected[15] == 1.0F &&
                  std::fabs(shrinking_then_suspected[13] - 50.0F) < 0.01F,
              "freshly confirmed smaller size survives a detector dropout "
              "and SUSPECTED transition without moving the control center: " +
                  std::to_string(shrinking_then_suspected[1]) + "/" +
                  std::to_string(shrinking_then_suspected[10]) + "/" +
                  std::to_string(shrinking_then_suspected[11]) + "/" +
                  std::to_string(shrinking_then_suspected[12]) + "/" +
                  std::to_string(shrinking_then_suspected[13]) + "/" +
                  std::to_string(shrinking_then_suspected[14]) + "/" +
                  std::to_string(shrinking_then_suspected[15]));
  expect_true(std::fabs(offset_detector[6] - 50.0F) < 0.01F &&
                  offset_detector[7] > 50.0F &&
                  offset_detector[7] < 50.5F &&
                  offset_detector[8] >= offset_detector[7] &&
                  offset_detector[8] <= 50.5F &&
                  std::fabs(offset_detector[9] - 50.0F) < 0.01F &&
                  std::fabs(corroborated[8] - 50.0F) < 0.01F,
              "confirmed larger detector envelope smoothly corrects only the published center: " +
                  std::to_string(offset_detector[6]) + "/" +
                  std::to_string(offset_detector[7]) + "/" +
                  std::to_string(offset_detector[8]) + "/" +
                  std::to_string(offset_detector[9]) + "/" +
                  std::to_string(corroborated[8]) + "/" +
                  std::to_string(offset_detector[1]) + "/" +
                  std::to_string(offset_detector[4]) + "/" +
                  std::to_string(offset_detector[5]));
  for (const auto& invalid : {
           run({DetectorCandidate{BBox{38, 28, 24, 24}, 0.8F, 0}}),
           run({DetectorCandidate{BBox{38, 28, 24, 24}, 0.2F, 2}}),
           run({DetectorCandidate{BBox{90, 28, 24, 24}, 0.8F, 2}}),
           run({DetectorCandidate{BBox{33, 23, 34, 34}, 0.8F, 2}}),
           run({DetectorCandidate{BBox{38, 28, 24, 24}, 0.8F, 2},
                DetectorCandidate{BBox{38, 28, 24, 24}, 0.7F, 2}}),
           run({DetectorCandidate{BBox{38, 28, 24, 24}, 0.8F, 2}}, 200)}) {
    expect_true(std::fabs(invalid[1] - 20.0F) < 0.01F &&
                    std::fabs(invalid[5] - 20.0F) < 0.01F && invalid[4] == 0.0F,
                "wrong class, low confidence, remote, ambiguous or stale batch cannot resize");
  }
  for (const auto& invalid_smaller : {
           run({DetectorCandidate{BBox{44, 34, 12, 12}, 0.45F, 2}}),
           run({DetectorCandidate{BBox{40, 30, 12, 12}, 0.8F, 2}}),
           run({DetectorCandidate{BBox{47, 37, 6, 6}, 0.8F, 2}})}) {
    expect_true(std::fabs(invalid_smaller[1] - 20.0F) < 0.01F &&
                    std::fabs(invalid_smaller[5] - 20.0F) < 0.01F &&
                    invalid_smaller[4] == 0.0F,
                "low-confidence, offset, or tiny boxes cannot shrink tracking");
  }
}

void test_corroborated_velocity_history() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_max_speed_diagonals_per_s = 1.0F;
  CorroboratedMotionHistory history;
  expect_true(!history.observe(0, {20,20,20,20}, config) &&
                  !history.observe(200, {22,24,20,20}, config),
              "two corroborations cannot establish a history velocity");
  auto velocity = history.observe(400, {24,28,20,20}, config);
  expect_true(velocity && std::fabs(velocity->first-10.0F)<.001F &&
                  std::fabs(velocity->second-20.0F)<.001F,
              "time-separated corroborations recover translation");
  history.observe(600, {26,32,20,20}, config);
  velocity = history.observe(800, {30,36,20,20}, config);
  expect_true(velocity && std::fabs(velocity->first-10.0F)<.001F,
              "one small localization error does not dominate pairwise median velocity");
  expect_true(!history.observe(800, {30,36,20,20}, config),
              "duplicate timestamps cannot supply new evidence");
  expect_true(!history.observe(2000, {40,60,20,20}, config),
              "expired corroborations cannot establish a fresh trend");
  history.clear();
  expect_true(!history.observe(2100, {41,62,20,20}, config),
              "a broken observation chain discards velocity evidence");
  history.clear();
  history.observe(0, {20,20,20,20}, config);
  history.observe(200, {40,20,20,20}, config);
  expect_true(!history.observe(400, {60,20,20,20}, config),
              "corroborated motion still obeys the configured speed bound");
  history.clear();
  history.observe(0, {20,20,20,20}, config);
  history.observe(200, {50,20,20,20}, config);
  expect_true(!history.observe(400, {20,20,20,20}, config),
              "an inconsistent trajectory cannot become a trusted zero velocity");
}

void test_corroborated_position_preserves_frozen_velocity(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  for (int variant=0; variant<10; ++variant) {
    const bool scene = variant >= 7;
    ControllerConfig config;
    config.frozen_motion_position_reanchor_enabled = variant != 5 && variant != 8;
    config.corroborated_motion_history_enabled = variant==6;
    config.adaptive_display_enabled = false;
    config.display_detector_refresh_enabled = false;
    config.occlusion_min_reference_samples = 3;
    config.stable_frames_for_update = 50;
    config.suspicion_clear_ms = 80;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    LongTermRuntime runtime(config,tracker,detector,{2,9,{}});
    runtime.initialize(image,{40,30,20,20},0,0);
    tracker.on_infer = [&] {
      const auto& plan=tracker.inferred_plans.back();
      const auto f=plan.frame_id;
      BBox box=plan.predicted_bbox;
      box.x += f<=4 ? .25F : f==5 ? 2.0F : f==6 ? -2.0F :
               f==7 ? 1.5F : f==8 ? 2.0F : f==9 ? 2.5F : .5F;
      const float margin=f<=4 || f==6 ? .60F : .55F;
      tracker.observation_override=std::vector<TrackerObservation>{
          {f,plan.timestamp_ms,box,{.98F,.96F,20.0F,30.0F,margin},TemplateKind::kRecent,f}};
      if (variant==4 && f>=10) tracker.observation_override->clear();
      if (scene && f >= 10) {
        auto& recent = tracker.observation_override->front();
        recent.prior_visual_bbox = plan.predicted_bbox;
        recent.scene_support = variant == 9 ? SceneSupport::kPosition : SceneSupport::kTranslation;
      }
    };
    RuntimeFrameResult result;
    for (std::uint64_t f=1;f<=9;++f) result=runtime.process_frame(image,f,f*50);
    expect_true(result.output.motion_freeze_started && result.output.accepted,
                "runtime fixture reaches frozen motion through actual response and innovation evidence");
    float trusted_vx=0.0F;
    detector.enabled=true;
    bool position_updated=false;
    for (std::uint64_t f=10;f<=11;++f) {
      DetectorBatch batch;
      batch.source_frame_id=f-1;
      batch.source_timestamp_ms=(f-1)*50-(variant==2 ? 300 : 0);
      batch.purpose=DetectorRequestPurpose::kDisplayRefresh;
      batch.candidates={{result.output.tracking_bbox,.9F,variant==1 ? 0 : 2}};
      if (scene) batch.candidates.clear();
      if (variant==3) batch.candidates.push_back(batch.candidates.front());
      detector.next_batch=batch;
      detector.ready=false;
      result=runtime.process_frame(image,f,f*50);
      if (f==10) trusted_vx=result.plan.motion_velocity_x;
      position_updated=position_updated ||
          std::string(result.output.motion_gate_reason)=="DETECTOR_CORROBORATED_POSITION";
    }
    expect_true(position_updated==(variant==0 || variant==6),
                "position requires enabled experiment, accepted tracker, fresh unique same-class detection support");
    if (variant==6) {
      const BBox start=result.output.tracking_bbox;
      tracker.on_infer = [&] {
        const auto& plan=tracker.inferred_plans.back();
        auto box=start;
        box.x += .4F * static_cast<float>(plan.frame_id-11);
        box.y += .2F * static_cast<float>(plan.frame_id-11);
        tracker.observation_override=std::vector<TrackerObservation>{
            {plan.frame_id,plan.timestamp_ms,box,
             {.98F,.96F,20.0F,30.0F,.55F},TemplateKind::kRecent,plan.frame_id}};
      };
      bool history_updated=false;
      for (std::uint64_t f=12;f<=27;++f) {
        DetectorBatch batch;
        batch.source_frame_id=f-1;
        batch.source_timestamp_ms=(f-1)*50;
        batch.purpose=DetectorRequestPurpose::kDisplayRefresh;
        batch.candidates={{result.output.tracking_bbox,.9F,2}};
        detector.next_batch=batch;
        detector.ready=false;
        result=runtime.process_frame(image,f,f*50);
        history_updated=history_updated ||
            std::string(result.output.motion_gate_reason)=="DETECTOR_CORROBORATED_HISTORY";
      }
      expect_true(history_updated && result.output.motion_input_frozen &&
                      result.adaptive_display.source!=DisplayBoxSource::kDetectorConfirmed,
                  "fresh corroborations update frozen trend independently of display");
      const auto next=runtime.process_frame(image,28,1400);
      expect_true(std::fabs(next.plan.motion_velocity_x-8.0F)<.05F &&
                      std::fabs(next.plan.motion_velocity_y-4.0F)<.05F,
                  "next prediction uses the corroborated multi-point translation");
      expect_true(next.plan.motion_velocity_age_ms == 50,
                  "a new corroborated velocity records the current observation time");
    }
    if (scene) {
      const std::string reason = result.output.motion_gate_reason;
      expect_true((reason == "SCENE_TRANSLATION_POSITION") == (variant == 7) &&
                  (reason == "SCENE_MATCH_POSITION") == (variant == 9),
                  "scene evidence respects the position reanchor switch");
    }
    if (variant == 0 || variant == 7 || variant == 9) {
      expect_true(result.output.motion_input_frozen && result.output.motion_update_valid &&
                      !result.output.motion_correction_applied &&
                      result.adaptive_display.source!=DisplayBoxSource::kDetectorConfirmed,
                  "position reanchor keeps derivative protection and does not depend on display confirmation");
      const auto current=result.output.tracking_bbox;
      const auto next=runtime.process_frame(image,12,600);
      expect_true(std::fabs(next.plan.motion_velocity_x-trusted_vx)<1e-4F,
                  "position evidence cannot overwrite frozen velocity");
      expect_true(next.plan.motion_velocity_age_ms == result.plan.motion_velocity_age_ms + 50,
                  "position-only support cannot renew velocity evidence");
      const float predicted_center=next.plan.motion_predicted_bbox.x+
          .5F*next.plan.motion_predicted_bbox.width;
      expect_true(std::fabs(predicted_center-(current.x+.5F*current.width+trusted_vx*.05F))<.02F,
                  "next motion prediction starts at corroborated tracker position");
    }
  }
}

void test_known_neighbor_cannot_recover(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled = true;
  config.detector_identity_enabled = true;
  config.stable_frames_for_update = 999;
  FakeTracker tracker;
  tracker.emit_recent_safe_roles = true;
  FakeDetector detector;
  detector.enabled = true;
  const BBox target{40,30,20,20}, neighbor{90,30,20,20};
  LongTermRuntime runtime(config, tracker, detector, {2,9,{}});
  runtime.initialize(image,target,0,0);
  const auto deliver = [&](std::uint64_t frame) {
    DetectorBatch batch;
    batch.source_frame_id = frame-1;
    batch.source_timestamp_ms = (frame-1)*40;
    batch.purpose = frame<=6 ? DetectorRequestPurpose::kDisplayRefresh
                            : DetectorRequestPurpose::kSearchRecovery;
    batch.candidates = {{target,.9F,2},{neighbor,.9F,2}};
    detector.next_batch = batch;
    detector.ready = false;
  };
  for(std::uint64_t frame=1;frame<=5;++frame) {
    deliver(frame);
    runtime.process_frame(image,frame,frame*40);
  }
  tracker.emit_reliable = false;
  deliver(6);
  const auto lost=runtime.process_frame(image,6,240);
  expect_true(lost.output.tracking_phase==TrackingPhase::kSearching &&
                  lost.identity_foreign_tracks==1,
              "loss freezes established neighbor identity from accepted source observations");
  const auto commits=tracker.commit_calls;
  tracker.emit_reliable = true;
  tracker.reliable_bbox = neighbor;
  for(std::uint64_t frame=7;frame<=9;++frame) {
    deliver(frame);
    const auto rejected=runtime.process_frame(image,frame,frame*40);
    expect_true(rejected.observations.size()==2 &&
                    rejected.identity_excluded_observations==2 &&
                    rejected.identity_excluded_detections==1 &&
                    !rejected.output.accepted && !rejected.output.reacquired &&
                    tracker.commit_calls==commits && tracker.stage_calls==0,
                "reliable Recent/Safe on known neighbor cannot mutate bbox or templates");
    expect_true(make_tracking_log_row(rejected).note.find("DETECTOR_IDENTITY")!=std::string::npos,
                "rejected raw observations remain traceable in diagnostics");
  }
  tracker.reliable_bbox = target;
  bool recovered=false;
  for(std::uint64_t frame=10;frame<=14;++frame) {
    deliver(frame);
    const auto result=runtime.process_frame(image,frame,frame*40);
    recovered=recovered || result.output.reacquired;
  }
  expect_true(recovered,"known-neighbor exclusion preserves verified target recovery");
}

void test_identity_refresh_without_display(const nanotrack::ImageView& image) {
  using namespace nanotrack;
  ControllerConfig config;
  config.detector_identity_enabled = true;
  config.adaptive_display_enabled = false;
  config.display_detector_refresh_enabled = false;
  config.stable_frames_for_update = 999;
  FakeTracker tracker;
  FakeDetector detector;
  detector.enabled = true;
  detector.complete_immediately = true;
  detector.automatic_candidates = {{{40,30,20,20},.9F,2},{{90,30,20,20},.9F,2}};
  LongTermRuntime runtime(config,tracker,detector,{2,9,{}});
  runtime.initialize(image,{40,30,20,20},0,0);
  RuntimeFrameResult result;
  for(std::uint64_t frame=1;frame<=20;++frame) {
    result=runtime.process_frame(image,frame,frame*40);
  }
  expect_true(detector.submit_calls==4 && result.identity_votes>=3,
              "identity refresh runs at 200ms without display, including same-frame responses");
}

void test_camera_history_transaction_and_reset() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled=true;
  config.recent_update_interval_ms=10000;
  FakeTracker tracker;
  tracker.emit_recent_safe_roles=true;
  FakeDetector detector;
  LongTermRuntime runtime(config,tracker,detector);
  std::vector<std::uint8_t> data(640*480*3,0);
  ImageView image{data.data(),640,480,640*3,3};
  runtime.initialize(image,{100,100,20,20},0,0);
  for (int i=1;i<=12;++i) {
    tracker.reliable_bbox=BBox{100+float(i),100,20,20};
    const auto r=runtime.process_frame(image,i,i*40,false,CameraTranslation{1,double(i),0,true});
    expect_true(r.output.accepted && r.output.motion_update_valid, "camera fixture has accepted motion history");
    expect_true(r.camera_translation && r.camera_translation->x==i &&
                    r.camera_history_sample_bbox &&
                    r.camera_history_sample_bbox->x==runtime.controller().current_bbox().x,
                "camera telemetry retains actual input and trusted training geometry");
    const auto note=make_tracking_log_row(r).note;
    expect_true(note.find("CAMERA_INPUT(epoch=1;x=")!=std::string::npos &&
                    note.find("CAMERA_SAMPLE(bbox=")!=std::string::npos,
                "actual camera inputs and admitted samples reach frame logs");
  }
  tracker.emit_reliable=false;
  runtime.process_frame(image,13,520,false,CameraTranslation{1,13,0,true});
  tracker.on_infer=[] {throw std::runtime_error("injected tracker failure");};
  try {runtime.process_frame(image,14,560,false,CameraTranslation{1,100,0,true});}
  catch(const std::runtime_error&) {}
  tracker.on_infer={};
  const auto r=runtime.process_frame(image,14,560,false,CameraTranslation{1,14,0,true});
  expect_true(r.plan.camera_motion_applied && std::abs(r.plan.motion_predicted_bbox.x-114)<.01F,
              "aborted frame cannot consume camera history or offset");
  expect_true(!r.output.accepted && !r.camera_history_sample_bbox,
              "camera prediction cannot authorize an observation or report a training sample");
  const auto missing=runtime.process_frame(image,15,600);
  expect_true(!missing.plan.camera_motion_applied, "missing camera disables compensation");
  const auto restored=runtime.process_frame(image,16,640,false,CameraTranslation{1,16,0,true});
  expect_true(!restored.plan.camera_motion_applied, "camera continuity loss cannot reuse old target history");
  runtime.initialize(image,{200,100,20,20},20,800);
  const auto reset=runtime.process_frame(image,21,840,false,CameraTranslation{1,21,0,true});
  expect_true(!reset.plan.camera_motion_applied, "reinitialization clears camera-derived target history");
}

void test_recovery_rollback_restores_trusted_trajectory() {
  using namespace nanotrack;
  const auto near_bbox = [](const BBox& a, const BBox& b) {
    return std::abs(a.x-b.x)<1e-4F && std::abs(a.y-b.y)<1e-4F &&
           std::abs(a.width-b.width)<1e-4F && std::abs(a.height-b.height)<1e-4F;
  };
  // Compare with a parallel runtime that stays in the original search.
  // No target-specific values or detector scheduling are needed to reproduce
  // trial-motion pollution, camera-history loss or loss-timer renewal.
  for (int scenario = 0; scenario < 8; ++scenario) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.motion_search_confidence_ms = 2500;
    config.recent_update_interval_ms = 10000;
    config.recent_probation_frames = scenario == 1 || scenario == 2 ? 2 : 32;
    FakeTracker tracker, reference_tracker;
    tracker.emit_recent_safe_roles = reference_tracker.emit_recent_safe_roles = true;
    NullDetectorAdapter detector;
    LongTermRuntime runtime(config, tracker, detector);
    LongTermRuntime reference(config, reference_tracker, detector);
    std::vector<std::uint8_t> pixels(640 * 480 * 3, 0);
    const ImageView image{pixels.data(), 640, 480, 640 * 3, 3};
    runtime.initialize(image, {100, 100, 20, 20}, 0, 0);
    reference.initialize(image, {100, 100, 20, 20}, 0, 0);
    RuntimeFrameResult expected;
    const auto camera_for = [&](int frame) -> std::optional<CameraTranslation> {
      if (scenario == 5 && frame == 17) return std::nullopt;
      return CameraTranslation{scenario == 4 && frame >= 17 ? 2U : 1U,
                               double(frame), 0, true};
    };
    const auto step = [&](int frame) {
      expected = reference.process_frame(image, frame, frame * 40, false, camera_for(frame));
      return runtime.process_frame(image, frame, frame * 40, false, camera_for(frame));
    };
    for (int frame = 1; frame <= 12; ++frame) {
      tracker.reliable_bbox = reference_tracker.reliable_bbox =
          BBox{100 + float(frame), 100, 20, 20};
      step(frame);
    }
    const auto trusted_bbox = runtime.controller().current_bbox();
    tracker.emit_reliable = reference_tracker.emit_reliable = false;
    step(13);
    tracker.emit_reliable = true;
    tracker.reliable_bbox = BBox{115, 99, 20, 20};
    step(14);
    const auto staged = step(15);
    expect_true(staged.output.reacquired && staged.output.template_probation_active,
                "rollback trajectory fixture stages recovery");
    tracker.reliable_bbox = BBox{114, 98, 20, 20};
    const auto provisional = step(16);
    expect_true(provisional.output.accepted && provisional.output.motion_update_valid &&
                    provisional.output.template_probation_active,
                "rollback trajectory fixture accepts a provisional moving measurement");
    if (scenario == 1) {
      const auto committed = step(17);
      expect_true(committed.output.template_transition_applied &&
                      committed.output.template_action == TemplateAction::kCommitRecent &&
                      !same_bbox(runtime.controller().current_bbox(), trusted_bbox),
                  "successful recovery keeps its new trusted state");
      tracker.emit_reliable = false;
      step(18);
      const auto after = step(19);
      expect_true(!after.plan.camera_motion_applied,
                  "successful commit cannot reuse the original loss camera model");
      continue;
    }
    if (scenario == 3 || scenario == 7) {
      const auto fail = [] { throw std::runtime_error("trial failure"); };
      if (scenario == 3) tracker.on_infer = fail;
      else tracker.on_commit_after_write = fail;
      bool threw = false;
      try { runtime.process_frame(image, 17, 680, false, camera_for(17)); }
      catch (const std::runtime_error&) { threw = true; }
      tracker.on_infer = tracker.on_commit_after_write = {};
      expect_true(threw && same_bbox(runtime.controller().current_bbox(), trusted_bbox) &&
                      same_bbox(tracker.committed_bbox, trusted_bbox),
                  "abandoned recovery restores trusted motion after infer or bbox-write exception");
      tracker.emit_reliable = false;
      const auto retry = step(17);
      expect_true(retry.plan.camera_motion_applied &&
                      same_bbox(retry.output.control_bbox, expected.output.control_bbox),
                  "failed frame is retryable with the original camera trajectory");
      if (retry.template_slot_revocation)
        runtime.acknowledge_template_slot_revocation(retry.template_slot_revocation->slot_id);
      continue;
    }
    int first_failure = 17;
    if (scenario == 6) {
      // Trial lasts longer than motion_max_dt_ms. Restoring a frozen object
      // without advancing it would silently lose part of the prediction.
      for (int frame = 17; frame <= 23; ++frame) step(frame);
      first_failure = 24;
    }
    tracker.reject_commit = scenario == 2;
    tracker.emit_reliable = scenario == 2;
    int rolled_back = 0;
    for (int frame = first_failure; frame < 40; ++frame) {
      const auto result = step(frame);
      if (!result.recovery_state_restored) continue;
      rolled_back = frame;
      const auto logged = make_tracking_log_row(result);
      expect_true(logged.search_scale == tracker.inferred_plans.back().search_scale &&
                      logged.hypothesis_source == tracker.inferred_plans.back().hypothesis_source,
                  "rollback telemetry retains the crop scale and source actually used for inference");
      expect_true(same_bbox(runtime.controller().current_bbox(), trusted_bbox) &&
                      same_bbox(tracker.committed_bbox, trusted_bbox),
                  "failed recovery restores pre-stage trusted geometry in controller and tracker");
      expect_true(!result.output.accepted && !result.output.motion_update_valid &&
                      result.output.tracking_phase == TrackingPhase::kSearching &&
                      near_bbox(result.output.control_bbox, expected.output.control_bbox) &&
                      result.output.motion_search_age_ms == expected.output.motion_search_age_ms,
                  "rollback frame publishes the original trajectory and loss age");
      break;
    }
    expect_true(rolled_back != 0, "failed recovery reaches an acknowledged rollback");
    if (rolled_back) {
      tracker.emit_reliable = false;
      const auto result = step(rolled_back + 1);
      expect_true(result.plan.camera_motion_applied == expected.plan.camera_motion_applied &&
                      near_bbox(result.plan.motion_predicted_bbox, expected.plan.motion_predicted_bbox),
                  "original search resumes with matching prediction including camera continuity breaks");
      expect_true(result.plan.motion_search_age_ms == expected.plan.motion_search_age_ms,
                  "a failed recovery cannot renew the original search budget");
    }
  }
}

void test_camera_history_requires_stable_recent_response() {
  using namespace nanotrack;
  for (int condition = 0; condition < 12; ++condition) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.recent_update_interval_ms = 10000;
    if (condition==8) {
      config.response_psr_drop_ratio=.40F;
      config.response_apce_drop_ratio=.60F;
      config.occlusion_peak_margin_drop=.04F;
    }
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    LongTermRuntime runtime(config, tracker, detector);
    std::vector<std::uint8_t> data(640*480*3, 0);
    ImageView image{data.data(), 640, 480, 640*3, 3};
    runtime.initialize(image, {100,100,20,20}, 0, 0);
    const int warm_frames = condition == 7 ? 2 : 12;
    for (int i=1; i<=warm_frames; ++i) {
      tracker.reliable_bbox = BBox{100+float(i),100,20,20};
      runtime.process_frame(image,i,i*40,false,CameraTranslation{1,double(i),0,true});
    }
    const auto frame = static_cast<std::uint64_t>(warm_frames+1);
    const auto time = static_cast<std::int64_t>(frame*40);
    const BBox box{100+float(frame),100,20,20};
    ResponseMetrics metrics{.92F,.90F,10.F,12.F,.20F};
    // Each reduction is below the ordinary entry threshold, but above its
    // existing half-threshold recovery band. Two votes affect history only.
    if (condition==0 || condition==2 || condition==3 || condition>=7) metrics.psr=8.5F;
    if (condition==1 || condition==2 || condition==4) metrics.apce=9.6F;
    if (condition==0 || condition==1 || condition==5 || condition>=7) metrics.peak_margin=.185F;
    tracker.observation_override = std::vector<TrackerObservation>{
        {frame,time,box,metrics,TemplateKind::kRecent,frame}};
    std::optional<CameraTranslation> camera=CameraTranslation{1,double(frame),0,true};
    if (condition==9) camera.reset();
    if (condition==10) camera->valid=false;
    if (condition==11) camera->x=std::numeric_limits<double>::quiet_NaN();
    const auto r=runtime.process_frame(image,frame,time,false,camera);
    expect_true(r.output.accepted && r.output.motion_update_valid &&
                    r.output.tracking_phase==TrackingPhase::kTracking &&
                    std::abs(runtime.controller().current_bbox().x-box.x)<.01F,
                "response history filter leaves ordinary accepted state and motion authorization intact");
    const bool held=condition<3;
    const bool admitted=!held && condition<9;
    expect_true(r.camera_history_response_held_bbox.has_value()==held,
                "held training geometry is separate from admitted samples for exact counterfactual replay");
    if (held) expect_true(r.camera_history_response_held_bbox->x==runtime.controller().current_bbox().x,
                          "held sample retains the actual committed center, not published geometry");
    expect_true(r.camera_history_response_held==held,
                "motion-only response hold is explicit in runtime telemetry");
    expect_true((make_tracking_log_row(r).note.find("CAMERA_HISTORY_RESPONSE_HELD")!=std::string::npos)==held,
                "motion-only response hold reaches saved frame logs");
    expect_true(r.camera_history_sample_bbox.has_value()==admitted,
                "two softened response metrics pause camera history; one metric or absent baseline does not");
    const auto note=make_tracking_log_row(r).note;
    expect_true((note.find("CAMERA_SAMPLE(bbox=")!=std::string::npos)==admitted,
                "frame trace reports only actually admitted camera samples");
  }
}

void test_camera_search_publishes_visible_extent() {
  using namespace nanotrack;
  for (int edge = 0; edge < 4; ++edge) {
    ControllerConfig config;
    config.motion_search_enabled = true;
    config.recent_update_interval_ms = 10000;
    config.accepted_center_smoothing_alpha = 1.F;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    FakeDetector detector;
    LongTermRuntime runtime(config, tracker, detector);
    std::vector<std::uint8_t> data(640*480*3,0);
    const ImageView image{data.data(),640,480,640*3,3};
    const BBox initial = edge == 0 ? BBox{26,100,20,20} :
                         edge == 1 ? BBox{100,26,20,20} :
                         edge == 2 ? BBox{594,100,20,20} : BBox{100,434,20,20};
    const float dx = edge == 0 ? -1.F : edge == 2 ? 1.F : 0.F;
    const float dy = edge == 1 ? -1.F : edge == 3 ? 1.F : 0.F;
    runtime.initialize(image, initial, 0, 0);
    for (int i = 1; i <= 12; ++i) {
      tracker.reliable_bbox = BBox{initial.x + dx*i, initial.y + dy*i, 20, 20};
      const auto out = runtime.process_frame(image, i, i*40, false,
          CameraTranslation{1,double(dx*i),double(dy*i),true});
      expect_true(out.output.accepted && out.output.motion_update_valid,
                  "edge projection fixture learns uncensored reliable history");
    }
    tracker.emit_reliable = false;
    runtime.process_frame(image,13,520,false,CameraTranslation{1,dx*13,dy*13,true});
    // Current camera movement carries the stable scene-relative target partly
    // past each edge, without providing a tracker observation.
    const auto partial = runtime.process_frame(image,14,560,false,
        CameraTranslation{1,dx*31,dy*31,true});
    const BBox raw{initial.x+dx*31,initial.y+dy*31,20,20};
    const auto visible = clip_bbox(raw,640,480);
    expect_true(partial.plan.camera_motion_applied && partial.plan.motion_prediction_confident &&
                    !partial.output.accepted && !partial.output.observation_valid,
                "edge projection remains a confident prediction, never an observation");
    expect_true(std::abs(partial.output.control_bbox.x-visible.x)<.01F &&
                    std::abs(partial.output.control_bbox.y-visible.y)<.01F &&
                    std::abs(partial.output.control_bbox.width-visible.width)<.01F &&
                    std::abs(partial.output.control_bbox.height-visible.height)<.01F &&
                    partial.output.control_valid,
                "control uses the visible intersection at every image edge");
    expect_true(partial.output.tracking_bbox.x == partial.output.control_bbox.x &&
                    partial.output.tracking_bbox.y == partial.output.control_bbox.y &&
                    partial.output.tracking_bbox.width == partial.output.control_bbox.width &&
                    partial.output.tracking_bbox.height == partial.output.control_bbox.height,
                "tracking and control publish the same visible prediction");
    expect_true(partial.plan.motion_predicted_bbox.width == 20 &&
                    partial.plan.motion_predicted_bbox.height == 20 &&
                    partial.plan.predicted_bbox.width == 20 && partial.plan.predicted_bbox.height == 20,
                "output clipping cannot shrink NanoTrack crop or candidate geometry");
    const auto outside = runtime.process_frame(image,15,600,false,
        CameraTranslation{1,dx*51,dy*51,true});
    expect_true(outside.plan.camera_motion_applied && outside.plan.motion_prediction_confident &&
                    !outside.output.control_valid && !outside.output.motion_control_authorized &&
                    outside.output.control_source == ControlSource::kNone &&
                    !outside.output.accepted && !outside.output.observation_valid,
                "a fully off-screen prediction cannot authorize a clamped edge control point");
    expect_true(outside.output.tracking_bbox.x == partial.output.tracking_bbox.x &&
                    outside.output.tracking_bbox.y == partial.output.tracking_bbox.y &&
                    outside.output.tracking_bbox.width == partial.output.tracking_bbox.width &&
                    outside.output.tracking_bbox.height == partial.output.tracking_bbox.height,
                "invalid off-screen output retains the last visible extent without jumping inward");
    const auto returned = runtime.process_frame(image,16,640,false,
        CameraTranslation{1,dx*31,dy*31,true});
    expect_true(returned.output.control_valid && !returned.output.accepted &&
                    returned.output.control_source == ControlSource::kMotionSearch,
                "a fresh prediction re-entering the image resumes prediction control without recovery");
  }
}

void test_camera_history_ignores_censored_centers() {
  using namespace nanotrack;
  const std::array<BBox,4> edge_boxes{{{0,100,20,20},{100,0,20,20},
                                      {620,100,20,20},{100,460,20,20}}};
  for (int variant=0;variant<8;++variant) {
    ControllerConfig config;
    config.motion_search_enabled=true;
    config.recent_update_interval_ms=10000;
    FakeTracker tracker; tracker.emit_recent_safe_roles=true;
    FakeDetector detector;
    LongTermRuntime runtime(config,tracker,detector);
    std::vector<std::uint8_t> data(640*480*3,0);
    const ImageView image{data.data(),640,480,640*3,3};
    BBox box=edge_boxes[variant%4], raw=box;
    if (variant>=4) {
      if (variant==4) {box.x=2;raw.width=22;}
      if (variant==5) {box.y=2;raw.height=22;}
      if (variant==6) {box.x=raw.x=618;raw.width=22;}
      if (variant==7) {box.y=raw.y=458;raw.height=22;}
    }
    runtime.initialize(image,box,0,0);
    for (std::uint64_t i=1;i<=12;++i) {
      tracker.observation_override=std::vector<TrackerObservation>{
          {i,static_cast<std::int64_t>(i*40),box,{.92F,.90F,10,12,.20F},TemplateKind::kRecent,i,raw}};
      const auto result=runtime.process_frame(image,i,i*40,false,CameraTranslation{1,0,0,true});
      expect_true(result.output.accepted && result.output.motion_update_valid,
                  "clipped history fixture retains otherwise accepted motion observations");
      expect_true(result.camera_history_clipped && !result.camera_history_sample_bbox,
                  "camera history records censorship without inventing an admitted sample");
    }
    tracker.observation_override=std::vector<TrackerObservation>{};
    runtime.process_frame(image,13,520,false,CameraTranslation{1,0,0,true});
    const auto result=runtime.process_frame(image,14,560,false,CameraTranslation{1,0,0,true});
    expect_true(!result.plan.camera_motion_applied,
                "clipped committed or raw boxes cannot establish camera-relative target velocity");
  }
}

void test_failed_acceptance_preserves_search_wait_credit() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_search_enabled=true;
  config.occlusion_min_reference_samples=3;
  config.suspicion_enter_ms=80;
  config.suspicion_clear_ms=80;
  config.uncertain_ms=120;
  config.search_reacquisition_min_age_ms=400;
  config.stable_frames_for_update=50;
  FakeTracker tracker; tracker.emit_recent_safe_roles=true;
  FakeDetector detector;
  LongTermRuntime runtime(config,tracker,detector,{2,9,{}});
  std::vector<std::uint8_t> data(320*240*3,0);
  const ImageView image{data.data(),320,240,320*3,3};
  const BBox box{70,50,30,30};
  const ResponseMetrics healthy{.98F,.96F,20,30,.28F};
  const ResponseMetrics degraded{.98F,.96F,11,16,.15F};
  runtime.initialize(image,box,0,0);
  const auto sample=[&](std::uint64_t id,const ResponseMetrics& metrics) {
    tracker.observation_override=std::vector<TrackerObservation>{
        {id,static_cast<std::int64_t>(id*40),box,metrics,TemplateKind::kRecent,id}};
    return runtime.process_frame(image,id,id*40);
  };
  for(std::uint64_t id=1;id<=3;++id) sample(id,healthy);
  for(std::uint64_t id=4;id<=6;++id) sample(id,degraded);
  for(std::uint64_t id=7;id<=8;++id) sample(id,healthy);
  tracker.on_commit=[] {throw std::runtime_error("injected accepted-box application failure");};
  bool threw=false;
  try {sample(9,healthy);} catch(const std::runtime_error&) {threw=true;}
  expect_true(threw,"fixture fails after controller accepted the clearing observation");
  tracker.on_commit={};
  tracker.observation_override=std::vector<TrackerObservation>{};
  for(std::uint64_t id=9;id<=14;++id) {
    const auto out=runtime.process_frame(image,id,id*40).output;
    expect_true(!out.accepted && !out.reacquired && out.recovery_wait_credit_ms==200,
                "failed acceptance cannot erase completed tentative waiting history");
    if(id==14) expect_true(std::string(out.recovery_reason)!="SEARCH_MIN_AGE",
                         "retry reaches eligibility without repeating the waiting budget");
  }
}

void test_long_loss_color_veto() {
  using namespace nanotrack;
  for (bool enabled : {false, true}) {
    ControllerConfig cfg;
    cfg.road3_vehicle_passage = enabled;
    cfg.guarded_visual_tracking_enabled = cfg.motion_search_enabled = true;
    cfg.road3_vehicle_occlusion_guard = cfg.recovery_requires_detector_support = true;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    cfg.unknown_response_grace_ms = 300;
    cfg.unknown_response_recovery_ms = 60;
    cfg.search_reacquisition_min_age_ms = 0;
    cfg.recovery_confirmation_required = 3;
    cfg.recent_update_interval_ms = 5000;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = tracker.reuse_safe = true;
    NullDetectorAdapter detector;
    LongTermRuntime runtime(cfg, tracker, detector, {-1, 3, {}});
    const BBox box{80, 64, 32, 32};
    tracker.reliable_bbox = tracker.weak_bbox = box;
    constexpr int stride = 200 * 3 + 16;
    std::vector<std::uint8_t> data(stride * 160, 90);
    const ImageView image{data.data(), 200, 160, stride, 3};
    // Equal luminance. Only the persistent chromatic signal changes.
    const auto paint = [&](int columns) {
      for (int y = 64; y < 96; ++y) {
        for (int x = 80; x < 112; ++x) {
          auto* pixel = data.data() + stride * y + 3 * x;
          pixel[0] = x < 80 + columns ? 30 : 90;
          pixel[1] = pixel[2] = x < 80 + columns ? 120 : 90;
        }
      }
    };
    paint(20);
    runtime.initialize(image, box, 0, 0);
    for (int i = 1; i <= 14; ++i)
      expect_true(runtime.process_frame(image, i, 100 * i).output.accepted, "warm colour history");
    tracker.emit_weak = true;
    const auto lost = runtime.process_frame(image, 15, 1500);
    expect_true(!lost.output.accepted, "unknown loss starts with a hard rejection");
    tracker.emit_weak = tracker.emit_reliable = false;
    for (int i = 16; i <= 18; ++i) runtime.process_frame(image, i, i * 100);
    tracker.emit_reliable = true;
    paint(6);
    const auto probe = runtime.process_frame(image, 19, 1900);
    expect_true(probe.plan.unknown_appearance_mismatch == enabled &&
                    !probe.output.accepted && !probe.output.reacquired &&
                    !probe.plan.vehicle_patch && !probe.patch_crop &&
                    probe.target_class.status == TargetClassStatus::kUnknown,
                "a persistent colour veto cannot establish a class or authorize recovery");
    if (!enabled) continue;
    expect_true(!probe.output.search_hint && probe.output.recovery_confirmation_hits == 0,
                "background must not advance confirmation");
    paint(20);
    for (int i = 20; i <= 22; ++i)
      expect_true(runtime.process_frame(image, i, i * 100).output.reacquired == (i == 22),
                  "a return after a veto needs a complete new sequence");
  }
}

void test_guarded_unknown_appearance() {
  using namespace nanotrack;
  enum Scenario { Blank, Replacement, Inverted, Brighter, Independent, Reset,
                  Sparse, LowContrast, Grace, Disabled, Known, Compatible };
  for (int scenario = Blank; scenario <= Compatible; ++scenario) {
    ControllerConfig config;
    config.guarded_visual_tracking_enabled = scenario != Disabled;
    config.motion_search_enabled = true;
    config.search_reacquisition_min_age_ms = 0;
    config.recovery_confirmation_required = 3;
    config.unknown_response_grace_ms = 300;
    config.unknown_response_recovery_ms = 60;
    config.unknown_suspect_min_failed_metrics = 3;
    config.recent_update_interval_ms = 5000;
    FakeTracker tracker;
    tracker.emit_recent_safe_roles = true;
    tracker.reuse_safe = scenario != Independent;
    NullDetectorAdapter detector;
    LongTermRuntime runtime(config, tracker, detector,
                            {scenario == Known ? 2 : -1, 9, {}});
    const BBox box{80, 64, 32, 32};
    tracker.reliable_bbox = tracker.weak_bbox = box;
    constexpr int stride = 200 * 3 + 16;
    std::vector<std::uint8_t> data(stride * 160, 0);
    const ImageView image{data.data(), 200, 160, stride, 3};
    const auto paint = [&](int left, int right) {
      for (int y = 64; y < 96; ++y)
        for (int x = 80; x < 112; ++x)
          std::fill_n(data.data() + stride * y + 3 * x, 3, x < 96 ? left : right);
    };
    paint(30, scenario == LowContrast ? 32 : 130);
    runtime.initialize(image, box, 0, 0);
    for (int i = 1; i <= 4; ++i) {
      if (scenario == Compatible && i == 2) paint(230, 150);
      else paint(30, scenario == LowContrast ? 32 : 130);
      const auto r = runtime.process_frame(image, i, i * (scenario == Sparse ? 30 : 150));
      expect_true(r.output.accepted && !r.plan.unknown_appearance_mismatch,
                  "ordinary tracking never vetoed by history");
    }
    if (scenario == Reset) runtime.initialize(image, box, 4, 600);
    const auto step = [&](int i) {
      return runtime.process_frame(image, i, (scenario == Sparse ? 120 : 600) + (i - 4) * 40);
    };
    if (scenario == Grace) {
      tracker.observation_override = std::vector<TrackerObservation>{
          {5, 640, box, {.90F, .8F, 3, 4, .02F}, TemplateKind::kRecent, 5}};
      expect_true(step(5).output.unknown_grace_active, "three weak metrics start grace");
      tracker.observation_override.reset();
      paint(108, 108);
      for (int i = 6; i <= 9; ++i) {
        const auto r = step(i);
        expect_true(r.plan.unknown_appearance_mismatch && r.output.unknown_grace_active &&
                        !r.output.accepted && r.output.unknown_grace_reliable_ms == 0,
                    "a reliable alias on blank background cannot clear grace");
      }
      paint(30, 130);
      step(10);
      step(11);
      expect_true(step(12).output.accepted, "matching views can clear grace normally");
      continue;
    }
    tracker.emit_weak = true;
    const auto lost = step(5);
    tracker.emit_weak = false;
    expect_true(lost.output.tracking_phase == TrackingPhase::kSearching,
                "hard rejection still starts search");
    if (scenario == Inverted) {
      tracker.emit_reliable = false;
      for (int i = 6; i < 14; ++i) step(i);
      tracker.emit_reliable = true;
    }
    const int first = scenario == Inverted ? 14 : 6;
    if (scenario == Blank) {
      expect_true(step(6).output.recovery_confirmation_hits == 1,
                  "first compatible candidate starts confirmation");
    }
    if (scenario == Replacement || scenario == Compatible) paint(230, 150);
    else if (scenario == Inverted) paint(130, 30);
    else if (scenario == Brighter) paint(120, 220);
    else paint(108, 108);
    const int next = first + (scenario == Blank);
    const auto r = step(next);
    const bool veto = scenario == Blank || scenario == Replacement || scenario == Inverted;
    expect_true(r.plan.unknown_appearance_mismatch == veto,
                "history veto eligibility for scenario " + std::to_string(scenario));
    if (!veto) continue;
    expect_true(!r.output.accepted && !r.output.reacquired && !r.output.search_hint &&
                    std::string(r.output.recovery_reason) == "UNKNOWN_APPEARANCE_MISMATCH",
                "contradictory aliases cannot maintain a search candidate");
    paint(30, 130);
    for (int j = 1; j <= 3; ++j) {
      const auto recovered = step(next + j);
      expect_true(!recovered.plan.unknown_appearance_mismatch &&
                      recovered.output.reacquired == (j == 3),
                  "true return needs three new hits following a contradictory view");
    }
  }
}


int main() {
  test_long_loss_color_veto();
  test_guarded_unknown_appearance();
  {
    using nanotrack::BBox;
    const auto center = nanotrack::detector_crop_roi(BBox{600, 300, 80, 60}, 1280, 720);
    const auto edge = nanotrack::detector_crop_roi(2.0F, 710.0F, 1280, 720);
    const auto small = nanotrack::detector_crop_roi(50.0F, 40.0F, 100, 80);
    expect_true(center.width == 416 && center.height == 416 &&
                    center.x == 432 && center.y == 122 &&
                    edge.x == 0 && edge.y == 304 &&
                    small.width == 100 && small.height == 80,
                "detector crops retain 416 pixels and shift inside frame edges");
  }
  test_failed_acceptance_preserves_search_wait_credit();
  test_recovery_rollback_restores_trusted_trajectory();
  test_camera_history_requires_stable_recent_response();
  test_camera_search_publishes_visible_extent();
  test_camera_history_ignores_censored_centers();
  test_camera_history_transaction_and_reset();
  using namespace nanotrack;
  test_tentative_recent_does_not_commit();
  test_suspected_inference_retry_restores_prediction();

  std::vector<std::uint8_t> pixels(200 * 120 * 3, 0);
  const ImageView image{pixels.data(), 200, 120, 200 * 3, 3};
  test_corroborated_velocity_history();
  test_corroborated_position_preserves_frozen_velocity(image);
  test_known_neighbor_cannot_recover(image);
  test_identity_refresh_without_display(image);
  test_visual_suspect_gate();
  test_vehicle_prediction_takeover();
  test_vehicle_coast_continuity();
  test_vehicle_coast_blend();
  test_vehicle_takeover_smoothing_history();
  test_visual_probe_corrob_requires_reliable_tracker_response();
  test_visual_probe_tracklet_supports_off_motion_target();
  test_recovery_probation_keeps_staged_head_during_suspicion();
  test_edge_support_is_current_unique_and_bounded();
  test_display_refresh_counts_on_suspicion_entry();
  test_detector_confirmed_safe_reanchor();
  test_visual_probe_preserves_pending_guard_detection();
  test_guarded_visual_miss_revocation();
  test_lower_band_visibility_veto();
  test_guard_confirmation_waits_one_frame_for_reliable_tracker(image);
  test_vehicle_shrink_detector_evidence(image);
  test_vehicle_scale_transition();
  test_vehicle_follow_return();
  test_vehicle_turn_outline();
  test_vehicle_trial_discard(image);
  test_vehicle_scale_inference_crops(image);
  test_suspected_detector_guard(image);
  test_suspected_guard_short_gap_bridge(image);
  test_display_hit_before_suspicion(image);
  test_delayed_display_guard_on_moving_target(image);
  test_tracking_size_detector_evidence(image);
  test_position_verified_detector_scale(image);
  test_detector_aligned_initialization(image);
  test_vehicle_return_probe();
  test_measured_vehicle_end();
  test_measured_vehicle_roi();
  test_vehicle_seed_calibration(image);
  test_road3_rider_initialization(image);
  test_continuous_instance_guide(image);
  test_detector_full_object_crop(image);
  test_suspected_detector_crop(image);
  test_tracking_safe_retry_opt_in(image);
  test_full_object_tracker_reanchor(image);
  test_instance_guide_prefetch(image);
  test_target_class_initialization(image);
  test_click_initialization_class_modes(image);
  test_target_class_session_config(image);
  test_frame_lifetime(image);
  test_visual_history_commit(image);
  test_adaptive_coast_execution(image);
  test_runtime_commits_stabilized_bbox(image);
  test_uncertain_runtime_cadence(image);
  test_motion_search_detector_failure_isolation(image);
  test_runtime_atomic_search_commit(image);
  test_ordinary_probation_preserves_reliable_recent(image);
  test_ordinary_probation_near_psr_dip(image);
  test_controller_rejects_stale_transition_acknowledgements();
  test_runtime_transition_failures(image);
  test_runtime_rolls_back_finished_frames(image);
  test_runtime_reports_unlogged_slot_revocations(image);
  test_runtime_target_class_recovery_requests(image);
  test_late_precoast_batches(image);
  test_probe_failure_and_same_frame_reselect(image);
  ControllerConfig config;
  FakeTracker tracker;
  FakeDetector detector;
  LongTermRuntime runtime(config, tracker, detector);
  runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  expect_true(tracker.initialized, "runtime initializes short-term tracker");

  RuntimeFrameResult result = runtime.process_frame(image, 1, 40);
  expect_true(tracker.infer_calls == 1,
              "one frame invokes exactly one short-term search operation");
  expect_true(result.observations.size() == 2 &&
                  result.observations[0].search_token ==
                      result.observations[1].search_token,
              "anchor and recent observations share one search token");
  expect_true(result.output.accepted && tracker.commit_calls == 1,
              "accepted controller output commits tracker state");

  tracker.emit_reliable = false;
  result = runtime.process_frame(image, 2, 80);
  expect_true(!result.output.accepted && tracker.commit_calls == 1,
              "unaccepted output cannot commit tracker state");

  tracker.emit_reliable = true;
  runtime.process_frame(image, 3, 120);
  result = runtime.process_frame(image, 4, 160);
  expect_true(result.output.accepted && !result.output.reacquired &&
                  result.output.accepted_observation_path ==
                      AcceptedObservationPath::kShortConfirmation &&
                  tracker.commit_calls == 2,
              "short confirmation commits exactly once without a recovery reset");

  FakeTracker template_tracker;
  NullDetectorAdapter null_detector;
  ControllerConfig template_config = config;
  template_config.accepted_center_smoothing_alpha = 0.35F;
  template_config.accepted_center_max_correction_ratio = 0.25F;
  template_config.max_center_distance = 100.0F;
  LongTermRuntime template_runtime(
      template_config, template_tracker, null_detector);
  template_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  template_tracker.on_infer = [&template_tracker]() {
    const SearchPlan& plan = template_tracker.inferred_plans.back();
    template_tracker.reliable_bbox = BBox{
        plan.predicted_bbox.x + 2.0F, plan.predicted_bbox.y,
        plan.predicted_bbox.width, plan.predicted_bbox.height};
  };
  for (int index = 1; index <= 15; ++index) {
    result = template_runtime.process_frame(image, index, index * 100);
  }
  expect_true(result.output.template_action == TemplateAction::kStageRecent &&
                  template_tracker.stage_calls == 1 &&
                  same_bbox(template_tracker.staged_bbox,
                            result.output.tracking_bbox) &&
                  !same_bbox(template_tracker.staged_bbox,
                             result.output.display_bbox),
              "runtime stages recent template at the fast tracking state");
  for (int index = 16; index <= 18; ++index) {
    result = template_runtime.process_frame(image, index, index * 100);
  }
  expect_true(result.output.template_action == TemplateAction::kCommitRecent &&
                  template_tracker.recent_commit_calls == 1,
              "runtime commits recent template after probation");

  FakeTracker rollback_tracker;
  LongTermRuntime rollback_runtime(config, rollback_tracker, null_detector);
  rollback_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  for (int index = 1; index <= 15; ++index) {
    rollback_runtime.process_frame(image, index, index * 100);
  }
  rollback_tracker.emit_reliable = false;
  result = rollback_runtime.process_frame(image, 16, 1600);
  expect_true(result.output.template_action == TemplateAction::kRollbackRecent &&
                  rollback_tracker.rollback_calls == 1,
              "runtime rolls recent template back on policy action");

  FakeTracker detector_tracker;
  FakeDetector active_detector;
  active_detector.enabled = true;
  LongTermRuntime detector_runtime(config, detector_tracker, active_detector, {1, 2, {}});
  detector_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  detector_tracker.emit_reliable = false;
  detector_runtime.process_frame(image, 1, 100);
  DetectorBatch immediate_batch;
  immediate_batch.source_frame_id = 2;
  immediate_batch.source_timestamp_ms = 1100;
  immediate_batch.candidates = {{BBox{60, 30, 20, 20}, 0.9F, 1}};
  active_detector.next_batch = immediate_batch;
  result = detector_runtime.process_frame(image, 2, 1100);
  expect_true(active_detector.submit_calls == 1 &&
                  result.output.detector_status == DetectorBatchStatus::kAccepted,
              "runtime submits and polls detector only when policy requests it");

  ControllerConfig recovery_config = config;
  recovery_config.uncertain_ms = 10;
  recovery_config.local_recovery_ms = 20;
  recovery_config.assisted_recovery_ms = 30;
  recovery_config.detector_interval_ms = 20;
  FakeTracker busy_tracker;
  FakeDetector busy_detector;
  busy_detector.enabled = true;
  LongTermRuntime busy_runtime(recovery_config, busy_tracker, busy_detector, {0, 1, {}});
  busy_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  busy_tracker.emit_reliable = false;
  busy_runtime.process_frame(image, 1, 10);
  RuntimeFrameResult submitted = busy_runtime.process_frame(image, 2, 50);
  expect_true(submitted.plan.request_detector &&
                  submitted.detector.request_submitted &&
                  submitted.detector.request_frame_id == 2,
              "ready detector records one accepted request identity");
  RuntimeFrameResult while_busy = busy_runtime.process_frame(image, 3, 80);
  expect_true(!while_busy.plan.request_detector &&
                  busy_detector.submit_calls == 1,
              "busy detector suppresses new controller requests");
  while_busy = busy_runtime.process_frame(image, 4, 110);
  expect_true(!while_busy.plan.request_detector &&
                  busy_detector.submit_calls == 1,
              "busy detector does not advance request identity over intervals");
  DetectorBatch delayed_batch;
  delayed_batch.source_frame_id = 2;
  delayed_batch.source_timestamp_ms = 50;
  delayed_batch.raw_candidate_count = 4;
  delayed_batch.filtered_candidate_count = 1;
  delayed_batch.timing = DetectorTiming{1.0F, 7.0F, 2.0F, 10.0F};
  delayed_batch.candidates = {{BBox{70, 35, 20, 20}, 0.8F, 0}};
  busy_detector.next_batch = delayed_batch;
  RuntimeFrameResult completed = busy_runtime.process_frame(image, 5, 140);
  expect_true(busy_detector.submit_calls == 1 &&
                  completed.output.detector_status == DetectorBatchStatus::kAccepted,
              "delayed batch keeps original request identity without resubmission");
  expect_true(completed.detector.batch_received &&
                  completed.detector.batch_frame_id == 2 &&
                  completed.detector.batch_age_ms == 90 &&
                  completed.detector.raw_candidate_count == 4 &&
                  completed.detector.filtered_candidate_count == 1 &&
                  completed.detector.timing.total_ms == 10.0F,
              "runtime exposes detector batch diagnostics without changing policy");

  FakeTracker stale_tracker;
  FakeDetector stale_detector;
  stale_detector.enabled = true;
  LongTermRuntime stale_runtime(recovery_config, stale_tracker, stale_detector, {0, 1, {}});
  stale_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  stale_tracker.emit_reliable = false;
  stale_runtime.process_frame(image, 1, 10);
  RuntimeFrameResult stale_submitted =
      stale_runtime.process_frame(image, 2, 50);
  expect_true(stale_submitted.detector.request_submitted,
              "slow detector replay submits the initial request");
  stale_runtime.process_frame(image, 3, 100);
  stale_runtime.process_frame(image, 4, 160);
  DetectorBatch stale_completion;
  stale_completion.source_frame_id = 2;
  stale_completion.source_timestamp_ms = 50;
  stale_completion.candidates = {{BBox{70, 35, 20, 20}, 0.9F, 0}};
  stale_detector.next_batch = stale_completion;
  RuntimeFrameResult stale_completed =
      stale_runtime.process_frame(image, 5, 220);
  expect_true(stale_detector.submit_calls == 1 &&
                  stale_completed.detector.batch_received &&
                  stale_completed.detector.batch_frame_id == 2 &&
                  stale_completed.detector.batch_age_ms == 170 &&
                  stale_completed.output.detector_status ==
                      DetectorBatchStatus::kStale &&
                  stale_completed.output.detector_candidates_queued == 0,
              "slow completion keeps original identity and is logged then discarded");

  FakeTracker error_tracker;
  FakeDetector error_detector;
  error_detector.enabled = true;
  LongTermRuntime error_runtime(recovery_config, error_tracker, error_detector, {0, 1, {}});
  error_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  error_tracker.emit_reliable = false;
  error_runtime.process_frame(image, 1, 10);
  error_detector.fail_next_poll = true;
  RuntimeFrameResult detector_error = error_runtime.process_frame(image, 2, 50);
  expect_true(!detector_error.detector.error.empty() &&
                  detector_error.detector.error ==
                      "fake detector inference failed" &&
                  error_tracker.infer_calls == 2,
              "detector poll failure is recorded while NanoTrack continues");
  RuntimeFrameResult after_error = error_runtime.process_frame(image, 3, 80);
  expect_true(!after_error.plan.request_detector &&
                  error_detector.submit_calls == 1 &&
                  error_tracker.infer_calls == 3,
              "disabled detector remains out of later NanoTrack frames");

  ControllerConfig display_config = config;
  display_config.adaptive_display_enabled = true;
  display_config.display_detector_refresh_enabled = true;
  FakeTracker display_tracker;
  FakeDetector display_detector;
  display_detector.enabled = true;
  display_detector.complete_immediately = true;
  LongTermRuntime display_runtime(display_config, display_tracker, display_detector,
                                  TargetClassRuntimeConfig{2, 9, {}});
  display_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  RuntimeFrameResult display_frame = display_runtime.process_frame(image, 1, 40);
  expect_true(!display_frame.plan.request_detector &&
                  display_frame.detector.request_submitted &&
                  display_frame.detector.request_purpose ==
                      DetectorRequestPurpose::kDisplayRefresh &&
                  display_frame.detector.batch_purpose ==
                      DetectorRequestPurpose::kDisplayRefresh,
              "normal tracking schedules a tagged display-only detector request");
  expect_true(display_frame.output.detector_status == DetectorBatchStatus::kNone &&
                  same_bbox(display_frame.output.tracking_bbox,
                            display_frame.output.control_bbox) &&
                  display_frame.output.control_valid,
              "display detector results never enter recovery or alter tracking/control");

  FakeTracker in_flight_tracker;
  FakeDetector in_flight_detector;
  in_flight_detector.enabled = true;
  in_flight_tracker.on_infer = [&]() {
    DetectorBatch batch;
    batch.source_frame_id = in_flight_detector.last_request.frame_id;
    batch.source_timestamp_ms = in_flight_detector.last_request.timestamp_ms;
    batch.purpose = in_flight_detector.last_request.purpose;
    in_flight_detector.next_batch = batch;
  };
  LongTermRuntime in_flight_runtime(display_config, in_flight_tracker,
                                   in_flight_detector, TargetClassRuntimeConfig{2, 9, {}});
  in_flight_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  const auto in_flight_frame = in_flight_runtime.process_frame(image, 1, 40);
  expect_true(in_flight_frame.detector.request_submitted &&
                  in_flight_frame.detector.batch_received &&
                  in_flight_frame.detector.batch_frame_id == 1 &&
                  in_flight_detector.poll_calls == 1 &&
                  in_flight_frame.output.detector_status == DetectorBatchStatus::kNone,
              "detector result completed during tracker inference is consumed in the same frame");

  ControllerConfig hold_config = config;
  hold_config.occlusion_reference_window = 3;
  hold_config.occlusion_hold_frames = 2;
  hold_config.uncertain_ms = 1000;
  hold_config.local_recovery_ms = 2000;
  hold_config.assisted_recovery_ms = 3000;
  FakeTracker hold_tracker;
  FakeDetector hold_detector;
  hold_detector.enabled = true;
  const TargetClassRuntimeConfig hold_target_class{4, 9, {}};
  LongTermRuntime hold_runtime(hold_config, hold_tracker, hold_detector, hold_target_class);
  hold_runtime.initialize(image, BBox{40, 30, 20, 20}, 0, 0);
  for (std::uint64_t frame = 1; frame <= 3; ++frame) {
    hold_runtime.process_frame(image, frame, static_cast<std::int64_t>(frame * 40));
  }
  hold_tracker.emit_reliable = false;
  hold_tracker.emit_weak = true;
  RuntimeFrameResult trigger = hold_runtime.process_frame(image, 4, 160);
  expect_true(trigger.output.occlusion_hold_triggered &&
                  trigger.output.occlusion_coast_age_frames == 1 &&
                  trigger.output.control_valid &&
                  hold_tracker.infer_calls == 4,
              "trigger frame still performs tracker inference");
  const int polls_before_hold = hold_detector.poll_calls;
  RuntimeFrameResult hold_one = hold_runtime.process_frame(image, 5, 200);
  expect_true(hold_one.tracker_skipped && hold_one.observations.empty() &&
                  hold_one.output.occlusion_coast_age_frames == 2 &&
                  hold_one.output.control_valid && hold_tracker.infer_calls == 4,
              "the remaining inclusive hold frame skips tracker inference");
  expect_true(hold_one.target_class.target_class_id == 4 &&
                  hold_one.output.target_class.target_class_id == 4,
              "runtime preserves established session class through skipped HOLD frames");
  expect_true(hold_detector.submit_calls == 0 &&
                  hold_detector.poll_calls == polls_before_hold + 1,
              "hold suppresses detector submit while continuing one poll per frame");
  RuntimeFrameResult resumed = hold_runtime.process_frame(image, 6, 240);
  expect_true(!resumed.tracker_skipped && !resumed.output.motion_control_authorized &&
                  !resumed.output.control_valid && hold_tracker.infer_calls == 5,
              "tracker resumes on the frame after the exact hold window");

  hold_runtime.initialize(image, BBox{40, 30, 20, 20}, 20, 800);
  hold_tracker.emit_reliable = true;
  hold_tracker.emit_weak = false;
  RuntimeFrameResult reinitialized = hold_runtime.process_frame(image, 21, 840);
  expect_true(!reinitialized.tracker_skipped && hold_tracker.infer_calls == 6,
              "explicit reinitialization clears runtime skip state");

  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "long-term runtime tests passed\n";
  return 0;
}
