// The video service — Smacker reel prep + playback (intro,
// credits, outcome reels) and the env-gated [video] QA instrumentation,
// moved verbatim out of app.cpp's run().
//
// Retail model (boot pump 0x729700 states 3-5, presenters
// 0x6B81A0/0x6B83B0): consecutive reels chain with NO fade between them.
// The presenter's poll head checks ESC/LMB (byte_8FCC11 / dword_7B3B70) and
// returns "done"; the SAME boot tick opens the next reel, whose open path
// swaps the palette RAW (0x5CFA50). SmackOpen streamed header+first chunk
// from CD, so retail's click->next-reel was effectively instant. The recode
// pre-decodes each reel's audio into one buffer (gapless one-shot on the SDL
// stream), so keeping the boundary retail-instant takes three moves: (a) the
// pass-1 audio walk no longer pays the video decode
// (SmkPlayer::predecode_audio — the old probe decoded EVERY frame's video,
// ~2.8 s of main-thread stall for INTRO.SMK), (b) each file is opened once,
// not twice, and (c) the boot sequence prepares the NEXT reel on a worker
// while the current one plays, so a skip click only waits for whatever prep
// remains (normally zero — the StallWatchdog stays quiet through the
// boundary).
//
// [video] QA instrumentation (env-gated; inert when unset):
//   GOC_VIDEO_TIMING=1      -> [video] timing lines (prep split, first frame
//                              presented, skip stamps and the click->next-
//                              reel boundary gap)
//   GOC_VIDEO_AUTOSKIP_MS=N -> synthetic skip N ms into every reel (the
//                              unattended stand-in for the human click; QA
//                              scripts cannot reach the reel loop)
//   GOC_VIDEO_SHOT_DIR=DIR  -> per-reel first-presented-frame + at-skip
//                              frame PNGs (boundary evidence)
#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include "game/smk_player.h"
#include "platform/audio/audio.h"
#include "present/views/iso_view.h"   // present::Framebuffer

namespace goc::platform {
class Vfs;
class Window;
}

namespace goc::game {

struct PreparedReel {
    std::string rel;
    std::string name;              // basename for [video] lines / shots
    SmkPlayer v;                   // opened; audio out; rewound to frame 0
    platform::SoundBuffer track;   // whole-reel PCM (predecoded)
    bool ok = false;
    double open_ms = 0.0;          // prep split ([video] evidence)
    double audio_ms = 0.0;
};

enum class ReelEnd { Missing, Finished, Skipped, Quit };

class ReelPlayer {
public:
    // `enabled` = reels may play at all (no --frames bound, a real window,
    // no dump mode); `toggle_fullscreen` = the Alt+Enter window-mode flip
    // (window chrome stays live during a reel).
    ReelPlayer(const platform::Vfs& vfs, platform::Window& window,
               platform::AudioSystem& audio, bool enabled,
               std::function<void()> toggle_fullscreen);

    bool enabled() const { return enabled_; }
    bool timing() const { return timing_; }

    // Lower-cased basename without extension ("Video/CUT/INTRO.SMK" ->
    // "intro").
    static std::string reel_name(const std::string& rel);
    // Worker-safe: touches the vfs (const) and the reel file only — no
    // window/audio/world state (the boot prefetch runs this off-thread;
    // stdio is per-call locked, so the decode-error lines are safe).
    static std::unique_ptr<PreparedReel> prepare(const platform::Vfs& vfs,
                                                 const std::string& rel);
    // Play a prepared reel on its own pump/present loop until it ends, is
    // skipped (click / ESC / Enter / Space / the autoskip) or the window
    // closes.
    ReelEnd play(std::unique_ptr<PreparedReel> r);
    // Single-reel surface (credits, outcome cutscenes): prep runs on the
    // click/at-black frame — ~100-300 ms now that prep is open+audio only,
    // hidden under the retail fade-out at those sites. false only when the
    // file is missing/unreadable (caller falls through silently). A
    // window-close inside the reel latches quit_requested().
    bool play_video(const std::string& rel);
    // Boot reels: the EIDOS sting then the intro (both skippable), INTRO
    // prepared on a worker while EIDOS plays. false = a window-close during
    // a boot reel (= quit the app).
    bool play_boot_sequence();

    // (reel half): a window-close during a reel is QUIT intent, not a
    // skip — retail's WM_CLOSE was never intercepted (WindowProc
    // table), so DefWindowProc destroyed the window mid-reel. The frame
    // loop's at-black runner translates this flag.
    bool quit_requested() const { return quit_requested_; }

private:
    void shot(const std::string& reel, const char* tag,
              const present::Framebuffer& vfb) const;

    const platform::Vfs& vfs_;
    platform::Window& window_;
    platform::AudioSystem& audio_;
    bool enabled_;
    std::function<void()> toggle_fullscreen_;
    bool timing_ = false;
    int autoskip_ms_ = -1;
    std::string shot_dir_;
    // Boundary metric: the skip stamp survives across play() calls so the
    // NEXT reel's first presented frame reports input->first-frame.
    struct SkipMark {
        std::chrono::steady_clock::time_point t{};
        std::string reel;
        bool armed = false;
    } skip_mark_;
    bool quit_requested_ = false;
};

}  // namespace goc::game
