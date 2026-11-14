// The authentic sound-event playback adapter, moved out
// of app.cpp verbatim (the frame driver's sound feed and the book's
// refusal voice drive it).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "assets/sound_dat.h"
#include "core/sim/world.h"
#include "game/sound_events.h"
#include "platform/audio/audio.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

// ---- authentic sound-event playback adapter ---------------------------------
// game/sound_events.h hosts the SoundMgr port (the RE'd bark/refusal/entity
// tables, Log.dat pan curve, attenuation and the camera-gated speech queue);
// this adapter maps its playback commands onto the platform AudioSystem:
// lazy-decoded buffer caches (Sound.dat clips by INDEX, Samples\*.wav by
// path), the speech channel's real sample length, the looping engine/footstep
// voices, and the order-refused speech (PlayOrderRefusedSpeech 0x5BBEE0).
// Buffers decode lazily and cache; a missing file logs once and stays silent.
struct SoundDirector {
    platform::AudioSystem* audio = nullptr;
    const platform::Vfs* vfs = nullptr;
    const goc::assets::SoundDat* dat = nullptr;
    // DEFAULT_GENDER identity bit (A-01/R6): the player-issued order
    // refusals speak in the leader's voice.
    bool leader_female = false;
    SoundEventService service;

    // Observe the world and play everything the service emits this frame.
    // Returns true when a combat one-shot fired (jukebox combat request).
    bool update(core::World& world, const SoundListener& lis, double dt) {
        refusal_hold_ = std::max(0.0, refusal_hold_ - dt);
        if (audio == nullptr) return false;
        bool combat = false;
        for (const AudioEvent& ev : service.update(world, lis, dt)) {
            combat = combat || ev.combat;
            switch (ev.type) {
                case AudioEvent::Type::Clip: {
                    if (const platform::SoundBuffer* b = clip_buffer(ev.sample))
                        audio->play_panned(*b, ev.left, ev.right);
                    break;
                }
                case AudioEvent::Type::Bark: {
                    const platform::SoundBuffer* b =
                        sample_buffer(bark_rel_path(ev.bark_id, ev.female));
                    if (b != nullptr) {
                        audio->play_panned(*b, ev.left, ev.right);
                        // Hold the single speech channel for the sample's
                        // real length (SoundMgr +0x2804 handle equivalent).
                        service.on_bark_started(duration(*b) + 0.1);
                    }
                    break;
                }
                case AudioEvent::Type::Voice: {
                    if (const platform::SoundBuffer* b = sample_buffer(ev.rel_path))
                        audio->play_panned(*b, ev.left, ev.right);
                    break;
                }
                case AudioEvent::Type::Refusal: {
                    // The sim-side reasoned refusals (bomb -6,
                    // bribe/setup -7, intimidate -2...) route through the
                    // same 0x5BBEE0 path as the app's booking denies —
                    // the hold window models the +0x33EC idle gate. The
                    // event carries the executor's voice.
                    play_refusal(ev.reason, ev.female);
                    break;
                }
            }
        }
        // Reconcile the looping voices (engines/footsteps/sirens) with the
        // wants. An entity whose SAMPLE changed (drive->idle, pursuit siren
        // -> precinct siren) restarts its voice on the new clip.
        std::map<std::uint32_t, LoopHandle> next;
        for (const LoopWant& w : service.loops()) {
            auto it = loop_handles_.find(w.entity);
            if (it != loop_handles_.end() && it->second.sample == w.sample) {
                audio->loop_set(it->second.handle, w.left, w.right,
                                w.freq_ratio);
                next.emplace(w.entity, it->second);
                loop_handles_.erase(it);
            } else {
                if (it != loop_handles_.end()) {
                    audio->loop_stop(it->second.handle);
                    loop_handles_.erase(it);
                }
                if (const platform::SoundBuffer* b = clip_buffer(w.sample)) {
                    const int h = audio->loop_start(*b, w.left, w.right);
                    if (h >= 0) next.emplace(w.entity, LoopHandle{w.sample, h});
                }
            }
        }
        for (const auto& [ent, lh] : loop_handles_) audio->loop_stop(lh.handle);
        loop_handles_ = std::move(next);
        audio->loop_tick();
        return combat;
    }

    // SoundMgr stop-all 0x6ABA70 (the weekly rollover's step 2).
    void stop_all() {
        service.stop_all();
        stop_loops();
        if (audio != nullptr) audio->stop_oneshots();
    }

    // A session build - silence everything and restart the
    // observer on the new world (SoundEventService::reset).
    void reset_session() {
        stop_all();
        service.reset();
        refusal_hold_ = 0.0;
    }

    // Drop every looping voice (scene change / return to menu).
    void stop_loops() {
        if (audio != nullptr)
            for (const auto& [ent, lh] : loop_handles_)
                audio->loop_stop(lh.handle);
        loop_handles_.clear();
    }

    // Order-refused voice (0x5BBEE0): reason -12..-1 -> Samples wav. The
    // original gated on the owner object's own voice handle (+0x33EC),
    // separate from the bark queue - modelled as a local hold window.
    // Defaults to the leader's DEFAULT_GENDER voice (the refusal answers
    // the player's own order click).
    void play_refusal(int reason) { play_refusal(reason, leader_female); }
    void play_refusal(int reason, bool female) {
        if (audio == nullptr || refusal_hold_ > 0.0) return;
        const std::string rel = refusal_rel_path(reason, female);
        if (rel.empty()) return;
        const platform::SoundBuffer* b = sample_buffer(rel);
        if (b == nullptr) return;
        audio->play(*b, 0.85f);
        refusal_hold_ = duration(*b) + 0.1;
    }

private:
    static double duration(const platform::SoundBuffer& b) {
        const std::size_t frames =
            b.pcm.size() / 2 / static_cast<std::size_t>(std::max(1, b.channels));
        return static_cast<double>(frames) / std::max(1, b.freq);
    }

    const platform::SoundBuffer* sample_buffer(const std::string& rel) {
        if (rel.empty()) return nullptr;
        auto it = samples_.find(rel);
        if (it == samples_.end()) {
            platform::SoundBuffer b;
            if (vfs != nullptr) {
                if (auto p = vfs->resolve(rel))
                    b = platform::load_wav_sound(p->string());
            }
            if (!b.valid())
                std::fprintf(stderr, "[sound] missing sample %s\n", rel.c_str());
            it = samples_.emplace(rel, std::move(b)).first;
        }
        return it->second.valid() ? &it->second : nullptr;
    }

    const platform::SoundBuffer* clip_buffer(int idx) {
        auto it = clips_.find(idx);
        if (it == clips_.end()) {
            platform::SoundBuffer b;
            if (is_construction_sample(idx)) {
                // Construction beds: the synthetic id range routes
                // at the five Sound\*.raw files (static loader 0x733460 -
                // headerless mono s16 22050; the same load_raw_sound path
                // as Click/NotValid/IncommingMessage).
                const std::string rel =
                    construction_raw_rel(idx - kSampleConstructionBase);
                if (vfs != nullptr) {
                    if (auto p = vfs->resolve(rel))
                        b = platform::load_raw_sound(p->string());
                }
                if (!b.valid())
                    std::fprintf(stderr, "[sound] missing raw %s\n",
                                 rel.c_str());
            } else if (dat != nullptr &&
                       dat->valid_clip(static_cast<std::size_t>(idx))) {
                const goc::assets::SoundClip& c =
                    dat->clip(static_cast<std::size_t>(idx));
                b.freq = dat->sample_rate();
                b.channels = 1;
                b.pcm.resize(c.pcm.size() * 2);
                if (!c.pcm.empty())
                    std::memcpy(b.pcm.data(), c.pcm.data(), c.pcm.size() * 2);
            }
            it = clips_.emplace(idx, std::move(b)).first;
        }
        return it->second.valid() ? &it->second : nullptr;
    }

    double refusal_hold_ = 0.0;
    struct LoopHandle {
        int sample = -1;   // Sound.dat def the voice is playing
        int handle = -1;   // AudioSystem loop-voice handle
    };
    std::map<std::uint32_t, LoopHandle> loop_handles_;   // entity -> voice
    std::map<std::string, platform::SoundBuffer> samples_;
    std::map<int, platform::SoundBuffer> clips_;
};

}  // namespace goc::game
