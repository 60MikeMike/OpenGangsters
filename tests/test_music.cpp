// Soundtrack tests: the MusicDirector jukebox logic (Jukebox_NextTrack
// 0x515B40 port) and a full dr_mp3 decode of the GOG CD-audio rip
// (Music\1..7.mp3). Decode expectations come from the TLEN (length-ms)
// ID3 frames GOG embedded in each file, which themselves match the CD
// table-of-contents MCDI frame gap-for-gap.
#include <cstdio>
#include <filesystem>
#include <set>

#include "game/music_director.h"
#include "platform/audio/audio.h"
#include "test_framework.h"

namespace fs = std::filesystem;

GOC_TEST(music_jukebox_sequential_wrap) {
    goc::game::MusicDirector j;
    // Registry defaults: RandomPlay=0, ContPlay=1, RepeatPlay=0 (0x5949C0).
    EXPECT(!j.random);
    EXPECT(j.cont_play);
    EXPECT(!j.repeat_one);
    // First pick is CD track 2 (first audio track), then 3,4,5 and wrap to 2.
    EXPECT_EQ(j.next_track(), 2);
    EXPECT_EQ(j.next_track(), 3);
    EXPECT_EQ(j.next_track(), 4);
    EXPECT_EQ(j.next_track(), 5);
    EXPECT_EQ(j.next_track(), 2);
}

// (re-pinned from the old combat request): jukebox +3 / +4 are the
// GameAmbient / InterfaceAmbient options (0x514D40); NextTrack(a2) plays the
// ambient pair 6,7 when the context's option is on (a2 = 1 the management
// screen reads +4, a2 = 0 the street / menu reads +3), else the 2..5 row.
GOC_TEST(sweep32_jukebox_ambient_options_by_context) {
    goc::game::MusicDirector j;
    EXPECT(!j.game_ambient && !j.interface_ambient);   // 0x5949C0 defaults
    EXPECT(!j.ambient_split());
    EXPECT_EQ(j.next_track(false), 2);
    EXPECT_EQ(j.next_track(true), 3);   // both off: the normal row
    j.interface_ambient = true;
    EXPECT(j.ambient_split());          // a book open / close re-picks
    EXPECT_EQ(j.next_track(true), 6);   // entry from 2..5 lands on 6
    EXPECT_EQ(j.next_track(true), 7);
    EXPECT_EQ(j.next_track(true), 6);   // 7 wraps back to 6
    EXPECT_EQ(j.next_track(false), 2);  // street: ++6 = 7 >= 6 wraps to 2
    j.game_ambient = true;
    EXPECT(!j.ambient_split());
    EXPECT_EQ(j.next_track(false), 6);
}

// The CD-player panel over the jukebox - the
// open init 0x704A50, the apply 0x704BA0 (ContPlay forced when no play mode
// is set, the seven keys, the restart rule: InterfaceAmbient changed either
// way, or a new track - Repeat: RepeatTrack = track, else CurrentTrack =
// track - 1 so the advance lands on it) and the per-frame tail.
GOC_TEST(music_cd_panel_apply_rules_regrade2) {
    using goc::game::CdKeys;
    using goc::game::CdPanel;
    goc::game::MusicDirector j;
    CdPanel ui;
    goc::game::cd_panel_open(j, ui);
    EXPECT(ui.random == 0 && ui.cont == 1 && ui.repeat == 0);
    goc::game::cd_panel_frame(j, ui);   // the track mirrors +8 (2..5 lit)
    EXPECT_EQ(ui.track, 5);
    EXPECT(ui.track_lit[3] == 1 && ui.track_lit[0] == 0);
    // 128 Random: no restart (same track), the keys report the new mode.
    ui.random = 1;
    ui.cont = 0;
    CdKeys k;
    EXPECT(!goc::game::cd_panel_apply(j, ui, &k));
    EXPECT(j.random && !j.cont_play && k.random == 1 && k.cont == 0);
    EXPECT_EQ(k.current, 5);
    // A track row (3) with Continuous: restart, CurrentTrack = 2 in the
    // object (the key keeps 3), so the advance lands on 3.
    ui.random = 0;
    ui.cont = 1;
    ui.track = 3;
    EXPECT(goc::game::cd_panel_apply(j, ui, &k));
    EXPECT(k.current == 3 && j.current() == 2);
    EXPECT(j.fixed_track == 3 && ui.track_lit[1] == 1);
    EXPECT_EQ(j.next_track(true), 3);
    // No play mode at all -> ContPlay forced (and the radio re-lit).
    ui.random = ui.cont = ui.repeat = 0;
    goc::game::cd_panel_apply(j, ui, &k);
    EXPECT(j.cont_play && k.cont == 1 && ui.cont == 1);
    // Repeat + a new track: RepeatTrack = track; the key carries the OLD
    // RepeatTrack (written before the restart rule).
    ui.cont = 0;
    ui.repeat = 1;
    ui.track = 5;
    EXPECT(goc::game::cd_panel_apply(j, ui, &k));
    EXPECT(k.repeat_track == 3 && j.fixed_track == 5 && j.current() == 5);
    // Both ambients on: InterfaceAmbient switched on -> restart; the three
    // radios grey (2); the tail parks the track at 6.
    ui.game_amb = 1;
    ui.iface_amb = 1;
    EXPECT(goc::game::cd_panel_apply(j, ui, &k));
    EXPECT(ui.random == 2 && ui.cont == 2 && ui.repeat == 2);
    goc::game::cd_panel_frame(j, ui);
    EXPECT_EQ(ui.track, 6);
    // 132 off (1 -> 0 parks the track at 6): restart, ContPlay forced.
    ui.iface_amb = 0;
    ui.track = 6;
    EXPECT(goc::game::cd_panel_apply(j, ui, &k));
    EXPECT(!j.interface_ambient && j.game_ambient && j.cont_play);
    EXPECT(ui.random == 0 && ui.cont == 1 && ui.repeat == 0);
}

GOC_TEST(music_jukebox_random_avoids_repeat) {
    goc::game::MusicDirector j;
    j.random = true;
    j.seed_random(1234);
    int prev = j.current();
    std::set<int> seen;
    for (int i = 0; i < 200; ++i) {
        const int t = j.next_track();
        EXPECT(t >= 2 && t <= 5);   // random mode only picks the 4 game tracks
        EXPECT(t != prev);          // reroll while rand()&7 == current-2
        seen.insert(t);
        prev = t;
    }
    EXPECT_EQ(seen.size(), std::size_t{4});   // all four tracks reachable
}

GOC_TEST(music_jukebox_repeat_one_fixed_track) {
    goc::game::MusicDirector j;
    j.repeat_one = true;
    j.fixed_track = 8;   // the 12-second bonus track (RepeatTrack setting)
    EXPECT_EQ(j.next_track(), 8);
    EXPECT_EQ(j.next_track(), 8);
    EXPECT_EQ(j.current(), 8);
    // The context's ambient option still overrides repeat-one (checked
    // first in 0x515B40).
    j.game_ambient = true;
    EXPECT_EQ(j.next_track(), 6);
    j.game_ambient = false;
    EXPECT_EQ(j.next_track(), 8);
}

GOC_TEST(music_gog_rip_decodes) {
    const fs::path music = fs::path(GOC_GAME_ROOT) / "Music";
    std::error_code ec;
    if (!fs::exists(music, ec)) { std::printf("  (skipped: no install)\n"); return; }

    // Expected lengths (seconds) from the files' TLEN ID3 frames.
    const double want[7] = {243.000, 270.826, 280.120, 159.853,
                            242.306, 245.000, 12.013};
    for (int t = 1; t <= 7; ++t) {
        const fs::path p = music / (std::to_string(t) + ".mp3");
        if (!fs::exists(p, ec)) { std::printf("  (missing %d.mp3)\n", t); continue; }
        const goc::platform::SoundBuffer s =
            goc::platform::load_mp3_sound(p.string());
        EXPECT(s.valid());
        if (!s.valid()) continue;
        EXPECT(s.channels == 1 || s.channels == 2);
        EXPECT(s.freq >= 22050);
        const double secs =
            static_cast<double>(s.pcm.size() / 2 / static_cast<std::size_t>(s.channels)) /
            s.freq;
        std::printf("  %d.mp3: %d Hz %dch %.1fs\n", t, s.freq, s.channels, secs);
        // Within 2 s of the tagged length (MP3 encoder/decoder padding).
        EXPECT(secs > want[t - 1] - 2.0 && secs < want[t - 1] + 2.0);
    }
}

// A window focus loss suspends the whole device
// (retail WM_ACTIVATE -> SoundStage_suspendAll 0x732F50 / resumeAll 0x733100)
// for every live AudioSystem, and the music pause is a separate switch — the
// old SDL_PauseAudioStreamDevice music pause froze the shared device, so "M"
// and the reel music duck silenced every SFX voice with it.
GOC_TEST(audio_focus_suspend_independent_of_music_pause) {
    goc::platform::AudioSystem a;
    EXPECT(!a.suspended());
    EXPECT(!a.music_paused());
    goc::platform::notify_window_focus(false);
    EXPECT(a.suspended());
    EXPECT(!a.music_paused());          // focus does not touch the music switch
    goc::platform::notify_window_focus(true);
    EXPECT(!a.suspended());
    a.set_music_paused(true);
    EXPECT(a.music_paused());
    EXPECT(!a.suspended());             // the music pause does not suspend SFX
    goc::platform::notify_window_focus(false);
    goc::platform::notify_window_focus(true);
    EXPECT(a.music_paused());           // a resume keeps the user's music pause
    a.set_music_paused(false);
    EXPECT(!a.music_paused());
    {
        goc::platform::AudioSystem b;   // a second live system hears focus too
        goc::platform::notify_window_focus(false);
        EXPECT(a.suspended() && b.suspended());
        goc::platform::notify_window_focus(true);
    }
    goc::platform::notify_window_focus(false);   // b unregistered on destruction
    EXPECT(a.suspended());
    goc::platform::notify_window_focus(true);
}
