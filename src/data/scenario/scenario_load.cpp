#include "data/scenario/scenario_load.h"

#include <cstring>
#include <exception>
#include <string>

#include "data/scenario/section15.h"
#include "data/section2/section2.h"

// Section parsers *. Gangs (6-9) are wired
// (byte-validated on stock scenes). Section 5/15/25 parsers are filled from their specs
// as those land; until then they return empty + *_ok=false so the World still loads.

namespace goc::data {
namespace {

const Section* find(const std::vector<Section>& secs, std::uint8_t id) {
    for (const auto& s : secs) if (s.id == id) return &s;
    return nullptr;
}

// Little-endian byte reader over a section payload.
struct LE {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;
    std::uint8_t u8() { if (c >= n) { ok = false; return 0; } return p[c++]; }
    std::uint16_t u16() { if (c + 2 > n) { ok = false; return 0; } std::uint16_t v; std::memcpy(&v, p + c, 2); c += 2; return v; }
    std::int16_t s16() { if (c + 2 > n) { ok = false; return 0; } std::int16_t v; std::memcpy(&v, p + c, 2); c += 2; return v; }
    std::uint32_t u32() { if (c + 4 > n) { ok = false; return 0; } std::uint32_t v; std::memcpy(&v, p + c, 4); c += 4; return v; }
    std::int32_t s32() { return static_cast<std::int32_t>(u32()); }
    std::int32_t s32_at(std::size_t off) const { if (off + 4 > n) return 0; std::int32_t v; std::memcpy(&v, p + off, 4); return v; }
    std::string strz(std::size_t len) {
        if (c + len > n) { ok = false; return {}; }
        std::size_t z = c;
        while (z < c + len && p[z] != 0) ++z;
        std::string s(reinterpret_cast<const char*>(p + c), z - c);
        c += len;
        return s;
    }
    void skip(std::size_t k) { c += k; if (c > n) ok = false; }
};

// Section 5 is parsed by data::parse_section5 (section15.cpp — the sub-list
// records share the section-15 record grammars). The converter below keeps
// the L1 emission order IDENTICAL to the old L1-only walk (the entity store
// is positional for the GOCS save format).

// Parse gangs from sections 6-9 via the EXACT GangCommand walk
// (parse_gang_sections, 18_scenario_files §6-9) — the old grid-anchor
// cash/name scan is gone. Every GangDef field now reads its true stream
// position, and the full roster/grids/stats are captured in `detail`.
bool parse_gangs(const std::vector<Section>& secs, bool save_dialect,
                 std::vector<goc::core::GangDef>& out, GangSections& detail) {
    detail = parse_gang_sections(secs, save_dialect);
    if (!detail.ok) return false;

    // The per-gang ENABLE bytes city+524..527 (city[131]) are read
    // inside section 2 — header u32 @+34 (0x54EE90's caller) —
    // not forced on. 0x666F40's liveOpp and the weekly elimination step
    // (0x65FA00, "enable byte 0") key on them. 1,1,1,1 in every shipped
    // scenario/tutorial; a retail save carries an eliminated gang as 0.
    std::array<std::uint8_t, 4> enable{1, 1, 1, 1};
    if (const Section* s2 = find(secs, 2); s2 && s2->data.size() >= 38)
        std::memcpy(enable.data(), s2->data.data() + 34, 4);

    for (std::size_t i = 0; i < 4; ++i) {
        const GangDetail& d = detail.gangs[i];
        goc::core::GangDef g;
        // HUD display name (char[20] @+700); boss-name fallback for safety.
        g.name = !d.display_name.empty()
                     ? d.display_name
                     : (d.boss_last.empty() ? d.boss_first
                                            : d.boss_first + " " + d.boss_last);
        g.cash = d.cash;                    // gang+0x514, exact
        g.hq_col = d.hq_col;
        g.hq_row = d.hq_row;
        g.hideaway_col = d.hideaway_col;   // NEW-HQ: gang +0x2D6 / +0x2D8
        g.hideaway_row = d.hideaway_row;
        g.colour_index = detail.colour[i];
        g.human = (i == detail.human);
        g.active = enable[i] != 0;
        // gang+0x4B4 personality bytes — previously the most-shipped default;
        // now the authored values (gang.h profile semantics).
        g.profile = d.profile;
        out.push_back(std::move(g));
    }
    return true;
}

// ---- the previously-unread sections (18_scenario_files §6 item 5) ---------

// Section 0 — fixed 326 bytes: u8[320] river-course table (40 per-column
// records); u8 river top row; u8 river bottom row; u32 rail column
// (loader 0x450F80 L779-L789).
Section0Global parse_section0(const Section& s) {
    Section0Global out;
    LE r{s.data.data(), s.data.size()};
    for (auto& b : out.state) b = r.u8();
    out.b5336 = r.u8();
    out.b5337 = r.u8();
    out.d732 = r.u32();
    out.ok = r.ok && r.c == s.data.size();
    if (!out.ok) out = Section0Global{};
    return out;
}

// Section 3 — 4 x u8[W*H] zone/overlay planes (block-index bx + by*W).
Section3Planes parse_section3(const Section& s, std::uint32_t w, std::uint32_t h) {
    Section3Planes out;
    const std::size_t plane_sz = static_cast<std::size_t>(w) * h;
    if (plane_sz == 0 || s.data.size() != 4 * plane_sz) return out;
    out.w = w;
    out.h = h;
    for (int p = 0; p < 4; ++p)
        out.plane[static_cast<std::size_t>(p)].assign(
            s.data.begin() + static_cast<std::ptrdiff_t>(p * plane_sz),
            s.data.begin() + static_cast<std::ptrdiff_t>((p + 1) * plane_sz));
    out.ok = true;
    return out;
}

// Section 4 — territory bit-grid pairs + trailing hood-used flags. The counts
// live in Data\Hoods.xtx, not the stream, so the walk is bounded the same way
// the probe's is: a territory starts wherever a sane {w,h,ceil(w*h/8)} grid
// header fits; everything after the last pair is the flag bytes.
Section4Territories parse_section4(const Section& s) {
    Section4Territories out;
    LE r{s.data.data(), s.data.size()};
    // Header sanity mirrors the probe exactly: grid A of a pair needs SANE
    // dims (that's what separates a territory from the trailing flag bytes);
    // grid B only needs a consistent length (it may be 0-dim).
    auto grid_hdr = [&](std::size_t at, std::uint32_t& w, std::uint32_t& h,
                        std::uint32_t& ln) {
        if (at + 12 > s.data.size()) return false;
        std::memcpy(&w, s.data.data() + at, 4);
        std::memcpy(&h, s.data.data() + at + 4, 4);
        std::memcpy(&ln, s.data.data() + at + 8, 4);
        return ln == (w * h + 7) / 8;
    };
    auto read_grid = [&](GangBitGrid& g) {
        g.w = r.u32();
        g.h = r.u32();
        const std::uint32_t ln = r.u32();
        if (r.c + ln > s.data.size()) { r.ok = false; return; }
        g.bits.assign(s.data.begin() + static_cast<std::ptrdiff_t>(r.c),
                      s.data.begin() + static_cast<std::ptrdiff_t>(r.c + ln));
        r.skip(ln);
    };
    while (r.ok) {
        std::uint32_t w, h, ln;
        if (s.data.size() - r.c < 24 || !grid_hdr(r.c, w, h, ln) ||
            w < 1 || w > 512 || h < 1 || h > 512)
            break;
        Section4Territories::Territory t;
        read_grid(t.shape);
        // The second grid of a pair MUST be length-consistent (probe raises).
        if (!grid_hdr(r.c, w, h, ln)) { r.ok = false; break; }
        read_grid(t.border);
        if (r.ok) out.territories.push_back(std::move(t));
    }
    if (r.ok) {
        out.hood_used.assign(s.data.begin() + static_cast<std::ptrdiff_t>(r.c),
                             s.data.end());
        out.ok = true;   // flags consume the remainder -> always cursor-exact
    } else {
        out = Section4Territories{};
    }
    return out;
}

// Section 13 — (W+1) vertical then (H+1) horizontal {u8 len; char[len]} names.
Section13Streets parse_section13(const Section& s, std::uint32_t w, std::uint32_t h) {
    Section13Streets out;
    LE r{s.data.data(), s.data.size()};
    out.vertical.reserve(w + 1);
    for (std::uint32_t i = 0; r.ok && i <= w; ++i) {
        const std::uint8_t len = r.u8();
        out.vertical.push_back(r.strz(len));
    }
    out.horizontal.reserve(h + 1);
    for (std::uint32_t i = 0; r.ok && i <= h; ++i) {
        const std::uint8_t len = r.u8();
        out.horizontal.push_back(r.strz(len));
    }
    out.ok = r.ok && r.c == s.data.size();
    if (!out.ok) out = Section13Streets{};
    return out;
}

// Section 16 — u32 n; n x {u8 a,b,c,d; u8 e; u32 personId} (9 B each).
bool parse_section16(const Section& s, std::vector<WarrantRecord>& out) {
    LE r{s.data.data(), s.data.size()};
    const std::uint32_t n = r.u32();
    if (!r.ok || n > 100000) return false;
    out.reserve(n);
    for (std::uint32_t i = 0; r.ok && i < n; ++i) {
        WarrantRecord wr;
        wr.a = r.u8();
        wr.b = r.u8();
        wr.c = r.u8();
        wr.d = r.u8();
        wr.e = r.u8();
        wr.person_id = r.u32();
        out.push_back(wr);
    }
    if (!(r.ok && r.c == s.data.size())) { out.clear(); return false; }
    return true;
}

// Section 19 — three counted lists (event records / placed objects / debris).
bool parse_section19(const Section& s, SectionCounts& out) {
    LE r{s.data.data(), s.data.size()};
    const std::uint32_t n1 = r.u32();
    if (!r.ok || n1 > 100000) return false;
    for (std::uint32_t i = 0; r.ok && i < n1; ++i) {   // 0x24 event records
        r.skip(4 + 4);
        r.skip(4);                    // -> dword_79CF80 (order-dependent global)
        r.skip(4 + 4 + 4 + 1);
        for (int k = 0; k < 3; ++k)
            if (r.u32()) r.skip(2);   // u8 col, u8 row cell binds
    }
    const std::uint32_t n2 = r.ok ? r.u32() : 0;
    if (!r.ok || n2 > 100000) return false;
    for (std::uint32_t i = 0; r.ok && i < n2; ++i)     // 0x24 placed objects
        r.skip(13 + 4 + 4 + 4 + 1 + 1);                // PLACE13 + tail
    const std::uint32_t n3 = r.ok ? r.u32() : 0;
    if (!r.ok || n3 > 100000) return false;
    for (std::uint32_t i = 0; r.ok && i < n3; ++i)     // pool-0x28 debris
        r.skip(13 + 1);
    if (!(r.ok && r.c == s.data.size())) return false;
    out.pending_events = n1;
    out.placed_objects = n2;
    out.debris = n3;
    return true;
}

// Section 20 — u32 count; count x {u8 type(<=3); 22-B sub-record; u32 x2; u32}.
bool parse_section20(const Section& s, SectionCounts& out) {
    LE r{s.data.data(), s.data.size()};
    const std::uint32_t n = r.u32();
    if (!r.ok || n > 100000) return false;
    for (std::uint32_t i = 0; r.ok && i < n; ++i) {
        const std::uint8_t t = r.u8();
        if (t > 3) return false;      // engine hard-fails the load too
        r.skip(2 + 2 + 1 + 1 + 4 + 4 + 4 + 4);   // sub_60C030 record (22 B)
        r.skip(4 + 4);                            // +28 +32
        r.skip(4);                                // -> dword_79D000 high-water
    }
    if (!(r.ok && r.c == s.data.size())) return false;
    out.messages = n;
    return true;
}

// Section 21 — u8 treeCount; treeCount x {u8 id; u8 nodeCount; nodeCount x u8[8]}.
bool parse_section21(const Section& s, SectionCounts& out) {
    LE r{s.data.data(), s.data.size()};
    const std::uint8_t trees = r.u8();
    for (std::uint8_t i = 0; r.ok && i < trees; ++i) {
        r.skip(1);
        const std::uint8_t nodes = r.u8();
        r.skip(8ull * nodes);
    }
    if (!(r.ok && r.c == s.data.size())) return false;
    out.ai_trees = trees;
    return true;
}

// Section 23 — 27 bytes of campaign status.
Section23Campaign parse_section23(const Section& s) {
    Section23Campaign out;
    LE r{s.data.data(), s.data.size()};
    out.b9556 = r.u8();
    out.b9557 = r.u8();
    const std::uint8_t packed = r.u8();
    out.campaign_index = packed & 0x7F;
    out.flag = (packed & 0x80) != 0;
    for (auto& b : out.tail) b = r.u8();
    out.ok = r.ok && r.c == s.data.size();
    if (!out.ok) out = Section23Campaign{};
    return out;
}

// Section 25 scenario-parameter blob:
// 40 bytes at payload +0, then two optional length-prefixed strings
// (briefing -> city[8630]; the second is a dead "linked scenario" field).
bool parse_victory(const std::vector<Section>& secs, goc::core::VictoryInfo& v) {
    const Section* s = find(secs, 25);
    if (!s || s->data.size() < 40) return false;
    const std::uint8_t* d = s->data.data();
    auto i32 = [&](std::size_t off) { std::int32_t x; std::memcpy(&x, d + off, 4); return x; };
    v.type = d[0];
    v.target_blocks = i32(4);
    v.target_assets = i32(8);
    v.target_weeks = i32(12);
    v.economy_strength = d[20];   // 0/1/2 -> 80/100/120 % (sandbox path only)
    v.opponents_ai = d[21];
    v.starting_cash = i32(24);
    v.starting_hoods = i32(28);
    v.starting_blocks = i32(32);
    // Optional briefing string: u8 has; [u32 len; char[len]].
    std::size_t c = 40;
    if (c < s->data.size() && d[c] != 0) {
        ++c;
        if (c + 4 <= s->data.size()) {
            std::uint32_t len;
            std::memcpy(&len, d + c, 4);
            c += 4;
            if (c + len <= s->data.size()) {
                v.briefing.assign(reinterpret_cast<const char*>(d + c), len);
                // Ledger-16 (v0.13.65 stray glyph): the authored length
                // counts the terminator — right-trim NUL/CR.
                while (!v.briefing.empty() &&
                       (v.briefing.back() == '\0' || v.briefing.back() == '\r'))
                    v.briefing.pop_back();
            }
        }
    }
    return true;
}

}  // namespace

// Section 12 step 1: 0x432780 walks the blocks
// row-major (outer this[179] rows, inner this[178] columns) and calls each of
// a block's 25 memory slots' vt+0x7C in turn; slot k (column-major, the
// Map_cellAt 0x664D50 index) holds section-2 disk record 5*(k%5) + k/5. The
// lot-family reader 0x42E520 consumes {flag; id} twice — any other cell
// (road/empty 0, base 12/13 -> 0x4308D0) reads nothing. Only the first
// schedule step is walked: the racket links are all a consumer needs, and
// the step-1 cursor is pinned against the oracle's full cursor-exact walk.
Section12Cells parse_section12_cells(const Bytes& s12, const Bytes& s2) {
    Section12Cells out;
    // Dims sanity BEFORE the pure walker sizes anything (the CityGrid
    // loader's 512-block cap — a corrupt header must not balloon storage).
    if (s2.size() < 16) return out;
    std::uint32_t w = 0, h = 0;
    std::memcpy(&w, s2.data() + 8, 4);
    std::memcpy(&h, s2.data() + 12, 4);
    if (w == 0 || h == 0 || w > 512 || h > 512) return out;
    Section2Info info;
    try {
        info = parse_section2(s2, 0, /*collect_types=*/true);
    } catch (const std::exception&) {
        return out;   // desynced section 2: no trustworthy cell schedule
    }
    const std::size_t blocks = static_cast<std::size_t>(w) * h;
    if (!info.self_check_ok() || info.cell_types.size() != blocks * 25)
        return out;
    LE r{s12.data(), s12.size()};
    const auto optid = [&r](bool& has, std::uint32_t& id) {
        const std::uint32_t flag = r.u32();
        if (flag > 1) { r.ok = false; return; }   // desync (the oracle raises)
        has = flag != 0;
        if (has) id = r.u32();
    };
    for (std::uint32_t by = 0; by < h && r.ok; ++by) {
        for (std::uint32_t bx = 0; bx < w && r.ok; ++bx) {
            const std::size_t base = (static_cast<std::size_t>(by) * w + bx) * 25;
            for (std::uint32_t k = 0; k < 25 && r.ok; ++k) {
                const std::uint8_t type =
                    info.cell_types[base + 5 * (k % 5) + k / 5];
                if (type < 1 || type > 10) continue;
                Section12CellLink l;
                l.fine_col = static_cast<std::uint16_t>(5 * bx + k / 5);
                l.fine_row = static_cast<std::uint16_t>(5 * by + k % 5);
                l.type = type;
                optid(l.has_occupier, l.occupier_id);
                optid(l.has_racket, l.racket_id);
                if (r.ok) out.links.push_back(l);
            }
        }
    }
    if (!r.ok) return Section12Cells{};
    out.cursor = r.c;
    out.ok = true;
    return out;
}

ScenarioContent parse_scenario_content(const std::vector<Section>& sections,
                                       std::uint32_t width, std::uint32_t height,
                                       bool save_dialect) {
    ScenarioContent out;
    out.gangs_ok = parse_gangs(sections, save_dialect, out.gangs,
                               out.extras.gang_detail);
    parse_victory(sections, out.victory);

    // --- the previously-unread sections, captured into extras ---------------
    if (const Section* s = find(sections, 0))
        out.extras.global = parse_section0(*s);
    if (const Section* s = find(sections, 3))
        out.extras.planes = parse_section3(*s, width, height);
    if (const Section* s = find(sections, 4))
        out.extras.territories = parse_section4(*s);
    if (const Section* s = find(sections, 11)) {
        if (s->data.size() == out.extras.quadrants.size()) {
            std::memcpy(out.extras.quadrants.data(), s->data.data(),
                        out.extras.quadrants.size());
            out.extras.quadrants_ok = true;
        }
    }
    if (const Section* s = find(sections, 13))
        out.extras.streets = parse_section13(*s, width, height);
    if (const Section* s = find(sections, 14))
        out.extras.traffic = parse_section14(s->data, save_dialect);
    if (const Section* s = find(sections, 16))
        out.extras.warrants_ok = parse_section16(*s, out.extras.warrants);
    if (const Section* s = find(sections, 18))
        out.extras.report = parse_section18(s->data, save_dialect);
    if (const Section* s = find(sections, 19))
        out.extras.counts.s19_ok = parse_section19(*s, out.extras.counts);
    if (const Section* s = find(sections, 20))
        out.extras.counts.s20_ok = parse_section20(*s, out.extras.counts);
    if (const Section* s = find(sections, 21))
        out.extras.counts.s21_ok = parse_section21(*s, out.extras.counts);
    if (const Section* s = find(sections, 22))
        out.extras.doors = parse_section22(s->data, save_dialect);
    if (const Section* s = find(sections, 23))
        out.extras.campaign = parse_section23(*s);
    if (const Section* s = find(sections, 10))
        out.extras.force = parse_section10(s->data, save_dialect);
    // Section 12 step 1 — scenario dialect only (a save's s12 is the
    // city-final blob): the stock racket bindings.
    if (!save_dialect) {
        const Section* s2 = find(sections, 2);
        const Section* s12 = find(sections, 12);
        if (s2 && s12)
            out.extras.cell_links = parse_section12_cells(s12->data, s2->data);
    }

    // --- section 5: the 8 static sub-lists (18_scenario_files §5) ---
    Section5 s5;
    if (const Section* s = find(sections, 5)) {
        s5 = parse_section5(s->data, save_dialect);
        out.buildings_ok = s5.ok;
        for (const MobileRecord& m : s5.l1) {
            if (m.fine_col == 0xFFFF || m.fine_row == 0xFFFF)
                continue;   // off-map filler
            goc::core::Entity e;
            e.id = m.id;
            e.raw_tag = m.tag;
            e.source_section = 5;
            e.fine_col = m.fine_col;
            e.fine_row = m.fine_row;
            e.type_index = m.kind;
            e.gang = m.gang;
            e.sub_x = m.sub_x;
            e.sub_y = m.sub_y;
            e.sprite_row = m.sprite_row;
            e.facing = m.facing;
            e.frame = m.frame;
            e.anim_id = m.anim_id;
            e.kind = (m.tag == 24) ? goc::core::EntityKind::Building
                                   : goc::core::EntityKind::Person;
            // The stream's per-gang attitude pair. S36: the class-24
            // records (the priests) carry theirs too; 0x4692D0 reads their
            // +0x18 (0x5A2AB0) every rollover, around their +0x70/+0x72 cell.
            for (std::size_t g = 0; g < 4; ++g) {
                e.attitude_hostility[g] = m.hostility[g];
                e.attitude_fear[g] = m.fear[g];
                e.attitude_crime[g] = m.crime[g];
            }
            e.anchor_col = m.anchor_col;
            e.anchor_row = m.anchor_row;
            out.buildings.push_back(e);
        }
        out.newspaper_orgs = s5.newspaper_orgs;   // L4 newspaper orgs
        out.newspaper_reporters = s5.reporters;   // their walkers
        out.spies = s5.spies;                     // L2 HQ-patrol spies
        out.free_men = s5.reserve;                // L6, then L5
        out.free_men.insert(out.free_men.end(), s5.dormant_hoods.begin(), s5.dormant_hoods.end());
        out.extras.mayor_org = s5.ok && s5.mayor.has_value();
        out.extras.mayor_counter = s5.mayor_counter;
        out.extras.mayor_person = s5.mayor;
    }

    // --- mobiles (section 15): trains, police, gang units, vehicles ---
    if (const Section* s15 = find(sections, 15)) {
        Section15 parsed = parse_section15(s15->data, save_dialect);
        out.mobiles_ok = parsed.ok;
        for (const MobileRecord& m : parsed.records) {
            // Occupier markers (tag 15) carry the racket state per business —
            // routed to the grid, not the entity store.
            if (m.tag == 15) {
                if (m.fine_col != 0xFFFF && m.fine_row != 0xFFFF)
                    out.occupiers.push_back(m);
                continue;
            }
            // Skip non-visual records: street-prop descriptors (1/2/3, drawn by
            // the furniture pass) and debris (7).
            if (m.tag <= 7) continue;
            if (m.fine_col == 0xFFFF || m.fine_row == 0xFFFF) continue;  // unplaced
            goc::core::Entity e;
            e.id = m.id;
            e.raw_tag = m.tag;
            e.source_section = 15;
            e.fine_col = m.fine_col;
            e.fine_row = m.fine_row;
            e.type_index = m.kind;
            e.gang = (m.gang >= 0 && m.gang <= 3) ? m.gang : -1;
            e.sub_x = m.sub_x;
            e.sub_y = m.sub_y;
            e.sprite_row = m.sprite_row;
            e.facing = m.facing;
            e.frame = m.frame;
            e.detail = m.detail;
            e.anim_id = m.anim_id;
            e.pcore_suppressed = m.suppressed;
            e.stealth = m.stealth;
            e.intimidation = m.intimidation;
            e.firearms = m.firearms;
            e.business = m.business;
            e.organisation = m.organisation;
            e.police_stats = m.police_stats;
            // The stream's per-gang attitude pair (+0x18 / +0x1C).
            for (std::size_t g = 0; g < 4; ++g) {
                e.attitude_hostility[g] = m.hostility[g];
                e.attitude_fear[g] = m.fear[g];
                e.attitude_crime[g] = m.crime[g];
            }

            if (!m.area_bits.empty()) {
                auto pa = std::make_shared<goc::core::Entity::PatrolArea>();
                pa->w = m.area_w;
                pa->h = m.area_h;
                pa->bits = m.area_bits;
                e.patrol_area = std::move(pa);
            }
            switch (m.tag) {
                case 8: case 9:                   // el-train / street train
                    e.kind = goc::core::EntityKind::Vehicle; break;
                case 13:                          // typed person/vehicle (cars)
                    e.kind = goc::core::EntityKind::Vehicle; break;
                case 31:
                    // Stream tag 31 in section 15 is the ScheduledOrg TEAM
                    // class ("lieutenant + squad" with a
                    // schedule tail) — lieutenant-LED field teams, not
                    // designated bosses (the boss is the sections 6-9
                    // GangCommand AO2). The recode reuses tag 31 as the
                    // designated-boss identity, so keeping the raw stream
                    // tag rendered these units as extra "Boss" roster rows
                    // (round-8 obs-3 / ledger2 row 12; 2-3 per scene on
                    // Scene1/Scene10, 1 on Scene5). Spawn them as
                    // lieutenants (raw_tag 28), mirroring the sections 6-9
                    // walk's own tag-31 lieutenant-list mapping
                    // (world.cpp spawn_member(m, 28, g)). Latch safety (the
                    // ledger row-12 gate): the designated-boss latches are
                    // overridden with the AUTHORED sections 6-9 bosses
                    // right after finalize_load(), and every stock scene's
                    // authored boss spawns — tests/test_scenario_flow.cpp
                    // pins all 30 scenes incl. Scene5's single-tag-31 case;
                    // the rebind_boss_latches first-tag-31 fallback stays
                    // for pre-v11 GOCS legacy loads, where a dead latch is
                    // already the norm (27 of 30 scenes ship no s15
                    // tag-31). Zero save-format impact (raw_tag is not a
                    // positional field).
                    e.raw_tag = 28;
                    e.kind = goc::core::EntityKind::Person; break;
                case 11: case 12: case 17: case 18: case 19: case 20:
                case 26: case 27: case 28: case 29: case 36:
                    e.kind = goc::core::EntityKind::Person; break;
                case 16: case 21: case 22:
                    // / L1-18: the runtime
                    // cohort a retail SAVE carries in section 15 — tag-16
                    // civilians (0x70 big family, the CIV16 brain), tag-21
                    // judges (0x84), tag-22 attorneys — are the same person
                    // classes the section-5 L1 / weekly top-up persons are.
                    // Routing them as Props froze
                    // imported civilians and let the weekly judge top-up
                    // spawn duplicates. No stock scene ships an s15 tag-16
                    // record (census); the stock 21/22 counts are
                    // pinned by scenario_s15_cohort_and_pcore_bits.
                    e.kind = goc::core::EntityKind::Person; break;
                default:
                    // 24/25/32/35 site/marker objects (incl. the extra
                    // tag-24 building sites — EntityKind::Building stays reserved
                    // for the four section-5 anchors the P2 tests pin down).
                    e.kind = goc::core::EntityKind::Prop; break;
            }
            // The person bytes, on the persons of the list.
            // (The site and marker classes walk an M base too - 29 tag-24
            // sites in Scene1 carry name and face bytes - but they are props
            // here and take none.)
            if (e.kind == goc::core::EntityKind::Person) {
                goc::data::apply_person_bytes(e, m);
                // A unit on the city's mobile list stands on no gang list, so
                // retail's wage bill 0x6D3B20 (the command, the two
                // specialists and the gang's own lists) never reaches its
                // +0x7E: Scene1's first bills 3138 / 2604 / 2931 / 3417 are
                // the sections 6-9 rosters' alone, while its
                // 44 section-15 units author 1333 / 1047 / 1502 / 1806 more
                // (10 / 8 / 11 / 15 people). The authored word
                // stays on baked_wage, which paid_wage(), the underpaid test
                // and the book read; the live wage the bill sums is 0.
                e.wage = 0;
            }
            out.mobiles.push_back(e);
        }
    }

    // Section-5 L8 occupiers LAST: where both lists mark the same master the
    // business-occupier list wins (it is the city's own per-business list).
    for (const MobileRecord& m : s5.occupiers)
        if (m.fine_col != 0xFFFF && m.fine_row != 0xFFFF)
            out.occupiers.push_back(m);

    return out;
}

bool detect_save_dialect(const std::vector<Section>& sections, bool fallback) {
    // 1. A real walk: section 22 is small (3.5 KB) and its ACTOR records
    //    cross D1 (M pack width) and D2 (OTGT +28 width), so exactly one
    //    dialect lands cursor-exact on any file with doors.
    if (const Section* s22 = find(sections, 22)) {
        if (parse_section22(s22->data, false).ok) return false;
        if (parse_section22(s22->data, true).ok) return true;
    }
    // 2. Version fingerprint (section 24): the b1r161098 editor build wrote
    //    the shipped scenario-dialect scenes; b2r291098 (retail) wrote the
    //    tutorials and writes saves.
    if (const Section* s24 = find(sections, 24)) {
        const std::string v(reinterpret_cast<const char*>(s24->data.data()),
                            s24->data.size());
        if (v.find("b1r161098") != std::string::npos) return false;
        if (v.find("b2r291098") != std::string::npos) return true;
    }
    return fallback;
}

}  // namespace goc::data
