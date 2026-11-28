#include "core/move/car_planner.h"

#include <algorithm>
#include <cstdlib>

namespace goc::core {
namespace {

int sgn(int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

constexpr int kRingSize = 20000;    // 0x5F6880's BfsQueueEntry ring (0x7C5E58)
constexpr int kTraceCap = 10000;    // 0x5F4E70 `v83 > 10000 -> return 0`

// 0x5F2F60 / 0x5F6880 / 0x5F4E70 append: the tracer's appends drop a node equal
// to the tail (x, y and step; 005F4E70.txt L374-L381 / L445-L450).
void append_dedup(std::vector<CarRouteNode>& list, const CarRouteNode& n) {
    if (!list.empty()) {
        const CarRouteNode& t = list.back();
        if (t.pos.x == n.pos.x && t.pos.y == n.pos.y && t.dx == n.dx && t.dy == n.dy) return;
    }
    list.push_back(n);
}

}  // namespace

const Cell* CarPlanner::street(int x, int y) const {
    if (x < 0 || y < 0 || x >= fine_w() || y >= fine_h()) return nullptr;
    return g_.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
}

// The four avenue records city+800 (columns) / city+1072 (rows): a fine
// coordinate v is inside record b when 5b <= v <= 5b + 4. Unused records (-1)
// match nothing.
bool CarPlanner::in_avenue_col(int x) const {
    for (int i = 0; i < 4; ++i) {
        const int b = g_.avenue_col(i);
        if (5 * b <= x && x <= 5 * b + 4) return true;
    }
    return false;
}

bool CarPlanner::in_avenue_row(int y) const {
    for (int i = 0; i < 4; ++i) {
        const int b = g_.avenue_row(i);
        if (5 * b <= y && y <= 5 * b + 4) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// 0x5F2F60 Route_planSegment
// ---------------------------------------------------------------------------

bool CarPlanner::plan_segment(const CarPos& from, CarPos& to, std::uint8_t kind, int dx, int dy,
                              std::vector<CarRouteNode>& list) {
    // Same cell and subs: done (0x5F2F6D-0x5F2F97).
    if (from.x == to.x && from.y == to.y && from.sub_x == to.sub_x && from.sub_y == to.sub_y) {
        last_arm = Arm::SameCell;
        return true;
    }
    bool ok = false;
    if (rc_.opposite_banks(from.x, from.y, to.x, to.y)) {
        // 0x606670 (via 0x408A3F): the bridge waypoint 0x5F26D0 (via 0x406C8A),
        // then two floods with a6 = 0, the first leg's final heading seeding the
        // second (0x5F2FDB-0x5F3026). No waypoint: the route fails.
        CarPos wp;
        if (!bridge_waypoint(from, to, wp)) {
            last_arm = Arm::BridgeMissing;
            ok = false;
        } else {
            last_arm = Arm::Bridge;
            last_waypoint = wp;
            std::int8_t hx = static_cast<std::int8_t>(dx), hy = static_cast<std::int8_t>(dy);
            (void)flood(from, wp, hx, hy, false, list);
            (void)flood(wp, to, hx, hy, false, list);
            ok = true;   // `mov ebp, 1` @0x5F309B
        }
    } else if (rc_.same_bank_floods(from.y, to.y)) {
        // Either end strictly inside (top - 5, bottom + 5): the flood, a6 = 0.
        last_arm = Arm::Flood;
        std::int8_t hx = static_cast<std::int8_t>(dx), hy = static_cast<std::int8_t>(dy);
        (void)flood(from, to, hx, hy, false, list);
        ok = true;
    } else {
        // Both ends away from the river: the greedy tracer (via 0x408198).
        last_arm = Arm::Trace;
        last_trace_ok = trace(from, to, kind, dx, dy, list);
        ok = true;
    }
    // 0x5F3560 / 0x5F31E0 not run (header). The terminal lane fix on the tail
    // node by its cell's code, then `to` := the tail's Pos6.
    if (!list.empty()) {
        CarRouteNode& t = list.back();
        const Cell* c = street(t.pos.x, t.pos.y);
        if (c && c->type == 0) {
            switch (c->shape) {
                case 0: case 8: t.pos.sub_x = 72; t.pos.sub_y = 24; break;
                case 1: case 9: t.pos.sub_x = 24; t.pos.sub_y = 72; break;
                case 2: case 0xA: t.pos.sub_x = 72; t.pos.sub_y = 72; break;
                case 3: case 0xB: t.pos.sub_x = 24; t.pos.sub_y = 24; break;
                case 0x36: break;
                default:
                    if (t.dx != 0) t.pos.sub_x = t.dx <= 0 ? 72 : 24;
                    else t.pos.sub_y = t.dy <= 0 ? 72 : 24;
                    break;
            }
        }
        to = t.pos;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 0x5F5BE0 Route_arrivalOrOppositeLane
// ---------------------------------------------------------------------------

bool CarPlanner::arrival(CarPos& probe, const CarPos& to) const {
    if (to.x == probe.x && to.y == probe.y) {
        probe = to;   // the target Pos6, subs included
        return true;
    }
    const bool adjacent = (to.x == probe.x && std::abs(probe.y - to.y) == 1) ||
                          (to.y == probe.y && std::abs(probe.x - to.x) == 1);
    if (!adjacent) return false;
    if (in_avenue_col(probe.x) || in_avenue_row(probe.y) || in_avenue_col(to.x) ||
        in_avenue_row(to.y))
        return false;
    const Cell* a = street(probe.x, probe.y);
    if (!a || a->type != 0) return false;
    const Cell* b = street(to.x, to.y);
    const auto dest_is = [&](std::uint8_t s1, std::uint8_t s2) {
        return b && b->type == 0 && (b->shape == s1 || b->shape == s2);
    };
    switch (a->shape) {
        case 0: case 8: return dest_is(1, 9);
        case 1: case 9: return dest_is(0, 8);
        case 2: case 0xA: return dest_is(3, 0xB);
        case 3: case 0xB: return dest_is(2, 0xA);
        default: return false;
    }
}

// ---------------------------------------------------------------------------
// 0x5F6880 Route_bfsSearch: a FIFO flood of straight rays
// ---------------------------------------------------------------------------

bool CarPlanner::flood(const CarPos& from, const CarPos& to, std::int8_t& io_dx,
                       std::int8_t& io_dy, bool a6, std::vector<CarRouteNode>& list) {
    last_flood_passes = 0;
    last_flood_found = false;
    last_flood_pops = 0;
    if (io_dx == 0 && io_dy == 0) return false;   // reduction (header)
    const int W = fine_w(), H = fine_h();
    const std::size_t cells = static_cast<std::size_t>(W) * static_cast<std::size_t>(H);
    for (;;) {
        ++last_flood_passes;
        // LABEL_1: the window, +-25 around both ends, opened to the river band
        // when either end lies on a bank (0x606540 = +1 / -1).
        const int xmin = std::min(from.x, to.x) - 25, xmax = std::max(from.x, to.x) + 25;
        int ymin = std::min(from.y, to.y) - 25, ymax = std::max(from.y, to.y) + 25;
        const int s_from = rc_.side(from.x, from.y), s_to = rc_.side(to.x, to.y);
        if (s_from == 1 || s_to == 1) ymax = std::max(rc_.band_bottom + 5, ymax);
        if (s_from == -1 || s_to == -1) ymin = std::min(rc_.band_top - 5, ymin);
        // Clear the ring and the four bitmaps.
        ring_.clear();
        seen_h_.assign(cells, 0);
        seen_v_.assign(cells, 0);
        const auto idx = [&](int x, int y) {
            return static_cast<std::size_t>(y) * static_cast<std::size_t>(W) +
                   static_cast<std::size_t>(x);
        };
        // 0x5F7980: per axis, the first visit sets level 1, the next level 2.
        const auto mark = [&](int x, int y, int dx, int dy) {
            if (x < 0 || y < 0 || x >= W || y >= H) return;
            if (dx != 0) {
                std::uint8_t& s = seen_h_[idx(x, y)];
                if (s < 2) ++s;
            } else if (dy != 0) {
                std::uint8_t& s = seen_v_[idx(x, y)];
                if (s < 2) ++s;
            }
        };
        bool overflow = false;
        const auto push = [&](int x, int y, int dx, int dy, int parent) {
            if (static_cast<int>(ring_.size()) >= kRingSize) {   // reduction (header)
                overflow = true;
                return;
            }
            FloodEntry e;
            e.x = x;
            e.y = y;
            e.dx = static_cast<std::int8_t>(dx);
            e.dy = static_cast<std::int8_t>(dy);
            e.parent = parent;
            ring_.push_back(e);
            mark(x, y, dx, dy);
        };
        // Entry 0 = the seed; the two lane-change seeds take entry 0 as parent
        // (005F6880.txt:130-171).
        push(from.x, from.y, io_dx, io_dy, -1);
        if (io_dx != 0) {
            if (io_dx < 0 && from.sub_x == 72) push(from.x, from.y, 0, -1, 0);
            else if (io_dx > 0 && from.sub_x == 24) push(from.x, from.y, 0, 1, 0);
        } else if (io_dy != 0) {
            if (io_dy < 0 && from.sub_y == 72) push(from.x, from.y, 1, 0, 0);
            else if (io_dy > 0 && from.sub_y == 24) push(from.x, from.y, -1, 0, 0);
        }
        int head = 0;
        bool carry = a6;   // v43: only the first popped entry carries a6 into v52
        int found_entry = -1;
        CarPos probe;      // v61 / v62 (ctor: subs 48)
        while (found_entry < 0 && !overflow) {
            if (head == static_cast<int>(ring_.size())) break;   // dry
            const int ei = head;
            if (++head >= kRingSize) head = 0;   // only the pop index wraps
            ++last_flood_pops;
            const FloodEntry e = ring_[static_cast<std::size_t>(ei)];
            int x = e.x, y = e.y;
            bool v52 = carry;
            carry = false;
            for (;;) {
                x += e.dx;
                y += e.dy;
                // Map bounds (signed 0..199 / 0..159 in retail), then the window.
                if (x < 0 || x >= W || y < 0 || y >= H) break;
                if (x < xmin || x >= xmax || y < ymin || y >= ymax) break;
                // Arrival before the cell test: a ray reaches a target on any cell.
                probe.x = x;
                probe.y = y;
                if (arrival(probe, to)) {
                    found_entry = ei;
                    break;
                }
                // Both levels of the ray's axis set: the ray ends.
                if (e.dx != 0 ? seen_h_[idx(x, y)] >= 2 : (e.dy != 0 && seen_v_[idx(x, y)] >= 2))
                    break;
                mark(x, y, e.dx, e.dy);
                const Cell* c = street(x, y);
                if (!c || c->type != 0 || c->shape == 20 || c->shape == 41 || c->shape >= 0x38)
                    break;
                // At most one turn per stepped cell, by x%5 / y%5 in or out of an
                // avenue record (005F6880.txt:289-375). v52 = 0 on a ray's first
                // cell: only the turn its own direction allows.
                const int rx = x % 5, ry = y % 5;
                if (e.dx == 0) {
                    if (!in_avenue_row(y)) {
                        if (ry == 0) {
                            if (v52 || e.dy == -1) push(x, y, 1, 0, ei);
                        } else if (ry == 4) {
                            if (v52 || e.dy == 1) push(x, y, -1, 0, ei);
                        }
                    } else if (ry >= 2) {
                        if (ry > 2 && (v52 || e.dy == -1)) push(x, y, 1, 0, ei);
                    } else if (v52 || e.dy == 1) {
                        push(x, y, -1, 0, ei);
                    }
                } else {
                    if (in_avenue_col(x)) {
                        if (rx >= 2) {
                            if (rx > 2 && (v52 || e.dx == -1)) push(x, y, 0, -1, ei);
                        } else if (v52 || e.dx == 1) {
                            push(x, y, 0, 1, ei);
                        }
                    } else if (rx != 0) {
                        if (rx == 4 && (v52 || e.dx == 1)) push(x, y, 0, 1, ei);
                    } else if (v52 || e.dx == -1) {
                        push(x, y, 0, -1, ei);
                    }
                }
                if (overflow) break;
                v52 = true;
            }
        }
        if (found_entry >= 0) {
            // Back-walk (005F6880.txt:382-489): one node per direction change, at
            // the start of the next ray (the arrival probe first), with this
            // entry's heading; *a4 / *a5 = the arrival ray's heading. Nodes
            // splice after the list's tail in travel order.
            std::vector<CarRouteNode> rev;
            CarPos p = probe;
            for (int cur = found_entry; cur >= 0;
                 cur = ring_[static_cast<std::size_t>(cur)].parent) {
                const FloodEntry& en = ring_[static_cast<std::size_t>(cur)];
                if (rev.empty()) {
                    io_dx = en.dx;
                    io_dy = en.dy;
                }
                if (rev.empty() || rev.back().dx != en.dx || rev.back().dy != en.dy) {
                    CarRouteNode n;
                    n.kind = 0;
                    n.pos = p;
                    n.dx = en.dx;
                    n.dy = en.dy;
                    rev.push_back(n);
                }
                p.x = en.x;   // the subs stay the probe's (v62)
                p.y = en.y;
            }
            list.insert(list.end(), rev.rbegin(), rev.rend());
            last_flood_found = true;
            return true;
        }
        if (overflow) return false;
        if (a6) return false;   // the a6 = 1 pass ran dry: stop (header)
        a6 = true;              // `a6 = 1; goto LABEL_1`
    }
}

// ---------------------------------------------------------------------------
// 0x5F4DC0 Route_posInStreetBand, 0x5F4CB0, 0x5F46C0 Route_scanForTurn
// ---------------------------------------------------------------------------

bool CarPlanner::in_river_band(const CarPos& p) const {
    if (p.x < 0) return false;
    const auto bc = static_cast<std::size_t>(p.x / 5);
    if (bc >= rc_.row.size()) return false;
    int lo = rc_.row[bc];
    int hi = lo + rc_.delta[bc];
    if (hi < lo) std::swap(lo, hi);
    bool above = false, below = false;
    for (int i = 0; i < 4; ++i) {
        if (g_.avenue_row(i) - lo == -1) above = true;
        if (g_.avenue_row(i) - hi == 1) below = true;
    }
    const int top = 5 * lo - (above ? 1 : 0);
    const int bot = 5 * hi + (below ? 5 : 4);
    return top <= p.y && bot >= p.y;
}

bool CarPlanner::corner_exit_blocks(const CarPos& p, int dx, int dy, int want_x,
                                    int want_y) const {
    const Cell* c = street(p.x, p.y);
    if (!c || c->type != 0) return true;
    if ((c->attr & 2u) == 0) return true;
    const std::uint8_t s = c->shape;
    if (dx != 0) {
        if (dx <= 0) return want_y <= 0 ? s == 19 : s == 16;
        return want_y <= 0 ? s == 18 : s == 17;
    }
    if (dy <= 0) return want_x <= 0 ? s == 19 : s == 18;
    return want_x <= 0 ? s == 16 : s == 17;
}

bool CarPlanner::scan_for_turn(const CarPos& a1, const CarPos& a2, int a3, int a4,
                               bool force) const {
    if ((a3 != 0 && a4 != 0) || a3 == a4) return false;
    bool found = false;   // v11
    bool first = true;    // v12
    bool term = false;    // v5 (the last cell only)
    int x = a1.x, y = a1.y;
    bool more = false;    // v6
    do {
        term = false;
        more = false;
        const Cell* c = street(x, y);
        if (!c || c->type != 0) return false;
        const bool at_dest = a2.x == x && a2.y == y;
        // Unforced, a cell on the river (0x606540 == 0) ends the scan.
        if ((force || rc_.side(x, y) != 0) && (c->attr & 2u) != 0) {
            const std::uint8_t s = c->shape;
            const auto through = [&]() {   // shapes the first cell may carry
                if (first) more = true;
            };
            const auto onto = [&]() {      // the direction's own lane / corners
                if (first) more = true;
                else found = true;
            };
            const auto terminal = [&]() {  // the boulevard cells: scan on to the target
                term = true;
                if (at_dest) found = true;
                else more = true;
            };
            if (a3 != 0) {
                if (a3 <= 0) {   // west
                    switch (s) {
                        case 1: case 9: case 0x12: through(); break;
                        case 2: case 6: case 7: case 0xA: case 0xE: case 0xF: onto(); break;
                        case 0x13:
                            if (!first && a1.x == a2.x && a2.y > a1.y) found = true;
                            break;
                        case 0x26: case 0x36: case 0x37: terminal(); break;
                        default: break;
                    }
                } else {         // east
                    switch (s) {
                        case 0: case 8: case 0x10: through(); break;
                        case 3: case 4: case 5: case 0xB: case 0xC: case 0xD: onto(); break;
                        case 0x11:
                            if (!first && a1.x == a2.x && a2.y < a1.y) found = true;
                            break;
                        case 0x26: case 0x36: case 0x37: terminal(); break;
                        default: break;
                    }
                }
            } else if (a4 <= 0) {   // north
                switch (s) {
                    case 1: case 5: case 6: case 9: case 0xD: case 0xE: onto(); break;
                    case 3: case 0xB: case 0x11: through(); break;
                    case 0x12:
                        if (!first && a2.y == a1.y && a1.x < a2.x) found = true;
                        break;
                    case 0x25: case 0x36: terminal(); break;
                    default: break;
                }
            } else {                // south
                switch (s) {
                    case 0: case 4: case 7: case 8: case 0xC: case 0xF: onto(); break;
                    case 2: case 0xA: case 0x13: through(); break;
                    case 0x10:
                        if (!first && a2.y == a1.y && a1.x < a2.x) found = true;
                        break;
                    case 0x25: case 0x36: terminal(); break;
                    default: break;
                }
            }
        }
        x += a3;
        y += a4;
        if (x < 0 || x >= fine_w() || y < 0 || y >= fine_h()) more = false;
        first = false;
    } while (more);
    // A target reached on a boulevard cell: the lane half must match.
    if (term && found) {
        if (a3 != 0) {
            const int rem = y % 5;
            if (a3 <= 0 ? rem > 2 : rem < 2) return false;
        } else {
            const int rem = x % 5;
            if (a4 <= 0 ? rem < 2 : rem > 2) return false;
        }
    }
    return found;
}

// ---------------------------------------------------------------------------
// 0x5F4E70 Route_traceRoadGreedy
// ---------------------------------------------------------------------------

bool CarPlanner::trace(const CarPos& from, CarPos& to, std::uint8_t kind, int a5, int a6,
                       std::vector<CarRouteNode>& list) {
    last_trace_steps = 0;
    // v81: either end off the river table's banks (0x606540 == 0).
    const bool off_bank = rc_.side(to.x, to.y) == 0 || rc_.side(from.x, from.y) == 0;
    int steps = 0;   // v83
    int ray = 0;     // v91
    int flips = 0;   // v86
    CarRouteNode node;   // v7 / v97
    node.pos = from;
    const int sdx = sgn(to.x - from.x);   // v98 (initial)
    const int sdy = sgn(to.y - from.y);   // HIWORD(v95)
    int want_x = 0, want_y = 0;           // v100 / v99: the next turn's heading
    const bool col_band = in_river_band(from) && in_avenue_col(from.x);
    const CarRouteNode* tail = list.empty() ? nullptr : &list.back();
    bool enter = true;
    if (a5 != 0 || a6 != 0 || (tail && tail->kind == 0)) {
        int h = a5, v = a6;
        if (a5 == 0 && a6 == 0) {
            if (col_band && sdx != 0) {
                h = 0;
                v = from.x % 5 >= 2 ? -1 : 1;
            } else if (!col_band && sdx != 0) {   // LABEL_64
                h = tail->dx;
                v = tail->dy;
            } else {
                h = 0;
                v = sdy;
            }
        }
        // LABEL_69
        if (h != 0) {
            node.dx = static_cast<std::int8_t>(h);
            node.dy = 0;
            want_x = 0;
            want_y = sdy;
        } else {
            node.dx = 0;
            node.dy = static_cast<std::int8_t>(v);
            want_x = sdx;
            want_y = 0;
        }
    } else {
        bool set = false;
        if (col_band && sdx != 0) {
            node.dx = 0;
            node.dy = static_cast<std::int8_t>(from.x % 5 >= 2 ? -1 : 1);
            want_x = 0;
            want_y = sdy;
            set = true;
        } else if (!col_band && sdx != 0) {   // LABEL_30
            set = true;
            if (scan_for_turn(from, to, sdx, 0, true)) {
                node.dx = static_cast<std::int8_t>(sdx);
                node.dy = 0;
                want_x = 0;
                want_y = sdy;
            } else if (sdy != 0) {
                if (scan_for_turn(from, to, 0, sdy, true)) {   // LABEL_39
                    node.dx = 0;
                    node.dy = static_cast<std::int8_t>(sdy);
                    want_y = 0;
                    want_x = sdx;
                } else if (!scan_for_turn(from, to, -sdx, 0, true)) {
                    node.dx = 0;
                    node.dy = static_cast<std::int8_t>(-sdy);
                    want_y = 0;
                    want_x = sdx;
                } else {
                    node.dx = static_cast<std::int8_t>(-sdx);
                    node.dy = 0;
                    want_x = 0;
                    want_y = rc_.side(from.x, from.y);
                }
            } else if (!scan_for_turn(from, to, -sdx, 0, true)) {
                node.dx = 0;
                node.dy = static_cast<std::int8_t>(scan_for_turn(from, to, 0, 1, true) ? 1 : -1);
                want_y = 0;
                want_x = sdx;
            } else {
                node.dx = static_cast<std::int8_t>(-sdx);
                node.dy = 0;
                want_x = 0;
                want_y = rc_.side(from.x, from.y);
            }
        }
        if (!set) {
            if (sdy != 0) {
                if (!scan_for_turn(from, to, 0, sdy, true)) {
                    if (scan_for_turn(from, to, 0, -sdy, true)) {
                        node.dx = 0;
                        node.dy = static_cast<std::int8_t>(-sdy);
                        want_y = 0;
                        want_x = sdx;
                    } else {
                        node.dx = static_cast<std::int8_t>(scan_for_turn(from, to, 1, 0, true) ? 1 : -1);
                        node.dy = 0;
                        want_x = 0;
                        want_y = rc_.side(from.x, from.y);
                    }
                } else {   // LABEL_39
                    node.dx = 0;
                    node.dy = static_cast<std::int8_t>(sdy);
                    want_y = 0;
                    want_x = sdx;
                }
            } else {
                enter = false;   // the same cell: no nodes, return 1
            }
        }
    }
    if (!enter) return true;

    bool arrived = false;   // v95
    for (;;) {
        // LABEL_73's inner loop: one ray from the node's position.
        bool have_prev = false, have_cand = false;   // v84 / v88 != -1
        int prev_x = -1, prev_y = -1, cand_x = -1, cand_y = -1;
        int s = sdx;            // v98 as the ray last set it
        bool turn = false;      // v90
        bool blocked = false;   // v92
        bool retry_flip = false, retry_same = false;   // v82 / v87
        CarPos probe = node.pos;   // v93 / v94
        if (from.x == node.pos.x && from.y == node.pos.y)
            ray = (in_river_band(from) && in_avenue_col(from.x)) ? 0 : 1;
        do {
            if (blocked || arrived) break;
            if (steps > kTraceCap) {
                last_trace_steps = steps;
                return false;
            }
            ++steps;
            if (arrival(probe, to)) {
                to = probe;
                arrived = true;
            } else if (probe.x >= 0 && probe.x < fine_w() && probe.y >= 0 && probe.y < fine_h() &&
                       (off_bank || rc_.side(probe.x, probe.y) != 0)) {
                if (scan_for_turn(probe, to, want_x, want_y, true) && ray > 1) {
                    const bool next_x = node.dx != 0 && cand_x + node.dx == probe.x && to.x != probe.x;
                    const bool next_y = node.dy != 0 && cand_y + node.dy == probe.y && to.y != probe.y;
                    if (!have_cand || (!next_x && !next_y)) {
                        // A turn point: keep it and the one before; past the
                        // target's coordinate on this axis, turn.
                        have_prev = have_cand;
                        prev_x = cand_x;
                        prev_y = cand_y;
                        have_cand = true;
                        cand_x = probe.x;
                        cand_y = probe.y;
                        if (node.dx != 0) s = sgn(to.x - probe.x);
                        else if (node.dy != 0) s = sgn(to.y - probe.y);
                        else s = 0;
                        const int axis = node.dx + node.dy;
                        if (s != axis && s != 0) turn = true;
                    }
                } else {
                    blocked = corner_exit_blocks(probe, node.dx, node.dy, want_x, want_y);
                }
            } else {
                blocked = true;
            }
            probe.x += node.dx;
            probe.y += node.dy;
            ++ray;
        } while (!turn);
        ray = 0;
        if (arrived) {
            node.kind = kind;
            node.pos = to;
            append_dedup(list, node);
            last_trace_steps = steps;
            return true;
        }
        if (turn) {
            // The turn at the candidate before the overshoot, else this one.
            const bool use_prev = s != 0 && have_prev;
            node.pos.x = use_prev ? prev_x : cand_x;
            node.pos.y = use_prev ? prev_y : cand_y;
            append_dedup(list, node);
        } else if (blocked) {
            if (!have_cand) {
                // No turn point on the ray: flip the wanted turn (twice at most),
                // or pick one, and run the ray again.
                if (want_x != 0 || want_y != 0) {
                    if (flips >= 2) {
                        retry_flip = true;
                    } else {
                        want_x = -want_x;
                        want_y = -want_y;
                        ++flips;
                    }
                } else if (node.dx != 0) {
                    want_y = rc_.side(node.pos.x, node.pos.y);
                } else if (node.dy <= 0) {
                    want_x = 1;
                } else {
                    want_x = -1;
                }
                retry_same = true;
            } else {
                node.pos.x = cand_x;
                node.pos.y = cand_y;
                append_dedup(list, node);
            }
        }
        // LABEL_160
        if (retry_flip) {
            ray = 1;
            continue;
        }
        if (retry_same) continue;
        CarRouteNode next;
        next.pos = node.pos;
        const int ex = sgn(to.x - next.pos.x), ey = sgn(to.y - next.pos.y);
        if (node.dx != 0) {
            next.dx = 0;
            next.dy = static_cast<std::int8_t>(want_y);
            want_y = 0;
            want_x = ex;
        } else {
            next.dx = static_cast<std::int8_t>(want_x);
            next.dy = 0;
            want_x = 0;
            want_y = ey;
        }
        flips = (want_x != 0 || want_y != 0) ? 1 : 0;
        node = next;
    }
}

// ---------------------------------------------------------------------------
// 0x5F26D0 the bridge waypoint (misnamed Rail_FindBoardingPoint)
// ---------------------------------------------------------------------------

bool CarPlanner::bridge_waypoint(const CarPos& a, const CarPos& b, CarPos& out) const {
    out = CarPos{};
    const int W = static_cast<int>(g_.width());
    const int fb = a.x / 5, tb = b.x / 5;
    const auto is_rec = [&](int c) {
        for (int i = 0; i < 4; ++i)
            if (g_.avenue_col(i) == c) return true;
        return false;
    };
    int west = -1, east = -1;   // v19 / v18
    if (is_rec(fb)) {
        west = east = fb;
    } else {
        // Outward: west first (to column -1), then east (to the map width).
        for (int q = fb - 1;; --q) {
            if (is_rec(q)) {
                west = q;
                break;
            }
            if (q < 0) break;
        }
        for (int q = fb + 1;; ++q) {
            if (is_rec(q)) {
                east = q;
                break;
            }
            if (q < 0 || W <= q) break;
        }
    }
    if (west >= 0 && east >= 0) {
        const int ce = std::abs(east - fb) + std::abs(east - tb);
        const int cw = std::abs(west - fb) + std::abs(west - tb);
        if (ce < cw) west = -1;
        else east = -1;
    }
    const int c = west >= 0 ? west : east;
    if (c < 0) return false;
    const auto ci = static_cast<std::size_t>(c);
    const int river_row = ci < rc_.row.size() ? rc_.row[ci] : static_cast<int>(g_.height());
    out.sub_y = 48;
    out.y = 5 * river_row + 2;
    const int sa = rc_.side(a.x, a.y), sb = rc_.side(b.x, b.y);
    // An end inside the column on its own lane half: the waypoint keeps its x.
    if (a.x / 5 == c) {
        out.x = a.x;
        if (sa < 0 && a.x % 5 < 2) return true;
        if (sa > 0 && a.x % 5 > 2) return true;
    }
    if (b.x / 5 == c) {
        out.x = b.x;
        if (sb < 0 && b.x % 5 > 2) return true;
        if (sb > 0 && b.x % 5 < 2) return true;
    }
    // The band half: x%5 1 southbound (from the north bank), 3 northbound.
    int lane = 3;
    if (sa > 0) lane = 3;
    else if (sa < 0) lane = 1;
    else if (sb > 0) lane = 1;
    else if (sb < 0) lane = 3;
    else lane = (a.x % 5 >= 2 && (a.x % 5 != 2 || a.sub_x >= 48)) ? 1 : 3;
    out.x = 5 * c + lane;
    out.sub_x = 48;
    return true;
}

// ---------------------------------------------------------------------------
// Cells
// ---------------------------------------------------------------------------

void CarPlanner::expand_cells(int from_col, int from_row, const std::vector<CarRouteNode>& list,
                              std::vector<std::pair<int, int>>& cells) {
    cells.clear();
    int x = from_col, y = from_row;
    cells.emplace_back(x, y);
    const auto walk_x = [&](int tx) {
        while (x != tx) {
            x += x < tx ? 1 : -1;
            cells.emplace_back(x, y);
        }
    };
    const auto walk_y = [&](int ty) {
        while (y != ty) {
            y += y < ty ? 1 : -1;
            cells.emplace_back(x, y);
        }
    };
    for (const CarRouteNode& n : list) {
        if (n.dy != 0 && n.dx == 0) {
            walk_y(n.pos.y);
            walk_x(n.pos.x);
        } else {
            walk_x(n.pos.x);
            walk_y(n.pos.y);
        }
    }
}

// ---------------------------------------------------------------------------
// Shared target-resolve pieces
// ---------------------------------------------------------------------------

void spiral_first_step(std::uint8_t facing, const Cell* car_cell, IRng& rng, int& dx, int& dy) {
    dx = 0;
    dy = 0;
    switch (facing) {
        case 0: dy = -1; return;
        case 4: dx = 1; return;
        case 8: dy = 1; return;
        case 12: dx = -1; return;
        default: break;
    }
    switch (car_cell ? car_cell->shape : 0xFF) {
        case 0: case 8: dy = 1; return;
        case 1: case 9: dy = -1; return;
        case 2: case 0xA: dx = 1; return;
        case 3: case 0xB: dx = -1; return;
        default: break;
    }
    if ((rng.next_u32() & 1u) != 0)                       // rand(0x2F5)
        dx = (rng.next_u32() & 1u) != 0 ? 1 : -1;         // rand(0x2F6)
    else
        dy = (rng.next_u32() & 1u) != 0 ? 1 : -1;         // rand(0x2F7)
}

void lane_point_607b10(const CityGrid& grid, CarPos& p, IRng& rng) {
    p.sub_x = (rng.next_u32() & 1u) == 0 ? 72 : 24;   // rand(0x275)
    p.sub_y = (rng.next_u32() & 1u) == 0 ? 72 : 24;   // rand(0x276)
    const auto at = [&](int x, int y) -> const Cell* {
        if (x < 0 || y < 0) return nullptr;
        return grid.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    };
    const Cell* c = at(p.x, p.y);
    if (!c || c->type != 0) return;
    if (c->shape == 20) {
        int k = static_cast<int>(rng.next_u32() & 3u);          // rand(0x277)
        const int turn = (rng.next_u32() & 1u) != 0 ? 1 : -1;   // rand(0x278)
        const int W5 = static_cast<int>(grid.fine_width()), H5 = static_cast<int>(grid.fine_height());
        bool moved = false;
        for (int i = 0; i < 4 && !moved; ++i) {
            if (k < 0) k += 4;
            else if (k > 3) k -= 4;
            static constexpr int kDx[4] = {1, 0, -1, 0};
            static constexpr int kDy[4] = {0, 1, 0, -1};
            const int nx = p.x + kDx[k], ny = p.y + kDy[k];
            if (nx >= 5 && W5 - 5 > nx && ny >= 5 && H5 - 5 > ny) {
                const Cell* n = at(nx, ny);
                if (n && n->type == 0 && (n->attr & 2u) != 0) {
                    switch (n->shape) {
                        case 0: case 1: case 2: case 3: case 8: case 9: case 0xA: case 0xB:
                            p.x = nx;
                            p.y = ny;
                            c = n;
                            moved = true;
                            break;
                        default: break;
                    }
                }
            }
            k += turn;
        }
    }
    switch (c->shape) {
        case 0: case 8: p.sub_x = 72; p.sub_y = 24; break;
        case 1: case 9: p.sub_x = 24; p.sub_y = 72; break;
        case 2: case 0xA: p.sub_x = 72; p.sub_y = 72; break;
        case 3: case 0xB: p.sub_x = 24; p.sub_y = 24; break;
        default: break;
    }
}

void route_start_heading(const Cell* car_cell, std::uint8_t facing, CarPos& from, int& dx,
                         int& dy) {
    const auto pull = [](std::uint8_t v) -> std::uint8_t { return v >= 48 ? 72 : 24; };
    switch (car_cell ? car_cell->shape : 0xFF) {
        case 0: case 8: dx = 0; dy = 1; from.sub_x = 72; return;
        case 1: case 9: dx = 0; dy = -1; from.sub_x = 24; return;
        case 2: case 0xA: dx = -1; dy = 0; from.sub_y = 72; return;
        case 3: case 0xB: dx = 1; dy = 0; from.sub_y = 24; return;
        default: break;
    }
    constexpr int n = 16;   // the car models' facing count (+0x48 -> byte 0)
    if (facing == 0) {
        dx = 0;
        dy = -1;
        from.sub_x = pull(from.sub_x);
    } else if (facing == n / 4) {
        dx = 1;
        dy = 0;
        from.sub_y = pull(from.sub_y);
    } else if (facing == n / 2) {
        dx = 0;
        dy = 1;
        from.sub_x = pull(from.sub_x);
    } else if (facing == 3 * n / 4) {
        dx = -1;
        dy = 0;
        from.sub_y = pull(from.sub_y);
    } else {
        dx = 0;
        dy = 0;
        from.sub_x = pull(from.sub_x);
        from.sub_y = pull(from.sub_y);
    }
}

}  // namespace goc::core
