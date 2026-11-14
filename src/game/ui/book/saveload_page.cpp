#include "game/ui/book/saveload_page.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <system_error>
#include <utility>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/ui/book/objectives_page.h"
#include "game/ui/hud_style.h"

namespace goc::game::ui::book {

bool ensure_slot_dir(const std::string& slot_path) {
    const std::filesystem::path dir = std::filesystem::path(slot_path).parent_path();
    if (dir.empty()) return true;   // the working directory itself
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return std::filesystem::is_directory(dir, ec);
}

using assets::Rgba;

namespace {

// A SaveAndLoad.spr record's frame rect on the active rung: the frame's
// pixel size is set-native (the hi rung's 800 art 1:1 at the page scale,
// the 640 art through W()) — exactly BookPaint::put_at's blit box. :
// with the frame's hot spot, the retail blit's: knob fr44 (6,2 / 4,1), fr45
// (9,1 / 14,6) paint and hit there.
WidgetRect art_rect(const PageSpace& ps, const AppAssets& a, const B& b,
                    std::size_t fr) {
    const auto& bank = book_bank(a, ps.hi, a.sav_bank);
    int w = 0, h = 0, hx = 0, hy = 0;
    if (bank && fr < bank->size()) {
        w = (*bank)[fr].w;
        h = (*bank)[fr].h;
        hx = static_cast<int>((*bank)[fr].hotspot_x * ps.s);
        hy = static_cast<int>((*bank)[fr].hotspot_y * ps.s);
    }
    const int sw = ps.hi ? static_cast<int>(w * ps.s) : ps.W(w);
    const int sh = ps.hi ? static_cast<int>(h * ps.s) : ps.W(h);
    return {ps.BX(b) + hx, ps.BY(b) + hy, sw, sh};
}

// A widget record (x, y, w, h — native per rung) on the active rung.
WidgetRect rec_rect(const PageSpace& ps, int x6, int y6, int w6, int h6,
                    int x8, int y8, int w8, int h8) {
    if (ps.hi)
        return {ps.ox + static_cast<int>(x8 * ps.s),
                ps.oy + static_cast<int>(y8 * ps.s),
                static_cast<int>(w8 * ps.s), static_cast<int>(h8 * ps.s)};
    return {ps.X(x6), ps.Y(y6), ps.W(w6), ps.W(h6)};
}

// The slot rows: the name record @444+20i, the date record @684+20i.
WidgetRect slot_name_rect(const PageSpace& ps, int i) {
    return rec_rect(ps, kBSaveSlot0.x6, kBSaveSlot0.y6 + kSaveSlotPitch6 * i,
                    kSaveSlotW, kSaveSlotH6, kBSaveSlot0.x8,
                    kBSaveSlot0.y8 + kSaveSlotPitch8 * i, kSaveSlotW,
                    kSaveSlotH8);
}
WidgetRect slot_date_rect(const PageSpace& ps, int i) {
    return rec_rect(ps, kBSaveDate0.x6, kBSaveDate0.y6 + kSaveSlotPitch6 * i,
                    kSaveDateW, kSaveSlotH6, kBSaveDate0.x8,
                    kBSaveDate0.y8 + kSaveSlotPitch8 * i, kSaveDateW,
                    kSaveSlotH8);
}
// The CD panel's track rows (@944+20i, widget ids 135-138).
WidgetRect track_rect(const PageSpace& ps, int i) {
    return rec_rect(ps, kBOptTrack0.x6, kBOptTrack0.y6 + kOptTrackPitch6 * i,
                    kOptTrackW6, kOptTrackH6, kBOptTrack0.x8,
                    kBOptTrack0.y8 + kOptTrackPitch8 * i, kOptTrackW8,
                    kOptTrackH8);
}

// A knob record moved down its travel (0x4780F0: HIWORD(y) += offset).
B knob_berth(const B& b, int off) {
    return B{b.x6, static_cast<short>(b.y6 + off), b.x8,
             static_cast<short>(b.y8 + off)};
}

// piece3 frame by state: 0 normal, 1 lit, 2 the alt (greyed) face.
std::size_t face(std::size_t n, std::size_t l, std::size_t alt, int state) {
    return state == 2 ? alt : state == 1 ? l : n;
}

// The knob offsets laid out for the rung (0x704990 at panel open; the 800
// travel differs, so a rung change re-derives them from the volumes).
void sync_offsets(OptionsState& o, bool hi) {
    if (o.off_rung == (hi ? 1 : 0)) return;
    o.sfx_off = SaveLoadPage::knob_offset(o.sfx_vol, hi);
    o.cd_off = SaveLoadPage::knob_offset(o.cd_vol, hi);
    o.off_rung = hi ? 1 : 0;
}

}  // namespace

int SaveLoadPage::knob_travel(bool hi) {
    return hi ? kOptKnobTravel8 : kOptKnobTravel6;
}

int SaveLoadPage::knob_offset(int vol, bool hi) {
    const int tr = knob_travel(hi);
    return tr - ((tr * std::clamp(vol, 0, 255)) >> 8);
}

int SaveLoadPage::knob_volume(int off, bool hi) {
    const int tr = knob_travel(hi);
    const int v = ((tr - std::clamp(off, 0, tr)) << 8) / tr;
    return v > 255 ? 255 : v;   // LOBYTE(-1)
}

std::string SaveLoadPage::slot_path(int i) const {
    const std::string stem = core::sanitize_save_stem(scene_name_);
    if (i == 10) return "saves/auto_even_" + stem + ".gocsave";
    if (i == 11) return "saves/auto_odd_" + stem + ".gocsave";
    return "saves/slot" + std::to_string(i + 1) + "_" + stem + ".gocsave";
}

bool SaveLoadPage::slot_exists(int i) const {
    std::error_code ec;
    return std::filesystem::exists(slot_path(i), ec);
}

bool SaveLoadPage::any_slot() const {
    for (int i = 0; i < 12; ++i)
        if (slot_exists(i)) return true;
    return false;
}

bool SaveLoadPage::tutorial() const {
    return scene_name_.rfind("tutorial:", 0) == 0;
}

std::string SaveLoadPage::slot_label(int i) const {
    std::error_code ec;
    const std::filesystem::path p = slot_path(i);
    if (!std::filesystem::exists(p, ec)) return kSlotEmpty;
    // Label from the GOCS header (scene + sim week), not the file size.
    std::string sscene;
    std::uint32_t sweek = 0;
    if (core::peek_save_state(p.string(), &sscene, &sweek))
        // Display week 1-based (header stores the 0-based counter).
        return sscene + " - Week " + std::to_string(sweek + 1);
    const auto sz = std::filesystem::file_size(p, ec);
    return "Saved game (" + std::to_string(sz / 1024) + " KB)";
}

std::string SaveLoadPage::slot_date(int i) const {
    std::error_code ec;
    const std::filesystem::path p = slot_path(i);
    if (!std::filesystem::exists(p, ec)) return std::string();
    const auto ft = std::filesystem::last_write_time(p, ec);
    if (ec) return std::string();
    // 0x703730: localtime(st_mtime) -> GetDateFormatA(LOCALE_USER_DEFAULT,
    // DATE_SHORTDATE). Recorded reduction: the C-library short date
    // (strftime "%x") stands in for the user-locale format.
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    const std::time_t t = std::chrono::system_clock::to_time_t(sys);
    std::tm tmv{};
#if defined(_WIN32)
    if (localtime_s(&tmv, &t) != 0) return std::string();
#else
    if (localtime_r(&t, &tmv) == nullptr) return std::string();
#endif
    char buf[32];
    if (std::strftime(buf, sizeof(buf), "%x", &tmv) == 0) return std::string();
    return buf;
}

// 0x402270 -> 0x703A20 then the panel latch: a panel button closes its own
// open panel, else resets the view (every other panel closes, the test
// stream stops, the popup dies) and opens its panel with the panel's init.
void SaveLoadPage::open_panel(OptPanel p) const {
    OptionsState& o = bx_.st.opt;
    if (o.panel == p) {
        o.panel = OptPanel::None;
        return;
    }
    options_reset(bx_.st);
    o.panel = p;
    if (p == OptPanel::Volume) {
        // 0x704990: the knob offsets from the live volumes (laid out on
        // the next pass, which knows the rung).
        o.off_rung = -1;
    } else if (p == OptPanel::Cd && hooks_.cd_open) {
        hooks_.cd_open(o.cd);   // 0x704A50
    }
}

// 106 / 107 / 108 (on press, 0x5EBCF0): the click-ack, the button lit
// while its confirm is up, the YES / NO question box (0x406F32 style 4);
// YES runs the verb through the dialog callback slot +5308.
void SaveLoadPage::raise_quit(int id, const char* text,
                              const std::function<void()>* verb) const {
    bx_.cues.play(UiCue::Click);
    bx_.st.opt.quit_lit = id;
    bx_.confirm = BookConfirm{};
    bx_.confirm.active = true;
    bx_.confirm.text = text;
    bx_.confirm.buttons = 4;
    bx_.confirm.on_yes = [verb] {
        if (*verb) (*verb)();
    };
}

// A CD-panel control (on press): the click-ack, the edit, then the apply
// 0x704BA0 (the jukebox + the seven registry keys).
void SaveLoadPage::cd_click(void (*edit)(CdPanel&)) const {
    bx_.cues.play(UiCue::Click);
    edit(bx_.st.opt.cd);
    if (hooks_.cd_apply) hooks_.cd_apply(bx_.st.opt.cd);
}

void SaveLoadPage::layout_slots(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    OptionsState& o = st.opt;
    const AppAssets& a = bx_.app.assets;
    // The twelve rows (ids 109-120): the name and the date record share
    // the id. Selectable (0x5EBCF0 tail): a load list row holding a file,
    // a save list row below 10 (slots 11 / 12 are the autosave pair).
    for (int i = 0; i < 12; ++i) {
        const bool pick = (o.slot_mode == 1 && slot_exists(i)) ||
                          (o.slot_mode == 4 && i < 10);
        const auto act = [this, i, pick] {
            if (pick) bx_.st.slot_sel = i;   // 0x403576 / 0x404831
        };
        Widget& wn = wl.add(kVaultSlotId0 + i, slot_name_rect(ps, i), act);
        wn.live = pick;
        Widget& wd = wl.add(kVaultSlotId0 + i, slot_date_rect(ps, i), act);
        wd.live = pick;
    }
    if (st.slot_sel < 0) return;
    // 103 Accept: load -> "Are you sure? ..." then the load; save -> the
    // overwrite question for a used slot, else the save at once.
    wl.add(kVaultAcceptId, art_rect(ps, a, kBOptAccept, 28), [this] {
        bx_.cues.play(UiCue::Click);
        BookState& s = bx_.st;
        const int slot = s.slot_sel;
        if (slot < 0) return;
        const auto do_load = [this, slot] {
            // QA4- the same in-session reload as the boot chain
            // (scene rebuild + snapshot); foreign-scene slots refuse.
            bool ok = false;
            bool rebuilt = false;
            const bool tried = hooks_.load && slot_exists(slot);
            if (tried) ok = hooks_.load(slot_path(slot), &rebuilt);
            // The one session-UI reset once the scene was rebuilt
            // (+ the HQ camera park).
            if (rebuilt && hooks_.rebuilt) hooks_.rebuilt();
            // (0x703BC0): the load answers with the factory message
            // box — "Game loaded successfully." with the one OK button
            // (code 0), or the corrupt-save text with the code-9000
            // button. Raised AFTER the session reset (which clears the
            // dialog slot).
            if (tried) {
                bx_.confirm = BookConfirm{};
                bx_.confirm.active = true;
                bx_.confirm.buttons = ok ? 0 : 9000;
                bx_.confirm.text =
                    ok ? "Game loaded successfully."
                       : "The save game file is corrupt. Please quit "
                         "Gangsters and start again.";
            }
            bx_.cues.play(ok ? UiCue::Click : UiCue::Invalid);
        };
        const auto do_save = [this, slot] {
            // 0x703F80: the slot rewritten, the pick + its row cleared,
            // the list rescanned; a failed write answers with the
            // code-9000 message box.
            const bool ok = hooks_.save && hooks_.save(slot_path(slot));
            bx_.st.slot_sel = -1;
            if (!ok) {
                bx_.confirm = BookConfirm{};
                bx_.confirm.active = true;
                bx_.confirm.buttons = 9000;
                bx_.confirm.text = kOptSaveFailed;
            }
        };
        if (s.opt.slot_mode == 1) {
            bx_.confirm = BookConfirm{};
            bx_.confirm.active = true;
            bx_.confirm.text = kOptLoadAsk;
            bx_.confirm.on_yes = do_load;
        } else if (slot_exists(slot)) {
            char ask[160];
            std::snprintf(ask, sizeof(ask),
                          "Do you really want to overwrite '%s' with this "
                          "game?",
                          slot_label(slot).c_str());
            bx_.confirm = BookConfirm{};
            bx_.confirm.active = true;
            bx_.confirm.text = ask;
            bx_.confirm.on_yes = do_save;
        } else {
            do_save();
        }
    });
    // 104 Reject: the pick dropped (0x5EC440 case 0x68).
    wl.add(kVaultRejectId, art_rect(ps, a, kBOptReject, 29), [this] {
        bx_.cues.play(UiCue::Click);
        bx_.st.slot_sel = -1;
    });
}

void SaveLoadPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    OptionsState& o = st.opt;
    const AppAssets& a = bx_.app.assets;
    // The shared top-tab map stays live on the vault (retail dispatches
    // 700-707 in EVERY page handler; the vault previously ate
    // the strip). The tabs are live: (MgmtBook_CursorForHit
    // 0x5FF080 shows the arrow 8 over every hit id in 700-818) — the old
    // cursor pass never listed them and showed deny.
    for (int t = 0; t < 4; ++t) {
        wl.add(700 + t, page_widget(ps, tab_rect_l(t)), [this, t] {
            set_pages(bx_.st, bx_.confirm, kLeftTabPages[t].left,
                      kLeftTabPages[t].right);
            bx_.cues.play(UiCue::Click);
        });
    }
    wl.add(704, page_widget(ps, tab_rect_r(0)), [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::News, BookRight::Blank);
        bx_.st.news_tab = 0;
        bx_.cues.play(UiCue::Click);
    });
    wl.add(705, page_widget(ps, tab_rect_r(1)), [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::Graphs, BookRight::Graphs);
        bx_.cues.play(UiCue::Click);
    });
    wl.add(706, page_widget(ps, tab_rect_r(2)), [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::Map, BookRight::Map);
        bx_.st.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    });
    // ---- the open sub-panel's controls (§3.5) ----
    switch (o.panel) {
        case OptPanel::SlotList:
            layout_slots(ps, wl);
            break;
        case OptPanel::Quit:
            wl.add(kOptRestartId, art_rect(ps, a, kBOptRestart, 34), [this] {
                raise_quit(kOptRestartId, kOptRestartAsk,
                           &hooks_.restart_city);
            });
            wl.add(kOptNewCityId, art_rect(ps, a, kBOptNewCity, 36), [this] {
                raise_quit(kOptNewCityId, kOptNewCityAsk, &hooks_.new_city);
            });
            wl.add(kOptQuitGameId, art_rect(ps, a, kBOptQuitGame, 38),
                   [this] {
                       raise_quit(kOptQuitGameId, kOptQuitAsk,
                                  &hooks_.quit_game);
                   });
            break;
        case OptPanel::Volume: {
            sync_offsets(o, ps.hi);
            // 133 / 134 (on press): the drag latch +16996; the per-frame
            // track moves the knob while LMB is held. Recorded reduction:
            // the frame rect stands in for the sprite-shaped hit 0x62A670.
            wl.add(kOptSfxKnobId,
                   art_rect(ps, a, knob_berth(kBOptSfxKnob, o.sfx_off), 44),
                   [this] {
                       bx_.cues.play(UiCue::Click);
                       bx_.st.opt.drag = kOptSfxKnobId;
                   });
            wl.add(kOptCdKnobId,
                   art_rect(ps, a, knob_berth(kBOptCdKnob, o.cd_off), 45),
                   [this] {
                       bx_.cues.play(UiCue::Click);
                       bx_.st.opt.drag = kOptCdKnobId;
                   });
            // 125 / 126: the mute toggles, applied live (0x4022F2 ->
            // 0x4BB310 WaveOut + Synth / 0x407676 -> 0x4BB190 the CD line).
            wl.add(kOptMuteSfxId, art_rect(ps, a, kBOptMuteSfx, 60), [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                s.sfx_mute = !s.sfx_mute;
                if (hooks_.mutes) hooks_.mutes(s.sfx_mute, s.cd_mute);
            });
            wl.add(kOptMuteCdId, art_rect(ps, a, kBOptMuteCd, 61), [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                s.cd_mute = !s.cd_mute;
                if (hooks_.mutes) hooks_.mutes(s.sfx_mute, s.cd_mute);
            });
            // 139: Test.wav loops on the SFX line
            // until clicked again (the stream handle +17032 is the switch).
            wl.add(kOptTestId, art_rect(ps, a, kBOptTest, 67), [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                if (!test_live_) {
                    if (hooks_.test_start && hooks_.test_start()) {
                        test_live_ = true;
                        s.test = true;
                    }
                } else {
                    if (hooks_.test_stop) hooks_.test_stop();
                    test_live_ = false;
                    s.test = false;
                }
            });
            break;
        }
        case OptPanel::Cd: {
            // 128-130: the play-mode radios (greyed = state 2 while both
            // ambients are on: no hit id).
            // The berths are layout-file tables - read live.
            const B* const kRadio[3] = {&kBOptRandom, &kBOptCont,
                                        &kBOptRepeat};
            static constexpr std::size_t kRadioFr[3] = {47, 49, 51};
            using Edit = void (*)(CdPanel&);
            static constexpr Edit kRadioEdit[3] = {
                [](CdPanel& c) { c.random = 1; c.cont = 0; c.repeat = 0; },
                [](CdPanel& c) { c.random = 0; c.cont = 1; c.repeat = 0; },
                [](CdPanel& c) { c.random = 0; c.cont = 0; c.repeat = 1; }};
            const std::uint8_t rs[3] = {o.cd.random, o.cd.cont, o.cd.repeat};
            for (int r = 0; r < 3; ++r) {
                const WidgetRect rr =
                    art_rect(ps, a, *kRadio[r], kRadioFr[r]);
                if (rs[r] == 2) {
                    wl.add(kOptRandomId + r, rr).live = false;
                    continue;
                }
                const Edit ed = kRadioEdit[r];
                wl.add(kOptRandomId + r, rr, [this, ed] { cd_click(ed); });
            }
            // 131: GameAmbient flips (any value != 1 -> 1); 132:
            // InterfaceAmbient 1 -> 0 parks the track at 6, else -> 1.
            wl.add(kOptGameAmbId, art_rect(ps, a, kBOptGameAmb, 53), [this] {
                cd_click([](CdPanel& c) {
                    c.game_amb = c.game_amb == 1 ? 0 : 1;
                });
            });
            wl.add(kOptIfaceAmbId, art_rect(ps, a, kBOptIfaceAmb, 55),
                   [this] {
                       cd_click([](CdPanel& c) {
                           if (c.iface_amb == 1) {
                               c.iface_amb = 0;
                               c.track = 6;
                           } else {
                               c.iface_amb = 1;
                           }
                       });
                   });
            // 135-138: the track rows (no click-ack): a lit Random falls
            // back to Continuous; unless both ambients are on, the track =
            // id - 133 (2..5) and the apply runs.
            for (int i = 0; i < 4; ++i) {
                wl.add(kOptTrackId0 + i, track_rect(ps, i), [this, i] {
                    CdPanel& c = bx_.st.opt.cd;
                    if (c.random == 1) {
                        c.random = 0;
                        c.cont = 1;
                        c.repeat = 0;
                    }
                    if (c.game_amb != 1 || c.iface_amb != 1) {
                        c.track = i + 2;
                        if (hooks_.cd_apply) hooks_.cd_apply(c);
                    }
                });
            }
            break;
        }
        case OptPanel::None:
            break;
    }
    // ---- the always-visible button row ----
    // 100 Save: the save list (mode 4) — opened from closed or from the
    // load list, else closed (0x5EC440 case 0x64).
    wl.add(kVaultSaveId, art_rect(ps, a, kBSaveTag, 16), [this] {
        bx_.cues.play(UiCue::Click);
        OptionsState& s = bx_.st.opt;
        if (s.panel != OptPanel::SlotList || s.slot_mode == 1) {
            options_reset(bx_.st);
            s.panel = OptPanel::SlotList;
        } else {
            s.panel = OptPanel::None;
            bx_.st.slot_sel = -1;
        }
        s.slot_mode = 4;
    });
    // 101 Load: the load list (mode 1); greyed while no slot holds a file.
    {
        Widget& w = wl.add(kVaultLoadId, art_rect(ps, a, kBLoadTag, 19));
        if (any_slot()) {
            w.on_click = [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                if (s.panel != OptPanel::SlotList || s.slot_mode == 4) {
                    options_reset(bx_.st);
                    s.panel = OptPanel::SlotList;
                } else {
                    s.panel = OptPanel::None;
                    bx_.st.slot_sel = -1;
                }
                s.slot_mode = 1;
            };
        } else {
            w.live = false;
        }
    }
    wl.add(kOptQuitId, art_rect(ps, a, kBOptQuitBtn, 42), [this] {
        bx_.cues.play(UiCue::Click);
        open_panel(OptPanel::Quit);
    });
    wl.add(kOptVolumeId, art_rect(ps, a, kBOptVolBtn, 40), [this] {
        bx_.cues.play(UiCue::Click);
        open_panel(OptPanel::Volume);
    });
    wl.add(kOptCdId, art_rect(ps, a, kBOptCdBtn, 57), [this] {
        bx_.cues.play(UiCue::Click);
        open_panel(OptPanel::Cd);
    });
    // 140 Objectives: not hit while the Volume panel is up; greyed in a
    // tutorial session (0x703A20: city+11970 ? 2 : 0).
    if (o.panel != OptPanel::Volume) {
        Widget& w =
            wl.add(kOptObjectivesId, art_rect(ps, a, kBOptObjBtn, 64));
        if (tutorial()) {
            w.live = false;
        } else {
            w.on_click = [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                if (s.objectives) {
                    s.objectives = false;
                } else {
                    options_reset(bx_.st);
                    s.objectives = true;
                }
            };
        }
    }
    // Curl: back to the book page.
    const auto curl_back = [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::Restore, BookRight::Restore);
        bx_.cues.play(UiCue::Click);
    };
    wl.add(kVaultCurlTopId, page_widget(ps, kCurlTopHit), curl_back);
    // The bottom curl is widget 400 — while planning
    // it requests the week ("Begin the Working Week?", 0x5EE370); the
    // recode's mid-week book keeps the return.
    wl.add(kVaultCurlBotId, page_widget(ps, kCurlBotHit),
           [this, curl_back] {
               if (bx_.app.world.planning() && hooks_.begin_week)
                   hooks_.begin_week();
               else
                   curl_back();
           });
}

void SaveLoadPage::track(const PageSpace& ps, float mx, float my, bool lmb) {
    (void)mx;
    BookState& st = bx_.st;
    OptionsState& o = st.opt;
    const bool up = st.open && st.saveload;
    if (!up) {
        o.test = false;
        o.drag = 0;
    }
    // The stream follows its lit byte: a reset (another panel, the view
    // left, the book closed) cleared it -> close the stream.
    if (test_live_ && !o.test) {
        if (hooks_.test_stop) hooks_.test_stop();
        test_live_ = false;
    }
    if (!up) return;
    // 0x5EC440 L59-64: the Quit lits drop once the dialog slot is gone.
    if (!bx_.confirm.active) o.quit_lit = 0;
    // 0x5EC440 L128-157: while LMB holds a pressed knob, the knob follows
    // the mouse (grabbed 10 px below its top), clamped to the travel, and
    // 0x7049D0 re-derives BOTH volumes and applies them live.
    if (o.drag != 0) {
        if (!lmb || o.panel != OptPanel::Volume) {
            o.drag = 0;
        } else {
            sync_offsets(o, ps.hi);
            const B& kb = o.drag == kOptSfxKnobId ? kBOptSfxKnob : kBOptCdKnob;
            const int cy = static_cast<int>((my - static_cast<float>(ps.oy)) /
                                            ps.s);
            const int off = std::clamp(cy - (ps.hi ? kb.y8 : kb.y6) - 10, 0,
                                       knob_travel(ps.hi));
            (o.drag == kOptSfxKnobId ? o.sfx_off : o.cd_off) = off;
            o.sfx_vol = knob_volume(o.sfx_off, ps.hi);
            o.cd_vol = knob_volume(o.cd_off, ps.hi);
            if (hooks_.volumes) hooks_.volumes(o.sfx_vol, o.cd_vol);
        }
    }
    // The CD panel's per-frame tail (the track mirrors the jukebox).
    if (hooks_.cd_frame) hooks_.cd_frame(o.cd);
}

void SaveLoadPage::draw_objectives(const BookPaint& p) const {
    const PageSpace& ps = p.ps;
    // The 140 popup: a factory window at rect @436 (350x300 native px)
    // filled by 0x704E30. Recorded reduction: the recode paints the
    // book's parchment plaque for the window chrome.
    const int wx = ps.BX(kBOptObjWin), wy = ps.BY(kBOptObjWin);
    const int ww = ps.hi ? static_cast<int>(kOptObjWinW * ps.s)
                         : ps.W(kOptObjWinW);
    const int wh = ps.hi ? static_cast<int>(kOptObjWinH * ps.s)
                         : ps.W(kOptObjWinH);
    fill_rect_alpha(p.out, wx, wy, ww, wh, Rgba{212, 196, 160, 255}, 245);
    outline_rect(p.out, wx, wy, ww, wh, std::max(1, ps.W(2)),
                 Rgba{74, 58, 30, 255});
    // The content in 640-design units (the hi rung's 800 berth / 1.25).
    const int x6 = ps.hi ? kBOptObjWin.x8 * 4 / 5 : kBOptObjWin.x6;
    const int y6 = ps.hi ? kBOptObjWin.y8 * 4 / 5 : kBOptObjWin.y6;
    const int w6 = ps.hi ? kOptObjWinW * 4 / 5 : kOptObjWinW;
    const int h6 = ps.hi ? kOptObjWinH * 4 / 5 : kOptObjWinH;
    objectives_.draw_at(p, x6 + 8, y6 + 6, w6 - 16, y6 + h6 - 14);
}

void SaveLoadPage::draw(const BookPaint& p, float mx, float my) const {
    const PageSpace& ps = p.ps;
    const AppAssets& a = bx_.app.assets;
    const BookState& st = bx_.st;
    const OptionsState& o = st.opt;
    const auto pal = [&](int i) {
        return a.pal ? (*a.pal)[static_cast<std::uint8_t>(i)]
                     : Rgba{0, 0, 0, 255};
    };
    // The rows (names, dates, tracks, @924) at the record's y plus
    // the 0x6298E0 bias: y-3 at 640, y at 800. Font lines are 15 / 21 high.
    const auto row_text = [&](const WidgetRect& r, const std::string& t,
                              Rgba ink) {
        if (!a.ui_font) return;
        a.ui_font->draw(p.out, r.x, r.y + p.text_dy(), t, ink, ps.ts);
    };
    // 0x4780F0: the vault spread, then the button row (lit = the panel
    // it opened is up), then the CD, Volume, Quit and slot-list panels.
    // All through the retail blit (the frame's hot spot added):
    // fr17, 20, 30, 31 (-2,-2), fr35-43 and 48-58 lit (-1,-1), the knobs.
    p.put_hotB(a.sav1_bank, 0, kBSavePlate);
    const bool list = o.panel == OptPanel::SlotList;
    p.put_hotB(a.sav_bank, face(16, 17, 18, list && o.slot_mode == 4 ? 1 : 0),
               kBSaveTag);
    p.put_hotB(a.sav_bank,
               face(19, 20, 21,
                    !any_slot() ? 2 : list && o.slot_mode == 1 ? 1 : 0),
               kBLoadTag);
    p.put_hotB(a.sav_bank, face(42, 43, 42, o.panel == OptPanel::Quit ? 1 : 0),
               kBOptQuitBtn);
    p.put_hotB(a.sav_bank, face(40, 41, 40, o.panel == OptPanel::Volume ? 1 : 0),
               kBOptVolBtn);
    p.put_hotB(a.sav_bank, face(57, 58, 59, o.panel == OptPanel::Cd ? 1 : 0),
               kBOptCdBtn);
    p.put_hotB(a.sav_bank,
               face(64, 65, 66, tutorial() ? 2 : o.objectives ? 1 : 0),
               kBOptObjBtn);
    if (o.panel == OptPanel::Cd) {
        p.put_hotB(a.sav_bank, 46, kBOptCdBg);
        p.put_hotB(a.sav_bank, face(47, 48, 47, o.cd.random), kBOptRandom);
        p.put_hotB(a.sav_bank, face(49, 50, 49, o.cd.cont), kBOptCont);
        p.put_hotB(a.sav_bank, face(51, 52, 51, o.cd.repeat), kBOptRepeat);
        p.put_hotB(a.sav_bank, face(53, 54, 53, o.cd.game_amb), kBOptGameAmb);
        p.put_hotB(a.sav_bank, face(55, 56, 55, o.cd.iface_amb), kBOptIfaceAmb);
        // "Selection 1".."Selection 4" (Font.spr; inks (21,176,21) at
        // 640, (21,21,21) at 800 — the 800 row has no lit colour).
        static const char* const kSel[4] = {"Selection 1", "Selection 2",
                                            "Selection 3", "Selection 4"};
        for (int i = 0; i < 4; ++i) {
            const bool lit = o.cd.track_lit[static_cast<std::size_t>(i)] == 1;
            row_text(track_rect(ps, i), kSel[i],
                     pal(lit && !ps.hi ? 176 : 21));
        }
    }
    if (o.panel == OptPanel::Volume) {
        OptionsState& om = bx_.st.opt;
        sync_offsets(om, ps.hi);
        p.put_hotB(a.sav_bank, 33, kBOptVolBg);
        p.put_hotB(a.sav_bank, 44, knob_berth(kBOptSfxKnob, om.sfx_off));
        p.put_hotB(a.sav_bank, 45, knob_berth(kBOptCdKnob, om.cd_off));
        p.put_hotB(a.sav_bank, face(60, 62, 62, o.sfx_mute ? 1 : 0),
                   kBOptMuteSfx);
        p.put_hotB(a.sav_bank, face(61, 63, 63, o.cd_mute ? 1 : 0), kBOptMuteCd);
        p.put_hotB(a.sav_bank, face(67, 68, 68, o.test ? 1 : 0), kBOptTest);
    }
    if (o.panel == OptPanel::Quit) {
        p.put_hotB(a.sav_bank, 32, kBOptQuitBg);
        p.put_hotB(a.sav_bank, face(38, 39, 38, o.quit_lit == kOptQuitGameId),
                   kBOptQuitGame);
        p.put_hotB(a.sav_bank, face(36, 37, 36, o.quit_lit == kOptNewCityId),
                   kBOptNewCity);
        p.put_hotB(a.sav_bank, face(34, 35, 34, o.quit_lit == kOptRestartId),
                   kBOptRestart);
    }
    if (list) {
        p.put_hotB(a.sav_bank, 26, kBOptSlotBg);
        // Row inks (21 / 181 / 3): the hovered selectable row lit, the
        // picked row the alt face (0x5EC440 L65-77).
        for (int i = 0; i < 12; ++i) {
            const WidgetRect nr = slot_name_rect(ps, i);
            const WidgetRect dr = slot_date_rect(ps, i);
            const bool pick = (o.slot_mode == 1 && slot_exists(i)) ||
                              (o.slot_mode == 4 && i < 10);
            const auto in = [&](const WidgetRect& r) {
                return mx >= static_cast<float>(r.x) &&
                       mx < static_cast<float>(r.x + r.w) &&
                       my >= static_cast<float>(r.y) &&
                       my < static_cast<float>(r.y + r.h);
            };
            const int state = st.slot_sel == i ? 2
                              : pick && (in(nr) || in(dr)) ? 1
                                                           : 0;
            const Rgba ink = pal(state == 2 ? 3 : state == 1 ? 181 : 21);
            row_text(nr, slot_label(i), ink);
            row_text(dr, slot_date(i), ink);
        }
        if (st.slot_sel >= 0) {
            // The picked slot: the load preview plate (fr15) or the save
            // name plate (fr27), with the slot-number piece (fr n-1).
            // Recorded reduction: no save-name edit — the label the GOCS
            // header will carry (scene + 1-based week) stands in, printed
            // on the name plate's edit record @924.
            const B kPlate{184, 141, 215, 167};
            const B kNumber{198, 150, 237, 175};
            p.put_hotB(a.sav_bank, o.slot_mode == 1 ? 15 : 27, kPlate);
            p.put_hotB(a.sav_bank, static_cast<std::size_t>(st.slot_sel),
                       kNumber);
            if (o.slot_mode != 1)
                row_text(rec_rect(ps, 196, 180, 145, 16, 231, 214, 155, 21),
                         scene_name_ + " - Week " +
                             std::to_string(bx_.app.world.week() + 1),
                         pal(21));
            p.put_hotB(a.sav_bank, 28, kBOptAccept);
            p.put_hotB(a.sav_bank, 29, kBOptReject);
        }
    }
    if (o.objectives) draw_objectives(p);
}

}  // namespace goc::game::ui::book
