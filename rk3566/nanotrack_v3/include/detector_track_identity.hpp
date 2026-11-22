#pragma once

#include "long_term_types.hpp"

#include <deque>
#include <optional>
#include <set>
#include <vector>

namespace nanotrack {

// Negative identity evidence only. A detector track never authorizes control.
// The target is associated using accepted observations on the detector's source
// frame. On loss, established other tracks are frozen as exclusion identities.
class DetectorTrackIdentity {
 public:
  void reset(FrameSize size, int class_id);
  void observe_accepted(std::uint64_t frame, std::int64_t timestamp, const BBox& box);
  bool ingest(const DetectorBatch& batch, std::int64_t now);
  void begin_search(std::int64_t timestamp);
  void end_search();
  std::optional<std::uint64_t> foreign_track(const BBox& box, std::int64_t timestamp) const;
  std::size_t track_count() const { return tracks_.size(); }
  std::size_t foreign_count() const { return foreign_ids_.size(); }
  std::size_t vote_count() const { return votes_.size(); }
  std::size_t consistent_count() const;
  bool should_request(std::int64_t timestamp) const;
  void mark_requested(std::int64_t timestamp) { requested_time_ = timestamp; }

 private:
  struct Track {
    std::uint64_t id;
    double x, y, vx = 0, vy = 0;
    double p00 = 4, p01 = 0, p11 = 25;
    float width, height;
    std::int64_t timestamp, seen;
    bool identity_consistent = true;
    std::deque<std::int64_t> sightings;
    // Source-aligned observations of this track clearly separated from an
    // accepted target, even when the target itself has no stable detector ID.
    std::deque<std::int64_t> separated_sightings;
  };
  struct Accepted {
    std::uint64_t frame;
    std::int64_t timestamp;
    BBox box;
  };
  struct Vote { std::int64_t timestamp; std::uint64_t id; };
  std::optional<std::uint64_t> match(const BBox& box, std::int64_t timestamp) const;
  void associate_accepted_source(const BBox& box, std::int64_t timestamp);
  bool valid(const BBox& box) const;
  FrameSize size_{};
  int class_id_ = -1;
  std::uint64_t next_id_ = 1;
  std::optional<std::uint64_t> source_frame_;
  std::optional<std::int64_t> source_time_;
  std::optional<std::int64_t> requested_time_;
  std::vector<Track> tracks_;
  std::deque<Accepted> accepted_;
  std::deque<Vote> votes_;
  std::set<std::uint64_t> protected_target_ids_;
  std::set<std::uint64_t> foreign_ids_;
};

}  // namespace nanotrack
