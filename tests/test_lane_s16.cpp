// (2026-11-13): the police chief that Officials 31 and Bribe 36 read (onward).
// Retail's figures are the capture: one idle Scene1 run.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;

std::optional<std::vector<goc::data::Section>> s16_sections() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<goc::core::World> s16_scene1() {
    auto secs = s16_sections();
    if (!secs) return std::nullopt;
    goc::core::World w;
    if (!w.load(*secs)) return std::nullopt;
    return w;
}

const goc::core::GangTask* s16_find(const goc::core::GangTask& t, std::uint8_t type) {
    if (t.type == type) return &t;
    for (const auto& c : t.children)
        if (const goc::core::GangTask* x = s16_find(*c, type)) return x;
    return nullptr;
}

void s16_tree(const goc::core::GangTask& t, std::string& s) {
    char b[48];
    std::snprintf(b, sizeof b, "%d/%u", static_cast<int>(t.type), t.serial);
    s += b;
    if (t.children.empty()) return;
    s += "[";
    for (const auto& c : t.children) {
        s16_tree(*c, s);
        s += " ";
    }
    s += "]";
}

// The lawyer's queued kind-41 order to the chief, or null.
const goc::core::Order* s16_chief_order(const goc::core::World& w, std::size_t g) {
    const std::uint32_t li1 = w.gangs()[g].attorney_index1;
    if (li1 == 0) return nullptr;
    const goc::core::OrderQueue* q = w.orders().queue(li1 - 1);
    if (!q) return nullptr;
    if (q->has_current() && q->current()->kind == goc::core::OrderKind::BribeOfficial)
        return q->current();
    for (const goc::core::Order& o : q->pending())
        if (o.kind == goc::core::OrderKind::BribeOfficial) return &o;
    return nullptr;
}

}  // namespace

// C7: Scene1 loads the chief's bytes with the police record (0x450F80 ->
// 0x44D4F0); 0x56D040's new-game roll does not run. Read live after the load: A 96 /
// 144 / 196 / 203, B 94 / 105 / 53 / 126, C = u8(250 + A - B) 252 / 33 / 137 / 71, and
// every gang's profile byte +0x4BA is 0 (the scenario read 0x4474A0 @0x447A0B).
GOC_TEST(s16_police_chief_holds_the_scenarios_bytes) {
    auto w = s16_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::core::PoliceChief& c = w->police_chief();
    std::printf("  A %u %u %u %u, B %u %u %u %u, C %u %u %u %u\n", c.a[0], c.a[1], c.a[2], c.a[3],
                c.b[0], c.b[1], c.b[2], c.b[3], c.c[0], c.c[1], c.c[2], c.c[3]);
    const std::array<int, 4> a{96, 144, 196, 203}, b{94, 105, 53, 126}, cc{252, 33, 137, 71},
        res{129, 147, 199, 166};
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT_EQ(static_cast<int>(c.a[g]), a[g]);
        EXPECT_EQ(static_cast<int>(c.b[g]), b[g]);
        EXPECT_EQ(static_cast<int>(c.c[g]), cc[g]);
        EXPECT_EQ(c.res(static_cast<int>(g)), res[g]);
        EXPECT_EQ(static_cast<int>(w->gangs()[g].profile[6]), 0);
    }
    EXPECT_EQ(static_cast<int>(c.bribed), 0);
}

// 0x4B10F0 / 0x4B3970 / 0x579820: v16 = A - B per gang; only g2 has three gangs
// below it (v17 = 3) and v9 = 143 - 64 = 79 > 0, so only g2 plants 38. 36 prices the
// chief at 10,000 + 10,000 * res / 255 = 17,803 (res 199) and, with the budget under it,
// plants GainMoney for that sum (C7's counter 1: GainMoney goal 17,098 at res 181).
GOC_TEST(s16_officials_gate_reads_the_chief_and_36_prices_him) {
    auto w = s16_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->advance(0.0);   // the opening plan
    for (std::size_t g = 1; g <= 3; ++g) w->debug_set_gang_budget(g, -545);
    w->debug_run_gang_ai();
    for (std::size_t g = 1; g <= 3; ++g) {
        std::string s;
        s16_tree(*w->debug_strategy(g).root, s);
        std::printf("  g%zu: %s\n", g, s.c_str());
        const goc::core::GangTask* off = s16_find(*w->debug_strategy(g).root, 31);
        const goc::core::GangTask* chief = off ? s16_find(*off, 38) : nullptr;
        EXPECT_EQ(chief != nullptr, g == 2);
    }
    const goc::core::GangTask* off = s16_find(*w->debug_strategy(2).root, 31);
    const goc::core::GangTask* bribe = off ? s16_find(*off, 36) : nullptr;
    EXPECT(bribe != nullptr);
    if (!bribe) return;
    EXPECT_EQ(bribe->children.size(), 1u);
    if (bribe->children.empty()) return;
    EXPECT_EQ(static_cast<int>(bribe->children.front()->type), 1);
    EXPECT_EQ(bribe->children.front()->p8, 17803);
}

// 0x4B3970 -> 0x760A70 / 0x75F940 (C7, counter 0): with the budget over the price, 36
// takes it from the budget (27,643 -> 9,840) and puts a kind-41 order on the lawyer's
// list. He walks to the chief's post (96,52) and, res 199 <= his 186 + 48, the chief
// accepts: A[2] 196 -> 156, B[2] 53 -> 58, the price re-read at the new res (16,941)
// leaves the cash, and +0x24 bit 18 is set.
GOC_TEST(s16_lawyer_bribes_the_chief_as_retail) {
    auto w = s16_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    w->advance(0.0);
    const std::size_t g = 2;
    const std::uint32_t li1 = w->gangs()[g].attorney_index1;
    EXPECT(li1 != 0);
    if (li1 == 0) return;
    std::printf("  g2's lawyer +0x80 %u\n", w->entities().all()[li1 - 1].intelligence);
    if (!s16_chief_order(*w, g)) {   // the opening's own budget did not reach the price
        w->debug_set_gang_budget(g, 27643);
        w->debug_run_gang_ai();
        EXPECT_EQ(w->gangs()[g].ledger.ai_budget, 27643 - 17803);
    }
    const goc::core::Order* o = s16_chief_order(*w, g);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT_EQ(static_cast<int>(o->dest_col), 96);
    EXPECT_EQ(static_cast<int>(o->dest_row), 52);
    const long long cash0 = w->gangs()[g].cash;
    int guard = 0;
    while (w->police_chief().a[g] == 196 && w->week() == 0 && ++guard < 100000) w->advance(0.25);
    const goc::core::PoliceChief& c = w->police_chief();
    std::printf("  after %d steps: A %u B %u, cash %lld -> %lld\n", guard, c.a[g], c.b[g], cash0,
                static_cast<long long>(w->gangs()[g].cash));
    EXPECT_EQ(static_cast<int>(c.a[g]), 156);
    EXPECT_EQ(static_cast<int>(c.b[g]), 58);
    EXPECT_EQ(static_cast<int>(c.bribed), 1 << 2);
    EXPECT(cash0 - w->gangs()[g].cash >= 16941);
    EXPECT(s16_chief_order(*w, g) == nullptr);
}

// 0x75F940's refusal arm (read, not seen in C7's run): res > the lawyer's +0x80 + 48
// raises A[g] by 16 and takes no money.
GOC_TEST(s16_chief_refuses_a_dull_lawyer) {
    auto w = s16_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_crime_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    const std::size_t g = 2;
    const std::uint32_t li1 = w->gangs()[g].attorney_index1;
    EXPECT(li1 != 0);
    if (li1 == 0) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[li1 - 1].intelligence = 100;   // 199 > 100 + 48
    w->advance(0.0);
    if (!s16_chief_order(*w, g)) {
        w->debug_set_gang_budget(g, 27643);
        w->debug_run_gang_ai();
    }
    EXPECT(s16_chief_order(*w, g) != nullptr);
    const long long cash0 = w->gangs()[g].cash;
    int guard = 0;
    while (w->police_chief().a[g] == 196 && w->week() == 0 && ++guard < 100000) w->advance(0.25);
    EXPECT_EQ(static_cast<int>(w->police_chief().a[g]), 212);
    EXPECT_EQ(static_cast<int>(w->police_chief().b[g]), 53);
    EXPECT_EQ(static_cast<int>(w->police_chief().bribed), 0);
    std::printf("  refused: A %u, cash %lld -> %lld\n", w->police_chief().a[g], cash0,
                static_cast<long long>(w->gangs()[g].cash));
}

// 0x4C32F0 @0x4C33B2: at each rollover the mayor's weekly pulls the chief's A a
// tenth of the way to the mayor's own A, by integer division. With the mayor's 170 /
// 255 / 239 / 255, counter 1 opens on 103 / 155 / - / 208 (g2's was bribed first).
GOC_TEST(s16_mayor_pulls_the_chief_a_tenth_a_week) {
    auto w = s16_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_ticks_per_week(400);
    w->set_opponents_ai(0);
    w->mayor_sentiment().hostility = {170, 255, 239, 255};
    const std::array<std::uint8_t, 4> a0 = w->police_chief().a;
    int guard = 0;
    while (w->week() < 1 && ++guard < 20000) w->advance(0.25);
    const goc::core::PoliceChief& c = w->police_chief();
    std::printf("  A into week 1: %u %u %u %u\n", c.a[0], c.a[1], c.a[2], c.a[3]);
    EXPECT_EQ(static_cast<int>(c.a[0]), 103);
    EXPECT_EQ(static_cast<int>(c.a[1]), 155);
    EXPECT_EQ(static_cast<int>(c.a[3]), 208);
    // g2: 196 -> 200 unbribed, or 156 -> 164 if its lawyer reached him in the week.
    EXPECT(c.a[2] == 200 || c.a[2] == 164);
    EXPECT_EQ(static_cast<int>(c.b[0]), 94);   // B moves only on a bribe
    (void)a0;
}

// GOCS v63: the chief's bytes and bribed bits survive a save; a v62 file seeds them
// from the scenario.
GOC_TEST(s16_savestate_v63_police_chief_ladder) {
    auto secs = s16_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    w.police_chief().a = {11, 22, 33, 44};
    w.police_chief().b = {55, 66, 77, 88};
    w.police_chief().c = {1, 2, 3, 4};
    w.police_chief().bribed = 0x4;
    const std::string tmp = goctest::temp_fixture("goc_s16_v63_chief");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    {
        goc::core::World w2;
        EXPECT(w2.load(*secs));
        EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
        EXPECT(w2.police_chief().a == w.police_chief().a);
        EXPECT(w2.police_chief().b == w.police_chief().b);
        EXPECT(w2.police_chief().c == w.police_chief().c);
        EXPECT_EQ(static_cast<int>(w2.police_chief().bribed), 4);
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(b, 62));
        std::ofstream o(tmp, std::ios::binary);
        o.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    {
        goc::core::World w3;
        EXPECT(w3.load(*secs));
        EXPECT(goc::core::load_world_state(w3, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(w3.police_chief().a[2]), 196);
        EXPECT_EQ(static_cast<int>(w3.police_chief().b[2]), 53);
        EXPECT_EQ(static_cast<int>(w3.police_chief().bribed), 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
