#include <doctest/doctest.h>

#include "calib/calibration_session.h"
#include "calib/eyelid_calibration.h"
#include "calib/gaze_fit.h"
#include "model/postprocess/eye_post.h"
#include "model/steamvr_gaze.h"

#include <cmath>
#include <functional>

using namespace babble;
using namespace babble::calib;

namespace {

// A deterministic noise in -1..1.
double noise(int i) { return std::sin(i * 12.9898 + 78.233) * 0.5 + std::sin(i * 4.1414) * 0.5; }

// A wearer whose raw gaze is a distorted version of the true direction: true = A raw + b, so raw = A^-1 (true - b).
struct Wearer {
    Correction truth;   // The correction that the calibration should find.
    double noise_deg = 0.3;
    Angles raw_for(Angles target, int i) const {
        const auto &a = truth.a;
        const double det = a[0] * a[3] - a[1] * a[2];
        const double ty = target.yaw - truth.b[0], tp = target.pitch - truth.b[1];
        return {(a[3] * ty - a[1] * tp) / det + noise_deg * noise(i), (-a[2] * ty + a[0] * tp) / det + noise_deg * noise(i + 7)};
    }
};

Correction gain_error() {
    Correction c;
    c.a = {1.03, 0.0, 0.02, 0.87};   // The vertical overshoot of about 15% that the gaze probe found.
    c.b = {0.8, -1.5};
    return c;
}

constexpr uint64_t kMs = 1000000;

// Runs a gaze session at 60 ticks per second with gaze samples at 30 Hz. The wearer looks at the shown dot.
CalibrationSession run_gaze(const Wearer &left, const Wearer &right, CalibrationSession::Options o,
                            std::function<bool(uint64_t)> menu = nullptr, bool samples = true,
                            std::vector<Tone> *tones = nullptr, std::vector<std::string> *events = nullptr) {
    CalibrationSession s;
    uint64_t now = 1000 * kMs;
    s.start(CalibrationSession::Kind::Gaze, o, now);
    int i = 0;
    for (int tick = 0; tick < 60 * 120 && (s.phase() == CalibrationSession::Phase::WaitMenu || s.active()); tick++) {
        now += 16 * kMs + 667000 * (tick % 3 == 0);
        const bool open = menu ? menu(now) : tick < 30;
        if (samples && tick % 2 == 0 && s.phase() == CalibrationSession::Phase::Running) {
            const auto f = s.frame();
            REQUIRE(f);
            REQUIRE(f->dot);
            const Angles tl = eye_target(*f->dot, o.distance_m, -o.ipd_m / 2);
            const Angles tr = eye_target(*f->dot, o.distance_m, o.ipd_m / 2);
            s.add_gaze({left.raw_for(tl, i), right.raw_for(tr, i + 1000), now});
            i++;
        }
        s.tick(now, open);
        if (tones)
            if (const Tone t = s.take_tone(); t != Tone::None)
                tones->push_back(t);
        if (events)
            if (auto e = s.take_event(); !e.empty())
                events->push_back(e);
    }
    return s;
}

double median_err(const Correction &c, const Wearer &w, double eye_x) {
    std::vector<double> e;
    int i = 5000;
    for (double y = -25; y <= 25; y += 5)
        for (double p = -18; p <= 18; p += 6) {
            const Angles t = eye_target({y, p}, 2.0, eye_x);
            e.push_back(angle_error(c.apply(w.raw_for(t, i++)), t));
        }
    std::sort(e.begin(), e.end());
    return e[e.size() / 2];
}

}

TEST_CASE("gaze fit: the affine fit recovers a known map, and the offset fit a known offset") {
    std::vector<GazePair> pairs;
    const Correction truth = gain_error();
    Wearer w{truth, 0.0};
    for (size_t i = 0; i < kDots13.size(); i++)
        pairs.push_back({w.raw_for(kDots13[i], int(i)), kDots13[i]});
    auto c = fit_affine(pairs);
    REQUIRE(c);
    for (int k = 0; k < 4; k++)
        CHECK(c->a[size_t(k)] == doctest::Approx(truth.a[size_t(k)]).epsilon(1e-9));
    CHECK(c->b[0] == doctest::Approx(truth.b[0]).epsilon(1e-9));
    CHECK(c->b[1] == doctest::Approx(truth.b[1]).epsilon(1e-9));

    // Dots in a line cannot fix an affine map.
    std::vector<GazePair> line;
    for (int i = 0; i < 5; i++)
        line.push_back({{double(i), 0}, {double(i), 0}});
    CHECK_FALSE(fit_affine(line));
    CHECK_FALSE(fit_affine({}));

    const Correction off = fit_offset({{{1, 2}, {3, 1}}, {{-1, 0}, {1, -1}}});
    CHECK(off.b[0] == doctest::Approx(2));
    CHECK(off.b[1] == doctest::Approx(-1));
    CHECK(fit_offset({}).identity());
}

TEST_CASE("gaze fit: choose() picks the simplest model that predicts unseen dots") {
    auto pairs_for = [](const Correction &truth, double noise_deg) {
        std::vector<GazePair> p;
        Wearer w{truth, noise_deg};
        for (size_t i = 0; i < kDots13.size(); i++)
            p.push_back({w.raw_for(kDots13[i], int(i)), kDots13[i]});
        return p;
    };
    SUBCASE("an accurate wearer gets no correction") {
        const auto r = choose(pairs_for(Correction{}, 0.3));
        CHECK(r.model == "none");
        CHECK(r.correction.identity());
    }
    SUBCASE("a pure offset gets an offset") {
        Correction t;
        t.b = {2.0, -1.0};
        const auto r = choose(pairs_for(t, 0.3));
        CHECK(r.model == "offset");
        CHECK(r.correction.b[0] == doctest::Approx(2.0).epsilon(0.1));
        CHECK(r.expected_median_deg < r.raw_median_deg);
    }
    SUBCASE("a gain error gets an affine map") {
        const auto r = choose(pairs_for(gain_error(), 0.3));
        CHECK(r.model == "affine");
        CHECK(r.expected_median_deg < 0.6);
        CHECK(r.raw_median_deg > 1.5);
    }
    SUBCASE("a dot that was not looked at is dropped") {
        auto p = pairs_for(gain_error(), 0.2);
        p[5].raw = {p[5].target.yaw + 20, p[5].target.pitch - 12};
        const auto r = choose(p);
        CHECK(r.dropped == 1);
        CHECK(r.model == "affine");
        CHECK(r.correction.plausible());
    }
    SUBCASE("too few dots") {
        CHECK(choose({}).model == "none");
        auto p = pairs_for(gain_error(), 0.2);
        p.resize(4);   // An affine map needs 6 dots, so at most an offset.
        CHECK(choose(p).model != "affine");
    }
}

TEST_CASE("gaze fit: implausible corrections are rejected") {
    Correction c;
    CHECK(c.plausible());
    c.a[0] = -1;   // A mirrored axis.
    CHECK_FALSE(c.plausible());
    c = {};
    c.b[1] = 20;
    CHECK_FALSE(c.plausible());
    c = {};
    c.a[1] = std::nan("");
    CHECK_FALSE(c.plausible());

    CHECK(Correction::from_json(gain_error().to_json()));
    CHECK_FALSE(Correction::from_json(nlohmann::json{{"a", {1, 0, 0}}, {"b", {0, 0}}}));
    CHECK_FALSE(Correction::from_json(nlohmann::json{{"a", {3, 0, 0, 1}}, {"b", {0, 0}}}));
    CHECK_FALSE(Correction::from_json(nlohmann::json{{"a", {1, 0, 0, 1}}, {"b", {"x", 0}}}));
    CHECK_FALSE(Correction::from_json(42));
}

TEST_CASE("gaze fit: robust_point takes the steady gaze and rejects a saccade") {
    std::vector<Angles> steady;
    for (int i = 0; i < 10; i++)
        steady.push_back({5 + 0.3 * noise(i), -3 + 0.3 * noise(i + 3)});
    steady.push_back({25, 10});   // One blink sample.
    auto p = robust_point(steady);
    REQUIRE(p);
    CHECK(p->yaw == doctest::Approx(5).epsilon(0.1));
    CHECK(p->pitch == doctest::Approx(-3).epsilon(0.1));

    std::vector<Angles> saccade;
    for (int i = 0; i < 10; i++)
        saccade.push_back({i < 5 ? 0.0 : 15.0, 0});
    CHECK_FALSE(robust_point(saccade));
    CHECK_FALSE(robust_point({{0, 0}, {0, 0}}));
}

TEST_CASE("gaze fit: eye targets include the parallax of each eye, as steamvr_gaze does") {
    const double ipd = 0.063, d = 2.0;
    const Angles l = eye_target({0, 0}, d, -ipd / 2), r = eye_target({0, 0}, d, ipd / 2);
    CHECK(l.yaw == doctest::Approx(std::atan2(ipd / 2, d) * 180 / M_PI));
    CHECK(r.yaw == doctest::Approx(-l.yaw));
    // The same point through steamvr_gaze's own conversion gives the same angles.
    const Angles dot{20, -10};
    const double x = d * std::tan(20 * M_PI / 180), y = d * std::tan(-10 * M_PI / 180);
    auto g = gaze::convert_deg(x, y, -d, ipd, false, {});
    REQUIRE(g);
    CHECK((*g)[0] == doctest::Approx(eye_target(dot, d, -ipd / 2).yaw));
    CHECK((*g)[1] == doctest::Approx(eye_target(dot, d, ipd / 2).yaw));
    CHECK((*g)[2] == doctest::Approx(eye_target(dot, d, 0).pitch));
}

TEST_CASE("steamvr_gaze: the degree helpers match the scaled conversions") {
    auto s = gaze::convert(0.5, 0.3, -1.0, 0.063, 45, false, {1, 2, 3});
    auto d = gaze::convert_deg(0.5, 0.3, -1.0, 0.063, false, {1, 2, 3});
    REQUIRE(s);
    REQUIRE(d);
    for (int i = 0; i < 3; i++)
        CHECK((*s)[size_t(i)] == doctest::Approx(gaze::scale_deg((*d)[size_t(i)], 45, gaze::Scaling::Angle)));
    auto f = gaze::from_direction(-0.2, 0.1, -0.9, 45, true, {}, gaze::Scaling::Tangent);
    auto fd = gaze::direction_deg(-0.2, 0.1, -0.9, true, {});
    REQUIRE(f);
    REQUIRE(fd);
    CHECK((*f)[0] == doctest::Approx(gaze::scale_deg((*fd)[0], 45, gaze::Scaling::Tangent)));
    CHECK((*f)[1] == doctest::Approx(gaze::scale_deg((*fd)[1], 45, gaze::Scaling::Tangent)));
}

TEST_CASE("steamvr_gaze: the calibration setting parses and rejects bad values") {
    auto none = gaze::Calibration::from_json(nullptr);
    REQUIRE(none);
    CHECK_FALSE(none->enabled);
    auto on = gaze::Calibration::from_json({{"enabled", true}, {"left", gain_error().to_json()}});
    REQUIRE(on);
    CHECK(on->enabled);
    CHECK(on->left.a[3] == doctest::Approx(0.87));
    CHECK(on->right.identity());
    CHECK_FALSE(gaze::Calibration::from_json({{"enabled", "yes"}}));
    CHECK_FALSE(gaze::Calibration::from_json({{"enabled", true}, {"left", {{"a", {9, 0, 0, 1}}, {"b", {0, 0}}}}}));
    CHECK_FALSE(gaze::Calibration::from_json("x"));
}

TEST_CASE("calibration session: a gaze run finds each eye's correction") {
    Wearer left{gain_error(), 0.3};
    Correction rc = gain_error();
    rc.b = {-1.2, -2.0};   // The right eye is worse, as on the user's Frame.
    rc.a[3] = 0.84;
    Wearer right{rc, 0.4};
    CalibrationSession::Options o;
    o.created = "2026-12-14T02:00:00";
    auto s = run_gaze(left, right, o);
    REQUIRE(s.phase() == CalibrationSession::Phase::Done);
    auto r = s.take_result();
    REQUIRE(r);
    CHECK_FALSE(s.take_result());   // Only once.
    CHECK((*r)["enabled"] == true);
    CHECK((*r)["created"] == "2026-12-14T02:00:00");
    CHECK((*r)["left"]["model"] == "affine");
    CHECK((*r)["right"]["model"] == "affine");
    CHECK((*r)["left"]["dots"] == 13);
    // The saved value is a valid setting, and it makes the gaze better on directions that were not dots.
    auto cal = gaze::Calibration::from_json(*r);
    REQUIRE(cal);
    CHECK(median_err(cal->left, left, -o.ipd_m / 2) < 0.5 * median_err(Correction{}, left, -o.ipd_m / 2));
    CHECK(median_err(cal->right, right, o.ipd_m / 2) < 0.5 * median_err(Correction{}, right, o.ipd_m / 2));
    CHECK(s.status().find("Done") == 0);
}

TEST_CASE("calibration session: the Steam menu gates the start and cancels a run") {
    CalibrationSession::Options o;
    SUBCASE("waits while the menu is open, then counts down") {
        CalibrationSession s;
        s.start(CalibrationSession::Kind::Gaze, o, 0);
        s.tick(1000 * kMs, true);
        CHECK(s.phase() == CalibrationSession::Phase::WaitMenu);
        REQUIRE(s.frame());
        CHECK(s.frame()->title == "Close the Steam menu");
        s.tick(2000 * kMs, false);
        CHECK(s.phase() == CalibrationSession::Phase::Countdown);
        s.tick(2500 * kMs, true);   // Opened again during the countdown.
        CHECK(s.phase() == CalibrationSession::Phase::WaitMenu);
    }
    SUBCASE("opening the menu during the run cancels it without a result") {
        Wearer w{gain_error(), 0.3};
        auto s = run_gaze(w, w, o, [](uint64_t now) { return now > 1000 * kMs + 8000 * kMs; });
        CHECK(s.phase() == CalibrationSession::Phase::Cancelled);
        CHECK_FALSE(s.take_result());
        CHECK_FALSE(s.frame());
    }
    SUBCASE("the menu staying open times out") {
        CalibrationSession s;
        o.timeout_menu_s = 5;
        s.start(CalibrationSession::Kind::Gaze, o, 0);
        s.tick(6000 * kMs, true);
        CHECK(s.phase() == CalibrationSession::Phase::Failed);
    }
    SUBCASE("cancel() from the page") {
        CalibrationSession s;
        s.start(CalibrationSession::Kind::Lids, o, 0);
        CHECK(s.active());
        s.cancel(1);
        CHECK(s.phase() == CalibrationSession::Phase::Cancelled);
    }
}

TEST_CASE("calibration session: a gaze run without steady gaze fails and changes nothing") {
    Wearer w{Correction{}, 0.3};
    auto s = run_gaze(w, w, {}, nullptr, false);
    CHECK(s.phase() == CalibrationSession::Phase::Failed);
    CHECK_FALSE(s.take_result());
    CHECK(s.status().find("Too few dots") == 0);
    CHECK(s.take_tone() == Tone::Error);
}

namespace {

// Runs an eyelid session. level(step, t) gives the raw lid of the wearer in each step.
CalibrationSession run_lids(std::function<double(int step, double t, int eye)> level, bool widen = true) {
    CalibrationSession s;
    CalibrationSession::Options o;
    o.openness_source = "model";
    uint64_t now = 0;
    s.start(CalibrationSession::Kind::Lids, o, now);
    int i = 0;
    double step_start = 0;
    std::string last_title;
    for (int tick = 0; tick < 60 * 60 && (s.phase() == CalibrationSession::Phase::WaitMenu || s.active()); tick++) {
        now += 16 * kMs;
        s.tick(now, false);
        if (s.phase() != CalibrationSession::Phase::Running)
            continue;
        const auto f = s.frame();
        REQUIRE(f);
        const int step = f->title.find("Relax") != std::string::npos ? 0 : f->title.find("wide") != std::string::npos ? 1 : 2;
        const std::string key = std::to_string(step);
        if (key != last_title) {
            last_title = key;
            step_start = double(now) * 1e-9;
        }
        if (tick % 2 == 0) {
            const double t = double(now) * 1e-9 - step_start;
            LidSample ls{level(step, t, 0) + 0.01 * noise(i), level(step, t, 1) + 0.01 * noise(i + 3), std::nullopt, std::nullopt, 0};
            if (widen) {
                ls.widen_left = step == 1 ? 0.6 : 0.1;
                ls.widen_right = step == 1 ? 0.5 : 0.1;
            }
            ls.t_ns = now;
            s.add_lid(ls);
            i++;
        }
    }
    return s;
}

}

TEST_CASE("calibration session: an eyelid run measures relaxed, wide and closed for each eye") {
    auto s = run_lids([](int step, double t, int eye) {
        const double neutral = eye == 0 ? 0.80 : 0.75;
        if (step == 0)
            return std::fmod(t, 1.5) < 0.1 ? 0.1 : neutral;   // Blinks while relaxed are ignored.
        if (step == 1)
            return neutral * 1.3;
        return t < 2.3 ? neutral : 0.18;   // Closed a little after the tone, as a person does.
    });
    REQUIRE(s.phase() == CalibrationSession::Phase::Done);
    auto r = s.take_result();
    REQUIRE(r);
    CHECK((*r)["source"] == "model");
    CHECK((*r)["left"]["neutral"].get<double>() == doctest::Approx(0.80).epsilon(0.03));
    CHECK((*r)["right"]["neutral"].get<double>() == doctest::Approx(0.75).epsilon(0.03));
    CHECK((*r)["left"]["wide"].get<double>() == doctest::Approx(1.04).epsilon(0.04));
    CHECK((*r)["left"]["closed"].get<double>() == doctest::Approx(0.18).epsilon(0.1));
    CHECK((*r)["left"]["widen_head"].get<double>() == doctest::Approx(0.6).epsilon(0.02));
    auto cal = EyelidCalibration::from_json(*r);
    REQUIRE(cal);
    CHECK(cal->enabled);
    CHECK(cal->left.usable());
    CHECK(cal->right.usable());
}

TEST_CASE("calibration session: eyelids that never read closed fail; no wider is kept as unknown") {
    auto s = run_lids([](int step, double, int) { return step == 1 ? 0.8 : 0.8; }, false);
    CHECK(s.phase() == CalibrationSession::Phase::Failed);
    CHECK_FALSE(s.take_result());

    auto w = run_lids([](int step, double t, int) { return step == 2 && t > 2.3 ? 0.1 : 0.8; }, false);
    REQUIRE(w.phase() == CalibrationSession::Phase::Done);
    auto r = w.take_result();
    REQUIRE(r);
    CHECK((*r)["left"]["wide"].is_null());
    CHECK((*r)["left"]["widen_head"].is_null());
    CHECK(EyelidCalibration::from_json(*r));
}

TEST_CASE("calibration session: no eyelid data fails at once") {
    CalibrationSession s;
    s.start(CalibrationSession::Kind::Lids, {}, 0);
    uint64_t now = 0;
    for (int i = 0; i < 1500 && (s.active()); i++)
        s.tick(now += 16 * kMs, false);
    CHECK(s.phase() == CalibrationSession::Phase::Failed);
    CHECK(s.status().find("No eyelid data") == 0);
}

TEST_CASE("eyelid calibration setting parses and rejects unusable levels") {
    CHECK(EyelidCalibration::from_json(nullptr));
    CHECK_FALSE(EyelidCalibration::from_json(nullptr)->enabled);
    const nlohmann::json ok = {{"enabled", true},
                               {"source", "native"},
                               {"left", {{"neutral", 0.8}, {"closed", 0.2}, {"wide", 1.0}, {"widen_head", nullptr}}},
                               {"right", {{"neutral", 0.7}, {"closed", 0.1}, {"wide", nullptr}}}};
    auto c = EyelidCalibration::from_json(ok);
    REQUIRE(c);
    CHECK(c->source == "native");
    CHECK(c->left.wide);
    CHECK_FALSE(c->right.wide);
    auto bad = ok;
    bad["left"]["closed"] = 0.9;   // Closed above relaxed.
    CHECK_FALSE(EyelidCalibration::from_json(bad));
    bad = ok;
    bad["left"]["wide"] = 0.5;
    CHECK_FALSE(EyelidCalibration::from_json(bad));
    CHECK_FALSE(EyelidCalibration::from_json({{"enabled", true}}));
    CHECK_FALSE(EyelidCalibration::from_json({{"enabled", 1}}));
}

TEST_CASE("OpennessCalibrator::seed starts from the calibrated levels and holds them") {
    eye::OpennessCalibrator::Params p;
    p.closed_seed = 0.3;
    eye::OpennessCalibrator c(p);
    CHECK_FALSE(c.seed(0.8, std::nullopt, 0.9));   // Closed above relaxed.
    CHECK_FALSE(c.seed(0.8, 0.7, 0.2));            // Wide below relaxed.
    CHECK_FALSE(c.ready());
    REQUIRE(c.seed(0.8, 1.04, 0.2));
    CHECK(c.ready());
    CHECK(c.seeded());
    // No warm-up: the first update already uses the levels.
    CHECK(c.update(0.8, 0).lid == doctest::Approx(1.0).epsilon(0.02));
    CHECK(c.update(0.2, 0.011).lid == doctest::Approx(0.0).epsilon(0.02));
    // Many shallow closes would teach the learner a higher closed level; the seeded level stays.
    for (int k = 0; k < 20; k++) {
        for (int i = 0; i < 20; i++)
            c.update(0.35, 0.011);
        for (int i = 0; i < 40; i++)
            c.update(0.8, 0.011);
    }
    CHECK(c.closed() == doctest::Approx(0.25).epsilon(0.05));
    // Wide reaches full Widen, and the ceiling does not grow past the calibration.
    eye::OpennessCalibrator::Out o;
    for (int i = 0; i < 30; i++)
        o = c.update(1.04, 0.011);
    CHECK(o.widen == doctest::Approx(1.0).epsilon(0.05));
    for (int i = 0; i < 60; i++)
        c.update(1.3, 0.011);
    CHECK(c.ceiling() == doctest::Approx(1.3).epsilon(0.05));
}

TEST_CASE("calibration session: instructions come before the run, and the run shows only cues") {
    CalibrationSession::Options o;
    SUBCASE("gaze: the intro explains, then only the dot shows, a little below straight ahead") {
        CalibrationSession s;
        s.start(CalibrationSession::Kind::Gaze, o, 0);
        s.tick(10 * kMs, false);
        REQUIRE(s.phase() == CalibrationSession::Phase::Countdown);
        auto f = s.frame();
        REQUIRE(f);
        CHECK(f->title.find("starts in 6") != std::string::npos);
        CHECK(f->body.find("nothing to read") != std::string::npos);
        s.tick(10 * kMs + uint64_t(o.countdown_s * 1000) * kMs, false);
        REQUIRE(s.phase() == CalibrationSession::Phase::Running);
        f = s.frame();
        REQUIRE(f);
        CHECK(f->title.empty());
        CHECK(f->body.empty());
        REQUIRE(f->dot);
        CHECK(f->dot->pitch == doctest::Approx(o.layout_pitch_deg));
    }
    SUBCASE("eyelids: each action counts down, then starts with a tone") {
        CalibrationSession s;
        s.start(CalibrationSession::Kind::Lids, o, 0);
        uint64_t now = 10 * kMs;
        s.tick(now, false);
        now += uint64_t(o.countdown_s * 1000) * kMs;
        s.tick(now, false);
        REQUIRE(s.phase() == CalibrationSession::Phase::Running);
        CHECK(s.take_tone() == Tone::None);   // No tone until the first action starts.
        CHECK(s.frame()->title == "Relax in 2");
        now += 1100 * kMs;
        s.tick(now, false);
        CHECK(s.frame()->title == "Relax in 1");
        CHECK(s.take_tone() == Tone::None);
        now += 1000 * kMs;
        s.tick(now, false);
        CHECK(s.frame()->title == "Relax");
        CHECK(s.take_tone() == Tone::Step);
        s.tick(now + 16 * kMs, false);
        CHECK(s.take_tone() == Tone::None);   // One tone per action.
    }
}

TEST_CASE("calibration session: a gaze run beeps only at start and end, and logs why a countdown restarts") {
    Wearer left{gain_error(), 0.3}, right{gain_error(), 0.3};
    CalibrationSession::Options o;
    std::vector<Tone> tones;
    std::vector<std::string> events;
    // The menu is open at first, closes, opens again 2 s into the countdown, then stays closed.
    const uint64_t t0 = 1000 * kMs;
    auto menu = [&](uint64_t now) { return now < t0 + 500 * kMs || (now > t0 + 2500 * kMs && now < t0 + 3000 * kMs); };
    auto s = run_gaze(left, right, o, menu, true, &tones, &events);
    REQUIRE(s.phase() == CalibrationSession::Phase::Done);
    // One tone when the dots start and one at the end; none per dot, because the moving dot is the cue.
    REQUIRE(tones.size() == 2);
    CHECK(tones[0] == Tone::Step);
    CHECK(tones[1] == Tone::Done);
    int resets = 0;
    for (const auto &e : events)
        resets += e.rfind("countdown reset", 0) == 0;
    CHECK(resets == 1);
    REQUIRE_FALSE(events.empty());
    CHECK(events.front() == "waiting for the Steam menu to close");
    CHECK(events.back() == "running");
}

TEST_CASE("steamvr_gaze: the gaze correction is retired; a saved one still parses but is never applied") {
    CHECK_FALSE(gaze::kCalibrationApplies);
    auto c = gaze::Calibration::from_json(nlohmann::json{{"enabled", true}, {"left", {{"a", {1, 0, 0, 1}}, {"b", {-9.9, 0.6}}}}});
    CHECK(c);   // Old settings stay readable, so nothing fails at start.
}
