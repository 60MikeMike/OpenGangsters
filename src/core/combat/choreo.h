// The combat goal choreography of the base
// person executor 0x5D2740 — the person-on-fire goal (type 9, setter
// 0x5DC080), the flee goal's geometry (type 5, setter 0x5DBF30; the
// OrderSystem drives the walk) and the miss-path bullet-impact puff
// (0x6201F0). Close combat never kills (§1.7, stands): there is no
// lethal coup de grace to port.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"

namespace goc::core {

class MovementSystem;
class CivilianDirector;

// ---- the person on fire (goal 9) --------------------------------------------
// The escape finder of 0x5DC080: 0x6064C0 (inside a class 1..11 building?)
// then 0x6071E0 (the door onto pavement, CivilianDirector::door_exit).
struct BurnEnv {
    const CityGrid* grid = nullptr;
    const MovementSystem* movement = nullptr;
    const CivilianDirector* civilians = nullptr;
};

// 0x5DC080 (vt+0x90 of every person class): a LIVE person catches fire.
// Life state 4 (Burning) is not alive (`p+0x24 & 0x38000000`), so `alive`
// drops at once and Entity::burning starts the run: inside a building the
// direction is the sign of (door point - pos) with sub = rng(0x2A4)%96 /
// rng(0x2A5)%96 — no door = instant death; on the street rng(0x1D7)%3-1 /
// rng(0x1D8)%3-1, forced non-zero; then the timer rng(0x2A6)%100. The
// German build's instant death (dword_902860 == 7, a localisation censor)
// is not ported. Returns false when the person was not alive.
bool set_on_fire(Entity& e, const BurnEnv& env, IRng& rng);

// 0x5D2740 case 9, one person update (heavy tick): timer >= 100 -> death;
// else timer += tickSpeed and step along (burn_dx, burn_dy); a crossing
// into a missing / built (type != 0) cell is death too. Death = burning
// cleared, action 13 (the body). Returns the number of deaths this pass.
// SQUAD-HEAD-FALL: each death is the person's vt+0x30 (@0x5D4D65 / @0x5D4DA8 /
// @0x5D4DB4); `died` (optional) receives their indices in store order, so the
// caller runs a head's team arm (OrderSystem::hand_over_team).
int tick_burning(std::vector<Entity>& all, const CityGrid* grid, int tick_scale,
                 std::vector<std::size_t>* died = nullptr);

// 0x5DB940, vt+0x30 of the person classes (the gang persons' 0x4633F0
// only zeroes +0xA4 first): Die from life state 0 or 4. The fall direction: the
// Walk goal's step (no draw), else rng(0x1CC/0x1CA)%3-1, rng(0x1CD/0x1CB)%3-1,
// then the octant rotated by rng(0x1CE)%3-1, then the road shape clamp
// (rng 0x1CF..0x1D6). vt+0x80 draws rng(0x296) and picks the row: rng(0x1C9)%8 ->
// 23 24 25 26 28 29 30 31 (animSet 12: 23, no draw). Reductions: the stimulus
// vt+0x88(5,2,21,0) has no person-side mailbox here (see witness.h); the row
// strides are 0 in the capture so there is no slide. Returns false when the
// state guard refuses him. `walk_dx/dy`: the Walk goal's step, both 0 = no Walk.
bool person_die_drift(Entity& e, const CityGrid* grid, int walk_dx, int walk_dy,
                      IRng& rng);

// One heavy tick of the fall: frame += tickSpeed; at the row's end the body.
// The fall rows are 10 frames (Actions rows 38..46, anim atlas).
inline constexpr int kFallFrames = 10;
// BURN-DEATH-KILL: `ended` (optional) receives the indices of the falls that
// end this pass, in store order - the fall's end (0x5D2740 case 4) is where retail books
// the death (Msg_Dead L1712-L1713, the death-book record L1715-L1716).
int tick_falling(std::vector<Entity>& all, int tick_scale,
                 std::vector<std::size_t>* ended = nullptr);

// The per-update stride of the burning run in sub-cell px (reduction: the
// retail step is tickSpeed x the Actions anim step table entry of the
// burning anim, which the recode does not load; 4 = the speed-class-4 run).
inline constexpr int kBurnStride = 4;

// ---- the bullet-impact puff (0x6201F0) -------------------------------------
// A miss (or a 0..2 wound) spawns one type-7 world object at the TARGET's
// cell: ctor 0x43E100 variant rng(0x2E6)%3, lifetime +0x0C = 32 ticks; sub
// = the target's sub +- rng(0x273/0x274)%48 - 24, clamped 0..95; on the
// city effect list +0x164. No sim effect (no stagger / slow).
struct ImpactPuff {
    std::uint16_t col = 0, row = 0;
    std::int8_t sub_x = 48, sub_y = 48;
    std::uint8_t variant = 0;   // 0..2
    std::int16_t life = 32;     // ticks left
};
ImpactPuff spawn_impact_puff(const Entity& target, IRng& rng);

// The flee goal's end test (0x5D2740 L2340): |Δ| > 960 sub-px (10 cells) on
// either axis from the threat.
bool flee_far_enough(const Entity& e, const Entity& threat);

}  // namespace goc::core
