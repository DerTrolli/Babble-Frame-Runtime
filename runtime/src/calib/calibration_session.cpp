#include "calib/calibration_session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace babble::calib {

namespace {

std::string fmt(const char *f, double a, double b = 0) {
    char buf[160];
    std::snprintf(buf, sizeof buf, f, a, b);
    return buf;
}

}

std::optional<double> lid_level(std::vector<double> v, double pct) {
    v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return !std::isfinite(x); }), v.end());
    if (v.size() < 5)
        return std::nullopt;
    std::sort(v.begin(), v.end());
    const double pos = double(v.size() - 1) * pct / 100.0;
    const size_t lo = size_t(std::floor(pos)), hi = std::min(lo + 1, v.size() - 1);
    return v[lo] + (v[hi] - v[lo]) * (pos - double(lo));
}

void CalibrationSession::start(Kind kind, Options options, uint64_t now_ns) {
    *this = CalibrationSession{};
    kind_ = kind;
    o_ = std::move(options);
    if (o_.dots.empty())
        o_.dots = kDots13;
    for (auto &d : o_.dots)
        d.pitch += o_.layout_pitch_deg;
    phase_ = Phase::WaitMenu;
    phase_t_ = step_t_ = last_now_ = now_ns;
    status_ = "Close the Steam menu to start.";
    event_ = "waiting for the Steam menu to close";
}

void CalibrationSession::cancel(uint64_t now_ns) {
    if (!active())
        return;
    phase_ = Phase::Cancelled;
    phase_t_ = now_ns;
    event_ = "cancelled";
    status_ = "Calibration cancelled. Nothing changed.";
}

void CalibrationSession::fail(const std::string &why) {
    phase_ = Phase::Failed;
    phase_t_ = last_now_;
    status_ = why + " Nothing changed.";
    tone_ = Tone::Error;
    event_ = "failed: " + why;
}

void CalibrationSession::add_gaze(const GazeSample &s) {
    if (phase_ == Phase::Running && kind_ == Kind::Gaze && collecting_)
        window_.push_back(s);
}

void CalibrationSession::add_lid(const LidSample &s) {
    if (phase_ != Phase::Running || kind_ != Kind::Lids)
        return;
    // Only the samples after the instruction time count.
    if (s.t_ns >= step_t_ && since(step_t_, s.t_ns) >= o_.lid_ready_s)
        lid_window_.push_back(s);
}

void CalibrationSession::tick(uint64_t now, bool menu_open) {
    last_now_ = now;
    switch (phase_) {
    case Phase::WaitMenu:
        if (!menu_open) {
            phase_ = Phase::Countdown;
            phase_t_ = now;
            status_ = "Starting...";
            event_ = "countdown started (Steam menu closed)";
        } else if (since(phase_t_, now) > o_.timeout_menu_s) {
            fail("The Steam menu stayed open.");
        }
        break;
    case Phase::Countdown:
        if (menu_open) {   // Wait again until the menu closes.
            phase_ = Phase::WaitMenu;
            phase_t_ = now;
            status_ = "Close the Steam menu to start.";
            event_ = fmt("countdown reset after %.1f s: Steam menu or Babble tab opened", since(phase_t_, now) );
        } else if (since(phase_t_, now) >= o_.countdown_s) {
            begin_running(now);
        }
        break;
    case Phase::Running:
        if (menu_open) {   // Opening the Steam menu is the way to stop in the headset.
            cancel(now);
            event_ = "cancelled while running: Steam menu or Babble tab opened";
            break;
        }
        if (kind_ == Kind::Gaze)
            tick_gaze(now);
        else
            tick_lids(now);
        break;
    default:
        break;
    }
}

void CalibrationSession::begin_running(uint64_t now) {
    phase_ = Phase::Running;
    event_ = "running";
    phase_t_ = step_t_ = now;
    dot_ = 0;
    try_ = 0;
    collecting_ = false;
    window_.clear();
    lid_step_ = LidStep::Neutral;
    lid_try_ = 0;
    lid_window_.clear();
    // A gaze run starts at once; an eyelid action starts with its own tone after a countdown.
    tone_ = kind_ == Kind::Gaze ? Tone::Step : Tone::None;
}

// ---- Gaze ----

void CalibrationSession::tick_gaze(uint64_t now) {
    const double t = since(step_t_, now);
    const double start = o_.grow_s + o_.settle_s;
    if (!collecting_ && t >= start) {
        collecting_ = true;
        window_.clear();
    }
    status_ = fmt("Gaze: dot %.0f of %.0f", double(dot_ + 1), double(o_.dots.size()));
    if (!collecting_ || t < start + o_.collect_s)
        return;

    // The window is over: take the steady gaze of each eye.
    std::vector<Angles> l, r;
    for (const auto &s : window_) {
        l.push_back(s.left);
        r.push_back(s.right);
    }
    const auto pl = robust_point(l), pr = robust_point(r);
    collecting_ = false;
    if ((!pl || !pr) && ++try_ < o_.tries) {
        // Collect again at the same dot, after a short settle.
        step_t_ = now - uint64_t(o_.grow_s * 1e9);
        return;
    }
    const Angles dot = o_.dots[dot_];
    if (pl)
        left_.push_back({*pl, eye_target(dot, o_.distance_m, -o_.ipd_m / 2)});
    if (pr)
        right_.push_back({*pr, eye_target(dot, o_.distance_m, o_.ipd_m / 2)});
    if (!pl || !pr)
        skipped_++;
    try_ = 0;
    step_t_ = now;
    if (++dot_ >= o_.dots.size())
        finish_gaze();   // No tone per dot: the moving dot is the cue.
}

void CalibrationSession::finish_gaze() {
    if (left_.size() < o_.min_dots || right_.size() < o_.min_dots) {
        fail("Too few dots had a steady gaze (" + std::to_string(std::min(left_.size(), right_.size())) + " of " +
             std::to_string(o_.dots.size()) + "). Keep your head still and follow the dot with your eyes.");
        return;
    }
    const FitReport fl = choose(left_), fr = choose(right_);
    auto eye = [](const FitReport &f) {
        nlohmann::json j = f.correction.to_json();
        j.update(f.to_json());
        return j;
    };
    result_ = nlohmann::json{{"enabled", true}, {"version", 1}, {"created", o_.created},
                             {"left", eye(fl)},  {"right", eye(fr)}};
    phase_ = Phase::Done;
    phase_t_ = last_now_;
    tone_ = Tone::Done;
    if (fl.model == "none" && fr.model == "none")
        status_ = fmt("Done. Your gaze was already accurate (%.1f° and %.1f°), so no correction is needed.",
                      fl.raw_median_deg, fr.raw_median_deg);
    else
        status_ = fmt("Done. Left eye %.1f° to ", fl.raw_median_deg) + fmt("%.1f°, ", fl.expected_median_deg) +
                  fmt("right eye %.1f° to ", fr.raw_median_deg) + fmt("%.1f°.", fr.expected_median_deg);
}

// ---- Eyelids ----

void CalibrationSession::tick_lids(uint64_t now) {
    const double hold = lid_step_ == LidStep::Neutral ? o_.lid_neutral_s
                        : lid_step_ == LidStep::Wide  ? o_.lid_wide_s
                                                      : o_.lid_closed_s;
    const double t = since(step_t_, now);
    const char *names[3] = {"relaxed", "wide open", "closed"};
    status_ = std::string("Eyelids: ") + names[int(lid_step_)];
    if (t >= o_.lid_ready_s && !collecting_) {
        collecting_ = true;   // Here this marks that the tone that starts the action was played.
        tone_ = Tone::Step;
    }
    if (t < o_.lid_ready_s + hold)
        return;

    auto level = [&](int e, double pct, double skip_s) -> std::optional<double> {
        std::vector<double> v;
        for (const auto &s : lid_window_)
            if (since(step_t_, s.t_ns) >= o_.lid_ready_s + std::max(skip_s, o_.lid_react_s))
                v.push_back(e == 0 ? s.left : s.right);
        if (pct < 0) {   // The neutral level: the median without blinks.
            auto m = lid_level(v, 50);
            if (!m)
                return std::nullopt;
            std::vector<double> open;
            for (double x : v)
                if (x >= 0.6 * *m)
                    open.push_back(x);
            return lid_level(open, 50);
        }
        return lid_level(v, pct);
    };
    auto widen_level = [&](int e) -> std::optional<double> {
        std::vector<double> v;
        for (const auto &s : lid_window_) {
            const auto &w = e == 0 ? s.widen_left : s.widen_right;
            if (w && since(step_t_, s.t_ns) >= o_.lid_ready_s + o_.lid_react_s)
                v.push_back(*w);
        }
        return lid_level(v, 90);
    };

    bool ok = true;
    std::string retry;
    for (int e = 0; e < 2; e++) {
        EyeLid &L = lids_[e];
        if (lid_step_ == LidStep::Neutral) {
            auto n = level(e, -1, 0.5);
            if (!n || *n < 0.05) {
                fail("No eyelid data arrived. Check that eye tracking is on.");
                return;
            }
            L.neutral = *n;
        } else if (lid_step_ == LidStep::Wide) {
            auto w = level(e, 90, 0.5);
            L.wide = w ? *w : 0;
            L.widen_head = widen_level(e);
            if (L.wide < L.neutral * 1.03) {
                ok = false;
                retry = "Once more, a little wider.";
            }
        } else {
            auto c = level(e, 50, 0.7);
            L.closed = c ? *c : L.neutral;
            if (L.closed > L.neutral * 0.75) {
                ok = false;
                retry = "Once more. Keep them closed until the double tone.";
            }
        }
    }
    lid_window_.clear();
    collecting_ = false;
    step_t_ = now;
    if (!ok && ++lid_try_ < o_.lid_tries) {
        status_ = retry;
        tone_ = Tone::Error;
        return;   // Repeat the same step.
    }
    // A wide step that never read wider is kept as "unknown", and the pipeline keeps its own ceiling.
    // A closed step that never read closed is a failure, because a wrong closed level breaks blinks.
    if (!ok && lid_step_ == LidStep::Closed) {
        fail("Your eyes did not read as closed.");
        return;
    }
    lid_try_ = 0;
    if (lid_step_ == LidStep::Neutral) {
        lid_step_ = LidStep::Wide;
    } else if (lid_step_ == LidStep::Wide) {
        lid_step_ = LidStep::Closed;
    } else {
        finish_lids();
    }
}

void CalibrationSession::finish_lids() {
    auto eye = [](const EyeLid &L) {
        nlohmann::json j{{"neutral", L.neutral}, {"closed", L.closed}};
        j["wide"] = L.wide >= L.neutral * 1.03 ? nlohmann::json(L.wide) : nlohmann::json(nullptr);
        j["widen_head"] = L.widen_head && *L.widen_head > 0.05 ? nlohmann::json(*L.widen_head) : nlohmann::json(nullptr);
        return j;
    };
    result_ = nlohmann::json{{"enabled", true}, {"version", 1},         {"created", o_.created},
                             {"source", o_.openness_source}, {"left", eye(lids_[0])}, {"right", eye(lids_[1])}};
    phase_ = Phase::Done;
    phase_t_ = last_now_;
    tone_ = Tone::Done;
    status_ = fmt("Done. Closed reads %.0f%% and %.0f%% of relaxed", 100 * lids_[0].closed / lids_[0].neutral,
                  100 * lids_[1].closed / lids_[1].neutral) +
              " for the left and right eye; these levels now count as fully closed.";
}

// ---- Display ----

std::optional<DisplayFrame> CalibrationSession::frame() const {
    DisplayFrame f;
    const bool gaze = kind_ == Kind::Gaze;
    const Angles home{0, o_.layout_pitch_deg};
    switch (phase_) {
    case Phase::WaitMenu:
        f.title = "Close the Steam menu";
        f.body = "Calibration starts when the menu closes.";
        return f;
    case Phase::Countdown: {
        // Everything the wearer needs to know comes here, before the run, so that nothing has to be read during it.
        const int left = std::max(1, int(std::ceil(o_.countdown_s - since(phase_t_, last_now_))));
        f.title = (gaze ? "Gaze calibration starts in " : "Eyelid calibration starts in ") + std::to_string(left);
        f.body = gaze ? "Keep your head still and look at the centre of each dot.\n"
                        "The dot moves on by itself. There is nothing to read during the run.\n"
                        "Open the Steam menu to cancel."
                      : "Look at the dot. Each step shows its word, counts down and starts with a tone:\n"
                        "Relax, then Open wide, then Close your eyes.\n"
                        "Keep your eyes closed until the double tone.";
        f.dot = home;
        f.dot_scale = 0.6f;
        return f;
    }
    case Phase::Running:
        break;
    default:
        return std::nullopt;
    }
    const double t = since(step_t_, last_now_);
    if (gaze) {   // Only the dot: text pulls the eyes away from it.
        const size_t n = o_.dots.size();
        f.dot = o_.dots[std::min(dot_, n - 1)];
        const double start = o_.grow_s + o_.settle_s;
        if (t < o_.grow_s)
            f.dot_scale = float(0.3 + 0.7 * t / o_.grow_s);
        else if (t < start)
            f.dot_scale = 1;
        else
            f.dot_scale = float(1.0 - 0.5 * std::min(1.0, (t - start) / o_.collect_s));
        f.progress = float((double(dot_) + std::min(1.0, t / (start + o_.collect_s))) / double(n));
        return f;
    }
    f.dot = home;
    f.dot_scale = 0.6f;
    const char *cue = lid_step_ == LidStep::Neutral ? "Relax" : lid_step_ == LidStep::Wide ? "Open wide" : "Close your eyes";
    const double hold = lid_step_ == LidStep::Neutral ? o_.lid_neutral_s
                        : lid_step_ == LidStep::Wide  ? o_.lid_wide_s
                                                      : o_.lid_closed_s;
    if (t < o_.lid_ready_s) {
        f.title = std::string(cue) + " in " + std::to_string(std::max(1, int(std::ceil(o_.lid_ready_s - t))));
        if (lid_try_ > 0)
            f.body = lid_step_ == LidStep::Wide ? "Once more, a little wider." : "Once more.";
        else if (lid_step_ == LidStep::Closed)
            f.body = "Keep them closed until the double tone.";
    } else {
        f.title = cue;
    }
    f.progress = float((int(lid_step_) + std::min(1.0, t / (o_.lid_ready_s + hold))) / 3);
    return f;
}

}
