#pragma once

// The guided calibration of the Calibrate page, as a state machine without OpenVR so that tests can run it.
//
// Gaze: a dot moves through kDots13 on a plane in front of the head. For each dot the session waits for the eyes to
// land, takes the steady gaze of each eye, and at the end fits a per-eye correction with calib::choose().
// Eyelids: the wearer relaxes, opens wide and closes, and the session takes the raw lid value of each eye for each
// state, so that the eye pipeline can start from a known closed, neutral and wide level instead of learning them.
//
// The result is the JSON value of a setting (/pipelines/gaze/calibration or /pipelines/eye/eyelid_calibration),
// which the runtime applies and saves like any other setting.

#include "calib/gaze_fit.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace babble::calib {

// One gaze sample before the calibration is applied, in steamvr_gaze degrees.
struct GazeSample {
    Angles left, right;
    uint64_t t_ns = 0;
};

// One raw eyelid sample. widen_* is the Widen head output of the eye kit before its gain, if the kit has the head.
struct LidSample {
    double left = 0, right = 0;
    std::optional<double> widen_left, widen_right;
    uint64_t t_ns = 0;
};

// What the calibration overlay shows.
struct DisplayFrame {
    std::string title, body;     // body can have several lines, split by '\n'.
    std::optional<Angles> dot;   // The dot position in head-centre degrees, or none.
    float dot_scale = 1;         // 0..1 for the grow and shrink of the dot.
    float progress = 0;          // 0..1 for the whole calibration.
    bool operator==(const DisplayFrame &) const = default;
};

enum class Tone { None, Step, Done, Error };

class CalibrationSession {
public:
    enum class Kind { Gaze, Lids };
    enum class Phase { Idle, WaitMenu, Countdown, Running, Done, Failed, Cancelled };

    struct Options {
        double distance_m = 2.0;     // The distance of the dot plane from the head centre.
        double ipd_m = 0.063;
        double countdown_s = 6.0;    // The instruction screen before the run, after the Steam menu closes.
        // The dots are this many degrees below the head's forward direction, where eyes rest in a headset.
        double layout_pitch_deg = -5;
        double timeout_menu_s = 60;  // Give up if the Steam menu stays open this long.
        // Gaze timing for each dot.
        double grow_s = 0.25, settle_s = 0.6, collect_s = 1.0;
        int tries = 3;               // Collection windows for one dot before the dot is skipped.
        size_t min_dots = 6;         // The minimum steady dots for each eye.
        std::vector<Angles> dots = kDots13;
        // Eyelid timing.
        double lid_ready_s = 2.0;    // The countdown before each eyelid action; a tone then starts the action.
        double lid_react_s = 0.8;    // Samples in the first part of an action are ignored (reaction time).
        double lid_neutral_s = 3.0, lid_wide_s = 3.0, lid_closed_s = 3.2;   // The length of each action.
        int lid_tries = 2;
        std::string openness_source = "model";   // Stored with the eyelid result; it only fits the same source.
        std::string created;                     // A timestamp to store with the result.
    };

    void start(Kind kind, Options options, uint64_t now_ns);
    void cancel(uint64_t now_ns);
    // Call these with each new sample. Samples outside the collection windows are ignored.
    void add_gaze(const GazeSample &s);
    void add_lid(const LidSample &s);
    // Advances the state machine. menu_open is true while the SteamVR dashboard covers the overlay.
    void tick(uint64_t now_ns, bool menu_open);

    Phase phase() const { return phase_; }
    Kind kind() const { return kind_; }
    bool active() const { return phase_ == Phase::WaitMenu || phase_ == Phase::Countdown || phase_ == Phase::Running; }
    // The frame to draw, or nullopt to hide the overlay.
    std::optional<DisplayFrame> frame() const;
    // A short line for the Calibrate page: the progress, the result or the error.
    const std::string &status() const { return status_; }
    // Why the phase last changed ("countdown reset: Steam menu opened"), for the log; empty if nothing new.
    std::string take_event() { return std::exchange(event_, {}); }
    // Returns the tone to play once, or Tone::None.
    Tone take_tone() {
        Tone t = tone_;
        tone_ = Tone::None;
        return t;
    }
    // Returns the setting value once, after Done.
    std::optional<nlohmann::json> take_result() {
        auto r = std::move(result_);
        result_.reset();
        return r;
    }

private:
    void begin_running(uint64_t now);
    void tick_gaze(uint64_t now);
    void tick_lids(uint64_t now);
    void finish_gaze();
    void finish_lids();
    void fail(const std::string &why);
    double since(uint64_t t, uint64_t now) const { return double(now - t) * 1e-9; }

    Kind kind_ = Kind::Gaze;
    Phase phase_ = Phase::Idle;
    Options o_;
    uint64_t phase_t_ = 0, step_t_ = 0, last_now_ = 0;
    std::string status_;
    std::string event_;
    Tone tone_ = Tone::None;
    std::optional<nlohmann::json> result_;
    DisplayFrame frame_;

    // Gaze state.
    size_t dot_ = 0;
    int try_ = 0;
    bool collecting_ = false;
    std::vector<GazeSample> window_;
    std::vector<GazePair> left_, right_;
    int skipped_ = 0;

    // Eyelid state.
    enum class LidStep { Neutral, Wide, Closed };
    LidStep lid_step_ = LidStep::Neutral;
    int lid_try_ = 0;
    std::vector<LidSample> lid_window_;
    struct EyeLid {
        double neutral = 0, wide = 0, closed = 0;
        std::optional<double> widen_head;
    };
    EyeLid lids_[2];
};

// Pure helpers for the eyelid steps, which the tests also use. Each returns nullopt if the samples are unusable.
std::optional<double> lid_level(std::vector<double> v, double pct);

}
