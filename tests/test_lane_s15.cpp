// (2026-11-13): the rivals' Extort after the opening week (onward). Retail's task
// trees per counter are the capture.
#include <cstdlib>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

std::optional<goc::core::World> s15_scene1() {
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

// Extort orders a gang's men hold (queues and the meetings' captured orders).
std::array<int, 4> s15_extort_held(const goc::core::World& w) {
    std::array<int, 4> n{};
    for (const goc::core::Meeting& m : w.meetings().meetings())
        for (const goc::core::CapturedOrder& c : m.captured)
            if (c.order.kind == goc::core::OrderKind::ExtortBusiness && m.gang >= 0 && m.gang < 4)
                ++n[static_cast<std::size_t>(m.gang)];
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang < 0 || all[i].gang > 3) continue;
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (!q) continue;
        const std::size_t g = static_cast<std::size_t>(all[i].gang);
        if (q->current() && q->current()->kind == goc::core::OrderKind::ExtortBusiness) ++n[g];
        for (const auto& o : q->pending())
            if (o.kind == goc::core::OrderKind::ExtortBusiness) ++n[g];
    }
    return n;
}

void s15_tree(const goc::core::GangTask& t, std::string& s) {
    char b[48];
    std::snprintf(b, sizeof b, "%d/%u", static_cast<int>(t.type), t.serial);
    s += b;
    if (t.children.empty()) return;
    s += "[";
    for (const auto& c : t.children) {
        s15_tree(*c, s);
        s += " ";
    }
    s += "]";
}

}  // namespace

namespace {

// The first GainMoney under Assets 41, and what it holds.
const goc::core::GangTask* s15_assets_gainmoney(const goc::core::GangTask& t) {
    if (t.type == 41) {
        for (const auto& c : t.children)
            if (c->type == 1) return c.get();
        return nullptr;
    }
    for (const auto& c : t.children)
        if (const goc::core::GangTask* x = s15_assets_gainmoney(*c)) return x;
    return nullptr;
}

}  // namespace

// 0x6937D0: a site whose price the funds (+0x518) cannot meet sets v108, and the
// handler then returns 0 with no child (@0x694580 -> 0x6945A0); its only child is the
// Expand of a sweep with nothing to price (@0x6949BF). GainMoney 0x695CE0's executor
// pass destroys the 6 that returned 0 and its handler walks on down the row to 15. C5:
// g2's counter 1 (funds -545), Assets 41 > GainMoney/5 > Extort/14. The recode planted
// a GainMoney{price} under the 6, which kept it alive with no Extort.
GOC_TEST(s15_task6_too_dear_returns_0_and_gainmoney_walks_on_to_extort) {
    auto w = s15_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(*w);   // the app's CrimeTime
    wire_app_economics_table(*w);   // and its Economics
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    const std::size_t g = 2;
    // The user's ruling (2026-11-27, merge 45): pin C5's case, the 19-in-20 miss of g2's
    // weekly HQ roll in task 41 (0x4B5DA0: rand(0x129) % 20 is drawn only while a rival
    // knows the HQ, vt+0x90 = +0x28 & 0xF; Scene1's AI HQs carry 0xE). No rival knows it here,
    // so the roll is never drawn and task 43 is never planted beside the GainMoney.
    {
        auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
        const auto& gd = w->gangs()[g];
        if (goc::core::Cell* hq = grid.at_mutable(static_cast<std::uint32_t>(gd.hq_col),
                                                  static_cast<std::uint32_t>(gd.hq_row)))
            hq->known_mask &= static_cast<decltype(hq->known_mask)>(1u << g);
    }
    w->advance(0.0);   // the opening plan: Assets > GainMoney/5 > SetUpIllegal for g2
    const goc::core::GangTask* gm = s15_assets_gainmoney(*w->debug_strategy(g).root);
    EXPECT(gm != nullptr);
    if (!gm) return;
    EXPECT(!gm->children.empty() && gm->children.front()->type == 6);
    w->debug_set_gang_budget(g, -545);   // retail's g2 funds at counter 1
    w->debug_run_gang_ai();
    gm = s15_assets_gainmoney(*w->debug_strategy(g).root);
    EXPECT(gm != nullptr);
    if (!gm) return;
    std::string s;
    s15_tree(*gm, s);
    std::printf("  g2 Assets' GainMoney after a week at -545: %s\n", s.c_str());
    EXPECT_EQ(gm->children.size(), 1u);
    if (gm->children.empty()) return;
    EXPECT_EQ(static_cast<int>(gm->children.front()->type), 15);   // the Extort batch
    EXPECT(gm->children.front()->children.empty());
}

namespace {

const goc::core::GangTask* s15_find(const goc::core::GangTask& t, std::uint8_t type) {
    if (t.type == type) return &t;
    for (const auto& c : t.children)
        if (const goc::core::GangTask* x = s15_find(*c, type)) return x;
    return nullptr;
}

}  // namespace

// 0x4B10F0 / 0x4B1FB0 / 0x4B3970: g2's Officials 31 > PoliceChief 38 >
// Bribe 36 > GainMoney{price} > Extort 15, the price too dear for its funds. The
// GainMoney's 6 (row 2 puts it first) holds active[6] or fails, and it plants 15. 31
// adopts its children unless they returned 2, so the 32 that returned 0 is kept, and
// its 0 the next week deletes 31's children: the chain is rebuilt with a fresh serial.
// The gate's input (the chief's attitude bytes) is the CHOICE dept_favor here.
GOC_TEST(s15_officials_chief_bribe_chain_plants_extort_through_gainmoney) {
    auto w = s15_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(*w);   // the app's CrimeTime
    wire_app_economics_table(*w);   // and its Economics
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->advance(0.0);   // the opening plan
    const std::size_t g = 2;
    w->justice().dept_favor_mutable()[g] = 200;   // the gate fires for g2 alone
    w->debug_set_gang_budget(g, -545);            // retail's g2 funds at counter 1
    w->debug_run_gang_ai();
    const goc::core::GangTask& root = *w->debug_strategy(g).root;
    std::string s;
    s15_tree(root, s);
    std::printf("  g2 after a week: %s\n", s.c_str());
    const goc::core::GangTask* off = s15_find(root, 31);
    EXPECT(off != nullptr);
    if (!off) return;
    const goc::core::GangTask* chief = s15_find(*off, 38);
    EXPECT(chief != nullptr);
    if (!chief) return;
    const goc::core::GangTask* bribe = s15_find(*chief, 36);
    EXPECT(bribe != nullptr);
    if (!bribe) return;
    EXPECT_EQ(bribe->children.size(), 1u);
    if (bribe->children.empty()) return;
    const goc::core::GangTask& gm = *bribe->children.front();
    EXPECT_EQ(static_cast<int>(gm.type), 1);
    EXPECT(gm.p8 > 0);   // the price
    EXPECT(gm.children.size() == 1u && gm.children.front()->type == 15);
    EXPECT(s15_find(*off, 32) != nullptr);   // the 0-returning 32, adopted
    const std::uint32_t serial = chief->serial;
    w->debug_set_gang_budget(g, -45);   // counter 1's exit funds
    w->debug_run_gang_ai();
    const goc::core::GangTask* off2 = s15_find(*w->debug_strategy(g).root, 31);
    const goc::core::GangTask* chief2 = off2 ? s15_find(*off2, 38) : nullptr;
    s.clear();
    s15_tree(*w->debug_strategy(g).root, s);
    std::printf("  g2 a week on: %s\n", s.c_str());
    EXPECT(chief2 != nullptr);
    if (chief2) EXPECT(chief2->serial > serial);   // rebuilt, as 38/13 then 38/24
}

// 0x695790 / 0x6756F0: the Extort pool spirals from the HQ and each
// order's area is chained nearest-next from the HQ, cell by cell, while 0x5679E0 stays
// within 12,000. Retail's men walk most of their 14-24 cells: counter 1 took 58 unowned
// for g1 (C4: 61) and 61-82 for g2, 6-22 a man. The recode's fill over candidates sorted
// by block ring took 27 and 22 (3-11 a man).
GOC_TEST(s15_extort_week_one_take_as_retail) {
    auto w = s15_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);   // the app's CrimeTime
    wire_app_economics_table(*w);   // and its Economics
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    const auto rackets = [&](int g) {
        int n = 0;
        for (const goc::core::Cell& c : w->grid()->cells())
            if (c.racket_gang == g && c.master_col == 0xFFFF && c.master_row == 0xFFFF) ++n;
        return n;
    };
    int guard = 0;
    while (w->week() < 1 && ++guard < 200000) w->advance(0.25);
    const int g1 = rackets(1), g2 = rackets(2);
    while (w->week() < 2 && ++guard < 400000) w->advance(0.25);
    std::printf("  week 1 rackets gained: g1 %d, g2 %d\n", rackets(1) - g1, rackets(2) - g2);
    EXPECT(rackets(1) - g1 >= 40);
    EXPECT(rackets(2) - g2 >= 40);
}

// Retail, Scene1 counters 1-3 (C5; C4 the same at counters 1-2): g1 extorts at counter
// 1 through 22 MakeMeStrong > 14 Expand > 15 (g3's 64 blocks clear 1.2x its 27; 4 of 10
// kept), g2 through its GainMoneys (20 planted, 6 kept), and g3, idle at counters 1-2,
// again at counter 3 (Expand/12, 7 of 10 kept) once g2's 86 blocks clear 1.2x its 65.
// The recode's rivals stopped after the opening: g3 none in weeks 1-4.
// One stream (the user's ruling of 2026-11-24: the pin plays several RNG streams, as Q1's
// gates do, and each check must hold on most of them, values unchanged). Stream k burns
// 11 * k draws after the set-up; stream 0 is the old one-game pin.
struct S15Checks {
    bool ran = false;
    std::array<bool, 3> ok{};
};
S15Checks s15_extort_stream(int burn) {
    S15Checks out;
    auto w = s15_scene1();
    if (!w) return out;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);   // the app's CrimeTime
    wire_app_economics_table(*w);   // and its Economics
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    w->advance(0.0);
    if (burn != 0) w->debug_burn_rng(burn);
    std::printf("  stream burn %d\n", burn);
    std::array<std::array<int, 4>, 4> held{};   // [week][gang], at the week's first tick
    std::uint32_t last = w->week();
    held[0] = s15_extort_held(*w);
    int guard = 0;
    while (w->week() < 4 && ++guard < 200000) {
        w->advance(0.25);
        if (w->week() == last) continue;
        last = w->week();
        if (last < 4) held[last] = s15_extort_held(*w);
        for (std::size_t g = 1; g <= 3; ++g) {
            std::string s;
            if (w->debug_strategy(g).root) s15_tree(*w->debug_strategy(g).root, s);
            std::printf("  wk %u g%zu blocks %d extort held %d tree %s\n", last, g,
                        w->grid()->claimed_blocks(static_cast<int>(g)),
                        last < 4 ? held[last][g] : -1, s.c_str());
        }
    }
    out.ran = true;
    out.ok[0] = held[1][1] > 0;                        // g1, counter 1
    out.ok[1] = held[1][2] > 0;                        // g2, counter 1
    out.ok[2] = held[2][3] + held[3][3] > 0;           // g3 again by counter 3
    return out;
}

// 9 streams by default (GOC_S15_STREAMS=<n> overrides); each check holds on more than half.
GOC_TEST(s15_rivals_extort_after_the_opening_as_retail) {
    int n = 9;
    {
        char buf[16] = {};
        std::size_t len = 0;
#if defined(_MSC_VER)
        if (getenv_s(&len, buf, sizeof(buf), "GOC_S15_STREAMS") == 0 && len != 0)
            n = std::max(1, std::atoi(buf));
#else
        (void)len;
        (void)buf;
        if (const char* v = std::getenv("GOC_S15_STREAMS")) n = std::max(1, std::atoi(v));
#endif
    }
    static const char* kNames[3] = {"g1 extorts at counter 1", "g2 extorts at counter 1",
                                    "g3 extorts again by counter 3"};
    std::array<int, 3> pass{};
    int ran = 0;
    for (int k = 0; k < n; ++k) {
        const S15Checks r = s15_extort_stream(11 * k);
        if (!r.ran) {
            std::printf("  (skipped: no install)\n");
            return;
        }
        ++ran;
        for (int i = 0; i < 3; ++i)
            if (r.ok[static_cast<std::size_t>(i)]) ++pass[static_cast<std::size_t>(i)];
    }
    for (int i = 0; i < 3; ++i) {
        std::printf("  check %-32s %d / %d streams\n", kNames[i],
                    pass[static_cast<std::size_t>(i)], ran);
        EXPECT(pass[static_cast<std::size_t>(i)] * 2 > ran);
    }
}
