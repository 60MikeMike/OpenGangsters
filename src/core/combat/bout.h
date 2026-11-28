// Close combat, the goal-13 exchange. Pure
// ports of the move picker 0x465330 and the hit applier 0x465C20 with the
// opposed test 0x465150 they run, plus the event-frame gate 0x6AC6D0. The
// phase machine that drives them lives in OrderSystem (order_bout.cpp).
//
// The goal record: +5 type 13, +8 opponent, +12 phase, +13 move,
// +14 trigger / wait, +15 Cart row, +0x10 the one state word. Both functions
// take `record + 8`, so their "+5/+6/+7/+8" are +13/+14/+15/+0x10.
//
// The coup de grace does not kill: 0x465C20 has no death call, and the goal
// end only copies the outcome bits into p+0x64 bits 20-21.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/move/movement.h"
#include "core/rng/rng.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"

namespace goc::core {

// The state word at record+0x10. Bits: 0 front (facing difference 2..6),
// 1 sidestep request, 2 copied by notify 13 (no reader found), 3-7 facing,
// 8 missTurns, 9 hit, 10-13 stamina, 14-15 outcome (0 up, 1 knees, 2 down).
namespace bout_word {
inline constexpr std::uint32_t kFront = 1u, kSidestep = 2u, kBit2 = 4u;
inline constexpr std::uint32_t kFacingMask = 0xF8u;
inline constexpr std::uint32_t kMissTurns = 0x100u, kHit = 0x200u;
inline constexpr std::uint32_t kStaminaMask = 0x3C00u;   // starts full, 0x5DE3B0
inline constexpr std::uint32_t kOutcomeMask = 0xC000u;
inline int facing(std::uint32_t w) { return static_cast<int>((w >> 3) & 0x1Fu); }
inline int stamina(std::uint32_t w) { return static_cast<int>((w >> 10) & 0xFu); }
inline int outcome(std::uint32_t w) { return static_cast<int>((w >> 14) & 3u); }
inline std::uint32_t with_facing(std::uint32_t w, int f) {
    return (w & ~kFacingMask) | ((static_cast<std::uint32_t>(f) << 3) & kFacingMask);
}
inline std::uint32_t with_outcome(std::uint32_t w, int o) {
    return (w & ~kOutcomeMask) | (static_cast<std::uint32_t>(o & 3) << 14);
}
}  // namespace bout_word

// One fighter's goal-13 record. `self` is the owner's entity index, `opp1` the
// opponent's index + 1 (0 = none, phase 7 re-targets). The recode has no goal
// stack, so the walk goal 0x466240 pushes on top is `step_*`: while either is
// non-zero the fighter's top goal is NOT 13, which is what the opponent's
// mirror check in 0x5D2740 case 0xD reads.
struct BoutRecord {
    std::uint32_t self = 0;
    std::uint32_t opp1 = 0;
    std::uint8_t phase = 7;
    std::uint8_t move = 0;
    std::uint8_t trigger = 0;
    std::uint8_t cart_row = 0;
    std::uint32_t word = bout_word::kStaminaMask;
    std::int16_t step_x = 0, step_y = 0;   // px left of the walk on top
    std::uint16_t age = 0;                 // updates so far (the recode's cap)
    std::uint8_t prior_anim_set = 0;       // restored when the goal pops
    std::uint8_t flip = 0;                 // retail person +0x10 (0x5D7FA0's t8f)
    std::uint16_t cued = 0xFFFF;           // action<<8|frame of the last event cue
    bool top_is_13() const { return step_x == 0 && step_y == 0; }
};

// The Actions + PeopleSprites tables the two functions read. `shapes` is null
// in headless worlds with no bank, which falls back to kBoutFallbackFrames.
struct BoutTables {
    const data::CartTable* cart = nullptr;
    const data::HitDamageTables* hit = nullptr;
    const data::ActionsTable* actions = nullptr;
    const AnimBankShape* shapes = nullptr;
};

// Row 74 (animSet 0, action 16) ran 9 frames in the capture (t2284472..490);
// used only when no bank is loaded, so core tests do not need the asset.
inline constexpr int kBoutFallbackFrames = 9;
int bout_anim_frames(const BoutTables& t, int anim_row, int facing);

// 0x5D7FA0 for an 8-facing row: quantize the px delta, then the octant table.
void bout_face_point(Entity& e, BoutRecord& rec, int world_x, int world_y);

// 0x401613's normalisation: add px, sub stays 0..95, the cell carries.
void bout_add_px(Entity& e, int dx, int dy);

// 0x465150 with the row taken from the attacker's ANIM SET (0 fists 4, 1 -> 2,
// 2 -> 3, 3 -> 1, 4/5 -> 5, 9/10 -> 0, 0xB -> 6, others hit 0). Draws in order:
// defender class 0x155 (only outside 17/19/28/29/31), wobble 0x156, roll 0x157.
// `defender_command`: the defender is his gang's command object (class 30, which
// the @0x4651D4 table sends to the 0x155 arm; CLASS30-READERS).
bool bout_swing(const data::HitDamageTables& t, const Entity& attacker,
                const Entity& defender, IRng& rng, bool defender_command = false);

// 0x6AC6D0: is this frame of this action the event frame (+0xC5)?
bool bout_event_frame(int anim_set, int action, int frame);

// 0x465330. Mutates the attacker (facing, action, anim row) and both words; the
// early branch leaves a 5 px walk in rec.step_x / step_y. `opp_rec` is the opponent's top goal 13: the
// phase machine's mirror check guarantees it exists when a pick runs. Returns
// false on the early step-aside branch: phase stays 0 and no move was chosen.
bool bout_pick(const BoutTables& t, Entity& attacker, const Entity& opponent,
               BoutRecord& rec, BoutRecord& opp_rec, IRng& rng, bool opp_command = false);

// 0x465C20. `rec` is the defender's, `att_rec` the attacker's top goal 13 (null:
// the retail guard returns with no draw and no change). rec.move on entry is
// the attacker's move (notify 13 copied it); on exit it is the Cart result and
// rec.trigger the reaction anim's length.
void bout_apply(const BoutTables& t, Entity& defender, BoutRecord& rec,
                BoutRecord* att_rec, IRng& rng);

}  // namespace goc::core
