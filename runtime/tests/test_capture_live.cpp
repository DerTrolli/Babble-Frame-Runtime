#include <doctest/doctest.h>

#include "capture/capture_protocol.h"
#include "capture/live_values.h"
#include "state/expression_state.h"

#include <vector>

using namespace babble;
using namespace babble::capture;
using json = nlohmann::json;

namespace {

constexpr uint64_t kMs = 1'000'000;

// The eye signals as babble_eye and steamvr_gaze register them.
struct EyeState {
    ExpressionState state;
    SignalId lid_l, lid_r, raw_l, widen_l, squint_l, mm_l, live_l, live_r, yaw_l, pitch_l, rawmm_l, sqown_l;
    EyeState() {
        lid_l = state.add_signal("LeftEyeLid");
        lid_r = state.add_signal("RightEyeLid");
        raw_l = state.add_signal("_LeftEyeLidRaw");
        widen_l = state.add_signal("LeftEyeWiden");
        squint_l = state.add_signal("LeftEyeSquint");
        mm_l = state.add_signal("_LeftEyePupilMm");
        live_l = state.add_signal("_LeftEyePupilLive");
        live_r = state.add_signal("_RightEyePupilLive");
        yaw_l = state.add_signal("_LeftEyeYawRawDeg");
        pitch_l = state.add_signal("_LeftEyePitchRawDeg");
        rawmm_l = state.add_signal("_LeftEyePupilRawMm");
        sqown_l = state.add_signal("_LeftEyeSquintOwn");
    }
    void eyes(uint64_t t) {
        const std::vector<std::pair<SignalId, Signal>> u = {
            {lid_l, {0.8f, 1, t}},   {lid_r, {0.9f, 1, t}},    {raw_l, {0.7f, 1, t}}, {widen_l, {0.1f, 1, t}},
            {squint_l, {0.2f, 1, t}}, {mm_l, {4.0f, 1, t}},    {live_l, {1.0f, 1, t}}, {live_r, {0.0f, 1, t}},
            {rawmm_l, {3.1f, 1, t}},  {sqown_l, {0.05f, 1, t}}};
        state.update(u);
    }
    void gaze(uint64_t t) {
        const std::vector<std::pair<SignalId, Signal>> u = {{yaw_l, {-3.0f, 1, t}}, {pitch_l, {2.0f, 1, t}}};
        state.update(u);
    }
};

// A backend that records like FakeBackend in test_capture_protocol.cpp and answers live from the state.
struct LiveBackend : Backend {
    LiveValues live_values;
    uint64_t now = 0;
    bool recording = false;
    std::vector<Segment> segments;
    explicit LiveBackend(const ExpressionState &s) : live_values(s) {}
    json hello_info() override { return {{"features", json::array({"live"})}}; }
    Result start(const json &) override { recording = true; return {}; }
    Result segment(const Segment &s) override { segments.push_back(s); return {}; }
    Result stop(const std::string &) override { recording = false; return {}; }
    json status() override { return {{"recording", recording}}; }
    Result queue_upload(const std::string &) override { return Result::fail("unavailable", "no upload"); }
    Result live(const json &) override {
        Result r;
        r.data = live_values.read(now);
        return r;
    }
};

json one(const Connection::Output &o) {
    REQUIRE(o.messages.size() == 1);
    return o.messages[0];
}

}

TEST_CASE("live values: fresh values per eye, null for missing or stale, bool for pupil_live") {
    EyeState e;
    LiveValues lv(e.state);
    const uint64_t t = 1000 * kMs;
    json j = lv.read(t);
    CHECK(j["age_ms"].is_null());   // Nothing has arrived yet.
    CHECK(j["left"]["lid"].is_null());
    e.eyes(t);
    e.gaze(t);
    j = lv.read(t + 20 * kMs);
    CHECK(j["t_ns"] == t + 20 * kMs);
    CHECK(j["age_ms"].get<double>() == doctest::Approx(20));
    CHECK(j["left"]["lid"].get<double>() == doctest::Approx(0.8));
    CHECK(j["right"]["lid"].get<double>() == doctest::Approx(0.9));
    CHECK(j["left"]["lid_raw"].get<double>() == doctest::Approx(0.7));
    CHECK(j["left"]["widen"].get<double>() == doctest::Approx(0.1));
    CHECK(j["left"]["squint"].get<double>() == doctest::Approx(0.2));
    CHECK(j["left"]["pupil_mm"].get<double>() == doctest::Approx(4.0));
    CHECK(j["left"]["pupil_live"] == true);
    CHECK(j["right"]["pupil_live"] == false);
    CHECK(j["left"]["pupil_raw_mm"].get<double>() == doctest::Approx(3.1));   // Raw differs from the shown 4.0.
    CHECK(j["left"]["squint_own"].get<double>() == doctest::Approx(0.05));
    CHECK(j["right"]["pupil_raw_mm"].is_null());
    CHECK(j["left"]["gaze_yaw_deg"].get<double>() == doctest::Approx(-3.0));
    CHECK(j["left"]["gaze_pitch_deg"].get<double>() == doctest::Approx(2.0));
    CHECK(j["right"]["squint"].is_null());       // Never registered.
    CHECK(j["right"]["gaze_yaw_deg"].is_null());  // Not registered here.
    // Stale after 0.5 s.
    j = lv.read(t + 600 * kMs);
    CHECK(j["left"]["lid"].is_null());
    CHECK(j["left"]["gaze_yaw_deg"].is_null());
    CHECK(j["age_ms"].is_null());
}

TEST_CASE("live values: signals registered later are found; reading changes nothing") {
    ExpressionState s;
    LiveValues lv(s);
    CHECK(lv.read(kMs)["left"]["lid"].is_null());
    const SignalId lid = s.add_signal("LeftEyeLid");   // The eye pipeline starts later.
    const std::vector<std::pair<SignalId, Signal>> u = {{lid, {0.5f, 1, 10 * kMs}}};
    s.update(u);
    const auto before = s.snapshot();
    for (int i = 0; i < 2000; i++)   // Fast polling.
        CHECK(lv.read(10 * kMs + i)["left"]["lid"].get<double>() == doctest::Approx(0.5));
    const auto after = s.snapshot();
    CHECK(after.seq == before.seq);
    CHECK(after.signals[lid].value == before.signals[lid].value);
}

TEST_CASE("capture protocol: live works before and during a recording and doesn't change it") {
    EyeState e;
    e.eyes(5 * kMs);
    auto run = [&](bool poll) {
        LiveBackend b(e.state);
        b.now = 10 * kMs;
        Connection c;
        CHECK(one(c.handle_line(R"({"op":"live"})", b))["code"] == "protocol");   // hello first
        Connection c2;
        json h = one(c2.handle_line(R"({"op":"hello","protocol":2})", b));
        CHECK(h["features"] == json::array({"live"}));
        if (poll) {
            json l = one(c2.handle_line(R"({"op":"live","id":7,"something_new":1})", b));   // Unknown fields are fine.
            CHECK(l["op"] == "live");
            CHECK(l["id"] == 7);
            CHECK(l["left"]["lid"].get<double>() == doctest::Approx(0.8));
        }
        one(c2.handle_line(R"({"op":"start","routine":"eye"})", b));
        for (int i = 0; i < 20; i++) {
            if (poll) {
                json l = one(c2.handle_line(R"({"op":"live"})", b));
                CHECK(l["op"] == "live");
                CHECK(b.recording);
            }
            const std::string seg = R"({"op":"segment","label":"s)" + std::to_string(i) +
                                    R"(","start_ns":)" + std::to_string(i * 100) + R"(,"end_ns":)" +
                                    std::to_string(i * 100 + 50) + "}";
            CHECK(c2.handle_line(seg, b).messages.empty());
        }
        if (poll)
            CHECK(one(c2.handle_line(R"({"op":"live","preview":"yes"})", b))["code"] == "bad_request");
        c2.handle_line(R"({"op":"stop"})", b);
        CHECK_FALSE(b.recording);
        return b.segments;
    };
    const auto with = run(true), without = run(false);
    REQUIRE(with.size() == without.size());
    for (size_t i = 0; i < with.size(); i++) {
        CHECK(with[i].label == without[i].label);
        CHECK(with[i].start_ns == without[i].start_ns);
        CHECK(with[i].end_ns == without[i].end_ns);
    }
}

TEST_CASE("capture protocol: a runtime without live answers unavailable") {
    FnBackend b;
    b.on_hello = [] { return json::object(); };
    Connection c;
    one(c.handle_line(R"({"op":"hello","protocol":2})", b));
    CHECK(one(c.handle_line(R"({"op":"live"})", b))["code"] == "unavailable");
}
