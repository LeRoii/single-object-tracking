#pragma once

#include "controller_config.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace nanotrack {

struct RecoveryCandidateEvidence {
  BBox bbox{};
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  float confidence = 0.0F;
  float motion_residual = 0.0F;
  std::optional<int> detector_class_id;
  bool tracker_verified = false;
  int detector_tier = 0;
  bool detector_probe_failed = false;
};

struct RecoveryCandidate {
  RecoveryCandidateKey key{};
  std::array<std::optional<RecoveryCandidateEvidence>, 3> evidence{};
  std::array<std::optional<RecoveryCandidateEvidence>, 3> verifications{};
  // A detector must still be fresh when one of the current NanoTrack hits
  // occurs. Keep that association through the second hit even if the detector
  // metadata ages out between the two frames.
  std::optional<std::uint64_t> detector_supported_hit_frame = std::nullopt;
  // The tier of that hit survives detector expiry and unrelated refreshes.
  int supported_detector_tier = 0;
  // Preserve the actual detector geometry behind the bound verification,
  // separately from subsequently decoded tracker shapes.
  std::optional<BBox> supported_detector_bbox;
  std::optional<BBox> supported_motion_bbox;
  // The detector may leave the candidate table's short frame window while
  // still within its timestamp limit. This handoff belongs only to a
  // candidate that already has matching tracker evidence. Preserve its box
  // as well as its timestamp: association alone cannot support later drift.
  std::optional<RecoveryCandidateEvidence> detector_handoff = std::nullopt;
  // Geometry for associating a refreshed detector region with a live
  // tracker-verified subtarget. Only live detector evidence can seed offsets.
  std::optional<BBox> subtarget_carrier = std::nullopt;
  std::size_t subtarget_probes_attempted = 0;
  std::optional<std::uint64_t> last_subtarget_probe_frame = std::nullopt;
  bool subtarget_probes_exhausted = false;

  const RecoveryCandidateEvidence& preferred_evidence() const;
  const std::optional<RecoveryCandidateEvidence>& from(
      RecoveryCandidateSource source) const;
  std::size_t hits() const;
  bool has_detector_supported_hit() const;
};

// First destructive identity conflict in a frame, captured before hit reset.
// Fixed-size copies keep diagnostic capture allocation-free.
struct RecoveryConflictTrace {
  const char* origin = "EXTERNAL";
  std::uint64_t frame_id = 0;
  std::optional<RecoveryCandidateSource> source;
  std::optional<RecoveryCandidateEvidence> observation;
  std::array<std::optional<RecoveryCandidate>, 2> candidates{};
};

class RecoveryCandidateTable {
 public:
  explicit RecoveryCandidateTable(const ControllerConfig& config);

  // Open the current frame before observing evidence. A frame-number delta of
  // two permits one missing frame. Source timestamps additionally bound age.
  void expire(std::uint64_t frame_id, std::int64_t timestamp_ms,
              std::uint64_t generation) noexcept;
  void clear() noexcept;
  std::optional<RecoveryCandidateKey> observe(
      RecoveryCandidateSource source, const BBox& bbox, float confidence = 0.0F,
      std::optional<std::int64_t> source_timestamp_ms = std::nullopt,
      std::optional<int> detector_class_id = std::nullopt,
      bool tracker_verified = true, float motion_residual = 0.0F,
      std::optional<BBox> subtarget_region = std::nullopt,
      std::optional<RecoveryCandidateKey> triad_key = std::nullopt,
      std::optional<BBox> motion_reference = std::nullopt);
  const RecoveryCandidate* find(RecoveryCandidateKey key) const noexcept;
  const RecoveryCandidate* select_probe() const noexcept;
  // An unverified detector-only crop may yield the next probe to a fresh
  // alternative. Keep both identities for conflict and confirmation checks.
  void defer_unverified_detector(RecoveryCandidateKey key) noexcept;
  bool focus_detector(RecoveryCandidateKey key) noexcept;
  // A fresh paired tracker hypothesis may propose a detector outside the
  // motion gate. This is association only, never recovery authorization.
  std::optional<RecoveryCandidateKey> tracker_agreement(const BBox& detector) const noexcept;
  // A full-object detector candidate supported by both tracker templates may
  // be confirmed after two consecutive frames, even with distant detections.
  std::optional<RecoveryCandidateKey> unique_detector_agreement(
      const BBox& recent, const BBox& safe) const noexcept;
  std::optional<RecoveryCandidateKey> focus_triad(
      const BBox& recent, const BBox& safe) noexcept;
  void observe_triad(RecoveryCandidateKey key) noexcept;
  bool triad_confirmed(RecoveryCandidateKey key) const noexcept;
  // Retire a two-entry duplicate history using a fresh current raw triad,
  // before detector expiry or after a pure alias conflict. Transfer no hits.
  bool restart_aliased_triad(RecoveryCandidateKey key, const BBox& recent,
                            const BBox& safe) noexcept;
  void advance_subtarget_probe(RecoveryCandidateKey key, const BBox& bbox,
                               std::size_t index, bool final_probe) noexcept;
  std::uint8_t triad_rejoined_sources() const noexcept { return triad_rejoined_sources_; }
  bool shape_window_reset() const noexcept { return shape_window_reset_; }
  std::size_t focus_retained_hits() const noexcept { return focus_retained_hits_; }
  bool conflicted() const noexcept;
  const char* conflict_cause() const noexcept;
  bool confirmed(RecoveryCandidateKey key) const noexcept;
  void mark_identity_conflict(const char* origin = "EXTERNAL") noexcept;
  const std::optional<RecoveryConflictTrace>& conflict_trace() const noexcept {
    return conflict_trace_;
  }
  std::optional<BBox> supported_geometry_reference(
      RecoveryCandidateKey key, const BBox& motion_reference) const noexcept;
  // First failed gate, or nullptr when the two observations agree.
  const char* geometry_failure(const BBox& reference, const BBox& bbox) const noexcept;
  bool geometry_consistent(const BBox& reference, const BBox& bbox) const noexcept {
    return geometry_failure(reference, bbox) == nullptr;
  }
  // Adjacent observations share the center/shape limits but need not retain
  // the overlap required to associate simultaneous candidate hypotheses.
  bool temporally_consistent(const BBox& reference,
                             const BBox& bbox) const noexcept;
  std::size_t detector_count() const noexcept;
  std::size_t size() const noexcept { return entries_.size(); }

 private:
  struct FrameStamp {
    std::uint64_t frame_id;
    std::int64_t timestamp_ms;
  };

  static constexpr std::uint64_t kConfirmationWindow = 3;

  bool expired(FrameStamp evidence, std::int64_t max_age_ms,
               std::uint64_t max_age_frames = kConfirmationWindow) const noexcept;
  void record_identity_conflict(const char* origin, RecoveryCandidateSource source,
      const RecoveryCandidateEvidence& observation, const RecoveryCandidate* first,
      const RecoveryCandidate* second) noexcept;
  bool shape_consistent(const BBox& reference, const BBox& bbox) const noexcept;
  bool can_retain_focus_history(RecoveryCandidateKey key) const noexcept;

  DetectorProfile detector_profile_;
  std::size_t detector_capacity_;
  std::size_t required_hits_;
  std::int64_t gap_ms_;
  std::int64_t detector_stale_ms_;
  std::uint64_t detector_window_frames_;
  bool conflict_detector_handoff_;
  float min_iou_;
  float max_center_distance_;
  float max_area_log_change_;
  float max_aspect_log_change_;
  std::vector<RecoveryCandidate> entries_;
  std::optional<FrameStamp> frame_;
  std::optional<FrameStamp> unrepresented_conflict_;
  bool alias_conflict_only_ = false;
  std::optional<RecoveryConflictTrace> conflict_trace_;
  std::vector<RecoveryCandidateEvidence> overflow_detectors_;
  bool triad_overflow_override_ = false;
  bool shape_window_reset_ = false;
  std::size_t focus_retained_hits_ = 0;
  std::optional<RecoveryCandidateKey> focused_detector_;
  std::optional<RecoveryCandidateKey> triad_candidate_;
  std::optional<std::uint64_t> triad_last_frame_;
  std::size_t triad_streak_ = 0;
  std::uint8_t triad_rejoined_sources_ = 0;
  std::uint64_t generation_ = 0;
  std::uint64_t next_id_ = 1;
};

}  // namespace nanotrack
