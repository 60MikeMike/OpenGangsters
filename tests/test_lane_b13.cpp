// (batch 3, 2026-11-05):  (the 0x6DEED0 per-rival
// intel block) and the later rows' pins.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::uint32_t pack(const Cell& c) {
    return (static_cast<std::uint32_t>(c.fine_row) << 16) | c.fine_col;
}

bool has(const std::vector<std::uint32_t>& v, std::uint32_t x) {
    for (std::uint32_t y : v)
        if (y == x) return true;
    return false;
}

}  // namespace

// --- 0x6DEED0 — the intel lists and the block bitmap -------
// Only interior (1..3, 1..3) cells KNOWN to me count: a rival-run type-3
// master -> the legal list, a rival-protected type-3 master -> the
// protection list, a master carrying a rival-owned premises -> the illegal
// list; each marks its block, and every marked block bleeds into its 3x3
// neighbourhood. A border cell (sub 0) is never walked, an unknown cell
// never counts, and the people list keeps only the rival persons whose
// identity I know.
GOC_TEST(sweep14_intel_lists_and_bleed) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    EXPECT(grid != nullptr);
    if (!grid) return;
    const int me = 0, r = 1;
    for (Cell& c : grid->cells_mutable()) {
        c.known_mask = static_cast<std::uint8_t>(c.known_mask & ~(1u << me));
        if (c.runner_gang == r) c.runner_gang = -1;
        if (c.racket_gang == r) c.racket_gang = -1;
        if (c.premises && c.premises->owner_gang == r) c.premises->owner_gang = -1;
    }
    // Three interior type-3 single-cell masters in three different blocks
    // away from the map edge.
    std::vector<Cell*> picks;
    std::vector<std::uint32_t> blocks;
    for (std::uint32_t by = 2; by + 2 < grid->height() && picks.size() < 3; ++by)
        for (std::uint32_t bx = 2; bx + 2 < grid->width() && picks.size() < 3; ++bx) {
            bool used = false;
            for (std::uint32_t b : blocks)
                if (b == (by << 16 | bx)) used = true;
            if (used) continue;
            Cell* c = nullptr;
            for (std::uint32_t k = 0; k < 9 && !c; ++k) {
                Cell* t = const_cast<Cell*>(grid->at(bx * 5 + 1 + k % 3, by * 5 + 1 + k / 3));
                if (t && t->type == 3 && t->master_col == 0xFFFF) c = t;
            }
            if (!c) continue;
            picks.push_back(c);
            blocks.push_back(by << 16 | bx);
            bx += 3;   // keep the bleeds apart
        }
    EXPECT_EQ(picks.size(), static_cast<std::size_t>(3));
    if (picks.size() < 3) return;
    for (Cell* c : picks) {
        c->known_mask = static_cast<std::uint8_t>(c->known_mask | (1u << me));
        c->runner_gang = -1;
        c->racket_gang = -1;
        c->premises.reset();
    }
    picks[0]->runner_gang = r;                 // legal
    picks[1]->racket_gang = r;                 // protection
    picks[2]->premises.emplace();
    picks[2]->premises->owner_gang = r;        // illegal
    // An owned border cell (sub 0, 0) of a fourth block: never walked.
    Cell* border = const_cast<Cell*>(grid->at(5, 5));
    if (border) {
        border->known_mask = static_cast<std::uint8_t>(border->known_mask | (1u << me));
        border->runner_gang = r;
    }
    w.debug_rebuild_intel(me, r);
    const auto& in = w.intel(me, r);
    EXPECT_EQ(in.income_task, 56);   // 0x6DEC60 ctor value
    EXPECT_EQ(in.legal.size(), static_cast<std::size_t>(1));
    EXPECT(has(in.legal, pack(*picks[0])));
    EXPECT_EQ(in.protection.size(), static_cast<std::size_t>(1));
    EXPECT(has(in.protection, pack(*picks[1])));
    EXPECT_EQ(in.illegal.size(), static_cast<std::size_t>(1));
    EXPECT(has(in.illegal, pack(*picks[2])));
    // Bleed: each marked block and its 8 neighbours; the corner two out is clear.
    const std::uint32_t bx = blocks[0] & 0xFFFF, by = blocks[0] >> 16;
    EXPECT(in.block_set(bx, by));
    EXPECT(in.block_set(bx - 1, by - 1));
    EXPECT(in.block_set(bx + 1, by + 1));
    EXPECT(!in.block_set(bx, by - 2));
    // Unknown -> gone.
    picks[0]->known_mask = static_cast<std::uint8_t>(picks[0]->known_mask & ~(1u << me));
    w.debug_rebuild_intel(me, r);
    EXPECT(w.intel(me, r).legal.empty());
    EXPECT(!w.intel(me, r).block_set(bx, by));
    // People: rival persons whose identity bit `me` is set.
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t known = SIZE_MAX, unknown = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != r) continue;
        if (known == SIZE_MAX) {
            known = i;
            e.identity_known_mask = static_cast<std::uint8_t>(e.identity_known_mask | 1u);
        } else {
            e.identity_known_mask = static_cast<std::uint8_t>(e.identity_known_mask & ~1u);
            if (unknown == SIZE_MAX) unknown = i;
        }
    }
    EXPECT(known != SIZE_MAX && unknown != SIZE_MAX);
    w.debug_rebuild_intel(me, r);
    const auto& people = w.intel(me, r).people;
    EXPECT_EQ(people.size(), static_cast<std::size_t>(1));
    EXPECT(has(people, static_cast<std::uint32_t>(known)));
}

// --- the 0x48FF60 weekly-repeat re-link -------------------------
// The begin-week commit releases the whole booked plan, and the plan then
// keeps exactly the orders carrying the weekly-repeat bit (+0x0C & 0x200):
// a non-repeat order is unlinked from the book list, a REPEAT order stays
// booked for next week. A repeat order whose member died is dropped.
GOC_TEST(sweep26_repeat_orders_stay_booked) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    std::size_t hg = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) hg = g;
    const auto& all = w.entities().all();
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() ||
            e.gang != static_cast<int>(hg))
            continue;
        if (a == SIZE_MAX) a = i;
        else if (b == SIZE_MAX) { b = i; break; }
    }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (b == SIZE_MAX) return;
    w.enter_planning();
    goc::core::Order rep;
    rep.kind = goc::core::OrderKind::Patrol;
    rep.flags = goc::core::kOrderWeeklyRepeat;
    rep.dest_col = all[a].fine_col;
    rep.dest_row = all[a].fine_row;
    goc::core::Order once = rep;
    once.flags = 0;
    goc::core::Order rep_b = rep;
    w.plan_append(hg, a, rep);
    w.plan_append(hg, a, once);
    w.plan_append(hg, b, rep_b);
    EXPECT_EQ(w.week_plan(hg).entries.size(), static_cast<std::size_t>(3));
    w.begin_working_week();
    EXPECT(!w.planning());
    const auto& kept = w.week_plan(hg).entries;
    EXPECT_EQ(kept.size(), static_cast<std::size_t>(2));
    for (const auto& c : kept)
        EXPECT((c.order.flags & goc::core::kOrderWeeklyRepeat) != 0);
    // Next week: b dies; his repeat order is not released and not re-kept.
    w.enter_planning();
    const_cast<goc::core::EntityStore&>(w.entities()).all_mutable()[b].alive = false;
    w.begin_working_week();
    const auto& kept2 = w.week_plan(hg).entries;
    EXPECT_EQ(kept2.size(), static_cast<std::size_t>(1));
    if (!kept2.empty())
        EXPECT_EQ(kept2[0].unit_index1, static_cast<std::uint32_t>(a) + 1);
}

// --- (J.8): the 0x5F3560 turn lane offsets -----------------------
// A turn onto a southbound leg (L = 72) at a boulevard-54 cell of a
// vertical avenue: the kerb-side edge cell (col % 5 == 0) takes 72, the
// inner cell (col % 5 == 1) rolls 24 / 72 50/50 on the shared RNG; a kerb
// cell (not 54) takes L. GOCS v48 round-trips a car's offset.
GOC_TEST(sweep28_turn_lane_offsets) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    const auto* g = w.grid();
    EXPECT(g != nullptr);
    if (!g) return;
    auto& tr = w.traffic_mutable();
    // Vertical-avenue block columns: those holding a 38 median.
    int edge_c = -1, edge_r = -1, in_c = -1, in_r = -1, kerb_c = -1, kerb_r = -1;
    for (const Cell& c : g->cells()) {
        if (c.type != 0) continue;
        if (c.shape == 0 && kerb_c < 0) { kerb_c = c.fine_col; kerb_r = c.fine_row; }
        if (c.shape != 54) continue;
        bool vband = false;
        for (std::uint32_t y = 0; y < g->fine_height() && !vband; ++y) {
            const Cell* m = g->at(c.fine_col / 5u * 5u + 2u, y);
            vband = m && m->type == 0 && m->shape == 38;
        }
        if (!vband) continue;
        if (c.fine_col % 5 == 0 && edge_c < 0) { edge_c = c.fine_col; edge_r = c.fine_row; }
        if (c.fine_col % 5 == 1 && in_c < 0) { in_c = c.fine_col; in_r = c.fine_row; }
    }
    EXPECT(edge_c >= 0 && in_c >= 0 && kerb_c >= 0);
    if (edge_c < 0 || in_c < 0 || kerb_c < 0) return;
    goc::core::DefaultRng rng(7);
    EXPECT_EQ(tr.debug_turn_lane(edge_c, edge_r, 0, 1, rng), 72);
    EXPECT_EQ(tr.debug_turn_lane(kerb_c, kerb_r, 0, 1, rng), 72);
    EXPECT_EQ(tr.debug_turn_lane(kerb_c, kerb_r, 0, -1, rng), 24);
    int n24 = 0, n72 = 0;
    for (int k = 0; k < 64; ++k) {
        const int v = tr.debug_turn_lane(in_c, in_r, 0, 1, rng);
        EXPECT(v == 24 || v == 72);
        (v == 24 ? n24 : n72) += 1;
    }
    EXPECT(n24 > 0 && n72 > 0);
    // GOCS v48: the offset survives a save.
    EXPECT(tr.vehicle_count() > 0);
    if (tr.vehicle_count() == 0) return;
    tr.debug_set_car_lane(0, 72);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v48_lane");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    w2->debug_run_ticks(0);
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(static_cast<int>(w2->traffic().car_lane(0)), 72);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the 0x5D7FA0 face-a-position quantizer --------------------
// 8-facing rows: the 2:1 octant rule — a target 96 px east and 40 px south
// is EAST (|dx|/2 = 48 > 40 zeroes dy), where the bare sign rule would say
// south-east; at 60 px south it stays the diagonal. 16-facing rows: the
// t16 quarter bands (city+0x969), flip = (facing + 8) & 15.
GOC_TEST(regrade32_face_toward_quantizer) {
    using goc::core::MovementSystem;
    std::uint8_t f = 0, fl = 0;
    MovementSystem::face_toward(96, 40, 8, f, fl);
    EXPECT_EQ(f, MovementSystem::facing_from_delta(1, 0));
    EXPECT_EQ(fl, MovementSystem::flip_from_delta(1, 0));
    MovementSystem::face_toward(96, 60, 8, f, fl);
    EXPECT_EQ(f, MovementSystem::facing_from_delta(1, 1));
    MovementSystem::face_toward(10, -96, 8, f, fl);   // |dy|/2 = 48 > 10
    EXPECT_EQ(f, MovementSystem::facing_from_delta(0, -1));
    MovementSystem::face_toward(96, 0, 16, f, fl);    // idx +16
    EXPECT_EQ(f, 10);
    EXPECT_EQ(fl, 2);
    MovementSystem::face_toward(0, 96, 16, f, fl);    // idx +8
    EXPECT_EQ(f, 14);
    EXPECT_EQ(fl, 6);
    MovementSystem::face_toward(0, -96, 16, f, fl);   // idx -8
    EXPECT_EQ(f, 6);
    MovementSystem::face_toward(96, 24, 16, f, fl);   // q = 24 <= 24 < 2q: v17 = 2, idx +14
    EXPECT_EQ(f, 11);
}
