// (wave 41 fix): the specialist latches are per turn. The turn's root walk
// 0x677DE0 (thunk 0x4072CF, called by 0x6D4690 @0x6D47B8 on the strategy command+0x344)
// clears byte +0x49 (task 39 Recruit Lawyer, 0x676D60 L279-L283) and byte +0x4A (task 53
// Recruit Accountant, 0x6768D0) before the tree runs (@0x677DF1 / @0x677DF5), so a
// Recruiting batch the bind dropped is batched again the next week.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::OrderKind;

namespace {

bool p6_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> p6_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<goc::core::GangDef>& p6_gangs(goc::core::World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}

std::vector<Entity>& p6_people(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// The kind-15 Recruiting orders gang g holds at accountancy sites (type 3, kind 0 or
// 67: task 53's marks), in the crew meetings' lists and the men's queues.
int p6_accountancy_recruits(const goc::core::World& w, int g) {
    const auto at_site = [&](const goc::core::Order& o) {
        if (o.kind != OrderKind::Recruit || o.dest_col == 0xFFFF) return false;
        const goc::core::Cell* c = w.grid()->at(o.dest_col, o.dest_row);
        return c && c->type == 3 && (c->biz_kind == 0 || c->biz_kind == 67);
    };
    int n = 0;
    const auto& all = w.entities().all();
    for (const auto& mt : w.meetings().meetings())
        for (const auto& c : mt.captured)
            if (c.unit_index1 > 0 && c.unit_index1 <= all.size() &&
                all[c.unit_index1 - 1].gang == g && at_site(c.order))
                ++n;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang != g) continue;
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (!q) continue;
        if (q->current() && at_site(*q->current())) ++n;
        for (const auto& o : q->pending())
            if (at_site(o)) ++n;
    }
    return n;
}

}  // namespace

// A turn starts with both latches clear: with no FBI watch and the race closed neither
// task 39 nor task 53 runs, so whatever the latches held before the turn is gone after it.
// Red at int/41 929350e8: the latches were cleared only by SetRoot (succession).
GOC_TEST(p6_turn_clears_the_specialist_latches) {
    if (!p6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p6_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    for (std::size_t k = 0; k < 4; ++k) w->justice().fbi().pressure[k] = 0;
    EXPECT_EQ(static_cast<int>(w->politics().race_phase), 0);
    std::vector<std::size_t> ai;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (!w->gangs()[g].human && w->gangs()[g].active) {
            ai.push_back(g);
            p6_gangs(*w)[g].ai_recruit_latch = 3;
        }
    EXPECT(!ai.empty());
    w->debug_run_gang_ai();
    for (std::size_t g : ai) {
        std::printf("  g%zu latch after the turn %u\n", g,
                    static_cast<unsigned>(w->gangs()[g].ai_recruit_latch));
        EXPECT_EQ(static_cast<int>(w->gangs()[g].ai_recruit_latch), 0);
    }
}

// Task 53 with no accountant to hire: the first turn batches the Recruiting orders at the
// accountancy sites; take them away (the bind dropping them, 0x6D4690 L714-L768) and the
// next turn batches them again. Red at int/41 929350e8: the latch held, nothing re-batched.
GOC_TEST(p6_dropped_specialist_batch_is_made_again_next_turn) {
    if (!p6_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p6_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t g = SIZE_MAX;
    for (std::size_t k = 0; k < w->gangs().size() && k < 4; ++k)
        if (!w->gangs()[k].human && w->gangs()[k].active) { g = k; break; }
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    auto& gd = p6_gangs(*w)[g];
    auto& all = p6_people(*w);
    // No accountant and none to hire (sweep14_task53's set-up): task 53 batches.
    gd.accountant_index1 = 0;
    for (Entity& e : all)
        if (e.gang == static_cast<int>(g) && e.raw_tag == 26) e.gang = -1;
    for (Entity& e : all)
        if (e.raw_tag == 26 && e.gang < 0) e.raw_tag = 12;
    gd.ai_recruit_latch = 0;
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    for (std::size_t k = 0; k < 4; ++k) w->justice().fbi().pressure[k] = 0;
    w->justice().fbi().pressure[g] = 40;
    w->debug_run_gang_ai();
    const int first = p6_accountancy_recruits(*w, static_cast<int>(g));
    // The bind drops them: every order of the gang's men goes.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].gang == static_cast<int>(g)) w->orders().clear(i);
    const int dropped = p6_accountancy_recruits(*w, static_cast<int>(g));
    w->debug_run_gang_ai();
    const int second = p6_accountancy_recruits(*w, static_cast<int>(g));
    std::printf("  g%zu accountancy recruits: first turn %d, after the drop %d, next turn %d, "
                "latch %u\n",
                g, first, dropped, second, static_cast<unsigned>(gd.ai_recruit_latch));
    EXPECT(first >= 1);
    EXPECT(second > dropped);
    EXPECT_EQ(static_cast<int>(gd.ai_recruit_latch & 2), 2);
}
