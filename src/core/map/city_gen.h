// Procedural city generator — port of the original's New Game path
//   0x72BA90 case 2 -> 0x654C50 Game_SetupNewCity -> 0x5330C0 CityGen_Generate.
//
// The generator produces the SAME in-memory city model the scenario loader
// builds (CityGrid cells + block zones/LVs, EconState, gangs, entities), so
// the weekly economy / justice / traffic systems run on it unchanged; the
// World installs the bundle via World::load_generated (the shared post-load
// bind tail).
//
// RNG model: the original consumes ONE global MSVC LCG for everything. This
// port drives every LAYOUT decision (terrain roll, river march, avenues,
// district seeds/diffusion/growth, POI placement, parks, fill) from a
// Msvc1998Rng in the RETAIL call order of 0x5330C0 and its helpers (..11) —
// bit-reproducible against the Python oracle
// (block contents + exact land values).
// Builder-INTERNAL appearance and gameplay rolls (level-array variants,
// def_tile picks, business kinds, efficiency/till, props, names, crews,
// park tree densities) and the train-init draws run on a SECOND LCG stream
// so the layout stream stays oracle-checkable (B.24); single-stream
// bit parity with the 1998 exe is therefore NOT claimed. Where retail loops
// forever (or drops a civic) the port takes a documented reduction.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/entity/appearance.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "data/names/names_dat.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"

namespace goc::core {

// ---- appearance tables (locations.dat rec20/rec24, passed as plain data
// so goc_core keeps zero assets-layer dependency; the app fills these from
// assets::LocationsDat) -------------------------------------------------
struct BuildDefRecipe {
    std::vector<std::uint8_t> variants;  // rec24 choice-group ids (empty = flat)
    std::uint16_t base_tile = 0;         // ground-level 52-byte template id
};
struct TileChoiceLists {
    std::vector<std::uint16_t> t0, t1, t2;  // middle / penultimate / roof pools
};
struct AppearanceTables {
    std::vector<BuildDefRecipe> defs;        // rec20, index = def template id
    std::vector<TileChoiceLists> groups;     // rec24
    std::vector<std::int32_t> cat_base;      // category_base (stock 14 entries)
    std::vector<std::uint16_t> table_d;      // def_tile_lo pool (stock 541..544)
    std::vector<std::uint16_t> table_e;      // def_tile_hi pool (stock 545..548)
    bool ok() const {
        return !defs.empty() && !groups.empty() && cat_base.size() >= 14 &&
               table_d.size() >= 4 && table_e.size() >= 4;
    }
};

// ---- parameters (the menu blob city+0x25A8 equivalents) -----------------
struct CityGenParams {
    int width = 40;             // blocks across (stock New Game 40)
    int height = 32;            // blocks down (stock 32; generator is W/H-safe)
    std::uint32_t seed = 1;     // layout LCG seed
    int difficulty = 1;         // 0/1/2 -> economy strength 80/100/120
                                // (city+0x25BC — the ECONOMY selector)
    // AI difficulty byte (city+0x25BD) — the GangCommand ctor's personality
    // band selector (0x6CAB20 @0x6CB1DD switches on THIS byte: 0 -> rows
    // 0-7, 1 -> +8, 2 -> +16, default -> %24; IDA-verified, SG4-04). The
    // recode's 4-value menu scale: 0 Passive / 1 Normal / 2 Aggressive /
    // 3 Random — same mapping as the succession re-roll (world.cpp).
    int ai_difficulty = 1;
    int opponents = 3;          // AI gangs (1..3); total gangs = opponents+1
    int starting_cash = 30000;  // city[2416]
    int starting_crew = 6;      // city[2417], clamped 2..50
    std::string player_name;    // human gang display name (empty = rolled)
    // The 0x666CC0 appearance tables for the generated
    // civilians (null / not ready = the legacy rand%400 row).
    const PersonLookTables* person_looks = nullptr;
};

// One placed point of interest (block coords; the city+9200.. table of §5.9).
struct CityGenPoi {
    int content = 0;   // content id (42 City Hall, 44 Police HQ, ...)
    int bx = 0, by = 0;
};

// Everything the generator hands to World::load_generated + the structural
// summary the tests/oracle assert on.
struct CityGenResult {
    CityGrid grid;
    data::EconState econ;                  // text-table-seeded live economy
    std::vector<GangDef> gangs;
    std::vector<Entity> entities;          // bosses/crews/police/civilians
    VictoryInfo victory;
    std::vector<std::string> street_ver;   // W+1 vertical street names
    std::vector<std::string> street_hor;   // H+1 horizontal street names

    // -- structural summary (tests + report) --
    int layout = 0;                        // terrain roll: bit0 river, bit1 rail
    bool has_river = false, has_rail = false;
    int rail_col = -1;                     // city[183] (W = none)
    int station_row = -1;
    std::array<int, 4> avenue_cols{{-1, -1, -1, -1}};
    std::array<int, 4> avenue_rows{{-1, -1, -1, -1}};
    int centre_bx = -1, centre_by = -1;    // city centre (words 4618/4619)
    std::vector<CityGenPoi> pois;          // civics/landmarks/corners/industry
    int river_min_row = 0, river_max_row = 0;   // block rows (pre-x5)
    // Per-column river records city[1254+2x] (0x5330C0 §3.3): the march row
    // on reaching the column (pre-turn on bends; H on no-river maps), the
    // turned flag (record bit0) and the signed turn delta byte.
    std::vector<int> river_rows;
    std::vector<std::uint8_t> river_turned;
    std::vector<int> river_deltas;
    // Road-graph vertices (0x5382B0 pass 3 / 0x673970): occupied lattice
    // slots, idx = vertCol + stride*vertRow — stride 41 (the stock ceiling,
    // kept for parity) for W <= 40, W+1 for wider maps.
    std::vector<std::uint32_t> vertex_slots;
    int district_blocks = 0;               // grid slots claimed by districts
    int district_budget_total = 0;         // sum of the 12 seed budgets (0x5370B0 a4)
    int business_masters = 0;              // type-3/9 masters placed
    int civilian_count = 0;
    int warmup_develops = 0;               // week-0 churn develops
};

// Load the Data\Street.ver / Street.hor name pools (plain text, one name per
// line). Returns false when a file is missing/unreadable.
bool load_street_pools(const std::string& data_dir,
                       std::vector<std::string>& ver_pool,
                       std::vector<std::string>& hor_pool);

// Build a live EconState from the Data\*.xtx text tables — the text-side
// equivalent of EconState::parse_section1 (records start with file CC and
// NP = 0; generation's builders add 64 per placed lot, then the CC==0 ->
// CC = NP "random capacity" fixup of 0x654C50 step 14 runs at the end).
data::EconState econ_state_from_tables(const data::EconomyTables& tables);

// THE generator. `tables` is required; `appearance`, `names` and the street
// pools are optional (missing -> flat-template cells / rolled placeholder
// names). Returns nullopt only for degenerate params (W/H < 12 or > 128).
std::optional<CityGenResult> generate_city(
    const CityGenParams& params, const data::EconomyTables& tables,
    const AppearanceTables* appearance, const data::NamesDat* names,
    const std::vector<std::string>& street_ver_pool,
    const std::vector<std::string>& street_hor_pool,
    const data::GameConstants* constants = nullptr,
    // Character Generation.xtx: the starting crews roll off it (0x6CC190 ->
    // 0x6F1CD0 / 0x6F1BE0 -> 0x4F2730). Null: the no-table stand-ins.
    const data::CharGenTable* chargen = nullptr);

// The New Game "Businesses" value (the menu's
// DEFAULT_TERRITORY = city[2418] +0x25C8, clamped 1..50 by 0x6566A0
// @0x6577AD..0x6577D0): per gang, in gang order, a 0x60AD60 square-ring
// spiral over the whole fine map from the HQ office cell with predicate
// 0x657BE0 grants the protection racket (cell vt+0xB4) of the nearest
// `businesses - 1` type-3/9 masters with no racket owner — the HQ front
// (protected at placement) is the first business. RNG-free; applied by
// World::load_generated from the staged victory.starting_blocks. Returns the
// number of rackets granted.
int grant_starting_businesses(CityGrid& grid, const std::vector<GangDef>& gangs,
                              int businesses);

}  // namespace goc::core
