// The UI -> simulation command seam (see sim_commands.h). Every body
// below is the app's former inline code, moved verbatim (the UI keeps its
// selection derivation, dialogs, cues and status lines; the world writes and
// the world-side rules live here).
#include "game/sim_commands.h"

#include <algorithm>
#include <utility>

#include "core/fire/appearance_gen.h"   // qa_plant_works
#include "core/sim/command_tabs.h"     // The gang page tabs
#include "game/armed_orders.h"
#include "game/command_log.h"
#include "game/sound_events.h"
#include "game/ui/drag_payload.h"
#include "game/world_queries.h"

namespace goc::game {

namespace {

CmdResult done() {
    CmdResult r;
    r.ok = true;
    return r;
}
CmdResult refused(std::string reason = {}, int refusal = core::kRefusalNone) {
    CmdResult r;
    r.reason = std::move(reason);
    r.refusal = refusal;
    return r;
}

}  // namespace

// ---- the command log ------------------------------------------------
template <class T>
void SimCommands::note(const T& payload) {
    if (log_) log_->stage(w_.sim_ticks(), CmdPayload{payload});
}
void SimCommands::note() {
    if (log_) log_->stage(w_.sim_ticks(), CmdPayload{});
}
void SimCommands::commit_log(CmdId id) { log_->commit(id); }

// ---- presentation feed drains -----------------------------------------------

std::vector<core::Telegram> SimCommands::take_telegrams() {
    auto& built = w_.telegram_feed().composed();
    std::vector<core::Telegram> out = std::move(built);
    built.clear();
    return out;
}

std::vector<std::uint32_t> SimCommands::take_retired_telegrams() {
    auto& gone = w_.telegram_feed().retired();
    std::vector<std::uint32_t> out = std::move(gone);
    gone.clear();
    return out;
}

void SimCommands::erase_telegram(std::uint32_t id) {
    w_.telegram_feed().erase(id);
}

std::vector<core::OrderSystem::RevealFlip> SimCommands::take_reveal_flips() {
    std::vector<core::OrderSystem::RevealFlip> out = w_.orders().reveal_flips();
    if (!out.empty()) w_.orders().clear_reveal_flips();
    return out;
}

// ---- orders -------------------------------------------------------------------

// The planning-vs-live routing the book tray and the armed click shared:
// PLANNING books into the week plan (World::plan_assign — the begin-week
// muster releases it), otherwise the unit's queue is replaced.
// Both paths run the 0x5B9C00 booking gate first (0x4917D0
// GroupTime, World::booking_refusal) — a refused order is not kept and the
// result carries the 0x5BBEE0 reason for the order-refused voice.
int SimCommands::route_order(std::size_t gang, std::size_t unit,
                             const core::Order& o) {
    if (w_.planning()) return w_.plan_assign(gang, unit, o);
    core::Order probe = o;
    const int r = w_.booking_refusal(gang, unit, probe);
    if (r != core::kRefusalNone) return r;
    w_.orders().clear(unit);
    w_.orders().assign(unit, o);
    return core::kRefusalNone;
}

CmdResult SimCommands::issue_order(const IssueOrderCmd& c) {
    note(c);
    const int r = route_order(c.gang, c.unit, c.order);
    if (r != core::kRefusalNone) return fire(CmdId::IssueOrder, refused({}, r));
    return fire(CmdId::IssueOrder, done());
}

CmdResult SimCommands::issue_armed_order(const ArmedOrderCmd& c) {
    note(c);
    // The id is the armed row's entity sub-command (the
    // armed_orders.h evidence table): kill 11 / assault 12 / tail 13 /
    // move-to 10.
    CmdId id = CmdId::ArmedMove;
    for (int m = 0; m < 4; ++m)
        if (kArmedOrderModes[m].kind == c.order.kind) {
            id = static_cast<CmdId>(0x0100 | kArmedOrderModes[m].net_cmd);
            break;
        }
    const int r = route_order(c.gang, c.unit, c.order);
    if (r != core::kRefusalNone) return fire(id, refused({}, r));
    return fire(id, done());
}

CmdResult SimCommands::stop_unit(const StopUnitCmd& c) {
    note(c);
    // ArmedOrder_StopSelection 0x70D680: drop every order NOW (kind 0,
    // flags 2|0x10|0x100, no target = the order-book STOP verb).
    if (w_.planning()) w_.plan_clear_unit(c.gang, c.unit);
    w_.orders().clear(c.unit);
    return fire(CmdId::StopUnit, done());
}

// (.5): 0x487EF0 cases 14-16, the single-player
// arm - applied at once, a dead man (0x38000000) skipped by the core verbs.
CmdResult SimCommands::watch_cancel_order(const StopUnitCmd& c) {
    note(c);
    return fire(CmdId::WatchCancelOrder,
                w_.orders().cancel_current(c.unit) ? done() : refused());
}

CmdResult SimCommands::watch_wait_continue(const StopUnitCmd& c) {
    note(c);
    // Case 15: a current kind-0x1E order -> 0x4DC2E0 (release), else
    // 0x4DC130 (the hold).
    const core::OrderQueue* q = w_.orders().queue(c.unit);
    const core::Order* cur = q ? q->current() : nullptr;
    const bool ok = (cur && cur->kind == core::OrderKind::GuardPosition)
                        ? w_.orders().release_hold(c.unit)
                        : w_.orders().wait_hold(c.unit);
    return fire(CmdId::WatchWaitContinue, ok ? done() : refused());
}

CmdResult SimCommands::watch_leave_vehicle(const StopUnitCmd& c) {
    note(c);
    // Case 16: only while his current order rides a car (sub-goal type 10;
    // the recode's `aboard` on a bound car), then 0x4DC320 -> 0x4DC130.
    const auto& all = w_.entities().all();
    const core::OrderQueue* q = w_.orders().queue(c.unit);
    const bool riding = c.unit < all.size() && all[c.unit].aboard &&
                        all[c.unit].vehicle_index1 != 0 && q &&
                        q->has_current();
    const bool ok = riding && w_.orders().wait_hold(c.unit);
    return fire(CmdId::WatchLeaveVehicle, ok ? done() : refused());
}

CmdResult SimCommands::watch_scatter_mark(const StopUnitCmd& c) {
    note(c);
    return fire(CmdId::WatchScatterMark,
                w_.set_watch_scatter(c.unit, true) ? done() : refused());
}

CmdResult SimCommands::watch_scatter_clear(const StopUnitCmd& c) {
    note(c);
    return fire(CmdId::WatchScatterClear,
                w_.set_watch_scatter(c.unit, false) ? done() : refused());
}

CmdResult SimCommands::plan_remove(const PlanRemoveCmd& c) {
    note(c);
    CmdResult r;
    r.ok = w_.plan_remove(c.gang, c.entry);
    return fire(CmdId::PlanRemove, r);
}

// ---- the roster verbs ------------------------------------------------------------

CmdResult SimCommands::set_pay(const SetPayCmd& c) {
    note(c);
    auto& all = w_.entities_mutable().all_mutable();
    if (c.unit >= all.size()) return fire(CmdId::PayGangster, refused());
    core::Entity& me = all[c.unit];
    const CmdId id = me.raw_tag == 29 ? CmdId::PayHood : CmdId::PayGangster;
    me.wage = static_cast<std::uint16_t>(c.wage);
    CmdResult r = done();
    r.amount = me.wage;
    return fire(id, r);
}

// The retail widget-410 commit (Order_SetManagerWage 0x686220 SP path ->
// Person_SetWagePaid 0x4633B0 = person+0x7E). The weekly wage bill
// (Gang_ComputeWeeklyWageBill 0x6D3B20 = gang_finance's e.wage sum)
// consumes the field on the next payroll; nothing else to plumb.
CmdResult SimCommands::set_manager_wage(const SetManagerWageCmd& c) {
    note(c);
    auto& all = w_.entities_mutable().all_mutable();
    if (c.unit >= all.size()) return fire(CmdId::SetManagerWage, refused());
    core::Entity& e = all[c.unit];
    e.wage = static_cast<std::uint16_t>(std::clamp(c.wage, 1, 999));
    CmdResult r = done();
    r.amount = e.wage;
    return fire(CmdId::SetManagerWage, r);
}

// Promote commit (GangPage_Promote*Confirm 0x5EDA60/0x5EDB40 YES): the
// wage through the same entity field the manager-wage page commits
// (person +0x7E = Entity::wage) and the 29 -> 28 retag (the AI/meetings
// promotion convention). The pool-hood drop is retail cmd 9, the team-row
// drop cmd 6.
CmdResult SimCommands::promote(const PromoteCmd& c) {
    note(c);
    // The rule is core::World::promote_member; the CmdId (pool
    // hood vs team member) is classified off the pre-commit entity.
    if (!w_.human_member_live(c.unit))
        return fire(CmdId::PromotePoolHood, refused());
    const CmdId id = w_.entities().all()[c.unit].crew_leader_index1 == 0
                         ? CmdId::PromotePoolHood
                         : CmdId::PromoteMember;
    return fire(id, w_.promote_member(c.unit, c.wage) ? done() : refused());
}

// Assign a pool hood to a lieutenant's team (GangPage_AssignHoodToTeam
// 0x67ED30): unlink from the pool, attach to the leader — gate team
// members < 9.
CmdResult SimCommands::assign_team(const AssignTeamCmd& c) {
    note(c);
    const int r = w_.assign_to_team(c.unit, c.leader);   // rule
    if (r == core::World::kTeamFull)
        return fire(CmdId::AssignTeam, refused("team full (9)"));
    return fire(CmdId::AssignTeam, r == 0 ? done() : refused());
}

// Demote a lieutenant back to the pool (GangPage_DemoteLieutenant 0x67D340,
// local 0x67D3D0): the team disperses and the lieutenant rebuilds as a plain
// hood (the recode keeps the entity and flips the tag — the meetings-
// demotion pattern).
CmdResult SimCommands::demote_lieutenant(const DemoteCmd& c) {
    note(c);
    const int wage = w_.demote_lieutenant(c.unit);   // rule
    if (wage < 0) return fire(CmdId::DemoteLieutenant, refused());
    CmdResult r = done();
    r.amount = wage;
    return fire(CmdId::DemoteLieutenant, r);
}

// Demote a team member to the pool (GangPage_DemoteMemberToPool 0x67E330,
// local 0x67E3F0): detach the leader ref, back into the unassigned pool.
CmdResult SimCommands::demote_member(const DemoteCmd& c) {
    note(c);
    return fire(CmdId::DemoteMember,   // rule
                w_.demote_team_member(c.unit) ? done() : refused());
}

// The hire verbs' silent stale-row guard - a drop or a
// confirm can outlive the next Begin's release of the list (0x6D6860
// @0x6D6A28): no such listed man = no hire, no refusal voice.
bool SimCommands::hire_row_open(int row) const {
    if (row < 0) return false;
    const std::vector<std::size_t> listed = w_.human_listed();
    return std::find(listed.begin(), listed.end(), static_cast<std::size_t>(row)) !=
           listed.end();
}

// The personnel page's 155 + the spine drop: net cmd 26 (0x6813A0 -> 0x681460).
CmdResult SimCommands::hire_to_pool(const HireCmd& c) {
    note(c);
    if (!hire_row_open(c.row) ||
        !w_.hire_listed(static_cast<std::size_t>(c.row), core::World::ListedHire::Pool))
        return fire(CmdId::HireToPool, refused());
    CmdResult r = done();
    r.entity = static_cast<std::size_t>(c.row);
    return fire(CmdId::HireToPool, r);
}

CmdResult SimCommands::toggle_lieutenant_area(const LieutenantAreaCmd& c) {
    note(c);
    const int n = w_.toggle_lieutenant_area(c.lieutenant, c.bc0, c.br0, c.bc1, c.br1);
    CmdResult r = n > 0 ? done() : refused();
    r.amount = n;
    return fire(CmdId::LieutenantArea, r);
}

CmdResult SimCommands::hire_all_to_pool() {
    note();
    const int n = w_.hire_listed_all_to_pool();   // cmd 47 0x681980 (core)
    CmdResult r = n > 0 ? done() : refused();
    r.amount = n;
    return fire(CmdId::HireAllToPool, r);
}

// Tab drop / 157 (PersonnelPage_HireAsLieutenantConfirm 0x5EDC40 YES): net
// cmd 16 (0x680DC0 -> 0x680E40): the hood rebuilt as a 0x284 class-31 record,
// whose 0x460A20 quote is the "$50 extra" (base 100 for 50).
CmdResult SimCommands::hire_as_lieutenant(const HireCmd& c) {
    note(c);
    if (!hire_row_open(c.row) ||
        !w_.hire_listed(static_cast<std::size_t>(c.row),
                        core::World::ListedHire::Lieutenant))
        return fire(CmdId::HireAsLieutenant, refused());
    CmdResult r = done();
    r.entity = static_cast<std::size_t>(c.row);
    r.amount = w_.entities().all()[r.entity].wage;
    return fire(CmdId::HireAsLieutenant, r);
}

// Band drop / 159 (PersonnelPage_HireAsMemberConfirm 0x5EDE80): net cmd 15
// (0x6808C0 -> 0x680980) into the leader's team (0x48DE90); gate team
// members < 9 (the 159 ladder, +5254 = 2 on a full team).
CmdResult SimCommands::hire_as_member(const HireAsMemberCmd& c) {
    note(c);
    const auto& all = w_.entities().all();
    if (c.leader >= all.size()) return fire(CmdId::HireAsMember, refused());
    // (CLASS30-READERS group D): 0x6808C0 / 0x680980 take the gang page's
    // selected tab (page +0x158 + 0x214 * +0x13C), a man of the command's +0xFC list
    // (0x5FF5E0 @0x5FF644-@0x5FF66F), whose 0x284 team method 0x48DE90 takes the hire: never the
    // boss (class 30; was: any tag 28 / 31 man).
    if (!core::is_command_tab(w_, all[c.leader].gang, c.leader))
        return fire(CmdId::HireAsMember, refused());
    if (ui::team_size(all, c.leader) >= 9)
        return fire(CmdId::HireAsMember, refused("team full (9)"));
    if (!hire_row_open(c.row) ||
        !w_.hire_listed(static_cast<std::size_t>(c.row), core::World::ListedHire::Team,
                        c.leader))
        return fire(CmdId::HireAsMember, refused());
    CmdResult r = done();
    r.entity = static_cast<std::size_t>(c.row);
    return fire(CmdId::HireAsMember, r);
}

CmdResult SimCommands::dismiss(const DismissCmd& c) {
    note(c);
    w_.dismiss(c.unit);
    return fire(CmdId::Dismiss, done());
}

// The card KILL commit (the retail 'f' dialog verb).
CmdResult SimCommands::kill_member(const KillMemberCmd& c) {
    note(c);
    if (!w_.card_kill(c.unit)) return fire(CmdId::KillMember, refused());
    const std::uint32_t l1 = c.unit + 1;
    // RE-findings C1: retail's ordered execution (0x680730) is voice-only —
    // mark the flip so the death observer skips the gunshot+scream
    // one-shots.
    if (snd_) snd_->note_card_kill(l1);
    return fire(CmdId::KillMember, done());
}

// ---- lawyer / accountant / diplomacy -----------------------------------------------

CmdResult SimCommands::bribe_official(const BribeOfficialCmd& c) {
    note(c);
    const int q = w_.bribe_official_quote(c.gang, c.target);
    if (w_.bribe_official(c.gang, c.target, c.official_index1)) {
        CmdResult r = done();
        r.amount = q;
        return fire(CmdId::BribeOfficial, r);
    }
    return fire(CmdId::BribeOfficial,
                w_.gangs()[c.gang].cash < q
                    // 0x760880 case 0x29 -> -7.
                    ? refused("Cannot afford the bribe.", core::kRefusalNotEnoughMoney)
                    : refused("Nobody to take the money."));
}

CmdResult SimCommands::employ_police(const GangCmd& c) {
    note(c);
    const int q = w_.employ_police_quote(c.gang);
    if (w_.employ_police(c.gang)) {
        CmdResult r = done();
        r.amount = q;
        return fire(CmdId::EmployPolice, r);
    }
    return fire(CmdId::EmployPolice, refused("Cannot afford it."));
}

CmdResult SimCommands::go_straight(const GangCmd& c) {
    note(c);
    CmdResult r;
    r.ok = w_.politics_go_straight(c.gang);
    // The lawyer's 0x760880 case 0x27 reason (0x761B00 -7/-11).
    if (!r.ok) r.refusal = w_.lawyer_order_refusal(c.gang, core::OrderKind::GoStraight);
    return fire(CmdId::GoStraight, r);
}

CmdResult SimCommands::resume_crime(const GangCmd& c) {
    note(c);
    w_.politics_resume_crime(c.gang);
    return fire(CmdId::ResumeCrime, done());
}

CmdResult SimCommands::run_for_office(const GangCmd& c) {
    note(c);
    CmdResult r;
    r.ok = w_.politics_run_for_office(c.gang);
    // 0x760880 case 0x28 (-9 silent / -1 / -8 / -7).
    if (!r.ok) r.refusal = w_.lawyer_order_refusal(c.gang, core::OrderKind::RunForOffice);
    return fire(CmdId::RunForOffice, r);
}

CmdResult SimCommands::withdraw_campaign(const GangCmd& c) {
    note(c);
    w_.politics_withdraw_campaign(c.gang);
    return fire(CmdId::WithdrawCampaign, done());
}

CmdResult SimCommands::set_evade_tax(const SetEvadeTaxCmd& c) {
    note(c);
    w_.politics_set_evade_tax(c.gang, c.on);
    return fire(CmdId::SetEvadeTax, done());
}

CmdResult SimCommands::audit(const GangCmd& c) {
    note(c);
    CmdResult r;
    r.ok = w_.politics_audit(c.gang);
    return fire(CmdId::Audit, r);
}

// Pay the snitch (one per week).
CmdResult SimCommands::snitch_buy(const SnitchBuyCmd& c) {
    note(c);
    if (!w_.snitch_available(c.gang))
        return fire(CmdId::SnitchBuy,
                    refused("The snitch already sang this week."));
    const int named = w_.snitch_buy(c.gang, c.target);
    if (named >= 0) {
        CmdResult r = done();
        r.amount = named;
        return fire(CmdId::SnitchBuy, r);
    }
    return fire(CmdId::SnitchBuy, refused("Cannot afford the snitch."));
}

CmdResult SimCommands::set_prisoner_read_cursor(const SetPrisonerCursorCmd& c) {
    note(c);
    CmdResult r;
    r.ok = w_.step_prisoner_read_cursor(c.abduction, c.delta);
    return fire(CmdId::SetPrisonerCursor, r);
}

CmdResult SimCommands::set_prisoner_action(const SetPrisonerActionCmd& c) {
    note(c);
    CmdResult r;
    r.ok = w_.set_prisoner_action(c.abduction, c.action, c.gang);
    return fire(CmdId::SetPrisonerAction, r);
}

CmdResult SimCommands::set_stance(const SetStanceCmd& c) {
    note(c);
    w_.set_player_stance(c.gang, c.rival, c.stance);
    return fire(CmdId::SetStance, done());
}

// ---- the building panel --------------------------------------------------------------

// 'd' widget 100: Commence / Cease Trading (0x6B3DE0 case 'd' -> 0x407112(x, y, on) ->
// 0x686300's local arm).
CmdResult SimCommands::set_trading(const CellToggleCmd& c) {
    note(c);
    return fire(CmdId::SetTrading,   // rule
                w_.set_trading(c.fc, c.fr, c.on) ? done() : refused());
}

CmdResult SimCommands::book_shutdown(const CellGangCmd& c) {
    note(c);
    const WorldQueries q(w_, nullptr, nullptr);
    const int fc = static_cast<int>(c.fc), fr = static_cast<int>(c.fr);
    const core::Cell* cc = q.biz_cell(fc, fr);
    if (!cc) return fire(CmdId::BookShutdown, refused());
    const auto r = w_.book_shutdown(cc->fine_col, cc->fine_row, c.gang);
    if (r == core::World::DisposalRefusal::Ok)
        return fire(CmdId::BookShutdown, done());
    return fire(CmdId::BookShutdown,
                refused(q.biz_action_gates(fc, fr).shut_deny));
}

CmdResult SimCommands::book_sale(const CellGangCmd& c) {
    note(c);
    const WorldQueries q(w_, nullptr, nullptr);
    const int fc = static_cast<int>(c.fc), fr = static_cast<int>(c.fr);
    const core::Cell* cc = q.biz_cell(fc, fr);
    if (!cc) return fire(CmdId::BookSale, refused());
    const int v = w_.sale_value_at(cc->fine_col, cc->fine_row);
    const auto r = w_.book_sale(cc->fine_col, cc->fine_row, c.gang);
    if (r == core::World::DisposalRefusal::Ok) {
        CmdResult ok = done();
        ok.amount = v;
        return fire(CmdId::BookSale, ok);
    }
    return fire(CmdId::BookSale, refused(q.biz_action_gates(fc, fr).sell_deny));
}

CmdResult SimCommands::sack_manager(const CellGangCmd& c) {
    note(c);
    const WorldQueries q(w_, nullptr, nullptr);
    const int fc = static_cast<int>(c.fc), fr = static_cast<int>(c.fr);
    const core::Cell* cc = q.biz_cell(fc, fr);
    const std::size_t mi = q.biz_manager(fc, fr);
    if (cc && mi != SIZE_MAX &&
        w_.sack_manager(cc->fine_col, cc->fine_row, c.gang)) {
        CmdResult r = done();
        r.entity = mi;
        return fire(CmdId::SackManager, r);
    }
    return fire(CmdId::SackManager, refused("No one of yours to sack here."));
}

// ---- resources ---------------------------------------------------------------------------

// Each emitter carries {person, kind/row, price}
// to its applier (World::res_apply).
CmdResult SimCommands::give_weapon(const ResourceCmd& c) {
    note(c);
    return fire(CmdId::GiveWeapon,
                w_.res_apply(27, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::take_weapon(const ResourceCmd& c) {
    note(c);
    return fire(CmdId::TakeWeapon,
                w_.res_apply(28, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::buy_weapon(const ResourceCmd& c) {
    note(c);
    if (w_.res_apply(29, c.person + 1, c.item, c.price))
        return fire(CmdId::BuyWeapon, done());
    return fire(CmdId::BuyWeapon,
                refused("Not enough money.", core::kRefusalNotEnoughMoney));
}
CmdResult SimCommands::sell_weapon(const ResourceCmd& c) {
    note(c);
    return fire(CmdId::SellWeapon,
                w_.res_apply(30, c.person + 1, c.item, c.price) ? done()
                                                                : refused());
}
CmdResult SimCommands::give_vehicle(const ResourceCmd& c) {
    note(c);
    return fire(CmdId::GiveVehicle,
                w_.res_apply(31, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::take_vehicle(const ResourceCmd& c) {
    note(c);
    return fire(CmdId::TakeVehicle,
                w_.res_apply(32, c.person + 1, c.item, 0) ? done() : refused());
}
CmdResult SimCommands::buy_vehicle(const ResourceCmd& c) {
    note(c);
    if (w_.res_apply(33, c.person + 1, c.item, c.price))
        return fire(CmdId::BuyVehicle, done());
    return fire(CmdId::BuyVehicle,
                refused("Not enough money.", core::kRefusalNotEnoughMoney));
}
CmdResult SimCommands::sell_vehicle(const ResourceCmd& c) {
    note(c);
    return fire(CmdId::SellVehicle,
                w_.res_apply(34, c.person + 1, c.item, c.price) ? done()
                                                                : refused());
}

// ---- the clock / the week ------------------------------------------------------------------

CmdResult SimCommands::set_speed(const SetSpeedCmd& c) {
    note(c);
    w_.scheduler().set_speed_level(c.level);
    return fire(CmdId::SetSpeed, done());
}

CmdResult SimCommands::set_paused(const SetPausedCmd& c) {
    note(c);
    w_.scheduler().set_paused(c.paused);
    return fire(c.paused ? CmdId::Pause : CmdId::Unpause, done());
}

CmdResult SimCommands::begin_working_week() {
    note();
    w_.begin_working_week();
    return fire(CmdId::BeginWeek, done());
}

CmdResult SimCommands::enter_planning() {
    note();
    w_.enter_planning();
    return fire(CmdId::EnterPlanning, done());
}

// ---- session knobs + presentation toggles -------------------------------------------------

// R8: the Change Details gang colour reaches the session (GangDef::
// colour_index) — the human gang's slot.
CmdResult SimCommands::set_gang_colour(const SetGangColourCmd& c) {
    note(c);
    w_.set_human_gang_colour(c.colour);   // rule
    return fire(CmdId::SetGangColour, done());
}

// The reader's second toggle row: the generation mutes write the sim-side
// build gates (inbox+146..151).
CmdResult SimCommands::toggle_gen_mute(const ToggleGenMuteCmd& c) {
    note(c);
    return fire(CmdId::ToggleGenMute,   // rule
                w_.toggle_gen_mute(c.slot) ? done() : refused());
}

CmdResult SimCommands::set_economy_strength(const SetValueCmd& c) {
    note(c);
    w_.set_economy_strength(c.value);
    return fire(CmdId::SetEconomyStrength, done());
}

CmdResult SimCommands::set_opponents_ai(const SetValueCmd& c) {
    note(c);
    w_.set_opponents_ai(c.value);
    return fire(CmdId::SetOpponentsAi, done());
}

CmdResult SimCommands::set_human_gang_name(const SetHumanGangNameCmd& c) {
    note(c);
    w_.set_human_gang_name(c.name);
    return fire(CmdId::SetHumanGangName, done());
}

CmdResult SimCommands::set_team_name(const SetTeamNameCmd& c) {
    note(c);
    return fire(CmdId::SetTeamName, w_.set_team_name(c.unit, c.name) ? done() : refused());
}

CmdResult SimCommands::set_career_stamp(const SetCareerStampCmd& c) {
    note(c);
    w_.set_career_stamp(c.stamp);
    return fire(CmdId::SetCareerStamp, done());
}

CmdResult SimCommands::set_planning_enabled(const SetPlanningEnabledCmd& c) {
    note(c);
    w_.set_planning_enabled(c.on);
    return fire(CmdId::SetPlanningEnabled, done());
}

// "I LOVE HANSON" (0x62D850 cheat table): the treasury set outright.
CmdResult SimCommands::cheat_cash(const CheatCashCmd& c) {
    note(c);
    w_.debug_set_gang_cash(c.gang, c.cash);
    return fire(CmdId::CheatCash, done());
}

// ---- QA-only verbs (moved verbatim from the --qa-script executor) ----------------

CmdResult SimCommands::qa_issue_order_now(const IssueOrderCmd& c) {
    note(c);
    w_.orders().clear(c.unit);
    w_.orders().assign(c.unit, c.order);
    return fire(CmdId::QaIssueOrderNow, done());
}

CmdResult SimCommands::qa_stock_armory(const BuyArmoryCmd& c) {
    note(c);
    return fire(CmdId::QaStockArmory,
                w_.buy_armory(c.gang, c.slot) ? done() : refused());
}

CmdResult SimCommands::qa_plant_works(const CellCmd& c) {
    note(c);
    core::Cell* wcell =
        w_.grid() ? const_cast<core::CityGrid*>(w_.grid())
                        ->at_mutable(c.fc, c.fr)
                  : nullptr;
    if (wcell && (wcell->master_col != 0xFFFF ||
                  wcell->master_row != 0xFFFF))
        wcell = const_cast<core::CityGrid*>(w_.grid())
                    ->at_mutable(wcell->master_col, wcell->master_row);
    if (!wcell) return fire(CmdId::QaPlantWorks, refused());
    wcell->works_state = 4;
    wcell->works_weeks = 3;
    // W19-6: mirror the real state-4 build path — the ground-only
    // under-works mask drives the 537 slab cap.
    core::set_under_works_mask(*wcell, /*rebuild=*/false);
    return fire(CmdId::QaPlantWorks, done());
}

}  // namespace goc::game
