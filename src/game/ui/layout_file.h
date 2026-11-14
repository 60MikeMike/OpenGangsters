// Data-driven layouts: the geometry tables
// (ui/book_tables.h: the tab strips, curl / fold / help-pad / bookmark /
// toggle hits, the lawyer chips, the ledger close berth, the verb band, the
// map strip / news tab / business button berths), every authored berth
// table of ui/book_layout.h (the 640/800 B berths, the int/short pitch and
// row tables) and the label tables (stance / prisoner / report-tab /
// opponent captions) can be overridden from a layout file at boot. The built-in values ARE the retail layout; with no
// file (the default) nothing changes, so the game stays retail-exact.
//
// File format (UTF-8 text, one table per line; '#' starts a comment):
//     kCurlTopHit = 598, 0, 42, 45          # PageRect: x, y, w, h
//     kMapStripY  = 11, 40, 69, ...         # int[]: every element
//     kBLedgerClose = 578, 40, 718, 48      # B: x640, y640, x800, y800
//     kStanceChips = "ALLY", "PEACE", "CEASE", "AGGR", "WAR"   # labels
// A line must name a registered table and give EXACTLY its value count;
// anything else is refused (reported, table untouched) — a half-applied
// table is never possible.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace goc::game::ui {

struct LayoutLoadResult {
    int applied = 0;                   // tables overridden
    std::vector<std::string> errors;   // "line N: why" per refused line
};

// Apply a layout file's text over the registered tables.
LayoutLoadResult apply_layout_text(std::string_view text);
// Read + apply a file; a missing file is one error, nothing applied.
LayoutLoadResult load_layout_file(const std::string& path);
// The registered tables' CURRENT values in the file format (a mod pack's
// starting point; with no override loaded = the retail layout).
std::string dump_layout_text();
// Restore every registered table to its built-in value (tests).
void reset_layout_defaults();
// The registered table names (file order).
std::vector<std::string> layout_table_names();

}  // namespace goc::game::ui
