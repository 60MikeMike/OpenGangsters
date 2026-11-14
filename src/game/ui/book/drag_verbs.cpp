#include "game/ui/book/drag_verbs.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/sim/world.h"
#include "game/sim_commands.h"
#include "game/ui/drag_payload.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

// The verb bodies moved verbatim from run(); the locals alias the
// book context under run()'s historical names, and the confirm closures
// bind the referents (init-captures) since they outlive the call.
void DragVerbs::drag_promote_member(std::size_t ent_idx) const {
    const WorldQueries& wq = bx_.wq;
    const core::World& world = bx_.app.world;
    const BookState& clip = bx_.st;
    SimCommands& cmd = bx_.app.cmd;
    BookConfirm& book_confirm = bx_.confirm;
    UiCues& ui_cues = bx_.cues;
    if (!wq.live_member(ent_idx)) return;
    const auto& all = world.entities().all();
    const core::Entity& e = all[ent_idx];
    if (e.raw_tag != 29) return;   // only plain hoods promote
    const int hgi = human_gang_idx(world);
    if (ui::lieutenant_count(all, hgi) >= 8) {
        // Full lieutenant bench: the drop is refused SILENTLY (the
        // retail verb simply does not fire without a free tab slot).
        std::printf("[drag] promote refused: 8 lieutenants\n");
        return;
    }
    const int quote = ui::promote_wage_quote(e.wage);
    const auto commit = [this_idx = ent_idx, quote, &cmd = cmd]() {
        if (!cmd.promote({static_cast<std::uint32_t>(this_idx), quote}).ok)
            return;
        std::printf("[drag] promoted entity %zu (wage $%d/wk)\n",
                    this_idx, quote);
    };
    if (quote > e.wage) {
        // Retail 0x5EDA60 fills the promote string's one %s with the
        // bare SURNAME getter (vtbl+116); the recode passes the roll's
        // surname part (quoted-label fallback when pools are absent).
        std::string pn, psur;
        const std::string who =
            wq.person_ident(e, pn, psur) && !psur.empty()
                                    ? psur
                                    : wq.member_label(ent_idx, clip.roster);
        char msg[160];
        std::snprintf(msg, sizeof(msg),
                      "Promoting %s will cost an extra $%i each week. "
                      "Sure you want to do this?",
                      who.c_str(),
                      quote - static_cast<int>(e.wage));
        book_confirm.active = true;
        book_confirm.text = msg;
        book_confirm.on_yes = commit;
        ui_cues.play(ui::UiCue::Click);
    } else {
        // Quote folded into the current wage (the +20 waiver): retail
        // promotes straight through 0x40849F with no dialog.
        commit();
        ui_cues.play(ui::UiCue::Message);
    }
}
// Assign a pool hood to the selected lieutenant's team (payload 1 ->
// team band; GangPage_AssignHoodToTeam 0x67ED30): unlink from the pool,
// attach to the selected leader — gate team members < 9.
void DragVerbs::drag_assign_to_team(std::size_t ent_idx) const {
    const WorldQueries& wq = bx_.wq;
    const BookState& clip = bx_.st;
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    if (!wq.live_member(ent_idx)) return;
    if (clip.roster.empty()) return;
    const std::size_t leader = clip.roster[static_cast<std::size_t>(
        std::clamp(clip.roster_sel, 0,
                   static_cast<int>(clip.roster.size()) - 1))];
    // SimCommands::assign_team: no self-crews, a leader selected, team
    // members < 9 (the cap refusal names itself for the log).
    const CmdResult r = cmd.assign_team(
        {static_cast<std::uint32_t>(ent_idx),
         static_cast<std::uint32_t>(leader)});
    if (!r.ok) {
        if (!r.reason.empty())
            std::printf("[drag] assign refused: %s\n", r.reason.c_str());
        return;
    }
    ui_cues.play(ui::UiCue::Click);
    std::printf("[drag] assigned entity %zu to leader %zu's team\n",
                ent_idx, leader);
}
// Demote a lieutenant back to the pool (payload 2 -> spine 739 / hoods
// page; GangPage_DemoteLieutenant 0x67D340): SimCommands::
// demote_lieutenant (the team disperses, the $50 premium is shed).
void DragVerbs::drag_demote_lieutenant(std::size_t ent_idx) const {
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    const CmdResult r =
        cmd.demote_lieutenant({static_cast<std::uint32_t>(ent_idx)});
    if (!r.ok) return;
    ui_cues.play(ui::UiCue::Click);
    std::printf("[drag] demoted lieutenant %zu (team dispersed, "
                "wage $%u/wk)\n", ent_idx, static_cast<unsigned>(r.amount));
}
// Demote a team member to the pool (payload 3 -> spine 739 / hoods page;
// GangPage_DemoteMemberToPool 0x67E330): SimCommands::demote_member.
void DragVerbs::drag_demote_member(std::size_t ent_idx) const {
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    if (!cmd.demote_member({static_cast<std::uint32_t>(ent_idx)}).ok)
        return;
    ui_cues.play(ui::UiCue::Click);
    std::printf("[drag] member %zu sent back to the pool\n", ent_idx);
}
// Hire verbs (payload 6; PersonnelPage_Hire* 0x5EDC40/0x5EDE80/0x5EE040)
// — SimCommands hire_as_lieutenant / hire_as_member / hire_to_pool: the
// new member's entity index comes back with the result (no store-tail
// assumption). The recode hire pool rolls hoods only (type 29); the
// retail accountant/lawyer rows (types 26/27) and their replace-confirms
// have no live source until the pool rolls specialists — the type-29
// paths below are the complete live surface. A World::hire refusal
// (cash short / no spawn spot) plays the hire-button failure pair; a
// stale pool row is ignored silently.
void DragVerbs::drag_hire_refused(const CmdResult& r) const {
    UiCues& ui_cues = bx_.cues;
    if (r.refusal == core::kRefusalNone) return;
    ui_cues.play(ui::UiCue::Invalid);
    bx_.refusal_voice(r.refusal);   // "not enough money" (0x5BBEE0 -7)
}
// Tab drop (or any-band drop while the gang has NO lieutenant — the
// §1.3 special): the $50-extra confirm, then hire + promote in one
// commit. Gate lieutCount<8 like every tab promote.
void DragVerbs::drag_hire_as_lieutenant(int row) const {
    const core::World& world = bx_.app.world;
    BookConfirm& book_confirm = bx_.confirm;
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    const int hgi = human_gang_idx(world);
    if (hgi < 0) return;
    if (ui::lieutenant_count(world.entities().all(), hgi) >= 8) {
        std::printf("[drag] hire-as-lieutenant refused: 8 lieutenants\n");
        return;
    }
    book_confirm.active = true;
    book_confirm.text = "This is gonna cost you an extra $50. You sure "
                        "you want to do this?";
    book_confirm.on_yes = [row, &cmd = cmd, this,
                           &ui_cues = ui_cues]() {
        const CmdResult r = cmd.hire_as_lieutenant({row});
        if (!r.ok) {
            drag_hire_refused(r);
            return;
        }
        if (r.entity == SIZE_MAX) return;
        ui_cues.play(ui::UiCue::Message);
        std::printf("[drag] hired entity %zu as lieutenant "
                    "(wage $%u/wk)\n", r.entity,
                    static_cast<unsigned>(r.amount));
    };
    ui_cues.play(ui::UiCue::Click);
}
// Band drop: hire straight into the selected lieutenant's team (type-29
// rows confirm-free per §1.4); gate team members < 9.
void DragVerbs::drag_hire_as_member(int row) const {
    const BookState& clip = bx_.st;
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    if (clip.roster.empty()) return;
    const std::size_t leader = clip.roster[static_cast<std::size_t>(
        std::clamp(clip.roster_sel, 0,
                   static_cast<int>(clip.roster.size()) - 1))];
    const CmdResult r =
        cmd.hire_as_member({row, static_cast<std::uint32_t>(leader)});
    if (!r.ok) {
        if (!r.reason.empty())
            std::printf("[drag] hire-as-member refused: %s\n",
                        r.reason.c_str());
        drag_hire_refused(r);
        return;
    }
    ui_cues.play(ui::UiCue::Message);
    std::printf("[drag] hired entity %zu into leader %zu's team\n",
                r.entity, leader);
}
// Spine drop: hire into the unassigned pool (type-29 confirm-free).
void DragVerbs::drag_hire_to_pool(int row) const {
    const core::World& world = bx_.app.world;
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    if (row < 0 ||
        static_cast<std::size_t>(row) >= world.hire_pool().size())
        return;   // stale row: silent (the drag-verb convention)
    const CmdResult r = cmd.hire_to_pool({row});
    if (!r.ok) {
        drag_hire_refused(r);
        return;
    }
    ui_cues.play(ui::UiCue::Message);
    std::printf("[drag] hired entity %zu into the pool\n", r.entity);
}

}  // namespace goc::game::ui::book
