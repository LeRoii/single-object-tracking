#include "long_term_types.hpp"

namespace nanotrack {

BBox constrain_tracker_observation_dimensions(const BBox& candidate,
                                              const BBox& committed_bbox,
                                              FrameSize frame) {
  constexpr float kMinimumDimensionRatio = 0.75F;
  constexpr float kMaximumDimensionRatio = 1.33F;
  return constrain_bbox_dimensions(candidate, committed_bbox,
                                   kMinimumDimensionRatio,
                                   kMaximumDimensionRatio,
                                   frame.width, frame.height);
}

TrackerObservation constrain_tracker_observation(TrackerObservation observation,
                                                const BBox& committed_bbox,
                                                FrameSize frame) {
  if (!observation.decoded_bbox) observation.decoded_bbox = observation.bbox;
  observation.bbox = constrain_tracker_observation_dimensions(
      *observation.decoded_bbox, committed_bbox, frame);
  return observation;
}

const char* to_string(OcclusionReferenceSource value) {
  switch (value) {
    case OcclusionReferenceSource::kNone: return "NONE";
    case OcclusionReferenceSource::kPartialStableMedian: return "PARTIAL_STABLE_MEDIAN";
    case OcclusionReferenceSource::kFullStableMedian: return "FULL_STABLE_MEDIAN";
  }
  return "UNKNOWN";
}

const char* to_string(OcclusionTriggerReason value) {
  switch (value) {
    case OcclusionTriggerReason::kNone: return "NONE";
    case OcclusionTriggerReason::kSevereWidth: return "SEVERE_WIDTH";
    case OcclusionTriggerReason::kSevereHeight: return "SEVERE_HEIGHT";
    case OcclusionTriggerReason::kGradualWidthTemplate: return "GRADUAL_WIDTH_TEMPLATE";
    case OcclusionTriggerReason::kGradualWidthPeak: return "GRADUAL_WIDTH_PEAK";
    case OcclusionTriggerReason::kGradualWidthMotion: return "GRADUAL_WIDTH_MOTION";
    case OcclusionTriggerReason::kGradualHeightTemplate: return "GRADUAL_HEIGHT_TEMPLATE";
    case OcclusionTriggerReason::kGradualHeightPeak: return "GRADUAL_HEIGHT_PEAK";
    case OcclusionTriggerReason::kGradualHeightMotion: return "GRADUAL_HEIGHT_MOTION";
  }
  return "UNKNOWN";
}

const char* to_string(OcclusionProbeType value) {
  switch (value) {
    case OcclusionProbeType::kNone: return "NONE";
    case OcclusionProbeType::kSearch: return "SEARCH";
    case OcclusionProbeType::kConfirm: return "CONFIRM";
  }
  return "UNKNOWN";
}

const char* to_string(DetectorClassDisposition value) {
  switch (value) {
    case DetectorClassDisposition::kUnchecked: return "UNCHECKED";
    case DetectorClassDisposition::kMatch: return "MATCH";
    case DetectorClassDisposition::kMismatch: return "MISMATCH";
    case DetectorClassDisposition::kTargetUnknown: return "TARGET_UNKNOWN";
    case DetectorClassDisposition::kInvalidClass: return "INVALID_CLASS";
  }
  return "UNKNOWN";
}

const char* to_string(DetectorCandidateRejection value) {
  switch (value) {
    case DetectorCandidateRejection::kNone: return "NONE";
    case DetectorCandidateRejection::kInvalid: return "INVALID";
    case DetectorCandidateRejection::kGenerationInvalidated: return "GENERATION_INVALIDATED";
    case DetectorCandidateRejection::kFrameMismatch: return "FRAME_MISMATCH";
    case DetectorCandidateRejection::kStale: return "STALE";
    case DetectorCandidateRejection::kHoldInvalidated: return "HOLD_INVALIDATED";
    case DetectorCandidateRejection::kTargetClassUnknown: return "TARGET_CLASS_UNKNOWN";
    case DetectorCandidateRejection::kClassMismatch: return "CLASS_MISMATCH";
    case DetectorCandidateRejection::kPositionRejected: return "POSITION_REJECTED";
    case DetectorCandidateRejection::kCapacityRejected: return "CAPACITY_REJECTED";
    case DetectorCandidateRejection::kLowConfidence: return "LOW_CONFIDENCE";
  }
  return "UNKNOWN";
}

const char* to_string(SearchHintRejection value) {
  switch (value) {
    case SearchHintRejection::kNone: return "NONE";
    case SearchHintRejection::kExpired: return "EXPIRED";
    case SearchHintRejection::kConflict: return "CONFLICT";
    case SearchHintRejection::kAborted: return "ABORTED";
  }
  return "UNKNOWN";
}

const char* to_string(TargetClassStatus value) {
  switch (value) {
    case TargetClassStatus::kFixed: return "FIXED";
    case TargetClassStatus::kEstablished: return "ESTABLISHED";
    case TargetClassStatus::kUnknown: return "UNKNOWN";
  }
  return "UNKNOWN";
}

const char* to_string(TargetClassReason value) {
  switch (value) {
    case TargetClassReason::kFixedOverride: return "FIXED_OVERRIDE";
    case TargetClassReason::kUniqueMatch: return "UNIQUE_MATCH";
    case TargetClassReason::kNoMatch: return "NO_MATCH";
    case TargetClassReason::kAmbiguous: return "AMBIGUOUS";
    case TargetClassReason::kDetectorUnavailable: return "DETECTOR_UNAVAILABLE";
    case TargetClassReason::kDetectorError: return "DETECTOR_ERROR";
  }
  return "UNKNOWN";
}

const char* to_string(TargetClassCandidateRejection value) {
  switch (value) {
    case TargetClassCandidateRejection::kNone: return "NONE";
    case TargetClassCandidateRejection::kInvalidBox: return "INVALID_BOX";
    case TargetClassCandidateRejection::kInvalidClass: return "INVALID_CLASS";
    case TargetClassCandidateRejection::kInvalidConfidence: return "INVALID_CONFIDENCE";
    case TargetClassCandidateRejection::kLowConfidence: return "LOW_CONFIDENCE";
    case TargetClassCandidateRejection::kNoMatch: return "NO_MATCH";
  }
  return "UNKNOWN";
}

const char* to_string(TrackingMode value) {
  switch (value) {
    case TrackingMode::kTracking: return "TRACKING";
    case TrackingMode::kSuspected: return "SUSPECTED";
    case TrackingMode::kUncertain: return "UNCERTAIN";
    case TrackingMode::kLocalRecovery: return "LOCAL_RECOVERY";
    case TrackingMode::kAssistedRecovery: return "ASSISTED_RECOVERY";
    case TrackingMode::kLost: return "LOST";
    case TrackingMode::kOcclusionHold: return "OCCLUSION_HOLD";
  }
  return "UNKNOWN";
}

const char* to_string(TrackingPhase value) {
  switch (value) {
    case TrackingPhase::kTracking: return "TRACKING";
    case TrackingPhase::kSuspected: return "SUSPECTED";
    case TrackingPhase::kSearching: return "SEARCHING";
    case TrackingPhase::kInvalid: return "INVALID";
  }
  return "UNKNOWN";
}

const char* to_string(ControlSource value) {
  switch (value) {
    case ControlSource::kNone: return "NONE";
    case ControlSource::kObservation: return "OBSERVATION";
    case ControlSource::kMotionSearch: return "MOTION_SEARCH";
  }
  return "UNKNOWN";
}

const char* to_string(QualityLevel value) {
  switch (value) {
    case QualityLevel::kReliable: return "RELIABLE";
    case QualityLevel::kWeak: return "WEAK";
    case QualityLevel::kRejected: return "REJECTED";
  }
  return "UNKNOWN";
}

const char* to_string(TemplateKind value) {
  switch (value) {
    case TemplateKind::kAnchor: return "ANCHOR";
    case TemplateKind::kRecent: return "RECENT";
    case TemplateKind::kSafe: return "SAFE";
    case TemplateKind::kStaged: return "STAGED";
  }
  return "UNKNOWN";
}

const char* to_string(TemplateAction value) {
  switch (value) {
    case TemplateAction::kNone: return "NONE";
    case TemplateAction::kStageRecent: return "STAGE_RECENT";
    case TemplateAction::kCommitRecent: return "COMMIT_RECENT";
    case TemplateAction::kRollbackRecent: return "ROLLBACK_RECENT";
  }
  return "UNKNOWN";
}

const char* to_string(HypothesisSource value) {
  return value == HypothesisSource::kMotion ? "MOTION" : "DETECTOR";
}

const char* to_string(DetectorTargetMode value) {
  return value == DetectorTargetMode::kFullObject ? "FULL_OBJECT" : "SUBTARGET";
}

const char* to_string(DetectorRequestPurpose value) {
  switch (value) {
    case DetectorRequestPurpose::kNone: return "NONE";
    case DetectorRequestPurpose::kSearchRecovery: return "SEARCH_RECOVERY";
    case DetectorRequestPurpose::kInitialization: return "INITIALIZATION";
    case DetectorRequestPurpose::kDisplayRefresh: return "DISPLAY_REFRESH";
    case DetectorRequestPurpose::kVisualOcclusion: return "VISUAL_OCCLUSION";
    case DetectorRequestPurpose::kSuspectedValidation: return "SUSPECTED_VALIDATION";
  }
  return "UNKNOWN";
}

const char* to_string(DisplayBoxSource value) {
  switch (value) {
    case DisplayBoxSource::kControllerFallback: return "CONTROLLER_FALLBACK";
    case DisplayBoxSource::kTrackerPropagated: return "TRACKER_PROPAGATED";
    case DisplayBoxSource::kDetectorInitialized: return "DETECTOR_INITIALIZED";
    case DisplayBoxSource::kDetectorConfirmed: return "DETECTOR_CONFIRMED";
    case DisplayBoxSource::kSuspectedFrozen: return "SUSPECTED_FROZEN";
    case DisplayBoxSource::kSearchAppearance: return "SEARCH_APPEARANCE";
    case DisplayBoxSource::kSearchPredicted: return "SEARCH_PREDICTED";
    case DisplayBoxSource::kReacquisitionBlend: return "REACQUISITION_BLEND";
    case DisplayBoxSource::kStaticImageAnchor: return "STATIC_IMAGE_ANCHOR";
  }
  return "UNKNOWN";
}

const char* to_string(DetectorBatchStatus value) {
  switch (value) {
    case DetectorBatchStatus::kNone: return "NONE";
    case DetectorBatchStatus::kAccepted: return "ACCEPTED";
    case DetectorBatchStatus::kStale: return "STALE";
    case DetectorBatchStatus::kFrameMismatch: return "FRAME_MISMATCH";
    case DetectorBatchStatus::kInvalid: return "INVALID";
    case DetectorBatchStatus::kPositionRejected: return "POSITION_REJECTED";
  }
  return "UNKNOWN";
}

}  // namespace nanotrack
