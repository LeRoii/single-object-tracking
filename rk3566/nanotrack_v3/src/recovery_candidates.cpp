#include "recovery_candidates.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace nanotrack {
namespace {

std::size_t source_index(RecoveryCandidateSource source) {
  return static_cast<std::size_t>(source);
}

bool has_evidence(const RecoveryCandidate& candidate) {
  return std::any_of(candidate.evidence.begin(), candidate.evidence.end(),
                     [](const auto& evidence) { return evidence.has_value(); });
}

bool valid_box(const BBox& bbox) {
  return std::isfinite(bbox.x) && std::isfinite(bbox.y) &&
         std::isfinite(bbox.width) && std::isfinite(bbox.height) &&
         bbox.width > 0.0F && bbox.height > 0.0F;
}

bool preferred_detector(const RecoveryCandidateEvidence& first,
                        const RecoveryCandidateEvidence& second) {
  if (first.detector_tier != second.detector_tier) {
    return first.detector_tier > second.detector_tier;
  }
  if (first.motion_residual != second.motion_residual) {
    return first.motion_residual < second.motion_residual;
  }
  return first.confidence > second.confidence;
}

bool preferred(const RecoveryCandidate& first,
               const RecoveryCandidate& second) {
  for (const auto source : {RecoveryCandidateSource::kRecent,
                            RecoveryCandidateSource::kSafe,
                            RecoveryCandidateSource::kDetector}) {
    if (first.from(source).has_value() != second.from(source).has_value()) {
      return first.from(source).has_value();
    }
    if (first.from(source)) {
      if (source == RecoveryCandidateSource::kDetector) {
        if (preferred_detector(*first.from(source), *second.from(source))) return true;
        if (preferred_detector(*second.from(source), *first.from(source))) return false;
      }
      break;
    }
  }
  return first.key.id < second.key.id;
}

}  // namespace

const RecoveryCandidateEvidence& RecoveryCandidate::preferred_evidence() const {
  for (const auto& item : evidence) {
    if (item) return *item;
  }
  throw std::logic_error("recovery candidate has no evidence");
}

const std::optional<RecoveryCandidateEvidence>& RecoveryCandidate::from(
    RecoveryCandidateSource source) const {
  return evidence[source_index(source)];
}

std::size_t RecoveryCandidate::hits() const {
  return static_cast<std::size_t>(std::count_if(
      verifications.begin(), verifications.end(),
      [](const auto& item) { return item.has_value(); }));
}

bool RecoveryCandidate::has_detector_supported_hit() const {
  return detector_supported_hit_frame &&
      std::any_of(verifications.begin(), verifications.end(),
                  [&](const auto& hit) {
                    return hit && hit->frame_id == *detector_supported_hit_frame;
                  });
}

RecoveryCandidateTable::RecoveryCandidateTable(const ControllerConfig& config)
    : detector_profile_(config.detector_profile),
      detector_capacity_(config.detector_max_candidates),
      required_hits_(static_cast<std::size_t>(config.recovery_confirmation_required)),
      gap_ms_(config.motion_max_dt_ms),
      detector_stale_ms_(config.detector_stale_ms),
      detector_window_frames_(config.detector_target_mode == DetectorTargetMode::kSubtarget
          ? std::max<std::uint64_t>(kConfirmationWindow,
                                    config.detector_subtarget_max_probes + 1)
          : kConfirmationWindow),
      conflict_detector_handoff_(config.recovery_conflict_requires_detector),
      min_iou_(config.detector_confirmation_iou),
      max_center_distance_(config.detector_confirmation_center_distance),
      max_area_log_change_(config.detector_confirmation_max_area_log_change),
      max_aspect_log_change_(config.detector_confirmation_max_aspect_log_change) {
  validate_controller_config(config);
  entries_.reserve(2 + detector_capacity_);
}

bool RecoveryCandidateTable::expired(FrameStamp evidence,
                                     std::int64_t max_age_ms,
                                     std::uint64_t max_age_frames) const noexcept {
  return frame_->frame_id - evidence.frame_id >= max_age_frames ||
         static_cast<std::uint64_t>(frame_->timestamp_ms) -
                 static_cast<std::uint64_t>(evidence.timestamp_ms) >
             static_cast<std::uint64_t>(max_age_ms);
}

void RecoveryCandidateTable::expire(std::uint64_t frame_id,
                                    std::int64_t timestamp_ms,
                                    std::uint64_t generation) noexcept {
  if (frame_ && generation == generation_) {
    if (frame_id < frame_->frame_id || timestamp_ms < frame_->timestamp_ms ||
        (frame_id == frame_->frame_id) != (timestamp_ms == frame_->timestamp_ms)) {
      clear();
      return;
    }
    if (frame_id - frame_->frame_id >= kConfirmationWindow ||
        static_cast<std::uint64_t>(timestamp_ms) -
                static_cast<std::uint64_t>(frame_->timestamp_ms) >
            static_cast<std::uint64_t>(gap_ms_)) {
      clear();
    }
  } else {
    clear();
  }
  generation_ = generation;
  frame_ = FrameStamp{frame_id, timestamp_ms};
  triad_overflow_override_ = false;
  triad_rejoined_sources_ = 0;
  shape_window_reset_ = false;
  focus_retained_hits_ = 0;
  overflow_detectors_.erase(std::remove_if(overflow_detectors_.begin(),
      overflow_detectors_.end(), [&](const auto& item) {
        return expired({item.frame_id, item.timestamp_ms}, detector_stale_ms_,
                       detector_window_frames_);
      }), overflow_detectors_.end());
  for (auto& candidate : entries_) {
    for (std::size_t index = 0; index < candidate.evidence.size(); ++index) {
      auto& item = candidate.evidence[index];
      const bool detector = index == source_index(RecoveryCandidateSource::kDetector);
      if (item && expired({item->frame_id, item->timestamp_ms},
                          detector ? detector_stale_ms_ : gap_ms_,
                          detector ? detector_window_frames_ : kConfirmationWindow)) {
        if (detector && conflict_detector_handoff_ &&
            !expired({item->frame_id, item->timestamp_ms}, detector_stale_ms_,
                     std::numeric_limits<std::uint64_t>::max()) &&
            (candidate.from(RecoveryCandidateSource::kRecent) ||
             candidate.from(RecoveryCandidateSource::kSafe))) {
          candidate.detector_handoff = *item;
        }
        item.reset();
      }
    }
    if (candidate.detector_handoff &&
        static_cast<std::uint64_t>(frame_->timestamp_ms) -
                static_cast<std::uint64_t>(candidate.detector_handoff->timestamp_ms) >
            static_cast<std::uint64_t>(detector_stale_ms_)) {
      candidate.detector_handoff.reset();
    }
    for (auto& hit : candidate.verifications) {
      if (hit && expired({hit->frame_id, hit->timestamp_ms}, gap_ms_)) hit.reset();
    }
  }
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                               [](const auto& entry) { return !has_evidence(entry); }),
                 entries_.end());
  if (focused_detector_ && !find(*focused_detector_)) focused_detector_.reset();
  if (triad_candidate_ && !find(*triad_candidate_)) {
    triad_candidate_.reset();
    triad_last_frame_.reset();
    triad_streak_ = 0;
  }
  if (unrepresented_conflict_ &&
      expired(*unrepresented_conflict_, std::min(gap_ms_, detector_stale_ms_))) {
    unrepresented_conflict_.reset();
    alias_conflict_only_ = false;
    conflict_trace_.reset();
  }
}

void RecoveryCandidateTable::clear() noexcept {
  entries_.clear();
  frame_.reset();
  unrepresented_conflict_.reset();
  alias_conflict_only_ = false;
  conflict_trace_.reset();
  overflow_detectors_.clear();
  triad_overflow_override_ = false;
  triad_rejoined_sources_ = 0;
  shape_window_reset_ = false;
  focus_retained_hits_ = 0;
  focused_detector_.reset();
  triad_candidate_.reset();
  triad_last_frame_.reset();
  triad_streak_ = 0;
}

std::optional<BBox> RecoveryCandidateTable::supported_geometry_reference(
    RecoveryCandidateKey key, const BBox& motion_reference) const noexcept {
  const auto* candidate = find(key);
  if (!candidate || !candidate->has_detector_supported_hit() ||
      !candidate->supported_detector_bbox || !valid_box(motion_reference)) return std::nullopt;
  BBox projected = *candidate->supported_detector_bbox;
  if (candidate->supported_motion_bbox) {
    const auto& old = *candidate->supported_motion_bbox;
    projected.x += motion_reference.x + 0.5F * motion_reference.width - old.x - 0.5F * old.width;
    projected.y += motion_reference.y + 0.5F * motion_reference.height - old.y - 0.5F * old.height;
  }
  return projected;
}

const char* RecoveryCandidateTable::geometry_failure(
    const BBox& reference, const BBox& bbox) const noexcept {
  if (!valid_box(reference) || !valid_box(bbox)) return "INVALID_BOX";
  const double first_area = static_cast<double>(reference.width) * reference.height;
  const double second_area = static_cast<double>(bbox.width) * bbox.height;
  const double first_aspect = static_cast<double>(reference.width) / reference.height;
  const double second_aspect = static_cast<double>(bbox.width) / bbox.height;
  const double dx = static_cast<double>(bbox.x) - reference.x +
                    0.5 * (static_cast<double>(bbox.width) - reference.width);
  const double dy = static_cast<double>(bbox.y) - reference.y +
                    0.5 * (static_cast<double>(bbox.height) - reference.height);
  const double overlap_width = std::max(0.0, std::min(
      static_cast<double>(reference.x) + reference.width,
      static_cast<double>(bbox.x) + bbox.width) - std::max(reference.x, bbox.x));
  const double overlap_height = std::max(0.0, std::min(
      static_cast<double>(reference.y) + reference.height,
      static_cast<double>(bbox.y) + bbox.height) - std::max(reference.y, bbox.y));
  const double intersection = overlap_width * overlap_height;
  if (intersection / (first_area + second_area - intersection) < min_iou_)
    return "IOU";
  if (std::hypot(dx, dy) / std::sqrt(std::max(1.0, first_area)) > max_center_distance_)
    return "CENTER";
  if (std::fabs(std::log(second_area / first_area)) > max_area_log_change_)
    return "AREA";
  if (std::fabs(std::log(second_aspect / first_aspect)) > max_aspect_log_change_)
    return "ASPECT";
  return nullptr;
}

bool RecoveryCandidateTable::temporally_consistent(
    const BBox& reference, const BBox& bbox) const noexcept {
  if (!valid_box(reference) || !valid_box(bbox)) return false;
  const double first_area = static_cast<double>(reference.width) * reference.height;
  const double second_area = static_cast<double>(bbox.width) * bbox.height;
  const double first_aspect = static_cast<double>(reference.width) / reference.height;
  const double second_aspect = static_cast<double>(bbox.width) / bbox.height;
  const double dx = static_cast<double>(bbox.x) - reference.x +
                    0.5 * (static_cast<double>(bbox.width) - reference.width);
  const double dy = static_cast<double>(bbox.y) - reference.y +
                    0.5 * (static_cast<double>(bbox.height) - reference.height);
  return std::hypot(dx, dy) / std::sqrt(std::max(1.0, first_area)) <=
             max_center_distance_ &&
         std::fabs(std::log(second_area / first_area)) <= max_area_log_change_ &&
         std::fabs(std::log(second_aspect / first_aspect)) <= max_aspect_log_change_;
}

bool RecoveryCandidateTable::shape_consistent(
    const BBox& reference, const BBox& bbox) const noexcept {
  const double first_area = static_cast<double>(reference.width) * reference.height;
  const double second_area = static_cast<double>(bbox.width) * bbox.height;
  const double first_aspect = static_cast<double>(reference.width) / reference.height;
  const double second_aspect = static_cast<double>(bbox.width) / bbox.height;
  return std::fabs(std::log(second_area / first_area)) <= max_area_log_change_ &&
         std::fabs(std::log(second_aspect / first_aspect)) <= max_aspect_log_change_;
}

std::optional<RecoveryCandidateKey> RecoveryCandidateTable::observe(
    RecoveryCandidateSource source, const BBox& bbox, float confidence,
    std::optional<std::int64_t> source_timestamp_ms,
    std::optional<int> detector_class_id, bool tracker_verified,
    float motion_residual, std::optional<BBox> subtarget_region,
    std::optional<RecoveryCandidateKey> triad_key,
    std::optional<BBox> motion_reference) {
  if (!frame_ || !valid_box(bbox) || !std::isfinite(confidence) ||
      confidence < 0.0F || confidence > 1.0F ||
      !std::isfinite(motion_residual) || motion_residual < 0.0F ||
      (subtarget_region && !valid_box(*subtarget_region)) ||
      (motion_reference && !valid_box(*motion_reference))) {
    return std::nullopt;
  }
  const bool detector = source == RecoveryCandidateSource::kDetector;
  RecoveryCandidateEvidence evidence{
      bbox, frame_->frame_id, source_timestamp_ms.value_or(frame_->timestamp_ms),
      confidence, motion_residual, detector_class_id, !detector && tracker_verified};
  if (detector && detector_profile_.tiered_recovery()) {
    evidence.detector_tier = detector_profile_.recovery_tier(
        detector_class_id.value_or(-1), confidence);
    if (evidence.detector_tier == 0) return std::nullopt;
  }
  if (evidence.timestamp_ms > frame_->timestamp_ms ||
      (detector && expired({evidence.frame_id, evidence.timestamp_ms}, detector_stale_ms_))) {
    return std::nullopt;
  }
  std::optional<RecoveryCandidateKey> matched;
  if (!detector && triad_key && focused_detector_ == triad_key &&
      triad_overflow_override_) {
    const auto* focused = find(*triad_key);
    if (focused && focused->from(RecoveryCandidateSource::kDetector) &&
        geometry_consistent(
            focused->from(RecoveryCandidateSource::kDetector)->bbox, bbox)) {
      // The current frame's Recent/Safe pair uniquely selected this detector.
      // A head that drifted on the preceding crop must rejoin that current
      // agreement, rather than create a duplicate from its older position.
      // The controller supplies this override only for a motion-near triad.
      // The verification window below still resets on a temporal jump and
      // counts at most one fresh hit per frame; association is not acceptance.
      if (focused->from(source) &&
          !temporally_consistent(focused->from(source)->bbox, bbox)) {
        triad_rejoined_sources_ |= static_cast<std::uint8_t>(1U << source_index(source));
      }
      matched = triad_key;
    }
  }
  if (!matched) {
    for (const auto& candidate : entries_) {
      const bool compare_regions = detector && subtarget_region && candidate.subtarget_carrier;
      const auto& same_source = candidate.from(source);
      const BBox& reference = compare_regions ? *candidate.subtarget_carrier :
          same_source ? same_source->bbox : candidate.preferred_evidence().bbox;
      const BBox& observed = compare_regions ? *subtarget_region : bbox;
      const bool consistent = !detector && same_source
          ? temporally_consistent(reference, observed)
          : geometry_consistent(reference, observed);
      if (!consistent) continue;
      if (matched) {
        record_identity_conflict("MULTIPLE_ASSOCIATIONS", source, evidence,
                                 find(*matched), &candidate);
        return std::nullopt;
      }
      matched = candidate.key;
    }
  }

  const auto index = source_index(source);
  if (detector && (!matched || !find(*matched)->from(source)) &&
             detector_count() == detector_capacity_) {
    // A geometrically distinct eligible detection remains an ambiguity even
    // if its metadata cannot be retained at the configured capacity.
    auto weakest = entries_.end();
    for (auto entry = entries_.begin(); entry != entries_.end(); ++entry) {
      if (!entry->from(source)) continue;
      if (weakest == entries_.end() || preferred(*weakest, *entry)) weakest = entry;
    }
    if (weakest == entries_.end() || !preferred_detector(evidence, *weakest->from(source)) ||
        weakest->from(RecoveryCandidateSource::kRecent) ||
        weakest->from(RecoveryCandidateSource::kSafe)) {
      overflow_detectors_.push_back(evidence);
      triad_overflow_override_ = false;
      // Recheck this detector against both tracker boxes in focus_triad().
      // A distant overflow must not erase a continuous verified tracklet.
      return std::nullopt;
    }
    overflow_detectors_.push_back(*weakest->from(source));
    triad_overflow_override_ = false;
    weakest->evidence[index].reset();
  }
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                               [](const auto& entry) { return !has_evidence(entry); }),
                 entries_.end());
  auto entry = std::find_if(entries_.begin(), entries_.end(),
                            [&](const auto& candidate) { return candidate.key == matched; });
  if (entry == entries_.end()) {
    if (next_id_ == std::numeric_limits<std::uint64_t>::max()) {
      throw std::overflow_error("recovery candidate ID exhausted");
    }
    entries_.emplace_back();
    entries_.back().key = RecoveryCandidateKey{source, next_id_++, generation_};
    entry = entries_.end() - 1;
  }
  auto& source_evidence = entry->evidence[index];
  if (!detector || !source_evidence || source_evidence->frame_id != evidence.frame_id ||
      preferred_detector(evidence, *source_evidence)) {
    if (detector && subtarget_region && source_evidence && entry->subtarget_carrier) {
      // An async refresh must preserve the probe already sent to NanoTrack.
      evidence.bbox = source_evidence->bbox;
      if (entry->subtarget_probes_exhausted &&
          entry->last_subtarget_probe_frame != frame_->frame_id &&
          source_evidence->frame_id != evidence.frame_id) {
        entry->subtarget_probes_attempted = 0;
        entry->subtarget_probes_exhausted = false;
      }
    } else if (detector && subtarget_region) {
      entry->subtarget_probes_attempted = 0;
      entry->subtarget_probes_exhausted = false;
    }
    if (detector && subtarget_region) entry->subtarget_carrier = subtarget_region;
    source_evidence = evidence;
    if (detector) entry->detector_handoff.reset();
  }
  if (!detector && tracker_verified) {
    auto& hits = entry->verifications;
    auto& latest = hits[required_hits_ - 1];
    if (!latest || latest->frame_id != frame_->frame_id) {
      // Compare size with every hit retained in the next window. Small
      // pairwise expansions must not cumulatively authorize a different
      // extent. Translation remains pairwise: a moving target need not stay
      // at the first hit's position. The outgoing oldest hit is excluded.
      const bool shape_changed = std::any_of(
          hits.begin() + 1, hits.begin() + required_hits_, [&](const auto& hit) {
            return hit && !shape_consistent(hit->bbox, bbox);
          });
      if (shape_changed || (latest && !temporally_consistent(latest->bbox, bbox))) {
        hits = {};
        entry->detector_supported_hit_frame.reset();
        entry->supported_detector_tier = 0;
        entry->supported_detector_bbox.reset();
        entry->supported_motion_bbox.reset();
        shape_window_reset_ = shape_window_reset_ || shape_changed;
      }
      for (std::size_t index = 1; index < required_hits_; ++index) {
        hits[index - 1] = hits[index];
      }
      hits[required_hits_ - 1] = evidence;
    }
    const auto& detection = entry->from(RecoveryCandidateSource::kDetector);
    const auto& support = detection ? detection : entry->detector_handoff;
    // Same-source temporal association permits gradual movement. It does not
    // imply continued agreement with an older detector box. Stamp only an
    // actual match; an earlier genuine hit keeps its own bounded lifetime.
    if (support && geometry_consistent(support->bbox, bbox)) {
      entry->detector_supported_hit_frame = frame_->frame_id;
      entry->supported_detector_tier = support->detector_tier;
      entry->supported_detector_bbox = support->bbox;
      entry->supported_motion_bbox = motion_reference;
    }
  }
  const auto rival = focused_detector_ ?
      std::find_if(entries_.begin(), entries_.end(), [&](const RecoveryCandidate& candidate) {
        return candidate.key != *focused_detector_ && candidate.hits() == required_hits_;
      }) : entries_.end();
  if (rival != entries_.end()) {
    record_identity_conflict("FOCUSED_RIVAL", source, evidence,
                             find(*focused_detector_), &*rival);
  } else if (conflicted()) {
    for (auto& candidate : entries_) {
      candidate.verifications = {};
      candidate.detector_supported_hit_frame.reset();
      candidate.supported_detector_tier = 0;
      candidate.supported_detector_bbox.reset();
      candidate.supported_motion_bbox.reset();
      candidate.detector_handoff.reset();
    }
  }
  return entry->key;
}

const RecoveryCandidate* RecoveryCandidateTable::find(
    RecoveryCandidateKey key) const noexcept {
  const auto entry = std::find_if(entries_.begin(), entries_.end(),
                                  [&](const auto& candidate) { return candidate.key == key; });
  return entry == entries_.end() ? nullptr : &*entry;
}

void RecoveryCandidateTable::defer_unverified_detector(RecoveryCandidateKey key) noexcept {
  if (!frame_ || !detector_profile_.tiered_recovery() || detector_count() < 2) return;
  for (auto& candidate : entries_) {
    if (candidate.key != key) continue;
    auto& detector = candidate.evidence[source_index(RecoveryCandidateSource::kDetector)];
    // A refreshed detection was not the one used to plan this crop. Never
    // interrupt a visual tracklet or alternate between candidates mid-hit.
    if (!detector || detector->frame_id >= frame_->frame_id ||
        candidate.hits() || candidate.subtarget_carrier ||
        candidate.from(RecoveryCandidateSource::kRecent) ||
        candidate.from(RecoveryCandidateSource::kSafe) ||
        triad_candidate_ == key) return;
    detector->detector_probe_failed = true;
    if (focused_detector_ == key) focused_detector_.reset();
    return;
  }
}

const RecoveryCandidate* RecoveryCandidateTable::select_probe() const noexcept {
  if (focused_detector_) {
    const auto* focused = find(*focused_detector_);
    if (focused && !focused->subtarget_probes_exhausted) return focused;
  }
  const RecoveryCandidate* best = nullptr;
  const RecoveryCandidate* retry = nullptr;
  for (const auto& candidate : entries_) {
    if (candidate.subtarget_probes_exhausted &&
        !candidate.from(RecoveryCandidateSource::kRecent) &&
        !candidate.from(RecoveryCandidateSource::kSafe)) {
      continue;
    }
    const auto& detector = candidate.from(RecoveryCandidateSource::kDetector);
    if (detector && detector->detector_probe_failed &&
        !candidate.from(RecoveryCandidateSource::kRecent) &&
        !candidate.from(RecoveryCandidateSource::kSafe)) {
      if (!retry || preferred(candidate, *retry)) retry = &candidate;
    } else if (!best || preferred(candidate, *best)) {
      best = &candidate;
    }
  }
  return best ? best : retry;
}

std::optional<RecoveryCandidateKey> RecoveryCandidateTable::tracker_agreement(
    const BBox& detector) const noexcept {
  if (!frame_ || unrepresented_conflict_) return std::nullopt;
  std::optional<RecoveryCandidateKey> matched;
  for (const auto& candidate : entries_) {
    // A detector-seeded crop cannot justify relaxing its own motion gate.
    if (candidate.key.source == RecoveryCandidateSource::kDetector ||
        candidate.subtarget_carrier || candidate.hits() == 0) continue;
    const auto& recent = candidate.from(RecoveryCandidateSource::kRecent);
    const auto& safe = candidate.from(RecoveryCandidateSource::kSafe);
    if (!recent || !safe || recent->frame_id != safe->frame_id ||
        expired({recent->frame_id, recent->timestamp_ms}, gap_ms_, 2) ||
        expired({safe->frame_id, safe->timestamp_ms}, gap_ms_, 2)) continue;
    const bool matches_recent = geometry_consistent(detector, recent->bbox);
    const bool matches_safe = geometry_consistent(detector, safe->bbox);
    if (matches_recent != matches_safe) return std::nullopt;
    if (!matches_recent) continue;
    if (!geometry_consistent(recent->bbox, safe->bbox) || matched)
      return std::nullopt;
    matched = candidate.key;
  }
  return matched;
}

bool RecoveryCandidateTable::can_retain_focus_history(RecoveryCandidateKey key) const noexcept {
  // A first detector focus can corroborate an already verified identity.
  // Never carry history across an identity choice, a gap, an unresolved rival,
  // or a subtarget probe. Current-frame verification is still required by
  // confirmed(), and detector support is established only by observe().
  if (!frame_ || focused_detector_ || entries_.size() != 1 || conflicted()) return false;
  const auto* candidate = find(key);
  if (!candidate || candidate->subtarget_carrier || candidate->hits() == 0) return false;
  const auto& recent = candidate->from(RecoveryCandidateSource::kRecent);
  const auto& safe = candidate->from(RecoveryCandidateSource::kSafe);
  const auto& detector = candidate->from(RecoveryCandidateSource::kDetector);
  const auto& latest = candidate->verifications[required_hits_ - 1];
  return recent && safe && detector && latest && recent->tracker_verified &&
      safe->tracker_verified && latest->frame_id < frame_->frame_id &&
      frame_->frame_id - latest->frame_id == 1 &&
      recent->frame_id == latest->frame_id && safe->frame_id == latest->frame_id &&
      geometry_consistent(recent->bbox, safe->bbox) &&
      geometry_consistent(detector->bbox, recent->bbox) &&
      geometry_consistent(detector->bbox, safe->bbox);
}

bool RecoveryCandidateTable::focus_detector(RecoveryCandidateKey key) noexcept {
  const auto* candidate = find(key);
  if (!frame_ || unrepresented_conflict_ || !overflow_detectors_.empty() || !candidate ||
      !candidate->from(RecoveryCandidateSource::kDetector)) {
    return false;
  }
  if (focused_detector_ == key) return true;
  const bool retain_history = can_retain_focus_history(key);
  focused_detector_ = key;
  triad_candidate_.reset();
  triad_last_frame_.reset();
  triad_streak_ = 0;
  // Preserve a unique continuous visual identity, but establish detector
  // support only with a new NanoTrack observation after this batch arrives.
  for (auto& entry : entries_) {
    if (retain_history && entry.key == key) focus_retained_hits_ = entry.hits();
    else entry.verifications = {};
    entry.detector_supported_hit_frame.reset();
    entry.supported_detector_tier = 0;
    entry.supported_detector_bbox.reset();
    entry.supported_motion_bbox.reset();
    entry.detector_handoff.reset();
  }
  return true;
}

std::optional<RecoveryCandidateKey> RecoveryCandidateTable::unique_detector_agreement(
    const BBox& recent, const BBox& safe) const noexcept {
  if (!frame_ || unrepresented_conflict_ ||
      !geometry_consistent(recent, safe)) return std::nullopt;
  std::optional<RecoveryCandidateKey> matched;
  for (const auto& candidate : entries_) {
    const auto& detector = candidate.from(RecoveryCandidateSource::kDetector);
    if (!detector) continue;
    const bool matches_recent = geometry_consistent(detector->bbox, recent);
    const bool matches_safe = geometry_consistent(detector->bbox, safe);
    // A rival matching either template makes the identity ambiguous.
    if (matches_recent != matches_safe) return std::nullopt;
    if (!matches_recent) continue;
    if (matched) return std::nullopt;
    matched = candidate.key;
  }
  for (const auto& overflow : overflow_detectors_) {
    if (geometry_consistent(overflow.bbox, recent) ||
        geometry_consistent(overflow.bbox, safe)) return std::nullopt;
  }
  if (focused_detector_ && matched && *focused_detector_ != *matched) {
    return std::nullopt;
  }
  return matched;
}

std::optional<RecoveryCandidateKey> RecoveryCandidateTable::focus_triad(
    const BBox& recent, const BBox& safe) noexcept {
  const auto key = unique_detector_agreement(recent, safe);
  if (!key) return std::nullopt;
  if (focused_detector_ == key) {
    triad_overflow_override_ = true;
    return key;
  }
  // The geometry check above examined every retained and overflow detector.
  // A distant overflow candidate cannot veto this unique three-way match.
  const bool retain_history = can_retain_focus_history(*key);
  focused_detector_ = key;
  triad_candidate_.reset();
  triad_last_frame_.reset();
  triad_streak_ = 0;
  triad_overflow_override_ = true;
  for (auto& candidate : entries_) {
    if (retain_history && candidate.key == *key) focus_retained_hits_ = candidate.hits();
    else candidate.verifications = {};
    candidate.detector_supported_hit_frame.reset();
    candidate.supported_detector_tier = 0;
    candidate.supported_detector_bbox.reset();
    candidate.supported_motion_bbox.reset();
    candidate.detector_handoff.reset();
  }
  return key;
}

void RecoveryCandidateTable::observe_triad(RecoveryCandidateKey key) noexcept {
  if (!frame_ || conflicted() || focused_detector_ != key ||
      !find(key) || !find(key)->has_detector_supported_hit()) {
    triad_candidate_.reset();
    triad_last_frame_.reset();
    triad_streak_ = 0;
    return;
  }
  if (triad_candidate_ == key && triad_last_frame_ &&
      *triad_last_frame_ + 1 == frame_->frame_id) {
    ++triad_streak_;
  } else if (triad_last_frame_ != frame_->frame_id) {
    triad_streak_ = 1;
  }
  triad_candidate_ = key;
  triad_last_frame_ = frame_->frame_id;
}

bool RecoveryCandidateTable::triad_confirmed(RecoveryCandidateKey key) const noexcept {
  const auto* candidate = find(key);
  return frame_ && !conflicted() && triad_candidate_ == key &&
         triad_last_frame_ == frame_->frame_id && triad_streak_ >= 2 &&
         candidate && candidate->hits() >= 2 &&
         candidate->has_detector_supported_hit();
}

bool RecoveryCandidateTable::restart_aliased_triad(
    RecoveryCandidateKey key, const BBox& recent, const BBox& safe) noexcept {
  if (!frame_ || entries_.size() != 2 || !overflow_detectors_.empty() ||
      !geometry_consistent(recent, safe)) return false;
  if (unrepresented_conflict_ && (!alias_conflict_only_ || !conflict_trace_ ||
      std::strcmp(conflict_trace_->origin, "MULTIPLE_ASSOCIATIONS") != 0 ||
      !conflict_trace_->source ||
      *conflict_trace_->source == RecoveryCandidateSource::kDetector)) return false;
  const auto* fresh = find(key);
  if (!fresh || fresh->subtarget_carrier) return false;
  const auto& detector = fresh->from(RecoveryCandidateSource::kDetector);
  if (!detector || !geometry_consistent(detector->bbox, recent) ||
      !geometry_consistent(detector->bbox, safe)) return false;
  const auto& old = entries_[entries_[0].key == key ? 1 : 0];
  if (old.subtarget_carrier || old.from(RecoveryCandidateSource::kDetector) ||
      old.detector_handoff || old.hits() >= required_hits_) return false;
  // Prevent a duplicate before the detector expires, or resolve only the
  // exact recorded two-entry ambiguity. A confirmed rival is never retired.
  if (unrepresented_conflict_) {
    const auto& trace = *conflict_trace_;
    if (!trace.candidates[0] || !trace.candidates[1] ||
        !((trace.candidates[0]->key == key && trace.candidates[1]->key == old.key) ||
          (trace.candidates[1]->key == key && trace.candidates[0]->key == old.key)))
      return false;
  }
  const auto& old_recent = old.from(RecoveryCandidateSource::kRecent);
  const auto& old_safe = old.from(RecoveryCandidateSource::kSafe);
  if (!old_recent || !old_safe || !old_recent->tracker_verified || !old_safe->tracker_verified ||
      !geometry_consistent(old_recent->bbox, old_safe->bbox) ||
      !geometry_consistent(old_recent->bbox, recent) ||
      !geometry_consistent(old_safe->bbox, safe)) return false;
  for (const auto source : {RecoveryCandidateSource::kRecent, RecoveryCandidateSource::kSafe}) {
    const auto& evidence = fresh->from(source);
    if (evidence && (!evidence->tracker_verified ||
        !geometry_consistent(evidence->bbox,
            source == RecoveryCandidateSource::kRecent ? recent : safe))) return false;
  }
  // A restart seeds only the fresh detector. Both current tracker heads and
  // subsequent frames must establish new verification; no old hits survive.
  RecoveryCandidate seed;
  seed.key = key;
  seed.evidence[source_index(RecoveryCandidateSource::kDetector)] = detector;
  entries_.clear();
  entries_.push_back(seed);
  focused_detector_ = key;
  unrepresented_conflict_.reset();
  alias_conflict_only_ = false;
  conflict_trace_.reset();
  triad_candidate_.reset();
  triad_last_frame_.reset();
  triad_streak_ = 0;
  triad_overflow_override_ = false;
  return true;
}

void RecoveryCandidateTable::advance_subtarget_probe(
    RecoveryCandidateKey key, const BBox& bbox,
    std::size_t index, bool final_probe) noexcept {
  const auto entry = std::find_if(entries_.begin(), entries_.end(),
                                  [&](const auto& candidate) { return candidate.key == key; });
  if (!frame_ || entry == entries_.end()) return;
  auto& detector = entry->evidence[source_index(RecoveryCandidateSource::kDetector)];
  if (!detector || !entry->subtarget_carrier) return;
  detector->bbox = bbox;
  entry->subtarget_probes_attempted = index + 1;
  entry->last_subtarget_probe_frame = frame_->frame_id;
  entry->subtarget_probes_exhausted = final_probe;
}

bool RecoveryCandidateTable::conflicted() const noexcept {
  if (unrepresented_conflict_) return true;
  if (!overflow_detectors_.empty() && !triad_overflow_override_) return true;
  if (focused_detector_ && find(*focused_detector_)) {
    return std::any_of(entries_.begin(), entries_.end(),
        [&](const RecoveryCandidate& candidate) {
          return candidate.key != *focused_detector_ &&
                 candidate.hits() == required_hits_;
        });
  }
  return entries_.size() > 1;
}

const char* RecoveryCandidateTable::conflict_cause() const noexcept {
  if (unrepresented_conflict_) return "UNREPRESENTED_MATCH";
  if (!overflow_detectors_.empty() && !triad_overflow_override_)
    return "UNRESOLVED_OVERFLOW";
  if (focused_detector_ && find(*focused_detector_)) {
    return std::any_of(entries_.begin(), entries_.end(),
        [&](const RecoveryCandidate& candidate) {
          return candidate.key != *focused_detector_ &&
                 candidate.hits() == required_hits_;
        }) ? "FOCUSED_RIVAL" : "NONE";
  }
  return entries_.size() > 1 ? "MULTIPLE_CANDIDATES" : "NONE";
}

bool RecoveryCandidateTable::confirmed(RecoveryCandidateKey key) const noexcept {
  const auto* candidate = find(key);
  return !conflicted() && candidate && candidate->hits() == required_hits_ &&
         candidate->verifications[required_hits_ - 1]->frame_id == frame_->frame_id;
}

void RecoveryCandidateTable::record_identity_conflict(
    const char* origin, RecoveryCandidateSource source,
    const RecoveryCandidateEvidence& observation, const RecoveryCandidate* first,
    const RecoveryCandidate* second) noexcept {
  if (frame_ && (!conflict_trace_ || conflict_trace_->frame_id != frame_->frame_id)) {
    RecoveryConflictTrace trace{origin, frame_->frame_id, source, observation};
    if (first) trace.candidates[0] = *first;
    if (second) trace.candidates[1] = *second;
    conflict_trace_ = trace;
  }
  mark_identity_conflict(origin);
}

void RecoveryCandidateTable::mark_identity_conflict(const char* origin) noexcept {
  if (frame_ && (!conflict_trace_ || conflict_trace_->frame_id != frame_->frame_id)) {
    conflict_trace_.emplace();
    conflict_trace_->origin = origin;
    conflict_trace_->frame_id = frame_->frame_id;
  }
  // Conflict is evidence scoped to the current candidate window. It must not
  // permanently poison an otherwise continuous NanoTrack tracklet after a
  // spatially distinct rival expires.
  if (frame_) {
    alias_conflict_only_ = std::strcmp(origin, "MULTIPLE_ASSOCIATIONS") == 0 &&
        (!unrepresented_conflict_ || alias_conflict_only_);
    unrepresented_conflict_ = *frame_;
  }
  triad_candidate_.reset();
  triad_last_frame_.reset();
  triad_streak_ = 0;
  for (auto& candidate : entries_) {
    candidate.verifications = {};
    candidate.detector_supported_hit_frame.reset();
    candidate.supported_detector_tier = 0;
    candidate.supported_detector_bbox.reset();
    candidate.supported_motion_bbox.reset();
    candidate.detector_handoff.reset();
  }
}

std::size_t RecoveryCandidateTable::detector_count() const noexcept {
  return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(),
      [](const auto& candidate) { return candidate.from(RecoveryCandidateSource::kDetector).has_value(); }));
}

}  // namespace nanotrack
