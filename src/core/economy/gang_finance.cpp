#include "core/economy/gang_finance.h"

#include <algorithm>

#include "core/police/payroll.h"

namespace goc::core {
namespace {

inline void track(std::vector<long>* gang_net, std::size_t g, long long delta) {
    if (gang_net && g < gang_net->size())
        (*gang_net)[g] += static_cast<long>(delta);
}

// Gang membership test shared by the payroll/remit walks: scenario gang
// persons (tags 26..31) and runtime hires (source_section 0xFF).
inline bool is_gang_member(const Entity& e, std::size_t g) {
    if (e.kind != EntityKind::Person) return false;
    if (e.gang != static_cast<int>(g)) return false;
    return (e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF;
}

}  // namespace

// ---------------------------------------------------------------- works pass

void weekly_works_pass(CityGrid& grid, std::vector<GangDef>& gangs,
                       std::vector<long>* gang_net) {
    for (Cell& c : grid.cells_mutable()) works_tick_cell(c, gangs, gang_net);
}

void works_tick_cell(Cell& c, std::vector<GangDef>& gangs, std::vector<long>* gang_net) {
    if (c.works_weeks == 0) return;
    if (c.type == 6) return;     // warehouses run their own weekly slot
                                 // (0x52D330 — weekly_warehouse_pass)
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF)
        return;     // parts forward works state to their master
    GangDef* owner = (c.runner_gang >= 0 &&
                      static_cast<std::size_t>(c.runner_gang) < gangs.size())
                         ? &gangs[static_cast<std::size_t>(c.runner_gang)]
                         : nullptr;
    // First-week mark: flush the cell's goods stocks into the owning
    // gang's depot inbox (0x6272B0 @0x6273B2 — works return the stock).
    if (!c.works_marked && owner) {
        GangDepot& d = owner->depot;
        d.inbox[0] += c.biz_stock_liquor;
        d.inbox[1] += c.biz_stock_stolen;
        d.inbox[2] += c.biz_stock_cfeit;
        c.biz_stock_liquor = 0;
        c.biz_stock_stolen = 0;
        c.biz_stock_cfeit = 0;
    }
    c.works_marked = true;
    // Funded works drain pool/weeksLeft from the treasury into the
    // state-keyed ledger (state 4 new build -> +0x508, else repair
    // -> +0x504) — money flows OUT of the gang (17_lot_dev headline fix).
    if (c.works_funded && owner) {
        const std::uint32_t pay = c.works_pool / c.works_weeks;
        if (pay > 0) {
            owner->cash -= pay;
            track(gang_net, static_cast<std::size_t>(c.runner_gang),
                  -static_cast<long long>(pay));
            if (c.works_state == 4)
                owner->ledger.setup_paid += pay;
            else
                owner->ledger.protection_paid += pay;
            c.works_pool -= pay;
        }
    }
    if (--c.works_weeks == 0) {
        // FLAG-100: 0x6272B0's gang branch sets the operational bit at count 0
        // (`BYTE1(flags) |= 1`); the base weekly 0x527640 (a civilian occupier) does not.
        // A Lot / type-10 cell runs 0x527640 whatever its occupier (vt+0x18 of
        // vtables 0x77F710 / 0x7801B0).
        if (owner && c.type != 1 && c.type != 10)
            c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x100);
        // Completion (0x558EC0 reveal): state clears; the state-3
        // appearance re-roll (0x726670) follows in
        // FireSystem::weekly_post_works (fire_system.cpp).
        c.works_state = 0;
        c.works_funded = false;
        c.works_marked = false;
        c.works_pool = 0;
    }
}

// ----------------------------------------------------------- warehouse pass

// Warehouse_WeeklyUpdate 0x52D330 over the recode's type-6 cells (crate
// pool +0x6C = works_pool, count +0x35 = works_weeks — the original's
// shared slots). Gang-run only; the dead/convicted-occupier clear at the
// function head is handled by the runner liveness check here.
void weekly_warehouse_pass(CityGrid& grid, std::vector<GangDef>& gangs,
                           EntityStore& entities, const Economy* economy,
                           std::vector<long>* gang_net) {
    for (Cell& c : grid.cells_mutable())
        warehouse_tick_cell(c, gangs, entities, economy, gang_net);
}

void warehouse_tick_cell(Cell& c, std::vector<GangDef>& gangs, EntityStore& entities,
                         const Economy* economy, std::vector<long>* gang_net) {
    auto& ents = entities.all_mutable();
    if (c.type != 6) return;
    // Occupier gate (0x52D330 head): tag 30/28 hosts only — civilian
    // warehouses fall to the 0x527640 base weekly (standing-decay
    // family; tracked gap 6.16). A dead runner clears the station.
    if (c.runner_gang < 0 ||
        static_cast<std::size_t>(c.runner_gang) >= gangs.size()) {
        // W2 (item 1e): the base weekly 0x527640's works countdown (its +0x35 stanza): the
        // first week marks the footprint (+0x40 bit 0), the count steps down, and at 0 the
        // reveal 0x4045E3 runs, the bit clears and the state goes to 0 (vt+0xCC(0)). The
        // recode's civilian warehouse never ran down a works count.
        if (c.works_weeks != 0) {
            c.works_marked = true;
            if (--c.works_weeks == 0) {
                c.works_marked = false;
                c.works_state = 0;
            }
        }
        return;
    }
    const auto g = static_cast<std::size_t>(c.runner_gang);
    GangDef& gang = gangs[g];
    Entity* runner = nullptr;
    if (c.runner_entity > 0 && c.runner_entity <= ents.size()) {
        runner = &ents[c.runner_entity - 1];
        if (!runner->alive) {
            runner = nullptr;
            c.runner_entity = 0;   // vt+0xAC clear (fate-bit head check)
        }
    }

    // 1. INCOME — the anchor subcell books the kind-152 legal result
    // (i16 vt+0x108; "warehouses only go through the model if owned by
    // a gang leader" — Economics.xtx grp4 note). A stationed tag-28
    // runner trades with his skill pct and fences the stored
    // stolen/counterfeit ($2/$10 conversion — the fence-kind lane);
    // tag-30 hosts hit the 0x627A20 early-out: income 0, stocks
    // untouched, the gang eats -runningCost.
    if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && economy &&
        !economy->state().records.empty()) {
        const int wkind =
            static_cast<int>(economy->state().group_starts[4]);
        if (economy->valid_kind(wkind)) {
            BusinessContext ctx;
            ctx.kind = wkind;
            ctx.land_value = c.land_value;
            ctx.scale = c.biz_size;
            ctx.economy_strength = economy->state().strength_pct;
            // The 0x627C50 Market Share factor of the host
            // (the stationed tag-28 runner's gang, else the tag-30 gang).
            ctx.owner_slot = (runner && runner->gang >= 0 && runner->gang < 4)
                                 ? runner->gang
                                 : static_cast<int>(g);
            int profit = 0;
            if (runner) {
                ctx.manager_pct =   // Organisation + Business
                    80 + 20 * (static_cast<int>(runner->organisation) +
                               runner->business) / 126;
                ctx.stolen_stock = c.biz_stock_stolen;
                ctx.cfeit_stock = c.biz_stock_cfeit;
                const BusinessResult res = economy->evaluate(ctx);
                c.biz_stock_stolen =
                    static_cast<std::uint16_t>(res.stolen_left);
                c.biz_stock_cfeit =
                    static_cast<std::uint16_t>(res.cfeit_left);
                profit = res.profit;
            } else {
                // Early-out form: gross 0, running cost only.
                profit = -economy->weekly_cost(ctx);
            }
            const auto p16 = static_cast<std::int16_t>(profit);
            gang.cash += p16;
            gang.ledger.legal_income += p16;   // +0x4F0 lane
            track(gang_net, g, p16);
        }
    }

    // 2. COUNTING (vt+0xC0 != 0): stock flush + the crate installment.
    if (c.works_weeks != 0) {
        // Stock words flush ONCE into the gang depot inbox
        // (city+0x84F0/F4/F8 pools; works_marked = the shown latch).
        if (!c.works_marked) {
            GangDepot& d = gang.depot;
            d.inbox[0] += c.biz_stock_liquor;
            d.inbox[1] += c.biz_stock_stolen;
            d.inbox[2] += c.biz_stock_cfeit;
            c.biz_stock_liquor = 0;
            c.biz_stock_stolen = 0;
            c.biz_stock_cfeit = 0;
            c.works_marked = true;
        }
        // Crate installment: inst = pool/count, ledger lane by the CRATE
        // CONTENT (W20-3; -Q2 SETTLED-STATIC): the content
        // byte (Economics.xtx +0x3C: 0 none / 1 cars / 2 goods /
        // 3 trucks / 4 GUNS) rides the warehouse cell's own +0x38&7
        // state field — the ONLY persisted 0..4 slot in the type-6
        // stream (12-byte pack + stocks + pool), the field 0x545A40's
        // citygen crate seeding writes, and vt+0xC8 IS the state getter
        // across the cell family so 0x52D330's
        // "vt+0xC8(pool % count)" arg is decompiler noise (Q2's own
        // suspicion) and the lane rule is EXACTLY the works-payment
        // routing above: content/state 4 (guns) -> the +0x508 setup
        // ledger, anything else -> +0x504 (lanes: "+0x508
        // = business-setup installments + GUN crate installments").
        // The crate-pool PRODUCER (the retail import surface
        // 0x74DF90/0x74E2C0) stays an unbuilt UI — register note.
        const std::uint32_t inst = c.works_pool / c.works_weeks;
        if (inst > 0) {
            gang.cash -= inst;
            if (c.works_state == 4)
                gang.ledger.setup_paid += inst;      // gun crates
            else
                gang.ledger.protection_paid += inst;  // the rest
            track(gang_net, g, -static_cast<long long>(inst));
            c.works_pool -= inst;
        }
        if (--c.works_weeks == 0) {
            // count 0 -> unmark, status 0, flags |= 0x100 (operational).
            c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x100);   // FLAG-100
            c.works_state = 0;
            c.works_funded = false;
            c.works_marked = false;
            c.works_pool = 0;
        }
    }
}

// -------------------------------------------------------------- finance pass

void weekly_finance_pass(std::vector<GangDef>& gangs, EntityStore& entities,
                         CityGrid* grid, PoliticsState* politics,
                         std::vector<long>* gang_net,
                         std::vector<GangLedger>* report_ledgers,
                         int opponents_ai) {
    if (report_ledgers) report_ledgers->assign(gangs.size(), GangLedger{});
    auto& ents = entities.all_mutable();

    for (std::size_t g = 0; g < gangs.size(); ++g) {
        GangDef& gang = gangs[g];
        GangLedger& led = gang.ledger;
        if (!gang.active) {
            if (report_ledgers) (*report_ledgers)[g] = led;
            continue;   // The block resets at the rollover's end
        }

        // 0. The GangCommand weekly's notoriety decay (0x6CFB30 L671-678:
        // command alive and unconvicted -> +0x7C += +0x7C/-10, floor 0) on
        // the gang's FBI suspicion word. Nothing in the finance core
        // reads the word; the 0x4F5860 rise runs after the justice weekly
        // (JusticeSystem::fbi_gang_suspicion_weekly).
        {
            const int v = gang.fbi_suspicion;
            const int d = v + v / -10;
            gang.fbi_suspicion = static_cast<std::int16_t>(d < 0 ? 0 : d);
        }

        // 0a. Every row of the book falls 4 a week, floor 106, the gang's own
        // slot included (0x6CFB30 L838-858: above 90, `sub_401942(i, -4)` then vt+0x68(i, 106)).
        // Retail run 3, g0 toward g3: 232, 228, 224, ... and each rival's row reads its
        // rollover-in value less 4.
        for (std::size_t i = 0; i < 4; ++i) {
            if (gang.hostility[i] <= 90) continue;
            const int h = static_cast<int>(gang.hostility[i]) - 4;
            gang.hostility[i] = static_cast<std::uint8_t>(h < 106 ? 106 : h);
        }

        // 1. Remit: carried tills reach the treasury (0x48E140 / 0x4C3AA0
        // lane). The underpaid-greed skim (05 §8.2/§8.3): when the member
        // is underpaid (paid wage below his demand) AND his confidence channel
        // clears the gate he pockets skim = f·till>>8 — money that leaves
        // the gang economy. the gate reads the member's REAL
        // pair, Block = hostility[g] − fear[g] (0x48E140: 0x5A2AB0 −
        // 0x5A42B0), skim iff Block > 64, f = the 0x5A4400 resistance
        // (Block+256)>>1 as u8 (the retired proxy was loyalty−128, sign-
        // inverted: crew healing toward loyalty 251 skimmed).
        // The underpaid test is retail's per-person
        // `wage(+0x7E) < demand(+0x9A)` (Entity::underpaid), replacing the
        // gang-level "last week short" pay-ladder proxy.
        // The +0x13C box is WEEK-SCOPED: retail's
        // remit prolog zeroes it every weekly call (@0x48E276), so it holds
        // this week's skim only — never a lifetime sum. The remit lane split
        // (+0x17C legal / +0x180 illegal) stays merged into the single till
        // (10.5 residue).
        for (Entity& e : ents) {
            if (!is_gang_member(e, g) || !e.alive) continue;
            const bool underpaid = e.underpaid();
            e.skim_kept = 0;   // the retail prolog zero (0x48E140 @0x48E276)
            const int block =
                g < 4 ? static_cast<int>(e.attitude_hostility[g]) -
                            static_cast<int>(e.attitude_fear[g])
                      : 0;
            // The head's +0x180 team box (0x48E140
            // L273-289, inside the alive + not-arrested (+0x84 bit 7) gate):
            // cut = box * (u8)0x5A4400(g) >> 8 when Block > 64 and wage
            // +0x7E < demand +0x9A (into +0x13C), the illegal lane +0x4F4
            // += box - cut, box := 0.
            if (e.team_box != 0 && !e.arrested && !e.custody) {
                std::int32_t cut = 0;
                if (underpaid && block > 64) {
                    const auto f = static_cast<std::uint8_t>((block + 256) >> 1);
                    cut = static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(e.team_box) * f) >> 8);
                    e.skim_kept += cut;
                }
                const std::int32_t banked_box = e.team_box - cut;
                gang.cash += banked_box;
                led.illegal_income += banked_box;   // +0x4F4 lane
                track(gang_net, g, banked_box);
                e.team_box = 0;
            }
            if (e.till == 0) continue;
            std::int32_t skimmed = 0;
            if (underpaid && e.till > 0 && block > 64) {
                const auto f = static_cast<std::uint8_t>((block + 256) >> 1);
                skimmed = static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(e.till) * f) >> 8);
                e.skim_kept += skimmed;
            }
            const std::int32_t banked = e.till - skimmed;
            gang.cash += banked;
            led.legal_income += banked;   // +0x4F0 lane (collections/runners)
            track(gang_net, g, banked);
            e.till = 0;
        }

        // 1b. The retained accountant's weekly (gang+0x488; 0x4BEF30, which
        // the GangCommand weekly 0x6CFB30 dispatches at L1223-1225 — after
        // the member walks that remit, ahead of the wage ladder and the
        // levy): his evasion ring advances, slot = (slot+1)&15, the new
        // slot zeroed for this week's skim.
        Entity* acct = nullptr;
        if (gang.accountant_index1 > 0 && gang.accountant_index1 <= ents.size()) {
            Entity& a = ents[gang.accountant_index1 - 1];
            if (a.kind == EntityKind::Person && a.alive &&
                a.gang == static_cast<int>(g))
                acct = &a;
        }
        if (acct) {
            acct->evasion_slot =
                static_cast<std::uint8_t>((acct->evasion_slot + 1) & 0xF);
            acct->evasion_ring[acct->evasion_slot] = 0;
            // The same weekly launders the pool down — an accountant
            // at large (+0x84 bit 7 clear) moves `legal(+0x4F0) * skill /
            // -31` (C truncation; the RAW lane, so a loss week GROWS the
            // pool), floor 0 (0x4BEF30, the `v10 = +0x4F0 * +0x80 / -31`
            // stanza). The pool used to only ever grow, heating every
            // premises forever once it passed $2k.
            if (!acct->arrested && !acct->custody) {
                led.launder_pool +=
                    led.legal_income * static_cast<int>(acct->stealth) / -31;
                if (led.launder_pool < 0) led.launder_pool = 0;
            }
        }

        // 2. The wage bill ladder (0x6D3B20 sum + 0x6D3D20 fallback):
        // full -> half (crew loyalty -16) -> nobody paid (loyalty -48).
        // Each short branch first runs 0x6D3E70(gang+0xF8,
        // +8 / +32) - vt+0x6C (0x5A2B10, the saturating hostility add) on
        // every roster member toward his OWN gang (the bill's list walk).
        // (0x6D3B20): the bill sums +0x7E over the gang's LIST
        // structure (accountant, lawyer, lieutenant lists + squads + hood
        // lists) with no position/vehicle test — a member riding in a car
        // (`aboard`) or held at a station (still on the lists until the
        // verdict's Gang_RemoveMemberForJail) is billed like any other; the
        // old on_map() gate gave riders a free week. (World::weekly_wages,
        // the report's figure, already summed every live member.)
        long long bill = 0;
        for (const Entity& e : ents)
            if (is_gang_member(e, g) && e.alive && e.wage > 0)
                bill += e.wage;
        if (bill > 0) {
            int loyalty_hit = 0;
            int hostility_hit = 0;
            long long paid = 0;
            if (gang.cash >= bill) {
                paid = bill;
                led.pay_level = 2;
            } else if (gang.cash >= bill / 2) {
                paid = bill / 2;
                led.pay_level = 1;
                loyalty_hit = 16;
                hostility_hit = 8;
            } else {
                paid = 0;
                led.pay_level = 0;
                loyalty_hit = 48;
                hostility_hit = 32;
            }
            if (paid > 0) {
                gang.cash -= paid;
                led.wages_paid += paid;
                track(gang_net, g, -paid);
            }
            if (loyalty_hit > 0) {
                // 0x6D3E70 (hostility) and 0x6D40A0 (loyalty) walk what the
                // bill 0x6D3B20 walks: the two specialists (+0x488 / +0x48C),
                // both lieutenant lists (+0xFC / +0x11C) with each
                // lieutenant's three lists and their crews, and the lists at
                // +0x13C, +0x15C and +0x1BC. The command's own person and a
                // unit of the city's mobile list stand on none of them. The
                // bill above takes a wage over 0 for "on the lists"; the hits
                // take the same people.
                for (Entity& e : ents) {
                    if (!is_gang_member(e, g) || !e.alive || e.wage == 0) continue;
                    person_add_hostility(e, static_cast<int>(g), hostility_hit);
                    e.loyalty = static_cast<std::uint8_t>(
                        e.loyalty > loyalty_hit ? e.loyalty - loyalty_hit : 0);
                }
            }
        } else {
            led.pay_level = 2;
        }

        // 2b. The retained lawyer's police retainer
        // (0x6CFB30 L1264-1265 `if (+0x48C) +0x4FC += 0x75DA90()`, after the
        // wage ladder and the campaign stanza, ahead of the levy). The
        // payroll walk pays / half-pays / lets go against the treasury and
        // returns the week's total, which retail books into the wages lane
        // ONLY — 0x75DA90 never writes +0x514, so the officers lower the
        // levy base and the AI budget but cost no cash (a retail quirk,
        // ported as is). The Employ Police counter mirrors the list.
        if (gang.attorney_index1 > 0 && gang.attorney_index1 <= ents.size()) {
            Entity& law = ents[gang.attorney_index1 - 1];
            if (law.kind == EntityKind::Person && law.alive &&
                law.gang == static_cast<int>(g) && !law.payroll.empty()) {
                led.wages_paid += payroll_weekly_retainer(law, gang.cash, entities);
            }
            if (politics && g < 4 && law.gang == static_cast<int>(g))
                politics->employed_police[g] =
                    static_cast<std::int32_t>(law.payroll.size());
        }

        // 3. Net -> the boss levy (0x6CFB30 L1266-1291). base (+0x50C) =
        // 20% of the positive net. The skim applies only for
        // the gang's RETAINED accountant (+0x488) and only while he evades
        // (his +0xF8 toggle — the recode's PoliticsState::tax_evading, the
        // EvadeTax order's write) for a human gang, ALWAYS for an AI gang
        // (0x407AF4 = the city+1532+g is-AI byte). 0x4BF180: an arrested
        // accountant (+0x84 bit 7 — the recode splits it across
        // arrested/custody) skims nothing; otherwise skim = base·skill/256
        // (+0x80 = the recode's Entity::stealth skill proxy) into this
        // week's ring slot and the launder pool (+0x830). The rest (+0x510)
        // leaves the treasury EVERY week — retail keeps no arrears (the old
        // "evading = the whole levy goes unpaid into tax_due" deferral had
        // no retail basis).
        const std::int64_t net = led.net();
        led.levy_base = net < 0 ? 0 : 20 * net / 100;
        std::int64_t skim = 0;
        const bool evading = politics && g < 4 && politics->tax_evading[g];
        if (acct && (evading || !gang.human)) {
            if (!acct->arrested && !acct->custody) {
                skim = led.levy_base * acct->stealth / 256;
                acct->evasion_ring[acct->evasion_slot] =
                    static_cast<std::int32_t>(skim);
                led.launder_pool += skim;
            }
        }
        led.levy_taken = led.levy_base - skim;
        if (led.levy_taken != 0) {
            gang.cash -= led.levy_taken;
            track(gang_net, g, -led.levy_taken);
            if (politics && g < 4) politics->tax_paid[g] += led.levy_taken;
        }

        // 4. AI spendable budget (+0x518): the opponents byte
        // (city+0x25BD) picks the branch — an active AI difficulty banks
        // 4·(treasury − wages − purchases)/5, Passive (0) the cautious /2.
        // Stored SIGNED (0x6CFB30 L1292-1297 writes +0x518 as
        // computed); every spender gates on `budget > 0` / `>= price`, so a
        // negative budget blocks spending exactly like the old 0-clamp did.
        const std::int64_t free_cash =
            gang.cash - led.wages_paid - led.purchases_paid;
        led.ai_budget = opponents_ai > 0 ? 4 * free_cash / 5 : free_cash / 2;

        // 5. Launder-pool suspicion (0x6CFB30 L1322-1337, @0x6D130D): every
        // premises on the gang's +0x1FC list takes `+0x44 += (pool −
        // 1000)/1000` as a PLAIN u8 add (`add [ecx+44h], al`; =
        // The recode clamped to 0..255). An empty pool adds -1: every
        // byte walks down and 0 wraps to 255, so a covert (authored 0)
        // premises turns prominent after one week; a pool >= $257,000 adds
        // only the low byte of the rise.
        if (grid) {
            const int bump =
                static_cast<int>((led.launder_pool - 1000) / 1000);
            const auto add = static_cast<std::uint8_t>(bump);   // the `al`
            if (add != 0) {
                for (Cell& c : grid->cells_mutable()) {
                    if (!c.premises || c.premises->ill_type > 14) continue;
                    if (c.premises->owner_gang != static_cast<int>(g)) continue;
                    c.premises->suspicion =
                        static_cast<std::uint8_t>(c.premises->suspicion + add);
                }
            }
        }

        // The report row is taken at the levy; the block itself is
        // NOT reset here — retail zeroes it after the whole rollover
        // (0x6D6860 @0x6D6AA2 / 0x6D6070 @0x6D624A from the post-rollover
        // driver 0x7669D0; World's roll_one_week tail), so the rollover's
        // later postings stay in this week's block and go unlevied.
        if (report_ledgers) (*report_ledgers)[g] = led;
    }
}

// ---------------------------------------------------------------- depot pass

int depot_sale_price_band(std::int32_t v) {
    if (v <= 700) return 90;
    if (v <= 1500) return 85;
    if (v <= 2300) return 80;
    if (v <= 3100) return 75;
    if (v <= 3900) return 70;
    if (v <= 4700) return 65;
    if (v <= 5500) return 60;
    return 50;
}

namespace {

inline int ceil100(int units) { return (units + 99) / 100; }

}  // namespace

// ---- exact lane capacities (corpus-derived; cases, 1 case = 100 units) -----

int speakeasy_liquor_capacity(const CellPremises& pr,
                              const data::EconState& econ) {
    if (pr.ill_type > 14 ||
        econ.illegal_records.size() <= static_cast<std::size_t>(pr.ill_type))
        return 0;
    const data::IllegalRecord& rec =
        econ.illegal_records[static_cast<std::size_t>(pr.ill_type)];
    // 0x6EDAB0: gates rec+0x50 Liquor && rec+0x54 Consumer.
    if (!rec.liquor || !rec.consumer) return 0;
    int used = ceil100(pr.liquor);
    if (rec.stolen) used += ceil100(pr.stolen);
    return 10 * rec.capacity - used;
}

int premises_cfeit_capacity(const CellPremises& pr,
                            const data::EconState& econ) {
    if (pr.ill_type > 14 ||
        econ.illegal_records.size() <= static_cast<std::size_t>(pr.ill_type))
        return 0;
    const data::IllegalRecord& rec =
        econ.illegal_records[static_cast<std::size_t>(pr.ill_type)];
    // 0x6EE090: gates rec+0x52 Cfeit && rec+0x54 Consumer; NO x10.
    if (!rec.counterfeit || !rec.consumer) return 0;
    return rec.capacity - ceil100(pr.cfeit);
}

int legal_stolen_capacity(const Cell& c, const data::EconState& econ) {
    if (static_cast<std::size_t>(c.biz_kind) >= econ.records.size()) return 0;
    const data::EconRecord& rec =
        econ.records[static_cast<std::size_t>(c.biz_kind)];
    // 0x6288A0: gate rec+0x4F Stolen.
    if (!rec.stolen) return 0;
    int used = rec.liquor ? ceil100(c.biz_stock_liquor) : 0;
    used += ceil100(c.biz_stock_stolen);
    return 10 * rec.capacity - used;
}

int legal_cfeit_capacity(const Cell& c, const data::EconState& econ) {
    if (static_cast<std::size_t>(c.biz_kind) >= econ.records.size()) return 0;
    const data::EconRecord& rec =
        econ.records[static_cast<std::size_t>(c.biz_kind)];
    // 0x628B80: gate rec+0x50 Cfeit; NO x10.
    if (!rec.cfeit) return 0;
    return rec.capacity - ceil100(c.biz_stock_cfeit);
}

int warehouse_capacity(const Cell& c, int commodity,
                       const data::EconState& econ) {
    // Keyed on the grp4 Warehouse record (city+0x9C8 first index).
    const auto wk = static_cast<std::size_t>(econ.group_starts[4]);
    if (wk >= econ.records.size()) return 0;
    const int cap = econ.records[wk].capacity;
    if (commodity == 2)   // 0x52CEA0: Cap − ceil(cfeit/100), NO x10
        return cap - ceil100(c.biz_stock_cfeit);
    // 0x52CB90 / 0x52CD20 (identical bodies): both the liquor and the stolen
    // lane count the liquor + stolen words against 10·Cap.
    return 10 * cap - ceil100(c.biz_stock_liquor) -
           ceil100(c.biz_stock_stolen);
}

FrontStock legal_front_stock(const Cell& c, const data::EconState& econ) {
    FrontStock s;
    if (static_cast<std::size_t>(c.biz_kind) >= econ.records.size()) return s;
    const data::EconRecord& rec =
        econ.records[static_cast<std::size_t>(c.biz_kind)];
    const int liq = c.biz_stock_liquor;
    const int stl = c.biz_stock_stolen;
    const int cft = c.biz_stock_cfeit;
    const int cap = rec.capacity;
    if (rec.liquor) {   // 0x628580 held / 0x628650 room
        s.held += liq;
        s.room += 100 * (10 * cap - ceil100(liq) -
                         (rec.stolen ? ceil100(stl) : 0));
    }
    if (rec.stolen) {   // 0x628840 held / 0x628910 room / 0x6287C0 crates
        s.held += stl;
        s.room += 1000 * cap - (rec.liquor ? 100 * ceil100(liq) + stl : stl);
        s.stolen_crates = ceil100(stl);
    }
    if (rec.cfeit) {    // 0x628B10 held / 0x628BD0 room / 0x628A90 crates
        s.held += cft;
        s.room += 100 * cap - cft;
        s.cfeit_crates = ceil100(cft);
    }
    return s;
}

namespace {

// One distribution target: crate capacity + the stock word the lane adder
// writes (flag gates were applied by the capacity getter that built the
// entry; the adders write 100·cases — 0x628990/0x6EDBC0/0x6EE140 family).
struct DistTarget {
    std::int32_t cap_crates = 0;
    std::uint16_t* sink16 = nullptr;   // cell/premises stock word to top up
};

// Credit `crates` cases into a stock word (the lane adders' 100·cases
// write). The original's u16 add WRAPS on overfill; the recode clamps —
// wrap would delete goods and no adder-overfill is reachable from stock
// data (capacities keep grants below the wrap point for stock Cap values).
void credit_crates(std::uint16_t* sink16, std::int32_t crates) {
    if (!sink16 || crates <= 0) return;
    const std::int32_t next =
        std::min<std::int32_t>(static_cast<std::int32_t>(*sink16) +
                                   100 * crates,
                               0xFFFF);
    *sink16 = static_cast<std::uint16_t>(next);
}

// One commodity distribution (0x41E260 §7.1): pool = fresh+carry (units),
// grants in CASES — greedy full-fill when total capacity fits the pool,
// else the proportional split give = cap·poolCrates/totalCap with the +1
// remainder spread; each grant debits FRESH first, then carry.
void distribute_commodity(GangDepot& d, int row, std::vector<DistTarget>& tg) {
    if (tg.empty()) return;
    const std::int32_t pool_units = d.fresh[row] + d.carry[row];
    std::int32_t pool_crates = pool_units / 100;
    if (pool_crates <= 0) return;
    std::int64_t total_cap = 0;
    for (const DistTarget& t : tg) total_cap += t.cap_crates;
    if (total_cap <= 0) return;

    auto grant = [&](DistTarget& t, std::int32_t crates) {
        crates = std::min(crates, pool_crates);
        if (crates <= 0) return;
        const std::int32_t units = 100 * crates;
        // Debit fresh first, then carry (§7.1 consumption order).
        const std::int32_t from_fresh = std::min(d.fresh[row], units);
        d.fresh[row] -= from_fresh;
        d.carry[row] -= units - from_fresh;
        credit_crates(t.sink16, crates);
        pool_crates -= crates;
    };

    if (total_cap <= pool_crates) {
        // Greedy: every target fills to capacity.
        for (DistTarget& t : tg) grant(t, t.cap_crates);
    } else {
        // Proportional split: give = cap*pool/totalCap, remainder spread +1.
        const std::int32_t pool0 = pool_crates;
        std::int64_t handed = 0;
        for (DistTarget& t : tg) {
            const auto give = static_cast<std::int32_t>(
                static_cast<std::int64_t>(t.cap_crates) * pool0 / total_cap);
            grant(t, std::min(give, t.cap_crates));
            handed += give;
        }
        std::int32_t rem = pool0 - static_cast<std::int32_t>(handed);
        for (DistTarget& t : tg) {
            if (rem <= 0) break;
            grant(t, 1);
            --rem;
        }
    }
}

// The warehouse spill loop (0x41E260 LABEL_76/155/286 family): leftovers
// greedily fill each warehouse to capacity in list order — no proportional
// split — with grants clamped to the remaining pool (the original can push
// pools negative here; the recode stops at 0).
void spill_commodity(GangDepot& d, int row, std::vector<DistTarget>& tg) {
    for (DistTarget& t : tg) {
        const std::int32_t pool_crates = (d.fresh[row] + d.carry[row]) / 100;
        if (pool_crates <= 0) return;
        const std::int32_t crates = std::min(t.cap_crates, pool_crates);
        if (crates <= 0) continue;
        const std::int32_t units = 100 * crates;
        const std::int32_t from_fresh = std::min(d.fresh[row], units);
        d.fresh[row] -= from_fresh;
        d.carry[row] -= units - from_fresh;
        credit_crates(t.sink16, crates);
    }
}

// Contract deliveries (validator 0x41E140 + deliver steps 0x41F3D0/0x41F5D0/
// 0x41F7D0): each queued cart load finds its target tile and credits
// 100·cases through the commodity's lane adder — premises fronts (liquor
// 0x6EDBC0 / stolen 0x6EDEB0 / cfeit 0x6EE140), legal fronts (0x628650
// family / 0x628990 / 0x628C10), warehouses (0x52CC40/0x52CDC0/0x52CF20).
// The sale flag (bit2) or a kind-8 target routes 100·cases straight to the
// for-sale pool. `delivered` (+0x58) counts real deliveries. An ineligible
// target refunds the cases into the depot pool (fresh; carry when the sale
// flag rides — the 0x10 return branch), and every node dies at the tail.
void deliver_contracts(GangDef& gang, std::size_t g, CityGrid* grid,
                       const data::EconState* econ) {
    GangDepot& d = gang.depot;
    for (const SupplyContract& sc : d.contracts) {
        const int k = sc.commodity > 2 ? 0 : sc.commodity;
        const std::int32_t units = 100 * static_cast<std::int32_t>(sc.cases);
        if (units <= 0) continue;
        bool delivered = false;
        if (sc.to_sale) {
            // Sale-flagged loads go straight to the liquidation pool.
            d.for_sale[k] += units;
            continue;
        }
        Cell* c = grid ? grid->at_mutable(sc.col, sc.row) : nullptr;
        if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
            c = grid->at_mutable(c->master_col, c->master_row);
        if (c && econ) {
            if (c->premises && c->premises->ill_type <= 14) {
                // Premises front: operational, no works count, hosted by a
                // stationed runner (the tag-30 HQ host is excluded).
                CellPremises& pr = *c->premises;
                if (pr.status == 0 && pr.count == 0 &&
                    pr.owner_gang == static_cast<int>(g) &&
                    c->runner_entity > 0 &&
                    econ->illegal_records.size() >
                        static_cast<std::size_t>(pr.ill_type)) {
                    const auto& rec = econ->illegal_records[static_cast<
                        std::size_t>(pr.ill_type)];
                    d.delivered += units;   // bumps BEFORE the gated adder
                    delivered = true;
                    if (k == 0 && rec.liquor)
                        credit_crates(&pr.liquor, sc.cases);
                    else if (k == 1 && rec.stolen)
                        credit_crates(&pr.stolen, sc.cases);   // 0x6EDEB0 intake
                    else if (k == 2 && rec.counterfeit)
                        credit_crates(&pr.cfeit, sc.cases);
                }
            } else if (c->is_business() &&
                       c->runner_gang == static_cast<int>(g) &&
                       c->runner_entity > 0 && c->closed_weeks == 0 &&
                       c->works_weeks == 0 &&
                       static_cast<std::size_t>(c->biz_kind) <
                           econ->records.size()) {
                const auto& rec =
                    econ->records[static_cast<std::size_t>(c->biz_kind)];
                d.delivered += units;
                delivered = true;
                if (k == 0 && rec.liquor)
                    credit_crates(&c->biz_stock_liquor, sc.cases);
                else if (k == 1 && rec.stolen)
                    credit_crates(&c->biz_stock_stolen, sc.cases);
                else if (k == 2 && rec.cfeit)
                    credit_crates(&c->biz_stock_cfeit, sc.cases);
            } else if (c->type == 6 && c->runner_gang == static_cast<int>(g)) {
                // Warehouse subcell: the ungated 0x52CC40-family adders.
                d.delivered += units;
                delivered = true;
                if (k == 0) credit_crates(&c->biz_stock_liquor, sc.cases);
                else if (k == 1) credit_crates(&c->biz_stock_stolen, sc.cases);
                else credit_crates(&c->biz_stock_cfeit, sc.cases);
            }
        }
        if (!delivered) d.fresh[k] += units;   // refund (0x10 return branch)
    }
    d.contracts.clear();   // nodes die at the pass tail (0x41E260 LABEL_311)
}

}  // namespace

void weekly_depot_pass(std::vector<GangDef>& gangs, CityGrid* grid,
                       const data::EconState* econ,
                       std::vector<long>* gang_net) {
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        GangDef& gang = gangs[g];
        if (!gang.active) continue;
        GangDepot& d = gang.depot;

        // Stage promotions (aged goods hit the market; last week's inbox
        // becomes distributable carry — §7.2 note / open Q3 assumption).
        for (int k = 0; k < 3; ++k) {
            d.for_sale[k] += d.aged[k];
            d.aged[k] = 0;
            d.carry[k] += d.inbox[k];
            d.inbox[k] = 0;
        }

        // Contract deliveries first (0x41E260 head): the queued cart loads
        // reach their targets or refund into the pools for distribution.
        deliver_contracts(gang, g, grid, econ);

        // Distribution to the gang's OWN outlets in the original lane order
        // (premises list -> legal list; eligibility 0x41E260: operational,
        // no works count, hosted by a stationed runner — tag-30 excluded).
        if (grid && econ) {
            std::vector<DistTarget> liquor_tg, stolen_tg, cfeit_tg;
            std::vector<DistTarget> wh_liquor, wh_stolen, wh_cfeit;
            const auto premises_hosted = [](const Cell& c) {
                return c.runner_entity > 0;   // vt+0xA8 tag-28 host
            };
            // Pass A: premises fronts (gang list +0x1FC) — the liquor lane
            // takes type-12 speakeasies only; the counterfeit lane takes any
            // launder-consumer premises (0x41E260 has no type filter there).
            for (Cell& c : grid->cells_mutable()) {
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                if (!c.premises || c.premises->ill_type > 14) continue;
                CellPremises& pr = *c.premises;
                // FLAG-100: 0x41E260's test is the operational bit, state 0
                // and a tag-28 host (was: count 0 for the bit).
                if (pr.owner_gang != static_cast<int>(g) || pr.status != 0 ||
                    (c.order_flags & 0x100) == 0 || !premises_hosted(c))
                    continue;
                if (pr.ill_type == 12) {
                    const std::int32_t cap =
                        speakeasy_liquor_capacity(pr, *econ);
                    if (cap > 0) liquor_tg.push_back({cap, &pr.liquor});
                }
                const std::int32_t ccap = premises_cfeit_capacity(pr, *econ);
                if (ccap > 0) cfeit_tg.push_back({ccap, &pr.cfeit});
            }
            // Pass B: legal fronts the gang RUNS (gang list +0x1DC) with the
            // fence/launder record flags (exact 0x6288A0/0x628B80 caps).
            for (Cell& c : grid->cells_mutable()) {
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                if (!c.is_business() || c.runner_gang != static_cast<int>(g))
                    continue;
                // FLAG-100: the operational bit and state 0 (0x41E260),
                // not the works / closure timers.
                if (c.runner_entity == 0 || (c.order_flags & 0x100) == 0 ||
                    c.works_state != 0)
                    continue;
                const std::int32_t scap = legal_stolen_capacity(c, *econ);
                if (scap > 0) stolen_tg.push_back({scap, &c.biz_stock_stolen});
                const std::int32_t ccap = legal_cfeit_capacity(c, *econ);
                if (ccap > 0) cfeit_tg.push_back({ccap, &c.biz_stock_cfeit});
            }
            // Warehouse spill targets (gang list +0x23C): type-6 subcells
            // the gang runs; leftovers greedily fill them after the fronts.
            for (Cell& c : grid->cells_mutable()) {
                if (c.type != 6 || c.runner_gang != static_cast<int>(g))
                    continue;
                // W2 (item 1d): 0x41E260's spill test on the +0x23C list: flags & 0x100,
                // works state 0, an occupier that is not class 30 (the stationed runner;
                // the buy 0x4CC8F0 case 6 installs the buyer on the bought cell only).
                if ((c.order_flags & 0x100) == 0 || c.works_state != 0 || !premises_hosted(c))
                    continue;
                const std::int32_t lc = warehouse_capacity(c, 0, *econ);
                if (lc > 0) wh_liquor.push_back({lc, &c.biz_stock_liquor});
                const std::int32_t sc = warehouse_capacity(c, 1, *econ);
                if (sc > 0) wh_stolen.push_back({sc, &c.biz_stock_stolen});
                const std::int32_t cc = warehouse_capacity(c, 2, *econ);
                if (cc > 0) wh_cfeit.push_back({cc, &c.biz_stock_cfeit});
            }
            distribute_commodity(d, 0, liquor_tg);
            spill_commodity(d, 0, wh_liquor);
            distribute_commodity(d, 1, stolen_tg);
            spill_commodity(d, 1, wh_stolen);
            distribute_commodity(d, 2, cfeit_tg);
            spill_commodity(d, 2, wh_cfeit);
        }

        // Stage shift (§7.2): fresh leftover waits a week in the inbox,
        // carry leftover ages out toward the market.
        for (int k = 0; k < 3; ++k) {
            d.inbox[k] += d.fresh[k];
            d.fresh[k] = 0;
            d.aged[k] += d.carry[k];
            d.carry[k] = 0;
        }

        // Liquidation market (§7.3): volume-banded prices per commodity —
        // ~$0.90/unit liquor, $1.80 stolen, $9 counterfeit at best, always
        // worse than the $2 fence / $10 launder through fronts.
        const std::int64_t cash =
            static_cast<std::int64_t>(depot_sale_price_band(d.for_sale[0])) *
                (d.for_sale[0] / 100) +
            static_cast<std::int64_t>(depot_sale_price_band(d.for_sale[1])) *
                (d.for_sale[1] / 50) +
            static_cast<std::int64_t>(depot_sale_price_band(d.for_sale[2])) *
                (d.for_sale[2] / 10);
        if (cash > 0) {
            gang.cash += cash;
            gang.ledger.sales_income += cash;
            track(gang_net, g, cash);
        }
        d.for_sale = {0, 0, 0};
    }
}

}  // namespace goc::core
