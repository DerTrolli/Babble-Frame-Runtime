#pragma once

// The value of the /pipelines/eye/eyelid_calibration setting that the Calibrate page writes.

#include <nlohmann/json.hpp>

#include <cmath>
#include <optional>
#include <string>

namespace babble::calib {

struct EyelidCalibration {
    struct Eye {
        double neutral = 0, closed = 0;      // Raw lid levels.
        std::optional<double> wide;          // The raw wide level, or none if the eye did not read wider.
        std::optional<double> widen_head;    // The Widen head output at wide, or none.
        bool usable() const {
            return std::isfinite(neutral) && std::isfinite(closed) && neutral > 0 && closed >= 0 && closed < neutral &&
                   (!wide || *wide > neutral);
        }
    };
    bool enabled = false;
    std::string source = "model";   // The openness source the levels were taken from.
    Eye left, right;                // The wearer's eyes, as _LeftEyeLidRaw and _RightEyeLidRaw.

    // Returns nullopt for a malformed value. null is "no calibration".
    static std::optional<EyelidCalibration> from_json(const nlohmann::json &j) {
        EyelidCalibration c;
        if (j.is_null())
            return c;
        if (!j.is_object() || (j.contains("enabled") && !j["enabled"].is_boolean()))
            return std::nullopt;
        c.enabled = j.value("enabled", false);
        if (j.contains("source") && j["source"].is_string())
            c.source = j["source"].get<std::string>();
        auto num = [](const nlohmann::json &e, const char *k) -> std::optional<double> {
            if (!e.contains(k) || !e[k].is_number())
                return std::nullopt;
            return e[k].get<double>();
        };
        bool any = false;
        for (const char *name : {"left", "right"}) {
            if (!j.contains(name) || j[name].is_null())
                continue;
            const auto &e = j[name];
            if (!e.is_object())
                return std::nullopt;
            auto n = num(e, "neutral"), cl = num(e, "closed");
            if (!n || !cl)
                return std::nullopt;
            Eye eye{*n, *cl, num(e, "wide"), num(e, "widen_head")};
            if (!eye.usable())
                return std::nullopt;
            (std::string(name) == "left" ? c.left : c.right) = eye;
            any = true;
        }
        if (c.enabled && !any)
            return std::nullopt;   // On, but nothing to apply.
        return c;
    }
};

}
