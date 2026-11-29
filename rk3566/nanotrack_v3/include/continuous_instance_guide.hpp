#pragma once
#include "camera_search_motion.hpp"
#include "long_term_types.hpp"

namespace nanotrack {

// Independent detector-instance continuity. This can propose a crop, never
// a tracker observation, template update, velocity update or control output.
class ContinuousInstanceGuide {
 public:
  void clear(const char* why = "DISABLED") { *this = {}; reason_ = why; }
  void initialize(FrameSize size, int cls, const BBox& box, std::uint64_t frame,
                  std::int64_t time, const std::optional<CameraTranslation>& camera) {
    clear("NO_INITIAL_CAMERA");
    size_ = size;
    if (cls < 0 || !valid(box) || !usable(camera)) return;
    active_ = true; class_id_ = cls; box_ = box; frame_ = frame; time_ = time;
    camera_ = *camera;
    history_.push_back({frame, time, *camera});
    reason_ = "INITIALIZED";
  }
  void advance(std::uint64_t frame, std::int64_t time,
               const std::optional<CameraTranslation>& camera, std::int64_t max_gap) {
    if (!active_) return;
    if (!usable(camera) || camera->epoch != camera_.epoch) {
      clear("CAMERA_DISCONTINUITY"); return;
    }
    if (history_.empty() || frame <= history_.back().frame || time <= history_.back().time ||
        time - history_.back().time > max_gap) { clear("INPUT_DISCONTINUITY"); return; }
    history_.push_back({frame, time, *camera});
    while (history_.size() > 32) history_.pop_front();
  }
  void ingest(const DetectorBatch& batch, std::int64_t now) {
    if (!active_ || batch.source_frame_id <= frame_) return;
    const auto source = std::find_if(history_.begin(), history_.end(), [&](const Sample& s) {
      return s.frame == batch.source_frame_id && s.time == batch.source_timestamp_ms;
    });
    if (source == history_.end() || now < source->time || now - source->time > 150) {
      reason_ = "STALE_OR_UNALIGNED_BATCH"; return;
    }
    const auto dt = source->time - time_;
    // One missed asynchronous batch can leave a 400 ms source-to-source gap.
    // Permit a fresh, uniquely matching batch to continue that identity, but
    // keep proposal()'s shorter 300 ms limit for using an old position.
    if (dt <= 0 || dt > 500) { clear("ASSOCIATION_EXPIRED"); return; }
    const BBox predicted = project_unclipped(source->time, source->camera);
    const DetectorCandidate* best = nullptr;
    float first = 0, second = 0;
    bool partial_candidate = false;
    for (const auto& c : batch.candidates) {
      if (c.class_id != class_id_ || !std::isfinite(c.confidence) ||
          c.confidence < .5F || c.confidence > 1.F || !valid(c.bbox)) continue;
      const auto& b = c.bbox;
      const float distance = std::hypot(b.x+b.width/2-predicted.x-predicted.width/2,
          b.y+b.height/2-predicted.y-predicted.height/2) / std::hypot(box_.width,box_.height);
      const float area = std::abs(std::log((b.width*b.height)/(box_.width*box_.height)));
      const float iou = bbox_iou(b,predicted);
      if (distance > .75F || area > std::log(2.5F) || iou < .2F) continue;
      // A partial vehicle detection must not become the new instance geometry:
      // it can make a nearby vehicle the next highest-overlap match. Preserve
      // the last whole-instance binding until a fresh full detection returns.
      if (b.width < .70F*box_.width || b.height < .70F*box_.height) {
        partial_candidate = true;
        continue;
      }
      if (iou > first) { second=first;first=iou;best=&c; }
      else second=std::max(second,iou);
    }
    if (!best) {
      reason_ = partial_candidate ? "PARTIAL_INSTANCE_DETECTION" : "NO_GEOMETRIC_CANDIDATE";
      return;
    }
    if (first-second < .2F && second > 0) { reason_ = "AMBIGUOUS_INSTANCE"; return; }
    const auto& b = best->bbox;
    vx_ = .5F*vx_ + .5F*float((b.x+b.width/2-box_.x-box_.width/2-
                             source->camera.x+camera_.x)/dt);
    vy_ = .5F*vy_ + .5F*float((b.y+b.height/2-box_.y-box_.height/2-
                             source->camera.y+camera_.y)/dt);
    box_ = b; time_ = source->time; frame_ = source->frame; camera_ = source->camera;
    reason_ = "ASSOCIATED";
  }
  std::optional<BBox> proposal(std::int64_t time, std::int64_t max_age = 300) const {
    if (!active_ || history_.empty() || history_.back().time != time ||
        time < time_ || time-time_ > max_age) return {};
    const auto box = project_unclipped(time,history_.back().camera);
    if (!valid(box)) return {};
    return box;
  }
  bool active() const { return active_; }
  const char* reason() const { return reason_; }
  std::uint64_t source_frame() const { return frame_; }
  std::int64_t source_time() const { return time_; }
 private:
  struct Sample { std::uint64_t frame; std::int64_t time; CameraTranslation camera; };
  static bool usable(const std::optional<CameraTranslation>& c) {
    return c && c->valid && std::isfinite(c->x) && std::isfinite(c->y);
  }
  bool valid(const BBox& b) const {
    return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.width) &&
        std::isfinite(b.height) && b.width>0 && b.height>0 && b.x>=0 && b.y>=0 &&
        b.x+b.width<=size_.width+.01F && b.y+b.height<=size_.height+.01F;
  }
  BBox project_unclipped(std::int64_t time, const CameraTranslation& camera) const {
    return {float(box_.x+vx_*(time-time_)+camera.x-camera_.x),
            float(box_.y+vy_*(time-time_)+camera.y-camera_.y),box_.width,box_.height};
  }
  bool active_ = false;
  FrameSize size_{};
  int class_id_ = -1;
  BBox box_{};
  std::uint64_t frame_ = 0;
  std::int64_t time_ = 0;
  float vx_ = 0, vy_ = 0;
  CameraTranslation camera_{};
  std::deque<Sample> history_;
  const char* reason_ = "DISABLED";
};
} // namespace nanotrack
