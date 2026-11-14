// Help\Tooltips.{idx,dat} — the packed hover-caption table (3).
// Index format (verified against the shipped asset, previously parsed inline
// in game/app.cpp): u16 count, u32 0x0000CDCD pad, then count x {u16 offset,
// u16 length} into the packed .dat text blob. Consumers: the building-panel
// strip + triplet (W19-5 reconciled per-ACTION rows — see draw_biz_tooltip;
// the widget-23 law lands on message-filter captions and the
// authored strip family is rows 76-79), the verb-picker caption runs
// (383+/391+/181+/187+) and tab rows 152..155.
//
// sweep: extracted here so the size/count fields feeding allocations
// are bounded like the sibling loaders — a corrupt index claiming 65535
// records of 65535 bytes each over a small blob used to expand to ~4.3 GB
// of duplicated strings (the shipped table is 547 rows / 5,708 blob bytes).
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace goc::assets {

// Parse the two raw files. Returns nullopt when the index is structurally
// corrupt (short header, record table past EOF, or an aggregate text claim
// beyond the refusal cap); rows whose {offset,length} fall outside the blob
// parse as empty strings (the established missing-caption fallback).
std::optional<std::vector<std::string>> parse_tooltips(
    const std::vector<char>& idx, const std::vector<char>& dat);

// Load + parse; nullopt when either file is missing/unreadable or corrupt.
std::optional<std::vector<std::string>> load_tooltips(
    const std::string& idx_path, const std::string& dat_path);

// W19-5: Help\Help.{idx,dat} — the HELP topic pages (index loader
// 0x589EA0, topic fetch 0x589F90; the .idx shares the tooltips index
// shape). Byte 0x7E ('~') converts to '\n' exactly like the retail
// topic read; topic ids are the 0x593080 context-help id space
// (answers/coverage_06_10: 230/400/418../700.. resolve here).
std::optional<std::vector<std::string>> load_help(
    const std::string& idx_path, const std::string& dat_path);

}  // namespace goc::assets
