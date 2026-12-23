#include "vehicle_passage.hpp"
#include "long_term_controller.hpp"

#include <algorithm>
#include <cmath>

namespace nanotrack {

namespace {
bool positive_box(const BBox& box) {
  return std::isfinite(box.x) && std::isfinite(box.y) && std::isfinite(box.width) &&
      std::isfinite(box.height) && box.width > 0 && box.height > 0;
}

bool sampleable(const ImageView& image, const BBox& box, int width, int height) {
  return image.data && image.channels == 3 && image.width >= width && image.height >= height &&
      image.stride_bytes >= static_cast<std::size_t>(image.width) * 3 &&
      box.width >= width && box.height >= height && box.x > 1 && box.y > 1 &&
      box.x + box.width < image.width - 1 && box.y + box.height < image.height - 1;
}
}  // namespace

bool crosses_vehicle_path(const BBox& box, const BBox& reference, float vx, float vy,
                          float height_fraction) {
  if (!positive_box(box) || !positive_box(reference) || !std::isfinite(vx) ||
      !std::isfinite(vy) || std::abs(vx) < .8F * reference.width ||
      std::abs(vy) > .55F * std::abs(vx)) return false;
  const float dx = box.x - reference.x + .5F * (box.width - reference.width);
  const float dy = box.y - reference.y + .5F * (box.height - reference.height);
  return std::abs(dy - dx * vy / vx) > height_fraction * reference.height;
}

namespace {
// Sample the upper interior to reduce contributions from wheels and shadow.
// BGR and RGB share this approximation of intensity.
std::optional<float> dark_fraction(const ImageView& image, const BBox& box, bool neutral_only) {
  if (!sampleable(image, box, 20, 12)) return std::nullopt;
  int count = 0;
  for (int y = 0; y < 10; ++y) {
    const int v = static_cast<int>(box.y + box.height * (.12F + .62F * (y + .5F) / 10));
    const auto* row = image.data + v * image.stride_bytes;
    for (int x = 0; x < 18; ++x) {
      const int u = static_cast<int>(box.x + box.width * (.12F + .76F * (x + .5F) / 18));
      const auto* p = row + 3 * u;
      if (p[0] + 2 * p[1] + p[2] < 4 * 85 &&
          (!neutral_only || std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) <= 36))
        ++count;
    }
  }
  return count / 180.F;
}

BBox projected_box(BBox box, const BBox& before, const BBox& now) {
  box.x += now.x - before.x + .5F * (now.width - before.width);
  box.y += now.y - before.y + .5F * (now.height - before.height);
  return box;
}

bool near_motion(const BBox& b, const BBox& motion, float max_dx, float max_dy) {
  return std::abs(b.x - motion.x + .5F * (b.width - motion.width)) < max_dx * motion.width &&
         std::abs(b.y - motion.y + .5F * (b.height - motion.height)) < max_dy * motion.height;
}
}  // namespace

void VehicleContrast::observe(const ImageView& image, const BBox& box, std::int64_t ms,
                              bool neutral_only) {
  if (neutral_only != neutral_only_) *this = {};
  neutral_only_ = neutral_only;
  if (samples_ && ms >= last_ && ms - last_ < 200) return;
  if (ms < last_ || ms - last_ > 650) samples_ = 0;
  if (dark_fraction(image, box, neutral_only_).value_or(0) <= .50F) {
    *this = {};
    return;
  }
  samples_ = std::min(3, samples_ + 1);
  last_ = ms;
}

bool VehicleContrast::ready(std::int64_t now) const {
  return samples_ == 3 && now >= last_ && now - last_ <= 1900;
}

void VehicleContrast::consider(const ImageView& image, const DetectorBatch& batch,
                               const DetectorProfile& profile, const BBox& request,
                               const BBox& motion, std::int64_t now, std::int64_t stale_ms) {
  clear_crop();
  if (!ready(now) || !positive_box(motion) || !positive_box(request) ||
      batch.purpose != DetectorRequestPurpose::kSearchRecovery ||
      batch.source_timestamp_ms > now || batch.source_timestamp_ms < 0 ||
      now - batch.source_timestamp_ms > stale_ms) return;
  std::optional<BBox> pick;
  int plausible = 0;
  for (const auto& c : batch.candidates) {
    if (c.class_id != 2 || !sampleable(image, c.bbox, 20, 12)) continue;
    const int tier = profile.recovery_tier(c.class_id, c.confidence);
    if (!tier) continue;
    const auto b = projected_box(c.bbox, request, motion);
    if (b.width < .45F * motion.width || b.width > 1.65F * motion.width ||
        b.height < .50F * motion.height || b.height > 1.60F * motion.height ||
        !near_motion(b, motion, 1.F, .65F)) continue;
    const auto ratio = dark_fraction(image, b, neutral_only_);
    if (!ratio) return;
    if (*ratio < .42F) continue;
    // A weak same-colour rival still prevents a preference.
    if (++plausible > 1) return;
    if (tier == 2 && *ratio > .54F &&
        b.width > .60F * motion.width && b.width < 1.40F * motion.width &&
        b.height > .60F * motion.height && b.height < 1.30F * motion.height &&
        near_motion(b, motion, 1.F, .45F)) pick = b;
  }
  hint_ = pick;
  source_ = batch.source_timestamp_ms;
  reference_ = motion;
}

std::optional<BBox> VehicleContrast::crop(const ImageView& image, const BBox& motion,
                                          std::int64_t now, std::int64_t stale_ms) const {
  if (!hint_ || !ready(now) || !positive_box(motion) ||
      now < source_ || now - source_ > stale_ms) return std::nullopt;
  const auto current = projected_box(*hint_, reference_, motion);
  if (dark_fraction(image, current, neutral_only_).value_or(0) <= .42F) return std::nullopt;
  return current;
}

bool VehicleContrast::contradicts(const ImageView& image, const BBox& candidate,
                                  const BBox& request, const BBox& motion,
                                  std::int64_t now) const {
  if (!ready(now) || !positive_box(request) || !positive_box(motion)) return false;
  const auto projected = projected_box(candidate, request, motion);
  return near_motion(projected, motion, 1.5F, 1.5F) &&
      dark_fraction(image, candidate, neutral_only_).value_or(1.F) < .38F &&
      dark_fraction(image, projected, neutral_only_).value_or(1.F) < .38F;
}

std::optional<BBox> fit_vehicle_return(const BBox& tracker, const BBox& prior,
                                      const BBox& support, bool center_fused) {
  // The tracker sometimes includes a sign or the next lane in the first
  // accepted crop. Require agreement on scale between two other sources
  // and evidence of excess in both axes. Keep genuine changes of scale.
  if (!positive_box(tracker) || !positive_box(prior) || !positive_box(support) ||
      support.height < .85F * prior.height || support.height > 1.20F * prior.height ||
      support.width < .75F * prior.width || support.width > 1.25F * prior.width ||
      tracker.height < 1.20F * prior.height || tracker.height < 1.15F * support.height ||
      tracker.width < 1.05F * support.width || bbox_iou(tracker, support) < .50F)
    return std::nullopt;

  const float height = std::min(prior.height, support.height);
  if (height < .60F * tracker.height || support.width < .60F * tracker.width)
    return std::nullopt;
  // Horizontal detector lag is significant here. Retain the verified
  // horizontal center and never apply the vertical blend twice.
  const float cx = tracker.x + .5F * tracker.width;
  const float cy = tracker.y + .5F * tracker.height;
  const float sy = support.y + .5F * support.height;
  const float y = center_fused ? cy : .5F * (cy + sy);
  return BBox{cx - .5F * support.width, y - .5F * height, support.width, height};
}

std::optional<BBox> fit_long_vehicle_return(const BBox& tracker, const BBox& prior,
                                           const BBox& support, bool center_fused) {
  if (!positive_box(tracker) || !positive_box(prior) || !positive_box(support) ||
      tracker.height <= 1.10F * prior.height || tracker.height <= 1.20F * support.height ||
      support.height <= .80F * prior.height || support.height > prior.height ||
      support.width <= .75F * prior.width || support.width >= 1.10F * prior.width ||
      support.height <= .65F * tracker.height || support.width <= .75F * tracker.width ||
      support.width <= 1.80F * support.height || bbox_iou(support, tracker) <= .55F)
    return std::nullopt;
  const float cy = tracker.y + .5F * tracker.height;
  const float sy = support.y + .5F * support.height;
  const float y = center_fused ? cy : .5F * (sy + cy);
  const float width = std::min(tracker.width, support.width);
  return BBox{tracker.x + .5F * tracker.width - .5F * width, y - .5F * support.height,
              width, support.height};
}

namespace {
// Inspect only a small interior grid. Channel order does not matter.
// Colour can disqualify a motion guide or support a measured extent.
// It cannot classify an object or grant an observation.
int chromatic_samples(const ImageView& im, const BBox& box, int difference) {
  if (!positive_box(box) || !sampleable(im, box, 16, 16)) return -1;
  int count = 0;
  for (int y = 0; y < 16; ++y) {
    const auto iy = static_cast<std::size_t>(box.y + (y + .5F) * box.height / 16);
    const auto* row = im.data + iy * im.stride_bytes;
    for (int x = 0; x < 16; ++x) {
      const auto* p = row + 3 * static_cast<std::size_t>(box.x + (x + .5F) * box.width / 16);
      count += std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > difference;
    }
  }
  return count;
}
}  // namespace

std::optional<BBox> PaintedExtent::read(const ImageView& image, const BBox& box,
                                        Tone& tone, bool initialize) {
  constexpr int width = 64, height = 32;
  if (!sampleable(image, box, width * 2, height * 2)) return {};
  const auto square = [](float v) { return v * v; };
  Tone sum{};
  std::array<int, width> cols{};
  std::array<int, height> rows{};
  int colored = 0, hits = 0;
  // Use differences of channels so a brightness shift has little effect.
  // A seed has to contain one coherent dominant hue, not just mixed colour.
  for (int step = initialize ? 0 : 1; step <= 1; ++step) {
    for (int y = 0; y < height; ++y) {
      const auto iy = static_cast<std::size_t>(box.y + (y + .5F) * box.height / height);
      const auto* row = image.data + iy * image.stride_bytes;
      for (int x = 0; x < width; ++x) {
        const auto* p = row + 3 * static_cast<std::size_t>(box.x + (x + .5F) * box.width / width);
        if (std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) <= 45) continue;
        const float a = p[2] - p[0], b = p[0] - p[1], c = p[1] - p[2];
        if (!step) {
          ++colored;
          sum[0] += a;
          sum[1] += b;
          sum[2] += c;
        } else {
          const float dot = a * tone[0] + b * tone[1] + c * tone[2];
          if (dot <= 0 || square(dot) < square(.965F) * (square(a) + square(b) + square(c))) continue;
          ++cols[x];
          ++rows[y];
          ++hits;
        }
      }
    }
    if (!step) {
      const float magnitude = std::sqrt(square(sum[0]) + square(sum[1]) + square(sum[2]));
      if (colored < width * height / 5 || magnitude < 55.F * colored) return {};
      for (int i = 0; i < 3; ++i) tone[i] = sum[i] / magnitude;
    }
  }
  if (hits < width * height / 8 || (initialize && hits < .75F * colored)) return {};
  const auto bound = [&](const auto& counts, int rank) {
    int k = 0;
    while (k + 1 < static_cast<int>(counts.size()) && rank >= counts[k])
      rank -= counts[k++];
    return k;
  };
  const int trim = hits / 50;
  const int x = bound(cols, trim), y = bound(rows, trim);
  return BBox{x / float(width), y / float(height),
              (bound(cols, hits - 1 - trim) + 1 - x) / float(width),
              (bound(rows, hits - 1 - trim) + 1 - y) / float(height)};
}

void PaintedExtent::initialize(const ImageView& image, const BBox& measured) {
  *this = {};
  if (!positive_box(measured) || measured.width < 230.F || measured.width < 2.5F * measured.height)
    return;
  const auto part = read(image, measured, tone_, true);
  if (!part || part->width < .70F || part->height < .58F) return;
  fraction_ = *part;
  measured_ = measured;
}

std::optional<BBox> PaintedExtent::fit(const ImageView& image, const BBox& box) const {
  if (!active() || !positive_box(box) ||
      box.height < 1.06F * measured_.height || box.height > 2.1F * measured_.height ||
      box.width < .86F * measured_.width || box.width > 1.50F * measured_.width)
    return {};
  Tone tone = tone_;
  const auto part = read(image, box, tone, false);
  if (!part || part->width < .64F || part->height < .31F) return {};
  const float h = part->height * box.height / fraction_.height;
  const float span = part->width * box.width;
  if (h < .84F * measured_.height || h > 1.26F * measured_.height ||
      h > .96F * box.height || span < .72F * measured_.width) return {};
  // Depth and viewing angle can change the width of a long vehicle.
  // Enclose its coloured span with a small allowance for unpainted ends.
  const float w = std::min(box.width, span + .10F * measured_.width);
  const float x = box.x + (part->x + .5F * part->width) * box.width - .5F * w;
  const float y = box.y + part->y * box.height - fraction_.y * h;
  const float blend = std::clamp((box.height / h - 1.04F) * 5.F, 0.F, 1.F);
  return BBox{box.x + blend * std::clamp(x - box.x, 0.F, box.width - w),
              box.y + blend * std::clamp(y - box.y, 0.F, box.height - h),
              box.width + blend * (w - box.width), box.height + blend * (h - box.height)};
}

bool measured_vehicle_end(const ImageView& image, const BBox& roi, const BBox& detection) {
  // A measured long body can include the cab beyond a load-only detection.
  // Require one aligned end, vertical agreement and evidence in the omitted
  // strip. A point click or an arbitrary large crop must never enter here.
  if (!positive_box(roi) || !positive_box(detection) ||
      roi.width < 3.F * roi.height || detection.width >= .90F * roi.width ||
      detection.width < .62F * roi.width || detection.height < .80F * roi.height ||
      detection.height > 1.34F * roi.height ||
      std::abs(roi.y - detection.y + .5F * (roi.height - detection.height)) > .17F * roi.height)
    return false;
  const float left = detection.x - roi.x;
  const float right = roi.x + roi.width - detection.x - detection.width;
  if (std::min(std::abs(left), std::abs(right)) > .07F * roi.width ||
      std::max(left, right) < .12F * roi.width) return false;
  const BBox strip{left > right ? roi.x : detection.x + detection.width,
                   roi.y + .1F * roi.height, std::max(left, right), .8F * roi.height};
  return chromatic_samples(image, strip, 60) >= 32;
}

int NeutralMotionGuide::sample(const ImageView& image, const BBox& box, Mask& mask) const {
  constexpr int stride = kW + 2 * kX;
  const float step_x = box.width / kW, step_y = box.height / kH;
  const BBox padded{box.x - kX * step_x, box.y - kY * step_y,
                    box.width + 2 * kX * step_x, box.height + 2 * kY * step_y};
  // Include the 7x7 filter support at the outside of the search halo.
  if (!sampleable(image, {padded.x - 3.F, padded.y - 3.F,
                          padded.width + 6.F, padded.height + 6.F}, kW, kH)) return 0;
  int total = 0;
  std::array<std::size_t, stride> columns;
  for (int i = 0; i < stride; ++i)
    columns[i] = static_cast<std::size_t>(box.x + (i - kX + .5F) * step_x) * 3;
  for (int j = 0; j < kH + 2 * kY; ++j) {
    const auto y = static_cast<std::size_t>(box.y + (j - kY + .5F) * step_y);
    const auto* top = image.data + (y - 3) * image.stride_bytes;
    for (int i = 0; i < stride; ++i) {
      int n = 0;
      for (int dy = 0; dy < 7; ++dy) {
        const auto* line = top + columns[i] - 9 + dy * image.stride_bytes;
        for (int dx = 0; dx < 21; dx += 3) {
          const auto* pixel = line + dx;
          n += std::min({pixel[0], pixel[1], pixel[2]}) >= 198;
        }
      }
      mask[j * stride + i] = n >= 32;
      if (j >= kY && j < kY + kH && i >= kX && i < kX + kW)
        total += n >= 32;
    }
  }
  return total;
}

void NeutralMotionGuide::initialize(const ImageView& im, const BBox& seed, std::int64_t ms,
                                    bool check_chroma) {
  *this = {};
  if (!positive_box(seed) || ms < 0 || seed.width < 96 || seed.width > 280 ||
      seed.height < 54 || seed.width < 1.3F * seed.height || seed.width > 2.6F * seed.height) return;
  if (check_chroma) {
    // A white cab on a strongly coloured body is not an achromatic seed.
    const int colored = chromatic_samples(im, seed, 40);
    if (colored < 0 || colored >= 16) return;
  }
  count_ = sample(im, seed, previous_);
  if (count_ < .08F * kW * kH || count_ > .28F * kW * kH) return;
  int left = 0, right = 0;
  for (int j = 0; j < kH; ++j) {
    const auto* row = previous_.data() + (kY + j) * (kW + 2 * kX) + kX;
    for (int i = 0; i < kW / 3; ++i) {
      left += row[i];
      right += row[kW - 1 - i];
    }
  }
  if (std::max(left, right) < .70F * count_ || std::min(left, right) > .05F * count_) return;
  reference_ = seed;
  last_ms_ = seen_ms_ = start_ms_ = ms;
}

std::optional<BBox> NeutralMotionGuide::advance(const ImageView& im, const BBox& prior, std::int64_t ms) {
  if (!active()) return std::nullopt;
  if (!positive_box(prior) || ms <= last_ms_ || ms - last_ms_ > 100 ||
      ms - seen_ms_ > 350 || ms - start_ms_ > 2500) {
    *this = {};
    return std::nullopt;
  }
  Mask now{};
  const int current = sample(im, reference_, now);
  if (!current) {
    *this = {};
    return std::nullopt;
  }
  const float dt = (ms - last_ms_) * .001F;
  constexpr int cols = kW + 2 * kX, stride = 1 + 2 * kX;
  // Compare translations with Dice scores. Reject peaks at the search
  // limit and repetitive markings with a similar distant score.
  std::array<float, (kX * 2 + 1) * (kY * 2 + 1)> scores{};
  int best = 0;
  for (int j = -kY; j <= kY; ++j) {
    for (int i = -kX; i <= kX; ++i) {
      int area = 0, both = 0;
      for (int y = kY; y < kY + kH; ++y) {
        const auto* a = previous_.data() + y * cols + kX;
        const auto* b = now.data() + (y + j) * cols + kX + i;
        for (int x = 0; x < kW; ++x) {
          area += b[x];
          both += a[x] & b[x];
        }
      }
      const int k = (j + kY) * stride + i + kX;
      scores[k] = 2.F * both / (area + count_);
      if (scores[k] > scores[best]) best = k;
    }
  }
  const int i = best % stride - kX, j = best / stride - kY;
  const float score = scores[best];
  const auto refine = [&](int step) {
    const float a = scores[best - step], b = scores[best + step], diff = 2 * score - a - b;
    return diff > .005F ? .5F * (b - a) / diff : 0.F;
  };
  const float sx = reference_.width / kW, sy = reference_.height / kH;
  bool match = current > .035F * kW * kH && current < .55F * kW * kH &&
      std::abs(i) < kX && std::abs(j) < kY && score > .62F;
  const float dx = match ? sx * (i + refine(1)) : 0.F;
  const float dy = match ? sy * (j + refine(stride)) : 0.F;
  if (hits_ && hits_ < 3 && dx * vx_ < 0.F) match = false;
  for (int q = 0; match && q < static_cast<int>(scores.size()); ++q) {
    if ((std::abs(q % stride - best % stride) > 2 || std::abs(q / stride - best / stride) > 2) &&
        scores[q] > score - .018F) match = false;
  }
  if (hits_ >= 3 && std::hypot(dx - vx_ * dt, dy - vy_ * dt) > 1.55F * sx) match = false;
  if (match && std::abs(dx) >= .45F * sx && score > scores[kY * stride + kX] + .005F) {
    const float gain = hits_ >= 3 ? .20F : 1.F / (1.F + hits_);
    vx_ += gain * (dx / dt - vx_);
    vy_ += gain * (dy / dt - vy_);
    seen_ms_ = ms;
    ++hits_;
  } else if (hits_ < 3) {
    hits_ = 0;
    vx_ = vy_ = 0.F;
  }
  last_ms_ = ms;
  if (hits_ > 0) {
    // A small lead counters stationary clutter inside the seed. Only
    // the input crop moves. Neither velocity nor box is published.
    reference_.x += vx_ * dt * 1.12F;
    reference_.y += vy_ * dt * 1.12F;
  }
  count_ = sample(im, reference_, previous_);
  if (!count_ || bbox_iou(reference_, prior) < .12F) {
    *this = {};
    return std::nullopt;
  }
  if (hits_ < 3 || std::abs(vx_) < .35F * reference_.width) return std::nullopt;
  // After 200 ms require subpixel agreement and cap the drift budget
  // at one fifth of the original width.
  const auto age = ms - seen_ms_;
  const bool supported = hits_ >= 8 && age <= 300 && match && score > .70F &&
      dx * vx_ >= 0.F && std::abs(vx_) * age <= 200.F * reference_.width;
  if (age > 200 && !supported) return std::nullopt;
  return reference_;
}

bool VehicleEntry::sample(const ImageView& image, const BBox& box, Grid& grid) {
  if (!sampleable(image, box, 72, 36)) return false;
  float total = 0, total_sq = 0;
  std::array<std::size_t, kCols> columns{};
  for (int i = 0; i < kCols; ++i) {
    columns[i] = 3 * static_cast<std::size_t>(
        box.x + (.06F + .88F * (i + .5F) / kCols) * box.width);
  }
  for (int j = 0; j < kRows; ++j) {
    const auto y = static_cast<std::size_t>(
        box.y + (.17F + .66F * (j + .5F) / kRows) * box.height);
    const auto* row = image.data + y * image.stride_bytes;
    for (int i = 0; i < kCols; ++i) {
      const auto* p = row + columns[i];
      const float value = (p[0] + p[1] + p[2]) / 3.F;
      total += value;
      total_sq += value * value;
      grid[j * kCols + i] = value;
    }
  }
  const float mean = total / grid.size();
  const float var = total_sq / grid.size() - mean * mean;
  if (var < 100.F) return false;
  const float scale = 1.F / std::sqrt(var);
  for (float& x : grid) x = (x - mean) * scale;
  return true;
}

void VehicleEntry::initialize(const ImageView& image, const BBox& seed, std::int64_t ms) {
  *this = {};
  if (ms < 0 || !positive_box(seed) || seed.width < 1.45F * seed.height ||
      seed.width > 3.5F * seed.height || seed.width * 3.F > image.width ||
      !sample(image, seed, reference_)) return;
  seed_ = seed;
  start_ = last_ = ms;
}

void VehicleEntry::observe(const ImageView& image, const BBox& tracked, std::int64_t ms) {
  if (!active() || attempts_ == 3 || hits_ >= 2) return;
  if (ms <= last_ || ms - start_ > 150 || !positive_box(tracked) ||
      bbox_iou(seed_, tracked) < .25F || std::abs(tracked.width - seed_.width) > .2F * seed_.width ||
      std::abs(tracked.height - seed_.height) > .2F * seed_.height) {
    *this = {};
    return;
  }
  ++attempts_;
  constexpr int nx = 14, ny = 5, stride = 2 * nx + 1;
  std::array<float, stride * (2 * ny + 1)> scores{};
  const float sx = seed_.width / 28, sy = seed_.height / 16;
  int best = 0;
  for (int j = -ny; j <= ny; ++j) {
    for (int i = -nx; i <= nx; ++i) {
      const BBox crop{seed_.x + i * sx, seed_.y + j * sy, seed_.width, seed_.height};
      Grid patch;
      const int k = (j + ny) * stride + i + nx;
      float dot = 0;
      if (sample(image, crop, patch))
        for (std::size_t q = 0; q < patch.size(); ++q) dot += reference_[q] * patch[q];
      scores[k] = dot / patch.size();
      if (scores[k] > scores[best]) best = k;
    }
  }
  const int x = best % stride - nx, y = best / stride - ny;
  const float peak = scores[best];
  if (peak < .60F || std::abs(x) == nx || std::abs(y) == ny) return;
  for (int i = 0; i < static_cast<int>(scores.size()); ++i) {
    if ((std::abs(i % stride - nx - x) > 2 || std::abs(i / stride - ny - y) > 2) &&
        scores[i] > peak - .06F) return;
  }
  const auto refine = [&](int step) {
    const float a = scores[best - step], b = scores[best + step];
    const float d = 2 * peak - a - b;
    return d > .01F ? .5F * (b - a) / d : 0.F;
  };
  const float dx = (x + refine(1)) * sx, dy = (y + refine(stride)) * sy;
  const float dt = (ms - start_) * .001F;
  const float vx = dx / dt, vy = dy / dt;
  if (std::abs(vx) < 2.F * seed_.width || std::abs(vx) > 6.F * seed_.width ||
      std::abs(vy) > .50F * std::abs(vx) ||
      std::abs(seed_.x + dx - tracked.x) > .18F * seed_.width ||
      std::abs(seed_.y + dy - tracked.y) > .18F * seed_.height) return;
  if (hits_ && (ms - last_ < 15 || std::abs(vx - vx_) > .18F * std::abs(vx) ||
                std::abs(vy - vy_) > .15F * std::abs(vx))) {
    *this = {};
    return;
  }
  vx_ = vx;
  vy_ = vy;
  ++hits_;
  last_ = ms;
}

std::optional<MotionSnapshot> VehicleEntry::estimate(std::int64_t now) const {
  if (hits_ < 2 || now <= last_ || now - last_ > 380 || now - start_ > 475)
    return std::nullopt;
  MotionSnapshot fit;
  fit.velocity_x = vx_;
  fit.velocity_y = vy_;
  const float dt = (now - start_) * .001F;
  fit.bbox = {seed_.x + vx_ * dt, seed_.y + vy_ * dt, seed_.width, seed_.height};
  fit.velocity_evidence_timestamp_ms = last_;
  return fit;
}

std::optional<MotionSnapshot> VehicleMotionHistory::entering(
    std::int64_t now, const BBox& raw, float psr, float apce,
    const MotionSnapshot& seed) const {
  if (count_ < 5 || count_ >= 15 || now <= samples_[count_ - 1].ms ||
      !positive_box(raw) || !(psr < -.12F && apce < -.16F)) return std::nullopt;
  const auto& a = samples_[0];
  const auto& b = samples_[4];
  const float dt = (b.ms - a.ms) * .001F;
  if (dt < .08F || dt > .25F || now - b.ms > 225) return std::nullopt;
  const float vx = (b.x - a.x) / dt, vy = (b.y - a.y) / dt;
  if (std::abs(vx) < 1.65F * a.w || std::abs(vx) > 5.F * a.w ||
      std::abs(vy) > .58F * std::abs(vx)) return std::nullopt;
  const auto x = [&](std::int64_t ms) { return a.x + vx * ((ms - a.ms) * .001F); };
  const auto y = [&](std::int64_t ms) { return a.y + vy * ((ms - a.ms) * .001F); };
  for (int i = 1; i <= 4; ++i) {
    const auto& s = samples_[i];
    if ((s.x - samples_[i - 1].x) * vx <= 0 || std::abs(x(s.ms) - s.x) > .045F * a.w ||
        std::abs(y(s.ms) - s.y) > .065F * a.h || std::abs(s.w - a.w) > .12F * a.w ||
        std::abs(s.h - a.h) > .15F * a.h) return std::nullopt;
  }
  const float lag = (x(now) - raw.x - .5F * raw.width) * std::copysign(1.F, vx) / a.w;
  if (lag < -.04F || lag > .55F || std::abs(y(now) - raw.y - .5F * raw.height) > .65F * a.h ||
      raw.width > .91F * a.w || raw.height < .98F * a.h) return std::nullopt;
  if (!positive_box(seed.bbox) || !seed.velocity_evidence_timestamp_ms ||
      *seed.velocity_evidence_timestamp_ms < a.ms || *seed.velocity_evidence_timestamp_ms > b.ms ||
      !(seed.velocity_x / vx > .80F && seed.velocity_x / vx < 2.F) ||
      !(std::abs(seed.velocity_y - vy) < .32F * std::abs(vx)) ||
      bbox_iou(seed.bbox, {x(now) - a.w * .5F, y(now) - a.h * .5F, a.w, a.h}) < .27F)
    return std::nullopt;
  const float delta = (seed.bbox.x + .5F * seed.bbox.width - raw.x - .5F * raw.width) *
      std::copysign(1.F, vx) / a.w;
  if (delta < .22F || delta > .90F) return std::nullopt;
  return seed;
}

void VehicleMotionHistory::observe(std::int64_t ms, const BBox& box) noexcept {
  if (!positive_box(box) || ms < 0 || (count_ && ms <= samples_[count_ - 1].ms)) {
    clear();
    return;
  }
  if (count_ == samples_.size()) {
    std::rotate(samples_.begin(), samples_.begin() + 1, samples_.end());
    --count_;
  }
  samples_[count_++] = {ms, box.x + .5F * box.width, box.y + .5F * box.height,
                        box.width, box.height};
}

// Two partially overlapping vehicles can first inflate the measured
// width, then present a taller peak as the tracker switches lanes. Use
// the trailing edge and the seed aspect only to start a bounded search.
std::optional<MotionSnapshot> VehicleMotionHistory::overlapping(
    std::int64_t now, const BBox& raw, const BBox& seed) const {
  if (!positive_box(raw) || !positive_box(seed)) return std::nullopt;
  auto fit = trend(now);
  if (!fit) return std::nullopt;
  auto& b = fit->bbox;
  const float u = std::abs(fit->velocity_x), v = std::abs(fit->velocity_y);
  if (b.width <= 1.35F * seed.width || u <= 1.5F * b.width ||
      v <= .08F * u || v >= .23F * u || raw.width >= .92F * b.width ||
      raw.height <= 1.13F * b.height || raw.height >= 1.4F * b.height ||
      b.width * seed.height <= 1.29F * b.height * seed.width ||
      bbox_iou(b, raw) <= .42F) return std::nullopt;
  const float w = b.height * seed.width / seed.height;
  if (fit->velocity_x < 0) b.x += b.width - w;
  b.width = w;
  b.y += std::copysign(.09F * b.height, fit->velocity_y);
  return fit;
}

std::optional<MotionSnapshot> VehicleMotionHistory::trend(std::int64_t now) const {
  if (count_ < 15) return std::nullopt;
  const auto* samples = samples_.data() + count_ - 15;
  // The three newest positions may already follow the visible rear.
  // Exclude them from the fit. They are still useful for testing lag.
  const auto average = [&](int i) {
    const auto& a = samples[i];
    const auto& b = samples[i + 1];
    const auto& c = samples[i + 2];
    return Sample{a.ms + ((b.ms - a.ms) + (c.ms - a.ms)) / 3,
                  (a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3,
                  (a.w + b.w + c.w) / 3, (a.h + b.h + c.h) / 3};
  };
  const auto a = average(0), b = average(9);
  const float dt = (b.ms - a.ms) * .001F;
  if (dt < .12F || dt > .60F || now <= samples[14].ms || now - b.ms > 300 ||
      b.w < .8F * a.w || b.w > 1.22F * a.w || b.h < .8F * a.h || b.h > 1.22F * a.h)
    return std::nullopt;
  const float vx = (b.x - a.x) / dt, vy = (b.y - a.y) / dt;
  if (std::abs(vx) < .8F * b.w || std::abs(vy) > .55F * std::abs(vx))
    return std::nullopt;
  const auto x = [&](std::int64_t ms) { return b.x + vx * ((ms - b.ms) * .001F); };
  const auto y = [&](std::int64_t ms) { return b.y + vy * ((ms - b.ms) * .001F); };
  for (int i = 0; i < 12; ++i) {
    const auto& p = samples[i];
    if (std::abs(p.x - x(p.ms)) > .10F * b.w || std::abs(p.y - y(p.ms)) > .10F * b.h)
      return std::nullopt;
  }
  MotionSnapshot fit;
  fit.bbox = {x(now) - .5F * b.w, y(now) - .5F * b.h, b.w, b.h};
  fit.velocity_x = vx;
  fit.velocity_y = vy;
  fit.velocity_evidence_timestamp_ms = samples[11].ms;
  return fit;
}

VehicleMotionHistory::Sample VehicleMotionHistory::mean(int start) const {
  Sample p{};
  for (int i = start; i < start + 7; ++i) {
    p.x += samples_[i].x / 7;
    p.y += samples_[i].y / 7;
    p.w += samples_[i].w / 7;
    p.h += samples_[i].h / 7;
  }
  p.ms = samples_[start + 3].ms;
  return p;
}

// A narrow hand selection may show only the back of a vehicle. As the
// tracker grows into the neighbouring lane, the trailing edge is less
// sensitive to width drift than the centre. Exclude the last two samples
// and require consistent direction, scale and residuals over both windows.
std::optional<MotionSnapshot> VehicleMotionHistory::trailing_edge(
    std::int64_t now, const BBox& raw, float horizontal_velocity) const {
  if (count_ != samples_.size() || now <= samples_.back().ms || !positive_box(raw) ||
      !std::isfinite(horizontal_velocity) || horizontal_velocity == 0.F) return std::nullopt;

  const float side = horizontal_velocity < 0.F ? 1.F : -1.F;
  const auto edge = [side](const Sample& p) { return p.x + .5F * side * p.w; };
  const auto start = mean(1), middle = mean(13), prior = mean(17), end = mean(27);
  const float early = (middle.ms - start.ms) * .001F;
  const float dt = (end.ms - prior.ms) * .001F;
  const float gap = (now - end.ms) * .001F;
  if (dt < .16F || dt > .6F || gap <= 0.F || gap > .4F || early < .20F || early > .72F ||
      end.h < .8F * start.h || end.h > 1.22F * start.h ||
      end.w < .75F * start.w || end.w > 1.4F * start.w ||
      raw.width < .75F * end.w || raw.width > 1.4F * end.w ||
      raw.height < .6F * end.h || raw.height > 1.06F * end.h) return std::nullopt;

  const float early_vx = (edge(middle) - edge(start)) / early;
  const float vx = (edge(end) - edge(prior)) / dt;
  // Vertical drift often begins earlier, as the leading end disappears.
  const float vy = (middle.y - start.y) / early;
  if (vx * side >= -1.3F * end.w || vx * early_vx <= 0.F || std::abs(vx) > 4.F * end.w ||
      vx / early_vx < .65F || vx / early_vx > 1.2F || std::abs(vy) > .55F * std::abs(vx))
    return std::nullopt;
  for (std::size_t i = 0; i < samples_.size() - 2; ++i) {
    const auto& p = samples_[i];
    const float time = (p.ms - end.ms) * .001F;
    if (std::abs(edge(p) - edge(end) - vx * time) > .25F * end.w ||
        std::abs(p.y - end.y - vy * time) > .4F * end.h) return std::nullopt;
  }

  MotionSnapshot fit;
  const float width = std::min(1.4F * end.h, end.w);
  fit.bbox = {end.x + .5F * side * (end.w - width) - .5F * width + gap * vx,
              end.y - .5F * end.h + gap * vy, width, end.h};
  if (!positive_box(fit.bbox)) return std::nullopt;
  fit.velocity_x = vx;
  fit.velocity_y = vy;
  fit.velocity_evidence_timestamp_ms = samples_[samples_.size() - 3].ms;
  return fit;
}

std::optional<BBox> vehicle_return_crop(
    const DetectorBatch& batch, const DetectorProfile& profile, const BBox& request,
    const BBox& motion, FrameSize size) {
  if (batch.purpose != DetectorRequestPurpose::kSearchRecovery ||
      !positive_box(request) || !positive_box(motion)) return std::nullopt;
  std::optional<BBox> pick;
  const float diagonal = std::hypot(request.width, request.height);
  int nearby = 0;
  for (const auto& c : batch.candidates) {
    if (c.class_id != 2) continue;
    const int tier = profile.recovery_tier(c.class_id, c.confidence);
    const auto& b = c.bbox;
    if (!tier || !positive_box(b)) continue;
    const float distance = std::hypot(b.x - request.x + .5F * (b.width - request.width),
                                      b.y - request.y + .5F * (b.height - request.height));
    // A second plausible vehicle, including a weak candidate, vetoes
    // the local crop. The ordinary candidate table still sees the batch.
    if (b.width >= .45F * request.width && b.height >= .55F * request.height &&
        b.width <= 1.7F * request.width && b.height <= 1.7F * request.height &&
        distance <= .50F * diagonal && ++nearby > 1) return std::nullopt;
    if (tier == 2 && b.width >= .55F * request.width && b.height >= .65F * request.height &&
        b.width <= 1.3F * request.width && b.height <= 1.3F * request.height &&
        distance <= .40F * diagonal) pick = b;
  }
  const auto inside = [&](const BBox& box) {
    return box.x > 1.F && box.y > 1.F && box.x + box.width < size.width - 1.F &&
           box.y + box.height < size.height - 1.F;
  };
  if (!pick || !inside(*pick)) return std::nullopt;
  pick->x += motion.x - request.x + .5F * (motion.width - request.width);
  pick->y += motion.y - request.y + .5F * (motion.height - request.height);
  return inside(*pick) ? pick : std::nullopt;
}

std::optional<MotionSnapshot> VehicleMotionHistory::shortening(
    std::int64_t now, const BBox& raw, float apce_delta, ExtentPolicy policy) const {
  if (count_ != samples_.size() || now <= samples_.back().ms || !positive_box(raw) ||
      !std::isfinite(apce_delta)) return std::nullopt;

  // Two almost equally sized, elongated views, then sustained one-axis
  // contraction. Avoid rapid turns and the fast passages already covered
  // by the short fit. Do not treat a zoom as a disappearing front.
  const auto a = mean(0), b = mean(21);
  const float dt = (b.ms - a.ms) * .001F, gap = (now - b.ms) * .001F;
  // A long trailer can yield a strong peak on its rear after the cab
  // disappears. Only allow this exception for a sustained, deeper loss
  // of length in a wide search window. Keep the same lateral fit checks.
  const bool long_body = policy == ExtentPolicy::kWide &&
      a.w > 2.F * a.h && b.w > .80F * a.w && raw.width < .70F * a.w &&
      samples_.back().w < .84F * a.w;
  if (dt <= .35F || dt >= 1.15F || gap <= 0 || gap >= .65F ||
      (!long_body && (apce_delta >= -.09F || b.w <= .91F * a.w)) ||
      a.w < 1.6F * a.h || b.w >= 1.09F * a.w ||
      b.h < .85F * a.h || b.h > 1.15F * a.h || raw.height <= .85F * a.h ||
      raw.height >= 1.15F * a.h || raw.width >= .8F * a.w ||
      samples_.back().w >= .9F * a.w) return std::nullopt;

  const float sign = std::copysign(1.F, b.x - a.x);
  const auto rear = [&](const Sample& p) { return p.x - sign * .5F * p.w; };
  const float vx = (rear(b) - rear(a)) / dt, vy = (b.y - a.y) / dt;
  if (sign * vx < (long_body ? .65F : .8F) * a.w || sign * vx > 2.F * a.w ||
      std::abs(vy) > .40F * std::abs(vx)) return std::nullopt;
  for (int i = 0; i < 28; ++i) {
    const auto& p = samples_[i];
    const float elapsed = (p.ms - a.ms) * .001F;
    if (std::abs(rear(a) + vx * elapsed - rear(p)) > .15F * a.w ||
        std::abs(a.y + vy * elapsed - p.y) > .20F * a.h) return std::nullopt;
  }
  const float x = rear(b) + vx * gap + sign * .5F * a.w, y = b.y + vy * gap;
  const float lag = sign * (x - raw.x - .5F * raw.width) / a.w;
  // Fast vehicles can move a tenth of their length in fewer than
  // three frames. Require at least 100 ms of displacement as well.
  if (policy != ExtentPolicy::kOriginal && lag < .10F * sign * vx / a.w)
    return std::nullopt;
  if (lag < .10F || lag > .35F || std::abs(y - raw.y - .5F * raw.height) > .20F * a.h ||
      std::abs(lag - .5F * (1.F - raw.width / a.w)) > .15F) return std::nullopt;
  MotionSnapshot m;
  // A shortening rear edge overestimates speed if the trailer is
  // turning. Extrapolate the centre and damp the transverse component.
  m.velocity_x = long_body && b.w < a.w ? (b.x - a.x) / dt : vx;
  m.velocity_y = long_body ? .70F * vy : vy;
  m.bbox = {x - .5F * a.w, y - .5F * b.h, a.w, b.h};
  m.velocity_evidence_timestamp_ms = samples_[27].ms;
  return m;
}

void VehicleWidthSupport::observe(std::int64_t now, std::int64_t source,
                                  std::int64_t stale_ms, const std::optional<BBox>& unique,
                                  float vx, float vy) {
  paired_ = false;
  if (!unique || !positive_box(*unique) || !std::isfinite(vx) || !std::isfinite(vy) ||
      source < 0 || source > now || now - source > stale_ms || (source_ && source <= *source_)) {
    source_.reset();
    return;
  }
  if (source_ && source - *source_ <= 250) {
    const float dt = (source - *source_) * .001F;
    BBox projected = detection_;
    projected.x += vx * dt;
    projected.y += vy * dt;
    paired_ = positive_box(projected) && bbox_iou(projected, *unique) >= .70F;
  }
  source_ = source;
  detection_ = *unique;
}

std::optional<BBox> VehicleWidthSupport::crop(
    std::int64_t now, std::int64_t stale_ms, const BBox& seed,
    const BBox& predicted, const MotionSnapshot& trend) const {
  if (!paired_ || !source_ || now < *source_ || now - *source_ > stale_ms ||
      !positive_box(seed) || !positive_box(predicted)) return std::nullopt;
  const float vx = trend.velocity_x, vy = trend.velocity_y;
  if (!std::isfinite(vx) || !std::isfinite(vy) || std::abs(vx) <= seed.width ||
      std::abs(vy) >= .30F * std::abs(vx) || seed.width <= 1.45F * seed.height ||
      predicted.width <= 1.32F * seed.width || predicted.height <= .82F * seed.height ||
      predicted.height >= 1.35F * seed.height ||
      predicted.width * seed.height <= 1.15F * seed.width * predicted.height ||
      detection_.width < .80F * seed.width || detection_.width >= 1.25F * seed.width ||
      detection_.width >= .86F * predicted.width || detection_.height < .80F * predicted.height ||
      detection_.height >= 1.25F * predicted.height) return std::nullopt;

  // The peak may have expanded backwards over the following car. Check
  // direction and lane. Never move a crop towards a different lane.
  const float dt = (now - *source_) * .001F;
  const float dx = detection_.x + .5F * detection_.width + vx * dt -
                   predicted.x - .5F * predicted.width;
  const float dy = detection_.y + .5F * detection_.height + vy * dt -
                   predicted.y - .5F * predicted.height;
  if (dx * vx <= 0 || std::abs(dx) > .25F * predicted.width ||
      std::abs(dy) > .15F * predicted.height) return std::nullopt;
  const float h = std::min(predicted.height, 1.10F * seed.height);
  const float w = h * seed.width / seed.height;
  const float cx = predicted.x + .5F * predicted.width +
      std::copysign(.5F * (predicted.width - w), vx);
  const float cy = predicted.y + .5F * predicted.height;
  const BBox crop{cx - .5F * w, cy - .5F * h, w, h};
  if (!positive_box(crop)) return std::nullopt;
  return crop;
}

std::optional<MotionSnapshot> VehicleMotionHistory::longer_trend(
    std::int64_t now, const BBox& raw, float psr_delta, float apce_delta,
    const std::optional<MotionSnapshot>& recent) const {
  if (count_ != samples_.size() || now <= samples_.back().ms ||
      psr_delta >= -.16F || apce_delta >= -.07F) return std::nullopt;

  // Longer baseline for gradual shortening or apparent deceleration.
  // Check both segments for lateral consistency before using their slope.
  const auto a = mean(0), b = mean(21);
  const float dt = (b.ms - a.ms) * .001F;
  const float gap = (now - b.ms) * .001F;
  if (dt <= .35F || dt >= 1.15F || gap <= 0 || gap >= .65F ||
      b.h < .85F * a.h || b.h > 1.22F * a.h) return std::nullopt;
  const float vx = (b.x - a.x) / dt, vy = (b.y - a.y) / dt;
  for (int i = 0; i < 28; ++i) {
    const auto& p = samples_[i];
    const float elapsed = (p.ms - a.ms) * .001F;
    if (std::abs(a.x + vx * elapsed - p.x) > .15F * a.w ||
        std::abs(a.y + vy * elapsed - p.y) > .20F * a.h) return std::nullopt;
  }
  const float sign = std::copysign(1.F, vx);
  const auto& last = samples_.back();
  const float lag = sign * (b.x + vx * gap - raw.x - .5F * raw.width) / b.w;
  const bool slow = raw.width < .72F * a.w && b.w < .86F * a.w &&
      std::abs(vx) > .30F * a.w && std::abs(vx) < .9F * a.w &&
      std::abs(vy) < .25F * std::abs(vx) && raw.height > .80F * a.h &&
      raw.height < 1.20F * a.h && psr_delta < -.20F && apce_delta < -.15F;
  const bool decelerating = recent && vx * recent->velocity_x > 0 && lag > .23F &&
      std::abs(vx) > 1.10F * std::abs(recent->velocity_x) &&
      std::abs(vx) < 1.40F * std::abs(recent->velocity_x) &&
      std::abs(vy) < .40F * std::abs(vx) &&
      sign * (b.x + vx * ((last.ms - b.ms) * .001F) - last.x) > .12F * b.w;
  if (!slow && !decelerating) return std::nullopt;
  // With the front hidden but height unchanged, estimate motion of the
  // trailing edge and restore the earlier extent for the search crop.
  MotionSnapshot m;
  const float offset = slow ? .5F * sign * (a.w - b.w) : 0.F;
  const float width = slow ? a.w : b.w;
  m.velocity_x = vx + offset / dt;
  m.velocity_y = vy;
  m.bbox = {b.x - .5F * width + offset + m.velocity_x * gap,
            b.y - .5F * b.h + vy * gap, width, b.h};
  m.velocity_evidence_timestamp_ms = samples_[27].ms;
  return m;
}

// A cab or trailer can keep producing a high peak after the centre has
// stopped following the vehicle. Fit 17 samples first. Later samples
// may only extend the fit if the long-body checks below pass.
std::optional<MotionSnapshot> VehicleMotionHistory::occluded_trend(
    std::int64_t now, const BBox& raw, float psr, float apce,
    bool appearance_conflict, bool unclassified, bool long_load, bool contraction_guard) const {
  if (count_ != samples_.size() || now <= samples_.back().ms || !positive_box(raw) ||
      !std::isfinite(psr) || !std::isfinite(apce)) return std::nullopt;
  const auto a = mean(0), b = mean(10);
  const float dt = (b.ms - a.ms) * .001F;
  if (dt <= .08F || dt >= .55F) return std::nullopt;
  const float vx = (b.x - a.x) / dt, vy = (b.y - a.y) / dt;
  if (!(std::abs(vx) > .60F * a.w && std::abs(vx) < 3.4F * a.w &&
        std::abs(vy) <= .48F * std::abs(vx))) return std::nullopt;
  const auto x = [&](std::int64_t ms) { return a.x + vx * ((ms - a.ms) * .001F); };
  const auto y = [&](std::int64_t ms) { return a.y + vy * ((ms - a.ms) * .001F); };
  bool height_scatter = false;
  for (int i = 0; i <= 16; ++i) {
    const auto& s = samples_[i];
    if (std::abs(y(s.ms) - s.y) > .075F * a.h) height_scatter = true;
    if (std::abs(x(s.ms) - s.x) > .075F * a.w || std::abs(y(s.ms) - s.y) > .12F * a.h ||
        std::abs(s.w - a.w) > .12F * a.w || std::abs(s.h - a.h) > .13F * a.h)
      return std::nullopt;
  }
  // Normalise the lag in the direction of travel. A long trailer can
  // shrink in both axes, or pick up a tall foreground structure.
  const float dx = (x(now) - raw.x - .5F * raw.width) * std::copysign(1.F, vx) / a.w;
  const float dy = (y(now) - raw.y - .5F * raw.height) * std::copysign(1.F, vy) / a.h;
  const bool long_body = a.w > 1.8F * a.h && a.w > 220.F &&
      std::abs(dx) < .32F && std::abs(dy) < .66F;
  const bool shortened = long_body && a.w > 415.F && dx > .15F &&
      raw.width < .73F * a.w && raw.height < .86F * a.h;
  const bool tall = long_body && raw.height > 1.27F * a.h && raw.width < .90F * a.w &&
      dx > .08F && std::abs(dy) > .13F;
  const bool diagonal = std::abs(vy) >= .18F * std::abs(vx) && std::abs(vx) > .85F * a.w;
  const bool crossed = diagonal && std::abs(dx) < .32F && dy > .38F && dy < .85F &&
      psr < -.22F && apce < -.15F;
  const bool fragment = diagonal && !appearance_conflict &&
      std::abs(dx) < .38F && std::abs(dy) < .48F &&
      ((raw.height < .74F * a.h && std::max(dx, dy) > .20F && apce < -.08F && psr < -.13F) ||
       (raw.height < .95F * a.h && psr < -.24F && apce < -.22F));
  // A tower crossing a long load can shrink the horizontal span while
  // the peak locks on a vertical truss. Require sustained opposite scale
  // changes and a lag behind an independently stable early trajectory.
  const bool upright = long_load && !unclassified && a.w > 2.40F * a.h &&
      std::abs(vx) > .85F * a.w && std::abs(vy) < .22F * std::abs(vx) &&
      dx > .18F && dx < .45F && std::abs(dy) < .42F &&
      raw.height > 1.18F * a.h && raw.width < .85F * a.w &&
      samples_[35].w < .94F * a.w && samples_[35].h > 1.01F * a.h &&
      samples_[35].w < .96F * samples_[31].w && samples_[35].h > 1.04F * samples_[31].h;
  // A nearly horizontal long body may lose length with no class match.
  const bool contracting = contraction_guard && unclassified && long_load && a.w > 2.5F * a.h &&
      std::abs(vx) > .9F * a.w && std::abs(vy) < .18F * std::abs(vx) &&
      dx > .09F && dx < .45F && std::abs(dy) > .08F && std::abs(dy) < .50F &&
      raw.width < .91F * a.w && samples_[35].w < .95F * a.w &&
      samples_[35].w < .96F * samples_[31].w && psr < -.05F && apce < -.10F;
  // For a diagonal crossing require two-axis lag, horizontal contraction
  // and a falling response. Vertical jitter alone cannot start a search.
  const bool pinched = contraction_guard && !unclassified && diagonal &&
      a.w > 1.55F * a.h && a.w < 2.6F * a.h &&
      std::abs(vx) > 1.30F * a.w && std::abs(vx) < 2.4F * a.w &&
      dx > .17F && dx < .40F && dy > .12F && dy < .45F &&
      raw.width > .72F * a.w && raw.width < .88F * a.w &&
      raw.height > .90F * a.h && raw.height < 1.16F * a.h &&
      samples_[35].w < .94F * a.w && samples_[35].w < .96F * samples_[31].w &&
      psr < -.10F && apce < -.10F;
  if (!pinched && height_scatter) return std::nullopt;
  if (!pinched && !contracting && !shortened && (unclassified || !(tall || crossed || fragment || upright)))
    return std::nullopt;
  MotionSnapshot fit;
  if (upright || contracting) {
    // Long and nearly horizontal, with stable early shape. Refit using
    // two separated windows ending before the vertical stretch. A tiny
    // slope error can put the first confirmation one cab length ahead.
    const auto c = mean(21);
    const float span = (c.ms - a.ms) * .001F, age = (now - c.ms) * .001F;
    if (span > .3F && span < 1.2F && age > 0 && age < .6F &&
        c.w > .88F * a.w && c.w < 1.15F * a.w && c.h > .85F * a.h && c.h < 1.14F * a.h) {
      const float u = (c.x - a.x) / span, v = (c.y - a.y) / span;
      bool stable = u / vx > .80F && u / vx < 1.15F && std::abs(v) < .22F * std::abs(u);
      for (int i = 17; stable && i < 28; ++i) {
        const auto& s = samples_[i];
        const float elapsed = (s.ms - a.ms) * .001F;
        stable = std::abs(a.x + u * elapsed - s.x) < .10F * a.w &&
                 std::abs(a.y + v * elapsed - s.y) < .12F * a.h;
      }
      if (stable) {
        fit.velocity_x = u;
        fit.velocity_y = v;
        fit.bbox = {c.x + u * age - .48F * a.w, c.y + v * age - .48F * a.h,
                    .96F * a.w, .96F * a.h};
        fit.velocity_evidence_timestamp_ms = samples_[27].ms;
        return fit;
      }
    }
  }
  fit.velocity_x = vx;
  fit.velocity_y = vy;
  const float half = pinched ? .48F : .45F;
  fit.bbox = {x(now) - half * a.w, y(now) - half * a.h, 2 * half * a.w, 2 * half * a.h};
  if (!positive_box(fit.bbox)) return std::nullopt;
  fit.velocity_evidence_timestamp_ms = samples_[16].ms;
  return fit;
}

std::optional<MotionSnapshot> VehicleMotionHistory::passage(
    std::int64_t now, const BBox& raw, float psr_delta, float apce_delta,
    bool appearance_conflict) const {
  if (!(std::isfinite(raw.x) && std::isfinite(raw.y) && std::isfinite(raw.width) &&
        std::isfinite(raw.height) && raw.width > 0 && raw.height > 0 && std::isfinite(psr_delta) &&
        std::isfinite(apce_delta)) ||
      (apce_delta > -.12F && !(apce_delta < -.07F && psr_delta < -.10F)))
    return std::nullopt;
  const auto fit = trend(now);
  if (auto earlier = longer_trend(now, raw, psr_delta, apce_delta, fit)) return earlier;
  if (!fit) return std::nullopt;
  const auto& b = fit->bbox;
  const auto& prev = samples_[count_ - 1];
  const float x = b.x + .5F * b.width;
  const float vx = fit->velocity_x;
  const float sign = std::copysign(1.F, vx);
  const float lag = sign * (x - raw.x - .5F * raw.width) / b.width;
  const float prior = sign * (x - vx * ((now - prev.ms) * .001F) - prev.x) / b.width;
  const float aspect = raw.width * b.height / (raw.height * b.width);
  const bool lagging = std::abs(vx) >= 1.5F * b.width && prior >= .06F &&
      (lag >= .16F || (lag > .09F && aspect < .83F && psr_delta < -.17F)) &&
      (psr_delta <= -.08F || aspect <= .90F || lag >= .20F);
  if (lagging || (appearance_conflict && aspect < .91F)) return fit;
  return std::nullopt;
}

void VehicleLateralExit::forecast(const BBox& gate, int width, float vx, std::int64_t ms) {
  if (at_edge()) return;
  *this = {};
  forecast_ = true;
  right_edge_ = vx > 0 ? width : 0;
  previous_ = reference_ = gate;
  previous_ms_ = ms;
}

void VehicleBoundaryWindow::predict(const MotionSnapshot& seed, std::int64_t ms, FrameSize frame,
                                    bool direct) {
  clear();
  const auto& box = seed.bbox;
  const float vx = seed.velocity_x;
  if (ms < 0 || !positive_box(box) || !std::isfinite(vx) || !std::isfinite(seed.velocity_y) ||
      box.x < 0 || box.x + box.width > frame.width || box.width * 3.F > frame.width ||
      box.y < 0 || box.y + box.height > frame.height ||
      std::abs(vx) < (direct ? 1.1F : 2.F) * box.width || std::abs(seed.velocity_y) > .5F * std::abs(vx))
    return;
  const float distance = vx > 0 ? frame.width - box.x - .5F * box.width
                                : box.x + .5F * box.width;
  const float dt = distance / std::abs(vx);
  const float y = box.y + seed.velocity_y * dt;
  if (distance <= 0 || dt > 1.F || y < 0 || y + box.height >= frame.height) return;
  seed_ = seed;
  start_ = last_ = ms;
  width_ = frame.width;
}

void VehicleBoundaryWindow::approach(const BBox& observed, std::int64_t ms,
                                     float vx, float vy, FrameSize frame) {
  if (active() || !positive_box(observed)) return;
  // The motion estimator can zero horizontal velocity once the crop
  // touches the frame edge. Take one snapshot well before that point.
  const float margin = vx > 0 ? frame.width - observed.x - observed.width : observed.x;
  if (margin < .35F * observed.width || margin >= .75F * observed.width) return;
  MotionSnapshot seed;
  seed.bbox = observed;
  seed.velocity_x = vx;
  seed.velocity_y = vy;
  predict(seed, ms, frame, true);
  direct_ = active();
}

void VehicleBoundaryWindow::observe(const BBox& box, std::int64_t ms) {
  if (!seed_ || !positive_box(box) || ms <= last_) return;
  const auto& src = seed_->bbox;
  const float vx = seed_->velocity_x;
  const float dt = (ms - start_) * .001F;
  const float dx = box.x - src.x + .5F * (box.width - src.width) - vx * dt;
  const float dy = box.y - src.y + .5F * (box.height - src.height) - seed_->velocity_y * dt;
  const float margin = vx > 0 ? width_ - box.x - box.width : box.x;
  const float extent = margin + box.width;
  const bool near = margin < .10F * src.width;
  const bool reversed = last_ > start_ && extent > last_extent_ + .08F * src.width;
  if (reversed || std::abs(dy) > .55F * src.height ||
      (!near && std::abs(dx) > .35F * src.width)) {
    if (reversed || ++deviating_ >= 2) {
      clear();
      return;
    }
  } else {
    deviating_ = 0;
  }
  near_ = near ? near_ + 1U : 0U;
  widest_ = std::max(widest_, box.width);
  last_extent_ = extent;
  last_margin_ = margin;
  last_ = ms;
}

bool VehicleBoundaryWindow::update(std::int64_t ms, VehicleLateralExit& edge) {
  if (!seed_) return false;
  if (ms < last_ || ms - start_ > 1000) {
    clear();
    return false;
  }
  const auto& box = seed_->bbox;
  const float vx = seed_->velocity_x;
  const float dt = (ms - start_) * .001F;
  const float distance = (vx > 0 ? width_ - box.x : box.x + box.width) -
      .5F * box.width - std::abs(vx) * dt;
  if (distance > 0) return false;
  // A healthy full-width stop or turn supersedes the old velocity.
  // With no recent observation, never prolong a pure prediction at exit.
  if (last_ > start_ && ms - last_ <= 100 &&
      (near_ < 2 || last_extent_ - last_margin_ > .92F * widest_)) {
    clear();
    return false;
  }
  const float y = box.y + seed_->velocity_y * dt;
  edge.forecast({vx > 0 ? width_ - box.width : 0.F, y, box.width, box.height},
                width_, vx, ms);
  clear();
  return true;
}

std::optional<BBox> VehicleEntryBlend::step(
    const BBox& box, std::int64_t ms, bool begin, float vx, float vy) {
  std::optional<BBox> result;
  if (begin) easing_ = true;
  if (easing_ && last_ms_ >= 0 && ms > last_ms_ && ms - last_ms_ <= 100) {
    const float dx = box.x - last_.x + .5F * (box.width - last_.width);
    const float dy = box.y - last_.y + .5F * (box.height - last_.height);
    const float distance = std::hypot(dx, dy);
    const float step = std::max(.12F * box.width, .00140F * std::hypot(vx, vy) * (ms - last_ms_));
    if (dx * vx > 0 && distance > step && step > 0)
      result = BBox{box.x - dx * (1 - step / distance), box.y - dy * (1 - step / distance),
                    box.width, box.height};
  }
  easing_ = result.has_value();
  last_ = result.value_or(box);
  last_ms_ = ms;
  return result;
}

float VehicleLateralExit::margin(const BBox& box) const {
  return right_edge_ ? right_edge_ - box.x - box.width : box.x;
}

void VehicleLateralExit::observe(const BBox& box, std::int64_t ms, float vx, float vy,
                                 int image_width) {
  if (forecast_) return;
  if (!positive_box(box) || !std::isfinite(vx) || !std::isfinite(vy) ||
      image_width <= 0 || ms < 0 || (steps_ && ms <= previous_ms_)) {
    *this = {};
    return;
  }
  previous_ms_ = ms;
  if (!steps_) {
    if (std::abs(vx) < 1.25F * box.width || std::abs(vy) > .55F * std::abs(vx) ||
        box.width * 3.F > image_width)
      return;
    right_edge_ = vx > 0 ? image_width : 0;
    if (margin(box) > .5F * box.width || margin(box) <= 1.F) return;
    reference_ = previous_ = box;
    least_extent_ = extent(box);
    approach_ms_ = ms;
    steps_ = 1;
    return;
  }
  if (!touched_) {
    const float step = extent(previous_) - extent(box);
    if (ms - approach_ms_ > 550 || step < -.06F * reference_.width ||
        step > .4F * reference_.width || std::abs(box.y - previous_.y) > .3F * reference_.height ||
        box.width < .65F * reference_.width || box.width > 1.3F * reference_.width) {
      *this = {};
      return;
    }
    ++steps_;
    touched_ = steps_ >= 3 && margin(box) <= 1.F &&
        extent(reference_) - extent(box) >= .12F * reference_.width;
  } else if (margin(box) > .20F * reference_.width ||
             (ms - approach_ms_ > 1200 && box.width > .85F * reference_.width)) {
    // A continuous healthy observation can stop or turn back inside.
    *this = {};
    return;
  }
  least_extent_ = std::min(least_extent_, extent(box));
  previous_ = box;
}

bool VehicleLateralExit::conflicts(const BBox& raw, float psr, float apce) const {
  if (forecast_) return true;
  if (!touched_) return false;
  if (!positive_box(raw)) return true;
  const float dy = std::abs(raw.y - previous_.y + .5F * (raw.height - previous_.height));
  const float retreat = (extent(raw) - least_extent_) / reference_.width;
  const bool drop = psr < -.15F && apce < -.12F;
  return dy > .55F * reference_.height || retreat > .45F ||
      (drop && (retreat > .11F || margin(raw) > .06F * reference_.width));
}

void VehicleLateralExit::tracker_sample(std::int64_t ms, std::optional<BBox> observed,
                                         std::int64_t max_gap_ms) {
  if (!at_edge()) return;
  const unsigned prior = inward_steps_;
  detector_sample(ms, observed, max_gap_ms);
  // Three distinct frames. Recent/Safe agreement is one sample per frame.
  inward_steps_ = inward_ ? std::min(2U, prior + 1U) : 0U;
  inward_ = inward_steps_ == 2 && entry_ && entry_->width >= .60F * reference_.width;
}

void VehicleLateralExit::detector_sample(std::int64_t ms, std::optional<BBox> unique,
                                         std::int64_t max_gap_ms) {
  if (!at_edge()) return;
  const auto prior = entry_;
  inward_steps_ = 0;
  inward_ = false;
  entry_.reset();
  if (!unique || ms <= previous_ms_ || ms <= entry_ms_ || !positive_box(*unique)) return;
  const auto& b = *unique;
  const float y = b.y + .5F * b.height;
  const float dy = y - previous_.y - .5F * previous_.height;
  if (std::abs(dy) > .45F * reference_.height ||
      b.width < .22F * reference_.width || b.width > 1.30F * reference_.width ||
      b.height < .60F * reference_.height || b.height > 1.40F * reference_.height ||
      margin(b) < -1.F || margin(b) > .50F * reference_.width) return;
  if (prior && ms - entry_ms_ <= max_gap_ms &&
      std::abs(y - prior->y - .5F * prior->height) < .25F * reference_.height) {
    const float growth = (extent(b) - extent(*prior)) / reference_.width;
    inward_ = growth > .08F && growth < .55F && b.width >= .9F * prior->width;
  }
  // Start near the same boundary. Every later sample must continue the
  // inward movement. An empty, ambiguous or stale batch breaks the chain.
  if (!inward_ && margin(b) > .06F * reference_.width) return;
  entry_ = b;
  entry_ms_ = ms;
}

bool VehicleLateralExit::permits_return(const BBox& tracker, std::int64_t now,
                                        std::int64_t stale_ms) const {
  return !at_edge() || (inward_ && entry_ && now >= entry_ms_ && now - entry_ms_ <= stale_ms &&
                       positive_box(tracker) && bbox_iou(*entry_, tracker) >= .5F);
}

std::optional<VehicleColorHistory::Chroma> VehicleColorHistory::sample(
    const ImageView& image, const BBox& box) {
  if (!sampleable(image, box, 24, 24)) return std::nullopt;
  Chroma counts{};
  for (int y = 0; y < 16; ++y) {
    const auto iy = static_cast<std::size_t>(box.y + (y + .5F) * box.height / 16);
    const auto* row = image.data + iy * image.stride_bytes;
    for (int x = 0; x < 16; ++x) {
      const auto* p = row + 3 * static_cast<std::size_t>(box.x + (x + .5F) * box.width / 16);
      for (int c = 0; c < 3; ++c) {
        const int diff = p[c] - p[(c + 1) % 3];
        counts[2 * c] += diff > 25;
        counts[2 * c + 1] += diff < -25;
      }
    }
  }
  return counts;
}

void VehicleColorHistory::observe(const ImageView& image, const BBox& box, std::int64_t ms) {
  if (latest_ && ms - *latest_ < 400) return;
  if (const auto colors = sample(image, box)) {
    views_[next_] = *colors;
    times_[next_] = ms;
    next_ = (next_ + 1) % views_.size();
    latest_ = ms;
  }
}

bool VehicleColorHistory::contradicts(
    const ImageView& image, const BBox& box, std::int64_t ms,
    bool long_unclassified_loss) const {
  if (!latest_ || ms < *latest_ || ms - *latest_ > 5000) return false;
  const auto colors = sample(image, box);
  if (!colors) return false;
  // A channel difference covers at least 1/5 of three trusted views but
  // no more than 1/15 of this crop. Grey and low-contrast references abstain.
  for (std::size_t c = 0; c < colors->size(); ++c) {
    int conflicts = 0;
    for (std::size_t i = 0; i < views_.size(); ++i) {
      if (!times_[i] || ms - *times_[i] > 5000) continue;
      const int before = views_[i][c], current = (*colors)[c];
      // With no detector class to verify a long-lost object, a small
      // remnant at the edge of a background crop can survive the
      // absolute test. Also check loss of a dominant (>30%) colour.
      if ((before >= 51 && current <= 17) ||
          (long_unclassified_loss && before >= 77 && current * 2 < before))
        ++conflicts;
    }
    if (conflicts >= 3) return true;
  }
  return false;
}

bool VehiclePatch::sample(const ImageView& image, const BBox& box, Grid& grid) {
  if (!sampleable(image, box, kCols * 2, kRows * 2)) return false;
  std::array<std::size_t, kCols> ix{};
  for (int x = 0; x < kCols; ++x)
    ix[x] = static_cast<std::size_t>(box.x + (x + .5F) * box.width / kCols);
  float mean = 0;
  for (int y = 0; y < kRows; ++y) {
    const auto iy = static_cast<std::size_t>(box.y + (y + .5F) * box.height / kRows);
    const auto* row = image.data + iy * image.stride_bytes;
    for (int x = 0; x < kCols; ++x) {
      const auto* p = row + 3 * ix[x];
      const float value = (p[0] + p[1] + p[2]) / 3.F;
      grid[y * kCols + x] = value;
      mean += value;
    }
  }
  mean /= grid.size();
  float var = 0;
  for (auto& t : grid) {
    t -= mean;
    var += t * t;
  }
  const float sigma = std::sqrt(var / grid.size());
  if (sigma < 7.F) return false;
  for (auto& t : grid) t /= sigma;
  return true;
}

void VehiclePatch::initialize(const ImageView& image, const BBox& seed, std::int64_t ms,
                              bool stationary_guard, bool overlap_guard, bool patch_guard) {
  *this = {};
  stationary_guard_ = stationary_guard;
  overlap_guard_ = overlap_guard;
  patch_guard_ = patch_guard;
  seed_ = seed;
  time_ = ms;
  ready_ = ms >= 0 && sample(image, seed, reference_);
}

float VehiclePatch::correlation(const ImageView& image, const BBox& box) const {
  Grid grid;
  if (!sample(image, box, grid)) return -1;
  float dot = 0;
  for (std::size_t k = 0; k < grid.size(); ++k) dot += reference_[k] * grid[k];
  return dot / grid.size();
}

float VehiclePatch::near_seed(const ImageView& image) const {
  float peak = -1;
  for (int j = -2; j <= 2; ++j) {
    for (int i = -3; i <= 3; ++i) {
      const BBox box{seed_.x + i * seed_.width / kCols, seed_.y + j * seed_.height / kRows,
                     seed_.width, seed_.height};
      peak = std::max(peak, correlation(image, box));
    }
  }
  return peak;
}

float VehiclePatch::distance(const BBox& box) const {
  return std::max(std::abs(box.x - seed_.x + .5F * (box.width - seed_.width)) / seed_.width,
                  std::abs(box.y - seed_.y + .5F * (box.height - seed_.height)) / seed_.height);
}

void VehiclePatch::observe_stationary(const BBox& box, std::int64_t ms,
                                      const ImageView& image) {
  if (!ready_ || departed_ || stationary_hidden()) return;
  const float limit = stationary_hits_ < 9 ? .08F : (stationary_guard_ ? .40F : .18F);
  if (ms <= time_ || ms - time_ > 5000 || !positive_box(box) ||
      distance(box) > limit ||
      box.width < .75F * seed_.width || box.width > 1.25F * seed_.width ||
      box.height < .75F * seed_.height || box.height > 1.25F * seed_.height ||
      (stationary_hits_ && (ms <= stationary_last_ ||
                            ms - stationary_last_ > stationary_gap_ms()))) {
    departed_ = true;
    return;
  }
  // A passing vehicle can pull the peak a few frames before the seed
  // disappears. Keep the previous evidence briefly, without renewing it.
  if (stationary_guard_) {
    if (distance(box) > .18F) return;
    if (correlation(image, seed_) >= .60F) texture_last_ = ms;
  }
  stationary_last_ = ms;
  ++stationary_hits_;
}

void VehiclePatch::check_departure(const ImageView& image, const BBox& raw, std::int64_t ms) {
  if (!ready_ || departed_ || stationary_hits_ < 9 || ms <= stationary_last_ ||
      ms - stationary_last_ > stationary_gap_ms() || ms - time_ < 250 || ms - time_ > 5000 ||
      (stationary_guard_ && (!texture_last_ || ms - *texture_last_ > 650)) ||
      !positive_box(raw)) return;
  // A second vehicle can fill the original crop before the peak moves.
  // Also watch for significant shape changes after a stationary warmup.
  const float width = raw.width / seed_.width, height = raw.height / seed_.height;
  const bool long_stop = patch_guard_ && stationary_guard_ && stationary_hits_ >= 30 &&
      distance(raw) >= .15F && correlation(image, raw) < .25F;
  if (!long_stop && distance(raw) < .20F && width >= .8F * height && height >= .8F * width) return;
  // A jump by the tracker alone is not proof of occlusion. The original
  // texture must also have disappeared locally. A moving seed cannot rearm.
  if (stationary_guard_ && (long_stop || distance(raw) >= .18F)) {
    // A slow departure or a changing crop can move the same texture
    // out of the fixed window. Test both alignments before blocking.
    const BBox moved{raw.x + .5F * (raw.width - seed_.width),
                     raw.y + .5F * (raw.height - seed_.height), seed_.width, seed_.height};
    if (correlation(image, moved) >= .55F || correlation(image, raw) >= .55F) {
      departed_ = true;
      return;
    }
  }
  score_ = near_seed(image);
  // A passing vehicle can obscure the original target while a pole
  // or fixed edge in the seed crop still gives moderate correlation.
  if (score_ < .35F || (long_stop && score_ < .50F)) {
    hidden_since_ = ms;
    stationary_last_ = ms;
    departed_ = true;
  }
}

void VehiclePatch::observe_lane(const DetectorBatch& batch, const BBox& tracked,
                                 std::int64_t now, std::int64_t stale_ms) {
  if (!ready_ || !positive_box(tracked) || batch.purpose != DetectorRequestPurpose::kDisplayRefresh ||
      batch.source_timestamp_ms < 0 || now < batch.source_timestamp_ms ||
      now - batch.source_timestamp_ms > stale_ms ||
      (lane_ms_ && batch.source_timestamp_ms <= *lane_ms_)) return;
  int aligned = 0;
  bool beside = false;
  std::optional<BBox> best;
  for (const auto& c : batch.candidates) {
    if (c.class_id != 2 || !(c.confidence >= .55F && c.confidence <= 1.F) ||
        !positive_box(c.bbox)) continue;
    const auto& b = c.bbox;
    if (bbox_iou(b, tracked) >= .55F) {
      ++aligned;
      if (c.confidence >= .75F) best = b;
      continue;
    }
    const float dx = (b.x - tracked.x + .5F * (b.width - tracked.width)) / tracked.width;
    const float dy = (b.y - tracked.y + .5F * (b.height - tracked.height)) / tracked.height;
    if (std::abs(dx) <= 1.15F && std::abs(dy) > .40F && std::abs(dy) < 1.20F &&
        b.width >= .60F * tracked.width && b.width <= 1.5F * tracked.width &&
        b.height >= .55F * tracked.height && b.height <= 1.6F * tracked.height)
      beside = true;
  }
  if (aligned == 1 && beside) lane_ms_ = batch.source_timestamp_ms;
  if (!overlap_guard_) return;
  if (aligned != 1 || !beside || !best) {
    anchor_.reset();
    return;
  }
  LaneAnchor next{batch.source_frame_id, batch.source_timestamp_ms, *best};
  if (anchor_ && next.frame > anchor_->frame) {
    const auto& old = anchor_->box;
    const auto dt = next.ms - anchor_->ms;
    if (dt >= 95 && dt <= 250 &&
        best->width > .83F * old.width && best->width < 1.08F * old.width &&
        best->height > .8F * old.height && best->height < 1.08F * old.height) {
      next.vx = (best->x - old.x + .5F * (best->width - old.width)) * (1000.F / dt);
      next.vy = (best->y - old.y + .5F * (best->height - old.height)) * (1000.F / dt);
      next.paired = true;
    }
  }
  anchor_ = next;
}

std::optional<BBox> VehiclePatch::receding(std::int64_t now, std::int64_t stale_ms,
                                            const BBox& predicted, float vx, float vy) const {
  if (!ready_ || !lane_risk(now) || !anchor_ || !anchor_->paired ||
      now < anchor_->ms || now - anchor_->ms > stale_ms || !positive_box(predicted))
    return std::nullopt;
  const auto& b = anchor_->box;
  const float speed = std::abs(vx);
  if (!std::isfinite(vx) || !std::isfinite(vy) || speed < 1.45F * predicted.width ||
      std::abs(vy) < .18F * speed || std::abs(vy) > .65F * speed ||
      std::abs(vy - anchor_->vy) > .25F * speed || std::abs(vx - anchor_->vx) > .35F * speed ||
      b.width > .85F * seed_.width || b.height > .85F * seed_.height ||
      b.width < .80F * predicted.width || b.width > 1.20F * predicted.width ||
      b.height < .52F * predicted.height || b.height > .90F * predicted.height)
    return std::nullopt;
  // Pin the upper edge to avoid bringing the closer lane into the crop,
  // but keep enough height for the tracker to recover the whole vehicle.
  const float dt = (now - anchor_->ms) * .001F;
  BBox q{b.x + dt * anchor_->vx, b.y + dt * anchor_->vy, b.width, b.height};
  if (!positive_box(q) || bbox_iou(q, predicted) < .40F) return std::nullopt;
  q.height = std::max(q.height, .85F * predicted.height);
  return q;
}

// A sustained local track can start following the foreground texture.
// A coast without a current match cannot then authorize recovery.
bool VehiclePatch::contrast_loss() const {
  return patch_guard_ && crop_ && !rapid_ && count_ >= 80 && last_match_ - start_ >= 2000 &&
      std::abs(vx_) > .90F * crop_->width && time_ - last_match_ >= 125 && score_ < .30F;
}

bool VehiclePatch::focus_crop() const {
  return patch_guard_ && !rapid_ && crop_ && count_ >= hits_.size() && time_ - last_match_ <= 200 &&
      std::abs(vx_) > .60F * seed_.width && std::abs(vx_) < 1.5F * seed_.width;
}

bool VehiclePatch::lane_risk(std::int64_t ms) const {
  return lane_ms_ && ms >= *lane_ms_ && ms - *lane_ms_ <= 400;
}

void VehiclePatch::start(const MotionSnapshot& motion, std::int64_t ms, bool rapid) {
  // One attempt per seed. A later turn, zoom or different vehicle must
  // not revive an old appearance simply because it has the same dimensions.
  const auto& box = motion.bbox;
  const float speed = std::abs(motion.velocity_x);
  const float vertical = std::abs(motion.velocity_y);
  const bool adjacent = rapid && lane_risk(ms);
  const bool lateral = adjacent && speed <= 5.F * box.width &&
      vertical >= .08F * speed && box.width >= 1.25F * box.height;
  const bool fast = lateral && box.width > 1.10F * seed_.width && speed >= 2.7F * box.width;
  const bool overlap = overlap_guard_ && lateral && !fast &&
      box.width > .90F * seed_.width && speed >= 1.5F * box.width;
  const bool diagonal = overlap_guard_ && adjacent &&
      box.width < .95F * seed_.width && box.height < .82F * seed_.height &&
      speed >= 1.35F * box.width && speed <= 3.5F * box.width &&
      vertical > .25F * speed && vertical <= .55F * speed && box.width > 1.33F * box.height;
  rapid = fast || overlap || diagonal;
  if (!ready_ || stationary_hidden() || ms < time_ || ms - time_ > 5000 || !std::isfinite(speed) ||
      !std::isfinite(motion.velocity_y) || !std::isfinite(box.x) || !std::isfinite(box.y) ||
      !std::isfinite(box.width) || !std::isfinite(box.height) ||
      (!rapid && speed >= box.width) || (!diagonal && vertical > .25F * speed) ||
      speed < .3F * box.width || box.width < .7F * seed_.width ||
      box.width > (rapid ? 1.70F : 1.30F) * seed_.width || box.height < .65F * seed_.height ||
      box.height > (rapid ? 1.65F : 1.35F) * seed_.height) return;
  crop_ = BBox{box.x + .5F * (box.width - seed_.width),
               box.y + .5F * (box.height - seed_.height), seed_.width, seed_.height};
  rapid_ = rapid;
  overlap_ = overlap;
  if (rapid_) crop_ = box;
  initial_vx_ = vx_ = motion.velocity_x;
  vy_ = motion.velocity_y;
  time_ = start_ = last_match_ = ms;
  ready_ = false;
}

void VehiclePatch::correct(float dx, float dy) {
  auto& box = *crop_;
  last_match_ = time_;
  box.x += .4F * dx;
  box.y += .32F * dy;
  std::rotate(hits_.begin(), hits_.begin() + 1, hits_.end());
  hits_.back() = {time_, box.x};
  ++count_;

  // Bound acceleration, direction and cross-lane drift. Dampen the last
  // residual with a longer slope measured from matched samples only.
  const float sign = std::copysign(1.F, initial_vx_);
  const float lo = .6F * std::abs(initial_vx_), hi = 3.5F * std::abs(initial_vx_);
  vx_ = sign * std::clamp(sign * (vx_ + .42F * dx), lo, hi);
  if (count_ >= hits_.size()) {
    float diff = 0;
    std::int64_t span = 0;
    for (std::size_t j = 0; j < 5; ++j) {
      diff += hits_[11 + j].x - hits_[j].x;
      span += hits_[11 + j].time - hits_[j].time;
    }
    if (span >= 5 * 200 && span <= 5 * 1300) {
      const float v = 1000.F * diff / span;
      if (sign * v > lo && sign * v < hi) vx_ = .7F * vx_ + .3F * v;
    }
  }
  if (rapid_) return;
  vy_ = std::clamp(vy_ + .45F * dy, -.12F * box.height, .12F * box.height);
}

std::optional<BBox> VehiclePatch::advance(
    const ImageView& image, std::int64_t ms, bool discontinuity) {
  // A coasting crop may steer the next inference only. A fresh local
  // match is required for the extra checks against tracker evidence.
  if (discontinuity) {
    *this = {};
    return {};
  }
  if (return_ms_) {
    // The last motion estimate can already follow the passing vehicle.
    // Avoid a jump back to that crop during verification and the first
    // probation frames. Stop on departure, weak texture or timeout.
    if (ms > stationary_last_ && ms - *return_ms_ <= 300) {
      stationary_last_ = ms;
      score_ = near_seed(image);
      if (score_ >= .50F) return seed_;
    }
    return_ms_.reset();
    return {};
  }
  if (hidden_since_) {
    if (ms <= stationary_last_ || ms - *hidden_since_ > 3500) {
      *this = {};
      return {};
    }
    if (ms - stationary_last_ > 100) returned_ = 0;
    stationary_last_ = ms;
    score_ = near_seed(image);
    returned_ = score_ >= .60F ? returned_ + 1 : 0;
    // Restore ordinary verification only. Neither the peak nor its
    // position can promote a detector candidate or enable control.
    if (returned_ >= 2) {
      ready_ = false;
      hidden_since_.reset();
      return_ms_ = ms;
    }
    return seed_;
  }
  if (!crop_) return {};
  if (ms <= time_ || ms - time_ > 100 ||
      ms - start_ > (rapid_ ? 1750 : 11000) || ms - last_match_ > (rapid_ ? 800 : 2500)) {
    crop_.reset();
    return {};
  }
  const float dt = (ms - time_) * .001F;
  time_ = ms;
  auto& box = *crop_;
  box.x += vx_ * dt;
  box.y += vy_ * dt;
  if (!sampleable(image, box, kCols * 2, kRows * 2)) {
    crop_.reset();
    return {};
  }
  float dx = 0, dy = 0;
  score_ = -1;
  // Half a vehicle length either way and a much smaller vertical range.
  // Fixed cost of 125 displacements regardless of image or target size.
  for (int j = -2; j <= 2; ++j) {
    for (int i = -12; i <= 12; ++i) {
      const float x = i * box.width / kCols, y = j * box.height / 14;
      const float score = correlation(image, {box.x + x, box.y + y, box.width, box.height});
      if (score > score_) {
        score_ = score;
        dx = x;
        dy = y;
      }
    }
  }
  if (rapid_) {
    if (score_ >= .44F) correct(dx, dy);
  } else if (score_ >= .30F && (score_ >= .35F || std::abs(dx) < .1F * box.width ||
                         ms - last_match_ > 250)) correct(dx, dy);
  return crop_;
}

}  // namespace nanotrack
