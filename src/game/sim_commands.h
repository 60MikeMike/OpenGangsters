// The UI -> simulation command seam.
//
// SimCommands owns the ONLY non-const core::World& the UI layer may use.
// Every UI-originated mutation is one command here: a stable CmdId, a plain
// serializable payload struct, a CmdResult{ok, reason}, and ONE post-command
// hook (the app's book roster + map refresh). The game rules that lived in
// the UI — bail $100 x weeks, the $500 case bribe, the card kill, drop
// protection, the promote/demote team surgery — moved here VERBATIM; moving
// them into core::World methods with tests is a sim-lane follow-up (the
// raw entity/cell/cash writes below are that follow-up's whole surface).
//
// This is the multiplayer / replay seam: (game/command_log) records
// every command with its tick + payload when a CommandLog is attached.
// Pinned by tests/test_sim_commands.cpp + tests/test_command_log.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/sim/world.h"

namespace goc::game {

class SoundEventService;
class CommandLog;

// ---- command ids -------------------------------------------------------------
// Retail nets the same verbs over three channels (part B). An id that
// has a retail number CARRIES it in the low byte, its channel in the high
// byte:
//   0x00nn  the HUD command channel: the sub_4052E0(nn, buf, len) emitters ->
//           Net_SubmitCommand 0x5F9C70 (u16 cmd at +0), applied by
//           Net_ApplyHudCommand 0x687630 (coverage_10 catalogue; numbers
//           re-read from the emitter call sites);
//   0x01nn  entity sub-commands: Net_EmitOrApplyEntityMsg 0x487EF0 (thunk
//           0x4037BA) — the in-week unit orders 10-13, the stop blob 18, the
//           game-speed byte 17;
//   0x02nn  session messages: Net_DispatchSessionMessage 0x52DF80 (pause
//           13 / unpause 15, the begin-week barrier 12);
//   0x10nn  recode-only verbs: no retail net command is traced for them (the
//           lawyer/accountant/diplomacy order surfaces, menu/session knobs,
//           the reader's generation mutes, the cheat).
enum class CmdChannel : std::uint8_t {
    Hud = 0x00, Entity = 0x01, Session = 0x02, Recode = 0x10,
};

enum class CmdId : std::uint16_t {
    // -- HUD command channel ---------------------------------------------------
    DemoteLieutenant = 5,    // GangPage_DemoteLieutenant 0x67D340
    PromoteMember = 6,       // GangPage_PromoteMemberConfirm 0x5EDB40 -> 0x67DBD0
    DemoteMember = 7,        // GangPage_DemoteMemberToPool 0x67E330
    AssignTeam = 8,          // GangPage_AssignHoodToTeam 0x67ED30
    PromotePoolHood = 9,     // GangPage_PromoteDraggedHoodConfirm 0x5EDA60 -> 0x67F270
    PayGangster = 11,        // pay flush 0x416A70 -> 0x67FC90 (lieutenant / boss)
    PayHood = 12,            // pay flush 0x416B20 -> 0x67FE60 (hood)
    Dismiss = 13,            // hoods-page sack confirm (widget 155) -> 0x680610
    KillMember = 14,         // hoods-page kill confirm (widget 156) -> 0x680730
    HireAsMember = 15,       // PersonnelPage_HireAsMemberConfirm 0x5EDE80 -> 0x6808C0
    HireAsLieutenant = 16,   // PersonnelPage_HireAsLieutenantConfirm 0x5EDC40 -> 0x680DC0
    IssueOrder = 21,         // order_submit_net 0x5B9A00 (book + building panel)
    HireToPool = 26,         // PersonnelPage_HireToPoolConfirm 0x5EE040 -> 0x6813A0
    GiveWeapon = 27,         // cmd27 0x6831E0 -> 0x683270 (pool -> person)
    TakeWeapon = 28,         // cmd28 0x6834A0 -> 0x683530 (person -> pool)
    BuyWeapon = 29,          // cmd29_emit_buy_weapon 0x683760 -> 0x683800
    SellWeapon = 30,         // cmd30 0x683AA0 -> 0x683B40
    GiveVehicle = 31,        // cmd31 0x683E20 -> 0x683F10
    TakeVehicle = 32,        // cmd32 0x6841C0 -> 0x6842B0
    BuyVehicle = 33,         // cmd33_emit_buy_vehicle 0x684560 -> 0x684660
    SellVehicle = 34,        // cmd34 0x685BC0 -> 0x685CC0
    SetManagerWage = 35,     // cmd35 pay entity 0x686220 (Order_SetManagerWage, widget 410)
    SetTrading = 36,         // Commence / Cease Trading: 0x407112(x, y, on) -> 0x686300
    BookShutdown = 38,       // 0x686610 (flags &~0x100 | 0xC0)
    BookSale = 39,           // 0x686740 ((flags & 0xFCBF) | 0x240)
    SackManager = 40,        // 0x686870 (building-panel sack, confirm mode 5)
    SetStance = 45,          // cmd45_emit_set_gang_stance 0x686A90
    HireAllToPool = 47,      // personnel widget 233 0x6818F0 -> 0x681980
    LieutenantArea = 48,     // (8): 0x755FF0's +0x200 & 8 arm (no net cmd)
    // -- entity sub-commands ---------------------------------------------------
    ArmedMove = 0x010A,      // 0x4891A0 (goal 0)
    ArmedKill = 0x010B,      // 0x489300 (goal 26)
    ArmedAssault = 0x010C,   // 0x489470 (goal 24)
    ArmedTail = 0x010D,      // 0x4895E0 (goal 29)
    SetSpeed = 0x0111,       // game+0x16D8 speed byte
    StopUnit = 0x0112,       // ArmedOrder_StopSelection 0x70D680 -> 0x4037BA(18)
    // The watch window's strip 102 / 103 / 104 (0x4A97F0 'f' / 'g' /
    // 'h' -> 0x4037BA(14 / 15 / 16); payload StopUnitCmd {gang, unit}).
    WatchCancelOrder = 0x010E,   // 0x4DBF10
    WatchWaitContinue = 0x010F,  // 0x4DC2E0 on a hold, else 0x4DC130
    WatchLeaveVehicle = 0x0110,  // 0x4DC320 -> 0x4DC130 while riding
    // -- session messages ------------------------------------------------------
    BeginWeek = 0x020C,      // week barrier (MP); SP: the 0x5EE440 confirm commit
    Pause = 0x020D,          // pause request (SP: game+0x14E4 toggle)
    Unpause = 0x020F,        // unpause request
    // -- recode-only verbs -----------------------------------------------------
    PlanRemove = 0x1001,     // the planning row's [X] chip
    // 0x1002 / 0x1003 retired (the recode lawyer BAIL / BRIBE).
    BribeOfficial = 0x1004,  // Named-official bribes
    EmployPolice = 0x1005,
    // 0x1006 retired (retail's D.A. reveal is part of the bribe, 0x75F940).
    GoStraight = 0x1007,
    ResumeCrime = 0x1008,
    RunForOffice = 0x1009,
    WithdrawCampaign = 0x100A,
    SetEvadeTax = 0x100B,    // accountant
    Audit = 0x100C,          // accountant
    SnitchBuy = 0x100D,
    SetPrisonerAction = 0x100E,
    SetPrisonerCursor = 0x1018,
    SetTeamName = 0x1019,    // UI-TEAMNAME: the gang card's commit 0x687030
    // WATCH-SCATTER: the watch window's +0x84 0x800000 write on c.unit (payload
    // StopUnitCmd): SetTarget 0x4A91C0 L66-L77 sets it, the window's 0x4A8C90 clears it.
    // Retail writes the person from the UI (single player, no net command).
    WatchScatterMark = 0x101A,
    WatchScatterClear = 0x101B,
    SetGangColour = 0x100F,  // Change Details colour (session start / reload)
    ToggleGenMute = 0x1010,  // reader second toggle row (inbox+146..151)
    SetEconomyStrength = 0x1011,
    SetOpponentsAi = 0x1012,
    SetHumanGangName = 0x1013,
    SetCareerStamp = 0x1014,
    SetPlanningEnabled = 0x1015,
    EnterPlanning = 0x1016,
    CheatCash = 0x1017,      // "I LOVE HANSON"
    // -- recode-only QA verbs: the --qa-script evidence ops (game/qa_script;
    //), never on a player path --------------------------------------
    QaIssueOrderNow = 0x10F0,   // simorder: the scripted LIVE issue
    QaStockArmory = 0x10F1,     // simorder bomb: stock the armoury slot first
    QaPlantWorks = 0x10F2,      // simworks: plant a works machine
};

constexpr CmdChannel cmd_channel(CmdId id) {
    return static_cast<CmdChannel>(static_cast<std::uint16_t>(id) >> 8);
}
// The retail command / sub-command / message number (0 for recode-only ids).
constexpr int retail_number(CmdId id) {
    return cmd_channel(id) == CmdChannel::Recode
               ? 0
               : static_cast<int>(static_cast<std::uint16_t>(id) & 0xFFu);
}
// The clock commands (speed, pause): they move no entity, cell or plan, so
// no roster/map view depends on them.
constexpr bool is_clock_command(CmdId id) {
    return id == CmdId::SetSpeed || id == CmdId::Pause ||
           id == CmdId::Unpause;
}
// The QA verbs: the scripted evidence ops never refreshed the book's roster
// or map either (the app's post-command hook skips them like the clock).
constexpr bool is_qa_command(CmdId id) {
    return id == CmdId::QaIssueOrderNow || id == CmdId::QaStockArmory ||
           id == CmdId::QaPlantWorks;
}

// ---- the result --------------------------------------------------------------
struct CmdResult {
    bool ok = false;
    // Why the command refused: the exact user-visible text where the UI
    // shows one (the strings the UI printed before), else the
    // diagnostic the UI logs; empty for a silent refusal (and on ok).
    std::string reason;
    // The retail order-refusal voice the UI plays (core::OrderRefusal,
    // 0x5BBEE0 — e.g. kRefusalNotEnoughMoney); 0 = none.
    int refusal = core::kRefusalNone;
    // The money the verb moved or quoted / the names it revealed (per
    // command, documented at its declaration); 0 otherwise.
    std::int64_t amount = 0;
    // The entity the verb created or acted on (hire verbs: the new member;
    // the panel sack: the manager); SIZE_MAX otherwise.
    std::size_t entity = SIZE_MAX;
};

// ---- payloads (plain data: the net / replay record) --------------------------
// Gang and entity references are indices (gangs() / the entity store).
struct IssueOrderCmd {            // book tray + building panel
    std::uint32_t gang = 0;
    std::uint32_t unit = 0;
    core::Order order;
};
struct ArmedOrderCmd {            // F1-F4 armed click (id by order kind)
    std::uint32_t gang = 0;
    std::uint32_t unit = 0;
    core::Order order;
};
struct StopUnitCmd { std::uint32_t gang = 0, unit = 0; };
struct PlanRemoveCmd { std::uint32_t gang = 0, entry = 0; };
struct SetPayCmd { std::uint32_t unit = 0; std::int32_t wage = 0; };
struct SetManagerWageCmd { std::uint32_t unit = 0; std::int32_t wage = 0; };
struct PromoteCmd { std::uint32_t unit = 0; std::int32_t wage = 0; };
struct AssignTeamCmd { std::uint32_t unit = 0, leader = 0; };
struct DemoteCmd { std::uint32_t unit = 0; };
// `row` is the listed man's entity index (the PERSONNEL rows
// are the men on the human's +0x27C list, World::human_listed).
struct HireCmd { std::int32_t row = -1; };
struct LieutenantAreaCmd {
    std::uint32_t lieutenant = 0;   // entity index1
    std::int32_t bc0 = 0, br0 = 0, bc1 = 0, br1 = 0;
};
struct HireAsMemberCmd { std::int32_t row = -1; std::uint32_t leader = 0; };
struct DismissCmd { std::uint32_t unit = 0; };
struct KillMemberCmd { std::uint32_t unit = 0; };
struct GangCmd { std::uint32_t gang = 0; };   // the one-gang verbs
struct BribeOfficialCmd {
    std::uint32_t gang = 0;
    core::World::BribeTarget target = core::World::BribeTarget::Mayor;
    std::uint32_t official_index1 = 0;   // the job card's named person, 0 none
};
struct SetEvadeTaxCmd { std::uint32_t gang = 0; bool on = false; };
struct SnitchBuyCmd { std::uint32_t gang = 0, target = 0; };
struct SetPrisonerCursorCmd { std::uint32_t abduction = 0; std::int32_t delta = 0; };
struct SetPrisonerActionCmd {
    std::uint32_t abduction = 0;
    std::int32_t action = 0;
    std::uint32_t gang = 0;
};
struct SetStanceCmd {
    std::uint32_t gang = 0, rival = 0;
    std::int32_t stance = 0;
};
struct CellCmd { std::uint32_t fc = 0, fr = 0; };
// The building panel's widget 100 (0x6B3DE0 case 'd' -> 0x407112(x, y, on)).
struct CellToggleCmd { std::uint32_t fc = 0, fr = 0; bool on = false; };
struct CellGangCmd { std::uint32_t fc = 0, fr = 0; std::int32_t gang = -1; };
struct BuyArmoryCmd { std::uint32_t gang = 0; std::int32_t slot = 0; };
// Cmds 27-34: the person (entity index), the weapon kind / vehicle
// row, the quoted price (+15144; the buys / sells only).
struct ResourceCmd {
    std::uint32_t person = 0;
    std::int32_t item = 0;
    std::int64_t price = 0;
};
struct SetSpeedCmd { std::int32_t level = 0; };
struct SetPausedCmd { bool paused = false; };
struct SetGangColourCmd { std::int32_t colour = 0; };
struct ToggleGenMuteCmd { std::uint32_t slot = 0; };
struct SetValueCmd { std::int32_t value = 0; };   // the int session knobs
struct SetHumanGangNameCmd { std::string name; };
struct SetTeamNameCmd { std::uint32_t unit = 0; std::string name; };
struct SetCareerStampCmd { std::uint32_t stamp = 0; };
struct SetPlanningEnabledCmd { bool on = false; };
struct CheatCashCmd { std::uint32_t gang = 0; std::int64_t cash = 0; };

class SimCommands {
public:
    using PostHook = std::function<void(CmdId, const CmdResult&)>;

    // `snd` (optional) receives the card kill's death-observer mark.
    explicit SimCommands(core::World& world, SoundEventService* snd = nullptr)
        : w_(world), snd_(snd) {}

    // The ONE post-command hook: fired after every command with its id and
    // result (the app refreshes its book roster + map on ok).
    void set_post_hook(PostHook h) { hook_ = std::move(h); }
    // Record every command (tick + id + payload) into `log`
    // (nullptr = no recording; the log must outlive the attachment).
    void set_log(CommandLog* log) { log_ = log; }

    // (The.3 const read views retired the UI reads
    // scheduler() / orders() / movement() through core::World's own const
    // accessors.)

    // -- presentation feed drains: NOT commands (each client consumes its own
    //    sim->UI event feeds locally; no CmdId, no hook) --
    // The telegram builders' composed records, moved out.
    std::vector<core::Telegram> take_telegrams();
    // The ids of records the feed's insert removed from
    // its live category lists since the last drain (a far duplicate it
    // replaced, a 10-per-category eviction) — the reader drops them too.
    std::vector<std::uint32_t> take_retired_telegrams();
    // The reader deleted record `id`: the feed's live list loses it as well
    // (so a later duplicate is no longer suppressed by a record the player
    // already threw away).
    void erase_telegram(std::uint32_t id);
    // The reveal-flip feed (UX10-01(c)), copied out and cleared.
    std::vector<core::OrderSystem::RevealFlip> take_reveal_flips();

    // ---- orders --------------------------------------------------------------
    // ONE planning-vs-live routing (the order book's tray, the building
    // panel, the armed click): during the planning halt the order books
    // into the gang's week plan, otherwise the unit's queue is replaced.
    CmdResult issue_order(const IssueOrderCmd& c);
    CmdResult issue_armed_order(const ArmedOrderCmd& c);
    // ArmedOrder_StopSelection (End): drop every order now (+ the unit's
    // booked plan rows during the halt).
    CmdResult stop_unit(const StopUnitCmd& c);
    // The watch strip's entity sub-commands 14 / 15 / 16, applied
    // at once (the single-player arm of 0x487EF0) on c.unit.
    CmdResult watch_cancel_order(const StopUnitCmd& c);
    CmdResult watch_wait_continue(const StopUnitCmd& c);
    CmdResult watch_leave_vehicle(const StopUnitCmd& c);
    // WATCH-SCATTER: World::set_watch_scatter(c.unit, on); refused when the man
    // does not qualify or holds the bit already.
    CmdResult watch_scatter_mark(const StopUnitCmd& c);
    CmdResult watch_scatter_clear(const StopUnitCmd& c);
    CmdResult plan_remove(const PlanRemoveCmd& c);

    // ---- the roster verbs (card buttons) ------------
    // Card pay editor: writes the stepped wage (id 11 lieutenant/boss, 12
    // hood). amount = the wage written.
    CmdResult set_pay(const SetPayCmd& c);
    // Manager-wage widget 410 commit (Person_SetWagePaid 0x4633B0 =
    // person+0x7E). amount = the wage written.
    CmdResult set_manager_wage(const SetManagerWageCmd& c);
    // Promote commit (id 9 pool hood / 6 team member): re-validated (the
    // confirm can sit open across sim ticks), retag 29 -> 28, wage = quote.
    CmdResult promote(const PromoteCmd& c);
    CmdResult assign_team(const AssignTeamCmd& c);
    CmdResult demote_lieutenant(const DemoteCmd& c);
    CmdResult demote_member(const DemoteCmd& c);
    // Hire verbs: the PERSONNEL page's commands on a man of
    // the human's +0x27C list (World::hire_listed, the 0x6D8D10 register; no
    // cash moves). The hired man's index comes back in `entity`. A row that is
    // no longer listed (a drop or a confirm can outlive the next Begin's
    // release) refuses silently.
    // hire_to_pool: net cmd 26 (0x6813A0 / 0x681460) - a hood to the pool, a
    // tag 26 / 27 into the gang's slot.
    CmdResult hire_to_pool(const HireCmd& c);
    // (§1.6): the personnel hood tab's "Move all hoods to
    // pool" (widget 233, net cmd 47 0x681980): World::hire_listed_all_to_pool;
    // amount = the number moved.
    CmdResult hire_all_to_pool();
    CmdResult toggle_lieutenant_area(const LieutenantAreaCmd& c);
    // hire_as_lieutenant: net cmd 16 (0x680DC0 / 0x680E40), amount = the new
    // wage; hire_as_member: net cmd 15 (0x6808C0 / 0x680980) into `leader`'s
    // team (gate: team members < 9, the 159 ladder).
    CmdResult hire_as_lieutenant(const HireCmd& c);
    // True while `row` names a man on the human's +0x27C list (the hire
    // verbs' silent stale-row guard).
    bool hire_row_open(int row) const;
    CmdResult hire_as_member(const HireAsMemberCmd& c);
    CmdResult dismiss(const DismissCmd& c);
    CmdResult kill_member(const KillMemberCmd& c);

    // ---- lawyer / accountant / diplomacy -------------------------------------
    // amount = the quote charged (bribe/police); names revealed (lists).
    CmdResult bribe_official(const BribeOfficialCmd& c);
    CmdResult employ_police(const GangCmd& c);
    CmdResult go_straight(const GangCmd& c);
    CmdResult resume_crime(const GangCmd& c);
    CmdResult run_for_office(const GangCmd& c);
    CmdResult withdraw_campaign(const GangCmd& c);
    CmdResult set_evade_tax(const SetEvadeTaxCmd& c);
    CmdResult audit(const GangCmd& c);
    // amount = names revealed.
    CmdResult snitch_buy(const SnitchBuyCmd& c);
    CmdResult set_prisoner_action(const SetPrisonerActionCmd& c);
    // 226 / 227 on the Interrogate card: a view, recorded but not gameplay.
    CmdResult set_prisoner_read_cursor(const SetPrisonerCursorCmd& c);
    CmdResult set_stance(const SetStanceCmd& c);

    // ---- the building panel ----------------------------------------------------
    // Widget 100, Commence / Cease Trading (0x686300) on the panel's MASTER cell (fc, fr).
    CmdResult set_trading(const CellToggleCmd& c);
    // The confirm-page verbs take the SELECTED cell and resolve its master
    // (WorldQueries::biz_cell) like the panel; refusals carry the shared
    // biz_action_gates deny line (the one-classifier contract).
    CmdResult book_shutdown(const CellGangCmd& c);
    // amount = the sale value quoted before booking.
    CmdResult book_sale(const CellGangCmd& c);
    // entity = the sacked manager.
    CmdResult sack_manager(const CellGangCmd& c);

    // ---- resources -----------------------------------------------------------
    // The eight Resources commands. A refused buy
    // carries the "not enough money" voice (0x5BBEE0 -7); the others
    // refuse silently (the page gates them by the button states).
    CmdResult give_weapon(const ResourceCmd& c);     // 27
    CmdResult take_weapon(const ResourceCmd& c);     // 28
    CmdResult buy_weapon(const ResourceCmd& c);      // 29
    CmdResult sell_weapon(const ResourceCmd& c);     // 30
    CmdResult give_vehicle(const ResourceCmd& c);    // 31
    CmdResult take_vehicle(const ResourceCmd& c);    // 32
    CmdResult buy_vehicle(const ResourceCmd& c);     // 33
    CmdResult sell_vehicle(const ResourceCmd& c);    // 34

    // ---- the clock / the week ------------------------------------------------
    CmdResult set_speed(const SetSpeedCmd& c);
    CmdResult set_paused(const SetPausedCmd& c);
    CmdResult begin_working_week();
    CmdResult enter_planning();

    // ---- session knobs + presentation toggles ---------------------------------
    CmdResult set_gang_colour(const SetGangColourCmd& c);
    CmdResult toggle_gen_mute(const ToggleGenMuteCmd& c);
    CmdResult set_economy_strength(const SetValueCmd& c);
    CmdResult set_opponents_ai(const SetValueCmd& c);
    CmdResult set_human_gang_name(const SetHumanGangNameCmd& c);
    // UI-TEAMNAME: a lieutenant's team name (0x687030; World::set_team_name).
    CmdResult set_team_name(const SetTeamNameCmd& c);
    CmdResult set_career_stamp(const SetCareerStampCmd& c);
    CmdResult set_planning_enabled(const SetPlanningEnabledCmd& c);
    CmdResult cheat_cash(const CheatCashCmd& c);

    // ---- QA-only verbs (game/qa_script's evidence ops) ----------------
    // simorder: replace the unit's queue NOW — no planning routing, the
    // scripted evidence ops expect the order at once.
    CmdResult qa_issue_order_now(const IssueOrderCmd& c);
    // simorder bomb: World::buy_armory (the plant's -6 empty-slot gate);
    // refuses when the gang cannot afford it.
    CmdResult qa_stock_armory(const BuyArmoryCmd& c);
    // simworks: plant an active works machine — state 4 new construction,
    // 3 weeks — on the master of fine cell (fc, fr), mirroring the real
    // state-4 build path's ground-only under-works mask (W19-6: the 537
    // slab cap); a synthetic stand-in for an organic develop/burn so the
    // WEEKLY paper pass has a venue to name. Refuses an off-grid cell.
    CmdResult qa_plant_works(const CellCmd& c);

private:
    CmdResult fire(CmdId id, CmdResult r) {
        if (log_) commit_log(id);
        if (hook_) hook_(id, r);
        return r;
    }
    // Stage the entry's tick + payload; fire() commits it.
    template <class T>
    void note(const T& payload);
    void note();
    void commit_log(CmdId id);
    // Returns the booking refusal (core::OrderRefusal; 0 = ok).
    int route_order(std::size_t gang, std::size_t unit,
                    const core::Order& o);

    core::World& w_;
    SoundEventService* snd_;
    PostHook hook_;
    CommandLog* log_ = nullptr;
};

}  // namespace goc::game
