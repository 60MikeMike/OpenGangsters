// (wave 45): NEW-HQ - task 41 moves a compromised HQ / hideaway (0x4B5DA0) and
// task 43 New HQ (0x4B6320) with its site lists 0x692710 / 0x692ED0.
//
// 0x4B5DA0 (task 41 Assets 0x4B3C50 L142): the HQ cell (gang +0x2D0, GetType 2) is compromised
// when vt+0x88 & 0x20, vt+0xC8 != 0, or a rival's vt+0x90 holds and rand(0x129) % 20 == 0;
// then the first premises of kind 10 on the gang's +0x1FC list with neither and no rival
// knowing the HQ CELL takes the HQ (0x6DBC70), else child 43. The hideaway (+0x2D6) the same
// (rand(0x12A), 0x6DBC40; its walk reads the HQ cell's vt+0x90 too; it plants 43, not 44).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/gang_strategy.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CellPremises;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::GangDef;
using goc::core::GangTask;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool e1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool e1_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

std::size_t e1_first_ai_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human) return g;
    return SIZE_MAX;
}

CityGrid& e1_grid(World& w) { return *const_cast<CityGrid*>(w.grid()); }
GangDef& e1_gang(World& w, std::size_t g) {
    return const_cast<std::vector<GangDef>&>(w.gangs())[g];
}

const Cell* e1_master(const CityGrid& grid, const Cell& c) {
    if (c.master_col == 0xFFFF && c.master_row == 0xFFFF) return &c;
    return grid.at(c.master_col, c.master_row);
}

// A task of `type` anywhere in the tree under `t`.
const GangTask* e1_find(const GangTask& t, std::uint8_t type) {
    if (t.type == type) return &t;
    for (const auto& c : t.children)
        if (const GangTask* f = e1_find(*c, type)) return f;
    return nullptr;
}

// Task 41's 43 child, or a task-43 order this week.
bool e1_task43_ran(const World& w, std::size_t g) {
    const auto& s = w.debug_strategy(g);
    if (s.root) {
        const GangTask* t41 = e1_find(*s.root, 41);
        if (t41 && t41->has_descendant(43)) return true;
    }
    for (const auto& n : w.debug_ai_week_plants(g))
        if (n.task == 43) return true;
    return false;
}

// No rival knows `c` (the 1-in-20 roll then never draws).
void e1_hide_from_rivals(Cell& c, std::size_t g) {
    c.known_mask = static_cast<std::uint8_t>(c.known_mask & (1u << g));
}

// A kind-10 premises the gang owns, operational, on a type-3 master far from the HQ (a front
// premises reads GetType 2; it is on the +0x1FC list).
Cell* e1_make_office(World& w, std::size_t g, int skip_block_x) {
    CityGrid& grid = e1_grid(w);
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 3 || c.premises || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
            continue;
        if (c.fine_col / 5 == skip_block_x) continue;
        CellPremises p;
        p.ill_type = 10;
        p.status = 0;
        p.owner_gang = static_cast<std::int8_t>(g);
        c.premises = p;
        c.order_flags = static_cast<std::uint16_t>(c.order_flags & ~0x20u);
        return &c;
    }
    return nullptr;
}

}  // namespace

// Section 15's second tile record is the hideaway (gang +0x2D6; part A #5:
// Scene1 g0 (87,37)); each stock HQ is a type-2 premises at a block centre.
GOC_TEST(e1hq_scene1_hideaway_records_load) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(e1_load(w, "Scene1"));
    if (!w.grid()) return;
    EXPECT_EQ(w.gangs()[0].hideaway_col, 87);
    EXPECT_EQ(w.gangs()[0].hideaway_row, 37);
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        const GangDef& gd = w.gangs()[g];
        const Cell* hq = w.grid()->at(static_cast<std::uint32_t>(gd.hq_col),
                                      static_cast<std::uint32_t>(gd.hq_row));
        const Cell* hd = w.grid()->at(static_cast<std::uint32_t>(gd.hideaway_col),
                                      static_cast<std::uint32_t>(gd.hideaway_row));
        std::printf("  g%zu HQ (%d,%d) type %d kind %d runner %d known 0x%x | hideaway (%d,%d) "
                    "type %d\n", g, gd.hq_col, gd.hq_row, hq ? hq->type : -1,
                    hq ? hq->kind_code : -1, hq ? hq->runner_gang : -9,
                    hq ? hq->known_mask : 0, gd.hideaway_col, gd.hideaway_row,
                    hd ? hd->type : -1);
        EXPECT(hq && hq->type == 2 && hq->premises.has_value());
        EXPECT_EQ(gd.hq_col % 5, 2);
        EXPECT_EQ(gd.hq_row % 5, 2);
    }
}

// 0x692710 / 0x692ED0: the lists are exactly retail's walks, in retail's order.
GOC_TEST(e1hq_new_hq_sites_follow_retails_walks) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(e1_load(w, "Scene1"));
    if (!w.grid()) return;
    const CityGrid& grid = *w.grid();
    const int bw = static_cast<int>(grid.width()), bh = static_cast<int>(grid.height());
    for (std::size_t g = 0; g < 4 && g < w.gangs().size(); ++g) {
        if (!w.gangs()[g].active) continue;
        std::vector<std::pair<int, int>> pts{{w.gangs()[g].hq_col, w.gangs()[g].hq_row}};
        for (const Cell& c : grid.cells())
            if (c.premises && c.premises->owner_gang == static_cast<int>(g) &&
                c.premises->ill_type == 10 && c.master_col == 0xFFFF)
                pts.emplace_back(c.fine_col, c.fine_row);
        const auto near = [&](int bx, int by) {
            for (const auto& [x, y] : pts)
                if (std::abs(x / 5 - bx) < 8 || std::abs(y / 5 - by) < 8) return true;
            return false;
        };
        // Sweep 0: by outer, bx inner; the centre GetType 2 and run by the gang.
        std::vector<std::uint32_t> want0;
        for (int by = 0; by < bh; ++by)
            for (int bx = 0; bx < bw; ++bx) {
                if (!near(bx, by)) continue;
                const Cell* c = grid.at(static_cast<std::uint32_t>(bx * 5 + 2),
                                        static_cast<std::uint32_t>(by * 5 + 2));
                const Cell* m = c ? e1_master(grid, *c) : nullptr;
                if (!m) continue;
                const int type = m->premises && (m->type == 3 || m->type == 9) ? 2 : m->type;
                // vt+0x58: a stock HQ's occupier (the command) is the premises' owner.
                const bool runs = m->runner_gang == static_cast<int>(g) ||
                                  (m->premises && m->premises->owner_gang == static_cast<int>(g));
                if (type == 2 && m->kind_code >= 1 && m->kind_code <= 10 && runs)
                    want0.push_back((static_cast<std::uint32_t>(by) << 16) |
                                    static_cast<std::uint32_t>(bx));
            }
        const auto got0 = w.debug_new_hq_sites(g, 0);
        EXPECT(got0 == want0);
        const std::uint32_t hq_block = (static_cast<std::uint32_t>(w.gangs()[g].hq_row / 5) << 16) |
                                       static_cast<std::uint32_t>(w.gangs()[g].hq_col / 5);
        EXPECT(std::find(got0.begin(), got0.end(), hq_block) != got0.end());
        // Sweep 1: turf blocks bx outer, by inner; dx outer, dy inner; seen once.
        std::vector<std::uint32_t> want1;
        std::vector<std::uint8_t> seen(static_cast<std::size_t>(bw) * bh, 0);
        for (int bx = 0; bx < bw; ++bx)
            for (int by = 0; by < bh; ++by) {
                const auto* cl = grid.block_claims(static_cast<std::uint32_t>(bx),
                                                   static_cast<std::uint32_t>(by));
                if (!cl || (*cl)[g] == 0) continue;
                for (int dx = -2; dx <= 2; ++dx)
                    for (int dy = -2; dy <= 2; ++dy) {
                        const int nx = bx + dx, ny = by + dy;
                        if (nx <= 0 || nx >= bw || ny <= 0 || ny >= bh) continue;
                        if (seen[static_cast<std::size_t>(ny) * bw + nx]) continue;
                        seen[static_cast<std::size_t>(ny) * bw + nx] = 1;
                        if (!near(nx, ny)) continue;
                        const Cell* c = grid.at(static_cast<std::uint32_t>(nx * 5 + 2),
                                                static_cast<std::uint32_t>(ny * 5 + 2));
                        const Cell* m = c ? e1_master(grid, *c) : nullptr;
                        if (m && m->type == 1 && m->vacant)
                            want1.push_back((static_cast<std::uint32_t>(ny) << 16) |
                                            static_cast<std::uint32_t>(nx));
                    }
            }
        const auto got1 = w.debug_new_hq_sites(g, 1);
        EXPECT(got1 == want1);
        std::printf("  g%zu sweep 0: %zu sites, sweep 1: %zu sites\n", g, got0.size(),
                    got1.size());
    }
}

// 0x6DBC70: the HQ +0x2D0 moves; the command and every man on the lists stand on it (setPos
// 0x5D1E50 skips a man in custody) and take its low bytes as home; the hideaway stays.
// 0x6DBC40 moves the hideaway alone.
GOC_TEST(e1hq_hq_move_rehomes_the_roster) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(e1_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t g = e1_first_ai_gang(w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    const int gi = static_cast<int>(g);
    Cell* office = e1_make_office(w, g, w.gangs()[g].hq_col / 5);
    EXPECT(office != nullptr);
    if (!office) return;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t jailed = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == gi &&
            all[i].raw_tag == 29 && all[i].on_map()) {
            jailed = i;
            break;
        }
    EXPECT(jailed != SIZE_MAX);
    if (jailed == SIZE_MAX) return;
    all[jailed].custody = true;
    const std::uint16_t jc = all[jailed].fine_col, jr = all[jailed].fine_row;
    const int hide_c = w.gangs()[g].hideaway_col, hide_r = w.gangs()[g].hideaway_row;
    EXPECT(w.debug_move_hq(g, office->fine_col, office->fine_row, false));
    EXPECT_EQ(w.gangs()[g].hq_col, static_cast<int>(office->fine_col));
    EXPECT_EQ(w.gangs()[g].hq_row, static_cast<int>(office->fine_row));
    EXPECT_EQ(w.gangs()[g].hideaway_col, hide_c);
    EXPECT_EQ(w.gangs()[g].hideaway_row, hide_r);
    int moved = 0, stray = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi) continue;
        if (e.raw_tag < 26 || e.raw_tag > 31 || e.raw_tag == 30) continue;
        if (e.source_section == 15 && e.raw_tag == 28) continue;
        // The command (the designated boss) is setPos'd by his own vt+4, with no home write.
        const bool boss = i + 1 == w.designated_boss_index1(g);
        if (boss) {
            if (e.on_map()) EXPECT_EQ(e.fine_col, office->fine_col);
            continue;
        }
        EXPECT_EQ(static_cast<int>(e.home_col), (office->fine_col & 0xFF));
        EXPECT_EQ(static_cast<int>(e.home_row), (office->fine_row & 0xFF));
        if (!e.on_map()) continue;
        if (e.fine_col == office->fine_col && e.fine_row == office->fine_row) ++moved;
        else ++stray;
    }
    std::printf("  g%zu: %d men on the new HQ, %d elsewhere\n", g, moved, stray);
    EXPECT(moved > 0);
    EXPECT_EQ(stray, 0);
    EXPECT_EQ(all[jailed].fine_col, jc);
    EXPECT_EQ(all[jailed].fine_row, jr);
    // 0x6DBC40.
    const int hq_c = w.gangs()[g].hq_col;
    EXPECT(w.debug_move_hq(g, 87, 38, true));
    EXPECT_EQ(w.gangs()[g].hideaway_col, 87);
    EXPECT_EQ(w.gangs()[g].hideaway_row, 38);
    EXPECT_EQ(w.gangs()[g].hq_col, hq_c);
}

// A raided HQ (vt+0x88 & 0x20) with no Office to move into: task 41 plants task 43, whose
// handler plants (task 6's orders, kind 10) or asks GainMoney / Expand. With no compromise
// and no rival knowing the HQ, no 43.
GOC_TEST(e1hq_raided_hq_plants_new_hq) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int raided = 0; raided < 2; ++raided) {
        World w;
        EXPECT(e1_load(w, "Scene1"));
        if (!w.grid()) return;
        const std::size_t g = e1_first_ai_gang(w);
        if (g == SIZE_MAX) return;
        const GangDef& gd = w.gangs()[g];
        Cell* hq = e1_grid(w).at_mutable(static_cast<std::uint32_t>(gd.hq_col),
                                         static_cast<std::uint32_t>(gd.hq_row));
        EXPECT(hq != nullptr);
        if (!hq) return;
        e1_hide_from_rivals(*hq, g);
        if (raided) hq->order_flags = static_cast<std::uint16_t>(hq->order_flags | 0x20);
        else hq->order_flags = static_cast<std::uint16_t>(hq->order_flags & ~0x20u);
        w.debug_set_gang_cash(g, 200000);
        w.debug_set_gang_budget(g, 200000);
        w.debug_run_gang_ai();
        int plants = 0;
        for (const auto& n : w.debug_ai_week_plants(g))
            if (n.task == 43) {
                ++plants;
                std::printf("  task 43 order kind %d at (%u,%u) mode %u bkind %u\n",
                            static_cast<int>(n.order.kind), n.order.dest_col,
                            n.order.dest_row, n.order.setup_mode, n.order.bkind);
                EXPECT(n.order.kind == OrderKind::BuyPremises ||
                       n.order.kind == OrderKind::SetUpBusiness);
                if (n.order.kind == OrderKind::SetUpBusiness && n.order.setup_mode == 2)
                    EXPECT_EQ(static_cast<int>(n.order.bkind), 10);
            }
        const bool ran = e1_task43_ran(w, g);
        std::printf("  g%zu raided %d: task 43 %s, %d orders; HQ (%d,%d)\n", g, raided,
                    ran ? "ran" : "no", plants, w.gangs()[g].hq_col, w.gangs()[g].hq_row);
        EXPECT_EQ(ran, raided != 0);
    }
}

// An uncompromised Office on the list takes the HQ, and no 43; a rival who knows the HQ CELL
// blocks every premises (0x4B5DA0 reads the HQ's vt+0x90 in the walk), so 43 instead.
GOC_TEST(e1hq_raided_hq_moves_into_an_owned_office) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int known = 0; known < 2; ++known) {
        World w;
        EXPECT(e1_load(w, "Scene1"));
        if (!w.grid()) return;
        const std::size_t g = e1_first_ai_gang(w);
        if (g == SIZE_MAX) return;
        const int hq_c = w.gangs()[g].hq_col, hq_r = w.gangs()[g].hq_row;
        Cell* hq = e1_grid(w).at_mutable(static_cast<std::uint32_t>(hq_c),
                                         static_cast<std::uint32_t>(hq_r));
        if (!hq) return;
        Cell* office = e1_make_office(w, g, hq_c / 5);
        EXPECT(office != nullptr);
        if (!office) return;
        e1_hide_from_rivals(*hq, g);
        if (known) hq->known_mask = static_cast<std::uint8_t>(hq->known_mask | (1u << ((g + 1) & 3)));
        hq->order_flags = static_cast<std::uint16_t>(hq->order_flags | 0x20);
        w.debug_set_gang_cash(g, 200000);
        w.debug_set_gang_budget(g, 200000);
        w.debug_run_gang_ai();
        const bool moved = w.gangs()[g].hq_col == office->fine_col &&
                           w.gangs()[g].hq_row == office->fine_row;
        std::printf("  g%zu rival knows HQ %d: HQ (%d,%d) -> (%d,%d), task 43 %d\n", g, known,
                    hq_c, hq_r, w.gangs()[g].hq_col, w.gangs()[g].hq_row,
                    e1_task43_ran(w, g) ? 1 : 0);
        EXPECT_EQ(moved, known == 0);
        EXPECT_EQ(e1_task43_ran(w, g), known != 0);
    }
}

// The hideaway arm: a raided type-2 hideaway apart from the HQ plants task 43 (not 44) when no
// Office can take it; with an uncompromised Office and nobody knowing the HQ it moves there (the
// first kind-10 premises in list order: the stock HQ, itself an Office, qualifies too).
GOC_TEST(e1hq_raided_hideaway_moves_or_plants_new_hq) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int with_office = 0; with_office < 2; ++with_office) {
        World w;
        EXPECT(e1_load(w, "Scene1"));
        if (!w.grid()) return;
        const std::size_t g = e1_first_ai_gang(w);
        if (g == SIZE_MAX) return;
        GangDef& gd = e1_gang(w, g);
        Cell* hq = e1_grid(w).at_mutable(static_cast<std::uint32_t>(gd.hq_col),
                                         static_cast<std::uint32_t>(gd.hq_row));
        if (!hq) return;
        e1_hide_from_rivals(*hq, g);
        hq->order_flags = static_cast<std::uint16_t>(hq->order_flags & ~0x20u);
        // The stock HQ is itself an uncompromised Office on +0x1FC (it would take the
        // hideaway): with no office, make it another kind.
        if (!with_office && hq->premises) hq->premises->ill_type = 3;
        // The hideaway: a raided premises of another kind (not an Office), owned.
        Cell* hide = e1_make_office(w, g, gd.hq_col / 5);
        EXPECT(hide != nullptr);
        if (!hide) return;
        hide->premises->ill_type = 3;
        hide->order_flags = static_cast<std::uint16_t>(hide->order_flags | 0x20);
        gd.hideaway_col = hide->fine_col;
        gd.hideaway_row = hide->fine_row;
        Cell* office = with_office ? e1_make_office(w, g, gd.hq_col / 5) : nullptr;
        if (with_office) EXPECT(office != nullptr);
        const int hq_c = gd.hq_col, hq_r = gd.hq_row;
        w.debug_set_gang_cash(g, 200000);
        w.debug_set_gang_budget(g, 200000);
        w.debug_run_gang_ai();
        const GangDef& after = w.gangs()[g];
        std::printf("  g%zu office %d: hideaway (%d,%d), HQ (%d,%d), task 43 %d\n", g,
                    with_office, after.hideaway_col, after.hideaway_row, after.hq_col,
                    after.hq_row, e1_task43_ran(w, g) ? 1 : 0);
        EXPECT_EQ(after.hq_col, hq_c);
        EXPECT_EQ(after.hq_row, hq_r);
        if (with_office && office) {
            // The first kind-10 premises in store order: the new office or the stock HQ.
            const Cell* first = nullptr;
            for (const Cell& c : w.grid()->cells())
                if (c.premises && c.premises->owner_gang == static_cast<int>(g) &&
                    c.premises->ill_type == 10 && c.master_col == 0xFFFF) {
                    first = &c;
                    break;
                }
            EXPECT(first != nullptr);
            if (first) {
                EXPECT_EQ(after.hideaway_col, static_cast<int>(first->fine_col));
                EXPECT_EQ(after.hideaway_row, static_cast<int>(first->fine_row));
            }
            EXPECT(!e1_task43_ran(w, g));
        } else {
            EXPECT_EQ(after.hideaway_col, static_cast<int>(hide->fine_col));
            EXPECT(e1_task43_ran(w, g));
        }
        const auto& s = w.debug_strategy(g);
        EXPECT(!s.root || !s.root->has_descendant(44));
    }
}

// GOCS v103: the HQ and the hideaway ride the save.
GOC_TEST(e1hq_save_keeps_the_hq_and_hideaway) {
    if (!e1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(e1_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t g = e1_first_ai_gang(w);
    if (g == SIZE_MAX) return;
    Cell* office = e1_make_office(w, g, w.gangs()[g].hq_col / 5);
    if (!office) return;
    EXPECT(w.debug_move_hq(g, office->fine_col, office->fine_row, false));
    EXPECT(w.debug_move_hq(g, 61, 12, true));
    const std::string tmp = goctest::temp_fixture("goc_lane_e1_v103");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    World w2;
    EXPECT(e1_load(w2, "Scene1"));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT_EQ(w2.gangs()[g].hq_col, static_cast<int>(office->fine_col));
    EXPECT_EQ(w2.gangs()[g].hq_row, static_cast<int>(office->fine_row));
    EXPECT_EQ(w2.gangs()[g].hideaway_col, 61);
    EXPECT_EQ(w2.gangs()[g].hideaway_row, 12);
    std::error_code ec;
    fs::remove(tmp, ec);
}
