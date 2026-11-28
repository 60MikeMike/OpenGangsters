// (2026-11-13): Consolidate 0x4B0C40 and its door finder 0x607530 (onward). Retail's
// counter-0 figures are the capture: one idle Scene1 run.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

std::optional<goc::core::World> s17_scene1() {
    namespace fs = std::filesystem;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// 0x4B0C40 (task 24), read in full: with a door point from 0x607530 on
// the HQ, a GoTo there (crew n + 1) and n + 3 Guards at the HQ (crew 4); a Patrol over
// the HQ block (crew 2); per master on the legal list +0x1DC a Guard (crew n + 1) and a
// GoTo to its door point. n is 0 in the opening. C4's counter 0 reads Guard 4 / Patrol 1
// / GoTo 2 for each rival. The recode's staged rewrite planted (aggr + 3) / 4 crew-1 HQ
// guards, a patrol and up to two guards on the gang's fronts, and no GoTo.
GOC_TEST(s17_consolidate_plants_retails_opening_orders) {
    auto w = s17_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->advance(0.0);   // the opening plan
    using goc::core::OrderKind;
    for (std::size_t g = 1; g <= 3; ++g) {
        int guard = 0, patrol = 0, go = 0, guard4 = 0, guard1 = 0, go1 = 0, patrol2 = 0;
        int patrol_hq = 0;
        const int hc = w->gangs()[g].hq_col, hr = w->gangs()[g].hq_row;
        for (const auto& n : w->debug_ai_week_plants(g)) {
            if (n.task != 24) continue;
            const goc::core::Order& o = n.order;
            if (o.kind == OrderKind::GuardLocation) {
                ++guard;
                if (o.crew == 4) ++guard4;
                if (o.crew == 1) ++guard1;
            } else if (o.kind == OrderKind::Patrol) {
                ++patrol;
                if (o.crew == 2) ++patrol2;
                if (o.area.w == 40 && o.area.h == 32 && o.area.count() == 1 &&
                    o.area.test(hc / 5, hr / 5))
                    ++patrol_hq;
            } else if (o.kind == OrderKind::GoTo) {
                ++go;
                if (o.crew == 1) ++go1;
            }
        }
        std::printf("  g%zu task 24: Guard %d (crew 4: %d, crew 1: %d), Patrol %d (crew 2: %d, HQ block: %d),"
                    " GoTo %d (crew 1: %d)\n",
                    g, guard, guard4, guard1, patrol, patrol2, patrol_hq, go, go1);
        EXPECT_EQ(guard, 4);
        EXPECT_EQ(guard4, 3);
        EXPECT_EQ(guard1, 1);
        EXPECT_EQ(patrol, 1);
        EXPECT_EQ(patrol2, 1);
        EXPECT_EQ(patrol_hq, 1);
        EXPECT_EQ(go, 2);
        EXPECT_EQ(go1, 2);
    }
}
