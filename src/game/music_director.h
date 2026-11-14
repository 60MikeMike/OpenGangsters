// The CD-audio jukebox: a faithful port of Jukebox_NextTrack (0x515B40,
//) over streamed files instead of MCI redbook
// ("the recode should ship replacement music and skip
// MCI entirely" -- the GOG build ships the CD audio as Music\1..7.mp3).
//
// Track ids are ORIGINAL CD track numbers (jukebox struct +0x8):
//   1    = the data track (never playable),
//   2..5 = game-music rotation (sequential wrap or the rand()&7 picker),
//   6..7 = the AMBIENT tracks (alternate while the context's ambient
//          option is on),
//   8    = the 12-second bonus track (reachable only via repeat-one, as in
//          the original options screen's RepeatTrack setting).
// GOG's rip maps CD track N -> Music\(N-1).mp3 (verified against the MCDI
// table-of-contents frame embedded in the MP3 ID3 tags: the first audio
// track starts ~29 min into the disc, after the data track, and the seven
// file lengths match the seven TOC gaps exactly).
//
// Options mirror the registry defaults (WriteAllDefaultSettingsToRegistry
// 0x5949C0 / the seed 0x514D40): RandomPlay=0, ContPlay=1, RepeatPlay=0,
// GameAmbient=0, InterfaceAmbient=0.
//
// The CD object's bytes +3 / +4 are GameAmbient
// ("Ambient in City", widget 131) and InterfaceAmbient ("Ambient in Gang
// Organizer", 132) — written by the in-game CD-player panel's apply
// 0x704BA0 and seeded from the registry by 0x514D40. 0x515B40(a2) plays the
// ambient pair 6/7 when the CONTEXT's byte is set: a2 = 1 inside the
// management book (+4), a2 = 0 on the street / the front end (+3). The
// context switches re-pick only when the two bytes differ (book open
// 0x738AA0: `+3 != +4 -> 0x515B40(1)`; city return 0x738C50: the same with
// 0). The old recode model (one "combat request" raising tracks 6-7 for
// 30 s after a shot) was a misreading of these bytes and is gone: retail
// has no combat music.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/rng/rng.h"

namespace goc::game {

class MusicDirector {
public:
    // CD-music options (registry: RandomPlay / ContPlay / RepeatPlay+Track,
    // GameAmbient / InterfaceAmbient).
    bool random = false;
    bool cont_play = true;
    bool repeat_one = false;
    int fixed_track = 2;              // jukebox +0xC RepeatTrack (2..8)
    bool game_ambient = false;        // +3 GameAmbient (street / menu)
    bool interface_ambient = false;   // +4 InterfaceAmbient (the book)

    int current() const { return cur_; }
    // +8 CurrentTrack written directly (the 0x704BA0 apply).
    void set_current(int t) { cur_ = t; }

    // The 0x738AA0 / 0x738C50 context-switch gate: a book open / close
    // re-picks only while the two ambient bytes differ.
    bool ambient_split() const { return game_ambient != interface_ambient; }

    // Deterministic seeding of the random picker (tests / parity runs).
    void seed_random(std::uint32_t s) { rng_.seed(s); }

    // Jukebox_NextTrack 0x515B40(a2): pick + latch the next CD track id;
    // `interface` = a2 (1 = the management book is up).
    int next_track(bool interface = false) {
        if (interface ? interface_ambient : game_ambient) {
            // Alternate the ambient tracks: 6,7,6,7... (entry from any
            // non-ambient track lands on 6).
            if (cur_ < 6 || ++cur_ >= 8) cur_ = 6;
            return cur_;
        }
        if (!random) {
            if (repeat_one) {
                cur_ = fixed_track;
                return cur_;
            }
            if (++cur_ >= 6) cur_ = 2;   // sequential wrap 2..5
            return cur_;
        }
        // Random: r = rand()&7, reroll while it equals the current track
        // (cur-2) or falls outside 0..3; play r+2 (tracks 2..5).
        int r = 0;
        do {
            do {
                r = static_cast<int>(rng_.next_u32()) & 7;
            } while (cur_ - r == 2);
        } while (r >= 4);
        cur_ = r + 2;
        return cur_;
    }

private:
    // Start at 5 so the first sequential pick is track 2 (the first audio
    // track on the disc); the original seeded +0x8 from the CurrentTrack
    // registry value.
    int cur_ = 5;
    // rand() parity: the original used the CRT LCG; rand()&7 keeps only the
    // low 3 bits of (state>>16)&0x7FFF, which Msvc1998Rng reproduces 1:1.
    core::Msvc1998Rng rng_{0x2A5F3C1Du};
};

// The in-game CD-player panel's UI bytes (book
// panel +17016..+17029). The radio / toggle bytes are 0 off, 1 lit, 2
// greyed (both ambients on greys the three play-mode radios).
struct CdPanel {
    std::uint8_t random = 0;      // +17016 radio 128 "Random Play"
    std::uint8_t cont = 0;        // +17017 radio 129 "Continuous Play"
    std::uint8_t repeat = 0;      // +17018 radio 130 "Repeat Play"
    int track = 0;                // +17020 the selected track (2..6)
    std::uint8_t game_amb = 0;    // +17024 toggle 131 "Ambient in City"
    std::uint8_t iface_amb = 0;   // +17025 toggle 132 "Ambient in Gang
                                  //        Organizer"
    std::uint8_t track_lit[4] = {};   // +17026..29 rows 135..138 (tracks 2..5)

    void light_track() {
        for (std::uint8_t& b : track_lit) b = 0;
        if (track >= 2 && track < 6)
            track_lit[static_cast<std::size_t>(track - 2)] = 1;
    }
};

// The seven registry values the apply writes (0x704BA0: under the CD
// critical section, BEFORE the restart rule moves +8 / +0xC).
struct CdKeys {
    int random = 0, cont = 1, repeat = 0, game_amb = 0, iface_amb = 0;
    int current = 2, repeat_track = 0;
};

// 0x704A50 (the panel's open init): the UI bytes from the CD object. The
// track row lights for 2..5 — retail lights +17024+track for 2..6, so a
// track of 6 writes +17030 (the Test SFX lit byte); the recode keeps the
// test state separate and drops that latent stale lit.
inline void cd_panel_open(const MusicDirector& j, CdPanel& ui) {
    if (j.game_ambient && j.interface_ambient) {
        ui.random = ui.cont = ui.repeat = 2;
    } else {
        ui.random = j.random ? 1 : 0;
        ui.cont = j.cont_play ? 1 : 0;
        ui.repeat = j.repeat_one ? 1 : 0;
    }
    ui.game_amb = j.game_ambient ? 1 : 0;
    ui.iface_amb = j.interface_ambient ? 1 : 0;
    ui.light_track();
}

// 0x704BA0 (the panel's apply, every CD-panel click): copy the UI bytes
// into the CD object, force ContPlay when no play mode is set (unless both
// ambients are on), report the seven registry values, then the restart
// rule — returns true where retail calls 0x515B40(1): InterfaceAmbient
// changed either way, or (InterfaceAmbient off) the track changed (Repeat:
// RepeatTrack = track; else CurrentTrack = track - 1 so the advance lands
// on it). Last the UI rebuild.
inline bool cd_panel_apply(MusicDirector& j, CdPanel& ui, CdKeys* keys) {
    const bool old_ia = j.interface_ambient;
    const int old_cur = j.current();
    j.random = ui.random == 1;
    j.cont_play = ui.cont == 1;
    j.repeat_one = ui.repeat == 1;
    j.game_ambient = ui.game_amb == 1;
    j.interface_ambient = ui.iface_amb == 1;
    j.set_current(ui.track);
    if ((!j.interface_ambient || !j.game_ambient) && !j.random &&
        !j.cont_play && !j.repeat_one)
        j.cont_play = true;
    if (keys) {
        keys->random = j.random ? 1 : 0;
        keys->cont = j.cont_play ? 1 : 0;
        keys->repeat = j.repeat_one ? 1 : 0;
        keys->game_amb = j.game_ambient ? 1 : 0;
        keys->iface_amb = j.interface_ambient ? 1 : 0;
        keys->current = j.current();
        keys->repeat_track = j.fixed_track;
    }
    bool restart = false;
    if (j.interface_ambient) {
        restart = !old_ia;
    } else if (old_ia) {
        restart = true;
    } else if (old_cur != j.current()) {
        if (j.repeat_one)
            j.fixed_track = j.current();
        else
            j.set_current(j.current() - 1);
        restart = true;
    }
    if (j.game_ambient && j.interface_ambient) {
        ui.random = ui.cont = ui.repeat = 2;
    } else {
        ui.random = j.random ? 1 : 0;
        ui.cont = j.cont_play ? 1 : 0;
        ui.repeat = j.repeat_one ? 1 : 0;
    }
    ui.game_amb = j.game_ambient ? 1 : 0;
    ui.iface_amb = j.interface_ambient ? 1 : 0;
    for (std::uint8_t& b : ui.track_lit) b = 0;
    if (ui.track >= 2 && ui.track < 6) {
        ui.track_lit[static_cast<std::size_t>(ui.track - 2)] = 1;
        j.fixed_track = ui.track;
    }
    return restart;
}

// The view's per-frame tail (0x5EC440 L334-344): InterfaceAmbient off ->
// the track mirrors the CD object's current track (row re-lit, 2..5);
// both ambients on -> track 6.
inline void cd_panel_frame(const MusicDirector& j, CdPanel& ui) {
    if (j.interface_ambient) {
        if (j.game_ambient) ui.track = 6;
    } else {
        ui.track = j.current();
        ui.light_track();
    }
}

}  // namespace goc::game
