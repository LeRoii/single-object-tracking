#pragma once

#include "long_term_runtime.hpp"

namespace nanotrack_adapter {

// This is DO_TRACK availability, not INIT command acknowledgement.
// Preserve the host contract: TRACKING/SUSPECTED true, SEARCHING false.
// Initialization verification is diagnostic only at this boundary. Neither it
// nor internal control_valid changes the host's lost-target/coasting timer.
inline bool host_tracking_available(const nanotrack::RuntimeFrameResult& result) noexcept {
  return result.output.tracking_phase == nanotrack::TrackingPhase::kTracking ||
         result.output.tracking_phase == nanotrack::TrackingPhase::kSuspected;
}

}  // namespace nanotrack_adapter
