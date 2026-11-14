// 0x4917D0 GroupTime, 0x5679E0 order time, 0x492E80 / 0x413A50
// "only this much" (see group_time.h for the decoded contract).
#include "core/orders/group_time.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace goc::core {

namespace {

int crime_time_of(const OrderTimeEnv& env, OrderKind k) {
    const auto row = static_cast<std::size_t>(k);
    if (env.crimes && row < env.crimes->size()) return (*env.crimes)[row].order_time;
    return 0;
}

// The point-travel term of 0x5679E0 (LABEL_24 / LABEL_49 / LABEL_50): by car
// 16 per fine cell of |dx| + |dy|; on foot 24 with the order-flag bit 4,
// else 48.
int travel(const Order& o, int dx, int dy, bool car) {
    const int ax = std::abs(dx), ay = std::abs(dy);
    if (car) return 16 * ax + 16 * ay;
    if (o.flags & kOrderPlanned) return 24 * ax + 24 * ay;   // (+0xC & 0x10) >> 4
    return 48 * ax + 48 * ay;
}

// The 0x60AD60 ring walk with the 0x567930 visitor: from block (bx, by) find
// the nearest set block of `work` (visit order: the centre, then per ring v
// the 4 axis points, the 8·(v-1) edge points, the 4 corners), clear it, add
// 480·|Δx|/k + 480·|Δy|/k (k = 4 by car, else 2) and move there.
bool tour_step(OrderArea& work, int& bx, int& by, bool car, int& acc) {
    const int k = car ? 4 : 2;
    const int W = 40, H = 32;   // sub_4023B0(40, 32, ...)
    const auto visit = [&](int x, int y) {
        if (!work.test(x, y)) return false;
        const std::size_t i = static_cast<std::size_t>(y) * work.w + static_cast<std::size_t>(x);
        work.bits[i >> 3] = static_cast<std::uint8_t>(work.bits[i >> 3] & ~(0x80u >> (i & 7)));
        acc += 480 * std::abs(x - bx) / k;
        acc += 480 * std::abs(y - by) / k;
        bx = x;
        by = y;
        return true;
    };
    if (visit(bx, by)) return true;
    const int a1 = bx, a2 = by;
    for (int v = 1;; ++v) {
        if (a1 - v < 0 && v + a1 >= W && v + a2 >= H && a2 - v < 0) return false;
        if (visit(a1, a2 + v) || visit(a1, a2 - v) || visit(a1 + v, a2) ||
            visit(a1 - v, a2))
            return true;
        for (int t = 1; t < v; ++t)
            if (visit(a1 + t, a2 + v) || visit(a1 + t, a2 - v) ||
                visit(a1 - t, a2 + v) || visit(a1 - t, a2 - v) ||
                visit(a1 + v, a2 + t) || visit(a1 + v, a2 - t) ||
                visit(a1 - v, a2 + t) || visit(a1 - v, a2 - t))
                return true;
        if (visit(a1 + v, a2 + v) || visit(a1 + v, a2 - v) ||
            visit(a1 - v, a2 + v) || visit(a1 - v, a2 - v))
            return true;
    }
}

// 0x412BE0: the 40x32 block set of a 200x160 cell area (a block is set when
// any of its 25 cells is).
OrderArea blocks_of(const OrderArea& cells) {
    OrderArea b;
    b.resize(40, 32);
    for (int y = 0; y < cells.h; ++y)
        for (int x = 0; x < cells.w; ++x)
            if (cells.test(x, y)) b.set(x / 5, y / 5);
    return b;
}

// The order's block-resolution set for the tour (a one-point record when
// the order carries no picked area, as OrderSystem::seed_area builds it).
OrderArea tour_blocks(const Order& o, bool cell_mode) {
    if (o.area.empty()) {
        OrderArea b;
        b.resize(40, 32);
        if (o.dest_col != 0xFFFF) b.set(o.dest_col / 5, o.dest_row / 5);
        return b;
    }
    if (cell_mode) return blocks_of(o.area);
    return o.area;
}

bool cell_set(const Order& o, int x, int y) {
    if (o.area.empty()) return o.dest_col == x && o.dest_row == y;
    return o.area.test(x, y);
}

// 0x568080: the building masters of class 1..11 among the 8 cells around a
// block's centre (rows/cols 1..3, the centre (2,2) skipped).
int explore_masters(const CityGrid* grid, int bx, int by) {
    if (!grid) return 0;
    int n = 0;
    for (int r = 1; r < 4; ++r)
        for (int c = 1; c < 4; ++c) {
            if (r == 2 && c == 2) continue;
            const int fc = bx * 5 + c, fr = by * 5 + r;
            if (fc < 0 || fr < 0) continue;
            const Cell* cell = grid->at(static_cast<std::uint32_t>(fc),
                                        static_cast<std::uint32_t>(fr));
            if (!cell || cell->type < 1 || cell->type >= 12) continue;
            if (cell->master_col == 0xFFFF ||
                (cell->master_col == fc && cell->master_row == fr))
                ++n;
        }
    return n;
}

const Entity* person_target(const Order& o, const OrderTimeEnv& env) {
    if (!env.entities || o.target_index1 == 0) return nullptr;
    const auto& all = env.entities->all();
    if (o.target_index1 > all.size()) return nullptr;
    return &all[o.target_index1 - 1];
}

// ---- the pass-3 bin-packer (see group_time.h) --------------------

// The 6-byte position {i16 col, i16 row, i8 sub_x, i8 sub_y} (0x606340 init:
// col/row -1, sub 48/48); col -1 = invalid.
struct Pos {
    int col = -1, row = -1;
    int sx = 48, sy = 48;
    bool valid() const { return col != -1; }
};

// 0x60ACF0: the sub-pixel Euclidean distance (96 world px per fine cell).
int pos_dist(const Pos& a, const Pos& b) {
    const long long dx = 96LL * (b.col - a.col) - a.sx + b.sx;
    const long long dy = 96LL * (b.row - a.row) - a.sy + b.sy;
    return static_cast<int>(std::sqrt(static_cast<double>(dx * dx + dy * dy)));
}

// 0x411FF0: the mean set-bit coordinate (unsigned sums / count); false when
// the bitmap is empty (the out words are left alone).
bool area_centre(const OrderArea& a, int& x, int& y) {
    unsigned sx = 0, sy = 0, n = 0;
    for (int yy = 0; yy < a.h; ++yy)
        for (int xx = 0; xx < a.w; ++xx)
            if (a.test(xx, yy)) {
                sx += static_cast<unsigned>(xx);
                sy += static_cast<unsigned>(yy);
                ++n;
            }
    if (n == 0) return false;
    x = static_cast<int>(sx / n);
    y = static_cast<int>(sy / n);
    return true;
}

// The order's cell-resolution selection (0xF/0x13 without a person, 0x12):
// the picked 200x160 set, else the one-point record of its destination.
OrderArea cell_area(const Order& o) {
    if (!o.area.empty() && o.area.w == 200) return o.area;
    OrderArea c;
    c.resize(200, 160);
    if (o.dest_col != 0xFFFF) c.set(o.dest_col, o.dest_row);
    return c;
}

Pos entity_pos(const Entity& e) {
    Pos p;
    p.col = e.fine_col;
    p.row = e.fine_row;
    p.sx = e.sub_x;
    p.sy = e.sub_y;
    return p;
}

// 0x5674D0 (this = order+4): where the order happens.
Pos order_location(const Order& o, const OrderTimeEnv& env) {
    Pos p;   // 0x40253B: (-1, -1), sub 48/48
    const auto dest = [&]() {
        Pos d;
        d.col = o.dest_col == 0xFFFF ? -1 : o.dest_col;
        d.row = o.dest_row == 0xFFFF ? -1 : o.dest_row;
        d.sx = o.dest_sub_x;
        d.sy = o.dest_sub_y;
        return d;
    };
    const auto snapped = [&](Pos q) {   // default arm: 0x608B00, sub 0x3030
        snap_walkable(q.col, q.row, env);
        q.sx = 48;
        q.sy = 48;
        return q;
    };
    switch (static_cast<int>(o.kind)) {
        case 0x00: case 0x01: case 0x02: case 0x06: case 0x08: case 0x09:
        case 0x0D: case 0x10: case 0x11: case 0x15: case 0x19: case 0x1B:
        case 0x1C: case 0x1F:
            return dest();
        case 0x07: case 0x0C: case 0x0E: case 0x17: {   // block centre * 5 + 2
            area_centre(tour_blocks(o, false), p.col, p.row);
            p.col = static_cast<std::int16_t>(5 * p.col + 2);
            p.row = static_cast<std::int16_t>(5 * p.row + 2);
            return snapped(p);
        }
        case 0x0F: case 0x13:
            if (const Entity* t = person_target(o, env)) return entity_pos(*t);
            area_centre(cell_area(o), p.col, p.row);
            return snapped(p);
        case 0x12:
            area_centre(cell_area(o), p.col, p.row);
            return snapped(p);
        case 0x14: case 0x18: case 0x1A:
            if (const Entity* t = person_target(o, env)) return entity_pos(*t);
            return p;   // retail dereferences +0x1C unconditionally
        default:
            return snapped(p);
    }
}

std::uint32_t pick(IRng* rng, std::size_t n) {
    return rng ? rng->below(static_cast<std::uint32_t>(n)) : 0u;
}

// 0x4A3BF0: the recursive arm of the list quicksort. cmp(pivot, e) > 0
// puts e before the pivot's class. Partitions are built by prepending.
template <class T, class Cmp>
void list_sort_rec(std::vector<T>& v, const Cmp& cmp, IRng* rng) {
    const std::size_t pi = pick(rng, v.size());   // rand(0x271) % n
    const T p = v[pi];
    std::vector<T> gt, eq, lt;   // built back to front (prepends)
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i == pi) continue;
        const int c = cmp(p, v[i]);
        (c > 0 ? gt : c < 0 ? lt : eq).push_back(v[i]);
    }
    std::reverse(gt.begin(), gt.end());
    std::reverse(eq.begin(), eq.end());
    std::reverse(lt.begin(), lt.end());
    if (lt.size() <= gt.size())
        lt.insert(lt.begin(), p);
    else
        gt.insert(gt.begin(), p);
    if (gt.size() > 1) list_sort_rec(gt, cmp, rng);
    if (lt.size() > 1) list_sort_rec(lt, cmp, rng);
    v.clear();
    v.insert(v.end(), gt.begin(), gt.end());
    v.insert(v.end(), eq.begin(), eq.end());
    v.insert(v.end(), lt.begin(), lt.end());
}

// 0x4A1FB0 (thunk 0x402B53): the top level — pivot rand(0x272) % n stays
// in the list (it lands in its own equal class); the greater class sorts
// through the 0x4A3BF0 arm, the equal class keeps its prepend order.
template <class T, class Cmp>
void list_sort(std::vector<T>& v, const Cmp& cmp, IRng* rng) {
    if (v.size() < 2) return;
    const T p = v[pick(rng, v.size())];
    std::vector<T> gt, eq, lt;
    for (const T& e : v) {
        const int c = cmp(p, e);
        (c > 0 ? gt : c < 0 ? lt : eq).push_back(e);
    }
    std::reverse(gt.begin(), gt.end());
    std::reverse(eq.begin(), eq.end());
    std::reverse(lt.begin(), lt.end());
    if (gt.size() > 1) list_sort_rec(gt, cmp, rng);
    if (lt.size() > 1) list_sort_rec(lt, cmp, rng);
    v.clear();
    v.insert(v.end(), gt.begin(), gt.end());
    v.insert(v.end(), eq.begin(), eq.end());
    v.insert(v.end(), lt.begin(), lt.end());
}

// One order as the packer sees it: the team record's +0x68 / +0x5C / +0x64.
struct Binned {
    const Order* o = nullptr;
    int seq = 0;      // +0x68 (the booking counter)
    int slots = 1;    // +0x5C
    int dist = 0;     // +0x64
    Pos loc;          // 0x5674D0 (a pure function of the order)
};

// 0x493D10: +0x68 descending.
int cmp_seq(const Binned* p, const Binned* e) {
    if (e->seq <= p->seq) return (e->seq == p->seq) - 1;
    return 1;
}

struct Packer {
    const GroupTimeTeam& team;
    const OrderTimeEnv& env;
    int free = 0;                                  // +0x240
    int rem = 0;                                   // +0x24C
    Pos team_pos;                                  // +0x250 (mutated)
    std::vector<std::vector<const Binned*>> cell;  // +0x248 rows x 24 slots
    std::vector<Pos> row_pos;                      // row record +0x0E

    // 0x499B80: the order's start position.
    Pos start_of(const Binned& b) const {
        const Pos& loc = b.loc;
        const int crew = b.o->crew;
        if (!loc.valid() || free <= crew) return team_pos;
        int best = -1, at = 0;
        for (int k = 0; k < crew; ++k) {
            const int d = pos_dist(row_pos[static_cast<std::size_t>(k)], loc);
            if (d > best) {
                best = d;
                at = k;
            }
        }
        return row_pos[static_cast<std::size_t>(at)];
    }

    // 0x493730: some free cell whose crew rows and slot run stay on the grid.
    bool fits_anywhere(const Binned& b) const {
        for (int s = 0; s < kGroupTimeSlots; ++s)
            for (int r = 0; r < free; ++r) {
                if (cell[static_cast<std::size_t>(r)][static_cast<std::size_t>(s)]) continue;
                if (r + b.o->crew <= free && (b.slots <= 0 || s + b.slots <= kGroupTimeSlots))
                    return true;
            }
        return false;
    }

    // 0x493A30 (this[147] = rem): the rows-left fit first, then crew desc,
    // slots desc, distance asc.
    int cmp_fit(const Binned* p, const Binned* e) const {
        const int pc = p->o->crew, ec = e->o->crew;
        if (pc <= rem && ec > rem) return -1;
        if (pc > rem && ec <= rem) return 1;
        if (ec < pc) return -1;
        if (ec > pc) return 1;
        if (e->slots < p->slots) return -1;
        if (e->slots > p->slots) return 1;
        if (e->dist >= p->dist) return (e->dist <= p->dist) - 1;
        return 1;
    }

    void clear_cells(const Binned* b, int r, int s) {
        for (int j = 0; j < b->o->crew; ++j)
            for (int q = 0; q < b->slots; ++q)
                if (s + q < kGroupTimeSlots) {
                    auto& c = cell[static_cast<std::size_t>(r + j)][static_cast<std::size_t>(s + q)];
                    if (c == b) c = nullptr;
                }
    }

    // 0x493230.
    int pack(std::vector<Binned*>& list) {
        list_sort(list, cmp_seq, env.rng);
        for (int s = 0; s < kGroupTimeSlots && !list.empty(); ++s) {
            for (int r = 0; r < free && !list.empty(); ++r) {
                if (cell[static_cast<std::size_t>(r)][static_cast<std::size_t>(s)]) continue;
                rem = free - r;
                for (int k = 0; k < rem; ++k) {
                    Pos& rp = row_pos[static_cast<std::size_t>(k)];
                    rp = team_pos;
                    if (s >= 2) {   // s == 1: the dec-to-zero quirk keeps +0x250
                        const Binned* prev = cell[static_cast<std::size_t>(r + k)]
                                                 [static_cast<std::size_t>(s - 1)];
                        if (prev) {
                            if (prev->loc.valid()) rp = prev->loc;
                        }
                    }
                }
                for (Binned* b : list) {
                    team_pos = start_of(*b);
                    b->dist = b->loc.valid() ? pos_dist(team_pos, b->loc) : 0;
                    const int t = order_time_cost(*b->o, team_pos.col, team_pos.row,
                                                  team.car, env);
                    b->slots = t / kGroupTimeSlotMs + 1;
                }
                list_sort(list, [this](const Binned* p, const Binned* e) {
                    return cmp_fit(p, e);
                }, env.rng);
                bool placed = false, skipped = false;
                for (std::size_t i = 0; i < list.size() && !placed; ++i) {
                    Binned* b = list[i];
                    const int crew = b->o->crew;
                    if (crew + r > free) {
                        if (r > 0) skipped = true;
                        continue;
                    }
                    for (int j = 0; j < crew; ++j)
                        for (int q = 0; q < b->slots; ++q) {
                            if (s + q >= kGroupTimeSlots) return kRefusalNotEnoughTime;
                            cell[static_cast<std::size_t>(r + j)][static_cast<std::size_t>(s + q)] = b;
                        }
                    bool all = true;
                    for (const Binned* other : list)
                        if (other != b && !fits_anywhere(*other)) all = false;
                    if (all) {
                        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                        r += crew - 1;
                        placed = true;
                    } else {
                        clear_cells(b, r, s);
                    }
                }
                if (!placed && !skipped) return kRefusalNotEnoughTime;
            }
        }
        return list.empty() ? 0 : kRefusalNotEnoughPeople;
    }
};

}  // namespace

bool snap_walkable(int& col, int& row, const OrderTimeEnv& env) {
    if (!env.walkable) return false;
    const int x = col, y = row;
    const auto hit = [&](int c, int r) {
        if (!env.walkable(c, r)) return false;
        col = c;
        row = r;
        return true;
    };
    for (int v = 0;; ++v) {
        if (x - v < 0 && x + v >= 200 && y + v >= 160 && y - v < 0) return false;
        if (hit(x, y + v) || hit(x, y - v) || hit(x + v, y) || hit(x - v, y)) return true;
        for (int t = 1; t < v; ++t)
            if (hit(x + t, y + v) || hit(x + t, y - v) || hit(x - t, y + v) ||
                hit(x - t, y - v) || hit(x + v, y + t) || hit(x + v, y - t) ||
                hit(x - v, y + t) || hit(x - v, y - t))
                return true;
        if (hit(x + v, y + v) || hit(x + v, y - v) || hit(x - v, y + v) ||
            hit(x - v, y - v))
            return true;
    }
}

int order_time_cost(const Order& o, int from_col, int from_row, bool car,
                    const OrderTimeEnv& env) {
    const int ct = crime_time_of(env, o.kind);   // city+0x16F8 + 32·kind
    const int k = static_cast<int>(o.kind);
    const auto dest_travel = [&]() {
        if (o.dest_col == 0xFFFF) return 0;
        return travel(o, static_cast<int>(o.dest_col) - from_col,
                      static_cast<int>(o.dest_row) - from_row, car);
    };
    switch (k) {
        case 0x00: {   // GoTo: the whole budget, or -1 out of reach
            const int t = dest_travel();
            return t <= kGroupTimeBudget ? kGroupTimeBudget : -1;
        }
        case 0x07:   // Collect: per visited block CT + 400
        case 0x0C: { // Explore: per block masters·(CT + 200) + 200
            OrderArea work = tour_blocks(o, false);
            int bx = from_col / 5, by = from_row / 5;
            int acc = 0;
            while (work.count() > 0) {
                if (!tour_step(work, bx, by, car, acc)) break;
                if (k == 0x07)
                    acc += ct + 400;
                else
                    acc += explore_masters(env.grid, bx, by) * (ct + 200) + 200;
            }
            return acc;
        }
        case 0x0F:   // Recruit / Intimidate: a person target travels there,
        case 0x13:   // else the cell-area tour
        case 0x12: { // Extort: always the cell-area tour
            if (k != 0x12) {
                if (const Entity* p = person_target(o, env))
                    return ct + travel(o, static_cast<int>(p->fine_col) - from_col,
                                       static_cast<int>(p->fine_row) - from_row,
                                       car);
                if (o.target_id != 0) return ct + dest_travel();
            }
            OrderArea work = tour_blocks(o, true);
            int bx = from_col / 5, by = from_row / 5;
            int acc = 0;
            const int per = ct + (k == 0x12 ? 260 : 240);
            while (work.count() > 0) {
                if (!tour_step(work, bx, by, car, acc)) break;
                int cells = 0;
                for (int i = 0; i < 5; ++i)
                    for (int j = 0; j < 5; ++j)
                        if (cell_set(o, bx * 5 + i, by * 5 + j)) ++cells;
                acc += cells * per + 200;
            }
            return acc;
        }
        case 0x11: {   // BribePerson: travel to the target's position
            if (const Entity* p = person_target(o, env))
                return ct + travel(o, static_cast<int>(p->fine_col) - from_col,
                                   static_cast<int>(p->fine_row) - from_row, car);
            return ct + dest_travel();
        }
        case 0x08: case 0x0A: case 0x15: case 0x19: case 0x1B: case 0x1C:
        case 0x1F:
            return ct + dest_travel();
        default:   // the crime time alone
            return ct;
    }
}

void collect_tour_fill(Order& o, OrderArea& work, int from_col, int from_row,
                       const OrderTimeEnv& env) {
    int x = from_col, y = from_row;
    while (work.count() > 0) {
        OrderArea left = work;
        int acc = 0;
        if (!tour_step(left, x, y, false, acc)) break;
        o.area.set(x, y);
        if (order_time_cost(o, from_col, from_row, false, env) > kGroupTimeBudget) {
            o.area.clear_bit(x, y);
            break;
        }
        work.clear_bit(x, y);
    }
    int cx = 0, cy = 0;
    if (area_centre(o.area, cx, cy)) {
        o.dest_col = static_cast<std::uint16_t>(5 * cx + 2);
        o.dest_row = static_cast<std::uint16_t>(5 * cy + 2);
    }
}

int group_time_check(const GroupTimeTeam& team, const OrderTimeEnv& env) {
    long long money = team.others_money;
    int bombs_used = 0;
    int whole_week_crew = 0;
    // The team list sorted by +0x68 (L193: the newest booking first).
    std::vector<Binned> recs(team.orders.size());
    std::vector<Binned*> sorted;
    for (std::size_t i = 0; i < team.orders.size(); ++i) {
        recs[i].o = team.orders[i];
        recs[i].seq = static_cast<int>(i);
        recs[i].loc = order_location(*team.orders[i], env);
        sorted.push_back(&recs[i]);
    }
    list_sort(sorted, cmp_seq, env.rng);
    // The four bin lists (@0x491B41, packed in this order).
    std::vector<Binned*> bins[4];
    for (Binned* b : sorted) {
        const Order& o = *b->o;
        if (o.crew == 0) return kRefusalNotEnoughPeople;   // @0x491CF1
        switch (o.kind) {
            case OrderKind::BuyPremises: case OrderKind::DeliverMoney:
            case OrderKind::SetUpBusiness: case OrderKind::BribePerson:
                money += o.money;
                if (team.cash < money) return kRefusalNotEnoughMoney;   // -7
                break;
            case OrderKind::Ambush: case OrderKind::KillPerson:
                if (!team.ai_gang && static_cast<int>(o.crew) > team.guns)
                    return kRefusalNotEnoughGuns;   // -12
                break;
            case OrderKind::BombBusiness:
                ++bombs_used;   // team +0x19C
                if (team.bombs < bombs_used) return kRefusalNotEnoughBombs;   // -6
                break;
            default:
                break;
        }
        if (o.kind == OrderKind::AdjustProtection) continue;
        const int t = order_time_cost(o, team.from_col, team.from_row, team.car, env);
        if (t < 0) return t;
        if (t > kGroupTimeBudget) return kRefusalNotEnoughTime;   // @0x492160
        if (t == kGroupTimeBudget) {
            whole_week_crew += o.crew;
            continue;
        }
        const bool b2 = (o.flags & kOrderAreaSmall) != 0;     // +0x0C bit 2
        const bool b8 = (o.flags & kOrderNoDistract) != 0;    // +0x0C bit 8
        bins[b2 ? (b8 ? 1 : 0) : (b8 ? 3 : 2)].push_back(b);
    }
    // pass 3 (@0x4925B6): team+0x1AC - Σwhole-week crew - Σgroup crew + 1.
    const int free = team.people - whole_week_crew + 1;
    if (free < 0) return kRefusalNotEnoughPeople;
    Packer pk{team, env};
    pk.free = free;
    pk.team_pos.col = team.from_col;
    pk.team_pos.row = team.from_row;
    pk.team_pos.sx = team.from_sub_x;
    pk.team_pos.sy = team.from_sub_y;
    pk.cell.assign(static_cast<std::size_t>(free),
                   std::vector<const Binned*>(kGroupTimeSlots, nullptr));
    pk.row_pos.assign(static_cast<std::size_t>(free), Pos{});
    for (auto& list : bins) {
        const int r = pk.pack(list);
        if (r < 0) return r;
    }
    // L1158-1189: the used share of the team's person-time.
    long long used = static_cast<long long>(kGroupTimeSlots) * whole_week_crew;
    for (const auto& row : pk.cell)
        for (const Binned* c : row)
            if (c) ++used;
    const long long total = static_cast<long long>(kGroupTimeSlots) * (team.people + 1);
    return static_cast<int>(used * kGroupTimeBudget / total);
}

void trim_area_nearest(OrderArea& a, int n, int x, int y) {
    if (n <= 0) {
        for (std::uint8_t& b : a.bits) b = 0;
        return;
    }
    int remove = a.count() - n;
    if (remove <= 0) return;
    // 0x4131B0: the set bits' bounding box.
    int x0 = a.w, y0 = a.h, x1 = -1, y1 = -1;
    for (int yy = 0; yy < a.h; ++yy)
        for (int xx = 0; xx < a.w; ++xx)
            if (a.test(xx, yy)) {
                if (xx < x0) x0 = xx;
                if (xx > x1) x1 = xx;
                if (yy < y0) y0 = yy;
                if (yy > y1) y1 = yy;
            }
    const auto clear_bit = [&](int xx, int yy) {
        const std::size_t i = static_cast<std::size_t>(yy) * a.w + static_cast<std::size_t>(xx);
        a.bits[i >> 3] = static_cast<std::uint8_t>(a.bits[i >> 3] & ~(0x80u >> (i & 7)));
    };
    const auto row_has = [&](int yy) {
        for (int xx = x0; xx <= x1; ++xx) if (a.test(xx, yy)) return true;
        return false;
    };
    const auto col_has = [&](int xx) {
        for (int yy = y0; yy <= y1; ++yy) if (a.test(xx, yy)) return true;
        return false;
    };
    while (remove > 0) {
        bool done = false;
        for (int guard = 0; !done && guard < 4 * (a.w + a.h); ++guard) {
            const int d[4] = {std::abs(y0 - y), std::abs(y1 - y), std::abs(x0 - x),
                              std::abs(x1 - x)};
            int best = 0, edge = 0;
            for (int i = 0; i < 4; ++i)
                if (best < d[i]) { best = d[i]; edge = i; }
            if (edge < 2) {   // a row edge: scan x0..x1
                const int yy = edge == 0 ? y0 : y1;
                for (int xx = x0; xx <= x1 && !done; ++xx)
                    if (a.test(xx, yy)) { clear_bit(xx, yy); done = true; }
                if (done) {   // shrink that edge while it is empty
                    if (edge == 0) { while (y0 <= y1 && !row_has(y0)) ++y0; }
                    else { while (y1 >= y0 && !row_has(y1)) --y1; }
                } else if (edge == 0) ++y0; else --y1;
            } else {          // a column edge: scan y0..y1
                const int xx = edge == 2 ? x0 : x1;
                for (int yy = y0; yy <= y1 && !done; ++yy)
                    if (a.test(xx, yy)) { clear_bit(xx, yy); done = true; }
                if (done) {
                    if (edge == 2) { while (x0 <= x1 && !col_has(x0)) ++x0; }
                    else { while (x1 >= x0 && !col_has(x1)) --x1; }
                } else if (edge == 2) ++x0; else --x1;
            }
        }
        if (!done) return;
        --remove;
    }
}

int only_this_much(GroupTimeTeam& team, Order* order, const OrderTimeEnv& env) {
    switch (order->kind) {
        case OrderKind::CollectProtection: case OrderKind::Explore:
        case OrderKind::Recruit: case OrderKind::ExtortBusiness:
        case OrderKind::IntimidatePerson:
            break;
        default:
            return -1;   // @0x492F0D
    }
    const bool cell_mode = order->area.w == 200;   // 0x412620 == 200
    const OrderArea original = order->area.empty() ? tour_blocks(*order, false)
                                                   : order->area;
    const OrderArea blocks = cell_mode ? blocks_of(original) : original;
    const int bx = team.from_col / 5, by = team.from_row / 5;   // team +0x250 / 5
    // One trial: the n nearest blocks (0x413A50, from the full set each
    // time), re-masked onto the cells in cell mode (0x402D06).
    const auto apply = [&](int n) {
        OrderArea t = blocks;
        trim_area_nearest(t, n, bx, by);
        if (cell_mode) {
            OrderArea c = original;
            for (int yy = 0; yy < c.h; ++yy)
                for (int xx = 0; xx < c.w; ++xx)
                    if (c.test(xx, yy) && !t.test(xx / 5, yy / 5)) {
                        const std::size_t i = static_cast<std::size_t>(yy) * c.w +
                                              static_cast<std::size_t>(xx);
                        c.bits[i >> 3] =
                            static_cast<std::uint8_t>(c.bits[i >> 3] & ~(0x80u >> (i & 7)));
                    }
            order->area = c;
        } else {
            order->area = t;
        }
        return group_time_check(team, env);
    };
    int lo = 0, hi = blocks.count();
    int mid = hi >> 1;
    int r = -1;
    if (mid == 0) {
        r = apply(1);
    } else {
        while (mid != hi && mid != lo) {
            if (apply(mid) >= 0) lo = mid; else hi = mid;
            mid = (hi + lo) >> 1;
        }
        if (mid == 0) {
            r = apply(1);
        } else {
            r = -1;
            while (r < 0 && mid > 0) r = apply(mid--);
        }
    }
    if (r < 0) {
        order->area = original;
        return kRefusalNotEnoughPeople;   // -2 @0x4931D6
    }
    return kRefusalOnlyThisMuch;          // -10 @0x4931AE
}

}  // namespace goc::core
