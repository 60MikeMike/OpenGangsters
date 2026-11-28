// CLASS30-READERS: retail's person class byte (+0xA, this[10]) as the recode
// reads it. Retail's classes: 28 the 0x160 head record, 29 the 0xCC hood,
// 30 the gang's 0x844 command object (the boss: vtable off_781428, the class
// written @0x6CB196 by 0x6CBE10), 31 the 0x284 lieutenant record (vtable
// off_77E848). The recode spawns the boss with raw_tag 31 (the sections 6-9
// kind-30 record, world.cpp spawn_member(d.boss, 31, g); a successor is retagged
// 31 by the succession), so raw_tag alone cannot tell him from the section-15
// raw-31 lieutenant teams. The gang's command index (World::gang_boss_index1_,
// handed to the order system as OrderWorldContext::gang_command) names him; every
// retail switch on the class byte that lists 28 / 29 / 31 but not 30 sends him to
// its default arm, which the readers port through these helpers.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "core/entity/entity.h"

namespace goc::core {

inline constexpr std::uint8_t kClassCommand = 30;

using GangCommands = std::array<std::uint32_t, 4>;

// True when `e` (entity index + 1 = `index1`) is his gang's command object.
inline bool is_gang_command(const Entity& e, std::uint32_t index1, const GangCommands* cmd) {
    if (e.raw_tag == kClassCommand) return true;
    if (!cmd || index1 == 0 || e.gang < 0 || e.gang > 3) return false;
    return (*cmd)[static_cast<std::size_t>(e.gang)] == index1;
}

// Retail's class byte: 30 for the command; 31 for a lieutenant record the recode
// ranks raw_tag 28 (the sections 6-9 lieutenant lists and the section-15 tag-31
// teams, whose class byte stays on type_index: the convention, as in
// 0x460A20's quote and the succession's lieutenant test); the raw tag otherwise.
inline int person_class(const Entity& e, std::uint32_t index1, const GangCommands* cmd) {
    if (is_gang_command(e, index1, cmd)) return kClassCommand;
    if (e.raw_tag == 28 && e.type_index == 31) return 31;
    return e.raw_tag;
}

// Entity index + 1 of `e` when it lives in `all`, else 0 (a reader that is handed
// the entity alone).
inline std::uint32_t index1_in(const Entity& e, const std::vector<Entity>& all) {
    const Entity* p = &e;
    if (all.empty() || std::less<const Entity*>{}(p, all.data()) ||
        !std::less<const Entity*>{}(p, all.data() + all.size()))
        return 0;
    return static_cast<std::uint32_t>(p - all.data()) + 1;
}

// The 28 / 29 / 31 arm most class switches share (the command is not in it).
inline bool field_class(int cls) { return cls == 28 || cls == 29 || cls == 31; }

}  // namespace goc::core
