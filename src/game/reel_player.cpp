// The video service (reel_player.h), moved verbatim out of app.cpp's
// run() (video_env + the three [video] knobs, VideoSkipMark, video_reel_name,
// video_shot, prepare_reel, play_prepared, play_video and the boot-reel
// block).
#include "game/reel_player.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <thread>
#include <utility>
#include <vector>

#include "game/ui/fb_rgba.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "util/png.h"

namespace goc::game {
namespace {

std::string video_env(const char* name) {
#if defined(_MSC_VER)
    std::size_t len = 0;
    getenv_s(&len, nullptr, 0, name);
    if (len == 0) return {};
    std::string v(len, '\0');
    getenv_s(&len, v.data(), len, name);
    v.resize(len > 0 ? len - 1 : 0);
    return v;
#else
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
#endif
}

double ms_since(std::chrono::steady_clock::time_point a,
                std::chrono::steady_clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

}  // namespace

ReelPlayer::ReelPlayer(const platform::Vfs& vfs, platform::Window& window,
                       platform::AudioSystem& audio, bool enabled,
                       std::function<void()> toggle_fullscreen)
    : vfs_(vfs),
      window_(window),
      audio_(audio),
      enabled_(enabled),
      toggle_fullscreen_(std::move(toggle_fullscreen)) {
    timing_ = !video_env("GOC_VIDEO_TIMING").empty();
    const std::string v = video_env("GOC_VIDEO_AUTOSKIP_MS");
    autoskip_ms_ = v.empty() ? -1 : std::atoi(v.c_str());
    shot_dir_ = video_env("GOC_VIDEO_SHOT_DIR");
}

std::string ReelPlayer::reel_name(const std::string& rel) {
    std::string n = rel;
    if (const auto s = n.find_last_of("/\\"); s != std::string::npos)
        n = n.substr(s + 1);
    if (const auto d = n.find_last_of('.'); d != std::string::npos)
        n = n.substr(0, d);
    for (char& c : n) c = static_cast<char>(std::tolower(
        static_cast<unsigned char>(c)));
    return n;
}

void ReelPlayer::shot(const std::string& reel, const char* tag,
                      const present::Framebuffer& vfb) const {
    if (shot_dir_.empty() || vfb.w <= 0 || vfb.h <= 0) return;
    const std::vector<std::uint8_t> px = ui::fb_to_rgba(vfb, true);
    std::error_code ec;
    std::filesystem::create_directories(shot_dir_, ec);
    const std::string out = (std::filesystem::path(shot_dir_) /
                             (reel + "_" + tag + ".png")).string();
    util::write_png_rgba(out, vfb.w, vfb.h, px);
}

std::unique_ptr<PreparedReel> ReelPlayer::prepare(const platform::Vfs& vfs,
                                                  const std::string& rel) {
    auto r = std::make_unique<PreparedReel>();
    r->rel = rel;
    r->name = reel_name(rel);
    const auto t0 = std::chrono::steady_clock::now();
    auto p = vfs.resolve(rel);
    if (!p) return r;   // missing reel: quiet skip (the i4a contract)
    if (!r->v.open(p->string())) {
        // Present but unopenable (bad signature / truncated container /
        // implausible header): libsmacker already detailed the reason
        // on stderr; stamp the skip so boot logs show WHY no reel ran.
        std::printf("[video] decode error: %s (open failed) - "
                    "skipping reel\n", r->name.c_str());
        return r;
    }
    const auto t1 = std::chrono::steady_clock::now();
    std::vector<std::int16_t> pcm;
    // A corrupt interior chunk fails the predecode walk (the
    // hardened decoder errors instead of writing out of bounds). Treat
    // it as reel-not-ok — the prefetch worker returns a skip, never a
    // crash, and the boot sequence falls through like the
    // missing/truncated cases.
    if (!r->v.predecode_audio(pcm) && r->v.decode_error()) {
        std::printf("[video] decode error: %s (audio predecode) - "
                    "skipping reel\n", r->name.c_str());
        return r;
    }
    if (!pcm.empty()) {
        r->track.freq = r->v.audio_rate();
        r->track.channels = r->v.audio_channels();
        r->track.pcm.assign(
            reinterpret_cast<const std::uint8_t*>(pcm.data()),
            reinterpret_cast<const std::uint8_t*>(pcm.data()) +
                pcm.size() * 2);
    }
    const auto t2 = std::chrono::steady_clock::now();
    r->open_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
    r->audio_ms =
        std::chrono::duration<double, std::milli>(t2 - t1).count();
    r->ok = true;
    return r;
}

ReelEnd ReelPlayer::play(std::unique_ptr<PreparedReel> r) {
    if (!r || !r->ok) return ReelEnd::Missing;
    if (timing_)
        std::printf("[video] prep %s: open %.0f ms + audio %.0f ms = "
                    "%.0f ms\n",
                    r->name.c_str(), r->open_ms, r->audio_ms,
                    r->open_ms + r->audio_ms);
    // Duck the jukebox while the reel's own soundtrack plays (restores
    // the previous pause state on every exit path).
    struct MusicDuck {
        platform::AudioSystem& a;
        bool was;
        explicit MusicDuck(platform::AudioSystem& s)
            : a(s), was(s.music_paused()) { a.set_music_paused(true); }
        ~MusicDuck() { a.set_music_paused(was); }
    } duck(audio_);
    // The reel's soundtrack rides the one STOPPABLE voice (a fire-and-
    // forget one-shot kept playing under the menu after a skip - user
    // report 2026-11-03); a skip or quit cuts it with the picture.
    if (r->track.valid()) audio_.voice_start(r->track);
    // ... and so does the reel's end, on every way out of this
    // function. The picture runs on the wall clock while a focus loss
    // suspends the device, so a reel that finished naturally left its
    // soundtrack's tail queued on the voice - it played over the menu once
    // the window had the focus again (retail's SmackClose takes the reel's
    // sound down with the reel).
    struct VoiceCut {
        platform::AudioSystem& a;
        ~VoiceCut() { a.voice_stop(); }
    } cut{audio_};
    present::Framebuffer vfb;
    std::vector<std::uint8_t> vrgba;
    std::vector<std::int16_t> sink;
    bool first_presented = false;
    int frame_idx = 0;
    const auto t_play = std::chrono::steady_clock::now();
    auto due = t_play;
    while (r->v.next_frame(vfb, sink)) {
        sink.clear();
        platform::InputFrame vin;
        const auto t_pump = std::chrono::steady_clock::now();
        if (!window_.pump(vin) || vin.quit) {
            audio_.voice_stop();
            return ReelEnd::Quit;
        }
        // Alt+Enter works during a reel (the mode toggle is window
        // chrome, not reel input — pump routes it away from `enter`, so
        // it never doubles as a skip); the reel keeps playing and the
        // next present letterboxes at the new output aspect.
        if (vin.fullscreen_toggle && toggle_fullscreen_) toggle_fullscreen_();
        const bool autoskip =
            autoskip_ms_ >= 0 && ms_since(t_play, t_pump) >= autoskip_ms_;
        if (vin.clicked || vin.escape || vin.enter || vin.space ||
            autoskip) {
            skip_mark_.t = std::chrono::steady_clock::now();
            skip_mark_.reel = r->name;
            skip_mark_.armed = true;
            if (timing_)
                std::printf("[video] skip %s at %.0f ms (frame %d, %s)\n",
                            r->name.c_str(), ms_since(t_play, t_pump),
                            frame_idx, autoskip ? "autoskip" : "input");
            shot(r->name, "at_skip", vfb);
            audio_.voice_stop();
            return ReelEnd::Skipped;
        }
        if (vfb.w > 0 && vfb.h > 0) {
            ui::fb_to_rgba(vfb, vrgba, true);   // reused buffer
            window_.present_frame(vfb.w, vfb.h, vrgba.data());
            if (!first_presented) {
                first_presented = true;
                const auto t_first = std::chrono::steady_clock::now();
                if (timing_) {
                    std::printf("[video] play %s %dx%d: first frame "
                                "presented +%.0f ms after start\n",
                                r->name.c_str(), vfb.w, vfb.h,
                                ms_since(t_play, t_first));
                    if (skip_mark_.armed)
                        std::printf("[video] boundary %s -> %s: "
                                    "input->first-frame %.0f ms\n",
                                    skip_mark_.reel.c_str(),
                                    r->name.c_str(),
                                    ms_since(skip_mark_.t, t_first));
                }
                skip_mark_.armed = false;
                shot(r->name, "first", vfb);
            }
        }
        ++frame_idx;
        due += std::chrono::microseconds(
            static_cast<long long>(r->v.us_per_frame()));
        std::this_thread::sleep_until(due);
    }
    // (streaming path): a corrupt interior chunk PAST the frames
    // already shown ends the reel here (next_frame latched the decode
    // error) — log it and continue the sequence; the skip-boundary mark
    // stays unarmed (this is damage, not input).
    if (r->v.decode_error())
        std::printf("[video] decode error: %s (frame %d) - "
                    "skipping rest of reel\n", r->name.c_str(), frame_idx);
    else if (timing_)
        std::printf("[video] end %s: finished naturally after %.0f ms "
                    "(%d frames)\n",
                    r->name.c_str(),
                    ms_since(t_play, std::chrono::steady_clock::now()),
                    frame_idx);
    return ReelEnd::Finished;
}

bool ReelPlayer::play_video(const std::string& rel) {
    if (!enabled_) return false;
    // The skip->next-frame boundary metric only exists between reels of
    // one chained sequence; a single reel must not consume a stale mark.
    skip_mark_.armed = false;
    const ReelEnd end = play(prepare(vfs_, rel));
    if (end == ReelEnd::Quit) quit_requested_ = true;
    return end != ReelEnd::Missing;
}

bool ReelPlayer::play_boot_sequence() {
    // Retail chains them with a raw palette swap and no fade between (boot
    // pump 0x729700 state 4 opens Intro.smk the very tick Eidos reports
    // done), so the click-to-next-reel boundary must be
    // instant: INTRO is prepared on a worker while EIDOS plays, and the
    // skip only joins whatever prep remains (measured zero for any
    // human-timed skip; prep itself is ~0.13 s against the reel's 25 s
    // runtime).
    const platform::Vfs& vfs = vfs_;
    auto intro_prep = std::async(
        std::launch::async,
        [&vfs](const std::string& rel) { return prepare(vfs, rel); },
        std::string("Video/CUT/INTRO.SMK"));
    const ReelEnd eidos_end = play(prepare(vfs_, "Video/CUT/EIDOS.SMK"));
    const auto t_join = std::chrono::steady_clock::now();
    auto intro = intro_prep.get();   // join on every path (incl. quit)
    if (timing_)
        std::printf(
            "[video] prefetch join intro: waited %.0f ms\n",
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t_join).count());
    // Window-close during a boot reel = quit the app (retail WM_CLOSE
    // aborts through 0x72DE40; the old code swallowed the close as a
    // reel skip — the "3 closes to exit" boot half).
    return !(eidos_end == ReelEnd::Quit ||
             play(std::move(intro)) == ReelEnd::Quit);
}

}  // namespace goc::game
