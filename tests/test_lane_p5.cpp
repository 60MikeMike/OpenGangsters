// (wave 41 fix): the director's yield on an order stops the dropped
// errand's step where the civilian stands (0x407FD1 = 0x5631B0 empties the goal
// stack; the step is the walk goal's own, 0x5D2740 L605-L610).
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
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderQueue;

namespace {

bool p5_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> p5_world(const std::string& scene) {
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

// A tag-16 civilian on an errand walk (no order) on a street cell, in the half
// of his step that leaves the cell: his leg's target is the next cell.
std::size_t outbound_walker(goc::core::World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 16 || !e.on_map()) continue;
        if (!w.movement().goto_active(i)) continue;
        const Cell* c = w.grid()->at(e.fine_col, e.fine_row);
        if (!c || c->type != 0) continue;
        const OrderQueue* q = w.orders().queue(i);
        if (!q || q->has_current()) continue;
        int dx = 0, dy = 0;
        if (!w.movement().walk_dir(i, dx, dy) || (dx == 0 && dy == 0)) continue;
        // Past the centre, a good way short of the edge (the yield takes a few ticks).
        const bool out_x = dx == 0 || (dx > 0 ? e.sub_x > 60 && e.sub_x < 80
                                              : e.sub_x < 36 && e.sub_x > 16);
        const bool out_y = dy == 0 || (dy > 0 ? e.sub_y > 60 && e.sub_y < 80
                                              : e.sub_y < 36 && e.sub_y > 16);
        if (out_x && out_y) return i;
    }
    return SIZE_MAX;
}

}  // namespace

// Red at int/41 451801f2: cancel_goto left him in Walk mode and the wander arm
// of MovementSystem::tick walked him on to the next cell's centre.
GOC_TEST(p5_yielded_errand_walker_stands_where_he_is) {
    if (!p5_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = p5_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t civ = SIZE_MAX;
    for (int t = 0; t < 40 && civ == SIZE_MAX; ++t) {
        w->debug_run_ticks(t == 0 ? 1200 : 7);
        civ = outbound_walker(*w);
    }
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    const Entity before = w->entities().all()[civ];
    Order hold;
    hold.kind = OrderKind::Stand;
    hold.flags = goc::core::kOrderAutoIssued | goc::core::kOrderNoDistract;
    w->orders().assign(civ, hold);
    w->debug_run_ticks(4);   // the director's next tick yields (rev2_d5's rig)
    const Entity at = w->entities().all()[civ];
    w->debug_run_ticks(60);
    const Entity& e = w->entities().all()[civ];
    std::printf("  civ #%zu (%u,%u) sub (%d,%d) -> yield (%u,%u) sub (%d,%d) -> (%u,%u) sub (%d,%d)\n",
                civ, before.fine_col, before.fine_row, before.sub_x, before.sub_y, at.fine_col,
                at.fine_row, at.sub_x, at.sub_y, e.fine_col, e.fine_row, e.sub_x, e.sub_y);
    EXPECT(!w->movement().goto_active(civ));
    EXPECT_EQ(e.fine_col, at.fine_col);
    EXPECT_EQ(e.fine_row, at.fine_row);
    EXPECT_EQ(e.sub_x, at.sub_x);
    EXPECT_EQ(e.sub_y, at.sub_y);
    EXPECT_EQ(at.fine_col, before.fine_col);
    EXPECT_EQ(at.fine_row, before.fine_row);
}
