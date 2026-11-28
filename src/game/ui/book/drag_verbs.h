// The drag-and-drop verb set, moved out
// of run() verbatim. Every verb commits through SimCommands (game/
// sim_commands.h — the promote/demote/assign team surgery and the hire
// verbs, raw_tag 29<->28 + crew_leader_index1 being the recode's promote/
// demote/assign state); the UI keeps the drop gates, the dialogs, the cues
// and the [drag] log. Retail nets each verb when networked; the SP recode
// posts the local exec directly (spec §1.5) and plays the click/message
// cues. (Retail first flushes any STAGED pay edit — 0x416A70(1) /
// 0x416B20(1) are the cmd 11/12 pay emitters' callers — the recode's pay
// editor commits per click, so there is nothing to flush.) Confirm-string
// name slots ride WorldQueries::member_label (game/world_queries.h).
// Consumers: the book's drop decoder (BookScreen::input), the gang card's
// demote buttons and the hoods / personnel buttons 157 / 159.
#pragma once

#include <cstddef>

#include "game/ui/book/book_page.h"

namespace goc::game {
struct CmdResult;
}

namespace goc::game::ui::book {

class DragVerbs {
public:
    explicit DragVerbs(const BookContext& bx) : bx_(bx) {}

    // Promote (payloads 1/3 -> roster tabs; GangPage_Promote*Confirm
    // 0x5EDA60/0x5EDB40): gate lieutCount<8, then the wage-confirm dialog
    // when the rank-31 quote exceeds the current wage; YES = SimCommands::
    // promote (re-validated, retag 29->28, wage = the quote).
    void drag_promote_member(std::size_t ent_idx) const;
    // Assign a pool hood to the selected lieutenant's team (0x67ED30).
    void drag_assign_to_team(std::size_t ent_idx) const;
    // Demote a lieutenant back to the pool (0x67D340).
    void drag_demote_lieutenant(std::size_t ent_idx) const;
    // Demote a team member to the pool (0x67E330).
    void drag_demote_member(std::size_t ent_idx) const;
    // The hire verbs (payload 6; 0x5EDC40 / 0x5EDE80 / 0x5EE040).
    void drag_hire_as_lieutenant(int row) const;
    void drag_hire_as_member(int row) const;
    void drag_hire_to_pool(int row) const;

private:
    // A refused hire (SimCommands hire_as_lieutenant / hire_as_member /
    // hire_to_pool -> World::hire_listed) plays the hire-button failure pair.
    void drag_hire_refused(const CmdResult& r) const;

    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
