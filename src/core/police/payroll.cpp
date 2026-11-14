// The lawyer's police payroll see payroll.h.
#include "core/police/payroll.h"

namespace goc::core {

int person_resistance(const Entity& p, int g) {
    if (g < 0 || g > 3) return 128;
    const auto gi = static_cast<std::size_t>(g);
    return static_cast<std::uint8_t>(
        (static_cast<int>(p.attitude_hostility[gi]) - p.attitude_fear[gi] +
         256) >>
        1);
}

void person_add_hostility(Entity& p, int g, int delta) {
    if (g < 0 || g > 3) return;
    // 0x5A2B10: the delta is the int16 low word (`movsx eax, di`).
    const int d = static_cast<std::int16_t>(delta);
    const int v = static_cast<int>(p.attitude_hostility[static_cast<std::size_t>(g)]) + d;
    p.attitude_hostility[static_cast<std::size_t>(g)] =
        static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

void person_set_fear(Entity& p, int g, int value) {
    if (g < 0 || g > 3) return;
    p.attitude_fear[static_cast<std::size_t>(g)] =
        static_cast<std::uint8_t>(value < 0 ? 0 : (value > 255 ? 255 : value));
}

void person_add_fear(Entity& p, int g, int delta) {
    if (g < 0 || g > 3) return;
    const int d = static_cast<std::int16_t>(delta);   // __int16 a3
    const int v = static_cast<int>(p.attitude_fear[static_cast<std::size_t>(g)]) + d;
    p.attitude_fear[static_cast<std::size_t>(g)] =
        static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

bool payroll_enlist(Entity& lawyer, std::size_t officer_index,
                    EntityStore& entities) {
    auto& all = entities.all_mutable();
    const int g = lawyer.gang;   // this[33] & 0x1F
    if (g < 0 || g > 3 || officer_index >= all.size()) return false;
    Entity& officer = all[officer_index];
    if (&officer == &lawyer) return false;
    // `if (0x51B2C0(officer, g)) return;` — already on this gang's payroll.
    if (on_payroll_of(officer, g)) return false;
    Entity::PayrollNode node;
    node.officer_index1 = static_cast<std::uint32_t>(officer_index) + 1;
    // *v4 = (u8(0x5A4400(officer, g)) >> 1) + 50
    node.fee = (person_resistance(officer, g) >> 1) + 50;
    // vt+0x6C(officer, g, -(h >> 1)): the officer warms to the gang.
    person_add_hostility(
        officer, g,
        -(static_cast<int>(officer.attitude_hostility[static_cast<std::size_t>(g)]) >> 1));
    lawyer.payroll.push_back(node);   // tail append (this[52])
    officer.payroll_flags =
        static_cast<std::uint8_t>(officer.payroll_flags | (1u << g));   // 0x51B320
    return true;
}

std::int64_t payroll_weekly_retainer(Entity& lawyer, std::int64_t cash,
                                     EntityStore& entities) {
    auto& all = entities.all_mutable();
    const int g = lawyer.gang;
    if (g < 0 || g > 3) return 0;
    const auto gi = static_cast<std::size_t>(g);
    const auto clear_flag = [&](Entity& o) {   // 0x40105F -> 0x51B390
        o.payroll_flags =
            static_cast<std::uint8_t>(o.payroll_flags & ~(1u << g));
    };
    std::int64_t total = 0;   // v57
    int state = 0;            // v55: 0 full, 1 half, 2 letting go
    int fear_drop = 0;        // v59
    std::size_t i = 0;
    while (i < lawyer.payroll.size()) {
        Entity::PayrollNode& node = lawyer.payroll[i];
        if (node.officer_index1 == 0 || node.officer_index1 > all.size()) {
            lawyer.payroll.erase(lawyer.payroll.begin() +
                                 static_cast<std::ptrdiff_t>(i));
            continue;
        }
        Entity& o = all[node.officer_index1 - 1];
        // 0x405E7F(g, fear - v59): earlier quitters scare the rest.
        person_set_fear(o, g, static_cast<int>(o.attitude_fear[gi]) - fear_drop);
        // v6 = ((res >> 1) + 50) / -5 + fee; an underpaid officer (his worth
        // over the fee) grows hostile by the shortfall.
        const int v6 = ((person_resistance(o, g) >> 1) + 50) / -5 + node.fee;
        if (v6 < 0) person_add_hostility(o, g, -v6);
        const int h = o.attitude_hostility[gi];
        const int v58 = h - static_cast<int>(o.attitude_fear[gi]);
        if (v58 <= 128) {
            if (state == 0) {
                total += node.fee;
                if (cash - total >= 0) {
                    if (node.half_paid) {
                        person_add_hostility(o, g, -(h >> 1));
                        node.half_paid = false;
                    }
                } else {
                    total -= node.fee / 2;
                    state = 1;
                    person_add_hostility(o, g, h >> 1);
                    node.half_paid = true;
                }
            } else if (state == 1) {
                total += node.fee / 2;
                person_add_hostility(o, g, h >> 1);
                node.half_paid = true;
                if (cash - total < 0) {
                    total -= node.fee / 2;
                    person_add_hostility(
                        o, g, static_cast<int>(o.attitude_hostility[gi]));
                    lawyer.payroll.erase(lawyer.payroll.begin() +
                                         static_cast<std::ptrdiff_t>(i));
                    clear_flag(o);
                    ++state;
                    continue;
                }
            } else {
                person_add_hostility(o, g, h);
                lawyer.payroll.erase(lawyer.payroll.begin() +
                                     static_cast<std::ptrdiff_t>(i));
                clear_flag(o);
                continue;
            }
            ++i;
        } else {
            // Too hostile: he quits — off the list (flag A left set), +32
            // hostility, the next officers' fear one step lower.
            lawyer.payroll.erase(lawyer.payroll.begin() +
                                 static_cast<std::ptrdiff_t>(i));
            person_add_hostility(o, g, 32);
            fear_drop += 32;
        }
    }
    return total;
}

bool police_sighting_ignores(const Entity& officer, const Entity& suspect) {
    const int g = suspect.gang;
    // `(v5 & 0x80) == 0 && (v5 & 0x1F) != 15`: at-large gang members only.
    if (g < 0 || g > 3 || suspect.arrested) return false;
    const auto gi = static_cast<std::size_t>(g);
    const int v = static_cast<int>(suspect.suspicion) +
                  static_cast<int>(officer.attitude_hostility[gi]);
    const int bar = static_cast<int>(officer.attitude_fear[gi]) +
                    (on_payroll_of(officer, g) ? 64 : 0);
    return v < bar;
}

}  // namespace goc::core
