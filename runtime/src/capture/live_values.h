#pragma once

#include "state/expression_state.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <mutex>

namespace babble::capture {

// Reads the current eye values for the capture app's "live" request, so that it can check that the wearer does what
// a step asks before it counts. It only reads the expression state: no settings, no recording, no pipeline effect.
// "left" and "right" follow the Left and Right output signals, which are the wearer's eyes unless babble_swap is set.
class LiveValues {
public:
    static constexpr uint64_t kStaleNs = 500'000'000;   // Older values are reported as null.

    explicit LiveValues(const ExpressionState &state) : state_(state) {}

    // {"t_ns", "age_ms" (of the newest eye value, or null), "left": {...}, "right": {...}}, each eye with lid,
    // lid_raw, widen, squint, pupil_mm (shown), pupil_live (true, false or null), pupil_raw_mm (the eye kit's value
    // before the guard), squint_own (this eye's squint before combine_squint), gaze_yaw_deg and gaze_pitch_deg.
    // The raw pupil and own squint are for recordings only: they are never sent to VRChat.
    nlohmann::json read(uint64_t now_ns);

private:
    static constexpr size_t kPerEye = 10;
    void resolve();
    const ExpressionState &state_;
    std::mutex mutex_;
    size_t resolved_count_ = 0;   // The signal count when the ids were looked up; new signals trigger a new lookup.
    std::array<SignalId, 2 * kPerEye> ids_{};
    std::array<bool, 2 * kPerEye> have_{};
};

}
