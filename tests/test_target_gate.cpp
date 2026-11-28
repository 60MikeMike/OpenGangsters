// Knownness TARGET-STAGE gate pins (wave-9 menu item 2 — ledger2 row 11 +
// the features obs-1 join; game/target_gate.h): the verb -> target-class
// table, the known-building cell arm, and the person arms (book stage vs
// F-key armed) — the pure predicates app.cpp's staging/cursor machines run.
#include <cstdio>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "game/target_gate.h"
#include "test_framework.h"

using goc::core::Cell;
using goc::core::CellClass;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::StageTargetClass;

// --- the verb -> target-class table -----------------------------------------
GOC_TEST(target_gate_verb_class_table) {
    using goc::game::stage_target_class;
    // Person verbs: the picker person_target set + the legacy staging
    // kinds the map-pick switch carried (0x03/0x1D/0x26/0x29).
    const OrderKind person[] = {
        OrderKind::Shoot,          OrderKind::BribePerson,
        OrderKind::IntimidatePerson, OrderKind::Kidnap,
        OrderKind::AssaultPerson,  OrderKind::KillPerson,
        OrderKind::TailPerson,     OrderKind::BribeOfficial};
    for (OrderKind k : person)
        EXPECT(stage_target_class(k) == StageTargetClass::Person);
    // Business/building-entity verbs: the known-list gate.
    const OrderKind known[] = {
        OrderKind::BuyPremises,     OrderKind::RunBusiness,
        OrderKind::CollectProtection, OrderKind::GuardLocation,
        OrderKind::DeliverMoney,    OrderKind::ExportGoods,
        OrderKind::ExtortBusiness,  OrderKind::Raid,
        OrderKind::SmashUpBusiness, OrderKind::TorchBusiness,
        OrderKind::BombBusiness};
    for (OrderKind k : known)
        EXPECT(stage_target_class(k) == StageTargetClass::KnownBuilding);
    // Ground verbs stay ungated (Explore exists to make unknowns known;
    // Set up targets lots/own fronts; Ambush is a positional stake-out).
    const OrderKind ground[] = {OrderKind::GoTo,     OrderKind::Explore,
                                OrderKind::Recruit,  OrderKind::Ambush,
                                OrderKind::SetUpBusiness,
                                OrderKind::Patrol,
                                // X6 (main's approval): page 0x1A, mode 3.
                                OrderKind::EmployPolice};
    for (OrderKind k : ground)
        EXPECT(stage_target_class(k) == StageTargetClass::Ground);
}

// --- the cell arm: known-or-ours building masters only ----------------------
GOC_TEST(target_gate_cell_arm) {
    using goc::game::stage_cell_ok;
    // A 2x2-block synthetic grid, dense block-major (the from_generated
    // contract), all street by default.
    std::vector<Cell> cells;
    for (std::uint32_t br = 0; br < 2; ++br)
        for (std::uint32_t bc = 0; bc < 2; ++bc)
            for (std::uint32_t sr = 0; sr < 5; ++sr)
                for (std::uint32_t sc = 0; sc < 5; ++sc) {
                    Cell c;
                    c.type = 0;
                    c.cls = CellClass::Road;
                    c.fine_col = static_cast<std::uint16_t>(bc * 5 + sc);
                    c.fine_row = static_cast<std::uint16_t>(br * 5 + sr);
                    cells.push_back(c);
                }
    CityGrid grid = CityGrid::from_generated(2, 2, std::move(cells), {}, {});
    const auto at = [&](int fc, int fr) -> Cell& {
        return *grid.at_mutable(static_cast<std::uint32_t>(fc),
                                static_cast<std::uint32_t>(fr));
    };
    // A business master, unknown.
    Cell& biz = at(2, 2);
    biz.type = 3;
    biz.cls = CellClass::Business;
    // A street cell (type 0) and an alley (type 12).
    Cell& alley = at(4, 4);
    alley.type = 12;
    alley.known_mask = 0xF;   // even fully known: not a building entity
    // A civic know-all (type 8).
    Cell& civic = at(6, 6);
    civic.type = 8;
    civic.known_mask = 0xF;
    // A multi-tile secondary pointing at the business master.
    Cell& sec = at(3, 2);
    sec.type = 3;
    sec.cls = CellClass::BusinessB;
    sec.master_col = 2;
    sec.master_row = 2;

    // Unknown business: refuses. Street/alley: never stage (type arm).
    EXPECT(!stage_cell_ok(grid, 2, 2, 0));
    EXPECT(!stage_cell_ok(grid, 0, 0, 0));
    EXPECT(!stage_cell_ok(grid, 4, 4, 0));
    // Civic know-all: stages (seeded 0xF).
    EXPECT(stage_cell_ok(grid, 6, 6, 0));
    // Known to the human: stages — and the secondary resolves the master.
    biz.known_mask = 0x1;
    EXPECT(stage_cell_ok(grid, 2, 2, 0));
    EXPECT(stage_cell_ok(grid, 3, 2, 0));
    EXPECT(!stage_cell_ok(grid, 2, 2, 1));   // rival gang: still unknown
    // Ours-without-the-bit (racket/runner/premises union): stages.
    biz.known_mask = 0;
    biz.racket_gang = 0;
    EXPECT(stage_cell_ok(grid, 2, 2, 0));
    biz.racket_gang = -1;
    biz.runner_gang = 0;
    EXPECT(stage_cell_ok(grid, 2, 2, 0));
    biz.runner_gang = -1;
    goc::core::CellPremises pr;
    pr.owner_gang = 0;
    biz.premises = pr;
    EXPECT(stage_cell_ok(grid, 2, 2, 0));
    // No human gang resolved: nothing stages.
    EXPECT(!stage_cell_ok(grid, 6, 6, -1));
}

// --- UX10-01(a): the deny-reason split (intel vs misclick) -------------------
// stage_deny_is_intel discriminates the KnownBuilding deny: TRUE only when
// the pick resolved to a building-family master the human hasn't scouted
// (the teaching line's arm); bare ground / alleys / known / ours all read
// FALSE (the standing "No valid target there." misclick surface).
GOC_TEST(target_gate_intel_deny_split) {
    using goc::game::stage_deny_is_intel;
    std::vector<Cell> cells;
    for (std::uint32_t br = 0; br < 2; ++br)
        for (std::uint32_t bc = 0; bc < 2; ++bc)
            for (std::uint32_t sr = 0; sr < 5; ++sr)
                for (std::uint32_t sc = 0; sc < 5; ++sc) {
                    Cell c;
                    c.type = 0;
                    c.cls = CellClass::Road;
                    c.fine_col = static_cast<std::uint16_t>(bc * 5 + sc);
                    c.fine_row = static_cast<std::uint16_t>(br * 5 + sr);
                    cells.push_back(c);
                }
    CityGrid grid = CityGrid::from_generated(2, 2, std::move(cells), {}, {});
    const auto at = [&](int fc, int fr) -> Cell& {
        return *grid.at_mutable(static_cast<std::uint32_t>(fc),
                                static_cast<std::uint32_t>(fr));
    };
    Cell& biz = at(2, 2);
    biz.type = 3;
    biz.cls = CellClass::Business;
    Cell& sec = at(3, 2);
    sec.type = 3;
    sec.cls = CellClass::BusinessB;
    sec.master_col = 2;
    sec.master_row = 2;
    Cell& alley = at(4, 4);
    alley.type = 12;

    // Unknown business master: the INTEL deny — secondary resolves too.
    EXPECT(stage_deny_is_intel(grid, 2, 2, 0));
    EXPECT(stage_deny_is_intel(grid, 3, 2, 0));
    // Bare street / alley: nothing to scout — the misclick surface.
    EXPECT(!stage_deny_is_intel(grid, 0, 0, 0));
    EXPECT(!stage_deny_is_intel(grid, 4, 4, 0));
    // Known to the human: stages anyway — never an intel deny.
    biz.known_mask = 0x1;
    EXPECT(!stage_deny_is_intel(grid, 2, 2, 0));
    // ... while a rival still reads intel-denied on the same cell.
    EXPECT(stage_deny_is_intel(grid, 2, 2, 1));
    // Ours-without-the-bit (racket/runner/premises union): not intel.
    biz.known_mask = 0;
    biz.racket_gang = 0;
    EXPECT(!stage_deny_is_intel(grid, 2, 2, 0));
    biz.racket_gang = -1;
    goc::core::CellPremises pr;
    pr.owner_gang = 0;
    biz.premises = pr;
    EXPECT(!stage_deny_is_intel(grid, 2, 2, 0));
    // No human gang resolved: never the intel arm.
    biz.premises.reset();
    EXPECT(!stage_deny_is_intel(grid, 2, 2, -1));
}

// --- (wave-15): the Buy Premises settlement contract --------------------
// core::buy_target_class IS the settle's acceptance set (0x4CC8F0: open
// business masters / type-6 warehouses / type-7 soup kitchens / closed
// 1..11 shells, never a gang-run cell), and the kind-aware stage gate must
// agree exactly: staging-accepts => the contract settles. Residential and
// civic cells that the generic known-building gate stages for Extort/Bomb
// must REFUSE for Buy — the exact silent-settle trap the audit caught.
GOC_TEST(target_gate_buy_settlement_contract) {
    using goc::core::BuyTarget;
    using goc::core::buy_target_class;
    using goc::game::stage_cell_ok;
    std::vector<Cell> cells;
    for (std::uint32_t br = 0; br < 3; ++br)
        for (std::uint32_t bc = 0; bc < 3; ++bc)
            for (std::uint32_t sr = 0; sr < 5; ++sr)
                for (std::uint32_t sc = 0; sc < 5; ++sc) {
                    Cell c;
                    c.type = 0;
                    c.cls = CellClass::Road;
                    c.fine_col = static_cast<std::uint16_t>(bc * 5 + sc);
                    c.fine_row = static_cast<std::uint16_t>(br * 5 + sr);
                    cells.push_back(c);
                }
    CityGrid grid = CityGrid::from_generated(3, 3, std::move(cells), {}, {});
    const auto at = [&](int fc, int fr) -> Cell& {
        return *grid.at_mutable(static_cast<std::uint32_t>(fc),
                                static_cast<std::uint32_t>(fr));
    };
    // The purchasable set.
    Cell& biz = at(1, 1);
    biz.type = 3;
    biz.cls = CellClass::Business;
    biz.known_mask = 0x1;
    Cell& wh = at(3, 1);
    wh.type = 6;
    wh.known_mask = 0x1;
    Cell& kitchen = at(6, 1);         // single-cell type 7 = soup kitchen
    kitchen.type = 7;
    kitchen.known_mask = 0x1;
    Cell& shut = at(8, 1);            // vacant business (vt+0xDC, 0x4CC8F0 L78)
    shut.type = 3;
    shut.cls = CellClass::Business;
    shut.vacant = true;
    shut.known_mask = 0x1;
    EXPECT(buy_target_class(grid, 1, 1) == BuyTarget::Business);
    EXPECT(buy_target_class(grid, 3, 1) == BuyTarget::Warehouse);
    EXPECT(buy_target_class(grid, 6, 1) == BuyTarget::Kitchen);
    EXPECT(buy_target_class(grid, 8, 1) == BuyTarget::ClosedShell);
    EXPECT(stage_cell_ok(grid, 1, 1, 0, OrderKind::BuyPremises));
    EXPECT(stage_cell_ok(grid, 3, 1, 0, OrderKind::BuyPremises));
    EXPECT(stage_cell_ok(grid, 6, 1, 0, OrderKind::BuyPremises));
    EXPECT(stage_cell_ok(grid, 8, 1, 0, OrderKind::BuyPremises));
    // The refusing set: residential (type 1) and civic (type 8) stage for
    // the GENERIC building verbs but never for Buy (the audit's normal
    // branch: staged at 68,98, then silently unsettleable).
    Cell& res = at(1, 6);
    res.type = 1;
    res.cls = CellClass::Building;
    res.known_mask = 0x1;
    Cell& civic = at(3, 6);
    civic.type = 8;
    civic.known_mask = 0x1;
    EXPECT(buy_target_class(grid, 1, 6) == BuyTarget::Lot);   // The AI's centre lots
    EXPECT(buy_target_class(grid, 3, 6) == BuyTarget::No);
    EXPECT(stage_cell_ok(grid, 1, 6, 0));   // generic gate: stages
    EXPECT(stage_cell_ok(grid, 1, 6, 0, OrderKind::Raid));
    EXPECT(!stage_cell_ok(grid, 1, 6, 0, OrderKind::BuyPremises));
    EXPECT(!stage_cell_ok(grid, 3, 6, 0, OrderKind::BuyPremises));
    // A church/orphanage COMPOUND (multi-cell type 7): unpurchasable —
    // the 0x55EBD0 classifier gate (footprint secondary present).
    Cell& church = at(6, 6);
    church.type = 7;
    church.known_mask = 0x1;
    Cell& wing = at(7, 6);
    wing.type = 7;
    wing.master_col = 6;
    wing.master_row = 6;
    EXPECT(buy_target_class(grid, 6, 6) == BuyTarget::No);
    EXPECT(!stage_cell_ok(grid, 6, 6, 0, OrderKind::BuyPremises));
    // A gang-run business (vt+0x68 != 15): refuses stage AND settle.
    biz.runner_gang = 1;
    EXPECT(buy_target_class(grid, 1, 1) == BuyTarget::No);
    EXPECT(!stage_cell_ok(grid, 1, 1, 0, OrderKind::BuyPremises));
    biz.runner_gang = -1;
    // Knownness still gates the stage (the settle contract is knownness-
    // free; the stage adds the rolodex arm): an UNKNOWN kitchen refuses
    // to stage while its contract class stays Kitchen.
    kitchen.known_mask = 0;
    EXPECT(buy_target_class(grid, 6, 1) == BuyTarget::Kitchen);
    EXPECT(!stage_cell_ok(grid, 6, 1, 0, OrderKind::BuyPremises));
    // The secondary cell of a purchasable master resolves to the master.
    Cell& bsec = at(2, 1);
    bsec.type = 3;
    bsec.cls = CellClass::BusinessB;
    bsec.master_col = 1;
    bsec.master_row = 1;
    EXPECT(buy_target_class(grid, 2, 1) == BuyTarget::Business);
    EXPECT(stage_cell_ok(grid, 2, 1, 0, OrderKind::BuyPremises));
}

// --- wave-15 extort adjudication: "most of the city" ----------------
// Retail extort is NOT knowledge-gated — the manual walkthrough tints the
// majority of the map blue while Extort is armed. The kind-aware gate
// stages extort on ANY business master (known or not); non-business picks
// keep the misclick deny; Bomb keeps the knownness arm.
GOC_TEST(target_gate_extort_needs_no_knownness) {
    using goc::game::stage_cell_ok;
    std::vector<Cell> cells;
    for (std::uint32_t br = 0; br < 2; ++br)
        for (std::uint32_t bc = 0; bc < 2; ++bc)
            for (std::uint32_t sr = 0; sr < 5; ++sr)
                for (std::uint32_t sc = 0; sc < 5; ++sc) {
                    Cell c;
                    c.type = 0;
                    c.cls = CellClass::Road;
                    c.fine_col = static_cast<std::uint16_t>(bc * 5 + sc);
                    c.fine_row = static_cast<std::uint16_t>(br * 5 + sr);
                    cells.push_back(c);
                }
    CityGrid grid = CityGrid::from_generated(2, 2, std::move(cells), {}, {});
    Cell& biz = *grid.at_mutable(2, 2);
    biz.type = 3;
    biz.cls = CellClass::Business;
    biz.known_mask = 0;                       // UNSCOUTED
    Cell& sec = *grid.at_mutable(3, 2);
    sec.type = 3;
    sec.cls = CellClass::BusinessB;
    sec.master_col = 2;
    sec.master_row = 2;
    // Unknown business: extort stages (most-of-the-city model); the
    // knowledge-gated verbs still refuse the same cell.
    EXPECT(stage_cell_ok(grid, 2, 2, 0, OrderKind::ExtortBusiness));
    EXPECT(stage_cell_ok(grid, 3, 2, 0, OrderKind::ExtortBusiness));
    EXPECT(!stage_cell_ok(grid, 2, 2, 0, OrderKind::BombBusiness));
    EXPECT(!stage_cell_ok(grid, 2, 2, 0, OrderKind::Raid));
    // Streets/alleys still misclick-deny under extort.
    EXPECT(!stage_cell_ok(grid, 0, 0, 0, OrderKind::ExtortBusiness));
    // Residential (type 1, even KNOWN) is not extortable — no business.
    Cell& res = *grid.at_mutable(6, 6);
    res.type = 1;
    res.cls = CellClass::Building;
    res.known_mask = 0xF;
    EXPECT(!stage_cell_ok(grid, 6, 6, 0, OrderKind::ExtortBusiness));
    // No human gang resolved: nothing stages.
    EXPECT(!stage_cell_ok(grid, 2, 2, -1, OrderKind::ExtortBusiness));
}

// --- the person arms: stage (book) vs armed -------------------------
GOC_TEST(target_gate_person_arms) {
    using goc::game::armed_person_ok;
    using goc::game::stage_person_ok;
    const int human = 0;
    Entity t;
    t.kind = EntityKind::Person;
    t.raw_tag = 29;
    t.alive = true;

    // A rival hood, identity UNKNOWN: looks like a civilian — refuses both.
    t.gang = 1;
    t.identity_known_mask = 0;
    EXPECT(!stage_person_ok(t, human));
    EXPECT(!armed_person_ok(t, human));
    // Identity known to the human: valid target on both arms.
    t.identity_known_mask = 0x1;
    EXPECT(stage_person_ok(t, human));
    EXPECT(armed_person_ok(t, human));
    // ... but not visible (aboard/custody/dead): refuses.
    t.aboard = true;
    EXPECT(!stage_person_ok(t, human));
    EXPECT(!armed_person_ok(t, human));
    t.aboard = false;
    t.custody = true;
    EXPECT(!stage_person_ok(t, human));
    t.custody = false;
    t.alive = false;
    EXPECT(!stage_person_ok(t, human));
    t.alive = true;
    // A true neutral (civilian): the 0x70C6F1 gate refuses both.
    t.gang = -1;
    t.identity_known_mask = 0;
    EXPECT(!stage_person_ok(t, human));
    EXPECT(!armed_person_ok(t, human));
    // Law (tags 17-20): the uniform IS the identity — valid on both.
    t.raw_tag = 17;
    EXPECT(stage_person_ok(t, human));
    EXPECT(armed_person_ok(t, human));
    t.raw_tag = 20;
    EXPECT(stage_person_ok(t, human));
    t.raw_tag = 29;
    // The human's own member: excluded from BOOK picks (the standing
    // exclusion), but the armed verbs keep the works-for-issuer allowance.
    t.gang = 0;
    EXPECT(!stage_person_ok(t, human));
    EXPECT(armed_person_ok(t, human));
    // Own-gang knowledge is implied — no bit needed (identity_known_to).
    EXPECT(t.identity_known_to(0));
    EXPECT(!t.identity_known_to(1));
}
