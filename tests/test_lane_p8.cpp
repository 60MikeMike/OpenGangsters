// (wave 43 fix lane): RIDER-POOL. A gang man riding a car at the weekly turn is
// in the week's pool, as every other team member is.
//
// Retail's weekly turn 0x6D6DA0 walks the lieutenant lists +0xFC / +0x11C and the pool
// +0x13C with no test on the man: each lieutenant's vt+0x158 (0x48D8F0 on the 0x284
// Team, vtable 0x77E848) and 0x4D9720 move every man of his lists (+0x1A0, +0x1C0,
// +0x114) to the gang's pool +0x13C (the +0x1E0 parked list to +0x15C), and the turn's
// last loop deletes the +0x54 order of every man on +0x13C (vt+0 (1), +0x54 := 0).
// 0x6D4690's count of the free men (L222-L236) skips only +0x84 bit 0x40000 (the heat
// bit). A rider's goal-10 ride is not a state any of them reads. The recode's weekly
// recall skipped a man aboard ("Riders stay: the driving leg owns them", a July
// choice) and ai_field_units took only on-map men, so a hood riding at the rollover
// was on no list that week (s26_generated_gang_pool_is_its_lieutenant_and_hoods).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
using goc::data::Bytes;

namespace {

bool p8_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Heap-built in place: the World's systems keep pointers into its own members.
std::unique_ptr<World> p8_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

bool in_week_pool(const World& w, std::size_t g, std::size_t i) {
    const auto& f = w.debug_ai_week_free(g);
    const auto& q = w.debug_ai_week_quota(g);
    return std::find(f.begin(), f.end(), i) != f.end() ||
           std::find(q.begin(), q.end(), i) != q.end();
}

}  // namespace

// RIDER-POOL: a field man of g1, put aboard a car with an auto-issued walk (the AI's
// order that took him to the car), is in g1's next weekly pool and his order is gone
// (0x6D6DA0's last loop). Before, the recall left him his order and the pool skipped
// him while he rode.
GOC_TEST(p8_rider_is_in_the_weekly_pool) {
    if (!p8_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p8_scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    wire_app_chargen_table(*w);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    w->debug_run_gang_ai();
    const std::size_t g = 1;
    const auto free0 = w->debug_ai_week_free(g);
    EXPECT(!free0.empty());
    if (free0.empty()) return;
    const std::size_t man = free0.front();
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    Order go;
    go.kind = OrderKind::GoTo;
    go.flags = goc::core::kOrderAutoIssued;
    go.dest_col = static_cast<std::uint16_t>(all[man].fine_col + 20);
    go.dest_row = all[man].fine_row;
    w->orders().clear(man);   // the week's muster walk the first turn gave him
    w->orders().assign(man, go);
    {
        const auto* q0 = w->orders().queue(man);
        EXPECT(q0 && q0->has_current() && q0->current()->kind == OrderKind::GoTo &&
               q0->current()->dest_col == go.dest_col);
    }
    all[man].aboard = true;   // riding to it (goal 10 phase 2)
    EXPECT(!all[man].on_map());
    w->debug_run_gang_ai();
    const auto* q = w->orders().queue(man);
    const Order* cur = q && q->has_current() ? q->current() : nullptr;
    const bool old_order_kept = cur && cur->kind == OrderKind::GoTo && cur->dest_col == go.dest_col &&
                                cur->dest_row == go.dest_row;
    std::printf("  g%zu man #%zu aboard: in the week's pool %d, his auto walk kept %d\n", g, man,
                in_week_pool(*w, g, man) ? 1 : 0, old_order_kept ? 1 : 0);
    EXPECT(in_week_pool(*w, g, man));
    EXPECT(!old_order_kept);
}

// A new game's gang commands start with an empty +0x27C (0x6CAB20). The recode's lists
// (entity indices of the old store) survived World::load, and the new game's first AI
// turn released them onto its reserve city+0x124 (0x6D6070 L89-L107): r4_a1 / r4_a2 read
// a stale man on Scene1's reserve once RIDER-POOL left one listed at game X's end.
GOC_TEST(p8_a_new_game_starts_with_empty_recruit_lists) {
    if (!p8_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    EXPECT(static_cast<bool>(f));
    if (!f) return;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    EXPECT(w->load(secs));
    const std::size_t reserve0 = w->reserve_list().size();
    EXPECT(!w->reserve_list().empty());
    if (w->reserve_list().empty()) return;
    const std::uint32_t listed = w->reserve_list().back();
    w->debug_list_recruit_accepted(1, listed);   // game X: g1 talked a free man round
    EXPECT_EQ(w->recruit_list(1).size(), 1u);
    EXPECT(w->load(secs));                        // game Y: the same scene, the same World
    std::printf("  after the reload: g1's +0x27C holds %zu, the reserve %zu (fresh %zu)\n",
                w->recruit_list(1).size(), w->reserve_list().size(), reserve0);
    for (std::size_t g = 0; g < 4; ++g) EXPECT(w->recruit_list(g).empty());
    EXPECT_EQ(w->reserve_list().size(), reserve0);
}
