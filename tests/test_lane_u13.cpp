// The remaining small book / UI rows.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "core/sim/save_state.h"
#include "game/menu_catalog.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/tip_clock.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
namespace fs = std::filesystem;
using goc::core::EntityKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::find_widget;
using rev3::press;

namespace {

constexpr const char* kSkipU13 = "  (no install - skip)\n";

int pid_tag() {
    const std::string d = goctest::temp_fixture_dir("u13").filename().string();
    return std::atoi(d.c_str() + 4);   // "u13.<pid>"
}

// A lieutenant row and a hood of his team, the gang / map spread up on them.
struct Crew {
    std::size_t row = SIZE_MAX, lead = SIZE_MAX, hood = SIZE_MAX;
};
Crew stage_crew(BookRig& r) {
    Crew c;
    c.row = r.roster_row_with_tag(28);
    if (c.row == SIZE_MAX) return c;
    c.lead = r.st.roster[c.row];
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && c.hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == r.human() &&
            all[i].raw_tag == 29 && i != c.lead)
            c.hood = i;
    if (c.hood == SIZE_MAX) return c;
    r.ent(c.hood).crew_leader_index1 = static_cast<std::uint32_t>(c.lead) + 1;
    r.st.roster_sel = static_cast<int>(c.row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.team_sel = c.hood;
    return c;
}

bool laid_out(const BookRig& r, const PageSpace& ps, int id) {
    ui::WidgetList wl;
    book::BookScreen::page_layout(r.screen->gang, ps, wl, -1.0f, -1.0f);
    return find_widget(wl, id) != nullptr;
}

}  // namespace

// ---- Item 3: the hood sheet's money clip (0x417EB0 / 0x416B20) ------------------

// 'p' (112) toggles the hood clip on the sheet's hood: his wage staged (0x417EB0(1)),
// spinners 162 / 163 (+140 / +154) step it (0x5E6C20 L383-L398), the close commits
// (0x416B20(1) -> 0x67FE60 -> 0x40355D).
GOC_TEST(u13_hood_clip_opens_steps_and_commits) {
    BookRig r("u13hc");
    if (!r.load()) {
        std::printf(kSkipU13);
        return;
    }
    const Crew c = stage_crew(r);
    EXPECT(c.hood != SIZE_MAX);
    if (c.hood == SIZE_MAX) return;
    r.ent(c.hood).wage = 60;
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    EXPECT(r.st.pay_clip_ent == c.hood && r.st.pay_clip_hood);
    EXPECT_EQ(r.st.pay_clip_value, 60);
    EXPECT(laid_out(r, ps, book::kHoodClipUpId) && laid_out(r, ps, book::kHoodClipDownId));
    EXPECT(!laid_out(r, ps, book::kPayClipUpId) && !laid_out(r, ps, book::kPayClipDownId));
    EXPECT(press(r.screen->gang, ps, book::kHoodClipUpId));
    EXPECT(press(r.screen->gang, ps, book::kHoodClipUpId));
    EXPECT(press(r.screen->gang, ps, book::kHoodClipDownId));
    EXPECT_EQ(r.st.pay_clip_value, 61);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[c.hood].wage), 60);   // staged only
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));                 // 112 again
    EXPECT(r.st.pay_clip_ent == SIZE_MAX && !r.st.pay_clip_hood);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[c.hood].wage), 61);
}

// The two clips share +16696: 'j' closes (commits) the hood clip before opening its
// own (0x5E5E70 'j': 0x401A91(1) = 0x416B20(1)), and 'p' closes the card clip
// (0x4033D2(1) = 0x416A70(1)). Each also shuts the HOODS page clip (0x4020C2 =
// 0x416BF0).
GOC_TEST(u13_card_and_hood_clips_close_each_other) {
    BookRig r("u13x");
    if (!r.load()) {
        std::printf(kSkipU13);
        return;
    }
    const Crew c = stage_crew(r);
    EXPECT(c.hood != SIZE_MAX);
    if (c.hood == SIZE_MAX) return;
    r.ent(c.hood).wage = 60;
    r.ent(c.lead).wage = 120;
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    r.st.pay_clip_value = 70;
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));   // 'j'
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[c.hood].wage), 70);
    EXPECT(r.st.pay_clip_ent == c.lead && !r.st.pay_clip_hood);
    EXPECT_EQ(r.st.pay_clip_value, 120);
    EXPECT(laid_out(r, ps, book::kPayClipUpId) && !laid_out(r, ps, book::kHoodClipUpId));
    r.st.pay_clip_value = 130;
    r.st.hp_clip = true;
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));   // 'p'
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[c.lead].wage), 130);
    EXPECT(r.st.pay_clip_ent == c.hood && r.st.pay_clip_hood);
    EXPECT(!r.st.hp_clip);
    // The card clip's own toggle shuts the hood clip and opens the card's.
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));
    EXPECT(r.st.pay_clip_ent == c.lead && !r.st.pay_clip_hood);
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));
    EXPECT(r.st.pay_clip_ent == SIZE_MAX);
}

// The sheet's back (107, 0x417780(1)) commits the hood clip; the hood Pay takes no
// right press (the old -$5 step).
GOC_TEST(u13_hood_clip_closes_with_the_sheet) {
    BookRig r("u13hs");
    if (!r.load()) {
        std::printf(kSkipU13);
        return;
    }
    const Crew c = stage_crew(r);
    EXPECT(c.hood != SIZE_MAX);
    if (c.hood == SIZE_MAX) return;
    r.ent(c.hood).wage = 60;
    const PageSpace ps = ui::page_space(640, 480);
    const ui::B& b = ui::kBHoodBtn[4];
    EXPECT(!r.screen->gang.right_click(ps, static_cast<float>(ps.BX(b) + 3),
                                       static_cast<float>(ps.BY(b) + 3)));
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    r.st.pay_clip_value = 55;
    EXPECT(press(r.screen->gang, ps, book::kSheetBackId));
    book::pay_clip_sync(r.bx());
    EXPECT(r.st.pay_clip_ent == SIZE_MAX);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[c.hood].wage), 55);
}

// ---- Item 2: UI-SAVENAME (0x703E70 / 0x703F80 / 0x703730) ----------------------

// 0x703F80's "%s\\%s.0%i" with the 1-based slot, the trailing-space trim, and the
// edit's 12-character capacity (record +1024).
GOC_TEST(u13_savename_path_trim_and_capacity) {
    EXPECT(book::SaveLoadPage::named_slot_path("Mine", 0) == "saves/Mine.01");
    EXPECT(book::SaveLoadPage::named_slot_path("Mine", 9) == "saves/Mine.010");
    EXPECT(book::SaveLoadPage::named_slot_path("Week 3", 10) == "saves/Week 3.011");
    EXPECT(book::SaveLoadPage::trimmed_save_name("Big Al   ") == "Big Al");
    EXPECT(book::SaveLoadPage::trimmed_save_name("   ").empty());
    book::BookState st;
    st.open = true;
    st.saveload = true;
    st.opt.panel = book::OptPanel::SlotList;
    st.opt.slot_mode = 4;
    st.slot_sel = 2;
    st.save_name_focus = true;
    EXPECT(book::save_name_has_keyboard(st));
    book::save_name_type(st, "A:b?c*d/e\\f|g<h>i\"jklmnopq");
    EXPECT_EQ(st.save_name, std::string("Abcdefghijkl"));   // 12, no path characters
    book::save_name_backspace(st);
    EXPECT_EQ(st.save_name, std::string("Abcdefghijk"));
    st.opt.slot_mode = 1;   // the load list has no edit
    EXPECT(!book::save_name_has_keyboard(st));
    book::save_name_type(st, "z");
    EXPECT_EQ(st.save_name, std::string("Abcdefghijk"));
}

// A save written under the pre-U13 naming still lists and loads; the save-mode pick
// of an empty slot leaves Accept dead until a name is typed; Accept writes
// <name>.0<slot> and unlinks the slot's old file (0x703F80); the list then shows the
// name (0x703730) and the next pick fills the edit with it (0x703E70).
GOC_TEST(u13_savename_legacy_slot_lists_loads_and_renames) {
    BookRig r("u13sv");
    if (!r.load()) {
        std::printf(kSkipU13);
        return;
    }
    // A scene name of this run's own, so the legacy paths are this test's.
    r.scene_name = "u13scene" + std::to_string(pid_tag());
    book::SaveLoadPage& v = r.screen->saveload;
    const int slot = 8;   // ".09"
    std::error_code ec;
    fs::create_directories("saves", ec);
    bool clear = true;
    for (const auto& de : fs::directory_iterator("saves", ec))
        if (de.path().extension() == ".09") clear = false;
    if (!clear) {
        std::printf("  (saves/ already holds a .09 file - skip)\n");
        return;
    }
    const std::string legacy = v.slot_path(slot);
    EXPECT(goc::core::save_world_state(r.world, "Scene1", legacy));
    std::string saved, loaded;
    v.set_hooks(book::SaveLoadHooks{
        [&](const std::string& p) {
            saved = p;
            return goc::core::save_world_state(r.world, "Scene1", p);
        },
        [&](const std::string& p, bool*) {
            loaded = p;
            return true;
        },
        {}});
    // The legacy file lists (scene + week) and loads.
    EXPECT(v.slot_exists(slot));
    EXPECT(v.slot_file(slot) == legacy);
    EXPECT(v.slot_name(slot).empty());
    EXPECT(v.slot_label(slot).rfind("Scene1 - Week ", 0) == 0);
    const PageSpace ps = ui::page_space(640, 480);
    r.st.open = true;
    book::set_pages(r.st, r.confirm, ui::BookLeft::SaveLoad, ui::BookRight::SaveLoad);
    r.st.opt.panel = book::OptPanel::SlotList;
    r.st.opt.slot_mode = 1;
    r.st.slot_sel = slot;
    EXPECT(press(v, ps, book::kVaultAcceptId));
    EXPECT(r.confirm.active && r.confirm.on_yes);
    if (r.confirm.on_yes) r.confirm.on_yes();
    EXPECT(loaded == legacy);
    r.confirm = book::BookConfirm{};
    // The save list: the slot's pick builds the edit (a legacy file has no name).
    book::options_reset(r.st);
    r.st.opt.panel = book::OptPanel::SlotList;
    r.st.opt.slot_mode = 4;
    ui::WidgetList wl;
    book::BookScreen::page_layout(v, ps, wl, -1.0f, -1.0f);
    for (const auto& w : wl.widgets())
        if (w.id == book::kVaultSlotId0 + slot && w.on_click) {
            w.on_click();
            break;
        }
    EXPECT_EQ(r.st.slot_sel, slot);
    EXPECT(r.st.save_name.empty() && book::save_name_has_keyboard(r.st));
    {
        ui::WidgetList wl2;
        book::BookScreen::page_layout(v, ps, wl2, -1.0f, -1.0f);
        const ui::Widget* acc = find_widget(wl2, book::kVaultAcceptId);
        EXPECT(acc && !acc->live && !acc->on_click);
        EXPECT(find_widget(wl2, book::kSaveNameId) != nullptr);
    }
    const std::string name = "U13 " + std::to_string(pid_tag() % 10000);
    book::save_name_type(r.st, name + "  ");
    EXPECT(press(v, ps, book::kVaultAcceptId));   // a used slot: the overwrite ask
    EXPECT(r.confirm.active && r.confirm.text.find(v.slot_label(slot)) != std::string::npos);
    if (r.confirm.on_yes) r.confirm.on_yes();
    r.confirm = book::BookConfirm{};
    EXPECT(saved == book::SaveLoadPage::named_slot_path(name, slot));
    EXPECT(!fs::exists(legacy, ec));
    EXPECT(fs::exists(saved, ec));
    EXPECT(v.slot_file(slot) == saved);
    EXPECT(v.slot_label(slot) == name);
    // The next pick fills the edit with the slot's name, Accept live.
    r.st.opt.panel = book::OptPanel::SlotList;
    r.st.opt.slot_mode = 4;
    ui::WidgetList wl3;
    book::BookScreen::page_layout(v, ps, wl3, -1.0f, -1.0f);
    for (const auto& w : wl3.widgets())
        if (w.id == book::kVaultSlotId0 + slot && w.on_click) {
            w.on_click();
            break;
        }
    EXPECT(r.st.save_name == name && v.save_name_ok());
    // The main menu's load list carries the named file as a GOCS row.
    {
        goc::game::MenuCatalog cat(r.vfs, "Scene1");
        const std::string entry = "gocsave:" + fs::path(saved).filename().string();
        EXPECT(std::find(cat.load_entries.begin(), cat.load_entries.end(), entry) !=
               cat.load_entries.end());
        EXPECT(cat.gocsave_invalid.count(entry) == 0);
    }
    fs::remove(saved, ec);
    fs::remove(legacy, ec);
}

// ---- Item 5: U8-TIP (Tooltip_Update 0x42B600) ------------------------------------

// A new id shows after 1000 ms at the anchor of the update that showed it; a tip left
// stays up for the same wait; inside the 500 ms after a close a change is at once
// (main's 500 ms re-show pin); past that window it waits again. The surface clamps inside the screen.
GOC_TEST(u13_tip_clock_delay_fast_window_and_clamp) {
    ui::TipClock t;
    EXPECT_EQ(t.update(5000, 743, 10, 20), 0);   // armed: +104 = 6000
    EXPECT_EQ(t.update(5999, 743, 11, 21), 0);
    EXPECT_EQ(t.update(6000, 743, 12, 22), 743);
    EXPECT(t.ax == 12 && t.ay == 22);
    EXPECT_EQ(t.update(6500, 0, 0, 0), 743);      // leaving: the wait again
    EXPECT_EQ(t.update(7499, 0, 0, 0), 743);
    EXPECT_EQ(t.update(7500, 0, 0, 0), 0);        // closed: +108 = 8000
    EXPECT_EQ(t.update(7800, 744, 30, 40), 744);  // inside the 500 ms: at once
    EXPECT_EQ(t.update(7900, 0, 0, 0), 0);        // still inside it: closes at once
    EXPECT_EQ(t.update(9401, 745, 1, 1), 0);      // +108 = 8400 passed: waits
    EXPECT_EQ(t.update(10400, 745, 1, 1), 0);
    EXPECT_EQ(t.update(10401, 745, 1, 1), 745);
    // A second id hovered during a pending wait shows when that wait ends.
    EXPECT_EQ(t.update(10500, 746, 2, 2), 745);   // armed to 11500
    EXPECT_EQ(t.update(10600, 747, 3, 3), 745);
    EXPECT_EQ(t.update(11500, 747, 4, 4), 747);
    int x = 0, y = 0;
    t.ax = 600;
    t.ay = 470;
    t.place(60, 20, 640, 480, x, y);
    EXPECT(x == 580 && y == 460);
    t.ax = -5;
    t.ay = -5;
    t.place(60, 20, 640, 480, x, y);
    EXPECT(x == 0 && y == 0);
}

// main's 500 ms re-show pin, on the book: a verb's caption shows after the 1000 ms
// hover; left, it closes once that wait runs out; a second verb hovered within 500 ms
// of the close shows its caption at once, at its own anchor (0x42B600 +108).
GOC_TEST(u13_verb_caption_reshows_within_500ms_of_a_close) {
    BookRig r("u13tip");
    if (!r.load() || !r.assets.pal) {
        std::printf(kSkipU13);
        return;
    }
    const Crew c = stage_crew(r);
    EXPECT(c.row != SIZE_MAX);
    if (c.row == SIZE_MAX) return;
    r.st.team_sel = SIZE_MAX;
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{fb, ps, r.assets};
    r.st.book_open = true;
    r.st.book_cat = 1;
    const auto& pal = *r.assets.pal;
    const auto fill_at = [&](int slot) {
        const int sx = ui::kVerbStripX + ui::kVerbSlotX;
        const int sy = ui::kVerbStripY + ui::verb_slot_y(slot);
        const goc::assets::Rgba px =
            fb.px[static_cast<std::size_t>(ps.Y(sy) + 1) * fb.w + ps.X(sx + 39) + 1];
        return px.r == pal[247].r && px.g == pal[247].g && px.b == pal[247].b;
    };
    const auto draw = [&](int slot, std::uint32_t now) {
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{1, 2, 3, 255});
        r.st.clock_ms = now;
        float mx = 5.0f, my = 470.0f;   // off the strip
        if (slot >= 0) {
            mx = static_cast<float>(ps.X(ui::kVerbStripX + ui::kVerbSlotX + 10));
            my = static_cast<float>(ps.Y(ui::kVerbStripY + ui::verb_slot_y(slot) + 10));
        }
        r.screen->gang.draw_verbs(paint, mx, my);
    };
    draw(3, 5000);
    EXPECT(!fill_at(3));
    draw(3, 6000);
    EXPECT(fill_at(3));
    EXPECT_EQ(r.st.verb_tip.shown, book::kVerbSlotId0 + 3);
    draw(-1, 6100);                       // left: the wait (to 7100)
    EXPECT(fill_at(3));
    draw(-1, 7100);                       // closed
    EXPECT(!fill_at(3) && r.st.verb_tip.shown == 0);
    draw(2, 7400);                        // 300 ms after the close: at once
    EXPECT(fill_at(2));
    EXPECT_EQ(r.st.verb_tip.shown, book::kVerbSlotId0 + 2);
}

// ---- Item 1: the roster is the gang's +0xFC lieutenant list (0x5FF5E0) ------------

// C13's capture: Scene1's gang-0 team list is 2610 / 16157 / 16158. The boss AO2
// (2601), the owner 16373 (a 0x160 on +0x1BC) and the unassigned hoods are no tabs.
GOC_TEST(u13_scene1_roster_is_the_lieutenant_list) {
    BookRig r("u13ro");
    if (!r.load()) {
        std::printf(kSkipU13);
        return;
    }
    const auto& all = r.world.entities().all();
    std::vector<std::uint32_t> ids;
    for (std::size_t ri : r.st.roster) ids.push_back(all[ri].id);
    EXPECT(ids == (std::vector<std::uint32_t>{2610, 16157, 16158}));
    // A hood promoted at runtime joins the list (0x67DC90 adds to +0xFC).
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == r.human() &&
            all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    r.ent(hood).raw_tag = 28;
    book::rebuild_roster(r.st, r.world);
    EXPECT_EQ(r.st.roster.size(), static_cast<std::size_t>(4));
}
