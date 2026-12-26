#include "calib/calibration_runner.h"

#include "core/clock.h"
#include "core/log.h"
#include "platform/process.h"
#include "platform/steamvr_client.h"
#include "ui/canvas.h"
#include "ui/font.h"

#include <openvr.h>

// A private copy of stb_image_write, as camera_stream_sink.cpp has, because that one is static too.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#pragma GCC diagnostic pop

#include <cmath>
#include <cstdio>
#include <fstream>
#include <list>
#include <map>
#include <unistd.h>
#include <vector>

namespace {
const babble::log::Logger LOG("calib");
}

namespace babble::calib {

namespace {

constexpr int kW = kOverlayW, kH = kOverlayH;
constexpr double kHalfFovDeg = kOverlayHalfFovDeg;
constexpr double kDotDeg = 1.1;                // The radius of a full-size dot.
constexpr const char *kKey = "babble.calibration", *kDotKey = "babble.calibration.dot";

// Writes a short sine tone as a 16-bit mono WAV file.
bool write_tone(const std::filesystem::path &path, std::initializer_list<std::pair<double, double>> notes) {
    const int rate = 22050;
    std::vector<int16_t> pcm;
    for (auto [hz, seconds] : notes) {
        const int n = int(seconds * rate);
        for (int i = 0; i < n; i++) {
            const double t = double(i) / rate;
            const double env = std::min(1.0, std::min(t, seconds - t) / 0.01);   // 10 ms fades against clicks.
            pcm.push_back(int16_t(std::sin(2 * M_PI * hz * t) * env * 9000));
        }
    }
    std::ofstream f(path, std::ios::binary);
    if (!f)
        return false;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char *>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char *>(&v), 2); };
    const uint32_t bytes = uint32_t(pcm.size() * 2);
    f.write("RIFF", 4);
    u32(36 + bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(rate);
    u32(rate * 2);
    u16(2);
    u16(16);
    f.write("data", 4);
    u32(bytes);
    f.write(reinterpret_cast<const char *>(pcm.data()), bytes);
    return bool(f);
}

}

struct CalibrationRunner::Impl {
    SteamVrClient *vr = nullptr;
    ExpressionState *state = nullptr;
    ThreadSpec thread;
    Options options;

    mutable std::mutex mutex;   // Guards the members up to the line below.
    CalibrationSession session;
    std::optional<std::pair<CalibrationSession::Kind, CalibrationSession::Options>> pending;
    bool cancel_pending = false;
    std::optional<std::pair<CalibrationSession::Kind, nlohmann::json>> result;
    std::string gaze_status, lids_status;
    // Only the runner thread uses the members below.

    std::array<SignalId, 4> gaze_ids{};
    std::array<SignalId, 4> lid_ids{};   // _LeftEyeLidRaw, _RightEyeLidRaw, _LeftEyeWidenRaw, _RightEyeWidenRaw.
    std::array<uint64_t, 2> last_t{};    // The last gaze and lid sample times.

    ui::Font regular, medium;
    ui::Canvas canvas{kW, kH};
    // Overlays with images from files, as the gaze dot tests found safe on the Frame. Each distinct screen of text
    // gets its own overlay, loaded once from its own file and then switched by show and hide: SteamVR caches images
    // by path, so rewriting a file shows a stale image, and every reload blinks. The dot is one small overlay that
    // moves and scales by its transform. A second Vulkan uploader in the process made vrclient crash in the Babble
    // tab's SetOverlayTexture, and SetOverlayRaw crashed vrcompositor, so neither is used here.
    uint64_t dot_overlay = 0, overlay_connection = 0;
    std::map<std::string, uint64_t> panels;   // By title and body.
    int panel_seq = 0;
    uint64_t current_panel = 0, previous_panel = 0, previous_hide_at = 0;
    bool visible = false;
    std::optional<Angles> drawn_dot;
    float drawn_scale = -1;
    bool dot_file_ready = false;
    uint64_t panel_for(const std::string &title, const std::string &body);
    uint64_t menu_checked = 0;
    bool menu_cached = true;
    uint64_t end_until = 0;               // Show the end screen until this time.
    DisplayFrame end_frame;

    std::list<Process> players;
    std::optional<std::string> player;   // pw-play, paplay or aplay.
    bool tones_ready = false;

    double distance_m = 2.0;

    void read_samples(CalibrationSession &s);
    bool menu_open();
    bool create();
    bool show(const DisplayFrame &f);
    void hide();
    void destroy();
    std::filesystem::path file(const char *name) const { return options.sounds_dir.parent_path() / "calibration" / name; }
    void play(Tone t);
};

CalibrationRunner::CalibrationRunner() : impl_(std::make_unique<Impl>()) {}

CalibrationRunner::~CalibrationRunner() { stop(); }

void CalibrationRunner::start(SteamVrClient &vr, ExpressionState &state, ThreadSpec thread, Options options) {
    if (thread_.joinable())
        return;
    auto &m = *impl_;
    m.vr = &vr;
    m.state = &state;
    m.thread = thread;
    m.options = std::move(options);
    const char *gaze[4] = {"_LeftEyeYawRawDeg", "_LeftEyePitchRawDeg", "_RightEyeYawRawDeg", "_RightEyePitchRawDeg"};
    const char *lids[4] = {"_LeftEyeLidRaw", "_RightEyeLidRaw", "_LeftEyeWidenRaw", "_RightEyeWidenRaw"};
    for (int i = 0; i < 4; i++) {
        m.gaze_ids[i] = state.add_signal(gaze[i]);
        m.lid_ids[i] = state.add_signal(lids[i]);
    }
    if (!m.regular.loaded())
        m.regular.load(m.options.fonts_dir / "NotoSans-Regular.ttf");
    if (!m.medium.loaded())
        m.medium.load(m.options.fonts_dir / "NotoSans-Medium.ttf");
    stop_ = false;
    thread_ = start_thread(thread, [this] { run(); });
}

void CalibrationRunner::stop() {
    stop_ = true;
    if (thread_.joinable())
        thread_.join();
}

void CalibrationRunner::release_gpu() {}   // The overlays use image files, so there are no GPU objects.

void CalibrationRunner::request(CalibrationSession::Kind kind, CalibrationSession::Options options) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->session.active() || impl_->pending)
        return;
    impl_->pending.emplace(kind, std::move(options));
    impl_->cancel_pending = false;
}

void CalibrationRunner::cancel() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->pending.reset();
    impl_->cancel_pending = true;
}

CalibrationRunner::Snapshot CalibrationRunner::snapshot() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    Snapshot s;
    const auto &se = impl_->session;
    s.active = se.active() || impl_->pending.has_value();
    s.kind = impl_->pending ? impl_->pending->first : se.kind();
    s.phase = impl_->pending ? CalibrationSession::Phase::WaitMenu : se.phase();
    s.status = se.status();
    s.gaze_status = impl_->gaze_status;
    s.lids_status = impl_->lids_status;
    if (impl_->pending)
        (s.kind == CalibrationSession::Kind::Gaze ? s.gaze_status : s.lids_status) = "Close the Steam menu to start.";
    return s;
}

std::optional<std::pair<CalibrationSession::Kind, nlohmann::json>> CalibrationRunner::take_result() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto r = std::move(impl_->result);
    impl_->result.reset();
    return r;
}

void CalibrationRunner::set_status(CalibrationSession::Kind kind, const std::string &status) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    (kind == CalibrationSession::Kind::Gaze ? impl_->gaze_status : impl_->lids_status) = status;
}

void CalibrationRunner::Impl::read_samples(CalibrationSession &s) {
    Signal g[4], l[4];
    state->read(gaze_ids, g);
    state->read(lid_ids, l);
    if (g[0].t_ns && g[0].t_ns != last_t[0] && g[2].t_ns == g[0].t_ns) {
        last_t[0] = g[0].t_ns;
        s.add_gaze({{g[0].value, g[1].value}, {g[2].value, g[3].value}, g[0].t_ns});
    }
    if (l[0].t_ns && l[0].t_ns != last_t[1]) {
        last_t[1] = l[0].t_ns;
        LidSample ls{l[0].value, l[1].value, std::nullopt, std::nullopt, l[0].t_ns};
        if (l[2].t_ns == l[0].t_ns) {   // The Widen head exists and sent with this frame.
            ls.widen_left = l[2].value;
            ls.widen_right = l[3].value;
        }
        s.add_lid(ls);
    }
}

bool CalibrationRunner::Impl::menu_open() {
    // Ask SteamVR at most 10 times per second.
    const uint64_t now = mono_ns();
    if (now - menu_checked < 100000000ull)
        return menu_cached;
    menu_checked = now;
    bool open = true;
    const bool ours = dot_overlay && overlay_connection == vr->connection();
    if (!vr->with_vr([&] {
            auto *ov = vr::VROverlay();
            open = ov->IsDashboardVisible();
            // Nothing here needs the overlay events, but read them so that their queues do not fill up.
            vr::VREvent_t e;
            for (uint64_t h : {current_panel, dot_overlay})
                for (int i = 0; ours && h && i < 32 && ov->PollNextOverlayEvent(h, &e, sizeof(e)); i++) {
                }
        }))
        open = true;
    menu_cached = open;
    return open;
}

void render_frame(ui::Canvas &canvas, const ui::Font &regular, const ui::Font &medium, const DisplayFrame &f,
                  double distance_m) {
    using ui::Color;
    canvas.clear(Color::hex(0x0b0e14, 236));
    const double w_m = 2 * distance_m * std::tan(kHalfFovDeg * M_PI / 180);
    const double px_per_m = kW / w_m;
    auto to_px = [&](Angles a) {
        return std::pair<float, float>{float(kW / 2.0 + distance_m * std::tan(a.yaw * M_PI / 180) * px_per_m),
                                       float(kH / 2.0 - distance_m * std::tan(a.pitch * M_PI / 180) * px_per_m)};
    };
    // The text sits a little below the dot at the start, where the eyes rest, and never at the top of the view.
    auto centred = [&](const ui::Font &font, const std::string &text, float px, float y, Color c) {
        if (!font.loaded())
            return;
        font.draw(canvas, (kW - font.measure(text, px)) / 2, y, text, px, c);
    };
    const float home_y = to_px({0, -5}).second;
    float ty = home_y + 110;
    if (f.dot && f.dot->pitch < -12 && std::fabs(f.dot->yaw) < 20)
        ty = home_y - 160;   // Keep clear of a low dot.
    if (!f.title.empty()) {
        centred(medium, f.title, 44, ty, Color::hex(0xffffff));
        ty += 52;
    }
    for (size_t at = 0; at <= f.body.size() && !f.body.empty();) {
        const size_t nl = std::min(f.body.find('\n', at), f.body.size());
        centred(regular, f.body.substr(at, nl - at), 26, ty, Color::hex(0xb8c0cc));
        ty += 36;
        at = nl + 1;
    }
    if (f.dot) {
        auto [x, y] = to_px(*f.dot);
        const float r = float(distance_m * std::tan(kDotDeg * M_PI / 180) * px_per_m) * std::max(0.2f, f.dot_scale);
        canvas.fill_circle(x, y, r, Color::hex(0xffaa1e));
        canvas.fill_circle(x, y, r * 0.7f, Color::hex(0xffffff));
        canvas.fill_circle(x, y, std::max(2.5f, r * 0.18f), Color::hex(0x000000));
    }
    if (f.progress > 0) {
        const ui::Rect bar{kW * 0.3f, kH * 0.9f, kW * 0.4f, 8};
        canvas.fill_rect(bar, Color::hex(0x2a3140), 4);
        canvas.fill_rect({bar.x, bar.y, bar.w * std::clamp(f.progress, 0.f, 1.f), bar.h}, Color::hex(0xffaa1e), 4);
    }
}

bool CalibrationRunner::Impl::create() {
    if (dot_overlay && overlay_connection == vr->connection())
        return true;
    // A new SteamVR connection has none of the old handles.
    dot_overlay = current_panel = previous_panel = 0;
    panels.clear();
    visible = false;
    drawn_dot.reset();
    drawn_scale = -1;
    std::error_code ec;
    const auto dir = file("x").parent_path();
    std::filesystem::create_directories(dir, ec);
    if (!dot_file_ready) {
        // Remove the panel images of earlier runs; each run writes new names.
        for (const auto &e : std::filesystem::directory_iterator(dir, ec))
            if (e.path().filename().string().starts_with("panel_"))
                std::filesystem::remove(e.path(), ec);
        // An orange dot with a white ring and a black centre to fixate on.
        constexpr int n = 128;
        ui::Canvas dot(n, n);
        dot.clear(ui::Color::hex(0x000000, 0));
        dot.fill_circle(n / 2.f, n / 2.f, n / 2.f - 1, ui::Color::hex(0xffaa1e));
        dot.fill_circle(n / 2.f, n / 2.f, (n / 2.f - 1) * 0.7f, ui::Color::hex(0xffffff));
        dot.fill_circle(n / 2.f, n / 2.f, (n / 2.f - 1) * 0.18f, ui::Color::hex(0x000000));
        dot_file_ready = stbi_write_png(file("dot.png").c_str(), n, n, 4, dot.data(), n * 4) != 0;
        if (!dot_file_ready) {
            LOG.error("calibration: writing %s failed", file("dot.png").c_str());
            return false;
        }
    }
    bool ok = false;
    vr->with_vr([&] {
        auto *ov = vr::VROverlay();
        vr::VROverlayHandle_t dot = 0;
        auto err = ov->CreateOverlay(kDotKey, "Babble Calibration Dot", &dot);
        if (err == vr::VROverlayError_KeyInUse && ov->FindOverlay(kDotKey, &dot) == vr::VROverlayError_None) {
            ov->DestroyOverlay(dot);   // Left over from an earlier runtime that stopped without cleaning up.
            err = ov->CreateOverlay(kDotKey, "Babble Calibration Dot", &dot);
        }
        if (err != vr::VROverlayError_None)
            return;
        ov->SetOverlaySortOrder(dot, 250);
        ov->SetOverlayFromFile(dot, file("dot.png").c_str());
        dot_overlay = dot;
        ok = true;
    });
    if (!ok) {
        LOG.error("calibration: creating the dot overlay failed");
        return false;
    }
    overlay_connection = vr->connection();
    return true;
}

uint64_t CalibrationRunner::Impl::panel_for(const std::string &title, const std::string &body) {
    const std::string key = title + '\x1f' + body;
    if (auto it = panels.find(key); it != panels.end())
        return it->second;
    DisplayFrame f;
    f.title = title;
    f.body = body;
    render_frame(canvas, regular, medium, f, distance_m);
    const int n = panel_seq++;
    // The process id keeps names unique across runtime restarts, because SteamVR may keep its image cache.
    const std::string path = file(("panel_" + std::to_string(getpid()) + "_" + std::to_string(n) + ".png").c_str());
    stbi_write_png_compression_level = 2;
    if (!stbi_write_png(path.c_str(), kW, kH, 4, canvas.data(), kW * 4)) {
        LOG.error("calibration: writing %s failed", path.c_str());
        return 0;
    }
    uint64_t handle = 0;
    vr->with_vr([&] {
        auto *ov = vr::VROverlay();
        const std::string okey = std::string(kKey) + ".p" + std::to_string(n);
        vr::VROverlayHandle_t h = 0;
        auto err = ov->CreateOverlay(okey.c_str(), "Babble Calibration", &h);
        if (err == vr::VROverlayError_KeyInUse && ov->FindOverlay(okey.c_str(), &h) == vr::VROverlayError_None) {
            ov->DestroyOverlay(h);
            err = ov->CreateOverlay(okey.c_str(), "Babble Calibration", &h);
        }
        if (err != vr::VROverlayError_None)
            return;
        ov->SetOverlayWidthInMeters(h, float(2 * distance_m * std::tan(kHalfFovDeg * M_PI / 180)));
        ov->SetOverlaySortOrder(h, 200);
        vr::HmdMatrix34_t m{};
        m.m[0][0] = m.m[1][1] = m.m[2][2] = 1;
        m.m[2][3] = float(-distance_m);
        ov->SetOverlayTransformTrackedDeviceRelative(h, vr::k_unTrackedDeviceIndex_Hmd, &m);
        ov->SetOverlayFromFile(h, path.c_str());
        handle = h;
    });
    if (!handle) {
        LOG.error("calibration: creating a panel overlay failed");
        return 0;
    }
    LOG.debug("calibration: panel %d \"%s\"", n, title.c_str());
    panels.emplace(key, handle);
    return handle;
}

bool CalibrationRunner::Impl::show(const DisplayFrame &f) {
    if (!create())
        return false;
    const uint64_t panel = panel_for(f.title, f.body);
    if (!panel)
        return false;
    const uint64_t now = mono_ns();
    const bool move = f.dot != drawn_dot;
    const float scale = f.dot ? std::max(0.2f, std::round(f.dot_scale * 20) / 20) : 0;
    const bool resize = f.dot && scale != drawn_scale;
    const bool switch_panel = panel != current_panel;
    const bool hide_previous = previous_panel && now >= previous_hide_at;
    if (!switch_panel && !hide_previous && !move && !resize && visible)
        return true;
    vr->with_vr([&] {
        auto *ov = vr::VROverlay();
        if (switch_panel) {
            // The new panel goes on top while its image loads; the old one stays under it for a moment, so that
            // there is no blank frame between them.
            if (previous_panel && previous_panel != panel)
                ov->HideOverlay(previous_panel);
            ov->SetOverlaySortOrder(panel, 210);
            ov->ShowOverlay(panel);
            previous_panel = current_panel != panel ? current_panel : 0;
            previous_hide_at = now + 600000000ull;
            current_panel = panel;
        } else if (hide_previous) {
            ov->HideOverlay(previous_panel);
            ov->SetOverlaySortOrder(current_panel, 200);
            previous_panel = 0;
        }
        if (f.dot && (move || resize)) {
            const double r_m = distance_m * std::tan(kDotDeg * M_PI / 180);
            ov->SetOverlayWidthInMeters(dot_overlay, float(2 * r_m * scale));
            if (move) {
                vr::HmdMatrix34_t m{};
                m.m[0][0] = m.m[1][1] = m.m[2][2] = 1;
                m.m[0][3] = float(distance_m * std::tan(f.dot->yaw * M_PI / 180));
                m.m[1][3] = float(distance_m * std::tan(f.dot->pitch * M_PI / 180));
                m.m[2][3] = float(-distance_m + 0.002);   // Just in front of the panel.
                ov->SetOverlayTransformTrackedDeviceRelative(dot_overlay, vr::k_unTrackedDeviceIndex_Hmd, &m);
            }
        }
        if (f.dot && !drawn_dot)
            ov->ShowOverlay(dot_overlay);
        else if (!f.dot && drawn_dot)
            ov->HideOverlay(dot_overlay);
    });
    visible = true;
    drawn_dot = f.dot;
    drawn_scale = f.dot ? scale : -1;
    return true;
}

// Hides the overlays but keeps them, so that the next calibration does not create and destroy overlays again.
void CalibrationRunner::Impl::hide() {
    if (!visible)
        return;
    if (overlay_connection == vr->connection())
        vr->with_vr([&] {
            auto *ov = vr::VROverlay();
            ov->HideOverlay(dot_overlay);
            for (uint64_t h : {current_panel, previous_panel})
                if (h)
                    ov->HideOverlay(h);
        });
    visible = false;
    current_panel = previous_panel = 0;
    drawn_dot.reset();
    drawn_scale = -1;
}

void CalibrationRunner::Impl::destroy() {
    if (dot_overlay && overlay_connection == vr->connection())
        vr->with_vr([&] {
            auto *ov = vr::VROverlay();
            ov->DestroyOverlay(dot_overlay);
            for (const auto &[key, h] : panels)
                ov->DestroyOverlay(h);
        });
    dot_overlay = current_panel = previous_panel = 0;
    panels.clear();
    visible = false;
}

void CalibrationRunner::Impl::play(Tone t) {
    if (t == Tone::None || !options.tones)
        return;
    if (!tones_ready) {
        tones_ready = true;
        for (const char *p : {"pw-play", "paplay", "aplay"})
            if (Process::find_in_path(p)) {
                player = p;
                break;
            }
        std::error_code ec;
        std::filesystem::create_directories(options.sounds_dir, ec);
        write_tone(options.sounds_dir / "calib_step.wav", {{880, 0.12}});
        write_tone(options.sounds_dir / "calib_done.wav", {{660, 0.1}, {880, 0.1}, {1320, 0.16}});
        write_tone(options.sounds_dir / "calib_error.wav", {{330, 0.18}, {220, 0.22}});
        if (!player)
            LOG.info("calibration: no pw-play, paplay or aplay, so there are no tones");
    }
    players.remove_if([](Process &p) { return !p.running(); });
    if (!player || players.size() > 3)
        return;
    const char *file = t == Tone::Step ? "calib_step.wav" : t == Tone::Done ? "calib_done.wav" : "calib_error.wav";
    std::string err;
    players.emplace_back();
    if (!players.back().spawn({*player, (options.sounds_dir / file).string()}, {}, &err)) {
        LOG.debug("calibration: tone failed: %s", err.c_str());
        players.pop_back();
    }
}

void CalibrationRunner::run() {
    auto &m = *impl_;
    using Phase = CalibrationSession::Phase;
    while (!stop_) {
        const uint64_t now = mono_ns();
        bool active = false, started = false, cancelled = false;
        {
            std::lock_guard<std::mutex> lock(m.mutex);
            if (m.pending) {
                auto [kind, opts] = std::move(*m.pending);
                m.pending.reset();
                if (m.vr->ipd() > 0.04 && m.vr->ipd() < 0.08)
                    opts.ipd_m = m.vr->ipd();
                m.distance_m = opts.distance_m;
                m.session.start(kind, std::move(opts), now);
                m.last_t = {};
                started = true;
            }
            if (m.cancel_pending) {
                m.cancel_pending = false;
                cancelled = m.session.active();
                m.session.cancel(now);
                if (cancelled)
                    (m.session.kind() == CalibrationSession::Kind::Gaze ? m.gaze_status : m.lids_status) =
                        m.session.status();
            }
            active = m.session.active();
        }
        if (cancelled)
            LOG.info("calibration: cancelled from the Babble dashboard");
        if (started)
            LOG.info("calibration: %s calibration started",
                     m.session.kind() == CalibrationSession::Kind::Gaze ? "gaze" : "eyelid");

        if (!active) {
            if (now < m.end_until)
                m.show(m.end_frame);
            else
                m.hide();
            sleep_ns(cancelled || now < m.end_until ? 30000000 : 100000000);
            continue;
        }

        const bool connected = m.vr->connected();
        const bool menu = connected ? m.menu_open() : true;
        std::optional<DisplayFrame> frame;
        Tone tone = Tone::None;
        {
            std::lock_guard<std::mutex> lock(m.mutex);
            auto &s = m.session;
            if (!connected) {
                s.cancel(now);
            } else {
                m.read_samples(s);
                s.tick(now, menu);
            }
            tone = s.take_tone();
            if (auto ev = s.take_event(); !ev.empty())
                LOG.info("calibration: %s", ev.c_str());
            frame = s.frame();
            const bool gaze = s.kind() == CalibrationSession::Kind::Gaze;
            (gaze ? m.gaze_status : m.lids_status) = s.status();
            if (!s.active()) {
                if (auto r = s.take_result())
                    m.result.emplace(s.kind(), std::move(*r));
                // A short end screen, unless the Steam menu covers it.
                m.end_frame = DisplayFrame{};
                m.end_frame.title = s.phase() == Phase::Done        ? "Calibration saved"
                                    : s.phase() == Phase::Cancelled ? "Calibration cancelled"
                                                                    : "Calibration failed";
                m.end_frame.body = s.phase() == Phase::Done ? "It is applied now and kept after restarts.\nYou can look around again."
                                                            : "Nothing changed.";
                m.end_until = menu ? 0 : now + 2500000000ull;
                LOG.info("calibration: %s", s.status().c_str());
            }
        }
        m.play(tone);
        if (frame && !menu) {
            if (!m.show(*frame)) {
                std::lock_guard<std::mutex> lock(m.mutex);
                m.session.cancel(now);
                m.end_until = 0;
                (m.session.kind() == CalibrationSession::Kind::Gaze ? m.gaze_status : m.lids_status) =
                    "The calibration overlay could not be shown. Nothing changed.";
            }
        } else if (!frame) {
            if (m.end_until <= now)
                m.hide();
        }
        sleep_ns(16000000);   // About 60 updates per second; the gaze arrives at 15 to 90 Hz.
    }
    m.destroy();
}

}
