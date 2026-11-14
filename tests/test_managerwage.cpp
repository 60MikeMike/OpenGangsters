// Manager-wage retarget (QA round-4): the building panel's
// mode-4 page commits the OCCUPIER person's wage (person+0x7E via
// Order_SetManagerWage 0x686220 -> Person_SetWagePaid 0x4633B0), and the
// weekly wage bill (Gang_ComputeWeeklyWageBill 0x6D3B20 = gang_finance's
// e.wage sum) consumes it on the next payroll. This pins the sim half the
// panel relies on: a wage written onto a runner person lands in the
// weekly-report ledger's wages_paid.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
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

std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

GOC_TEST(managerwage_commit_lands_in_weekly_wage_bill) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // Human gang + one of its live persons to act as the occupier-manager.
    int hg = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { hg = static_cast<int>(g); break; }
    EXPECT(hg >= 0);
    std::size_t mgr = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && mgr == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == hg && all[i].on_map())
            mgr = i;
    EXPECT(mgr != SIZE_MAX);
    if (mgr == SIZE_MAX) return;

    // Stamp him as the runner of a master business cell (the state the
    // panel's biz_manager() predicate keys on).
    goc::core::Cell* target = nullptr;
    for (auto& c : const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.runner_gang >= 0)
            continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    target->runner_gang = static_cast<std::int8_t>(hg);
    target->runner_entity = static_cast<std::uint32_t>(mgr) + 1;

    // The panel commit: wage clamped $1..999 onto the occupier person.
    const long bill0 = w->weekly_wages(static_cast<std::size_t>(hg));
    const std::uint16_t wage0 = all[mgr].wage;
    all[mgr].wage = 250;   // biz_commit_wage semantics
    const long bill1 = w->weekly_wages(static_cast<std::size_t>(hg));
    EXPECT_EQ(bill1, bill0 - wage0 + 250);

    // Roll one full week with a solvent treasury: the payroll must book the
    // whole standing bill (incl. the new wage) into ledger wages_paid.
    w->debug_set_gang_cash(static_cast<std::size_t>(hg), 500000);
    w->set_ticks_per_week(200);
    const std::uint32_t wk0 = w->week();
    // debug_run_ticks bypasses the scheduler clock the week counter runs
    // on; advance() is the real path (same trick as the graphs dump).
    // 200 ticks at ~33 Hz base with the kMaxCatchUp=8 pump ceiling needs
    // ~25+ pumped frames; give it ample real time in small slices.
    for (int t = 0; t < 60000 && w->week() == wk0; ++t) w->advance(0.01);
    EXPECT(w->week() > wk0);
    // The weekly report snapshots the ledgers BEFORE the reset — the same
    // numbers the [sim] digest's "wages" column prints.
    const auto& leds = w->last_week().gang_ledgers;
    EXPECT(static_cast<std::size_t>(hg) < leds.size());
    if (static_cast<std::size_t>(hg) >= leds.size()) return;
    const auto& led = leds[static_cast<std::size_t>(hg)];
    std::printf("  bill0=%ld bill1=%ld wages_paid=%lld\n", bill0, bill1,
                static_cast<long long>(led.wages_paid));
    // Full pay at this treasury: the booked wage bill must cover the
    // standing sum including the panel-set wage.
    EXPECT(led.wages_paid >= bill1);
}
