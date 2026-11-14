// The soundtrack service (soundtrack.h), moved verbatim out of
// app.cpp's run() (the MusicBank decode worker, the jukebox seed and the
// per-frame soundtrack tick).
#include "game/soundtrack.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "game/settings.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

void Soundtrack::start(const platform::Vfs& vfs, bool enabled) {
    enabled_ = enabled;
    if (enabled_) {
        std::vector<std::pair<int, std::string>> mp3s;
        for (int t = 0; t < 7; ++t)
            if (auto p = vfs.resolve("Music/" + std::to_string(t + 1) + ".mp3"))
                mp3s.emplace_back(t, p->string());
        if (!mp3s.empty()) {
            std::shared_ptr<Bank> music_bank = bank_;
            loader_ = std::thread([music_bank, mp3s]() {
                for (const auto& [idx, path] : mp3s) {
                    if (music_bank->cancel.load(std::memory_order_acquire)) return;
                    music_bank->tracks[static_cast<std::size_t>(idx)] =
                        platform::load_mp3_sound(path);
                }
                music_bank->ready.store(true, std::memory_order_release);
            });
            std::printf("[music] decoding %zu soundtrack file(s) in background\n",
                        mp3s.size());
        } else {
            std::printf("[music] no Music\\*.mp3 found - soundtrack disabled\n");
        }
    }
}

void Soundtrack::seed(const Settings& settings) {
    jukebox_.random = settings.get_int("RandomPlay", 0) != 0;
    jukebox_.cont_play = settings.get_int("ContPlay", 1) != 0;
    jukebox_.repeat_one = settings.get_int("RepeatPlay", 0) != 0;
    // RepeatTrack (+0xC) is its own key (0x514D40); a store
    // without one keeps the older CurrentTrack seed (recorded reduction).
    const int rt = settings.get_int("RepeatTrack", 0);
    jukebox_.fixed_track =
        rt >= 2 && rt <= 8
            ? rt
            : std::clamp(settings.get_int("CurrentTrack", 2), 2, 8);
    // Jukebox +3 / +4 (ctor 0x514D40).
    jukebox_.game_ambient = settings.get_int("GameAmbient", 0) != 0;
    jukebox_.interface_ambient = settings.get_int("InterfaceAmbient", 0) != 0;
}

void Soundtrack::apply_panel(CdPanel& ui, Settings& settings) {
    CdKeys k;
    if (cd_panel_apply(jukebox_, ui, &k)) restart_ = true;
    settings.set_int("RandomPlay", k.random);
    settings.set_int("ContPlay", k.cont);
    settings.set_int("RepeatPlay", k.repeat);
    settings.set_int("GameAmbient", k.game_amb);
    settings.set_int("InterfaceAmbient", k.iface_amb);
    settings.set_int("CurrentTrack", k.current);
    settings.set_int("RepeatTrack", k.repeat_track);
}

void Soundtrack::tick(platform::AudioSystem& audio, Settings& settings,
                      double dt, bool toggle, bool interface_view) {
    (void)dt;
    // M toggles pause -- ignored while a menu edit field is capturing text
    // so typing a name can't mute the music (the caller folds that gate
    // into `toggle`).
    if (toggle) audio.set_music_paused(!audio.music_paused());
    if (bank_->ready.load(std::memory_order_acquire) &&
        !audio.music_paused()) {
        const bool ended = !audio.music_playing();
        // Advance on end-of-track (the MCI end-of-track callback 0x704E10 ->
        // Jukebox_NextTrack(mgmt open)) honouring ContPlay, or - -
        // at a book open / close when the two ambient options differ
        // (0x738AA0 NextTrack(1) / 0x738C50 NextTrack(0) on +3 != +4).
        const bool swapped = started_ && interface_view != last_interface_;
        last_interface_ = interface_view;
        // A CD-panel apply queues the 0x515B40(1) re-pick.
        const bool need = restart_ ||
                          (ended ? (!started_ || jukebox_.cont_play)
                                 : (swapped && jukebox_.ambient_split()));
        if (need) {
            restart_ = false;
            const int id = jukebox_.next_track(interface_view);   // CD 2..8
            // A pick off the disc's audio has no slot (bank_slot):
            // nothing plays, and the next end-of-track pick moves on.
            const int slot = bank_slot(id);
            static const platform::SoundBuffer kNoTrack;
            const platform::SoundBuffer& tr =
                slot >= 0 ? bank_->tracks[static_cast<std::size_t>(slot)] : kNoTrack;
            if (tr.valid()) {
                // Plays at MIXER_CD_VOLUME (A-03); the original persisted
                // the advancing track number.
                audio.play_music(tr);
                started_ = true;
                settings.set_int("CurrentTrack", id);
                std::printf("[music] CD track %d (%d.mp3)\n", id, id - 1);
            }
        }
    }
}

void Soundtrack::stop() {
    bank_->cancel.store(true, std::memory_order_release);
    if (loader_.joinable()) loader_.join();
}

}  // namespace goc::game
