// W19-5: Help\Help.{idx,dat} reader (0x589EA0/0x589F90) + the hover-caption
// reconciliation vs the shipped Help\Tooltips.{idx,dat} — the consumed
// caption ids (strip 77-80 = widget-23, triplet 420-422
// 0x6B10A0) are pinned against the authored file so id drift can never
// silently re-caption the popup.
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "assets/tooltips_dat.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Help", ec);
}
std::string help_path(const char* name) {
    return (fs::path(GOC_GAME_ROOT) / "Help" / name).string();
}
}  // namespace

GOC_TEST(helpdat_topics_parse_and_tilde_newlines) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto topics = goc::assets::load_help(help_path("Help.idx"),
                                         help_path("Help.dat"));
    EXPECT(topics.has_value());
    if (!topics) return;
    // The shipped index carries the same 547-row shape as Tooltips.idx
    // (both 2,194 bytes = 6 + 4x547).
    EXPECT_EQ(topics->size(), 547u);
    // Topic 0 opens the .dat: "PAUSE.~Pauses the game..." with the 0x589F90
    // '~' -> newline conversion applied.
    EXPECT((*topics)[0].rfind("PAUSE.", 0) == 0);
    EXPECT((*topics)[0].find('\n') != std::string::npos);
    EXPECT((*topics)[0].find('~') == std::string::npos);
    std::printf("  topic 0: %.40s...\n", (*topics)[0].c_str());
    // The context-help id space (answers/coverage_06_10: 230/400/418/700
    // resolve as topic ids) stays inside the table.
    for (const std::size_t id : {230u, 400u, 418u, 439u})
        EXPECT(id < topics->size());
    int filled = 0;
    for (const auto& t : *topics)
        if (!t.empty()) ++filled;
    std::printf("  %d/%zu topics carry text\n", filled, topics->size());
    EXPECT(filled > 400);
}

GOC_TEST(helpdat_caption_ids_reconcile) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto tips = goc::assets::load_tooltips(help_path("Tooltips.idx"),
                                           help_path("Tooltips.dat"));
    EXPECT(tips.has_value());
    if (!tips) return;
    EXPECT_EQ(tips->size(), 547u);
    // W19-5 reconciliation FINDING: the "widget-23" law
    // (77-80/420-422) lands on message-filter captions ("Repair
    // Business"/"All"/"Return to Base") — the AUTHORED popup-strip family
    // is rows 76-79 (widget-24: Commence-Trading/Repair/Shutdown/Sell).
    // The recode popup carries the authored caption for each button's
    // LIVE action instead; these pins are what draw_biz_tooltip consumes.
    const std::pair<std::size_t, const char*> pins[] = {
        {183u, "Extort"},              // 183: Extort (no longer a strip caption;
                                       // strip 0 now reads row 76, pinned below)
        {386u, "Collect Protection"},  // strip 1: collect
        {78u, "Shutdown"},             // strip 2
        {79u, "Sell Business"},        // strip 3
        {419u, "Sack Hood"},           // 408: sack the stationed manager
        {184u, "Raid"},                // 409
        {421u, "Hood Pay"},            // 410: the manager-wage page
    };
    for (const auto& [id, want] : pins) {
        EXPECT(id < tips->size());
        if (id < tips->size()) {
            EXPECT_EQ((*tips)[id], std::string(want));
            std::printf("  caption %zu: \"%s\"\n", id, (*tips)[id].c_str());
        }
    }
    // The authored strip family itself (76-79) stays pinned so the retail
    // slot captions are recorded against any future strip re-model.
    EXPECT_EQ((*tips)[76], std::string("Commence / Cease Trading"));
    EXPECT_EQ((*tips)[77], std::string("Repair Business"));
}
