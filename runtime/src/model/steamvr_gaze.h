#pragma once

#include "calib/gaze_fit.h"
#include "core/metrics.h"
#include "core/threading.h"
#include "model/pipeline.h"
#include "model/postprocess/one_euro.h"

#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace babble {

namespace gaze {

struct Offsets {
    double roll_deg = 0, yaw_deg = 0, pitch_deg = 0;
};

// Angle sends angle / max_deg as Steam Link does, and Tangent sends tan(angle) as VRCFT expects.
enum class Scaling { Tangent, Angle };

// Convert a head-local look point in m to the left yaw, right yaw and pitch, as SteamLinkGaze.convert does.
std::optional<std::array<double, 3>> convert(double x, double y, double z, double ipd, double max_deg, bool flip_y,
                                             const Offsets &off, Scaling scaling = Scaling::Angle);

// Convert the head-space gaze direction of one eye to the yaw and pitch of that eye.
std::optional<std::array<double, 2>> from_direction(double x, double y, double z, double max_deg, bool flip_y,
                                                    const Offsets &off, Scaling scaling = Scaling::Angle);

// The steps of convert() and from_direction() before the scaling, in degrees (right and up positive). The calibration
// works on these angles: convert_deg gives the left yaw, the right yaw and the pitch.
std::optional<std::array<double, 3>> convert_deg(double x, double y, double z, double ipd, bool flip_y,
                                                 const Offsets &off);
std::optional<std::array<double, 2>> direction_deg(double x, double y, double z, bool flip_y, const Offsets &off);
// Limit an angle in degrees to +-max_deg and scale it for the module.
double scale_deg(double deg, double max_deg, Scaling scaling);

// The per-eye gaze correction is retired (Trolli, 2026-12-24). SteamVR re-calibrates its eye model by itself on each
// wear, so a fixed correction goes stale: one run on 2026-12-22 measured the gaze 8 degrees off and pushed VRChat's
// gaze to the left. A saved correction is still read and kept in the settings, but never applied.
inline constexpr bool kCalibrationApplies = false;

// The optional per-eye correction from the Calibrate page: the value of the "calibration" option.
struct Calibration {
    bool enabled = false;
    calib::Correction left, right;
    // Parses the setting value. Returns nullopt for a malformed value; a missing eye is the identity.
    static std::optional<Calibration> from_json(const nlohmann::json &j);
};

// The optional One Euro smoothing of the four gaze values, with one preset for each level above 0 (off).
class Smoother {
public:
    explicit Smoother(std::vector<OneEuroParams> presets = {}) : presets_(std::move(presets)) {}
    int levels() const { return int(presets_.size()); }
    // Writes the smoothed raw values to out. A new level or a reset starts the filter again from raw.
    void apply(const float raw[4], float out[4], int level, uint64_t now_ns);
    void reset() { level_ = 0; }

private:
    std::vector<OneEuroParams> presets_;
    OneEuro filter_{4};
    int level_ = 0;   // The level that filter_ was made for, or 0 if it starts again.
    uint64_t last_ns_ = 0;
};

}

// The "steamvr_gaze" pipeline gets eye gaze from the SteamVR eye tracking and sends it for each eye.
class SteamVrGaze : public IPipeline {
public:
    SteamVrGaze(const nlohmann::json &cfg, PipelineDeps deps);
    ~SteamVrGaze() override;

    bool init() override;
    void start() override;
    void stop() override;
    const std::string &feed() const override { return feed_; }
    const std::string &name() const override { return name_; }
    void set_tracking(bool on) override { tracking_ = on; }
    bool set_option(const std::string &key, const nlohmann::json &value) override;

private:
    void run();

    std::string name_;
    nlohmann::json cfg_;
    PipelineDeps deps_;
    ThreadSpec thread_spec_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::string feed_;
    std::atomic<bool> tracking_{true};   // When this is false, the pipeline centres the gaze one time and stops.
    std::atomic<bool> independent_{true};   // This is true if gaze_source is "independent".

    // Each tick function returns true if it published a valid sample.
    bool tick_independent(uint64_t now);
    bool tick_combined(uint64_t now);
    void publish(double lx, double ly, double rx, double ry, uint64_t now, bool centre = false);
    void centre(uint64_t now) { publish(0, 0, 0, 0, now, true); }
    // Publishes the per-eye angles in degrees before the calibration for the Calibrate page, applies the
    // calibration and the scaling, and publishes the result.
    void publish_deg(calib::Angles left, calib::Angles right, uint64_t now);

    int dominant_eye_ = -1;   // The "Track Dominant Eye Only" eye of the last independent sample, or -1.
    std::optional<double> ipd_override_;
    uint64_t setup_connection_ = 0;
    uint64_t action_set_ = 0, action_ = 0;
    std::array<SignalId, 4> ids_{};   // The order is LeftEyeX, LeftEyeY, RightEyeX, RightEyeY.
    // The internal signals of the angles before the calibration, in degrees, in the same order.
    std::array<SignalId, 4> raw_ids_{};

    std::mutex calibration_mutex_;   // This mutex guards calibration_.
    gaze::Calibration calibration_;
    nlohmann::json calibration_json_;   // The last accepted setting value, for "calibration/enabled".

    RateStat samples_;
    Counter invalid_, reconnects_, fallback_;
    double max_deg_ = 45, stale_ns_ = 5e8;
    bool flip_y_ = false;
    gaze::Scaling scaling_ = gaze::Scaling::Angle;
    gaze::Offsets off_;

    // The smoothing level is 0 (off) or a preset of the smoother, and set_option changes it live.
    gaze::Smoother smoother_;
    std::atomic<int> smoothing_{0};
    std::atomic<bool> smoothing_reset_{false};
    bool stats_registered_ = false;
};

}
