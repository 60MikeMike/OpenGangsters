// The tag-36 HQ-patrol spies (class vtable 0x780D28, ctor
// 0x630B30 on the civilian base 0x5D1D20; the city+0x144 list) and their
// keeper 0x6633F0.
//
// The walker is the class update vt+0x4C 0x630F30 (063/00630F30.txt), run
// only while no higher goal runs (0x4033EB): order phase 0 steps the
// waypoint index +0x90 (0..3, wrapping) over the four 6-byte waypoints
// +0x76.. until one is set (col != 0xFFFF), at most 4 tries; four empty
// tries fall back to the home cell +0x3E/+0x3F, and a 4th try (v4 == 4,
// whether or not it found a waypoint) re-rolls the destination through
// 0x606840 (the civilian errand pick). The 0x6071E0 door scan on the
// destination gates the walk (0x568870), phase 1; on the walk's end the
// spy stands 32 ticks (0x40124E(0, 32)) and returns to phase 0.
//
// The waypoints are the four gangs' HQ fronts (0x631190: gang +0x2D0/+0x2D2
// -> the cell's +0x56 front pos6), permuted by row rand(0x1C2) & 0x1F of a
// 32 x 4 table; a destroyed gang or one without an HQ clears its slot.
// 0x631190 runs from the slot setter vt+0xFC 0x630C50 and from the weekly
// vt+0x50 0x631130 (the 0x660B70 bank walk), which then chains the civ16
// weekly 0x5D1EC0: the spy is put back at his home cell (sub 48/48),
// re-picked through 0x606FF0(9) when the 0x609CF0 site gate rejects it.
//
// The keeper 0x6633F0 (rollover 0x65FA00 L672; the generated-city
// bootstrap 0x654C50): with n spies (n != 3) on week 0 it spawns 3 - n at
// once; later weeks it sets the counter pair city[8488] := 3 - n,
// city[8487] := 0 when fewer are owed than missing, else steps city[8487]
// and on 2 / 4 / 8 spawns one (city[8488] - 1). The spawner 0x663480
// takes the first free slot 0..2, runs vt+0xFC(slot) (attitudes: every
// gang hostility 64, fear by slot {96,160,128,160} / {128,96,160,128} /
// {160,128,96,96}) and +0x99 = rand % 3 + 1.
//
// Recorded reductions: the spawned object is never placed by 0x663480
// (its start position is unread) - the recode stands it on its first set
// waypoint; the 0x5D1FB0 person-stream roll of the slot setter is not
// drawn; the phase-1 0x609CF0 re-walk (the entry leg) is not modelled
// (the walk ends at the door point, as the civilian director's does). The
// weekly home step (0x609CF0 gate, 0x606FF0(9) re-pick, SetPos) is the
// civilian director's weekly_home. The spies tick with the civilians
// (heavy phase), after them.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"

namespace goc::core {

class SpyPatrol {
public:
    // The cohort marker (Entity::source_section) of the spy persons: the
    // authored L2 records, appended at the store tail by finalize_load.
    static constexpr std::uint8_t kSpySource = 0xFA;

    struct Waypoint {
        std::uint16_t col = 0xFFFF, row = 0xFFFF;
        std::uint8_t sub_x = 0, sub_y = 0;
        bool set() const { return col != 0xFFFF; }
    };
    struct Spy {
        std::uint32_t entity_index = 0;
        std::uint8_t phase = 0;          // order +0x0C bits 10-14 (0 / 1 / 2)
        std::int32_t wait = 0;           // the 0x40124E(0, 32) stand
        std::uint16_t wp_index = 0;      // +0x90
        std::uint32_t slot = 0;          // +0x94
        std::uint8_t b98 = 0, b99 = 1, b9a = 0;
        std::array<Waypoint, 4> wp{};    // +0x76 / +0x7C / +0x82 / +0x88
    };

    // Registers a spy over an already-added entity (the authored cohort).
    void add(const Spy& s) { spies_.push_back(s); }
    void clear() { spies_.clear(); counter_ = 0; owed_ = 0; }
    const std::vector<Spy>& spies() const { return spies_; }
    std::vector<Spy>& spies_mutable() { return spies_; }
    // city[8487] / city[8488].
    std::int32_t counter() const { return counter_; }
    std::int32_t owed() const { return owed_; }
    void set_counters(std::int32_t counter, std::int32_t owed) {
        counter_ = counter;
        owed_ = owed;
    }

    // 0x631190: the HQ-front waypoints of `s` (one rand(0x1C2) draw).
    static void build_waypoints(Spy& s, const std::vector<GangDef>& gangs,
                                const CityGrid& grid, IRng& rng);
    // 0x630F30, one heavy update for every live spy.
    void tick(EntityStore& entities, MovementSystem& movement,
              const CivilianDirector& civ, const OrderSystem* orders,
              IRng& rng, int tick_scale);
    // 0x631130 + 0x5D1EC0 for every live spy (the 0x660B70 walk).
    void weekly(EntityStore& entities, MovementSystem& movement,
                const CivilianDirector& civ, const std::vector<GangDef>& gangs,
                const CityGrid& grid, IRng& rng);
    // 0x6633F0; returns the spies spawned. `week` = city[2405].
    int keeper(EntityStore& entities, const std::vector<GangDef>& gangs,
               const CityGrid& grid, IRng& rng, std::uint32_t week);
    // Live spies (the keeper's list count this[84]).
    int live_count(const EntityStore& entities) const;

private:
    // 0x663480 (+ 0x630C50): one new spy appended to the store.
    void spawn(EntityStore& entities, const std::vector<GangDef>& gangs,
               const CityGrid& grid, IRng& rng);
    std::vector<Spy> spies_;
    std::int32_t counter_ = 0;   // city[8487]
    std::int32_t owed_ = 0;      // city[8488]
};

}  // namespace goc::core
