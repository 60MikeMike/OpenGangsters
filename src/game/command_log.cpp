// The command log + replay (see command_log.h).
#include "game/command_log.h"

#include <cstring>
#include <type_traits>

#include "core/sim/save_state.h"

namespace goc::game {

namespace {

template <class T>
const T* as(const CommandRecord& r) {
    return std::get_if<T>(&r.payload);
}

CmdResult bad_payload() {
    CmdResult r;
    r.reason = "bad payload";
    return r;
}

// ---- the byte archive ---------------------------------------------------------
struct Out {
    std::vector<std::uint8_t>& b;
    template <class T>
    void scalar(T v) {
        static_assert(std::is_trivially_copyable_v<T>);
        std::uint8_t raw[sizeof(T)];
        std::memcpy(raw, &v, sizeof(T));   // x64: little-endian
        b.insert(b.end(), raw, raw + sizeof(T));
    }
    void bytes(const std::vector<std::uint8_t>& v) {
        scalar<std::uint32_t>(static_cast<std::uint32_t>(v.size()));
        b.insert(b.end(), v.begin(), v.end());
    }
    void str(const std::string& s) {
        scalar<std::uint32_t>(static_cast<std::uint32_t>(s.size()));
        b.insert(b.end(), s.begin(), s.end());
    }
};

struct In {
    std::span<const std::uint8_t> b;
    std::size_t at = 0;
    bool ok = true;
    template <class T>
    void scalar(T& v) {
        if (!ok || b.size() - at < sizeof(T)) {
            ok = false;
            return;
        }
        std::memcpy(&v, b.data() + at, sizeof(T));
        at += sizeof(T);
    }
    void bytes(std::vector<std::uint8_t>& v) {
        std::uint32_t n = 0;
        scalar(n);
        if (!ok || b.size() - at < n) {
            ok = false;
            return;
        }
        v.assign(b.begin() + static_cast<std::ptrdiff_t>(at),
                 b.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
    }
    void str(std::string& s) {
        std::vector<std::uint8_t> v;
        bytes(v);
        s.assign(v.begin(), v.end());
    }
};

// One field walker per payload: the same list reads and writes.
template <class A, class T>
void f(A& a, T& v) {
    a.scalar(v);
}
template <class A, class E>
void fe(A& a, E& v) {   // an enum field (its underlying integer)
    using U = std::underlying_type_t<E>;
    U u = static_cast<U>(v);
    a.scalar(u);
    v = static_cast<E>(u);
}
template <class A>
void fb(A& a, bool& v) {
    std::uint8_t u = v ? 1 : 0;
    a.scalar(u);
    v = u != 0;
}

template <class A>
void io(A& a, core::Order& o) {
    fe(a, o.kind);
    f(a, o.flags);
    f(a, o.dest_col);
    f(a, o.dest_row);
    f(a, o.dest_sub_x);
    f(a, o.dest_sub_y);
    f(a, o.target_id);
    f(a, o.target_index1);
    f(a, o.money);
    f(a, o.crew);
    f(a, o.patrol_radius);
    f(a, o.area.w);
    f(a, o.area.h);
    a.bytes(o.area.bits);
    f(a, o.setup_mode);
    f(a, o.bkind);
}

template <class A> void io(A&, std::monostate&) {}
template <class A> void io(A& a, IssueOrderCmd& c) { f(a, c.gang); f(a, c.unit); io(a, c.order); }
template <class A> void io(A& a, ArmedOrderCmd& c) { f(a, c.gang); f(a, c.unit); io(a, c.order); }
template <class A> void io(A& a, StopUnitCmd& c) { f(a, c.gang); f(a, c.unit); }
template <class A> void io(A& a, PlanRemoveCmd& c) { f(a, c.gang); f(a, c.entry); }
template <class A> void io(A& a, SetPayCmd& c) { f(a, c.unit); f(a, c.wage); }
template <class A> void io(A& a, SetManagerWageCmd& c) { f(a, c.unit); f(a, c.wage); }
template <class A> void io(A& a, PromoteCmd& c) { f(a, c.unit); f(a, c.wage); }
template <class A> void io(A& a, AssignTeamCmd& c) { f(a, c.unit); f(a, c.leader); }
template <class A> void io(A& a, DemoteCmd& c) { f(a, c.unit); }
template <class A> void io(A& a, HireCmd& c) { f(a, c.row); }
template <class A> void io(A& a, LieutenantAreaCmd& c) {
    f(a, c.lieutenant);
    f(a, c.bc0);
    f(a, c.br0);
    f(a, c.bc1);
    f(a, c.br1);
}
template <class A> void io(A& a, HireAsMemberCmd& c) { f(a, c.row); f(a, c.leader); }
template <class A> void io(A& a, DismissCmd& c) { f(a, c.unit); }
template <class A> void io(A& a, KillMemberCmd& c) { f(a, c.unit); }
template <class A> void io(A& a, GangCmd& c) { f(a, c.gang); }
template <class A> void io(A& a, BribeOfficialCmd& c) { f(a, c.gang); fe(a, c.target); f(a, c.official_index1); }
template <class A> void io(A& a, SetEvadeTaxCmd& c) { f(a, c.gang); fb(a, c.on); }
template <class A> void io(A& a, SnitchBuyCmd& c) { f(a, c.gang); f(a, c.target); }
template <class A> void io(A& a, SetPrisonerCursorCmd& c) { f(a, c.abduction); f(a, c.delta); }
template <class A> void io(A& a, SetPrisonerActionCmd& c) { f(a, c.abduction); f(a, c.action); f(a, c.gang); }
template <class A> void io(A& a, SetStanceCmd& c) { f(a, c.gang); f(a, c.rival); f(a, c.stance); }
template <class A> void io(A& a, CellCmd& c) { f(a, c.fc); f(a, c.fr); }
template <class A> void io(A& a, CellToggleCmd& c) { f(a, c.fc); f(a, c.fr); fb(a, c.on); }
template <class A> void io(A& a, CellGangCmd& c) { f(a, c.fc); f(a, c.fr); f(a, c.gang); }
template <class A> void io(A& a, BuyArmoryCmd& c) { f(a, c.gang); f(a, c.slot); }
template <class A> void io(A& a, ResourceCmd& c) { f(a, c.person); f(a, c.item); f(a, c.price); }
template <class A> void io(A& a, SetSpeedCmd& c) { f(a, c.level); }
template <class A> void io(A& a, SetPausedCmd& c) { fb(a, c.paused); }
template <class A> void io(A& a, SetGangColourCmd& c) { f(a, c.colour); }
template <class A> void io(A& a, ToggleGenMuteCmd& c) { f(a, c.slot); }
template <class A> void io(A& a, SetValueCmd& c) { f(a, c.value); }
template <class A> void io(A& a, SetHumanGangNameCmd& c) { a.str(c.name); }
template <class A> void io(A& a, SetTeamNameCmd& c) { f(a, c.unit); a.str(c.name); }
template <class A> void io(A& a, SetCareerStampCmd& c) { f(a, c.stamp); }
template <class A> void io(A& a, SetPlanningEnabledCmd& c) { fb(a, c.on); }
template <class A> void io(A& a, CheatCashCmd& c) { f(a, c.gang); f(a, c.cash); }

// Default-construct alternative `i` of the variant (the reader's switch).
template <std::size_t I = 0>
bool emplace_index(CmdPayload& p, std::size_t i) {
    if constexpr (I < std::variant_size_v<CmdPayload>) {
        if (i == I) {
            p.template emplace<I>();
            return true;
        }
        return emplace_index<I + 1>(p, i);
    } else {
        return false;
    }
}

constexpr std::uint32_t kMagic = 0x4C434F47u;   // "GOCL"
constexpr std::uint32_t kVersion = 1;

}  // namespace

std::uint64_t replay_state_hash(const core::World& w) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& [name, sh] : core::debug_save_section_hashes(w)) {
        if (name == "hdr_meta") continue;
        h ^= sh;
        h *= 1099511628211ull;
    }
    return h;
}

CmdResult apply_record(SimCommands& sc, const CommandRecord& r) {
#define GOC_APPLY(T, call)                       \
    do {                                         \
        const T* c = as<T>(r);                   \
        return c ? sc.call(*c) : bad_payload();  \
    } while (0)
#define GOC_APPLY0(call)                                         \
    do {                                                         \
        return as<std::monostate>(r) ? sc.call() : bad_payload(); \
    } while (0)
    switch (r.id) {
        case CmdId::IssueOrder: GOC_APPLY(IssueOrderCmd, issue_order);
        case CmdId::ArmedMove:
        case CmdId::ArmedKill:
        case CmdId::ArmedAssault:
        case CmdId::ArmedTail: GOC_APPLY(ArmedOrderCmd, issue_armed_order);
        case CmdId::StopUnit: GOC_APPLY(StopUnitCmd, stop_unit);
        case CmdId::WatchCancelOrder: GOC_APPLY(StopUnitCmd, watch_cancel_order);
        case CmdId::WatchWaitContinue: GOC_APPLY(StopUnitCmd, watch_wait_continue);
        case CmdId::WatchLeaveVehicle: GOC_APPLY(StopUnitCmd, watch_leave_vehicle);
        case CmdId::WatchScatterMark: GOC_APPLY(StopUnitCmd, watch_scatter_mark);
        case CmdId::WatchScatterClear: GOC_APPLY(StopUnitCmd, watch_scatter_clear);
        case CmdId::PlanRemove: GOC_APPLY(PlanRemoveCmd, plan_remove);
        case CmdId::PayGangster:
        case CmdId::PayHood: GOC_APPLY(SetPayCmd, set_pay);
        case CmdId::SetManagerWage: GOC_APPLY(SetManagerWageCmd, set_manager_wage);
        case CmdId::PromoteMember:
        case CmdId::PromotePoolHood: GOC_APPLY(PromoteCmd, promote);
        case CmdId::AssignTeam: GOC_APPLY(AssignTeamCmd, assign_team);
        case CmdId::DemoteLieutenant: GOC_APPLY(DemoteCmd, demote_lieutenant);
        case CmdId::DemoteMember: GOC_APPLY(DemoteCmd, demote_member);
        case CmdId::HireToPool: GOC_APPLY(HireCmd, hire_to_pool);
        case CmdId::HireAllToPool: GOC_APPLY0(hire_all_to_pool);
        case CmdId::LieutenantArea: GOC_APPLY(LieutenantAreaCmd, toggle_lieutenant_area);
        case CmdId::HireAsLieutenant: GOC_APPLY(HireCmd, hire_as_lieutenant);
        case CmdId::HireAsMember: GOC_APPLY(HireAsMemberCmd, hire_as_member);
        case CmdId::Dismiss: GOC_APPLY(DismissCmd, dismiss);
        case CmdId::KillMember: GOC_APPLY(KillMemberCmd, kill_member);
        case CmdId::BribeOfficial: GOC_APPLY(BribeOfficialCmd, bribe_official);
        case CmdId::EmployPolice: GOC_APPLY(GangCmd, employ_police);
        case CmdId::GoStraight: GOC_APPLY(GangCmd, go_straight);
        case CmdId::ResumeCrime: GOC_APPLY(GangCmd, resume_crime);
        case CmdId::RunForOffice: GOC_APPLY(GangCmd, run_for_office);
        case CmdId::WithdrawCampaign: GOC_APPLY(GangCmd, withdraw_campaign);
        case CmdId::SetEvadeTax: GOC_APPLY(SetEvadeTaxCmd, set_evade_tax);
        case CmdId::Audit: GOC_APPLY(GangCmd, audit);
        case CmdId::SnitchBuy: GOC_APPLY(SnitchBuyCmd, snitch_buy);
        case CmdId::SetPrisonerAction: GOC_APPLY(SetPrisonerActionCmd, set_prisoner_action);
        case CmdId::SetPrisonerCursor: GOC_APPLY(SetPrisonerCursorCmd, set_prisoner_read_cursor);
        case CmdId::SetStance: GOC_APPLY(SetStanceCmd, set_stance);
        case CmdId::SetTrading: {
            // A log written before CellToggleCmd carried id 36 (the old
            // DropProtection) with a CellCmd: replay it as the off arm.
            if (const CellCmd* old = as<CellCmd>(r)) return sc.set_trading({old->fc, old->fr, false});
            GOC_APPLY(CellToggleCmd, set_trading);
        }
        case CmdId::BookShutdown: GOC_APPLY(CellGangCmd, book_shutdown);
        case CmdId::BookSale: GOC_APPLY(CellGangCmd, book_sale);
        case CmdId::SackManager: GOC_APPLY(CellGangCmd, sack_manager);
        case CmdId::GiveWeapon: GOC_APPLY(ResourceCmd, give_weapon);
        case CmdId::TakeWeapon: GOC_APPLY(ResourceCmd, take_weapon);
        case CmdId::BuyWeapon: GOC_APPLY(ResourceCmd, buy_weapon);
        case CmdId::SellWeapon: GOC_APPLY(ResourceCmd, sell_weapon);
        case CmdId::GiveVehicle: GOC_APPLY(ResourceCmd, give_vehicle);
        case CmdId::TakeVehicle: GOC_APPLY(ResourceCmd, take_vehicle);
        case CmdId::BuyVehicle: GOC_APPLY(ResourceCmd, buy_vehicle);
        case CmdId::SellVehicle: GOC_APPLY(ResourceCmd, sell_vehicle);
        case CmdId::SetSpeed: GOC_APPLY(SetSpeedCmd, set_speed);
        case CmdId::Pause:
        case CmdId::Unpause: GOC_APPLY(SetPausedCmd, set_paused);
        case CmdId::BeginWeek: GOC_APPLY0(begin_working_week);
        case CmdId::EnterPlanning: GOC_APPLY0(enter_planning);
        case CmdId::SetGangColour: GOC_APPLY(SetGangColourCmd, set_gang_colour);
        case CmdId::ToggleGenMute: GOC_APPLY(ToggleGenMuteCmd, toggle_gen_mute);
        case CmdId::SetEconomyStrength: GOC_APPLY(SetValueCmd, set_economy_strength);
        case CmdId::SetOpponentsAi: GOC_APPLY(SetValueCmd, set_opponents_ai);
        case CmdId::SetHumanGangName: GOC_APPLY(SetHumanGangNameCmd, set_human_gang_name);
        case CmdId::SetTeamName: GOC_APPLY(SetTeamNameCmd, set_team_name);
        case CmdId::SetCareerStamp: GOC_APPLY(SetCareerStampCmd, set_career_stamp);
        case CmdId::SetPlanningEnabled: GOC_APPLY(SetPlanningEnabledCmd, set_planning_enabled);
        case CmdId::CheatCash: GOC_APPLY(CheatCashCmd, cheat_cash);
        case CmdId::QaIssueOrderNow: GOC_APPLY(IssueOrderCmd, qa_issue_order_now);
        case CmdId::QaStockArmory: GOC_APPLY(BuyArmoryCmd, qa_stock_armory);
        case CmdId::QaPlantWorks: GOC_APPLY(CellCmd, qa_plant_works);
    }
#undef GOC_APPLY
#undef GOC_APPLY0
    return bad_payload();
}

ReplayResult replay(core::World& world, SimCommands& sc,
                    const CommandLog& log, std::uint64_t end_tick) {
    ReplayResult out;
    if (log.start_hash != 0 && replay_state_hash(world) != log.start_hash) {
        out.error = "start state differs from the recording's";
        return out;
    }
    // One tick per pump; a run of empty pumps means the world is parked
    // (paused / the planning halt) short of the target — only a command
    // could release it, so the start diverged. (One empty pump can be FP
    // dust in the accumulator.)
    const auto run_to = [&](std::uint64_t tick) -> bool {
        int idle = 0;
        while (world.sim_ticks() < tick) {
            if (world.advance(world.scheduler().tick_seconds()) == 0) {
                if (++idle > 4) return false;
            } else {
                idle = 0;
            }
        }
        return true;
    };
    for (const CommandRecord& r : log.records()) {
        if (!run_to(r.tick)) {
            out.error = "parked short of tick " + std::to_string(r.tick);
            return out;
        }
        if (world.sim_ticks() != r.tick) {
            out.error = "passed tick " + std::to_string(r.tick);
            return out;
        }
        apply_record(sc, r);
        ++out.applied;
    }
    if (end_tick > world.sim_ticks() && !run_to(end_tick)) {
        out.error = "parked short of the end tick";
        return out;
    }
    out.ok = true;
    return out;
}

std::vector<std::uint8_t> serialize(const CommandLog& log) {
    std::vector<std::uint8_t> buf;
    Out o{buf};
    o.scalar(kMagic);
    o.scalar(kVersion);
    o.scalar(log.start_hash);
    o.scalar(static_cast<std::uint64_t>(log.records().size()));
    for (const CommandRecord& r : log.records()) {
        o.scalar(r.tick);
        o.scalar(static_cast<std::uint16_t>(r.id));
        o.scalar(static_cast<std::uint8_t>(r.payload.index()));
        CmdPayload copy = r.payload;
        std::visit([&](auto& p) { io(o, p); }, copy);
    }
    return buf;
}

bool deserialize(std::span<const std::uint8_t> bytes, CommandLog& out) {
    In in{bytes};
    std::uint32_t magic = 0, version = 0;
    std::uint64_t hash = 0, n = 0;
    in.scalar(magic);
    in.scalar(version);
    in.scalar(hash);
    in.scalar(n);
    if (!in.ok || magic != kMagic || version != kVersion) return false;
    CommandLog log;
    log.start_hash = hash;
    for (std::uint64_t i = 0; i < n; ++i) {
        CommandRecord r;
        std::uint16_t id = 0;
        std::uint8_t idx = 0;
        in.scalar(r.tick);
        in.scalar(id);
        in.scalar(idx);
        if (!in.ok || !emplace_index(r.payload, idx)) return false;
        r.id = static_cast<CmdId>(id);
        std::visit([&](auto& p) { io(in, p); }, r.payload);
        if (!in.ok) return false;
        log.records().push_back(std::move(r));
    }
    if (in.at != bytes.size()) return false;
    out = std::move(log);
    return true;
}

}  // namespace goc::game
