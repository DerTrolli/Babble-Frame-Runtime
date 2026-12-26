#include "calib/gaze_fit.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace babble::calib {

namespace {

constexpr double kDeg = M_PI / 180.0;
// A dot read this far off raw, and this far from what the other dots predict, was not looked at.
constexpr double kGrossDeg = 8.0;

double median(std::vector<double> v) {
    if (v.empty())
        return std::numeric_limits<double>::infinity();
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

double det3(const double m[3][3]) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

// Solves m x = v by Cramer's rule, or returns false if m is (nearly) singular.
bool solve3(const double m[3][3], const double v[3], double out[3]) {
    const double d = det3(m);
    // Scale the threshold with the matrix so that the test does not depend on the units.
    double scale = 0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            scale = std::max(scale, std::fabs(m[i][j]));
    if (!(std::fabs(d) > 1e-9 * scale * scale * scale) || !std::isfinite(d))
        return false;
    for (int i = 0; i < 3; i++) {
        double mi[3][3];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                mi[r][c] = c == i ? v[r] : m[r][c];
        out[i] = det3(mi) / d;
    }
    return true;
}

std::vector<double> errors(const Correction &c, const std::vector<GazePair> &pairs) {
    std::vector<double> out;
    out.reserve(pairs.size());
    for (const auto &p : pairs)
        out.push_back(angle_error(c.apply(p.raw), p.target));
    return out;
}

using Fitter = std::function<std::optional<Correction>(const std::vector<GazePair> &)>;

// The error of each dot when a fit on the other dots predicts it.
std::vector<double> leave_one_out(const std::vector<GazePair> &pairs, const Fitter &fitter) {
    std::vector<double> out;
    for (size_t i = 0; i < pairs.size(); i++) {
        std::vector<GazePair> rest;
        rest.reserve(pairs.size() - 1);
        for (size_t j = 0; j < pairs.size(); j++)
            if (j != i)
                rest.push_back(pairs[j]);
        auto c = fitter(rest);
        out.push_back(c ? angle_error(c->apply(pairs[i].raw), pairs[i].target)
                        : std::numeric_limits<double>::infinity());
    }
    return out;
}

double round2(double v) { return std::round(v * 100) / 100; }

}

bool Correction::plausible() const {
    for (double v : a)
        if (!std::isfinite(v))
            return false;
    for (double v : b)
        if (!std::isfinite(v) || std::fabs(v) > 15)
            return false;
    return a[0] >= 0.5 && a[0] <= 2 && a[3] >= 0.5 && a[3] <= 2 && std::fabs(a[1]) <= 0.5 && std::fabs(a[2]) <= 0.5;
}

nlohmann::json Correction::to_json() const { return {{"a", a}, {"b", b}}; }

std::optional<Correction> Correction::from_json(const nlohmann::json &j) {
    if (!j.is_object() || !j.contains("a") || !j.contains("b") || !j["a"].is_array() || !j["b"].is_array() ||
        j["a"].size() != 4 || j["b"].size() != 2)
        return std::nullopt;
    Correction c;
    for (size_t i = 0; i < 4; i++) {
        if (!j["a"][i].is_number())
            return std::nullopt;
        c.a[i] = j["a"][i].get<double>();
    }
    for (size_t i = 0; i < 2; i++) {
        if (!j["b"][i].is_number())
            return std::nullopt;
        c.b[i] = j["b"][i].get<double>();
    }
    if (!c.plausible())
        return std::nullopt;
    return c;
}

double angle_error(Angles a, Angles b) {
    return std::hypot((a.yaw - b.yaw) * std::cos(b.pitch * kDeg), a.pitch - b.pitch);
}

std::optional<Correction> fit_affine(const std::vector<GazePair> &pairs) {
    if (pairs.size() < 3)
        return std::nullopt;
    // The normal equations for [yaw, pitch, 1] -> target, for each output.
    double m[3][3] = {};
    double v[2][3] = {};
    for (const auto &p : pairs) {
        const double row[3] = {p.raw.yaw, p.raw.pitch, 1.0};
        const double t[2] = {p.target.yaw, p.target.pitch};
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++)
                m[i][j] += row[i] * row[j];
            for (int k = 0; k < 2; k++)
                v[k][i] += row[i] * t[k];
        }
    }
    double r0[3], r1[3];
    if (!solve3(m, v[0], r0) || !solve3(m, v[1], r1))
        return std::nullopt;
    Correction c;
    c.a = {r0[0], r0[1], r1[0], r1[1]};
    c.b = {r0[2], r1[2]};
    return c;
}

Correction fit_offset(const std::vector<GazePair> &pairs) {
    Correction c;
    if (pairs.empty())
        return c;
    for (const auto &p : pairs) {
        c.b[0] += p.target.yaw - p.raw.yaw;
        c.b[1] += p.target.pitch - p.raw.pitch;
    }
    c.b[0] /= double(pairs.size());
    c.b[1] /= double(pairs.size());
    return c;
}

nlohmann::json FitReport::to_json() const {
    return {{"model", model},
            {"dots", dots},
            {"dropped", dropped},
            {"raw_median_deg", round2(raw_median_deg)},
            {"expected_median_deg", round2(expected_median_deg)}};
}

FitReport choose(const std::vector<GazePair> &pairs) {
    FitReport r;
    r.dots = int(pairs.size());
    const auto raw_err = errors(Correction{}, pairs);
    // Drop a dot only if it is far off raw and far from what the offset of the other dots predicts.
    std::vector<GazePair> keep;
    for (size_t i = 0; i < pairs.size(); i++) {
        std::vector<GazePair> others;
        for (size_t j = 0; j < pairs.size(); j++)
            if (j != i)
                others.push_back(pairs[j]);
        const double pred = others.empty() ? raw_err[i]
                                           : angle_error(fit_offset(others).apply(pairs[i].raw), pairs[i].target);
        if (raw_err[i] > kGrossDeg && pred > kGrossDeg)
            r.dropped++;
        else
            keep.push_back(pairs[i]);
    }
    r.raw_median_deg = keep.empty() ? 0 : median(errors(Correction{}, keep));
    if (keep.empty())
        return r;

    struct Candidate {
        const char *name;
        Fitter fit;
    };
    std::vector<Candidate> cands = {{"none", [](const std::vector<GazePair> &) { return std::optional(Correction{}); }}};
    if (keep.size() >= 3)
        cands.push_back({"offset", [](const std::vector<GazePair> &p) { return std::optional(fit_offset(p)); }});
    if (keep.size() >= 6)   // The affine map has 6 parameters, so fewer dots only fit noise.
        cands.push_back({"affine", [](const std::vector<GazePair> &p) { return fit_affine(p); }});

    const Candidate *best = nullptr;
    double best_med = 0;
    for (const auto &c : cands) {
        const double med = median(leave_one_out(keep, c.fit));
        if (!best || med < best_med - 0.05) {   // The simpler model wins unless the other is clearly better.
            best = &c;
            best_med = med;
        }
    }
    auto corr = best->fit(keep);
    if (!corr || !corr->plausible()) {
        r.expected_median_deg = r.raw_median_deg;
        return r;   // "none"
    }
    r.model = best->name;
    r.correction = *corr;
    r.expected_median_deg = best_med;
    return r;
}

std::optional<Angles> robust_point(const std::vector<Angles> &samples, double steady_deg, size_t min_samples) {
    if (samples.size() < min_samples)
        return std::nullopt;
    auto med_of = [](const std::vector<Angles> &s) {
        std::vector<double> y, p;
        for (const auto &a : s) {
            y.push_back(a.yaw);
            p.push_back(a.pitch);
        }
        return Angles{median(y), median(p)};
    };
    const Angles med = med_of(samples);
    std::vector<Angles> keep;
    for (const auto &s : samples)
        if (angle_error(s, med) <= steady_deg)
            keep.push_back(s);
    if (keep.size() < std::max<size_t>(min_samples, size_t(std::ceil(double(samples.size()) * 0.6))))
        return std::nullopt;
    return med_of(keep);
}

Angles eye_target(Angles dot, double distance_m, double eye_x_m) {
    const double x = distance_m * std::tan(dot.yaw * kDeg), y = distance_m * std::tan(dot.pitch * kDeg);
    return {std::atan2(x - eye_x_m, distance_m) / kDeg, std::atan2(y, distance_m) / kDeg};
}

}
