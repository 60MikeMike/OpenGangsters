// The simulation world: owns the city grid, the entity store, the gang list, and the
// fixed-step scheduler. P2 scope = load the scenario into this model and advance time
// (weeks); entity behaviour/economy/AI arrive in P3/P4. RNG is injected for determinism.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/economy/economy.h"
#include "core/economy/gang_finance.h"   // weekly_works_pass (fire hooks)
#include "core/entity/appearance.h"
#include "core/entity/entity.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/reporter_patrol.h"
#include "core/move/spy_patrol.h"
#include "core/move/vehicle_aux.h"
#include "core/sim/ai_teams.h"
#include "core/sim/gang_strategy.h"
#include "core/move/driving.h"
#include "core/move/movement.h"
#include "core/move/rail.h"
#include "core/move/traffic.h"
#include "core/orders/group_time.h"
#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/police/raid_squad.h"
#include "core/police/witness.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/meetings.h"
#include "core/sim/news_digest.h"
#include "core/sim/sim_log.h"
#include "core/sim/telegrams.h"
#include "core/sim/top_six.h"
#include "core/sim/week_plan.h"
#include "core/tick/scheduler.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/scenario/scenario_load.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"

namespace goc::core {

// Summary of the most recent weekly economy commit (mirrors the game's Last Week
// report at a city level; per-gang treasuries are in gangs()).
struct WeeklyReport {
    std::uint32_t week = 0;
    int businesses = 0;      // legal businesses evaluated
    long gross_income = 0;   // total $ income across the city
    long running_costs = 0;  // total $ running costs
    long net = 0;            // gross_income - running_costs
    int premises = 0;             // illegal premises evaluated
    long illegal_income = 0;      // total illegal $ income (i16 semantics per premises)
    long illegal_costs = 0;       // total illegal running costs
    std::vector<long> gang_net;  // per-gang $ credited this week (indexed as gangs())
    // Per-gang ledger snapshots taken by the weekly finance pass BEFORE the
    // week reset (gang+0x4F0 block: 3 income + 4 expense lanes, boss levy,
    // launder pool) — the accountant page's data source.
    std::vector<GangLedger> gang_ledgers;
};

// Person_ComputeWageDemand 0x460A20 (046/00460A20.txt;
// the weekly ratchet 0x460300 L104-120 repeats it): base 100 for tags
// 26/27/31, 50 for 28/29 (else 0), plus (top - fear[g] + hostility[g] +
// mean + Intelligence) / 4 (C truncation) + 10 * stars, with the person's
// own vt+0x110 / +0x10C / +0x13C: for 28/29/31 (0x6F9620 / 0x6F95C0 /
// 0x6FA0A0) top = max(I/4, max skill), mean = (I/4 + sum skills) / 11,
// stars = #skills > 52; for 26/27 (0x461B30 / 0x461B20 / 0x463440) I/4,
// I/4, 0. g = his gang (the attitude terms are 0 for g outside 0..3).
int wage_quote(const Entity& e);
// 0x460870(class), the quote for a class byte the man does not
// hold yet: base 100 for 26 / 27 / 31, 50 for 28 / 29 (else 0), the same terms as
// 0x460A20, and when his stored demand +0x9A + 20 >= that figure it returns the demand
// instead. The promotion confirm 0x5EDB40 and apply 0x67DC90 read it with 31.
int wage_quote_for_class(const Entity& e, int cls);

// Weekly stat snapshot (graphs page source; pushed after each economy commit).
// The retail Graphs section plots SEVEN series over the
// weekly ring (0x43B370 8-week window) — the per-gang samples
// join the snapshot (GOCS v22 tail; pre-v22 histories load them zeroed).
struct WeekStat {
    std::uint32_t week = 0;
    long long gross = 0;          // city gross income
    long long costs = 0;          // city running costs
    std::vector<long long> gang_cash;   // treasury per gang after the commit
    std::vector<long long> gang_power;      // gang_power_ratings sample
    std::vector<long long> gang_assets;     // cash + owned premises values
    std::vector<int> gang_territory;        // claimed blocks
    std::vector<int> gang_manpower;         // live members
    std::vector<int> gang_loyalty;          // mean member loyalty 0..255
    std::vector<int> gang_crimes;           // open docket crimes against
    std::vector<int> gang_suspicion;        // summed member heat
};

class World : private IBusinessOps {
public:
    World();

    // Build the world from a decompressed scenario's sections + its section-2 grid.
    // Returns false if the map fails to parse. Section 1 (live economy state:
    // records + tables) is parsed here too — the World is economy-self-contained.
    // `save_dialect` = the container is an original savegame.
    bool load(const std::vector<goc::data::Section>& sections,
              bool save_dialect = false);

    // Install a procedurally generated city (core/map/city_gen output) and
    // run the same post-load bind tail as load(). The gangs arrive with
    // their treasuries/ledgers/depots already set by the generator.
    // `garage_seed` (GOCS v24 generation identity): per-gang stock counts
    // for the boot garage seeding — when given, finalize_load uses THESE
    // instead of extras_.gang_detail (which for a generated city is the
    // PREVIOUS scene's leftover: the wave-13 21-entity topology drift).
    // nullptr keeps the legacy semantics for pre-v24 regeneration.
    bool load_generated(CityGrid&& grid, data::EconState&& econ,
                        std::vector<GangDef>&& gangs,
                        std::vector<Entity>&& entities,
                        const VictoryInfo& victory,
                        const std::array<int, 4>* garage_seed = nullptr);

    const WeeklyReport& last_week() const { return last_week_; }
    const Economy* economy() const { return economy_ ? &*economy_ : nullptr; }
    const data::EconState* econ_state() const { return econ_state_ ? &*econ_state_ : nullptr; }

    // Advance simulation by real elapsed time (scaled by the scheduler's speed).
    // Returns the number of ticks run. Weeks advance every ticks_per_week ticks.
    int advance(double real_dt_seconds);

    const CityGrid* grid() const { return grid_ ? &*grid_ : nullptr; }
    const EntityStore& entities() const { return entities_; }
    const std::vector<GangDef>& gangs() const { return gangs_; }
    const VictoryInfo& victory() const { return victory_; }
    // Scenario data beyond the entity/grid model, captured faithfully at load
    // (18_scenario_files parse-gap round): section 0 global state, section-4
    // predefined territories + hood flags, section-11 quadrant plane,
    // section-14 traffic stock + type records, section-16 warrants, the
    // section-22 doors, section-23 campaign status, the section-10 shipped
    // police/FBI force, and the sections-6-9 exact gang-walk detail. Some
    // consumers are pending — the data is the contract.
    const data::ScenarioExtras& scenario_extras() const { return extras_; }
    Scheduler& scheduler() { return scheduler_; }
    const Scheduler& scheduler() const { return scheduler_; }
    // Weekly win/lose outcome (Outcome::None while the game continues).
    Outcome outcome() const { return outcome_; }
    // ---- scenario/victory lane ----------------------------------------------
    // Designated boss of gang g (entity index + 1, 0 = none): the authored
    // sections 6-9 boss where the exact gang walk provided one, else the
    // first tag-31 in store order. The human one anchors LoseKilled; the AI
    // ones trigger the weekly succession pass. Exposed for the objectives
    // UI + tests.
    std::uint32_t designated_boss_index1(std::size_t g) const {
        return g < gang_boss_index1_.size() ? gang_boss_index1_[g] : 0;
    }
    // ---- end scenario/victory lane -------------------------------------------
    // Evaluate the win/lose rules against the current stats (exposed for the
    // objectives UI + tests; advance() latches the first non-None result).
    // Non-const: a convicted human boss draws retail's chair/prison coin
    // flip from the main stream.
    Outcome evaluate_weekly_outcome();
    // The 0x6DD2A0 total-wealth rating: the weekly stats-row money
    // the victory targets, the go-straight $250k gate and the HoF wealth
    // term read — treasury + premises values + weapon power/2, staged.
    std::int64_t gang_wealth_rating(std::size_t g) const;
    // (ledger, 0x51FA90): 0x6DEB20, the illegal money the books cannot hide:
    // (illegal/base - (0.12*v2 + 9.88)) * base while the FBI's pressure on the gang
    // is positive, the same terms as JusticeSystem::fbi_gang_suspicion_weekly.
    std::int64_t gang_risky_money(std::size_t g) const;
    // 0x51FA90's Risk row: 0 None .. 4 Very High, from the FBI pressure and the
    // gang's +0x7C suspicion word.
    int gang_risk_level(std::size_t g) const;
    // Gang_ComputePowerPercentages 0x6608E0 — the per-gang power
    // share (city+0x2598.., percent) task 25 and the perceived-power read
    // consume; weekly step 38 + scenario start. GOCS v37 tail (c).
    void compute_power_share();
    // 0x6D8B80: the people on a gang's own lists (the command, the two
    // specialists, the lieutenant lists with their crews, the pool lists).
    // The section-15 tag-28 owners stand on none of them; a member held at a
    // station stays on them until the verdict; a convicted one is off. The
    // power share (0x6608E0) and the succession gates (0x6D1410) read it.
    int gang_list_strength(std::size_t g) const;
    const ReporterPatrol& reporters() const { return reporters_; }
    ReporterPatrol& reporters_mutable() { return reporters_; }
    const std::vector<NewspaperOrg>& newspaper_orgs() const {
        return newspaper_orgs_;
    }
    std::int32_t power_share(std::size_t g) const {
        return g < 4 ? power_share_[g] : 0;
    }
    // Test/debug hook: mutate a gang's treasury (bankruptcy paths etc.).
    void debug_set_gang_cash(std::size_t g, std::int64_t cash) {
        if (g < gangs_.size()) gangs_[g].cash = cash;
    }
    // Test hooks: run the dead-gang pass (0x6D1410 for each AI gang)
    // on its own, and open or close a city slot's enable byte (city+0x20C+g).
    void debug_run_succession() { run_weekly_succession(); }
    void debug_set_gang_active(std::size_t g, bool on) {
        if (g < gangs_.size()) gangs_[g].active = on;
    }
    // Test/debug hook (SG4-03 tooling): start the calendar mid-cycle so the
    // 26-week election day is reachable inside a short scripted horizon
    // (the high-claims scenario exercises entry -> day -> outcome in ~10
    // weekly rollovers). Only the week label moves; the tick base stays,
    // so the next rollover lands a full week after the call.
    void debug_set_week(std::uint32_t w) { week_ = w; }
    // Test/debug hooks: stage the evaluator's boss-conviction
    // latch (+1229) and the go-straight counter (+1256) directly.
    void debug_set_boss_convicted(bool v) { boss_convicted_ = v; }
    void debug_set_straight_weeks(int v) { straight_weeks_ = v; }
    // Test/debug hooks: stage the +0x518 AI weekly budget and run
    // one gang's purchase lanes in isolation — the treasury-floor
    // regression surface (purchases must never spend into the survival
    // cushion, world.cpp kAiPurchaseFloor).
    void debug_set_gang_budget(std::size_t g, std::int64_t v) {
        if (g < gangs_.size()) gangs_[g].ledger.ai_budget = v;
    }
    void debug_set_gang_failed_kinds(std::size_t g, std::uint32_t mask) {   // +0x828
        if (g < gangs_.size()) gangs_[g].failed_kinds = mask;
    }
    void debug_set_gang_need_vehicles(std::size_t g, bool v) {
        if (g < gangs_.size()) gangs_[g].need_vehicles = v;
    }
    // S23: gang +0x27C, the people up for recruitment (entity index + 1, list order). An
    // AI gang's Recruit order (0x4CF0A0 L601-L866) appends the man it talks round; the
    // weekly hire 0x6D7080 culls the list and hires from its head, and 0x6D6070 L89-L107
    // empties it after the AI's turn. GOCS v64.
    const std::vector<std::uint32_t>& recruit_list(std::size_t g) const {
        static const std::vector<std::uint32_t> kNone;
        return g < recruit_lists_.size() ? recruit_lists_[g] : kNone;
    }
    void debug_list_recruit(std::size_t g, std::uint32_t index1) {
        if (g < recruit_lists_.size()) recruit_lists_[g].push_back(index1);
    }
    // Z2: as the Recruit sweep's accept lists a man (0x4CF0A0 L632-L720): onto gang g's
    // +0x27C and off the city's reserve city+0x124 (OrderSystem's unreserve).
    void debug_list_recruit_accepted(std::size_t g, std::uint32_t index1) {
        if (g >= recruit_lists_.size()) return;
        recruit_lists_[g].push_back(index1);
        reserve_list_.erase(std::remove(reserve_list_.begin(), reserve_list_.end(), index1),
                            reserve_list_.end());
    }
    // A test's free man to hire through the register (hire_listed):
    // a person of `tag` (26 / 27 / 29) and no gang, appended to the store (source 0xFF, a
    // runtime hire) at the human's HQ cell with fixed skills (40) and no RNG draw; a 29 carries the hood ctor's +0xB8 bit
    // (0x6F1AC0). Returns his entity index, SIZE_MAX with no human gang or no grid.
    std::size_t debug_mint_free_person(std::uint8_t tag);
    // S26: the city's reserve city+0x124, the free men the site supply 0x661160 may move
    // (entity index + 1, list order): section 5's L6 (0x434960 @0x453BC8) and every man the
    // supply mints (0x40829C). A gang's Recruit order takes its man off it (0x4CF0A0
    // L632-L720); the weekly hire's cull (0x6D7080 L160-L173) and the end of the AI's turn
    // (0x6D6070 L89-L107) put a free man back. GOCS v66.
    const std::vector<std::uint32_t>& reserve_list() const { return reserve_list_; }
    // S26: the persons the J9 decay 0x660E60 destroyed (index + 1; World::destroy_person).
    const std::vector<std::uint32_t>& destroyed_persons() const { return destroyed_; }
    // AMBIENT-DRIVERS (GOCS v96): the store slot of a pre-v96 writer's ambient
    // driver block and its size (one driver per car the old seeding walked).
    std::size_t legacy_driver_slot() const { return legacy_driver_slot_; }
    std::size_t legacy_driver_count() const { return legacy_driver_cars_.size(); }
    // Test hook: give this freshly loaded World a pre-v96 writer's store, the synthetic
    // drivers in their slot, each aboard its car and bound to it, the systems re-bound
    // over the grown store. False when the scene has no block.
    bool debug_seed_legacy_drivers();
    // S27: the city's hood list city+0x64 (entity index + 1, list order): section 5's L5
    // hoods (0x45C670 @0x453AAC). Its other writers are the hood's death (0x6F22D0 L1864 /
    // L3115) and the supply's top-up to 10 (0x661160 L225-L265: run_hood_top_up).
    // Derived: rebuilt from the scene's L5 records, then the minted members (hood_mints).
    const std::vector<std::uint32_t>& hood_list() const { return hood_list_; }
    // The hoods the top-up minted that are still on city+0x64 (entity
    // index + 1, mint order; they follow the L5 survivors on the list). GOCS v78.
    const std::vector<std::uint32_t>& hood_mints() const { return hood_mints_; }
    // Test/debug hook: one gang's weekly hire 0x6D7080 (ai_recruit) in isolation.
    void debug_run_ai_recruit(std::size_t g) { ai_recruit(g); }
    // Test/debug hook: the recruit wave (0x6D4690 step 7) with these quota teams;
    // returns each team's lieutenant and its Recruiting orders.
    std::vector<std::pair<std::size_t, std::vector<CapturedOrder>>> debug_ai_recruit_wave(
        std::size_t g, std::size_t pool_count, const std::vector<std::size_t>& quota_men) {
        std::vector<AiTeamWeek> teams;
        ai_recruit_wave(g, pool_count, quota_men, teams);
        std::vector<std::pair<std::size_t, std::vector<CapturedOrder>>> out;
        for (const AiTeamWeek& t : teams) out.push_back({t.men.empty() ? SIZE_MAX : t.men[0], t.orders});
        return out;
    }
    // Test/debug hook: task 30 0x6760B0's Recruiting batch for gang g (the orders
    // one call plants, before the wave's cull), and 0x568160's capacity for a kind.
    std::vector<Order> debug_ai_recruit_batch(std::size_t g) {
        if (grid_) {   // S25: the Exchange door test reads through these (a moved World)
            movement_.set_grid(&*grid_);
            civilians_.set_grid(&*grid_);
        }
        return ai_recruit_batch(g);
    }
    int debug_ai_order_capacity(OrderKind k) const { return ai_order_capacity(k); }
    // Run the AI week (the team binding and each team's 0x4917D0 week)
    // over a planned list with no task keys (one group, or as many as its
    // crew overflows make), the men the gang's free field units. Returns what
    // it keeps, each order bound to its man.
    std::vector<CapturedOrder> debug_ai_schedule_week(std::size_t g,
                                                      std::vector<CapturedOrder> planned);
    // W1 test hook: task 21 Sell Empty Land (0x691C20) for gang g, alone.
    bool debug_ai_sell_empty_land(std::size_t g) { return ai_sell_empty_land(g); }
    void debug_run_ai_purchases(std::size_t g) {
        if (g >= gangs_.size()) return;
        ai_buy_weapons(g);
        ai_buy_vehicles(g);
    }
    // Test/debug hook: one WeeklyAIThink pass for every AI gang
    // (the rollover's run_weekly_gang_ai, without the FBI engine ahead of it).
    void debug_run_gang_ai() { run_weekly_gang_ai(); }
    // Test/debug hook (AI-BUY-SETTLE): the rollover's Buy settle (0x49B700 case 6).
    void debug_settle_week_buys() { orders_.settle_week_buys(entities_); }
    // Test/debug hook (HUMAN-BUY-SETTLE): the human men's weekly order delete.
    void debug_delete_human_week_orders() { delete_human_week_orders(); }
    // Test/debug read: gang g's last AI week, the free men the binding
    // took (0x6D4690's pool count) and the men 0x6D7080's quota made lieutenants
    // of fresh teams. Diagnostic only: not saved, rewritten by every AI week.
    const std::vector<std::size_t>& debug_ai_week_free(std::size_t g) const {
        return ai_week_free_[g < 4 ? g : 0];
    }
    const std::vector<std::size_t>& debug_ai_week_quota(std::size_t g) const {
        return ai_week_quota_[g < 4 ? g : 0];
    }
    // Test/debug read: gang g's last AI week, each order planted with the type
    // of the task that planted it (0x6751F0's creating GangTask, ecx). Diagnostic
    // only: not saved, rewritten by every AI week.
    struct AiPlantNote {
        Order order;
        std::uint8_t task = 0;
    };
    const std::vector<AiPlantNote>& debug_ai_week_plants(std::size_t g) const {
        return ai_week_plants_[g < 4 ? g : 0];
    }
    // Test hook: a fixture that stages one weekly pass skips the opening plan.
    void debug_skip_opening_plan() { opening_plan_checked_ = true; }
    // The 0x41A1D0 flows alone.
    void debug_run_supply_flows() { run_supply_flows(); }
    // The 0x6DEED0 intel block me holds on rival (rebuilt
    // by every gang-AI think; debug_rebuild_intel runs the builder alone).
    const RivalIntel& intel(std::size_t me, std::size_t rival) const {
        return intel_[me & 3][rival & 3];
    }
    void debug_rebuild_intel(std::size_t me, std::size_t rival) {
        ai_rebuild_intel(me, rival);
    }
    // Test hooks: the report moves alone, and the classifier
    // on explicit pre-fill takings; set_income_task pins a classified id.
    std::array<std::array<std::int32_t, 2>, 4> debug_takings_reports() {
        return run_weekly_takings_reports();
    }
    void debug_income_classifier(
        const std::array<std::array<std::int32_t, 2>, 4>& pre) {
        run_weekly_income_classifier(pre);
    }
    const GangStrategy& debug_strategy(std::size_t g) const { return strategies_[g & 3]; }
    // The 0x6761B0 scout batch with `slots` idle units of gang g.
    std::vector<Order> debug_plan_scouts(std::size_t g, int nibble, std::size_t slots) {
        std::vector<std::size_t> units(slots, 0);
        std::vector<int> per_unit(slots, 0);
        std::vector<CapturedOrder> planned;
        std::size_t u = 0;
        ai_plan_scouts(g, nibble, units, u, planned, per_unit);
        std::vector<Order> out;
        for (const CapturedOrder& c : planned) out.push_back(c.order);
        return out;
    }
    void debug_set_income_task(std::size_t me, std::size_t rival, int task) {
        intel_[me & 3][rival & 3].income_task = task;
    }
    // Test/debug hook: one weekly population upkeep pass.
    void debug_run_weekly_population() { run_weekly_population(); }
    // P3: the AI's specialist hire on its own (Recruit Lawyer 0x676D60 / Recruit Accountant
    // 0x6768D0; ai_recruit_specialist), the order batch dropped.
    void debug_ai_recruit_specialist(std::size_t g, std::uint8_t tag) {
        std::vector<std::uint32_t> sites;
        ai_recruit_specialist(g, tag, sites);
    }
    // Test/debug hook: the 0x609CF0 site gate, no draw.
    bool debug_site_has_door(int fc, int fr) {
        if (grid_) civilians_.set_grid(&*grid_);
        return civilians_.site_gate(fc, fr, movement_, nullptr);
    }
    // Front-end sandbox knobs (Game Options page, sub_654C50 path): applied by
    // the app AFTER load() — the scenario boot itself always resets to 100%.
    // Retail keeps ONE strength byte (city+0xA04) for the legal
    // (0x627A20) and illegal (0x6ED5C0) income, the warehouse lane and the
    // type-2 quote — the knob writes the live table copy too.
    void set_economy_strength(int pct) {
        economy_strength_ = pct;
        if (econ_state_) econ_state_->strength_pct = pct;
    }
    int economy_strength() const { return economy_strength_; }
    // ---- scenario/victory lane ----------------------------------------------
    // Menu Opponents 0..3 (Passive/Normal/Aggressive/Random) -> the section-25
    // blob byte +21 the AI systems consume (recruit caps/pool cull, succession
    // profile bands). The original copies the menu options record over the
    // blob at every scenario start, so the app applies
    // this AFTER load(), mirroring set_economy_strength. Value 3 (Random)
    // stays 3: each consumer rolls its own band (the ctor-profile model).
    void set_opponents_ai(int v) {
        victory_.opponents_ai = v < 0 ? 0 : v > 3 ? 3 : v;
    }
    int opponents_ai() const { return victory_.opponents_ai; }
    // Short-Game/menu victory override (page 8: gametype 1/2/3 +
    // targets -> VictoryInfo): applied AFTER load() like the
    // knobs above. Also the test surface for the type 1/2/3 win/lose branches.
    void set_victory(const VictoryInfo& v) { victory_ = v; }
    // ---- end scenario/victory lane -------------------------------------------
    // WATCH-SCATTER: the watch window's write of person +0x84 bit 0x800000.
    // on: SetTarget 0x4A91C0 L66-L77 sets it on a class 27..31 man (tag 0x1B..0x1F) of an AI
    // gang (0x407AF4) that is not the local gang, in single player. off: the window's
    // 0x4A8C90 clears it on a gang person (0x712D30: class 26..31). False when nothing
    // changed.
    bool set_watch_scatter(std::size_t idx, bool on) {
        auto& all = entities_.all_mutable();
        if (idx >= all.size()) return false;
        Entity& e = all[idx];
        if (e.kind != EntityKind::Person) return false;
        if (on) {
            if (e.raw_tag < 0x1B || e.raw_tag > 0x1F) return false;
            if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= gangs_.size()) return false;
            if (gangs_[static_cast<std::size_t>(e.gang)].human) return false;
        } else if (e.raw_tag < 26 || e.raw_tag > 31) {
            return false;
        }
        if (e.watch_scatter == on) return false;
        e.watch_scatter = on;
        return true;
    }
    // New Game page: rename the human gang's leader.
    void set_human_gang_name(const std::string& name) {
        for (GangDef& g : gangs_)
            if (g.human) { g.name = name; break; }
    }
    // Test/debug hook: run N raw sim ticks (orders + movement, no week rollover).
    void debug_run_ticks(int n);
    // Weekly fire passes for tests that drive the rollover manually.
    void debug_run_fire_week() {
        // ---- fire system ----
        FireContext fc;
        fc.grid = grid_ ? &*grid_ : nullptr;
        fc.entities = &entities_;
        fc.econ = econ_state_ ? &*econ_state_ : nullptr;
        fc.economy = economy_ ? &*economy_ : nullptr;
        fc.justice = &justice_;
        fc.gangs = &gangs_;
        fc.telemetry = &telemetry_;
        fire_.weekly_pre_works(fc, *rng_);
        if (grid_) weekly_works_pass(*grid_, gangs_, nullptr);
        fire_.weekly_ruins_mark(fc);   // 0x527640's state-3 arm, then the raze
        fire_.weekly_ruins_raze(fc);
        fire_.weekly_post_works(fc, *rng_);
        // ---- end fire system ----
    }

    // Movement wiring (app supplies the data-side tables; core owns the system).
    void set_actions_table(const data::ActionsTable* t) {
        actions_table_ = t;
        movement_.set_actions(t);
    }
    // Combat tables for the kill/shoot executors (app-loaded XTX).
    void set_combat_tables(const data::HitDamageTables* t) { combat_tables_ = t; }
    // Crime table for the justice pipeline (suspicion/sentence/investigation)
    // and the order executors' Crime-table waits (the collect
    // sweep's CrimeTime[7]).
    void set_crime_table(const data::CrimeTable* t) {
        crime_table_ = t;
        justice_.set_crime_table(t);
        orders_.set_crime_table(t);
        meetings_.set_crime_table(t);   // U7: the crew prune (0x522EA0 L86-L101)
    }
    // Data\Constants.txt service (0x72AED0's 138 globals): population targets,
    // election gates/costs, bribe quotes, hire-pool attitude rolls, court
    // verdict multipliers. Consumers fall back to the stock values when absent.
    void set_constants(const data::GameConstants* c) {
        constants_ = c;
        justice_.set_constants(c);
    }
    const data::GameConstants* constants() const { return constants_; }
    // Business Suspicion.txt (150 legal kinds x 15 illegal types cover-quality
    // matrix, city-ctor load @0x651936): 0 = no cover, 1 = plausible front,
    // 2 = perfect front. Drives premises_suspicion() below.
    void set_suspicion_table(const data::IntTable* t) { suspicion_table_ = t; }
    // W19-2 generation/combat tables (§9; app-loaded XTX):
    // Cart.xtx melee reactions, Character Generation.xtx archetype skill
    // rolls, Hoods.xtx predefined named hoods.
    void set_cart_table(const data::CartTable* t) { cart_table_ = t; }
    // The goal-13 exchange, on whenever both tables are loaded; off is
    // the tests' way to the one-roll path (OrderSystem::set_close_combat).
    void set_close_combat(bool on) { orders_.set_close_combat(on); }
    bool close_combat() const { return orders_.close_combat(); }
    void debug_stage_fight(std::size_t att, std::size_t def, std::uint32_t def_word) {
        orders_.debug_stage_bout(att, def, def_word, movement_, *rng_);
    }
    void set_chargen_table(const data::CharGenTable* t) { chargen_table_ = t; }
    void set_hoods_table(const data::HoodsTable* t) { hoods_table_ = t; }
    const data::HoodsTable* hoods_table() const { return hoods_table_; }
    // The 40 predefined-hood used flags (Hoods.xtx +0x00 runtime byte; the
    // save section-4 hood_used round-trip — seeded at scenario load, marked
    // by hires, serialized in the GOCS v26 tail).
    const std::array<std::uint8_t, 40>& hoods_used() const {
        return hoods_used_;
    }
    // ---- the paper's +1260 milestone lead ------------------------
    // 0x596640 runs MOBSTER TAKES CONTROL (0x59BE10), the wealth ladder
    // (0x59C1B0), the weekly-take ladder (0x59C6B0) and the army ladder
    // (0x59CB10) in that order, each only while the front-page lead slot
    // (+15336 headline / +15340 sub-line / +15308 photo subject) is empty;
    // each latches the newly crossed tiers into gang+1260 and prints the gang
    // with the highest. Built once per rollover; the app's front page reads
    // it (an empty headline = none of these fired this week).
    // The event-book generators run AHEAD of the milestones in
    // 0x596640 order: BROKE! 0x59D0B0 over the cat-20 records, LOCAL
    // WARLORD DEAD! 0x59CE50 over cat 19 (a successor seizes the empire),
    // LOCAL WARLORD DEAD! 0x59A510 over the cat-6 deaths of a gang command
    // (record byte0 bit 7). LUCKY'S IN TOWN! 0x59BAF0 is NOT ported (see
    // run_weekly_news_milestones).
    struct NewsLead {
        std::string headline;               // +15336
        std::string subline;                // +15340
        std::uint32_t subject_index1 = 0;   // +15308: the boss (photo)
        // A photo subject that was a rolled recruitment-pool candidate
        // had no entity: its name keyed the PERSONNEL portrait seed.
        // LUCKY'S IN TOWN! names the listed person by index, so the
        // sim no longer writes this; the field stays (GOCS v53 tail).
        std::string subject_name;
        std::uint32_t week = 0;
        // VICTIMS OF HATE! 0x59D310 only: the first eight cat-6 records'
        // portraits (+15348.. / their subjects +15380..), index1 each.
        std::vector<std::uint32_t> photos;
        bool empty() const { return headline.empty(); }
    };
    const NewsLead& news_lead() const { return news_lead_; }
    // The two generators 0x596640 runs AFTER the app-side
    // campaign / race / MAYOR SLAMS block — VICTIMS OF HATE! 0x59D310
    // (@0x596FB0: >= 8 cat-6 records and an empty slot) and the era
    // fallback 0x59D4A0 (@0x597E65: an empty slot) — built only when
    // news_lead() is empty. The front page takes it only when its own
    // retail generators between the two runs left the slot empty too.
    const NewsLead& news_late_lead() const { return news_late_lead_; }
    // 0x59D4A0's text for a paper built at `week` (city+0x2594): week 0 =
    // GANG WARFARE COMES TO TOWN!; otherwise one of eight era stories.
    // Retail picks with the CRT `rand() & 7`: draws it on the sim
    // stream at the rollover (news_late_lead() then carries the story);
    // this week-hash pick only serves a paper with no rollover behind it.
    static NewsLead news_era_lead(std::uint32_t week);
    // 0x59D4A0's text for pick 0..7 (`rand() & 7`), week != 0.
    static NewsLead news_era_story(std::uint32_t week, std::uint32_t pick);
    // The paper's week digest, rolled at the end of every rollover
    // and rebased at every load / session build (the only feed: the app and
    // the session tick read this one).
    const NewsDigest& news_digest() const { return news_digest_.digest(); }
    // 0x596640's lead slot +0x3BE8 is still empty when the era
    // fallback's turn comes (@0x597E65): no election result, milestone
    // lead, campaign pair, race begin, ROTTEN TO THE CORE!, MAYOR SLAMS THE
    // MOB or VICTIMS OF HATE! claimed it.
    bool news_front_slot_free() const;
    // The front page's lead-slot ladder in 0x596640's program
    // order (the one composer: headline, sub-line, photo subject, photo
    // grid). Pure; `d` is a digest, normally news_digest().
    NewsLead compose_front_page(const NewsDigest& d) const;
    // The selection the rollover made, frozen for the printed week
    // (retail builds the paper once, at 0x596640; GOCS v55 tail). Empty =
    // no rollover stored one (the opening paper, a pre-v55 load): the paper
    // composes from the digest instead.
    const NewsLead& news_front_page() const { return news_front_page_; }
    // 0x599520's trigger + target: -2 no declaration, -1 a story with no
    // named gang (strict argmax of the mayor hostility channel), else g.
    int news_crackdown_target() const;
    // 0x59B9C0: the lawyers' employed-police books summed, > 100.
    bool news_fbi_dismissal() const;
    // The first gang (city[127+g] order) with a type-15 / type-17 record
    // this week, or -1.
    static int news_camp_lead_gang(const NewsDigest& d);
    // The paper's person name: the designated boss's gang-derived identity,
    // else `"nick" surname` from retail's getters (T1; person_name_parts).
    std::string news_person_nick_sur(std::size_t ent_idx) const;
    // / (8): a lieutenant's allocated area, his +0x164 BitGrid
    // over the blocks (0x756FE0's mask-8 tint; GOCS v55 tail). Null = none.
    const std::vector<std::uint8_t>* lieutenant_area(std::uint32_t index1) const;
    // 0x755FF0's +0x200 & 8 arm over a block rect: toggle, skipping blocks
    // in another lieutenant's grid (@0x7561BD) and blocks unknown to the
    // gang (block+106+g == 0). Returns the blocks toggled.
    int toggle_lieutenant_area(std::uint32_t index1, int bc0, int br0, int bc1,
                               int br1);
    // 0x5954E0's L2 line (R7 settled: vt+252 = 0x526A40 reads the
    // Economics.xtx row's five name columns: 0 "A X", 1 "the X", 2 "at the
    // X", 3 "of the X", 4 "on the X"). Empty off a lot.
    std::string news_context_line(int fine_col, int fine_row, int style) const;
    // 0x595F70 the crime text ("crimes against the community" for
    // a null crime and every unlisted kind).
    std::string news_crime_text(const CrimeEvent* crime) const;
    // The closed week's rows c + d (Law cat 2, ahead of g / l) and
    // k (Crimes cat 1), built at the rollover (GOCS v55).
    const std::vector<std::string>& news_law_lines() const { return news_law_lines_; }
    const std::vector<std::string>& news_crime_lines() const { return news_crime_lines_; }
    // The closed week's press records + the row-o press-office
    // mask (0x596640 L744-973): blocks in the 11x11 window of a block whose
    // centre is a type-7 lot run by a gang other than the human's (0x411E80)
    // print no bid / set-up stories.
    const std::vector<OrderSystem::NewsEvent>& news_closed_events() const {
        return orders_.news_closed_events();
    }
    bool news_press_masked(int fine_col, int fine_row) const;
    void rebase_news_digest() const { news_digest_.rebase(*this); }
    // (rows b + h): the closed week's
    // Deaths section (Press_AddNewsItem cat 6) as 0x596640 prints it — the
    // header "The following people lost their lives in the previous week",
    // then 0x59A510 per type-6 record, gang commands first (pass 1, record
    // byte0 bit 7), then everyone else (pass 2). Built at the rollover from
    // the week's death book (core/sim/news_sections.cpp); the book itself
    // is cleared weekly (retail 0x437D70 at every week end). GOCS v42.
    const std::vector<std::string>& news_death_lines() const {
        return news_death_lines_;
    }
    // The weekly top-6 most-wanted table city+0x1E4 (core/sim/
    // top_six.*), rebuilt at rollover step 39 (0x5C4C20); the live slots in
    // rank order (index1 each) as 0x6635D0 leaves them. GOCS v50.
    std::vector<std::uint32_t> top_six() const {
        return top_six_live(top_six_, entities_.all());
    }
    const TopSix& top_six_table() const { return top_six_; }
    void rebuild_top_six();
    // The 0x596490 recase (lower every capital but a word's first; the
    // leading word keeps its capital only when its first two chars are
    // capitals; word breaks are space . , -) and the 0x5955D0 location L1
    // (the street composer, recased, a leading "the " -> "at the ").
    static std::string news_recase(std::string s);
    std::string news_location_l1(int fine_col, int fine_row) const;
    std::string news_chief_name(std::int32_t roll) const;   // j
    // The persons embedded in the mayor org and the F.B.I. department
    // (city[169]+72, city[168]+72; rows 0x4FE990 L806-845). Authored in section 5's
    // tail and section 10's head walk, rolled at citygen. Their names go through the
    // one getter every person uses (vt+0x70 / +0x74 = 0x5A3A10 / 0x5A3A40 over
    // Names.dat, 0x58DEC0). `bribed` is +0x24 bits 16-19 per gang (0x5A3B50, 0x5A3C10).
    struct OfficialPerson {
        std::uint16_t ethnic = 0, first = 0, second = 0;
        std::uint8_t female = 0;
        std::uint8_t bribed = 0;
    };
    static constexpr int kOfficialMayor = 0, kOfficialFbiHead = 1;
    const OfficialPerson& official_person(int which) const {
        return official_persons_[which == kOfficialMayor ? 0u : 1u];
    }
    // false when the pools are not loaded.
    bool official_name(int which, std::string& first, std::string& surname) const;
    void debug_set_official_bribed(int which, std::uint8_t mask) {
        official_persons_[which == kOfficialMayor ? 0u : 1u].bribed = mask;
    }
    // Where he stands; col -1 in a generated city, which carries no section 2.
    struct OfficialPost { int col = -1, row = -1; };
    OfficialPost official_post(int which) const {
        return official_post_[which == kOfficialMayor ? 0u : 1u];
    }
    void replace_chief(int which);                          // 0 police, 1 F.B.I.
    // The generators' person name: "%s `%s' %s" for the gang types
    // 28/29/31 and the command (0x43AB60 detail+0xC bit 0x8000), else
    // "%s %s" (0x59A510 L87-118). T1: the triple is retail's getters (vt+0x70 / +0x74 and
    // the nickname nicks[+0x70]); the forename stands in for the nickname only without one.
    std::string news_person_name(std::uint32_t index1) const;
    // City[127+g]'s printed name (the campaign / poll stories): the
    // command's news_person_name, else the gang name.
    std::string news_command_display_name(std::size_t g) const;
    std::uint32_t news_latch(std::size_t g) const {
        return g < 4 ? news_latch_[g] : 0;
    }
    // Test/debug hook: pre-latch milestone bits (isolate one generator).
    void debug_set_news_latch(std::size_t g, std::uint32_t bits) {
        if (g < 4) news_latch_[g] = bits;
    }
    // Test/debug hook: a person dies by `cause` (0 explosion /
    // 1 fire / 2 other) through the same count_kill the death sites use.
    void debug_kill_person(std::uint32_t index1, std::uint8_t cause) {
        auto& all = entities_.all_mutable();
        if (index1 == 0 || index1 > all.size() || !all[index1 - 1].alive)
            return;
        all[index1 - 1].alive = false;
        all[index1 - 1].action = 13;
        telemetry_.count_kill(index1, cause);
    }
    // Test/debug hooks: one order-system tick, a raw armory write,
    // the dispatch arming and the death gun sweep.
    void debug_tick_orders() {
        reanchor_systems();
        orders_.set_person_update(true);   // S32: one call = one person update
        orders_.tick(movement_, entities_, *rng_, 1);
    }
    void debug_set_armory(std::size_t g, int slot, std::int32_t v) {
        if (slot >= 0 && slot < kArmorySlots &&
            armories_.size() >= (g + 1) * kArmorySlots)
            armories_[g * kArmorySlots + static_cast<std::size_t>(slot)] = v;
    }
    void debug_arm_dispatched(std::size_t g,
                              const std::vector<CapturedOrder>& planned) {
        arm_dispatched_members(g, planned);
    }
    void debug_reap_dead_weapons() { reap_dead_weapons(); }
    // Test/debug hook: the 0x460300 person weekly pass alone.
    void debug_run_weekly_person_upkeep() { run_weekly_person_upkeep(); }
    void debug_run_weekly_entity_sweep() { run_weekly_entity_sweep(); }
    // Test/debug hook: the rollover's week step + the paper.
    void debug_news_at_rollover() {
        ++week_;
        run_weekly_news_milestones();
        run_weekly_news_deaths();
    }
    // Test/debug hook: the rollover's closing paper step alone.
    void debug_close_front_page() { close_front_page(); }
    // ---- W19-3: the HoF scorer feeds (0x667DA0 inputs) --------------------
    // The crime composite is `+1248 + +1264 + +1268` = the
    // weekly HIGH-WATER of legal + illegal income (raised at the finance
    // core's tail) + the CURRENT week's two lanes. Retail zeroes
    // the +0x4F0..+0x510 block every week (0x6D6860 @0x6D6AA2 / 0x6D6070
    // @0x6D624A, both run from the post-rollover driver 0x7669D0
    // E1 corrected), so there is no lifetime sum; the recode's live ledger
    // is that current week (seeded from the s6-9 ledger rows on a retail
    // import, which therefore count once, not twice).
    std::int64_t hof_crime_composite(std::size_t g) const {
        if (g >= 4) return 0;
        std::int64_t v = hof_base_[g][4];
        if (g < gangs_.size())
            v += gangs_[g].ledger.legal_income +
                 gangs_[g].ledger.illegal_income;
        return v;
    }
    // Kills = the authored +1232 base, as retail: KILL-CREDIT (the user's ruling
    // 2026-11-27.1) - the gang command's +0x4D0 has no in-play writer (ctor
    // 0x6CAB20 @0x6CB39D, the stream loads 0x4474A0 @0x44770D / 0x6CCD60 @0x6CCF61 and the
    // HoF read 0x667DA0 @0x6680A4 only), so the recode's W19-3 session credit is gone.
    std::int32_t hof_kills(std::size_t g) const {
        if (g >= 4) return 0;
        return hof_base_[g][0];
    }
    // The +1236/+1240/+1244 fields the scorer ADDS to the live metrics —
    // weekly HIGH-WATER marks (blocks / members / wealth rating,
    // raised at the finance core's tail; seeded from the authored s6-9
    // record, persisted in the GOCS v28 tail (b)). +1248 (the crime one)
    // rides hof_crime_composite above.
    std::int32_t hof_base_blocks(std::size_t g) const {
        return g < 4 ? hof_base_[g][1] : 0;
    }
    std::int32_t hof_base_members(std::size_t g) const {
        return g < 4 ? hof_base_[g][2] : 0;
    }
    std::int32_t hof_base_wealth(std::size_t g) const {
        return g < 4 ? hof_base_[g][3] : 0;
    }
    // W19-3 career stamp — the retail gang ctor's GetTickCount id
    // (cmd+2084, serialized verbatim; row 34): the HoF writer's
    // same-person dedupe key. Core keeps it ZERO (fresh boots stay
    // deterministic — the two-boot hash probes); the APP stamps a
    // wall-clock id per career and the GOCS v26 tail round-trips it, so
    // a resumed save keeps updating ITS row while a new career inserts.
    std::uint32_t career_stamp() const { return career_stamp_; }
    void set_career_stamp(std::uint32_t s) { career_stamp_ = s; }
    // Premises base suspicion (IllegalPremises_SetBaseSuspicion 0x6EC950) off the
    // resolved front cell `host` (+0x56 / +0x58 after 0x5C4610): the Crime row's suspicion
    // byte (crimeRow(ill_type); 10 stands in without Crime.xtx) times 0x6EC950's arm
    // (core::premises_suspicion_multiplier: a type-3 front with no works takes its Business
    // Suspicion cover x4 / x2 / x1; a type-9 front with no works x2 on ill 0/3/4/5/7/9;
    // under works, any other type x4), as a byte. PREMISES-WEEKLY-RESTAMP: aligned
    // with 0x6EC950 on the type-3-under-works, type-9 and type-5 / other arms. `prior` is
    // returned when no arm writes (a cover byte other than 0 / 1 / 2).
    int premises_suspicion(const Cell& host, int ill_type, std::uint8_t prior = 0) const;
    // 0x5C4610 (thunk 0x408AEE) on a fine point: a type-3 / type-9 part cell answers its
    // master (vt+0x11C); any other cell, itself. Null off the map.
    const Cell* premises_front_cell(std::uint16_t col, std::uint16_t row,
                                    std::uint16_t* out_col = nullptr,
                                    std::uint16_t* out_row = nullptr) const;
    // Names.dat pools (loader 0x58DB50): civilian owner display names.
    void set_names(const data::NamesDat* n) { names_ = n; }

    // ---- universal ownership (05_economy §2/§3) ------------
    // Every business/building cell resolves to an owner: the running gang
    // (HQ buildings, bought/built businesses, premises hosts), the city
    // (municipal), or a civilian owner person — the tag-15 occupier whose
    // 4 per-gang attitude stats live on the cell (occ_hostility/occ_fear).
    struct OwnerInfo {
        enum class Kind : std::uint8_t { None, Civilian, Gang, City } kind =
            Kind::None;
        int gang = -1;         // Kind::Gang: gangs() index
        std::string name;      // display name (owner person / gang / the city)
        // Civilian owners: attitude toward `toward_gang` — the extortion
        // resistance channel ((hostility - fear + 256) >> 1; 128 = neutral).
        int resistance = 128;
    };
    OwnerInfo owner_at(int fine_col, int fine_row, int toward_gang = -1) const;
    JusticeSystem& justice() { return justice_; }
    const JusticeSystem& justice() const { return justice_; }
    // The tag-15 keepers' witness machinery (core/police/witness.h).
    WitnessSystem& witnesses() { return witnesses_; }
    const WitnessSystem& witnesses() const { return witnesses_; }
    // Economics.xtx rows (guard/patrol/post quota columns +0x47..+0x4A and
    // +0x80 for the police roster formers). Optional: without it the
    // formers fall back to the civic-station defaults.
    void set_economics_table(const data::EconomicsTable* t) {
        economics_ = t;
    }
    // Police roster head-counts (the 0x61C550 debug page lines):
    // guarding / patrolling / investigating / on backup / station posts.
    struct PoliceRosterCounts {
        int guard = 0;
        int patrol = 0;
        int investigation = 0;
        int backup = 0;
        int posts = 0;
    };
    PoliceRosterCounts police_roster_counts() const;
    MeetingSystem& meetings() { return meetings_; }
    const MeetingSystem& meetings() const { return meetings_; }
    // Live police raid squads (machine; world.cpp owns the
    // execute step). Read surface for the UI/tests, like meetings().
    const PoliceRaidSquads& raid_squads() const { return raid_squads_; }
    // Test hook (squad pins): run the weekly raid trigger pass alone —
    // heat check, target pick, squad dispatch (or the no-force fallback).
    // Both raid hooks re-anchor the systems first, as debug_tick_orders does: a
    // squad that boards its car walks its leader there through movement_, whose
    // grid and store pointers are a moved World's until the next tick.
    void debug_run_police_raids() {
        reanchor_systems();
        run_police_raids();
    }
    // Test hooks (RAID-RECLASS stage 3): the justice weekly alone (the F.B.I.
    // custody walk 0x4F4340 inside prisoner_pass and the World's half of it), and the held
    // commands' per-tick slot 0x462F30 alone.
    void debug_run_justice_weekly() {
        reanchor_systems();
        run_justice_weekly_core();
    }
    void debug_run_held_release() { run_held_release(); }
    // Test hook: the person weekly notoriety decay alone.
    void debug_run_person_upkeep() { run_weekly_person_upkeep(); }
    // Test hook: the FBI laundering/fencing raid pass alone.
    void debug_run_fbi_laundering_raids() {
        reanchor_systems();
        run_fbi_laundering_raids();
    }
    // Test hook: the FBI payroll crackdown pass alone.
    void debug_run_fbi_payroll_crackdown() { run_fbi_payroll_crackdown(); }
    // Test hook: one illegal-premises weekly tick on a cell.
    void debug_run_premises_cell(Cell& c) { weekly_premises_cell(c); }
    void debug_run_charity_weekly(Cell& c) { charity_weekly_cell(c); }
    // Test hook: the weekly ownership census alone.
    void debug_run_ownership_census() { run_ownership_census(); }
    int debug_cell_host_gang(const Cell& c) const { return cell_host_gang(c); }
    // Test hook (beat scale): run the weekly staffing/former pass
    // alone so the mayor-sentiment patrol budget is observable.
    void debug_run_police_upkeep() { police_weekly_upkeep(); }
    // Test hooks (A7 / A9): the backup squads as the pump holds
    // them (squads, and their men summed), a squad planted as a stale store
    // would leave it, and an officer dropped off the duty map (the state of
    // one a save import brought in).
    std::size_t debug_backup_squads() const { return backup_squads_.size(); }
    std::size_t debug_backup_squad_men() const {
        std::size_t n = 0;
        for (const PoliceBackupSquad& sq : backup_squads_) n += sq.men.size();
        return n;
    }
    void debug_plant_backup_squad(std::uint32_t head, std::uint32_t car1,
                                  std::vector<std::uint32_t> men) {
        PoliceBackupSquad sq;
        sq.head = head;
        sq.car1 = car1;
        sq.men = std::move(men);
        backup_squads_.push_back(std::move(sq));
    }
    void debug_forget_police_duty(std::size_t entity_index) {
        police_duty_.erase(static_cast<std::uint32_t>(entity_index));
    }
    // Test hook: the legal master's weekly money tick alone.
    bool debug_run_master_money(Cell& c);
    // Assets' business pass 0x4B5AF0 (the open / close flag writes; returns the
    // ORDER 2 Run Business sites; the Assets handler, case 41, runs it) and its premises
    // take 0x6EC840. Public for the pins.
    std::vector<std::uint32_t> ai_business_pass(std::size_t g);
    int ai_front_take(const Cell& c) const;
    // One officer's duty for the police-standing probe:
    // role -1 = not on the duty map.
    // ring_*: a station post man's un-jittered 0x60BAB0 ring point (the door
    // point indoors), -1 when none; transient (not saved).
    struct PoliceDutyView {
        int role = -1, station = -1;
        bool authored = false;
        int ring_col = -1, ring_row = -1, ring_sx = 0, ring_sy = 0;
    };
    PoliceDutyView police_duty_view(std::size_t entity_index) const;
    bool debug_police_anchor(const Cell& c) const { return police_anchor_cell(c); }
    // S25: task 30's site test (0x675F50) on one cell.
    bool debug_ai_recruit_site(const Cell& c) const { return ai_recruit_site(c); }
    // The pacing probe's run-to-run spread: skip n draws of the sim stream.
    void debug_burn_rng(int n) {
        for (int i = 0; i < n; ++i) (void)rng_->next_u32();
    }
    // The attack orders the rivals' planner made at the last rollover (tasks 55 /
    // 56 / 57 / 58 / 59 / 60), before the crew scheduling: who planned what, at
    // whom, from which task. A read for tests and soaks; not saved.
    struct AiAttackNote {
        std::uint8_t gang = 0, target = 0, task = 0;
        OrderKind kind = OrderKind::GoTo;
        std::uint16_t flags = 0, col = 0xFFFF, row = 0xFFFF;
        std::uint32_t target_index1 = 0;
    };
    const std::vector<AiAttackNote>& ai_attack_notes() const { return ai_attack_notes_; }
    // Test hooks: the 55 / 56 / 57 style roll, and task 12's
    // candidates as packed cells (row << 16 | col).
    static int debug_ai_income_style(int child, int stance, IRng& rng);
    // One income attack (task 55 / 56 / 57) or Stop Them Winning (59) of gang g on
    // `target`, on fresh intel and with the gang's whole roster to man it: the
    // orders it made.
    std::vector<AiAttackNote> debug_plan_attack(std::size_t g, std::size_t target, int task);
    // PLANNER-SITE-PROBE: task 6's site rank (0x692140) and task 15's spiral test
    // (0x690F50), with their 0x609F40 draws on `rng`. host = -1 / -1 with no host.
    int debug_illegal_site_rank(std::size_t g, std::uint32_t bx, std::uint32_t by, int kind,
                                IRng& rng, int& host_col, int& host_row) {
        const Cell* host = nullptr;
        const int cls = ai_illegal_site_rank(g, bx, by, kind, rng, host);
        host_col = host ? host->fine_col : -1;
        host_row = host ? host->fine_row : -1;
        return cls;
    }
    bool debug_extort_site(std::size_t g, int x, int y, IRng& rng) {
        return ai_extort_site(g, x, y, rng);
    }
    // TASK3-CANDIDATES: task 3's gate (0x68FDD0), frontier test (0x68FAD0), its
    // candidate list (0x68FF20) as packed cells (row << 16 | col), the list after the 0x4FA550
    // sort with the 0x6906E0 key, the key itself and the price. The scans and the sort draw
    // on `rng`.
    bool debug_buy_legal_gate(std::size_t g) const { return ai_buy_legal_gate(g); }
    bool debug_buy_legal_frontier(std::size_t g, IRng& rng) {
        return ai_buy_legal_scan(g, rng, nullptr);
    }
    std::vector<std::uint32_t> debug_buy_legal_candidates(std::size_t g, IRng& rng, bool sorted);
    int debug_legal_kind_cmp(std::size_t g, int a, int b) const {
        return ai_legal_kind_cmp(g, a, b);
    }
    std::int64_t debug_legal_price(std::uint32_t col, std::uint32_t row) const;
    // NEW-HQ: task 43's site lists (0x692710 sweep 0, 0x692ED0 sweep 1; blocks
    // packed (by << 16) | bx, list order), the HQ move 0x6DBC70 / hideaway move 0x6DBC40
    // onto the premises at (col, row), and the +0x1FC list (cells packed (row << 16) | col).
    std::vector<std::uint32_t> debug_new_hq_sites(std::size_t g, int sweep) const {
        return ai_new_hq_sites(g, sweep);
    }
    bool debug_move_hq(std::size_t g, std::uint32_t col, std::uint32_t row, bool hideaway) {
        const Cell* c = grid_ ? grid_->at(col, row) : nullptr;
        if (!c || g >= gangs_.size()) return false;
        if (hideaway) ai_move_hideaway(g, *c);
        else ai_move_hq(g, *c);
        return true;
    }
    std::vector<std::uint32_t> debug_premises_list(std::size_t g) {
        std::vector<std::uint32_t> out;
        for (const Cell* c : ai_premises_list(g))
            out.push_back((static_cast<std::uint32_t>(c->fine_row) << 16) | c->fine_col);
        return out;
    }
    // Not const: the candidates run 0x609F40 (its draw) on the world's stream.
    std::vector<std::uint32_t> debug_rob_candidates(std::size_t g) {
        std::vector<std::uint32_t> out;
        for (const Cell* x : ai_rob_candidates(g))
            out.push_back((static_cast<std::uint32_t>(x->fine_row) << 16) | x->fine_col);
        return out;
    }
    // A pre-S35 save's retired hire pool. The writer emits this many
    // placeholder records at every pool site (0 in play), so a test can write the old
    // image; the loader reads the count, skips the records and clears it at the end.
    void debug_set_legacy_hire_pool(std::uint32_t n) { legacy_hire_pool_n_ = n; }
    std::uint32_t debug_legacy_hire_pool() const { return legacy_hire_pool_n_; }
    // Test hook (prisoner actions): run the weekly knowledge pass
    // (W4 interrogation resolution) alone — the live path sweeps
    // fabricated abductions at the next tick (no captor Kidnap order).
    void debug_run_weekly_knowledge() { run_weekly_knowledge(); }
    void debug_run_weekly_crew_morale() { run_weekly_crew_morale(); }
    // Gang g's people (entity indexes) in the order 0x6CFB30 walks its lists for the
    // weekly reset (the pool, the heads each after his men, the posted managers, the
    // specialists; world.cpp has the lines). Any per-person weekly pass that walks the
    // gang's lists in retail takes this order.
    std::vector<std::size_t> weekly_reset_order(std::size_t g) const;
    // The last patrol budget the beat former computed (formula pin:
    // committed*(sum(hostility-counter)/4+355)/1320).
    int debug_last_patrol_budget() const { return last_patrol_budget_; }
    PoliticsState& politics() { return politics_; }
    const PoliticsState& politics() const { return politics_; }
    // The mayor org's per-gang sentiment channels (14).
    CivicSentiment& mayor_sentiment() { return mayor_; }
    const CivicSentiment& mayor_sentiment() const { return mayor_; }
    // / S16: the police chief's per-gang bytes. GOCS v63.
    PoliceChief& police_chief() { return chief_; }
    const PoliceChief& police_chief() const { return chief_; }
    // (Gang_ElectionCampaignWeight 0x4BD890, -15): the
    // Teamsters election weight — 0 without a Teamsters racket, 1 with
    // any, 3 when a racket's front resolves to the Trade Union building
    // (legal kind 113). It allocates the vacant industrial blocks
    // between the campaigning gangs in the >= 3-way tally (0x4BC3F0).
    int election_campaign_weight(std::size_t g) const;
    // The race tally — 0x4BD310's count dispatch (< 2 candidates:
    // cleared; 2: the two-way influence split 0x4BC1D0; >= 3: the six-slot
    // Ward_DistributeSupport 0x4BC3F0), written into politics().tallies.
    void election_tally();
    // 0x4BDA70: gang g's support count over its election bitmap `bm`
    // (W*H block bits, row-major; the gang's territory + allocated vacant
    // blocks) — hostile blocks drop, reluctant ones are trimmed, the
    // survivors counted. `bm` is rewritten to the counted set.
    int election_support(int g, std::vector<std::uint8_t>& bm) const;
    // The race poll 0x4BCC50 — re-tally, then the 1-based slot
    // with the strictly greatest tally (0 when every tally is 0); its tally
    // in *lead.
    int election_poll(std::int32_t* lead = nullptr);
    // The slot's candidate: a gang index for an extra (slots 3..6), -1 for
    // the NPC principals / an empty slot.
    int election_slot_gang(int slot) const;

    // ---- player politics verbs (wave 12) ----------------
    // The lawyer/accountant order surfaces (49). All mirror the sim
    // executors' semantics; the UI calls these instead of mutating state.
    // Go Straight: the retail entry gates (82 — $250k assets,
    // no illegal business except offices, no live court cases, a lawyer
    // retained). Returns nullptr when eligible, else the blocking reason.
    const char* go_straight_blocker(std::size_t g) const;
    bool politics_go_straight(std::size_t g);
    void politics_resume_crime(std::size_t g);
    // The 0x761B00 gate verdicts (kOk = retail 1; kLawyerHeld/kAssets = -7;
    // kCases/kIllegal = -11; kNoLawyer = the order cannot route at all).
    enum class StraightGate : std::uint8_t {
        kOk, kNoLawyer, kLawyerHeld, kAssets, kCases, kIllegal,
    };
    StraightGate go_straight_gate(std::size_t g) const;
    // Run for Office: the lawyer's 0x760880 order gate a
    // race must be running (-9); a gang not yet standing also needs the
    // race phase <= 4 (-1), the Constants 100-block gate (-8) and cash >=
    // the weekly campaign cost (-7). Blocker string as above.
    const char* run_for_office_blocker(std::size_t g) const;
    bool politics_run_for_office(std::size_t g);
    void politics_withdraw_campaign(std::size_t g);
    // Accountant orders: the Evade Tax toggle + the once-a-week
    // Audit (settle the accrued levy now).
    void politics_set_evade_tax(std::size_t g, bool on);
    bool politics_audit(std::size_t g);          // false = already this week
    bool audit_available(std::size_t g) const;
    // Lawyer orders: Employ Police (the Constants no-case police
    // quote; clears the gang's wanted flags + books an employed precinct)
    // and the named-official bribes (Mayor / Police Chief / Judge / D.A.
    // — Constants quote pairs; FBI unbribable per the manual).
    // The weekly payroll fee the next enlistment would book, and the
    // targetless enlistment (the chip's stand-in officer pick — see .cpp).
    int employ_police_quote(std::size_t g) const;
    bool employ_police(std::size_t g);
    std::size_t employ_police_pick(std::size_t g) const;
    enum class BribeTarget : std::uint8_t { Mayor, Chief, Judge, DA, FbiHead };
    int bribe_official_quote(std::size_t g, BribeTarget t) const;
    // official_index1: the named person the order targets (retail's job card
    // always has one); 0 = none named. Only the D.A. arm reads it so far.
    bool bribe_official(std::size_t g, BribeTarget t, std::uint32_t official_index1 = 0);
    // 0x75F940 L133-201: the D.A. bribe's marks on his case's witnesses and jurors.
    // False when he has no case.
    bool mark_case_lists(std::size_t g, std::uint32_t official_index1);
    // The remaining UI rules F2 moved verbatim into SimCommands,
    // now World rules (behaviour identical; SimCommands only calls them and
    // keeps the CmdId / refusal-text classification).
    // A live person of the human gang (the personnel pages' subject gate).
    bool human_member_live(std::size_t unit) const;
    // Live persons crewed under `leader` (crew_leader_index1 = leader + 1).
    int team_size(std::size_t leader) const;
    // Promote commit (0x5EDA60 / 0x5EDB40 YES): a live human-gang hood
    // (tag 29) becomes a lieutenant (28) at `wage`. False = refused.
    bool promote_member(std::size_t unit, int wage);
    // UI-TEAMNAME: the name 0x499F80 gives a new team record, "<forename>'s Team",
    // or "<forename>' Team" when the forename ends in 's' (the name part 1 of
    // 0x406D5C(+0x3C, ...), the person's display forename here).
    std::string default_team_name(const Entity& e) const;
    // The gang card's commit 0x687030: a live human tag-28 lieutenant's team name
    // takes the text, cut to 50 characters (its 50-byte read). False = refused.
    static constexpr std::size_t kTeamNameMax = 50;
    bool set_team_name(std::size_t unit, const std::string& name);
    // Assign a pool hood to a leader's crew (0x67ED30): the leader must be a
    // tag-28 / tag-31 other than the hood, the crew < 9.
    static constexpr int kTeamRefused = -1;
    static constexpr int kTeamFull = -2;
    int assign_to_team(std::size_t unit, std::size_t leader);   // 0 = ok
    // Demote a lieutenant (0x67D340 / 0x67D3D0): the crew disperses, he
    // retags 29 and keeps his wage and demand (0x4614C0's copy).
    // Returns the wage, -1 refused.
    int demote_lieutenant(std::size_t unit);
    // Demote a crew member (tag 29) to the pool (0x67E330 / 0x67E3F0).
    bool demote_team_member(std::size_t unit);
    // The card KILL commit (the 'f' dialog verb): the person
    // dies and his crew disperses (no death-book entry, as before; the
    // caller marks the voice-only flip for the death observer).
    bool card_kill(std::size_t unit);
    // The building panel's widget 100, Commence / Cease Trading (0x6B3DE0 case 'd'
    // -> 0x407112(x, y, on) -> 0x686300's local arm). On: `flags |= 0x100`; off:
    // `flags & 0xFEFF | 0x40` (vt+0x88 / vt+0x8C only: no occupier or racket write). The
    // cell is the panel's (its master). False = no cell there.
    bool set_trading(std::uint32_t fc, std::uint32_t fr, bool on);
    // R8: the Change Details colour onto the human gang's slot.
    void set_human_gang_colour(int colour);
    // The reader's second toggle row: flip one generation mute
    // (inbox+146..151). False = no such slot.
    bool toggle_gen_mute(std::size_t slot);
    // Snitch info purchase the LIVE retail
    // chain settled from the corpus bytes (0x631150's Constants-94/95
    // pricer is CALLER-LESS dead code; the shipped surface is the lawyer
    // info page chain). Per buy against a target gang:
    //   count writer 0x6317B0 (transient, recomputed): unknown = target
    //   members identity-unknown to g (0x631830); count = unknown > 8 ?
    //   quality : unknown in 4..7 ? quality>>1 : 0 — where 0 (few left,
    //   incl. the shipped ==8 quirk) means REVEAL ALL (0x631FC0 walks
    //   uncapped at 0, as in MP);
    //   price 0x631F40: Σ base-skill (+0x80) of the first `count` unknown
    //   members (0x632940; count 0 -> 0 = the reveal-all is FREE) >> 2,
    //   banded x1 / x1.5 / x2 by the snitch's (hostility-fear+256)/2
    //   channel (<81 / 81..111 / >111);
    //   reveal 0x631FC0: identity-known bits on up to `count` members
    //   (all when 0). One purchase per week (gate, kept).
    // Returns names revealed (-1 = refused: cash/week gate/invalid).
    int snitch_quote(std::size_t g, std::size_t target) const;
    bool snitch_available(std::size_t g) const;   // one purchase per week
    int snitch_buy(std::size_t g, std::size_t target);
    // The snitch person's rolled quality (1..3; tests + UI).
    int snitch_quality(std::size_t g) const {
        return g < 4 ? snitch_[g].quality : 0;
    }
    // Prisoner actions on an abduction held by gang g (index into
    // orders().abductions()). they apply at once, as retail's do
    // (0x5E6C20 L326-345): Interrogate opens the card only if he has talked
    // (0x4AFAD0), Assault 0x4A7D00, Kill 0x4A7D90, Release 0x4A7CD0. False when
    // the record is not gang g's or is closed.
    bool set_prisoner_action(std::size_t abduction_index, int action,
                             std::size_t g);
    bool prisoner_evaluate(Abduction& ab, int bg, int vg);
    // 0x4AEBE0 / 0x4AE8D0: the Interrogate card's entry.
    bool step_prisoner_read_cursor(std::size_t abduction_index, int delta);
    // Job-card option data off the authored Crime.xtx —
    // the manpower (lo) / max-manpower (hi) columns (the job card's spinner
    // cap reads hi only; see world.cpp) and the Public/Private risk pick
    // (0x437DC0: order flags bit2 selects the risk column).
    void order_crew_range(OrderKind k, int* lo, int* hi) const;
    int order_risk(OrderKind k, bool small_area) const;
    // Consecutive clean weeks while the human gang is in go-straight mode.
    int straight_weeks() const { return straight_weeks_; }
    void set_anim_shapes(AnimBankShape shapes) {
        movement_.set_anim_shapes(std::move(shapes));
    }
    // The grid lives in a std::optional member, so its address changes when the
    // World is moved — refresh the movement system's pointer at every access.
    MovementSystem& movement() {
        movement_.set_grid(grid_ ? &*grid_ : nullptr);
        movement_.set_traffic(&traffic_);
        traffic_.set_hold_probe(&driving_);
        return movement_;
    }
    // The read-only views for `const World&` holders (the UI). The
    // const movement() cannot re-seat the pointers above: it serves reads
    // of the movement system's own state.
    const MovementSystem& movement() const { return movement_; }
    OrderSystem& orders() { return orders_; }
    const OrderSystem& orders() const { return orders_; }
    const CivilianDirector& civilians() const { return civilians_; }
    // The tag-36 HQ-patrol spies + their keeper (spy_patrol.h).
    const SpyPatrol& spy_patrol() const { return spies_; }
    SpyPatrol& spy_patrol_mutable() { return spies_; }
    int debug_spy_keeper() { return run_spy_keeper(); }
    void debug_spy_weekly() {
        if (grid_ && rng_) spies_.weekly(entities_, movement_, civilians_, gangs_, *grid_, *rng_);
    }
    const TrafficSystem& traffic() const { return traffic_; }
    TrafficSystem& traffic_mutable() { return traffic_; }   // test hooks
    // Driver-based vehicle model (walk-to-car/board/drive/park/alight).
    DrivingSystem& driving() { return driving_; }
    // Rail movers (W19-1): the s14 tram fleet + the viaduct train.
    const RailSystem& rail() const { return rail_; }
    RailSystem& rail_mutable() { return rail_; }             // test hooks
    EntityStore& entities_mutable() { return entities_; }    // test hooks
    const DrivingSystem& driving() const { return driving_; }
    // ---- fire system --------------------------------------------------------
    // Projectiles (bomb fuses/molotovs/incendiaries), the cell violence
    // events they detonate into, the weekly burn/spread/ruins passes and the
    // state-3 rebuild appearance re-roll (17 §4.14).
    FireSystem& fire() { return fire_; }
    const FireSystem& fire() const { return fire_; }
    // Exact locations.dat registry for the appearance synthesis (rec20/rec24
    // tables). Without it the fire system derives a fallback registry from
    // the city's own baked stacks at first use.
    // One record of the weekly police allocators (0x575330 / 0x575F40).
    struct PoliceDetailRecord {
        std::uint16_t col = 0, row = 0;   // +44 / +46: the anchor cell
        std::uint8_t kind = 1;            // +0: 1 guard, 14 patrol
        std::int32_t target = 0;          // +4
        std::int32_t countdown = 8;       // +40
    };
    const std::vector<PoliceDetailRecord>& police_details() const {
        return police_details_;
    }
    void police_details_step();
    int police_detail_target(std::uint8_t kind, std::uint16_t col,
                             std::uint16_t row) const;
    void set_appearance_registry(const AppearanceRegistry* reg) {
        fire_.set_registry(reg);
    }
    // ---- end fire system ----------------------------------------------------

    // ---- pre-week planning phase (week_plan.h contract) --------------------
    // The original's planning/working alternation: the sim thread parks at
    // the week boundary (city+0x16E8 latch), the rollover + AI planners run
    // in the halted window, and "Begin the Working Week" restarts the sim
    // (thread teardown; interstitial chain).
    GamePhase phase() const { return phase_; }
    bool planning() const { return phase_ == GamePhase::Planning; }
    // App policy: interactive sessions halt into planning at each rollover;
    // headless/QA/autoplay runs keep the continuous flow (the attract-mode
    // auto-advance analog). Default OFF so sim tests drive weeks unchanged.
    void set_planning_enabled(bool on) { planning_enabled_ = on; }
    bool planning_enabled() const { return planning_enabled_; }
    // Halt into the planning window NOW (advance() calls this at the weekly
    // rollover when enabled; exposed for tests/QA). Resets speed to 1X —
    // the 0x65FA00 step-4 speed slam.
    void enter_planning();
    // The begin-week commit: releases every human gang's held plan through
    // the crew-rendezvous muster (meetings release the orders on assembly;
    // bossless/unmusterable orders assign directly), clears the plans, and
    // resumes the sim (phase -> Working).
    void begin_working_week();
    // Crew muster: form the weekly rendezvous meetings for
    // gang g's idle field units and hand them the captured orders; AI crews
    // draft idle hoods up to each order's crew demand first and
    // unstaffable orders are destroyed with the recruit flag latched; boss /
    // unmusterable orders release directly. Shared by the AI weekly planner
    // and the begin-week plan commit; public for the planning UI + tests.
    void muster_gang_orders(std::size_t g, std::vector<CapturedOrder> planned);
    // The 0x6DBFE0 dispatch arming + the 0x6F84B0
    // death gun destruction.
    void arm_dispatched_members(std::size_t g,
                                const std::vector<CapturedOrder>& planned);
    void reap_dead_weapons();
    void reanchor_systems();
    // The human gang's arming. 0x494410
    // Gang_RankMembersByWorkload runs per crew head of a non-AI gang (the
    // 0x46C4B0 AI byte gate): it ranks the head, his men and his sub-heads'
    // men by booked-order workload + Firearms (+0xB3) and arms them from the
    // head's own armory (Entity::lt_armory) in the order 10/3/1/2/9, the
    // rest SetWeapon(0). `planned` = the gang's booked week orders.
    void arm_human_gang(std::size_t g, const std::vector<CapturedOrder>& planned);
    // cmd27 Give Weapon 0x683270 / cmd28 Take Weapon 0x683530: move one
    // item of type `type` (0 twins, 1 tommy, 2 rifle, 3 shotgun, 4 pistol,
    // 5 the +0x340 non-gun) between the gang stock and the crew head's
    // armory. False when the source holds none or `head_index1` is not a
    // crew head (the UI offers the move only with stock).
    bool give_weapon(std::uint32_t head_index1, int type);
    bool take_weapon(std::uint32_t head_index1, int type);
    // Person_DropWeapon 0x6F8D70: the man's gun leaves his crew head's
    // armory first, else the employer gang's stock; +0xC4 is not touched.
    void drop_weapon_stock(const Entity& e);
    // The top crew head (+0xC0) of a gang person: the last live tag-28/31
    // up his crew-leader chain (entity index + 1; 0 = none).
    std::uint32_t top_crew_head(std::uint32_t index1) const;
    // The 0x666CC0 appearance tables (the in-game
    // Heads.dat catalog + the PeopleSprites pools, copied in by the app).
    // Until set, runtime civilians keep the legacy rand%400 row.
    void set_appearance_tables(PersonLookTables t) { appearance_ = std::move(t); }
    // 9d: the vehicle part phase counts (from Furniture.dat).
    void set_vehicle_aux_table(VehicleAuxTable t) { aux_table_ = std::move(t); }
    const VehicleAuxTable& vehicle_aux_table() const { return aux_table_; }
    // 0x611300 L157-190 over every road vehicle (one vehicle update each).
    void step_vehicle_aux() {
        if (!aux_table_.ready()) return;
        for (Entity& e : entities_.all_mutable())
            if (aux_vehicle(e)) aux_step(e, aux_table_);
    }
    const PersonLookTables& appearance_tables() const { return appearance_; }
    // The held per-gang plan (editable during planning; the UI lane's
    // surface). Index = gangs() index.
    const WeekPlan& week_plan(std::size_t g) const {
        static const WeekPlan kEmpty;
        return g < week_plans_.size() ? week_plans_[g] : kEmpty;
    }
    // Book one order for a roster member (entity index) into gang g's plan.
    // A crew-head team booking is validated first (0x5B9C00 ->
    // 0x4917D0 GroupTime, core/orders/group_time.h); a refusal keeps the
    // plan unchanged and returns the 0x5BBEE0 reason (kRefusalNone = booked).
    // On -10 "Only this much" `*trimmed` (when given) receives the order
    // with the accepted area trim for the picker to restage.
    int plan_assign(std::size_t g, std::size_t unit_index, const Order& o,
                    Order* trimmed = nullptr);
    // The unvalidated append (QA staging / save restore surfaces only).
    void plan_append(std::size_t g, std::size_t unit_index, const Order& o) {
        if (g >= week_plans_.size()) return;
        CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(unit_index) + 1;
        c.order = o;
        week_plans_[g].entries.push_back(std::move(c));
    }
    // The GroupTime verdict for booking `o` on `unit_index`
    // (in planning against the team's booked list, live as the only order);
    // may trim `o`'s area on -10. kRefusalNone = accepted.
    int booking_refusal(std::size_t g, std::size_t unit_index, Order& o) const;
    // The unit's crew-head team +0x174 over its booked plan -
    // 0x4917D0's return (0 = no team, nothing booked or refused), the book
    // card time dial's input (0x5FF5E0 L320-324). Recomputed on demand with
    // pivot 0 for the list sorts (no shared-LCG draw from the UI).
    int team_time_used(std::size_t g, std::size_t unit_index) const;
    // The lawyer's 0x760880 per-order verdict (cases 0x26..0x2B):
    // GoStraight -> the 0x761B00 gate (-7 / -11), RunForOffice -> -9 / -1 /
    // -8 / -7, BribeOfficial -> -7 when cash < amount; kRefusalNone = ok.
    int lawyer_order_refusal(std::size_t g, OrderKind kind,
                             std::int64_t amount = 0) const;

private:
    // The team 0x4917D0 prices (the unit's crew head;
    // planning: its booked entries into held); false = no head.
    bool group_time_team(std::size_t g, std::size_t unit_index, GroupTimeTeam& team,
                         std::vector<Order>& held) const;
    void group_time_env(OrderTimeEnv& env, bool draw) const;

public:
    // Remove one plan entry by index (the plan-queue strip's X).
    bool plan_remove(std::size_t g, std::size_t entry_index) {
        if (g >= week_plans_.size()) return false;
        auto& es = week_plans_[g].entries;
        if (entry_index >= es.size()) return false;
        es.erase(es.begin() + static_cast<std::ptrdiff_t>(entry_index));
        return true;
    }
    // Clear every plan entry booked for one roster member (STOP).
    void plan_clear_unit(std::size_t g, std::size_t unit_index) {
        if (g >= week_plans_.size()) return;
        auto& es = week_plans_[g].entries;
        const std::uint32_t u1 = static_cast<std::uint32_t>(unit_index) + 1;
        es.erase(std::remove_if(
                     es.begin(), es.end(),
                     [&](const CapturedOrder& c) { return c.unit_index1 == u1; }),
                 es.end());
    }
    // ---- end pre-week planning ----------------------------------------------

    // The retail street-grammar location line for a fine cell (the 0x60C590
    // composer, ported as telegram_location) — public for the book surfaces:
    // retail never shows raw cell coordinates to the player.
    std::string location_text(int fc, int fr) const {
        return telegram_location(fc, fr);
    }
    // The street window's title for the cell under the pointer
    // (0x70A8A0): the same composer, the cell clamped to the map, and zones
    // 0x3E..0x43 read as park. "" = no line (retail returns 0 and leaves the
    // title up).
    std::string street_title_text(int fc, int fr) const;

    std::uint64_t sim_ticks() const { return scheduler_.tick_count(); }
    std::uint32_t week() const { return week_; }
    void set_ticks_per_week(std::uint32_t t) { ticks_per_week_ = t; }
    std::uint32_t ticks_per_week() const { return ticks_per_week_; }
    // Scaled time units elapsed inside the current week (0..ticks_per_week):
    // the HUD clock's time source and the save format's mid-week progress.
    std::uint64_t week_progress_ticks() const {
        return scheduler_.tick_count() - week_tick_base_;
    }

    // Per-subsystem tick cost accumulators (seconds since last reset) —
    // perf triage surface for the app's telemetry line.
    struct TickProfile {
        double civilians = 0, orders = 0, movement = 0, traffic = 0, alerts = 0;
        std::uint64_t ticks = 0;
        void reset() { *this = TickProfile{}; }
    };
    const TickProfile& tick_profile() const { return tick_profile_; }
    void reset_tick_profile() { tick_profile_.reset(); }

    // Sim event counters (observability): kills / arrests /
    // convictions / fires / rackets won, lifetime + this-week. The weekly
    // "[sim]" digest (GOC_SIM_DEBUG / GOC_SIM_LOG_FILE) prints and resets
    // the week row at each rollover.
    const SimTelemetry& telemetry() const { return telemetry_; }
    SimTelemetry& telemetry_mutable() { return telemetry_; }

    // ---- telegram builders ----------------------------------
    // The reader's drain surface: composed() carries the built telegrams
    // (drained per frame by the app); gen_mute() is the +146..151 second
    // toggle row (build-side mutes — a muted slot constructs nothing).
    // Transient session state like the display filters: never serialized.
    TelegramFeed& telegram_feed() { return telegram_feed_; }
    const TelegramFeed& telegram_feed() const { return telegram_feed_; }

    // ---- the gang-member street look (core/sim/street_look.cpp) ---
    // 0x6F66E0 through the 0x6F69A0 cell visit, the 0x6F6B10 ring / 0x6F6BE0
    // look-ahead shapes, the 0x5A3F10 slot prune and the 0x6F76B0 threat
    // pick. The Enemyspotted 2/3 bark the look plays for the human's men
    // (0x401F32 → 0x6ABEA0 at the looker) is queued here for the audio layer
    // (transient; the drain is the frame's).
    struct StreetLookBark {
        std::uint32_t entity_index = 0;   // the looker
        std::uint8_t bark = 2;            // 2 / 3 = Enemyspotted1 / 2
    };
    std::vector<StreetLookBark> take_street_look_barks() {
        std::vector<StreetLookBark> out;
        out.swap(street_look_barks_);
        return out;
    }
    // RAID-TICK: sound 12 (Raid2), which the police squad's raid tick 0x7477D0
    // plays at the squad (0x401F32) as its phase 3 starts; `entity_index` is
    // the squad's leader. Transient, drained by the audio layer per frame.
    std::vector<StreetLookBark> take_raid_barks() {
        std::vector<StreetLookBark> out;
        out.swap(raid_barks_);
        return out;
    }
    // The 0x6F76B0 AcquireTarget(0) pick (prune + look + the phase-C filter
    // + the nearest kept slot under 10 Manhattan cells), entity index + 1 or
    // 0. Public for the pins; the sim calls it from the look cadence and
    // the event-21 handler.
    std::uint32_t acquire_target(std::size_t looker_index);
    // The phase-C keep test alone (no side effects).
    bool threat_kept(const Entity& looker, const Entity& slot) const;
    // Lifetime counters (observability + pins): looks run, tips filed,
    // event-0 / event-21 deliveries with a non-null pick.
    struct StreetLookStats {
        std::uint64_t looks = 0, tips = 0, fights = 0;
        std::uint64_t event0 = 0, event21 = 0, event21_police = 0;
        // What the consumers did — vt+0x14C engage pushes (one per
        // man handed a Shoot goal), kind-26 Kill / kind-29 Tail orders set,
        // and 0x4CB790 flee hand-offs (one per man sent running).
        std::uint64_t engages = 0, kill_orders = 0, tail_orders = 0, flees = 0;
    };
    const StreetLookStats& street_look_stats() const { return street_look_stats_; }
    // Test hook: one cell visit / one ring scan by `looker_index`.
    void debug_street_look_ring(std::size_t looker_index);
    // Test hook: deliver vt+0x5C(sender, event) to `receiver` over
    // a fresh occupant index (event 0 = threat spotted, 21 = man died).
    void debug_street_look_event(std::size_t receiver, std::size_t sender,
                                 int event);

    // 0x4607B0 for types 0x1A / 0x1B: 100 + (vt+272 + (vt+268 - fear
    // + hostility) + base) / 4 + 10 * vt+316. On the accountant / lawyer vtables
    // vt+268 = vt+272 = base >> 2 and vt+316 = 0; a person with no gang reads 0
    // for the attitude pair (0x5A42B0 / 0x5A2AB0 past 3). Hoods use base 50 and
    // their own getters: not ported, they keep the recode's price.
    static int specialist_hire_value(std::uint8_t base) {
        return 100 + ((base >> 2) + (base >> 2) + base) / 4;
    }
    // ---- the human's hire screen ---------------
    // The human gang's +0x27C list as the PERSONNEL page reads it (0x602230 walks
    // playerGang+636): entity indices of the live men on it, in list order (a man
    // dead or held is off the page; 0x6D9F00 / 0x6DF710 drop them from the list).
    std::vector<std::size_t> human_listed() const;
    // The hire commands on one listed man (entity index). Each takes him off the
    // list (the 0x680980 / 0x680E40 / 0x681460 unlink) and registers him with the
    // gang (hire_register, 0x6D8D10); a tag 26 / 27 takes the accountant / lawyer
    // slot by every command, releasing the man in it (0x50F510 + 0x6D87A0):
    //  - Team (cmd 15, 0x680980 L136-L162): a tag 29 joins `gangster`'s team
    //    (0x48DE90: +0xBC = 0, +0xC0 = gangster);
    //  - Lieutenant (cmd 16, 0x680E40 L141-L183): a tag 29 is rebuilt as a 0x284
    //    class-31 team record (0x48C950 / 0x499F80) - the recode's tag 28 with
    //    type_index 31, so the quote takes base 100 (the "$50 extra" of 0x5EDC40);
    //  - Pool (cmd 26, 0x681460 L157-L168): a tag 29 goes to the hood pool +0x13C
    //    with +0xBC = +0xC0 = 0.
    // No cash moves (none of the three nor their emits 0x6808C0 / 0x680DC0 /
    // 0x6813A0 writes the treasury; the card's 0x4607B0 cost is a display figure).
    // False when the man is not on the human's list or not a live person, or
    // (Team) `gangster` is not a live team head of the human's.
    enum class ListedHire : std::uint8_t { Team = 15, Lieutenant = 16, Pool = 26 };
    bool hire_listed(std::size_t entity_index, ListedHire how,
                     std::size_t gangster = SIZE_MAX);
    // cmd 47 (0x681980 L146-L150, "Move all hoods to pool"): every listed man not
    // a tag 26 / 27 is registered, +0xBC = +0xC0 = 0, and appended to the hood
    // pool +0x13C (0x45C670, ecx = gang+0x13C @0x681B36), in list order; the
    // 26 / 27s stay listed. Returns the number moved.
    int hire_listed_all_to_pool();
    // Sack a gang member (personnel page): releases the entity from the gang.
    void dismiss(std::size_t entity_index);
    // Weekly payroll preview: sum of live hired members' wages for gang g.
    long weekly_wages(std::size_t gang) const;

    // ---- weekly stat history (graphs page) --------------------------------
    const std::vector<WeekStat>& history() const { return history_; }

    // ---- gang relations (diplomacy page) -----------------------------------
    // -2 war, -1 hostile (scenario default between rivals), 0 neutral,
    // 1 truce, 2 alliance. Symmetric.
    int relation(std::size_t a, std::size_t b) const;
    void set_relation(std::size_t a, std::size_t b, int v);
    // The retail FIVE-LEVEL diplomacy setting — the
    // player writes HIS stance byte toward a rival (gang+0x4BB;
    // kStanceAlliance..kStanceWar); the rival's own book answers through
    // its weekly stance machine. War is the player's own War byte
    // too (no rival byte, no hostility poke); the display matrix mirrors
    // the level.
    void set_player_stance(std::size_t g, std::size_t rival, int stance);
    // The rival's stance toward g AS OF THE LAST ROLLOVER (the retail
    // "updates one week late" arrow); the live byte stays hidden.
    int rival_stance_lagged(std::size_t rival, std::size_t g) const {
        return (rival < 4 && g < 4)
                   ? stance_lagged_[rival][g]
                   : kStanceCeaseFire;
    }

    // ---- armory (resources page; strategic type 45/46 stock model) ---------
    // The catalogue carries the full retail armoury
    // — slots 0..5 are the legacy six (save/AI layout stable), 6..9 append
    // Rifle / Twin Pistols / Truck / Speedster at the retail price-word
    // values (0x650EE0 table).
    static constexpr int kArmorySlots = 10;
    // S24 (GOCS v65): the source tag of section 5's free men (L6 / L5), the last load cohort.
    static constexpr std::uint8_t kFreeMenSource = 0xF8;
    // S28: kArmoryBomb names the +0x340 word (208), the stock the bomb exec
    // 0x4D2950 reads (@0x4D2CE1), the -6 bump 0x6D4690 L669-L670 raises (@0x6D542E) and the
    // loader fills (@0x447669); weapon_type_slots' type 5. Slot 4 was the bomb slot, which no
    // retail word fills; it keeps the armour name.
    enum ArmorySlot : int {
        kArmoryPistol = 0, kArmoryShotgun = 1, kArmoryTommy = 2,
        kArmorySedan = 3, kArmoryArmour = 4, kArmoryBomb = 5,
        kArmoryRifle = 6, kArmoryTwinPistols = 7, kArmoryTruck = 8,
        kArmorySpeedster = 9,
    };
    static const char* armory_name(int slot);
    static int armory_price(int slot);
    const std::int32_t* armory(std::size_t g) const;
    bool buy_armory(std::size_t g, int slot);   // deducts gang cash

    // ---- Resources: the two stores + cmds 27-34 ------
    // Weapon kind k (the Resources row order, R3): 0 twin pistols, 1 tommy,
    // 2 rifle, 3 shotgun, 4 pistol (revolver), 5 dynamite. Vehicle row r:
    // 0 sedan, 1 van, 2 roadster. The gang POOL is the gang armory dword
    // (+0x32C.. via the recode's carried-code slot map, the one the
    // arming reads; vehicles = the sedan / truck / speedster slots); the
    // PERSON store is Entity::lt_armory (dword 97/101/100/99/98/102 for
    // k = 0..5, 0x683800) / Entity::lt_vehicles.
    static constexpr int kResKinds = 6;
    static constexpr int kResVehicleRows = 3;
    static constexpr int kResCap = 200;   // 0x5306E0 / 0x5304D0 (0xC8)
    // City price words 4769+k / 4775+r (0x530E00 psL19 / psL33).
    static int res_weapon_price(int kind);
    static int res_vehicle_price(int row);
    int res_weapon_pool(std::size_t g, int kind) const;
    int res_vehicle_pool(std::size_t g, int row) const;
    // The person's own count (entity index + 1; 0 on a bad index).
    int res_person_weapons(std::uint32_t index1, int kind) const;
    int res_person_vehicles(std::uint32_t index1, int row) const;
    // The eight appliers (table): 27 give weapon (pool -1,
    // person +1, 0x683270), 28 take (0x683530), 29 buy (cash -= price,
    // person +1, 0x683800), 30 sell (person -1, cash += price, 0x683B40),
    // 31 give vehicle (0x683F10), 32 take vehicle (0x6842B0), 33 buy
    // vehicle (0x684660), 34 sell vehicle (0x685CC0). `item` = kind (27-30)
    // or vehicle row (31-34); `price` is the quoted +15144 (29/30/33/34).
    // The cash is the person's gang's (gang+0x514). False when the source
    // holds none, the cash is short or the index is not a gang person.
    bool res_apply(int cmd, std::uint32_t index1, int item,
                   std::int64_t price);

    // Install a new illegal premises on a business master cell (SetUpBusiness
    // arrival path: status 4, count = rec.Time,
    // pool = setup money, city NumberPresent += 64). Returns false if the cell
    // is not a master business / already hosts premises / bad type.
    bool install_premises(std::uint32_t fine_col, std::uint32_t fine_row,
                          int ill_type, int gang, std::int32_t setup_money);
    // Teardown (§8.3): NumberPresent -64 with floor 32; clears the slot.
    bool remove_premises(std::uint32_t fine_col, std::uint32_t fine_row);

    // ---- wave-16: building-panel Shut Down / Sell / Sack sim backing -------
    // Retail model (0x6B10A0 + WSS §8): the panel confirms
    // (modes 2/3) BOOK a cell flag — shut = flag-window bit7 (0x686610:
    // flags&~0x100|0xC0), sell = bit9 (0x686740: flags&~0x100|0x240) — and
    // the WEEKLY rollover settles them: bit7 -> the destroyed-cell pass
    // (0x557A40/0x557AF0: footprint razed to gang-owned Lots, occupier
    // evicted, 4-week cooldown, premises' illegal-table -64), bit9 -> the
    // owner-class weekly tick (0x6272B0 tail and its type-6/7 siblings ->
    // Gang_SellCell 0x6D8E60: the owner gang banks the sale value into cash
    // + the +0x4F8 sales lane, the cell unlinks from the gang's books, and
    // the type-3 vt+0xE8 (0x626FA0) installs a FRESH CIVILIAN occupier —
    // ownership returns to the city). Neither action is an order: no walker,
    // no telegrams (the confirm + the weekly change are the retail feedback).
    // One shared gate classifies who may book what (the settlement-
    // contract doctrine: the panel enable, the deny line and the settle all
    // read the SAME predicate).
    enum class DisposalRefusal : std::uint8_t {
        Ok = 0,
        NotYours,          // not a business the gang runs (populate: no strip)
        HostsPremises,     // sell on a premises master (0x6B10A0 +0x190 rule)
        AlreadyShutting,   // flag bit7 already booked (@006B174D rule)
        AlreadySelling,    // flag bit9 already booked (@006B1771 rule)
        OwnHeadquarters,   // the human HQ office arm (@006B178B rule)
    };
    DisposalRefusal disposal_gate(std::uint32_t fc, std::uint32_t fr, int gang,
                                  bool sell) const;
    // Book the action (gate re-checked; writes the flag bits, Cell::pending_disposal()).
    DisposalRefusal book_shutdown(std::uint32_t fc, std::uint32_t fr, int gang);
    DisposalRefusal book_sale(std::uint32_t fc, std::uint32_t fr, int gang);
    // The sale price the weekly settle will bank — the panel's Value row /
    // sell-confirm figure ("Do you really want to sell for $N?" 0x6B1840
    // @006B1BC9). Type-3/9 = the 0x627DE0 asset value (Economy::value);
    // type-6/7 = the 0x5271C0 buy-quote arm (documented stand-in — their
    // class value getters are unread). NOTE the retail panel DISPLAYS
    // vt+0xE0 = 6/5 x value (0x626CA0) while the settle banks vt+0xE8 =
    // value — the recode quotes the SETTLED amount in both places (never
    // promise what won't arrive). 0 = not sellable / no grid.
    int sale_value_at(std::uint32_t fc, std::uint32_t fr) const;
    // Panel sack (widget 408, confirm mode 5 -> 0x686870): INSTANT — cancel
    // the stationed manager's orders (0x50F510), release him from the gang
    // (Gang_RemoveMember 0x6D87A0 -> the roster-sack dismiss()), vacate the
    // post (runner_entity 0; the gang keeps the business, now HQ-hosted
    // profile). Returns false when the cell holds no live manager of `gang`
    // or the manager is the boss (the card-sack boss guard).
    bool sack_manager(std::uint32_t fc, std::uint32_t fr, int gang);

    // ---- retail-save runtime overlay (filed appliers) ---------
    // Apply the captured retail-save session state a save-dialect load()
    // leaves in scenario_extras()/the section-2 header onto the live world:
    // week counter (s2+42), RNG reseed (s2+0 — the retail load path's
    // sub_46A940 per), per-gang weekly ledger rows (+1264..+1296
    // -> the GangLedger lanes), the mayor / runsForOffice / convicted /
    // straight-weeks latches (+1227..+1229/+1256), the per-gang "heat"
    // block (+1324 u8[16] = the memory image of gang+0x52C:
    // the 4-week x 4-rival hostility-EVENT window -> GangDef::
    // hostility_window; all-zero by construction in authentic retail saves
    // — the writer 0x462530 has no live call site — so a guaranteed no-op
    // there, carried for modded files), and the section-18 graphs history
    // (8 x 96 B stats ring -> history()). Call AFTER load(sections,
    // save_dialect=true); a no-op for scenario-dialect sessions (extras
    // carry nothing to apply).
    void apply_retail_overlay();

private:
    // IBusinessOps (SetUpBusiness executor hooks).
    bool install_illegal(std::uint32_t fc, std::uint32_t fr, int type, int gang,
                         std::int32_t money, std::uint16_t front_col, std::uint16_t front_row,
                         std::size_t builder) override;
    bool build_legal(std::uint32_t fc, std::uint32_t fr, int kind, int gang,
                     std::int32_t money) override;
    bool build_civic(int mode, std::uint32_t fc, std::uint32_t fr, int kind, int gang,
                     std::int32_t money) override;
    bool buy_vacant(std::uint32_t fc, std::uint32_t fr, int gang) override;
    friend bool save_world_state(const World&, const std::string&, const std::string&,
                                 const struct SaveView*);
    friend bool load_world_state(World&, const std::string&, const std::string&,
                                 struct SaveView*);
    std::optional<CityGrid> grid_;
    EntityStore entities_;
    std::vector<GangDef> gangs_;
    VictoryInfo victory_;
    data::ScenarioExtras extras_;   // load-time capture (scenario_extras())
    std::array<OfficialPerson, 2> official_persons_{};   // GOCS v59
    std::array<OfficialPost, 2> official_post_{};
    void seed_official_persons();
    void seed_police_chief();   // / S16
    // GOCS v24 generation identity: load_generated's explicit garage seed
    // vector (finalize_load prefers it over extras_.gang_detail); reset by
    // load() so authored scenes keep their sections 6-9 counts.
    std::optional<std::array<int, 4>> garage_seed_override_;
    // W19-1: only the generated path synthesizes the equivalent rail fleet
    // (scenario loads — incl. degraded ones without s14 — never invent it).
    bool synth_rail_fleet_ = false;
    TickProfile tick_profile_;
    SimTelemetry telemetry_;        // Event counters ([sim] channel)
    Scheduler scheduler_;
    std::unique_ptr<IRng> rng_;
    std::uint32_t week_ = 0;
    // One working week = city[8633] = 720000 sim-ms; one tick advances
    // 30 sim-ms x speed, so the week is 720000/30 = 24000 scaled units
    // = 12 real minutes at 1X, 72 s at 10X (§2). The old 12000 multiplied
    // the scheduler's 24 slots by the 500-ms
    // schedule MINUTE (a slot is 60 of those) — half the true week, which
    // made every week-anchored cadence run 2x fast.
    std::uint32_t ticks_per_week_ = 24000;
    std::uint64_t week_tick_base_ = 0;
    // Heavy-phase alternator (city+0x86F8, ctor 0): sub_663EF0 runs the
    // big-family entity walk (person Update vt+0x4C — the stride movement +
    // wander brains) only when the flag was 1, then clears it; a 0 tick just
    // sets it. Effective person motion is ~16.7 Hz (2.88 s/cell walking);
    // small-family route movers (cars/trains, vt+0x38) run every tick.
    // Weekly rollover resets it to 0 (0x65FA00 step 1).
    bool heavy_phase_ = false;
    std::unique_ptr<data::EconState> econ_state_;  // live economy state (section 1)
    std::unique_ptr<Economy> economy_;             // formula engine over econ_state_
    WeeklyReport last_week_;
    int economy_strength_ = 100;            // scenario boot = 100% (sandbox maps 80/100/120)
    Outcome outcome_ = Outcome::None;
    MovementSystem movement_;
    OrderSystem orders_;
    CivilianDirector civilians_;
    SpyPatrol spies_;
    VehicleAuxTable aux_table_;                        // 9d
    std::vector<data::SpyRecord> spy_records_;         // section-5 L2 (load -> finalize)
    std::vector<data::MobileRecord> free_men_records_; // section-5 L6 + L5 (S24; -> finalize)
    int run_spy_keeper();                              // 0x6633F0 (+ register_new_people)
    // Agents + order slots for the persons appended from `first` on.
    void register_new_people(std::size_t first);
    TrafficSystem traffic_;
    DrivingSystem driving_;   // person<->vehicle journeys (no empty cars)
    RailSystem rail_;         // s14 trams + viaduct train movers (W19-1)
    JusticeSystem justice_;
    MeetingSystem meetings_;   // week-order rendezvous/roster transfer
    // Police raid squads: transient session state — a load
    // starts squad-free (the officers' serialized order queues self-heal
    // through the weekly upkeep; the raid re-arms at the next heat check).
    PoliceRaidSquads raid_squads_;
    // GOC_QA_FORCE_RAID one-shot latch (harness knob in run_police_raids;
    // per-session — a loaded session may re-plant when the env is set, but
    // no longer NEEDS to: the SG9-03 suspect-bound seeds ride the save).
    bool qa_forced_raid_ = false;
    // ---- pre-week planning (week_plan.h) -----------------------------------
    GamePhase phase_ = GamePhase::Working;
    bool planning_enabled_ = false;      // app policy; tests/QA keep old flow
    std::vector<WeekPlan> week_plans_;   // per-gang held plans (gangs_ index)
    // Halt-purity instrument scratch (GOC_STATE_HASH sessions only):
    // the last combined section digest seen parked + the pump ordinal.
    std::uint64_t halt_hash_ = 0;
    std::uint64_t halt_pump_count_ = 0;
    bool opening_plan_checked_ = false;   // not saved: see World::advance
    FireSystem fire_;   // ---- fire system ---- (projectiles + burn passes)
    bool boss_convicted_ = false;   // human tag-31 conviction latch (LosePrison)
    bool boss_chair_ = false;       // long-sentence conviction (LoseChair)
    bool lost_election_ = false;    // human campaigned and lost (LoseElection)
    PoliticsState politics_;
    CivicSentiment mayor_;   // Mayor-org channels (14)
    PoliceChief chief_;      // / S16: city+0x29C + 0x48
    int last_patrol_budget_ = 0;   // Formula observability (tests)
    // Once-a-week gates: the week stamp of the last use + 1
    // (0 = never; the manual pins one audit and one snitch per week).
    std::array<std::uint32_t, 4> audit_week1_{};
    std::array<std::uint32_t, 4> snitch_week1_{};
    // Q3 — the retail snitch PERSON, settled from the corpus: each
    // gang's informant is a persistent HQ-patrol person (class 36, 0xB0,
    // ctor 0x630B30) with a QUALITY stat (+0x99 = rand%3+1, serialized
    // "min 1") and civilian-rolled attitude channels; the per-buy count
    // fields (+0x9C[5]) are TRANSIENT (recomputed by the writer 0x6317B0
    // at page open — not in the retail stream-read). The recode models the
    // three persistent bytes per gang; counts compute per quote/buy.
    // Serialized in the GOCS v23 tail; pre-v23 loads keep the fresh
    // scene-build rolls (deterministic per scene, identical across load
    // topologies — no explicit default needed).
    struct SnitchDef {
        std::uint8_t quality = 2;     // +0x99 (1..3; fresh = rng%3+1)
        std::int16_t hostility = 128; // civilian channel toward the owner
        std::int16_t fear = 128;      // (price band: (host-fear+256)/2)
    };
    std::array<SnitchDef, 4> snitch_{};
    // The one-week-lagged stance snapshot (stance_lagged_[g][r] =
    // gang g's stance toward r at the last rollover) — the diplomacy
    // page's "their last-known setting" arrow. Serialized in v22.
    std::array<std::array<std::uint8_t, 4>, 4> stance_lagged_{
        {{2, 2, 2, 2}, {2, 2, 2, 2}, {2, 2, 2, 2}, {2, 2, 2, 2}}};
    int straight_weeks_ = 0;
    std::uint32_t human_boss_index1_ = 0;   // human tag-31 entity (LoseKilled)
    // ---- [gang-AI] designated boss per gang slot (first tag-31; entity
    // index + 1, 0 = none/unmodeled) — the succession pass's trigger source.
    std::array<std::uint32_t, 4> gang_boss_index1_{};
    // S14: diagnostic copies of the last AI week's pool (debug_ai_week_free /
    // debug_ai_week_quota); not saved.
    std::array<std::vector<std::size_t>, 4> ai_week_free_{};
    std::array<std::vector<std::size_t>, 4> ai_week_quota_{};
    std::array<std::vector<AiPlantNote>, 4> ai_week_plants_{};
    // W1: the men this plan's staff pay (0x4B4D40) gave the person +0x84 bit 0x40000 (the heat
    // flag): the binding skips them. Cleared at each gang's plan; the reset 0x460300 clears the
    // bit before the next think, so it is never saved.
    std::array<std::vector<std::size_t>, 4> ai_week_hot_{};
    std::uint32_t prev_human_crimes_ = 0;   // straight-week reset detector
    const data::ActionsTable* actions_table_ = nullptr;
    const data::HitDamageTables* combat_tables_ = nullptr;
    const data::CrimeTable* crime_table_ = nullptr;
    const data::GameConstants* constants_ = nullptr;
    const data::IntTable* suspicion_table_ = nullptr;   // 150 x 15 cover matrix
    // W19-2 generation/combat tables (§9).
    const data::CartTable* cart_table_ = nullptr;
    const data::CharGenTable* chargen_table_ = nullptr;
    const data::HoodsTable* hoods_table_ = nullptr;
    // Predefined-hood used flags (Hoods.xtx +0x00 / the s4 hood_used bytes).
    std::array<std::uint8_t, 40> hoods_used_{};
    // W19-3 HoF scorer feeds: the authored +1232..+1248 baseline dwords —
    // re-derived from the s6-9 walk at load; NOT all-zero in stock scenes
    // (row 12: Scene1 g0 ships {0, 6, 26, 66019, 1117}) — plus
    // the runtime accumulators (lifetime income banks weekly off the
    // pre-reset ledger snapshots; kills attribute at the kill sites; the
    // accumulators + the career stamp ride the GOCS v26 tail).
    std::array<std::array<std::int32_t, 5>, 4> hof_base_{};
    // gang+1260 (the paper's once-per-gang milestone bits), the
    // stats manager's city-block count mgr[201] (computed once — the
    // MOBSTER TAKES CONTROL denominator), this week's lead (GOCS v28 (c)).
    std::array<std::uint32_t, 4> news_latch_{};
    std::uint32_t news_city_blocks_ = 0;
    NewsLead news_lead_;
    // The late lead (GOCS v36 tail (b)), the rollover-local
    // cat-20 / cat-19 records 0x6D1410 books during the succession pass
    // (built and read inside one rollover, never saved), and the gang
    // commands as they stood when the rollover began (the cat-6 records'
    // 0x80 command flag — a dead command is still designated until the
    // succession pass replaces him).
    NewsLead news_late_lead_;
    NewsLead news_front_page_;   // GOCS v55 tail
    // The side-effect leads of rows c / d (0x5983D0 GANGLAND BOSS
    // ARRESTED!, 0x5987A0's three), which claim an empty slot after the
    // milestones and ahead of the campaign pair. GOCS v55 tail.
    NewsLead news_justice_lead_;
    std::map<std::uint32_t, std::vector<std::uint8_t>> lieutenant_areas_;
    std::vector<std::string> news_law_lines_;
    std::vector<std::string> news_crime_lines_;
    struct NewsBookEntry {
        std::uint8_t cat = 0;          // 20 bankrupt / 19 takeover
        std::uint32_t subject1 = 0;    // +15308 (the old command)
        std::string name;              // the printed command (cat 19: new)
    };
    std::vector<NewsBookEntry> news_book_;
    // The closed week's Deaths section lines (GOCS v42 tail).
    std::vector<std::string> news_death_lines_;
    TopSix top_six_;   // (GOCS v50)
    mutable NewsDigestFeed news_digest_;   // (transient; rebased at load)
    // Per-entity "death already marked on its cell" (the cell
    // event byte |= 2 the retail death branches write; see
    // mark_death_cells). Derived, not serialized: slots that join (a load,
    // a hire) start marked when they already lie dead.
    std::vector<std::uint8_t> death_marked_;
    std::array<std::uint32_t, 4> news_week_bosses_{};
    // The authored command name triples {first, nick, last} + the authored
    // boss index1 they belong to (scene-derived at World::load, cleared for
    // generated cities; a successor boss prints his own identity).
    std::array<std::array<std::string, 3>, 4> news_boss_names_{};
    std::array<std::uint32_t, 4> news_authored_boss1_{};
    // Retired (the crime composite reads the live week — see
    // hof_crime_composite); kept zero only for the GOCS v26 layout, which
    // still writes the two words and ignores them on load.
    std::array<std::int64_t, 4> hof_lifetime_legal_{};
    std::array<std::int64_t, 4> hof_lifetime_illegal_{};
    std::uint32_t career_stamp_ = 0;   // app-stamped; 0 in core-only boots
    const data::NamesDat* names_ = nullptr;             // owner name pools
    // Economics.xtx rows (police guard/patrol/post quota columns).
    const data::EconomicsTable* economics_ = nullptr;
    // Section-5 L4 gang supply depots: anchor cell per gang (depot machine).
    struct DepotAnchor { std::int16_t col = -1, row = -1; };
    std::array<DepotAnchor, 4> depot_anchor_{};
    std::uint32_t legacy_hire_pool_n_ = 0;   // See debug_set_legacy_hire_pool
    std::vector<WeekStat> history_;
    std::vector<std::int8_t> relations_;          // n*n symmetric matrix
    std::vector<std::int32_t> armories_;          // n * kArmorySlots stock
    // S23: gang +0x27C per gang slot (see recruit_list). GOCS v64.
    std::array<std::vector<std::uint32_t>, 4> recruit_lists_{};
    std::vector<std::uint32_t> reserve_list_;    // S26: city+0x124 (see reserve_list). GOCS v66.
    std::vector<std::uint32_t> destroyed_;       // S26: J9 tombstones (index + 1). GOCS v66.
    // AMBIENT-DRIVERS (GOCS v96): where a pre-v96 writer's synthetic ambient
    // drivers sat in the store (the size after the garage seeding) and the car each one
    // rode (store indices, the old seeding's order). Derived at load; the v96 arm reads it.
    std::size_t legacy_driver_slot_ = 0;
    std::vector<std::uint32_t> legacy_driver_cars_;
    std::vector<std::uint32_t> hood_list_;       // S27: city+0x64 (see hood_list). Derived.
    std::vector<std::uint32_t> hood_mints_;      // city+0x64's minted members. GOCS v78.
    PersonLookTables appearance_;                 // (0x666CC0 tables)
    // ---- telegram state (all transient, never serialized) ----
    TelegramFeed telegram_feed_;
    // The keepers' witness memory + the gangsters' cell latches
    // (GOCS v47; the latch replaced the transient seen_scan_prev_).
    WitnessSystem witnesses_;
    // Street look (all transient): the per-heavy-tick road-cell
    // occupant index (head per fine cell, next per entity; index + 1), the
    // death latch the event-21 sender sweeps (rebuilt from the live alive
    // flags on load — a death and its sweep share one tick), the bark queue.
    std::vector<std::uint32_t> look_cell_head_;
    std::vector<std::uint32_t> look_cell_next_;
    std::vector<std::uint8_t> look_alive_prev_;
    std::vector<StreetLookBark> street_look_barks_;
    std::vector<StreetLookBark> raid_barks_;   // RAID-TICK sound 12 (transient)
    StreetLookStats street_look_stats_;
    void run_street_looks();
    void street_look_index();
    void street_look_scan(std::size_t looker, bool ring, int dx, int dy);
    void street_look_visit(std::size_t looker, int col, int row);
    void street_look_candidate(std::size_t looker, std::size_t cand);
    void street_look_prune(std::size_t looker);
    std::uint32_t street_look_acquire(std::size_t looker);
    void street_look_slot(std::size_t looker, std::size_t cand);
    void street_look_order_ended(const EndedOrder& eo);   // 0x4C5D70 -> case 20
    void street_look_event(std::size_t receiver, std::size_t sender,
                           std::uint32_t target_index1, int event);
    int street_look_attack_gang(std::size_t index, std::uint32_t* target1) const;
    bool street_look_valid(const Entity& looker, const Entity& x) const;
    std::uint32_t street_look_hash(std::uint32_t a, std::uint32_t b,
                                   std::uint32_t salt) const;
    // The consumers of the event-0 / event-21 pick (street_look.cpp).
    int look_goal(std::size_t i, std::uint32_t* goal_target1) const;
    bool look_los(const Entity& a, const Entity& b) const;
    bool look_armed(std::size_t i) const;                  // vt+0x148
    int look_gang_near(std::size_t i, int g) const;        // 0x4C6600
    int look_police_near(std::size_t i) const;             // 0x4C6E00
    bool look_police_watch(std::size_t i) const;           // 0x4C6A10
    // DOOR-ANCHOR-B: 0x4C6A10 at a given position (its argument).
    bool look_police_watch_at(std::size_t i, int col, int row, int sub_x, int sub_y) const;
    bool look_lawyer_shields(int g, const Entity& officer) const;
    const RaidSquad* look_police_group(std::size_t i) const;
    void look_engage_one(std::size_t i, std::size_t target);    // 0x6F7360
    void look_engage(std::size_t i, std::uint32_t target1);     // vt+0x14C
    void look_kill_order(std::size_t i, std::size_t target);
    void look_consider_attack(std::size_t i, std::size_t a);    // 0x4CA5E0
    void look_flee_crew(std::size_t i, std::size_t a);          // 0x4CB790
    void look_dispatch(std::size_t i, std::size_t a2, int event);   // 0x4CA710
    std::uint8_t look_order_bias(std::size_t i, int other_gang) const;
    // (the same-week dedup keys retired — the 0x481E20 insert runs
    // against TelegramFeed's live category lists.)

    // Shared post-load bind tail (traffic spawn, system binds, police duty,
    // premises owners, hire pool, relations, armories) — used by both load()
    // and load_generated().
    void finalize_load();
    // Everything a game leaves in the World that the load paths above do
    // not rebuild, back to a fresh World's values (the head of finalize_load).
    void reset_session_state();
    // One sim tick, the body advance() and debug_run_ticks share.
    void run_sim_tick(int scale);
    // B2 (0x6D87A0 -> the member's vt+0x108): a person leaves gang g.
    // His orders end, his crew returns to the pool, his own arms and cars go
    // back to the gang's stock, the business he ran is vacated (the gang keeps
    // it) and a specialist's slot empties. The caller then writes what the
    // way he left adds (the deserter's mark, the civilian loyalty reset).
    // 0x6D87A0 L38-L39 first costs every list person 2 loyalty when he is
    // settled (Entity::settled); `retail_release` false is for the recode's callers that
    // stand for a retail path which does not go through 0x6D87A0 (the gang teardown
    // 0x6E01B0, the site supply 0x661160): they take no toll.
    void release_gang_member(std::size_t entity_index, bool retail_release = true);
    // A +0x488 / +0x48C slot whose man is alive and still gang g's.
    bool specialist_live(std::size_t g, std::uint32_t index1) const {
        const auto& ae = entities_.all();
        return index1 > 0 && index1 <= ae.size() && ae[index1 - 1].alive &&
               ae[index1 - 1].gang == static_cast<int>(g);
    }
    // Rail mover bind (W19-1), shared by finalize_load and the GOCS loader
    // (which rebinds after cohort erases / position restore).
    void rebind_rail();
    // ---- scenario/victory lane ----------------------------------------------
    // Recompute the per-gang designated-boss latches (first tag-31 in store
    // order). load() overrides these with the authored sections 6-9 bosses
    // after the roster spawn; the GOCS loader re-runs the scan after erasing
    // the roster cohort out of a pre-v11 file's world (save_state.cpp).
    void rebind_boss_latches();
    // ---- end scenario/victory lane -------------------------------------------
    void run_weekly_economy();
    // FLAG-100: the booked Sell (flag 0x200) settles in the pass 0x6654C0
    // after the money walk (Gang_SellCell 0x6D8E60, a stationed runner only); the
    // booked raze (flag 0x80: Shut Down, raid) in the block pass 0x557A40's tail
    // (0x557AF0), after the cell weeklies.
    void weekly_sale_pass();
    void weekly_raze_pass();
    // Per-cell weekly money hooks threaded into the block churn walk
    // (0x5511A0 step 3 interleave, 05_economy D5): the legal master tick
    // (0x626DC0 — returns false while the closure timer counts down) and the
    // premises tick (0x6EC580 money + installments/production).
    // `report` false (the settle's first tick 0x4CD2E0): the cell's money
    // still moves, but the Last Week report (last_week_, the closed week's rows) is
    // left alone - the settle runs mid-week, its postings land on this week's ledger.
    bool weekly_master_money(Cell& cell, bool report = true);
    void weekly_premises_cell(Cell& cell, bool report = true);
    // PREMISES-WEEKLY-RESTAMP: 0x6EC950 on the premises' own +0x56 / +0x58, as
    // the premises weekly 0x6ED000 calls it @0x6ED304: the point re-resolved through
    // 0x5C4610 and written back, +0x44 re-based off the cell there.
    void restamp_premises(Cell& cell);
    void charity_cost_cell(Cell& c, bool report);
    void charity_weekly_cell(Cell& c);
    void cell_weekly_flags(Cell& c);   // FLAG-100
    // Still/Press cart loads: production leaves by supply contract toward
    // the gang's own outlets (0x41F3D0 lane; retires the depot bridge).
    // 0x41A1D0's supply flows and the crowd dispatcher 0x41DB30.
    void run_supply_flows();
    void crowd_dispatch(int g, const Cell& from, const Cell& to,
                        std::uint8_t commodity, int cases, bool off_map,
                        std::size_t& recycle_cursor);
    // (till remits + the wage ladder + the boss levy live in
    // core/economy/gang_finance.cpp — weekly_finance_pass.)
    // ---- [gang-AI] AI-gang succession/elimination (0x6D1410, weekly step
    // 19 of): boss dead/convicted or treasury < 0 collapses the
    // gang — survive-as-successor behind competitive gates, else
    // active=false (the pass that makes WinEliminate reachable).
    void run_weekly_succession();
    // 0x6D1410's survive path for gang g past its gates (world.cpp);
    // true when the first successor took slot g. `old_b1` / `old_name` name the old
    // command for the paper's records; `v194` is the pool's count at L384.
    bool succession_survive(std::size_t g, std::uint32_t old_b1, const std::string& old_name,
                            int v194);
    // S45: 0x6D1410's call to 0x6D6DA0 (L354, past the strength / territory / cash gates):
    // every lieutenant of gang g is released to the pool. Returns v194, the pool's count
    // +0x148 that L384 reads after it.
    int succession_release_teams(std::size_t g);
    void run_weekly_gang_ai();
    // Per-person wage satisfaction + defection (Person_weeklyReset
    // 0x460300 steps 7-8 staged onto the gang-level pay ladder) — the
    // original's organic downsizing: sustained under-pay sheds the roster
    // before the payroll bankrupts the gang.
    void run_weekly_crew_morale();
    // HUMAN-BUY-SETTLE: the human men's weekly order delete (0x4C3AA0 L22-L27, 0x460300
    // L72-L78) for the men run_weekly_crew_morale's reset leaves holding one.
    void delete_human_week_orders();
    // ---- telegram builders (Msg_* 0x480360..0x481860) --------
    // Drain the producers' raw events into composed telegrams: resolve the
    // reporter, apply the human-inbox + generation-mute + same-week dedup
    // gates, compose From/Location/Message per the retail templates.
    void run_telegram_builders();
    // Msg_SeenRivalMoving's producer — the keepers' witness
    // machinery (WitnessSystem::tick: the gangsters' cell-change code-9
    // broadcasts, the 64-tick mailbox delivery into 0x5A3C90); this turns
    // the human owner's 0x481000 posts into raw SeenRival events.
    void run_seen_rival_scan();
    // The 0x60C590 street composer, staged to its dominant forms: corner /
    // "On X between Y & Z" from the section-13 street names.
    std::string telegram_location(int fc, int fr,
                                  bool title_zones = false) const;
    // The retail From slot `rank "nick" surname` (person reporters; the
    // Names.dat identity every book surface shows), or the site's civilian
    // occupier for site reporters (raids / seen-rival).
    std::string telegram_from(std::uint32_t reporter_index1, int fc,
                              int fr) const;
    void run_weekly_justice();
    // The weekly entity sweep 0x660B70 (0x65FA00 step 22): the
    // live persons on the civilian banks take their class vt+0x50 — the
    // 0x5A40E0 base's attitudeCache (+0x20) quarter-step toward the vt+0x78
    // baseline. See world.cpp for the class set and the reductions.
    void run_weekly_entity_sweep();
    // The death branches' cell event set (0x5D2740 L917/L1723,
    // 0x6F22D0 L2250/L3502, 0x516A70 L1636/L1781: state := 2, then the
    // cell at the person's own +4/+6 takes vt+0x2C(vt+0x28() | 2)). The
    // recode's violent deaths all end in the death column (action 13), so
    // every person newly lying dead (not riding, not in custody) marks the
    // cell under him once. `seed_only` sizes the marks without writing.
    void mark_death_cells(bool seed_only);
    // Mobile_init2 0x5A2CD0's +0x24 face roll on a person the
    // session mints (five shared-stream draws; none without the tables).
    void roll_minted_face(Entity& e);
public:
    // (0x5DD730): the CIV16 attitude baseline toward
    // gang g — u8(hostility - fear + (g has no turf at his block ? 20 : 0)
    // - 76); 0 for g >= 4. Exposed for the pins.
    std::uint8_t attitude_baseline(const Entity& e, int g) const;
private:
    // The person weekly reset's notoriety step (0x460300 step 5:
    // +0x7C -= +0x7C/10, floor 0) — after the justice weekly, where retail's
    // member-list walks dispatch it (0x65FA00 L474-482, after the police/FBI
    // weeklies at L462-472).
    void run_weekly_person_upkeep();
    // The FBI laundering/fencing raid 0x4F6220 (the tail of the FBI
    // weekly's raid planner): stocked legal fronts whose tag-28 manager
    // falls under the zeal bar draw FBI-docket rows 0x3B/0x3C and a raid.
    void run_fbi_laundering_raids();
    // The FBI payroll crackdown 0x4F6750 (the FBI weekly's step 5,
    // ahead of 0x4F6220): arm on > 100 payroll officers, cull next week.
    void run_fbi_payroll_crackdown();
    // The weekly ownership census 0x669390 (0x65FA00 step 29) —
    // recounts every legal record's per-gang owned word (the 0x627C50
    // Market Share index) from the map's gang-hosted cells.
    void run_ownership_census();
    // The gang hosting a cell for the Market Share factor: a living
    // stationed runner's gang, else runner_gang (-1 = civilian / none).
    int cell_host_gang(const Cell& c) const;
    void dispatch_arrests();
    void drain_crime_alerts();
    // ---- knownness (Round-3 §5) -------------------------------
    // Load-time seeds (W6 install replay + W7 know-all ctors): civic classes
    // known to all, every gang's own rackets/runners/premises known to it.
    void seed_knownness();
    // The stock racket links (section 12 step 1 OptId #2 = cell+0x30,
    //) bound onto the grid at scenario load.
    void bind_stock_rackets();
    void bind_stock_hosts();
    // The 0x761CC0 Go Straight executor tail (counter start + the AI
    // stance writes); the 0x6CFB30 weekly re-check of the gate.
    void go_straight_effects(std::size_t g);
    void run_weekly_straight_check();
    // The four +1260 milestone generators (see news_lead()) and the
    // gang command's printed name (`FIRST `NICK' LAST`, upper-cased).
    void run_weekly_news_milestones();
    // See compose_front_page / news_front_page.
    bool front_page_ladder(const NewsDigest& d, NewsLead& out) const;
    void close_front_page();
    // 0x596640 rows c, d and k + their leads (core/sim/news_sections).
    void run_weekly_news_justice();
    bool news_is_command(std::uint32_t index1) const;
    std::string news_story_name(std::uint32_t index1) const;
    std::string news_person_type_name(std::uint32_t index1) const;
    // 0x596640 rows b + h into news_death_lines_ (the death book
    // must still hold the closing week: call before telemetry_.reset_week).
    void run_weekly_news_deaths();
    std::string news_command_name(std::size_t g) const;
    // The same name for an explicit command index1 (a fallen or a new boss).
    std::string news_command_name_of(std::size_t g, std::uint32_t b1) const;
    // The weekly writers: W4 interrogation of held rival captives (retail:
    // the interrogation record list walked by the gang tick 0x6CFB30) and
    // W5 the newspaper's venue reveals (0x596640: this week's cat-13/14
    // construction/completion venues, 11x11 rival-presence suppression).
    void run_weekly_knowledge();
    // GOC_STATE_HASH instrument (SG5-02 diff-driven method): opt-in gate +
    // the per-subsystem hash row emitter (digest + mid-week lattice).
    static bool state_hash_rows_enabled();
    void log_state_hash_row(const char* tag);
    // Halt-purity instrument: one 64-bit digest over every section
    // except the informational hdr_meta (the parked-window drift detector's
    // comparison key; see advance()'s planning early-return).
    std::uint64_t state_hash_combined() const;
    void run_police_raids();
    void report_premises_to_fbi(Cell& cell);   // 0x4F7750
    // GOC_QA_FORCE_RAID one-shot plant for one gang (TEST-ONLY, SG9-03/04
    // hardened): operational premises + one stationed hood + suspect-bound
    // cell-varied crimes that survive the justice pass and the save/load.
    void qa_force_raid_plant(std::size_t gang_index);
    // Squad lifecycle (world.cpp police seams): the weekly
    // trigger's squad dispatch (false = no force could muster — the caller
    // falls back to the abstract resolution), the per-tick pump wrapper
    // (squad phase machine + the execute step), and the raid resolution
    // itself (0x4F6ED0 occupant flags + teardown + notify-22 telegram +
    // 0x585CB0 arrest pairing). ESCORT-CAPTIVE-FBI-LIST: case_serial is the F.B.I.
    // docket crime the raid answers, the detail's +0xBC (RaidSquad::case_serial).
    bool dispatch_police_raid_squad(Cell& target, std::size_t gang, std::uint32_t case_serial);
    void pump_police_raid_squads(int scale);
    void execute_police_raid(RaidSquad& sq);
    // RAID-TICK (0x7477D0): the dest test 0x609CF0 (reduced) and the phase-3
    // entry (notify 22 + sound 12).
    bool raid_site_ok(const RaidSquad& sq) const;
    // RAID-RAZE-LINK: 0x584940's tail (the press record, window bit 0x80).
    bool raid_book_site(Cell& c);
    // RAID-TICK-B: the occupant's vt+0x104 against the detail (0x4D9FB0 case 0x14).
    bool raid_surrenders(std::size_t who, const RaidSquad& sq, bool as_head = false);
    // RAID-CREW-HOLD: a class 28 / 31 captive's submit (0x4D9FB0 / 0x49A530
    // LABEL_102): his gun and his +0x114 crew's go, the crew are held and walk to the detail.
    void raid_hold_crew(std::size_t captive, std::size_t officer);
    void raid_arrive(RaidSquad& sq);
    // RAID-RECLASS stage 3: 0x585CB0's tag-30 arm on a gang command (0x4616D0 for
    // class 30, the +0xF8 list, the docket look-up and the station move); his per-tick slot
    // 0x462F30 (the held commands' release when the holder is gone); the justice weekly and
    // the World's half of the F.B.I. custody walk 0x4F4340 (goal deletes, home moves).
    void raid_hold_command(std::size_t i, const RaidSquad& sq);
    void run_held_release();
    void run_justice_weekly_core();
    void run_weekly_politics();
    // The 0x4BD310 election tick and the 0x6CFB30 campaign-upkeep
    // stanza, both ahead of the finance core.
    void run_weekly_election();
    void run_weekly_campaign_upkeep();
    void run_weekly_population();
    int run_recruit_supply(bool rebind = true);   // S25: 0x661160 (weekly, city build)
    long long supply_building_key(std::uint32_t col, std::uint32_t row) const;   // S26
    void destroy_person(std::size_t i);   // S26: J9 0x660E60's vt+0x08 (a tombstone)
    // AMBIENT-DRIVERS (GOCS v96): rebuild a pre-v96 writer's synthetic driver
    // block at store slot `at` (unbound), moving the load-built indices past it (the
    // press walkers, the spies, the L6 reserve). Returns the block size, 0 when none fits.
    std::size_t insert_legacy_driver_block(std::size_t at);
    void rebuild_hood_list();             // S27: city+0x64 from the L5 records
    int run_hood_top_up();                // 0x661160 L225-L265 (the supply's head)
    void run_hood_wander();               // S27: 0x6F22D0 L4068-L4093 (heavy phase)
    // The race record machine — ElectionRace_Begin 0x4BCD00, the
    // RefreshCandidates 0x4BD090 drop/top-up, the 0x4BD310 principal
    // top-up, the phase-6 resolution and the phase-7 reset.
    void election_begin_race(bool by_death);
    void election_refresh_candidates();
    void election_top_up_principals();
    void election_resolve();
    void election_reset_race();
    std::uint32_t election_draw_official(bool begin);

    // ---- police department staffing ----------------------
    // The department is FIVE role rosters formed weekly from the constable
    // pool (0x56D5E0 step 11, the six formers, in the fixed order guard
    // +0x118 -> station posts +0x198 -> patrol +0x138 -> investigations
    // +0x158 -> backup +0x178): guard/patrol sizes come from the
    // business-type bytes +0x47..+0x4A (Economics "mn/mx Pl G", "mn/mx Pl
    // P"), post sizes from byte +0x80 ("Mn POut"); the remainder waits
    // inside the station as the backup/pool reserve. Officers pulled onto
    // arrests fall back to the reserve and are re-rostered next weekly.
    struct PoliceStation {
        std::uint16_t col = 0, row = 0;   // the roster stack cell (dept HQ pos)
        int baseline = 0;                 // scenario-baked force count
    };
    // Squad-role rosters (the five CLists; role byte per duty record).
    enum PoliceRole : std::int8_t {
        kPoliceReserve = 0,        // constable pool +0x1B8
        kPolicePatrol = 1,         // patrol details +0x138 (+ authored beats)
        kPoliceGuard = 2,          // guard details +0x118
        kPoliceStationPost = 3,    // station posts +0x198
        kPoliceInvestigation = 4,  // investigation details +0x158
        kPoliceBackup = 5,         // backup squads +0x178
    };
    static constexpr int kPoliceBackupSquads = 16;   // 0x576F50 `Block = 16`
    struct PoliceDuty {
        std::int8_t role = 0;             // PoliceRole
        std::int16_t station = -1;        // police_stations_ index (-1 = none)
        bool authored = false;            // scenario beat (never re-rostered)
        // A station post man's un-jittered set-down ring point (test view;
        // transient, not in the save).
        std::int16_t ring_col = -1, ring_row = -1;
        std::int8_t ring_sx = 0, ring_sy = 0;
    };
    std::vector<PoliceStation> police_stations_;
    std::unordered_map<std::uint32_t, PoliceDuty> police_duty_;
    // Officers currently pulled off their duty by an arrest/alert; the
    // per-tick shepherd restores them when their order queue empties.
    std::vector<std::uint32_t> police_pulled_;
    std::vector<PoliceDetailRecord> police_details_;
    static bool is_police(const Entity& e) {
        return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20;
    }
    int nearest_police_station(int col, int row) const;
    void seed_police_duty();              // load(): stations, roles, beat orders
    // Ride (ledger2 row 5): park one police-liveried tag-13 car
    // per precinct at load — the fleet the raid squads ride (scenery when
    // idle). Deterministic + RNG-free, keyed to the police officer stacks, so
    // the POSITIONAL entity count is a pure function of the map (save
    // round-trip). Runs with the ambient/garage cohorts, before the binds.
    void seed_police_cars();
    // Set up the police-car ride for a just-formed squad: pick
    // the free precinct fleet car, start the leader's ride to the site
    // (DrivingSystem), and hide the other members in the occupant bank.
    // Returns false (the squad walks — the documented fallback) when no
    // fleet car is free or no ride route exists.
    bool board_raid_squad(RaidSquad& sq);
    // Disembark a squad whose ride journey has completed (or aborted): the
    // members materialize at the site kerb (occupant-bank setPos model) and
    // the Travel phase's assembly resumes.
    void disembark_raid_squad(RaidSquad& sq);
    void police_mark_pulled(std::size_t entity_index);
    void police_restore_duty(bool force_snap);   // shepherd / weekly upkeep
    void police_snap_home(std::size_t entity_index, const PoliceStation& st);
    void police_weekly_upkeep();          // dept weekly: pool + the 6 formers
    void police_form_details();           // the five squad-role rosters
    void police_scene_build();            // Mayor roll + the build pass
    static bool is_police_backup_car(const Entity& e);
    void police_park_backup_cars();
    void police_disband_backup();
    void pump_police_backup(int scale);
    struct PoliceBackupSquad {
        std::uint32_t head = 0, car1 = 0;
        std::vector<std::uint32_t> men;
        std::uint8_t phase = 0;           // 0 next leg, 1 riding, 2 walking the rest
        std::uint8_t retry = 0;           // the Stop(0, 48..111) wait of 0x7476E0
        std::uint16_t dest_col = 0, dest_row = 0;
    };
    std::vector<PoliceBackupSquad> backup_squads_;   // derived; rebuilt after a load
    bool backup_dirty_ = false;
    int police_beat_budget(int committed) const;   // 0x577450 + 0x4C3190
    bool police_scene_built_ = false;     // not saved; set by a save load
    bool police_building_ = false;        // inside the scene-build pass
    const data::EconomicsRow* police_econ_row(const Cell& c) const;
    bool police_anchor_cell(const Cell& c) const;   // 0x5C4610
    std::vector<const Cell*> police_anchor_cells() const;
    // Strategic-AI phases (staged reduction).
    // Weekly power ratings (city+0x2598 analog; 0x6DD2A0 staged) shared by
    // stop-them-winning and the task-25 power-extreme escalation.
    std::vector<std::int64_t> gang_power_ratings();
    // The city power share city+0x2598.. (0x6608E0).
    std::array<std::int32_t, 4> power_share_{};
    // intel_[me][rival] (0x6DEED0; transient, rebuilt in
    // every run_weekly_gang_ai before the attack planner reads it).
    std::array<std::array<RivalIntel, 4>, 4> intel_{};
    std::array<GangStrategy, 4> strategies_{};   // (gang+0x344)
    // (1): the city+0x44 newspaper orgs (section-5 L4).
    std::vector<NewspaperOrg> newspaper_orgs_;
    // The orgs' tag-25 walkers. Records at load, the patrol from finalize_load.
    std::vector<goc::data::MobileRecord> reporter_org_records_;
    std::vector<std::vector<goc::data::MobileRecord>> reporter_records_;
    ReporterPatrol reporters_;
    void ai_stop_winner(std::size_t g);
    void ai_stance_machine(std::size_t g);
    void ai_rebuild_intel(std::size_t g, std::size_t rival);   // 0x6DEED0
    // The finance cores' order-result report moves (the
    // head weekly 0x48E140's vt+0x160 report, 0x49B700 / 0x4C7DE0) ahead of
    // the remit, returning each gang's pre-fill {+0x838, +0x83C}; and the
    // per-rival income classifier 0x6DF4C0 after it.
    std::array<std::array<std::int32_t, 2>, 4> run_weekly_takings_reports();
    void run_weekly_income_classifier(
        const std::array<std::array<std::int32_t, 2>, 4>& pre_fill);
    // The WeeklyAIThink step-4 hostility-window fold:
    // re-add ALL FOUR aged event rows into the live hostility (floor 106
    // after each add), then age the window (head -> aged, head zeroed).
    void ai_fold_hostility_window(std::size_t g);
    void increase_protection(std::size_t g);
    void ai_recruit(std::size_t g);
    // S24: 0x6F9F60, the listed man covers a failed kind of the +0x828 mask.
    static bool ai_hire_covers_failed_kind(const Entity& e, std::uint32_t mask);
    // A planned order's group key (the creating
    // task's serial, 0x6751F0 item +4) and its task priority (+0x54 = task
    // +0x40).
    struct AiPlanTag {
        std::uint32_t key = 0;
        int prio = 0;
    };
    // One AI team's week: its men (the lieutenant first) and the orders its
    // 0x4917D0 week kept, each bound to the man of its bin-grid row.
    struct AiTeamWeek {
        std::vector<std::size_t> men;
        std::vector<CapturedOrder> orders;
    };
    // The gang's free field units, as the weekly planner drafts them.
    std::vector<std::size_t> ai_field_units(std::size_t g) const;
    // C19 follow-up 1: Assets' staff pay 0x4B4D40 (wage := demand on the budget).
    void ai_staff_pay(std::size_t g);
    // W1: task 21 Sell Empty Land 0x691C20 (the cheapest owned Lot, sold through 0x6D8E60).
    // True when a Lot was picked (the task's 2), sold or not.
    bool ai_sell_empty_land(std::size_t g);
    // S14: 0x6D7080's lieutenant quota (L436-L466) over the pool 0x6D6DA0 left: the
    // men it makes lieutenants of fresh teams, taken off `pool`.
    std::vector<std::size_t> ai_quota_lieutenants(std::size_t g, std::vector<std::size_t>& pool);
    // 0x6D4690 L173-L866 (world.cpp): groups, men, one 0x4917D0 week per
    // team. `planned` keeps what the teams kept.
    std::vector<AiTeamWeek> ai_bind_week(std::size_t g, const std::vector<std::size_t>& units,
                                         std::vector<CapturedOrder>& planned,
                                         const std::vector<AiPlanTag>& tags,
                                         bool* recruit_flag_out = nullptr);
    // S23 / S24: task 30 0x6760B0's site test (0x675F50 on one cell).
    bool ai_recruit_site(const Cell& c) const;
    // S24: the Recruiting orders one call of task 30 plants (see world.cpp); `marked_out`
    // gets the count of marked sites (0x6760B0 returns 2 when it is above 0).
    std::vector<Order> ai_recruit_batch(std::size_t g, int* marked_out = nullptr) const;
    // S24: 0x568160(kind), the cell capacity of one week's order of that kind.
    int ai_order_capacity(OrderKind kind) const;
    // S23: 0x6D4690 step 7 (L484-L668), the recruit wave over this week's quota teams.
    void ai_recruit_wave(std::size_t g, std::size_t pool_count,
                         const std::vector<std::size_t>& quota_men,
                         std::vector<AiTeamWeek>& teams);
    // One meeting per team (the AI's muster).
    void muster_ai_teams(std::size_t g, std::vector<AiTeamWeek> teams);
    // Tasks 39 Recruit Lawyer (tag 27, 0x676D60)
    // and 53 Recruit Accountant (tag 26, 0x6768D0). Fills the gang's
    // +0x48C / +0x488 slot from a known candidate; else, once per
    // strategy, appends the specialist sites (packed row << 16 | col) the
    // kind-15 Recruiting batch goes to onto `recruit_sites`.
    void ai_recruit_specialist(std::size_t g, std::uint8_t tag,
                               std::vector<std::uint32_t>& recruit_sites);
    // Retail 32 FBI's gate (0x4B1D50 L22-28): the FBI department's
    // pressure dword fbi+0x190+4·g is positive.
    bool ai_fbi_watch(std::size_t g) const {
        return g < 4 && justice_.fbi().pressure[g] > 0;
    }
    // A filled +0x488 / +0x48C slot (the election gate's liveness test).
    bool ai_specialist_live(std::uint32_t index1) const {
        const auto& ae = entities_.all();
        return index1 > 0 && index1 <= ae.size() && ae[index1 - 1].alive;
    }
    // Task 45 (0x4B76B0). Returns the GainMoney child's sum (L141: unarmed x the pistol
    // word) when the budget could not arm every unarmed man, else 0.
    long long ai_buy_weapons(std::size_t g);
    void ai_buy_vehicles(std::size_t g);   // task 46 (need-vehicles flag)
    // Plans into the week's captured-order list (released by the crew
    // meetings); `planned_per_unit` tracks the round-robin fill.
    // The planner's unit slots, the free men repeated (CHOICE: the bound,
    // past any week's planting).
    static constexpr std::size_t kAiPlanSlots = 1024;
    // The week's order list as the attack handlers see it.
    struct AiPlanCtx {
        std::vector<std::size_t>& units;
        std::size_t& u;
        std::vector<CapturedOrder>& planned;
        std::vector<int>& per_unit;
    };
    std::vector<AiAttackNote> ai_attack_notes_;
    void ai_note(std::size_t g, std::size_t target_gang, int task, const Order& o);
    void ai_attack_order(AiPlanCtx& c, const Order& o);
    bool ai_attack_gl(std::size_t g, std::size_t target_gang, AiPlanCtx& c);
    void ai_attack_income(std::size_t g, std::size_t target_gang, int child,
                          AiPlanCtx& c);
    bool ai_attack_protection(std::size_t g, std::size_t target_gang, AiPlanCtx& c);
    bool ai_scatter_point(int& col, int& row, int r);   // 0x60B040 (W3)
    void ai_point_off_gang(int& col, int& row);         // 0x60DCC0 (W3)
    std::vector<const Cell*> ai_rob_candidates(std::size_t g);
    // PLANNER-SITE-PROBE: task 6's site rank 0x692140 on the site (bx, by) for the
    // illegal kind (the class 0..4 and its host, a part possible), and task 15's spiral test
    // 0x690F50 on one cell; both run 0x609F40 with its draw on `rng`.
    int ai_illegal_site_rank(std::size_t g, std::uint32_t bx, std::uint32_t by, int kind,
                             IRng& rng, const Cell*& host);
    bool ai_extort_site(std::size_t g, int x, int y, IRng& rng);
    // TASK3-CANDIDATES: task 3 Buy Legal's reads (0x6958E0). The 0x68FDD0 gate
    // (true: the gang runs more than half of its turf's type-3 cells), the frontier scan
    // 0x68FAD0 (out null: any cell found) / 0x68FF20 (every cell found, in scan order; both
    // run 0x609F40 with its draw on `rng`), the sort key 0x6906E0 on two legal kinds and the
    // price vt+0xE0 (0x626CA0 on the master).
    bool ai_buy_legal_gate(std::size_t g) const;
    bool ai_buy_legal_scan(std::size_t g, IRng& rng, std::vector<const Cell*>* out);
    int ai_legal_kind_cmp(std::size_t g, int a, int b) const;
    void ai_buy_legal_sort(std::size_t g, std::vector<const Cell*>& list, IRng& rng) const;
    std::int64_t ai_legal_price(const Cell& c) const;
    // NEW-HQ: task 41's 0x4B5DA0 reads and moves, and task 43's site lists.
    //  - ai_premises_list: the gang's type-2 list +0x1FC (the premises it owns, store order);
    //  - ai_rival_knows: the vt+0x90(i) loop over i = 0..3 less the gang's own +0xF8;
    //  - ai_cell_flag20 / ai_cell_works: vt+0x88 & 0x20 and vt+0xC8 (0x5275A0 / 0x5268B0);
    //  - ai_move_hq: 0x6DBC70 (the HQ +0x2D0 and the setPos 0x5D1E50 of the command and
    //    every man on the lists, with the home bytes); ai_move_hideaway: 0x6DBC40;
    //  - ai_new_hq_sites: 0x692710 (sweep 0) / 0x692ED0 (sweep 1), the site blocks in list
    //    order, packed (by << 16) | bx.
    std::vector<Cell*> ai_premises_list(std::size_t g);
    bool ai_rival_knows(std::size_t g, const Cell& c) const;
    bool ai_cell_flag20(const Cell& c) const;
    int ai_cell_works(const Cell& c) const;
    void ai_move_hq(std::size_t g, const Cell& office);
    void ai_move_hideaway(std::size_t g, const Cell& office);
    std::vector<std::uint32_t> ai_new_hq_sites(std::size_t g, int sweep) const;
    bool ai_stop_winning(std::size_t g, std::size_t target_gang, AiPlanCtx& c);
    bool ai_attack_tour(AiPlanCtx& c, const Order& o);
    // W1: Assets' keeper pass 0x4B4500 (the count of the gang's racket keepers over its
    // tolerance; at band 0 it batches Intimidate over their cells when `c` is given) and the
    // bribe block 0x4B3C50 L238-L316 it gates: 0 nothing picked, 1 a kind-0x11 order planted,
    // 2 the price (*price_out) not under the budget.
    int ai_keeper_tolerance(std::size_t g, AiPlanCtx* c);
    int ai_assets_bribe(std::size_t g, AiPlanCtx* c, std::int64_t* price_out);
public:
    // W1 test hooks: the two Assets steps with no order list (the bribe's order is returned).
    int debug_ai_keeper_tolerance(std::size_t g) { return ai_keeper_tolerance(g, nullptr); }
    int debug_ai_assets_bribe(std::size_t g, Order* out, std::int64_t* price_out) {
        std::vector<std::size_t> units{0};
        std::size_t u = 0;
        std::vector<CapturedOrder> planned;
        std::vector<int> per(1, 0);
        AiPlanCtx c{units, u, planned, per};
        const int r = ai_assets_bribe(g, &c, price_out);
        if (out && !planned.empty()) *out = planned.front().order;
        return r;
    }
    // V3 (ASSETS-B): the keeper pass with a plan of `units` men; the planted orders in plan
    // order.
    int debug_ai_keeper_pass(std::size_t g, std::vector<Order>* out, std::size_t units = 64) {
        std::vector<std::size_t> men(units, 0);
        std::size_t u = 0;
        std::vector<CapturedOrder> planned;
        std::vector<int> per(units, 0);
        AiPlanCtx c{men, u, planned, per};
        const int r = ai_keeper_tolerance(g, &c);
        if (out)
            for (const CapturedOrder& p : planned) out->push_back(p.order);
        return r;
    }

private:
    void ai_explore_blocks(std::size_t g, std::size_t target_gang, int task,
                           const std::vector<std::uint32_t>& cells, AiPlanCtx& c);
    void ai_extort_territory(std::size_t g, std::size_t target_gang, int task, AiPlanCtx& c);
    Order ai_extort_tour(OrderArea& pool, int hq_c, int hq_r,
                         OrderKind kind = OrderKind::ExtortBusiness) const;
    void ai_patrol_territory(std::size_t g, std::size_t target_gang, int task, AiPlanCtx& c);
    int ai_plan_scouts(std::size_t g, int nibble, std::vector<std::size_t>& units,
                       std::size_t& u, std::vector<CapturedOrder>& planned,
                       std::vector<int>& planned_per_unit);
    void push_week_stat();
    // The hire register 0x6D8D10 on an existing man for gang g, and the
    // human weekly's release of the unhired (0x6D6860 @0x6D6A28-@0x6D6AA0).
    void hire_register(std::size_t entity_index, std::size_t g);
    void release_human_recruit_lists();
    void seed_premises_owners();
};

}  // namespace goc::core
