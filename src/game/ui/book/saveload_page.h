// The Game Options view (13,13 — the right tab 707 /
// F8; records at 0x7AA388 / 0x7AF078). Retail has no
// separate Options screen: the vault spread (SaveLoad1 fr0) carries the
// always-visible button row — Save 100 / Load 101 (the right column), Quit
// 105, Volume 124, CD Player 127 (the bottom row), Objectives 140 — and
// five exclusive sub-panels they open: the slot list (save / load, rows
// 109-120 + Accept 103 / Reject 104), Quit (108 restart / 107 new city /
// 106 quit, each behind a YES / NO confirm), Volume (the SFX / music knobs
// 133 / 134, Mute SFX 125, Mute CD 126, the Test SFX loop 139), the CD
// player (Random / Continuous / Repeat 128-130, the two ambient toggles
// 131 / 132, the four track rows 135-138) and the Objectives popup. The
// shared top-tab map stays live on the vault (retail dispatches 700-707 in
// EVERY page handler); a curl returns to the book page.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "game/ui/book/book_page.h"
#include "game/ui/book/edit_line.h"

namespace goc::game {
class SprFont;
}

namespace goc::game::ui::book {

// Make the directory a slot file is written into (saves\ under the
// working directory). Never throws: the hook used the throwing
// std::filesystem::create_directories, so an unwritable working directory (or
// a FILE named saves) ended the process from the Save plate. False = the
// directory is not there and could not be made; the save then fails like any
// other write error (the weekly autosave's rule, session_tick.cpp).
bool ensure_slot_dir(const std::string& slot_path);

// U15: the weekly autosave's file (0x7041E0, single player): the even week
// counter (city+9620) takes slot 11 ("Saved Games\Week %i.011"), the odd one
// slot 12 (".012"), named with the counter + 1. `listed_slot_file(i)` is the
// file the vault lists for 0-based slot i (0x703730's first `*.0<i+1>`;
// "saves/<name>", "" none): the autosave unlinks it before writing.
std::string autosave_file(std::uint32_t week);
int autosave_slot(std::uint32_t week);
std::string listed_slot_file(int i);
// U15: a file name of the autosave pattern "Week <n>.011" / ".012".
bool is_autosave_name(const std::string& filename);

// U13 (UI-SAVENAME): the vault's save-name edit (0x703E70 builds the text-entry
// control 0x62A1D0 over the vault table record +1024: 640 (196,180) / 800
// (227,214), capacity 12; it takes the keyboard at once, 0x5FBB70). Live while a
// save-list row is picked.
inline constexpr std::size_t kSaveNameMax = 12;
bool save_name_has_keyboard(const BookState& st);
// Typed text, Backspace, Return (gives the keyboard back, 0x5FAAF0 L43-47).
// U17 (UI-SAVENAME-B): the same control as the team line (edit_line.h): a typed
// character passes 0x5FB7A0's charset, then inserts at the caret (refused on a
// full line); the caret keys and Delete (save_name_key). Every key that posts
// message 9 (Backspace, Delete, a charset character) runs the vault's handler
// 0x703630 (panel vt+4 0x5FF120, msg 9 arm @0x5FF4DD, thunk 0x406753): Accept
// +16815 := 2 when the buffer equals asc_7BD9D4 (14 spaces), else 0 with the
// buffer copied to +16960. The buffer is the capacity's 12 characters, padded
// with spaces, so it never equals the 14 and every such key leaves Accept live.
// CHOICE: of the charset, ? " * < > / (no Windows file name holds them)
// are not inserted; they still post message 9 as retail's do.
void save_name_type(BookState& st, const std::string& text);
void save_name_backspace(BookState& st);
void save_name_key(BookState& st, EditKey k);
// U17: a press on the edit (0x5FAAF0 L90-125): the keyboard, and the caret at the
// first column whose left edge is at or past `rel_x` (the space-padded line's
// character starts in `font` at `scale`); `rel_x` < 0 or no font leaves it at
// the end.
void save_name_click(BookState& st, const SprFont* font, float rel_x, float scale);

class ObjectivesPage;

// The shell's services (the GOCS files, the session lifecycle, the audio
// device and the jukebox live outside the book). save(path) writes the slot
// with the street camera's view; load(path, &rebuilt) runs the in-session
// reload (QA4: the boot chain); rebuilt() = the session-UI
// reset + the HQ camera park after a reload that rebuilt the scene;
// begin_week() = the "Begin the Working Week?" request (the bottom
// curl while planning). volumes(sfx, cd) applies the
// mixer volumes live (0x4BB020 WaveOut / 0x4BAEB0 CD), mutes(sfx, cd) the
// mute lines (0x4BB310 / 0x4BB190); cd_open / cd_apply / cd_frame run the
// CD-player panel over the jukebox (0x704A50 / 0x704BA0 / the 0x5EC440
// tail); test_start() opens the looping Sound\Test.wav stream (false when
// it could not), test_stop() closes it; quit_game / new_city /
// restart_city are the confirmed Quit-panel verbs (0x704530 / 0x7045F0 /
// 0x7047D0).
struct SaveLoadHooks {
    std::function<bool(const std::string& path)> save;
    std::function<bool(const std::string& path, bool* rebuilt)> load;
    std::function<void()> rebuilt;
    std::function<void()> begin_week;
    std::function<void(int sfx, int cd)> volumes;
    std::function<void(bool sfx, bool cd)> mutes;
    std::function<void(CdPanel&)> cd_open;
    std::function<void(CdPanel&)> cd_apply;
    std::function<void(CdPanel&)> cd_frame;
    std::function<bool()> test_start;
    std::function<void()> test_stop;
    std::function<void()> quit_game;
    std::function<void()> new_city;
    std::function<void()> restart_city;
};

// The view's widget ids are the retail record ids; the tab
// strip keeps 700-706, the curls the records' 438 / 400.
inline constexpr int kVaultSaveId = 100;
inline constexpr int kVaultLoadId = 101;
inline constexpr int kVaultAcceptId = 103;
inline constexpr int kVaultRejectId = 104;
inline constexpr int kOptQuitId = 105;
inline constexpr int kOptQuitGameId = 106;
inline constexpr int kOptNewCityId = 107;
inline constexpr int kOptRestartId = 108;
inline constexpr int kVaultSlotId0 = 109;   // + slot 0..11 (109-120)
inline constexpr int kOptVolumeId = 124;
inline constexpr int kOptMuteSfxId = 125;
inline constexpr int kOptMuteCdId = 126;
inline constexpr int kOptCdId = 127;
inline constexpr int kOptRandomId = 128;    // 128-130 the play-mode radios
inline constexpr int kOptGameAmbId = 131;
inline constexpr int kOptIfaceAmbId = 132;
inline constexpr int kOptSfxKnobId = 133;
inline constexpr int kOptCdKnobId = 134;
inline constexpr int kOptTrackId0 = 135;    // 135-138 = tracks 2..5
inline constexpr int kOptTestId = 139;
inline constexpr int kOptObjectivesId = 140;
inline constexpr int kSaveNameId = 0x2470;   // U13: the name edit (recode id)
inline constexpr int kVaultCurlTopId = 438;
inline constexpr int kVaultCurlBotId = 400;

// The confirm texts (the exe strings behind 0x5EBCF0 / 0x5EC440).
inline constexpr const char* kOptRestartAsk =
    "Do you really want to restart this city?";
inline constexpr const char* kOptNewCityAsk =
    "Do you really want to start on a new city?";
inline constexpr const char* kOptQuitAsk = "Do you really want to quit?";
inline constexpr const char* kOptLoadAsk =
    "Are you sure? This will end your current game.";
inline constexpr const char* kOptSaveFailed =
    "There was a problem saving the game, please make sure you have enough "
    "disk space.";
inline constexpr const char* kSlotEmpty = "--- Empty ---";   // 0x703730

class SaveLoadPage {
public:
    SaveLoadPage(const BookContext& bx, const std::string& scene_name,
                 const ObjectivesPage& objectives)
        : bx_(bx), scene_name_(scene_name), objectives_(objectives) {}

    void set_hooks(SaveLoadHooks h) { hooks_ = std::move(h); }

    // The pre-U13 slot file (12 slots per scenario, native GOCS container),
    // still read when slot i holds no retail-named file. Stem sanitised
    // ':' et al. would silently divert the file into an NTFS
    // alternate data stream. Slots 11 / 12 are the weekly
    // autosave pair (retail "Week %i.011" even weeks / ".012" odd weeks,
    // 0x7041E0) — the recode's saves/auto_even|odd_<scene>.gocsave.
    std::string slot_path(int i) const;
    // U13 (UI-SAVENAME, 0x703F80 / 0x703730): retail's slot file is
    // "Saved Games\<name>.0<i+1>" - the save name IS the file stem. The
    // recode writes saves/<name>.0<i+1>.
    static std::string named_slot_path(const std::string& name, int i);
    // The file slot i holds: the first saves/*.0<i+1> (0x703730's
    // _findfirst), else the pre-U13 slot_path(i) when it exists, else "".
    std::string slot_file(int i) const;
    // The slot's save name: a retail-named file's stem (the list's text,
    // 0x703730), "" for a pre-U13 file or no file.
    std::string slot_name(int i) const;
    // The slot name row: the save name; a pre-U13 file's GOCS header scene +
    // 1-based sim week; "--- Empty ---" for no file (0x703730); the file
    // size for an unreadable header. The date row: the file's local short
    // date (0x703730 GetDateFormatA; "" for an empty slot).
    std::string slot_label(int i) const;
    std::string slot_date(int i) const;
    bool slot_exists(int i) const;
    // The save-name edit's Accept (103) is live: U17 (UI-SAVENAME-B), retail's
    // +16815 == 0 - set at a used slot's pick (0x703E70) and by the vault's
    // message-9 handler 0x703630 after an edit key (BookState::save_accept).
    // CHOICE (U13, kept): a pre-U13 file has no name, so its pick leaves Accept
    // dead as an empty slot's does.
    bool save_name_ok() const;
    // The edit's text, trailing spaces cut (all of them).
    static std::string trimmed_save_name(const std::string& text);
    // U17: the name 0x703F80 saves under: the 12-character padded buffer with its
    // trailing spaces cut, the loop stopping at index 1 - so a blank buffer saves
    // as " ".
    static std::string save_stem(const std::string& text);
    // Any slot holds a file (+16936 != 0: Load is greyed without one).
    bool any_slot() const;
    // The session is a tutorial (city+11970: the Objectives button 140 is
    // greyed — 0x703A20).
    bool tutorial() const;

    // Click precedence: the tabs 700-706, the open sub-panel's controls,
    // the button row (Save / Load / Quit / Volume / CD / Objectives — 140
    // not while Volume is open), the two curls (while planning the
    // bottom curl requests the week). Every click on the vault is the
    // book's (the frame driver consumes misses too). Reduction:
    // the recode's clicks fire on the PRESS edge, so the press-latched
    // retail panel buttons (fired on release over the same id) act on the
    // press.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    // U17: the click chain's layout with the press point (the name edit puts its
    // caret at the pressed column).
    void layout(const PageSpace& ps, WidgetList& wl, float x, float y) const {
        (void)y;
        press_x_ = x;
        layout(ps, wl);
        press_x_ = -1.0f;
    }
    void draw(const BookPaint& p, float mx = -1.0f, float my = -1.0f) const;
    // The per-frame service (any state): the knob drag while LMB is held
    // (0x5EC440 L128-157 -> 0x7049D0), the Quit lits dropping with the
    // confirm, the CD panel's per-frame tail, and the Test.wav stream
    // following its lit byte (stopped on the second click, on any reset,
    // on leaving the view or closing the book).
    void track(const PageSpace& ps, float mx, float my, bool lmb);

    // 0x704990: the knob offsets from the volumes (travel = 215 / 243).
    static int knob_travel(bool hi);
    static int knob_offset(int vol, bool hi);
    // 0x7049D0: a knob offset back to a volume 0..255.
    static int knob_volume(int off, bool hi);

private:
    void open_panel(OptPanel p) const;
    void raise_quit(int id, const char* text,
                    const std::function<void()>* verb) const;
    void cd_click(void (*edit)(CdPanel&)) const;
    void layout_slots(const PageSpace& ps, WidgetList& wl) const;
    void draw_objectives(const BookPaint& p) const;

    const BookContext& bx_;
    const std::string& scene_name_;
    const ObjectivesPage& objectives_;
    SaveLoadHooks hooks_;
    mutable bool test_live_ = false;   // the shell's Test.wav stream is open
    mutable float press_x_ = -1.0f;    // U17: the layout's press x (-1 none)
};

}  // namespace goc::game::ui::book
