// The headless dump drivers that need no run()-local state,
// moved out of app.cpp: the --dump-citygen block-map writer (lifted out of
// the session builder generate_scene), the --dump-help topic print, the
// --dump-portraits sheet, and the --menu-page token grammars of the
// --dump-menu / --dump-clipboard arms (parsed here into plain specs; run()
// applies them to its page state). The menu / clipboard / frame dumps still
// DRAW through the screens inside run() extract those.
#pragma once

#include <string>
#include <vector>

#include "game/menu_flow.h"

namespace goc::assets {
class HeadsCatalog;
}
namespace goc::core {
struct CityGenParams;
struct CityGenResult;
}

namespace goc::game {

struct AppConfig;

// A QA / tooling launch — any dump (--dump-frame /
// -menu / -clipboard / -portraits / -citygen / -help), --qa-script,
// --autoplay or --frames N. The fatal-boot error box stays off for these
// (an unattended run must never block on a modal dialog; its stderr line
// is the report); false = an interactive player launch.
bool tooling_launch(const AppConfig& cfg);

// --dump-citygen F: the machine-readable block map for the Python oracle
// (check) — header lines, one line per block,
// then the civic purchasables. false = the file could not be opened (the
// writer prints nothing then, as the inline one did).
bool write_citygen_dump(const std::string& path,
                        const core::CityGenParams& params,
                        const core::CityGenResult& result);

// --dump-help N: "[help] topic N:" + the topic text on stdout, or
// 0x589F90's own miss string for an absent / empty topic.
void print_help_topic(const std::vector<std::string>& topics, int topic);

// --dump-portraits F: every Heads.dat head at variation 0 on an 8-column
// sheet of 64 px cells (gender-correct outfits). Returns the head count.
int write_portrait_sheet(const assets::HeadsCatalog& heads,
                         const std::string& path);

// --dump-menu --menu-page P: which page (and selection) the snapshot shows.
// Tokens: scenarios / scenarios1 (first row selected — the description
// panel), load / loadN (row N — the retail-slot peek panel), hof / hof2,
// newgame, details, options, shortgame, advanced, tutorials / tutorials1,
// briefing / briefingN (slide N, narration gate open); anything else = the
// main page (the retired "quitconfirm" token lands there too —
// retail has no quit confirm, 0x63C090 page 1).
struct MenuDumpPage {
    MenuPage page = MenuPage::Main;
    int sel = -1;           // -1 = leave the row selection alone
    int hof_page = -1;      // -1 = leave the HoF page alone
    int briefing = -1;      // Briefing: the deck slide shown
};
MenuDumpPage parse_menu_dump_page(const std::string& token);

}  // namespace goc::game
