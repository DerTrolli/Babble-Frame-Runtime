#pragma once

// Per-eye gaze correction from a dot calibration. This is the C++ port of gazefit.py from the Frame gaze tools.
//
// Each dot gives the raw gaze of one eye and the true direction from that eye to the dot, both as (yaw, pitch) in
// degrees in the steamvr_gaze convention: yaw = atan2(x, z) with right positive, pitch = atan2(y, z) with up positive.
// The correction maps raw to true with an affine map true = A * raw + b, or with a plain offset when that predicts
// unseen dots as well.

#include <nlohmann/json.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace babble::calib {

struct Angles {
    double yaw = 0, pitch = 0;
    bool operator==(const Angles &) const = default;
};

// One calibration dot: the raw gaze and the true direction of the dot, for one eye.
struct GazePair {
    Angles raw, target;
};

struct Correction {
    std::array<double, 4> a{1, 0, 0, 1};   // Row-major 2x2: yaw' = a0*yaw + a1*pitch + b0, pitch' = a2*yaw + a3*pitch + b1.
    std::array<double, 2> b{0, 0};

    Angles apply(Angles in) const {
        return {a[0] * in.yaw + a[1] * in.pitch + b[0], a[2] * in.yaw + a[3] * in.pitch + b[1]};
    }
    bool identity() const { return a == std::array<double, 4>{1, 0, 0, 1} && b == std::array<double, 2>{0, 0}; }
    // Returns false if the map is unsafe to use: not finite, a gain outside 0.5..2, a large cross term or an offset
    // of more than 15 degrees. A calibration that gives such a map was not looked at properly.
    bool plausible() const;

    nlohmann::json to_json() const;
    // Returns nullopt for a malformed or implausible value.
    static std::optional<Correction> from_json(const nlohmann::json &j);
};

// The angle in degrees between two directions given as yaw and pitch, with the yaw part scaled by cos(pitch).
double angle_error(Angles a, Angles b);

// Fits the affine map by least squares. Needs 3 dots that are not in a line; returns nullopt otherwise.
std::optional<Correction> fit_affine(const std::vector<GazePair> &pairs);
// Fits the mean offset. Returns the identity for no dots.
Correction fit_offset(const std::vector<GazePair> &pairs);

struct FitReport {
    std::string model = "none";   // "none", "offset" or "affine".
    Correction correction;
    int dots = 0, dropped = 0;
    double raw_median_deg = 0;       // The median error of the raw gaze over the kept dots.
    double expected_median_deg = 0;  // The leave-one-out median error of the chosen model.
    nlohmann::json to_json() const;
};

// Picks the correction that predicts unseen dots best (leave-one-out), after dropping dots that were not looked at.
// A model is only used if it beats the raw gaze, and the simpler model wins unless the other is clearly better.
FitReport choose(const std::vector<GazePair> &pairs);

// The steady gaze of a dot from the samples of a collection window: the median of the samples within steady_deg of
// the median. Returns nullopt if fewer than min_samples, or fewer than 60% of the samples, are steady (a saccade or a
// blink).
std::optional<Angles> robust_point(const std::vector<Angles> &samples, double steady_deg = 2.5, size_t min_samples = 3);

// The dot layout: (yaw right +, pitch up +) in degrees from the head, with the centre first. The user's eyes reached
// about +-40 degrees, so the outer dots are at 24 to 30 degrees.
inline const std::vector<Angles> kDots13 = {
    {0, 0},
    {-12, 0}, {12, 0}, {0, 9}, {0, -9},
    {-30, 0}, {30, 0}, {0, 20}, {0, -24},
    {-24, 18}, {24, 18}, {-24, -18}, {24, -18},
};

// The true direction from one eye to a dot that is drawn on a plane distance_m in front of the head centre at the
// head-centre angles dot. eye_x_m is the eye position on the x axis: -ipd/2 for the left eye, +ipd/2 for the right.
Angles eye_target(Angles dot, double distance_m, double eye_x_m);

}
