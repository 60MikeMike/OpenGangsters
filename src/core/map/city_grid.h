// City grid model built from section-2. Mirrors the original's block/5x5-sub-cell
// structure but with W,H unbounded (no 40x32 cap). Each cell carries its type
// class, fine coordinates, and baked level-array (the tile-template ids that ARE
// the cell's appearance, per the RE: "appearance is stored, not computed").
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "data/codec/dat_codec.h"

namespace goc::core {

// Cell class derived from the section-2 dispatch (type byte + f02/f03 discriminators).
enum class CellClass : std::uint8_t {
    EmptyLot, Road, Lot, Building, Business, BusinessB,
    Variant7, Variant8, Variant9, Variant10, Base, Type4, Type5, Crossroad, Unknown
};

// Street-furniture prop placed on a cell (the base body's 13-byte descriptors;
// readers sub_44CB70 / sub_7126D0).
// Indexes the VehicleAndStreetFurnitureSprites.dat type table; drawn by the
// tag-0/tag-4 sprite path (spec §4). kind 15 / fineCol 0xFFFF records are
// unplaced and are not retained.
struct CellProp {
    std::uint16_t type_idx = 0;   // +3: type-record index (map+0x940 table)
    std::uint8_t facing = 0;      // +0: facing, normal view (obj+14)
    std::uint8_t facing_flip = 0; // +1: facing, flipped view (obj+16)
    std::uint8_t part = 0;        // +2: part index within the facing (obj+15)
    std::uint8_t detail = 0;      // +5: detail index (obj+17; 0 in stock scenes)
    std::uint8_t kind = 0;        // +6: subtype (1 trees, 2 lamps/fences, 3 misc)
    std::int8_t sub_x = 0;        // +11: signed sub-cell x, world px 0..95
    std::int8_t sub_y = 0;        // +12: signed sub-cell y, world px 0..95
};

// Illegal-premises INSTANCE baked in a type-2/type-4 cell — the 0x78 slot
// object of (vtable off_781600, ctor
// sub_6EC160, deser sub_6EC3C0). The taxonomy's "Building" cell class IS this
// object: stock scenes carry exactly 4 (one HQ Office per gang), matching
// section-1 Office NumberPresent=256 with ownedPerGang {1,1,1,1}
// (oracle, cursor-exact on all installed scenes).
struct CellPremises {
    std::uint8_t ill_type = 15;    // +0x54 illegal type 0..14; 15 = none
    std::uint8_t size = 100;       // +0x5C efficiency 80..120 (ctor rand%41+80)
    std::uint8_t trend = 8;        // +0x5D prosperity 0..16
    std::uint8_t status = 0;       // +0x38 bits0-2: 0 operational, 1..3 protection, 4 setup
    std::uint8_t count = 0;        // +0x35 setup weeks left / guard count
    std::uint8_t flags40 = 0;      // +0x40 bit0 cell-latched, bit1 installment-due
    // +0x44 prominence/suspicion — ONE retail byte: the deser
    // 0x6EC3C0 reads it as the record's SECOND body byte (the AUTHORED
    // prominence: stock census 255 ×49 landmark / 254 ×2 / 47 ×1 / 0 ×4
    // covert — Scene1/Scene10 O'Malley HQ is authored 0); 0x6EC950 re-bases
    // it to coverMult x Crime.suspicion off the +0x56 front - at a runtime
    // install and (PREMISES-WEEKLY-RESTAMP) in EVERY premises weekly
    // 0x6ED000 (@0x6ED304; not on the sale-pending 0x200 return), so the
    // authored bytes last until the first rollover; the weekly finance pass
    // then adds (launderPool-1000)/1000 (0x6CFB30 tail) — dirty accountant
    // money heats/reveals every premises. Read by the W3 scout front-door
    // gate (0x4C63E0: prominence + stealth > 60), the FBI racket filing
    // (0x4F7750: the case value) and the recode raid-target picker.
    std::uint8_t suspicion = 0;
    std::int16_t profit = 0;       // +0x46 weekly profit (income - costs)
    std::int16_t last_profit = 0;  // +0x5E last-week copy
    std::int16_t income = 0;       // +0x64 weekly income
    std::int16_t costs = 0;        // +0x66 weekly running costs
    std::uint16_t liquor = 0;      // +0x68 liquor stock $
    std::uint16_t stolen = 0;      // +0x6A stolen-goods stock $
    std::uint16_t cfeit = 0;       // +0x6C counterfeit stock $
    std::uint32_t pool = 0;        // +0x70 setup-installments / protection money
    std::uint16_t tile_col = 0xFFFF;  // +0x56 home/front tile record
    std::uint16_t tile_row = 0xFFFF;
    std::int8_t owner_gang = -1;   // runtime: owning gang (stock: seeded from HQ)
};

struct Cell {
    std::uint8_t type = 0;        // raw section-2 dispatch type byte (0-13)
    std::uint8_t kind_code = 0;   // on-disk cell_id byte (runtime cell+0x07; panel type code)
    // Type-8 municipal sub-kind (runtime CellType8 +0x44; deser 0x6FD790 =
    // "Lot + 1 byte"): grp6-relative economics index 0 City Hall .. 13 Water
    // Plant. Drives the T17 medium-map civic POI icons.
    // 0xFF = not a municipal cell / no sub-kind baked.
    std::uint8_t civic_kind = 0xFF;
    CellClass cls = CellClass::EmptyLot;
    std::uint16_t fine_col = 0;   // 0 .. W*5-1
    std::uint16_t fine_row = 0;   // 0 .. H*5-1
    std::uint8_t land_value = 58; // block land value (block+0x68); economy band = LV>>4
    // Baked level array (sub_726430 trailer): array1[level] = 52-byte TEMPLATE
    // index into locations.dat (NOT a direct tile id); array2[level] = upward row
    // lift in 32px rows. Together they ARE the cell's appearance (RE: "appearance
    // is stored, not computed"); the template grids index the locations.tyl atlas.
    std::vector<std::uint16_t> levels;
    std::vector<std::uint8_t> level_lifts;
    // Content-struct trailer words (+0x0C/+0x0E/+0x10) + skip mask (+0x12):
    // in cut-away mode (sub_5C7430) the top VISIBLE level's template is replaced
    // by def_tile_lo (upper floors) or def_tile_hi (cut to ground) — the roofless
    // interior templates (e.g. streets carry 542/546). 0xFFFF = none.
    std::uint16_t word_0c = 0xFFFF;
    std::uint16_t def_tile_lo = 0xFFFF;
    std::uint16_t def_tile_hi = 0xFFFF;
    std::uint8_t tile_skip_mask = 0;
    // Block byte +0x78: non-zero = this block never cut-aways (header byte 12).
    std::uint8_t block_no_cut = 0;
    // Tag-7 ground-overlay selector (cell byte +6; runtime cell+0x06). 0xFF = none.
    // Non-FF cells get a SECOND template drawn over the cell (railway viaduct
    // pieces at street crossings etc.) via the map+0x828 word LUT (sub_5C35D0
    // case 7). Empirically on Scene2's elevated line: 0 -> template 550,
    // 1 -> template 549.
    std::uint8_t ground_overlay = 0xFF;
    // Type-0 (road/empty-lot) body bytes:
    // shape (runtime cell+0x29) = directed lane code — 0/8 south, 1/9 north,
    // 2/10 west, 3/11 east, 54 boulevard, 37/38 medians, corners 4..19;
    // 20/41/>=56 unroutable. attr (cell+0x28): bit0 pavement, bit1 road-net.
    std::uint8_t shape = 0xFF;    // 0xFF = not a type-0 cell
    std::uint8_t attr = 0;
    // Y4 (GEN-ROSTER-B (3)): retail's +0x2C bit 0x10, the vertex gate the road-junction
    // cell ctor 0x6737A0 sets. A generated city's 0x5382B0 pass 3 replaces each junction
    // patch with those cells (0x673F10 copies the old +0x2C but bit 4); 0x6161E0's parking
    // spiral refuses a gated lane cell. Set by the generator only (a scenario's cells keep 0).
    bool vertex_gate = false;
    // Street furniture placed on this cell (trees/lamps/hydrants/benches/bins).
    std::vector<CellProp> props;
    // Business fields baked in section 2 (the full 33-byte econ tail map in),
    // present for types 3/5/9 (and BusinessB secondaries); defaults otherwise.
    std::uint8_t biz_kind = 0x80;     // economics file-order index; 0x80 = none
    std::int16_t biz_profit = 0;      // profit/loss $ this week (baked)
    std::int32_t biz_till = 0;        // accumulated cash; < 0 = bankrupt
    std::uint8_t biz_trend = 8;       // appearance/trend counter 0..15
    std::uint8_t biz_size = 100;      // +0x4C income multiplier byte (tail off 18)
    std::uint16_t biz_weeks_owned = 0;  // +0x5A weeks with a gang/runner owner
    std::uint16_t biz_stock_liquor = 0;   // +0x64 liquor stock units
    std::uint16_t biz_stock_stolen = 0;   // +0x66 stolen goods (fenced $2/u)
    std::uint16_t biz_stock_cfeit = 0;    // +0x68 counterfeit (laundered $10/u)
    // Racket demand $ (max-updated). NOTE the original keeps TWO money words
    // the recode used to conflate: the weekly racket demand (+0x4E, stamped
    // Protection x level / 2 by 0x4C9820) and the WORKS COST POOL (+0x60,
    // drained by the weekly works tick — see works_pool below). This field is
    // the racket demand; the baked section-2 +0x60 dword seeds works_pool.
    std::uint32_t biz_prot_demand = 0;
    std::uint16_t biz_backlog = 0;        // +0x54 unpaid-collection backlog $
    // Cell-level RUN binding (vtbl+0xA8/+0x58): the gang
    // that runs this business (HQ buildings, gang-bought premises), -1 =
    // civilian-run. runner_entity = entity index+1 of a tag-28 runner (0 none).
    std::int8_t runner_gang = -1;
    std::uint32_t runner_entity = 0;
    // ---- construction-works machine --
    // The cluster previously mis-read as "protection demand": +0x35 works
    // weeks remaining, +0x38 bits0-2 works state (1 light / 2 medium repair,
    // 3 full rebuild, 4 new construction), +0x40 bit1 worksFunded, +0x60 the
    // works cost pool. While works_weeks > 0 and works_funded, the weekly
    // tick pays pool/weeksLeft OUT of the owning gang's treasury into the
    // setup (state 4) or protection/repair (else) ledger. Legal businesses
    // TRADE while scaffolded (+0x34 closed_weeks stays 0 — divergence #2 fix).
    std::uint8_t works_weeks = 0;    // +0x35
    std::uint8_t works_state = 0;    // +0x38 & 7
    bool works_funded = false;       // +0x40 bit 1
    bool works_marked = false;       // +0x40 bit 0 (worksShown latch)
    std::uint32_t works_pool = 0;    // +0x60 (master; premises +0x70 etc.)
    // ---- fire system -------
    // Active-fire flag byte (cell+0x08): bit0 = bombed, bit2 = molotov. The
    // damage state shares +0x38&7 (works_state: 1 smoulder / 2 on fire /
    // 3 blazing) and the burn countdown shares +0x35 (works_weeks) — fire IS
    // a construction-works phase in the original. The per-block burning-cell
    // count (block+0x76, the police-response input) is derived by scanning
    // the block's cells for this byte (FireSystem::block_burning_cells).
    std::uint8_t fire_flags = 0;     // +0x08 (bit0 bomb, bit2 molotov)
    // The retail cell EVENT byte cell+0x08 itself (vt+0x28 get
    // 0x61F7E0 / vt+0x2C set 0x61F7F0; -Q7). Its setters OR in:
    // 1 = a bomb hit (Cell_OnViolenceAlert 0x524820 kind 1), 4 = a fire hit
    // (kind 2), 2 = a death on the cell (0x5D2740 L917/L1723, 0x6F22D0,
    // 0x516A70 L1636/L1781; 0x5A3A70 the die-in-place home business);
    // 0x40 has no setter in the image. Every set bumps the block's event
    // counter (+0x76; CityGrid::set_event_flags), and the whole byte clears
    // at the management-screen entry after every rollover (0x602E80 <-
    // 0x5FDDB0,  lifecycle). Read only by the Rooftop's 0x40
    // event icons. fire_flags above stays the recode's burning-decal state
    // (its own clears follow the burn, not this byte's weekly clear).
    // GOCS v53 tail, sparse.
    std::uint8_t event_flags = 0;
    // Lot-churn timer (+0x34, Lot-pack byte 1): for
    // businesses = construction/closure countdown (a negative till on a
    // city-run business sets 8 — 0x626DC0 @0x626EAB); for Lots = the develop
    // cooldown (develop requires 0; demolition writes the inherited timer).
    std::uint8_t closed_weeks = 0;
    // (SHOP-VACATE): the vacant flag, retail's +0x28 bit 4 (vt+0xDC =
    // 0x527520 reads it; vt+0xD8 = 0x5274F0 writes it, forced to 1 on a type-1 Lot whatever
    // the argument: set_vacant below). Loaded from the cell pack's byte 0 bit 4 (0x5243B0).
    // Set by 0x525710's null arm (vacate_cell), the money tick 0x626DC0 on a negative till,
    // each new Lot of the churn demolition 0x550A70 / the raze 0x557AF0 and the buy settle's
    // raze arm 0x4CC8F0; cleared by every occupier install (0x525710's tail vt+0xD8(0)) and
    // a fresh cell object (the develop's new business). Readers: the quotes 0x626CA0 /
    // 0x52C8D0 / 0x55EBF0, the buy settle 0x4CC8F0, the class code 0x61F870, task 6's site
    // class 0x692140. GOCS v89.
    bool vacant = false;
    // (NIBBLES-40.1): retail's per-gang nibbles of +0x40 (bits 8..23,
    // one per gang; vt+0xA4 = 0x527980 writes min(v, 4), vt+0xA0 = 0x527920 reads). Kept here
    // as nibble g at bits 4g..4g+3 (gang_nibble / set_gang_nibble below). Loaded from the cell
    // pack's bytes 3..4 (0x5243B0: n0 | n1 << 4 | n2 << 8 | n3 << 12). The value 1 is the
    // human's refused Extort / Collect, 2 the human's resisted or rival-racket Intimidate; 0
    // clears it (a won Extort / Collect / Intimidate, a racket install, any occupier change).
    // Read by the setup cover's Smash / Torch / Bomb, Assault, Intimidate and Kill page planes
    // (0x5AB500). GOCS v92.
    std::uint16_t gang_nibbles = 0;
    // The booked Shut Down / Sell Business state. FLAG-100: the
    // bookings write the real flag bits (Cell::order_flags): the Shut Down 0x686610
    // `flags & ~0x100 | 0xC0` (the raid 0x584940 `| 0x80`), the Sell 0x686740
    // `flags & ~0x340 | 0x240`. Consumed at the WEEKLY rollover: 0x200 -> the sale pass
    // 0x6654C0 (Gang_SellCell 0x6D8E60 by the occupier's command), 0x80 -> the
    // destroyed-cell pass 0x557A40 (0x557AF0). 0 = none, 1 = raze (0x80) booked, 2 = sale
    // (0x200) booked.
    std::uint8_t pending_disposal() const {
        return (order_flags & 0x80) != 0 ? 1 : (order_flags & 0x200) != 0 ? 2 : 0;
    }
    // Racket binding (tag-15 occupier owner bits / cell
    // vtbl+0xB0/0xB4): the gang running this business's racket, -1 = none.
    std::int8_t racket_gang = -1;
    std::uint8_t racket_level = 0;   // protection level 1..3 (demand scaling)
    // Occupier presence (cell vtbl+0xA8 != 0): a tag-15 occupier/racket
    // marker (section-5 L8 / section-15) or a runner binds here; freshly
    // developed businesses get their shopkeeper at init (0x58E9A0 ensure-
    // occupier). 0x627A20 income and 0x627C50 costs are GATED on this — a
    // truly ownerless cell moves no money at all.
    std::uint8_t occupied = 0;
    // Knownness (Round-3): "does gang g know this building" —
    // the retail cell +0x28 low nibble, one bit per gang 0..3, tested by
    // Cell_IsKnownToGang 0x5256A0 (vt+0x90). Written by the
    // writer set (arrival W1, watch/scout order W2/W3, interrogation W4,
    // newspaper W5, occupier install W6, know-all civic seeds W7 + the
    // rebuild copy 0x527CE0 — churn does NOT reset this field). The ONLY
    // clear is the occupier-removal teardown arm (0x525710/0x526570). NO
    // decay. Serialized sparsely in the GOCS v18 tail; retail packs the
    // nibble into the business-cell state byte (0x5243B0).
    std::uint8_t known_mask = 0;
    // The order flag word (cell vt+0x88 get / vt+0x8C
    // set) the area execs and the 0x4D8EA0 candidate test share — bit 2
    // Explore danger/done, bit 4 Extort own-racket / refused / danger
    // (0x4D8EA0 kind 0x12, every 0x4DD9C0 fail arm, the 0x4D0B10 ph1 danger
    // arm), 0x10 intimidated; bits 1 (served this week) and 8 (refused) are
    // the Collect exec's (unwired). Kept on the master cell. The
    // clear writer is not located; the recode clears the word at the week
    // rollover (OrderSystem::tick on the week change — reduction). GOCS v40
    // tail (b), sparse.
    // FLAG-100 (.4): the word is retail's 11 bits (+0x38 bits 3..13,
    // vt+0x88 0x5275A0 `(this[14] >> 3) & 0x7FF`, vt+0x8C 0x5275B0), loaded from the cell
    // pack's bytes 6..7 (0x5243B0). 0x40 = not operational (the 0x627A20 window), 0x80 =
    // raze, 0x100 = operational (kOpFlag), 0x200 = sale pending, 0x400. The rollover keeps
    // 0x1C0 (0x663A00). High byte: GOCS v86 tail.
    std::uint16_t order_flags = 0;
    // Occupier attitude bytes (tag-15 stream +14/+18): extortion resistance
    // inputs — resistance(g) = (hostility[g] - fear[g] + 256) >> 1.
    std::uint8_t occ_hostility[4] = {128, 128, 128, 128};
    std::uint8_t occ_fear[4] = {128, 128, 128, 128};
    // S40 (.1): the tag-15 occupier's +0x24 bits 20..23 (0x5A4720 /
    // 0x5A4780; its ctor 0x5A1580 clears them): bit g = the keeper tipped the police
    // off about gang g - the Collect (0x4CD730) and Extort (0x4DD9C0) refusals and
    // Intimidate's keeper arm (0x4DE030), each after the crime it files. Kept on the
    // cell that carries the keeper's attitude pair. GOCS v79.
    std::uint8_t occ_tip_marks = 0;
    // Multi-tile master redirect: for a secondary cell, the master's fine coords
    // (in the same block); 0xFFFF when this cell is itself a master / standalone.
    std::uint16_t master_col = 0xFFFF;
    std::uint16_t master_row = 0xFFFF;
    // Illegal-premises instance living in this cell's slot (types 2/4 baked;
    // runtime SetUpBusiness installs new ones on business cells).
    std::optional<CellPremises> premises;

    std::uint16_t ground_tile() const { return levels.empty() ? 0 : levels[0]; }
    std::uint8_t level_count() const { return static_cast<std::uint8_t>(levels.size()); }
    bool is_business() const {
        return cls == CellClass::Business || cls == CellClass::BusinessB ||
               cls == CellClass::Variant9 || cls == CellClass::Type5;
    }
    // Predicate (Cell_IsKnownToGang 0x5256A0): gang g's knownness bit.
    bool known_to(int gang) const {
        return gang >= 0 && gang < 4 &&
               (known_mask & (1u << static_cast<unsigned>(gang))) != 0;
    }
};

// Who owns/runs a cell — the resolved ownership layer of
// Every building cell answers one of these; the racket (protection) binding is
// a separate overlay (Cell::racket_gang) that can sit on top of Independent.
enum class CellOwner : std::uint8_t {
    None,         // buildable/vacant: no occupier, no gang (earns nothing)
    Independent,  // civilian tag-15 occupier runs it (the ordinary city economy)
    GangRun,      // a gang runs it directly (HQ buildings, bought businesses)
    RunnerRun,    // a tag-28 runner person operates it for his gang
    Civic,        // municipal / charity / warehouse compounds
};

// Resolve a MASTER cell's owner (callers resolve secondaries to the master
// first). Order mirrors the original's vt+0xA8 runner dispatch: gang binding
// beats the civilian occupier; civic types never trade.
inline CellOwner cell_owner_of(const Cell& c) {
    if (c.type == 6 || c.type == 7 || c.type == 8) return CellOwner::Civic;
    if (c.runner_entity > 0) return CellOwner::RunnerRun;
    if (c.runner_gang >= 0) return CellOwner::GangRun;
    if (c.occupied) return CellOwner::Independent;
    return CellOwner::None;
}

class CityGrid {
public:
    // Build from a decompressed scenario's section-2 payload. Returns nullopt if
    // the walk desyncs (a type the loader would reject) — same invariant as the
    // Python self-check (cursor must land on section length).
    static std::optional<CityGrid> from_section2(const data::Bytes& section2);

    // Build from generator output (core/map/city_gen): `cells` must be dense
    // block-major (25 per block, sub row-major — the loader's own order) with
    // fine coords already stamped. Blocks default to zero claims, protection
    // tier 2 ("Normal", the stock default), lastBizCount = 0 (the block ctor
    // 0x545890) and minLV = 0.
    static CityGrid from_generated(std::uint32_t w, std::uint32_t h,
                                   std::vector<Cell>&& cells,
                                   std::vector<std::uint32_t>&& block_zones,
                                   std::vector<std::uint8_t>&& block_lvs);

    std::uint32_t width() const { return width_; }    // block columns
    std::uint32_t height() const { return height_; }  // block rows
    std::uint32_t fine_width() const { return width_ * 5; }
    std::uint32_t fine_height() const { return height_ * 5; }
    std::size_t cell_count() const { return cells_.size(); }

    const std::vector<Cell>& cells() const { return cells_; }
    std::vector<Cell>& cells_mutable() { return cells_; }   // sim (tills/churn)

    // Cell at fine coords, or nullptr if out of range / absent.
    const Cell* at(std::uint32_t fine_col, std::uint32_t fine_row) const;
    Cell* at_mutable(std::uint32_t fine_col, std::uint32_t fine_row) {
        return const_cast<Cell*>(
            static_cast<const CityGrid*>(this)->at(fine_col, fine_row));
    }

    // (16b): the charity classifier 0x55EBD0 — 0 soup
    // kitchen / 1 church / 2 orphanage, -1 = not a charity cell. Citygen
    // stamps the sub-kind into civic_kind, and the scenario loader reads it
    // (the 0x55E810 body's +0x44 dword); a cell without it
    // (civic_kind 0xFF) classifies by footprint —
    // §type-7 pins soup kitchens SINGLE-CELL vs the multi-cell
    // church/orphanage compounds.
    int charity_subkind(std::uint32_t fine_col, std::uint32_t fine_row) const {
        const Cell* c = at(fine_col, fine_row);
        if (!c || c->type != 7) return -1;
        if (c->civic_kind != 0xFF) return c->civic_kind;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
            return 1;   // footprint part: church/orphanage compound
        static const int dx[4] = {1, -1, 0, 0};
        static const int dy[4] = {0, 0, 1, -1};
        for (int i = 0; i < 4; ++i) {
            const Cell* n = at(fine_col + static_cast<std::uint32_t>(dx[i]),
                               fine_row + static_cast<std::uint32_t>(dy[i]));
            if (n && n->master_col == fine_col && n->master_row == fine_row)
                return 1;   // footprint master: multi-cell compound
        }
        return 0;   // single-cell charity = the soup kitchen
    }

    // Per-block per-gang claim strengths (block header bytes 8..11 ->
    // block+0x6A..+0x6D; gang grid B mirrors them).
    const std::array<std::uint8_t, 4>* block_claims(std::uint32_t bcol,
                                                    std::uint32_t brow) const {
        if (bcol >= width_ || brow >= height_) return nullptr;
        return &block_claims_[static_cast<std::size_t>(brow) * width_ + bcol];
    }
    // The racket-owner setter 0x526570's claim steps — block
    // +0x6A+g -1 for the departing owner (@0x5265E4; at 0 the gang's grid-B
    // territory bit clears, 0x40200E) and +1 for the new one (@0x52682A,
    // grid-B set 0x405420). The recode's territory reads the byte itself.
    void step_block_claim(std::uint32_t fine_col, std::uint32_t fine_row, int gang,
                          int delta) {
        if (gang < 0 || gang > 3) return;
        const std::uint32_t bc = fine_col / 5u, br = fine_row / 5u;
        if (bc >= width_ || br >= height_) return;
        std::uint8_t& b =
            block_claims_[static_cast<std::size_t>(br) * width_ + bc][static_cast<std::size_t>(gang)];
        const int v = static_cast<int>(b) + delta;
        b = static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    }
    // Runtime claims mutate (the extort spiral-claim plants turf; gang
    // elimination clears it) — the GOCS v13 loader restores the plane.
    std::array<std::uint8_t, 4>* block_claims_mutable(std::uint32_t bcol,
                                                      std::uint32_t brow) {
        if (bcol >= width_ || brow >= height_) return nullptr;
        return &block_claims_[static_cast<std::size_t>(brow) * width_ + bcol];
    }
    // Per-block per-gang protection LEVEL (header bytes 13..16 -> block+0x79..C;
    // stock default 2 "Normal"). Multiplies racket demand.
    const std::array<std::uint8_t, 4>* block_prot_levels(std::uint32_t bcol,
                                                         std::uint32_t brow) const {
        if (bcol >= width_ || brow >= height_) return nullptr;
        return &block_prot_[static_cast<std::size_t>(brow) * width_ + bcol];
    }
    std::array<std::uint8_t, 4>* block_prot_levels_mutable(std::uint32_t bcol,
                                                           std::uint32_t brow) {
        if (bcol >= width_ || brow >= height_) return nullptr;
        return &block_prot_[static_cast<std::size_t>(brow) * width_ + bcol];
    }
    // Block development state: zone id (+0x64, header
    // bytes 4..7), lastBusinessCount (+0x6E, byte 2), minLandValue (+0x6F,
    // byte 3). Zones drive the develop picker; last/min feed the (data-dead)
    // weekly LV rescale.
    std::uint32_t block_zone(std::size_t blk) const {
        return blk < block_zone_.size() ? block_zone_[blk] : 58;
    }
    void set_block_zone(std::size_t blk, std::uint32_t z) {
        if (blk < block_zone_.size()) block_zone_[blk] = z;
    }
    std::uint8_t block_last_biz(std::size_t blk) const {
        return blk < block_last_biz_.size() ? block_last_biz_[blk] : 0;
    }
    void set_block_last_biz(std::size_t blk, std::uint8_t v) {
        if (blk < block_last_biz_.size()) block_last_biz_[blk] = v;
    }
    std::uint8_t block_min_lv(std::size_t blk) const {
        return blk < block_min_lv_.size() ? block_min_lv_[blk] : 0;
    }
    // The block's event counters. +0x76 (i16) counts
    // the cell event-byte sets in the block since its last clear; +0x74 (u8)
    // is the weekly-normalised heat 255*(+0x76)/max over all blocks
    // (0x65FA00 L156-203). Both zero at block init (0x545890 L58). GOCS v53.
    struct BlockEvents {
        std::int16_t count = 0;   // +0x76
        std::uint8_t heat = 0;    // +0x74
    };
    BlockEvents block_events(std::uint32_t bcol, std::uint32_t brow) const {
        if (bcol >= width_ || brow >= height_) return {};
        const std::size_t i = static_cast<std::size_t>(brow) * width_ + bcol;
        return i < block_events_.size() ? block_events_[i] : BlockEvents{};
    }
    BlockEvents* block_events_mutable(std::size_t blk) {
        if (blk >= static_cast<std::size_t>(width_) * height_) return nullptr;
        if (block_events_.size() != static_cast<std::size_t>(width_) * height_)
            block_events_.resize(static_cast<std::size_t>(width_) * height_);
        return &block_events_[blk];
    }
    // The cell event-byte setter 0x61F7F0 (cell vt+0x2C): cell+8 = v, then
    // ++block+0x76 when v != 0, else block+0x76 = 0. Writes the cell itself
    // (no master redirect: the slot is the base class's).
    void set_event_flags(Cell& c, std::uint8_t v) {
        c.event_flags = v;
        BlockEvents* b = block_events_mutable(cell_index_of(c) / 25);
        if (!b) return;
        if (v != 0)
            b->count = static_cast<std::int16_t>(b->count + 1);
        else
            b->count = 0;
    }
    // The callers' read-modify-write: vt+0x2C(vt+0x28() | bits).
    void or_event_flags(Cell& c, std::uint8_t bits) {
        set_event_flags(c, static_cast<std::uint8_t>(c.event_flags | bits));
    }
    // 0x65FA00 L156-203: every block +0x74 = 0, max = max(+0x76); when max
    // != 0, +0x74 = 255*(+0x76)/max (i16 maths, truncating).
    void normalise_block_heat() {
        const std::size_t n = static_cast<std::size_t>(width_) * height_;
        if (block_events_.size() != n) block_events_.resize(n);
        int mx = 0;
        for (BlockEvents& b : block_events_) {
            b.heat = 0;
            if (mx < b.count) mx = b.count;
        }
        if (mx == 0) return;
        for (BlockEvents& b : block_events_)
            b.heat = static_cast<std::uint8_t>(255 * b.count / mx);
    }
    // 0x602E80 (the 0x5FDDB0 management-screen entry): vt+0x2C(0) on every
    // cell of the 5W x 5H grid, rows outer — every event byte and so every
    // block +0x76 back to 0 (+0x74 keeps the normalised value).
    void clear_event_flags() {
        for (Cell& c : cells_) c.event_flags = 0;
        for (BlockEvents& b : block_events_) b.count = 0;
    }
    // Cells are stored block-major (25 per block, engine order): direct slot
    // access for the per-block churn walk.
    Cell& cell_at_slot(std::size_t blk, int sub) {
        return cells_[blk * 25 + static_cast<std::size_t>(sub)];
    }
    // Churn log: indices of cells converted by develop/demolish this session
    // (native-save patch list — the scenario grid does not know about them).
    std::vector<std::uint32_t>& churn_log() { return churn_log_; }
    const std::vector<std::uint32_t>& churn_log() const { return churn_log_; }
    void log_churn(std::size_t cell_index) {
        const auto v = static_cast<std::uint32_t>(cell_index);
        for (std::uint32_t x : churn_log_)
            if (x == v) return;
        churn_log_.push_back(v);
    }
    std::size_t cell_index_of(const Cell& c) const {
        return static_cast<std::size_t>(&c - cells_.data());
    }
    // Number of blocks claimed by `gang` (claim strength > 0).
    int claimed_blocks(int gang) const {
        if (gang < 0 || gang > 3) return 0;
        int n = 0;
        for (const auto& c : block_claims_)
            if (c[static_cast<std::size_t>(gang)] > 0) ++n;
        return n;
    }

    // ---- section-2 header extras (additive; 18_scenario_files §2) ---------
    // rngSeed (stream +0 -> dword_9008E4; the MP desync fingerprint) and the
    // authored week counter (stream +42 -> city[2405]; 0 in stock scenes).
    std::uint32_t rng_seed() const { return rng_seed_; }
    std::uint32_t start_week() const { return start_week_; }
    // Stream +20 -> city+0x16E0 (city[1464]), the person
    // appearance seed bias (0x53D690 srand(person+0x40 + city+0x16E0)). The
    // loader 0x450F80 reads it @0x4514E8 between +0x16F4 (+16) and the
    // +0x16D8 speed byte (+24); its only other writer is the city ctor
    // 0x650EE0 (a rand() roll, then 0 before it returns), so a city that
    // never loads a section 2 (the generated city) keeps 0.
    std::uint32_t appearance_seed() const { return appearance_seed_; }

    // ---- (PLANNER-5F2F60 (a)): the car planners' map data ---------
    // The 4 + 4 avenue records city+800+68i (the vertical ones: a block COLUMN)
    // and city+1072+68i (the horizontal ones: a block ROW), dword +0 of each
    // 17-dword record (the rest is runtime state: vehicle list heads,
    // iterators). The master loader 0x657D90 reads them from section 2's
    // header (L707-L716: 4 x {col_i, row_i} dwords at stream +70..+101, after
    // the 16 bytes read into city+9624); the generator writes them for a
    // generated city (CityGenResult::avenue_cols / avenue_rows). Data\street.ver
    // and street.hor are NOT the records: 0x6548A0 is the street-name pool
    // picker and 0x654AD0 only READS rec[0] to copy the avenue's name into its
    // second label slot. Retail loops all four records (0x5F6880's turn rule,
    // the arrival test 0x5F5BE0, 0x5F4DC0, the bridge waypoint 0x5F26D0), so
    // every record's value matters. -1 on a generated city whose roll found no
    // row / column (a recode-only outcome).
    std::int32_t avenue_col(int i) const {
        return (i >= 0 && i < 4) ? avenue_cols_[static_cast<std::size_t>(i)] : -1;
    }
    std::int32_t avenue_row(int i) const {
        return (i >= 0 && i < 4) ? avenue_rows_[static_cast<std::size_t>(i)] : -1;
    }
    void set_avenue_records(const std::array<std::int32_t, 4>& cols,
                            const std::array<std::int32_t, 4>& rows) {
        avenue_cols_ = cols;
        avenue_rows_ = rows;
    }
    // The river band bytes city+5336 (0x14D8, the band's top fine row) and
    // city+5337 (0x14D9, its bottom fine row): section 0 on an authored city
    // (0x657D90 L645-L650, Section0Global::b5336 / b5337), the 0x5330C0 march
    // on a generated one (L642-L643 / L668-L669 / L833-L836: 5 * min row and
    // 5 * max row + 4; no river: 5H and H + 4). 0x5F2F60 reads both
    // (0x5F3040-0x5F306A) to choose the flood 0x5F6880 over the greedy tracer.
    // A city that never set them keeps zeros.
    std::uint8_t river_band_top() const { return river_band_top_; }
    std::uint8_t river_band_bottom() const { return river_band_bottom_; }
    void set_river_band(std::uint8_t top, std::uint8_t bottom) {
        river_band_top_ = top;
        river_band_bottom_ = bottom;
    }

    // ---- section-3 zone/overlay planes (additive; set by World::load) -----
    // 4 x W*H bytes, block-index bx + by*W (city[610..613]; zone-class /
    // overlay semantics per 02_city_weekly). Empty until a scenario with a
    // parsed section 3 loads.
    void set_zone_planes(const std::array<std::vector<std::uint8_t>, 4>& p) {
        zone_planes_ = p;
    }
    const std::vector<std::uint8_t>& zone_plane(int p) const {
        static const std::vector<std::uint8_t> kEmpty;
        return (p >= 0 && p < 4) ? zone_planes_[static_cast<std::size_t>(p)]
                                 : kEmpty;
    }
    std::uint8_t zone_plane_at(int p, std::uint32_t bcol, std::uint32_t brow) const {
        if (p < 0 || p >= 4 || bcol >= width_ || brow >= height_) return 0;
        const auto& pl = zone_planes_[static_cast<std::size_t>(p)];
        const std::size_t i = static_cast<std::size_t>(brow) * width_ + bcol;
        return i < pl.size() ? pl[i] : 0;
    }

    // ---- section-13 street names (additive; set by World::load) -----------
    // vertical[i] names the street line between block columns i-1 and i
    // (AVE/RD, W+1 entries incl. both map edges); horizontal[j] likewise for
    // block rows (ST, H+1 entries).
    void set_street_names(std::vector<std::string> vertical,
                          std::vector<std::string> horizontal) {
        street_v_ = std::move(vertical);
        street_h_ = std::move(horizontal);
    }
    const std::vector<std::string>& street_names_vertical() const { return street_v_; }
    const std::vector<std::string>& street_names_horizontal() const { return street_h_; }

private:
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::vector<Cell> cells_;                 // dense, indexed by fine_row*fine_width + fine_col
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::vector<std::size_t> index_;          // fine grid -> cells_ index (kNone if none)
    std::vector<std::array<std::uint8_t, 4>> block_claims_;  // per block
    std::vector<std::array<std::uint8_t, 4>> block_prot_;    // per block (bytes 13..16)
    std::vector<std::uint32_t> block_zone_;       // header bytes 4..7 (+0x64)
    std::vector<std::uint8_t> block_last_biz_;    // header byte 2 (+0x6E)
    std::vector<std::uint8_t> block_min_lv_;      // header byte 3 (+0x6F)
    std::vector<BlockEvents> block_events_;       // +0x76 / +0x74 (lazy)
    std::vector<std::uint32_t> churn_log_;        // converted cell indices
    std::uint32_t rng_seed_ = 0;                  // section-2 header +0
    std::uint32_t start_week_ = 0;                // section-2 header +42
    std::uint32_t appearance_seed_ = 0;           // section-2 header +20
    std::array<std::int32_t, 4> avenue_cols_{{-1, -1, -1, -1}};   // city+800+68i
    std::array<std::int32_t, 4> avenue_rows_{{-1, -1, -1, -1}};   // city+1072+68i
    std::uint8_t river_band_top_ = 0;             // city+5336
    std::uint8_t river_band_bottom_ = 0;          // city+5337
    std::array<std::vector<std::uint8_t>, 4> zone_planes_;   // section 3
    std::vector<std::string> street_v_;           // section 13 (W+1 names)
    std::vector<std::string> street_h_;           // section 13 (H+1 names)
};

// ---- (wave-15): the Buy Premises SETTLEMENT CONTRACT ------------------
// The exact cell set Person_PurchasePropertyAtTile 0x4CC8F0 can transfer,
// shared verbatim by the stage gate (game/target_gate.h) and the settle
// (OrderSystem::settle_buy) so they can never disagree again.
// Retail truth (the 0x4CC8F0 corpus text):
//   * cell type 1..11, owner-gang slot EMPTY (vt+0x68 == 15 — a cell any
//     gang already runs refuses; the exec's rival check fires
//     Msg_OrderFailed before the sweep ever settles);
//   * a VACANT cell (vt+0xDC, ln 310-318: Cell::vacant, was the
//     recode's closed_weeks stand-in): any 1..11 cell is purchasable — the
//     settle razes it through 0x557AF0 and the gang takes the Lot at the
//     master's position (World::buy_vacant), no runner stationed;
//   * open business masters (retail types 3/9 — the recode business
//     family carries its 3/5/9 classes through is_business());
//   * type-6 warehouses (ln 282-297; quote 0x5271C0 type-6 arm);
//   * type-7 charity ONLY as sub-kind 0 soup kitchens (0x55EBD0 == 0 —
//     churches/orphanages fall through unpurchasable).
// Everything else (residential, civic 8, church compounds, ...) never
// settles — and therefore must never STAGE (retail's candidate lists tint
// blue exactly the purchasable set; an off-list pick refuses at stage with
// the deny beep).
enum class BuyTarget : std::uint8_t {
    No,           // never settles: refuse at stage
    Business,     // open business master (civilian-run)
    Warehouse,    // type-6 warehouse
    Kitchen,      // type-7 charity sub-kind 0 (soup kitchen)
    ClosedShell,  // A vacant cell (vt+0xDC): razed, the gang takes the Lot
    Lot,          // An unowned type-1 lot (0x6937D0's centre lots)
};

inline BuyTarget buy_target_class(const CityGrid& grid, int fc, int fr) {
    const Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                            static_cast<std::uint32_t>(fr));
    if (!c) return BuyTarget::No;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const Cell* m = grid.at(c->master_col, c->master_row);
        if (m) c = m;
    }
    if (c->type < 1 || c->type > 11) return BuyTarget::No;
    if (c->runner_gang >= 0) return BuyTarget::No;   // vt+0x68 != 15
    // A Lot first (0x557AF0 has no type-1 arm: the vacant arm only installs the
    // command, the recode's Lot buy). Reduction: every Lot is taken as vacant (the flag is
    // forced on a Lot by any vt+0xD8 write; a Lot that never took one - a generated city's -
    // would fall to 0x4CC8F0's default arm and settle nothing).
    if (c->type == 1) return BuyTarget::Lot;
    if (c->vacant) return BuyTarget::ClosedShell;
    if (c->is_business()) return BuyTarget::Business;
    if (c->type == 6) return BuyTarget::Warehouse;
    if (c->type == 7 &&
        grid.charity_subkind(c->fine_col, c->fine_row) == 0)
        return BuyTarget::Kitchen;
    return BuyTarget::No;
}

// The vacant-flag setter vt+0xD8 = 0x5274F0 (one slot in every cell class's
// vtable): `bit4 := (vt+0x20 == 1) ? 1 : v`, so a type-1 Lot stays vacant whatever an
// install passes.
inline void set_vacant(Cell& c, bool v) { c.vacant = c.type == 1 ? true : v; }

// (NIBBLES-40): the +0x40 nibbles. vt+0xA0 = 0x527920 returns gang g's nibble (0
// for g outside 0..3); vt+0xA4 = 0x527980 stores min(v, 4) (any other g writes nothing).
inline int gang_nibble(const Cell& c, int g) {
    if (g < 0 || g > 3) return 0;
    return (c.gang_nibbles >> (4 * g)) & 0xF;
}
inline void set_gang_nibble(Cell& c, int g, int v) {
    if (g < 0 || g > 3) return;
    const int n = v < 0 ? 0 : v > 4 ? 4 : v;
    const unsigned sh = static_cast<unsigned>(4 * g);
    c.gang_nibbles = static_cast<std::uint16_t>((c.gang_nibbles & ~(0xFu << sh)) |
                                                (static_cast<unsigned>(n) << sh));
}
// 0x525710 L127-L131: a change of occupier (vt+0xAC with a new object, the null one
// included) writes vt+0xA4(g, 0) for g = 0..3.
inline void clear_gang_nibbles(Cell& c) { c.gang_nibbles = 0; }

// ---- knownness writer/clear primitives (Round-3 §5) ----------
// The recode analogue of the cell vtable trio: resolve (fc,fr) to its MASTER
// cell and set/clear gang g's bit. Writers gate on the building/business
// type family 1..11 — the watch-step's own GetType gate (0x4CE760 case 3);
// roads (0), alleys (12/13) and outside carry no panel intel, so bits there
// would be dead weight the sparse v18 tail then serializes. Returns the
// master cell touched (nullptr when out of range / gated off).
inline Cell* reveal_cell_to_gang(CityGrid& grid, std::uint32_t fc,
                                 std::uint32_t fr, int gang) {
    if (gang < 0 || gang > 3) return nullptr;
    Cell* c = grid.at_mutable(fc, fr);
    if (!c) return nullptr;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
        c = grid.at_mutable(c->master_col, c->master_row);
    if (!c || c->type < 1 || c->type > 11) return nullptr;
    c->known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
    return c;
}
// The teardown arm (Cell_ClearKnownToGang 0x5256C0 via the 0x525710 occupier
// removal — THE only clear path in the retail image): when gang g's
// unit/marker leaves a building, g's bit drops (scouted knowledge that gang
// had before occupying is wiped too — the documented retail quirk).
inline void conceal_cell_from_gang(Cell& c, int gang) {
    if (gang < 0 || gang > 3) return;
    c.known_mask &= static_cast<std::uint8_t>(
        ~(1u << static_cast<unsigned>(gang)));
}

}  // namespace goc::core
