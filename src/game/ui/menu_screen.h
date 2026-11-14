// The front-end menu: the original page flow (§4.2/§4.3, the dispatcher
// 0x63C090 + the 18 page builders 0x635480..
// 0x639F70) moved out of app.cpp's run() onto the Screen contract —
// the page state, the per-page widget layout (the old layout_page), the
// paint pass (render_page), the input (ESC, the name edits, the slider drag,
// the click routing), the face editor's identity helpers and the briefing
// deck. Pages render in the original 640x480 space through the book's
// PageSpace ladder; widget rects are the machine-extracted originals.
// One layout per frame: layout() builds the page's item list (the owner-
// draw records the paint pass reads) and its ui::WidgetList (one entry per
// ENABLED item, same order — the interaction geometry hover / click route
// through); update() then runs the frame's input against it, and draw()
// paints that same list over the post-input state (immediate mode: a click
// shows in the labels of its own frame, in the widget faces from the next
// layout on — the pre- ordering, byte-for-byte).
// The app-level actions (resume / Continue / start / quit / the credits
// reel / the HoF rewrite / the leader's voice set) are MenuHooks the frame
// driver installs; the menu itself writes only the settings store, its own
// state and the presentation services (audio gains, vsync, the display
// modes). It never touches the World.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "assets/bmp/bmp.h"
#include "assets/spr/spr.h"
#include "data/xtx/scenario_manifest.h"
#include "game/app_context.h"
#include "game/hof.h"
#include "game/menu_flow.h"
#include "game/ui/screen.h"
#include "game/ui/ui_cues.h"

namespace goc::platform {
class AudioSystem;
class Window;
struct InputFrame;
}  // namespace goc::platform
namespace goc::assets {
class HeadsCatalog;
}
namespace goc::present {
struct Framebuffer;
}

namespace goc::game {
class DisplayModes;
class MenuCatalog;
class PageTransitions;
struct MenuDumpPage;
}  // namespace goc::game

namespace goc::game::ui {

// Widget ids per page (page-local; list rows are kIdListBase + row index).
namespace menu_id {
enum : int {
    kIdNewGame = 1, kIdContinue, kIdLoadGame, kIdMultiplayer, kIdTutorial,
    kIdHallOfFame, kIdCredits, kIdQuit,
    kIdPagePrimary = 20,   // "Load Scenario"/"Load Game"/"Start Game"/"OK"
    kIdPageCancel,         // "Cancel"/"Exit"
    kIdScrollUp, kIdScrollDown,
    kIdChangeDetails, kIdGameOptions,
    kIdEditFirst, kIdEditNick, kIdEditLast,
    kIdSwatch0, kIdSwatch1, kIdSwatch2, kIdSwatch3,
    kIdEcoWeak, kIdEcoNormal, kIdEcoStrong,
    kIdOpp0, kIdOpp1, kIdOpp2, kIdOpp3,
    kIdRestoreDefaults,
    // The page-5 face editor (builder 0x636EF0): the variant
    // arrows (272/336,164 — +0x1A7C/+0x1A80) and the inert decor art.
    kIdVarPrev, kIdVarNext, kIdDecor,
    // Game Options sliders Short Game page (H2-H5) + Advanced
    // Options toggles (I2-I6).
    kIdSlMoney, kIdSlHoods, kIdSlBiz,
    kIdSgPower, kIdSgWealth, kIdSgTerritory,
    kIdSlSgPower, kIdSlSgWealth, kIdSlSgTerr,
    kIdTogSound, kIdTogCd, kIdTogVsync, kIdTogMmx, kIdTogMouse,
    // The retired A-03 volume slider ids (the mixer lives on
    // the in-game Volume panel; the ids stay reserved) + the R6 gender
    // toggle (Change Details, E4) + the head arrows (272/336,132 —
    // +0x1A74/78).
    kIdSlSfxVol, kIdSlCdVol, kIdTogGender, kIdHeadPrev, kIdHeadNext,
    // Hall of Fame pages: Next Best / Top Gangsters + Clear
    // with its inline are-you-sure pair.
    kIdHofNext, kIdHofClear, kIdHofYes, kIdHofNo,
    // Tutorials page 11 (K5) + briefing page 18 (K6) nav.
    kIdOverview, kIdBriefPrev, kIdBriefNext,
    // Screen Resolution cycler (Game Options p6 — the retail F7 row) +
    // the window-mode toggle sharing its row (fullscreen system).
    kIdResPrev, kIdResNext, kIdWinMode,
    // The list pages' scrollbar track (the arrows reuse
    // kIdScrollUp / kIdScrollDown).
    kIdScrollTrack,
    kIdListBase = 100,     // + row index
};
}  // namespace menu_id

// The page state. Public like the street overlays' state: the frame
// driver's session paths still read / write it (the ESC-to-menu re-entry,
// the start-failure status, the HoF scorer's identity, the soundtrack's
// SP_CD gate, the mouse-reversal pan).
struct MenuState {
    MenuPage page = MenuPage::Main;
    int sel = -1;        // selected list row (Scenarios/LoadGame)
    int scroll = 0;      // first visible list row
    // New Game / Change Details state (applied on Start Game). Defaults =
    // the §A.8 registry seeds (0x5949C0: Louie "Hothouse" Drake).
    std::string first = "Louie", nick = "Hothouse", last = "Drake";
    int colour = 0;      // swatch 0..3 (red/green/blue/gold)
    int economy = 1;     // 0 weak / 1 normal / 2 strong -> 80/100/120%
    int opponents = 1;   // 0 passive / 1 normal / 2 aggressive / 3 random
    int focus_id = 0;    // focused edit-field widget id (0 = none)
    // Caret (original: Win32 EDIT controls): insertion index into
    // the focused field + the blink clock (reset on click/keystroke so
    // the caret is solid while interacting, like the OS caret).
    int caret_pos = 0;
    double caret_t = 0.0;
    // The leader identity (the PlayerIdentity blob +0x9FC, refreshed
    // from the store by 0x63A550 at every portrait placement): the gender
    // (identity+0 bit0, DEFAULT_GENDER — R6/E4), the ethnic group
    // (identity+1, DEFAULT_ETHNICGROUP — E18), the GLOBAL Heads.dat head
    // id (face bits 0-5, DEFAULT_HEAD) and the four face parts
    // (DEFAULT_HAIR/EYES/NOSE/MOUTH, face bits 6-7 / 8-10 / 11 / 12-14).
    int gender = 0;                    // 0 male / 1 female
    int ethnic = 0;
    std::uint32_t head_id = 0;
    int hair = 0, eyes = 0, nose = 0, mouth = 0;
    // Per-gender head mirrors (the identity tail +0x4C male / +0x50
    // female): 0 / the distinct male-head count at the menu's
    // construction (0x647350), then the current head at every placement
    // (0x63A7F0); the gender toggle recalls the other gender's.
    std::uint32_t head_m = 0, head_f = 0;
    // Per-gender variant counters (+0xE90 male / +0xE94 female; 0..999,
    // clamped, zero at the menu's construction): fe_SaveFaceParts
    // 0x6475D0 decodes the active one into the four parts.
    int var_m = 0, var_f = 0;
    // Game Options sliders: DEFAULT_MONEY/HOODS/TERRITORY. Money is
    // stored in $ (slider pos x100); "businesses" is the UI name of the
    // DEFAULT_TERRITORY registry value (note).
    int money = 6000;      // $3000..$10000
    int hoods = 6;         // 6..10
    int businesses = 1;    // 1..10
    // Short Game page (H2-H7): DEFAULT_GAMETYPE (0 normal / 1 territory /
    // 2 wealth / 3 power) + the three target sliders.
    int gametype = 0;
    int sg_power = 20;         // weeks 20..100
    int sg_wealth = 100000;    // $100k..$500k (slider pos x100)
    int sg_territory = 100;    // blocks 100..500
    // Advanced Options page (I2/I3/I6): SP_SOUND / SP_CD / SP_MOUSE.
    bool opt_sound = true;
    bool opt_cd = true;
    bool opt_mouse_rev = false;
    // (wave-15): SP_VSYNC is LIVE — Window::set_vsync consumer
    // (retail wrote the same registry key; the recode row was inert).
    bool opt_vsync = true;
    // Hall of Fame: 0 = HoF1 podium (records 0-2), 1 = HoF2 "Top
    // Gangsters" (records 3-10); the Clear are-you-sure row.
    int hof_page = 0;
    bool hof_clear = false;
    // Briefing slideshow (page 18, K5/K6): current slide index + the
    // narration-complete latch — the retail frameTick builds the
    // Previous/Cancel/Next buttons ONLY once the slide's narration
    // voice has drained (0x63BD00 page-18 watch).
    int brief_idx = 0;
    bool brief_armed = false;
    // Live slider drag (widget id, 0 = none); a scrollbar thumb drag keeps
    // the grab point's offset from the thumb top (window px).
    int drag_id = 0;
    float drag_grab = 0.0f;
    // P3- LMB-held state for the pressed button face (mirrors
    // the retail owner-draw ODS_SELECTED branch, 0x642E40).
    bool lmb_down = false;
    // Transient page status line ("CONTINUE FAILED - ...")
    // drawn on the framed plate while status_t > 0 — the recode's
    // stand-in for the original's message furniture; failures were
    // previously stderr-only and pixel-invisible.
    std::string status;
    double status_t = 0.0;
    // Page-entry snapshots for the H8/I7 Cancel-restore semantics.
    int bk_gametype = 0, bk_sg_power = 20, bk_sg_wealth = 100000,
        bk_sg_territory = 100;
    bool bk_sound = true, bk_cd = true, bk_mouse = false;
    bool bk_vsync = true;                    // (I7 Cancel)
    int bk_gender = 0;                       // R6 (rides the R1 snapshot)
    // R1/R2 (E16/F14): Change Details + Game Options run the same
    // snapshot-on-enter / restore-and-re-persist-on-Cancel model (the
    // original's +0xEF4 backup blob). Game Options' snapshot includes
    // the gametype + Short Game targets — its Cancel unwinds a nested
    // Short Game OK too, like the original's whole-blob restore.
    // The Change Details snapshot is the whole identity blob (+0x9FC ->
    // +0xE98, 0x54 bytes: gender, ethnic, head, parts, colour, names and
    // the per-gender head mirrors; NOT the variant counters, which sit
    // outside it at +0xE90/+0xE94).
    std::string bk_first, bk_nick, bk_last;
    int bk_colour = 0;
    int bk_ethnic = 0;
    std::uint32_t bk_head = 0;
    int bk_hair = 0, bk_eyes = 0, bk_nose = 0, bk_mouth = 0;
    std::uint32_t bk_head_m = 0, bk_head_f = 0;
    int bk_economy = 1, bk_opponents = 1, bk_money = 6000, bk_hoods = 6,
        bk_businesses = 1;
    int bk_go_gametype = 0, bk_go_sg_power = 20, bk_go_sg_wealth = 100000,
        bk_go_sg_territory = 100;
    // Screen Resolution cycler (applies LIVE on click): the window size
    // at page entry rides the R2 blob so Cancel restores it like every
    // other options value. 0 = no snapshot (dump modes).
    int bk_res_w = 0, bk_res_h = 0;
    // Window mode at page entry (the fullscreen toggle applies LIVE
    // too); Cancel restores mode first, THEN the windowed size.
    bool bk_win_fs = false;
};

// One menu widget (the owner-draw record of the paint pass): its rect in
// WINDOW px + what the original control looked like. The interaction
// geometry for the same item is its ui::Widget in the screen's WidgetList.
struct MenuWidget {
    int id = 0;              // page-local widget id (menu_id)
    WidgetRect rect;         // window px
    std::string label;
    bool enabled = true;
    int face_n = 9;          // Menu Buttons.spr normal face (0/9/1 by size)
    int face_d = 12;         // disabled face (15/12/11 by size)
    bool text_row = false;   // list row: text on the page art, no face
    bool edit = false;       // text-entry field (sunken box + caret)
    bool swatch = false;     // colour swatch (b/g colour in `tint`)
    bool selected = false;   // pressed-state latch (toggles/swatches)
    assets::Rgba tint{0, 0, 0, 0};   // swatch colour
    const std::string* edit_text = nullptr;  // edit: backing string
    int art_frame = -1;      // art hotspot: Menu Buttons.spr frame
    // A windowless ART widget (0x645FF0, type 10): drawn, never routed —
    // the page-5 decor frames 8/7 and the gang-flag pair.
    bool decor = false;
    // The art frame's bank: 0 = Menu Buttons.spr, 1 = Flags.spr (the
    // gang-flag pair, 0x63A950).
    int art_bank = 0;
    // Slider (Q8, the SB_CTL scrollbar port): logical range + position;
    // a read-only value box is drawn separately by the page (F6/H3-H5).
    bool slider = false;
    int s_min = 0, s_max = 1, s_pos = 0;
    // A list page's vertical scrollbar part — -1 the up arrow,
    // +1 the down arrow, 2 the track (s_max = the last top row, s_pos =
    // the top row, s_page = the visible rows: the proportional thumb).
    int scroll_part = 0;
    int s_page = 1;
    int widget = -1;         // index of its ui::Widget (-1 = disabled)
};

// The app-level actions the menu triggers (installed by the frame driver
// once the session machinery exists; an empty hook is skipped). The
// at-black hooks run INSIDE the deferred page swap, where the inline code
// ran inside its fade_transition.
struct MenuHooks {
    // Resume the warm session (ESC on Main / Continue): at black. `esc`
    // picks the log line ("RESUME (ESC)" vs "RESUME").
    std::function<void(bool esc)> resume;
    // The cold Continue chain (newest autosave, then the newest original
    // slot; the failure status on the page): at black.
    std::function<void()> continue_cold;
    // start_scene(pick): at black.
    std::function<void(const std::string& pick)> start;
    // Quit-confirm Yes: at black (the loop exits there).
    std::function<void()> quit;
    // The credits reel: at black; false = the reel is missing.
    std::function<bool(const std::string& rel)> play_video;
    // HoF Clear Yes: rewrite the DefaultHST seeds + reload the records
    // (0x646FA0); false = refused (the invalid cue plays).
    std::function<bool()> hof_clear;
    // The leader's DEFAULT_GENDER voice set (A-01: barks/screams/refusals).
    std::function<void(bool female)> leader_female;
};

class MenuScreen final : public Screen {
public:
    // `hof` / `hof_highlight` = the Hall of Fame records + the newest
    // personal row (read live; the session's scorer owns them);
    // `session_live` = a session is running (Continue resumes it, ESC on
    // Main returns to it).
    MenuScreen(const AppContext& app, MenuCatalog& catalog,
               PageTransitions& transitions, DisplayModes& display,
               platform::AudioSystem& audio, UiCues& cues,
               const std::vector<HofRecord>& hof, const int& hof_highlight,
               const bool& session_live);

    MenuState state;
    MenuHooks hooks;

    // The window the options page drives (vsync, the resolution cycler,
    // the window-mode toggle): attached once it exists — the headless
    // dumps lay out and draw without one.
    void attach_window(platform::Window& window) { window_ = &window; }

    // Per-frame timers (the status plate, the caret blink) + the page-18
    // narration watch (Menu_frameTick 0x63BD00: the nav buttons build the
    // frame the slide's voice finishes draining).
    void tick(double dt);
    // The frame's widget list (one per frame, after tick()).
    void layout(const FrameContext& fc) override;
    // The frame's input against this frame's layout: ESC (the parent-page
    // table), the focused name edit, the live slider drag, the click.
    void update(FrameContext& fc, const platform::InputFrame& in);
    // The hover pass: refresh the widgets' hover flags for the pointer.
    // The front end shows the OS arrow everywhere (0x62E520 IDC_ARROW —
    // the frame driver's menu cursor), so no cursor slot: -1.
    int hit(const FrameContext& fc, float x, float y) const override;
    // Route a press: the first enabled widget under it runs (the click
    // cue); a press on nothing drops the edit focus. true = a widget took
    // it.
    bool click(FrameContext& fc, float x, float y) override;
    // Paint the page (this frame's layout over the live state).
    void draw(FrameContext& fc) override;

    // The current page's owner-draw items (this frame's layout).
    const std::vector<MenuWidget>& items() const { return items_; }

    // A push-button face's label scale on this frame's layout: the page
    // text scale shrunk to fit the face (face_label_scale), except the
    // Opponents row, whose four toggles share their smallest fit.
    float face_label_scale(const MenuWidget& w) const;
    float label_scale(const MenuWidget& w) const;

    // The headless --dump-menu arm: the page / selection / HoF page /
    // quit-confirm / briefing slide a token names (game/app_dumps).
    void apply_dump_page(const MenuDumpPage& dp);

    // The identity's face bits (+0x0C: head 0-5, hair 6-7, eyes 8-10, nose
    // 11, mouth 12-14, |0x8000 — the 0x63A550 packing); the HoF scorer
    // copies them into its record.
    std::uint32_t face_bits() const;
    // The leader portrait (recomposed when the identity changes); nullptr
    // without a heads catalog.
    const assets::Sprite* leader_portrait();

    // The retail page-5 head cycler (0x63C090 widgets +0x1A74 ◄ / +0x1A78
    // ►, dir -1 / +1): male heads walk 0..24 skipping {2,5,8,11,13,14,17,
    // 20,22,23} (◄ from 0 wraps to 24, ► from 24 to 0); female heads walk
    // [male_count..50] with the asymmetric wrap (◄ below male_count -> 49,
    // ► past 50 -> male_count).
    static std::uint32_t cycle_head(std::uint32_t head, bool female,
                                    std::uint32_t male_count, int dir);
    // The name EDIT fields' WM_CHAR filter (subclass 0x642230
    // case 0x102: strchr(allow, ch) or backspace) over the allow strings
    // 0x636EF0 passes 0x406AAA: the first name (272,228) unk_7B464C =
    // A-Z a-z + 0xC0-0xFF; the nickname (272,270) unk_7B46C4 and the
    // surname (272,312) unk_7B473C add the space. Every field is limited to
    // 13 chars (0x406AAA arg 5 = 0xD). c is the ANSI (Latin-1) byte.
    static constexpr std::size_t kNameMax = 13;
    static bool name_char_allowed(int field_id, unsigned char c);
    // fe_SaveFaceParts 0x6475D0: a variant counter -> the four parts
    // through the +0xAA8 byte table (counter & 0xFF — counters 256..999
    // alias, E8) and the head's mixed radices (hair = c % H, c /= H; eyes
    // = c % E, c /= E; nose = c % N, c /= N; mouth = c % M).
    struct FaceParts {
        int hair = 0, eyes = 0, nose = 0, mouth = 0;
    };
    static FaceParts decode_variant(int counter, std::uint32_t H,
                                    std::uint32_t E, std::uint32_t N,
                                    std::uint32_t M);
    // E10 / E18 — the 0x63A550 read-miss branch: a store without
    // DEFAULT_GENDER (never seeded by the installer's 0x5949C0, which
    // writes the whole group zeroed) gets a rolled first-run identity,
    // written back: gender 0, ethnic rand()%14, head rand() % that group's
    // male count (literal: the index IS the stored head id), then hair /
    // eyes / nose / mouth rand() % the head's counts. `seed` = the CRT
    // stream's srand (retail srand(GetTickCount()), 0x7215B0). false =
    // nothing rolled (the key exists, or no heads catalog).
    static bool roll_first_run_identity(Settings& settings,
                                        const assets::HeadsCatalog* heads,
                                        std::uint32_t seed);

private:
    // Page navigation preserving the leader-name/options state.
    void to_page_now(MenuPage p);
    // R-11: every frontend page swap is a retail transition — the page
    // builders fade the CURRENT palette out at step 10 (the 18-builder
    // family 0x635960..0x639F70 via the 0x63C090 dispatcher), rebuild at
    // black, and the next frame tick fades the new page in at step 5
    // (0x63BD00 +0x11CC arm).
    void to_page(MenuPage p);
    std::optional<MenuPage> parent_page() const;
    void cancel_restore();
    void slider_apply(const MenuWidget& w, float mx);
    void slider_persist(int id);
    // The list scrollbar's proportional thumb (window px) inside
    // its track, and the thumb drag (SB_THUMBTRACK) to window y `my`.
    WidgetRect scroll_thumb(const MenuWidget& track) const;
    void scroll_drag(const MenuWidget& track, float my);
    void activate(const MenuWidget& w, float click_x);
    // The retail identity plumbing: 0x63A550 (re-read the identity
    // from the store), 0x63A7F0 (place the portrait: the re-read + the
    // current gender's head mirror), 0x6475D0 (the active variant counter
    // -> the parts, written to the store) and 0x63A950's DEFAULT_COLOUR
    // read (every page build re-reads the colour from the store).
    void refresh_identity();
    void place_portrait();
    void save_face_parts();
    void refresh_colour();
    int& variant_counter() { return state.gender != 0 ? state.var_f : state.var_m; }
    void load_brief_deck();
    void brief_show_page(int idx);
    void apply_resolution(int w, int h);
    void apply_window_mode(bool fs);

    const AppContext& app_;
    MenuCatalog& catalog_;
    PageTransitions& transitions_;
    DisplayModes& display_;
    platform::AudioSystem& audio_;
    UiCues& cues_;
    const std::vector<HofRecord>& hof_;
    const int& hof_highlight_;
    const bool& session_live_;
    platform::Window* window_ = nullptr;

    std::vector<MenuWidget> items_;
    // The routed press's x (the slider thumb jump / the caret placement
    // read it; the widget actions take no arguments) + the frame size the
    // layout was built for (the caret placement's text scale).
    float click_x_ = 0.0f, click_y_ = 0.0f;
    // The client size (a big window renders the menu at a logical size).
    int res_w(int fb) const;
    int res_h(int fb) const;
    int fb_w_ = 0, fb_h_ = 0;
    // The distinct male-head count over the 14 ethnic groups (0x647350's
    // +0xAA0 — the female cycler's lower bound; 33 on the stock data).
    std::uint32_t male_count_ = 0;
    std::uint64_t portrait_key_ = ~0ull;
    assets::Sprite portrait_img_;
    // Briefing deck (page 18): Tutorials/Tutorial1.xtx {BMP, WAV} pairs;
    // slides load lazily, one cached at a time.
    std::optional<data::TutorialPageList> brief_deck_;
    std::optional<assets::Bmp8> brief_slide_bmp_;
    int brief_slide_idx_ = -1;
};

}  // namespace goc::game::ui
