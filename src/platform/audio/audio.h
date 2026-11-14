// Minimal port of the original audio stack: DirectSound
// 22050 Hz 16-bit path -> SDL3 audio streams. Source formats:
//   .raw  - headerless mono 16-bit LE 22050 PCM (Sound\*.raw UI sounds)
//   .wav  - RIFF WAVE (Samples\*.wav speech/combat barks)
//   .mp3  - GOG's rip of the CD-audio soundtrack (Music\1..7.mp3), decoded
//           with the vendored dr_mp3 (third_party/dr_mp3).
// One logical playback device; a small voice pool of bound streams (the
// original used static DSBuffers for .raw and 3s streaming buffers for .wav)
// plus ONE dedicated music channel (the original's MCI redbook CD player,
// CdAudio -- replaced with
// streamed replacement files, MCI skipped entirely).
// Headless (GOC_HAVE_SDL3=0) builds compile to no-ops (decoding still works).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace goc::platform {

// Decoded PCM ready to queue: 16-bit signed LE, interleaved.
struct SoundBuffer {
    std::vector<std::uint8_t> pcm;
    int freq = 22050;
    int channels = 1;
    bool valid() const { return !pcm.empty(); }
};

// Load a headerless Sound\*.raw (mono s16le 22050 assumed - sub_733460).
SoundBuffer load_raw_sound(const std::string& path);
// Load a RIFF .wav (PCM), converting nothing - the stream converts on play.
// Empty buffer on failure, which includes an fmt chunk that is not mono or
// stereo at 4 kHz .. 192 kHz.
SoundBuffer load_wav_sound(const std::string& path);
// Decode a whole .mp3 to s16 PCM (dr_mp3). Empty buffer on failure.
SoundBuffer load_mp3_sound(const std::string& path);

class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();
    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    bool valid() const { return valid_; }

    // Master SFX gate (SP_SOUND registry toggle, Advanced Options page):
    // silences one-shots + loop voices; the music channel is separate.
    void set_sfx_enabled(bool on) { sfx_enabled_ = on; }
    bool sfx_enabled() const { return sfx_enabled_; }

    // ---- mixer volumes (A-03; MIXER_SFX_VOLUME / MIXER_CD_VOLUME) ----
    // Master SFX gain 0..1 (registry default 200/255), applied on top of
    // per-call gains to one-shots, panned one-shots and loop voices (loops
    // pick the change up within one ~150 ms refill slice).
    void set_sfx_volume(float g);
    float sfx_volume() const { return sfx_volume_; }
    // Music-channel gain 0..1 (registry default 100/255); applies to the
    // currently playing track immediately and to every future one.
    void set_music_volume(float g);
    float music_volume() const { return music_volume_; }
    // ---- mixer mutes (MIXER_SFX_MUTE /
    // MIXER_CD_MUTE) ----
    // Retail mutes OS mixer lines (0x4BB310: WaveOut + Synth = SFX;
    // 0x4BB190: the CD line = music); the recode has no OS mixer, so a
    // mute zeroes the line's effective gain while keeping the volume.
    void set_sfx_muted(bool m) { sfx_muted_ = m; }
    bool sfx_muted() const { return sfx_muted_; }
    void set_music_muted(bool m);
    bool music_muted() const { return music_muted_; }

    // Fire-and-forget one-shot. gain 0..1 (original SetSoundParams volume);
    // the master SFX volume multiplies on top.
    void play(const SoundBuffer& s, float gain = 1.0f);

    // ---- positional voices (SetSoundParams 0x733A10 pan/vol path) ----
    // Looping positional voice (the original's looping DSBuffers: engine
    // idle/drive, footsteps). Returns a handle (-1 when out of voices or
    // invalid). The PCM is copied; gains/pitch update live via loop_set.
    // freq_ratio maps the doppler frequency (0x6AABD0) onto the stream.
    int loop_start(const SoundBuffer& s, float left, float right);
    void loop_set(int handle, float left, float right, float freq_ratio = 1.0f);
    void loop_stop(int handle);
    // Per-frame service: keeps ~1/3 s queued on every live loop voice,
    // baking the current gains into each refill slice (the SDL equivalent
    // of the 100 ms SoundStage_timerPump refill).
    void loop_tick();

    // Positional one-shot: separate left/right channel gains (the caller has
    // already resolved distance attenuation + the Log.dat pan curve into the
    // two gains — the original pushed freq/pan/vol via SetSoundParams
    // 0x733A10; SDL streams have one gain, so the pan is pre-mixed into a
    // stereo copy of the source). Mono sources expand to stereo; stereo
    // sources get per-channel scaling.
    void play_panned(const SoundBuffer& s, float lgain, float rgain);
    // Silence every one-shot voice (SoundMgr stop-all
    // 0x6ABA70's event pass); loops, music and narration are untouched.
    void stop_oneshots();

    // ---- music channel (replaces the MCI CD player) ----
    // Queue a whole decoded track on the dedicated music stream, replacing
    // whatever was playing; plays at music_volume() (MIXER_CD_VOLUME).
    void play_music(const SoundBuffer& s);
    // True while queued music is still draining (end-of-track detection --
    // stands in for the original's MCI end-of-track SetTimer callback).
    bool music_playing() const;
    void stop_music();
    // Pause/resume without losing the queued track (CdAudio_Pause/Resume).
    // Only the music stream stops; SFX, loops and narration keep playing.
    void set_music_paused(bool paused);
    bool music_paused() const { return music_paused_; }

    // Window-focus suspend (WM_ACTIVATE -> SoundStage_suspendAll 0x732F50 /
    // resumeAll 0x733100): the whole device pauses — every voice, loop, the
    // narration and the music freeze in place and resume where they stopped.
    void set_suspended(bool on);
    bool suspended() const { return suspended_; }

    // ---- narration voice (the wave player's mode-7 speech path 0x7301E0:
    // tutorial-briefing narration) ----
    // One dedicated stoppable voice with end-of-clip detection (the menu
    // frameTick watches "voice finished" to build the Prev/Cancel/Next
    // buttons, 0x730F80). Replaces whatever narration was playing. Honors
    // the SP_SOUND gate + MIXER_SFX_VOLUME like the one-shot pool.
    void voice_start(const SoundBuffer& s);
    bool voice_playing() const;
    void voice_stop();

private:
    bool valid_ = false;
    bool sfx_enabled_ = true;               // SP_SOUND master gate
    float sfx_volume_ = 200.0f / 255.0f;    // MIXER_SFX_VOLUME default
    float music_volume_ = 100.0f / 255.0f;  // MIXER_CD_VOLUME default
    bool sfx_muted_ = false;                // MIXER_SFX_MUTE
    bool music_muted_ = false;              // MIXER_CD_MUTE
    // The effective line gains (volume, or 0 while muted).
    float sfx_gain() const { return sfx_muted_ ? 0.0f : sfx_volume_; }
    float music_gain() const { return music_muted_ ? 0.0f : music_volume_; }
    std::uint32_t device_ = 0;              // SDL_AudioDeviceID
    static constexpr int kVoices = 8;       // concurrent one-shots
    void* voices_[kVoices] = {};            // SDL_AudioStream*
    void* music_ = nullptr;                 // SDL_AudioStream* (music channel)
    bool music_paused_ = false;
    bool suspended_ = false;                // window focus lost (device paused)
    void* narration_ = nullptr;             // SDL_AudioStream* (voice channel)

    // Looping voice slots (engine/footstep beds).
    static constexpr int kLoopVoices = 8;
    struct LoopVoice {
        void* stream = nullptr;             // SDL_AudioStream* (stereo out)
        std::vector<std::int16_t> src;      // mono s16 source copy
        int freq = 22050;
        std::size_t pos = 0;                // next source frame to queue
        float left = 1.0f;
        float right = 1.0f;
        bool active = false;
    };
    LoopVoice loops_[kLoopVoices];
    void loop_fill(LoopVoice& v);
};

// Broadcast a window focus change to every live AudioSystem (the SDL window
// pump calls it on SDL_EVENT_WINDOW_FOCUS_LOST / _GAINED).
void notify_window_focus(bool focused);

}  // namespace goc::platform
