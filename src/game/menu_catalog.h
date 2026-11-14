// The front end's browsing model: the Scenarios (page 7), Load Game
// (page 10) and Tutorials (page 11) row lists and their display names, moved
// out of app.cpp's run() with the menu screen. Built once at boot from the
// install (read-only VFS: Scenarios\*.dat + Data\Scenario.xtx, Saved
// Games\*.0%i, Tutorials\*.dat + Data\Tutorial.xtx) and the working
// directory's saves\ (the recode-native GOCS slots, rescanned on every Load
// page entry).
//
// Row tokens: a scenario stem ("Scene2"), "save:<file>" (an original 1998
// slot, loaded through the save dialect), "gocsave:<file>" (a native save),
// "tutorial:<stem>".
#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "data/scenario/retail_save.h"
#include "data/xtx/scenario_manifest.h"

namespace goc::platform {
class Vfs;
}

namespace goc::game {

// Natural sort ("Scene2" < "Scene10") for the scenario menu.
bool natural_less(const std::string& a, const std::string& b);

// Original savegames (Saved Games/<name>.0%i, slots 1..12). Slots 1-9 use a
// THREE-char extension (".01".."".09"), 10-12 a four-char one (".010"..".012")
// — the scan accepts both (the ==4 filter hid slots 1-9).
bool is_original_save_ext(const std::string& ext);

class MenuCatalog {
public:
    // The boot scan. `fallback_scene` = the --scene stem listed when the
    // install holds no scenario at all.
    MenuCatalog(const platform::Vfs& vfs, const std::string& fallback_scene);

    // Data/Scenario.xtx (the city display names + the page-7 descriptions;
    // the book's objectives page reads the briefing tail from it too).
    std::optional<data::ScenarioManifest> manifest;
    // Data/Tutorial.xtx (the page-11 titles + descriptions).
    std::optional<data::ScenarioManifest> tut_manifest;
    // Page 7 rows: the authored scenarios only (retail page 7 builds from
    // Data\Scenario.txt; the generated-city start
    // is the New Game page's Start Game button, never a list row).
    std::vector<std::string> scen_entries;
    // The original "save:" slots (the Continue fallback).
    std::vector<std::string> save_entries;
    // Page 10 rows: the original slots + the native "gocsave:" rows (newest
    // first, labelled "[date] - scene - Week N" from the GOCS header).
    std::vector<std::string> load_entries;
    // Page 11 rows ("tutorial:<stem>").
    std::vector<std::string> tut_entries;
    // Native files whose GOCS header peek fails (flipped magic,
    // truncated, 0-byte ADS carriers) — listed greyed + unclickable instead
    // of being presented as loadable. (The original's Load page had no
    // corrupt-slot annotation — only models the 12 present/absent
    // flags — so grey+dead is the recode's documented choice.)
    std::set<std::string> gocsave_invalid;
    // A weekly autosave existed at boot (enables Continue on a cold menu).
    bool boot_autosave_present = false;

    // The row label for a list token.
    std::string display_name(const std::string& stem) const;
    // Retail-slot metadata peek (retail-save import lane): filled lazily
    // when an original "save:" row is SELECTED on the Load page — one
    // decompress + gang walk per file, cached by entry so the 46-save list
    // stays instant (QA5 bar). The ROW list itself stays mtime+filename
    // only, which is the retail model (scanner 0x703730: date =
    // GetDateFormatA(file time); nothing on the retail page reads the
    // container) — the selection panel is the recode extension.
    const data::RetailSaveInfo& retail_peek(const std::string& stem);
    // R9: rebuild load_entries (original slots + the native saves\*.gocsave
    // rows) — run on every Load-page entry so an F5 quicksave from seconds
    // ago appears; the retail peeks re-run per entry too.
    void rescan_gocsaves();
    // Newest weekly autosave (GOCS rotating slots): presence
    // enables Continue at cold boot; the handler loads this file. Empty =
    // none.
    static std::filesystem::path newest_autosave();

private:
    const platform::Vfs& vfs_;
    // Save rows render "[date] - name" (0x648C40/0x6399B0: file mtime
    // through the short date format, extension stripped).
    std::map<std::string, std::string> save_dates_;
    std::map<std::string, data::RetailSaveInfo> retail_peeks_;
    // R9: the native rows' labels (resolved from the GOCS header at scan).
    std::map<std::string, std::string> gocsave_labels_;
};

}  // namespace goc::game
