// The AI weekly's team binding (0x6D4690 L173-L438).
//
// Retail's weekly planner runs ONE 0x4917D0 week per team. The week's orders
// (each GangOrder from the 0x6751F0 factory: +4 = the creating GangTask's
// serial, +0x14 kind, +0x15 crew, +0x54 = the task's +0x40) are grouped by
// that serial (0x6D4290), each group is sized (0x6D5BA0), and the gang's free
// men (person +0x84 bit 0x40000 clear) are bound to the groups in three
// passes: the largest crew first, then a staircase round-robin up to the
// summed crew, then the rest spread one a group. The first man of a group is
// promoted to its lieutenant (0x6D5870), the rest are drafted (0x6D55E0).
//
// These are the pure parts; World::ai_bind_week (world.cpp) runs them and
// the per-team week (L714-L901).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace goc::core {

// One order as 0x6D4290 / 0x6D5BA0 read it.
struct AiPlanItem {
    std::uint8_t kind = 0;       // +0x14
    std::uint8_t crew = 1;       // +0x15
    std::uint32_t key = 0;       // +4, the creating task's serial (task +0x1C)
    int prio = 0;                // +0x54 (task +0x40)
    int priority_byte = 0;       // city+0x1714 + 32 * kind (Crime.xtx AI priority)
};

// The 0x38 group record.
struct AiGroup {
    std::uint32_t key = 0;       // +4
    int start = 0;               // +0x30
    int crew = 0;                // +0x34, the merge's running crew
    std::vector<std::size_t> items;   // +8, indices into the item list
    int wanted = 0;              // +0x28 (clamped to 10 by the caller, L189-L190)
    int largest = 0;             // +0x2A
    std::uint16_t criteria = 0;  // +0x2C, skill bits for the picks
    std::vector<std::size_t> men;     // the team: men[0] the promoted lieutenant
};

// A free man as the picks read him: +0x80 and the ten skills +0xAC..+0xB5.
struct AiPoolMan {
    std::size_t entity = 0;
    std::uint8_t intelligence = 0;
    std::array<std::uint8_t, 10> skills{};
};

// 0x6D4290: groups in creation order.
std::vector<AiGroup> ai_group_orders(const std::vector<AiPlanItem>& items);

// 0x6D5BA0: +0x28 / +0x2A / +0x2C from the group's orders.
void ai_size_group(AiGroup& g, const std::vector<AiPlanItem>& items);

// 0x6D55E0 (draft, promote = false) / 0x6D5870 (promote): the pool index of
// the best man for the criteria, or SIZE_MAX for an empty pool.
std::size_t ai_pick_man(const std::vector<AiPoolMan>& pool, std::uint16_t criteria,
                        bool promote);

// 0x6D4690 L249-L438: binds the pool to the (sorted, sized, clamped) groups.
void ai_assign_men(std::vector<AiGroup>& groups, std::vector<AiPoolMan> pool);

}  // namespace goc::core
