// Sim observability (QA review 3): the core systems were a telemetry
// black box — kills/arrests/convictions/fires/racket flips were invisible on
// stdout, so live-sim QA needed screenshots or code forensics. This is the
// lightweight event channel: counters the World owns (surfaced to tests/UI)
// plus optional "[sim]" lines on stderr, mirrored into a file for headless
// soaks.
//
// Enabling (mirrors the GOC_SND_DEBUG convention in game/sound_events.cpp):
//   GOC_SIM_DEBUG=1            -> "[sim]" lines on stderr
//   GOC_SIM_LOG_FILE=path.log  -> lines appended to the file too (implies on)
// Counters accumulate regardless (they are cheap); only the printing is
// gated, so unit tests stay quiet by default.
#pragma once

#include <cstdint>
#include <vector>

namespace goc::core {

// One type-6 death-book entry (0x43AB60 EventLog_AddDeath — the
// paper's cat-6 list): the dead person's entity index1 and the retail
// cause char a3 (0 explosion / 1 fire — 0x524820 passes `kind != 1` — and
// 2 for every other death site: 0x5D2740 / 0x6D9C20 / 0x6F22D0 pass 2).
// The record's other fields (the 0x80 command flag, the name triple, the
// +0x3C/+0x3D cell) are resolved at the paper build from the corpse, which
// keeps its death cell and identity in the store.
struct DeathNote {
    std::uint32_t index1 = 0;
    std::uint8_t cause = 2;
};

// Event counters (lifetime since load + the current week's deltas; the
// weekly digest line consumes and resets the wk_* row).
struct SimTelemetry {
    // Lifetime totals.
    long long kills = 0;         // persons killed (shots, beatings, blasts)
    long long arrests = 0;       // custody landings (arrest escort banked)
    long long convictions = 0;   // guilty verdicts (justice weekly)
    long long fires = 0;         // cell violence events (bomb/molotov/torch)
    long long rackets_won = 0;   // extortion successes (racket stamped)
    long long defections = 0;    // underpaid members leaving (0x460300 §8)
    // This-week deltas (weekly digest row).
    int wk_kills = 0, wk_arrests = 0, wk_convictions = 0, wk_fires = 0,
        wk_rackets = 0, wk_defections = 0;
    // Muster-chain health: crew drafts at the muster + orders dropped
    // for crew shortfall (muster drop + meeting prune).
    int wk_drafts = 0, wk_crew_drops = 0;
    // SG4-02 remit-chain health: racket collections actually SERVED this
    // week (till transfers at the counter) + the dollars they moved, the
    // demand-refusals (till short of the demand), and the extort-success
    // initial shakedowns. The round-4 cold-seed filing was blind exactly
    // here — "15 racket: events, zero income" needed code forensics to
    // attribute; now the digest carries the serve/refuse/shakedown row.
    int wk_collect_serves = 0, wk_collect_refusals = 0;
    long long wk_collect_take = 0, wk_shakedown_take = 0;
    // Disposal settlements: panel Shut Down demolitions + Sell
    // Business settlements (+ the dollars the sales banked).
    long long shutdowns = 0, sales = 0;
    long long wk_sale_take = 0;

    // This week's type-6 death book in death order (0x43AB60
    // skips a person already booked). The paper build reads it; the weekly
    // reset clears it. GOCS v36 tail (a).
    std::vector<DeathNote> wk_death_book;
    void count_kill(std::uint32_t index1 = 0, std::uint8_t cause = 2) {
        ++kills;
        ++wk_kills;
        if (index1 == 0) return;
        for (const DeathNote& n : wk_death_book)
            if (n.index1 == index1) return;
        wk_death_book.push_back({index1, cause});
    }
    void count_arrest() { ++arrests; ++wk_arrests; }
    void count_convictions(int n) { convictions += n; wk_convictions += n; }
    void count_fire() { ++fires; ++wk_fires; }
    void count_racket() { ++rackets_won; ++wk_rackets; }
    void count_defection() { ++defections; ++wk_defections; }
    void count_collect_serve(long long take) {
        ++wk_collect_serves;
        wk_collect_take += take;
    }
    void count_collect_refusal() { ++wk_collect_refusals; }
    void count_shakedown(long long take) { wk_shakedown_take += take; }
    void count_shutdown() { ++shutdowns; }
    void count_sale(long long take) { ++sales; wk_sale_take += take; }
    void reset_week() {
        wk_kills = wk_arrests = wk_convictions = wk_fires = wk_rackets = 0;
        wk_defections = 0;
        wk_drafts = wk_crew_drops = 0;
        wk_collect_serves = wk_collect_refusals = 0;
        wk_collect_take = wk_shakedown_take = 0;
        wk_sale_take = 0;
        wk_death_book.clear();
    }
};

// True when the "[sim]" channel prints (GOC_SIM_DEBUG or GOC_SIM_LOG_FILE).
bool sim_log_enabled();
// printf-style event line: "[sim] <formatted>\n" to stderr (+ mirror file).
void sim_log(const char* fmt, ...);

}  // namespace goc::core
