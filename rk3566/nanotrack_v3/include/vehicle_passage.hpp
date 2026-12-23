#pragma once

#include "motion_estimator.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace nanotrack {

// An elongated, measured object with no detector match can have a
// distinctive painted surface. Estimate a tighter *output* only when
// this surface still spans the body inside an already accepted box.
class PaintedExtent {
 public:
  void initialize(const ImageView& image, const BBox& measured);
  std::optional<BBox> fit(const ImageView& image, const BBox& accepted) const;
  bool active() const { return measured_.width > 0; }

 private:
  using Tone = std::array<float, 3>;
  static std::optional<BBox> read(const ImageView&, const BBox&, Tone&, bool initialize);
  Tone tone_{};
  BBox measured_{}, fraction_{};
};

bool measured_vehicle_end(const ImageView& image, const BBox& roi, const BBox& detection);

// A partially occluded vehicle with a bright panel can share more
// texture with a stationary branch than with the next frame. Correlate
// its bright interior for a search centre only. No template or class.
class NeutralMotionGuide {
 public:
  void initialize(const ImageView& image, const BBox& seed, std::int64_t ms,
                  bool check_chroma = false);
  std::optional<BBox> advance(const ImageView& image, const BBox& prior, std::int64_t ms);
  bool active() const { return last_ms_ >= 0; }

 private:
  static constexpr int kW = 64, kH = 36, kX = 7, kY = 5;
  using Mask = std::array<std::uint8_t, (kW + kX * 2) * (kH + kY * 2)>;
  int sample(const ImageView& image, const BBox& box, Mask& mask) const;
  Mask previous_{};
  BBox reference_{};
  std::int64_t last_ms_ = -1, seen_ms_ = -1, start_ms_ = -1;
  int count_ = 0, hits_ = 0;
  float vx_ = 0.F, vy_ = 0.F;
};

// Short sequences can encounter an occluder before a normal motion fit
// exists. Match only the initial texture on a sparse grid. At most three
// accepted frames contribute. The match alone can never start a search.
class VehicleEntry {
 public:
  void initialize(const ImageView& image, const BBox& seed, std::int64_t ms);
  void observe(const ImageView& image, const BBox& tracked, std::int64_t ms);
  std::optional<MotionSnapshot> estimate(std::int64_t now) const;
  bool active() const { return seed_.width > 0; }

 private:
  static constexpr int kRows = 12, kCols = 20;
  using Grid = std::array<float, kRows * kCols>;
  static bool sample(const ImageView& image, const BBox& box, Grid& grid);
  Grid reference_{};
  BBox seed_{};
  std::int64_t start_ = 0, last_ = 0;
  float vx_ = 0.F, vy_ = 0.F;
  int attempts_ = 0, hits_ = 0;
};

// Separate history of committed vehicle centres. At a narrow occluder,
// even a strong response on a partial vehicle can corrupt ordinary velocity.
class VehicleMotionHistory {
 public:
  void clear() noexcept { count_ = 0; }
  void observe(std::int64_t ms, const BBox& box) noexcept;
  std::optional<MotionSnapshot> entering(
      std::int64_t now, const BBox& raw, float psr, float apce, const MotionSnapshot& seed) const;
  std::optional<MotionSnapshot> trailing_edge(
      std::int64_t now, const BBox& raw, float horizontal_velocity) const;
  std::optional<MotionSnapshot> trend(std::int64_t now) const;
  std::optional<MotionSnapshot> overlapping(std::int64_t now, const BBox& raw,
                                            const BBox& seed) const;
  // The front may already be hidden while the rear still moves. Use
  // earlier stable extents only after the recent centre starts lagging.
  enum class ExtentPolicy { kOriginal, kTimed, kWide };
  std::optional<MotionSnapshot> shortening(
      std::int64_t now, const BBox& raw, float apce_delta,
      ExtentPolicy policy = ExtentPolicy::kOriginal) const;
  std::optional<MotionSnapshot> occluded_trend(
      std::int64_t now, const BBox& raw, float psr, float apce,
      bool appearance_conflict, bool unclassified, bool long_load = false,
      bool contraction_guard = false) const;
  std::optional<MotionSnapshot> passage(std::int64_t now, const BBox& raw,
                                        float psr_delta, float apce_delta,
                                        bool appearance_conflict) const;

 private:
  struct Sample {
    std::int64_t ms;
    float x, y, w, h;
  };
  std::array<Sample, 36> samples_{};
  std::size_t count_ = 0;
  Sample mean(int start) const;
  std::optional<MotionSnapshot> longer_trend(
      std::int64_t now, const BBox& raw, float psr_delta, float apce_delta,
      const std::optional<MotionSnapshot>& recent) const;
};

// Project a unique, strong vehicle detection for a single local search.
std::optional<BBox> vehicle_return_crop(
    const DetectorBatch& batch, const DetectorProfile& profile, const BBox& request,
    const BBox& motion, FrameSize size);

// Cross-track displacement relative to a stable lateral fit. A candidate
// farther along the same sloping lane must not look like a lane change.
bool crosses_vehicle_path(const BBox& box, const BBox& reference, float vx, float vy,
                          float height_fraction);

// A dark interior is useful only as a veto or a local search cue. Require
// three spaced observations before using it. A crop never constitutes a hit.
class VehicleContrast {
 public:
  void observe(const ImageView& image, const BBox& box, std::int64_t ms,
               bool neutral_only = false);
  bool ready(std::int64_t now) const;
  void clear_crop() { hint_.reset(); }
  void consider(const ImageView& image, const DetectorBatch& batch,
                const DetectorProfile& profile, const BBox& request, const BBox& motion,
                std::int64_t now, std::int64_t stale_ms);
  std::optional<BBox> crop(const ImageView& image, const BBox& motion,
                           std::int64_t now, std::int64_t stale_ms) const;
  bool contradicts(const ImageView& image, const BBox& candidate, const BBox& request,
                   const BBox& motion, std::int64_t now) const;

 private:
  bool neutral_only_ = false;
  int samples_ = 0;
  std::int64_t last_ = 0, source_ = 0;
  std::optional<BBox> hint_;
  BBox reference_{};
};

// Independent detector sources must agree after compensating for travel.
// The result can steer one local inference. It cannot confirm an observation.
class VehicleWidthSupport {
 public:
  void observe(std::int64_t now, std::int64_t source, std::int64_t stale_ms,
               const std::optional<BBox>& unique, float vx, float vy);
  std::optional<BBox> crop(std::int64_t now, std::int64_t stale_ms, const BBox& seed,
                           const BBox& predicted, const MotionSnapshot& trend) const;

 private:
  std::optional<std::int64_t> source_;
  BBox detection_{};
  bool paired_ = false;
};

// Use only after identity verification and the existing edge/trim decisions.
// Neither a motion prior nor detector support can authorize a recovery.
std::optional<BBox> fit_vehicle_return(const BBox& tracker, const BBox& prior,
                                      const BBox& support, bool center_fused);
// A long vehicle's first verified return may include a large strip of
// background above or below it without expanding horizontally.
std::optional<BBox> fit_long_vehicle_return(const BBox& tracker, const BBox& prior,
                                           const BBox& support, bool center_fused);

// A clipped tracker can reverse its velocity and jump to a neighbour.
// This veto uses the last untruncated approach, never a predicted target.
class VehicleLateralExit {
 public:
  void observe(const BBox& box, std::int64_t ms, float vx, float vy, int image_width);
  bool conflicts(const BBox& raw, float psr_change, float apce_change) const;
  bool at_edge() const { return touched_ || forecast_; }
  bool forecast_only() const { return forecast_; }
  void tracker_sample(std::int64_t ms, std::optional<BBox> observed, std::int64_t max_gap_ms);
  void detector_sample(std::int64_t source_ms, std::optional<BBox> unique,
                       std::int64_t max_gap_ms);
  bool permits_return(const BBox& tracker, std::int64_t now, std::int64_t stale_ms) const;

 private:
  friend class VehicleBoundaryWindow;
  // A crossing inferred from early motion is distinct from a directly
  // observed clip. It can only restrict output and require fresh re-entry.
  void forecast(const BBox& gate, int width, float vx, std::int64_t ms);
  bool forecast_ = false;
  // Measure inwards from either edge. The inner end of a clipped box
  // follows the last part of the vehicle still visible in the image.
  float margin(const BBox& box) const;
  float extent(const BBox& box) const { return margin(box) + box.width; }
  BBox previous_{}, reference_{};
  int right_edge_ = 0;
  int steps_ = 0;
  bool touched_ = false;
  float least_extent_ = 0.F;
  std::int64_t approach_ms_ = 0, previous_ms_ = 0;
  std::optional<BBox> entry_;
  std::int64_t entry_ms_ = -1;
  bool inward_ = false;
  unsigned inward_steps_ = 0;
};

// The width can stop changing once a clipped tracker drags the box
// back inside the frame. Keep the original intercept for at most 1 s.
// A prediction can veto a claim, never validate it.
class VehicleBoundaryWindow {
 public:
  void predict(const MotionSnapshot& seed, std::int64_t ms, FrameSize frame, bool direct = false);
  void approach(const BBox& observed, std::int64_t ms, float vx, float vy, FrameSize frame);
  bool direct() const { return direct_; }
  void observe(const BBox& box, std::int64_t ms);
  bool update(std::int64_t ms, VehicleLateralExit& edge);
  void clear() noexcept { *this = {}; }
  bool active() const { return seed_.has_value(); }

 private:
  std::optional<MotionSnapshot> seed_;
  std::int64_t start_ = 0, last_ = 0;
  int width_ = 0;
  float widest_ = 0.F, last_extent_ = 0.F, last_margin_ = 0.F;
  unsigned near_ = 0, deviating_ = 0;
  bool direct_ = false;
};

// Ease only the published motion prediction at the start of a fast
// passage. The internal search centre must stay ahead of the occluder.
class VehicleEntryBlend {
 public:
  std::optional<BBox> step(const BBox& box, std::int64_t ms, bool begin, float vx, float vy);

 private:
  BBox last_{};
  std::int64_t last_ms_ = -1;
  bool easing_ = false;
};

// Test for loss of a previously persistent colour. Counts only veto a
// candidate. They cannot confirm identity, change the class or move a box.
class VehicleColorHistory {
 public:
  void observe(const ImageView& image, const BBox& box, std::int64_t ms);
  bool contradicts(const ImageView& image, const BBox& box, std::int64_t ms,
                   bool long_unclassified_loss = false) const;

 private:
  using Chroma = std::array<int, 6>;
  static std::optional<Chroma> sample(const ImageView& image, const BBox& box);
  std::array<Chroma, 4> views_{};
  std::array<std::optional<std::int64_t>, 4> times_{};
  std::size_t next_ = 0;
  std::optional<std::int64_t> latest_;
};

// Local zero-mean normalised cross-correlation for slow lateral passages.
// A crop is only a search hypothesis. Never publish it as an observation.
class VehiclePatch {
 public:
  void initialize(const ImageView& image, const BBox& seed, std::int64_t ms,
                  bool stationary_guard = false, bool overlap_guard = false,
                  bool patch_guard = false);
  void observe_lane(const DetectorBatch& batch, const BBox& tracked, std::int64_t now,
                    std::int64_t stale_ms);
  bool lane_risk(std::int64_t ms) const;
  // Two distinct source frames may guide a *search* for a receding
  // vehicle only while the measured motion agrees with our own.
  std::optional<BBox> receding(std::int64_t now, std::int64_t stale_ms,
                               const BBox& predicted, float vx, float vy) const;
  void start(const MotionSnapshot& motion, std::int64_t ms, bool rapid = false);
  std::optional<BBox> advance(const ImageView& image, std::int64_t ms, bool discontinuity);
  // A stopped vehicle can disappear behind a passing one. The initial
  // texture is a veto and a search location only, never an observation.
  void observe_stationary(const BBox& box, std::int64_t ms, const ImageView& image = {});
  void check_departure(const ImageView& image, const BBox& raw, std::int64_t ms);
  bool stationary_hidden() const { return hidden_since_.has_value(); }
  bool fresh() const { return count_ >= 3 && crop_ && time_ - last_match_ <= 300; }
  float score() const { return score_; }
  bool rapid() const { return rapid_ && crop_.has_value(); }
  bool fit_ready() const {
    return overlap_ && fresh() && time_ == last_match_ && score_ >= .44F;
  }
  bool contrast_loss() const;
  bool focus_crop() const;

 private:
  static constexpr int kCols = 24, kRows = 16;
  using Grid = std::array<float, kCols * kRows>;
  struct Hit { std::int64_t time; float x; };
  static bool sample(const ImageView& image, const BBox& box, Grid& grid);
  void correct(float dx, float dy);
  float correlation(const ImageView& image, const BBox& box) const;
  float near_seed(const ImageView& image) const;
  float distance(const BBox& box) const;
  bool stationary_guard_ = false;
  bool overlap_guard_ = false, patch_guard_ = false;
  // Last reliable, geometrically aligned hit and last matching texture
  // have different expiry times. A displaced peak cannot refresh either.
  std::int64_t stationary_last_ = 0;
  std::optional<std::int64_t> texture_last_;
  int stationary_gap_ms() const { return stationary_guard_ ? 250 : 150; }
  std::optional<std::int64_t> hidden_since_, return_ms_;
  int stationary_hits_ = 0, returned_ = 0;
  bool departed_ = false;
  BBox seed_{};
  Grid reference_{};
  std::optional<BBox> crop_;
  float vx_ = 0, vy_ = 0, initial_vx_ = 0, score_ = 0;
  std::int64_t time_ = 0, start_ = 0, last_match_ = 0;
  std::optional<std::int64_t> lane_ms_;
  struct LaneAnchor {
    std::uint64_t frame;
    std::int64_t ms;
    BBox box;
    float vx = 0, vy = 0;
    bool paired = false;
  };
  std::optional<LaneAnchor> anchor_;
  bool ready_ = false, rapid_ = false, overlap_ = false;
  std::array<Hit, 16> hits_{};
  std::size_t count_ = 0;
};

}  // namespace nanotrack
