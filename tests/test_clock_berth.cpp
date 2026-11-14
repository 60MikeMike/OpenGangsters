// / pin: the street view's clock berths at the retail session-
// init anchor (0x72BA90 @0x72C18D: the 67x88 clock window at (screenW - 100,
// screenH - 100)), its insets scaled with the chrome tier —
// the only persistent street-view chrome once the recode-only WEEK/SPEED
// bar, gang scoreboard and world minimap are gone (C1TO1-6 = REMOVE ALL).
#include "game/frame_context.h"
#include "game/ui/clock_berth.h"
#include "test_framework.h"

using goc::game::ui::clock_default_berth;
using goc::game::ui::kClockFaceH;
using goc::game::ui::kClockFaceW;

GOC_TEST(ui1_clock_berth_retail_anchor) {
    // 1x = retail exactly, at each retail resolution.
    const int res[3][2] = {{640, 480}, {800, 600}, {1024, 768}};
    for (const auto& r : res) {
        const auto b = clock_default_berth(r[0], r[1], 1);
        EXPECT_EQ(b.x, r[0] - 100);
        EXPECT_EQ(b.y, r[1] - 100);
        // The face keeps retail's 33 px right / 12 px bottom of air.
        EXPECT_EQ(r[0] - (b.x + kClockFaceW), 33);
        EXPECT_EQ(r[1] - (b.y + kClockFaceH), 12);
    }
    // Every retail client is chrome tier 1 (0x74DF90 blits 1:1), so
    // the live berth is retail's there; the insets scale only on the larger
    // recode clients, keeping the composition.
    for (const auto& r : res) {
        EXPECT_EQ(goc::game::wnd_tier(r[0], r[1]), 1);
    }
    EXPECT_EQ(goc::game::wnd_tier(1280, 720), 2);
    const auto b2 = clock_default_berth(1280, 720, 2);
    EXPECT_EQ(b2.x, 1080);
    EXPECT_EQ(b2.y, 520);
    EXPECT_EQ(1280 - (b2.x + 2 * kClockFaceW), 2 * 33);
    EXPECT_EQ(720 - (b2.y + 2 * kClockFaceH), 2 * 12);
}
