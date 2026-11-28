// Illegal-premises INSTANCE tests (A1, oracle)
// : section-2 type-2/4 cells parse as the 0x78
// IllegalPremises slot objects; the World seeds HQ ownership, runs the weekly
// premises money pass, and installs/removes runtime premises with the exact
// NumberPresent bookkeeping.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> scene1_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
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

}  // namespace

GOC_TEST(premises_scene1_capture_matches_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;

    // Oracle ground truth (probe_premises.py): exactly 4 premises cells, all
    // Office (type 10), at (107,47) size 90, (82,67) size 110, (142,82) size
    // 85, (112,92) size 83; all operational with empty stocks/pool.
    struct Expect { int fc, fr, size; };
    const Expect kExp[] = {{107, 47, 90}, {82, 67, 110}, {142, 82, 85}, {112, 92, 83}};
    int found = 0;
    for (const auto& e : kExp) {
        const goc::core::Cell* c = w->grid()->at(static_cast<std::uint32_t>(e.fc),
                                                 static_cast<std::uint32_t>(e.fr));
        EXPECT(c != nullptr);
        if (!c) continue;
        EXPECT(c->premises.has_value());
        if (!c->premises) continue;
        ++found;
        EXPECT_EQ(static_cast<int>(c->premises->ill_type), 10);   // Office
        EXPECT_EQ(static_cast<int>(c->premises->size), e.size);
        EXPECT_EQ(static_cast<int>(c->premises->status), 0);
        EXPECT_EQ(static_cast<int>(c->premises->count), 0);
        EXPECT_EQ(static_cast<int>(c->premises->pool), 0u);
        EXPECT_EQ(static_cast<int>(c->premises->liquor), 0);
        // Owner seeded from HQ proximity (one Office per gang).
        EXPECT(c->premises->owner_gang >= 0);
    }
    EXPECT_EQ(found, 4);

    // City-wide: exactly 4 premises cells (no false positives).
    int total = 0;
    for (const auto& c : w->grid()->cells())
        if (c.premises && c.premises->ill_type != 15) ++total;
    EXPECT_EQ(total, 4);

    // All four gangs own exactly one premises each.
    int per_gang[4] = {0, 0, 0, 0};
    for (const auto& c : w->grid()->cells())
        if (c.premises && c.premises->owner_gang >= 0 && c.premises->owner_gang < 4)
            ++per_gang[c.premises->owner_gang];
    for (int g = 0; g < 4; ++g) EXPECT_EQ(per_gang[g], 1);
}

GOC_TEST(premises_weekly_pass_and_install) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;

    // Advance one week: the 4 HQ Offices are evaluated (HQ-hosted -> income 0,
    // costs = RC[band][1] + IC > 0) and debit their gangs' treasuries.
    const std::int64_t cash_before = w->gangs()[3].cash;   // A. Spitz $30,000
    w->set_ticks_per_week(4);
    w->scheduler().set_paused(false);
    w->advance(1.0);
    EXPECT(w->week() >= 1);
    EXPECT_EQ(w->last_week().premises, 4);
    EXPECT_EQ(w->last_week().illegal_income, 0);   // all HQ-hosted
    EXPECT(w->last_week().illegal_costs > 0);
    // Treasury moved by (legal credits) + (illegal premises profit < 0):
    // verify the premises cell recorded a negative weekly profit.
    const goc::core::Cell* hq = w->grid()->at(82, 67);
    EXPECT(hq && hq->premises);
    if (hq && hq->premises) {
        EXPECT(hq->premises->profit < 0);
        EXPECT_EQ(static_cast<int>(hq->premises->income), 0);
    }
    (void)cash_before;

    // Install a Loan Shark (type 7 — no stock gating; a fresh Speakeasy would
    // faithfully earn 0 until liquor is delivered) on a business master cell:
    // NumberPresent += 64, status 4, weekly installments of pool/count.
    const auto& rec7 = w->econ_state()->illegal_records[7];
    const goc::core::Cell* target = nullptr;
    for (const auto& c : w->grid()->cells()) {
        if (!c.is_business()) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.premises) continue;
        if (c.land_value < rec7.lv_min || c.land_value > rec7.lv_max) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    const int setup_weeks = rec7.setup_weeks > 0 ? rec7.setup_weeks : 1;
    const std::int32_t np0 = w->econ_state()->illegal_records[7].number_present;
    EXPECT(w->install_premises(target->fine_col, target->fine_row, 7, 0, 650));
    EXPECT_EQ(w->econ_state()->illegal_records[7].number_present, np0 + 64);
    const goc::core::Cell* c2 = w->grid()->at(target->fine_col, target->fine_row);
    EXPECT(c2 && c2->premises);
    if (c2 && c2->premises) {
        EXPECT_EQ(static_cast<int>(c2->premises->status), 4);
        EXPECT_EQ(static_cast<int>(c2->premises->count), setup_weeks);
        EXPECT_EQ(c2->premises->pool, 650u);
    }
    // Double-install on the same cell fails.
    EXPECT(!w->install_premises(target->fine_col, target->fine_row, 7, 0, 650));

    // Station a runner on the front: income needs the tag-28 host — a
    // hostless/gang-only premises earns 0 per the §4 guards (the front
    // profit lands in the runner's till +0x134 and reaches the gang at the
    // finance remit).
    {
        auto& ents =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        std::uint32_t runner_i1 = 0;
        for (std::size_t i = 0; i < ents.size() && runner_i1 == 0; ++i) {
            const auto& e = ents[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                e.gang == 0 && e.raw_tag >= 26 && e.raw_tag <= 31)
                runner_i1 = static_cast<std::uint32_t>(i) + 1;
        }
        EXPECT(runner_i1 != 0);
        auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
        for (auto& c : cells) {
            if (c.fine_col == target->fine_col && c.fine_row == target->fine_row) {
                c.runner_gang = 0;
                c.runner_entity = runner_i1;
                break;
            }
        }
    }

    // Setup weeks: installments pay off the pool; premises turns operational.
    const std::int64_t g0_before = w->gangs()[0].cash;
    for (int i = 0; i < setup_weeks; ++i) w->advance(1.0);
    c2 = w->grid()->at(target->fine_col, target->fine_row);
    EXPECT(c2 && c2->premises);
    if (c2 && c2->premises) {
        EXPECT_EQ(static_cast<int>(c2->premises->status), 0);
        EXPECT_EQ(static_cast<int>(c2->premises->count), 0);
        EXPECT_EQ(c2->premises->pool, 0u);
    }
    // The installments (650 total) were debited (other flows also move cash;
    // assert the count/pool machinery rather than an exact treasury value).
    (void)g0_before;

    // Operational runner-hosted Loan Shark earns (the profit banks through
    // the runner's till at the weekly remit).
    w->advance(1.0);
    c2 = w->grid()->at(target->fine_col, target->fine_row);
    EXPECT(c2 && c2->premises);
    if (c2 && c2->premises) EXPECT(c2->premises->income > 0);
    EXPECT(w->last_week().illegal_income > 0);

    // Teardown: NP -64 (floor 32).
    EXPECT(w->remove_premises(target->fine_col, target->fine_row));
    EXPECT_EQ(w->econ_state()->illegal_records[7].number_present,
              np0 + 64 < 96 ? 32 : np0);
    c2 = w->grid()->at(target->fine_col, target->fine_row);
    EXPECT(c2 && !c2->premises);
}
