// pins: the SimCommands facade (game/sim_commands.h) — the
// only non-const World handle the UI layer uses. Each command is pinned
// against the app's former inline logic on the stock Scene1 world: the
// world writes, the refusal texts the UI shows, the retail command ids, and
// the one post-command hook.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/sim_commands.h"
#include "game/sound_events.h"
#include "game/ui/drag_payload.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;
using goc::game::CmdChannel;
using goc::game::CmdId;
using goc::game::CmdResult;
using goc::game::SimCommands;

namespace {

std::optional<goc::core::World> sc_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// Records every hook call (id + ok).
struct HookLog {
    std::vector<CmdId> ids;
    std::vector<bool> oks;
    void attach(SimCommands& sc) {
        sc.set_post_hook([this](CmdId id, const CmdResult& r) {
            ids.push_back(id);
            oks.push_back(r.ok);
        });
    }
};

// The first live human-gang Person with `tag` (SIZE_MAX none).
std::size_t first_member(const goc::core::World& w, int gang, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == gang && all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

}  // namespace

// ---- the id catalogue ----------------------------------------------------------
GOC_TEST(sim_commands_retail_ids) {
    using goc::game::cmd_channel;
    using goc::game::retail_number;
    // HUD channel: the sub_4052E0(n, ...) emitter numbers.
    EXPECT(cmd_channel(CmdId::KillMember) == CmdChannel::Hud);
    EXPECT_EQ(retail_number(CmdId::KillMember), 14);
    EXPECT_EQ(retail_number(CmdId::IssueOrder), 21);
    EXPECT_EQ(retail_number(CmdId::BuyWeapon), 29);
    EXPECT_EQ(retail_number(CmdId::BuyVehicle), 33);
    EXPECT_EQ(retail_number(CmdId::SetStance), 45);
    EXPECT_EQ(retail_number(CmdId::HireAllToPool), 47);   // Widget 233
    EXPECT(cmd_channel(CmdId::HireAllToPool) == CmdChannel::Hud);
    EXPECT_EQ(retail_number(CmdId::Dismiss), 13);
    EXPECT_EQ(retail_number(CmdId::PromotePoolHood), 9);
    EXPECT_EQ(retail_number(CmdId::SetTrading), 36);
    // Entity sub-commands: speed 17, the armed unit orders 10-13, stop 18.
    EXPECT(cmd_channel(CmdId::SetSpeed) == CmdChannel::Entity);
    EXPECT_EQ(retail_number(CmdId::SetSpeed), 17);
    EXPECT_EQ(retail_number(CmdId::ArmedKill), 11);
    EXPECT_EQ(retail_number(CmdId::ArmedMove), 10);
    EXPECT_EQ(retail_number(CmdId::StopUnit), 18);
    // Session messages: pause 13 / unpause 15.
    EXPECT(cmd_channel(CmdId::Pause) == CmdChannel::Session);
    EXPECT_EQ(retail_number(CmdId::Pause), 13);
    EXPECT_EQ(retail_number(CmdId::Unpause), 15);
    // Recode-only verbs carry no retail number.
    EXPECT(cmd_channel(CmdId::PlanRemove) == CmdChannel::Recode);
    EXPECT_EQ(retail_number(CmdId::PlanRemove), 0);
    EXPECT_EQ(retail_number(CmdId::CheatCash), 0);
    // Every id is distinct.
    const CmdId all[] = {
        CmdId::DemoteLieutenant, CmdId::PromoteMember, CmdId::DemoteMember,
        CmdId::AssignTeam, CmdId::PromotePoolHood, CmdId::PayGangster,
        CmdId::PayHood, CmdId::Dismiss, CmdId::KillMember,
        CmdId::HireAsMember, CmdId::HireAsLieutenant, CmdId::IssueOrder,
        CmdId::HireToPool, CmdId::BuyWeapon, CmdId::BuyVehicle,
        CmdId::SetManagerWage, CmdId::SetTrading, CmdId::BookShutdown,
        CmdId::BookSale, CmdId::SackManager, CmdId::SetStance,
        CmdId::HireAllToPool, CmdId::ArmedMove, CmdId::ArmedKill, CmdId::ArmedAssault,
        CmdId::ArmedTail, CmdId::SetSpeed, CmdId::StopUnit,
        CmdId::BeginWeek, CmdId::Pause, CmdId::Unpause, CmdId::PlanRemove,
        CmdId::BribeOfficial,
        CmdId::EmployPolice, CmdId::GoStraight,
        CmdId::ResumeCrime, CmdId::RunForOffice, CmdId::WithdrawCampaign,
        CmdId::SetEvadeTax, CmdId::Audit, CmdId::SnitchBuy,
        CmdId::SetPrisonerAction, CmdId::SetPrisonerCursor, CmdId::SetGangColour,
        CmdId::ToggleGenMute, CmdId::SetEconomyStrength,
        CmdId::SetOpponentsAi, CmdId::SetHumanGangName,
        CmdId::SetCareerStamp, CmdId::SetPlanningEnabled,
        CmdId::EnterPlanning, CmdId::CheatCash};
    std::set<std::uint16_t> seen;
    for (CmdId id : all) seen.insert(static_cast<std::uint16_t>(id));
    EXPECT_EQ(seen.size(), std::size(all));
}

// ---- orders: ONE planning-vs-live routing, one hook per command --------------
GOC_TEST(sim_commands_order_routing) {
    auto w = sc_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    SimCommands sc(*w);
    HookLog log;
    log.attach(sc);
    const int h = goc::game::human_gang_idx(*w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const std::size_t u = first_member(*w, h, 29);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = w->entities().all()[u].fine_col;
    o.dest_row = w->entities().all()[u].fine_row;
    const auto gang = static_cast<std::uint32_t>(h);
    const auto unit = static_cast<std::uint32_t>(u);
    // Live: the unit's queue is replaced (orders().clear + assign).
    EXPECT(!w->planning());
    EXPECT(sc.issue_order({gang, unit, o}).ok);
    const goc::core::OrderQueue* q = w->orders().queue(u);
    EXPECT(q != nullptr);
    EXPECT(w->week_plan(static_cast<std::size_t>(h)).entries.empty());
    EXPECT_EQ(log.ids.size(), static_cast<std::size_t>(1));
    EXPECT(log.ids[0] == CmdId::IssueOrder);
    // The armed twin takes the row's entity sub-command id (move-to = 10).
    EXPECT(sc.issue_armed_order({gang, unit, o}).ok);
    EXPECT(log.ids.back() == CmdId::ArmedMove);
    goc::core::Order k = o;
    k.kind = goc::core::OrderKind::KillPerson;
    sc.issue_armed_order({gang, unit, k});
    EXPECT(log.ids.back() == CmdId::ArmedKill);
    // Planning: the same command books into the week plan instead.
    w->set_planning_enabled(true);
    w->enter_planning();
    EXPECT(w->planning());
    const std::size_t before = w->week_plan(static_cast<std::size_t>(h)).entries.size();
    EXPECT(sc.issue_order({gang, unit, o}).ok);
    const auto& es = w->week_plan(static_cast<std::size_t>(h)).entries;
    EXPECT_EQ(es.size(), before + 1);
    EXPECT_EQ(es.back().unit_index1, unit + 1);
    // The armed twin books too (.1b: the building panel shares the
    // same routing — every issue path books during the halt).
    EXPECT(sc.issue_armed_order({gang, unit, o}).ok);
    EXPECT_EQ(w->week_plan(static_cast<std::size_t>(h)).entries.size(),
              before + 2);
    // STOP clears the unit's plan rows during the halt.
    EXPECT(sc.stop_unit({gang, unit}).ok);
    EXPECT(log.ids.back() == CmdId::StopUnit);
    for (const auto& e : w->week_plan(static_cast<std::size_t>(h)).entries)
        EXPECT(e.unit_index1 != unit + 1);
    // Every command fired the hook exactly once.
    EXPECT_EQ(log.ids.size(), static_cast<std::size_t>(6));
}

// ---- the roster surgery ------------------------------------------
GOC_TEST(sim_commands_roster_surgery) {
    auto w = sc_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    SimCommands sc(*w);
    HookLog log;
    log.attach(sc);
    const int h = goc::game::human_gang_idx(*w);
    if (h < 0) return;
    const std::size_t hood = first_member(*w, h, 29);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    const auto u = static_cast<std::uint32_t>(hood);
    auto ent = [&]() -> const goc::core::Entity& {
        return w->entities().all()[hood];
    };
    // A pool hood promotes under cmd 9: retag 29 -> 28, wage = the quote.
    const bool pool = ent().crew_leader_index1 == 0;
    // (main's approval): 0x67DC90 L37-L48 stores wage := 0x460870(31), demand :=
    // wage, not the confirm's figure.
    const int q31 = goc::core::wage_quote_for_class(ent(), 31);
    EXPECT(sc.promote({u, 77}).ok);
    EXPECT(log.ids.back() ==
           (pool ? CmdId::PromotePoolHood : CmdId::PromoteMember));
    EXPECT_EQ(static_cast<int>(ent().raw_tag), 28);
    EXPECT_EQ(static_cast<int>(ent().wage), q31);   // 0x460870(31)
    // A second promote refuses (only plain hoods promote) and changes nothing.
    EXPECT(!sc.promote({u, 99}).ok);
    EXPECT_EQ(static_cast<int>(ent().wage), q31);   // 0x460870(31)
    // Give the new lieutenant a team member, then demote him: the team
    // disperses and the $50 lieutenant premium is shed.
    const std::size_t other = [&] {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (i != hood && all[i].kind == goc::core::EntityKind::Person &&
                all[i].alive && all[i].gang == h && all[i].raw_tag == 29)
                return i;
        return SIZE_MAX;
    }();
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    const auto o32 = static_cast<std::uint32_t>(other);
    EXPECT(sc.assign_team({o32, u}).ok);
    EXPECT(log.ids.back() == CmdId::AssignTeam);
    EXPECT_EQ(w->entities().all()[other].crew_leader_index1, u + 1);
    // No self-crews; a non-leader cannot take a team.
    EXPECT(!sc.assign_team({u, u}).ok);
    EXPECT(!sc.assign_team({u, o32}).ok);
    // The team-cap refusal names its cause (the [drag] log line).
    if (auto w2 = sc_scene1()) {
        SimCommands sc2(*w2);
        EXPECT(sc2.promote({u, 77}).ok);
        auto& all2 = w2->entities_mutable().all_mutable();
        int filled = 0;
        for (std::size_t i = 0; i < all2.size() && filled < 9; ++i)
            if (i != hood && i != other &&
                all2[i].kind == goc::core::EntityKind::Person &&
                all2[i].alive) {
                all2[i].crew_leader_index1 = u + 1;
                ++filled;
            }
        EXPECT(goc::game::ui::team_size(all2, hood) >= 9);
        const CmdResult full = sc2.assign_team({o32, u});
        EXPECT(!full.ok);
        EXPECT_EQ(full.reason, std::string("team full (9)"));
    }
    EXPECT(sc.demote_lieutenant({u}).ok);
    EXPECT(log.ids.back() == CmdId::DemoteLieutenant);
    EXPECT_EQ(static_cast<int>(ent().raw_tag), 29);
    // The promoted wage is 0x460870(31) (0x67DC90 L37-L48). (main's approval):
    // the demotion keeps it (0x67D3D0 -> 0x6F8C60 -> 0x4614C0 L30-L40 copies +0x7E / +0x9A).
    EXPECT_EQ(static_cast<int>(ent().wage), q31);
    EXPECT_EQ(w->entities().all()[other].crew_leader_index1,
              static_cast<std::uint32_t>(0));
    // Demote-member: a team row back to the pool.
    // W5 (main's approval): the leader is a page tab, not the boss (0x5FF5E0
    // @0x5FF644-@0x5FF66F).
    EXPECT(sc.assign_team({o32, static_cast<std::uint32_t>(
                                    goc::core::command_tabs(*w, h).front())})
               .ok);
    EXPECT(w->entities().all()[other].crew_leader_index1 != 0);
    EXPECT(sc.demote_member({o32}).ok);
    EXPECT(log.ids.back() == CmdId::DemoteMember);
    EXPECT_EQ(w->entities().all()[other].crew_leader_index1,
              static_cast<std::uint32_t>(0));
    // Every call fired the hook, refusals included.
    EXPECT_EQ(log.ids.size(), log.oks.size());
    EXPECT(std::count(log.oks.begin(), log.oks.end(), false) >= 3);
}

// ---- hire: the new index comes back (no store-tail retag) ------------------------
GOC_TEST(sim_commands_hire_returns_new_index) {
    auto w = sc_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int h = goc::game::human_gang_idx(*w);
    if (h < 0) return;
    // (re-pinned on main's approval): the PERSONNEL row is a man on the
    // human's +0x27C list (0x602230); the command registers him (0x6D8D10).
    goc::core::Entity fm;
    fm.id = 0xFB170001u;
    fm.kind = goc::core::EntityKind::Person;
    fm.raw_tag = 29;
    fm.gang = -1;
    fm.fine_col = 10;
    fm.fine_row = 10;
    w->entities_mutable().add(fm);
    const std::size_t ei = w->entities().size() - 1;
    w->debug_list_recruit(static_cast<std::size_t>(h), static_cast<std::uint32_t>(ei + 1));
    SimCommands sc(*w);
    const int row = static_cast<int>(ei);
    const std::size_t before = w->entities().size();
    const CmdResult r = sc.hire_as_lieutenant({row});
    EXPECT(r.ok);
    EXPECT_EQ(r.entity, ei);                       // the listed man himself
    EXPECT_EQ(w->entities().size(), before);       // no new person
    const goc::core::Entity& e = w->entities().all()[r.entity];
    EXPECT_EQ(e.gang, h);
    EXPECT_EQ(static_cast<int>(e.raw_tag), 28);    // cmd 16: a 0x284 class-31 record
    // 0x6D8D10 L32-L34: wage := demand := the 0x460A20 quote, base 100 for the
    // class-31 record (the "$50 extra" of 0x5EDC40).
    EXPECT_EQ(static_cast<int>(e.wage), goc::core::wage_quote(e));
    EXPECT_EQ(e.wage, e.wage_demand);
    EXPECT_EQ(r.amount, static_cast<std::int64_t>(e.wage));
    // A row no longer listed refuses SILENTLY on every hire verb (no cash gate:
    // 0x6808C0 / 0x680DC0 / 0x6813A0 and their applies write no treasury).
    const CmdResult s = sc.hire_as_lieutenant({row});
    EXPECT(!s.ok);
    EXPECT_EQ(s.refusal, static_cast<int>(goc::core::kRefusalNone));
    const CmdResult p = sc.hire_to_pool({row});
    EXPECT(!p.ok);
    EXPECT_EQ(p.refusal, static_cast<int>(goc::core::kRefusalNone));
}

// ---- the card verbs + the building panel ----------------------------------------------
GOC_TEST(sim_commands_card_and_panel_verbs) {
    auto w = sc_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int h = goc::game::human_gang_idx(*w);
    if (h < 0) return;
    goc::game::SoundEventService snd;
    SimCommands sc(*w, &snd);
    HookLog log;
    log.attach(sc);
    const std::size_t hood = first_member(*w, h, 29);
    const std::size_t lt = first_member(*w, h, 28);
    if (hood == SIZE_MAX) return;
    const auto hu = static_cast<std::uint32_t>(hood);
    // Pay: the stepped wage lands; the id follows the role (12 hood).
    CmdResult r = sc.set_pay({hu, 45});
    EXPECT(r.ok);
    EXPECT_EQ(static_cast<int>(w->entities().all()[hood].wage), 45);
    EXPECT(log.ids.back() == CmdId::PayHood);
    if (lt != SIZE_MAX) {
        sc.set_pay({static_cast<std::uint32_t>(lt), 60});
        EXPECT(log.ids.back() == CmdId::PayGangster);
    }
    // Manager wage (widget 410): clamped to 1..999.
    r = sc.set_manager_wage({hu, 5000});
    EXPECT_EQ(r.amount, static_cast<std::int64_t>(999));
    r = sc.set_manager_wage({hu, 0});
    EXPECT_EQ(r.amount, static_cast<std::int64_t>(1));
    // Card kill: the victim dies and his team refs clear.
    const std::size_t other = [&] {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (i != hood && all[i].kind == goc::core::EntityKind::Person &&
                all[i].alive && all[i].gang == h)
                return i;
        return SIZE_MAX;
    }();
    if (other != SIZE_MAX)
        w->entities_mutable().all_mutable()[other].crew_leader_index1 =
            hu + 1;
    EXPECT(sc.kill_member({hu}).ok);
    EXPECT(log.ids.back() == CmdId::KillMember);
    EXPECT(!w->entities().all()[hood].alive);
    if (other != SIZE_MAX)
        EXPECT_EQ(w->entities().all()[other].crew_leader_index1,
                  static_cast<std::uint32_t>(0));
    // Commence / Cease Trading (0x686300): the flag word on the master cell.
    const goc::core::CityGrid* grid = w->grid();
    if (grid) {
        const goc::core::Cell* biz = nullptr;
        for (const goc::core::Cell& c : grid->cells())
            if (c.is_business() && c.master_col == 0xFFFF &&
                c.master_row == 0xFFFF) {
                biz = &c;
                break;
            }
        if (biz) {
            const auto fc = biz->fine_col, fr = biz->fine_row;
            auto* mut = const_cast<goc::core::CityGrid*>(grid)->at_mutable(fc, fr);
            mut->order_flags = 0x100;
            EXPECT(sc.set_trading({fc, fr, false}).ok);          // Cease: & ~0x100 | 0x40
            EXPECT(log.ids.back() == CmdId::SetTrading);
            EXPECT_EQ(static_cast<int>(grid->at(fc, fr)->order_flags), 0x40);
            EXPECT(sc.set_trading({fc, fr, true}).ok);           // Commence: | 0x100
            EXPECT_EQ(static_cast<int>(grid->at(fc, fr)->order_flags), 0x140);
        }
    }
    // The Resources commands 27-34 on a lieutenant.
    // A refused buy carries the money voice; the sell pays the quote.
    const auto g32 = static_cast<std::uint32_t>(h);
    (void)g32;
    if (lt != SIZE_MAX) {
        const auto lt32 = static_cast<std::uint32_t>(lt);
        using W = goc::core::World;
        const std::size_t hs = static_cast<std::size_t>(h);
        w->debug_set_gang_cash(hs, 0);
        r = sc.buy_vehicle({lt32, 0, W::res_vehicle_price(0)});
        EXPECT(!r.ok);
        EXPECT(log.ids.back() == CmdId::BuyVehicle);
        EXPECT_EQ(r.refusal, static_cast<int>(goc::core::kRefusalNotEnoughMoney));
        r = sc.buy_weapon({lt32, 4, W::res_weapon_price(4)});
        EXPECT(!r.ok);
        EXPECT(log.ids.back() == CmdId::BuyWeapon);
        w->debug_set_gang_cash(hs, 1000000);
        EXPECT(sc.buy_weapon({lt32, 4, W::res_weapon_price(4)}).ok);
        EXPECT_EQ(w->res_person_weapons(lt32 + 1, 4), 1);
        EXPECT_EQ(w->gangs()[hs].cash, 1000000 - 100);
        EXPECT(sc.sell_weapon({lt32, 4, W::res_weapon_price(4) / 2}).ok);
        EXPECT(log.ids.back() == CmdId::SellWeapon);
        EXPECT_EQ(w->res_person_weapons(lt32 + 1, 4), 0);
        EXPECT_EQ(w->gangs()[hs].cash, 1000000 - 50);
        EXPECT(!sc.sell_weapon({lt32, 4, 50}).ok);   // none left
        EXPECT_EQ(retail_number(CmdId::GiveWeapon), 27);
        EXPECT_EQ(retail_number(CmdId::SellVehicle), 34);
    }
    // The panel sack refuses with the panel text when no manager is ours.
    r = sc.sack_manager({0, 0, h});
    EXPECT(!r.ok);
    EXPECT_EQ(r.reason, std::string("No one of yours to sack here."));
}

// ---- the const read views the UI's const World reads ----------------------
// (Re-pinned.3's SimCommands views, retired.) The UI
// holds `const core::World&`; World's own const scheduler() / orders() /
// movement() must hand out the World's OWN subsystems — never copies.
GOC_TEST(sim_commands_const_read_views) {
    goc::core::World w;
    const goc::core::World& cw = w;
    static_assert(std::is_same_v<decltype(cw.scheduler()),
                                 const goc::core::Scheduler&>);
    static_assert(std::is_same_v<decltype(cw.orders()),
                                 const goc::core::OrderSystem&>);
    static_assert(std::is_same_v<decltype(cw.movement()),
                                 const goc::core::MovementSystem&>);
    EXPECT(&cw.scheduler() == &w.scheduler());
    EXPECT(&cw.orders() == &w.orders());
    EXPECT(&cw.movement() == &w.movement());
    // A command moves the state the view reads.
    SimCommands live(w);
    live.set_speed({2});
    EXPECT_EQ(cw.scheduler().speed_level(), 2);
}

// ---- the clock, the knobs and the feed drains ---------------------------------------------
GOC_TEST(sim_commands_clock_knobs_and_drains) {
    auto w = sc_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    SimCommands sc(*w);
    HookLog log;
    log.attach(sc);
    EXPECT(sc.set_speed({3}).ok);
    EXPECT_EQ(w->scheduler().speed_level(), 3);
    EXPECT(log.ids.back() == CmdId::SetSpeed);
    sc.set_paused({true});
    EXPECT(w->scheduler().paused());
    EXPECT(log.ids.back() == CmdId::Pause);
    sc.set_paused({false});
    EXPECT(!w->scheduler().paused());
    EXPECT(log.ids.back() == CmdId::Unpause);
    // Gang colour reaches the human gang only.
    sc.set_gang_colour({2});
    for (const auto& g : w->gangs())
        if (g.human) EXPECT_EQ(g.colour_index, 2);
    // Generation mute toggles in place (and back).
    const bool m0 = w->telegram_feed().gen_mute()[1];
    sc.toggle_gen_mute({1});
    EXPECT_EQ(w->telegram_feed().gen_mute()[1], !m0);
    sc.toggle_gen_mute({1});
    EXPECT_EQ(w->telegram_feed().gen_mute()[1], m0);
    // Session knobs.
    sc.set_economy_strength({120});
    EXPECT_EQ(w->economy_strength(), 120);
    sc.set_opponents_ai({2});
    EXPECT_EQ(w->opponents_ai(), 2);
    sc.set_career_stamp({12345u});
    EXPECT_EQ(w->career_stamp(), 12345u);
    // The cheat sets the treasury outright.
    const int h = goc::game::human_gang_idx(*w);
    if (h >= 0) {
        sc.cheat_cash({static_cast<std::uint32_t>(h), 50000});
        EXPECT_EQ(w->gangs()[static_cast<std::size_t>(h)].cash,
                  static_cast<std::int64_t>(50000));
    }
    // Drains: NOT commands (no hook) — they empty the feeds.
    const std::size_t hooks = log.ids.size();
    goc::core::Telegram t;
    t.message = "x";
    w->telegram_feed().composed().push_back(t);
    const auto tg = sc.take_telegrams();
    EXPECT_EQ(tg.size(), static_cast<std::size_t>(1));
    EXPECT(w->telegram_feed().composed().empty());
    EXPECT(sc.take_reveal_flips().empty());
    EXPECT_EQ(log.ids.size(), hooks);
}

// ---- (app half): the reader's feed surface ---------------------------
// The feed's insert (TelegramFeed::insert) removes records from its live
// category lists - a far same-kind duplicate it replaces, the 10-per-
// category eviction - and the reader drains those ids; a reader delete
// leaves the live list too, so a later duplicate is no longer suppressed.
GOC_TEST(app1b_telegram_retired_drain_and_reader_erase) {
    goc::core::World w;
    SimCommands sc(w);
    auto& feed = w.telegram_feed();
    const auto seen = [](int c, int r) {
        goc::core::Telegram t;
        t.type = 7;   // SeenRival: dedupes spatially
        t.message = "I've just seen X moving round here!";
        t.pos_c = c;
        t.pos_r = r;
        return t;
    };
    goc::core::Telegram a = seen(10, 10);
    EXPECT(feed.insert(a));
    // a near duplicate (< 1000 px) drops the NEW record: nothing retired
    goc::core::Telegram near = seen(11, 10);
    EXPECT(!feed.insert(near));
    EXPECT(sc.take_retired_telegrams().empty());
    // a far one replaces the old record: its id retires
    goc::core::Telegram far = seen(40, 40);
    EXPECT(feed.insert(far));
    std::vector<std::uint32_t> gone = sc.take_retired_telegrams();
    EXPECT_EQ(gone.size(), static_cast<std::size_t>(1));
    if (!gone.empty()) EXPECT_EQ(gone[0], a.id);
    EXPECT(sc.take_retired_telegrams().empty());   // the drain clears
    // the reader deletes the live record: a near duplicate is accepted now
    sc.erase_telegram(far.id);
    goc::core::Telegram again = seen(41, 40);
    EXPECT(feed.insert(again));
    // the 10-per-category eviction retires the category's oldest
    for (int i = 0; i < 10; ++i) {
        goc::core::Telegram r;
        r.type = 11;   // OrderCompleted: civic category, never dedupes
        r.message = "I've completed the order.";
        EXPECT(feed.insert(r));
    }
    goc::core::Telegram eleventh;
    eleventh.type = 11;
    eleventh.message = "I've completed the order.";
    EXPECT(feed.insert(eleventh));
    EXPECT_EQ(sc.take_retired_telegrams().size(), static_cast<std::size_t>(1));
}
