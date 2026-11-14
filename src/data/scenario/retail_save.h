// Retail-save import (the 1998 game's native "Saved Games\<name>.0NN" slot
// files) — slot metadata + the runtime overlay a recode session applies on
// top of the save-dialect container parse.
//
// Layout recovered (extends p6
//; oracle):
//   - container = the scenario codec + 25 sections, SAVE dialect (D1..D16);
//     the ONLY version stamp is section 24's build string (retail saves =
//     "b2r291098"); no magic, no checksum, no slot header.
//   - the retail Load page reads NOTHING from inside the file: slot dates
//     are file mtimes (scanner 0x703730 via GetDateFormatA), names are the
//     filename stems. In-container metadata is a recode extension.
//   - runtime overlay locations: week = section-2 header +42 (city[2405];
//     autosave filenames stamp week+1); RNG seed = section-2 +0 (the load
//     path reseeds from it); per-gang latches/ledger/heat =
//     sections 6-9 (GangDetail runtime fields); graphs history = section-18
//     tail (Section18Report). Everything else (cells incl. racket/burn
//     state, live D9 economy, rosters, police/FBI, traffic stock) rides the
//     same sections the scenario parse already applies.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "data/codec/dat_codec.h"

namespace goc::data {

// Slot metadata + import-overlay summary for one retail save container —
// the Load page's selection panel and the import banner read this; tests
// pin it against the oracle. Cheap relative to a session build: one
// decompress + the sections 6-9 walk (no grid, no entity conversion).
struct RetailSaveInfo {
    bool ok = false;              // container parsed + gang walk cursor-exact
    bool save_dialect = false;    // detect_save_dialect verdict
    bool retail_build = false;    // section-24 stamp is the retail b2r291098
    std::string version;          // the full section-24 string
    std::uint32_t width = 0, height = 0;   // section-2 header dims
    std::uint32_t week = 0;       // section-2 +42 (0-based; HUD shows +1)
    std::uint32_t rng_seed = 0;   // section-2 +0 (MSVC LCG word)
    int human_gang = 0;           // section-6 preamble byte
    std::string gang_name;        // human gang display name (char[20] @+700)
    std::int64_t gang_cash = 0;   // human gang treasury (+0x514)
    std::int32_t members = 0;     // human gang member count (+0x528)
    int mayor_gang = -1;          // first gang with the +1228 isMayor latch
};

// Parse slot metadata + overlay summary from an already-decompressed
// section table. Never throws; ok=false on any walk failure.
RetailSaveInfo peek_retail_save(const std::vector<Section>& sections);

// Convenience over a raw compressed container (the Load page's selection
// peek). Decompress + section split + peek; corrupt containers -> ok=false.
RetailSaveInfo peek_retail_save_file(const std::vector<std::uint8_t>& compressed);

}  // namespace goc::data
