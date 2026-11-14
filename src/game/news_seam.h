// Newspaper deaths-delta seam (wave-13 F1).
//
// The paper's deaths story is an app-side corpse-count delta between weekly
// rollovers (clip.news_prev_dead). Every load path used to rebase the
// baseline to the -1 sentinel, so the FIRST rollover after any load reported
// zero deaths — the paper led BUSINESS BOOMS over a bloody week and the toll
// silently dropped from the record.
//
// The truthful baseline is reconstructible from serialized state alone:
// corpses persist in the entity store (nothing erases dead persons), every
// mid-week death runs through SimTelemetry::count_kill (order-executor kills,
// fire/blast deaths), and the rollover-pass removals (prisoner outcomes W4,
// conviction removals) land BEFORE the weekly telemetry reset — so between
// rollovers `wk_kills` IS the corpse delta since the last rollover, and
//
//   corpse count at the loaded timeline's last rollover
//     = (dead persons now) - telemetry().wk_kills.
//
// wk_kills is serialized since GOCS v13; pre-v13 fixtures load it as 0 and
// degrade to "count deaths from the load onward" (still truthful forward).
// The same helper seeds fresh sessions: the baseline is the authored corpse
// count (wk_kills = 0 on a fresh world), so deaths during week 0 reach the
// week-1 paper instead of being swallowed by the sentinel.
//
// Pure helpers so the seam is unit-testable (tests/test_newsseam.cpp)
// without the app shell — the menu_flow.h pattern.
#pragma once

#include "core/entity/entity.h"
#include "core/sim/news_digest.h"
#include "core/sim/world.h"

namespace goc::game {

// The seam's helpers live with the sim-side digest that consumes
// them (core/sim/news_digest.h); these keep the game-side names.

// Dead persons currently in the store (the rollover snapshot's count).
inline int news_dead_count(const core::World& w) {
    return core::NewsDigestFeed::dead_count(w);
}

// The deaths-delta baseline for a just-loaded (or just-built) world: the
// corpse count as it stood at the timeline's last completed rollover.
inline int news_dead_baseline(const core::World& w) {
    return core::NewsDigestFeed::dead_baseline(w);
}

// W19-4: the corpse-ID set for the secondary-photo diff (the id analog of
// news_dead_count). Load paths seed the PREVIOUS set with all current
// corpses — the pre-load week's kill identities are not reconstructible,
// so a load's first paper shows the toll count without their photos
// (documented one-week face undercount; the count baseline stays exact).
inline std::vector<std::uint32_t> news_dead_ids(const core::World& w) {
    return core::NewsDigestFeed::dead_ids(w);
}

// Does the sim's milestone lead (World::news_lead() —
// the four gang+1260 generators' headline +15336 / sub-line +15340 / photo
// subject +15308) fill the front page's lead slot? Retail 0x596640 runs its
// generators in program order, each only into an EMPTY slot: the election
// result 0x599780 first (@0x596698), then the event-book stories BROKE!
// 0x59D0B0 / 0x59CE50 / LOCAL WARLORD DEAD! 0x59A510 / LUCKY'S IN TOWN!
// 0x59BAF0 (@0x5966E0..0x5967F3, not ported), then the four milestone
// ladders (@0x5967FB..0x596815), the campaign / race stories (0x59AD30 /
// 0x59B270 / 0x59B7B0, @0x59691B..0x596A5A), MAYOR SLAMS THE MOB 0x599520
// (@0x596BC7), VICTIMS OF HATE! 0x59D310 (@0x596FB0) and the era fallback
// 0x59D4A0 (@0x597E65). Of the retail generators ported app-side, only the
// election result outranks the milestones (`election_result` = the app's
// 0x599780 result channel, 0 = none). The race / slam stories follow
// them and the sim's late lead (World::news_late_lead()) closes the ladder
// (game/ui/newspaper.cpp front_page_lead); the recode's old non-retail
// deaths / economy leads are gone.
inline bool sim_lead_takes_front_page(const core::World::NewsLead& lead,
                                      int election_result) {
    return !lead.empty() && election_result == 0;
}

// "A new mayor" (type 10, app-originated): files ONCE, on the rollover
// frame whose digest saw the gang mayor change. digest().mayor_new holds
// for the whole week after that rollover, and the reader no
// longer drops a same-week same-title repeat (retail dedupes only inside
// the 0x481C20 insert, types 0/2/7), so a per-frame test re-filed it every
// frame - each with the telegram cue, the toast and the 0x74E470 speed-1
// slam (finding).
inline bool new_mayor_telegram_due(bool rolled_over, bool mayor_new,
                                   int mayor_gang) {
    return rolled_over && mayor_new && mayor_gang >= 0;
}

}  // namespace goc::game
