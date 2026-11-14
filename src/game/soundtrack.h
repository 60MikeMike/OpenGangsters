// The soundtrack service — the original CD audio (GOG
// ships it as Music\1..7.mp3, CD track N = (N-1).mp3; see
// game/music_director.h), moved verbatim out of app.cpp's run(). All seven
// tracks are decoded once on a worker thread (~24 min of PCM, ~260 MB —
// traded for gapless jukebox switches and zero mid-game decode hitches; the
// original streamed straight off the disc). Playback = MusicDirector
// (Jukebox_NextTrack port) over the AudioSystem's music channel.
#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <thread>

#include "game/music_director.h"
#include "platform/audio/audio.h"

namespace goc::platform {
class Vfs;
}

namespace goc::game {

class Settings;

class Soundtrack {
public:
    Soundtrack() = default;
    Soundtrack(const Soundtrack&) = delete;
    Soundtrack& operator=(const Soundtrack&) = delete;
    ~Soundtrack() { stop(); }

    // Start the background decode (`enabled` = a window and a valid audio
    // device exist). Unlike the reels, music also runs in --frames smoke
    // tests (it never blocks the loop; the decode worker adds <=5 s to the
    // exit join at worst). Dump modes return before the window exists.
    void start(const platform::Vfs& vfs, bool enabled);
    // R26 (A-03 rider): seed the jukebox from the user's registry keys
    // (0x5949C0 defaults: RandomPlay 0 / ContPlay 1 / RepeatPlay 0 /
    // GameAmbient 0 / InterfaceAmbient 0).
    void seed(const Settings& settings);
    bool enabled() const { return enabled_; }

    // The per-frame pump (menu + game; CD audio ran continuously). The
    // caller gates it on SP_CD; `toggle` = an M press that may toggle the
    // pause; `interface_view` = the management screen is up (Jukebox_
    // NextTrack's a2: the ambient option that context reads).
    void tick(platform::AudioSystem& audio, Settings& settings, double dt,
              bool toggle, bool interface_view);

    // The in-game CD-player panel over the
    // jukebox (the CD object dword_7C001C). open = 0x704A50, apply =
    // 0x704BA0 (every CD-panel click: the seven registry keys written, a
    // re-pick queued where retail calls 0x515B40(1)), frame = the view's
    // per-frame tail (0x5EC440 L334-344).
    void open_panel(CdPanel& ui) const { cd_panel_open(jukebox_, ui); }
    void apply_panel(CdPanel& ui, Settings& settings);
    void frame_panel(CdPanel& ui) const { cd_panel_frame(jukebox_, ui); }
    const MusicDirector& jukebox() const { return jukebox_; }

    // The bank slot of a CD track id - tracks 2..8 are the seven
    // audio tracks ([i] = Music\(i+1).mp3), anything else has none (-1).
    // The CD panel's apply can leave the jukebox off the disc's audio: retail
    // 0x704BA0 copies the panel's track (+17020) to CD+8 unconditionally, and
    // that field is 0 until the panel's tail has mirrored a track (it does not
    // while InterfaceAmbient is on with GameAmbient off), so the next pick is
    // 1, the data track - retail's MCI play fails and nothing sounds.
    static constexpr int bank_slot(int cd_track) {
        return cd_track >= 2 && cd_track <= 8 ? cd_track - 2 : -1;
    }

    // Quit: stop decoding between tracks and join the worker (idempotent).
    void stop();

private:
    struct Bank {
        std::array<platform::SoundBuffer, 7> tracks;   // [i] = Music\(i+1).mp3
        std::atomic<bool> ready{false};
        std::atomic<bool> cancel{false};   // quit: stop decoding between tracks
    };
    std::shared_ptr<Bank> bank_ = std::make_shared<Bank>();
    std::thread loader_;
    MusicDirector jukebox_;
    bool last_interface_ = false;   // the view the jukebox last served
    bool restart_ = false;   // A queued 0x515B40(1) re-pick
    bool started_ = false;
    bool enabled_ = false;
};

}  // namespace goc::game
