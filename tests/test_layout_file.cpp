// pins: the layout file over the geometry tables —
// built-in = retail, a file overrides whole tables by name, a bad line is
// refused without touching its table, the dump round-trips.
#include <string>

#include "game/ui/book_tables.h"
#include "game/ui/layout_file.h"
#include "test_framework.h"

namespace ui = goc::game::ui;

GOC_TEST(layout_file_defaults_are_retail) {
    ui::reset_layout_defaults();
    EXPECT_EQ(ui::kCurlTopHit.x, 598);
    EXPECT_EQ(ui::kMapStripY[12], 359);
    EXPECT_EQ(ui::tab_rect_r(1).x, 327 + 68);
    // An empty / comment-only file changes nothing.
    const std::string before = ui::dump_layout_text();
    const auto r = ui::apply_layout_text("# nothing\n\n   # still nothing\n");
    EXPECT_EQ(r.applied, 0);
    EXPECT(r.errors.empty());
    EXPECT(ui::dump_layout_text() == before);
}

GOC_TEST(layout_file_overrides_and_refusals) {
    ui::reset_layout_defaults();
    const auto r = ui::apply_layout_text(
        "kCurlTopHit = 590, 2, 50, 40   # moved curl\n"
        "kTabPitch = 70\n"
        "kBLedgerClose = 1, 2, 3, 4\n"
        "kBizBtnX = 1, 2\n"               // wrong count: refused
        "kNoSuchTable = 5\n"              // unknown: refused
        "kNewsTabX = 1, 2, x, 4, 5, 6, 7\n"   // bad value: refused
        "no equals sign\n");
    EXPECT_EQ(r.applied, 3);
    EXPECT_EQ(r.errors.size(), static_cast<std::size_t>(4));
    EXPECT_EQ(ui::kCurlTopHit.x, 590);
    EXPECT_EQ(ui::kCurlTopHit.h, 40);
    EXPECT_EQ(ui::tab_rect_l(2).x, 42 + 70 * 2);
    EXPECT_EQ(ui::kBLedgerClose.y8, 4);
    EXPECT_EQ(ui::kBizBtnX[0], 70);    // refused table untouched
    EXPECT_EQ(ui::kNewsTabX[2], 200);
    // The dump of the overridden state re-applies to the same state.
    const std::string dumped = ui::dump_layout_text();
    ui::reset_layout_defaults();
    EXPECT_EQ(ui::kCurlTopHit.x, 598);
    const auto back = ui::apply_layout_text(dumped);
    EXPECT(back.errors.empty());
    EXPECT_EQ(back.applied,
              static_cast<int>(ui::layout_table_names().size()));
    EXPECT_EQ(ui::kCurlTopHit.x, 590);
    EXPECT_EQ(ui::kTabPitch, 70);
    ui::reset_layout_defaults();
    EXPECT_EQ(ui::kTabPitch, 68);
    EXPECT_EQ(ui::kBLedgerClose.x6, 578);
}

// Part 2: the book_layout.h berth tables (B / short / int) and the
// label tables ride the same file; a label must be quoted, '#' inside a
// label is text, and a reset restores the retail captions.
GOC_TEST(layout_file_berths_and_labels) {
    ui::reset_layout_defaults();
    EXPECT_EQ(ui::kRosterItemY8[1], 116);
    EXPECT_EQ(ui::kBCardBtn[4].x8, 218);
    EXPECT(std::string(ui::kStanceChips[4]) == "WAR");
    const auto r = ui::apply_layout_text(
        "kRosterItemY8 = 50, 110, 180, 240, 310, 370, 440, 500\n"
        "kBCardBtn = 1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16, 17,18,19,20\n"
        "kStanceChips = \"FRIEND\", \"CALM\", \"HOLD\", \"#ANGRY\", \"WAR \\\"!\\\"\"\n"
        "kOpponentNames = Passive, \"Normal\", \"Aggressive\", \"Random\"\n"
        "kRosterItemX6 = 99999\n");
    EXPECT_EQ(r.applied, 3);
    EXPECT_EQ(r.errors.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(ui::kRosterItemY8[7], 500);
    EXPECT_EQ(ui::kBCardBtn[4].y8, 20);
    EXPECT(std::string(ui::kStanceChips[3]) == "#ANGRY");
    EXPECT(std::string(ui::kStanceChips[4]) == "WAR \"!\"");
    EXPECT(std::string(ui::kOpponentNames[0]) == "Passive");   // refused line
    EXPECT_EQ(ui::kRosterItemX6, 16);                          // out of range
    // The dump round-trips labels with their escapes.
    const std::string dumped = ui::dump_layout_text();
    ui::reset_layout_defaults();
    EXPECT(std::string(ui::kStanceChips[0]) == "ALLY");
    EXPECT(ui::apply_layout_text(dumped).errors.empty());
    EXPECT(std::string(ui::kStanceChips[4]) == "WAR \"!\"");
    ui::reset_layout_defaults();
    EXPECT(std::string(ui::kStanceChips[4]) == "WAR");
    EXPECT_EQ(ui::kBCardBtn[0].x6, 54);
}
