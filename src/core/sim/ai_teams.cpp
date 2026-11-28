#include "core/sim/ai_teams.h"

#include <algorithm>

namespace goc::core {

std::vector<AiGroup> ai_group_orders(const std::vector<AiPlanItem>& items) {
    std::vector<AiGroup> groups;
    // v31: the crew the order brings. Set only for the kinds below and never
    // reset, so an order of another kind brings the previous order's crew
    // (0x6D4290 L45-L66: v31 = 0 once, before the walk).
    int brings = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const AiPlanItem& it = items[i];
        switch (it.kind) {
            case 0x00: case 0x01: case 0x02: case 0x06: case 0x07: case 0x09:
            case 0x0C: case 0x0E: case 0x0F: case 0x12: case 0x13: case 0x14:
            case 0x17: case 0x18: case 0x1A:
                brings = it.crew;
                break;
            default:
                break;
        }
        // The first group with the key and a crew under 10 takes the order; a
        // full one with the key pushes the new group's start 4 later (v30).
        int penalty = 0;
        bool joined = false;
        for (AiGroup& g : groups) {
            if (g.key != it.key) continue;
            if (g.crew >= 10) {
                penalty += 4;
                continue;
            }
            g.items.push_back(i);
            g.crew += brings;
            g.start = std::min(g.start, it.prio + it.priority_byte);
            joined = true;
            break;
        }
        if (joined) continue;
        AiGroup g;
        g.key = it.key;
        g.start = penalty + it.priority_byte;   // +0x30: the order's +0x54 is not added here
        g.crew = brings;
        g.items.push_back(i);
        groups.push_back(std::move(g));
    }
    return groups;
}

void ai_size_group(AiGroup& g, const std::vector<AiPlanItem>& items) {
    g.largest = 0;
    for (const std::size_t i : g.items) {
        const int c = items[i].crew;
        if (g.largest < c) g.largest = c;
        bool add = false, keep_max = true;
        std::uint16_t bits = 0;
        switch (items[i].kind) {
            case 0x01: bits = 0x80; add = true; keep_max = false; break;
            case 0x02: case 0x06: case 0x09: bits = 0x208; add = true; keep_max = false; break;
            case 0x07: case 0x0C: case 0x0F: add = true; break;
            case 0x0E: case 0x17: bits = 0x91; add = true; break;
            case 0x12: case 0x13: bits = 0x40; add = true; keep_max = false; break;
            case 0x14: case 0x1A: bits = 0xD0; break;
            case 0x18: bits = 0x152; break;
            case 0x19: bits = 0x20; break;
            case 0x1C: bits = 0x01; break;
            default: break;
        }
        g.criteria = static_cast<std::uint16_t>(g.criteria | bits);
        if (add) g.wanted += c;
        if (keep_max && g.wanted < c) g.wanted = c;
    }
}

std::size_t ai_pick_man(const std::vector<AiPoolMan>& pool, std::uint16_t criteria, bool promote) {
    std::size_t best = SIZE_MAX;
    int best_score = -1;
    for (std::size_t k = 0; k < pool.size(); ++k) {
        int n = 1, sum = pool[k].intelligence;
        for (int b = 0; b < 10; ++b)
            if ((criteria >> b) & 1) {
                ++n;
                sum += pool[k].skills[static_cast<std::size_t>(b)];
            }
        // 0x6D5870 adds the +0xB5 byte (Organisation) to the lieutenant's score.
        const int score = sum / n + (promote ? pool[k].skills[9] : 0);
        if (score > best_score) {
            best_score = score;
            best = k;
        }
    }
    return best;
}

void ai_assign_men(std::vector<AiGroup>& groups, std::vector<AiPoolMan> pool) {
    // A group with no team promotes its first man (0x6D5870), else drafts
    // (0x6D55E0 + 0x48DE90); either takes him off the pool.
    const auto give = [&](AiGroup& g) {
        const std::size_t k = ai_pick_man(pool, g.criteria, g.men.empty());
        if (k == SIZE_MAX) return false;
        g.men.push_back(pool[k].entity);
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(k));
        return true;
    };
    // Pass 1 (L249-L311): each group up to its largest crew.
    for (AiGroup& g : groups) {
        if (pool.empty()) break;
        if (g.wanted <= 0) continue;
        while (g.largest > 0 && !pool.empty()) {
            if (!give(g)) break;
            --g.wanted;
            --g.largest;
            if (g.wanted <= 0) break;
        }
    }
    // Pass 2 (L312-L380): rounds r = 1, 2, ...; in round r the first r groups
    // still wanting men get one each, while any group took one.
    bool gave = true;
    for (int round = 1; !pool.empty() && gave; ++round) {
        gave = false;
        int seen = 0;
        for (AiGroup& g : groups) {
            if (seen >= round || pool.empty()) break;
            if (g.wanted <= 0) continue;
            ++seen;
            if (!give(g)) continue;
            gave = true;
            --g.wanted;
        }
    }
    // Pass 3 (L381-L438): the rest, one a group in turn. (Retail loops for
    // good here when the week planned no group at all; the recode stops.)
    while (!pool.empty() && !groups.empty())
        for (AiGroup& g : groups) {
            if (pool.empty()) break;
            give(g);
        }
}

}  // namespace goc::core
