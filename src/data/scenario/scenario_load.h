// Scenario section parsers: turn the decompressed container sections into the neutral
// simulation model (gangs, placed entities, objectives). Each returns cleanly on the
// stock scenes; layouts come *
// (RE'd byte schedules, all cursor-exact vs the
// oracle).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/sim/gang.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"

namespace goc::data {

// ---- the previously-unread sections (18_scenario_files §6 item 5) ---------

// Section 0 — the river-course table + river band + rail column (fixed
// 326 B -> city+5016; NOT a "state+date block", the B2
// correction of 2026-11-02): 40 x 8-byte per-block-column records written
// by CityGen 0x5330C0, read back unchanged by the loader 0x450F80.
struct Section0Global {
    std::array<std::uint8_t, 320> state{};  // 40 x {u32 (riverRow<<1)|bend;
                                            //   i8 bend delta; 3 pad}
    std::uint8_t b5336 = 0;                 // city+5336 river TOP fine row
                                            //   (city[182] = this/5)
    std::uint8_t b5337 = 0;                 // city+5337 river BOTTOM fine row
    std::uint32_t d732 = 0;                 // city[183] the elevated-rail
                                            //   block column (W = no rail)
    bool ok = false;
};

// Section 3 — 4 x W*H zone/overlay byte planes (block-index bx + by*W,
// lazily alloc'd to city[610..613]; semantics: 02_city_weekly zone classes).
struct Section3Planes {
    std::uint32_t w = 0, h = 0;
    std::array<std::vector<std::uint8_t>, 4> plane;
    bool ok = false;
};

// Section 4 — predefined-territory bit-grids + hood-used flags. The bounds
// are NOT in the stream (they come from Data\Hoods.xtx at city-ctor time);
// shipped data is always 15 territories + 40 flags with exactly 10 set.
// Grid A = territory shape mask, grid B = border/claim mask; dims VARY per
// territory (t0 = 28x50, t8-13 = 22x-ish x 256/185 lattices, t14's border is
// 0x0) — the len == ceil(w*h/8) identity is the only stream invariant.
struct Section4Territories {
    struct Territory {
        GangBitGrid shape;    // rec+24 buffer
        GangBitGrid border;   // rec+0 buffer
    };
    std::vector<Territory> territories;
    std::vector<std::uint8_t> hood_used;   // one 'used' byte per predefined hood
    bool ok = false;
};

// Section 13 — street names: (W+1) vertical (AVE/RD) then (H+1) horizontal
// (ST) length-prefixed strings, one per street line including both map edges.
struct Section13Streets {
    std::vector<std::string> vertical;
    std::vector<std::string> horizontal;
    bool ok = false;
};

// Section 16 — warrant/wanted records (9 B each; weekly-rebuilt from police/
// FBI suspects — 0x484CF0). All shipped files carry none.
struct WarrantRecord {
    std::uint8_t a = 0, b = 0, c = 0, d = 0;  // u8 quad (0x4845D0)
    std::uint8_t e = 0;
    std::uint32_t person_id = 0;
};

// Section 23 — campaign status (27 B; zeros in every shipped file — only a
// mid-campaign save would carry values).
struct Section23Campaign {
    std::uint8_t b9556 = 0, b9557 = 0;
    std::uint8_t campaign_index = 0;   // packed bits 0-6
    bool flag = false;                 // packed bit 7
    std::array<std::uint8_t, 24> tail{};
    bool ok = false;
};

// Section 12 step 1 — the per-cell fixup records of the scenario-dialect
// pointer-fixup stream (reader 0x432780, §12.1). Blocks are
// walked ROW-major and each block's 25 cells in memory SLOT order (slot k =
// 5*(col%5) + row%5, Map_cellAt 0x664D50 — NOT section-2 disk order: slot k
// holds disk record 5*(k%5) + k/5, 0x54EE90); every lot-family cell (types
// 1..10, vt+0x7C = 0x42E520) reads two OptIds {u32 flag; flag ? u32 id}:
// #1 -> cell+0x2C (the occupier/runner, vt+0xA8 0x525700) and #2 ->
// cell+0x30 (the RACKET owner, vt+0xB0 0x526560 — the GangCommand whose
// +248 byte "protected by gang g" 0x61FCA0 compares). Stock: #2 binds
// 434 cells in Scene1 (oracle
// --rackets). Save files carry a different s12 (the city-final blob) and
// are never walked here.
struct Section12CellLink {
    std::uint16_t fine_col = 0;
    std::uint16_t fine_row = 0;
    std::uint8_t type = 0;              // section-2 dispatch type (1..10)
    bool has_occupier = false;          // OptId #1 flag
    std::uint32_t occupier_id = 0;      //   -> cell+0x2C
    bool has_racket = false;            // OptId #2 flag
    std::uint32_t racket_id = 0;        //   -> cell+0x30 (a GangCommand id)
};
struct Section12Cells {
    std::vector<Section12CellLink> links;  // one per type-1..10 cell, walk order
    std::size_t cursor = 0;                // stream cursor after step 1
    bool ok = false;                       // step 1 walked without desync
};

// Walk section 12 step 1 against the section-2 payload that supplies the
// cell types (the pure goc::data::parse_section2 walk). Never throws:
// corrupt input returns ok=false.
Section12Cells parse_section12_cells(const Bytes& s12, const Bytes& s2);

// Sections 19/20/21 — counted lists (pending events + placed objects +
// debris / message log / gang-AI decision trees). Empty in every shipped
// file; the counts prove the walk was cursor-exact.
struct SectionCounts {
    std::uint32_t pending_events = 0;   // s19 list 1 (0x24 event records)
    std::uint32_t placed_objects = 0;   // s19 list 2
    std::uint32_t debris = 0;           // s19 list 3
    std::uint32_t messages = 0;         // s20 (entity-id high-water carrier)
    std::uint32_t ai_trees = 0;         // s21 (cut negotiation-AI feature)
    bool s19_ok = false, s20_ok = false, s21_ok = false;
};

// Everything parsed beyond the entity/grid model — captured faithfully even
// where the consumer is still stubbed (the World keeps one copy).
struct ScenarioExtras {
    Section0Global global;               // section 0
    Section3Planes planes;               // section 3 (also mirrored onto the grid)
    Section4Territories territories;     // section 4
    std::array<std::uint8_t, 376> quadrants{};  // section 11: u8[94][2][2]
    bool quadrants_ok = false;
    Section13Streets streets;            // section 13 (also mirrored onto the grid)
    Section14Traffic traffic;            // section 14 (entities wired additively)
    std::vector<WarrantRecord> warrants; // section 16
    bool warrants_ok = false;
    SectionCounts counts;                // sections 19/20/21
    Section22Doors doors;                // section 22 (consumer pending)
    Section23Campaign campaign;          // section 23
    Section10Force force;                // section 10 (staffing consumer pending)
    GangSections gang_detail;            // sections 6-9 exact-walk capture
    Section18Report report;              // section 18 (graphs-history consumer
                                         // pending; retail-save import capture)
    Section12Cells cell_links;           // section 12 step 1 (scenario dialect
                                         // only): the stock racket bindings
    // Section-5 tail: the tag-32 mayor org (city[169]; present in every
    // shipped scene) and its +0x70 election cadence counter.
    bool mayor_org = false;
    std::uint32_t mayor_counter = 4;
    // The org's embedded person (city[169]+72): his name bytes.
    std::optional<MobileRecord> mayor_person;
};

struct ScenarioContent {
    std::vector<goc::core::GangDef> gangs;
    goc::core::VictoryInfo victory;
    std::vector<goc::core::Entity> buildings;  // section 5 sub-list 1
    std::vector<goc::core::Entity> mobiles;    // section 15
    // Tag-15 occupier records (per-business occupier/racket state + attitude
    // bytes; applied onto the grid's master cells by the World). Merged from
    // BOTH sources: the section-15 master list AND section-5 sub-list 8 (the
    // city's business-occupier list the recode used to drop) — together they
    // cover 100% of master business cells on the stock scenes
    // (ownership). L8 entries come last, so the
    // business-list values win where both mark the same master.
    std::vector<MobileRecord> occupiers;
    // Section-5 sub-list 4: the four class-35 NEWSPAPER organisations
    // ((1), not gang supply depots): world-side records
    // (office cell + attitude pair) for the kind-139 buy bonus; their
    // positions also stand in as the depot machine's anchors (see world.cpp).
    std::vector<MobileRecord> newspaper_orgs;
    std::vector<std::vector<MobileRecord>> newspaper_reporters;   // parallel
    // Section-5 L2, the tag-36 HQ-patrol spies.
    std::vector<SpyRecord> spies;
    // S24: section-5 L6 (0x450F80 @0x453AEC..0x453BE2 -> city+0x124
    // via 0x434960 @0x453BC8) then L5 (city+0x64 via 0x45C670 @0x453AAC): the free men
    // up for recruitment (tags 26 / 27 / 29, bits 15, no employer) at their file cells.
    std::vector<MobileRecord> free_men;
    ScenarioExtras extras;
    bool gangs_ok = false;
    bool buildings_ok = false;
    bool mobiles_ok = false;
};

// Parse the interesting non-map sections. `sections` is the full parsed container;
// `width`/`height` are the block dims (from section 2). Missing/unsupported sections
// leave the corresponding vector empty and the *_ok flag false — never throws.
// `save_dialect` selects the savegame stream deltas (D2/...).
ScenarioContent parse_scenario_content(const std::vector<Section>& sections,
                                       std::uint32_t width, std::uint32_t height,
                                       bool save_dialect = false);

// Dialect sniff (18_scenario_files §5.4): Tutorials\*.dat are SAVE-dialect
// containers — loading them through the scenario parser desyncs at the first
// D-delta. The robust test is a real walk: section 22 (doors) is tiny and its
// ACTOR records cross D1/D2, so parse it under both dialects and pick the
// cursor-exact one. Falls back to the section-24 version fingerprint
// (b1r161098 = scenario authoring build / b2r291098 = retail save build),
// then to `fallback`.
bool detect_save_dialect(const std::vector<Section>& sections,
                         bool fallback = false);

}  // namespace goc::data
