// W19-2 generation/combat tables (§9): Cart.xtx / Character
// Generation.xtx / Hoods.xtx parse byte-exactly from the retail files and
// reach their chartered consumers — CharGen archetypes drive hire-candidate
// skill rolls, unused Hoods surface on the weekly rolodex (s4 hood_used
// seeds the 10 pre-consumed ones; hires mark + GOCS v26 round-trips). The
// Cart reaction rows' recode consumer (the assault wound accumulation) was
// retired retail's row consumer 0x465C20 lowers STAMINA only.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/gen_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::string data_path(const char* name) {
    return (fs::path(GOC_GAME_ROOT) / "Data" / name).string();
}

std::optional<std::vector<goc::data::Section>> scene_sections(
    const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

}  // namespace

GOC_TEST(gentables_parse_retail_files) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }

    auto cart = goc::data::CartTable::load(data_path("Cart.xtx"));
    EXPECT(cart.has_value());
    if (cart) {
        EXPECT_EQ(cart->size(), 16u);
        // Type 1 = "Fist attack straight in the face": 3 rows per section
        // except hitFront (file dump: 3/3/3/3); every fist hit row carries
        // damage 1 (row[3]: the 0x465C20 stamina loss `rand % row[3] + 1`).
        const auto& t1 = cart->type(1);
        for (const auto& sec : t1.sections) EXPECT(!sec.empty());
        for (const auto& row : t1.sections[1]) EXPECT_EQ(row.damage, 1);
        for (const auto& row : t1.sections[3]) EXPECT_EQ(row.damage, 1);
        // Section addressing: pick(hit=false, behind=true) = file section
        // 0 (nonHitBehind) — its rows are the no-damage reactions.
        const goc::data::CartRow* r = cart->pick(1, false, true, 0);
        EXPECT(r != nullptr);
        if (r) EXPECT_EQ(r->damage, 0);
    }

    auto cg = goc::data::CharGenTable::load(
        data_path("Character Generation.xtx"));
    EXPECT(cg.has_value());
    if (cg) {
        EXPECT_EQ(cg->size(), 18u);
        // The SHIPPED weights sum to 140 (25+25+12+12+1+13x5)
        // §8's "Σ=135" is a doc misprint (corrected at wave 19).
        EXPECT_EQ(cg->total_weight(), 140);
        const auto& r0 = cg->record(0);       // Poor Hood
        EXPECT_EQ(r0.weight, 25);
        EXPECT_EQ(r0.int_min, 64);
        EXPECT_EQ(r0.int_range, 64);
        for (int s = 0; s < 10; ++s) {
            EXPECT_EQ(r0.skill_min[static_cast<std::size_t>(s)], 0);
            EXPECT_EQ(r0.skill_range[static_cast<std::size_t>(s)], 40);
        }
        // Weighted-pick distribution (0x4F2730): over one full modulus
        // cycle every archetype is picked EXACTLY its weight's worth —
        // the subtract-walk contract, self-derived from the parsed table.
        std::vector<int> hist(cg->size(), 0);
        for (int v = 0; v < cg->total_weight(); ++v)
            ++hist[cg->pick_archetype(static_cast<std::uint32_t>(v))];
        for (std::size_t i = 0; i < cg->size(); ++i)
            EXPECT_EQ(hist[i], cg->record(i).weight);
        EXPECT_EQ(cg->pick_archetype(static_cast<std::uint32_t>(
                      cg->total_weight())),
                  0u);   // rand%total wraps
    }

    auto hoods = goc::data::HoodsTable::load(data_path("Hoods.xtx"));
    EXPECT(hoods.has_value());
    if (hoods) {
        EXPECT_EQ(hoods->size(), 40u);
        // Record 0 = Ian "lucky" Livingstone (the file's own header): INT
        // 255, all ten skills 63, ethnic group 14 (the predefined pair),
        // nick index 92, head 60.
        const auto& h0 = hoods->record(0);
        EXPECT_EQ(static_cast<int>(h0.gender), 0);
        EXPECT_EQ(static_cast<int>(h0.intelligence), 255);
        for (int s = 0; s < 10; ++s)
            EXPECT_EQ(static_cast<int>(h0.skills[static_cast<std::size_t>(s)]),
                      63);
        EXPECT_EQ(static_cast<int>(h0.ethnic), 14);
        EXPECT_EQ(static_cast<int>(h0.nick_idx), 92);
        EXPECT_EQ(static_cast<int>(h0.head), 60);
    }
}

GOC_TEST(gentables_s4_flags_seed_and_named_hood_offer) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    auto hoods = goc::data::HoodsTable::load(data_path("Hoods.xtx"));
    auto cg = goc::data::CharGenTable::load(
        data_path("Character Generation.xtx"));
    EXPECT(hoods.has_value() && cg.has_value());
    if (!hoods || !cg) return;

    goc::core::World w;
    w.set_hoods_table(&*hoods);
    w.set_chargen_table(&*cg);
    EXPECT(w.load(*secs));

    // W19-3: the s15 +1232..+1248 HoF baseline dwords parse (row 12
    // pins Scene1 g0 = {0, 6, 26, 66019, 1117}: kills/blocks/
    // members/wealth/crime bases) and reach the World's scorer feeds.
    EXPECT_EQ(w.hof_kills(0), 0);            // +1232 base, no session kills
    EXPECT_EQ(w.hof_base_blocks(0), 6);      // +1236
    EXPECT_EQ(w.hof_base_members(0), 26);    // +1240
    EXPECT_EQ(w.hof_base_wealth(0), 66019);  // +1244
    std::printf("  g0 crime composite (high-water base + live week): %lld\n",
                static_cast<long long>(w.hof_crime_composite(0)));
    // Fresh core boot: unstamped (determinism); the app stamps per career.
    EXPECT_EQ(w.career_stamp(), 0u);

    // The parsed s4 hood_used flags reached their consumer: exactly 10 of
    // the 40 predefined hoods are pre-consumed in every stock file.
    int used = 0;
    for (const std::uint8_t f : w.hoods_used()) used += f ? 1 : 0;
    EXPECT_EQ(used, 10);

    // The weekly rolodex offers ONE unused named hood (0x661160): find it,
    // verify it is not a pre-consumed one and its skills come from the
    // record's file columns.
    int named_idx = -1;
    for (std::size_t i = 0; i < w.hire_pool().size(); ++i)
        if (w.hire_pool()[i].hood_index >= 0) {
            named_idx = static_cast<int>(i);
            break;
        }
    EXPECT(named_idx >= 0);
    if (named_idx < 0) return;
    const auto& c = w.hire_pool()[static_cast<std::size_t>(named_idx)];
    EXPECT(!w.hoods_used()[static_cast<std::size_t>(c.hood_index)]);
    const auto& hr = hoods->record(static_cast<std::size_t>(c.hood_index));
    EXPECT_EQ(c.stealth, hr.skills[goc::data::HoodsTable::kStealth]);
    EXPECT_EQ(c.intimidation,
              hr.skills[goc::data::HoodsTable::kIntimidation]);
    EXPECT_EQ(c.firearms, hr.skills[goc::data::HoodsTable::kFirearms]);
    std::printf("  named hood on offer: #%d \"%s\"\n", c.hood_index,
                c.name.c_str());

    // Hiring marks the used flag; the GOCS v26 tail round-trips it.
    const int hood_idx = c.hood_index;
    {
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
        for (auto& g : gangs)
            if (g.human) g.cash = 100000;
    }
    EXPECT(w.hire(static_cast<std::size_t>(named_idx)));
    EXPECT(w.hoods_used()[static_cast<std::size_t>(hood_idx)] != 0);

    // W19-3: the career stamp rides the same v26 tail (cmd+2084 semantics
    // — serialized verbatim so a resumed save keeps its HoF dedupe key).
    w.set_career_stamp(0xC0FFEE01u);
    const std::string save_path = goctest::temp_fixture("goc_hoods_used");
    EXPECT(goc::core::save_world_state(w, "Scene1", save_path));
    goc::core::World w2;
    w2.set_hoods_table(&*hoods);
    w2.set_chargen_table(&*cg);
    EXPECT(w2.load(*secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", save_path));
    EXPECT(w2.hoods_used()[static_cast<std::size_t>(hood_idx)] != 0);
    int used2 = 0;
    for (const std::uint8_t f : w2.hoods_used()) used2 += f ? 1 : 0;
    EXPECT_EQ(used2, 11);
    EXPECT_EQ(w2.career_stamp(), 0xC0FFEE01u);   // W19-3 v26 round-trip
    std::error_code ec;
    fs::remove(save_path, ec);
}

GOC_TEST(gentables_chargen_bounds_candidate_skills) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    auto cg = goc::data::CharGenTable::load(
        data_path("Character Generation.xtx"));
    EXPECT(cg.has_value());
    if (!cg) return;

    // Envelope over all archetypes for each modeled channel.
    int max_st = 0, max_in = 0, max_fa = 0;
    for (std::size_t i = 0; i < cg->size(); ++i) {
        const auto& r = cg->record(i);
        const auto env = [&](int idx) {
            return r.skill_min[static_cast<std::size_t>(idx)] +
                   std::max(0, r.skill_range[static_cast<std::size_t>(idx)] -
                                   1);
        };
        max_st = std::max(max_st, env(goc::data::CharGenTable::kStealth));
        max_in = std::max(max_in, env(goc::data::CharGenTable::kIntimidation));
        max_fa = std::max(max_fa, env(goc::data::CharGenTable::kFirearms));
    }
    goc::core::World w;
    w.set_chargen_table(&*cg);
    EXPECT(w.load(*secs));
    int checked = 0;
    for (const auto& c : w.hire_pool()) {
        if (c.hood_index >= 0) continue;   // named hoods carry authored skills
        if (c.tag != 29) continue;   // specialists overwrite the skill slot
        EXPECT(static_cast<int>(c.stealth) <= max_st);
        EXPECT(static_cast<int>(c.intimidation) <= max_in);
        EXPECT(static_cast<int>(c.firearms) <= max_fa);
        ++checked;
    }
    EXPECT(checked > 0);
    std::printf("  %d candidates within the archetype envelope "
                "(st<=%d in<=%d fa<=%d)\n",
                checked, max_st, max_in, max_fa);
}
