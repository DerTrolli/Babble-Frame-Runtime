#pragma once

// Runs a CalibrationSession in the headset: a head-locked OpenVR overlay with the dot and the instructions, the raw
// samples from ExpressionState, and short tones. The main thread starts and cancels it and takes the result.

#include "calib/calibration_session.h"
#include "core/threading.h"
#include "state/expression_state.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace babble {

class SteamVrClient;

namespace ui {
class Canvas;
class Font;
}

namespace calib {

// The calibration overlay canvas: kOverlayW x kOverlayH pixels spanning +-kOverlayHalfFovDeg of yaw at the dot plane.
inline constexpr int kOverlayW = 1280, kOverlayH = 1080;
inline constexpr double kOverlayHalfFovDeg = 36;
// Draws one frame of the calibration overlay, without OpenVR so that tests and previews can use it.
void render_frame(ui::Canvas &c, const ui::Font &regular, const ui::Font &medium, const DisplayFrame &f,
                  double distance_m);

class CalibrationRunner {
public:
    struct Options {
        std::filesystem::path fonts_dir;    // NotoSans-Regular.ttf and NotoSans-Medium.ttf.
        std::filesystem::path sounds_dir;   // Where the tone WAV files are written.
        bool tones = true;
    };
    struct Snapshot {
        bool active = false;   // A session waits, counts down or runs.
        CalibrationSession::Kind kind = CalibrationSession::Kind::Gaze;
        CalibrationSession::Phase phase = CalibrationSession::Phase::Idle;
        std::string status;    // The status line of the last session of each kind.
        std::string gaze_status, lids_status;
    };

    CalibrationRunner();
    ~CalibrationRunner();

    void start(SteamVrClient &vr, ExpressionState &state, ThreadSpec thread, Options options);
    void stop();
    // Call release_gpu() only after SteamVR has shut down, as for the dashboard.
    void release_gpu();

    // Starts a session, or does nothing if one is active. options.ipd_m is replaced by the SteamVR IPD when known.
    void request(CalibrationSession::Kind kind, CalibrationSession::Options options);
    void cancel();
    Snapshot snapshot() const;
    // Returns the setting value of a finished session once.
    std::optional<std::pair<CalibrationSession::Kind, nlohmann::json>> take_result();
    // Sets the status line shown for a kind, for example after a reset.
    void set_status(CalibrationSession::Kind kind, const std::string &status);

private:
    void run();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

}
}
