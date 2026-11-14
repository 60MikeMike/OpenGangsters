// pins: the newspaper module's story composition
// (game/ui/newspaper) over staged rollover digests on Scene1 — the front
// page's lead precedence ladder (0x596640's program order - the
// election result -> the sim lead -> the race -> the mayor's
// crackdown -> the sim's late lead / the era fallback 0x59D4A0) and the
// section pages. Pixels: the golden clip_news* dumps.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/news_digest.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/newspaper.h"
#include "game/ui/photo_lut.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::NewsDigest;
using goc::game::ui::Newspaper;

namespace {

struct PaperRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    std::unique_ptr<Newspaper> paper;
    bool ok = false;

    PaperRig() {
        if (!assets.load(vfs)) return;
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                        std::ios::binary);
        if (!f) return;
        goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                             std::istreambuf_iterator<char>()};
        const goc::data::Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        if (!world.load(secs)) return;
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_paper_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        paper = std::make_unique<Newspaper>(*ctx, *wq);
        ok = true;
    }
};

PaperRig& rig() {
    static PaperRig r;
    return r;
}

}  // namespace

// The lead ladder on a fresh Scene1 (no sim milestone lead, no rollover
// report yet, a quiet docket).
GOC_TEST(newspaper_front_page_lead_precedence) {
    PaperRig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    Newspaper& p = *r.paper;
    EXPECT_EQ(p.crackdown_target(), -2);
    EXPECT(r.world.news_lead().empty());
    EXPECT(r.world.news_late_lead().empty());
    NewsDigest d;
    // Nothing happened and no rollover built a late lead: the era
    // fallback 0x59D4A0 for the paper's week (the opening paper = week 0's
    // GANG WARFARE COMES TO TOWN!). The recode's old non-retail leads
    // (GANGS MOVE IN / GANG WAR CLAIMS LIVES / ...) are gone.
    const auto era = goc::core::World::news_era_lead(r.world.week());
    Newspaper::Lead l = p.front_page_lead(d);
    EXPECT(l.headline == era.headline && l.body == era.subline);
    EXPECT(l.photo_seed == 0 && l.grid_seeds.empty());
    if (r.world.week() == 0)
        EXPECT(l.headline == "GANG WARFARE COMES TO TOWN!");
    // A week's toll alone no longer leads (no retail generator wrote
    // "GANG WAR CLAIMS LIVES"); the deaths page still carries it.
    d.deaths = 3;
    EXPECT(p.front_page_lead(d).headline == era.headline);
    d.deaths = 0;
    // The race opened (term end / the mayor died).
    d.race_begun = 1;
    EXPECT(p.front_page_lead(d).headline == "IT'S ELECTION TIME!");
    d.race_begun = 2;
    EXPECT(p.front_page_lead(d).headline == "ELECTION CALLED AS MAYOR DIES!");
    // An official takes office: his hatless photo leads, and the result
    // (0x599780 @0x596698) outranks the race (@0x596A5A).
    std::uint32_t person1 = 0, seed = 0;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive) {
            person1 = static_cast<std::uint32_t>(i) + 1;
            seed = all[i].id + 1;
            break;
        }
    EXPECT(person1 != 0);
    d.election_result = 3;
    d.result_person = person1;
    l = p.front_page_lead(d);
    EXPECT(l.headline == "NEW MAYOR IN OFFICE!" && l.photo_seed == seed);
    EXPECT(l.body.find("ELECTED IN SENSATIONAL VICTORY!") != std::string::npos);
    // The incumbent re-elected with nobody nameable: the generic body.
    d.election_result = 2;
    d.result_person = 0;
    l = p.front_page_lead(d);
    EXPECT(l.headline == "MAYOR RE-ELECTED!");
    if (r.world.politics().mayor_gang < 0)
        EXPECT(l.body == "THE INCUMBENT ENTERS OFFICE FOR FURTHER TERM!");
}

// A rollover with >= 8 cat-6 deaths behind an empty slot builds
// VICTIMS OF HATE! (0x59D310 @0x596FB0); the paper leads with it and its
// eight portraits own the +0x3C14 photo grid; an election result still
// outranks it.
GOC_TEST(newspaper_reads_the_late_lead) {
    PaperRig r;   // its own world: the roll below must not leak
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::core::VictoryInfo v;
    v.type = 0;
    r.world.set_victory(v);
    r.world.set_ticks_per_week(100);
    r.world.scheduler().set_speed_level(0);
    for (std::size_t g = 0; g < 4; ++g)
        r.world.debug_set_news_latch(g, 0xFFFFFFFFu);
    std::vector<std::uint32_t> civs;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && civs.size() < 8; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang < 0)
            civs.push_back(static_cast<std::uint32_t>(i) + 1);
    EXPECT_EQ(civs.size(), std::size_t{8});
    if (civs.size() < 8) return;
    for (std::uint32_t c : civs) r.world.debug_kill_person(c, 0);
    const std::uint32_t wk = r.world.week();
    for (int guard = 0; r.world.week() == wk && guard < 100000; ++guard)
        r.world.advance(0.002);
    EXPECT(r.world.news_lead().empty());
    EXPECT(r.world.news_late_lead().headline == "VICTIMS OF HATE!");
    if (r.paper->crackdown_target() != -2) return;   // a slam would lead
    NewsDigest d;
    Newspaper::Lead l = r.paper->front_page_lead(d);
    EXPECT(l.headline == "VICTIMS OF HATE!");
    EXPECT(l.body == "THE LATEST DEATH TOLL IN THE GANG WARS");
    EXPECT(l.photo_seed == 0);
    EXPECT_EQ(l.grid_seeds.size(), std::size_t{8});
    for (std::size_t k = 0; k < 8 && k < l.grid_seeds.size(); ++k)
        EXPECT_EQ(l.grid_seeds[k], all[civs[k] - 1].id + 1);
    d.race_begun = 1;   // the race (@0x596A5A) runs before it
    EXPECT(r.paper->front_page_lead(d).headline == "IT'S ELECTION TIME!");
    EXPECT(r.paper->front_page_lead(d).grid_seeds.empty());
}

// The section pages print only retail generators'
// stories — no filler (an empty section's tab is disabled), no composed
// totals, no "is campaigning" / election-countdown lines (re-pinned from the
// old staged reduction). The masthead is one of the four papers.
GOC_TEST(newspaper_section_stories) {
    PaperRig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    Newspaper& p = *r.paper;
    NewsDigest d;
    // A fresh Scene1: no rollover behind it -> no Deaths records.
    EXPECT(p.section_stories(5, d).empty());
    d.deaths = 2;   // the digest toll no longer composes a story
    EXPECT(p.section_stories(5, d).empty());
    for (int tab : {1, 3, 4})   // Business / Crimes / Charitable: unported rows
        EXPECT(p.section_stories(tab, d).empty());
    EXPECT(p.section_pages(4, d).empty());
    d.race_begun = 1;
    auto s = p.section_stories(6, d);
    bool term_end = false;
    for (const std::string& st : s) {
        if (st == "End of term signals the run for office!") term_end = true;
        EXPECT(st.find("weeks away") == std::string::npos);
        EXPECT(st.find("is campaigning") == std::string::npos);
        EXPECT(st.rfind("City Hall remains", 0) != 0);
    }
    EXPECT(term_end);
    EXPECT_EQ(p.section_pages(6, d).size(), std::size_t{1});
    // e, 0x59AD30: the command's "%s `%s' %s" name.
    d.camp_in = 1;
    s = p.section_stories(6, d);
    bool enters = false;
    for (const std::string& st : s)
        if (st == r.world.news_command_display_name(0) +
                      " enters election race, declaring that the \"Time for "
                      "change is now\"")
            enters = true;
    EXPECT(enters);
    EXPECT(r.world.news_command_display_name(0).find(" `") !=
           std::string::npos);
    int e1 = -1, e2 = -1;
    const std::string name = p.masthead(e1, e2);
    EXPECT(name == "New Temperance Tribune" || name == "New Temperance Herald" ||
           name == "New Temperance Times" || name == "New Temperance Post");
    EXPECT(e1 >= 0 && e1 <= 3 && e2 >= 0 && e2 <= 1);
}

// (5) / (a): 0x59E330 picks the press office NEAREST the HQ
// (centre fine cell 5b+2, first on ties) and names the paper by ITS
// quadrant: Tribune = east + south (cy >= 5H/2), Herald = east + north,
// Times = west + south, Post = west + north (the recode had the north /
// south pair swapped). No press office -> the HQ cell (recode guard).
GOC_TEST(ui6_masthead_nearest_press_office) {
    using P = std::vector<std::pair<int, int>>;
    // 10x10 blocks: half = 25 fine cells.
    EXPECT_EQ(Newspaper::masthead_pick({}, 40, 40, 10, 10), 3);   // SE Tribune
    EXPECT_EQ(Newspaper::masthead_pick({}, 40, 10, 10, 10), 2);   // NE Herald
    EXPECT_EQ(Newspaper::masthead_pick({}, 10, 40, 10, 10), 1);   // SW Times
    EXPECT_EQ(Newspaper::masthead_pick({}, 10, 10, 10, 10), 0);   // NW Post
    // HQ in the NW quadrant, nearest office in the SE block (8,8): Tribune —
    // the press office's quadrant, not the HQ's.
    EXPECT_EQ(Newspaper::masthead_pick(P{{8, 8}, {0, 9}}, 20, 24, 10, 10), 3);
    EXPECT_EQ(Newspaper::masthead_pick(P{{9, 0}, {0, 9}}, 2, 30, 10, 10), 1);
    // Equidistant offices: the first (row-major) wins.
    EXPECT_EQ(Newspaper::masthead_pick(P{{6, 2}, {2, 6}}, 22, 22, 10, 10), 2);
    // The block centre decides: block 5's centre 27 >= 25 is east even when
    // the office cell itself (25) sits on the line.
    EXPECT_EQ(Newspaper::masthead_pick(P{{5, 0}}, 0, 0, 10, 10), 2);
}

// The 0x596490 recase + the 0x5955D0 "the " -> "at the " rule.
GOC_TEST(sweep7_news_recase_and_location) {
    using goc::core::World;
    // The leading word loses its capital unless its first two chars are
    // capitals; each later word keeps its first capital only.
    EXPECT(World::news_recase("On the corner of Main Street & Elm") ==
           "on the corner of Main Street & Elm");
    EXPECT(World::news_recase("ON MAIN STREET") == "On Main Street");
    EXPECT(World::news_recase("By the River-SIDE") == "by the River-Side");
    EXPECT(World::news_recase("") == "");
}

// The 0x59E8A0 packer — one story always opens a page; more join
// while the block fits; the first misfit opens the next page.
GOC_TEST(sweep7_news_page_packer) {
    const auto h = [](const std::vector<std::string>& pg) {
        int n = 0;
        for (const std::string& s : pg) n += static_cast<int>(s.size());
        return n;
    };
    const std::vector<std::string> st = {"aaaa", "bbb", "cc", "dddddddd", "e"};
    const auto pages = Newspaper::pack_pages(st, h, 8);
    EXPECT_EQ(pages.size(), std::size_t{4});
    if (pages.size() != 4) return;
    EXPECT(pages[0] == (std::vector<std::string>{"aaaa", "bbb"}));
    EXPECT(pages[1] == (std::vector<std::string>{"cc"}));
    EXPECT(pages[2] == (std::vector<std::string>{"dddddddd"}));
    EXPECT(pages[3] == (std::vector<std::string>{"e"}));
    EXPECT(Newspaper::pack_pages({"x"}, h, 0).size() == 1);   // always taken
    EXPECT(Newspaper::pack_pages({}, h, 8).empty());
}

// Rows b + h (0x596640 L265-304 / L377-398, 0x59A510): a rollover
// with deaths builds the header then one line per record, the gang command
// first; the lines survive a planning-halt save (GOCS v42) and the next
// rollover replaces them (the event log is cleared weekly).
GOC_TEST(sweep7_deaths_section_built_weekly) {
    PaperRig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    std::uint32_t civ = 0;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang < 0) {
            civ = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    EXPECT(civ != 0);
    if (civ == 0) return;
    r.world.debug_kill_person(civ, 2);
    r.world.debug_news_at_rollover();
    const auto& lines = r.world.news_death_lines();
    EXPECT_EQ(lines.size(), std::size_t{2});
    if (lines.size() != 2) return;
    EXPECT(lines[0] ==
           "The following people lost their lives in the previous week");
    const std::string who = r.world.news_person_name(civ);
    EXPECT(lines[1].rfind(who + ", killed in the incident ", 0) == 0);
    EXPECT(r.paper->section_stories(5, NewsDigest{}) == lines);
    EXPECT(!r.paper->section_pages(5, NewsDigest{}).empty());
    // GOCS v42: the lines round-trip; a v39 file carries none.
    const std::string tmp = goctest::temp_fixture("goc_sweep7_v42");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    {
        PaperRig r2;
        EXPECT(goc::core::load_world_state(r2.world, "Scene1", tmp));
        EXPECT(r2.world.news_death_lines() == lines);
    }
    // The next week with no deaths: the section is empty again.
    r.world.telemetry_mutable().reset_week();
    r.world.debug_news_at_rollover();
    EXPECT(r.world.news_death_lines().empty());
    std::error_code ec;
    fs::remove(tmp, ec);
}
// (1): 0x5FEDF0 loads the three SP newspaper fonts with CText
// spacing 0 — the retail paper inks "CRIME IN AMERICA "HAS DOUBLED"!" in
// 531 px (sweep7_week1_paper_front.png), inside the 534-px headline block;
// the default +1 spacing measured it 564 and wrapped the opening paper's
// "TOWN!" off "GANG WARFARE COMES TO TOWN!".
GOC_TEST(ui21_sp_fonts_set_solid) {
    PaperRig& r = rig();
    if (!r.ok || !r.assets.sp_headline || !r.assets.sp_leader) return;
    const auto& h = *r.assets.sp_headline;
    EXPECT_EQ(h.spacing(), 0);
    EXPECT_EQ(r.assets.sp_leader->spacing(), 0);
    if (r.assets.sp_title) EXPECT_EQ(r.assets.sp_title->spacing(), 0);
    EXPECT_EQ(h.text_width("CRIME IN AMERICA \"HAS DOUBLED\"!", 1.0f), 533);
    EXPECT(h.text_width("GANG WARFARE COMES TO TOWN!", 1.0f) <= 534);
    if (r.assets.ui_font) EXPECT_EQ(r.assets.ui_font->spacing(), 1);
}
// The campaign generators' lead pairs (0x59AD30 / 0x59B270) fill
// an empty slot after the milestone lead and BEFORE the race begin
// (0x596640 L319-374 vs @0x596A5A); the name is the command's, upper-cased.
GOC_TEST(sweep8_campaign_front_page_leads) {
    PaperRig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    Newspaper& p = *r.paper;
    if (!r.world.news_lead().empty()) return;
    NewsDigest d;
    d.camp_in = 2;   // gang 1 enters
    d.race_begun = 1;
    Newspaper::Lead l = p.front_page_lead(d);
    EXPECT(l.headline == "MOB BOSS RUNS FOR OFFICE");
    EXPECT(l.body.find(" EXPRESSES WISH \"TO SERVE THE NATION\"") !=
           std::string::npos);
    for (char ch : l.body) EXPECT(!(ch >= 'a' && ch <= 'z'));
    d.camp_in = 0;
    d.camp_out = 1;
    l = p.front_page_lead(d);
    EXPECT(l.headline == "ONE LESS IN THE RACE!");
    EXPECT(l.body.find(" STATES THAT \"NOW IS NOT THE TIME\"") !=
           std::string::npos);
    d.camp_out = 0;
    EXPECT(p.front_page_lead(d).headline == "IT'S ELECTION TIME!");
    EXPECT_EQ(Newspaper::camp_lead_gang(d), -1);
    d.election_result = 2;   // the result (@0x596698) still outranks it
    d.camp_in = 1;
    EXPECT(p.front_page_lead(d).headline == "MAYOR RE-ELECTED!");
}
// The photo remap table byte_7A4D78 (photo_lut.h) is the exe's
// statically initialised u32[256] at VA 0x7A4D78 (low bytes), mapped
// through the PE .data section header, and lands on the 22 shades.
GOC_TEST(photo_remap_lut_matches_the_exe) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "gangsters.exe", std::ios::binary);
    if (!f) { std::printf("  (no install exe - skip)\n"); return; }
    const std::vector<unsigned char> b{std::istreambuf_iterator<char>(f),
                                       std::istreambuf_iterator<char>()};
    const auto u16 = [&](std::size_t o) {
        return static_cast<std::uint32_t>(b[o] | (b[o + 1] << 8));
    };
    const auto u32 = [&](std::size_t o) {
        return u16(o) | (u16(o + 2) << 16);
    };
    EXPECT(b.size() > 0x400);
    if (b.size() <= 0x400) return;
    const std::size_t pe = u32(0x3C);
    const std::uint32_t nsec = u16(pe + 6), opt = u16(pe + 20);
    const std::uint32_t base = u32(pe + 24 + 28);
    const std::uint32_t va = 0x7A4D78;
    std::size_t off = 0;
    for (std::uint32_t i = 0; i < nsec; ++i) {
        const std::size_t sh = pe + 24 + opt + 40 * i;
        const std::uint32_t vaddr = base + u32(sh + 12), rsz = u32(sh + 16);
        if (va >= vaddr && va + 1024 <= vaddr + rsz)
            off = u32(sh + 20) + (va - vaddr);
    }
    EXPECT_EQ(off, std::size_t{0x3A2D78});
    if (off == 0 || off + 1024 > b.size()) return;
    std::vector<int> shades;
    for (std::size_t i = 0; i < 256; ++i) {
        EXPECT_EQ(u32(off + 4 * i), static_cast<std::uint32_t>(
                                        goc::game::ui::kPhotoRemap[i]));
        const int v = goc::game::ui::kPhotoRemap[i];
        if (std::find(shades.begin(), shades.end(), v) == shades.end())
            shades.push_back(v);
    }
    EXPECT_EQ(shades.size(), std::size_t{22});
    EXPECT_EQ(static_cast<int>(goc::game::ui::photo_remap(255)), 255);
    EXPECT_EQ(static_cast<int>(goc::game::ui::photo_remap(4)), 248);
}
// Row m (0x596640 L1090-1182): a priest (type 24) whose 11x11
// block window averages a land value under 40 appeals for funds, naming the
// horizontal street of his block row (recased, first letter capital); a
// richer window posts nothing.
GOC_TEST(sweep7_priest_appeal_row_m) {
    PaperRig r;
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    const auto* grid = r.world.grid();
    if (!grid) return;
    auto& all = r.world.entities_mutable().all_mutable();
    std::size_t pi = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person) continue;
        if (all[i].raw_tag == 24) all[i].raw_tag = 26;   // one priest only
        if (pi == SIZE_MAX && all[i].alive && all[i].gang < 0) pi = i;
    }
    EXPECT(pi != SIZE_MAX);
    if (pi == SIZE_MAX) return;
    const int bw = static_cast<int>(grid->width());
    const int bh = static_cast<int>(grid->height());
    const auto mean_at = [&](int bx, int by) {
        int s = 0, n = 0;
        for (int y = by - 5; y < by + 6; ++y)
            for (int x = bx - 5; x < bx + 6; ++x)
                if (x >= 0 && y >= 0 && x < bw && y < bh) {
                    s += grid->at(static_cast<std::uint32_t>(x * 5),
                                  static_cast<std::uint32_t>(y * 5))->land_value;
                    ++n;
                }
        return n ? s / n : 0;
    };
    int poor = -1, rich = -1;
    for (int b = 0; b < bw * bh && (poor < 0 || rich < 0); ++b) {
        const int m = mean_at(b % bw, b / bw);
        if (m < 40 && poor < 0) poor = b;
        if (m >= 40 && rich < 0) rich = b;
    }
    all[pi].raw_tag = 24;
    if (poor >= 0) {
        all[pi].fine_col = static_cast<std::uint16_t>((poor % bw) * 5 + 2);
        all[pi].fine_row = static_cast<std::uint16_t>((poor / bw) * 5 + 2);
        const auto s = r.paper->section_stories(4, NewsDigest{});
        EXPECT_EQ(s.size(), std::size_t{1});
        if (!s.empty()) {
            const std::string want = r.world.news_person_name(
                static_cast<std::uint32_t>(pi) + 1) +
                " appeals for funds to raise the quality of life around the "
                "district of ";
            EXPECT(s[0].rfind(want, 0) == 0);
        }
    }
    if (rich >= 0) {
        all[pi].fine_col = static_cast<std::uint16_t>((rich % bw) * 5 + 2);
        all[pi].fine_row = static_cast<std::uint16_t>((rich / bw) * 5 + 2);
        EXPECT(r.paper->section_stories(4, NewsDigest{}).empty());
    }
    std::printf("  poor block %d rich block %d\n", poor, rich);
}