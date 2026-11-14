// The last UI and newspaper rows.
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/police/justice.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/sim/business_rows.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "game/sound_events.h"
#include "game/ui/area_band.h"
#include "game/ui/book_layout.h"
#include "game/ui/legend_windows.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CrimeEvent;
using goc::core::CourtCase;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::optional<goc::data::EconomicsTable> econ_table() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx",
                    std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    const auto dec = goc::data::xtx_decode(raw);
    return goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
}

// A civilian to name in the stories.
std::uint32_t first_civilian(const goc::core::World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang < 0)
            return static_cast<std::uint32_t>(i) + 1;
    return 0;
}

CrimeEvent crime_of(std::uint8_t type, std::uint32_t serial) {
    CrimeEvent c;
    c.serial = serial;
    c.order_type = type;
    c.col = 40;
    c.row = 40;
    return c;
}

bool has_prefix(const std::string& s, const std::string& p) {
    return s.compare(0, p.size(), p) == 0;
}

}  // namespace

// --- 0x595F70, verbatim -------------------------------------------
GOC_TEST(sweep7_crime_text_table) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->news_crime_text(nullptr) == "crimes against the community");
    const CrimeEvent tax = crime_of(0x25, 1);
    EXPECT(w->news_crime_text(&tax) == "the alleged evasion of taxes");
    const CrimeEvent cor = crime_of(0x29, 1);
    EXPECT(w->news_crime_text(&cor) == "the alleged corruption of officials");
    const CrimeEvent ill = crime_of(0x30, 1);
    EXPECT(w->news_crime_text(&ill) ==
           "illegal activities in contravention of the law");
    const CrimeEvent bomb = crime_of(0x19, 1);
    EXPECT(has_prefix(w->news_crime_text(&bomb), "the bombing "));
    const CrimeEvent arson = crime_of(0x1C, 1);
    EXPECT(has_prefix(w->news_crime_text(&arson), "an arson attack "));
    CrimeEvent death = crime_of(0x1A, 1);
    death.victim_index1 = first_civilian(*w);
    EXPECT(has_prefix(w->news_crime_text(&death), "the death of "));
    const CrimeEvent other = crime_of(0x12, 1);
    EXPECT(w->news_crime_text(&other) == "crimes against the community");
}

// R7 settled: the L2 line is the row's name column, by style.
GOC_TEST(sweep7_context_line_styles) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto table = econ_table();
    EXPECT(table.has_value());
    if (!table) return;
    w->set_economics_table(&*table);
    int found = 0;
    const auto& g = *w->grid();
    for (const auto& c : g.cells()) {
        if (c.type != 7) continue;
        const std::string s1 = w->news_context_line(c.fine_col, c.fine_row, 1);
        const std::string s2 = w->news_context_line(c.fine_col, c.fine_row, 2);
        const std::string s3 = w->news_context_line(c.fine_col, c.fine_row, 3);
        const std::string s4 = w->news_context_line(c.fine_col, c.fine_row, 4);
        EXPECT(has_prefix(s1, "the "));
        EXPECT(s2 == "at " + s1);
        EXPECT(s3 == "of " + s1);
        EXPECT(s4 == "on " + s1);
        ++found;
        break;
    }
    EXPECT_EQ(found, 1);
    EXPECT(w->news_context_line(-1, 0, 1).empty());
}

// Rows c + k + the front-page side-effect lead, with the +0x14 decay gate:
// the crime prints in the paper of the week that filed it, and only then.
GOC_TEST(sweep7_arrest_and_docket_rows_at_the_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t victim = first_civilian(*w);
    EXPECT(victim != 0);
    auto& jus = w->justice();
    CrimeEvent murder = crime_of(26, 9001);
    murder.victim_index1 = victim;
    murder.suspects.push_back(victim + 1);
    jus.crimes_mutable().push_back(murder);
    CrimeEvent bomb = crime_of(25, 9002);
    jus.crimes_mutable().push_back(bomb);
    jus.mark_suspect_captured(victim + 1);
    jus.mark_suspect_captured(victim + 1);   // 0x438C80 dedupes by person
    EXPECT_EQ(jus.news_arrests().size(), std::size_t{1});
    EXPECT_EQ(jus.news_arrests()[0].crime_serial, 9001u);
    w->debug_kill_person(victim, 2);
    w->debug_close_front_page();
    EXPECT(jus.news_arrests().empty());
    bool arrest = false, explode = false, killed = false;
    for (const std::string& s : w->news_law_lines())
        arrest = arrest || s.find(" was arrested in connection with the death of ") !=
                               std::string::npos;
    for (const std::string& s : w->news_crime_lines()) {
        explode = explode || has_prefix(s, "Bomb explodes ");
        killed = killed || s.find(" killed ") != std::string::npos;
    }
    EXPECT(arrest);
    EXPECT(explode);
    EXPECT(killed);
    // Two weekly steps later the decay gate is shut (0x40 -> 0x20 -> 0).
    for (CrimeEvent& c : jus.crimes_mutable())
        if (c.serial >= 9001) c.decay = 0;
    w->debug_close_front_page();
    EXPECT(w->news_law_lines().empty());
    EXPECT(w->news_crime_lines().empty());
}

// The tip-off wording, the +5 case value and the 8-week list.
GOC_TEST(sweep7_tip_off_wording_and_age) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t suspect = first_civilian(*w);
    auto& jus = w->justice();
    CrimeEvent tax = crime_of(0x25, 9101);
    tax.suspects.push_back(suspect);
    tax.tip_age = 1;
    jus.crimes_mutable().push_back(tax);
    jus.mark_suspect_captured(suspect);
    w->debug_close_front_page();
    EXPECT_EQ(w->news_law_lines().size(), std::size_t{1});
    EXPECT(!w->news_law_lines().empty() &&
           has_prefix(w->news_law_lines()[0],
                      "Following a tip off concerning the alleged evasion of taxes, "));
    // 0x43B130: age >= 8 frees the node (stored age + 1).
    for (int k = 0; k < 8; ++k) jus.age_news_tips();
    for (const CrimeEvent& c : jus.crimes())
        if (c.serial == 9101) EXPECT_EQ(c.tip_age, std::uint8_t{0});
}

// Row d: the three verdict phrases, the plural form's verbatim ", " + full
// stop, the zero-suspect form, and the lead for a gang command.
GOC_TEST(sweep7_court_verdict_rows) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t s1 = first_civilian(*w);
    auto& jus = w->justice();
    const auto add = [&](std::uint32_t serial, std::uint8_t verdict,
                         std::vector<std::uint32_t> suspects) {
        CrimeEvent c = crime_of(0x25, serial);
        c.suspects = std::move(suspects);
        jus.crimes_mutable().push_back(c);
        CourtCase cc;
        cc.state = 3;
        cc.verdict = verdict;
        cc.crime_serial = serial;
        jus.court_cases_mutable().push_back(cc);
    };
    add(9201, 1, {s1});
    add(9202, 2, {s1});
    add(9203, 3, {});
    add(9204, 2, {s1, s1 + 1});
    w->debug_close_front_page();
    const auto& l = w->news_law_lines();
    EXPECT_EQ(l.size(), std::size_t{4});
    if (l.size() != 4) return;
    EXPECT(l[0].find(" innocent! Jury declares not guilty of the alleged evasion of taxes") !=
           std::string::npos);
    EXPECT(l[1].find(" found guilty of the alleged evasion of taxes") != std::string::npos);
    EXPECT(l[2] == "Case dropped regarding the alleged evasion of taxes");
    EXPECT(l[3].find(",  found guilty of the alleged evasion of taxes.") != std::string::npos);
}

// The lead ladder: the arrest of a gang command leads ahead of the era text.
GOC_TEST(sweep7_gangland_boss_arrested_lead) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t boss = w->designated_boss_index1(1);
    EXPECT(boss != 0);
    auto& jus = w->justice();
    CrimeEvent tax = crime_of(0x25, 9301);
    tax.suspects.push_back(boss);
    jus.crimes_mutable().push_back(tax);
    jus.mark_suspect_captured(boss);
    w->debug_close_front_page();
    EXPECT(w->news_front_page().headline == "GANGLAND BOSS ARRESTED!");
    EXPECT(w->news_front_page().subline.find(" TAKEN INTO CUSTODY ON \"TRUMPED UP\" CHARGES!") !=
           std::string::npos);
    EXPECT_EQ(w->news_front_page().subject_index1, boss);
    // GOCS v55 carries the rows, the lead and the crime extras.
    const std::string tmp = goctest::temp_fixture("goc_savestate_v55_justice");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT(w2->news_front_page().headline == "GANGLAND BOSS ARRESTED!");
    EXPECT(w2->news_law_lines() == w->news_law_lines());
    std::filesystem::remove(tmp);
}

// --- the case-9 list box ------------------------------
// 0x6FE910: rows past the screen bottom cut the list and turn the scrollbar
// on. The thumb is track * visible / count, snapped to the end.
GOC_TEST(regrade48_list_box_overflow_and_thumb) {
    goc::game::ui::ScrollList l;
    l.rows.assign(100, "x");
    l.y = 70;
    l.row_h = 10;
    l.x = 400;
    l.w = 100;
    l.place(480);
    EXPECT_EQ(l.visible, 41);
    EXPECT(l.scrolls);
    int track = 0, ty = 0, th = 0;
    l.thumb(track, ty, th);
    EXPECT_EQ(track, 41 * 10 - 2 * 17);
    EXPECT_EQ(th, track * 41 / 100);
    EXPECT_EQ(ty, 0);
    // The down arrow scrolls one row, the up arrow one back; the bar column
    // never selects a row.
    EXPECT(l.press(l.x + l.w - 1, l.y + 41 * 10 - 1));
    EXPECT_EQ(l.first, 1);
    EXPECT_EQ(l.sel, -1);
    EXPECT(l.press(l.x + l.w - 1, l.y));
    EXPECT_EQ(l.first, 0);
    // A row press selects by the scroll offset.
    l.first = 5;
    EXPECT(l.press(l.x + 1, l.y + 25));
    EXPECT_EQ(l.sel, 7);
    // The last page snaps the thumb to the track's end.
    l.first = 59;
    l.thumb(track, ty, th);
    EXPECT_EQ(ty, track - th);
    // A short list shows no bar.
    goc::game::ui::ScrollList s;
    s.rows.assign(3, "x");
    s.row_h = 10;
    s.place(480);
    EXPECT_EQ(s.visible, 3);
    EXPECT(!s.scrolls);
}

// 0x543010: every Economics row + the 15 illegal rows, sorted with _strcmpi;
// the row index the tints compare (Economics file order, illegal after).
GOC_TEST(ui17b_kind_list_and_rows) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = econ_table();
    EXPECT(t.has_value());
    if (!t) return;
    std::vector<std::string> names;
    std::vector<int> kinds;
    goc::game::ui::LegendWindows::build_kind_list(*t, names, kinds);
    EXPECT_EQ(names.size(), kinds.size());
    EXPECT(names.size() >= 15 + t->size() / 2);
    for (std::size_t i = 1; i < names.size(); ++i)
        EXPECT(_stricmp(names[i - 1].c_str(), names[i].c_str()) <= 0);
    const goc::core::BusinessRows br = goc::core::BusinessRows::of(*t);
    EXPECT(br.empty_land >= 0);
    EXPECT(br.warehouse >= 0);
    EXPECT(br.name_of(*t, br.legal) == "Card Game");
    EXPECT(br.name_of(*t, br.legal + 14) == "Whorehouse");
    // The charity rows follow the sub-kind order 0x404237 indexes.
    EXPECT(br.name_of(*t, br.soup_kitchen) == "Soup kitchen");
    EXPECT(br.name_of(*t, br.soup_kitchen + 1) == "Church");
    EXPECT(br.name_of(*t, br.soup_kitchen + 2) == "Orphanage");
}

// 0x755FF0's +0x200 & 8 arm: toggle a lieutenant's blocks, skipping blocks in
// another lieutenant's grid and blocks the gang does not know; GOCS v55.
GOC_TEST(ui17b_lieutenant_area_toggle_rules_and_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const auto& all = w->entities().all();
    std::vector<std::uint32_t> lts;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 28 &&
            all[i].gang == 0)
            lts.push_back(static_cast<std::uint32_t>(i) + 1);
    EXPECT(lts.size() >= 2);
    if (lts.size() < 2) return;
    // Find a block the gang knows.
    int kb = -1, kr = -1;
    for (int r = 0; r < static_cast<int>(w->grid()->height()) && kb < 0; ++r)
        for (int c = 0; c < static_cast<int>(w->grid()->width()) && kb < 0; ++c)
            for (int s = 0; s < 25 && kb < 0; ++s) {
                const auto* cell = w->grid()->at(
                    static_cast<std::uint32_t>(5 * c + s % 5),
                    static_cast<std::uint32_t>(5 * r + s / 5));
                if (cell && cell->known_to(0)) { kb = c; kr = r; }
            }
    EXPECT(kb >= 0);
    if (kb < 0) return;
    EXPECT_EQ(w->toggle_lieutenant_area(lts[0], kb, kr, kb, kr), 1);
    const auto* grid = w->lieutenant_area(lts[0]);
    EXPECT(grid != nullptr);
    const std::size_t bi = static_cast<std::size_t>(kr) * w->grid()->width() +
                           static_cast<std::size_t>(kb);
    EXPECT(grid && (*grid)[bi] == 1);
    // The second lieutenant cannot take it.
    EXPECT_EQ(w->toggle_lieutenant_area(lts[1], kb, kr, kb, kr), 0);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v55_area");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto* g2 = w2->lieutenant_area(lts[0]);
    EXPECT(g2 != nullptr);
    EXPECT(g2 && (*g2)[bi] == 1);
    std::filesystem::remove(tmp);
    // Dragging again removes it.
    EXPECT_EQ(w->toggle_lieutenant_area(lts[0], kb, kr, kb, kr), 1);
    EXPECT((*w->lieutenant_area(lts[0]))[bi] == 0);
}

// --- (8): the arming map and the 0x5B8DC0 reduction -----
GOC_TEST(ui6_area_pick_modes_and_order_area) {
    using goc::game::ui::area_pick_mode;
    EXPECT_EQ(area_pick_mode(0x07), 4);   // Collect
    EXPECT_EQ(area_pick_mode(0x0E), 4);   // Patrol
    EXPECT_EQ(area_pick_mode(0x0C), 4);   // Explore
    EXPECT_EQ(area_pick_mode(0x17), 4);   // Ambush
    EXPECT_EQ(area_pick_mode(0x05), 7);   // AdjustProtection
    EXPECT_EQ(area_pick_mode(0x12), 3);   // Extort
    EXPECT_EQ(area_pick_mode(0x0F), 3);   // Recruit
    EXPECT_EQ(area_pick_mode(0x13), 3);   // Intimidate
    EXPECT_EQ(area_pick_mode(0x26), 3);   // EmployPolice
    EXPECT_EQ(area_pick_mode(0x19), 0);   // Bomb: a single location
    const int fw = 200, fh = 160;
    std::vector<std::uint8_t> sel(static_cast<std::size_t>(fw) * fh, 0);
    sel[static_cast<std::size_t>(12) * fw + 7] = 1;
    // Block kind: (7,12) reduces to block (1,2), a 40x32 bitmap.
    const auto blk = goc::game::ui::area_from_selection(0x0E, sel, fw, fh);
    EXPECT_EQ(blk.w, std::uint16_t{40});
    EXPECT_EQ(blk.h, std::uint16_t{32});
    EXPECT(blk.test(1, 2));
    EXPECT(!blk.test(7, 12));
    // Extort copies the raw cell bitmap.
    const auto raw = goc::game::ui::area_from_selection(0x12, sel, fw, fh);
    EXPECT_EQ(raw.w, std::uint16_t{200});
    EXPECT(raw.test(7, 12));
    // EmployPolice picks cells but issues blocks.
    const auto emp = goc::game::ui::area_from_selection(0x26, sel, fw, fh);
    EXPECT_EQ(emp.w, std::uint16_t{40});
    EXPECT(emp.test(1, 2));
    // The toggle: dragging again removes it.
    std::vector<std::uint8_t> elig(sel.size(), 1), pick(sel.size(), 0);
    goc::game::ui::band_apply(4, elig, pick, fw, fh, 7, 12, 7, 12);
    EXPECT_EQ(pick[static_cast<std::size_t>(14) * fw + 9], std::uint8_t{1});
    goc::game::ui::band_apply(4, elig, pick, fw, fh, 7, 12, 7, 12);
    EXPECT_EQ(pick[static_cast<std::size_t>(14) * fw + 9], std::uint8_t{0});
}

// --- 0x6A89D0's rows ------------------------------------------
GOC_TEST(regrade47_train_and_melee_rows) {
    EXPECT_EQ(goc::game::train_state_sample(0), -1);
    EXPECT_EQ(goc::game::train_state_sample(1), 17);
    EXPECT_EQ(goc::game::train_state_sample(2), 6);
    EXPECT_EQ(goc::game::train_state_sample(3), 6);
    EXPECT_EQ(goc::game::train_state_sample(4), 18);
    goc::core::DefaultRng rng(12345);
    for (int k = 0; k < 32; ++k) {
        const int fists = goc::game::melee_row_def(0, rng);
        EXPECT(fists == 48 || fists == 64);
        const int knife = goc::game::melee_row_def(11, rng);
        EXPECT(knife == 65 || knife == 66);
        const int bat = goc::game::melee_row_def(4, rng);
        EXPECT(bat == 49 || bat == 50);
    }
    EXPECT_EQ(goc::game::melee_row_def(3, rng), -1);
}

// --- 0x4607B0's specialist form ---------------------------------
GOC_TEST(sweep27_specialist_hire_value) {
    using goc::core::World;
    EXPECT_EQ(World::specialist_hire_value(0), 100);
    // base 96: (24 + 24 + 96) / 4 = 36.
    EXPECT_EQ(World::specialist_hire_value(96), 136);
    // base 223: (55 + 55 + 223) / 4 = 83.
    EXPECT_EQ(World::specialist_hire_value(223), 183);
}

// The job card's text lines sit at the retail records. 0x6298E0
// lifts 3 px at 640 only, and the 800 record is not the 640 one scaled: the
// scaled x ran the first letter under the clip fr2.
GOC_TEST(regrade48_job_card_line_records) {
    using goc::game::ui::kBJobLine;
    // The raw records; the 640 lift now lives in BookPaint::text_dy.
    const short y6[4] = {179, 193, 207, 221};
    const short y8[4] = {225, 242, 259, 276};
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(kBJobLine[i].x6, short{58});
        EXPECT_EQ(kBJobLine[i].y6, y6[i]);
        EXPECT_EQ(kBJobLine[i].x8, short{77});
        EXPECT_EQ(kBJobLine[i].y8, y8[i]);
    }
}
