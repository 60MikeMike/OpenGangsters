// The city's weekly top-6 most-wanted table (city+0x1E4,
// six Entity* slots, count city+0x2EE4; weekly step 39).
//
// The rebuild 0x5C4C20 (0x65FA00 @0x408A7B, between the power shares 0x6608E0
// and the stats row 0x43B370) zeroes the six slots and the count, then for
// each of the four gang commands city[127..130] submits to the ranker
// 0x5C52E0 (via 0x408201): the accountant +0x488, the lawyer +0x48C, the
// command himself, then every premises of his +0xFC bank with 0x5C5020 (its
// person bank +0x1A0 and every vehicle +0x1C0's occupants +0x114).
//
// The ranker 0x5C52E0 takes a person when its i16 +0x7C (suspicion) >= 10 and
// +0x84 bit 7 (arrested) is clear: a sorted insert, highest first, before the
// first slot that is STRICTLY lower (equals keep their submission order);
// when all six are full the newcomer must beat slot 5 strictly, and the
// shifted-out last slot falls off.
//
// The tick purge 0x6635D0 compacts out every slot whose +0x24 bits 27-29
// (the destroyed state) are set; the recode filters dead persons at read
// time, which leaves the same survivors in the same order (nothing inserts
// between rebuilds). The table persists in the save (0x432780 reads count +
// ids; GOCS v50 here).
//
// Consumers: the Most Wanted report (book right page 8, the 0x6C7390 fill
// of 0x475DA0's six cards) and the tag-36 HQ-patrol rounds (unported).
// Recorded reduction: the recode keeps no premises person banks, so after
// the three named slots every other live person of that gang is submitted
// in entity-store order (retail walks the premises banks at the rollover,
// where the week-end return has parked the gang's people); jailed persons
// (Entity::jail_weeks > 0) sit in the police jail bank in retail and are
// not submitted.
#include "core/sim/top_six.h"

#include <cstddef>

namespace goc::core {

bool top_six_submit(TopSix& t, const std::vector<Entity>& people,
                    std::uint32_t index1) {
    if (index1 == 0 || index1 > people.size()) return false;
    const Entity& e = people[index1 - 1];
    const std::int16_t v = e.suspicion;
    if (v < 10 || e.arrested) return false;   // 0x5C52E0 gate
    const auto value = [&](std::uint32_t i1) {
        return people[i1 - 1].suspicion;
    };
    std::size_t at = 0;
    if (t.count == t.slot.size()) {
        if (value(t.slot[t.slot.size() - 1]) >= v) return false;
        while (at < t.slot.size() && value(t.slot[at]) >= v) ++at;
    } else {
        while (at < t.count && value(t.slot[at]) >= v) ++at;
        ++t.count;
    }
    for (std::size_t k = t.slot.size() - 1; k > at; --k) t.slot[k] = t.slot[k - 1];
    t.slot[at] = index1;
    return true;
}

TopSix top_six_rebuild(const std::vector<Entity>& people,
                       const std::array<GangSpecials, 4>& gangs) {
    TopSix t;
    for (std::size_t g = 0; g < gangs.size(); ++g) {
        const GangSpecials& s = gangs[g];
        if (!s.present) continue;
        const auto live = [&](std::uint32_t i1) {
            return i1 > 0 && i1 <= people.size() && people[i1 - 1].alive &&
                   people[i1 - 1].jail_weeks == 0;
        };
        // The three named slots first: +0x488, +0x48C, the command.
        for (const std::uint32_t i1 : {s.accountant1, s.lawyer1, s.command1})
            if (live(i1)) top_six_submit(t, people, i1);
        // The premises banks (the reduction above).
        for (std::size_t i = 0; i < people.size(); ++i) {
            const Entity& e = people[i];
            const auto i1 = static_cast<std::uint32_t>(i + 1);
            if (e.kind != EntityKind::Person || e.gang != static_cast<int>(g))
                continue;
            if (i1 == s.accountant1 || i1 == s.lawyer1 || i1 == s.command1)
                continue;
            if (live(i1)) top_six_submit(t, people, i1);
        }
    }
    return t;
}

std::vector<std::uint32_t> top_six_live(const TopSix& t,
                                        const std::vector<Entity>& people) {
    std::vector<std::uint32_t> out;
    for (std::size_t k = 0; k < t.count && k < t.slot.size(); ++k) {
        const std::uint32_t i1 = t.slot[k];
        if (i1 > 0 && i1 <= people.size() && people[i1 - 1].alive)
            out.push_back(i1);
    }
    return out;
}

}  // namespace goc::core
