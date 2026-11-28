// (2026-11-18): book, vault, watch and tooltip leftovers.
//
//  1. UI-SAVENAME-B: the vault's message-9 handler 0x703630 (panel vt+4 0x5FF120,
//     msg 9 arm @0x5FF4DD) sets Accept live after an edit key; the save stem keeps
//     index 0 (0x703F80); the edit's caret and 0x5FB7A0's charset.
//  2. UI-TEAMNAME-B: the line's refill cut to the capacity (0x5FB5F0), the charset,
//     the platform Delete key.
//  3. TIP-CHIPS: the roster tab's text tip (0x58EFD0 "%s \"%s\" %s\n%s"), the
//     records' anchors (0x62A6C0 / 0x62A940) and Tooltips.dat captions.
//  4. WATCH-STRIP-B: the band's 0x68E120 line; the title's 0x8D marker.
//  5. ROSTER-B: a meeting host (retail's 0x160) is no roster row.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/orders/orders.h"
#include "core/sim/person_identity.h"
#include "game/frame_context.h"
#include "game/ui/book/edit_line.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/book/spread_chrome.h"
#include "game/ui/watch_windows.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace bk = goc::game::ui::book;
namespace fs = std::filesystem;
using goc::assets::Rgba;

namespace {

bk::BookState save_list_state() {
    bk::BookState st;
    st.open = true;
    st.saveload = true;
    st.opt.panel = bk::OptPanel::SlotList;
    st.opt.slot_mode = 4;
    st.slot_sel = 2;
    st.save_name_focus = true;
    return st;
}

}  // namespace

// ---- 1. UI-SAVENAME-B ----------------------------------------------------------

// Message 9 (Backspace, Delete, a charset character) leaves Accept live; the caret
// keys and a character outside the charset post nothing (new API: before U17 the
// edit had no Accept state of its own).
GOC_TEST(u17_savename_message9_sets_accept_live) {
    bk::BookState st = save_list_state();
    st.save_accept = 2;   // an empty slot's pick (0x703E70: +16815 = 2)
    bk::save_name_key(st, bk::EditKey::Home);
    EXPECT_EQ(st.save_accept, 2);
    bk::save_name_type(st, "_");   // not in off_7A5954: zeroed by 0x5FB7A0
    EXPECT_EQ(st.save_accept, 2);
    EXPECT(st.save_name.empty());
    bk::save_name_backspace(st);   // case 8 posts message 9 on an empty buffer too
    EXPECT_EQ(st.save_accept, 0);
    st.save_accept = 2;
    bk::save_name_key(st, bk::EditKey::Delete);   // case 0x89 posts it as well
    EXPECT_EQ(st.save_accept, 0);
    st.save_accept = 2;
    bk::save_name_type(st, "?");   // in the charset: posted (CHOICE: not inserted)
    EXPECT_EQ(st.save_accept, 0);
    EXPECT(st.save_name.empty());
    // 0x703F80's stem: the padded buffer's trailing spaces, down to index 1.
    EXPECT(bk::SaveLoadPage::save_stem("") == " ");
    EXPECT(bk::SaveLoadPage::save_stem("Big Al") == "Big Al");
    EXPECT(bk::SaveLoadPage::save_stem(" a  ") == " a");
    EXPECT(bk::SaveLoadPage::named_slot_path(bk::SaveLoadPage::save_stem(""), 3) ==
           "saves/ .04");
}

// The caret keys, insert / Delete at the caret, the charset (new API).
GOC_TEST(u17_savename_caret_and_charset) {
    bk::BookState st = save_list_state();
    st.clock_ms = 2000;
    bk::save_name_type(st, "abc");
    EXPECT(st.save_name == "abc");
    EXPECT_EQ(st.save_caret, std::size_t{3});
    EXPECT(st.save_caret_on);
    EXPECT_EQ(st.save_blink_ms, 2500u);
    bk::save_name_key(st, bk::EditKey::Home);
    bk::save_name_type(st, "X");
    EXPECT(st.save_name == "Xabc");
    EXPECT_EQ(st.save_caret, std::size_t{1});
    bk::save_name_key(st, bk::EditKey::Delete);
    EXPECT(st.save_name == "Xbc");
    bk::save_name_key(st, bk::EditKey::End);
    EXPECT_EQ(st.save_caret, std::size_t{3});
    bk::save_name_key(st, bk::EditKey::Right);   // past the text: no
    EXPECT_EQ(st.save_caret, std::size_t{3});
    bk::save_name_type(st, "a'b;c@d=");   // ' ; @ = are outside the charset
    EXPECT(st.save_name == "Xbcabcd");
    // The charset itself (0x7A59A0, 147 bytes).
    EXPECT(bk::edit_char_ok('z') && bk::edit_char_ok(' ') && bk::edit_char_ok('9'));
    EXPECT(bk::edit_char_ok(0xA3u) && bk::edit_char_ok(0xC0u) && bk::edit_char_ok(0xFFu));
    EXPECT(bk::edit_char_ok('#') && bk::edit_char_ok('/') && bk::edit_char_ok('"'));
    EXPECT(!bk::edit_char_ok('_') && !bk::edit_char_ok('\'') && !bk::edit_char_ok(':'));
    EXPECT(!bk::edit_char_ok(0xBFu) && !bk::edit_char_ok('\\') && !bk::edit_char_ok('|'));
}

// The page: an empty slot's pick leaves Accept dead; one Backspace makes it live
// and the save goes to "saves/ .0<n>" (red before U17: the CHOICE kept Accept dead
// until a non-blank name).
GOC_TEST(u17_savename_backspace_makes_accept_live_on_the_page) {
    rev3::BookRig r("u17sv");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    bk::SaveLoadPage& v = r.screen->saveload;
    int slot = -1;
    for (int i = 0; i < 10 && slot < 0; ++i)
        if (!v.slot_exists(i)) slot = i;
    if (slot < 0) {
        std::printf("  SKIP: no empty slot in saves/\n");
        return;
    }
    std::string saved;
    v.set_hooks(bk::SaveLoadHooks{[&](const std::string& p) {
                                      saved = p;
                                      return true;
                                  },
                                  {},
                                  {}});
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    bk::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::SaveLoad,
                  goc::game::ui::BookRight::SaveLoad);
    r.st.opt.panel = bk::OptPanel::SlotList;
    r.st.opt.slot_mode = 4;
    goc::game::ui::WidgetList wl;
    bk::BookScreen::page_layout(v, ps, wl, -1.0f, -1.0f);
    for (const auto& w : wl.widgets())
        if (w.id == bk::kVaultSlotId0 + slot && w.on_click) {
            w.on_click();
            break;
        }
    EXPECT_EQ(r.st.slot_sel, slot);
    EXPECT_EQ(r.st.save_accept, 2);
    const auto accept_live = [&]() {
        goc::game::ui::WidgetList wl2;
        bk::BookScreen::page_layout(v, ps, wl2, -1.0f, -1.0f);
        for (const auto& w : wl2.widgets())
            if (w.id == bk::kVaultAcceptId) return w.live && static_cast<bool>(w.on_click);
        return false;
    };
    EXPECT(!accept_live());
    bk::save_name_backspace(r.st);
    EXPECT(accept_live());
    goc::game::ui::WidgetList wl3;
    bk::BookScreen::page_layout(v, ps, wl3, -1.0f, -1.0f);
    for (const auto& w : wl3.widgets())
        if (w.id == bk::kVaultAcceptId && w.on_click) {
            w.on_click();
            break;
        }
    EXPECT(saved == bk::SaveLoadPage::named_slot_path(" ", slot));
}

// ---- 2. UI-TEAMNAME-B ----------------------------------------------------------

// 0x5FB5F0 copies at most the line's capacity, so a long +352 shows cut and is
// committed cut when the card is left (0x687030); the charset; Delete's key.
GOC_TEST(u17_team_line_cut_to_capacity_and_charset) {
    rev3::BookRig r("u17_team");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) {
        std::printf("  SKIP: no lieutenant tab\n");
        return;
    }
    const std::size_t lt = r.st.roster[row];
    const std::string longname = "Abcdefghijklmnopqrstuvwxyz0123";   // 30
    r.ent(lt).team_name = longname;
    r.st.roster_sel = static_cast<int>(row);
    bk::team_line_drop(r.st);
    bk::team_line_sync(r.bx(), true);   // the 800 rung: capacity 19
    EXPECT(r.st.team_text == longname.substr(0, 19));
    bk::team_line_drop(r.st);
    bk::team_line_sync(r.bx(), false);   // 640: 17
    EXPECT(r.st.team_text == longname.substr(0, 17));
    EXPECT_EQ(r.st.team_caret, std::size_t{17});
    // Leaving the page commits the line as held.
    r.st.left_mode = goc::game::ui::BookLeft::SaveLoad;
    bk::team_line_sync(r.bx(), false);
    EXPECT(r.ent(lt).team_name == longname.substr(0, 17));
    // The charset on the line.
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    r.ent(lt).team_name = "Ab";
    bk::team_line_drop(r.st);
    bk::team_line_sync(r.bx(), false);
    bk::team_line_focus(r.bx(), -1.0f, 1.0f, false);
    bk::team_line_type(r.bx(), "_c'd", false);
    EXPECT(r.st.team_text == "Abcd");
    // The platform's Delete reaches the control's 0x89.
    bk::EditKey k = bk::EditKey::Left;
    EXPECT(bk::edit_key_from(goc::platform::Key::Delete, k) && k == bk::EditKey::Delete);
    EXPECT(!bk::edit_key_from(goc::platform::Key::F1, k));
}

// ---- 3. TIP-CHIPS ---------------------------------------------------------------

namespace {
struct U17Book {
    rev3::BookRig r{"u17_book"};
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    bool ok = false;
    U17Book() {
        ok = r.load() && r.assets.pal && !r.st.roster.empty();
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
    }
    void draw(float mx, float my, std::uint32_t now) {
        r.st.clock_ms = now;
        r.screen->set_pointer(mx, my);
        r.screen->draw(fc);
    }
};
}  // namespace

// The toggles and card buttons: the record's tooltip row and the 0x62A6C0 anchor
// (x + 5, y - 10) (red before U17: "GIVE ORDERS" at the cursor).
GOC_TEST(u17_tip_buttons_take_the_record_caption_and_anchor) {
    U17Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    const float mx = static_cast<float>(ps.X(243 + 14)), my = static_cast<float>(ps.Y(44 + 14));
    t.draw(mx, my, 5000);
    t.draw(mx, my, 6000);
    EXPECT_EQ(t.r.st.verb_tip.shown, 119);
    EXPECT(t.r.st.tip_shown.text == "Orders");
    EXPECT_EQ(t.r.st.verb_tip.ax, ps.X(248));
    EXPECT_EQ(t.r.st.verb_tip.ay, ps.Y(34));
    // Card button 0 (Sack, record (54,132), tooltip 118 -> row 117).
    t.draw(5.0f, 470.0f, 7100);   // the toggle's tip closes after its wait
    t.draw(5.0f, 470.0f, 8200);
    const float bx = static_cast<float>(ps.X(54 + 10)), by = static_cast<float>(ps.Y(132 + 10));
    t.draw(bx, by, 9000);
    t.draw(bx, by, 10100);
    EXPECT_EQ(t.r.st.verb_tip.shown, bk::kTipCardBtnId0);
    EXPECT(t.r.st.tip_shown.text == "Sack Lieutenant");
    EXPECT_EQ(t.r.st.verb_tip.ax, ps.X(59));
    EXPECT_EQ(t.r.st.verb_tip.ay, ps.Y(122));
}

// The roster tab's text tip: forename "nickname" surname, newline, the team name;
// anchored by 0x62A940's offsTab 0 (new API).
GOC_TEST(u17_tip_roster_tab_text_and_anchor) {
    U17Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t ent = t.r.st.roster[0];
    goc::core::PersonName n;
    const bool named = goc::core::person_name_parts(
        t.r.assets.names_dat ? &*t.r.assets.names_dat : nullptr, t.r.world.entities().all()[ent], n);
    const std::string tip = bk::roster_tab_tip(t.r.bx(), ent);
    std::printf("  roster tab 0: \"%s\"\n", tip.c_str());
    if (named)
        EXPECT(tip == n.first + " \"" + n.nick + "\" " + n.sur + "\n" +
                          t.r.world.entities().all()[ent].team_name);
    EXPECT(tip.find('\n') != std::string::npos);
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    int ax = 0, ay = 0;
    bk::roster_tab_anchor(t.r.assets, ps, 2, ax, ay);
    int fw = 33, fh = 52;
    if (t.r.assets.mg_ll && t.r.assets.mg_ll->size() > 63) {
        fw = (*t.r.assets.mg_ll)[63].w;
        fh = (*t.r.assets.mg_ll)[63].h;
    }
    EXPECT_EQ(ax, ps.X(11 + fw + 10));
    EXPECT_EQ(ay, ps.Y(41 + (fh >> 1) + 110));
    // Hovered: the clock shows it at that anchor.
    t.r.spine_hover.id = 1;
    t.r.spine_hover.t = 0.5;
    t.draw(5.0f, 470.0f, 5000);
    t.draw(5.0f, 470.0f, 6000);
    EXPECT_EQ(t.r.st.verb_tip.shown, bk::kTipSpineId0);
    int ax0 = 0, ay0 = 0;
    bk::roster_tab_anchor(t.r.assets, ps, 0, ax0, ay0);
    EXPECT_EQ(t.r.st.verb_tip.ax, ax0);
    EXPECT_EQ(t.r.st.verb_tip.ay, ay0);
}

// ---- 4. WATCH-STRIP-B ------------------------------------------------------------

// 0x68E120: no queued count; a person target "F.Surname"; a hood shows his squad
// leader's order; Collect protection takes no cell suffix (red before U17: the band
// read the recode's status text).
GOC_TEST(u17_watch_band_reads_retail_line) {
    rev3::BookRig r("u17_band");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const int hg = r.human();
    const auto& all = r.world.entities().all();
    std::size_t lt = SIZE_MAX, hood = SIZE_MAX, victim = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang == hg && e.raw_tag == 28 && lt == SIZE_MAX) lt = i;
        else if (e.gang == hg && e.raw_tag == 29 && hood == SIZE_MAX) hood = i;
        else if (e.gang >= 0 && e.gang != hg && e.raw_tag >= 28 && victim == SIZE_MAX) victim = i;
    }
    if (lt == SIZE_MAX || hood == SIZE_MAX || victim == SIZE_MAX) {
        std::printf("  SKIP: no lieutenant / hood / rival\n");
        return;
    }
    goc::core::Order kill;
    kill.kind = goc::core::OrderKind::KillPerson;
    kill.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    kill.target_id = all[victim].id;
    goc::core::Order wait;
    wait.kind = goc::core::OrderKind::Stand;
    r.world.orders().assign(lt, kill);
    r.world.orders().assign(lt, wait);   // queued behind it
    goc::core::PersonName n;
    const bool named = goc::core::person_name_parts(
        r.assets.names_dat ? &*r.assets.names_dat : nullptr, all[victim], n);
    const std::string band = r.wq->order_band_text(lt);
    std::printf("  band \"%s\" / status \"%s\"\n", band.c_str(),
                r.wq->order_status_text(lt).c_str());
    EXPECT(band.find("queued") == std::string::npos);
    if (named && !n.first.empty())
        EXPECT(band == std::string("Killing ") + n.first[0] + "." + n.sur);
    r.ent(hood).squad_leader1 = static_cast<std::uint32_t>(lt) + 1;
    EXPECT(r.wq->order_band_text(hood) == band);
    // Collect protection: the verb alone.
    goc::core::Order col;
    col.kind = goc::core::OrderKind::CollectProtection;
    col.dest_col = all[lt].fine_col;
    col.dest_row = all[lt].fine_row;
    r.ent(hood).squad_leader1 = 0;
    r.world.orders().assign(hood, col);
    EXPECT(r.wq->order_band_text(hood) == "Collect protection");
    // The title's marker: a wanted, free local man; a space otherwise.
    goc::core::Entity& e = r.ent(lt);
    e.wanted = true;
    EXPECT(goc::game::ui::watch_title_mark(r.world, e) == std::string(1, '\x8D'));
    e.arrested = true;
    EXPECT(goc::game::ui::watch_title_mark(r.world, e) == " ");
    e.arrested = false;
    e.wanted = false;
    EXPECT(goc::game::ui::watch_title_mark(r.world, e) == " ");
}

// ---- 5. ROSTER-B --------------------------------------------------------------------

// A meeting host the recode promotes (seat_host: raw_tag 28, class byte 28) is
// retail's 0x160 (0x5226D0), on no lieutenant list (red before U17: he took a tab);
// the authored first list is the roster and holds no class-28 man.
GOC_TEST(u17_roster_leaves_out_a_meeting_host) {
    rev3::BookRig r("u17_roster");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::vector<std::size_t> before = goc::game::gang_roster(r.world);
    for (const std::size_t i : before) {
        std::printf("  roster %zu: id %u class %u\n", i, r.world.entities().all()[i].id,
                    static_cast<unsigned>(r.world.entities().all()[i].type_index));
        EXPECT(r.world.entities().all()[i].type_index != 28);
    }
    const int hg = r.human();
    std::size_t hood = SIZE_MAX;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == hg &&
            all[i].raw_tag == 29 && all[i].source_section != 15)
            hood = i;
    if (hood == SIZE_MAX) {
        std::printf("  SKIP: no hood\n");
        return;
    }
    r.ent(hood).raw_tag = 28;   // meetings.cpp seat_host
    r.ent(hood).type_index = 28;
    const std::vector<std::size_t> after = goc::game::gang_roster(r.world);
    EXPECT(after == before);
    r.ent(hood).type_index = 31;   // a promotion (0x499F80) does take a tab
    const std::vector<std::size_t> promoted = goc::game::gang_roster(r.world);
    EXPECT_EQ(promoted.size(), before.size() + 1);
}
