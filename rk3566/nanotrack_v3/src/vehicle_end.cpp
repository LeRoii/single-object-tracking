#include "vehicle_end.hpp"
#include "long_term_controller.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace nanotrack {
namespace {

bool interior(const BBox& b, int width, int height) {
  return b.width > 0 && b.height > 0 && b.x >= 2 && b.y >= 2 &&
      b.x + b.width < width - 2 && b.y + b.height < height - 2;
}

bool sampleable(const ImageView& image) {
  return image.data && image.channels == 3 && image.width > 0 && image.height > 0 &&
      image.stride_bytes >= static_cast<std::size_t>(image.width) * 3;
}

// Count a distinct dominant channel symmetrically across B, G and R.
// Exclude near-neutral road texture and mixed-channel highlights.
int dominant(const std::uint8_t* p) {
  for (int i = 0; i < 3; ++i) {
    const int a = p[(i + 1) % 3], b = p[(i + 2) % 3];
    if (p[i] - std::max(a, b) > 35 && std::abs(a - b) < 20) return i;
  }
  return -1;
}

struct Moments {
  int n = 0;
  double sx = 0, sy = 0, xx = 0, yy = 0;
  void add(int x, int y) {
    ++n;
    sx += x;
    sy += y;
    xx += double(x) * x;
    yy += double(y) * y;
  }
  float cx() const { return sx / n; }
  float cy() const { return sy / n; }
  float sigma_x() const { return std::sqrt(std::max(0., xx / n - (sx / n) * (sx / n))); }
  float sigma_y() const { return std::sqrt(std::max(0., yy / n - (sy / n) * (sy / n))); }
};

std::array<Moments, 3> sample(const ImageView& image, const BBox& box) {
  std::array<Moments, 3> result{};
  const int x1 = static_cast<int>(box.x + box.width);
  const int y1 = static_cast<int>(box.y + box.height);
  for (int y = static_cast<int>(box.y); y < y1; y += 2) {
    const auto* row = image.data + image.stride_bytes * y;
    for (int x = static_cast<int>(box.x); x < x1; x += 2) {
      const int i = dominant(row + static_cast<std::size_t>(x) * 3);
      if (i >= 0) result[i].add(x, y);
    }
  }
  return result;
}

BBox at_end(const BBox& body, float w, float h, bool left, bool upper) {
  w = std::min(w, body.width);
  h = std::min(h, body.height);
  return {left ? body.x : body.x + body.width - w,
          upper ? body.y : body.y + body.height - h, w, h};
}
}  // namespace

bool VehicleEnd::initialize(const ImageView& image, const BBox& box, std::int64_t ms,
                            Mode mode) {
  const bool classified = mode == Mode::kClassified;
  *this = {};
  if (!sampleable(image) || !interior(box, image.width, image.height) || ms < 0 ||
      box.width < 320 || box.width > 1280 || box.height < 128 ||
      box.width < 2 * box.height || box.width > 4 * box.height) return false;
  const auto samples = sample(image, box);
  const auto best = std::max_element(samples.begin(), samples.end(),
      [](const auto& a, const auto& b) { return a.n < b.n; });
  if (best->n * 4.F < .018F * box.width * box.height ||
      best->n * 4.F > .08F * box.width * box.height) return false;
  for (const auto& s : samples)
    if (&s != &*best && s.n > .25F * best->n) return false;

  const float rx = (best->cx() - box.x) / box.width, ry = (best->cy() - box.y) / box.height;
  if (std::min(rx, 1 - rx) > .18F || std::min(ry, 1 - ry) > (classified ? .31F : .26F) ||
      best->sigma_x() > .135F * box.height || best->sigma_y() > .19F * box.height)
    return false;
  const int channel = static_cast<int>(best - samples.begin());
  const float w = std::clamp(5.F * best->sigma_x(),
                             (mode == Mode::kCalibrated ? .38F : .33F) * box.height,
                             (classified ? .66F : .55F) * box.height);
  const float h = w * 1.07F;
  const auto crop = at_end(box, w, h, rx < .5F, ry < .5F);
  const auto ref = sample(image, crop)[channel];
  if (ref.n < (classified ? .68F : .78F) * best->n || ref.sigma_x() < .12F * w ||
      ref.sigma_y() < .10F * h) return false;
  seed_ = box;
  channel_ = channel;
  left_ = rx < .5F;
  upper_ = ry < .5F;
  width_ = w;
  height_ = h;
  area_ = ref.n;
  spread_ = ref.sigma_x();
  // Re-sample around the observed end so a small ROI offset does not
  // systematically underestimate the baseline area of a narrow cab.
  if (mode == Mode::kCalibrated) {
    const BBox centered{ref.cx() - .62F * w, ref.cy() - .58F * h, 1.24F * w, 1.16F * h};
    if (interior(centered, image.width, image.height)) {
      const auto total = sample(image, centered)[channel];
      if (total.n >= .8F * ref.n && total.n < 1.8F * ref.n &&
          total.sigma_x() >= .10F * w && total.sigma_x() < .36F * w) {
        area_ = total.n;
        spread_ = total.sigma_x();
      }
    }
  }
  // A wide cab changes apparent area as it rotates. Limit its effect
  // on full-body length and height and invert the same gains on rollback.
  if (classified && w >= .5F * box.height) {
    length_gain_ = .68F;
    height_gain_ = .45F;
  }
  x_ = ref.cx();
  y_ = ref.cy();
  offset_x_ = (x_ - crop.x) / w;
  offset_y_ = (y_ - crop.y) / h;
  previous_ms_ = seen_ms_ = ms;
  return true;
}

BBox VehicleEnd::local_box(const BBox& body) const noexcept {
  if (!enabled()) return body;
  return at_end(body, width_ * std::pow(body.width / seed_.width, 1.F / length_gain_),
                height_ * std::pow(body.height / seed_.height, 1.F / height_gain_), left_, upper_);
}

void VehicleEnd::miss(std::int64_t now, bool interrupted) {
  previous_ms_ = now;
  interrupted_ = interrupted_ || interrupted;
}

std::optional<BBox> VehicleEnd::search(const ImageView& image, const BBox& motion,
                                       std::int64_t now, bool interrupted) {
  if (!enabled() || !sampleable(image) || interrupted ||
      !interior(motion, image.width, image.height) || now <= previous_ms_ ||
      previous_ms_ < seen_ms_ || now - previous_ms_ > 200) return std::nullopt;

  const auto elapsed = now - seen_ms_, dt = now - previous_ms_;
  // After a gap use only a local search near the controller's prior.
  // Do not continue old velocity or enlarge the search indefinitely.
  const bool restart = interrupted_ || elapsed > 1600;
  const auto prior = local_box(motion);
  const float cx = restart ? prior.x + offset_x_ * prior.width : x_ + vx_ * elapsed;
  const float cy = restart ? prior.y + offset_y_ * prior.height : y_ + vy_ * elapsed;
  const float w = width_ * scale_, h = height_ * scale_;
  const float extra = restart ? 0.F : std::min(1.F, (elapsed - 1) * .0015F);
  const float dx = (.62F + .34F * extra) * w, dy = (.58F + .45F * extra) * h;
  const BBox region{cx - dx, cy - dy, 2 * dx, 2 * dy};
  if (!interior(region, image.width, image.height)) return std::nullopt;
  const auto found = sample(image, region)[channel_];
  if (found.n * 4 < .125F * w * h || found.n * 4 > .85F * w * h ||
      found.sigma_x() > .36F * w || found.sigma_x() < .115F * w ||
      found.sigma_y() > .50F * h || std::abs(found.cx() - cx) > .65F * w ||
      std::abs(found.cy() - cy) > .68F * h) return std::nullopt;

  const float next = std::clamp(.5F * (std::sqrt(found.n / area_) + found.sigma_x() / spread_),
                                .46F, 1.15F);
  const float gain = 1.F - std::exp(-dt / 375.F);
  const float scale = std::clamp(scale_ + (next - scale_) * (1.F - std::exp(-dt / 170.F)),
                                 scale_ * std::exp(-dt / 1800.F), scale_ * std::exp(dt / 5800.F));
  const BBox crop{found.cx() - offset_x_ * width_ * scale, found.cy() - offset_y_ * height_ * scale,
                  width_ * scale, height_ * scale};
  if (!interior(crop, image.width, image.height)) return std::nullopt;
  vx_ = restart ? 0 : (1 - gain) * vx_ + gain * (found.cx() - x_) / elapsed;
  vy_ = restart ? 0 : (1 - gain) * vy_ + gain * (found.cy() - y_) / elapsed;
  previous_ms_ = seen_ms_ = now;
  scale_ = scale;
  x_ = found.cx();
  y_ = found.cy();
  interrupted_ = false;
  return crop;
}

bool VehicleEnd::restore_extent(TrackerObservation& observation, const BBox& crop,
                                const BBox& committed, FrameSize frame) const {
  if (!enabled() || !observation.decoded_bbox || observation.edge_clip ||
      !interior(crop, frame.width, frame.height)) return false;
  const auto& patch = *observation.decoded_bbox;
  if (!interior(patch, frame.width, frame.height) ||
      patch.width < .72F * crop.width || patch.width > 1.36F * crop.width ||
      patch.height < .72F * crop.height || patch.height > 1.36F * crop.height ||
      bbox_iou(patch, crop) < .48F) return false;
  // A full box may be estimated only from a geometrically compatible response.
  const float w = seed_.width * std::pow(scale_, length_gain_);
  const float h = seed_.height * std::pow(scale_, height_gain_);
  const float x = patch.x + .5F * (patch.width - crop.width);
  const float y = patch.y + .5F * (patch.height - crop.height);
  const BBox body{left_ ? x : x + crop.width - w, upper_ ? y : y + crop.height - h, w, h};
  if (!interior(body, frame.width, frame.height)) return false;
  observation.decoded_bbox = body;
  observation.prior_visual_bbox.reset();
  observation = constrain_tracker_observation(observation, committed, frame);
  return true;
}

}  // namespace nanotrack
