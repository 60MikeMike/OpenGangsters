// The lawyer's police PAYROLL the
// retail machine behind the Employ Police order:
//
//   0x75D3B0 enlist (thunk 0x406EB5; the order's phase 1 0x75FFF0): an
//            officer not yet on gang g's payroll (flag A, police +0x90 bit g
//            — 0x51B2C0) joins the LAWYER's +0xCC node list as {fee =
//            (resistance(g) >> 1) + 50, officer, half = 0}; his hostility
//            toward g halves (vt+0x6C(g, -(h >> 1))); flag A is set (0x51B320).
//            No money moves at enlistment.
//   0x75DA90 weekly retainer (thunk 0x40561E, from the GangCommand weekly
//            0x6CFB30 L1264 `if (+0x48C) +0x4FC += ...`): walks the list,
//            pays each fee in full while the treasury covers the running
//            total, then half (hostility +h/2, the half flag), then lets the
//            rest go (hostility +h, off the list, flag A cleared); an officer
//            whose hostility - fear exceeds 128 quits (off the list, +32
//            hostility, and every later officer's fear drops by 32 more —
//            his flag A STAYS set, a retail quirk). Returns the week's total,
//            which retail books into the wages lane +0x4FC ONLY — the
//            treasury +0x514 is never debited (the wage ladder 0x6D3D20 does
//            `+0x514 -= v3` itself; 0x75DA90 only reads it): officers cost
//            the gang levy base and AI budget, not cash. Ported as is,
//            flagged.
//   0x4F6750 FBI payroll crackdown (the FBI weekly's step 5): week A
//            counts the police persons on ANY gang's payroll; more than 100
//            arms fbi+0x16C; week B disarms it and, per gang, dismisses
//            count(+0xD8) * zeal / 512 random officers from the lawyer's list
//            (0x75D6E0 off the list, 0x574530 out of the city, vt+8 delete —
//            the recode world-removes them: alive = false).
//
// The officer side reads the person attitude pair +0x18 hostility[4] /
// +0x1C fear[4] (Entity::attitude_*; 0x5A4400 resistance = (h - f + 256) >>
// 1 as u8) — seeded from the scenario stream / the hire roll; the
// payroll is its only runtime writer. The sighting gate 0x7496F0 (Person_engaged
// ByRival) lets an officer act on a gang member only when suspicion(+0x7C) +
// h[g] >= f[g], +64 while the officer is on g's payroll; with the neutral
// bytes the off-payroll arm is inert (suspicion >= 0). An investigator on
// the perpetrator gang's payroll drops the crime event (0x7425E0 "Dropped a
// crime event. investigator on payroll").
//
// Reductions: the order's target is the one officer (0x75FFF0 also enlists
// every member of a tag-18 squad's +0x98 list — the recode keeps no squad
// member lists); the retainer's opening sort (0x764120 random-pivot
// quicksort with the 0x7610B0 resistance comparator, whose operands Hex-Rays
// folds) is not ported — the list stays in enlistment order; the officer's
// vt+0x5C notify after enlistment and the bark are not modeled.
// EMPLOY-POLICE-AREA (.3): the order with page 0x1A's block area
// finds its officer itself (0x75E0E0's ring search and the squad's consent
// 0x74A090; OrderSystem::execute_employ_police_area); the named-officer order
// above is the path of an order with no area.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/entity/entity.h"
#include "core/rng/rng.h"

namespace goc::core {

// 0x5A4400 (thunk 0x408D64): (hostility[g] - fear[g] + 256) >> 1 as u8.
int person_resistance(const Entity& p, int g);
// vt+0x6C addHostility (0x5A2B10: int16 delta, saturating 0..255) and
// 0x5A42E0 setFear (saturating store).
void person_add_hostility(Entity& p, int g, int delta);
void person_set_fear(Entity& p, int g, int value);
// 0x5A2BB0: fear[g] += the int16 delta, clamped 0..255 (consumers).
void person_add_fear(Entity& p, int g, int delta);

// Police +0x90 flag A accessors (0x51B2C0 get / 0x51B320 set / 0x51B390 clear).
inline bool on_payroll_of(const Entity& officer, int g) {
    return g >= 0 && g < 4 && (officer.payroll_flags & (1u << g)) != 0;
}

// 0x75D3B0: put `officer_index` on `lawyer`'s payroll for the lawyer's
// gang. Returns false (and changes nothing) when the officer already
// carries the gang's flag A or the inputs are invalid.
bool payroll_enlist(Entity& lawyer, std::size_t officer_index,
                    EntityStore& entities);

// 0x75DA90: the weekly retainer over `lawyer`'s list against `cash` (the
// treasury +0x514, read only). Returns the total retail books into +0x4FC.
std::int64_t payroll_weekly_retainer(Entity& lawyer, std::int64_t cash,
                                     EntityStore& entities);

// 0x7496F0's gang-member gate: true when `officer` lets `suspect` be.
bool police_sighting_ignores(const Entity& officer, const Entity& suspect);

}  // namespace goc::core
