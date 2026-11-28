#include "core/map/city_grid.h"

#include <algorithm>
#include <cstring>

namespace goc::core {
namespace {

// Bounds-checked stream cursor over the section-2 payload.
struct Reader {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;

    std::uint8_t u8(std::size_t off) {
        if (off >= n) { ok = false; return 0; }
        return p[off];
    }
    std::uint16_t u16(std::size_t off) {
        if (off + 2 > n) { ok = false; return 0; }
        std::uint16_t v; std::memcpy(&v, p + off, 2); return v;
    }
    std::uint32_t u32(std::size_t off) {
        if (off + 4 > n) { ok = false; return 0; }
        std::uint32_t v; std::memcpy(&v, p + off, 4); return v;
    }
};

constexpr std::size_t kHeader = 324;

// Reads the base body (obj_00780890); captures cell_id, col, row and the level
// arrays (array1 = template ids, array2 = per-level row lifts).
std::size_t read_base(Reader& r, std::size_t c, std::uint8_t& cell_id, std::uint8_t& col,
                      std::uint8_t& row, std::vector<std::uint16_t>& levels,
                      std::vector<std::uint8_t>& lifts, std::uint8_t& overlay,
                      std::vector<CellProp>& props, std::uint16_t words[3],
                      std::uint8_t& skip_mask) {
    cell_id = r.u8(c);       // base body byte 0 = class id -> runtime cell+0x07
    col = r.u8(c + 1);
    row = r.u8(c + 2);
    overlay = r.u8(c + 3);   // cell byte +6: tag-7 ground-overlay selector (0xFF = none)
    c += 4;
    std::uint32_t n05 = r.u32(c); c += 4;
    // Corrupt-count guard: each descriptor is 13 bytes, so a count that cannot
    // fit in the remaining payload is garbage (the Scene2_40x36 dev leftover
    // reads n05 = 0xFFFFFFFF here and previously ballooned gigabytes of
    // CellProps before the first r.ok check).
    if (!r.ok || static_cast<std::uint64_t>(n05) * 13ull >
                     static_cast<std::uint64_t>(r.n - c)) {
        r.ok = false;
        return c;
    }
    // n05 x 13-byte street-furniture descriptors (readers sub_44CB70/sub_7126D0):
    // +0 facingN +1 facingF +2 part +3 u16 typeIdx +5 detail +6 kind
    // +7 u16 fineCol +9 u16 fineRow +11 i8 subX +12 i8 subY.
    // kind 15 or fineCol 0xFFFF = unplaced (the loader skips cell registration).
    props.clear();
    for (std::uint32_t i = 0; i < n05; ++i) {
        const std::size_t o = c + 13u * i;
        const std::uint8_t kind = r.u8(o + 6);
        const std::uint16_t fc = r.u16(o + 7);
        if (kind == 15 || fc == 0xFFFF) continue;
        CellProp p;
        p.facing = r.u8(o + 0);
        p.facing_flip = r.u8(o + 1);
        p.part = r.u8(o + 2);
        p.type_idx = r.u16(o + 3);
        p.detail = r.u8(o + 5);
        p.kind = kind;
        p.sub_x = static_cast<std::int8_t>(r.u8(o + 11));
        p.sub_y = static_cast<std::int8_t>(r.u8(o + 12));
        props.push_back(p);
    }
    c += 13u * n05;
    c += 1;
    std::uint8_t n08 = r.u8(c); c += 1;
    levels.clear();
    levels.reserve(n08);
    for (std::uint8_t i = 0; i < n08; ++i) levels.push_back(r.u16(c + 2u * i));
    c += static_cast<std::size_t>(n08) * 2;  // word array (level template ids)
    lifts.clear();
    lifts.reserve(n08);
    for (std::uint8_t i = 0; i < n08; ++i) lifts.push_back(r.u8(c + i));
    c += n08;                                // byte array (per-level lift)
    // Content-struct trailer: words +0x0C/+0x0E/+0x10 (word_0c, def_tile_lo,
    // def_tile_hi — the cut-away interior template ids) + skip mask +0x12.
    words[0] = r.u16(c);
    words[1] = r.u16(c + 2);
    words[2] = r.u16(c + 4);
    c += 6;
    skip_mask = r.u8(c);
    c += 1;
    return c;
}

// Advance past a tagged entity list (crossroad/type5); stock scenes always count 0.
// Returns false (via r.ok) if a non-empty list is present (unsupported in the MVP).
std::size_t skip_entity_list(Reader& r, std::size_t c) {
    std::uint32_t count = r.u32(c); c += 4;
    if (count != 0) r.ok = false;  // MVP: stock scenes have no embedded entities
    return c;
}

}  // namespace

std::optional<CityGrid> CityGrid::from_section2(const data::Bytes& s2) {
    Reader r{s2.data(), s2.size()};
    CityGrid g;
    g.width_ = r.u32(8);
    g.height_ = r.u32(12);
    // Header extras (18_scenario_files §2): the MSVC-LCG seed and the
    // authored week counter (city[2405]; 0 in stock scenes, >0 in saves).
    g.rng_seed_ = r.u32(0);
    g.start_week_ = r.u32(42);
    g.appearance_seed_ = r.u32(20);   // city+0x16E0 (0x4514E8)
    // The avenue records' dword +0 (0x657D90 L707-L716: per i, the
    // column into city+800+68i, then the row into city+1072+68i).
    for (std::size_t i = 0; i < 4; ++i) {
        g.avenue_cols_[i] = static_cast<std::int32_t>(r.u32(70 + 8 * i));
        g.avenue_rows_[i] = static_cast<std::int32_t>(r.u32(74 + 8 * i));
    }
    if (!r.ok || g.width_ == 0 || g.height_ == 0) return std::nullopt;
    // Sanity cap: reject garbage header dims before sizing any storage. Real
    // maps are 40x32..40x64; 512x512 blocks (6.5M cells) is far beyond any
    // authorable city yet small enough that a corrupt header can't OOM us.
    if (g.width_ > 512 || g.height_ > 512) return std::nullopt;

    const std::uint32_t nvert = (g.width_ + 1) * (g.height_ + 1);
    std::size_t c = kHeader;
    for (std::uint32_t i = 0; i < nvert; ++i) {
        std::uint32_t v = r.u32(c); c += 4;
        if (v != 0) c += 12;   // present vertex: u8x4 + 4x u16
        if (!r.ok) return std::nullopt;
    }

    g.index_.assign(static_cast<std::size_t>(g.fine_width()) * g.fine_height(), kNone);
    g.cells_.reserve(static_cast<std::size_t>(g.width_) * g.height_ * 25);
    g.block_claims_.assign(static_cast<std::size_t>(g.width_) * g.height_, {});
    g.block_prot_.assign(static_cast<std::size_t>(g.width_) * g.height_, {});
    g.block_zone_.assign(static_cast<std::size_t>(g.width_) * g.height_, 58);
    g.block_last_biz_.assign(static_cast<std::size_t>(g.width_) * g.height_, 0);
    g.block_min_lv_.assign(static_cast<std::size_t>(g.width_) * g.height_, 0);

    for (std::uint32_t blk = 0; blk < g.width_ * g.height_; ++blk) {
        const std::uint32_t bcol = blk % g.width_;
        const std::uint32_t brow = blk / g.width_;
        // Block header (17 bytes; serializer 0x54F460 writes, in order): u8 landValue
        // (block+0x68 — the economy's LV>>4 band input), u8 minLV(+0x6F), u8 +0x69,
        // u8 lastBizCount(+0x6E), u32 zone(+0x64), u32 gangInfluence(+0x6A), u8 +0x78
        // (cut-away opt-out flag, renderer sub_5C7430 gate), u32 protectionTiers(+0x79).
        // The loader 0x54EE90 reads bytes 1..3 in a different order (below), so every
        // retail save->load rotates them; we read as the loader.
        // Bytes 8..11 = per-gang claim strengths (block+0x6A..D; gang grid B
        // mirrors them 100%).
        const std::uint8_t block_lv = r.u8(c);
        const std::uint8_t block_no_cut = r.u8(c + 12);
        // Loader field order: byte 1 = district style
        // (+0x69), byte 2 = lastBusinessCount (+0x6E), byte 3 = minLV (+0x6F),
        // bytes 4..7 = zone id (+0x64).
        g.block_last_biz_[blk] = r.u8(c + 2);
        g.block_min_lv_[blk] = r.u8(c + 3);
        g.block_zone_[blk] = r.u32(c + 4);
        for (int gcl = 0; gcl < 4; ++gcl) {
            g.block_claims_[blk][static_cast<std::size_t>(gcl)] =
                r.u8(c + 8 + static_cast<std::size_t>(gcl));
            // Bytes 13..16 = per-gang protection tier (block+0x79..C; stock 2).
            g.block_prot_[blk][static_cast<std::size_t>(gcl)] =
                r.u8(c + 13 + static_cast<std::size_t>(gcl));
        }
        c += 17;
        for (int sub = 0; sub < 25; ++sub) {
            std::uint8_t type = r.u8(c);
            std::int32_t f02 = static_cast<std::int32_t>(r.u32(c + 1));
            std::uint32_t f03 = r.u32(c + 5);
            c += 9;
            if (!r.ok) return std::nullopt;
            std::int32_t s16 = f02 & 0xFFFF;
            if (s16 >= 0x8000) s16 -= 0x10000;
            const std::uint32_t f03lo = f03 & 0xFFFF;

            std::uint8_t cell_id = 0, col = 0, row = 0, overlay = 0xFF;
            std::vector<std::uint16_t> levels;
            std::vector<std::uint8_t> lifts;
            std::vector<CellProp> props;
            std::uint16_t words[3] = {0xFFFF, 0xFFFF, 0xFFFF};
            std::uint8_t skip_mask = 0;
            const std::size_t base_end = read_base(r, c, cell_id, col, row, levels,
                                                   lifts, overlay, props, words, skip_mask);
            c = base_end;

            CellClass cls;
            std::size_t extra;
            // Type-0 body bytes 0/1 = shape (cell+0x29, directed lane code) and
            // attr (cell+0x28: bit0 pavement, bit1 road-net).
            std::uint8_t shape = 0xFF, attr = 0;
            if (type == 0) {
                shape = r.u8(base_end);
                attr = r.u8(base_end + 1);
            }
            if (type == 0 && f03lo == 0)       { cls = CellClass::EmptyLot;   extra = 5; }
            else if (type == 0)                { cls = CellClass::Road;       extra = 7; }
            else if (type == 1)                { cls = CellClass::Lot;        extra = 12; }
            else if (type == 2)                { cls = CellClass::Building;   extra = 57; }
            else if (type == 3)                { cls = (s16 == -1) ? CellClass::Business : CellClass::BusinessB; extra = 45; }
            else if (type == 4)                { cls = CellClass::Type4;      extra = 60; }
            else if (type == 5)                { cls = CellClass::Type5;      extra = 45; }
            else if (type == 6)                { cls = CellClass::Crossroad;  extra = 12 + 6 + 4; }
            else if (type == 7)                { cls = CellClass::Variant7;   extra = 24; }
            else if (type == 8)                { cls = CellClass::Variant8;   extra = 13; }
            else if (type == 9 && s16 == -1)   { cls = CellClass::Variant9;   extra = 49; }
            else if (type == 9)                { cls = CellClass::BusinessB;  extra = 45; }
            else if (type == 10)               { cls = CellClass::Variant10;  extra = 12; }
            else if (type == 12 || type == 13) { cls = CellClass::Base;       extra = 0; }
            else return std::nullopt;  // 11 / >=14: loader would reject -> desync

            // Capture baked business fields from the extra body (types 3/5/9/BusinessB).
            // Business body = base + 12-byte Lot bit-pack, then the 33-byte extra whose
            // byte 0 = kind, 5 = trend, 10 = profit(s16), 19 = till(s32). (spec §3.1)
            std::uint8_t biz_kind = 0x80, biz_trend = 8, biz_size = 100;
            std::int16_t biz_profit = 0;
            std::int32_t biz_till = 0;
            std::uint16_t biz_weeks = 0, stock_a = 0, stock_b = 0, stock_c = 0;
            std::uint16_t racket_demand = 0;
            std::uint32_t works_pool = 0;
            const bool is_biz = (type == 3 || type == 5 ||
                                 (type == 9 && s16 == -1) || (type == 9 && s16 >= 0));
            if (is_biz) {
                // Full 33-byte econ tail: kind(0),
                // racketDemand +0x4E (1, u16 — build-stamped Protection x
                // tier/2; == Protection on every stock master at tier 2),
                // trend(5), netProfit(10), weeksOwned(12), size(18), till(19),
                // liquor(23), stolen(25), counterfeit(27), worksPool +0x60
                // (29, u32 — the construction/repair cost pool, 17_lot_dev;
                // 0 in every stock scene).
                const std::size_t xb = base_end + 12;  // start of the 33-byte business extra
                biz_kind = r.u8(xb + 0);
                racket_demand = r.u16(xb + 1);
                biz_trend = r.u8(xb + 5);
                biz_profit = static_cast<std::int16_t>(r.u16(xb + 10));
                biz_weeks = r.u16(xb + 12);
                biz_size = r.u8(xb + 18);
                biz_till = static_cast<std::int32_t>(r.u32(xb + 19));
                stock_a = r.u16(xb + 23);
                stock_b = r.u16(xb + 25);
                stock_c = r.u16(xb + 27);
                works_pool = r.u32(xb + 29);
            }
            // Lot-pack byte 1 = the timer byte (+0x34, GetTimer vtbl+0xB8):
            // develop cooldown on Lots, construction/closure countdown on
            // businesses. Stock: all zero.
            std::uint8_t lot_timer = 0;
            if (type == 1 || type == 3 || type == 5 || type == 9)
                lot_timer = r.u8(base_end + 1);
            // Type-6 warehouse subcells (0x77F8B0, deser 0x52C450): the
            // 12-byte Lot pack, then the three stock words +0x64/+0x66/+0x68
            // (liquor/stolen/counterfeit — the depot spill + 0x52D330 flush
            // lanes) and the crate money pool +0x6C (u32). Stock scenes bake
            // them zero; runtime warehouses fill via the depot lanes.
            if (type == 6) {
                const std::size_t xb = base_end + 12;
                stock_a = r.u16(xb + 0);
                stock_b = r.u16(xb + 2);
                stock_c = r.u16(xb + 4);
                works_pool = r.u32(xb + 6);
            }
            // Type-8 municipal sub-kind byte (the whole extra beyond the
            // 12-byte Lot pack — CellType8_deserialize 0x6FD790): grp6 index
            // 0 City Hall .. 13 Water Plant (T17 civic POI icons).
            std::uint8_t civic_kind = 0xFF;
            if (type == 8) civic_kind = r.u8(base_end + 12);
            // A type-7 charity's body is the Lot pack then three dwords (its
            // deserializer 0x55E810: +0x44, +0x48, +0x4C); +0x44 is the subkind 0x55EBD0
            // returns (0 soup kitchen, 1 church, 2 orphanage). Low byte kept.
            if (type == 7) civic_kind = r.u8(base_end + 12);
            // Types 2/4 ARE IllegalPremises slot objects (0x78, vtable off_781600
            // == the taxonomy "Building" class). The
            // 12-byte Lot pack carries count (+0x35, pack byte 2) and status
            // (+0x38 bits 0-2, pack byte 5); the 45-byte extra is spec §3.1.
            // Oracle: (4 HQ Offices per stock scene).
            std::optional<CellPremises> premises;
            if (type == 2 || type == 4) {
                CellPremises pr;
                pr.count = r.u8(base_end + 2);
                pr.status = static_cast<std::uint8_t>(r.u8(base_end + 5) & 7);
                pr.flags40 = r.u8(base_end + 11);
                const std::size_t xb = base_end + 12;   // 45-byte premises extra
                pr.ill_type = r.u8(xb + 0);             // +0x54
                // Authored prominence (+0x44, deser 0x6EC3C0 field 2 —
                //): the W3 scout front-door gate input. Census:
                // a probe over all installed scenes reads
                // 255/254/47/0 (Scene1 O'Malley HQ = covert 0).
                pr.suspicion = r.u8(xb + 1);
                pr.profit = static_cast<std::int16_t>(r.u16(xb + 2));       // +0x46
                pr.tile_col = r.u16(xb + 16);           // +0x56 tile record
                pr.tile_row = r.u16(xb + 18);
                pr.size = r.u8(xb + 22);                // +0x5C
                pr.trend = r.u8(xb + 23);               // +0x5D
                pr.last_profit = static_cast<std::int16_t>(r.u16(xb + 24)); // +0x5E
                pr.income = static_cast<std::int16_t>(r.u16(xb + 29));      // +0x64
                pr.costs = static_cast<std::int16_t>(r.u16(xb + 31));       // +0x66
                pr.liquor = r.u16(xb + 33);             // +0x68
                pr.stolen = r.u16(xb + 35);             // +0x6A
                pr.cfeit = r.u16(xb + 37);              // +0x6C
                pr.pool = r.u32(xb + 41);               // +0x70
                premises = pr;
            }

            // FLAG-100: the flag word, pack bytes 6..7 (0x5243B0 writes
            // `(+0x38 >> 3) & 0x7FF` there; every type 1..10 body opens with the pack).
            std::uint16_t flag_word = 0;
            if (type >= 1 && type <= 10)
                flag_word = static_cast<std::uint16_t>(r.u16(base_end + 6) & 0x7FF);
            // Pack byte 0 = (+0x28 & 0xF) | (bit 4 | (+0x28 >> 5) << 1) << 4
            // (0x5243B0), so its bit 4 is the vacant flag +0x28 bit 4.
            const bool vacant_bit = type >= 1 && type <= 10 && (r.u8(base_end) & 0x10) != 0;
            // SEED-KNOWN-CENTRE: the same byte's low nibble is the known bits, cell
            // +0x28 & 0xF (Cell_IsKnownToGang 0x5256A0); the cell deserializer 0x5241B0 (vt
            // thunk 0x407E64) reads it back from the scenario's pack as 0x5243B0 wrote it.
            const std::uint8_t known_bits =
                type >= 1 && type <= 10 ? static_cast<std::uint8_t>(r.u8(base_end) & 0xF) : 0;
            // (NIBBLES-40): pack bytes 3..4 = n0 | n1 << 4 | n2 << 8 | n3 << 12, the +0x40
            // nibbles of gangs 0..3: the cell deserializer 0x5241B0 (vt thunk 0x407E64; also 0x52C450 /
            // 0x55E810 / 0x6FD790) unpacks the word into +0x40 bits 8..23 and the pack 0x5243B0 writes
            // it back; Cell::gang_nibbles keeps the word as stored.
            const std::uint16_t nibbles =
                type >= 1 && type <= 10 ? r.u16(base_end + 3) : std::uint16_t{0};
            c += extra;
            if (type == 5 || type == 6) c = skip_entity_list(r, c);
            if (!r.ok) return std::nullopt;

            // In-block walk order is ROW-major: slot i holds (subCol=i%5,
            // subRow=i/5). Proof from the files themselves (all stock scenes):
            // every base body's own col/row bytes (+1/+2) equal
            // (5*bcol + sub%5, 5*brow + sub/5) 32000/32000; all 13-byte prop
            // descriptors' absolute u16 cell coords agree 10841/10841; the
            // tag-7 el-track overlay forms ONE continuous fine column exactly
            // at the engine fence column 5*map[183]+2 (railCol formula), and
            // every directed-lane shape (0..3/8..11) has road continuing
            // along its axis 100% (vs 78% transposed). The old /5-%5 swap
            // transposed every 5x5 block: dashed viaducts, perpendicular
            // sidewalk/median art — the visible "city mess".
            const std::uint32_t sub_col = static_cast<std::uint32_t>(sub) % 5;
            const std::uint32_t sub_row = static_cast<std::uint32_t>(sub) / 5;
            Cell cell;
            cell.type = type;
            cell.kind_code = cell_id;
            cell.civic_kind = civic_kind;
            cell.cls = cls;
            cell.fine_col = static_cast<std::uint16_t>(bcol * 5 + sub_col);
            cell.fine_row = static_cast<std::uint16_t>(brow * 5 + sub_row);
            cell.land_value = block_lv;
            cell.shape = shape;
            cell.attr = attr;
            cell.levels = std::move(levels);
            cell.level_lifts = std::move(lifts);
            cell.ground_overlay = overlay;
            cell.word_0c = words[0];
            cell.def_tile_lo = words[1];
            cell.def_tile_hi = words[2];
            cell.tile_skip_mask = skip_mask;
            cell.block_no_cut = block_no_cut;
            cell.props = std::move(props);
            // Engine depth key e[2] = 96*(fc-fr)+subX-subY drawn ascending into a
            // first-wins buffer; per-cell alpha-over equivalent = (subY-subX)
            // ascending, stable on ties (std::stable_sort keeps file order).
            std::stable_sort(cell.props.begin(), cell.props.end(),
                             [](const CellProp& a, const CellProp& b) {
                                 return (a.sub_y - a.sub_x) < (b.sub_y - b.sub_x);
                             });
            cell.biz_kind = biz_kind;
            cell.biz_profit = biz_profit;
            cell.biz_till = biz_till;
            cell.biz_trend = biz_trend;
            cell.biz_size = biz_size;
            cell.biz_weeks_owned = biz_weeks;
            cell.biz_stock_liquor = stock_a;
            cell.biz_stock_stolen = stock_b;
            cell.biz_stock_cfeit = stock_c;
            cell.biz_prot_demand = racket_demand;
            cell.works_pool = works_pool;
            cell.closed_weeks = lot_timer;
            cell.order_flags = flag_word;
            cell.vacant = vacant_bit;
            cell.known_mask = known_bits;
            cell.gang_nibbles = nibbles;
            cell.premises = premises;
            // Secondary cell (s16 != -1): master at in-block file slot
            // 5*f03lo + s16 (verified: master's own s16 == -1 for 100% of
            // stock secondaries) -> row-major slot = (col=s16, row=f03lo).
            if (s16 != -1) {
                cell.master_col = static_cast<std::uint16_t>(bcol * 5 + (static_cast<std::uint32_t>(s16) & 0x7));
                cell.master_row = static_cast<std::uint16_t>(brow * 5 + (f03lo & 0x7));
            }
            const std::size_t gi = static_cast<std::size_t>(cell.fine_row) * g.fine_width() + cell.fine_col;
            if (gi < g.index_.size()) g.index_[gi] = g.cells_.size();
            g.cells_.push_back(cell);
        }
    }

    // Self-check: the trailing list must land exactly on the section length.
    std::uint32_t tail = r.u32(c); c += 4;
    for (std::uint32_t k = 0; k < tail && r.ok; ++k) {
        std::uint8_t a = r.u8(c), b = r.u8(c + 1), d = r.u8(c + 2), e = r.u8(c + 3);
        c += 4;
        c += 4u * (static_cast<std::size_t>(a) + b + d + e);
    }
    if (!r.ok || c != s2.size()) return std::nullopt;
    return g;
}

CityGrid CityGrid::from_generated(std::uint32_t w, std::uint32_t h,
                                  std::vector<Cell>&& cells,
                                  std::vector<std::uint32_t>&& block_zones,
                                  std::vector<std::uint8_t>&& block_lvs) {
    CityGrid g;
    g.width_ = w;
    g.height_ = h;
    g.cells_ = std::move(cells);
    const std::size_t blocks = static_cast<std::size_t>(w) * h;
    g.block_claims_.assign(blocks, {});
    g.block_prot_.assign(blocks, {2, 2, 2, 2});
    g.block_zone_ = std::move(block_zones);
    g.block_zone_.resize(blocks, 58);
    g.block_min_lv_.assign(blocks, 0);
    g.block_last_biz_.assign(blocks, 0);
    (void)block_lvs;   // land values already stamped per cell by the generator
    g.index_.assign(static_cast<std::size_t>(g.fine_width()) * g.fine_height(),
                    kNone);
    // (reduction.1): the vacant flag on a generated city's Lots. Retail's
    // cell ctor 0x523FD0 clears +0x28 bit 4 and no vt+0xD8 writer in the citygen was found,
    // which would leave every generated Lot off the Buy page (0x61F870 case 1: 8) and out of
    // task 6's free sites (0x692AE0) until a raze. Not anchored by a run, so the generated
    // Lots keep the recode's earlier reading (vacant, as the stock scenes' Lots load).
    for (Cell& c : g.cells_)
        if (c.type == 1) c.vacant = true;
    for (std::size_t i = 0; i < g.cells_.size(); ++i) {
        const Cell& c = g.cells_[i];
        const std::size_t gi =
            static_cast<std::size_t>(c.fine_row) * g.fine_width() + c.fine_col;
        if (gi < g.index_.size()) g.index_[gi] = i;
    }
    // block_last_biz_ (+0x6E) stays 0. Retail's generator
    // allocates every block through the ctor 0x545890, which zeroes the byte
    // (@0x545896); its only other writers are the scenario loader (header
    // byte 2) and the churn's own rescale, which never runs while it is 0
    // (0x5511A0 tail). Seeding it here with the placed master count (type-5
    // cells included, which the churn does not count) switched the weekly
    // land-value rescale on in every generated city.
    return g;
}

const Cell* CityGrid::at(std::uint32_t fc, std::uint32_t fr) const {
    if (fc >= fine_width() || fr >= fine_height()) return nullptr;
    const std::size_t gi = static_cast<std::size_t>(fr) * fine_width() + fc;
    const std::size_t idx = index_[gi];
    return (idx == kNone) ? nullptr : &cells_[idx];
}

}  // namespace goc::core
