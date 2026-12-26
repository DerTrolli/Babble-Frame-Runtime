#include "model/babble_eye.h"

#include "core/clock.h"
#include "core/log.h"
#include "model/image_ops.h"
#include "platform/eye_server_client.h"

#include <algorithm>
#include <cmath>

namespace {
const babble::log::Logger LOG("pipe.eye");
}

namespace babble {

BabbleEye::~BabbleEye() { stop(); }

bool BabbleEye::init() {
    if (!bind_input())
        return false;

    if (cfg_.value("pupil_model", std::string()).empty()) {
        LOG.error("pipeline %s: pupil_model (eye kit stage 2) is not set", name_.c_str());
        return false;
    }
    kit_ = std::make_unique<EyeKit>();
    std::vector<double> lags = cfg_.value("kit_history_lags", std::vector<double>{0.1, 0.25});
    if (!kit_->load(model_path("model"), model_path("pupil_model"), cfg_.value("pupil_crop_px", 0u), lags))
        return false;
    widen_gain_ = cfg_.value("kit_widen_gain", widen_gain_);
    squint_gain_ = std::max(0.01, cfg_.value("kit_squint_gain", squint_gain_));
    for (auto &m : squint_min_)
        m = eye::WindowMin(uint64_t(std::max(0.0, cfg_.value("squint_min_s", 0.0)) * 1e9));
    const std::string p = "pipe." + name_ + ".";
    deps_.stats.add(p + "pupil_preprocess", &pupil_preprocess_);
    deps_.stats.add(p + "pupil_inference", &pupil_inference_);

    const double hz = cfg_.value("update_hz", 90.0);
    tuned_ = eye::RateScale{hz, hz};
    update_rate_ = eye::UpdateRate(hz);
    use_calib_ = cfg_.value("calib", true);
    {
        const std::string src = cfg_.value("openness_source", "model");
        if (src != "model" && src != "native") {
            LOG.error("pipeline %s: openness_source must be model or native", name_.c_str());
            return false;
        }
        native_openness_ = src == "native";
        deps_.stats.add("pipe." + name_ + ".native_fallback", &native_fallback_);
    }
    babble_swap_ = cfg_.value("babble_swap", false);
    combine_widen_ = cfg_.value("combine_widen", true);
    combine_dilation_ = cfg_.value("combine_dilation", true);
    combine_squint_ = cfg_.value("combine_squint", true);
    squint_both_ = cfg_.value("pupil_squint_both", false);
    // The eyes use their own One Euro filters, which are tuned apart from the mouth filters.
    lid_filter_ = one_euro_params(cfg_.value("one_euro", nlohmann::json::object()), eye::kLidOneEuro);
    // The eye kit gives the pupil in mm, so its filter and rate limit are in mm.
    pupil_filter_ = one_euro_params(cfg_.value("pupil_one_euro_mm", nlohmann::json::object()), eye::kPupilOneEuroMm);
    pupil_gain_ = cfg_.value("pupil_gain", 2.0);
    {
        const std::string mode = cfg_.value("lid_calibration", "baseline");
        if (mode != "baseline" && mode != "median") {
            LOG.error("pipeline %s: lid_calibration must be baseline or median", name_.c_str());
            return false;
        }
        baseline_calib_ = mode == "baseline";
    }
    if (!set_lid_calibration(cfg_.value("eyelid_calibration", nlohmann::json())))
        LOG.warn("pipeline %s: ignoring a malformed eyelid calibration", name_.c_str());

    start_session();

    const char *names[3] = {"Lid", "Widen", "Dilation"};
    for (int k = 0; k < 3; k++) {
        left_ids_[k] = deps_.state.add_signal(std::string("LeftEye") + names[k]);
        right_ids_[k] = deps_.state.add_signal(std::string("RightEye") + names[k]);
    }
    if (kit_->has_squint()) {
        squint_ids_[0] = deps_.state.add_signal("LeftEyeSquint");
        squint_ids_[1] = deps_.state.add_signal("RightEyeSquint");
    }
    // The lid value before calibration is for the debug overlay.
    left_raw_id_ = deps_.state.add_signal("_LeftEyeLidRaw");
    right_raw_id_ = deps_.state.add_signal("_RightEyeLidRaw");
    // These signals show the neutral and wide ceiling of the baseline calibrator as raw values.
    const char *cal_names[6] = {"_LeftEyeNeutral",  "_LeftEyeWideRaw",  "_LeftEyeClosedRaw",
                                "_RightEyeNeutral", "_RightEyeWideRaw", "_RightEyeClosedRaw"};
    for (int i = 0; i < 6; i++)
        cal_ids_[i] = deps_.state.add_signal(cal_names[i]);
    if (kit_->has_widen()) {
        widen_raw_ids_[0] = deps_.state.add_signal("_LeftEyeWidenRaw");
        widen_raw_ids_[1] = deps_.state.add_signal("_RightEyeWidenRaw");
    }
    mm_ids_[0] = deps_.state.add_signal("_LeftEyePupilMm");
    mm_ids_[1] = deps_.state.add_signal("_RightEyePupilMm");
    live_ids_[0] = deps_.state.add_signal("_LeftEyePupilLive");
    live_ids_[1] = deps_.state.add_signal("_RightEyePupilLive");
    // The eye kit's pupil before the guard, and each eye's own squint before combine_squint: for recordings only.
    raw_mm_ids_[0] = deps_.state.add_signal("_LeftEyePupilRawMm");
    raw_mm_ids_[1] = deps_.state.add_signal("_RightEyePupilRawMm");
    if (kit_->has_squint()) {
        squint_own_ids_[0] = deps_.state.add_signal("_LeftEyeSquintOwn");
        squint_own_ids_[1] = deps_.state.add_signal("_RightEyeSquintOwn");
    }

    flip_.resize(400 * 400);
    LOG.info("pipeline %s: eye kit, lid + pupil centre (%u px)%s%s and pupil mm from a %u px crop (%u px), %s, on %s, "
             "filters tuned at %.0f updates/s",
             name_.c_str(), kit_->res(), !kit_->has_widen() ? "" : widen_gain_ > 0 ? " + Widen head" : " (Widen head off)",
             kit_->has_squint() ? kit_->has_history() ? " + Squint head + history" : " + Squint head" : "",
             kit_->crop_px(), kit_->crop_res(), kit_->fp16() ? "fp16" : "fp32", source_.c_str(), hz);
    return true;
}

// Make the per-person state again at init and when the wearer puts the headset back on.
void BabbleEye::start_session() {
    calib_.clear();
    openness_.clear();
    trackers_.clear();
    for (int e = 0; e < 2; e++) {
        openness_.emplace_back(openness_params(), lid_filter_);
        calib_.emplace_back(tuned_.count(cfg_.value("calib_window_s", 20.0) * tuned_.ref_hz),
                            tuned_.count(cfg_.value("calib_warmup_s", 3.0) * tuned_.ref_hz), 0.5, 50, tuned_.count(30));
        trackers_.emplace_back(cfg_.value("pupil_gate", 0.4), cfg_.value("pupil_gate_hys", 0.1),
                               int(tuned_.count(cfg_.value("pupil_hold_s", 0.1) * tuned_.ref_hz)),
                               pupil_filter_, cfg_.value("pupil_rate_mm", 0.06), 1, 1);
        trackers_.back().set_guard(pupil_guard());
        trackers_.back().set_outward_sign(e == 0 ? 1 : -1);   // e = 0 is the wearer's right eye.
        lid_euro_[e].reset();
        if (lid_filter_)
            lid_euro_[e].emplace(1, *lid_filter_);
    }
    seed_lids();
    pupil_hold_logged_[0] = pupil_hold_logged_[1] = false;
    for (auto &m : squint_min_)
        m.reset();
    if (kit_)
        kit_->reset_history();
    set_pupil_windows();
    last_capture_ns_ = 0;
    update_rate_.restart();   // The gap before this session is not an update interval.
}

// Starts the eyelid calibrators from the guided calibration, if it is on and fits the openness source that runs now.
// Only the pipeline thread calls this.
void BabbleEye::seed_lids() {
    widen_gain_eye_ = {widen_gain_, widen_gain_};
    {
        std::lock_guard<std::mutex> lock(lid_cal_mutex_);
        const std::string source = native_openness_ ? "native" : "model";
        if (lid_cal_.enabled && lid_cal_.source == source && use_calib_ && baseline_calib_) {
            // The calibration names the wearer's eyes; the module sides follow babble_swap as in process().
            const int view[2] = {babble_swap_ ? 0 : 1, babble_swap_ ? 1 : 0};
            const calib::EyelidCalibration::Eye *eyes[2] = {&lid_cal_.left, &lid_cal_.right};
            int seeded = 0;
            for (int k = 0; k < 2; k++) {
                const auto &e = *eyes[k];
                if (!e.usable())
                    continue;
                if (openness_[size_t(view[k])].seed(e.neutral, e.wide, e.closed))
                    seeded++;
                if (e.widen_head && *e.widen_head > 0)
                    widen_gain_eye_[size_t(view[k])] = std::clamp(*e.widen_head, 0.2, 1.5);
            }
            LOG.info("pipeline %s: eyelids start from the saved calibration (%d of 2 eyes)", name_.c_str(), seeded);
        } else if (lid_cal_.enabled && lid_cal_.source != source) {
            LOG.info("pipeline %s: the saved eyelid calibration is for the %s source, so it is not used",
                     name_.c_str(), lid_cal_.source.c_str());
        }
    }
}

// The gaze of each eye (index 0 = the wearer's right eye) from the gaze pipeline's signals, if fresh.
std::array<std::optional<eye::PupilTracker::Gaze>, 2> BabbleEye::read_gaze() {
    std::array<std::optional<eye::PupilTracker::Gaze>, 2> out{};
    if (deps_.state.count() != gaze_resolved_count_) {   // The gaze pipeline may register its signals later.
        gaze_resolved_count_ = deps_.state.count();
        const char *names[4] = {"_RightEyeYawRawDeg", "_RightEyePitchRawDeg", "_LeftEyeYawRawDeg", "_LeftEyePitchRawDeg"};
        gaze_ids_ok_ = true;
        for (int i = 0; i < 4; i++) {
            bool found = false;
            for (SignalId id = 0; id < gaze_resolved_count_ && !found; id++)
                if (deps_.state.name(id) == names[i]) {
                    gaze_ids_[i] = id;
                    found = true;
                }
            gaze_ids_ok_ = gaze_ids_ok_ && found;
        }
    }
    if (!gaze_ids_ok_)
        return out;
    Signal v[4];
    deps_.state.read(gaze_ids_, v);
    const uint64_t now = mono_ns();
    for (int e = 0; e < 2; e++) {
        const Signal &y = v[2 * e], &p = v[2 * e + 1];
        auto fresh = [&](const Signal &s) { return s.t_ns != 0 && s.t_ns + 300'000'000ull >= now; };
        if (fresh(y) && fresh(p))
            out[e] = eye::PupilTracker::Gaze{y.value, p.value};
    }
    return out;
}

// The squint guard of the pupil trackers, from the settings.
eye::PupilTracker::Guard BabbleEye::pupil_guard() const {
    eye::PupilTracker::Guard g;
    g.lookback_s = std::max(0.0, cfg_.value("pupil_lookback_s", 0.0));
    g.squint_gate = cfg_.value("pupil_squint_gate", 2.0);
    g.recover_s = std::max(0.0, cfg_.value("pupil_recover_s", 0.0));
    g.recover_rate = std::clamp(cfg_.value("pupil_recover_rate", 1.0), 0.05, 1.0);
    g.relative = cfg_.value("pupil_gate_relative", false);
    g.gaze_out_deg = std::max(0.0, cfg_.value("pupil_gaze_out_deg", 0.0));
    g.gaze_down_deg = std::max(0.0, cfg_.value("pupil_gaze_down_deg", 0.0));
    g.gaze_down_max_yaw = cfg_.value("pupil_gaze_down_max_yaw", 10.0);
    g.gaze_out_down_yaw = std::max(0.0, cfg_.value("pupil_gaze_out_down_yaw", 0.0));
    g.gaze_out_down_deg = std::max(0.0, cfg_.value("pupil_gaze_out_down_deg", 0.0));
    g.gaze_hys_deg = std::max(0.0, cfg_.value("pupil_gaze_hys_deg", 2.0));
    g.centre_window_s = std::max(5.0, cfg_.value("pupil_gaze_centre_s", 60.0));
    // The yaw centre is learned; the pitch centre is clamped to this (0 = SteamVR's straight ahead), because many
    // wearers look down for long stretches, which pulled a learned pitch centre 8 to 12 degrees down.
    g.centre_max_pitch_deg = std::clamp(cfg_.value("pupil_gaze_pitch_centre_max_deg", 0.0), 0.0, 12.0);
    return g;
}

// Set the pupil baseline window and the minimum samples for the first baseline, in pupil samples.
void BabbleEye::set_pupil_windows() {
    const size_t window = tuned_.count(cfg_.value("pupil_base_s", 60.0) * tuned_.ref_hz);
    const size_t min = tuned_.count(tuned_.ref_hz);
    for (auto &t : trackers_)
        t.set_base_window(window, min);
}

// Get the baseline calibrator settings, with the update counts for the current rate.
eye::OpennessCalibrator::Params BabbleEye::openness_params() const {
    eye::OpennessCalibrator::Params p;
    p.skip = tuned_.count(1.0 * tuned_.ref_hz);
    p.warmup = tuned_.count(cfg_.value("calib_warmup_s", 2.0) * tuned_.ref_hz);
    p.every = tuned_.count(12);
    p.peak_window = tuned_.count(9);
    p.trough_window = tuned_.count(5);
    p.closed_seed = std::clamp(cfg_.value("closed_seed", p.closed_seed), 0.0, 0.9);
    p.tol = cfg_.value("calib_tol", p.tol);
    p.widen_seed = std::max(0.01, cfg_.value("widen_seed", p.widen_seed));
    p.ceiling_max = std::max(1.0 + p.widen_seed, cfg_.value("widen_ceiling_max", p.ceiling_max));
    p.saturation = cfg_.value("lid_saturation", p.saturation);
    return p;
}

// Convert the frame-count constants for a new update rate and keep the learned state.
void BabbleEye::retune(double hz) {
    tuned_.hz = hz;
    for (auto &c : calib_)
        c.set_timing(tuned_.count(cfg_.value("calib_window_s", 20.0) * tuned_.ref_hz),
                     tuned_.count(cfg_.value("calib_warmup_s", 3.0) * tuned_.ref_hz), tuned_.count(30));
    for (auto &t : trackers_)
        t.set_hold(int(tuned_.count(cfg_.value("pupil_hold_s", 0.1) * tuned_.ref_hz)));
    const auto op = openness_params();
    for (auto &c : openness_)
        c.set_timing(op.skip, op.warmup, op.every, op.peak_window, op.trough_window);
    set_pupil_windows();
    LOG.info("pipeline %s: eye filters tuned for %.0f updates/s", name_.c_str(), hz);
}

bool BabbleEye::set_lid_calibration(const nlohmann::json &value) {
    auto c = calib::EyelidCalibration::from_json(value);
    if (!c)
        return false;
    std::lock_guard<std::mutex> lock(lid_cal_mutex_);
    lid_cal_ = *c;
    lid_cal_json_ = value;
    return true;
}

bool BabbleEye::set_option(const std::string &key, const nlohmann::json &value) {
    if (key == "eyelid_calibration" || key == "eyelid_calibration/enabled") {
        nlohmann::json next;
        {
            std::lock_guard<std::mutex> lock(lid_cal_mutex_);
            next = lid_cal_json_;
        }
        if (key == "eyelid_calibration") {
            next = value;
        } else {
            if (!value.is_boolean())
                return false;
            if (!next.is_object())
                next = nlohmann::json::object();
            next["enabled"] = value;
        }
        if (!set_lid_calibration(next))
            return false;
        lid_reseed_pending_ = true;   // Only the eyelid calibrators start again; tracking carries on.
        LOG.info("pipeline %s: eyelid calibration %s", name_.c_str(), next.value("enabled", false) ? "on" : "off");
        return true;
    }
    if ((key == "combine_widen" || key == "combine_dilation" || key == "combine_squint") && value.is_boolean()) {
        auto &flag = key == "combine_widen" ? combine_widen_ : key == "combine_dilation" ? combine_dilation_ : combine_squint_;
        if (value.get<bool>() != flag.exchange(value.get<bool>()))
            LOG.info("pipeline %s: %s %s", name_.c_str(), key.c_str(), value.get<bool>() ? "on" : "off");
        return true;
    }
    if (key != "openness_source" || !value.is_string() || (value != "model" && value != "native"))
        return false;
    const bool native = value == "native";
    if (native != native_openness_.exchange(native)) {
        reset_pending_ = true;   // The two sources have different scales, so learn the lid reference again.
        LOG.info("pipeline %s: openness from %s", name_.c_str(), native ? "Valve's eye tracker" : "the model");
    }
    update_eye_server_want();
    return true;
}

void BabbleEye::set_tracking(bool on) {
    tracking_on_ = on;
    update_eye_server_want();
    PipelineBase::set_tracking(on);
}

void BabbleEye::update_eye_server_want() {
    if (deps_.eye_server)
        deps_.eye_server->want(EyeServerClient::Openness, native_openness_ && tracking_on_);
}

std::vector<std::pair<SignalId, Signal>> BabbleEye::neutral(uint64_t now) const {
    // Send open, relaxed eyes (the VRCFT defaults) and keep the last dilation value.
    std::vector<std::pair<SignalId, Signal>> out = {{left_ids_[0], {1.0f, 0.0f, now}}, {left_ids_[1], {0.0f, 0.0f, now}},
                                                    {right_ids_[0], {1.0f, 0.0f, now}}, {right_ids_[1], {0.0f, 0.0f, now}}};
    if (kit_ && kit_->has_squint())
        for (SignalId id : squint_ids_)
            out.push_back({id, {0.0f, 0.0f, now}});
    return out;
}

std::array<img::View, 2> BabbleEye::canonical(const StereoFrame &sf) {
    const Frame *frames[2] = {sf.left.get(), sf.right.get()};
    std::array<img::View, 2> views;
    for (int v = 0; v < 2; v++) {
        const Frame &f = *frames[v];
        views[v] = {f.data, f.width, f.height, f.stride};
        if (v == 1) {   // For the "R" pane, rot90(2) and a mirror are the same as a vertical flip.
            if (flip_.size() < size_t(f.width) * f.height)   // Use the frame size, not the default crop.
                flip_.resize(size_t(f.width) * f.height);
            img::flip_vertical(views[v], {flip_.data(), f.width, f.height, f.width});
            views[v] = {flip_.data(), f.width, f.height, f.width};
        }
    }
    return views;
}

void BabbleEye::on_start() { update_eye_server_want(); }

void BabbleEye::on_stop() {
    if (deps_.eye_server)
        deps_.eye_server->want(EyeServerClient::Openness, false);
}

void BabbleEye::process(const StereoFrame &sf) {
    if (reset_pending_.exchange(false)) {
        lid_reseed_pending_ = false;
        start_session();
    }
    if (lid_reseed_pending_.exchange(false)) {
        for (auto &c : openness_)
            c = eye::OpennessCalibrator(openness_params(), lid_filter_);
        seed_lids();
    }
    // Retune after a 10% change in the real update rate, but not more than one time each second.
    update_rate_.tick(sf.capture_ns);
    // The One Euro filters use dt in seconds, which is 0 for the first update.
    const double dt = last_capture_ns_ && sf.capture_ns > last_capture_ns_
                          ? double(sf.capture_ns - last_capture_ns_) / 1e9
                          : 0.0;
    last_capture_ns_ = sf.capture_ns;
    {
        const double measured = update_rate_.hz();
        const double hz = std::fabs(measured - tuned_.ref_hz) < 0.03 * tuned_.ref_hz ? tuned_.ref_hz : measured;
        const uint64_t now = mono_ns();
        if (hz != tuned_.hz && (hz == tuned_.ref_hz || std::fabs(hz - tuned_.hz) > 0.1 * tuned_.hz) &&
            now - last_retune_ns_ > 1000000000ull) {
            retune(hz);
            last_retune_ns_ = now;
        }
    }
    EyeKit::Result kr;
    EyeKit::Timing kt;
    const uint64_t t0 = mono_ns();
    const auto views = canonical(sf);
    if (!kit_->run(views, kr, sf.capture_ns, &kt))
        return;
    preprocess_.add(mono_ns() - t0 - kt.infer1 - kt.prep2 - kt.infer2);   // The flip and the stage 1 resize.
    inference_.add(kt.infer1);
    pupil_preprocess_.add(kt.prep2);
    pupil_inference_.add(kt.infer2);
    std::array<double, 2> lid = kr.lid;
    const std::array<double, 2> &pupil = kr.mm;
    std::optional<std::array<double, 2>> head_widen;   // The output of the Widen head of the eye kit.
    if (kit_->has_widen() && widen_gain_ > 0)
        head_widen = kr.widen;
    if (native_openness_ && deps_.eye_server) {
        // Index e=0 is view 2, which is the right eye of the wearer.
        if (auto s = deps_.eye_server->latest(200000000ull))
            lid = {s->openness[eye_server::kRightEye], s->openness[eye_server::kLeftEye]};
        else
            native_fallback_.add();
    }
    double squint[2] = {0, 0};
    if (kit_->has_squint())
        for (int e = 0; e < 2; e++)
            squint[e] = squint_min_[e].update(sf.capture_ns, std::clamp(kr.squint[e] / squint_gain_, 0.0, 1.0));
    double o[2], lid_out[2], widen[2];
    std::optional<double> dil[2];
    for (int e = 0; e < 2; e++) {
        const double raw = lid[e];
        if (use_calib_ && baseline_calib_) {
            // The OpennessCalibrator applies its own filter.
            const auto r = openness_[e].update(raw, dt);
            o[e] = r.openness;
            lid_out[e] = r.lid;
            widen[e] = r.widen;
            continue;
        }
        // The reference uses a rolling-median neutral, and Widen is the part above it.
        double v = use_calib_ ? calib_[e].update(raw) : raw;
        if (lid_euro_[e])
            v = lid_euro_[e]->apply(v, dt);
        o[e] = std::max(v, 0.0);
        lid_out[e] = std::min(o[e], 1.0);
        widen[e] = std::clamp(o[e] - 1.0, 0.0, 1.0);
    }
    if (head_widen)   // The Widen head replaces the Widen from the openness.
        for (int e = 0; e < 2; e++)
            widen[e] = std::clamp((*head_widen)[e] / widen_gain_eye_[e], 0.0, 1.0);
    std::optional<double> shown_mm[2];
    bool pupil_live[2] = {false, false};
    // The pupil guard gets the average of both eyes' squint: a squint on one side lowers the other lid too, and its
    // own squint value can stay low while its pupil is covered (seen in the Dec 26 recordings).
    const double guard_squint = (squint[0] + squint[1]) / 2;
    const auto gaze = read_gaze();
    for (int e = 0; e < 2; e++) {
        // The tracker gates the pupil on the calibrated openness and holds a recent value through blinks.
        // A squint covers part of the pupil, so the tracker holds the size from before it.
        auto r = trackers_[e].update(o[e], pupil[e], tuned_.k(), dt, squint_both_ ? guard_squint : squint[e], gaze[e]);
        // Log a pupil that stays held, so that a stuck gate shows in the log.
        const auto &tr = trackers_[e];
        if (!pupil_hold_logged_[e] && tr.held_s() > 10) {
            pupil_hold_logged_[e] = true;
            LOG.warn("pipeline %s: pupil of view %d held for 10 s (openness %.2f, relaxed %.2f, squint %.2f, rest %.2f)",
                     name_.c_str(), e, o[e], tr.relaxed().value_or(-1), squint[e], tr.squint_rest().value_or(-1));
        } else if (pupil_hold_logged_[e] && tr.held_s() == 0) {
            pupil_hold_logged_[e] = false;
            LOG.info("pipeline %s: pupil of view %d live again", name_.c_str(), e);
        }
        dil[e] = eye::dilation(r, pupil_gain_);
        shown_mm[e] = r.px;
        pupil_live[e] = r.live;
    }
    const double squint_own[2] = {squint[0], squint[1]};
    if (combine_squint_.load(std::memory_order_relaxed))
        squint[0] = squint[1] = (squint[0] + squint[1]) / 2;
    if (combine_widen_.load(std::memory_order_relaxed))
        widen[0] = widen[1] = (widen[0] + widen[1]) / 2;
    if (combine_dilation_.load(std::memory_order_relaxed)) {
        // If only one eye has a pupil value yet, both eyes use it.
        if (dil[0] && dil[1])
            dil[0] = dil[1] = (*dil[0] + *dil[1]) / 2;
        else
            dil[0] = dil[1] = dil[0] ? dil[0] : dil[1];
    }

    // The module sides follow the avatar, so by default "Left" is view 3 and "Right" is view 2.
    const int left = babble_swap_ ? 0 : 1, right = babble_swap_ ? 1 : 0;
    std::vector<std::pair<SignalId, Signal>> updates;
    auto emit = [&](const std::array<SignalId, 3> &ids, int e) {
        updates.emplace_back(ids[0], Signal{float(lid_out[e]), 1.0f, sf.capture_ns});
        updates.emplace_back(ids[1], Signal{float(widen[e]), 1.0f, sf.capture_ns});
        if (dil[e])   // Send no dilation until the pupil baseline exists, as the reference does.
            updates.emplace_back(ids[2], Signal{float(std::clamp(*dil[e], 0.0, 1.0)), 1.0f, sf.capture_ns});
    };
    emit(left_ids_, left);
    emit(right_ids_, right);
    if (kit_->has_squint()) {
        updates.emplace_back(squint_ids_[0], Signal{float(squint[left]), 1.0f, sf.capture_ns});
        updates.emplace_back(squint_ids_[1], Signal{float(squint[right]), 1.0f, sf.capture_ns});
    }
    if (kit_->has_widen()) {
        updates.emplace_back(widen_raw_ids_[0], Signal{float(kr.widen[left]), 1.0f, sf.capture_ns});
        updates.emplace_back(widen_raw_ids_[1], Signal{float(kr.widen[right]), 1.0f, sf.capture_ns});
    }
    updates.emplace_back(left_raw_id_, Signal{float(lid[left]), 1.0f, sf.capture_ns});
    updates.emplace_back(right_raw_id_, Signal{float(lid[right]), 1.0f, sf.capture_ns});
    if (shown_mm[left])
        updates.emplace_back(mm_ids_[0], Signal{float(*shown_mm[left]), 1.0f, sf.capture_ns});
    if (shown_mm[right])
        updates.emplace_back(mm_ids_[1], Signal{float(*shown_mm[right]), 1.0f, sf.capture_ns});
    updates.emplace_back(raw_mm_ids_[0], Signal{float(pupil[left]), 1.0f, sf.capture_ns});
    updates.emplace_back(raw_mm_ids_[1], Signal{float(pupil[right]), 1.0f, sf.capture_ns});
    if (kit_->has_squint()) {
        updates.emplace_back(squint_own_ids_[0], Signal{float(squint_own[left]), 1.0f, sf.capture_ns});
        updates.emplace_back(squint_own_ids_[1], Signal{float(squint_own[right]), 1.0f, sf.capture_ns});
    }
    updates.emplace_back(live_ids_[0], Signal{pupil_live[left] ? 1.0f : 0.0f, 1.0f, sf.capture_ns});
    updates.emplace_back(live_ids_[1], Signal{pupil_live[right] ? 1.0f : 0.0f, 1.0f, sf.capture_ns});
    if (use_calib_ && baseline_calib_) {
        for (int k = 0; k < 2; k++) {
            const auto &c = openness_[k == 0 ? left : right];
            if (!c.ready())
                continue;
            updates.emplace_back(cal_ids_[3 * k], Signal{float(c.baseline()), 1.0f, sf.capture_ns});
            updates.emplace_back(cal_ids_[3 * k + 1], Signal{float(c.baseline() * c.ceiling()), 1.0f, sf.capture_ns});
            updates.emplace_back(cal_ids_[3 * k + 2], Signal{float(c.baseline() * c.closed()), 1.0f, sf.capture_ns});
        }
    }
    publish(updates);
}

}
