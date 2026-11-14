// pins: the management-book page enums + the hoisted layout
// tables (game/ui/book_tables.h). The FND steps are behaviour-preserving, so
// these pins hold every hoisted value to the literal it replaced in app.cpp:
// the enum values ARE the retail setMode ints (0x414BA0).
#include <string>

#include "game/ui/book_tables.h"
#include "test_framework.h"

namespace ui = goc::game::ui;
using ui::BookLeft;
using ui::BookRight;

namespace {

constexpr int L(BookLeft m) { return static_cast<int>(m); }
constexpr int R(BookRight m) { return static_cast<int>(m); }

}  // namespace

// ---- the setMode ids keep the retail mode ints ----------------------------
GOC_TEST(book_tables_page_enum_values) {
    EXPECT_EQ(L(BookLeft::Restore), 1);
    EXPECT_EQ(L(BookLeft::Map), 2);
    EXPECT_EQ(L(BookLeft::Gang), 3);
    EXPECT_EQ(L(BookLeft::TargetMap), 4);
    EXPECT_EQ(L(BookLeft::Accountant), 7);
    EXPECT_EQ(L(BookLeft::Lawyer), 8);
    EXPECT_EQ(L(BookLeft::Objectives), 9);
    EXPECT_EQ(L(BookLeft::News), 11);
    EXPECT_EQ(L(BookLeft::Graphs), 12);
    EXPECT_EQ(L(BookLeft::SaveLoad), 13);
    EXPECT_EQ(L(BookLeft::Diplomacy), 14);
    EXPECT_EQ(R(BookRight::Restore), 1);
    EXPECT_EQ(R(BookRight::Map), 2);
    EXPECT_EQ(R(BookRight::TargetMap), 4);
    EXPECT_EQ(R(BookRight::Hoods), 5);
    EXPECT_EQ(R(BookRight::Personnel), 6);
    EXPECT_EQ(R(BookRight::Ledger), 7);
    EXPECT_EQ(R(BookRight::Court), 8);
    EXPECT_EQ(R(BookRight::Blank), 9);
    EXPECT_EQ(R(BookRight::Resources), 10);
    EXPECT_EQ(R(BookRight::News), 11);
    EXPECT_EQ(R(BookRight::Graphs), 12);
    EXPECT_EQ(R(BookRight::SaveLoad), 13);
}

// ---- the shared left tab map (ids 700-703) --------------------------------
GOC_TEST(book_tables_left_tab_pages) {
    // {3,2} {7,2} {8,8} {14, prev_right} — the diplomacy right half rides
    // the restore token (clip_set_pages resolves it to the +288 stash
    // before touching the stash). Re-pin: tab 701 is (7,2)
    // (0x5E5E70 case 701: setMode(this,7,2)); the old {3,7} encoded the
    // misreading (the ledger opens from the Finances report).
    const int want[4][2] = {{3, 2}, {7, 2}, {8, 8}, {14, 1}};
    for (int t = 0; t < 4; ++t) {
        EXPECT_EQ(L(ui::kLeftTabPages[t].left), want[t][0]);
        EXPECT_EQ(R(ui::kLeftTabPages[t].right), want[t][1]);
    }
}

// ---- bookmark_lit over the enums == the int truth table -------------------
GOC_TEST(book_tables_bookmark_lit_enum_overload) {
    const BookRight rs[] = {BookRight::Map,       BookRight::Hoods,
                            BookRight::Personnel, BookRight::Ledger,
                            BookRight::Court,     BookRight::Blank,
                            BookRight::Resources, BookRight::Graphs,
                            BookRight::SaveLoad};
    for (int i = 0; i < 3; ++i)
        for (BookRight r : rs)
            for (int sec = 0; sec < 3; ++sec)
                EXPECT_EQ(ui::bookmark_lit(i, r, sec),
                          ui::bookmark_lit(i, R(r), sec));
    // Re-pin: Pool (right 5) / Vehicles / Weapons
    // (right 10 with section 2 / 1) — the old resources / objectives
    // wiring misread
    EXPECT(ui::bookmark_lit(0, BookRight::Hoods, 0));
    EXPECT(ui::bookmark_lit(1, BookRight::Resources, 2));
    EXPECT(ui::bookmark_lit(2, BookRight::Resources, 1));
    EXPECT(!ui::bookmark_lit(0, BookRight::Resources, 0));
    EXPECT(!ui::bookmark_lit(1, BookRight::Resources, 1));
}

// ---- the hoisted rects == the literals they replaced --------------
namespace {

bool rect_is(const ui::PageRect& r, int x, int y, int w, int h) {
    return r.x == x && r.y == y && r.w == w && r.h == h;
}

}  // namespace

GOC_TEST(book_tables_hit_rects) {
    EXPECT(rect_is(ui::kCurlTopHit, 598, 0, 42, 45));
    EXPECT(rect_is(ui::kCurlBotHit, 599, 427, 41, 53));
    EXPECT(rect_is(ui::kNewsFoldHit, 600, 427, 40, 53));
    EXPECT(rect_is(ui::kHelpPadHit, 608, 2, 30, 30));
    // The three clip berths (t7 items (263,337)/(264,370)/
    // (264,402)); help 399+i -> rows 398+i.
    EXPECT(rect_is(ui::kBmHit[0], 263, 337, 28, 28));
    EXPECT(rect_is(ui::kBmHit[1], 264, 370, 28, 28));
    EXPECT(rect_is(ui::kBmHit[2], 264, 402, 28, 28));
    EXPECT_EQ(ui::kBmHelp0, 398);
    EXPECT(rect_is(ui::kTogOrdersHit, 243, 44, 29, 29));
    EXPECT(rect_is(ui::kTogReportsHit, 268, 44, 29, 28));
    // The ledger's retail close control 146 (record 0x7A93B4 /
    // 0x7AE0A4) replaced the chips (moved to the left page).
    EXPECT(ui::kBLedgerClose.x6 == 578 && ui::kBLedgerClose.y6 == 40 &&
           ui::kBLedgerClose.x8 == 718 && ui::kBLedgerClose.y8 == 48);
    EXPECT_EQ(ui::kLedgerCloseHelp, 159);
    // The hire / personnel UP / DOWN text hotspots retired for
    // the SP_Res piece3 arrows 231 / 232 (book/hire_page.h kBHireUp/Down).
    EXPECT(rect_is(ui::kVerbBandHit, 324, 41, 60, 415));
    // Top tab strips: (42 + 68k, 0) / (327 + 68k, 0), 68x39.
    for (int k = 0; k < 4; ++k) {
        EXPECT(rect_is(ui::tab_rect_l(k), 42 + 68 * k, 0, 68, 39));
        EXPECT(rect_is(ui::tab_rect_r(k), 327 + 68 * k, 0, 68, 39));
    }
    // The strips abut without overlap and stay left/right of the spine.
    EXPECT_EQ(ui::tab_rect_l(3).x + ui::tab_rect_l(3).w, 314);
    EXPECT(ui::tab_rect_r(0).x >= 314);
}

// ---- the hoisted strip / label / session tables -------------------
GOC_TEST(book_tables_value_tables) {
    const int strip[13] = {11, 40, 69, 98, 127, 156, 185,
                           214, 243, 272, 301, 330, 359};
    for (int i = 0; i < 13; ++i) EXPECT_EQ(ui::kMapStripY[i], strip[i]);
    const int news[7] = {55, 127, 200, 274, 347, 420, 497};
    for (int i = 0; i < 7; ++i) EXPECT_EQ(ui::kNewsTabX[i], news[i]);
    EXPECT_EQ(ui::kBizBtnX[0], 70);
    EXPECT_EQ(ui::kBizBtnX[1], 96);
    EXPECT_EQ(ui::kBizBtnX[2], 122);
    EXPECT_EQ(ui::kEconomyPct[0], 80);
    EXPECT_EQ(ui::kEconomyPct[1], 100);
    EXPECT_EQ(ui::kEconomyPct[2], 120);
    const std::string opp[4] = {"Passive", "Normal", "Aggressive", "Random"};
    for (int i = 0; i < 4; ++i) EXPECT(opp[i] == ui::kOpponentNames[i]);
    const std::string st[5] = {"Alliance", "Peace", "Cease-Fire",
                               "Aggression", "War"};
    const std::string sc[5] = {"ALLY", "PEACE", "CEASE", "AGGR", "WAR"};
    for (int i = 0; i < 5; ++i) {
        EXPECT(st[i] == ui::kStanceNames[i]);
        EXPECT(sc[i] == ui::kStanceChips[i]);
    }
    const std::string pc[4] = {"INT", "BEAT", "KILL", "FREE"};
    const std::string pl[4] = {"Interrogate", "Assault", "Kill",
                               "Release"};
    for (int i = 0; i < 4; ++i) {
        EXPECT(pc[i] == ui::kPrisonActChips[i]);
        EXPECT(pl[i] == ui::kPrisonActLines[i]);
    }
    const std::string rp[6] = {"This Week's Orders", "Last Week's Orders",
                               "Deaths and Desertion", "Other Gangs",
                               "Prisoners", "Recruit"};
    for (int i = 0; i < ui::kRepTabs; ++i)
        EXPECT(rp[i] == ui::kRepTabNames[i]);
}
