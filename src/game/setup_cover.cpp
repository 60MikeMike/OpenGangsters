#include "game/setup_cover.h"

#include <algorithm>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "game/world_queries.h"

namespace goc::game {

void SiteMask::reset(int width, int height) {
    w = std::max(0, width);
    h = std::max(0, height);
    bits.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
}

bool SiteMask::test(int x, int y) const {
    if (x < 0 || y < 0 || x >= w || y >= h) return false;
    return bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                static_cast<std::size_t>(x)] != 0;
}

void SiteMask::set(int x, int y) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
         static_cast<std::size_t>(x)] = 1;
}

void SiteMask::clear(int x, int y) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    bits[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
         static_cast<std::size_t>(x)] = 0;
}

bool SiteMask::empty() const {
    return std::none_of(bits.begin(), bits.end(), [](std::uint8_t b) { return b != 0; });
}

namespace {

const core::Cell* cell_at(const core::CityGrid& grid, int x, int y) {
    if (x < 0 || y < 0) return nullptr;
    return grid.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
}

const core::Cell* master_of(const core::CityGrid& grid, const core::Cell* c) {
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF)) {
        const core::Cell* m = grid.at(c->master_col, c->master_row);
        if (m) return m;
    }
    return c;
}

bool is_centre(int x, int y) { return x % 5 == 2 && y % 5 == 2; }

// 0x61FB40's occupier test on a master: the tag-30 command of the human
// (the recode's runner_gang binding), a tag-28 runner whose employer is the
// human (runner_entity), or the human's premises (retail's type-2 cell, its
// owner command installed through vt+0xAC, 0x4CD2E0 step 3).
bool master_held_by(const core::Cell& m, const std::vector<core::Entity>& ents, int human) {
    if (m.runner_gang == human) return true;
    if (m.runner_entity != 0) {
        const std::size_t i = static_cast<std::size_t>(m.runner_entity - 1);
        if (i < ents.size() && ents[i].gang == human) return true;
    }
    return m.premises && m.premises->owner_gang == human;
}

// 0x61F870 (vt+0x40) in {0, 1, 2, 7, 9} for a master nobody of the human's
// holds - the categories 0x5AC48E-0x5AC4A2 accept:
//  - type 1 (Lot): 2 when vacant (Cell::vacant, forced on a Lot by any
//    vt+0xD8 write), else 8; 8 for a block centre the human does not know;
//  - types 2 / 4 (premises): 2 or 9 when the human knows the cell, else 8;
//  - types 3 / 5 (businesses): 2 / 0 / 1, always in;
//  - type 6 (warehouse): 2 / 1, always in;
//  - type 7 (charity): 2 when vacant, else 5 (Cell::vacant);
//  - type 8: 6, type 10: 3 (out); type 9: 7 (in).
bool buy_category_ok(const core::CityGrid&, const core::Cell& m, int human) {
    switch (m.type) {
        case 1:
            return (!is_centre(m.fine_col, m.fine_row) || m.known_to(human)) && m.vacant;
        case 2:
        case 4:
            return m.known_to(human);
        case 3:
        case 5:
        case 6:
        case 9:
            return true;
        case 7:
            return m.vacant;
        default:
            return false;
    }
}

}  // namespace

bool buy_block_reach(const core::CityGrid& grid, int human, int fc, int fr) {
    if (human < 0 || human > 3 || fc < 0 || fr < 0) return false;
    const int W = static_cast<int>(grid.width());
    const int H = static_cast<int>(grid.height());
    const auto turf = [&](int bx, int by) {
        if (bx < 0 || by < 0 || bx >= W || by >= H) return false;
        const auto* cl =
            grid.block_claims(static_cast<std::uint32_t>(bx), static_cast<std::uint32_t>(by));
        return cl && (*cl)[static_cast<std::size_t>(human)] > 0;
    };
    const int x = fc / 5, y = fr / 5;
    if (turf(x, y)) return true;
    if (x > 2 && turf(x - 2, y)) return true;
    if (x > 1 && turf(x - 1, y)) return true;
    if (W - 2 > x && turf(x + 2, y)) return true;
    if (x < W - 1 && turf(x + 1, y)) return true;
    if (y > 2 && turf(x, y - 2)) return true;
    if (y > 1 && turf(x, y - 1)) return true;
    if (H - 2 > y && turf(x, y + 2)) return true;
    if (y < H - 1 && turf(x, y + 1)) return true;
    if (x > 1) {
        if (y > 1 && turf(x - 1, y - 1)) return true;
        if (y < H - 1 && turf(x - 1, y + 1)) return true;
    }
    if (x >= W - 1) return false;
    if (y > 1 && turf(x + 1, y - 1)) return true;
    return y < H - 1 && turf(x + 1, y + 1);
}

bool cell_held_by(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                  int x, int y, int human) {
    if (human < 0 || human > 3) return false;
    const core::Cell* c = cell_at(grid, x, y);
    if (!c || c->type < 1 || c->type > 10) return false;   // 0x61FB40 L7-L10
    const core::Cell* m = master_of(grid, c);              // 0x6B7880 / 0x6B7A90
    return m && master_held_by(*m, ents, human);
}

bool cell_vacant_held(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                      int x, int y, int human) {
    const core::Cell* c = cell_at(grid, x, y);
    // vt+0x40 == 2 needs the vacant flag (vt+0xDC); held, only a Lot carries
    // it (header): the holder's install (vt+0xD8 = 0x5274F0) forces it on a Lot,
    // so a held Lot always does (Cell::vacant is not re-read here). A
    // Lot hosting the recode's premises is no longer vacant.
    if (!c || c->type != 1 || (c->premises && c->premises->ill_type <= 14)) return false;
    // 0x61F870 case 1: a block-centre Lot the human does not know is
    // category 8. A held Lot is known in retail (header: the holder install
    // reveals it), so for a held Lot the knownness test always passes and the
    // recode's known_mask (which the shut-raze path leaves clear) is not read.
    return cell_held_by(grid, ents, x, y, human);
}

SetupSites build_setup_sites(const core::CityGrid& grid,
                             const std::vector<core::Entity>& ents, int human,
                             const std::array<std::uint8_t, 94>* walk_quads,
                             const std::vector<core::NewspaperOrg>* orgs) {
    SetupSites s;
    const int W = static_cast<int>(grid.fine_width());
    const int H = static_cast<int>(grid.fine_height());
    for (SiteMask* m : {&s.ill, &s.s1, &s.s3, &s.s8, &s.s9, &s.held, &s.exp, &s.buy,
                        &s.adjust, &s.patrol, &s.ambush, &s.go_to, &s.explore, &s.run,
                        &s.collect, &s.guard, &s.extort, &s.bribe, &s.smash, &s.assault,
                        &s.intimidate, &s.kill})
        m->reset(W, H);
    // 0x411F60: the default arm's plane, every bit (whatever the gang).
    s.full.reset(W, H);
    std::fill(s.full.bits.begin(), s.full.bits.end(), std::uint8_t{1});
    if (human < 0 || human > 3) return s;

    // S40 (.1): +0x2AC Bribe (0x5AB500 pseudocode L2043-L2258). Each
    // hit sets the cell's own bit (0x405420 on cell+4 / +5), then for a type
    // 1..10 cell its footprint (vt+0x70: the master and every part of it).
    const auto bribe_hit = [&](int x, int y) {
        const core::Cell* c = cell_at(grid, x, y);
        if (!c) return;
        s.bribe.set(x, y);
        if (c->type < 1 || c->type > 10) return;
        const core::Cell* m = master_of(grid, c);
        if (!m) return;
        s.bribe.set(m->fine_col, m->fine_row);
        const int bx = m->fine_col - m->fine_col % 5, by = m->fine_row - m->fine_row % 5;
        for (int yy = by; yy < by + 5; ++yy)
            for (int xx = bx; xx < bx + 5; ++xx) {
                const core::Cell* p = cell_at(grid, xx, yy);
                if (p && p->master_col == m->fine_col && p->master_row == m->fine_row)
                    s.bribe.set(xx, yy);
            }
    };
    const auto gbit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(human));
    // The city+0x4 walkers at their +0x3E / +0x3F home cell: the witness mark
    // (0x5DDC60), the tip mark (0x5A4720), or a church home (type 7, 0x55EBD0
    // == 1). The city+0x27C occupiers' juror mark (0x5A47E0) is read on the
    // same walk: the recode's jurors are tag-16 civilians (justice.cpp's pool,
    // a reduction of retail's tag-15 records). The home is the record's
    // +0x3E / +0x3F pair (Entity::home_col / home_row, loaded for every person).
    for (const core::Entity& e : ents) {
        if (e.kind != core::EntityKind::Person || e.raw_tag != 16 || !e.alive) continue;
        const int hx = e.home_col, hy = e.home_row;
        const bool marked = e.case_witness_mark == human + 1 || (e.tip_marks & gbit) != 0 ||
                            e.case_juror_mark == human + 1;
        const core::Cell* hc = cell_at(grid, hx, hy);
        const bool church = hc && hc->type == 7 &&
                            grid.charity_subkind(static_cast<std::uint32_t>(hx),
                                                 static_cast<std::uint32_t>(hy)) == 1;
        if (marked || church) bribe_hit(hx, hy);
    }
    // The tag-15 keepers with the tip mark, at their cell (the recode keeps the
    // keeper on the cell that carries his attitude pair).
    for (const core::Cell& c : grid.cells())
        if ((c.occ_tip_marks & gbit) != 0) bribe_hit(c.fine_col, c.fine_row);
    // Every newspaper org of city+0x44 at its +0x3E / +0x3F cell, no test. On the
    // stock data the actor's +0x3E / +0x3F byte pair equals its +0x04 / +0x06
    // position, which is the office Pos6 +0xCC / +0xCE
    // The recode's office cell.
    if (orgs)
        for (const core::NewspaperOrg& o : *orgs) bribe_hit(o.office_col, o.office_row);

    // U8-INFER (.3): the Ground area pages' planes. A master is
    // scanned only inside its block's inner 3x3 (the 0x5AB500 loops start at
    // bx*5+1 / by*5+1 and run three cells), passes the master check (0x408AEE:
    // the cell is its own master) and its footprint gets the bit (vt+0x70,
    // here every cell whose master it is). The type is the master's own.
    const auto inner = [](const core::Cell& m) {
        const int cx = m.fine_col % 5, cy = m.fine_row % 5;
        return cx >= 1 && cx <= 3 && cy >= 1 && cy <= 3;
    };
    const auto building = [](const core::Cell& m) { return m.type >= 1 && m.type <= 10; };
    // vt+0x64 0x61FBB0: types 1..10 and the racket owner (vt+0xB0 = 0x526560,
    // cell+0x30) is the local command - the recode's racket_gang.
    const auto protected_by = [&](const core::Cell& m) {
        return building(m) && m.racket_gang == human;
    };
    // Patrol's block gate (0x5AC8DE-0x5AC96D): a type 1..10 master of the
    // block's inner 3x3 that is held (vt+0x5C) or protected (vt+0x64).
    const int BW = W / 5, BH = H / 5;
    std::vector<std::uint8_t> patrol_block(static_cast<std::size_t>(BW) * BH, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const core::Cell* c = cell_at(grid, x, y);
            if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
            if (!inner(*c) || !building(*c) || x / 5 >= BW || y / 5 >= BH) continue;
            if (master_held_by(*c, ents, human) || protected_by(*c))
                patrol_block[static_cast<std::size_t>(y / 5) * BW + x / 5] = 1;
        }

    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const core::Cell* c = cell_at(grid, x, y);
            if (!c) continue;
            const core::Cell* m = master_of(grid, c);
            // +0x1DC (0x5AF407-0x5AF535): a type 1..10 master of the human's
            // and its footprint (vt+0x70).
            if (m && m->type >= 1 && m->type <= 10 && master_held_by(*m, ents, human))
                s.held.set(x, y);
            // S37: the whole-map arms (no inner 3x3 limit). Each sets the
            // master and its footprint (vt+0x70).
            if (m && building(*m)) {
                const bool held = master_held_by(*m, ents, human);
                // +0x1AC Guard (0x5ACE7F-0x5ACF88): a type 1..10 master the
                // human holds (vt+0x5C).
                if (held) s.guard.set(x, y);
                // +0x19C Run (0x5ACCC5-0x5ACDEA): types 2..10 (a Lot is out),
                // held, and not a type-2 premises of kind 10 (+84, the
                // Office).
                if (held && m->type >= 2 &&
                    !(m->type == 2 && m->premises && m->premises->ill_type == 10))
                    s.run.set(x, y);
                // +0xDC Extort (0x5ABDCC-0x5ABF14): not held, not protected
                // (vt+0x64), vt+0x40 (0x61F870, switched on cell+0x07, the
                // recode's kind_code) in {0, 1, 7}, and type (vt+0x20) not 6.
                // Category 0 / 1 is a kind 3 / 5 cell without the vacant flag
                // (Cell::vacant; a vacant one is 2, out); 7 is kind 9.
                const bool cat017 =
                    ((m->kind_code == 3 || m->kind_code == 5) && !m->vacant) || m->kind_code == 9;
                if (!held && !protected_by(*m) && cat017 && m->type != 6)
                    s.extort.set(x, y);
            }
            // +0x35C (0x5AF5E0-0x5AF727): a type-6 master of the human's
            // holding stock - any of 0x52CB30 / 0x52CCC0 / 0x52CE40 =
            // (u16 +0x64 / +0x66 / +0x68 + 99) / 100 non-zero - and its
            // footprint.
            if (m && m->type == 6 && master_held_by(*m, ents, human) &&
                (m->biz_stock_liquor > 0 || m->biz_stock_stolen > 0 || m->biz_stock_cfeit > 0))
                s.exp.set(x, y);
            // +0xFC (0x5AC3ED-0x5AC52E): a type 1..10 master. A held cell
            // passes only when vt+0x50 holds and the human does not know it
            // (L4570-L4584); every holder install reveals the cell (0x525710
            // case 0x1C / 0x1E -> vt+0x94), so no held cell passes. Then
            // vt+0x40 in {0, 1, 2, 7, 9} and 0x5B05E0's block reach; the bit
            // goes on the master and its footprint (vt+0x70).
            if (m && m->type >= 1 && m->type <= 10 && !master_held_by(*m, ents, human) &&
                buy_category_ok(grid, *m, human) &&
                buy_block_reach(grid, human, m->fine_col, m->fine_row))
                s.buy.set(x, y);
            if (m && inner(*m) && building(*m)) {
                const int bx = m->fine_col / 5, by = m->fine_row / 5;
                // +0x34C Adjust Protection (0x5ABC32-0x5ABCA8): protected
                // (vt+0x64), not held (vt+0x5C), and vt+0x88 bit 8 clear (the
                // order flag word: Collect's refused bit). No knownness test.
                // The same predicate as Collect's +0xBC (0x5AB86A-0x5ABB04).
                if (protected_by(*m) && !master_held_by(*m, ents, human) &&
                    (m->order_flags & 8u) == 0) {
                    s.adjust.set(x, y);
                    // S37: +0xBC Collect (0x5AB8A5-0x5ABAFB) passes a block
                    // whose inner 3x3 holds one master of this predicate, then
                    // sets every inner master of it: the same set.
                    s.collect.set(x, y);
                }
                // +0x16C Patrol (0x5AC9B3-0x5ACA2C): every type 1..10 master
                // of a block that passed the gate; no further test.
                if (bx < BW && by < BH && patrol_block[static_cast<std::size_t>(by) * BW + bx])
                    s.patrol.set(x, y);
                // +0x15C Ambush (0x5AC6D6-0x5AC74F): every type 1..10 master
                // (its block gate passes on the same master).
                s.ambush.set(x, y);
                // +0x9C Explore (0x5AB6DB-0x5AB755): types 1..9 (0xA and >= 0xB
                // rejected) that the local gang does not know (vt+0x90). No
                // order-flag test (the executor's 0x4D8EA0 kind 0xC has one).
                if (m->type <= 9 && !m->known_to(human)) s.explore.set(x, y);
            }
            // +0x18C Go To (0x5ACBA8-0x5ACC18): the whole map, every cell
            // passing 0x609060 - type 0, cell+0x28 bit 0, cell+0x29 != 54,
            // and a nonzero quadrant row game[0x1220 + 4 * shape]. No master
            // check; ground has no footprint.
            if (walk_quads && c->type == 0 && (c->attr & 1u) != 0 && c->shape != 54 &&
                c->shape < walk_quads->size() && (*walk_quads)[c->shape] != 0)
                s.go_to.set(x, y);
            // +0x10C / +0x11C (0x5AF7F4-0x5AF8C7).
            if (cell_vacant_held(grid, ents, x, y, human)) {
                if (is_centre(x, y))
                    s.ill.set(x, y);
                else
                    s.s1.set(x, y);
            }
        }

    // (NIBBLES-40.2): the four planes that read the +0x40 nibbles. Each
    // walks every cell; a type 1..10 cell the human does not hold (vt+0x20, vt+0x5C; a part
    // forwards to its master) takes its master's cell terms and then the persons on its
    // occupant chain (0x61EF40 / 0x61EF60 on cell+0x20); either sets the bit only when the
    // cell is its own master (0x408AEE), then its footprint (vt+0x70).
    //  - category: 0x61F870 (vt+0x40) on the master's kind byte (cell+0x07);
    //  - the occupier (vt+0xA8): a tag-28 front (runner_entity), the gang host (the tag-30
    //    command: runner_gang or the premises' owner) or the tag-15 keeper (Cell::occupied).
    //    Its marks: 0x401A2D = 0x5A47E0 (+0x24 & 0x7000000 == (g + 1) << 24, the juror mark)
    //    and 0x405213 = 0x5A4720 (+0x24 bit 20 + g, the tip mark). A keeper carries the tip
    //    mark on its cell (Cell::occ_tip_marks) and never the juror mark (the recode's jurors
    //    are tag-16 civilians, as the Bribe arm above); a front reads his own Entity marks.
    //    REDUCTION: a gang host (the command) reads no mark (the recode keeps no command
    //    object on the cell; neither mark has a writer on a command);
    //  - vt+0x50 = 0x61FAD0: the occupier is a tag-28 / 29 / 31 man of another command or
    //    a tag-30 command not the human's; vt+0x54 = 0x61FCE0: the racket owner (vt+0xB0)
    //    has a gang (+0xF8) other than the human's (city+0x505);
    //  - the occupant chain: the on-map living persons whose cell resolves to this master
    //    (0x664D50, the object a person stands in; search_object in order_system.cpp). Tag
    //    tests on Entity::raw_tag; 0x404C32 = 0x461600 (+0x84 bits 8..11, identity known to
    //    g); 0x406B68 = 0x5DDC60 (the D.A. witness mark, Entity::case_witness_mark).
    {
        const auto category = [&](const core::Cell& m) {
            switch (m.kind_code) {
                case 1:
                    if (is_centre(m.fine_col, m.fine_row) && !m.known_to(human)) return 8;
                    return m.vacant ? 2 : 8;
                case 2:
                case 4:
                    return m.known_to(human) ? (m.vacant ? 2 : 9) : 8;
                case 3:
                case 5:
                    return m.vacant ? 2 : (m.biz_kind >= 0x75 ? 1 : 0);
                case 6: return m.vacant ? 2 : 1;
                case 7: return m.vacant ? 2 : 5;
                case 8: return 6;
                case 9: return 7;
                case 10: return 3;
                default: return 8;
            }
        };
        struct Occ {
            bool any = false;      // vt+0xA8 != 0
            bool marked = false;   // 0x401A2D || 0x405213
            bool rival = false;    // vt+0x50
        };
        const auto occupier = [&](const core::Cell& m) {
            Occ o;
            int g = m.runner_gang;
            if (g < 0 && m.premises && m.premises->ill_type <= 14) g = m.premises->owner_gang;
            if (g >= 0) {
                o.any = true;
                const std::size_t i = static_cast<std::size_t>(m.runner_entity) - 1;
                if (m.runner_entity != 0 && i < ents.size() && ents[i].alive && ents[i].gang >= 0) {
                    const core::Entity& f = ents[i];
                    o.marked = f.case_juror_mark == human + 1 || ((f.tip_marks >> human) & 1u) != 0;
                    o.rival = f.gang != human;
                } else {
                    o.rival = g != human;
                }
            } else if (m.occupied) {
                o.any = true;
                o.marked = ((m.occ_tip_marks >> human) & 1u) != 0;
            }
            return o;
        };
        const auto rival_protected = [&](const core::Cell& m) {
            return m.racket_gang >= 0 && m.racket_gang != human;
        };
        const auto paint = [&](SiteMask& plane, const core::Cell& m) {
            plane.set(m.fine_col, m.fine_row);
            const int bx = m.fine_col - m.fine_col % 5, by = m.fine_row - m.fine_row % 5;
            for (int yy = by; yy < by + 5; ++yy)
                for (int xx = bx; xx < bx + 5; ++xx) {
                    const core::Cell* p = cell_at(grid, xx, yy);
                    if (p && p->master_col == m.fine_col && p->master_row == m.fine_row)
                        plane.set(xx, yy);
                }
        };
        // The occupant chains: each person on map, alive, by the master he stands in.
        std::vector<std::vector<std::size_t>> chain(static_cast<std::size_t>(W) * H);
        for (std::size_t i = 0; i < ents.size(); ++i) {
            const core::Entity& e = ents[i];
            if (e.kind != core::EntityKind::Person || !e.alive || !e.on_map()) continue;
            const core::Cell* pm = master_of(grid, cell_at(grid, e.fine_col, e.fine_row));
            if (!pm || pm->type < 1 || pm->type > 10) continue;
            chain[static_cast<std::size_t>(pm->fine_row) * W + pm->fine_col].push_back(i);
        }
        const auto witness_or_tip = [&](const core::Entity& e) {
            return e.case_witness_mark == human + 1 || ((e.tip_marks >> human) & 1u) != 0;
        };
        const auto known_rival_man = [&](const core::Entity& e) {   // tags 26..31
            return e.raw_tag >= 26 && e.raw_tag <= 31 && e.gang != human &&
                   e.identity_known_to(human);
        };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const core::Cell* c = cell_at(grid, x, y);
                // A part's terms are its master's, and only a master sets a bit (0x408AEE).
                if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
                const core::Cell& m = *c;
                if (m.type < 1 || m.type > 10 || master_held_by(m, ents, human)) continue;
                const int cat = category(m);
                const Occ o = occupier(m);
                const int nib = core::gang_nibble(m, human);
                const bool known = m.known_to(human);
                const bool rr = known && (o.rival || rival_protected(m));
                const bool paper = cat == 1 && m.type == 3 && m.biz_kind == 0x8B;   // vt+0x12C
                const int sub8 = m.civic_kind;   // 0x6FD860, the type-8 +0x44 byte
                const int sub7 = grid.charity_subkind(m.fine_col, m.fine_row);   // 0x55EBD0
                const bool c017 = cat < 2 || cat == 7;
                const auto& men = chain[static_cast<std::size_t>(y) * W + x];
                {   // +0xEC (0x5AC035-0x5AC17B, persons 0x5AC1C7-0x5AC2E3)
                    bool lit = false;
                    if (c017) lit = (o.any && (o.marked || nib == 2)) || rr;
                    else if (cat == 9) lit = known;
                    else if (cat == 6) lit = sub8 == 0 || sub8 == 7 || sub8 == 1 || sub8 == 3;
                    for (const std::size_t i : men) {
                        const int t = ents[i].raw_tag;
                        if ((t >= 19 && t <= 22) || (t >= 32 && t <= 34) ||
                            (known_rival_man(ents[i]) && known))
                            lit = true;
                    }
                    if (lit) paint(s.smash, m);
                }
                // +0x1BC Assault and +0x31C Kill share the person arm (tags 16 / 36 with the
                // witness or tip mark; 19..22, 25, 32..35; known rival men 26..31), whose hit
                // on a type-2 cell needs the cell known (vt+0x90).
                bool men_ak = false;
                for (const std::size_t i : men) {
                    const core::Entity& e = ents[i];
                    const int t = e.raw_tag;
                    if (((t == 16 || t == 36) && witness_or_tip(e)) || (t >= 19 && t <= 22) ||
                        t == 25 || (t >= 32 && t <= 35) || known_rival_man(e))
                        men_ak = true;
                }
                if (men_ak && m.type == 2 && !known) men_ak = false;
                {   // +0x1BC (pseudocode L1636-L1700)
                    bool lit = false;
                    if (c017) lit = (o.any && (o.marked || nib != 0 || paper)) || rr;
                    else if (cat == 6) lit = sub8 == 0 || sub8 == 7 || sub8 == 3;
                    if (lit || men_ak) paint(s.assault, m);
                }
                {   // +0x31C (pseudocode L2930-L2995)
                    bool lit = false;
                    if (c017 || (cat == 5 && sub7 == 0))
                        lit = (o.any && (o.marked || nib == 2 || paper)) || rr;
                    else if (cat == 6) lit = sub8 == 0 || sub8 == 1 || sub8 == 7 || sub8 == 3;
                    if (lit || men_ak) paint(s.kill, m);
                }
                {   // +0x1CC Intimidate (pseudocode L1840-L1900): no knownness term; the
                    // occupier tag-35 term (a jail site) has no recode occupier. Persons: tag
                    // 16 with the witness or tip mark; 24, 25, 35.
                    bool lit = false;
                    if (c017) lit = o.any && (o.marked || nib != 0 || paper);
                    else if (cat == 5) lit = sub7 != 2;
                    for (const std::size_t i : men) {
                        const core::Entity& e = ents[i];
                        const int t = e.raw_tag;
                        if ((t == 16 && witness_or_tip(e)) || t == 24 || t == 25 || t == 35)
                            lit = true;
                    }
                    if (lit) paint(s.intimidate, m);
                }
            }
    }

    // 0x5AF9B0, first pass: size 3 = three in a row of +0x11C through a
    // block's centre line (the inner ring's edge rows and columns).
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (!s.s1.test(x, y)) continue;
            const int cx = x % 5, cy = y % 5;
            if (cx == 2 && (cy == 1 || cy == 3) && s.s1.test(x - 1, y) && s.s1.test(x + 1, y)) {
                s.s3.set(x - 1, y);
                s.s3.set(x, y);
                s.s3.set(x + 1, y);
            }
            if ((cx == 1 || cx == 3) && cy == 2 && s.s1.test(x, y - 1) && s.s1.test(x, y + 1)) {
                s.s3.set(x, y - 1);
                s.s3.set(x, y);
                s.s3.set(x, y + 1);
            }
        }
    // Second pass, per block centre (j, v): size 8 = the ring when its four
    // corners are in +0x12C; size 9 = the ring plus the centre when the centre
    // is in +0x10C. Then the centre leaves +0x10C when none of its eight
    // neighbours is in +0x1DC.
    for (int v = 2; v < H; v += 5)
        for (int j = 2; j < W; j += 5) {
            if (s.s3.test(j - 1, v - 1) && s.s3.test(j + 1, v - 1) && s.s3.test(j - 1, v + 1) &&
                s.s3.test(j + 1, v + 1)) {
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if (dx != 0 || dy != 0) s.s8.set(j + dx, v + dy);
                if (s.ill.test(j, v))
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) s.s9.set(j + dx, v + dy);
            }
            if (s.ill.test(j, v)) {
                bool any = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if ((dx != 0 || dy != 0) && s.held.test(j + dx, v + dy)) any = true;
                if (!any) s.ill.clear(j, v);
            }
        }
    return s;
}

const SiteMask* ground_page_plane(const SetupSites& s, int kind) {
    switch (kind) {
        case 0x05: return &s.adjust;
        case 0x0E: return &s.patrol;
        case 0x17: return &s.ambush;
        case 0x00: return &s.go_to;
        case 0x0C: return &s.explore;
        case 0x07: return &s.collect;   // S37: page 4 (0x5B1D70 case 4, +0xBC)
        case 0x02: return &s.run;       // S40: page 3 (0x5B1D70 case 3, +0x19C)
        case 0x01: return &s.guard;     // S40: page 8 (0x5B1D70 case 8, +0x1AC)
        default: return nullptr;
    }
}

const SiteMask* target_page_plane(const SetupSites& s, int kind) {
    switch (kind) {
        case 0x1B:   // Smash Up (page 18, 0x5B1D70 case 0x12)
        case 0x1C:   // Torch (page 20, case 0x14)
        case 0x19:   // Bomb (page 21, case 0x15)
            return &s.smash;
        case 0x18: return &s.assault;      // page 19
        case 0x13: return &s.intimidate;   // page 14
        case 0x1A: return &s.kill;         // page 22
        default: return nullptr;
    }
}

StripCover strip_cover_of(const SetupSites& s) {
    StripCover c;
    // 0x5AB27F-0x5AB2C9: item 1 is 2 when all five masks are empty.
    c.setup_covered = s.ill.empty() && s.s1.empty() && s.s3.empty() && s.s8.empty() &&
                      s.s9.empty();
    // 0x5AB344-0x5AB365: item 5 is 2 when +0x35C is empty.
    c.export_covered = s.exp.empty();
    // 0x5AB25E-0x5AB271: item 0 is 2 when +0xFC is empty and +0x58C is 0.
    c.buy_covered = s.buy.empty();
    // S37: the planes' covers (header; 0x5AB2BA-0x5AB438).
    c.run_covered = s.run.empty();
    c.collect_covered = s.collect.empty();
    c.adjust_covered = s.adjust.empty();
    c.guard_covered = s.guard.empty();
    c.patrol_covered = s.patrol.empty();
    c.explore_covered = s.explore.empty();
    c.intimidate_covered = s.extort.empty();
    // S40: 0x5AB3DA-0x5AB408, +0x37C is 2 when +0x2AC is empty and +0x5D4 is 0
    // (the arm's list gets an entry with every hit, 0x407A13).
    c.bribe_covered = s.bribe.empty();
    // 0x5AB46D-0x5AB4F4: the cap 1 / 3 / 8 / 9 from the non-empty size masks,
    // the last hit wins (0 from 0x5A9CE0 otherwise); illegal = +0x10C.
    if (!s.s1.empty()) c.size_cap = 1;
    if (!s.s3.empty()) c.size_cap = 3;
    if (!s.s8.empty()) c.size_cap = 8;
    if (!s.s9.empty()) c.size_cap = 9;
    c.illegal = !s.ill.empty();
    return c;
}

bool strip_item_covered(const StripCover& c, int cat, int item) {
    switch (cat) {
        case 0:
            switch (item) {
                case kStripItemBuy: return c.buy_covered;
                case kStripItemSetUp: return c.setup_covered;
                case kStripItemRun: return c.run_covered;
                case kStripItemCollect: return c.collect_covered;
                case kStripItemAdjust: return c.adjust_covered;
                case kStripItemExport: return c.export_covered;
                default: return false;
            }
        case 1:
            switch (item) {
                case kStripItemGuard: return c.guard_covered;
                case kStripItemPatrol: return c.patrol_covered;
                case kStripItemExplore: return c.explore_covered;
                default: return false;
            }
        case 2:
            if (item == kStripItemBribe) return c.bribe_covered;
            return item == kStripItemIntimidate && c.intimidate_covered;
        default:
            return false;
    }
}

const SiteMask* setup_row_mask(const SetupSites& s, int mode, int size) {
    // 0x542540 L13-L34: the size class first, then a mode-2 row takes +0x10C
    // (0x5AAE30(0)). 0x4121D0 copies, so the last copy is the mask.
    // (SETUP-MASK-DEFAULT): the default arm 0x403260 = 0x5AAD00 (`add ecx, 5Ch`,
    // so +0x2E08) -> 0x411F60 fills the plane with 0xFF: every cell passes.
    if (mode == 2) return &s.ill;
    switch (size) {
        case 1: return &s.s1;
        case 3: return &s.s3;
        case 8: return &s.s8;
        case 9: return &s.s9;
        default: return &s.full;
    }
}

bool setup_front(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                 int human, int fc, int fr, int* out_fc, int* out_fr) {
    // 0x69DAB0 L27-L37: N, NE, E, SE, S, SW, W, NW (0x69D920's bit order).
    static constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    int bits = 0, n = 0, masters = 0;
    for (int k = 0; k < 8; ++k) {
        const int x = fc + kDx[k], y = fr + kDy[k];
        if (!cell_held_by(grid, ents, x, y, human)) continue;   // vt+0x5C
        bits |= 1 << k;
        ++n;
        // L45-L50: a type 3 / 9 cell whose master link (vt+0x11C) is 0.
        const core::Cell* c = cell_at(grid, x, y);
        if (c && (c->type == 3 || c->type == 9) && c->master_col == 0xFFFF &&
            c->master_row == 0xFFFF)
            ++masters;
    }
    if (n == 0) return false;
    int pick = -1;
    if (n == 1 || masters == 1) {
        for (int k = 0; k < 8; ++k)   // L60-L75: the highest set bit
            if (bits & (1 << k)) pick = k;
    } else {
        for (int k = 7; k >= 0; --k)   // REDUCTION: the chooser's first row
            if (bits & (1 << k)) pick = k;
    }
    if (out_fc) *out_fc = fc + kDx[pick];
    if (out_fr) *out_fr = fr + kDy[pick];
    return true;
}

const StripCover& StripCoverCache::refresh(const core::World& w) {
    if (valid && week == w.week()) return cover;
    valid = true;
    week = w.week();
    sites = w.grid() ? build_setup_sites(*w.grid(), w.entities().all(), human_gang_idx(w),
                                         &w.movement().walk_quad_rows(), &w.newspaper_orgs())
                     : SetupSites{};
    cover = strip_cover_of(sites);
    return cover;
}

void StripCoverCache::note_setup_booked(int fc, int fr) {
    if (valid && is_centre(fc, fr) && sites.ill.test(fc, fr)) sites.ill.clear(fc, fr);
}

}  // namespace goc::game
