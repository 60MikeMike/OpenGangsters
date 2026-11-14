#include "core/sim/news_digest.h"

#include <initializer_list>
#include <utility>

#include "core/entity/entity.h"
#include "core/sim/world.h"

namespace goc::core {

int NewsDigestFeed::dead_count(const World& w) {
    int dead = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && !e.alive) ++dead;
    return dead;
}

int NewsDigestFeed::dead_baseline(const World& w) {
    const int base = dead_count(w) - w.telemetry().wk_kills;
    return base > 0 ? base : 0;
}

std::vector<std::uint32_t> NewsDigestFeed::dead_ids(const World& w) {
    std::vector<std::uint32_t> ids;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && !e.alive) ids.push_back(e.id);
    return ids;
}

void NewsDigestFeed::rebase(const World& w) {
    digest_ = NewsDigest{};
    prev_dead_ = dead_baseline(w);
    // Load paths seed the PREVIOUS set with all current corpses (the
    // documented one-week face undercount).
    prev_dead_ids_ = dead_ids(w);
    // The gang mayor and the campaigners as they stand. Retail
    // keeps no snapshot a load could lose: its campaign stories are the
    // week's own press events (0x596640 walks event classes 15 and 17 into
    // 0x59AD30 / 0x59B270) and its result story reads the game state alone
    // (0x599780: the race phase byte city +9557 == 6, then the winning slot
    // of 0x4BCC50 against the incumbent's slot 1). Left at "no gang mayor,
    // nobody running", the first rollover after every load filed a new
    // mayor, read a race the sitting gang held as a win, and printed MOB
    // BOSS RUNS FOR OFFICE for a weeks-old entry.
    // What this cannot give back is a change made between the last rollover
    // and the save; GOCS v62 saves the words for that (restore_snapshot).
    const auto& pol = w.politics();
    prev_mayor_ = pol.mayor_gang;
    prev_race_ = pol.race_active;
    prev_camp_ = 0;
    for (std::size_t g = 0; g < 4; ++g)
        if (pol.campaigning[g])
            prev_camp_ |= static_cast<std::uint8_t>(1u << g);
    digest_.mayor_person = pol.mayor_person_index1;
    // A snapshot the loader restored stands against a second
    // rebase of the same world at the same instant (the app's session-UI
    // reset rebases after every load); any other rebase is a new timeline.
    if (restored_ && restored_key_ == instant_key(w))
        apply(restored_snap_);
    else
        restored_ = false;
}

// The world instant a restore belongs to: nothing has ticked and nothing has
// been rebuilt since while all four still read the same.
std::uint64_t NewsDigestFeed::instant_key(const World& w) {
    std::uint64_t h = 1469598103934665603ull;
    for (const std::uint64_t v :
         {static_cast<std::uint64_t>(w.sim_ticks()), static_cast<std::uint64_t>(w.week()),
          static_cast<std::uint64_t>(w.week_progress_ticks()),
          static_cast<std::uint64_t>(w.entities().all().size())}) {
        h ^= v;
        h *= 1099511628211ull;
    }
    return h;
}

void NewsDigestFeed::restore_snapshot(const World& w, const Snapshot& s) {
    apply(s);
    restored_ = true;
    restored_key_ = instant_key(w);
    restored_snap_ = s;
}

void NewsDigestFeed::rollover(const World& w) {
    // Deaths delta + the week's NEW dead (the set diff vs the previous
    // rollover's corpses) for the secondary photo grid.
    int dead_now = 0;
    std::vector<std::uint32_t> ids;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && !e.alive) {
            ++dead_now;
            ids.push_back(e.id);
        }
    digest_.deaths = prev_dead_ >= 0 ? dead_now - prev_dead_ : 0;
    digest_.dead_faces.clear();
    if (prev_dead_ >= 0)
        for (const std::uint32_t id : ids) {
            if (digest_.dead_faces.size() >= 8) break;
            bool old_corpse = false;
            for (const std::uint32_t p : prev_dead_ids_)
                if (p == id) { old_corpse = true; break; }
            if (!old_corpse) digest_.dead_faces.push_back(id);
        }
    prev_dead_ = dead_now;
    prev_dead_ids_ = std::move(ids);
    const int mayor_now = w.politics().mayor_gang;
    digest_.mayor_new = mayor_now >= 0 && mayor_now != prev_mayor_;
    // Election-news deltas (0x59B7B0 race begin / 0x59AD30 enters /
    // 0x59B270 bows out / 0x599780 result).
    {
        const auto& pol = w.politics();
        std::uint8_t camp_now = 0;
        for (std::size_t g = 0; g < 4; ++g)
            if (pol.campaigning[g])
                camp_now |= static_cast<std::uint8_t>(1u << g);
        digest_.race_begun = (!prev_race_ && pol.race_active)
                                 ? (pol.race_by_death ? 2 : 1)
                                 : 0;
        digest_.camp_in = static_cast<std::uint8_t>(camp_now & ~prev_camp_);
        const bool race_ended = prev_race_ && !pol.race_active;
        // Election day clears every flag — suppress the "bows out" story on
        // the result week.
        digest_.camp_out =
            race_ended ? 0
                       : static_cast<std::uint8_t>(prev_camp_ & ~camp_now);
        digest_.election_result = 0;
        digest_.result_person = 0;
        if (race_ended) {
            if (digest_.mayor_new)
                digest_.election_result = 1;   // gang wins
            else if (mayor_now >= 0)
                digest_.election_result = 2;   // re-elected
            else {
                digest_.election_result =
                    pol.mayor_person_index1 != 0 &&
                            pol.mayor_person_index1 == digest_.mayor_person
                        ? 2    // the incumbent official held
                        : 3;   // an official takes office
                digest_.result_person = pol.mayor_person_index1;
            }
        }
        prev_race_ = pol.race_active;
        prev_camp_ = camp_now;
        digest_.mayor_person = pol.mayor_person_index1;
    }
    prev_mayor_ = mayor_now;
    restored_ = false;   // The snapshot is this rollover's now
}

}  // namespace goc::core
