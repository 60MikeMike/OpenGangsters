#include "game/ui/drag_payload.h"

namespace goc::game::ui {

int lieutenant_count(const std::vector<core::Entity>& all, int gang) {
    int n = 0;
    for (const core::Entity& e : all)
        if (e.kind == core::EntityKind::Person && e.alive && e.gang == gang &&
            e.raw_tag == 28)
            ++n;
    return n;
}

int team_size(const std::vector<core::Entity>& all, std::size_t leader_index) {
    const std::uint32_t l1 = static_cast<std::uint32_t>(leader_index) + 1;
    int n = 0;
    for (const core::Entity& e : all)
        if (e.kind == core::EntityKind::Person && e.alive &&
            e.crew_leader_index1 == l1)
            ++n;
    return n;
}

}  // namespace goc::game::ui
