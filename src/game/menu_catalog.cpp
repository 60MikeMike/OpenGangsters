#include "game/menu_catalog.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <system_error>
#include <utility>

#include "core/sim/save_state.h"
#include "game/menu_flow.h"
#include "game/spr_font.h"
#include "game/ui/book/saveload_page.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

namespace {

// All scenario file stems in the install's Scenarios dir, naturally sorted.
std::vector<std::string> list_scenarios(const platform::Vfs& vfs) {
    std::vector<std::string> names;
    auto dir = vfs.resolve("Scenarios");
    if (!dir) return names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(*dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const auto& p = e.path();
        std::string ext = p.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".dat") names.push_back(p.stem().string());
    }
    std::sort(names.begin(), names.end(), natural_less);
    return names;
}

// Entries are "save:<filename>".
std::vector<std::string> list_original_saves(const platform::Vfs& vfs) {
    std::vector<std::string> names;
    auto dir = vfs.resolve("Saved Games");
    if (!dir) return names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(*dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        if (is_original_save_ext(e.path().extension().string()))
            names.push_back("save:" + e.path().filename().string());
    }
    std::sort(names.begin(), names.end(), natural_less);
    return names;
}

// Tutorial scenes (Tutorials/*.dat). Entries are "tutorial:<stem>". These are
// SAVE-dialect containers written by the retail b2r291098 build — routing
// them through the scenario parser desyncs (18_scenario_files §5.4); the
// loader sniffs the dialect per stream.
std::vector<std::string> list_tutorials(const platform::Vfs& vfs) {
    std::vector<std::string> names;
    auto dir = vfs.resolve("Tutorials");
    if (!dir) return names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(*dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string ext = e.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (ext == ".dat")
            names.push_back("tutorial:" + e.path().stem().string());
    }
    std::sort(names.begin(), names.end(), natural_less);
    return names;
}

// "dd/mm/yyyy" of a file time (the short date the save rows carry).
std::string short_date(std::filesystem::file_time_type ft) {
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d/%02d/%04d", tm.tm_mday,
                  tm.tm_mon + 1, tm.tm_year + 1900);
    return buf;
}

}  // namespace

bool natural_less(const std::string& a, const std::string& b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) &&
            std::isdigit(static_cast<unsigned char>(b[j]))) {
            std::size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::isdigit(static_cast<unsigned char>(a[i2]))) ++i2;
            while (j2 < b.size() && std::isdigit(static_cast<unsigned char>(b[j2]))) ++j2;
            // The runs as numbers of ANY length (std::stoll threw
            // past 19 digits, inside the boot scan's sort): leading zeros
            // off, then the longer run is the larger, then digit by digit.
            std::size_t ia = i, jb = j;
            while (ia < i2 && a[ia] == '0') ++ia;
            while (jb < j2 && b[jb] == '0') ++jb;
            const std::size_t la = i2 - ia, lb = j2 - jb;
            if (la != lb) return la < lb;
            const int c = a.compare(ia, la, b, jb, lb);
            if (c != 0) return c < 0;
            i = i2; j = j2;
        } else {
            const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
            const char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[j])));
            if (ca != cb) return ca < cb;
            ++i; ++j;
        }
    }
    return a.size() < b.size();
}

bool is_original_save_ext(const std::string& ext) {
    if (ext.size() != 3 && ext.size() != 4) return false;
    if (ext[0] != '.' || ext[1] != '0') return false;
    for (std::size_t i = 2; i < ext.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(ext[i]))) return false;
    // Slot number 1..12 (".00" is not a slot).
    const int slot = std::atoi(ext.c_str() + 1);
    return slot >= 1 && slot <= 12;
}

MenuCatalog::MenuCatalog(const platform::Vfs& vfs,
                         const std::string& fallback_scene)
    : vfs_(vfs) {
    // Scenario list + display names (Data/Scenario.xtx manifest) +
    // originals' savegames (loaded via the save dialect). Tutorials moved
    // OFF this list to their own page-11 flow (retail page 7 lists
    // Scenario.txt entries only; the "tutorial:" rows here were the pre-K1
    // stopgap).
    std::vector<std::string> scenarios = list_scenarios(vfs);
    if (scenarios.empty()) scenarios.push_back(fallback_scene);
    for (const std::string& s : list_original_saves(vfs)) scenarios.push_back(s);
    if (auto mPath = vfs.resolve("Data/Scenario.xtx"))
        manifest = data::ScenarioManifest::load(mPath->string());
    // Tutorials page (11) rows: Data/Tutorial.xtx manifest order (loader
    // 0x648500 — same grammar as Scenario.xtx; 4 stock entries with titles
    // + bracketed descriptions), each verified on disk; unmanifested
    // Tutorials/*.dat stems appended after (mod tolerance). Entries are
    // "tutorial:<stem>" like the loader expects.
    if (auto tPath = vfs.resolve("Data/Tutorial.xtx"))
        tut_manifest = data::ScenarioManifest::load(tPath->string());
    {
        std::vector<std::string> scanned = list_tutorials(vfs);
        if (tut_manifest) {
            for (const data::ScenarioEntry& e : tut_manifest->entries()) {
                std::string stem = e.dat_file;
                const std::size_t dot = stem.find_last_of('.');
                if (dot != std::string::npos) stem = stem.substr(0, dot);
                if (vfs.resolve("Tutorials/" + stem + ".dat"))
                    tut_entries.push_back("tutorial:" + stem);
            }
        }
        for (const std::string& s : scanned) {
            const bool listed =
                tut_manifest && tut_manifest->by_stem(s.substr(9)) != nullptr;
            if (!listed) tut_entries.push_back(s);
        }
    }
    // Menu-list hygiene (QA P2c): the install accumulates dev scene dumps
    // (_bisect/_zero/_selftest/_stock/_BROKEN/.orig). With a manifest the
    // menu lists only manifest scenarios; without one just drop the known
    // debug suffixes (keeps custom maps). --scene still loads any stem.
    {
        const auto is_debug_stem = [](const std::string& s) {
            std::string l = s;
            std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            static const char* kSuffix[] = {".orig",     "_bisect", "_zero",
                                            "_selftest", "_stock",  "_broken"};
            for (const char* suf : kSuffix) {
                const std::size_t n = std::char_traits<char>::length(suf);
                if (l.size() >= n && l.compare(l.size() - n, n, suf) == 0)
                    return true;
            }
            return false;
        };
        std::vector<std::string> keep;
        bool has_scen = false;
        for (const std::string& s : scenarios) {
            if (s.rfind("save:", 0) == 0 || s.rfind("tutorial:", 0) == 0) {
                keep.push_back(s);
                continue;
            }
            const bool ok = manifest ? manifest->by_stem(s) != nullptr
                                     : !is_debug_stem(s);
            if (ok) {
                keep.push_back(s);
                has_scen = true;
            }
        }
        // Never empty the scenario page (e.g. custom-only install whose
        // manifest lists none of the local maps).
        if (has_scen) scenarios = std::move(keep);
    }
    // Save rows render "[date] - name" (0x648C40/0x6399B0: file mtime
    // through the short date format, extension stripped). Dates resolved
    // once here.
    for (const std::string& s : scenarios) {
        if (s.rfind("save:", 0) != 0) continue;
        const std::string file = s.substr(5);
        if (auto p = vfs.resolve("Saved Games/" + file)) {
            std::error_code ec;
            const auto ft = std::filesystem::last_write_time(*p, ec);
            if (!ec) save_dates_[s] = short_date(ft);
        }
    }
    // Save entries (menu list): original saves only, from the shared list.
    for (const std::string& s : scenarios)
        if (s.rfind("save:", 0) == 0) save_entries.push_back(s);
    rescan_gocsaves();
    // Rescue note: saves written BEFORE the stem sanitiser landed in
    // NTFS alternate data streams — the visible host is a 0-byte carrier
    // file and the payload is invisible to every scan. Flag them once at
    // boot so the loss isn't silent (recover the stream via PowerShell:
    // Get-Item saves\<file> -Stream *).
    {
        std::error_code aec;
        for (const auto& de :
             std::filesystem::directory_iterator("saves", aec)) {
            if (!de.is_regular_file(aec)) continue;
            if (de.file_size(aec) != 0) continue;
            std::printf(
                "[save] NOTE: saves/%s is a 0-byte carrier - likely a "
                "pre-fix save trapped in an NTFS alternate data stream "
                "(inspect: Get-Item -Stream *)\n",
                de.path().filename().string().c_str());
        }
    }
    boot_autosave_present = !newest_autosave().empty();
    // R2: the Scenarios page lists ONLY the authored
    // .dat scenarios (retail page 7 builds from Data\Scenario.txt). The
    // generated-city start is NOT a list row — it is the New Game page's
    // Start Game button (pending-start mode 2).
    scen_entries = scenario_menu_entries(scenarios);
}

const data::RetailSaveInfo& MenuCatalog::retail_peek(const std::string& stem) {
    auto it = retail_peeks_.find(stem);
    if (it == retail_peeks_.end()) {
        data::RetailSaveInfo info;
        if (auto dat = vfs_.read("Saved Games/" + stem.substr(5)))
            info = data::peek_retail_save_file(*dat);
        it = retail_peeks_.emplace(stem, std::move(info)).first;
    }
    return it->second;
}

std::string MenuCatalog::display_name(const std::string& stem) const {
    if (stem.rfind("new:", 0) == 0) return "NEW CITY  (random map)";
    if (stem.rfind("save:", 0) == 0) {
        // "[date] - name (original)" — date/name = the retail page's own
        // metadata model (file mtime + filename stem); the tag marks the
        // row as a 1998-slot IMPORT (plays as a recode session, saves
        // forward as GOCS).
        std::string name = stem.substr(5);
        const std::size_t dot = name.find_last_of('.');
        if (dot != std::string::npos) name = name.substr(0, dot);
        const auto it = save_dates_.find(stem);
        if (it != save_dates_.end())
            return "[" + it->second + "] - " + name + " (original)";
        return "[SAVE] " + name + " (original)";
    }
    if (stem.rfind("gocsave:", 0) == 0) {
        const auto it = gocsave_labels_.find(stem);
        return it != gocsave_labels_.end() ? it->second : stem.substr(8);
    }
    if (stem.rfind("tutorial:", 0) == 0) {
        // Page-11 rows carry the Tutorial.xtx titles ("Tutorial 1: The
        // Gang Organizer.") — the retail listbox content (K2/K3).
        if (tut_manifest)
            if (const data::ScenarioEntry* te =
                    tut_manifest->by_stem(stem.substr(9)))
                return te->display;
        return "[TUTORIAL] " + stem.substr(9);
    }
    if (manifest) {
        if (const data::ScenarioEntry* e = manifest->by_stem(stem))
            return e->display + "  (" + stem + ")";
    }
    return stem;
}

void MenuCatalog::rescan_gocsaves() {
    retail_peeks_.clear();   // re-peek original slots per page entry
    gocsave_labels_.clear();
    gocsave_invalid.clear();
    load_entries = save_entries;
    std::error_code gec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>>
        found;
    for (const auto& de :
         std::filesystem::directory_iterator("saves", gec)) {
        if (!de.is_regular_file(gec)) continue;
        // U13 (UI-SAVENAME): the vault's retail-named slot files
        // (<name>.01 .. <name>.012, 0x703F80) are GOCS files too.
        if (de.path().extension() != ".gocsave" &&
            !is_original_save_ext(de.path().extension().string()))
            continue;
        found.emplace_back(de.last_write_time(gec), de.path().filename());
    }
    std::sort(found.begin(), found.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [ft, fp] : found) {
        const std::string fn = fp.string();
        const std::string entry = "gocsave:" + fn;
        // The LABEL maps through the Font.spr byte mapper (the
        // entry keeps the real name that opens the file).
        std::string label = to_font_bytes(fp.stem());   // sans ext
        std::string sscene;
        std::uint32_t sweek = 0;
        bool peek_ok = core::peek_save_state("saves/" + fn, &sscene,
                                             &sweek);
        // obs-1: a parseable header can still carry a garbage scene
        // name (hand-stamped/corrupted bodies) — those rows rendered
        // the binary bytes as glyph salad AND stayed clickable. Any
        // non-printable byte demotes the row to the grey/dead
        // (invalid) presentation the peek-failure path already uses.
        if (peek_ok)
            for (unsigned char sc : sscene)
                if (sc < 0x20 || sc > 0x7E) { peek_ok = false; break; }
        if (peek_ok) {
            std::string disp = sscene;
            if (disp.rfind("save:", 0) == 0) disp = disp.substr(5);
            if (disp.rfind("tutorial:", 0) == 0) disp = disp.substr(9);
            // Header week is the 0-based sim counter; display 1-based.
            label = disp + " - Week " + std::to_string(sweek + 1);
            const bool autosave =
                fn.rfind("auto_", 0) == 0 || ui::book::is_autosave_name(fn);
            if (autosave) label += " (auto)";
            // Many saves of one scene rendered visually identical
            // rows (22 saves = 3 pages of "scene - Week N"). Append the
            // filename stem whenever it isn't just the sanitised scene
            // name (quicksave), so hand-named/slot saves stay
            // tellable-apart. Autosaves keep their "(auto)" tag instead.
            const std::string stem = fp.stem().string();
            if (stem != core::sanitize_save_stem(disp) &&
                stem != core::sanitize_save_stem(sscene) && !autosave)
                label += " [" + to_font_bytes(fp.stem()) + "]";
        } else {
            // Header peek failed - row stays visible but dead.
            gocsave_invalid.insert(entry);
            label += " (invalid)";
        }
        gocsave_labels_[entry] = "[" + short_date(ft) + "] - " + label;
        load_entries.push_back(entry);
    }
}

std::filesystem::path MenuCatalog::newest_autosave() {
    std::filesystem::path best;
    std::filesystem::file_time_type best_t{};
    std::error_code aec;
    for (const auto& de :
         std::filesystem::directory_iterator("saves", aec)) {
        if (!de.is_regular_file(aec)) continue;
        const std::string fn = de.path().filename().string();
        // U15: retail's autosave names ("Week <n>.011" / ".012", 0x7041E0)
        // and the pre-U15 auto_even / auto_odd files.
        const bool legacy = fn.rfind("auto_", 0) == 0 &&
                            de.path().extension() == ".gocsave";
        if (!legacy && !ui::book::is_autosave_name(fn)) continue;
        const auto t = de.last_write_time(aec);
        if (best.empty() || t > best_t) {
            best = de.path();
            best_t = t;
        }
    }
    return best;
}

}  // namespace goc::game
