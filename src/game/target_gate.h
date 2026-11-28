// Knownness TARGET-STAGE gate (wave-9 menu item 2 — ledger2 row 11 + the
// features obs-1 join). The v0.13.80/84 adjudication: retail gates orders at
// the TARGET stage through KNOWN-LISTS (the rolodex model), never by
// covering verb faces — the confirm-736 record builder (0x5B8DC0) reads the
// SELECTED target getters (0x411F90 family), whose candidates come from what
// the issuing player knows; an invalid pick's surface is the deny BEEP
// (0x408C01) + the armed-state deny cursor via the page cursor virtual
// (+11828/+11724) — no separate refusal dialog exists. The
// recode's book map-pick staging is the equivalent stage: these predicates
// decide what STAGES (the "Target … OK to issue." line) vs what refuses
// (the established off-map deny — "No valid target there." + snd_invalid).
//
// Adjudications recorded here (the landing calls the plan asked for):
// - Cell-target verbs that OPERATE ON a business/building entity demand a
//   KNOWN (or player-run) building-family master — the known-list
//   model (the round-9 features Matrix 2 deviation: Buy Premises staged and
//   RAN on a mask-0 street cell; both the knownness arm and the implied
//   type arm land together).
// - Ground verbs (Go to / Explore / Recruit / Ambush / Set up) stay
//   ungated: retail Explore exists precisely to make unknown ground known,
//   Ambush is a positional stake-out, Recruit walks to a district, and Set
//   up targets LOTS (outside the types-1..11 reveal classes) or the gang's
//   OWN front (known by construction). Gating those would deadlock scouting.
// - The features obs-1 JOIN (person verbs staging bare unknown ground —
//   the row-11 spec text assumed visible-entity resolution, WHICH WAS NOT
//   TRUE): person verbs now require a RESOLVED person that is visible
//   (on-map) and identity-known — the person +0x84 bits 8-11
//   model. An unknown rival hood LOOKS like a civilian, and civilians
//   refuse staging (the 0x70C6F1 civilian gate); law tags 17-20 are always
//   valid (the uniform IS the identity). The deny extends to the
//   person-verb bare-cell arm — the model default the row named.
//
// Pure predicates only — app.cpp hosts the staging state machine (the
// pick loops, deny feedback, cursor flips); tests pin these tables.
#pragma once

#include <cstdint>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"

namespace goc::game {

// Target class a verb demands at the map-pick stage.
enum class StageTargetClass : std::uint8_t {
    Ground,          // any on-map cell stages (movement/scout family)
    KnownBuilding,   // a KNOWN (or player-run) building-family master
    Person,          // a resolved visible + identity-known person
};

// The verb -> target-class table (the book's 23 picker verbs + the legacy
// staging kinds the map-pick switch already carried: 0x03/0x1D/0x26/0x29).
inline StageTargetClass stage_target_class(core::OrderKind k) {
    switch (k) {
        // Person-target verbs (the picker person_target flags + F-key
        // armed kinds + the specialist/legacy pair).
        case core::OrderKind::Shoot:
        case core::OrderKind::BribePerson:
        case core::OrderKind::IntimidatePerson:
        case core::OrderKind::Kidnap:
        case core::OrderKind::AssaultPerson:
        case core::OrderKind::KillPerson:
        case core::OrderKind::TailPerson:
        case core::OrderKind::BribeOfficial:
            return StageTargetClass::Person;
        // Business/building-entity verbs: the known-list gate.
        case core::OrderKind::BuyPremises:
        case core::OrderKind::RunBusiness:
        case core::OrderKind::CollectProtection:
        case core::OrderKind::GuardLocation:
        case core::OrderKind::DeliverMoney:
        case core::OrderKind::ExportGoods:
        case core::OrderKind::ExtortBusiness:
        case core::OrderKind::Raid:
        case core::OrderKind::SmashUpBusiness:
        case core::OrderKind::TorchBusiness:
        case core::OrderKind::BombBusiness:
            return StageTargetClass::KnownBuilding;
        // Everything else stages on ground (Go to / Explore / Recruit /
        // Ambush / Set up — see the header adjudications). EMPLOY-POLICE-AREA
        // (X6.3): Employ Police 0x26 too - job card page 0x1A's 0x5B6DA0 sends
        // the cell pick, mode 3, with +12648 clear ("Select territory", not
        // "/ person"); its officer is the executor's ring search, not a pick.
        default:
            return StageTargetClass::Ground;
    }
}

// The cell arm: the master-resolved pick must be a building-family cell
// (types 1..11 — the reveal classes) the human KNOWS or RUNS. Civic
// know-alls (types 6/7/8 seed 0xF) pass by construction; the player's own
// rackets/runners/premises pass through the ours arm (the same union the
// popup's biz_known gate reads).
inline bool stage_cell_ok(const core::CityGrid& grid, int fc, int fr,
                          int human_gang) {
    if (human_gang < 0 || human_gang > 3) return false;
    const core::Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                                  static_cast<std::uint32_t>(fr));
    if (!c) return false;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const core::Cell* m = grid.at(c->master_col, c->master_row);
        if (m) c = m;
    }
    if (c->type < 1 || c->type > 11) return false;   // not a building entity
    if (c->known_to(human_gang)) return true;
    return c->racket_gang == human_gang || c->runner_gang == human_gang ||
           (c->premises && c->premises->owner_gang == human_gang);
}

// (wave-15) kind-aware stage gate: Buy Premises stages ONLY what its
// settlement can transfer — the shared contract predicate
// core::buy_target_class (city_grid.h; retail 0x4CC8F0's acceptance set) —
// plus the standing knownness arm. Retail refuses at STAGE (the candidate
// lists tint blue exactly the purchasable set; a pick outside them
// deny-beeps); it never books an unsettleable buy.
//
// Extort adjudication (the audit's open query): retail EXTORT is
// NOT knowledge-gated — the manual walkthrough is explicit: "the majority
// of the blocks on the map have changed to a blue color. This color
// denotes the blocks that are available for extortion, currently most of
// the city!" (archived;
// carries the same reading). Explore never fed the extort
// gate in EITHER model — W2/W3 passively reveal only the walker's own
// cell and rival HQs so the recode's known-list arm on
// Extort was the divergence that left the explore->extort loop dead: no
// human action could make a business extortable short of walking a man
// INTO it. Extort now stages on ANY business master (the exec's
// confrontation machine owns the outcome); streets/non-business picks
// keep the misclick deny. Bomb keeps knownness ("shows known
// businesses"); every other verb keeps the wave-9 known-building gate.
inline bool stage_cell_ok(const core::CityGrid& grid, int fc, int fr,
                          int human_gang, core::OrderKind kind) {
    if (kind == core::OrderKind::ExtortBusiness) {
        if (human_gang < 0 || human_gang > 3) return false;
        const core::Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                                      static_cast<std::uint32_t>(fr));
        if (!c) return false;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
            const core::Cell* m = grid.at(c->master_col, c->master_row);
            if (m) c = m;
        }
        return c->is_business();
    }
    if (!stage_cell_ok(grid, fc, fr, human_gang)) return false;
    if (kind != core::OrderKind::BuyPremises) return true;
    // Lot is the AI site path (0x6937D0). The player's card keeps its targets.
    const core::BuyTarget bt = core::buy_target_class(grid, fc, fr);
    return bt != core::BuyTarget::No && bt != core::BuyTarget::Lot;
}

// Intimidate's SITE target (the 0x4D1200 site branch — the order
// names a building cell and the 0x4DE030 roll runs against its occupier;
// the class-15 keeper arm: hostility -32 / fear +32 and the 0x526570 racket
// join). Retail's candidate test 0x4D8EA0 kind 0x13: a type 3/9 business
// master whose order-flag word holds none of 2 | 4 | 0x10 (danger / a
// resisted or rival-held shop / already intimidated). The keeper is the
// recode's Cell::occupied civilian occupier with no gang runner or premises
// owner (cell_occupier class 15). Not knowledge-gated (the area candidate
// test reads no known bit, the Extort adjudication above). Pure predicate:
// the map pick tries a person first and falls back to this site arm.
inline bool stage_intimidate_site_ok(const core::CityGrid& grid, int fc, int fr,
                                     int human_gang) {
    if (human_gang < 0 || human_gang > 3) return false;
    const core::Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                                  static_cast<std::uint32_t>(fr));
    if (!c) return false;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const core::Cell* m = grid.at(c->master_col, c->master_row);
        if (m) c = m;
    }
    if (c->type != 3 && c->type != 9) return false;
    if ((c->order_flags & (2u | 4u | 0x10u)) != 0) return false;
    if (c->runner_gang >= 0) return false;   // a stationed front, not a keeper
    if (c->premises && c->premises->ill_type <= 14) return false;
    return c->occupied != 0;
}

// U8 (the play-test report "arming Recruit / Explore lights nothing and the
// order cannot be issued"): the cells an armed order's map pick ACCEPTS, one
// set for both the blue overlay ("areas that are or possess valid
// targets for the order are highlighted in blue") and the area pick's
// eligibility mask (0x755FF0 toggles only cells whose eligibility bit is set;
// the bit plane is the page bitmap 0x5AB150 copies into panel+0x2E08, the
// {3,1,&panel+0x2E08} message of 0x5B1D70). Holds the reads.
//  - Explore 0x0C: 0x4D8EA0 kind 0xC - a cell of type 1..11 (the recode's
//    0x609CF0 door reduction keeps 1..10, as OrderSystem::area_candidate),
//    its building NOT known to the issuing gang (vt+144), flags & 2 clear.
//    (The executor's gate; the book lights the page plane instead, U8-INFER.)
//  - Recruit 0x0F: the card's class (U9.3's type strip 754-756) picks the
//    plane (RECRUIT-LIT.1). 0x5B10E0 / 0x5B1D70 pass the class's
//    page bitmap to 0x5AB150, which copies it into the eligibility plane; the
//    bitmaps are built from buildings by 0x5AB500 (a master-cell scan, the
//    bit at the master 0x411E80 and the footprint painted by the cell's
//    vt+0x70): hoods +12408 = type 3 of kind 57 gym / 91 pool hall / 124
//    docks, or the type-8 Employment Exchange (sub-kind 2, 0x6FD860) - the
//    manual's set ("all the pool halls and gyms in the city, along
//    with the Labour Exchange and the Docks"); accountants +12424 = type 3 of
//    kind 0 or 67; lawyers +12440 = type 3 of kind 70 or the type-8 sub-kind
//    1, the Courthouse (the same sites the AI's 0x6768D0 marks). The person
//    lists 0x5AB150 also takes only fill its row table for people standing on
//    lit cells (the accountant / lawyer lists are always empty: their arms of
//    0x5AB500 add nothing to the +0x564 list they copy); they light nothing.
//  - The KnownBuilding verbs: stage_cell_ok (unchanged).
//  - U8-INFER (.3): the book reads Adjust Protection
//    0x05, Patrol 0x0E, Ambush 0x17, Go To 0x00 and Explore 0x0C from their
//    0x5AB500 page planes (game/setup_cover.h ground_page_plane; the map
//    page's ground_pick_ok), not from this predicate. Set up has its own
//    site masks. The remaining Ground kinds open no map pick in retail
//    (0x5B3440: Meeting, Guard Position, Evade Tax and pages 27-30 have none)
//    and keep every on-map cell here.
// Person verbs keep their person overlay; Intimidate's area keeps stage_cell_ok
// as its mask (unchanged). Employ Police: every cell (0x75FFF0 / 0x760560).
inline bool pick_explore_cell_ok(const core::CityGrid& grid, int fc, int fr,
                                 int human_gang) {
    if (human_gang < 0 || human_gang > 3) return false;
    const core::Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                                  static_cast<std::uint32_t>(fr));
    if (!c || c->type < 1 || c->type > 10) return false;
    const core::Cell* m = c;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        m = grid.at(c->master_col, c->master_row);
        if (!m) return false;
    }
    return !m->known_to(human_gang) && (m->order_flags & 2u) == 0;
}

// `cls` is the card's recruit class: 29 hood (the default), 26 accountant, 27
// lawyer (0x5B10E0 L104-L170); any other value lights nothing.
inline bool pick_recruit_site_ok(const core::CityGrid& grid, int fc, int fr,
                                 int cls = 29) {
    if (cls != 26 && cls != 27 && cls != 29) return false;
    const core::Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                                  static_cast<std::uint32_t>(fr));
    if (!c) return false;
    if (c->type == 8) return cls == 26 ? false : c->civic_kind == (cls == 27 ? 1 : 2);
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const core::Cell* m = grid.at(c->master_col, c->master_row);
        if (!m) return false;
        c = m;
    }
    if (c->type != 3) return false;
    if (cls == 26) return c->biz_kind == 0 || c->biz_kind == 67;   // 0x5AE608-0x5AE6C7
    if (cls == 27) return c->biz_kind == 70;                       // the arm ending 0x5AE8B9
    return c->biz_kind == 91 || c->biz_kind == 57 || c->biz_kind == 124;
}

// U12: Set Up Business's site set is no longer decided here.
// U9's CHOICE (a Lot no other gang holds; an illegal type on a front the human
// runs) is replaced by retail's per-size site masks of the human's own held
// vacant cells (0x5AB500 -> 0x5AAE30): game/setup_cover.h, read through
// ui/book/setup_picker.h setup_site_ok.

// `recruit_class`: the Recruit card's class (read for Recruit only).
inline bool pick_cell_ok(const core::CityGrid& grid, int fc, int fr,
                         int human_gang, core::OrderKind kind, int recruit_class = 29) {
    if (fc < 0 || fr < 0 || fc >= static_cast<int>(grid.fine_width()) ||
        fr >= static_cast<int>(grid.fine_height()))
        return false;
    if (kind == core::OrderKind::Explore)
        return pick_explore_cell_ok(grid, fc, fr, human_gang);
    if (kind == core::OrderKind::Recruit)
        return pick_recruit_site_ok(grid, fc, fr, recruit_class);
    // Employ Police 0x26 (the lawyer's page 0x1A, a block area, 0x5B8DC0): its
    // executor 0x75FFF0 walks to a random pavement / road point of any set block
    // (ph0 0x760560 -> 0x606700) and enlists the order's +28 officer there
    // (ph1 0x75D3B0), so any block is a target.
    if (kind == core::OrderKind::EmployPolice) return true;
    if (stage_target_class(kind) == StageTargetClass::Ground) return true;
    return stage_cell_ok(grid, fc, fr, human_gang, kind);
}

// UX10-01(a) deny-reason split (wave-10 lane P): retail never had a
// refusal STRING at all (beep + deny cursor only — the header note), so
// the recode's deny line is a recode surface free to teach. The split
// distinguishes the two honest reasons a KnownBuilding pick refuses:
//   * the pick resolved to a building-family master the human simply
//     has not scouted (types 1..11, not known/ours) -> INTEL deny — the
//     teaching line ("send someone to look it over");
//   * anything else (bare ground / roads / alleys under a business
//     verb) -> the standing "No valid target there." misclick surface.
// Pure predicate: true when the deny is the INTEL arm. Callers only ask
// after stage_cell_ok refused, but the check is self-contained.
inline bool stage_deny_is_intel(const core::CityGrid& grid, int fc, int fr,
                                int human_gang) {
    if (human_gang < 0 || human_gang > 3) return false;
    const core::Cell* c = grid.at(static_cast<std::uint32_t>(fc),
                                  static_cast<std::uint32_t>(fr));
    if (!c) return false;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const core::Cell* m = grid.at(c->master_col, c->master_row);
        if (m) c = m;
    }
    if (c->type < 1 || c->type > 11) return false;   // nothing to scout
    if (c->known_to(human_gang)) return false;       // known: not an intel deny
    return !(c->racket_gang == human_gang || c->runner_gang == human_gang ||
             (c->premises && c->premises->owner_gang == human_gang));
}

// The person arm (the obs-1 adjudication): visible (on-map), never the
// issuing gang's own member (the book pick's standing exclusion), and
// either LAW (tags 17-20 — always identifiable) or a gang person whose
// identity the human knows. True neutrals and unknown rivals both refuse
// (the 0x70C6F1 civilian gate — an unscouted hood looks like a civilian).
// A witness the D.A. bribe marked for this gang passes it too (0x70C6D0 L22,
// 0x406B68), and so does a man who tipped the police off about this gang (S40:
// the +0x24 bit 20+g mark, 0x70C6D0 L26, 0x405213).
inline bool stage_person_ok(const core::Entity& t, int human_gang) {
    if (t.kind != core::EntityKind::Person || !t.on_map()) return false;
    if (t.gang == human_gang) return false;
    const bool law = t.raw_tag >= 17 && t.raw_tag <= 20;
    if (law) return true;
    if (human_gang >= 0 && t.case_witness_mark == human_gang + 1) return true;
    if (human_gang >= 0 && human_gang < 4 && ((t.tip_marks >> human_gang) & 1u) != 0)
        return true;
    return t.gang >= 0 && t.identity_known_to(human_gang);
}

// The F1-F3 armed-click variant (ArmedOrder_IssueOnTarget):
// same identity model, but retail's works-for-issuer allowance keeps the
// player's OWN staff targetable (the v0.13.59 port note) — the armed verbs
// walk the live selection instead of excluding the own gang.
inline bool armed_person_ok(const core::Entity& t, int human_gang) {
    if (t.kind != core::EntityKind::Person || !t.on_map()) return false;
    const bool law = t.raw_tag >= 17 && t.raw_tag <= 20;
    if (law || t.gang == human_gang) return true;
    return t.gang >= 0 && t.identity_known_to(human_gang);
}

}  // namespace goc::game
