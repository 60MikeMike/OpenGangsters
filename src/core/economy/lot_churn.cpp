#include "core/economy/lot_churn.h"
#include "core/map/gang_host.h"   // S41: the 0x525710 teardown / install claim steps

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace goc::core {
namespace {

// Churn-mask master test (§3.1): unlinked type-3/9 only. Type-5 (HQ-family)
// cells are NOT processed by the block churn — never money-ticked, never
// demolished here (17_lot_dev §6-5); their weekly money runs through the
// premises-state family instead.
bool is_master_biz(const Cell& c) {
    return (c.type == 3 || c.type == 9) &&
           c.master_col == 0xFFFF && c.master_row == 0xFFFF;
}

// A master that carries a gang's illegal premises (the recode's
// overlay). Retail keeps a premises in a type-2 cell of its own, which the
// churn never demolishes: 0x5511A0 case 1 runs its money and nothing else,
// and the line and block builders 0x54FA60 take Lots and type-3/9 masters
// only. CHOICE (retail has no cell that is both): the churn treats a
// premises-bearing master as the premises cell it stands for. It is not
// demolished on a negative till, is not the deletable master of a size-3
// line, and makes a block's inner ring unclearable. It used to be razed like
// any broke business, and the premises rode the vacant Lot with no host
// (still in the illegal table, back inside whatever was built there next).
// The owner's Shut Down removes the premises first
// (World::weekly_raze_pass) and the fire ruins reset it.
bool hosts_premises(const Cell& c) {
    return c.premises.has_value() && c.premises->ill_type <= 14;
}

// §4 demand test: (CC << 15) / (NP + 32) > 0x8000  <=>  CC >= NP + 33.
bool demand_ok(const data::EconRecord& r) {
    const long long num = static_cast<long long>(r.city_capacity) << 15;
    const long long den = static_cast<long long>(r.number_present) + 32;
    if (den == 0) return false;
    return num / den > 0x8000;
}

// Reset a cell back to a vacant Lot (§7 footprint conversion). The old
// appearance stack is kept whole under the mask (below).
void to_lot(CityGrid& grid, Cell& c, std::uint8_t inherited_timer) {
    c.type = 1;
    c.kind_code = 1;
    c.cls = CellClass::Lot;
    c.master_col = 0xFFFF;
    c.master_row = 0xFFFF;
    c.biz_kind = 0x80;
    c.biz_profit = 0;
    c.biz_till = 0;
    c.biz_trend = 8;
    c.biz_size = 100;
    c.biz_weeks_owned = 0;
    c.biz_stock_liquor = 0;
    c.biz_stock_stolen = 0;
    c.biz_stock_cfeit = 0;
    c.biz_prot_demand = 0;
    // teardown: demolition removes the racket marker / gang runner
    // — the departing gangs' knownness bits drop (Cell_SetOccupier teardown
    // arm, THE only clear). Everyone else's bits survive the churn and ride
    // into the redevelopment (the 0x527CE0 rebuild copy: known_mask is
    // deliberately NOT reset by to_lot/init_master).
    if (c.racket_gang >= 0) conceal_cell_from_gang(c, c.racket_gang);
    if (c.runner_gang >= 0) conceal_cell_from_gang(c, c.runner_gang);
    c.racket_gang = -1;
    c.racket_level = 0;
    c.runner_gang = -1;
    c.runner_entity = 0;
    c.occupied = 0;
    c.closed_weeks = inherited_timer;
    // Each new Lot of the churn demolition 0x550A70 and of the raze 0x557AF0 takes
    // vt+0xD8(1), the vacant flag (forced on a Lot by 0x5274F0 anyway).
    set_vacant(c, true);
    // A booked shut / sell dies with the building: FLAG-100 the booking's raze
    // (0x80) and sale (0x200) bits (Cell::pending_disposal()).
    c.order_flags = static_cast<std::uint16_t>(c.order_flags & ~0x280u);
    // Occupier-attitude channels die with the occupier (SG5-02 root cause
    // #3, wave 6): the demolished shop's tag-15 keeper is gone, and a later
    // develop on this lot opens with a NEW shopkeeper — neutral channels.
    // Leaving the old bytes made the lot carry invisible live state that
    // only MASTER cells serialize: the timeline that kept playing developed
    // the lot with its extortion-era residue while a reloaded world
    // developed it with the scenario-fresh bytes, silently forking the
    // whole post-rollover week (the round-5 busy-world save divergence).
    // save_state.cpp's churn replay applies the same reset on load.
    for (int g = 0; g < 4; ++g) {
        c.occ_hostility[g] = 128;
        c.occ_fear[g] = 128;
    }
    c.occ_tip_marks = 0;   // S40: the keeper's +0x24 marks die with him (0x5A1580)
    c.biz_backlog = 0;
    // (055/00550A70.txt L130-145): the new Lot is a COPY
    // of the old cell (0x527A20 -> 0x61FEC0, the 0x7264F0 deep copy of the
    // appearance stack: count, recIds, lifts, +0x0C/+0x0E/+0x10, mask), so
    // the demolished building's whole stack is kept; then 0x7265D0(ls,
    // vt+0xC8() == 3) rewrites the mask: every level bit when the damage
    // state (+0x38 & 7, works_state) is 3, else bit 0 only — the 537 ground
    // slab (map+0x80C) back-fills level 0 under the old upper floors.
    set_under_works_mask(c, c.works_state == 3);   // the 0x7265D0 port
    grid.log_churn(grid.cell_index_of(c));
}

// Every cell a develop writes is a FRESH object in retail. The
// builder 0x54FA60 destroys the Lot and constructs the new cell (the
// business ctor 0x626520 over the base ctor 0x523FD0, which zeroes the +0x34
// timer, the +0x35 works weeks and the +0x38 state bits); nothing of the
// Lot's works machine is copied. A ruins Lot keeps its burn (0x557AF0), and
// a blaze of five weeks or more outlasts the 4-week rubble cooldown: the
// port carried it into the new business, which the fire pre-pass burned
// down again in the same rollover (the churn's gate, 0x5511A0 case 0, reads
// the timer and the occupier only).
void fresh_works(Cell& c) {
    c.vacant = false;   // 0x523FD0 also clears +0x28 bit 4 (the vacant flag)
    c.works_weeks = 0;
    c.works_state = 0;
    c.works_funded = false;
    c.works_marked = false;
    c.works_pool = 0;
    c.fire_flags = 0;
}

// §5.1 business master init (sub_6268D0 sim fields; the caller rolls the
// appearance when a registry is supplied — vt+0x1C(3, kind, 2, 2) order).
void init_master(CityGrid& grid, data::EconState& st, Cell& c, int kind,
                 IRng& rng) {
    c.type = 3;
    c.kind_code = 3;
    c.cls = CellClass::Business;
    c.master_col = 0xFFFF;
    c.master_row = 0xFFFF;
    c.biz_kind = static_cast<std::uint8_t>(kind);
    c.closed_weeks = 0;
    fresh_works(c);
    // FLAG-100: 0x6268D0 sets the operational bit (`BYTE1(flags) |= 1`).
    c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x100);
    auto& rec = st.records[static_cast<std::size_t>(kind)];
    rec.number_present += 64;                       // the build-side mutation
    const int aux = static_cast<int>(rng.next_u32() % 81u) + 10;   // rand(0x1A3)
    c.biz_till = aux * rec.float_max / 100;
    c.biz_size = static_cast<std::uint8_t>(rng.next_u32() % 41u + 80);  // rand(0x1A5)
    c.biz_trend = 1;                                // ResetMoneyState +0x50 = 1
    c.biz_profit = 0;
    c.biz_weeks_owned = 0;
    c.biz_stock_liquor = 0;
    c.biz_stock_stolen = 0;
    c.biz_stock_cfeit = 0;
    c.biz_prot_demand = 0;
    // Fresh develops open staffed: the build path ensures a shopkeeper
    // occupier (0x58E9A0 family) — without one the money tick would gate off.
    c.occupied = 1;
    grid.log_churn(grid.cell_index_of(c));
}

// "bought land never develops" is the churn's test on the Lot it
// starts from (0x5511A0 case 0: timer 0 and no occupier, vt+0xA8). The other
// Lots a size-3 line or a size-8/9 block build takes are tested for type and
// timer only (0x54FA60), destroyed and replaced by fresh objects: retail
// does build over a neighbour's bought Lot, and nobody owns the result. The
// port kept the Lot's gang binding through the build, so the gang found
// itself running (and paying for) a business or a warehouse it never set up.
// The departing owner's knownness bit drops with the binding, as in to_lot.
void release_land(Cell& c) {
    if (c.runner_gang >= 0) conceal_cell_from_gang(c, c.runner_gang);
    c.runner_gang = -1;
    c.runner_entity = 0;
}

// §5 zone recolor after a commercial build: outside 15..18 -> random 15..18.
void recolor_zone(CityGrid& grid, std::size_t blk, IRng& rng) {
    const std::uint32_t z = grid.block_zone(blk);
    if (z < 15 || z > 18)
        grid.set_block_zone(blk, (rng.next_u32() & 3u) + 15u);
}

// W20-2 — §5 Size 8/9 (@0x5503E6): the landmark / industrial-ring /
// warehouse / residential block builders (2.4/2.5/12.8; W19-8
// confirmed real-open). The retail builder is a citygen-scale block stamper:
// clear the inner ring, stamp the family estate, rewrite the zone. Looks
// come from the same builddef categories the generated-city builders use
// (cat 3 = business master def, cat 11 = generic landmark defs, cat 9 =
// tenements, cat 8 = civic/shed) through the 0x726C40 port. The
// 0x552170/0x551600 industrial 7-part PATTERN TABLES are TRANSCRIBED and
// live the old citygen-estate stand-in is retired.
// Returns false when the inner ring cannot be cleared (a linked part of an
// outside master / civic cell — the retail entry guard is cell types 1..10).
// UI-SETUP-B (3): `order` = the Set Up order's industrial arm,
// 0x556110 case 3 with kind >= grp1start (@0x556330-0x5563D8): no
// clearability test, the nine inner cells are destroyed (vt+0xAC(0), no NP
// bookkeeping) and the zone set to 58 (`this[25] = 58`) before the family arm.
bool build_large(CityGrid& grid, data::EconState& st, std::size_t blk,
                 int kind, IRng& rng, const AppearanceRegistry* reg,
                 bool order = false) {
    const bool synth = reg && reg->valid();
    const int g1s = static_cast<int>(st.group_starts[1]);
    const int g2s = static_cast<int>(st.group_starts[2]);
    const int g4s = static_cast<int>(st.group_starts[4]);
    const int g7s = static_cast<int>(st.group_starts[7]);
    // (a, b) = (col, row) like retail's column-major ring/estate tables; the
    // recode grid is row-major, so the slot is 5*row + col.
    const auto cell_at = [&](int a, int b) -> Cell& {
        return grid.cell_at_slot(blk, 5 * b + a);
    };

    if (order) {
        for (int a = 1; a <= 3; ++a)
            for (int b = 1; b <= 3; ++b) {
                Cell& c = cell_at(a, b);
                release_land(c);
                if (c.type != 1) to_lot(grid, c, 0);
                c.closed_weeks = 0;
            }
    }
    // Clearability precheck (retail guard: target types 1..10; one existing
    // master tracked): every inner cell must be a Lot, an unlinked type-3/9
    // master (demolished with NP bookkeeping), or a part LINKED to an inner
    // master (razed with it).
    for (int a = 1; a <= 3 && !order; ++a)
        for (int b = 1; b <= 3; ++b) {
            const Cell& c = cell_at(a, b);
            if (c.type == 1 || (is_master_biz(c) && !hosts_premises(c)))
                continue;   // A premises host is not clearable
            if ((c.type == 3 || c.type == 9) && c.master_col != 0xFFFF) {
                // Linked part: its master must sit inside this ring.
                const Cell* m = grid.at(c.master_col, c.master_row);
                if (m && grid.cell_index_of(*m) / 25 == blk) continue;
            }
            return false;
        }
    // Clear: demolish inner masters (NP -= 64 + footprint -> Lots), then
    // every leftover non-Lot in the ring; zone := 58 for the build window
    // (@0x5504B8), the family arm writes the final zone below.
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            Cell& c = cell_at(a, b);
            if (is_master_biz(c))
                demolish_master(grid, st, blk * 25 +
                                              static_cast<std::size_t>(5 * b + a));
        }
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            Cell& c = cell_at(a, b);
            if (c.type != 1) to_lot(grid, c, 0);
            c.closed_weeks = 0;
            release_land(c);   // The ring's Lots, whoever holds them
        }
    const std::uint32_t old_zone = grid.block_zone(blk);
    grid.set_block_zone(blk, 58);

    // Shared estate stamp: master + 7 secondaries + centre Lot (the citygen
    // 3x3 shape). `sdef` = the cat-11 landmark def for the corner cells;
    // the edge-centre cells fresh-roll the master's cat-3 def.
    const auto stamp_estate = [&](int mkind, int ma, int mb, int sdef,
                                  int master_type) {
        Cell& m = cell_at(ma, mb);
        init_master(grid, st, m, mkind, rng);
        if (master_type == 9) {
            m.type = 9;
            m.kind_code = 9;
            m.cls = CellClass::Variant9;
        }
        if (synth) {
            if (master_type == 9)
                generate_level_stack(m, 9,
                                     static_cast<int>(rng.next_u32() & 3u), 2,
                                     2, nullptr, *reg, rng);
            else
                generate_level_stack(m, 3, mkind, 2, 2, nullptr, *reg, rng);
        }
        for (int a = 1; a <= 3; ++a)
            for (int b = 1; b <= 3; ++b) {
                if (a == 2 && b == 2 && !(ma == 2 && mb == 2)) continue;
                if (a == ma && b == mb) continue;
                Cell& c = cell_at(a, b);
                c.type = static_cast<std::uint8_t>(master_type);
                c.kind_code = 3;   // stock: secondaries carry cid 3
                c.cls = CellClass::BusinessB;
                c.master_col = m.fine_col;
                c.master_row = m.fine_row;
                c.biz_kind = 0x80;
                c.closed_weeks = 0;
                fresh_works(c);
                if (synth) {
                    if (master_type == 9)
                        generate_level_stack(
                            c, 9, static_cast<int>(rng.next_u32() & 3u), 2, 2,
                            nullptr, *reg, rng);
                    else if (a == 2 || b == 2)   // edge-centre cross: master
                                                 // look; corners: landmark
                                                 // (block-symmetric, stock)
                        generate_level_stack(c, 3, mkind, 2, 2, nullptr, *reg,
                                             rng);
                    else
                        generate_level_stack(c, 11, sdef, 2, 2, nullptr, *reg,
                                             rng);
                }
                grid.log_churn(grid.cell_index_of(c));
            }
    };

    // The 0x552170/0x551600 industrial RING stamper — the 7-part
    // pattern tables are now TRANSCRIBED. Retail builds
    // 9/9 inner cells: master at a ring corner, 7 linked parts walking the
    // ring, and the CENTRE as an 8th linked part (no centre Lot in the
    // industrial family — the W20-2 estate stand-in kept one). Looks are
    // 0x726C40 rolls (cat, def, middles, attic, master-copy): cat-11 defs
    // 23 (side shed) / 24 (gate) / 25 (wall, master-paired) / 22 (the
    // radio TOWER), cat-3 = the kind's own row, cat-6 def 0 = the open
    // yard, centre cat-13 def 0 (or the wall look on kind 139 / pattern
    // 3). `dir` = ring walk direction (radio rolls ±1; the ring always
    // +1); `mid` = master middle count (patterns 2/4/5 build taller).
    struct RingLook { int cat, def, middles, attic; bool match; };
    static const int kRing[8][2] = {{1, 1}, {2, 1}, {3, 1}, {3, 2},
                                    {3, 3}, {2, 3}, {1, 3}, {1, 2}};
    const auto stamp_ring = [&](int mkind, int corner, int dir, int mid,
                                int attic, const auto& look_for,
                                const RingLook& centre_look) {
        Cell& m = cell_at(kRing[corner & 7][0], kRing[corner & 7][1]);
        init_master(grid, st, m, mkind, rng);
        if (synth)
            generate_level_stack(m, 3, mkind, mid, attic, nullptr, *reg, rng);
        const auto part_at = [&](int pos, const RingLook& lk) {
            Cell& c = cell_at(kRing[pos & 7][0], kRing[pos & 7][1]);
            c.type = 3;
            c.kind_code = 3;   // stock: secondaries carry cid 3
            c.cls = CellClass::BusinessB;
            c.master_col = m.fine_col;
            c.master_row = m.fine_row;
            c.biz_kind = 0x80;
            c.closed_weeks = 0;
            fresh_works(c);
            if (synth)
                generate_level_stack(c, lk.cat,
                                     lk.def < 0 ? mkind : lk.def, lk.middles,
                                     lk.attic, lk.match ? &m : nullptr, *reg,
                                     rng);
            grid.log_churn(grid.cell_index_of(c));
        };
        int pos = corner;
        for (int i = 1; i < 8; ++i) {
            pos += dir;
            part_at(pos, look_for(i));
        }
        // The centre (this[12] @0x5526D4/0x551895): a linked part too.
        Cell& cc = cell_at(2, 2);
        cc.type = 3;
        cc.kind_code = 3;
        cc.cls = CellClass::BusinessB;
        cc.master_col = m.fine_col;
        cc.master_row = m.fine_row;
        cc.biz_kind = 0x80;
        cc.closed_weeks = 0;
        fresh_works(cc);
        if (synth)
            generate_level_stack(cc, centre_look.cat, centre_look.def,
                                 centre_look.middles, centre_look.attic,
                                 centre_look.match ? &m : nullptr, *reg, rng);
        grid.log_churn(grid.cell_index_of(cc));
    };

    if (kind < g1s) {
        // Commercial landmark (@0x5504BF): 31 Dept Store / 67 Bank (Large) /
        // 68 Hotel (Large); the citygen stock anchor (2,3) + sdef 2/0/5;
        // zone := 49/50/55.
        const int sdef = (kind == 31) ? 2 : (kind == 67) ? 0 : 5;
        stamp_estate(kind, 2, 3, sdef, 3);
        grid.set_block_zone(blk, kind == 31 ? 49u : kind == 67 ? 50u : 55u);
    } else if (kind < g2s) {
        if (kind == 142) {
            // Radio Station special 0x551600: retail dispatches
            // kind 142 BEFORE the ring rolls — it draws exactly THREE:
            // 0xEC & 6 = corner, 0xED & 1 = ring walk direction (+1/−1),
            // 0xEE & 1 = the estate attic coin. Parts: def-25 walls paired
            // to the master, the def-22 RADIO TOWER at ring step 3 (three
            // middles), def-24 gate at step 7; centre = cat-13/0.
            const int corner = static_cast<int>(rng.next_u32() & 6u);
            const int dir = (rng.next_u32() & 1u) != 0 ? 1 : -1;
            const int attic = static_cast<int>(rng.next_u32() & 1u);
            const auto radio_look = [&](int i) -> RingLook {
                if (i == 3) return {11, 22, 3, attic, true};
                if (i == 7) return {11, 24, 2, 2, false};
                return {11, 25, 2, attic, true};
            };
            stamp_ring(kind, corner, dir, 2, attic, radio_look,
                       {13, 0, 2, 2, false});
        } else {
            // Industrial ring 0x552170: rolls in retail order — 0xF6/0xF7
            // discarded, 0x1D4 & 4 = corner base, 0xF8 & 1 = the estate
            // ATTIC coin (the W20-2 "flip" label corrected), 0x1D5 % 6 =
            // pattern rerolled while == 1 (pattern 1's table is authored
            // but UNREACHABLE); corner += 2 for patterns 2/3 and kind 139.
            (void)rng.next_u32();
            (void)rng.next_u32();
            int corner = static_cast<int>(rng.next_u32() & 4u);
            const int attic = static_cast<int>(rng.next_u32() & 1u);
            int pat = static_cast<int>(rng.next_u32() % 6u);
            while (pat == 1) pat = static_cast<int>(rng.next_u32() % 6u);
            if (pat == 2 || pat == 3 || kind == 139) corner += 2;
            const int mid = (pat == 2 || pat == 4 || pat == 5) ? 3 : 2;
            const auto ring_look = [&](int i) -> RingLook {
                if (kind == 139) {   // the 0x8B table
                    if (i >= 4 && i <= 6) return {6, 0, 2, 2, false};
                    return {11, 25, mid, attic, true};
                }
                switch (pat) {
                    case 0:
                        if (i == 1 || i == 5) return {11, 24, 2, 2, false};
                        if (i == 2) return {3, -1, 2, attic, true};
                        if (i == 3 || i == 7) return {11, 25, 2, attic, true};
                        return {11, 23, 2, attic, false};   // i 4, 6
                    case 2:
                        if (i == 1 || i == 3) return {11, 25, 3, attic, true};
                        if (i == 2 || i == 4) return {11, 23, 3, attic, false};
                        if (i == 5 || i == 7) return {11, 24, 2, 2, false};
                        return {6, 0, 2, 2, false};         // i 6
                    case 3:
                        if (i == 1 || i == 7) return {11, 25, 2, attic, true};
                        if (i == 2 || i == 3) return {11, 23, 2, attic, false};
                        return {6, 0, 2, 2, false};         // i 4..6
                    case 4:
                        if (i == 1 || i == 5) return {11, 25, 3, attic, true};
                        if (i == 2 || i == 4) return {11, 23, 3, attic, false};
                        if (i == 3 || i == 7) return {11, 24, 2, 2, false};
                        return {3, -1, 3, attic, true};     // i 6
                    default:   // pattern 5
                        if (i == 6) return {3, -1, 3, attic, true};
                        if (i == 7) return {11, 24, 2, 2, false};
                        return {11, 25, 3, attic, true};    // i 1..5
                }
            };
            const RingLook centre =
                (kind == 139 || pat == 3)
                    ? RingLook{11, 25, mid, attic, true}
                    : RingLook{13, 0, 2, 2, false};
            stamp_ring(kind, corner, +1, mid, attic, ring_look, centre);
        }
        // Zone by kind (@0x5505B6..0x55060F): 142 -> 4, 124 -> 9, 139 -> 7,
        // else random industrial 11..14 (rand 0x1D3).
        grid.set_block_zone(
            blk, kind == 142 ? 4u
                 : kind == 124 ? 9u
                 : kind == 139 ? 7u
                               : (rng.next_u32() & 3u) + 11u);
    } else if (kind == g4s) {
        // Warehouse (@0x550620): ALL 9 inner cells become type-6 warehouse
        // subcells (ctor 0x52C210 — the stock scenes bake 9 per block, the
        // 144-cell census), NP[grp4start] -= 512 raw (@0x5506C5, no floor —
        // negative NP throttles the picker demand), zone := 10. Looks: the
        // stock shed/yard pattern (defs (11,25)/(8,13) + wall strips 76..79,
        // one rotation roll).
        const int rot = static_cast<int>(rng.next_u32() & 1u);
        const auto shed = [&](int a, int b, int cat, int def_id) {
            Cell& c = cell_at(a, b);
            c.type = 6;
            c.kind_code = 6;
            c.cls = CellClass::Crossroad;
            c.master_col = 0xFFFF;
            c.master_row = 0xFFFF;
            c.biz_kind = 0x80;
            c.biz_stock_liquor = 0;
            c.biz_stock_stolen = 0;
            c.biz_stock_cfeit = 0;
            fresh_works(c);   // E1-1 (the crate count and pool start at 0)
            if (synth && cat >= 0)
                generate_level_stack(c, cat, def_id, 1, 0, nullptr, *reg, rng);
            else if (cat < 0) {
                c.levels.assign(1, static_cast<std::uint16_t>(def_id));
                c.level_lifts.assign(1, 0);
            }
            grid.log_churn(grid.cell_index_of(c));
        };
        shed(1, 1, 11, 25); shed(2, 1, 11, 25); shed(3, 1, 8, 13);
        if (rot) {
            shed(1, 2, -1, 79); shed(2, 2, -1, 78); shed(3, 2, 11, 25);
            shed(1, 3, -1, 76); shed(2, 3, -1, 77); shed(3, 3, 11, 25);
        } else {
            shed(1, 2, 11, 25); shed(2, 2, -1, 78); shed(3, 2, -1, 79);
            shed(1, 3, 11, 25); shed(2, 3, -1, 76); shed(3, 3, -1, 77);
        }
        if (g4s >= 0 && static_cast<std::size_t>(g4s) < st.records.size())
            st.records[static_cast<std::size_t>(g4s)].number_present -= 512;
        grid.set_block_zone(blk, 10);
    } else if (kind == g7s) {
        // Residential (@0x5506E8): LV temporarily forced to 60 routes the
        // citygen re-stamp 0x545A40 into its TENEMENT arm (LV 60 < 0x42
        // shop-strip floor) — the type-9 estate, kind keyed to grp7start
        // (the demolition key), tenement looks (cat 9, defs 263..266),
        // stock anchor (1,2); zone stays the block's own residential zone.
        (void)rng.next_u32();   // the citygen content roll (1 + rand%3)
        stamp_estate(g7s, 1, 2, /*sdef=*/22, 9);
        grid.set_block_zone(blk, old_zone);
    } else {
        // Charity/municipal sizes never reach the churn picker (grp5/6 are
        // order- and citygen-built); restore and bail.
        grid.set_block_zone(blk, old_zone);
        return false;
    }
    return true;
}

// ---- UI-SETUP-B (3) (.2): the Set Up order's legal builds,
// 0x556110 case 3 (a3 = 3). Retail's block array is column-major (this[5 * col +
// row]); `cell_of(a, b)` below takes (col, row) as retail's (Numerator, v205).

// 0x556110's works stanza on one built cell: vt+0xC4(weeks = the record's Set up
// Time factor, +56, loaded once @0x556320), 0x628D60(0) (pool +0x60 := 0), and
// with the works latch clear (0x529470) the under-works mask 0x7265D0(state ==
// 3), the latch, funded (0x529420) and SetState(4). The recode's stanza is
// build_business_on_lot's (the size-1 order build), kept identical here.
// S40 (.5): the latch is set (0x529450(1) = cell+0x40 bit 0, the
// recode's works_marked; S37 had left it clear).
void order_works(Cell& c, int weeks) {
    c.works_weeks = static_cast<std::uint8_t>(weeks > 0 ? weeks : 1);
    c.works_state = 4;
    c.works_funded = true;
    c.works_marked = true;
    c.works_pool = 0;
    c.closed_weeks = 0;
    set_under_works_mask(c, /*rebuild=*/false);
}

// The stanza on the anchor's master and on every inner type-3 cell linked to it
// (0x556110 @0x5563E0-0x5564E5 / @0x556C00..: the master first, then the inner
// 3x3 in column order).
void order_works_footprint(CityGrid& grid, std::size_t blk, Cell& m, int weeks) {
    order_works(m, weeks);
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            Cell& c = grid.cell_at_slot(blk, 5 * b + a);
            if (&c == &m || c.type != 3) continue;
            if (c.master_col == m.fine_col && c.master_row == m.fine_row)
                order_works(c, weeks);
        }
}

// A fresh footprint part of master `m` (the 0x70 part ctor 0x40458E -> 0x6B74D0),
// as the churn's size-3 parts.
void make_part(CityGrid& grid, Cell& c, const Cell& m, int kind) {
    c.type = 3;
    c.kind_code = 3;
    c.cls = CellClass::BusinessB;
    c.master_col = m.fine_col;
    c.master_row = m.fine_row;
    c.biz_kind = static_cast<std::uint8_t>(kind);
    c.closed_weeks = 0;
    fresh_works(c);
    grid.log_churn(grid.cell_index_of(c));
}

// 0x552910 (thunk 0x409205): the size-3 line. The kind picks the parts' cat-11
// look (0x552956..: 4 -> 17, 5 -> 18, 15 -> 26 + 27, 19 -> 19, 26 -> 20, 48 -> 4,
// 71 -> 30, 73 -> 21, 79 -> 6, 95 -> 28 + 29, 96 -> 7, 102 -> 0, 103 -> 5,
// 110 -> 9); any other kind builds nothing. The three cells are the ring
// positions code, code + dir, code + 2 * dir (& 7): 0 (1,1), 1 (2,1), 2 (3,1),
// 3 (3,2), 4 (3,3), 5 (2,3), 6 (1,3), 7 (1,2) as (col, row). flip = rand(0xF9) &
// 1. Kinds 15 / 95: the master on the first cell (0x6268D0(kind, 2, flip)), the
// second part looks (11, 27 / 29, 2, flip), the third (11, 26 / 28, 2, flip),
// neither copying the master. Others: the master on the middle cell, both parts
// (11, cat, 2, flip, the master's stack).
bool line_look(int kind, int* cat, int* cat2) {
    *cat2 = -1;
    switch (kind) {
        case 4: *cat = 17; return true;
        case 5: *cat = 18; return true;
        case 15: *cat = 26; *cat2 = 27; return true;
        case 19: *cat = 19; return true;
        case 26: *cat = 20; return true;
        case 48: *cat = 4; return true;
        case 71: *cat = 30; return true;
        case 73: *cat = 21; return true;
        case 79: *cat = 6; return true;
        case 95: *cat = 28; *cat2 = 29; return true;
        case 96: *cat = 7; return true;
        case 102: *cat = 0; return true;
        case 103: *cat = 5; return true;
        case 110: *cat = 9; return true;
        default: return false;
    }
}

Cell* place_line(CityGrid& grid, data::EconState& st, std::size_t blk, int code, int dir,
                 int kind, IRng& rng, const AppearanceRegistry* reg) {
    static const int kRingPos[8][2] = {{1, 1}, {2, 1}, {3, 1}, {3, 2},
                                       {3, 3}, {2, 3}, {1, 3}, {1, 2}};
    int cat = 0, cat2 = -1;
    if (!line_look(kind, &cat, &cat2)) return nullptr;
    const bool synth = reg && reg->valid();
    Cell* p[3] = {};
    for (int i = 0; i < 3; ++i) {
        const int* rp = kRingPos[(code + i * dir) & 7];
        p[i] = &grid.cell_at_slot(blk, 5 * rp[1] + rp[0]);
    }
    const int flip = static_cast<int>(rng.next_u32() & 1u);   // rand(0xF9)
    const bool first = kind == 15 || kind == 95;
    Cell& m = first ? *p[0] : *p[1];
    init_master(grid, st, m, kind, rng);
    if (synth) generate_level_stack(m, 3, kind, 2, flip, nullptr, *reg, rng);
    if (first) {
        make_part(grid, *p[1], m, kind);
        if (synth) generate_level_stack(*p[1], 11, cat2, 2, flip, nullptr, *reg, rng);
        make_part(grid, *p[2], m, kind);
        if (synth) generate_level_stack(*p[2], 11, cat, 2, flip, nullptr, *reg, rng);
    } else {
        make_part(grid, *p[0], m, kind);
        if (synth) generate_level_stack(*p[0], 11, cat, 2, flip, &m, *reg, rng);
        make_part(grid, *p[2], m, kind);
        if (synth) generate_level_stack(*p[2], 11, cat, 2, flip, &m, *reg, rng);
    }
    return &m;
}

// 0x5534A0 (Department Store, 31) / 0x5532D0 (Bank (Large), 67) / 0x553670
// (Hotel (Large), 68), run only on zone 58: the master on one of four edge
// centres (rand & 3: 0 (2,1), 1 (1,2), 2 (2,3), 3 (3,2) as (col, row)), flip =
// rand & 1, 0x6268D0(kind, 2, flip); then every empty inner cell, in column
// order, a part copying the master: (3, kind, 2, flip) on the middle column /
// row, (11, def, 2, flip) on a corner (def 2 / 0 / 5). The block's centre was
// not cleared, so it stays. REDUCTION: the builders' first call, 0x54AE60(15)
// (Block_PlaceWallLayout), is not run (not read).
Cell* place_landmark(CityGrid& grid, data::EconState& st, std::size_t blk, int kind,
                     IRng& rng, const AppearanceRegistry* reg,
                     const std::vector<bool>& empty) {
    if (grid.block_zone(blk) != 58) return nullptr;
    const int def = kind == 31 ? 2 : kind == 67 ? 0 : 5;
    const bool synth = reg && reg->valid();
    static const int kPos[4][2] = {{2, 1}, {1, 2}, {2, 3}, {3, 2}};
    const int* mp = kPos[rng.next_u32() & 3u];
    Cell& m = grid.cell_at_slot(blk, 5 * mp[1] + mp[0]);
    const int flip = static_cast<int>(rng.next_u32() & 1u);
    init_master(grid, st, m, kind, rng);
    if (synth) generate_level_stack(m, 3, kind, 2, flip, nullptr, *reg, rng);
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            Cell& c = grid.cell_at_slot(blk, 5 * b + a);
            if (&c == &m || !empty[static_cast<std::size_t>(5 * b + a)]) continue;
            make_part(grid, c, m, kind);
            if (synth) {
                if (a == 2 || b == 2)
                    generate_level_stack(c, 3, kind, 2, flip, &m, *reg, rng);
                else
                    generate_level_stack(c, 11, def, 2, flip, &m, *reg, rng);
            }
        }
    return &m;
}

// Straight run of type-1 Lots through in-block cell (a,b), horizontal or
// vertical, capped at 8 (Block_MeasureLotRun 0x550830 behaviour-faithful).
int measure_lot_run(CityGrid& grid, std::size_t blk, int a, int b) {
    const auto type_at = [&](int x, int y) -> int {
        if (x < 0 || x > 4 || y < 0 || y > 4) return -1;
        return grid.cell_at_slot(blk, 5 * x + y).type;
    };
    int h = 1, v = 1;
    for (int x = a - 1; type_at(x, b) == 1; --x) ++h;
    for (int x = a + 1; type_at(x, b) == 1; ++x) ++h;
    for (int y = b - 1; type_at(a, y) == 1; --y) ++v;
    for (int y = b + 1; type_at(a, y) == 1; ++y) ++v;
    return std::min(std::max(h, v), 8);
}

}  // namespace

int pick_business_kind(const CityGrid& grid, const data::EconState& st,
                       std::size_t blk, int max_size, IRng& rng) {
    const std::uint32_t zone = grid.block_zone(blk);
    const int g0s = static_cast<int>(st.group_starts[0]);
    const int g0c = static_cast<int>(st.group_counts[0]);
    const int g1s = static_cast<int>(st.group_starts[1]);
    const int g1c = static_cast<int>(st.group_counts[1]);
    const int empty = st.empty_land_index();

    int base = 0, pos = 0, count = 0, size_cap = max_size;
    switch (zone) {
        case 1: case 2: case 3: case 39:
            return static_cast<int>(st.group_starts[7]);   // residential
        case 10:
            return static_cast<int>(st.group_starts[4]);   // warehouse
        case 4:  base = g1s; pos = 142 - g1s; count = g1c; size_cap = 9; break;
        case 7:  base = g1s; pos = 139 - g1s; count = g1c; size_cap = 9; break;
        case 9:  base = g1s; pos = 124 - g1s; count = g1c; size_cap = 9; break;
        case 11: case 12: case 13: case 14:
            if (g1c <= 0) return empty;
            base = g1s;
            pos = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(g1c));
            count = g1c;
            size_cap = 9;
            break;
        case 15: case 16: case 17: case 18:
            if (g0c <= 0) return empty;
            base = g0s;
            pos = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(g0c));
            count = g0c;
            break;
        case 49: base = g0s; pos = 31 - g0s; count = g0c; break;
        case 50: base = g0s; pos = 67 - g0s; count = g0c; break;
        case 55: base = g0s; pos = 68 - g0s; count = g0c; break;
        default:
            return empty;   // statically unreachable zones
    }
    if (count <= 0) return empty;

    const auto& cells = grid.cells();
    const std::uint8_t lv = cells[blk * 25 + 12].land_value;
    for (int i = 0; i < count; ++i) {
        const int k = base + (pos + i) % count;
        if (k >= 0 && static_cast<std::size_t>(k) < st.records.size()) {
            const data::EconRecord& rec = st.records[static_cast<std::size_t>(k)];
            const bool fits = demand_ok(rec) && rec.size <= size_cap &&
                              rec.lv_min <= lv && lv <= rec.lv_max;
            if (fits) {
                // Duplicate quirk (§4): the inner 3x3 is scanned for a type-3
                // cell whose kind equals the UNWRAPPED position byte with
                // timer 0 — exact only for base==0 anchors; replicated as-is.
                bool dup = false;
                for (int x = 1; x <= 3 && !dup; ++x) {
                    for (int y = 1; y <= 3 && !dup; ++y) {
                        const Cell& cc = cells[blk * 25 +
                                               static_cast<std::size_t>(5 * x + y)];
                        if (cc.type == 3 &&
                            cc.biz_kind == static_cast<std::uint8_t>(pos) &&
                            cc.closed_weeks == 0)
                            dup = true;
                    }
                }
                if (!dup) return k;
            }
        }
        pos += 1;
        if (pos == g0c + g1c) pos = 0;   // wrap at 150, not at count (§4)
    }
    return empty;
}

bool build_business_on_lot(CityGrid& grid, data::EconState& st, std::size_t ci,
                           int kind, IRng& rng, const AppearanceRegistry* reg) {
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size()) return false;
    Cell& c = cells[ci];
    if (c.type != 1) return false;                 // Lots only
    if (kind < 0 || static_cast<std::size_t>(kind) >= st.records.size())
        return false;
    init_master(grid, st, c, kind, rng);
    // Appearance synthesis (0x6268D0's vt+0x1C(3, kind, 2, 2) -> 0x726C40):
    // 2 middle floors, attic on the coin flip. Registry absent = the old
    // keep-the-lot-look staging behaviour.
    if (reg && reg->valid())
        generate_level_stack(c, /*structural_type=*/3, kind, /*middles=*/2,
                             /*attic=*/2, /*master=*/nullptr, *reg, rng);
    // Order-build works stanza (0x556110, 17_lot_dev §4.10): the setup-time
    // weeks go into the WORKS counter (+0x35), state 4 (new construction),
    // funded, pool 0 — +0x34 stays 0 (the old closed_weeks clamp-26 was an
    // invention), so the money tick runs from week 1; but while the works
    // state is set 0x627A20 earns nothing and 0x627C50 drops IC: the
    // scaffolded business trades at -RC until the works complete.
    const int t = st.records[static_cast<std::size_t>(kind)].setup_time_factor;
    c.works_weeks = static_cast<std::uint8_t>(t > 0 ? t : 1);
    c.works_state = 4;
    c.works_funded = true;
    // S40 (.5): the stanza sets the latch (0x529450(1), cell+0x40 bit 0).
    c.works_marked = true;
    c.works_pool = 0;
    c.closed_weeks = 0;
    // W19-6: the retail ground-only under-works mask for state-4 builds
    // (0x556110's ground mask; the deferred I.3 rider) — the
    // renderer now draws the 537 ground back-fill cap for masked levels
    // instead of hiding the stack, so the construction-slab look lands.
    set_under_works_mask(c, /*rebuild=*/false);
    return true;
}

bool build_legal_order(CityGrid& grid, data::EconState& st, std::size_t ci, int kind,
                       IRng& rng, const AppearanceRegistry* reg, std::size_t* anchor_master) {
    if (anchor_master) *anchor_master = SIZE_MAX;
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size() || cells[ci].type != 1) return false;   // @0x556238: a Lot
    if (kind < 0 || static_cast<std::size_t>(kind) >= st.records.size()) return false;
    const data::EconRecord& rec = st.records[static_cast<std::size_t>(kind)];
    const int weeks = rec.setup_time_factor;
    const std::size_t blk = ci / 25;
    int col = static_cast<int>(ci % 25) % 5;   // retail's Numerator (col % 5)
    int row = static_cast<int>(ci % 25) / 5;   // v205 (row % 5)
    const auto slot = [&](int a, int b) -> Cell& {
        return grid.cell_at_slot(blk, 5 * b + a);
    };
    const auto destroy = [&](Cell& c) {   // vt+0xAC(0), then the cell's dtor
        release_land(c);
        if (c.type != 1) to_lot(grid, c, 0);
        c.closed_weeks = 0;
    };
    const int g1s = static_cast<int>(st.group_starts[1]);
    const int g2s = static_cast<int>(st.group_starts[2]);
    if (kind >= g1s) {
        // @0x556330: the industrial arm (any size). Only the industrial rows are
        // modelled (a mode-3 row of a later group is not offered by the book).
        if (kind >= g2s) return false;
        if (!build_large(grid, st, blk, kind, rng, reg, /*order=*/true)) return false;
    } else {
        switch (rec.size) {
            case 1:   // @0x556378: the business master on the Lot (0x6268D0(kind, 2, 2))
                if (!build_business_on_lot(grid, st, ci, kind, rng, reg)) return false;
                break;
            case 3: {   // @0x5564EB: the line along the anchor's ring side
                int code = -1;
                if (col == 1) code = 6;
                else if (col == 3) code = 2;
                else if (row == 1) code = 0;
                else if (row == 3) code = 4;
                int cat = 0, cat2 = 0;
                if (code < 0) break;   // (2, 2): nothing is built
                if (!line_look(kind, &cat, &cat2)) return false;
                static const int kRingPos[8][2] = {{1, 1}, {2, 1}, {3, 1}, {3, 2},
                                                   {3, 3}, {2, 3}, {1, 3}, {1, 2}};
                for (int i = 0; i < 3; ++i) {
                    const int* rp = kRingPos[(code + i) & 7];
                    destroy(slot(rp[0], rp[1]));
                }
                Cell* m = place_line(grid, st, blk, code, 1, kind, rng, reg);
                if (!m) return false;
                order_works_footprint(grid, blk, *m, weeks);
                break;
            }
            case 8:
            case 9: {   // @0x556B0E: the inner ring less the centre, zone 58
                if (kind != 31 && kind != 67 && kind != 68) return false;   // 0x54D850: none
                grid.set_block_zone(blk, 58);
                std::vector<bool> empty(25, false);
                for (int a = 1; a <= 3; ++a)
                    for (int b = 1; b <= 3; ++b) {
                        if (a == 2 && b == 2) continue;
                        destroy(slot(a, b));
                        empty[static_cast<std::size_t>(5 * b + a)] = true;
                    }
                Cell* m = place_landmark(grid, st, blk, kind, rng, reg, empty);
                if (!m) return false;
                if (rec.size == 8 && col == 2 && row == 2) row = 3;
                const Cell& an = slot(col, row);
                if (an.type == 3)
                    order_works_footprint(grid, blk, *m, weeks);
                break;
            }
            default:
                return false;   // no commercial row has another size
        }
        // @0x556C9A: the zone, 31 -> 49, 67 -> 50, 68 -> 55, else commercial
        // 15..18 when outside (rand(0x1D6)).
        if (kind == 31) grid.set_block_zone(blk, 49);
        else if (kind == 67) grid.set_block_zone(blk, 50);
        else if (kind == 68) grid.set_block_zone(blk, 55);
        else recolor_zone(grid, blk, rng);
    }
    // 0x556110 returns the anchor cell; 0x4CD2E0 case 3 takes it when it is type 3.
    const Cell& an = slot(col, row);
    if (an.type == 3 && anchor_master) {
        const Cell* m = &an;
        if (an.master_col != 0xFFFF || an.master_row != 0xFFFF)
            m = grid.at(an.master_col, an.master_row);
        if (m) {
            *anchor_master = grid.cell_index_of(*m);
            // The industrial ring's stanza (@0x5563E0) runs on the anchor's master.
            if (kind >= g1s) order_works_footprint(grid, blk, *const_cast<Cell*>(m), weeks);
        }
    }
    return true;
}

// S40 (.3): 0x556110 case 6 (@0x5575E1), the warehouse Set Up. The Lot at
// the destination is the gate (@0x556238); then zone := 10 and, in column order, every
// cell of the block's inner 3x3 (the flags v187..v195) is torn down (vt+0xAC(0)) and
// replaced by a fresh 0x70 type-6 cell (ctor 0x52C210): vt+4 (0x52C820: the look
// vt+0x1C(6, 0, 2, 2, 0) and NP[grp4start] += 64), NP -= 64, type 6 (vt+0x24),
// vt+0xC4(weeks), pool 0 (0x52D710) and the works stanza. After the loop NP += 64
// once, and the (1, 1) cell (block slot 6) is handed back. weeks = the FIRST warehouse
// row's Set up Time (record city[626] + 56), whatever the order's kind.
// Not ported: vt+4's list add (city+0x7B8) and its block-keyed call 0x40694C.
bool build_warehouse_order(CityGrid& grid, data::EconState& st, std::size_t ci, IRng& rng,
                           const AppearanceRegistry* reg, std::size_t* anchor) {
    if (anchor) *anchor = SIZE_MAX;
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size() || cells[ci].type != 1) return false;   // @0x556238: a Lot
    const int g4s = static_cast<int>(st.group_starts[4]);
    if (g4s < 0 || static_cast<std::size_t>(g4s) >= st.records.size()) return false;
    data::EconRecord& rec = st.records[static_cast<std::size_t>(g4s)];
    const int weeks = rec.setup_time_factor;
    const std::size_t blk = ci / 25;
    const bool synth = reg && reg->valid();
    grid.set_block_zone(blk, 10);
    for (int a = 1; a <= 3; ++a)       // retail's column-major walk: col, then row
        for (int b = 1; b <= 3; ++b) {
            Cell& c = grid.cell_at_slot(blk, 5 * b + a);
            release_land(c);
            if (c.type != 1) to_lot(grid, c, 0);
            c.type = 6;
            c.kind_code = 6;
            c.cls = CellClass::Crossroad;
            c.master_col = 0xFFFF;
            c.master_row = 0xFFFF;
            c.biz_kind = 0x80;
            c.biz_stock_liquor = 0;
            c.biz_stock_stolen = 0;
            c.biz_stock_cfeit = 0;
            c.closed_weeks = 0;
            fresh_works(c);
            if (synth) generate_level_stack(c, 6, 0, 2, 2, nullptr, *reg, rng);
            order_works(c, weeks);   // vt+0xC4(weeks), pool 0, the stanza
            grid.log_churn(grid.cell_index_of(c));
        }
    rec.number_present += 64;   // 9 x (+64 - 64), then +64 once
    if (anchor) *anchor = blk * 25 + 5 * 1 + 1;
    return true;
}

// S40 (.3): 0x556110 case 7 (@0x55784D), the charity Set Up: zone 15..18
// when outside (rand(0x1D8) & 3 + 15); the Lot's occupier goes (vt+0xAC(0)); a fresh
// 0x50 type-7 cell (ctor 0x55E740) takes the sub-kind `sub` (0x55E8B0: +0x44 := sub,
// the look 0x401384(stack, 7, sub, 2, 2, 0)), type 7, vt+0xC4(weeks = the charity row's
// Set up Time, record city[628] + sub, +56), pool 0 (0x55F650) and the works stanza.
// The cell itself is handed back. Not ported: 0x726610(7, sub)'s re-stamp (as the
// size-1 build), the soup kitchen's (sub 0) tag-15 occupier record (the recode keeps
// no type-7 occupier), +0x48 := 999 (no recode field) and the block-keyed 0x40694C.
bool build_charity_order(CityGrid& grid, data::EconState& st, std::size_t ci, int sub,
                         IRng& rng, const AppearanceRegistry* reg) {
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size() || cells[ci].type != 1) return false;   // @0x556238: a Lot
    const int row = static_cast<int>(st.group_starts[5]) + sub;
    if (sub < 0 || row < 0 || static_cast<std::size_t>(row) >= st.records.size()) return false;
    const int weeks = st.records[static_cast<std::size_t>(row)].setup_time_factor;
    const std::size_t blk = ci / 25;
    const std::uint32_t z = grid.block_zone(blk);
    if (z < 15 || z > 18) grid.set_block_zone(blk, (rng.next_u32() & 3u) + 15u);
    Cell& c = cells[ci];
    release_land(c);
    c.type = 7;
    c.kind_code = 7;
    c.cls = CellClass::Variant7;
    c.master_col = 0xFFFF;
    c.master_row = 0xFFFF;
    c.civic_kind = static_cast<std::uint8_t>(sub);
    c.occupied = 0;
    c.closed_weeks = 0;
    fresh_works(c);
    if (reg && reg->valid()) generate_level_stack(c, 7, sub, 2, 2, nullptr, *reg, rng);
    order_works(c, weeks);
    grid.log_churn(grid.cell_index_of(c));
    return true;
}


bool churn_line_build(CityGrid& grid, data::EconState& st, std::size_t blk, int col, int row,
                      int kind, IRng& rng, const AppearanceRegistry* reg) {
    const Cell& anchor = grid.cell_at_slot(blk, 5 * row + col);
    const int a = row, b = col;
    // S40 (.7): 0x54FA60 case 3 (L188-L479). The corner
    // anchor (col b, row a) picks its ring code - (1,1) 0, (3,1) 2,
    // (3,3) 4, (1,3) 6 - and tries the clockwise line (ring positions
    // code, code + 1, code + 2: dir +1) first, then the counter-
    // clockwise one (dir -1). Every cell of the line must be a type-1
    // Lot whose vt+0xB8 timer byte equals the anchor's; no master is
    // tolerated. The line's Lots are torn down (LABEL_89) and
    // 0x552910(block, code, dir, kind) builds it (place_line), then
    // the commercial zone step (LABEL_124, rand(0x1D2)). Not ported:
    // LABEL_124's re-homing of the line's occupiers (no recode
    // entity). REDUCTION: a kind outside 0x552910's table (none of
    // the size-3 rows) is skipped before the teardown.
    static const int kRingPos[8][2] = {{1, 1}, {2, 1}, {3, 1}, {3, 2},
                                       {3, 3}, {2, 3}, {1, 3}, {1, 2}};
    const int code = (b == 1 && a == 1)   ? 0
                     : (b == 3 && a == 1) ? 2
                     : (b == 3 && a == 3) ? 4
                                          : 6;
    const auto line_ok = [&](int dir) {
        for (int i = 0; i < 3; ++i) {
            const int* rp = kRingPos[(code + i * dir) & 7];
            const Cell& lc = grid.cell_at_slot(blk, 5 * rp[1] + rp[0]);
            if (lc.type != 1 || lc.closed_weeks != anchor.closed_weeks)
                return false;
        }
        return true;
    };
    int dir = 0;
    if (line_ok(1)) dir = 1;
    else if (line_ok(-1)) dir = -1;
    int cat = 0, cat2 = 0;
    if (dir == 0 || !line_look(kind, &cat, &cat2)) return false;
    // The line's Lots are consumed whoever holds
    // them; the new building is nobody's.
    for (int i = 0; i < 3; ++i) {
        const int* rp = kRingPos[(code + i * dir) & 7];
        release_land(grid.cell_at_slot(blk, 5 * rp[1] + rp[0]));
    }
    place_line(grid, st, blk, code, dir, kind, rng, reg);
    recolor_zone(grid, blk, rng);
    return true;
}

bool demolish_master(CityGrid& grid, data::EconState& st, std::size_t ci) {
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size()) return false;
    Cell& m = cells[ci];
    if (!is_master_biz(m) || hosts_premises(m)) return false;

    // NP -= 64 iff NP >= 64; type 9 keys the FIRST grp7 record (§7).
    const int kind = (m.type == 9) ? static_cast<int>(st.group_starts[7])
                                   : m.biz_kind;
    if (kind >= 0 && static_cast<std::size_t>(kind) < st.records.size()) {
        auto& np = st.records[static_cast<std::size_t>(kind)].number_present;
        if (np >= 64) np -= 64;
    }
    const std::uint8_t timer = m.closed_weeks;

    // Convert every linked footprint cell in the same block, then the master.
    const std::size_t blk = ci / 25;
    for (int sub = 0; sub < 25; ++sub) {
        Cell& c = grid.cell_at_slot(blk, sub);
        if (&c == &m) continue;
        if (c.master_col == m.fine_col && c.master_row == m.fine_row)
            to_lot(grid, c, timer);
    }
    to_lot(grid, m, timer);
    return true;
}

bool demolish_for_shutdown(CityGrid& grid, data::EconState& st, std::size_t ci,
                           int keep_gang) {
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size()) return false;
    Cell& m = cells[ci];
    if (m.master_col != 0xFFFF || m.master_row != 0xFFFF) return false;
    const bool biz_family = m.type == 3 || m.type == 9;
    if (!biz_family && m.type != 6 && m.type != 7) return false;

    // NP -= 64 (floor guard) for the business family; the type-6/7 civic
    // compounds carry no modelled NP row (0x557AF0's whole-type-mask arm —
    // documented reduction, header note).
    if (biz_family) {
        const int kind = (m.type == 9) ? static_cast<int>(st.group_starts[7])
                                       : m.biz_kind;
        if (kind >= 0 && static_cast<std::size_t>(kind) < st.records.size()) {
            auto& np = st.records[static_cast<std::size_t>(kind)].number_present;
            if (np >= 64) np -= 64;
        }
    }

    // Footprint + master -> Lots. 0x557AF0's common tail: the fresh Lots
    // keep the OWNER GANG (SetOwner @0x558B1B — gang land, never develops
    // while held: the churn's bought-land skip) and take the 4-week churn
    // cooldown (SetTimer(4) @0x558C1F). to_lot handles the occupier
    // eviction / racket teardown / knownness-quirk clears.
    // UI-SETUP-B (1) (.3 / U16.4): the owner goes back in through
    // the Lot's install, vt+0xAC = 0x525710, whose case 0x1E calls vt+0x94 =
    // 0x5256E0 (set known): the holder knows the Lot. to_lot's teardown arm
    // dropped the bit first (the 0x525710 removal), so it is set again here.
    // S41 (CLAIM-PAIRING): 0x557AF0 reads the master's occupier (vt+0xA8: class 28 -> its
    // +0x74 command, class 30 -> itself) as the new Lots' owner, then runs the master's
    // vt+0xF0 (0x6277B0 business, 0x52C960 warehouse, 0x55EDF0 charity), whose tail 0x527900
    // = vt+0xAC(0) is 0x525710's null arm on the master (the warehouse / charity vt+0xAC
    // 0x52CFA0 / 0x55ECE0 forward a master to it): the old host's claim -1 and the racket's
    // -1 (vacate_cell). Each new Lot then takes the owner through its own vt+0xAC = 0x525710
    // (L1066 / L1101): the class-30 arm's claim +1 and the racket follow-up (set_gang_host).
    // The recode wrote runner_gang with no claim step.
    vacate_cell(grid, m);
    const auto raze = [&](Cell& c) {
        to_lot(grid, c, /*inherited_timer=*/4);
        c.order_flags = 0x100;   // FLAG-100: each new Lot's vt+0x8C(256) (L1061 / L1096)
        if (keep_gang >= 0) {
            set_gang_host(grid, c, keep_gang);
            if (keep_gang <= 3)
                c.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(keep_gang));
        }
    };
    const std::size_t blk = ci / 25;
    for (int sub = 0; sub < 25; ++sub) {
        Cell& c = grid.cell_at_slot(blk, sub);
        if (&c == &m) continue;
        if (c.master_col == m.fine_col && c.master_row == m.fine_row)
            raze(c);
    }
    raze(m);
    return true;
}

bool raze_premises_cell(CityGrid& grid, std::size_t ci, int keep_gang) {
    auto& cells = grid.cells_mutable();
    if (ci >= cells.size() || cells[ci].type != 2 || cells[ci].premises) return false;
    // Only a cell the session converted (World::install_illegal logs it); the
    // scenario's baked type-2 cells keep the recode's old raid handling.
    const auto& log = grid.churn_log();
    if (std::find(log.begin(), log.end(), static_cast<std::uint32_t>(ci)) == log.end())
        return false;
    Cell& c = cells[ci];
    // S41 (CLAIM-PAIRING): the 0x557AF0 tail this CHOICE models - the premises cell's vt+0xF0
    // (0x6ED390) ends 0x527900 = vt+0xAC(0) (0x6EC830 -> 0x525710's null arm: the host's and
    // the racket's claims -1), and the new Lot takes its holder through 0x525710 (claim +1,
    // the racket follow-up).
    vacate_cell(grid, c);
    to_lot(grid, c, /*inherited_timer=*/4);
    c.order_flags = 0x100;   // FLAG-100: the new Lot's vt+0x8C(256) (0x557AF0 L1096)
    if (keep_gang >= 0) {
        set_gang_host(grid, c, keep_gang);
        if (keep_gang <= 3)
            c.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(keep_gang));
    }
    return true;
}

ChurnStats weekly_lot_churn(CityGrid& grid, data::EconState& st, IRng& rng,
                            const AppearanceRegistry* reg,
                            const ChurnMoneyHooks* hooks) {
    ChurnStats out;
    const bool synth = reg && reg->valid();
    const std::size_t blocks =
        static_cast<std::size_t>(grid.width()) * grid.height();
    for (std::size_t blk = 0; blk < blocks; ++blk) {
        // Step 2: Lot timer decrement (non-center Lots).
        for (int sub = 0; sub < 25; ++sub) {
            if (sub == 12) continue;
            Cell& c = grid.cell_at_slot(blk, sub);
            if (c.type == 1 && c.closed_weeks > 0) {
                --c.closed_weeks;
                ++out.lots_ticked;
            }
        }
        // Step 3: develop / money / demolish switch, engine cell order. The
        // money hooks run HERE so block N's demolitions are visible to block
        // N+1's ticks (05_economy D5). `built` = the §3.3 mask-rebuild quirk:
        // after the first build in the block the rebuilt mask drops the
        // center-Lot exception, so slot 12 becomes processable the same week.
        bool built = false;
        for (int sub = 0; sub < 25; ++sub) {
            Cell& c = grid.cell_at_slot(blk, sub);
            const int a = sub / 5, b = sub % 5;
            if (c.type == 1 && (sub != 12 || built)) {
                if (c.closed_weeks != 0) continue;      // cooling down
                if (c.runner_gang >= 0) continue;       // bought land never develops
                const int run = measure_lot_run(grid, blk, a, b);
                int kind = st.empty_land_index();
                const bool corner = (a == 1 || a == 3) && (b == 1 || b == 3);
                int tries = 0;
                for (; tries < 100; ++tries) {
                    kind = pick_business_kind(grid, st, blk, run, rng);
                    if (kind == st.empty_land_index()) break;
                    const int sz =
                        st.records[static_cast<std::size_t>(kind)].size;
                    if (sz != 3 || corner) break;       // §3.3 retry loop
                }
                // (0x5511A0: `if (v13 == 100) v26 = emptyIndex`): an
                // exhausted retry loop picks EMPTY land — no build and no
                // mask rebuild (it used to keep the last size-3 kind, mark
                // `built` and open slot 12 for nothing).
                if (tries == 100) kind = st.empty_land_index();
                if (kind == st.empty_land_index()) {
                    ++out.no_candidate;
                    continue;
                }
                // A build call is issued for any found kind — the original
                // rebuilds the process mask HERE (without the center-Lot
                // exception) even when the builder itself bails (§3.3).
                built = true;
                const int sz = st.records[static_cast<std::size_t>(kind)].size;
                if (sz == 1) {
                    if (sub == 12) continue;   // Size-1 (2,2) center guard (§5)
                    init_master(grid, st, c, kind, rng);
                    if (synth)
                        generate_level_stack(c, 3, kind, /*middles=*/2,
                                             /*attic=*/2, nullptr, *reg, rng);
                    recolor_zone(grid, blk, rng);
                    ++out.develops;
                } else if (sz == 3 && corner) {
                    // S40 (.7): 0x54FA60 case 3 -> 0x552910.
                    if (!churn_line_build(grid, st, blk, b, a, kind, rng, reg)) continue;
                    ++out.develops;
                } else if (sz == 8 || sz == 9) {
                    // W20-2 (§5 @0x5503E6): the large-block family builders.
                    if (build_large(grid, st, blk, kind, rng, reg)) {
                        ++out.develops;
                        ++out.large_builds;
                    } else {
                        ++out.skipped_large;   // unclearable inner ring
                    }
                }
            } else if (is_master_biz(c)) {
                // Weekly money tick (0x626DC0) — the hook owns the closure
                // countdown and returns false while it runs; without hooks
                // (citygen warm-up) the demolition test keeps the old
                // closed-gate reading.
                bool ran = c.closed_weeks == 0;
                if (hooks && hooks->master_money) ran = hooks->master_money(c);
                // A front premises riding this master trades the same week
                // (recode overlay; the original's premises live in their own
                // type-2 slot cells).
                if (c.premises && c.premises->ill_type <= 14 && hooks &&
                    hooks->premises_money)
                    hooks->premises_money(c);
                if (ran && c.biz_till < 0 && !hosts_premises(c)) {
                    // §3.3 demolition gate: NP != 0 for the keyed record.
                    // (a premises host is never demolished here.)
                    const int kind = (c.type == 9)
                                         ? static_cast<int>(st.group_starts[7])
                                         : c.biz_kind;
                    if (kind >= 0 &&
                        static_cast<std::size_t>(kind) < st.records.size() &&
                        st.records[static_cast<std::size_t>(kind)]
                                .number_present != 0) {
                        if (demolish_master(
                                grid, st,
                                blk * 25 + static_cast<std::size_t>(sub)))
                            ++out.demolitions;
                    }
                }
            } else if (c.premises && c.premises->ill_type <= 14 && hooks &&
                       hooks->premises_money) {
                // Premises slot cells (types 2/4 — the HQ offices + baked
                // fronts): the 0x6EC580 weekly economy at this block's turn.
                hooks->premises_money(c);
            }
        }
        // Step 4: the LV rescale (§3.4; 0x5511A0 tail: `if (+0x6E != cnt &&
        // +0x6E) { LV = (u8)(cnt*LV/+0x6E); floor +0x6F; +0x6E = cnt }`).
        // LIVE in the stock files whose header byte 2 carries the district
        // style (SP Scene10, MP Scene3/4/10, Tutorial3 — the 0x54F460 writer
        // vs 0x54EE90 reader byte rotation, B7): there
        // the loader fills +0x6E with 0..3 and the rescale fires on the
        // first churn whose live count differs (verified B7: the recode
        // reads bytes 1/2/3 exactly as 0x54EE90 does).
        int cnt = 0;
        for (int sub = 0; sub < 25; ++sub)
            if (is_master_biz(grid.cell_at_slot(blk, sub))) ++cnt;
        const std::uint8_t last = grid.block_last_biz(blk);
        if (cnt != last && last != 0) {
            Cell& center = grid.cell_at_slot(blk, 12);
            int lv = static_cast<std::uint8_t>(center.land_value) * cnt / last;
            std::uint8_t lv8 = static_cast<std::uint8_t>(lv);
            if (lv8 < grid.block_min_lv(blk)) lv8 = grid.block_min_lv(blk);
            for (int sub = 0; sub < 25; ++sub)
                grid.cell_at_slot(blk, sub).land_value = lv8;
            grid.set_block_last_biz(blk, static_cast<std::uint8_t>(cnt));
        }
    }
    return out;
}

}  // namespace goc::core
