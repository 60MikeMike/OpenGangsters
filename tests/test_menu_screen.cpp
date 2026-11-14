// pins: the front-end menu moved out of app.cpp's run()
// onto the Screen contract (game/ui/menu_screen) with its browsing
// model (game/menu_catalog). The inline behaviour the module carries over
// is pinned here with a recording cue sink and stub hooks; the pixels are
// pinned by the golden harness (the menu_* dumps + the planning leg's menu
// shots) and the lane's local A/B (43 interactive menu shots).
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/app_dumps.h"
#include "game/display_modes.h"
#include "game/frame_context.h"
#include "game/menu_catalog.h"
#include "game/page_transitions.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/hud_style.h"
#include "game/ui/menu_screen.h"
#include "game/ui/page_space.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::FrameContext;
using goc::game::MenuPage;
using goc::game::Selection;
using goc::game::ui::MenuWidget;
using goc::game::ui::UiCue;
using namespace goc::game::ui::menu_id;

namespace {

struct CueLog final : goc::game::ui::UiCues {
    std::vector<std::pair<UiCue, float>> rows;
    void play(UiCue c) override { rows.emplace_back(c, 0.0f); }
};

goc::platform::AudioSystem& shared_audio() {
    static goc::platform::AudioSystem a;
    return a;
}

// One rig: the install's VFS (the catalog scan; empty lists without it), no
// asset banks (the layout and the input never read them), a fresh settings
// file, a default World, the menu over a 1024x768 frame (the 800 rung:
// page point -> screen (112 + 1.25x, 84 + 1.25y)).
struct Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    CueLog cues;
    goc::game::MenuCatalog catalog{vfs, "Scene1"};
    goc::game::PageTransitions transitions;
    goc::game::DisplayModes display;
    std::vector<goc::game::HofRecord> hof;
    int hof_highlight = -1;
    bool session_live = false;
    std::unique_ptr<goc::game::ui::MenuScreen> menu;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    int quits = 0, starts = 0, resumes = 0;
    std::string last_pick;

    explicit Rig(const std::string& tag) {
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_menu_" + tag).string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        build_menu();
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    // (Re)build the screen over the rig's services (the asset rig rebuilds
    // it once the install's banks are loaded — production order).
    void build_menu() {
        menu = std::make_unique<goc::game::ui::MenuScreen>(
            *ctx, catalog, transitions, display, shared_audio(), cues, hof,
            hof_highlight, session_live);
        menu->hooks.quit = [this] { ++quits; };
        menu->hooks.start = [this](const std::string& p) {
            ++starts;
            last_pick = p;
        };
        menu->hooks.resume = [this](bool) { ++resumes; };
    }
    FrameContext frame() { return FrameContext{fb, cam, 2, sel}; }
    // One menu frame: timers, layout, input.
    void step(const goc::platform::InputFrame& in) {
        FrameContext fc = frame();
        transitions.tick(1.0 / 60.0);
        if (transitions.at_black()) {
            if (std::function<void()> swap = transitions.take_pending())
                swap();
            transitions.begin_in(5, 0);
        }
        goc::platform::InputFrame f = in;
        transitions.filter_input(f);
        menu->tick(1.0 / 60.0);
        menu->layout(fc);
        menu->update(fc, f);
    }
    // Idle frames until any transition completes.
    void settle() {
        for (int i = 0; i < 200 && transitions.active(); ++i) step({});
        step({});
    }
    // A press at page point (x,y).
    void click_page(int x, int y) {
        const goc::game::ui::PageSpace ps =
            goc::game::ui::canvas_space(fb.w, fb.h);
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = static_cast<float>(ps.X(x));
        in.click_y = static_cast<float>(ps.Y(y));
        in.mouse_x = in.click_x;
        in.mouse_y = in.click_y;
        step(in);
    }
    const MenuWidget* item(int id) const {
        for (const MenuWidget& w : menu->items())
            if (w.id == id) return &w;
        return nullptr;
    }
    // A press at window point (x,y), optionally held (a drag start).
    void click_win(float x, float y, bool held = false) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = x;
        in.click_y = y;
        in.mouse_x = x;
        in.mouse_y = y;
        in.lmb_down = held;
        step(in);
    }
};

}  // namespace

// The main page's ONE layout: the eight 192x24 buttons at the builder rects
// (0x635480: X=224, 40px pitch from y=87) on the 800 rung, and the widget
// list holds exactly the ENABLED items in item order (Multiplayer is a
// dropped-arch row: drawn, never routed).
GOC_TEST(menu_screen_main_layout_and_widget_list) {
    Rig r("layout");
    r.step({});
    EXPECT(r.menu->state.page == MenuPage::Main);
    EXPECT_EQ(r.menu->items().size(), std::size_t{8});
    const MenuWidget* ng = r.item(kIdNewGame);
    EXPECT(ng != nullptr);
    if (ng) {
        EXPECT_EQ(ng->rect.x, 112 + 280);   // X(224) = 112 + 1.25*224
        EXPECT_EQ(ng->rect.y, 84 + 108);    // Y(87)  = 84 + int(108.75)
        EXPECT_EQ(ng->rect.w, 240);
        EXPECT_EQ(ng->rect.h, 30);
        EXPECT(ng->face_n == 0 && ng->face_d == 15);   // the 192-wide pair
    }
    const MenuWidget* mp = r.item(kIdMultiplayer);
    EXPECT(mp != nullptr && !mp->enabled && mp->widget == -1);
    std::size_t enabled = 0;
    for (const MenuWidget& w : r.menu->items()) {
        if (!w.enabled) continue;
        EXPECT(w.widget == static_cast<int>(enabled));
        EXPECT_EQ(r.menu->widgets().widgets()[enabled].id, w.id);
        ++enabled;
    }
    EXPECT_EQ(r.menu->widgets().size(), enabled);
}

// Click routing: a press on an enabled button runs its action and rings the
// click cue AFTER it (0.7); a press on a disabled one (Multiplayer) falls
// through: no cue, and a press on nothing drops the edit focus. New Game
// is an R-11 page swap: the page changes only at black.
GOC_TEST(menu_screen_click_routes_and_swaps_at_black) {
    Rig r("click");
    r.step({});
    r.click_page(320, 87 + 40 * 3 + 12);   // Multiplayer (disabled)
    EXPECT(r.cues.rows.empty());
    EXPECT(!r.transitions.active());
    r.click_page(320, 99);   // New Game
    EXPECT_EQ(r.cues.rows.size(), std::size_t{1});
    EXPECT(r.cues.rows[0].first == UiCue::Click);
    EXPECT(r.transitions.active());
    EXPECT(r.menu->state.page == MenuPage::Main);   // not before black
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::NewGame);
    // Start Game (64,440,128,24): mode 2, the generated-city pick at black.
    r.click_page(128, 452);
    EXPECT_EQ(r.starts, 0);
    r.settle();
    EXPECT_EQ(r.starts, 1);
    EXPECT_EQ(r.last_pick, std::string(goc::game::kGeneratedCityPick));
}

// (retail-exact): the COLD main page ignores ESC and Quit quits at
// once — retail 0x63C090 page 1 (+0x1A0C): sound, fade 10, pending mode 1,
// no confirm. With a session live ESC on Main resumes it (wave-10 flip).
GOC_TEST(menu_screen_escape_and_quit_no_confirm) {
    Rig r("esc");
    r.step({});
    goc::platform::InputFrame esc;
    esc.escape = true;
    r.step(esc);
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::Main);
    EXPECT_EQ(r.quits, 0);
    EXPECT_EQ(r.resumes, 0);
    EXPECT(r.item(kIdNewGame)->enabled);   // nothing greys the row
    r.click_page(320, 87 + 40 * 7 + 12);   // Quit
    EXPECT_EQ(r.quits, 0);                 // the fade-10 ramp runs first
    r.settle();
    EXPECT_EQ(r.quits, 1);
    r.session_live = true;   // read live by the menu
    r.step(esc);
    r.settle();
    EXPECT_EQ(r.resumes, 1);
}

// Change Details: the name edit takes text AT the caret (13-char limit,
// written through on every change — the EN_CHANGE registry write), and
// Cancel restores the page-entry snapshot AND re-persists it
// (fe_RestoreIdentity 0x647710).
GOC_TEST(menu_screen_name_edit_and_cancel_restore) {
    Rig r("edit");
    r.step({});
    r.click_page(320, 99);   // New Game
    r.settle();
    r.click_page(320, 156);   // Change Details (256,144,128,24)
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::ChangeDetails);
    const std::string first0 = r.menu->state.first;
    r.click_page(250, 237);   // First Name edit (240,228,160,18)
    EXPECT_EQ(r.menu->state.focus_id, static_cast<int>(kIdEditFirst));
    goc::platform::InputFrame t;
    t.text = "Zq";
    r.step(t);
    const std::string typed = r.menu->state.first;
    EXPECT(typed != first0);
    EXPECT_EQ(typed.size(), first0.size() + 2);
    EXPECT_EQ(r.settings->get_str("DEFAULT_FIRSTNAME", ""), typed);
    goc::platform::InputFrame lots;
    lots.text = "abcdefghijklmnopqrstuvwxyz";
    r.step(lots);
    EXPECT_EQ(r.menu->state.first.size(), std::size_t{13});   // char[14]
    r.click_page(512, 428);   // Cancel (448,416,128,24)
    EXPECT_EQ(r.menu->state.first, first0);
    EXPECT_EQ(r.settings->get_str("DEFAULT_FIRSTNAME", ""), first0);
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::NewGame);
}

// The Game Options slider (Q8, the SB_CTL port): a press jumps the thumb
// and starts a drag; the drag follows the held mouse; the store write lands
// on release only (one ini write per adjust).
GOC_TEST(menu_screen_slider_drag_persists_on_release) {
    Rig r("slider");
    r.step({});
    r.click_page(320, 99);   // New Game
    r.settle();
    r.click_page(320, 348);   // Game Options (256,336,128,24)
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::GameOptions);
    const goc::game::ui::PageSpace ps =
        goc::game::ui::canvas_space(r.fb.w, r.fb.h);
    // Money (390,240,128,16): press at the right end -> pos 100 ($10000).
    goc::platform::InputFrame down;
    down.clicked = true;
    down.lmb_down = true;
    down.click_x = static_cast<float>(ps.X(390 + 127));
    down.click_y = static_cast<float>(ps.Y(248));
    down.mouse_x = down.click_x;
    down.mouse_y = down.click_y;
    r.step(down);
    EXPECT_EQ(r.menu->state.money, 10000);
    EXPECT_EQ(r.menu->state.drag_id, static_cast<int>(kIdSlMoney));
    EXPECT_EQ(r.settings->get_int("DEFAULT_MONEY", -1), -1);   // not yet
    goc::platform::InputFrame hold;
    hold.lmb_down = true;
    hold.mouse_x = static_cast<float>(ps.X(390));   // drag to the left end
    hold.mouse_y = down.mouse_y;
    r.step(hold);
    EXPECT_EQ(r.menu->state.money, 3000);
    r.step({});   // release
    EXPECT_EQ(r.menu->state.drag_id, 0);
    EXPECT_EQ(r.settings->get_int("DEFAULT_MONEY", -1), 3000);
}

// The hover pass: hit() refreshes the widget hover flags for the pointer
// (every enabled widget under it — the per-item test the paint pass used)
// and reports no cursor slot (the front end shows the OS arrow).
GOC_TEST(menu_screen_hover_pass) {
    Rig r("hover");
    r.step({});
    FrameContext fc = r.frame();
    const MenuWidget* ng = r.item(kIdNewGame);
    EXPECT(ng != nullptr);
    if (!ng) return;
    EXPECT_EQ(r.menu->hit(fc, static_cast<float>(ng->rect.x + 3),
                          static_cast<float>(ng->rect.y + 3)),
              -1);
    int hovered = 0;
    for (const auto& w : r.menu->widgets().widgets())
        if (w.hover) {
            ++hovered;
            EXPECT_EQ(w.id, static_cast<int>(kIdNewGame));
        }
    EXPECT_EQ(hovered, 1);
    r.menu->hit(fc, -1.0f, -1.0f);   // the dumps' "no pointer"
    for (const auto& w : r.menu->widgets().widgets()) EXPECT(!w.hover);
}

// The browsing model's row rules (game/menu_catalog): the retail slot
// extensions (.01-.09 three-char, .010-.012 four-char), the
// natural scenario order, and the row labels per token kind.
GOC_TEST(menu_catalog_slot_ext_order_and_labels) {
    using goc::game::is_original_save_ext;
    EXPECT(is_original_save_ext(".01") && is_original_save_ext(".09"));
    EXPECT(is_original_save_ext(".010") && is_original_save_ext(".012"));
    EXPECT(!is_original_save_ext(".00") && !is_original_save_ext(".013"));
    EXPECT(!is_original_save_ext(".1") && !is_original_save_ext(".0a") &&
           !is_original_save_ext(".gocsave"));
    EXPECT(goc::game::natural_less("Scene2", "Scene10"));
    EXPECT(!goc::game::natural_less("Scene10", "Scene2"));
    EXPECT(goc::game::natural_less("scene1", "Scene2"));
    Rig r("catalog");
    const goc::game::MenuCatalog& c = r.catalog;
    EXPECT_EQ(c.display_name("new:random"),
              std::string("NEW CITY  (random map)"));
    EXPECT_EQ(c.display_name("save:NoSuchSlot.011"),
              std::string("[SAVE] NoSuchSlot (original)"));
    EXPECT_EQ(c.display_name("gocsave:never.gocsave"),
              std::string("never.gocsave"));
    EXPECT_EQ(c.display_name("tutorial:NoSuchTut"),
              std::string("[TUTORIAL] NoSuchTut"));
    // Page 7 lists authored scenarios only.
    for (const std::string& s : c.scen_entries)
        EXPECT(s.rfind("save:", 0) != 0 && s.rfind("new:", 0) != 0);
    for (const std::string& s : c.save_entries)
        EXPECT(s.rfind("save:", 0) == 0);
}

// The pixels of one page at 640x480 (the 640 rung maps page px 1:1), with
// the install's asset banks; false when the install's fonts are missing.
namespace {
struct PaintRig : Rig {
    bool ok = false;
    explicit PaintRig(const std::string& tag) : Rig(tag) {
        ok = assets.load(vfs) && assets.ui_font.has_value();
        build_menu();   // the banks exist now (the head pools, the fonts)
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    void paint(MenuPage page) {
        menu->state.page = page;
        FrameContext fc = frame();
        menu->layout(fc);
        menu->hit(fc, -1.0f, -1.0f);
        menu->draw(fc);
    }
    // Pixels of exactly `c` inside the page rect (x,y,w,h).
    int count(goc::assets::Rgba c, int x, int y, int w, int h) const {
        int n = 0;
        for (int yy = y; yy < y + h; ++yy)
            for (int xx = x; xx < x + w; ++xx) {
                const goc::assets::Rgba p =
                    fb.px[static_cast<std::size_t>(yy) * fb.w + xx];
                if (p.r == c.r && p.g == c.g && p.b == c.b) ++n;
            }
        return n;
    }
};
}  // namespace

// The Scenarios and Load Game pages carry their title label
// statics at (124,20,392,16) like the Tutorials page (0x638550 L26 /
// 0x6399B0 L30 / 0x639D00 L53) — white label ink in the title band.
GOC_TEST(menu_screen_page_titles_ui7) {
    PaintRig r("titles");
    if (!r.ok) return;   // install fonts missing: skip
    for (MenuPage p : {MenuPage::Scenarios, MenuPage::LoadGame,
                       MenuPage::Tutorials}) {
        r.paint(p);
        EXPECT(r.count(goc::game::kWhite, 124, 20, 392, 16) > 20);
    }
}

// The Opponents row's four toggles share ONE label scale
// (retail paints every owner-draw label in the one menu font). At 640x480
// "Aggressive" alone needs the fit; the row's labels all draw at that
// smallest fit while every other face keeps its own (the paint pass takes
// label_scale; the pixels are pinned by the menu_options goldens).
GOC_TEST(menu_screen_opponents_row_shares_one_label_scale_ui8) {
    PaintRig r("oppscale");
    if (!r.ok) return;   // install fonts missing: skip
    r.paint(MenuPage::GameOptions);
    const goc::game::ui::MenuScreen& m = *r.menu;
    float row_min = 1.0f;   // 640x480: the 640 rung's page scale
    int fitted = 0;
    for (int k = 0; k < 4; ++k) {
        const MenuWidget* w = r.item(kIdOpp0 + k);
        EXPECT(w != nullptr);
        if (!w) return;
        const float own = m.face_label_scale(*w);
        if (own < 1.0f) ++fitted;
        row_min = std::min(row_min, own);
    }
    EXPECT(row_min < 1.0f);   // "Aggressive" needs the fit at this size
    EXPECT(fitted < 4);       // ... and its neighbours alone would not
    for (int k = 0; k < 4; ++k)
        EXPECT(m.label_scale(*r.item(kIdOpp0 + k)) == row_min);
    // Any other face keeps its own fit (the economy row, Restore Defaults).
    for (int id : {static_cast<int>(kIdEcoWeak),
                   static_cast<int>(kIdRestoreDefaults)}) {
        const MenuWidget* w = r.item(id);
        EXPECT(w != nullptr);
        if (w) EXPECT(m.label_scale(*w) == m.face_label_scale(*w));
    }
}

// (Q10): an overflowing list carries the listbox's
// vertical scrollbar with the Win32 SB_* semantics — the arrows step one
// row, a press on the track pages by the visible rows (8) on the thumb's
// side, the thumb drags, and the top row stops at n - 8 (no partial last
// page); a list that fits shows no bar.
GOC_TEST(menu_screen_list_scrollbar_ui5d) {
    Rig r("scroll");
    const int n = static_cast<int>(r.catalog.scen_entries.size());
    r.menu->state.page = MenuPage::Tutorials;   // 4 stock tutorials: fits
    r.step({});
    if (static_cast<int>(r.catalog.tut_entries.size()) <= 8)
        EXPECT(r.item(kIdScrollTrack) == nullptr);
    if (n <= 8) return;   // install without an overflowing list: skip
    r.menu->state.page = MenuPage::Scenarios;
    r.step({});
    const auto centre = [](const MenuWidget* w, float& x, float& y) {
        x = static_cast<float>(w->rect.x + w->rect.w / 2);
        y = static_cast<float>(w->rect.y + w->rect.h / 2);
    };
    const MenuWidget* track = r.item(kIdScrollTrack);
    EXPECT(track != nullptr && r.item(kIdScrollUp) != nullptr &&
           r.item(kIdScrollDown) != nullptr);
    if (!track) return;
    EXPECT_EQ(track->s_max, n - 8);
    EXPECT_EQ(track->s_page, 8);
    float x = 0.0f, y = 0.0f;
    centre(r.item(kIdScrollDown), x, y);
    r.click_win(x, y);
    EXPECT_EQ(r.menu->state.scroll, 1);   // SB_LINEDOWN
    centre(r.item(kIdScrollUp), x, y);
    r.click_win(x, y);
    r.click_win(x, y);
    EXPECT_EQ(r.menu->state.scroll, 0);   // SB_LINEUP, clamped at the top
    // SB_PAGEDOWN: a press on the track below the thumb.
    track = r.item(kIdScrollTrack);
    r.click_win(static_cast<float>(track->rect.x + 2),
                static_cast<float>(track->rect.y + track->rect.h - 1));
    EXPECT_EQ(r.menu->state.scroll, std::min(8, n - 8));
    // SB_THUMBTRACK: grab the thumb and drag it back to the track top.
    r.step({});
    track = r.item(kIdScrollTrack);
    const goc::game::ui::WidgetRect t = track->rect;
    const int total = n;
    const int th = std::max(t.h * 8 / total, std::max(4, t.w / 2));
    const int ty = t.y + (t.h - th) * track->s_pos / track->s_max;
    r.click_win(static_cast<float>(t.x + 2), static_cast<float>(ty + 1),
                /*held*/ true);
    EXPECT_EQ(r.menu->state.drag_id, static_cast<int>(kIdScrollTrack));
    goc::platform::InputFrame hold;
    hold.lmb_down = true;
    hold.mouse_x = static_cast<float>(t.x + 2);
    hold.mouse_y = static_cast<float>(t.y - 20);   // past the top
    r.step(hold);
    EXPECT_EQ(r.menu->state.scroll, 0);
    r.step({});   // release
    EXPECT_EQ(r.menu->state.drag_id, 0);
}

// (E5): the retail head cycler (0x63C090 page 5, +0x1A74 / +0x1A78):
// male 0..24 skipping {2,5,8,11,13,14,17,20,22,23} with the wraps 0 -> 24
// (◄) / 24 -> 0 (►); female [male_count..50] with the asymmetric wrap
// (◄ below the floor -> 49, ► past 50 -> the floor).
GOC_TEST(menu_screen_head_cycler_skip_table_ui2) {
    using goc::game::ui::MenuScreen;
    const auto walk = [](std::uint32_t head, bool female, int dir, int n) {
        std::vector<std::uint32_t> out;
        for (int i = 0; i < n; ++i) {
            head = MenuScreen::cycle_head(head, female, 33, dir);
            out.push_back(head);
        }
        return out;
    };
    const std::vector<std::uint32_t> male_up = {1, 3, 4, 6, 7, 9, 10, 12,
                                                15, 16, 18, 19, 21, 24, 0};
    EXPECT(walk(0, false, 1, 15) == male_up);
    const std::vector<std::uint32_t> male_down = {24, 21, 19, 18, 16, 15,
                                                  12, 10, 9, 7, 6, 4, 3,
                                                  1, 0};
    EXPECT(walk(0, false, -1, 15) == male_down);
    EXPECT_EQ(MenuScreen::cycle_head(50, true, 33, 1), 33u);   // ► past 50
    EXPECT_EQ(MenuScreen::cycle_head(33, true, 33, -1), 49u);  // ◄ -> 49
    EXPECT_EQ(MenuScreen::cycle_head(49, true, 33, 1), 50u);
    EXPECT_EQ(MenuScreen::cycle_head(40, true, 33, -1), 39u);
}

// (E8): fe_SaveFaceParts 0x6475D0 — the counter aliases through the
// +0xAA8 byte table (counter & 0xFF) before the hair -> eyes -> nose ->
// mouth mixed-radix chain.
GOC_TEST(menu_screen_variant_decode_mod256_ui2) {
    using goc::game::ui::MenuScreen;
    // The stock radices (Heads.dat feat counts: hair 4, eyes 6, nose 2,
    // mouth 4).
    const auto d = [](int c) { return MenuScreen::decode_variant(c, 4, 6, 2, 4); };
    EXPECT(d(0).hair == 0 && d(0).eyes == 0 && d(0).nose == 0 && d(0).mouth == 0);
    EXPECT(d(1).hair == 1 && d(1).eyes == 0);
    EXPECT(d(4).hair == 0 && d(4).eyes == 1);
    EXPECT(d(24).nose == 1 && d(24).hair == 0 && d(24).eyes == 0);
    EXPECT(d(48).mouth == 1 && d(48).nose == 0);
    // 256 + k decodes exactly like k (the byte table), 999 like 231.
    for (int k : {0, 5, 77, 191, 255}) {
        const auto a = d(k);
        const auto b = d(256 + k);
        EXPECT(a.hair == b.hair && a.eyes == b.eyes && a.nose == b.nose &&
               a.mouth == b.mouth);
    }
    EXPECT(d(999).hair == d(231).hair && d(999).mouth == d(231).mouth);
}

// The page-5 controls at the retail berths drive the stored
// identity — head ► writes DEFAULT_HEAD through the cycler, variant ►
// steps the active gender's counter (clamped, no wrap) and re-saves the
// parts, the gender toggle recalls the other gender's head mirror (female
// first visit = the male-head count), and Cancel restores + re-persists
// the identity (0x647710) but NOT the colour, which the New Game build
// re-reads from the store.
GOC_TEST(menu_screen_face_editor_controls_ui2) {
    PaintRig r("face");
    if (!r.ok || !r.assets.heads_cat) return;   // install missing: skip
    goc::game::Settings& s = *r.settings;
    r.click_page(320, 99);    // New Game
    r.settle();
    r.click_page(320, 156);   // Change Details
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::ChangeDetails);
    const std::uint32_t head0 = r.menu->state.head_id;
    // The decor art is drawn but never routed; the arrows are live.
    EXPECT(r.item(kIdDecor) != nullptr && r.item(kIdDecor)->widget == -1);
    EXPECT(r.item(kIdHeadNext) != nullptr && r.item(kIdHeadNext)->widget >= 0);
    r.click_page(352, 148);   // head ► (336,132,32,32)
    EXPECT_EQ(r.menu->state.head_id,
              goc::game::ui::MenuScreen::cycle_head(head0, false, 33, 1));
    EXPECT_EQ(s.get_int("DEFAULT_HEAD", -1),
              static_cast<int>(r.menu->state.head_id));
    r.click_page(288, 180);   // variant ◄ (272,164) at 0: clamped
    EXPECT_EQ(r.menu->state.var_m, 0);
    r.click_page(352, 180);   // variant ►
    EXPECT_EQ(r.menu->state.var_m, 1);
    EXPECT_EQ(r.menu->state.hair, 1);   // decode(1): hair 1
    EXPECT_EQ(s.get_int("DEFAULT_HAIR", -1), 1);
    const std::uint32_t male_head = r.menu->state.head_id;
    r.click_page(320, 116);   // gender toggle (272,100,96,32)
    EXPECT_EQ(r.menu->state.gender, 1);
    EXPECT_EQ(r.menu->state.head_id, 33u);   // the female mirror's seed
    EXPECT_EQ(r.menu->state.head_m, male_head);
    r.click_page(320, 116);   // back: the male mirror returns
    EXPECT_EQ(r.menu->state.gender, 0);
    EXPECT_EQ(r.menu->state.head_id, male_head);
    r.click_page(336, 381);   // swatch 2 (320,365,32,32)
    EXPECT_EQ(s.get_int("DEFAULT_COLOUR", -1), 2);
    r.click_page(512, 428);   // Cancel (448,416,128,24)
    EXPECT_EQ(r.menu->state.head_id, head0);
    EXPECT_EQ(s.get_int("DEFAULT_HEAD", -1), static_cast<int>(head0));
    EXPECT_EQ(s.get_int("DEFAULT_COLOUR", -1), 2);   // never re-persisted
    r.settle();
    EXPECT(r.menu->state.page == MenuPage::NewGame);
    EXPECT_EQ(r.menu->state.colour, 2);   // the store's colour stands
    EXPECT_EQ(r.menu->state.var_m, 1);    // counters outside the blob
}

// (E10/E18): the 0x63A550 read-miss roll. With srand(1) the CRT
// stream is the classic 41, 18467, 6334, 26500, 19169, 15724: ethnic 41 %
// 14 = 13 (the American row, 9 male heads), head 18467 % 9 = 8 — the
// INDEX stored as the head id, literally — hair 6334 % 4 = 2, eyes 26500 %
// 6 = 4, nose 19169 % 2 = 1, mouth 15724 % 4 = 0, gender 0. A store that
// already carries DEFAULT_GENDER (the installer's seeded group) rolls
// nothing.
GOC_TEST(menu_screen_first_run_identity_roll_ui2) {
    PaintRig r("roll");
    if (!r.ok || !r.assets.heads_cat ||
        r.assets.heads_cat->categories().size() < 14)
        return;   // install missing: skip
    const fs::path ini = fs::path(
        goctest::temp_fixture_dir("goc_menu_roll_fresh").string() + ".ini");
    std::error_code ec;
    fs::remove(ini, ec);
    {
        goc::game::Settings s(ini);
        const goc::assets::HeadsCatalog* heads = &*r.assets.heads_cat;
        EXPECT(goc::game::ui::MenuScreen::roll_first_run_identity(s, heads, 1));
        EXPECT_EQ(s.get_int("DEFAULT_GENDER", -1), 0);
        EXPECT_EQ(s.get_int("DEFAULT_ETHNICGROUP", -1), 13);
        EXPECT_EQ(s.get_int("DEFAULT_HEAD", -1), 8);
        EXPECT_EQ(s.get_int("DEFAULT_HAIR", -1), 2);
        EXPECT_EQ(s.get_int("DEFAULT_EYES", -1), 4);
        EXPECT_EQ(s.get_int("DEFAULT_NOSE", -1), 1);
        EXPECT_EQ(s.get_int("DEFAULT_MOUTH", -1), 0);
        // Seeded once: a second call (any seed) leaves the group alone.
        EXPECT(!goc::game::ui::MenuScreen::roll_first_run_identity(s, heads, 7));
        EXPECT_EQ(s.get_int("DEFAULT_HEAD", -1), 8);
    }
    fs::remove(ini, ec);
    // The menu's own boot read rolls on a fresh store too: the rig's
    // store now carries the whole group and the state shows it.
    EXPECT(r.settings->has("DEFAULT_GENDER") &&
           r.settings->has("DEFAULT_ETHNICGROUP"));
    EXPECT_EQ(r.menu->state.ethnic,
              r.settings->get_int("DEFAULT_ETHNICGROUP", -1));
}

// (D6/E13/E12): the gang-flag pair 0x63A950(x, y, size) — Flags.spr
// frames 2*(4*size + colour) and +1 at (x,y) / (x+112,y): (240,40) size 1
// on New Game, (240,28) size 0 on Change Details — inert art following the
// store's colour; the selected swatch's face is fully grey 0xC8C8C8.
GOC_TEST(menu_screen_flag_pairs_and_grey_swatch_ui2) {
    PaintRig r("flags");
    if (!r.ok || !r.assets.menu_flags || r.assets.menu_flags->size() < 16)
        return;   // install missing: skip
    r.settings->set_int("DEFAULT_COLOUR", 2);
    const auto flags_of = [&r]() {
        std::vector<const MenuWidget*> out;
        for (const MenuWidget& w : r.menu->items())
            if (w.art_bank == 1) out.push_back(&w);
        return out;
    };
    r.click_page(320, 99);   // New Game (its build re-reads the colour)
    r.settle();
    EXPECT_EQ(r.menu->state.colour, 2);
    auto f = flags_of();
    EXPECT_EQ(f.size(), std::size_t{2});
    if (f.size() == 2) {
        EXPECT(f[0]->art_frame == 12 && f[1]->art_frame == 13);   // 2*(4+2)
        EXPECT(f[0]->rect.x == 240 && f[0]->rect.y == 40);   // 640x480 1:1
        EXPECT(f[1]->rect.x == 352 && f[1]->rect.y == 40);
        EXPECT(f[0]->decor && f[0]->widget == -1);
    }
    r.click_page(320, 156);   // Change Details
    r.settle();
    f = flags_of();
    EXPECT_EQ(f.size(), std::size_t{2});
    if (f.size() == 2) {
        EXPECT(f[0]->art_frame == 4 && f[1]->art_frame == 5);   // 2*(0+2)
        EXPECT(f[0]->rect.x == 240 && f[0]->rect.y == 28);
        EXPECT(f[1]->rect.x == 352 && f[1]->rect.y == 28);
    }
    // The selected swatch (colour 2 at (320,365,32,32)) paints fully grey.
    FrameContext fc = r.frame();
    r.menu->hit(fc, -1.0f, -1.0f);
    r.menu->draw(fc);
    const goc::assets::Rgba grey{200, 200, 200, 255};
    EXPECT(r.count(grey, 322, 367, 28, 28) == 28 * 28);
    // A swatch click moves the pair to the new colour's frames (from the
    // next layout on).
    r.click_page(272, 381);   // swatch 0 (256,365)
    r.step({});
    f = flags_of();
    EXPECT(f.size() == 2 && f[0]->art_frame == 0 && f[1]->art_frame == 1);
}

// The --dump-menu arm: a token's page / selection / HoF page land on the
// state (game/app_dumps grammar).
GOC_TEST(menu_screen_dump_page_tokens) {
    Rig r("dump");
    r.menu->apply_dump_page(goc::game::parse_menu_dump_page("hof2"));
    EXPECT(r.menu->state.page == MenuPage::HallOfFame);
    EXPECT_EQ(r.menu->state.hof_page, 1);
    Rig q("dump2");
    q.menu->apply_dump_page(goc::game::parse_menu_dump_page("quitconfirm"));
    EXPECT(q.menu->state.page == MenuPage::Main);   // Retired token
}

// The name EDIT fields' WM_CHAR allow strings (0x636EF0 ->
// 0x406AAA, filtered by the subclass 0x642230): first name unk_7B464C =
// A-Z a-z 0xC0-0xFF; nickname unk_7B46C4 / surname unk_7B473C add ' ';
// 13 chars each (0x406AAA arg 5 = 0xD).
GOC_TEST(menu_name_edit_allow_tables_0x642230) {
    using goc::game::ui::MenuScreen;
    EXPECT(MenuScreen::name_char_allowed(kIdEditFirst, 'A'));
    EXPECT(MenuScreen::name_char_allowed(kIdEditFirst, 'z'));
    EXPECT(MenuScreen::name_char_allowed(kIdEditFirst, 0xC0));
    EXPECT(MenuScreen::name_char_allowed(kIdEditFirst, 0xFF));
    EXPECT(!MenuScreen::name_char_allowed(kIdEditFirst, ' '));
    EXPECT(MenuScreen::name_char_allowed(kIdEditNick, ' '));
    EXPECT(MenuScreen::name_char_allowed(kIdEditLast, ' '));
    static constexpr unsigned char kRefused[] = {'0', '9', '.', '\'', '-',
                                                 '"', '!', 0xBF};
    for (unsigned char c : kRefused) {
        EXPECT(!MenuScreen::name_char_allowed(kIdEditFirst, c));
        EXPECT(!MenuScreen::name_char_allowed(kIdEditNick, c));
        EXPECT(!MenuScreen::name_char_allowed(kIdEditLast, c));
    }
    EXPECT_EQ(MenuScreen::kNameMax, std::size_t{13});
}
