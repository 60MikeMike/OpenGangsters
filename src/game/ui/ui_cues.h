// The UI feedback cues the screen modules ring: the three .raw
// buffers AppAssets loads — Click, NotValid and IncommingMessage — behind an
// interface, so a module's click paths stay unit-testable without an audio
// device (tests record the cues; the app plays them on the device).
//
// (R59 A-06): the cues carry NO per-call gain. Retail binds the three
// raws to static DirectSound buffers at the sound-manager load tail
// (0x6A57B0: Click -> mgr+0x27E0, NotValid -> +0x27E2, IncommingMessage ->
// +0x27E4) and gives each ONE volume there — SetSoundParams 0x733A10 with
// mask 4 (IDirectSoundBuffer::SetVolume) of `movsx eax, word [esi+100Ch]`
// (0x6A59C8 / 0x6A5A3C / 0x6A5AB0). mgr+0x6C holds Data\Log.dat (fread
// 0x2710 bytes), so +0x100C is Log.dat entry 2000 = -1432 cB (the shipped
// curve, clamp(trunc(3600*log10(2000/5000)))). The plays (PlayUiSample1
// 0x6ABA10 / 0x408C01 / the message cue) never touch the volume again, so
// every UI one-shot plays at that one level, scaled by the SFX mixer volume
// (AudioSystem::play's MIXER_SFX_VOLUME term) like every other one-shot.
#pragma once

#include "game/app_assets.h"
#include "game/sound_events.h"
#include "platform/audio/audio.h"

namespace goc::game::ui {

enum class UiCue { Click, Invalid, Message };

// The Log.dat entry the load tail reads (+0x100C - +0x6C = byte 4000).
inline constexpr int kUiRawVolumeIndex = 2000;

// The UI raws' one buffer volume as a linear gain (centibels through the
// game's own curve; 10^(-1432/2000) ~= 0.192 on the shipped Log.dat).
inline float ui_raw_gain(const PanCurve& curve) {
    return centibels_to_gain(curve.at(kUiRawVolumeIndex));
}

class UiCues {
public:
    virtual ~UiCues() = default;
    virtual void play(UiCue cue) = 0;
};

// The live sink: the platform device + the AppAssets buffers at the retail
// buffer volume (set once the Log.dat curve is loaded).
class AudioUiCues final : public UiCues {
public:
    AudioUiCues(platform::AudioSystem& audio, const AppAssets& assets)
        : audio_(audio), assets_(assets) {}
    void set_gain(float g) { gain_ = g; }
    float gain() const { return gain_; }
    void play(UiCue cue) override {
        switch (cue) {
            case UiCue::Click: audio_.play(assets_.snd_click, gain_); break;
            case UiCue::Invalid: audio_.play(assets_.snd_invalid, gain_); break;
            case UiCue::Message: audio_.play(assets_.snd_message, gain_); break;
        }
    }

private:
    platform::AudioSystem& audio_;
    const AppAssets& assets_;
    float gain_ = ui_raw_gain(PanCurve::synthetic());
};

}  // namespace goc::game::ui
