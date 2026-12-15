#include "native_geometry.hpp"
#include "local_search.hpp"
#include "edge_prediction.hpp"
#include "recovery_growth.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
void test_crop_window() {
  // Use row padding so a crop cannot assume that width * 3 is the stride.
  std::vector<unsigned char> buffer(160 * 512);
  cv::Mat image(160, 161, CV_8UC3, buffer.data(), 512);
  cv::RNG rng(42);
  rng.fill(image, cv::RNG::UNIFORM, 0, 256);
  const cv::Scalar color(23.9, 54.2, 145.7);
  cv::Mat full;
  cv::copyMakeBorder(image, full, 500, 500, 500, 500, cv::BORDER_CONSTANT, color);
  for (int size : {32, 127, 160, 255, 417}) {
    for (int x : {-170, -1, 0, 17, 154}) {
      for (int y : {-96, 0, 42, 130}) {
        for (int output : {127, 255}) {
          const auto roi = full(cv::Rect(x + 500, y + 500, size, size));
          cv::Mat expected;
          cv::resize(roi, expected, cv::Size(output, output));
          const auto patch = nanotrack::precise::crop_window(image, x, y, size, output, color);
          check(patch.isContinuous() && patch.datastart != image.datastart &&
                    cv::norm(patch, expected, cv::NORM_INF) == 0,
                "crop-only padding must preserve every model input byte");
        }
      }
    }
  }
}

void test_edge_prediction() {
  using namespace nanotrack;
  ControllerConfig config;
  config.motion_max_dt_ms = 200;
  const auto run = [&](float psr, bool gap, bool ambiguous, float shift = 0) {
    EdgePrediction edge(config);
    RuntimeFrameResult result;
    result.target_class.target_class_id = 2;
    auto& out = result.output;
    out.motion_prediction_confident = true;
    out.control_bbox = {40, 40, 50, 50};
    result.adaptive_display.source = DisplayBoxSource::kSearchPredicted;
    for (int i = 0; i <= 11; ++i) {
      out.frame_id = i + (gap && i >= 4);
      out.timestamp_ms = i * 33;
      out.selected_template = TemplateKind::kRecent;
      out.tracking_phase = i < 4 ? TrackingPhase::kTracking : TrackingPhase::kSearching;
      out.quality = i < 4 ? QualityLevel::kReliable : QualityLevel::kRejected;
      out.accepted = i < 4;
      out.recovery_conflict = ambiguous && i == 4;
      const BBox box{40 + shift * i, 170.0F + i, 60.0F - i, 30.0F - i};
      result.observations.clear();
      if (i <= 4) {
        TrackerObservation recent{out.frame_id, out.timestamp_ms, box, {}, TemplateKind::kRecent, 1};
        recent.metrics.psr = i == 4 ? psr : 6;
        recent.edge_clip = TrackerObservation::EdgeClip{box, box, true};
        recent.decoded_bbox = box;
        result.observations.push_back(recent);
      }
      const bool published = edge.update(result, {200, 200});
      check(published == (psr >= 6 && !gap && !ambiguous && i >= 4 &&
                          i <= (shift < -2 ? 5 : 9)),
            "same-edge prediction is bounded and expires");
      if (published) {
        check(out.tracking_bbox.y == box.y && out.display_bbox.height == box.height &&
              out.control_bbox.y == 40 && !out.accepted && !out.control_valid,
              "prediction uses measured exit velocity without confirmation");
      }
    }
  };
  run(6, false, false);
  run(5, false, false);
  run(6, true, false);
  run(6, false, true);
  run(6, false, false, -1.25F);
  run(6, false, false, -5.0F);
}

void test_verification_crop() {
  using namespace nanotrack;
  SearchPlan plan;
  plan.tracking_phase = TrackingPhase::kSearching;
  plan.motion_predicted_bbox = {30, 35, 40, 40};
  plan.predicted_bbox = {29, 20, 44, 80};
  plan.recovery_probe = RecoveryCandidateKey{RecoveryCandidateSource::kDetector, 4, 1};
  plan.hypothesis_source = HypothesisSource::kDetector;
  plan.motion_prediction_confident = true;
  plan.detector_same_class_candidates = 1;
  const auto crop = [](const SearchPlan& p) {
    return RecoveryGrowth::verification_crop(p, {160, 160});
  };
  const auto sampled = crop(plan);
  check(sampled && sampled->x == 31 && sampled->y == 40 &&
        sampled->width == 40 && sampled->height == 40 &&
        plan.predicted_bbox.height == 80 && plan.motion_predicted_bbox.x == 30,
        "sample at the detector centre without rewriting verification or motion geometry");
  auto trial = plan;
  trial.predicted_bbox = {10, 29, 80, 44};
  check(crop(trial).has_value(), "excess width uses the same guard");
  for (const auto& box : {BBox{10, 10, 80, 80}, BBox{30, 30, 40, 55}, BBox{26, 20, 48, 85},
                          BBox{90, 20, 44, 80}, BBox{0, 20, 18, 80}}) {
    trial.predicted_bbox = box;
    check(!crop(trial), "exclude uniform scale, normal size, distant and clipped crops");
  }
  trial = plan;
  trial.detector_same_class_candidates = 2;
  check(!crop(trial), "multiple candidates retain their own scale");
  trial = plan;
  trial.detector_same_class_ambiguous = true;
  check(!crop(trial), "unresolved identity");
  trial = plan;
  trial.motion_prediction_confident = false;
  check(!crop(trial), "untrusted motion cannot determine scale");
  trial = plan;
  trial.tentative_visual_crop = plan.predicted_bbox;
  check(!crop(trial), "preserve a provisional visual crop");
  trial = plan;
  trial.recovery_motion_audit = true;
  check(!crop(trial), "preserve an independent motion audit");
  trial = plan;
  trial.recovery_probe.reset();
  check(!crop(trial), "only detector verification crops are eligible");
}

void test_scene_translation() {
  using namespace nanotrack;
  cv::RNG rng(42);
  cv::Mat before(160, 200, CV_8UC3), after;
  rng.fill(before, cv::RNG::UNIFORM, 10, 245);
  const BBox initial{60, 60, 32, 32}, moved{88, 60, 32, 32};
  const cv::Rect source(60, 60, 32, 32), destination(88, 60, 32, 32);
  AppearanceHistory history;
  auto warm = [&](const cv::Mat& image) {
    history.reset();
    for (int i = 1; i <= 18; ++i) {
      history.propose(image, initial, i, true);
      history.finish(true, true);
    }
  };
  const auto matches = [&](const cv::Mat& image, int id = 19) {
    history.propose(image, moved, id, true);
    return history.scene_support(image) == SceneSupport::kTranslation;
  };
  warm(before);
  const cv::Mat shift = (cv::Mat_<double>(2, 3) << 1, 0, 28, 0, 1, 0);
  cv::warpAffine(before, after, shift, before.size());
  check(matches(after) && matches(after), "a pan and its retry use the last accepted scene");
  check(!matches(after, 20), "a missing frame invalidates translation evidence");
  cv::Mat changed = after.clone();
  rng.fill(changed(destination), cv::RNG::UNIFORM, 10, 245);
  check(!matches(changed), "moving background cannot rescue a different target");
  cv::Mat neighbour = before.clone();
  before(source).copyTo(neighbour(destination));
  check(!matches(neighbour), "a lookalike on a static background cannot confirm motion");
  history.propose(after, moved, 19);
  check(history.scene_support(after) == SceneSupport::kNone,
        "plain appearance checks do not supply context");
  history.propose(before, initial, 19, true);
  check(history.scene_support(before) == SceneSupport::kPosition,
        "matching the original position cannot establish translation");
  cv::Mat changed_background = before.clone();
  rng.fill(changed_background, cv::RNG::UNIFORM, 10, 245);
  before(source).copyTo(changed_background(source));
  history.propose(changed_background, initial, 19, true);
  check(history.scene_support(changed_background) == SceneSupport::kNone,
        "the same target without consistent surroundings supplies no scene evidence");
  check(matches(after), "retries did not replace accepted context");
  history.finish(false, false);
  check(!matches(after), "a replacement resets context");
  cv::Mat flat(before.size(), before.type(), cv::Scalar::all(100));
  before(source).copyTo(flat(source));
  warm(flat);
  cv::warpAffine(flat, after, shift, before.size());
  check(!matches(after), "a textureless road is inconclusive");
}

void test_recovery_growth() {
  using namespace nanotrack;
  SearchPlan plan;
  plan.tracking_phase = TrackingPhase::kSearching;
  plan.motion_predicted_bbox = {30, 30, 40, 40};
  plan.predicted_bbox = {28, 28, 44, 44};
  plan.recovery_probe = RecoveryCandidateKey{RecoveryCandidateSource::kDetector, 4, 1};
  check(!RecoveryGrowth::from(plan), "a first detection is not a verified probe");
  plan.search_hint.emplace();
  plan.search_hint->used = true;
  const auto growth = RecoveryGrowth::from(plan);
  check(growth.has_value(), "subsequent full-object verification");
  const BBox box{26, 26, 48, 48};
  const std::vector<float> old{1, 2};
  std::vector<float> fresh{3, 2};
  check(growth->blend(box, {100, 100}, old, fresh) && fresh[0] == 1.5F &&
        old[0] == 1 && fresh[1] == 2, "only the new feature is mixed");
  for (const auto& b : {BBox{0, 26, 48, 48}, BBox{26, 26, 48, 40},
                        BBox{26, 22, 48, 58}, BBox{16, 16, 68, 68}}) {
    check(!growth->blend(b, {100, 100}, old, fresh) && fresh[0] == 1.5F,
          "reject clipped, single-axis, deformed or extreme changes");
  }
  fresh = {2, -1};
  check(!growth->blend(box, {100, 100}, old, fresh) && fresh[0] == 2,
        "unrelated features are not mixed");
  plan.detector_same_class_ambiguous = true;
  check(!RecoveryGrowth::from(plan), "skip ambiguous candidates");
  plan.detector_same_class_ambiguous = false;
  plan.tracking_phase = TrackingPhase::kTracking;
  check(!RecoveryGrowth::from(plan), "ordinary updates are independent");
}

void test_measured_shape() {
  using namespace nanotrack;
  NativeGeometry geometry;
  geometry.enable_measured_shape(ControllerConfig{});
  const BBox trusted{60, 60, 40, 40};
  const auto run = [&](int frame, BBox raw, bool edge = false, bool accepted = true) {
    ControllerOutput out;
    out.frame_id = frame;
    out.tracking_phase = TrackingPhase::kTracking;
    out.selected_template = TemplateKind::kRecent;
    out.observation_present = true;
    out.quality = QualityLevel::kReliable;
    out.tracking_bbox = out.control_bbox = out.display_bbox = out.bbox = trusted;
    out.accepted = accepted;
    TrackerObservation recent{out.frame_id, frame * 33, trusted, {}, TemplateKind::kRecent, 4};
    recent.decoded_bbox = raw;
    if (edge) recent.edge_clip = TrackerObservation::EdgeClip{
        {raw.x, raw.y, raw.width, 40}, {61, 132, 38, 28}, true};
    geometry.propose(out.frame_id, 4, {80, 80, raw.width, raw.height});
    check(geometry.finish(out, {recent}, trusted, {160, 160}), "selected measurement");
    return out;
  };
  geometry.initialize(trusted);
  run(1, trusted);
  const auto turn = run(2, {56, 64, 44, 36});
  check(turn.tracking_bbox.width == 44 && turn.tracking_bbox.height == 36 &&
        turn.tracking_bbox.x == 58 && turn.tracking_bbox.y == 62 &&
        turn.control_bbox.width == 40 && turn.display_bbox.width == 40,
        "recover opposite changes about the existing tracking center");
  check(run(3, {52, 67, 56, 34}).tracking_bbox.width == 40, "large area change");
  run(4, trusted, false, false);
  check(run(5, {56, 64, 44, 36}).tracking_bbox.width == 40, "cannot follow rejection");
  geometry.initialize(trusted);
  run(6, {61, 132, 38, 28}, true);
  const auto clipped = run(7, {62, 134, 36, 26}, true);
  check(clipped.tracking_bbox.width == 36 && clipped.display_bbox.width == 40 &&
        clipped.tracking_bbox.height == 40 && clipped.control_bbox.width == 40 &&
        clipped.bbox.width == 40, "trim only the tracking extent, never the detector envelope");
  check(run(8, {61, 133, 38, 27}, true).tracking_bbox.width == 40,
        "intact dimension is no longer shrinking");
  check(run(10, {62, 134, 36, 26}, true).tracking_bbox.width == 40,
        "ignore nonadjacent evidence");
}

void test_local_search_prediction() {
  using namespace nanotrack;
  ControllerConfig config;
  LocalSearch search(config);
  RuntimeFrameResult result;
  result.target_class.target_class_id = 2;
  const BBox motion{48, 48, 32, 32};
  result.plan.motion_predicted_bbox = motion;
  auto& out = result.output;
  out.tracking_phase = TrackingPhase::kTracking;
  out.accepted = true;
  out.selected_template = TemplateKind::kRecent;
  out.quality = QualityLevel::kReliable;
  TrackerObservation recent;
  recent.template_kind = TemplateKind::kRecent;
  recent.decoded_bbox = motion;
  result.observations.push_back(recent);
  cv::Mat target(32, 32, CV_8UC3);
  cv::RNG random(1234);
  random.fill(target, cv::RNG::UNIFORM, 0, 256);
  cv::Mat frame(128, 128, CV_8UC3, cv::Scalar::all(20));
  target.copyTo(frame(cv::Rect(48, 48, 32, 32)));
  const auto run = [&](int i) {
    out.frame_id = result.observations.front().frame_id = i;
    out.timestamp_ms = i * 33;
    return search.update(frame, result);
  };
  for (int i = 0; i < 18; ++i) check(!run(i), "tracking only collects references");
  out.tracking_phase = TrackingPhase::kSearching;
  out.accepted = false;
  out.motion_prediction_confident = true;
  out.control_bbox = out.tracking_bbox = motion;
  out.display_bbox = {50, 50, 28, 28};
  frame.setTo(cv::Scalar::all(20));
  target.copyTo(frame(cv::Rect(64, 48, 32, 32)));
  target.copyTo(frame(cv::Rect(32, 48, 32, 32)));
  check(!run(18), "two equally convincing objects are ambiguous");
  frame(cv::Rect(32, 48, 32, 32)).setTo(cv::Scalar::all(20));
  const auto first = run(19);
  check(first && !first->confirmed, "require a second, consistent location");
  search.publish(*first, result, frame.size());
  check(out.tracking_bbox.x == 48, "a single peak cannot move the prediction");
  const auto second = run(20);
  check(second && second->confirmed, "two unique matches agree");
  search.publish(*second, result, frame.size());
  check(out.tracking_bbox.x == 64 && out.display_bbox.x == 66 && out.bbox.x == 66 &&
        out.display_bbox.width == 28 && out.control_bbox.x == 48 &&
        !out.accepted && !out.reacquired && !out.control_valid &&
        out.tracking_phase == TrackingPhase::kSearching &&
        result.adaptive_display.source == DisplayBoxSource::kSearchAppearance,
        "publish only the prediction center, never a recovery or control decision");
  out.motion_prediction_confident = false;
  check(!run(21), "no estimate without a trusted search neighborhood");
  out.motion_prediction_confident = true;
  const auto again = run(22);
  check(again && !again->confirmed, "a gap breaks visual confirmation");
  out.reacquired = true;
  check(!run(23), "fresh identity discards all pre-search history");
  out.reacquired = false;
  check(!run(24), "cannot borrow a previous target's appearance");
  // A newly emerging target is eligible only in the direction of motion.
  const auto directional = [&](int dx, int dy, bool forward, bool duplicate,
                               bool history = false, bool second_bad = false) {
    LocalSearch parts(config, true, history);
    RuntimeFrameResult r;
    r.target_class.target_class_id = 2;
    r.plan.motion_predicted_bbox = motion;
    auto& o = r.output;
    o.tracking_phase = TrackingPhase::kTracking;
    o.quality = QualityLevel::kReliable;
    o.selected_template = TemplateKind::kRecent;
    o.accepted = true;
    r.observations.push_back(recent);
    cv::Mat image(128, 128, CV_8UC3, cv::Scalar::all(20));
    target.copyTo(image(cv::Rect(48, 48, 32, 32)));
    for (int i = 0; i < 18; ++i) {
      r.observations.front().frame_id = o.frame_id = i;
      o.timestamp_ms = i * 33;
      if (history) {
        target.copyTo(image(cv::Rect(48, 48, 32, 32)));
        if (i == 10 || (second_bad && i == 9)) image.setTo(cv::Scalar::all(20));
      }
      parts.update(image, r);
    }
    o.frame_id = 18;
    o.timestamp_ms += 33;
    o.tracking_phase = TrackingPhase::kSearching;
    o.accepted = false;
    o.motion_prediction_confident = true;
    o.motion_velocity_x = forward ? dx : -dx;
    o.motion_velocity_y = forward ? dy : -dy;
    image.setTo(cv::Scalar::all(20));
    target.copyTo(image(cv::Rect(48 + dx, 48 + dy, 32, 32)));
    if (duplicate) target.copyTo(image(cv::Rect(48 - dx, 48 - dy, 32, 32)));
    const auto proposal = parts.update(image, r);
    return proposal && proposal->confirmed &&
        (history ? proposal->history_consensus : proposal->part_consensus);
  };
  check(directional(16, 0, true, false, true),
        "four older samples locate the target despite recent contamination");
  check(!directional(16, 0, false, false, true) &&
        !directional(0, 16, true, true, true) &&
        !directional(16, 0, true, false, true, true),
        "history requires forward displacement and two unambiguous pairs");
  check(directional(16, 0, true, false) && directional(0, -16, true, false),
        "parts align along the dominant motion axis");
  check(!directional(16, 0, false, false) && !directional(0, 16, true, true),
        "do not project backwards or across ambiguous peaks");
}

void test_sparse_loss() {
  using namespace nanotrack;
  const BBox original{0, 0, 32, 32};
  cv::Mat anchor(32, 32, CV_8UC3, cv::Scalar::all(0));
  cv::RNG random(72);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      if (random.uniform(0, 100) < 40) anchor.at<cv::Vec3b>(y, x) = cv::Vec3b::all(255);
  // The dark histogram bin overlaps, but the bright corners disappear.
  cv::Mat noise(32, 32, CV_8UC1), background;
  random.fill(noise, cv::RNG::UNIFORM, 0, 6);
  cv::cvtColor(noise, background, cv::COLOR_GRAY2BGR);
  const auto run = [&](float ratio, float last_height, const cv::Mat& start) {
    AppearanceHistory history(3, ratio, .97F);
    for (int i = 1; i <= 18; ++i) {
      check(!history.propose(start, original, i), "sparse warmup");
      history.finish(true, true);
    }
    check(!history.propose(background, {0, 0, 32, 26}, 19), "one dip cannot hold");
    history.finish(true, true);
    const bool veto = history.propose(background, {0, 0, 32, last_height}, 20);
    history.finish(true, !veto);
    if (veto) {
      for (int i = 21; i <= 23; ++i) {
        check(history.propose(start, original, i) == (i < 23),
              "sparse veto releases on sustained support");
        history.finish(true, i == 23);
      }
    }
    return veto;
  };
  check(!run(0, 22, anchor), "color agreement alone preserves ordinary tracking");
  check(!run(.85F, 26, anchor), "a stable dimension cannot start a sparse hold");
  check(!run(.85F, 22, cv::Mat::zeros(32, 32, CV_8UC3)),
        "a flat patch does not establish loss");
  check(run(.85F, 22, anchor), "sustained contraction and loss of every corner");
}

void test_appearance_history() {
  using namespace nanotrack;
  const BBox region{0, 0, 32, 32};
  cv::Mat target(32, 32, CV_8UC3), other(32, 32, CV_8UC3);
  cv::RNG rng(42);
  rng.fill(target, cv::RNG::UNIFORM, 0, 70);
  rng.fill(other, cv::RNG::UNIFORM, 160, 255);
  AppearanceHistory history(3);
  const auto warm = [&] {
    history.reset();
    for (int i = 1; i <= 18; ++i) {
      check(!history.propose(target, region, i), "history warmup");
      history.finish(true, true);
    }
  };
  warm();
  check(!history.propose(other, region, 19) && !history.propose(other, region, 19),
        "one novel frame and its retry are not independent");
  history.finish(true, true);
  check(history.propose(other, region, 20), "consecutive appearance loss");
  history.finish(true, false);
  for (int i = 21; i <= 23; ++i) {
    check(history.propose(target, region, i) == (i < 23), "require consecutive matches");
    history.finish(true, i == 23);
  }
  warm();
  check(!history.propose(other, region, 19), "first mismatch");
  history.finish(true, false);
  check(!history.propose(other, region, 20), "unrelated suspicion resets the window");
  warm();
  history.propose(other, region, 19);
  history.finish(true, true);
  check(!history.propose(other, region, 21), "missing frames cannot confirm a change");
  history.finish(false, false);
  check(!history.propose(other, region, 22), "search or replacement resets appearance");
  warm();
  const cv::Mat brighter = target + cv::Scalar(120, 120, 120);
  for (int i = 19; i <= 20; ++i) {
    check(!history.propose(brighter, region, i), "stable texture despite illumination change");
    history.finish(true, true);
  }
}
}  // namespace

int main() {
  test_crop_window();
  test_appearance_history();
  test_edge_prediction();
  test_verification_crop();
  test_scene_translation();
  test_recovery_growth();
  test_measured_shape();
  test_local_search_prediction();
  test_sparse_loss();
  using namespace nanotrack;
  NativeGeometry geometry;
  const BBox seed{590, 440, 78, 86};
  geometry.initialize(seed);
  check(geometry.state().center_x == 628.5 && geometry.state().center_y == 482.5,
        "initialization uses the pixel-center convention");
  SearchPlan plan;
  plan.tracking_phase = TrackingPhase::kTracking;
  check(!geometry.eligible(plan), "secondary probes must use their own crops");
  plan.primary_tracking_crop = true;
  check(geometry.eligible(plan), "ordinary primary tracking");
  plan.template_run_mode = TemplateRunMode::kRecentAndSafe;
  plan.tracking_phase = TrackingPhase::kSuspected;
  check(geometry.eligible(plan), "same-frame safe retry");
  plan.motion_predicted_bbox = seed;
  TrackerObservation jump{9, 300, {680, 430, 78, 86}, {}, TemplateKind::kRecent, 12};
  jump.metrics.psr = 3.9F;
  check(!geometry.reject_weak_jump(plan, jump, true), "guard defaults to disabled");
  geometry.guard_weak_jumps(4.0F, 0.75F);
  check(geometry.reject_weak_jump(plan, jump, true), "one weak response at a distant location");
  check(!geometry.reject_weak_jump(plan, jump, false), "independent Safe must be evaluated");
  jump.metrics.psr = 4.0F;
  check(!geometry.reject_weak_jump(plan, jump, true), "weak PSR boundary is inclusive for passing");
  jump.metrics.psr = 3.0F;
  plan.tracking_phase = TrackingPhase::kTracking;
  check(!geometry.reject_weak_jump(plan, jump, true), "normal tracking cannot be vetoed");
  {
    auto risk = geometry;
    ControllerOutput prior;
    prior.frame_id = 8;
    prior.tracking_phase = TrackingPhase::kTracking;
    prior.selected_template = TemplateKind::kRecent;
    prior.accepted = prior.observation_present = true;
    plan.frame_id = 9;
    const auto prepare = [&](const char* reason) {
      prior.motion_gate_reason = reason;
      risk.propose(8, 11, {628.5, 482.5, 78, 86});
      check(risk.finish(prior, {{8, 267, seed, {}, TemplateKind::kRecent, 11}}, seed),
            "selected adjacent primary frame");
    };
    prepare("RESPONSE_RISK_ONLY");
    check(!risk.reject_weak_jump(plan, jump, true), "one risk alone is insufficient");
    prepare("RESPONSE_AND_INNOVATION_RISK");
    check(risk.reject_weak_jump(plan, jump, true), "joint risk precedes first distant weak jump");
    check(!risk.reject_weak_jump(plan, jump, false), "allow independent Safe evidence");
    plan.frame_id = 10;
    check(!risk.reject_weak_jump(plan, jump, true), "joint risk expires after one frame");
    plan.frame_id = 9;
    risk.initialize(seed);
    check(!risk.reject_weak_jump(plan, jump, true), "new target clears prior risk");
  }
  plan.tracking_phase = TrackingPhase::kSuspected;
  plan.motion_predicted_bbox = jump.bbox;
  check(!geometry.reject_weak_jump(plan, jump, true), "motion explains a rapid movement");
  jump.bbox = seed;
  check(!geometry.reject_weak_jump(plan, jump, true), "visual continuity survives stale motion");
  plan.visual_occlusion_search = true;
  check(!geometry.eligible(plan), "visual search");
  plan.visual_occlusion_search = false;
  plan.search_scale = 2.0F;
  check(!geometry.eligible(plan), "expanded crop");
  plan.search_scale = 1.0F;
  plan.detector_candidate_id = 0;
  check(!geometry.eligible(plan), "explicit detector candidate");
  plan.detector_candidate_id.reset();
  plan.template_run_mode = TemplateRunMode::kStagedAndRecent;
  check(!geometry.eligible(plan), "probation");

  ControllerOutput output;
  output.frame_id = 9;
  output.tracking_phase = TrackingPhase::kSuspected;
  output.selected_template = TemplateKind::kRecent;
  output.observation_present = true;
  const BBox committed{10, 20, 30, 40};
  const precise::State first{101, 201, 30, 40};
  const precise::State retry{102.00000001, 202.00000001, 35.2, 46.3};
  std::vector<TrackerObservation> observations{
      {9, 300, seed, {}, TemplateKind::kRecent, 2}};
  geometry.propose(9, 1, first);
  geometry.propose(9, 2, retry);
  check(geometry.state().center_x == 628.5, "proposals must not advance committed state");
  check(geometry.finish(output, observations, committed), "retained recent observation");
  check(geometry.state().center_x == retry.center_x && geometry.state().width == retry.width,
        "carry the precise state without converting through a published box");
  plan.tracking_phase = TrackingPhase::kTracking;
  plan.motion_predicted_bbox = committed;
  check(geometry.reject_weak_jump(plan, jump, true), "public suspicion precedes internal mode");
  check(!output.accepted && !output.control_valid, "provisional tracking cannot authorize control");
  geometry.propose(9, 1, first);
  check(!geometry.finish(output, observations, committed) &&
        geometry.state().center_x == 25, "replaced observation must rebase");
  geometry.propose(8, 2, first);
  check(!geometry.finish(output, observations, committed), "discard interrupted frame");
  geometry.propose(9, 2, first);
  output.tracking_phase = TrackingPhase::kSearching;
  check(!geometry.finish(output, observations, committed), "search resets provisional state");
  geometry.propose(9, 2, first);
  output.tracking_phase = TrackingPhase::kTracking;
  output.observation_present = false;
  check(!geometry.finish(output, observations, committed), "excluded response cannot advance state");
  output.observation_present = true;
  geometry.propose(9, 2, first);
  output.reacquired = true;
  check(!geometry.finish(output, observations, committed), "recovery rebase");
  geometry.propose(9, 2, first);
  geometry.initialize(seed);
  check(!geometry.reject_weak_jump(plan, jump, true), "initialization clears prior suspicion");
  output.reacquired = false;
  check(!geometry.finish(output, observations, committed), "new target clears proposals");

  const precise::State edge{100, 90, 40, 40};
  check(!geometry.edge_clip(edge, 200, 100), "initialization supplies no accepted neighbor");
  geometry.propose(9, 2, edge);
  check(geometry.finish(output, observations, committed) &&
        !geometry.edge_clip(edge, 200, 100), "provisional state cannot relax size checks");
  output.accepted = true;
  geometry.propose(9, 2, edge);
  check(geometry.finish(output, observations, committed), "accepted edge state");
  const auto clip = geometry.edge_clip(edge, 200, 100);
  check(clip && clip->prior_truncated && clip->prior_visible.height == 30 && clip->uncut.height == 40,
        "retain the actual visible extent separately from the decoded height");
  check(!geometry.edge_clip({100, 100, 40, 40}, 200, 100) &&
        !geometry.edge_clip({100, 80, 40, 40}, 200, 100),
        "center must stay inside and the box must cross an edge");
  geometry.initialize(seed);
  check(!geometry.edge_clip(edge, 200, 100), "new target clears edge history");

  const cv::Mat frame(5, 5, CV_8UC3, cv::Scalar(2, 4, 6));
  const auto patch = precise::crop(frame, 0, 0, 3, 3, cv::Scalar(1.9, 3.7, 5.5));
  check(patch.at<cv::Vec3b>(0, 0) == cv::Vec3b(1, 3, 5), "truncate border channels");
  check(precise::python_round(2.5) == 2 && precise::python_round(3.5) == 4,
        "ties to even");
  std::vector<float> cls(450), loc(900, 32.0F);
  cls[225 + 112] = 5.0F;
  const auto decoded = precise::decode(cls, loc, first, 1.0, 1920, 1080);
  check(decoded.state.center_x == first.center_x && decoded.state.center_y == first.center_y,
        "centered head has zero displacement");
  check(decoded.metrics.raw_score == decoded.score && decoded.score > 0.99F &&
        decoded.metrics.psr > 0 && decoded.metrics.apce > 0 && decoded.metrics.peak_margin > 0,
        "geometry and quality come from the same response map");
  std::cout << "native geometry checks passed\n";
}
