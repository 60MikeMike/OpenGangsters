// Order-system tests: queue contract,
// GoTo execution over the movement core, police patrol binding.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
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

}  // namespace

GOC_TEST(orders_queue_contract) {
    goc::core::OrderQueue q;
    EXPECT(!q.has_current());
    goc::core::Order a;
    a.kind = goc::core::OrderKind::GoTo;
    goc::core::Order b;
    b.kind = goc::core::OrderKind::Patrol;
    q.assign(a);
    q.assign(b);
    EXPECT(q.has_current());
    EXPECT(q.current()->kind == goc::core::OrderKind::GoTo);
    EXPECT_EQ(q.pending_count(), 1u);
    q.complete_current();   // pop-front semantics (0x4C5D70)
    EXPECT(q.current()->kind == goc::core::OrderKind::Patrol);
    q.complete_current();
    EXPECT(!q.has_current());
    EXPECT_EQ(std::string(goc::core::order_name(goc::core::OrderKind::KillPerson)),
              std::string("Kill person"));
}

GOC_TEST(orders_goto_reaches_destination) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Pick an outdoor civilian and order it ~12 cells away (walkable dest).
    const auto& all = w->entities().all();
    std::size_t who = static_cast<std::size_t>(-1);
    int dest_c = -1, dest_r = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        // Find a walkable destination 12 cells east-ish.
        for (int dc = 12; dc >= 8 && dest_c < 0; --dc)
            for (int dr = -2; dr <= 2 && dest_c < 0; ++dr)
                if (w->movement().walkable(e.fine_col + dc, e.fine_row + dr)) {
                    dest_c = e.fine_col + dc;
                    dest_r = e.fine_row + dr;
                }
        if (dest_c >= 0) { who = i; break; }
    }
    EXPECT(who != static_cast<std::size_t>(-1));
    if (who == static_cast<std::size_t>(-1)) return;

    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().assign(who, o);
    EXPECT(w->orders().queue(who) != nullptr);
    EXPECT(w->orders().queue(who)->has_current());

    // Poll in small slices and measure AT completion (afterwards the wander
    // systems legitimately move the person again).
    int dist = 9999;
    for (int slice = 0; slice < 40; ++slice) {
        w->debug_run_ticks(100);
        if (!w->orders().queue(who)->has_current()) {
            const auto& e = w->entities().all()[who];
            dist = std::max(std::abs(static_cast<int>(e.fine_col) - dest_c),
                            std::abs(static_cast<int>(e.fine_row) - dest_r));
            break;
        }
    }
    if (dist > 1)
        std::printf("  goto: completed %d cells from dest\n", dist);
    EXPECT(dist <= 1);                                  // arrived (or adjacent)
    EXPECT(!w->orders().queue(who)->has_current());     // order completed
}

// SG10-01 (wave-10 shape (b) — mode 0): a gang field
// unit whose order queue EMPTIES while standing on a drivable road cell
// is re-berthed off the traffic bands at the go-idle seam — retail's
// order pump actively manages idle stand placement (ReturnHome re-issue;
// walkable anchor perturbation), so idle men never camp the carriageway
// holding journey cars off their berths (the round-10 park-berth class).
// The recode's street pavement is a walk QUADRANT of the road cell (no
// stand-clear cells exist on the street grid), so the placement contract
// is sub-cell: the unit ends on a walkable quadrant's OUTER CORNER
// (sub 8/88) — ≥16 px clear of every car corridor (lane points 24/72,
// park bands 44/52, footprint across-half 14).
GOC_TEST(orders_go_idle_steps_clear_of_roadway) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // A human-side field unit (tags 28/29/31) — the class the capture
    // enumerated (idle gang hoods).
    std::size_t u = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang >= 0 &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31)) {
            u = i;
            break;
        }
    }
    EXPECT(u != static_cast<std::size_t>(-1));
    if (u == static_cast<std::size_t>(-1)) return;
    // The captured berth cell itself: the walkable roadway cell (109,51)
    // whose kerb quadrant held the wk-4 journey car off its park band.
    // Fall back to any walkable+drivable cell with a walkable quadrant
    // corner if the authored map ever moves.
    int rc = -1, rr = -1;
    const auto quad_corner_ok = [&](int c, int r) {
        return w->movement().ped_safe_at(c, r, 8, 8) ||
               w->movement().ped_safe_at(c, r, 8, 88) ||
               w->movement().ped_safe_at(c, r, 88, 8) ||
               w->movement().ped_safe_at(c, r, 88, 88);
    };
    if (goc::core::TrafficSystem::drivable(w->grid()->at(109, 51)) &&
        w->movement().walkable(109, 51) && quad_corner_ok(109, 51)) {
        rc = 109;
        rr = 51;
    }
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (rc >= 0) break;
        if (!goc::core::TrafficSystem::drivable(&c)) continue;
        if (!w->movement().walkable(c.fine_col, c.fine_row)) continue;
        if (!quad_corner_ok(c.fine_col, c.fine_row)) continue;
        rc = c.fine_col;
        rr = c.fine_row;
    }
    EXPECT(rc >= 0);
    if (rc < 0) return;
    // Park the unit ON the park band (the captured holders' pose — ent
    // 3741 stood at sub (39,53), inside the 44-band corridor) and
    // complete a trivial order there (dest 0xFFFF completes at first
    // dispatch — the queue empties with the unit still on the roadway).
    all[u].fine_col = static_cast<std::uint16_t>(rc);
    all[u].fine_row = static_cast<std::uint16_t>(rr);
    all[u].sub_x = 39;
    all[u].sub_y = 53;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;   // no dest -> completes now
    w->orders().assign(u, o);
    w->debug_run_ticks(2);
    const auto& e = w->entities().all()[u];
    EXPECT(!w->orders().queue(u)->has_current());
    // The go-idle re-berth landed the unit on a walkable quadrant's
    // outer corner (or a rad-2 stand-clear cell on courtyard geometry):
    // clear of the lane points AND the kerb park bands either way.
    const bool corner_park =
        (e.sub_x == 8 || e.sub_x == 88) && (e.sub_y == 8 || e.sub_y == 88) &&
        w->movement().ped_safe_at(e.fine_col, e.fine_row, e.sub_x, e.sub_y);
    const bool cell_park =
        w->movement().stand_clear_of_traffic(e.fine_col, e.fine_row);
    EXPECT(corner_park || cell_park);
    EXPECT(std::abs(static_cast<int>(e.fine_col) - rc) <= 2);
    EXPECT(std::abs(static_cast<int>(e.fine_row) - rr) <= 2);
    if (corner_park) {
        // ≥16 px from every corridor band on both axes (bands 24-72,
        // box across-half 14 -> the corridor envelope is (10,86)).
        EXPECT(e.sub_x <= 9 || e.sub_x >= 87);
        EXPECT(e.sub_y <= 9 || e.sub_y >= 87);
    }
}

GOC_TEST(orders_police_patrol_beats) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // The BEAT ALLOCATION patrols (the mayor's
    // small patrol budget + the authored sergeant beat); the rest of the
    // stacked roster waits inside the stations as the response reserve.
    std::size_t police_orders = 0, police_total = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.raw_tag != 17 && e.raw_tag != 18) continue;
        ++police_total;
        const auto* q = w->orders().queue(i);
        if (q && q->has_current() &&
            q->current()->kind == goc::core::OrderKind::Patrol)
            ++police_orders;
    }
    std::printf("  patrols=%zu of %zu police\n", police_orders, police_total);
    EXPECT(police_orders >= 5u);    // 2..6 per station x2 + the sergeant beat
    EXPECT(police_orders <= 20u);   // NOT the whole 378-officer roster

    // After a patrol interval, beat officers walk but remain near their
    // anchors (radius 6 + slack); the reserve never leaves the station.
    std::vector<std::pair<int, int>> anchors(all.size(), {-1, -1});
    std::vector<bool> on_beat(all.size(), false);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].raw_tag != 17) continue;
        anchors[i] = {all[i].fine_col, all[i].fine_row};
        const auto* q = w->orders().queue(i);
        on_beat[i] = q && q->has_current() &&
                     q->current()->kind == goc::core::OrderKind::Patrol;
    }
    w->debug_run_ticks(3000);
    std::size_t moved = 0, strayed = 0, reserve_moved = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (anchors[i].first < 0) continue;
        const auto& e = w->entities().all()[i];
        const int d = std::max(std::abs(static_cast<int>(e.fine_col) - anchors[i].first),
                               std::abs(static_cast<int>(e.fine_row) - anchors[i].second));
        if (on_beat[i]) {
            if (d > 0) ++moved;
            if (d > 14) ++strayed;   // radius 6 + pocket-exit hop + BFS transit
        } else if (d > 0) {
            ++reserve_moved;
        }
    }
    std::printf("  patrol: moved=%zu strayed=%zu reserve_moved=%zu\n", moved,
                strayed, reserve_moved);
    EXPECT(moved >= 3u);         // beats are walking
    EXPECT_EQ(strayed, 0u);      // nobody leaves the beat radius band
    EXPECT_EQ(reserve_moved, 0u);   // the roster stays in the station
}

namespace {

// First LIVING field member of the human gang standing outdoors (walkable
// cell) — the wire assertions below need a human-gang reporter (the
// telegram builder only composes into the human inbox).
std::size_t find_human_gangster(goc::core::World& w) {
    std::size_t hg = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { hg = g; break; }
    if (hg == SIZE_MAX) return SIZE_MAX;
    auto& mv = w.movement();
    const auto& all = w.entities().all();
    for (int outdoor = 1; outdoor >= 0; --outdoor)
        for (int tag : {29, 28, 31})
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto& e = all[i];
                if (e.kind != goc::core::EntityKind::Person || !e.alive)
                    continue;
                if (e.gang != static_cast<int>(hg) || e.raw_tag != tag)
                    continue;
                if (e.arrested || e.custody) continue;
                if (outdoor && !mv.walkable(e.fine_col, e.fine_row)) continue;
                return i;
            }
    return SIZE_MAX;
}

std::size_t gang_headcount(const goc::core::World& w, int g) {
    std::size_t n = 0;
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == g)
            ++n;
    return n;
}

bool composed_contains(const goc::core::World& w, const char* needle) {
    for (const auto& t : w.telegram_feed().composed())
        if (t.message.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace

// UX8-01 = SG8-03 (round-8 P2): kind 0x0F is RECRUIT — the retail 0x4CF0A0
// body is the offer/pool-insert machine (orders.h adjudication note), the
// canonical 0xF name is "recruit" and the status row is
// "Recruiting". The old CombatAtDestination port must be gone: a picker
// Recruit issue travels, HIRES (roster grows, no combat) and wires the
// right order name.
GOC_TEST(orders_recruit_kind_adjudication) {
    using goc::core::OrderKind;
    EXPECT_EQ(static_cast<int>(OrderKind::Recruit), 0x0F);
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::Recruit)),
              std::string("Recruit"));
    // Neighbour pins — the wave-8 42-kind audit (verb table
    // rows around 0xF; the rest of the table is pinned by usage tests).
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::Patrol)),
              std::string("Patrol"));
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::ReturnToBase)),
              std::string("Return to base"));
    EXPECT_EQ(std::string(goc::core::order_name(OrderKind::ExportGoods)),
              std::string("Export goods"));
}

GOC_TEST(orders_recruit_executor_hires_no_combat) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();

    const std::size_t rec = find_human_gangster(*w);
    EXPECT(rec != SIZE_MAX);
    if (rec == SIZE_MAX) return;
    const int g = all[rec].gang;
    all[rec].intimidation = 128;         // mid-scale recruiter (roll gate)
    w->debug_set_gang_budget(static_cast<std::size_t>(g), 500);

    // Destination: a walkable spot a few cells away. RE-PIN: the old
    // pin hired from the retired roll-anywhere "local pool"; free agents
    // now exist only where the weekly supply (0x661160) stations them, so
    // the test stations three free hoods (gang code 15) on the spot itself
    // — what the supply pass does at a recruiting site.
    // S25 set-up re-pin (main's approval): 0x4CF0A0 ph3 (L553-L861) sweeps the occupant chain
    // of the type 1..10 building at the order's cell (a street cell finds nobody) and refuses a
    // hood whose top skill passes (40 + Intelligence) / 4 (L600-L604). The spot is the nearest
    // type-3 master with no free man on it, the three hoods on it with low skills.
    int dest_c = -1, dest_r = -1, best = 1 << 30;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const int d = std::abs(c.fine_col - all[rec].fine_col) +
                      std::abs(c.fine_row - all[rec].fine_row);
        if (d < 3 || d >= best) continue;
        bool held = false;
        for (const auto& e : all)
            if (e.kind == goc::core::EntityKind::Person && e.gang < 0 &&
                (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29) &&
                e.fine_col == c.fine_col && e.fine_row == c.fine_row)
                held = true;
        if (held) continue;
        best = d;
        dest_c = c.fine_col;
        dest_r = c.fine_row;
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    for (int k = 0; k < 3; ++k) {
        goc::core::Entity fa;
        fa.id = 0xFA000000u + static_cast<std::uint32_t>(k);
        fa.kind = goc::core::EntityKind::Person;
        fa.raw_tag = 29;
        fa.source_section = 0xFE;
        fa.gang = -1;
        fa.fine_col = static_cast<std::uint16_t>(dest_c);
        fa.fine_row = static_cast<std::uint16_t>(dest_r);
        fa.intelligence = 40;
        fa.stealth = fa.intimidation = fa.firearms = fa.business = fa.organisation = 10;
        fa.skills_aux = {6, 7, 8, 9, 10};
        ents.add(fa);
    }

    const std::size_t before = gang_headcount(*w, g);
    std::vector<bool> alive0(ents.all().size());
    for (std::size_t i = 0; i < ents.all().size(); ++i)
        alive0[i] = ents.all()[i].alive;

    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->telegram_feed().composed().clear();
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    int t = 0;
    for (; t < 3000 && w->orders().queue(rec)->has_current(); ++t)
        w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(rec)->has_current());

    const std::size_t after = gang_headcount(*w, g);
    std::size_t deaths = 0;
    for (std::size_t i = 0; i < alive0.size(); ++i)
        if (alive0[i] && !w->entities().all()[i].alive) ++deaths;
    std::printf("  recruit: %d ticks, roster %zu -> %zu, deaths %zu\n", t,
                before, after, deaths);
    // (re-pinned on main's approval): 0x4CF0A0 has no human arm - the men go
    // on the human's +0x27C list (L730-L866) and wait for his hire screen.
    EXPECT_EQ(after, before);
    EXPECT(after <= before + 5);     // retail's 5-per-visit cap
    EXPECT_EQ(w->recruit_list(static_cast<std::size_t>(g)).size(), std::size_t{3});
    EXPECT_EQ(deaths, 0u);           // NO combat anywhere (the old sweep)
    // The wire names the right order (the round-8 filing showed "I'm about
    // to start the Combat at destination order" here).
    EXPECT(composed_contains(*w, "the Recruit order"));
    EXPECT(!composed_contains(*w, "Combat at destination"));

    // A spot with no free agent hires NOBODY now (the old fallback
    // minted hoods there) — the order reports failure.
    o.dest_col = static_cast<std::uint16_t>(all[rec].fine_col);
    o.dest_row = static_cast<std::uint16_t>(all[rec].fine_row);
    w->orders().clear_feedback();
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    bool failed = false;
    for (int k = 0; k < 3000 && w->orders().queue(rec)->has_current(); ++k) {
        w->debug_run_ticks(1);
        for (const auto& fb : w->orders().feedback())
            if (fb.kind == goc::core::OrderKind::Recruit) failed = true;
    }
    EXPECT(!w->orders().queue(rec)->has_current());
    EXPECT_EQ(gang_headcount(*w, g), after);
    // The human's order runs the S24 area form (a one-cell area); 0x4CF0A0
    // ph0 with no cell left ends (0x1400 | 1) with no Msg_OrderFailed.
    EXPECT(!failed);
}

// The weekly recruitment-site supply (0x661160) keeps each site's
// quota of FREE agents on its anchor — accountancy kind 0 x1 / 67 x5, law
// firm 70 x1, gyms/pool halls 57/91 x2 hoods, docks 124 x5 hoods, the
// Courthouse (type-8 sub-kind 1) x5 lawyers, the Employment Exchange
// (sub-kind 2) x5 hoods; one anchor per municipal building.
GOC_TEST(population_recruit_site_supply_quotas_ai11) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    const auto step = [&]() {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    };
    step();
    struct Want { bool civic; int key, keep, tag; };
    static const Want kWant[] = {{false, 57, 2, 29}, {false, 91, 2, 29},
                                 {false, 124, 5, 29}, {true, 1, 5, 27},
                                 {true, 2, 5, 29}};
    int sites = 0, short_sites = 0;
    const auto& grid = *w->grid();
    for (const auto& c : grid.cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const Want* hit = nullptr;
        for (const Want& wt : kWant) {
            // Re-pin: GetType 3 only (0x66155D; type 9 is never a site).
            if (!wt.civic && c.type == 3 && c.biz_kind == wt.key)
                hit = &wt;
            if (wt.civic && c.type == 8 && c.civic_kind == wt.key) {
                // only the building's anchor (first same-sub-kind cell in
                // the block) is a site
                const std::size_t blk = grid.cell_index_of(c) / 25;
                bool first = true;
                for (int sub = 0; sub < 25; ++sub) {
                    const auto& s = grid.cells()[blk * 25 +
                                                 static_cast<std::size_t>(sub)];
                    if (&s == &c) break;
                    if (s.type == 8 && s.civic_kind == c.civic_kind)
                        first = false;
                }
                if (first) hit = &wt;
            }
        }
        if (!hit) continue;
        // Re-pin: a site failing the 0x609CF0 road-exit gate is
        // never stocked.
        if (!w->debug_site_has_door(c.fine_col, c.fine_row)) continue;
        ++sites;
        int free_here = 0, class_here = 0;
        for (const auto& e : w->entities().all()) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive ||
                e.gang >= 0 || e.fine_col != c.fine_col ||
                e.fine_row != c.fine_row)
                continue;
            if (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29)
                ++free_here;
            if (e.raw_tag == hit->tag) ++class_here;
        }
        if (free_here < hit->keep) ++short_sites;
        EXPECT(class_here >= 1);   // the site's own class is present
    }
    std::printf("  %d recruiting sites stocked (%d short)\n", sites,
                short_sites);
    EXPECT(sites >= 1);
    EXPECT_EQ(short_sites, 0);
}

// SG8-02 (round-8 P3): Export (0x1F) is the truck-route/unload chain — the
// dispatch-default no-op with its false "completed" wire is dead. Stock
// leaves the staged source, the load lands in the gang depot's FOR-SALE
// pools (sale lane; the weekly liquidation prices it per the
// Export Ratio band), and the completion telegram only fires after the
// delivery. An empty source fails honestly.
GOC_TEST(orders_export_truck_chain) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();

    const std::size_t thug = find_human_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    auto& gd = const_cast<goc::core::GangDef&>(
        w->gangs()[static_cast<std::size_t>(g)]);

    // Source: a business master near the thug, made gang-run with stock.
    goc::core::Cell* src = nullptr;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (std::max(std::abs(static_cast<int>(c.fine_col) -
                              all[thug].fine_col),
                     std::abs(static_cast<int>(c.fine_row) -
                              all[thug].fine_row)) > 20)
            continue;
        src = &c;
        break;
    }
    EXPECT(src != nullptr);
    if (!src) return;

    // FALSE-SUCCESS regression first: no stock anywhere -> the order fails
    // honestly (no "completed" wire, nothing moves).
    src->runner_gang = static_cast<std::int8_t>(g);
    src->biz_stock_liquor = 0;
    src->biz_stock_stolen = 0;
    src->biz_stock_cfeit = 0;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExportGoods;
    o.dest_col = src->fine_col;
    o.dest_row = src->fine_row;
    w->telegram_feed().composed().clear();
    w->orders().clear(thug);
    w->orders().assign(thug, o);
    for (int t = 0; t < 200 && w->orders().queue(thug)->has_current(); ++t)
        w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(thug)->has_current());
    EXPECT(composed_contains(*w, "Export goods order failed."));
    EXPECT(!composed_contains(*w, "I've completed the Export goods order."));

    // The real chain: 5 liquor cases + 1 stolen case at the source; the
    // depot anchored a short truck run away.
    src->biz_stock_liquor = 550;
    src->biz_stock_stolen = 120;
    const auto fs0 = gd.depot.for_sale;
    int dep_c = -1, dep_r = -1;
    for (int dc = 10; dc >= 6 && dep_c < 0; --dc)
        for (int dr = -4; dr <= 4 && dep_c < 0; ++dr)
            if (w->movement().walkable(src->fine_col + dc,
                                       src->fine_row + dr)) {
                dep_c = src->fine_col + dc;
                dep_r = src->fine_row + dr;
            }
    EXPECT(dep_c >= 0);
    if (dep_c < 0) return;
    gd.depot.col = static_cast<std::uint16_t>(dep_c);
    gd.depot.row = static_cast<std::uint16_t>(dep_r);

    w->telegram_feed().composed().clear();
    w->orders().clear(thug);
    w->orders().assign(thug, o);
    int t = 0;
    for (; t < 12000 && w->orders().queue(thug)->has_current(); ++t)
        w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(thug)->has_current());
    std::printf("  export: %d ticks, src stock %u/%u/%u, for-sale +%d/+%d\n",
                t, src->biz_stock_liquor, src->biz_stock_stolen,
                src->biz_stock_cfeit,
                static_cast<int>(gd.depot.for_sale[0] - fs0[0]),
                static_cast<int>(gd.depot.for_sale[1] - fs0[1]));
    EXPECT_EQ(static_cast<int>(src->biz_stock_liquor), 50);   // 5 cases out
    EXPECT_EQ(static_cast<int>(src->biz_stock_stolen), 20);   // 1 case out
    EXPECT_EQ(static_cast<int>(gd.depot.for_sale[0] - fs0[0]), 500);
    EXPECT_EQ(static_cast<int>(gd.depot.for_sale[1] - fs0[1]), 100);
    EXPECT_EQ(static_cast<int>(gd.depot.for_sale[2] - fs0[2]), 0);
    // The completion wire is TRUTHFUL now: it fires only after the unload.
    EXPECT(composed_contains(*w, "I've completed the Export goods order."));

    // TRUCK LEG: with the depot beyond the 0x4BFE00 drive gate (19 cells)
    // and a free gang car parked on a road nearby, the depot leg RIDES —
    // the visible truck run of the retail chain.
    src->biz_stock_liquor = 300;   // restock 3 cases
    // Far depot anchored BESIDE a straight lane (plan_route parks on the
    // lane net within 8 cells of the trip destination).
    const auto is_straight = [](std::uint8_t sh) {
        return sh == 0 || sh == 1 || sh == 2 || sh == 3 || sh == 8 ||
               sh == 9 || sh == 10 || sh == 11;
    };
    int far_c = -1, far_r = -1;
    const int fw = static_cast<int>(w->grid()->fine_width());
    const int fh = static_cast<int>(w->grid()->fine_height());
    for (const auto& c : w->grid()->cells()) {
        if (far_c >= 0) break;
        if (!goc::core::TrafficSystem::drivable(&c) || !is_straight(c.shape))
            continue;
        // Interior lanes only: the map-edge strip recycles traffic and its
        // one-way flow may not be enterable from inside the net.
        if (c.fine_col < 10 || c.fine_row < 10 || c.fine_col >= fw - 10 ||
            c.fine_row >= fh - 10)
            continue;
        const int d = std::max(
            std::abs(static_cast<int>(c.fine_col) - src->fine_col),
            std::abs(static_cast<int>(c.fine_row) - src->fine_row));
        if (d < 24 || d > 32) continue;
        for (int dy = -2; dy <= 2 && far_c < 0; ++dy)
            for (int dx = -2; dx <= 2 && far_c < 0; ++dx)
                if (w->movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    far_c = c.fine_col + dx;
                    far_r = c.fine_row + dy;
                }
    }
    if (far_c < 0) { std::printf("  (no far depot spot; drive leg skipped)\n"); return; }
    gd.depot.col = static_cast<std::uint16_t>(far_c);
    gd.depot.row = static_cast<std::uint16_t>(far_r);
    // Park a free gang car on the nearest drivable road cell to the thug.
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle &&
            all[i].raw_tag == 13 && all[i].alive && all[i].gang == g &&
            all[i].driver_index1 == 0) {
            car = i;
            break;
        }
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    // The depot leg departs from the SOURCE — park the car on a STRAIGHT
    // lane near it (plan_route's from-cell wants the lane net proper, the
    // same berth class the garage seeder uses).
    int road_c = -1, road_r = -1, best = 99;
    for (const auto& c : w->grid()->cells()) {
        if (!goc::core::TrafficSystem::drivable(&c)) continue;
        const std::uint8_t sh = c.shape;
        if (sh != 0 && sh != 1 && sh != 2 && sh != 3 && sh != 8 && sh != 9 &&
            sh != 10 && sh != 11)
            continue;   // straight lanes only (no corners/junctions)
        const int d = std::max(
            std::abs(static_cast<int>(c.fine_col) - src->fine_col),
            std::abs(static_cast<int>(c.fine_row) - src->fine_row));
        if (d < best) { best = d; road_c = c.fine_col; road_r = c.fine_row; }
    }
    EXPECT(road_c >= 0 && best <= 8);
    if (road_c < 0) return;
    all[car].fine_col = static_cast<std::uint16_t>(road_c);
    all[car].fine_row = static_cast<std::uint16_t>(road_r);
    all[car].sub_x = 48;
    all[car].sub_y = 48;
    const int started0 = w->driving().journeys_started;
    w->orders().clear(thug);
    w->orders().assign(thug, o);
    for (t = 0; t < 20000 && w->orders().queue(thug)->has_current(); ++t)
        w->debug_run_ticks(1);
    std::printf("  export drive: %d ticks, journeys %d -> %d, for-sale liq +%d\n",
                t, started0, w->driving().journeys_started,
                static_cast<int>(gd.depot.for_sale[0] - fs0[0]));
    EXPECT(!w->orders().queue(thug)->has_current());
    EXPECT(w->driving().journeys_started > started0);   // the truck ran
    EXPECT_EQ(static_cast<int>(gd.depot.for_sale[0] - fs0[0]), 800);
}

// Round-8 soak obs-1a: an attacker who DIES mid-order must not wire
// starting/completed reports from his own corpse (retail: a dead person's
// exec never reaches the 0x4C5D70 completion site).
GOC_TEST(orders_dead_sender_reports_nothing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    const std::size_t thug = find_human_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;

    // Queue an order, then kill the sender before the next tick: neither
    // the starting nor the completed wire may fire; the queue clears.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = all[thug].fine_col;
    o.dest_row = all[thug].fine_row;
    w->telegram_feed().composed().clear();
    w->orders().clear(thug);
    w->debug_run_ticks(1);   // settle the clear's generation bump
    w->telegram_feed().composed().clear();
    w->orders().assign(thug, o);
    all[thug].alive = false;
    w->debug_run_ticks(4);
    EXPECT(w->orders().queue(thug) == nullptr ||
           !w->orders().queue(thug)->has_current());
    EXPECT(!composed_contains(*w, "about to start"));
    EXPECT(!composed_contains(*w, "I've completed"));
    all[thug].alive = true;   // leave the scene tidy for later tests
}
