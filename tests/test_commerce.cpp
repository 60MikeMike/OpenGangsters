// COMMERCE/OWNERSHIP fidelity round tests: Business-Suspicion cover
// semantics, section-5 sub-list parsing, universal ownership binding, the
// gang money ledgers and the depot market (deep-RE 05/14/18 divergences).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/scenario/section15.h"
#include "data/xtx/xtx.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<std::vector<goc::data::Section>> scene_sections(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" /
                        (std::string(name) + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<goc::core::World> scene1_world() {
    auto secs = scene_sections("Scene1");
    if (!secs) return std::nullopt;
    goc::core::World w;
    if (!w.load(*secs)) return std::nullopt;
    return w;
}

}  // namespace

// Cover-quality suspicion (0x6EC950 + Business Suspicion.txt semantics):
// suspicion = coverMult(x4/x2/x1) * Crime.suspicion[crimeRow(illegal type)].
GOC_TEST(commerce_premises_suspicion_cover_semantics) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const fs::path data_dir = fs::path(GOC_GAME_ROOT) / "Data";
    auto crime = goc::data::CrimeTable::load_from_dir(data_dir.string());
    std::optional<goc::data::IntTable> cover;
    {
        std::ifstream f(data_dir / "Business Suspicion.xtx", std::ios::binary);
        if (f) {
            Bytes raw{std::istreambuf_iterator<char>(f),
                      std::istreambuf_iterator<char>()};
            Bytes dec = goc::data::xtx_decode(raw);
            cover = goc::data::IntTable::parse(std::string(dec.begin(), dec.end()), 15);
        }
    }
    EXPECT(crime.has_value());
    EXPECT(cover.has_value());
    if (!crime || !cover) return;
    EXPECT_EQ(cover->rows(), 150u);   // 117 commercial + 33 industrial
    EXPECT_EQ(cover->cols(), 15u);

    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_crime_table(&*crime);
    w->set_suspicion_table(&*cover);

    // HQ Offices sit in type-2 Building cells (no legal front): x4 cover.
    const goc::core::Cell* hq = w->grid()->at(107, 47);
    EXPECT(hq && hq->premises.has_value());
    if (hq && hq->premises) {
        const int base44 = (*crime)[44].suspicion;   // default crime row
        EXPECT_EQ(w->premises_suspicion(*hq, hq->premises->ill_type),
                  std::min(255, 4 * base44));
    }

    // A speakeasy behind kind-0 Accountants follows the stock cover value;
    // Office premises (type 10) behind ANY front take x1 (all-2 column:
    // "offices are perfect fronts for everything").
    goc::core::Cell fake;
    fake.type = 3;   // a business master's type byte (0x6EC950 reads vt+0x20)
    fake.cls = goc::core::CellClass::Business;
    fake.biz_kind = 0;   // Accountants
    const int spk_base = (*crime)[57].suspicion;     // Speakeasy crime row
    const int cover_val = cover->at(0, 12);
    const int expect_mult = cover_val >= 2 ? 1 : (cover_val == 1 ? 2 : 4);
    EXPECT_EQ(w->premises_suspicion(fake, 12),
              std::min(255, expect_mult * spk_base));
    EXPECT_EQ(cover->at(0, 10), 2);
    EXPECT_EQ(w->premises_suspicion(fake, 10),
              std::min(255, 1 * (*crime)[44].suspicion));
}

// Section-5 sub-lists 2-8 + mayor (18_scenario_files §5) — the walk must be
// cursor-exact with the stock counts (probe_commerce.py ownership).
GOC_TEST(commerce_section5_sublists_parse) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    const goc::data::Section* s5 = nullptr;
    for (const auto& s : *secs)
        if (s.id == 5) s5 = &s;
    EXPECT(s5 != nullptr);
    if (!s5) return;
    goc::data::Section5 parsed = goc::data::parse_section5(s5->data);
    EXPECT(parsed.ok);
    EXPECT_EQ(parsed.l1.size(), 2000u);            // 1996 walkers + 4 buildings
    EXPECT_EQ(parsed.spies.size(), 3u);            // L2 tag-36
    EXPECT_EQ(parsed.props, 50u);                  // L3 street props
    EXPECT_EQ(parsed.newspaper_orgs.size(), 4u);   // L4 class-35 newspaper orgs
    EXPECT_EQ(parsed.dormant_hoods.size(), 10u);   // L5 tag-29
    EXPECT_EQ(parsed.reserve.size(), 73u);         // L6 mixed specialists
    EXPECT_EQ(parsed.crime_events, 0u);            // L7 empty in stock
    EXPECT_EQ(parsed.occupiers.size(), 1510u);     // L8 occupier markers
    EXPECT(parsed.mayor.has_value());              // tail flag = 1 everywhere
    // Depot anchors match the probe ground truth.
    bool depot_46_48 = false;
    for (const auto& d : parsed.newspaper_orgs)
        if (d.fine_col == 46 && d.fine_row == 48) depot_46_48 = true;
    EXPECT(depot_46_48);
}

// Universal ownership: after load, EVERY master business cell is occupied
// (tag-15 occupier from s15+L8) or gang-run, and owner_at() resolves every
// business/building cell to a named owner.
GOC_TEST(commerce_universal_ownership_binding) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    std::optional<goc::data::NamesDat> names = goc::data::NamesDat::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat").string());
    EXPECT(names.has_value());
    if (names) {
        EXPECT_EQ(names->groups().size(), 15u);     // ethnic groups 0..14
        EXPECT_EQ(names->nicknames().size(), 216u);
        w->set_names(&*names);
    }

    int masters = 0, owned = 0, named = 0, gang_owned = 0;
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
            continue;
        ++masters;
        if (c.occupied || c.runner_gang >= 0) ++owned;
        const auto oi = w->owner_at(c.fine_col, c.fine_row, 0);
        if (oi.kind != goc::core::World::OwnerInfo::Kind::None &&
            !oi.name.empty())
            ++named;
        if (oi.kind == goc::core::World::OwnerInfo::Kind::Gang) ++gang_owned;
    }
    std::printf("  masters %d, occupied/run %d, named %d, gang-owned %d\n",
                masters, owned, named, gang_owned);
    EXPECT(masters > 1000);          // Scene1: 1508 masters
    EXPECT_EQ(owned, masters);       // universal coverage (100%)
    EXPECT_EQ(named, masters);       // every owner has a display name
    EXPECT(gang_owned >= 4);         // at least the four HQ businesses

    // Municipal cells answer to the City; the popup shows a stable civilian
    // name for the same cell across repeated queries.
    bool city_seen = false;
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (c.type != 8) continue;
        const auto oi = w->owner_at(c.fine_col, c.fine_row);
        EXPECT(oi.kind == goc::core::World::OwnerInfo::Kind::City);
        city_seen = true;
        break;
    }
    EXPECT(city_seen);
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (!c.is_business() || c.runner_gang >= 0) continue;
        const auto a = w->owner_at(c.fine_col, c.fine_row, 0);
        const auto b = w->owner_at(c.fine_col, c.fine_row, 0);
        EXPECT(a.name == b.name);    // deterministic pick
        break;
    }
}
