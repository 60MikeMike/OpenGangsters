// R11's active-player play (DEEP49-ANCHOR.2; main's set-up ruling, C18.1),
// shared by test_lane_b20.cpp (deep49_scene1_active_player_stays_solvent / _streams_read)
// and test_lane_q1.cpp (q1_active_player_median_of_streams). Moved here verbatim from
// test_lane_b20.cpp (R11-NOTES (1), main's approval); the loader is
// b20's world_of("Scene1").
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/hire_page.h"
#include "game/world_queries.h"
#include "world_tables.h"

namespace deep49 {

// Scene1 as test_lane_b20.cpp's world_of loads it.
inline std::optional<goc::core::World> deep49_world() {
    std::ifstream f(std::filesystem::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

struct Deep49Week {
    int week = 0;
    long long cash = 0, legal = 0, illegal = 0, wages = 0;
    int blocks = 0, crew = 0, held = 0, free_cells = 0;
    int booked = 0, refused = 0, trimmed = 0;
    int extorts = 0, extorts_won = 0;   // booked at this screen; won by the next one
};

struct Deep49Play {
    int burn = 0;
    std::vector<int> team_sizes;   // after the roster step
    int pool_left = 0, assign_refused = 0;
    std::vector<Deep49Week> weeks;   // one row per planning screen (counter), then the end
    long long cash = -1;
    int blocks = 0, end_week = 0, outcome = 0;
    long long rival_cash[4] = {0, 0, 0, 0};   // the end, for C18's rival line
    int rival_blocks[4] = {0, 0, 0, 0};
};

inline Deep49Play deep49_active_play(int burn) {
    Deep49Play r;
    r.burn = burn;
    auto w = deep49_world();
    if (!w || !w->grid()) return r;
    wire_app_combat_tables(*w);   // the game the app runs
    wire_app_chargen_table(*w);   // and the men it hires
    wire_app_crime_table(*w);     // and its CrimeTime
    wire_app_economics_table(*w); // and its Economics
    wire_app_people_bank(*w);     // and its people bank's strides
    // The World was moved into the optional; advance() re-points its systems at the head
    // of every pump, but this play books and commits (the muster) before the first pump,
    // so it re-points them here (the app's World never moves).
    w->reanchor_systems();
    if (burn != 0) w->debug_burn_rng(burn);   // Q1's streams
    // Retail play begins parked in planning (0x72BA90, weekplan_week0_boot_planning).
    w->set_planning_enabled(true);
    w->enter_planning();
    constexpr std::size_t kHuman = 0;
    const int hq_c = w->gangs()[kHuman].hq_col, hq_r = w->gangs()[kHuman].hq_row;

    // The roster step (C18.1, counter 0): the pool hoods round-robin to the book's
    // lieutenants (the roster tabs, gang +0xFC).
    {
        const std::vector<std::size_t> lts = goc::game::gang_roster(*w);
        const std::vector<std::size_t> pool = goc::game::ui::book::pool_hoods(*w);
        for (std::size_t k = 0; k < pool.size() && !lts.empty(); ++k)
            if (w->assign_to_team(pool[k], lts[k % lts.size()]) != 0) ++r.assign_refused;
        for (const std::size_t lt : lts) r.team_sizes.push_back(w->team_size(lt));
        r.pool_left = static_cast<int>(goc::game::ui::book::pool_hoods(*w).size());
    }

    std::vector<std::pair<std::uint16_t, std::uint16_t>> extort_cells;
    const auto score_extorts = [&] {
        // An Extort booked at the last screen won when its shop is the human's now.
        if (r.weeks.empty()) return;
        for (const auto& [c, rw] : extort_cells) {
            const auto* cell = w->grid()->at(c, rw);
            if (cell && cell->racket_gang == 0) ++r.weeks.back().extorts_won;
        }
        extort_cells.clear();
    };
    const auto plan_week = [&](Deep49Week& row) {
        const auto& all = w->entities().all();
        // The crew: the class-29 hoods on the human's teams (a pool hood is on no team
        // and books nothing).
        std::vector<std::size_t> crew;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const goc::core::Entity& e = all[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == 0 && e.on_map() &&
                e.raw_tag == 29 && e.source_section != 15 && e.crew_leader_index1 != 0)
                crew.push_back(i);
        }
        std::vector<const goc::core::Cell*> mine, free_shops;
        for (const auto& c : w->grid()->cells()) {
            if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.racket_gang == 0) mine.push_back(&c);
            else if (c.racket_gang < 0 && c.runner_gang < 0 && !c.premises) free_shops.push_back(&c);
        }
        const auto nearer = [&](const goc::core::Cell* a, const goc::core::Cell* b) {
            return std::abs(a->fine_col - hq_c) + std::abs(a->fine_row - hq_r) <
                   std::abs(b->fine_col - hq_c) + std::abs(b->fine_row - hq_r);
        };
        std::sort(free_shops.begin(), free_shops.end(), nearer);
        row.crew = static_cast<int>(crew.size());
        row.held = static_cast<int>(mine.size());
        row.free_cells = static_cast<int>(free_shops.size());
        const auto bw = static_cast<std::uint16_t>(w->grid()->width());          // blocks
        const auto bh = static_cast<std::uint16_t>(w->grid()->height());
        const auto fw = static_cast<std::uint16_t>(w->grid()->fine_width());     // cells
        const auto fh = static_cast<std::uint16_t>(w->grid()->fine_height());
        // 0x5B9C00 on the man's team; a -10 re-books the 0x492E80 trim.
        const auto book = [&](std::size_t unit, const goc::core::Order& o) {
            goc::core::Order trimmed;
            int rc = w->plan_assign(kHuman, unit, o, &trimmed);
            if (rc == goc::core::kRefusalOnlyThisMuch) {
                ++row.trimmed;
                rc = w->plan_assign(kHuman, unit, trimmed);
            }
            if (rc == goc::core::kRefusalNone) ++row.booked;
            else ++row.refused;
            return rc == goc::core::kRefusalNone;
        };
        std::size_t u = 0, next_shop = 0;
        // Half the crew collects: each hood sweeps his share of the held blocks (a block
        // area, as the Collect card's 0x5B8DC0 sets (x/5, y/5)).
        const std::size_t collectors = crew.size() / 2;
        for (std::size_t k = 0; k < collectors && !mine.empty(); ++k) {
            goc::core::Order o;
            o.kind = goc::core::OrderKind::CollectProtection;
            o.area.resize(bw, bh);
            for (std::size_t m = k; m < mine.size(); m += collectors) {
                o.area.set(mine[m]->fine_col / 5, mine[m]->fine_row / 5);
                o.dest_col = mine[m]->fine_col;
                o.dest_row = mine[m]->fine_row;
            }
            if (o.dest_col == 0xFFFF) continue;
            book(crew[u++], o);
        }
        // Every other man extorts the next free shop (a cell area: the Extort card's
        // 0x5B8DC0 copies the pick raw).
        for (; u < crew.size() && next_shop < free_shops.size(); ++u, ++next_shop) {
            goc::core::Order o;
            o.kind = goc::core::OrderKind::ExtortBusiness;
            o.dest_col = free_shops[next_shop]->fine_col;
            o.dest_row = free_shops[next_shop]->fine_row;
            o.area.resize(fw, fh);
            o.area.set(o.dest_col, o.dest_row);
            if (book(crew[u], o)) {
                ++row.extorts;
                extort_cells.emplace_back(o.dest_col, o.dest_row);
            }
        }
    };
    const auto reading = [&](Deep49Week& row) {
        row.week = static_cast<int>(w->week());
        row.cash = static_cast<long long>(w->gangs()[kHuman].cash);
        row.blocks = w->grid()->claimed_blocks(0);
        if (row.week > 0) {   // the week that just ended
            const auto& led = w->last_week().gang_ledgers[kHuman];
            row.legal = static_cast<long long>(led.legal_income);
            row.illegal = static_cast<long long>(led.illegal_income);
            row.wages = static_cast<long long>(led.wages_paid);
        }
    };
    int guard = 0;
    while (w->outcome() == goc::core::Outcome::None && w->week() < 20 && ++guard < 400000) {
        if (!w->planning()) {
            w->advance(0.25);
            continue;
        }
        score_extorts();
        Deep49Week row;
        reading(row);
        plan_week(row);
        r.weeks.push_back(row);
        w->begin_working_week();
        w->scheduler().set_speed_level(4);   // the old plan's speed (x10)
    }
    score_extorts();   // the week-19 Extorts, at the end screen
    Deep49Week end;
    reading(end);
    end.booked = -1;   // the end reading books nothing
    r.weeks.push_back(end);
    r.cash = end.cash;
    r.blocks = end.blocks;
    r.end_week = end.week;
    r.outcome = static_cast<int>(w->outcome());
    for (std::size_t g = 1; g < 4 && g < w->gangs().size(); ++g) {
        r.rival_cash[g] = static_cast<long long>(w->gangs()[g].cash);
        r.rival_blocks[g] = w->grid()->claimed_blocks(static_cast<int>(g));
    }
    return r;
}

}  // namespace deep49
