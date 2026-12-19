#include "recovery_candidates.hpp"

#include <iostream>
#include <string>

namespace {
int failures = 0;

void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}
}  // namespace

int main() {
  using namespace nanotrack;
  using Source = RecoveryCandidateSource;
  ControllerConfig config;
  config.detector_max_candidates = 1;
  RecoveryCandidateTable table(config);
  const BBox first{40, 30, 20, 20};
  const BBox moved{42, 30, 20, 20};
  const BBox other{66, 30, 20, 20};
  const BBox third{92, 30, 20, 20};

  {
    auto cfg = config;
    cfg.detector_profile.vocabulary = cfg.detector_vocabulary = DetectorVocabulary::kRoad3;
    cfg.detector_profile.staged = true;
    RecoveryCandidateTable capacity(cfg);
    capacity.expire(1, 0, 1);
    expect(!capacity.observe(Source::kDetector, first, .249F, 0, 2) &&
               !capacity.observe(Source::kDetector, first, .99F, 0, 3),
           "out-of-band detections cannot occupy the recovery table");
    const auto weak = capacity.observe(Source::kDetector, first, .25F, 0, 2, false, .01F);
    const auto strong = capacity.observe(Source::kDetector, other, .60F, 0, 2, false, .15F);
    expect(weak && strong && !capacity.find(*weak) && capacity.select_probe() &&
               capacity.select_probe()->key == strong && capacity.conflicted() &&
               !capacity.confirmed(*strong),
           "at capacity the stronger tier wins while the weak rival still blocks confirmation");

    cfg.detector_max_candidates = 3;
    RecoveryCandidateTable probes(cfg);
    probes.expire(1, 0, 1);
    const auto near = probes.observe(Source::kDetector, first, .25F, 0, 2, false, .01F);
    const auto far = probes.observe(Source::kDetector, other, .60F, 0, 2, false, .15F);
    const auto farther = probes.observe(Source::kDetector, third, .95F, 0, 2, false, .25F);
    expect(near && far && farther && probes.select_probe() && probes.select_probe()->key == far,
           "within the strong tier motion distance still outranks detector score");
    probes.expire(2, 30, 1);
    if (far) probes.defer_unverified_detector(*far);
    expect(probes.select_probe() && probes.select_probe()->key == farther &&
               probes.conflicted() && probes.detector_count() == 3,
           "try remaining strong proposals before weak without dropping the failed rival");
    probes.expire(3, 60, 1);
    if (farther) probes.defer_unverified_detector(*farther);
    expect(probes.select_probe() && probes.select_probe()->key == near &&
               probes.select_probe()->hits() == 0 && probes.conflicted(),
           "the weak floor is inclusive and failure of strong probes does not add hits");
    probes.expire(4, 90, 1);
    expect(!probes.select_probe(), "a fallback cannot extend the detector freshness window");

    const auto preferred = probes.observe(Source::kDetector, first, .75F, 90, 2);
    const auto fallback = probes.observe(Source::kDetector, other, .30F, 90, 2);
    expect(preferred && fallback && probes.focus_detector(*preferred),
           "a motion-dominant strong candidate can start focused");
    probes.expire(5, 120, 1);
    probes.observe(Source::kDetector, moved, .71F, 120, 2);
    if (preferred) probes.defer_unverified_detector(*preferred);
    expect(probes.select_probe() && probes.select_probe()->key == preferred &&
               !probes.conflicted(),
           "failed verification of an old crop cannot demote a newly refreshed detector");
    probes.expire(6, 150, 1);
    if (preferred) probes.defer_unverified_detector(*preferred);
    expect(probes.select_probe() && probes.select_probe()->key == fallback &&
               probes.conflicted(),
           "an actual failed probe releases detector-only focus and restores ambiguity");

    cfg.detector_profile.staged = false;
    RecoveryCandidateTable original(cfg);
    original.expire(1, 0, 1);
    const auto closest = original.observe(Source::kDetector, first, .25F, 0, 2, false, .01F);
    original.observe(Source::kDetector, other, .99F, 0, 2, false, .15F);
    original.expire(2, 30, 1);
    if (closest) original.defer_unverified_detector(*closest);
    expect(original.select_probe() && original.select_probe()->key == closest,
           "unstaged Road3 keeps its original motion-first selection");
  }

  {
    auto cfg = config;
    cfg.detector_confirmation_iou = 0.5F;
    cfg.detector_confirmation_center_distance = 0.20F;
    cfg.detector_confirmation_max_area_log_change = 0.50F;
    cfg.detector_confirmation_max_aspect_log_change = 0.40F;
    RecoveryCandidateTable comparisons(cfg);
    const auto reason = [&](const BBox& candidate) {
      const char* failure = comparisons.geometry_failure(first, candidate);
      return std::string(failure ? failure : "OK");
    };
    expect(reason(moved) == "OK" && reason(other) == "IOU" &&
               reason({45, 30, 20, 20}) == "CENTER" &&
               reason({37, 27, 26, 26}) == "AREA" &&
               reason({37, 32, 26, 16}) == "ASPECT" && reason({}) == "INVALID_BOX",
           "recovery diagnostic identifies the first failed comparison");
  }

  {
    ControllerConfig cfg = config;
    cfg.recovery_confirmation_required = 3;
    RecoveryCandidateTable support(cfg);
    const BBox detector{100,100,60,60};
    const BBox motion{100,100,60,60};
    support.expire(1,0,1);
    const auto key=support.observe(Source::kDetector,detector,.9F);
    support.observe(Source::kRecent,detector,0.F,std::nullopt,std::nullopt,true,0.F,
                    std::nullopt,std::nullopt,motion);
    const auto ref=support.supported_geometry_reference(*key,{120,110,60,60});
    expect(ref && ref->x==120 && ref->y==110 && ref->width==60,
           "support reference stores detector shape and translates only independent motion");
    support.expire(2,30,1);
    support.observe(Source::kRecent,{120,100,60,60},0.F,std::nullopt,std::nullopt,true,0.F,
                    std::nullopt,std::nullopt,motion);
    support.expire(3,60,1);
    support.observe(Source::kRecent,{135,100,60,60},0.F,std::nullopt,std::nullopt,true,0.F,
                    std::nullopt,std::nullopt,motion);
    const auto held=support.supported_geometry_reference(*key,motion);
    expect(held && held->x==100 && !support.temporally_consistent(*held,{135,100,60,60}),
           "unmatched tracker drift cannot drag or renew actual detector support geometry");
    support.mark_identity_conflict();
    expect(!support.supported_geometry_reference(*key,motion),
           "conflict clears the geometry bound to discarded support hits");
  }

  // Recorded raw observations: a larger fresh detection splits from the
  // old tracker history, then both current heads agree with that detection.
  for (int scenario = 0; scenario < 12; ++scenario) {
    ControllerConfig cfg = config;
    cfg.detector_max_candidates = 3;
    cfg.recovery_confirmation_required = 3;
    cfg.detector_confirmation_iou = .5F;
    cfg.detector_confirmation_center_distance = .35F;
    cfg.detector_confirmation_max_area_log_change = .5F;
    cfg.detector_confirmation_max_aspect_log_change = .4F;
    cfg.detector_stale_ms = 150;
    RecoveryCandidateTable aliases(cfg);
    const BBox old_detector{969.613403F,732.647095F,31.205383F,29.188293F};
    const BBox r226{969.694458F,727.207886F,32.371277F,29.613525F};
    const BBox s226{970.021973F,728.747803F,32.620728F,30.411377F};
    const BBox r227{969.203308F,726.863770F,32.991821F,30.791016F};
    const BBox s227{969.552612F,728.725708F,33.189758F,31.648682F};
    const BBox r228{968.229980F,726.029358F,32.677246F,31.930847F};
    const BBox s228{968.447510F,727.090393F,32.941223F,32.574585F};
    const BBox detector{966.519409F,723.125549F,40.062012F,43.151733F};
    const BBox r229{964.485107F,723.034668F,38.587280F,42.374390F};
    const BBox s229{965.074707F,723.799194F,39.229492F,43.250122F};
    aliases.expire(225, 7500, 1);
    const auto old = aliases.observe(Source::kDetector, old_detector, .8F, 7433, 2);
    expect(old && aliases.focus_detector(*old), "alias fixture focuses old detection");
    if (scenario == 10) {
      aliases.observe(Source::kRecent,old_detector);
      aliases.observe(Source::kSafe,old_detector);
    }
    aliases.expire(226, 7533, 1);
    aliases.observe(Source::kRecent, r226);
    aliases.observe(Source::kSafe, s226);
    aliases.expire(227, 7567, 1);
    aliases.observe(Source::kRecent, r227);
    aliases.observe(Source::kSafe, s227, 0.F, std::nullopt, std::nullopt, scenario != 3);
    aliases.expire(228, 7600, 1);
    if (scenario == 10) {
      aliases.observe(Source::kRecent,r227);
      aliases.observe(Source::kSafe,s227);
    }
    const auto fresh = aliases.observe(Source::kDetector, detector, .8F, 7500, 2,
                                       true, 0.F, scenario == 4 ? std::optional<BBox>(detector) : std::nullopt);
    expect(fresh && fresh != old, "new shape gets a distinct detector key");
    if (scenario == 10) {
      expect(aliases.find(*old)->hits() == 3 &&
             !aliases.restart_aliased_triad(*fresh,r229,s229),
             "a fully confirmed historical rival cannot be discarded as an alias");
      continue;
    }
    if (scenario == 9) {
      expect(!aliases.conflict_trace(), "preventive alias fixture has no past conflict");
      expect(aliases.restart_aliased_triad(*fresh,r229,s229) &&
             aliases.size() == 1 && !aliases.find(*old) && aliases.find(*fresh)->hits() == 0,
             "current raw triad retires duplicate before detector expiry without old hit credit");
      continue;
    }
    aliases.observe(Source::kRecent, r228);
    aliases.observe(Source::kSafe, s228);
    expect(aliases.conflicted() && aliases.conflict_trace() &&
           std::string(aliases.conflict_trace()->origin) == "MULTIPLE_ASSOCIATIONS",
           "recorded raw geometry reproduces association conflict");
    if (scenario == 8) aliases.mark_identity_conflict("PROBE_DISAGREEMENT");
    aliases.expire(229, 7633, 1);
    if (scenario == 2) aliases.mark_identity_conflict("PROBE_DISAGREEMENT");
    if (scenario == 11) aliases.mark_identity_conflict("FOCUSED_RIVAL");
    if (scenario == 5) aliases.observe(Source::kDetector, {100,100,40,40}, .8F);
    if (scenario == 6) aliases.expire(231, 7700, 1);
    if (scenario == 7) aliases.observe(Source::kDetector, old_detector, .9F);
    const bool restarted = aliases.restart_aliased_triad(*fresh, r229,
        scenario == 1 ? BBox{1100,700,40,43} : s229);
    expect(restarted == (scenario == 0), "only current paired unique alias may restart");
    if (!restarted) continue;
    expect(aliases.size() == 1 && !aliases.find(*old) && !aliases.conflicted() &&
           aliases.find(*fresh)->hits() == 0 && !aliases.confirmed(*fresh) &&
           !aliases.triad_confirmed(*fresh), "alias retirement discards all old confirmation credit");
    const auto triad = aliases.focus_triad(r229,s229);
    aliases.observe(Source::kRecent,r229,0.F,std::nullopt,std::nullopt,true,0.F,std::nullopt,triad);
    aliases.observe(Source::kSafe,s229,0.F,std::nullopt,std::nullopt,true,0.F,std::nullopt,triad);
    aliases.observe_triad(*fresh);
    expect(aliases.find(*fresh)->hits() == 1 && !aliases.confirmed(*fresh) &&
           !aliases.triad_confirmed(*fresh), "two same-frame heads still count as one fresh hit");
    for (unsigned frame : {230U,231U}) {
      aliases.expire(frame, 7633+(frame-229)*33, 1);
      aliases.observe(Source::kRecent,r229);
      aliases.observe(Source::kSafe,s229);
      expect(aliases.confirmed(*fresh) == (frame == 231),
             "restart still requires subsequent ordinary confirmation frames");
    }
  }

  {
    RecoveryCandidateTable paired(config);
    paired.expire(1, 40, 1);
    const auto k = paired.observe(Source::kRecent, first);
    expect(!paired.tracker_agreement(first), "one template cannot propose off-motion detection");
    paired.observe(Source::kSafe, moved);
    expect(paired.tracker_agreement(first) == k, "matching fresh heads propose a detection");
    expect(!paired.tracker_agreement(other), "unrelated detection has no tracker support");
    expect(!paired.confirmed(*k), "admission proposal is not confirmation");
    paired.expire(2, 80, 1);
    expect(paired.tracker_agreement(first) == k, "previous-frame pair supports async detection");
    paired.expire(3, 120, 1);
    expect(!paired.tracker_agreement(first), "two-frame-old pair cannot expand motion gate");
  }
  {
    RecoveryCandidateTable seeded(config);
    seeded.expire(1, 40, 1);
    seeded.observe(Source::kDetector, first, .9F);
    seeded.observe(Source::kRecent, first);
    seeded.observe(Source::kSafe, first);
    expect(!seeded.tracker_agreement(first), "detector seed cannot justify its own admission");
  }
  {
    RecoveryCandidateTable disagreement(config);
    disagreement.expire(1, 40, 1);
    disagreement.observe(Source::kRecent, first);
    disagreement.observe(Source::kSafe, other);
    expect(!disagreement.tracker_agreement(first), "head disagreement cannot propose admission");
    disagreement.mark_identity_conflict();
    expect(!disagreement.tracker_agreement(first), "identity conflict cannot propose admission");
  }

  {
    ControllerConfig paired_config = config;
    paired_config.recovery_confirmation_required = 3;
    RecoveryCandidateTable paired(paired_config);
    const BBox previous{115, 100, 40, 40};
    const BBox drifting_safe{125, 100, 40, 40};
    const BBox detected{100, 100, 50, 50};
    paired.expire(1, 40, 1);
    const auto original = paired.observe(Source::kRecent, previous);
    paired.observe(Source::kSafe, previous);
    paired.expire(2, 80, 1);
    expect(paired.observe(Source::kSafe, drifting_safe) == original,
           "one head can move farther during a missing Recent observation");
    paired.expire(3, 120, 1);
    const auto detection = paired.observe(Source::kDetector, detected, .9F);
    expect(detection == original && paired.focus_detector(*detection),
           "a fresh detector associates with the more recent matching head");
    for (unsigned frame : {3U, 4U}) {
      paired.expire(frame, frame * 40, 1);
      const auto triad = paired.focus_triad(detected, detected);
      expect(triad == detection, "current heads uniquely agree on the detector");
      const auto recent = paired.observe(Source::kRecent, detected, 0.F,
          std::nullopt, std::nullopt, true, 0.F, std::nullopt, triad);
      const auto safe = paired.observe(Source::kSafe, detected, 0.F,
          std::nullopt, std::nullopt, true, 0.F, std::nullopt, triad);
      expect(recent == detection && safe == detection && paired.size() == 1,
             "current unique agreement reunites a historically displaced head");
      if (triad && recent == triad && safe == triad) paired.observe_triad(*triad);
      expect(paired.triad_rejoined_sources() == (frame == 3 ? 2U : 0U),
             "diagnostic marks the displaced Safe source only on its rejoin frame");
      expect(paired.find(*detection)->hits() == frame - 2,
             "the old displaced hit is discarded and two heads count once per frame");
      expect(paired.triad_confirmed(*detection) == (frame == 4),
             "reunited heads still require two fresh jointly verified frames");
    }
    paired.expire(5, 200, 1);
    expect(!paired.focus_triad(detected, {170, 100, 50, 50}),
           "current head disagreement cannot use the historical-head override");
  }

  {
    ControllerConfig cfg = config;
    cfg.recovery_confirmation_required = 3;
    RecoveryCandidateTable rival(cfg);
    rival.expire(1, 40, 1);
    const auto focus = rival.observe(Source::kDetector, first, .9F);
    expect(focus && rival.focus_detector(*focus), "rival trace fixture focuses a detector");
    for (std::uint64_t f = 1; f <= 3; ++f) {
      rival.expire(f, f * 40, 1);
      rival.observe(Source::kRecent, other);
    }
    const auto& trace = rival.conflict_trace();
    expect(trace && std::string(trace->origin) == "FOCUSED_RIVAL" &&
               trace->frame_id == 3 && trace->source == Source::kRecent &&
               trace->candidates[0] && trace->candidates[0]->key == focus &&
               trace->candidates[1] && trace->candidates[1]->hits() == 3,
           "focused rival is distinguished with its pre-reset verification count");
    rival.clear();
    expect(!rival.conflict_trace(), "clear removes old conflict snapshots");
    rival.expire(4, 160, 2);
    rival.mark_identity_conflict("PROBE_DISAGREEMENT");
    expect(rival.conflict_trace() &&
               std::string(rival.conflict_trace()->origin) == "PROBE_DISAGREEMENT" &&
               !rival.conflict_trace()->observation,
           "external probe disagreement does not fabricate candidate association evidence");
  }

  // A detector corroborating the sole continuous paired tracklet must not
  // discard its live visual history, but cannot itself authorize recovery.
  for (bool use_triad : {false, true}) {
    for (int scenario = 0; scenario < 7; ++scenario) {
      ControllerConfig cfg = config;
      cfg.recovery_confirmation_required = 3;
      cfg.detector_max_candidates = 3;
      RecoveryCandidateTable paired(cfg);
      std::optional<RecoveryCandidateKey> key;
      for (std::uint64_t frame = 1; frame <= 2; ++frame) {
        paired.expire(frame, frame * 40, 1);
        key = paired.observe(Source::kRecent, first);
        if (scenario != 1) paired.observe(Source::kSafe, first, 0.F,
            std::nullopt, std::nullopt, scenario != 3);
      }
      const auto frame = scenario == 2 ? 4U : 3U;
      paired.expire(frame, frame * 40, 1);
      const BBox detection_box = scenario == 5 ? other : first;
      const auto detected = paired.observe(Source::kDetector, detection_box, .9F,
          std::nullopt, 2, false, 0.F,
          scenario == 6 ? std::optional<BBox>{first} : std::nullopt);
      if (scenario == 4) paired.observe(Source::kDetector, other, .8F);
      expect(detected.has_value(), "focus fixture retains detector proposal");
      if (!detected) continue;
      const bool focused = use_triad ?
          paired.focus_triad(detection_box, detection_box).has_value() :
          paired.focus_detector(*detected);
      expect(focused, "focus fixture selects its geometric proposal");
      expect(paired.find(*detected)->hits() == (scenario == 0 ? 2U : 0U),
          "only a unique consecutive verified pair survives first detector focus");
      expect(!paired.confirmed(*detected) &&
                 !paired.find(*detected)->has_detector_supported_hit(),
          "detector focus alone cannot create a fresh hit or detector support");
      if (scenario == 0) {
        paired.observe(Source::kRecent, moved);
        paired.observe(Source::kSafe, moved);
        expect(paired.confirmed(*detected) && paired.find(*detected)->hits() == 3 &&
                   paired.find(*detected)->has_detector_supported_hit(),
            "current NanoTrack verification completes retained history exactly once");
      }
    }
  }

  table.expire(1, 40, 1);
  const auto key = table.observe(Source::kRecent, first);
  expect(key.has_value(), "reliable recent seeds a candidate");
  expect(table.observe(Source::kSafe, moved) == key && table.size() == 1,
         "safe agreement merges into the same recent identity");
  expect(!table.confirmed(*key), "two sources on one frame count as one hit");
  table.expire(2, 80, 1);
  table.expire(3, 120, 1);
  expect(table.observe(Source::kRecent, moved) == key && table.confirmed(*key),
         "a stable candidate confirms on the third frame with one miss");

  table.expire(4, 160, 1);
  table.expire(5, 200, 1);
  table.expire(6, 240, 1);
  expect(table.size() == 0, "unrefreshed candidates age out in three frames");
  table.expire(7, 280, 1);
  const auto detector = table.observe(Source::kDetector, other, 0.90F);
  const auto overflow = table.observe(Source::kDetector, third, 0.99F);
  expect(detector && overflow && !table.find(*detector) && table.size() == 1 &&
             table.conflicted() && table.select_probe()->key == *overflow,
         "detector overflow keeps the preferred detector and remembers ambiguity");
  const auto recent = table.observe(Source::kRecent, first);
  table.observe(Source::kSafe, other);
  expect(table.size() == 3 && table.conflicted() &&
             table.select_probe()->key == *recent,
         "three disjoint sources are ambiguous and recent outranks detector confidence");
  table.expire(8, 320, 1);
  expect(table.observe(Source::kRecent, moved) == recent && !table.confirmed(*recent),
         "competing identity evidence prevents temporal acceptance");

  table.expire(9, 360, 1);
  table.observe(Source::kRecent, moved);
  table.expire(10, 400, 1);
  expect(table.observe(Source::kRecent, first) == recent && table.size() == 1 &&
             !table.conflicted() && !table.confirmed(*recent) &&
             table.find(*recent)->hits() == 1,
         "rival expiry starts a fresh confirmation window for the surviving candidate");
  table.expire(11, 440, 2);
  expect(table.size() == 0 && !table.conflicted() && !table.find(*recent),
         "generation changes discard all candidates and overflow ambiguity");
  const auto seeded = table.observe(Source::kDetector, first, 0.90F);
  table.expire(12, 480, 2);
  expect(table.observe(Source::kDetector, moved, 0.92F) == seeded &&
             !table.confirmed(*seeded),
         "detector refresh preserves the key and supplies no verification hit");
  expect(table.observe(Source::kRecent, moved) == seeded && !table.confirmed(*seeded),
         "detector identity can collect a NanoTrack verification hit");
  table.expire(13, 520, 2);
  expect(table.observe(Source::kRecent, first) == seeded && table.confirmed(*seeded),
         "the same detector-seeded key confirms after a second NanoTrack frame");

  table.clear();
  expect(table.size() == 0 && !table.find(*seeded) && !table.select_probe(),
         "reset and exception cleanup discard candidate evidence");
  table.expire(14, 560, 2);
  const auto after_reset = table.observe(Source::kRecent, first);
  expect(after_reset && after_reset != seeded && !table.confirmed(*after_reset),
         "cleanup cannot replay a prior key or hit");
  table.expire(15, 560 + config.motion_max_dt_ms + 1, 2);
  expect(!table.find(*after_reset), "a time gap invalidates the prior track");
  table.observe(Source::kRecent, first);
  table.expire(18, 800, 2);
  expect(table.size() == 0, "a gap longer than the frame window clears tracks");
  table.observe(Source::kRecent, first);
  table.expire(17, 840, 2);
  expect(table.size() == 0, "a stale frame clears candidate state");

  table.expire(19, 880, 3);
  const auto nearer = table.observe(Source::kDetector, first, 0.75F, std::nullopt,
                                    0, false, 0.02F);
  const auto farther = table.observe(Source::kDetector, other, 0.99F, std::nullopt,
                                     0, false, 0.12F);
  expect(nearer && !farther && table.select_probe()->key == *nearer &&
             table.conflicted() && !table.confirmed(*nearer),
         "motion proximity can order detector probes without resolving identity");

  {
  ControllerConfig focus_config = config;
  focus_config.detector_max_candidates = 3;
  RecoveryCandidateTable table(focus_config);
  table.expire(20, 920, 3);
  const auto focused = table.observe(Source::kDetector, first, 0.80F,
                                     std::nullopt, 0, false, 0.002F);
  const auto distant = table.observe(Source::kDetector, other, 0.95F,
                                     std::nullopt, 0, false, 0.030F);
  const auto older_recent = table.observe(Source::kRecent, third, 0.90F,
                                          std::nullopt, std::nullopt, true, 0.012F);
  expect(focused && distant && older_recent && table.focus_detector(*focused) &&
             table.select_probe()->key == *focused && !table.conflicted(),
         "a dominant nearby detector is probed before single-hit recent and distant cars");
  table.expire(21, 960, 3);
  table.observe(Source::kRecent, first, 0.90F, std::nullopt,
                std::nullopt, true, 0.002F);
  table.observe(Source::kRecent, third, 0.90F, std::nullopt,
                std::nullopt, true, 0.012F);
  expect(!table.confirmed(*focused) && !table.conflicted(),
         "one NanoTrack hit on the focused candidate does not authorize recovery");
  table.expire(22, 1000, 3);
  table.observe(Source::kRecent, moved, 0.90F, std::nullopt,
                std::nullopt, true, 0.003F);
  expect(table.confirmed(*focused),
         "two consistent focused hits confirm despite one-hit distant alternatives");

  table.clear();
  table.expire(23, 1040, 4);
  const auto disputed = table.observe(Source::kDetector, first, 0.90F,
                                      std::nullopt, 0, false, 0.002F);
  table.observe(Source::kDetector, other, 0.90F,
                std::nullopt, 0, false, 0.030F);
  expect(disputed && table.focus_detector(*disputed),
         "focus starts a fresh detector verification episode");
  for (std::uint64_t frame = 24; frame <= 25; ++frame) {
    table.expire(frame, 1040 + static_cast<std::int64_t>(frame - 23) * 40, 4);
    table.observe(Source::kRecent, first, 0.90F, std::nullopt,
                  std::nullopt, true, 0.002F);
    table.observe(Source::kSafe, other, 0.90F, std::nullopt,
                  std::nullopt, true, 0.030F);
  }
  expect(table.conflicted() && !table.confirmed(*disputed),
         "two tracker-verified identities still block a focused recovery");
  }

  {
  ControllerConfig supported_config = config;
  supported_config.recovery_conflict_requires_detector = true;
  RecoveryCandidateTable supported(supported_config);
  supported.expire(30, 1200, 5);
  const auto candidate = supported.observe(Source::kDetector, first, 0.90F,
                                            1200, 2, false);
  for (std::uint64_t frame = 31; frame <= 32; ++frame) {
    supported.expire(frame, 1200 + static_cast<std::int64_t>(frame - 30) * 40, 5);
  }
  expect(candidate && supported.observe(Source::kRecent, first, 0.90F,
                                         std::nullopt, std::nullopt, false) == candidate,
         "matching unverified tracker evidence associates the detector candidate");
  supported.expire(33, 1320, 5);
  expect(supported.find(*candidate) &&
             !supported.find(*candidate)->from(Source::kDetector) &&
             supported.find(*candidate)->detector_handoff,
         "detector-only rivals expire while the matched candidate keeps a fresh handoff");
  expect(supported.observe(Source::kRecent, first) == candidate &&
             supported.find(*candidate)->has_detector_supported_hit(),
         "first NanoTrack hit binds the still-fresh detector to this identity");
  supported.expire(34, 1360, 5);
  expect(!supported.find(*candidate)->detector_handoff &&
             supported.find(*candidate)->has_detector_supported_hit(),
         "detector expiry between two tracker hits preserves only the bound hit");
  expect(supported.observe(Source::kRecent, moved) == candidate &&
             supported.confirmed(*candidate) &&
             supported.find(*candidate)->has_detector_supported_hit(),
         "second NanoTrack hit confirms the supported identity after detector expiry");
  supported.mark_identity_conflict();
  expect(!supported.find(*candidate)->has_detector_supported_hit(),
         "a later identity conflict clears the detector binding and hits");

  supported.clear();
  supported.expire(40, 1600, 6);
  const auto stale = supported.observe(Source::kDetector, first, 0.90F,
                                       1440, 2, false);
  expect(!stale && supported.size() == 0,
         "detector older than the time limit cannot seed a supported hit");
  }
  {
    ControllerConfig binding_config = config;
    binding_config.recovery_confirmation_required = 3;
    binding_config.recovery_conflict_requires_detector = true;
    RecoveryCandidateTable binding(binding_config);
    const BBox detection{100, 100, 60, 60};
    binding.expire(1, 0, 1);
    const auto key = binding.observe(Source::kDetector, detection, .9F);
    for (std::uint64_t frame = 1; frame <= 5; ++frame) {
      binding.expire(frame, (frame - 1) * 30, 1);
      const float offset = frame == 1 ? 0.F : frame == 2 ? 20.F :
                           frame == 3 ? 35.F : 50.F;
      const BBox drifting{100 + offset, 100, 60, 60};
      expect(binding.observe(Source::kRecent, drifting) == key,
             "small consecutive drift remains the same tracker candidate");
      expect(binding.observe(Source::kSafe, drifting) == key,
             "both heads can share the drifting candidate");
      if (frame >= 3) {
        expect(!binding.geometry_consistent(detection, drifting),
               "current tracker position no longer agrees with the detector");
        expect(binding.find(*key)->detector_supported_hit_frame == 2,
               "unmatched live or handed-off detector cannot renew a support stamp");
        expect(binding.find(*key)->has_detector_supported_hit() == (frame < 5),
               "only the original matching hit survives its own bounded window");
      }
    }
    binding.expire(6, 150, 1);
    const BBox refreshed{150, 100, 60, 60};
    expect(binding.observe(Source::kDetector, refreshed, .9F) == key,
           "a new matching detector can refresh the same candidate");
    binding.observe(Source::kRecent, refreshed);
    expect(binding.find(*key)->detector_supported_hit_frame == 6 &&
               binding.find(*key)->has_detector_supported_hit(),
           "new genuine geometry agreement establishes a new supported hit");

    // The handoff may precede the first reliable head. Retaining its geometry
    // must prevent a gradually displaced unverified track from borrowing it.
    RecoveryCandidateTable unverified(binding_config);
    unverified.expire(1, 0, 1);
    const auto seed = unverified.observe(Source::kDetector, detection, .9F);
    for (std::uint64_t frame = 1; frame <= 4; ++frame) {
      unverified.expire(frame, (frame - 1) * 30, 1);
      const BBox moving{100 + (frame - 1) * 15.F, 100, 60, 60};
      expect(unverified.observe(Source::kRecent, moving, 0.F,
                 std::nullopt, std::nullopt, frame == 4) == seed,
             "unverified track retains its candidate through detector handoff");
    }
    expect(unverified.find(*seed)->hits() == 1 &&
               !unverified.find(*seed)->has_detector_supported_hit(),
           "first reliable head far from handed-off detection is not detector-supported");
  }
  {
  ControllerConfig three_hit_config = config;
  three_hit_config.recovery_confirmation_required = 3;
  RecoveryCandidateTable three_hit(three_hit_config);
  for (std::uint64_t frame = 1; frame <= 3; ++frame) {
    three_hit.expire(frame, static_cast<std::int64_t>(frame * 40), 7);
    const auto candidate = three_hit.observe(Source::kRecent, first);
    expect(candidate && three_hit.find(*candidate)->hits() == frame &&
               three_hit.confirmed(*candidate) == (frame == 3),
           "three-hit profile confirms only after three tracker observations");
  }
  }
  {
  ControllerConfig triad_config = config;
  triad_config.detector_max_candidates = 3;
  triad_config.recovery_confirmation_required = 3;
  RecoveryCandidateTable triad(triad_config);
  triad.expire(50, 2000, 8);
  const auto target = triad.observe(Source::kDetector, first, 0.70F, 2000, 2,
                                    false, 0.015F);
  triad.observe(Source::kDetector, other, 0.90F, 2000, 2, false, 0.033F);
  triad.observe(Source::kDetector, third, 0.92F, 2000, 2, false, 0.052F);
  expect(target && triad.conflicted() &&
             triad.unique_detector_agreement(first, moved) == target,
         "two tracker templates uniquely identify one of three detector cars");
  expect(triad.focus_detector(*target), "unique triad can focus its detector");
  for (std::uint64_t frame = 51; frame <= 52; ++frame) {
    triad.expire(frame, 2000 + static_cast<std::int64_t>(frame - 50) * 33, 8);
    const auto match = triad.unique_detector_agreement(first, moved);
    expect(match == target, "same detector remains the unique triad match");
    expect(triad.observe(Source::kRecent, first) == target &&
               triad.observe(Source::kSafe, moved) == target,
           "both tracker heads attach to the same detector identity");
    triad.observe_triad(*target);
    expect(triad.triad_confirmed(*target) == (frame == 52),
           "triad confirms after two fresh frames, without weakening the ordinary three-hit gate");
  }
  triad.clear();
  triad.expire(60, 2400, 9);
  const BBox shared{44, 30, 20, 20};
  const BBox rival{48, 30, 20, 20};
  triad.observe(Source::kDetector, first, 0.80F, 2400, 2, false);
  triad.observe(Source::kDetector, rival, 0.85F, 2400, 2, false);
  expect(!triad.unique_detector_agreement(shared, moved),
         "overlapping rival detectors cannot be resolved by the same tracker pair");
  }
  {
  ControllerConfig duplicate_config = config;
  duplicate_config.detector_max_candidates = 3;
  duplicate_config.recovery_confirmation_required = 3;
  RecoveryCandidateTable duplicate(duplicate_config);
  const BBox detector_box{40, 30, 20, 20};
  const BBox tracker_only_box{52, 30, 20, 20};
  const BBox shared_tracker_box{46, 30, 20, 20};
  duplicate.expire(90, 3600, 12);
  const auto target = duplicate.observe(Source::kDetector, detector_box,
                                        0.85F, 3600, 2, false);
  const auto duplicate_key = duplicate.observe(Source::kRecent, tracker_only_box);
  expect(target && duplicate_key && target != duplicate_key &&
             duplicate.size() == 2,
         "a tracker-only hypothesis can coexist with a distinct detector key");
  RecoveryCandidateTable ordinary_ambiguity(duplicate_config);
  ordinary_ambiguity.expire(90, 3600, 12);
  ordinary_ambiguity.observe(Source::kDetector, detector_box,
                             0.85F, 3600, 2, false);
  ordinary_ambiguity.observe(Source::kRecent, tracker_only_box);
  expect(!ordinary_ambiguity.observe(Source::kSafe, shared_tracker_box) &&
             ordinary_ambiguity.conflicted() &&
             std::string(ordinary_ambiguity.conflict_cause()) == "UNREPRESENTED_MATCH",
         "ordinary association must inspect the second matching identity");
  const auto trace = ordinary_ambiguity.conflict_trace();
  expect(trace && std::string(trace->origin) == "MULTIPLE_ASSOCIATIONS" &&
             trace->frame_id == 90 && trace->source == Source::kSafe &&
             trace->observation && trace->observation->bbox.x == shared_tracker_box.x &&
             trace->candidates[0] && trace->candidates[1] &&
             trace->candidates[1]->hits() == 0 &&
             trace->candidates[1]->from(Source::kRecent)->bbox.x == tracker_only_box.x,
         "conflict snapshot captures the input and both matches before hit reset");
  if (trace && trace->candidates[1]) {
    expect(ordinary_ambiguity.find(trace->candidates[1]->key)->hits() == 0,
           "diagnostic snapshot does not prevent ordinary conflict reset");
  }
  ordinary_ambiguity.mark_identity_conflict("PROBE_DISAGREEMENT");
  expect(ordinary_ambiguity.conflict_trace() &&
             std::string(ordinary_ambiguity.conflict_trace()->origin) == "MULTIPLE_ASSOCIATIONS",
         "later resets preserve the first destructive conflict of the frame");
  ordinary_ambiguity.expire(93, 3699, 12);
  expect(!ordinary_ambiguity.conflict_trace(),
         "expired conflict evidence cannot leave a misleading diagnostic");

  for (std::uint64_t frame = 91; frame <= 92; ++frame) {
    duplicate.expire(frame, 3600 + static_cast<std::int64_t>(frame - 90) * 33, 12);
    expect(duplicate.focus_triad(shared_tracker_box, shared_tracker_box) == target,
           "both tracker heads uniquely focus the one detector key");
    const auto observe_triad = [&](Source source) {
      return duplicate.observe(source, shared_tracker_box, 0.0F,
          std::nullopt, std::nullopt, true, 0.0F, std::nullopt, target);
    };
    expect(observe_triad(Source::kRecent) == target &&
               observe_triad(Source::kSafe) == target && !duplicate.conflicted(),
           "a duplicate tracker-only key cannot veto a unique current-frame triad");
    duplicate.observe_triad(*target);
  }
  expect(duplicate.triad_confirmed(*target),
         "two fresh triads still authorize the ordinary confirmed recovery");

  RecoveryCandidateTable rival_detector(duplicate_config);
  rival_detector.expire(90, 3600, 12);
  rival_detector.observe(Source::kDetector, detector_box, 0.85F, 3600, 2, false);
  rival_detector.observe(Source::kDetector, tracker_only_box, 0.86F,
                         3600, 2, false);
  expect(!rival_detector.focus_triad(shared_tracker_box, shared_tracker_box),
         "two detector identities matching the tracker pair remain ambiguous");
  }
  {
  ControllerConfig overflow_config = config;
  overflow_config.recovery_confirmation_required = 3;
  RecoveryCandidateTable overflow(overflow_config);
  overflow.expire(70, 2800, 10);
  const auto target = overflow.observe(Source::kDetector, first, 0.70F,
                                        2800, 2, false, 0.015F);
  overflow.observe(Source::kDetector, third, 0.95F,
                   2800, 2, false, 0.052F);
  expect(target && overflow.conflicted() &&
             overflow.focus_triad(first, moved) == target,
         "distant detector overflow remains ambiguous until both trackers identify the retained car");
  for (std::uint64_t frame = 71; frame <= 72; ++frame) {
    overflow.expire(frame, 2800 + static_cast<std::int64_t>(frame - 70) * 33, 10);
    if (frame == 72) {
      overflow.observe(Source::kDetector, third, 0.95F, 2800 + 66, 2, false);
    }
    expect(overflow.focus_triad(first, moved) == target,
           "fresh triad evidence rechecks detector overflow without clearing a verified hit");
    overflow.observe(Source::kRecent, first);
    overflow.observe(Source::kSafe, moved);
    overflow.observe_triad(*target);
    expect(overflow.triad_confirmed(*target) == (frame == 72),
           "two detector-supported tracker frames resolve only distant overflow");
  }
  overflow.clear();
  overflow.expire(80, 3200, 11);
  const BBox shared{44, 30, 20, 20};
  const BBox rival{48, 30, 20, 20};
  overflow.observe(Source::kDetector, first, 0.70F, 3200, 2, false, 0.015F);
  overflow.observe(Source::kDetector, rival, 0.95F, 3200, 2, false, 0.052F);
  expect(!overflow.focus_triad(shared, moved) && overflow.conflicted(),
         "an overflow detector overlapping either tracker still vetoes identity");
  }
  // Pairwise-safe size changes must not accumulate across a confirmation
  // window into a substantially different object extent.
  for (int scenario = 0; scenario < 5; ++scenario) {
    ControllerConfig window_config = config;
    window_config.recovery_confirmation_required = 3;
    RecoveryCandidateTable window(window_config);
    std::optional<RecoveryCandidateKey> key;
    BBox last{};
    for (std::uint64_t frame = 1; frame <= 3; ++frame) {
      float width = 50.0F + 10.0F * static_cast<float>(frame - 1);
      float height = width;
      if (scenario == 1) width = height = 80.0F - 10.0F * frame;
      if (scenario == 2) {
        width = frame == 1 ? 50.0F : frame == 2 ? 60.0F : 72.0F;
        height = 2500.0F / width;
      }
      if (scenario == 3) width = height = 50.0F + 5.0F * (frame - 1);
      if (scenario == 4) width = height = 50.0F;
      last = {125.0F - width * .5F + (scenario == 4 ? 14.0F * (frame - 1) : 0.0F),
              125.0F - height * .5F, width, height};
      window.expire(frame, frame * 33, 1);
      if (frame == 1) key = window.observe(Source::kDetector, last, .9F);
      expect(window.observe(Source::kRecent, last) == key,
             "pairwise size and position changes retain candidate identity");
      window.observe(Source::kSafe, last);
      if (frame < 3) expect(window.find(*key)->hits() == frame,
                           "the two heads count once per frame");
    }
    if (scenario < 3) {
      expect(!window.confirmed(*key) && window.find(*key)->hits() == 1 &&
                 window.shape_window_reset(),
             "cumulative expansion, collapse, or aspect drift restarts confirmation");
      expect(!window.find(*key)->has_detector_supported_hit(),
             "a restarted shape window cannot inherit an earlier detector support stamp");
      for (std::uint64_t frame : {4U, 5U}) {
        window.expire(frame, frame * 33, 1);
        if (frame == 4) expect(window.observe(Source::kDetector, last, .9F) == key,
                              "new matching detector evidence supports the settled extent");
        window.observe(Source::kRecent, last);
        window.observe(Source::kSafe, last);
        expect(window.confirmed(*key) == (frame == 5) && !window.shape_window_reset(),
               "a stable new extent confirms using three fresh frame hits");
      }
    } else {
      expect(window.confirmed(*key) && !window.shape_window_reset(),
             "modest total growth and continuous translation still confirm promptly");
    }
  }
  {
    ControllerConfig two_config = config;
    two_config.recovery_confirmation_required = 2;
    RecoveryCandidateTable two(two_config);
    std::optional<RecoveryCandidateKey> key;
    for (std::uint64_t frame = 1; frame <= 3; ++frame) {
      const float size = 40.0F + 10.0F * frame;
      const BBox box{125-size/2, 125-size/2, size, size};
      two.expire(frame, frame*33, 1);
      const auto observed = two.observe(Source::kRecent, box);
      if (!key) key = observed;
      expect(observed == key && two.confirmed(*key) == (frame >= 2),
             "a two-hit window compares only the retained pair, not the expired first hit");
    }
  }
  return failures == 0 ? 0 : 1;
}
