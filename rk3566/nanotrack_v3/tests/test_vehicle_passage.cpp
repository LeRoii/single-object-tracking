#include "vehicle_end.hpp"
#include "vehicle_passage.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace nanotrack;
int failures = 0;
void check(bool value, const char* description) {
  if (!value) {
    std::cerr << "FAIL: " << description << '\n';
    ++failures;
  }
}

void contraction_tests() {
  for (int dir : {-1, 1}) {
    VehicleMotionHistory short_body, load;
    for (int i = 0; i < 36; ++i) {
      const float dx = std::max(0, i - 31) * 4.F;
      short_body.observe(i * 40, {800.F + dir * i * 12 + .5F * dx,
                                   240.F + 3 * i, 160 - dx, 90});
      load.observe(i * 40, {900.F + dir * i * 16 + dx, 190, 300 - 2 * dx, 100});
    }
    const BBox raw{800.F + dir * (36 * 12 - 42) + 14, 328, 132, 90};
    auto fit = short_body.occluded_trend(1440, raw, -.14F, -.15F, false, false, true, true);
    check(fit && fit->velocity_evidence_timestamp_ms == 640 &&
              std::abs(fit->velocity_x - dir * 300) < .1F &&
              std::abs(fit->velocity_y - 75) < .1F &&
              !short_body.occluded_trend(1440, raw, -.14F, -.15F, false, false, true) &&
              !short_body.occluded_trend(1440, raw, -.04F, -.05F, false, false, true, true) &&
              !short_body.occluded_trend(1440, raw, -.14F, -.15F, false, true, true, true),
          "falling response, class, two-axis lag and contraction are all necessary");
    const BBox flat{900.F + dir * (36 * 16 - 60) + 20, 209, 260, 100};
    fit = load.occluded_trend(1440, flat, -.14F, -.15F, false, true, true, true);
    check(fit && fit->velocity_evidence_timestamp_ms == 1080 &&
              std::abs(fit->velocity_x - dir * 400) < .1F &&
              !load.occluded_trend(1440, flat, -.14F, -.15F, false, true, true) &&
              !load.occluded_trend(1440, flat, -.14F, -.15F, false, true, false, true),
          "unclassified long loads use their stable span only with both options");
  }
}

void painted_extent_tests() {
  constexpr int width = 640, height = 320, pitch = width * 3 + 16;
  std::vector<std::uint8_t> data(pitch * height, 94);
  const ImageView frame{data.data(), width, height, pitch, 3};
  const BBox load{120, 90, 320, 100}, swollen{80, 48, 393, 185};
  PaintedExtent fit;
  fit.initialize(frame, load);
  check(!fit.active(), "neutral references cannot trim");
  auto fill = [&](int channel) {
    std::fill(data.begin(), data.end(), 94);
    for (int y = 96; y < 164; ++y)
      for (int x = 134; x < 425; ++x) data[y * pitch + x * 3 + channel] = 203;
  };
  fill(0);
  fit.initialize(frame, load);
  auto b = fit.fit(frame, swollen);
  check(fit.active() && !fit.fit(frame, load) && b && b->x >= swollen.x &&
            b->y >= swollen.y && b->x + b->width <= swollen.x + swollen.width &&
            b->y + b->height <= swollen.y + swollen.height &&
            std::abs(b->width - load.width) < 24 && std::abs(b->height - load.height) < 12 &&
            std::abs(b->y - load.y) < 10, "same paint can shrink an inflated observation");
  fill(1);
  check(!fit.fit(frame, swollen) && !fit.fit({}, swollen), "wrong hue or absent frame abstains");
  fit.initialize(frame, {120, 90, 200, 100});
  check(!fit.active(), "reset between targets and exclude short seeds");
  fit.initialize({data.data(), width, height, pitch, 1}, load);
  check(!fit.active(), "channel mismatch cannot read a colour signature");

  const BBox partial{120, 90, 248, 100};
  check(measured_vehicle_end(frame, load, partial) &&
            !measured_vehicle_end(frame, load, {120, 90, 302, 100}) &&
            !measured_vehicle_end(frame, load, {148, 90, 248, 100}) &&
            !measured_vehicle_end(frame, load, {120, 119, 248, 100}) &&
            !measured_vehicle_end({}, load, partial),
        "a short aligned detection must omit a coloured end");
  std::fill(data.begin(), data.end(), 94);
  check(!measured_vehicle_end(frame, load, partial), "plain road cannot establish a longer body");
}

void direct_exit_tests() {
  for (bool right : {false, true}) {
    const auto box = [=](float distance, float width = 100) {
      return BBox{right ? 800 - distance - width : distance, 110, width, 50};
    };
    VehicleBoundaryWindow window;
    VehicleLateralExit exit;
    const float vx = right ? 150.F : -150.F;
    window.approach(box(10), 60, vx, 0, {800, 360});
    window.approach(box(50), 100, vx * .5F, 0, {800, 360});
    check(!window.active(), "too late or too slow for an independent exit snapshot");
    window.approach(box(50), 140, vx, 0, {800, 360});
    check(window.active() && window.direct() && !window.update(790, exit),
          "take an early approach snapshot without new control authority");
    auto stop = window;
    stop.observe(box(0), 710);
    stop.observe(box(0), 790);
    check(!stop.update(810, exit) && !stop.direct(), "a stable edge width cancels the forecast");
    window.observe(box(0), 710);
    window.observe(box(0, 78), 790);
    check(window.update(810, exit) && exit.at_edge(), "two clipped positions and shrinking width");
    auto duplicate = exit;
    exit.tracker_sample(850, box(0, 45), 120);
    exit.tracker_sample(890, box(0, 65), 120);
    check(!exit.permits_return(box(0, 65), 890, 0), "a pair cannot release an unclassified exit");
    exit.tracker_sample(930, box(0, 80), 120);
    check(exit.permits_return(box(0, 80), 930, 0) && !exit.permits_return(box(0, 80), 931, 0) &&
              !exit.permits_return(box(120, 80), 930, 0),
          "three inward positions permit only synchronous ordinary confirmation");
    duplicate.tracker_sample(850, box(0, 45), 120);
    duplicate.tracker_sample(850, box(0, 65), 120);
    duplicate.tracker_sample(890, box(0, 80), 120);
    check(!duplicate.permits_return(box(0, 80), 890, 0), "a repeated frame cannot establish return");
    exit.tracker_sample(970, std::nullopt, 120);
    check(!exit.permits_return(box(0, 80), 970, 0), "missing evidence clears an inward chain");
  }
}

void fast_entry_tests() {
  constexpr int width = 800, height = 360;
  std::vector<std::uint8_t> image(width * height * 3);
  const auto render = [&](int x, bool flat = false) {
    std::fill(image.begin(), image.end(), 32);
    for (int j = 0; j < 80; ++j) for (int i = 0; i < 168; ++i) {
      const int value = flat ? 90 : 20 + (i * i + 5 * j * j + 7 * i * j) % 192;
      for (int c = 0; c < 3; ++c) image[((120 + j) * width + x + i) * 3 + c] = value;
    }
    return ImageView{image.data(), width, height, width * 3, 3};
  };
  for (int dir : {-1, 1}) {
    const auto box = [dir](int x) { return BBox{300.F + dir * x, 120, 168, 80}; };
    VehicleEntry entry;
    entry.initialize(render(300, true), box(0), 0);
    check(!entry.active(), "flat texture must not support an entry velocity");
    entry.initialize(render(300), box(0), 0);
    auto interrupted = entry;
    interrupted.observe(render(300 + 24 * dir), box(24), 151);
    check(!interrupted.active(), "entry must use the first few frames");
    entry.observe(render(300 + 24 * dir), box(16), 40);
    check(!entry.estimate(80), "one texture match is insufficient");
    entry.observe(render(300 + 48 * dir), box(32), 80);
    auto seed = entry.estimate(200);
    check(seed && std::abs(seed->velocity_x - dir * 600) < 25 &&
              seed->velocity_evidence_timestamp_ms == 80 &&
              !entry.estimate(80) && !entry.estimate(461),
          "two consistent matches have a bounded lifetime");
    if (!seed) continue;
    VehicleMotionHistory history, reversed;
    for (int i = 0; i < 5; ++i) {
      history.observe(i * 40, box(16 * i));
      reversed.observe(i * 40, box(i == 2 ? 14 : 16 * i));
    }
    auto raw = box(76);
    raw.width -= 32;
    raw.x += 16;
    const auto fit = history.entering(200, raw, -.25F, -.23F, *seed);
    auto opposite = *seed;
    opposite.velocity_x *= -1;
    check(fit && fit->velocity_evidence_timestamp_ms == 80 &&
              !history.entering(200, raw, 0, -.23F, *seed) &&
              !history.entering(200, box(76), -.25F, -.23F, *seed) &&
              !history.entering(200, raw, -.25F, -.23F, opposite) &&
              !reversed.entering(200, raw, -.25F, -.23F, *seed),
          "only a shrinking, lagging response consistent with both histories starts a passage");
    VehicleEntryBlend blend;
    check(!blend.step(box(0), 100, false, 0, 0), "a new observation is not blended");
    const auto eased = blend.step(box(80), 140, true, dir * 600.F, 0);
    check(eased && std::abs(eased->x - (300 + dir * 33.6F)) < .01F &&
              !blend.step(box(10), 180, false, dir * 600.F, 0) &&
              !blend.step(box(110), 290, true, dir * 600.F, 0),
          "limit published prediction step only in the direction of travel and without a gap");
  }
}

void boundary_window_tests() {
  for (bool right : {false, true}) {
    const auto box = [right](float margin, float width = 100) {
      return BBox{right ? 800 - margin - width : margin, 120, width, 50};
    };
    MotionSnapshot seed;
    seed.bbox = box(150);
    seed.velocity_x = right ? 300 : -300;
    seed.velocity_y = 0;
    VehicleBoundaryWindow window;
    VehicleLateralExit edge;
    window.predict(seed, 0, {800, 360});
    check(window.active() && !window.update(480, edge) && !edge.at_edge(),
          "do not declare an exit before the predicted crossing");
    auto stopped = window, clipped = window, turn = window, stale = window;
    stopped.observe(box(0), 520);
    stopped.observe(box(0), 620);
    turn.observe(box(0), 520);
    turn.observe(box(16), 620);
    check(!turn.active() && !stopped.update(670, edge) && !stopped.active() &&
              !edge.at_edge() && !stale.update(1001, edge) && !stale.active(),
          "a stop, turn or stale forecast cancels an inferred exit");
    clipped.observe(box(0), 520);
    clipped.observe(box(0, 72), 620);
    check(clipped.update(670, edge) && !clipped.active() && edge.forecast_only() &&
              edge.at_edge() && edge.conflicts(box(15), 0, 0),
          "a shrinking box at the boundary cannot be dragged back by a neighbour");
    VehicleLateralExit predicted;
    check(window.update(670, predicted) && predicted.at_edge(),
          "a prolonged absence cannot extend predicted control past the crossing");
    const auto b = box(0, 80);
    edge.detector_sample(670, box(0, 60), 150);
    edge.detector_sample(710, b, 150);
    check(!edge.permits_return(b, 715, 150), "pre-crossing evidence cannot establish return");
    edge.detector_sample(750, box(0), 150);
    check(edge.permits_return(b, 770, 150) && !edge.permits_return(b, 910, 150),
          "an inferred exit also requires fresh, inward evidence and a matching tracker");
    seed.velocity_y = 200;
    window.predict(seed, 0, {800, 360});
    check(!window.active(), "no lateral exit gate for steep motion");
  }
}

void neutral_guide_tests() {
  constexpr int width = 576, height = 252, stride = 3 * width + 16;
  std::vector<std::uint8_t> image(height * stride);
  const auto box = [](int d) { return BBox{160.F + d, 64, 192, 108}; };
  const auto render = [&](int d, int kind = 0) {
    std::fill(image.begin(), image.end(), 30);
    for (int j = 0; j < 72; ++j) for (int i = 0; i < 42; ++i) {
      const int x = 175 + d + i;
      const int y = 80 + j;
      for (int c = 0; c < 3; ++c) {
        image[y * stride + x * 3 + c] = kind == 2 && c == 0 ? 50 : 234;
        if (kind == 1) image[y * stride + (x + 118) * 3 + c] = 234;
      }
    }
    return ImageView{image.data(), width, height, stride, 3};
  };
  NeutralMotionGuide guide;
  guide.initialize(render(0), box(0), 0, true);
  check(guide.active(), "a neutral panel can still guide the crop");
  render(0);
  for (int j = 83; j < 149; ++j)
    for (int i = 240; i < 296; ++i) image[j * stride + i * 3] = 130;
  const ImageView colored{image.data(), width, height, stride, 3};
  guide.initialize(colored, box(0), 0);
  check(guide.active(), "without filtering a white cab can look like a neutral panel");
  guide.initialize(colored, box(0), 0, true);
  check(!guide.active(), "exclude white cabs on coloured bodies");

  guide.initialize(render(0, 1), box(0), 0);
  check(!guide.active(), "reject bright panels on both ends");
  guide.initialize(render(0, 2), box(0), 0);
  check(!guide.active(), "a saturated coloured patch is not a neutral panel");
  guide.initialize(render(0), box(-158), 0);
  check(!guide.active(), "require space for the search and filter margins");
  guide.initialize(render(0), box(0), 0);
  auto stationary = guide;
  for (int i = 1; i <= 6; ++i) {
    check(!stationary.advance(render(0), box(0), i * 40), "static clutter cannot guide a crop");
    const auto hint = guide.advance(render(6 * i), box(5 * i), i * 40);
    check(i < 3 ? !hint : (hint && std::abs(hint->x - box(i * 6).x) < 10 &&
                           hint->width == 192 && hint->height == 108),
          "require repeated lateral displacement and retain the original search extent");
  }
  auto missing = guide;
  check(!missing.advance({}, box(42), 280) && !missing.active() &&
            !guide.advance(render(42), box(42), 341) && !guide.active(),
        "a missing image or time discontinuity discards the mask");
}

void long_load_tests() {
  for (int dir : {-1, 1}) {
    VehicleMotionHistory history, ordinary;
    for (int i = 0; i < 36; ++i) {
      const float x = 960.F + dir * 15 * i;
      ordinary.observe(i * 40, {x - 160, 100, 320, 110});
      const float dw = std::max(i - 31, 0) * 10.F;
      history.observe(i * 40, {x - 160 + .5F * dw, 100 - .125F * dw, 320 - dw, 110 + .25F * dw});
    }
    const BBox raw{960.F + dir * (36 * 15 - 80) - 125, 85, 250, 140};
    const auto fit = history.occluded_trend(1440, raw, 0, 0, false, false, true);
    check(fit && std::abs(fit->velocity_x - dir * 375) < .01F &&
              std::abs(fit->bbox.width - 307.2F) < .01F && fit->velocity_evidence_timestamp_ms == 1080 &&
              !history.occluded_trend(1440, raw, 0, 0, false, false) &&
              !history.occluded_trend(1440, raw, 0, 0, false, true, true) &&
              !ordinary.occluded_trend(1440, raw, 0, 0, false, false, true),
          "opposing scale trends can extend a stable long-body fit before the final eight samples");
  }
}

void occluded_trend_tests() {
  for (int dir : {-1, 1}) {
    VehicleMotionHistory h;
    const auto at = [dir](int i) {
      return BBox{800.F + dir * i * 8, 280.F + dir * i * 2, 160, 80};
    };
    for (int i = 0; i < 36; ++i) h.observe(i * 40, at(std::min(16, i)));
    auto lagging = at(36);
    lagging.y -= dir * 40;
    const auto fit = h.occluded_trend(1440, lagging, -.30F, -.22F, false, false);
    check(fit && fit->velocity_evidence_timestamp_ms == 640 &&
              std::abs(fit->velocity_x - dir * 200.F) < .1F &&
              std::abs(fit->velocity_y - dir * 50.F) < .1F &&
              std::abs(fit->bbox.x + fit->bbox.width / 2 - at(36).x - 80) < .1F,
          "diagonal fit excludes the stalled tail in both directions");
    check(!h.occluded_trend(1440, lagging, -.05F, -.22F, false, false) &&
              !h.occluded_trend(1440, lagging, -.30F, -.22F, false, true) &&
              !h.occluded_trend(1400, lagging, -.30F, -.22F, false, false) &&
              !h.occluded_trend(1440, lagging, -.30F, NAN, false, false) &&
              !h.occluded_trend(1440, at(36), -.30F, -.22F, false, false),
          "no diagonal entry on healthy, unclassified, stale or invalid evidence");
    h.clear();
    check(!h.occluded_trend(1440, lagging, -.30F, -.22F, false, false),
          "interruption removes old evidence");
  }
  VehicleMotionHistory trailer, unstable;
  for (int i = 0; i < 36; ++i) {
    const BBox b{50.F + i * 16, 200, 480, 190};
    trailer.observe(i * 40, b);
    unstable.observe(i * 40, i == 8 ? BBox{250, 240, 480, 190} : b);
  }
  const BBox short_tail{626, 222, 280, 146};
  const BBox tall_strip{611, 202, 390, 250};
  check(trailer.occluded_trend(1440, short_tail, 0, 0, false, true) &&
            !unstable.occluded_trend(1440, short_tail, 0, 0, false, true) &&
            trailer.occluded_trend(1440, tall_strip, 0, 0, false, false) &&
            !trailer.occluded_trend(1440, tall_strip, 0, 0, false, true),
        "unknown long ROI requires a stable fit and shrinkage on both axes");
}

void return_tests() {
  for (int direction : {-1, 1}) {
    VehicleMotionHistory history;
    const auto pos = [direction](int i) {
      return BBox{600.F + direction * 9.F * i, 300.F - 2.F * i, 120, 60};
    };
    for (int i = 0; i < 36; ++i) history.observe(i * 40, pos(i >= 34 ? 33 : i));
    const auto fit = history.trailing_edge(1440, pos(36), direction * 225.F);
    check(fit && std::abs(fit->velocity_x - direction * 225.F) < .1F &&
          std::abs(fit->velocity_y + 50.F) < .1F &&
          std::abs(fit->bbox.width - 84.F) < .1F &&
          std::abs(fit->bbox.x - pos(36).x - (direction < 0 ? 36.F : 0.F)) < .1F &&
          fit->velocity_evidence_timestamp_ms == 1320,
          "preserve trailing edge and exclude the last two centres");
    check(!history.trailing_edge(1440, pos(36), -direction * 225.F) &&
          !history.trailing_edge(1700, pos(36), direction * 225.F) &&
          !history.trailing_edge(1440, {600, 300, 120, 15}, direction * 225.F),
          "reject reversal, stale motion and extreme scale change");
    history.clear();
    check(!history.trailing_edge(1440, pos(36), direction * 225.F), "no inherited trajectory");
  }

  DetectorBatch batch;
  DetectorProfile profile;
  profile.vocabulary = DetectorVocabulary::kRoad3;
  profile.staged = true;
  const FrameSize frame{1280, 720};
  const BBox request{310, 260, 100, 60}, current{280, 250, 100, 60};
  batch.candidates.push_back({{306, 258, 95, 55}, .9F, 2});
  const auto probe = [&] { return vehicle_return_crop(batch, profile, request, current, frame); };
  const auto accepted = probe();
  check(accepted && accepted->x == 276 && accepted->y == 248 && accepted->width == 95,
        "project the unique strong match to the current frame");
  batch.candidates.push_back({{342, 258, 95, 55}, profile.recovery[2], 2});
  check(!probe(), "even a weak neighbouring vehicle blocks the return crop");
  batch.candidates.pop_back();
  batch.candidates.front().confidence = profile.recovery[2];
  check(!probe(), "weak-only match cannot steer the search");
  batch.candidates.front().confidence = .9F;
  batch.candidates.front().class_id = 1;
  check(!probe(), "reject different class");
  batch.candidates.front().class_id = 2;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  check(!probe(), "display hints never guide the return crop");
  batch.purpose = DetectorRequestPurpose::kSearchRecovery;
  check(!vehicle_return_crop(batch, profile, request, {3, 250, 100, 60}, frame),
        "reject a projected crop outside the image");
  batch.candidates.front().bbox.x = std::numeric_limits<float>::infinity();
  check(!probe(), "reject non-finite coordinates");
}

void extent_tests() {
  const BBox seed{130, 100, 100, 50};
  for (const int direction : {-1, 1}) {
    const float vx = direction * 150.F;
    VehicleMotionHistory h;
    const auto clipped = [&](int frame, float width) {
      const float cx = 400 + direction * (frame * 6.F - .5F * (100.F - width));
      return BBox{cx - .5F * width, 100, width, 50};
    };
    for (int i = 0; i < 36; ++i)
      h.observe(i * 40, clipped(i, 100 - 2.F * std::max(0, i - 28)));
    const auto raw = clipped(36, 70);
    const auto m = h.shortening(1440, raw, -.15F);
    check(m && std::abs(m->bbox.x - clipped(36, 100).x) < .01F &&
              std::abs(m->velocity_x - vx) < .01F && m->velocity_evidence_timestamp_ms == 1080,
          "preserve motion of the trailing edge, with original sample age");
    auto shrink = raw;
    shrink.height = 30;
    auto other = raw;
    other.y += 14;
    check(!h.shortening(1440, raw, -.03F) && !h.shortening(1440, shrink, -.15F) &&
          !h.shortening(1440, other, -.15F) && !h.shortening(1440, clipped(36, 100), -.15F) &&
          !h.shortening(1440, {raw.x + direction * 35, 100, 70, 50}, -.15F) &&
          !h.shortening(1440, raw, std::numeric_limits<float>::quiet_NaN()) &&
          !h.shortening(1400, raw, -.15F) && !h.shortening(1800, raw, -.15F),
          "require a response dip, stable lane, lag, contraction and fresh evidence");
    using Policy = VehicleMotionHistory::ExtentPolicy;
    check(h.shortening(1440, raw, -.15F, Policy::kTimed).has_value() &&
              !h.shortening(1440, clipped(36, 76), -.15F, Policy::kTimed) &&
              h.shortening(1440, clipped(36, 76), -.15F).has_value(),
          "require a tenth of a second of travel for timed motion only");
    h.clear();
    check(!h.shortening(1440, raw, -.15F), "no use of a cleared track");

    const auto trailer = [&](int i, float w) {
      auto box = clipped(i, w);
      box.height = 42;
      return box;
    };
    for (int i = 0; i < 36; ++i)
      h.observe(i * 40, trailer(i, 100 - 3.F * std::max(0, i - 26)));
    const auto shortened = trailer(36, 62);
    check(h.shortening(1440, shortened, .1F, Policy::kWide).has_value() &&
              !h.shortening(1440, shortened, .1F) &&
              !h.shortening(1440, shortened, .1F, Policy::kTimed) &&
              !h.shortening(1440, trailer(36, 71), .1F, Policy::kWide),
          "allow a strong peak only on a deeply shortened trailer with wide context");

    VehicleWidthSupport pair;
    MotionSnapshot trend;
    trend.velocity_x = vx;
    const BBox wide{330, 100, 140, 50};
    const BBox b{350 + direction * 5.F, 100, 100, 50};
    BBox a = b;
    a.x -= .2F * vx;
    pair.observe(150, 100, 150, a, vx, 0);
    check(!pair.crop(180, 150, seed, wide, trend), "one detection is insufficient");
    pair.observe(350, 300, 150, b, vx, 0);
    const auto crop = pair.crop(400, 150, seed, wide, trend);
    check(crop && crop->width == 100 && crop->height == 50 &&
          crop->x == 350 + direction * 20 && crop->y == 100,
          "align independent detections, keep the tracking crop's leading edge");
    check(!pair.crop(451, 150, seed, wide, trend) && !pair.crop(299, 150, seed, wide, trend) &&
          !pair.crop(400, 150, seed, {330, 100, 140, 70}, trend) &&
          !pair.crop(400, 150, seed, {330, 80, 140, 50}, trend) &&
          !pair.crop(400, 150, seed, {330 + direction * 25.F, 100, 140, 50}, trend),
          "stale, future, zoom, different lane or reversed offset cannot narrow a crop");
    auto diagonal = trend;
    diagonal.velocity_y = 80;
    check(!pair.crop(400, 150, seed, wide, diagonal), "reject diagonal motion");
    for (int i = 0; i < 5; ++i) {
      auto invalid = pair;
      auto bad = b;
      bad.x += 3.F * direction;
      if (i == 3) bad.y += 30;
      invalid.observe(370, i == 0 ? 300 : i == 1 ? 380 : 320, 150,
                      i == 2 ? std::nullopt : std::optional<BBox>(bad),
                      i == 4 ? std::numeric_limits<float>::infinity() : vx, 0);
      check(!invalid.crop(400, 150, seed, wide, trend),
            "repeated, future, ambiguous, conflicting or invalid evidence revokes the pair");
    }
    VehicleWidthSupport old;
    old.observe(20, 10, 150, a, vx, 0);
    old.observe(350, 300, 150, b, vx, 0);
    check(!old.crop(400, 150, seed, wide, trend), "a long gap cannot produce a pair");
  }
}

void motion_tests() {
  for (int sign : {-1, 1}) {
    VehicleMotionHistory h;
    for (int i = 0; i < 20; ++i) {
      // Travel at 2.5 widths/s. The last three samples stick to the pole.
      h.observe(40 * i, {400.F + sign * 10 * std::min(i, 16), 100, 100, 50});
    }
    const BBox behind{400.F + sign * 160, 100, 100, 50};
    const auto p = h.passage(800, behind, -.17F, -.14F, false);
    check(p && std::abs(p->bbox.x - (400 + sign * 200)) < .01F &&
              std::abs(p->velocity_x - sign * 250) < .01F &&
              p->velocity_evidence_timestamp_ms == 640,
          "a lagging response preserves the original observation age and direction");
    check(!h.passage(800, behind, -.01F, -.01F, false), "lag alone is insufficient");
    check(!h.passage(800, {400.F + sign * 200, 100, 100, 50}, -.25F, -.18F, false),
          "weak response alone is insufficient");
    check(!h.trend(760) && !h.trend(1000), "reject duplicate time or stale data");
    h.observe(760, behind);
    check(!h.trend(800), "out of order input clears history");
  }
  VehicleMotionHistory still, vertical, turn, slow;
  for (int i = 0; i < 36; ++i) {
    still.observe(33 * i, {100, 100, 100, 50});
    vertical.observe(33 * i, {100.F + i * 6, 100.F + i * 5, 100, 50});
    turn.observe(33 * i, {100.F + i * 6, i <= 25 ? 100.F : 140.F, 100, 50});
    const float width = i < 10 ? 100.F : 100.F - (i - 10) * 1.5F;
    slow.observe(33 * i, {150.F + i * 1.5F - .5F * width, 100, width, 50});
  }
  check(!still.trend(1188) && !vertical.trend(1188) && !turn.trend(1188),
        "do not extrapolate stationary, diagonal or turning objects");
  const auto m = slow.passage(1188, {172, 100, 60, 50}, -.24F, -.18F, false);
  check(m && std::abs(m->bbox.width - 100) < .01F && m->velocity_x > 45 &&
             m->velocity_evidence_timestamp_ms == 27 * 33,
        "use trailing edge when a slow vehicle shortens at the front");
  check(!slow.passage(1188, {172, 100, 60, 24}, -.24F, -.18F, false),
        "two-axis shrink is not front occlusion");
  slow.clear();
  check(!slow.passage(1188, {172, 100, 60, 50}, -.24F, -.18F, false),
        "history must warm up after reset");
}

constexpr int stride = 320 * 3 + 20;
using Pixels = std::array<std::uint8_t, stride * 96>;
ImageView image(const Pixels& data) { return {data.data(), 320, 96, stride, 3}; }
const BBox seed{60, 20, 96, 48};

void fit_tests() {
  const BBox tracker{90, 90, 120, 70}, prior{100, 94, 100, 46}, support{90, 96, 100, 48};
  const auto box = fit_vehicle_return(tracker, prior, support, false);
  check(box && box->width == 100 && box->height == 46 && box->x == 100 && box->y == 99.5F,
        "use supported width and conservative height without lagging behind the tracker");
  const auto once = fit_vehicle_return(tracker, prior, support, true);
  check(once && once->x == 100 && once->y == 102,
        "never repeat a vertical detector blend");
  for (auto b : {BBox{100, 90, 100, 70}, BBox{90, 90, 120, 53}, BBox{50, 90, 120, 70},
                 BBox{90, 82, 107, 80}, BBox{90, 82, 107, 0},
                 BBox{90, std::numeric_limits<float>::quiet_NaN(), 120, 70}})
    check(!fit_vehicle_return(b, prior, support, false),
          "reject one-axis changes, poor overlap, excess correction and invalid boxes");
  for (auto b : {BBox{90, 90, 100, 37}, BBox{90, 90, 100, 56}, BBox{90, 96, 73, 48},
                 BBox{90, 96, 126, 48}, BBox{90, 96, 100, 0}})
    check(!fit_vehicle_return(tracker, prior, b, false), "reject conflicting support scales");
  check(!fit_vehicle_return(tracker, {}, support, false), "require a valid motion scale");

  const BBox tall{100, 90, 210, 63}, forecast{95, 92, 218, 55}, ref{98, 94, 213, 50};
  const auto fitted = fit_long_vehicle_return(tall, forecast, ref, false);
  const auto fused = fit_long_vehicle_return(tall, forecast, ref, true);
  check(fitted && fused && fitted->x == 100 && fitted->y == 95.25F && fused->y == 96.5F &&
            fitted->width == 210 && fitted->height == 50 &&
            !fit_vehicle_return(tall, forecast, ref, false),
        "long return keeps the confirmed x and never enlarges width or blends y twice");
  for (auto b : {BBox{98, 94, 213, 60}, BBox{98, 94, 213, 43}, BBox{98, 94, 156, 50},
                 BBox{98, 94, 245, 50}, BBox{15, 94, 213, 50}, BBox{},
                 BBox{98, 94, std::numeric_limits<float>::quiet_NaN(), 50}})
    check(!fit_long_vehicle_return(tall, forecast, b, false),
          "require agreement of two valid scale references and a nearby verified box");
}

void exit_tests() {
  for (bool right : {false, true}) {
    const auto box = [&](float margin, float width = 100, float y = 90) {
      return BBox{right ? 800 - margin - width : margin, y, width, 50};
    };
    const int vx = right ? 300 : -300;
    VehicleLateralExit exit, stopped, vertical, reverse;
    for (int i = 0; i < 5; ++i) {
      const auto b = box(48 - 12 * i);
      const int t = i * 40;
      exit.observe(b, t, vx, 0, 800);
      stopped.observe(b, t, 0, 0, 800);
      vertical.observe(b, t, vx, 300, 800);
      reverse.observe(b, t, -vx, 0, 800);
      check(exit.at_edge() == (i == 4), "arm only after reaching the boundary");
    }
    check(!stopped.at_edge() && !vertical.at_edge() && !reverse.at_edge(),
          "lane-aligned motion toward this edge is required");
    auto duplicate = exit;
    duplicate.observe(box(0), 160, vx, 0, 800);
    check(!duplicate.at_edge(), "reject duplicate time");
    auto stop = exit;
    for (int i = 5; i <= 32; ++i) stop.observe(box(0), i * 40, 0, 0, 800);
    check(!stop.at_edge(), "a vehicle stopping at the edge does not imply exit");
    check(!exit.conflicts(box(0, 60), -.4F, -.3F), "allow a shortening visible portion");
    exit.observe(box(0, 60), 200, 0, 0, 800);
    check(exit.conflicts(box(0, 60, 60), 0, 0) &&
              exit.conflicts(box(10, 100), 0, 0) &&
              exit.conflicts(box(0, 80), -.17F, -.15F) &&
              !exit.conflicts(box(0, 80), -.17F, 0),
          "veto lane switch, reversal or a retreat accompanied by response collapse");
    const auto head = box(0, 52);
    const auto target = box(0, 70);
    exit.detector_sample(440, head, 150);
    check(!exit.permits_return(head, 480, 150), "one boundary detection is insufficient");
    auto interrupted = exit;
    interrupted.detector_sample(480, std::nullopt, 150);
    interrupted.detector_sample(520, target, 150);
    check(!interrupted.permits_return(target, 560, 150), "ambiguous batch cancels return");
    auto stale = exit;
    stale.detector_sample(600, target, 150);
    check(!stale.permits_return(target, 640, 150), "consecutive samples must be fresh");
    for (auto b : {head, box(0, 20), box(48, 40), box(0, 70, 105), box(0, 70, 130),
                   box(0, 70, std::numeric_limits<float>::quiet_NaN())}) {
      auto trial = exit;
      trial.detector_sample(520, b, 150);
      check(!trial.permits_return(b, 560, 150), "reject stationary, outward and wrong-lane samples");
    }
    exit.detector_sample(520, target, 150);
    check(exit.permits_return(target, 560, 150) &&
              !exit.permits_return(box(125, 70), 560, 150) &&
              !exit.permits_return(target, 510, 150) &&
              !exit.permits_return(target, 671, 150),
          "require a fresh same-edge return consistent with the tracker");
    exit.detector_sample(520, target, 150);
    check(!exit.permits_return(target, 560, 150), "duplicate source cannot count twice");
  }
}

void crossing_and_contrast_tests() {
  const BBox box{100, 100, 100, 50};
  check(crosses_vehicle_path({60, 135, 100, 50}, box, -200, -50, .70F) &&
            !crosses_vehicle_path({-60, 60, 100, 50}, box, -200, -50, .70F) &&
            !crosses_vehicle_path({100, 150, 100, 50}, box, 0, -200, .70F) &&
            !crosses_vehicle_path({100, 135, 100, 50}, box, 200, 0, .70F),
        "cross-track error excludes forward displacement, vertical motion and equality");
  Pixels dark{}, light{};
  light.fill(198);
  Pixels red{};
  for (int y = 0; y < 96; ++y)
    for (int x = 0; x < 320; ++x) red[y * stride + 3 * x + 2] = 130;
  VehicleContrast legacy, neutral;
  for (int ms : {0, 200, 400}) {
    legacy.observe(image(red), seed, ms);
    neutral.observe(image(red), seed, ms, true);
  }
  check(legacy.ready(400) && !neutral.ready(400), "saturated red is not neutral dark evidence");
  for (int ms : {600, 800, 1000}) neutral.observe(image(dark), seed, ms, true);
  check(neutral.ready(1000) && neutral.contradicts(image(red), seed, seed, seed, 1010),
        "neutral gate applies to references and candidates");
  VehicleContrast a, b;
  for (int ms : {0, 33, 100, 200, 250}) a.observe(image(dark), seed, ms);
  check(!a.ready(260), "three frames without spacing cannot authorize a veto");
  a.observe(image(dark), seed, 400);
  check(a.ready(500) && !b.ready(500) && !a.ready(399) && !a.ready(2301),
        "contrast is per instance, bounded and causal");
  BBox shifted = seed;
  shifted.x += 15;
  check(a.contradicts(image(light), seed, seed, shifted, 500) &&
            !a.contradicts(image(dark), seed, seed, shifted, 500) &&
            !a.contradicts({}, seed, seed, shifted, 500) &&
            !a.contradicts(image(light), {0, 10, 90, 48}, seed, shifted, 500),
        "missing image or clipped source does not suppress detections");
  DetectorProfile profile;
  profile.vocabulary = DetectorVocabulary::kRoad3;
  profile.staged = true;
  DetectorBatch batch;
  batch.source_timestamp_ms = 400;
  batch.candidates = {{seed, .60F, 2}};
  const auto consider = [&] {
    a.consider(image(dark), batch, profile, seed, shifted, 500, 150);
    return a.crop(image(dark), shifted, 500, 150);
  };
  const auto local = consider();
  check(local && local->x == shifted.x && local->y == shifted.y &&
            !a.crop(image(light), shifted, 501, 150) && !a.crop(image(dark), shifted, 551, 150) &&
            a.crop(image(dark), shifted, 550, 150).has_value(),
        "project a strong current match only through the original detector lifetime");
  batch.candidates.push_back({{121, 20, 80, 52}, .32F, 2});
  check(!consider(), "a weak plausible rival clears an earlier hint");
  batch.candidates.resize(1);
  batch.candidates[0].confidence = .59F;
  check(!consider(), "weak match cannot lead local inference");
  batch.candidates[0].confidence = .80F;
  batch.candidates[0].class_id = 1;
  check(!consider(), "other classes cannot supply a hint");
  batch.candidates[0].class_id = 2;
  batch.source_timestamp_ms = 501;
  check(!consider(), "future batch cannot guide search");
  batch.source_timestamp_ms = 349;
  check(!consider(), "stale batch cannot guide search");
  batch.source_timestamp_ms = 400;
  batch.purpose = DetectorRequestPurpose::kDisplayRefresh;
  check(!consider(), "display refresh cannot guide recovery");
  a.observe(image(light), shifted, 620);
  check(!a.ready(700), "inconsistent views invalidate dark reference");
}

void vehicle_end_tests() {
  const int stride = 3 * 960 + 32;
  std::vector<std::uint8_t> pixels(stride * 540, 100);
  const ImageView view{pixels.data(), 960, 540, stride, 3};
  const BBox body{180, 150, 480, 220};
  const auto mark = [&](int x, int y, int channel) {
    for (int v = y; v < y + 52; ++v)
      for (int u = x; u < x + 52; ++u) pixels[v * stride + 3 * u + channel] = 185;
  };
  // A broad, saturated cab can be lower in the ROI than a corner mark.
  for (int y = 168; y < 262; ++y)
    for (int x = 194; x < 276; ++x) pixels[y * stride + 3 * x] = 185;
  VehicleEnd wide;
  check(!wide.initialize(view, body, 100) &&
            !wide.initialize(view, body, 100, VehicleEnd::Mode::kCalibrated) &&
            wide.initialize(view, body, 100, VehicleEnd::Mode::kClassified),
        "allow a lower corner only for a measured classified vehicle");
  if (wide.enabled()) {
    const auto part = wide.local_box(body);
    const auto less = wide.local_box({180, 150, 432, 198});
    check(part.width >= .5F * body.height && less.width < .90F * part.width,
          "use inverse rigid-cab gain for local tracking");
  }
  for (int c : {0, 1, 2}) {
    for (bool right : {false, true}) {
      VehicleEnd end;
      std::fill(pixels.begin(), pixels.end(), 100);
      mark(right ? 596 : 192, right ? 306 : 162, c);
      check(end.initialize(view, body, 100), "locate a distinct saturated corner on either side");
      if (!end.enabled()) continue;
      const auto part = end.local_box(body);
      check(part.width < .25F * body.width && part.height < .5F * body.height &&
                (right ? part.x > 550 : part.x == body.x),
            "template stays local");
      const auto crop = end.search(view, body, 133, false);
      check(crop.has_value(), "consistent appearance allows a local search");
      if (!crop) continue;
      TrackerObservation o;
      o.bbox = *crop;
      check(!end.restore_extent(o, *crop, body, {960, 540}), "require a real decoded response");
      o.decoded_bbox = body;
      check(!end.restore_extent(o, *crop, body, {960, 540}), "reject merged response");
      o.decoded_bbox = *crop;
      o.decoded_bbox->x += 65;
      check(!end.restore_extent(o, *crop, body, {960, 540}), "reject off-centre response");
      o.decoded_bbox = *crop;
      o.metrics.raw_score = .89F;
      // The scan samples alternate pixels. Its centroid can move by a pixel.
      check(end.restore_extent(o, *crop, body, {960, 540}) &&
                std::abs(o.bbox.width - body.width) < 1 && std::abs(o.bbox.x - body.x) <= 1 &&
                std::abs(o.bbox.y - body.y) <= 1 && o.metrics.raw_score == .89F,
            "restore whole geometry while preserving tracker evidence");
      check(!end.search(view, body, 133, false) && !end.search({}, body, 166, false) &&
                !end.search(view, body, 166, true) && !end.search(view, body, 400, false),
            "clock, camera and unreadable images break position extrapolation");
      std::fill(pixels.begin(), pixels.end(), 100);
      check(!end.search(view, body, 166, false) && !end.initialize(view, body, 170) &&
                !end.enabled() && end.local_box(body).width == body.width,
            "no local response through occlusion or after reinitializing on a neutral target");
      mark(192, 162, c);
      mark(596, 306, (c + 1) % 3);
      check(!end.initialize(view, body, 180), "abstain when both ends have strong colours");
    }
  }
}

void color_tests() {
  Pixels blue{}, red{}, grey{};
  for (int y = 0; y < 96; ++y) {
    for (int x = 0; x < 320; ++x) {
      blue[y * stride + x * 3] = 180;
      red[y * stride + x * 3 + 2] = 180;
    }
  }
  VehicleColorHistory h, neutral;
  for (int i : {0, 40, 80, 400}) h.observe(image(blue), seed, i);
  check(!h.contradicts(image(red), seed, 500), "two independent views cannot veto");
  h.observe(image(blue), seed, 800);
  check(!h.contradicts(image(blue), seed, 900) && h.contradicts(image(red), seed, 900),
        "three persistent chromatic views detect a switch");
  for (int i : {0, 400, 800}) neutral.observe(image(grey), seed, i);
  check(!neutral.contradicts(image(red), seed, 900), "neutral reference abstains");
  check(!h.contradicts({}, seed, 900) && !h.contradicts(image(red), {-2, 0, 96, 48}, 900) &&
            !h.contradicts(image(red), seed, 5001) && !h.contradicts(image(red), seed, 790),
        "ignore invalid geometry, stale views, and time reversal");
}

void overlap_tests() {
  for (int direction : {-1, 1}) {
    VehicleMotionHistory h;
    for (int i = 0; i < 20; ++i)
      h.observe(40 * i, {400.F + direction * i * 12, 70.F + i * 2, 150, 50});
    const BBox raw{410.F + direction * 240, 104, 130, 62};
    const auto fit = h.overlapping(800, raw, seed);
    check(fit && std::abs(fit->bbox.width - 100) < .01F &&
              std::abs(fit->bbox.x - (direction > 0 ? 640 : 210)) < .01F &&
              std::abs(fit->bbox.y - 114.5F) < .01F && fit->velocity_evidence_timestamp_ms == 640,
          "use a trailing-edge crop while retaining the motion age in either direction");
    check(!h.overlapping(800, raw, {}) && !h.overlapping(800, raw, {100, 70, 145, 50}) &&
          !h.overlapping(800, {raw.x, 104, 130, 55}, seed) && !h.overlapping(1010, raw, seed),
          "a width change alone or stale trajectory cannot imply lane overlap");
  }
}

void patch_tests() {
  Pixels data{}, empty{};
  const auto render = [&](int dx, int dy = 0) {
    data.fill(0);
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 96; ++x)
        for (int c = 0; c < 3; ++c)
          data[(20 + y + dy) * stride + (60 + dx + x) * 3 + c] = (x * y + 127 * x + y) % 255;
    return image(data);
  };
  VehiclePatch p;
  MotionSnapshot m;
  m.bbox = seed;
  m.velocity_x = 50;
  DetectorBatch display;
  display.purpose = DetectorRequestPurpose::kDisplayRefresh;
  display.source_timestamp_ms = 60;
  display.candidates = {{seed, .91F, 2}, {{100, 50, 96, 45}, .8F, 2}};
  const auto lane = [&](int i) {
    auto b = display;
    b.source_frame_id = i;
    b.source_timestamp_ms = i * 100;
    b.candidates[0].bbox = {53.F + 12 * i, 16.F + 4 * i, 60, 28};
    b.candidates[1].bbox = {67.F + 12 * i, 37.F + 4 * i, 60, 28};
    return b;
  };
  const auto crop = [](const VehiclePatch& q, int now = 250, float vx = 120) {
    return q.receding(now, 150, {83, 26, 60, 40}, vx, 40);
  };
  for (int scenario = 0; scenario <= 10; ++scenario) {
    p.initialize(render(0), seed, 0, true, scenario != 1);
    auto a = lane(1), b = lane(2);
    p.observe_lane(a, a.candidates[0].bbox, 140, 150);
    check(!crop(p), "one source cannot move the crop");
    if (scenario == 2) b.candidates[0].confidence = .74F;
    if (scenario == 3) b.candidates.push_back(b.candidates[0]);
    if (scenario == 4) b.source_frame_id = 1;
    if (scenario == 5) b.source_timestamp_ms = 100;
    if (scenario == 6) b.source_timestamp_ms = 355;
    if (scenario == 7) b.candidates[1].class_id = 1;
    if (scenario == 8) b.candidates[0].bbox.height = 31;
    if (scenario == 9) b.candidates[0].class_id = 1;
    if (scenario == 10) b.source_frame_id = 0;
    p.observe_lane(b, b.candidates[0].bbox, b.source_timestamp_ms + 20, 150);
    if (scenario) {
      check(!crop(p, b.source_timestamp_ms + 50), "require distinct aligned nearby source frames");
      continue;
    }
    const auto fit = crop(p);
    check(fit && fit->x == 83 && fit->y == 26 && fit->width == 60 && fit->height == 34 &&
              !crop(p, 351) && !crop(p, 199) && !crop(p, 250, -120),
          "a fresh bounded crop needs direction agreement and keeps a height floor");
    auto conflict = lane(3);
    conflict.candidates.push_back(conflict.candidates[0]);
    p.observe_lane(conflict, conflict.candidates[0].bbox, 300, 150);
    check(!crop(p, 300), "a new conflict revokes crop support");
  }
  for (int scenario = 0; scenario < 4; ++scenario) {
    p.initialize(render(0), seed, 0, true, scenario != 1);
    if (scenario != 2) p.observe_lane(display, seed, 90, 150);
    auto request = m;
    request.velocity_x = 200;
    request.velocity_y = 24;
    auto diagonal = p;
    p.start(request, 100, scenario != 3);
    request.bbox = {64, 20, 88, 38};
    request.velocity_y = 80;
    diagonal.start(request, 100, scenario != 3);
    check(p.rapid() == (scenario == 0) && diagonal.rapid() == (scenario == 0) && !p.fit_ready(),
          "the new lanes require both switches, a neighbour and later measurements");
    if (scenario == 0) {
      for (int i = 1; i <= 3; ++i) p.advance(render(4 * i, i == 1 ? 0 : 1), 100 + 20 * i, false);
      check(p.fit_ready(), "a fresh local match may refine an already verified return");
      p.advance(image(empty), 180, false);
      check(p.fresh() && !p.fit_ready(), "a coasting patch cannot refine the return");
    }
  }
  for (bool enabled : {false, true}) {
    p.initialize(render(0), seed, 0, true, false, enabled);
    for (int i = 1; i <= 30; ++i) p.observe_stationary(seed, 33 * i, render(0));
    p.check_departure(image(empty), {76, 20, 96, 48}, 1023);
    check(p.stationary_hidden() == enabled, "texture loss after a long stop and a small pull");
    auto drift = m;
    drift.bbox.x = 3;
    drift.velocity_x = 2000.F / 22;
    p.initialize(render(-57), drift.bbox, 0, true, false, enabled);
    p.start(drift, 100);
    for (int i = 1; i <= 92; ++i) {
      p.advance(render(2 * i - 57), 100 + i * 22, false);
      check(!p.contrast_loss() && (p.focus_crop() == (enabled && i >= 16)),
            "narrow only the inference window after sustained motion");
    }
    const int last = 100 + 92 * 22;
    p.advance(image(empty), last + 80, false);
    check(!p.contrast_loss(), "a single unmatched frame is insufficient");
    p.advance(image(empty), last + 160, false);
    check(p.contrast_loss() == enabled, "loss of a well-established local texture suppresses steering");
    p.advance(image(empty), last + 220, true);
    check(!p.contrast_loss() && !p.focus_crop(), "interruption clears the local evidence");
  }
  p.initialize(render(0), seed, 0);
  p.observe_lane(display, seed, 220, 150);
  check(!p.lane_risk(220), "stale neighbours cannot affect a crop");
  p.observe_lane(display, seed, 100, 150);
  check(p.lane_risk(110) && !p.lane_risk(55) && !p.lane_risk(470),
        "require a fresh, source-aligned competing vehicle");
  auto fast = m;
  fast.bbox = {63, 20, 116, 54};
  fast.velocity_x = 380;
  fast.velocity_y = 52;
  auto disabled = p;
  disabled.start(fast, 100);
  check(!disabled.rapid(), "ordinary tracking retains the original speed limit");
  p.start(fast, 100, true);
  check(p.rapid() && !p.fresh() && p.advance(image(empty), 140, false) && !p.fresh(),
        "a lane crop can coast but does not produce a fresh observation");
  check(!p.advance(render(0), 180, true) && !p.rapid() && !p.lane_risk(180),
        "camera input discards both crop and lane history");
  for (int scenario = 0; scenario < 6; ++scenario) {
    auto input = display;
    if (scenario == 0) input.candidates.back().class_id = 1;
    if (scenario == 1) input.candidates.back().bbox.y = 22;
    if (scenario == 2) input.candidates.back().confidence = .15F;
    if (scenario == 3) input.candidates.push_back(input.candidates.front());
    if (scenario == 4) input.purpose = DetectorRequestPurpose::kSearchRecovery;
    if (scenario == 5) input.source_timestamp_ms = 120;
    p.initialize(render(0), seed, 0);
    p.observe_lane(input, seed, 110, 150);
    p.start(fast, 120, true);
    check(!p.lane_risk(120) && !p.rapid(), "do not enable the rapid crop on unrelated evidence");
  }
  p.initialize(render(0), seed, 0);
  p.start(m, 100);
  for (int i = 1; i <= 18; ++i) {
    auto crop = p.advance(render(i * 2), 100 + i * 40, false);
    check(crop && std::abs(crop->x - 60 - i * 2) < .1F && p.score() > .99F &&
              p.fresh() == (i >= 3), "local match follows texture and needs three hits");
  }
  for (int i = 1; i <= 8; ++i)
    check(p.advance(image(empty), 820 + 40 * i, false).has_value(),
          "a short occlusion can keep the search crop");
  check(!p.fresh(), "coasting cannot provide fresh appearance evidence");
  check(!p.advance(render(40), 1180, true) && !p.fresh(), "camera motion cancels the crop");
  p.start(m, 1200);
  check(!p.advance(render(40), 1240, false), "an expired crop cannot restart itself");
  const auto stopped = [&] {
    VehiclePatch initial;
    initial.initialize(render(0), seed, 0);
    for (int i = 1; i <= 10; ++i) initial.observe_stationary(seed, i * 33);
    return initial;
  };
  const BBox away{seed.x + 40, seed.y - 14, seed.width, seed.height};
  // The old guard retires on a single offset. The optional stationary
  // guard remembers a reliable stationary crop through a short pull.
  const auto recent = [&](int n) {
    VehiclePatch initial;
    initial.initialize(render(0), seed, 0, true);
    for (int i = 1; i <= n; ++i) initial.observe_stationary(seed, i * 33, render(0));
    return initial;
  };
  const BBox pulled{seed.x + 23, seed.y, seed.width, seed.height};
  auto guarded = recent(10);
  guarded.observe_stationary(pulled, 363, image(empty));
  guarded.check_departure(image(empty), pulled, 561);
  check(guarded.stationary_hidden(), "loss after a short pull can still mask the occluder");
  guarded.advance(render(0), 594, false);
  check(guarded.stationary_hidden() && !guarded.fresh(), "one return cannot authorize a hit");
  guarded.advance(render(0), 627, false);
  check(!guarded.stationary_hidden() && !guarded.fresh(), "two returns only unlock verification");
  guarded = recent(10);
  guarded.observe_stationary(pulled, 462, render(0));
  guarded.check_departure(image(empty), away, 581);
  check(!guarded.stationary_hidden(), "shifted box cannot extend the stationary window");
  guarded = recent(10);
  guarded.observe_stationary(away, 363, image(empty));
  guarded.check_departure(image(empty), away, 396);
  check(!guarded.stationary_hidden(), "a large committed departure is final");
  guarded = recent(8);
  guarded.check_departure(image(empty), pulled, 297);
  check(!guarded.stationary_hidden(), "stationary guard needs nine clean observations");
  guarded = recent(10);
  guarded.check_departure(render(23), pulled, 363);
  guarded.check_departure(image(empty), away, 396);
  check(!guarded.stationary_hidden(), "matched translated texture retires the veto");
  guarded = recent(10);
  BBox smaller{pulled.x + 8, pulled.y + 5, pulled.width - 16, pulled.height - 10};
  guarded.check_departure(render(23), smaller, 363);
  guarded.check_departure(image(empty), away, 396);
  check(!guarded.stationary_hidden(), "scale change preserves the original-size texture check");
  guarded = recent(10);
  for (int i = 11; i < 31; ++i) guarded.observe_stationary(seed, i * 33, image(empty));
  guarded.check_departure(image(empty), pulled, 1023);
  check(!guarded.stationary_hidden(), "stale texture cannot arm against slow drift");
  guarded = recent(10);
  guarded.observe_stationary(seed, 330, render(0));
  guarded.check_departure(image(empty), pulled, 363);
  check(!guarded.stationary_hidden(), "duplicate timestamp retires the history");
  guarded = recent(10);
  guarded.advance(render(0), 363, true);
  guarded.check_departure(image(empty), pulled, 396);
  check(!guarded.stationary_hidden(), "camera or discontinuity clears texture history");
  guarded = recent(10);
  guarded.initialize(render(0), seed, 360, true);
  guarded.check_departure(image(empty), pulled, 396);
  check(!guarded.stationary_hidden(), "a new click cannot inherit stationary evidence");
  auto steady = stopped();
  steady.check_departure(render(0), away, 363);
  check(!steady.stationary_hidden(), "jump alone is insufficient while seed is visible");
  steady.check_departure(image(empty), seed, 363);
  check(!steady.stationary_hidden(), "texture loss alone is insufficient");
  auto deformed = steady;
  const BBox tall{seed.x, seed.y - .25F * seed.height, seed.width, 1.5F * seed.height};
  deformed.check_departure(image(empty), tall, 363);
  check(deformed.stationary_hidden(), "a tall occluder can fill the same position");
  deformed.advance(render(0), 396, false);
  deformed.advance(render(0), 540, false);
  check(deformed.stationary_hidden(), "separated samples cannot release a stationary veto");
  check(!deformed.advance(render(0), 540, false), "repeated timestamp cancels the crop");
  auto moved = steady;
  moved.observe_stationary(away, 363);
  moved.check_departure(image(empty), away, 396);
  check(!moved.stationary_hidden(), "a moving subject cannot rearm the stationary gate");
  moved = steady;
  moved.check_departure(image(empty), away, 550);
  check(!moved.stationary_hidden(), "stale accepted position cannot initiate a veto");
  steady.check_departure(image(empty), away, 363);
  check(steady.stationary_hidden(), "new position and missing texture trigger protection");
  steady.start(m, 363);
  check(steady.advance(image(empty), 396, false) && steady.stationary_hidden() &&
            !steady.fresh(), "veto holds a search crop but cannot support admission");
  auto cancel = steady;
  check(!cancel.advance(render(0), 429, true) && !cancel.stationary_hidden(),
        "camera input cancels stationary search");
  cancel = steady;
  check(!cancel.advance(render(0), 3900, false) && !cancel.stationary_hidden(),
        "stationary crop expires");
  steady.advance(render(0), 429, false);
  steady.advance(image(empty), 462, false);
  steady.advance(render(0), 495, false);
  check(steady.stationary_hidden(), "non-consecutive texture matches keep the veto");
  steady.advance(render(0), 528, false);
  check(!steady.stationary_hidden() && !steady.fresh() &&
        steady.advance(render(0), 561, false) && !steady.advance(render(0), 850, false),
        "a short return crop resumes normal verification without supporting admission");
  p.initialize(image(empty), seed, 0);
  p.start(m, 100);
  check(!p.advance(render(0), 140, false), "reject a textureless seed");
  for (int i = 0; i < 5; ++i) {
    p.initialize(render(0), seed, 0);
    auto request = m;
    const int start = i == 0 ? 5001 : 100;
    if (i == 1) request.velocity_x = 150;
    if (i == 2) request.velocity_x = 0;
    if (i == 3) request.velocity_y = 70;
    p.start(request, start);
    check(!p.advance(render(2), start + (i == 4 ? 101 : 40), false),
          "stale seed, fast or wrong direction and time gaps disable patch search");
  }
}
}  // namespace

int main() {
  contraction_tests();
  painted_extent_tests();
  direct_exit_tests();
  fast_entry_tests();
  boundary_window_tests();
  neutral_guide_tests();
  long_load_tests();
  occluded_trend_tests();
  motion_tests();
  extent_tests();
  return_tests();
  fit_tests();
  exit_tests();
  crossing_and_contrast_tests();
  vehicle_end_tests();
  color_tests();
  patch_tests();
  overlap_tests();
  return failures != 0;
}
