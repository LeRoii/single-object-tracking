#pragma once

#include "tracker_math.hpp"
#include "detector_profile.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace nanotrack {

enum class TrackingMode {
  kTracking,
  kUncertain,
  kLocalRecovery,
  kAssistedRecovery,
  kLost,
  kOcclusionHold,
  kSuspected,
};

enum class TrackingPhase { kTracking, kSearching, kInvalid, kSuspected };
enum class ControlSource { kNone, kObservation, kMotionSearch };

enum class QualityLevel { kReliable, kWeak, kRejected };
enum class OcclusionReferenceSource {
  kNone, kPartialStableMedian, kFullStableMedian
};
enum class OcclusionTriggerReason {
  kNone,
  kSevereWidth,
  kSevereHeight,
  kGradualWidthTemplate,
  kGradualWidthPeak,
  kGradualWidthMotion,
  kGradualHeightTemplate,
  kGradualHeightPeak,
  kGradualHeightMotion,
};
enum class OcclusionProbeType { kNone, kSearch, kConfirm };
// kAnchor is used by the legacy controller and telemetry during migration.
enum class TemplateKind { kAnchor, kRecent, kSafe, kStaged };
enum class TemplateRunMode { kRecentOnly, kStagedAndRecent, kRecentAndSafe };
enum class TemplateAction { kNone, kStageRecent, kCommitRecent, kRollbackRecent };
enum class HypothesisSource { kMotion, kDetector };
enum class RecoveryCandidateSource { kRecent, kSafe, kDetector };

struct RecoveryCandidateKey {
  RecoveryCandidateSource source = RecoveryCandidateSource::kRecent;
  std::uint64_t id = 0;
  std::uint64_t generation = 0;

  bool operator==(const RecoveryCandidateKey& other) const noexcept {
    return source == other.source && id == other.id && generation == other.generation;
  }
  bool operator!=(const RecoveryCandidateKey& other) const noexcept {
    return !(*this == other);
  }
};

enum class DetectorTargetMode { kFullObject, kSubtarget };
enum class DisplayBoxSource {
  kControllerFallback,
  kTrackerPropagated,
  kDetectorInitialized,
  kDetectorConfirmed,
  kSuspectedFrozen,
  kSearchPredicted,
  kReacquisitionBlend,
  kStaticImageAnchor,
  kSearchAppearance,
};
enum class DetectorBatchStatus {
  kNone,
  kAccepted,
  kStale,
  kFrameMismatch,
  kInvalid,
  kPositionRejected,
};

struct FrameSize {
  int width = 0;
  int height = 0;
};

BBox constrain_tracker_observation_dimensions(const BBox& candidate,
                                              const BBox& committed_bbox,
                                              FrameSize frame);

struct ImageView {
  const std::uint8_t* data = nullptr;
  int width = 0;
  int height = 0;
  std::size_t stride_bytes = 0;
  int channels = 0;
};

// Matching surroundings can confirm a position without proving a pan.
// Only translation can explain an abrupt displacement.
enum class SceneSupport { kNone, kPosition, kTranslation };

struct TrackerObservation {
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  BBox bbox{};
  ResponseMetrics metrics{};
  TemplateKind template_kind = TemplateKind::kAnchor;
  std::uint64_t search_token = 0;
  // Geometry before rolling committed-size bounds are applied.
  std::optional<BBox> decoded_bbox = std::nullopt;
  // A reused response can help maintain a provisional crop, but does not
  // independently verify the target for a two-template reanchor.
  bool paired_reanchor_eligible = true;
  // Available only when the tracker retains a full visual extent across
  // consecutive frames. These boxes never replace the published geometry.
  struct EdgeClip {
    BBox uncut;
    BBox prior_visible;
    bool prior_truncated = false;
    enum class Support { kUnknown, kStrong, kWeak };
    Support support = Support::kUnknown;
  };
  std::optional<EdgeClip> edge_clip = std::nullopt;
  bool appearance_unconfirmed = false;
  // Previous unconstrained visual measurement, only on consecutive accepted crops.
  std::optional<BBox> prior_visual_bbox = std::nullopt;
  SceneSupport scene_support = SceneSupport::kNone;
};

TrackerObservation constrain_tracker_observation(TrackerObservation observation,
                                                const BBox& committed_bbox,
                                                FrameSize frame);

struct DetectorCandidate {
  BBox bbox{};
  float confidence = 0.0F;
  int class_id = -1;
};

enum class TargetClassStatus { kFixed, kEstablished, kUnknown };
enum class TargetClassReason {
  kFixedOverride, kUniqueMatch, kNoMatch, kAmbiguous,
  kDetectorUnavailable, kDetectorError
};
enum class TargetClassCandidateRejection {
  kNone, kInvalidBox, kInvalidClass, kInvalidConfidence,
  kLowConfidence, kNoMatch
};

struct TargetClassMatchConfig {
  float min_roi_coverage = 0.50F;
  float max_center_ratio = 0.60F;
  float ambiguity_margin = 0.10F;
  // Only candidates above this score may be compared with a clicked ROI.
  // Zero disables the filter for diagnostic/legacy comparisons.
  float min_confidence = 0.50F;
  DetectorProfile detector_profile{};

  float confidence_for(int id) const {
    if (detector_profile.vocabulary != DetectorVocabulary::kRoad3 || id < 0 || id > 2)
      return min_confidence;
    return std::max(min_confidence, detector_profile.initialization[static_cast<std::size_t>(id)]);
  }
};

struct TargetClassCandidateMatch {
  std::size_t original_index = 0;
  DetectorCandidate candidate{};
  BBox clipped_bbox{};
  float roi_coverage = 0.0F;
  float iou = 0.0F;
  float center_ratio = 0.0F;
  float score = 0.0F;
  bool eligible = false;
  TargetClassCandidateRejection rejection = TargetClassCandidateRejection::kNone;
};

struct TargetClassState {
  TargetClassStatus status = TargetClassStatus::kUnknown;
  TargetClassReason reason = TargetClassReason::kNoMatch;
  std::optional<int> target_class_id;
  bool target_class_allows_recovery = false;
  std::optional<int> best_class_id;
  float best_score = 0.0F;
  std::optional<int> runner_up_class_id;
  float runner_up_score = 0.0F;
  std::optional<TargetClassCandidateMatch> selected_candidate;
  std::vector<TargetClassCandidateMatch> candidates;
  // Preserve the classifier evidence, even when its geometry belongs to
  // an overlapping instance and cannot seed the tracker or the display.
  bool class_only_match = false;
  bool use_initial_envelope() const { return selected_candidate && !class_only_match; }
};

enum class DetectorClassDisposition {
  kUnchecked, kMatch, kMismatch, kTargetUnknown, kInvalidClass
};

enum class DetectorCandidateRejection {
  kNone, kInvalid, kGenerationInvalidated, kFrameMismatch, kStale,
  kHoldInvalidated, kTargetClassUnknown, kClassMismatch,
  kPositionRejected, kCapacityRejected, kLowConfidence
};

enum class SearchHintRejection { kNone, kExpired, kConflict, kAborted };

struct SearchHint {
  std::uint64_t candidate_id = 0;
  std::uint64_t source_frame_id = 0;
  std::int64_t source_timestamp_ms = 0;
  BBox projected_bbox{};
  std::uint64_t generation = 0;
  std::uint64_t first_hit_frame = 0;
  std::size_t confirmation_count = 0;
  bool used = false;
  SearchHintRejection rejection = SearchHintRejection::kNone;
};

struct DetectorCandidateDiagnostic {
  DetectorCandidate candidate{};
  std::optional<float> center_ratio;
  std::optional<std::uint64_t> candidate_id;
  bool batch_eligible = false;
  bool position_gate_pass = false;
  bool queued = false;
  bool drawable = false;
  DetectorCandidateRejection rejection = DetectorCandidateRejection::kNone;
  DetectorClassDisposition class_disposition = DetectorClassDisposition::kUnchecked;
  std::optional<BBox> projected_bbox;
};

struct DetectorRequest {
  std::uint64_t frame_id = 0;
  std::int64_t timestamp_ms = 0;
  BBox roi{};
  std::size_t max_candidates = 3;
  std::uint64_t generation = 0;
  DetectorRequestPurpose purpose = DetectorRequestPurpose::kSearchRecovery;
};

struct DetectorTiming {
  float preprocess_ms = 0.0F;
  float inference_ms = 0.0F;
  float postprocess_ms = 0.0F;
  float total_ms = 0.0F;
};

struct DetectorBatch {
  std::uint64_t source_frame_id = 0;
  std::int64_t source_timestamp_ms = 0;
  std::vector<DetectorCandidate> candidates;
  std::size_t raw_candidate_count = 0;
  std::size_t filtered_candidate_count = 0;
  DetectorTiming timing{};
  std::uint64_t generation = 0;
  std::uint64_t request_id = 0;
  DetectorRequestPurpose purpose = DetectorRequestPurpose::kSearchRecovery;
};

struct DetectorBlockingResult {
  std::uint64_t request_id = 0;
  DetectorBatch batch{};
};

struct DetectorDiagnostics {
  bool configured = false;
  bool ready = false;
  bool request_submitted = false;
  bool batch_received = false;
  std::uint64_t request_frame_id = 0;
  std::uint64_t batch_frame_id = 0;
  DetectorRequestPurpose request_purpose = DetectorRequestPurpose::kNone;
  DetectorRequestPurpose batch_purpose = DetectorRequestPurpose::kNone;
  std::int64_t batch_age_ms = 0;
  std::size_t raw_candidate_count = 0;
  std::size_t filtered_candidate_count = 0;
  DetectorTiming timing{};
  std::string error;
};

const char* to_string(TrackingMode value);
const char* to_string(TrackingPhase value);
const char* to_string(ControlSource value);
const char* to_string(OcclusionReferenceSource value);
const char* to_string(OcclusionTriggerReason value);
const char* to_string(OcclusionProbeType value);
const char* to_string(QualityLevel value);
const char* to_string(TemplateKind value);
const char* to_string(TemplateAction value);
const char* to_string(HypothesisSource value);
const char* to_string(DetectorTargetMode value);
const char* to_string(DetectorRequestPurpose value);
const char* to_string(DisplayBoxSource value);
const char* to_string(DetectorBatchStatus value);
const char* to_string(TargetClassStatus value);
const char* to_string(TargetClassReason value);
const char* to_string(TargetClassCandidateRejection value);
const char* to_string(DetectorClassDisposition value);
const char* to_string(DetectorCandidateRejection value);
const char* to_string(SearchHintRejection value);

}  // namespace nanotrack
