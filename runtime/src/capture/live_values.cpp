#include "capture/live_values.h"

#include <string>

namespace babble::capture {

using json = nlohmann::json;

namespace {

// The keys of one eye in the reply, and the signal name pattern of each ("{}" is Left or Right).
// The gaze keys come last: they don't count for the age of the eye values.
constexpr const char *kKeys[] = {"lid",          "lid_raw",    "widen",        "squint",         "pupil_mm",
                                 "pupil_live",   "pupil_raw_mm", "squint_own", "gaze_yaw_deg",   "gaze_pitch_deg"};
constexpr const char *kNames[] = {"{}EyeLid",         "_{}EyeLidRaw",     "{}EyeWiden",       "{}EyeSquint",
                                  "_{}EyePupilMm",    "_{}EyePupilLive",  "_{}EyePupilRawMm", "_{}EyeSquintOwn",
                                  "_{}EyeYawRawDeg",  "_{}EyePitchRawDeg"};
constexpr size_t kEyeKeys = 8;

std::string signal_name(const char *pattern, const char *side) {
    std::string s = pattern;
    s.replace(s.find("{}"), 2, side);
    return s;
}

}

void LiveValues::resolve() {
    const size_t n = state_.count();
    if (n == resolved_count_)
        return;
    resolved_count_ = n;
    have_.fill(false);
    for (SignalId id = 0; id < n; id++) {
        const std::string name = state_.name(id);
        for (int side = 0; side < 2; side++)
            for (size_t k = 0; k < kPerEye; k++)
                if (name == signal_name(kNames[k], side == 0 ? "Left" : "Right")) {
                    ids_[side * kPerEye + k] = id;
                    have_[side * kPerEye + k] = true;
                }
    }
}

json LiveValues::read(uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    resolve();
    std::array<SignalId, 2 * kPerEye> ids{};
    for (size_t i = 0; i < ids.size(); i++)
        ids[i] = have_[i] ? ids_[i] : 0;
    std::array<Signal, 2 * kPerEye> values{};
    if (resolved_count_ > 0)
        state_.read(ids, values.data());
    json out = {{"t_ns", now_ns}, {"age_ms", nullptr}};
    uint64_t newest = 0;
    for (int side = 0; side < 2; side++) {
        json eye = json::object();
        for (size_t k = 0; k < kPerEye; k++) {
            const size_t i = side * kPerEye + k;
            const Signal &s = values[i];
            const bool fresh = have_[i] && s.t_ns != 0 && s.t_ns <= now_ns + kStaleNs && now_ns - std::min(now_ns, s.t_ns) <= kStaleNs;
            if (!fresh) {
                eye[kKeys[k]] = nullptr;
                continue;
            }
            if (std::string(kKeys[k]) == "pupil_live")
                eye[kKeys[k]] = s.value > 0.5f;
            else
                eye[kKeys[k]] = double(s.value);
            if (k < kEyeKeys)   // The eye values, not the gaze, give the age.
                newest = std::max(newest, s.t_ns);
        }
        out[side == 0 ? "left" : "right"] = std::move(eye);
    }
    if (newest)
        out["age_ms"] = double(now_ns > newest ? now_ns - newest : 0) / 1e6;
    return out;
}

}
