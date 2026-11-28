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
    // UI-PROMOTE (.2): both confirms (0x5EDA60 the pool hood,
    // 0x5EDB40 the team member) read q = 0x460870(31) on the hood (thunk
    // 0x406D48; core::wage_quote_for_class) against d = his demand +0x9A (a
    // s16). q <= d promotes at once (0x40849F / 0x405EF2, no dialog); otherwise
    // the dialog asks for "an extra $%i each week" with q - d. The apply
    // (World::promote_member, 0x67DC90) re-quotes, so q rides the command for
    // the log only.
    const int quote = core::wage_quote_for_class(e, 31);
    const int demand = static_cast<std::int16_t>(e.wage_demand);
    const auto commit = [this_idx = ent_idx, quote, &cmd = cmd]() {
        if (!cmd.promote({static_cast<std::uint32_t>(this_idx), quote}).ok)
            return;
        std::printf("[drag] promoted entity %zu (wage $%d/wk)\n",
                    this_idx, quote);
    };
    if (quote > demand) {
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
                      quote - demand);
        book_confirm.active = true;
        book_confirm.text = msg;
        book_confirm.on_yes = commit;
        ui_cues.play(ui::UiCue::Click);
    } else {
        // q <= d (0x460870 returns the demand when it is within $20 of the
        // figure): retail promotes straight through 0x40849F with no dialog.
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
// — SimCommands hire_as_lieutenant / hire_as_member / hire_to_pool (net
// cmd 16 / 15 / 26). the row is the listed man's entity
// index (the PERSONNEL rows are the human's +0x27C list); a tag 26 / 27 row
// with the gang's slot filled asks the replace-confirm first, as each of the
// three confirms does (0x5EDC40 / 0x5EDE80 / 0x5EE040 cases 26 / 27). A row
// no longer listed is ignored silently.
void DragVerbs::drag_hire_refused(const CmdResult& r) const {
    UiCues& ui_cues = bx_.cues;
    if (r.refusal == core::kRefusalNone) return;
    ui_cues.play(ui::UiCue::Invalid);
    bx_.refusal_voice(r.refusal);   // "not enough money" (0x5BBEE0 -7)
}
// Tab drop (or any-band drop while the gang has NO lieutenant — the
// §1.3 special): the $50-extra confirm, then hire + promote in one
// commit. Gate lieutCount<8 like every tab promote.
// The replace-confirm text when `row` is a tag 26 / 27 whose gang slot is
// filled (+0x488 / +0x48C, 0x5EDC40 L14-L44); empty otherwise.
static const char* replace_prompt(const core::World& world, int row) {
    const int hgi = human_gang_idx(world);
    if (hgi < 0 || row < 0 || static_cast<std::size_t>(row) >= world.entities().size())
        return nullptr;
    const std::uint8_t tag = world.entities().all()[static_cast<std::size_t>(row)].raw_tag;
    const core::GangDef& gd = world.gangs()[static_cast<std::size_t>(hgi)];
    if (tag == 26 && gd.accountant_index1 != 0)
        return "Do you really want to replace your current accountant?";
    if (tag == 27 && gd.attorney_index1 != 0)
        return "Do you really want to replace your current lawyer?";
    return nullptr;
}
static bool listed_specialist(const core::World& world, int row) {
    if (row < 0 || static_cast<std::size_t>(row) >= world.entities().size()) return false;
    const std::uint8_t tag = world.entities().all()[static_cast<std::size_t>(row)].raw_tag;
    return tag == 26 || tag == 27;
}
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
    if (!cmd.hire_row_open(row)) return;   // no longer listed: silent
    const char* replace = replace_prompt(world, row);
    if (listed_specialist(world, row) && !replace) {
        // 0x5EDC40 case 26 / 27 with the slot empty: straight to cmd 16.
        const CmdResult r = cmd.hire_as_lieutenant({row});
        if (r.ok) ui_cues.play(ui::UiCue::Message);
        return;
    }
    book_confirm.active = true;
    book_confirm.text = replace ? replace
                                : "This is gonna cost you an extra $50. You sure "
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
    if (!cmd.hire_row_open(row)) return;   // no longer listed: silent
    const std::size_t leader = clip.roster[static_cast<std::size_t>(
        std::clamp(clip.roster_sel, 0,
                   static_cast<int>(clip.roster.size()) - 1))];
    const auto commit = [this, row, leader]() {
        const CmdResult r =
            bx_.app.cmd.hire_as_member({row, static_cast<std::uint32_t>(leader)});
        if (!r.ok) {
            if (!r.reason.empty())
                std::printf("[drag] hire-as-member refused: %s\n",
                            r.reason.c_str());
            drag_hire_refused(r);
            return;
        }
        bx_.cues.play(ui::UiCue::Message);
        std::printf("[drag] hired entity %zu into leader %zu's team\n",
                    r.entity, leader);
    };
    // 0x5EDE80: a tag 26 / 27 replacing the gang's man asks first.
    if (const char* replace = replace_prompt(bx_.app.world, row)) {
        bx_.confirm.active = true;
        bx_.confirm.text = replace;
        bx_.confirm.on_yes = commit;
        ui_cues.play(ui::UiCue::Click);
        return;
    }
    commit();
}
// Spine drop: hire into the unassigned pool (type-29 confirm-free).
void DragVerbs::drag_hire_to_pool(int row) const {
    SimCommands& cmd = bx_.app.cmd;
    UiCues& ui_cues = bx_.cues;
    if (!cmd.hire_row_open(row)) return;   // stale row: silent (the drag-verb convention)
    const auto commit = [this, row]() {
        const CmdResult r = bx_.app.cmd.hire_to_pool({row});
        if (!r.ok) {
            drag_hire_refused(r);
            return;
        }
        bx_.cues.play(ui::UiCue::Message);
        std::printf("[drag] hired entity %zu into the pool\n", r.entity);
    };
    // 0x5EE040: a tag 26 / 27 replacing the gang's man asks first.
    if (const char* replace = replace_prompt(bx_.app.world, row)) {
        bx_.confirm.active = true;
        bx_.confirm.text = replace;
        bx_.confirm.on_yes = commit;
        ui_cues.play(ui::UiCue::Click);
        return;
    }
    commit();
}

}  // namespace goc::game::ui::book
