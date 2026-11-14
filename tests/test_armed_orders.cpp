// pins: the armed-order mode→kind table (F1-F4/End; kill 26 /
// assault 24 / tail 29 / move-to-cell 0 / stop; net 11/12/13/10/18; cursor
// fr 21-24 + rotate fr 19) and the retail rotate-glide step math
// (StreetView_GlideStep 0x707EB0: step = (|rem|>>2)+1, x floored at 4 px and
// quantised &~3) with full-flight convergence properties.
#include <cstdlib>

#include "game/armed_orders.h"
#include "test_framework.h"

using goc::core::OrderKind;
using goc::game::glide_step_x;
using goc::game::glide_step_y;
using goc::game::kArmedOrderModes;
using goc::game::kRotatePivotCursorFrame;
using goc::game::rotate_pivot_cell;

GOC_TEST(armed_order_mode_kind_table) {
    // Five rows, modes 0..4 in order (verbatim).
    EXPECT_EQ(sizeof(kArmedOrderModes) / sizeof(kArmedOrderModes[0]),
              static_cast<std::size_t>(5));
    for (int i = 0; i < 5; ++i) EXPECT_EQ(kArmedOrderModes[i].mode, i);

    // Keymap: F1-F4 + End.
    EXPECT_EQ(std::string(kArmedOrderModes[0].key), "F1");
    EXPECT_EQ(std::string(kArmedOrderModes[1].key), "F2");
    EXPECT_EQ(std::string(kArmedOrderModes[2].key), "F3");
    EXPECT_EQ(std::string(kArmedOrderModes[3].key), "F4");
    EXPECT_EQ(std::string(kArmedOrderModes[4].key), "End");

    // Mode -> recode OrderKind (the spec's kill 26 / assault 24 / tail 29 /
    // move-to 0 decimal ids pin the enum values too).
    EXPECT(kArmedOrderModes[0].kind == OrderKind::KillPerson);
    EXPECT(kArmedOrderModes[1].kind == OrderKind::AssaultPerson);
    EXPECT(kArmedOrderModes[2].kind == OrderKind::TailPerson);
    EXPECT(kArmedOrderModes[3].kind == OrderKind::GoTo);
    EXPECT_EQ(static_cast<int>(kArmedOrderModes[0].kind), 26);
    EXPECT_EQ(static_cast<int>(kArmedOrderModes[1].kind), 24);
    EXPECT_EQ(static_cast<int>(kArmedOrderModes[2].kind), 29);
    EXPECT_EQ(static_cast<int>(kArmedOrderModes[3].kind), 0);

    // The retail OTGT+0xC byte each row documents == the recode enum value.
    for (int i = 0; i < 5; ++i)
        EXPECT_EQ(static_cast<int>(kArmedOrderModes[i].kind),
                  kArmedOrderModes[i].retail_kind);

    // Net command ids (ArmedOrder_* 0x70C6D0 family): 11/12/13/10/18.
    EXPECT_EQ(kArmedOrderModes[0].net_cmd, 11);
    EXPECT_EQ(kArmedOrderModes[1].net_cmd, 12);
    EXPECT_EQ(kArmedOrderModes[2].net_cmd, 13);
    EXPECT_EQ(kArmedOrderModes[3].net_cmd, 10);
    EXPECT_EQ(kArmedOrderModes[4].net_cmd, 18);

    // Cursor frames (StreetView_CursorForHit 0x707860): 21+mode for 0-3,
    // none for the stop mode; fr 19 = the rotate pivot-pick arm (§2.3).
    for (int i = 0; i < 4; ++i)
        EXPECT_EQ(kArmedOrderModes[i].cursor_frame, 21 + i);
    EXPECT_EQ(kArmedOrderModes[4].cursor_frame, -1);
    EXPECT_EQ(kRotatePivotCursorFrame, 19);

    // Target class: modes 0-2 object/person targets, mode 3 cell targets
    // (§2.2: "Modes 0-2 skip cell targets; mode 3 skips object targets").
    EXPECT(!kArmedOrderModes[0].cell_target);
    EXPECT(!kArmedOrderModes[1].cell_target);
    EXPECT(!kArmedOrderModes[2].cell_target);
    EXPECT(kArmedOrderModes[3].cell_target);
}

GOC_TEST(glide_step_values) {
    // X axis: step = ((|rem|>>2)+1) & ~3, floored at 4 px (0x707EB0).
    EXPECT_EQ(glide_step_x(1000), 248);   // (250+1) & ~3
    EXPECT_EQ(glide_step_x(100), 24);     // 26 & ~3
    EXPECT_EQ(glide_step_x(32), 8);       // 9 & ~3
    EXPECT_EQ(glide_step_x(16), 4);       // 5 & ~3 -> 4
    EXPECT_EQ(glide_step_x(12), 4);       // exact ((12>>2)+1)&~3 = 4
    EXPECT_EQ(glide_step_x(8), 4);        // 3 & ~3 = 0 -> floor 4
    EXPECT_EQ(glide_step_x(4), 4);        // floor = the landing step
    // Sub-4 remainders cannot occur on the retail-aligned track (positions
    // and target are &~3); the clamp lands them exactly if they ever do.
    EXPECT_EQ(glide_step_x(3), 3);
    EXPECT_EQ(glide_step_x(0), 0);

    // Y axis: step = (|rem|>>2)+1 (min 1, no quantisation).
    EXPECT_EQ(glide_step_y(1000), 251);
    EXPECT_EQ(glide_step_y(100), 26);
    EXPECT_EQ(glide_step_y(7), 2);
    EXPECT_EQ(glide_step_y(4), 2);
    EXPECT_EQ(glide_step_y(1), 1);
    EXPECT_EQ(glide_step_y(0), 0);
}

// Simulated full flight on one axis; returns the step count, EXPECTs
// monotone progress (|remaining| strictly decreases, no overshoot) and the
// x-track's &~3 alignment invariant when started aligned.
namespace {
int fly_axis(int from, int to, bool x_axis) {
    int cur = from;
    int steps = 0;
    int rem_prev = std::abs(to - cur);
    while (cur != to) {
        const int rem = std::abs(to - cur);
        const int s = x_axis ? glide_step_x(rem) : glide_step_y(rem);
        EXPECT(s > 0);
        EXPECT(s <= rem);   // never overshoots
        cur += to > cur ? s : -s;
        if (x_axis && (from & 3) == 0 && (to & 3) == 0)
            EXPECT((cur & 3) == 0);   // aligned track stays aligned
        const int rem_now = std::abs(to - cur);
        EXPECT(rem_now < rem_prev);   // strict monotone convergence
        rem_prev = rem_now;
        ++steps;
        if (steps > 4096) break;   // runaway guard
    }
    EXPECT_EQ(cur, to);
    return steps;
}
}  // namespace

GOC_TEST(glide_full_flight_convergence) {
    // Exponential ease-out: ~25%/step down to the 4 px floor. A 960 px hop
    // (half a 1080p screen at zoom 1) lands in well under a second of
    // 60 Hz steps; short hops land in a handful.
    const int s960 = fly_axis(0, 960, true);
    EXPECT(s960 >= 10 && s960 <= 40);
    const int s96 = fly_axis(0, 96, true);
    EXPECT(s96 >= 4 && s96 <= 24);
    EXPECT_EQ(fly_axis(0, 4, true), 1);    // one landing step
    EXPECT_EQ(fly_axis(0, 0, true), 0);    // already there
    // Negative direction mirrors exactly.
    EXPECT_EQ(fly_axis(960, 0, true), s960);
    // Y axis converges the same way (min 1 px instead of 4).
    const int sy = fly_axis(0, 500, false);
    EXPECT(sy >= 10 && sy <= 60);
    EXPECT_EQ(fly_axis(0, -500, false), sy);   // mirrored direction
    // Retail-shaped long haul: 10k px still bounded (log-ish + tail).
    EXPECT(fly_axis(0, 10000, true) <= 80);
}

GOC_TEST(rotate_pivot_block_centre) {
    // The pivot = the clicked cell's 5x5 block CENTRE cell (c - c%5 + 2),
    // whose 96 px map-space centre reproduces the retail formula
    // 96*(c - c%5) + 240 per axis (step 2).
    int bc = -1, br = -1;
    rotate_pivot_cell(0, 0, bc, br);
    EXPECT_EQ(bc, 2);
    EXPECT_EQ(br, 2);
    rotate_pivot_cell(4, 5, bc, br);
    EXPECT_EQ(bc, 2);
    EXPECT_EQ(br, 7);
    rotate_pivot_cell(137, 71, bc, br);
    EXPECT_EQ(bc, 137 - 137 % 5 + 2);   // 137 -> 135+2 = 137
    EXPECT_EQ(br, 71 - 71 % 5 + 2);     // 71 -> 70+2 = 72
    for (int c = 0; c < 25; ++c) {
        rotate_pivot_cell(c, c, bc, br);
        // Same block for all five member cells; centre = base + 2.
        EXPECT_EQ(bc, (c / 5) * 5 + 2);
        // The retail map-px identity: 96*centre_cell + 48 == 96*(c-c%5)+240.
        EXPECT_EQ(96 * bc + 48, 96 * (c - c % 5) + 240);
    }
}
