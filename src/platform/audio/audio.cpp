#include "platform/audio/audio.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>

#if GOC_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

// dr_mp3 (third_party/dr_mp3, public domain): decodes the GOG soundtrack rip
// (Music\*.mp3 = the original CD-audio tracks). Implementation lives in this
// TU; the header is warning-noisy under /W4 so it is fenced.
#define DR_MP3_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4267 4456 4457 4701 4702 4706)
#endif
#include "dr_mp3.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace goc::platform {

namespace {
// Live AudioSystems, for the window-focus broadcast (notify_window_focus).
std::vector<AudioSystem*>& live_systems() {
    static std::vector<AudioSystem*> systems;
    return systems;
}

std::vector<std::uint8_t> read_all(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
}

// The fmt-chunk values the mixers below can take. play_panned
// divides by the channel count and loop_fill queues freq * 3 / 20 frames a
// slice (none below 7 Hz, so its refill loop never ended). Every sample the
// game ships is mono 22050 Hz; mono or stereo at 4 kHz .. 192 kHz loads.
bool wav_format_ok(std::uint16_t channels, std::uint32_t freq) {
    return (channels == 1 || channels == 2) && freq >= 4000u && freq <= 192000u;
}
}  // namespace

SoundBuffer load_raw_sound(const std::string& path) {
    SoundBuffer s;
    s.pcm = read_all(path);
    s.freq = 22050;
    s.channels = 1;
    if (s.pcm.size() & 1) s.pcm.pop_back();   // s16 alignment
    return s;
}

// Minimal RIFF walk: fmt (PCM only) + data. The originals are plain PCM.
SoundBuffer load_wav_sound(const std::string& path) {
    SoundBuffer s;
    const std::vector<std::uint8_t> d = read_all(path);
    if (d.size() < 44 || std::memcmp(d.data(), "RIFF", 4) != 0 ||
        std::memcmp(d.data() + 8, "WAVE", 4) != 0)
        return s;
    std::size_t off = 12;
    std::uint16_t fmt = 0, channels = 0, bits = 0;
    std::uint32_t freq = 0;
    while (off + 8 <= d.size()) {
        char id[5] = {};
        std::memcpy(id, d.data() + off, 4);
        std::uint32_t len = 0;
        std::memcpy(&len, d.data() + off + 4, 4);
        const std::size_t body = off + 8;
        if (body + len > d.size()) break;
        if (std::memcmp(id, "fmt ", 4) == 0 && len >= 16) {
            std::memcpy(&fmt, d.data() + body + 0, 2);
            std::memcpy(&channels, d.data() + body + 2, 2);
            std::memcpy(&freq, d.data() + body + 4, 4);
            std::memcpy(&bits, d.data() + body + 14, 2);
        } else if (std::memcmp(id, "data", 4) == 0 && fmt == 1 &&
                   (bits == 16 || bits == 8) && !wav_format_ok(channels, freq)) {
            break;   // Refused, the buffer stays empty
        } else if (std::memcmp(id, "data", 4) == 0 && fmt == 1 && bits == 16) {
            s.pcm.assign(d.begin() + static_cast<long>(body),
                         d.begin() + static_cast<long>(body + len));
            s.freq = static_cast<int>(freq);
            s.channels = channels;
            break;
        } else if (std::memcmp(id, "data", 4) == 0 && fmt == 1 && bits == 8) {
            // 8-bit unsigned -> s16 (a few samples ship 8-bit).
            s.pcm.resize(static_cast<std::size_t>(len) * 2);
            for (std::size_t i = 0; i < len; ++i) {
                const std::int16_t v =
                    static_cast<std::int16_t>((static_cast<int>(d[body + i]) - 128) << 8);
                std::memcpy(s.pcm.data() + i * 2, &v, 2);
            }
            s.freq = static_cast<int>(freq);
            s.channels = channels;
            break;
        }
        off = body + len + (len & 1);
    }
    return s;
}

SoundBuffer load_mp3_sound(const std::string& path) {
    SoundBuffer s;
    drmp3_config cfg{};
    drmp3_uint64 frames = 0;
    drmp3_int16* pcm =
        drmp3_open_file_and_read_pcm_frames_s16(path.c_str(), &cfg, &frames, nullptr);
    if (!pcm) return s;
    if (frames > 0 && cfg.channels > 0) {
        const std::size_t bytes =
            static_cast<std::size_t>(frames) * cfg.channels * sizeof(drmp3_int16);
        s.pcm.assign(reinterpret_cast<const std::uint8_t*>(pcm),
                     reinterpret_cast<const std::uint8_t*>(pcm) + bytes);
        s.freq = static_cast<int>(cfg.sampleRate);
        s.channels = static_cast<int>(cfg.channels);
    }
    drmp3_free(pcm, nullptr);
    return s;
}

#if GOC_HAVE_SDL3

AudioSystem::AudioSystem() {
    live_systems().push_back(this);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "[audio] SDL audio init failed: %s\n", SDL_GetError());
        return;
    }
    device_ = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (device_ == 0) {
        std::fprintf(stderr, "[audio] open device failed: %s\n", SDL_GetError());
        return;
    }
    valid_ = true;
}

AudioSystem::~AudioSystem() {
    auto& live = live_systems();
    live.erase(std::remove(live.begin(), live.end(), this), live.end());
    for (void*& v : voices_)
        if (v) SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(v));
    for (LoopVoice& lv : loops_)
        if (lv.stream)
            SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(lv.stream));
    if (music_) SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(music_));
    if (narration_)
        SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(narration_));
    if (device_) SDL_CloseAudioDevice(device_);
    // Balance the ctor's SDL_InitSubSystem (guarded: init may have failed).
    if (SDL_WasInit(SDL_INIT_AUDIO)) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void AudioSystem::set_sfx_volume(float g) {
    sfx_volume_ = std::clamp(g, 0.0f, 1.0f);
}

void AudioSystem::set_music_volume(float g) {
    music_volume_ = std::clamp(g, 0.0f, 1.0f);
    if (music_)
        SDL_SetAudioStreamGain(static_cast<SDL_AudioStream*>(music_),
                               music_gain());
}

void AudioSystem::set_music_muted(bool m) {
    music_muted_ = m;
    if (music_)
        SDL_SetAudioStreamGain(static_cast<SDL_AudioStream*>(music_),
                               music_gain());
}

void AudioSystem::play(const SoundBuffer& s, float gain) {
    if (!valid_ || !s.valid() || !sfx_enabled_) return;
    // Pick a free (drained) voice; steal voice 0 if all busy.
    int slot = -1;
    for (int i = 0; i < kVoices; ++i) {
        auto* st = static_cast<SDL_AudioStream*>(voices_[i]);
        if (!st) { slot = i; break; }
        if (SDL_GetAudioStreamQueued(st) == 0) { slot = i; break; }
    }
    if (slot < 0) slot = 0;
    if (voices_[slot]) {
        SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(voices_[slot]));
        voices_[slot] = nullptr;
    }
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = s.channels;
    spec.freq = s.freq;
    SDL_AudioStream* st = SDL_CreateAudioStream(&spec, nullptr);
    if (!st) return;
    if (!SDL_BindAudioStream(device_, st)) {
        SDL_DestroyAudioStream(st);
        return;
    }
    SDL_SetAudioStreamGain(st, gain * sfx_gain());
    SDL_PutAudioStreamData(st, s.pcm.data(), static_cast<int>(s.pcm.size()));
    SDL_FlushAudioStream(st);
    voices_[slot] = st;
}

// SoundMgr stop-all 0x6ABA70 stops every playing one-shot
// event (bit 0 -> 0x4017AD); the device keeps running.
void AudioSystem::stop_oneshots() {
    for (void*& v : voices_)
        if (v) SDL_ClearAudioStream(static_cast<SDL_AudioStream*>(v));
}

void AudioSystem::play_panned(const SoundBuffer& s, float lgain, float rgain) {
    if (!valid_ || !s.valid() || s.channels < 1) return;
    lgain = std::min(std::max(lgain, 0.0f), 1.0f);
    rgain = std::min(std::max(rgain, 0.0f), 1.0f);
    if (lgain <= 0.0f && rgain <= 0.0f) return;
    // Pre-mix the pan into a stereo copy (SDL streams carry one gain only).
    SoundBuffer mix;
    mix.freq = s.freq;
    mix.channels = 2;
    const std::size_t frames =
        s.pcm.size() / 2 / static_cast<std::size_t>(s.channels);
    mix.pcm.resize(frames * 4);
    const auto* in = reinterpret_cast<const std::int16_t*>(s.pcm.data());
    auto* out = reinterpret_cast<std::int16_t*>(mix.pcm.data());
    for (std::size_t f = 0; f < frames; ++f) {
        const std::int16_t l = in[f * static_cast<std::size_t>(s.channels)];
        const std::int16_t r =
            s.channels >= 2 ? in[f * static_cast<std::size_t>(s.channels) + 1]
                            : l;
        out[f * 2 + 0] = static_cast<std::int16_t>(l * lgain);
        out[f * 2 + 1] = static_cast<std::int16_t>(r * rgain);
    }
    play(mix, 1.0f);
}

int AudioSystem::loop_start(const SoundBuffer& s, float left, float right) {
    if (!valid_ || !s.valid() || s.channels != 1 || !sfx_enabled_) return -1;
    int slot = -1;
    for (int i = 0; i < kLoopVoices; ++i)
        if (!loops_[i].active) { slot = i; break; }
    if (slot < 0) return -1;
    LoopVoice& v = loops_[slot];
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = 2;
    spec.freq = s.freq;
    SDL_AudioStream* st = SDL_CreateAudioStream(&spec, nullptr);
    if (!st) return -1;
    if (!SDL_BindAudioStream(device_, st)) {
        SDL_DestroyAudioStream(st);
        return -1;
    }
    v.stream = st;
    v.src.assign(reinterpret_cast<const std::int16_t*>(s.pcm.data()),
                 reinterpret_cast<const std::int16_t*>(s.pcm.data()) +
                     s.pcm.size() / 2);
    v.freq = s.freq;
    v.pos = 0;
    v.left = left;
    v.right = right;
    v.active = true;
    loop_fill(v);
    return slot;
}

void AudioSystem::loop_set(int handle, float left, float right, float freq_ratio) {
    if (handle < 0 || handle >= kLoopVoices || !loops_[handle].active) return;
    LoopVoice& v = loops_[handle];
    v.left = left;
    v.right = right;
    // Doppler: SDL resamples future queued data by the reciprocal ratio
    // semantics (ratio > 1 plays faster = higher pitch), matching
    // freq/22050 from the game layer.
    SDL_SetAudioStreamFrequencyRatio(static_cast<SDL_AudioStream*>(v.stream),
                                     std::clamp(freq_ratio, 0.5f, 2.0f));
}

void AudioSystem::loop_stop(int handle) {
    if (handle < 0 || handle >= kLoopVoices || !loops_[handle].active) return;
    LoopVoice& v = loops_[handle];
    if (v.stream) SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(v.stream));
    v = LoopVoice{};
}

void AudioSystem::loop_fill(LoopVoice& v) {
    if (!v.stream || v.src.empty()) return;
    auto* st = static_cast<SDL_AudioStream*>(v.stream);
    // Keep about a third of a second queued; refill in ~150 ms slices so
    // gain/pan changes take effect quickly (the 100 ms timer pump analogue).
    const int target_bytes = v.freq * 4 / 3;
    if (v.freq < 7) return;   // An empty slice would never fill
    const std::size_t slice_frames = static_cast<std::size_t>(v.freq) * 3 / 20;
    // SP_SOUND gates ACTIVE voices too (UX9-02 mute verification catch):
    // loop_start refuses new voices when SFX is disabled, but a running
    // loop (engine, footsteps, siren - alive for as long as its entity
    // qualifies) must fall silent within one refill slice of the toggle,
    // not keep humming at the old gain until it happens to stop.
    const float mixer = sfx_enabled_ ? sfx_gain() : 0.0f;
    while (SDL_GetAudioStreamQueued(st) < target_bytes) {
        const float l = std::clamp(v.left, 0.0f, 1.0f) * mixer;
        const float r = std::clamp(v.right, 0.0f, 1.0f) * mixer;
        std::vector<std::int16_t> stereo(slice_frames * 2);
        for (std::size_t f = 0; f < slice_frames; ++f) {
            const std::int16_t mono = v.src[v.pos];
            v.pos = (v.pos + 1) % v.src.size();
            stereo[f * 2 + 0] = static_cast<std::int16_t>(mono * l);
            stereo[f * 2 + 1] = static_cast<std::int16_t>(mono * r);
        }
        if (!SDL_PutAudioStreamData(
                st, stereo.data(),
                static_cast<int>(stereo.size() * sizeof(std::int16_t))))
            break;
    }
}

void AudioSystem::loop_tick() {
    if (!valid_) return;
    for (int i = 0; i < kLoopVoices; ++i)
        if (loops_[i].active) loop_fill(loops_[i]);
}

void AudioSystem::play_music(const SoundBuffer& s) {
    if (!valid_ || !s.valid()) return;
    stop_music();
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = s.channels;
    spec.freq = s.freq;
    SDL_AudioStream* st = SDL_CreateAudioStream(&spec, nullptr);
    if (!st) return;
    // A paused track stays unbound until set_music_paused(false) binds it.
    if (!music_paused_ && !SDL_BindAudioStream(device_, st)) {
        SDL_DestroyAudioStream(st);
        return;
    }
    SDL_SetAudioStreamGain(st, music_gain());
    // SDL copies the data into the stream; the whole track is queued at once
    // (a 4-5 min track ~50 MB s16 stereo -- fine, and freed on stop/replace).
    SDL_PutAudioStreamData(st, s.pcm.data(), static_cast<int>(s.pcm.size()));
    SDL_FlushAudioStream(st);
    music_ = st;
}

bool AudioSystem::music_playing() const {
    if (!music_) return false;
    auto* st = static_cast<SDL_AudioStream*>(music_);
    // Queued = not yet consumed by the device; available = converted but not
    // fetched. Both zero => the track has fully drained (end of track).
    return SDL_GetAudioStreamQueued(st) > 0 || SDL_GetAudioStreamAvailable(st) > 0;
}

void AudioSystem::stop_music() {
    if (!music_) return;
    SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(music_));
    music_ = nullptr;
}

void AudioSystem::set_music_paused(bool paused) {
    // Unbind/rebind the music stream alone (the queued track survives):
    // SDL_PauseAudioStreamDevice pauses the whole shared logical device,
    // which silenced every SFX voice — and a reel's soundtrack under the
    // reel duck — while the CD-track pause (CdAudio_Pause) stops music only.
    if (paused == music_paused_) return;
    music_paused_ = paused;
    if (!music_) return;
    auto* st = static_cast<SDL_AudioStream*>(music_);
    if (paused)
        SDL_UnbindAudioStream(st);
    else
        SDL_BindAudioStream(device_, st);
}

void AudioSystem::set_suspended(bool on) {
    suspended_ = on;
    if (!valid_) return;
    if (on)
        SDL_PauseAudioDevice(device_);
    else
        SDL_ResumeAudioDevice(device_);
}

void AudioSystem::voice_start(const SoundBuffer& s) {
    voice_stop();
    if (!valid_ || !s.valid() || !sfx_enabled_) return;
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = s.channels;
    spec.freq = s.freq;
    SDL_AudioStream* st = SDL_CreateAudioStream(&spec, nullptr);
    if (!st) return;
    if (!SDL_BindAudioStream(device_, st)) {
        SDL_DestroyAudioStream(st);
        return;
    }
    SDL_SetAudioStreamGain(st, sfx_gain());
    SDL_PutAudioStreamData(st, s.pcm.data(), static_cast<int>(s.pcm.size()));
    SDL_FlushAudioStream(st);
    narration_ = st;
}

bool AudioSystem::voice_playing() const {
    if (!narration_) return false;
    auto* st = static_cast<SDL_AudioStream*>(narration_);
    // Same drain test as the music channel (0x730F80 "voice still playing").
    return SDL_GetAudioStreamQueued(st) > 0 || SDL_GetAudioStreamAvailable(st) > 0;
}

void AudioSystem::voice_stop() {
    if (!narration_) return;
    SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(narration_));
    narration_ = nullptr;
}

#else  // headless stub

AudioSystem::AudioSystem() { live_systems().push_back(this); }
AudioSystem::~AudioSystem() {
    auto& live = live_systems();
    live.erase(std::remove(live.begin(), live.end(), this), live.end());
}
void AudioSystem::set_sfx_volume(float g) {
    sfx_volume_ = std::clamp(g, 0.0f, 1.0f);
}
void AudioSystem::set_music_volume(float g) {
    music_volume_ = std::clamp(g, 0.0f, 1.0f);
}
void AudioSystem::set_music_muted(bool m) { music_muted_ = m; }
void AudioSystem::play(const SoundBuffer&, float) {}
void AudioSystem::play_panned(const SoundBuffer&, float, float) {}
void AudioSystem::stop_oneshots() {}
int AudioSystem::loop_start(const SoundBuffer&, float, float) { return -1; }
void AudioSystem::loop_set(int, float, float, float) {}
void AudioSystem::loop_stop(int) {}
void AudioSystem::loop_fill(LoopVoice&) {}
void AudioSystem::loop_tick() {}
void AudioSystem::play_music(const SoundBuffer&) {}
bool AudioSystem::music_playing() const { return false; }
void AudioSystem::stop_music() {}
void AudioSystem::set_music_paused(bool paused) { music_paused_ = paused; }
void AudioSystem::set_suspended(bool on) { suspended_ = on; }
void AudioSystem::voice_start(const SoundBuffer&) {}
bool AudioSystem::voice_playing() const { return false; }
void AudioSystem::voice_stop() {}

#endif

void notify_window_focus(bool focused) {
    for (AudioSystem* a : live_systems()) a->set_suspended(!focused);
}

}  // namespace goc::platform
