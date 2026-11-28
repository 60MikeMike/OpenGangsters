// The System A pedestrian router (see ped_router.h for anchors).
#include "core/move/ped_router.h"

#include <algorithm>
#include <cstdlib>

#include "core/move/walk_quads.h"

namespace goc::core {

namespace {

int sgn(int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

// The person's goal-stack cap 0x564850 checks (+4 > 300, `cmp cx, 12Ch`
// @0x564A7F) and the iteration cap (`cmp eax, 186A0h` @0x564A8D).
constexpr std::size_t kGoalCap = 300;
constexpr int kIterCap = 100000;

}  // namespace

int PedRouter::roll2() {
    std::uint32_t h = 2166136261u;
    const auto fnv = [&h](std::uint32_t v) { h = (h ^ v) * 16777619u; };
    fnv(salt_);
    fnv(6u);   // the 0x712500 call tag
    fnv(rolls_++);
    return static_cast<int>((h >> 13) & 1u);
}

int PedRouter::roll12() {
    std::uint32_t h = 2166136261u;
    const auto fnv = [&h](std::uint32_t v) { h = (h ^ v) * 16777619u; };
    fnv(salt_);
    fnv(0x14u);   // the 0x712500 call tag
    fnv(lane_rolls_++);
    return static_cast<int>((h >> 13) % 12u);
}

// 0x607D90 (060/00607D90.txt), the plane being game+0x1220[shape][q], bit
// 2*qx+qy of kStockQuadRows here. A goal along x reads quadrant (0, subY/48)
// and writes subX; a goal along y reads quadrant (subX/48, 0) and writes subY.
void PedRouter::lane_roll(PedPos& p, bool along_x) {
    if (p.x < 0 || p.y < 0) return;
    const Cell* c = g_.at(static_cast<std::uint32_t>(p.x), static_cast<std::uint32_t>(p.y));
    if (!c) return;
    const std::uint8_t row = c->shape < kWalkQuadShapes ? kStockQuadRows[c->shape] : 0;
    const int bit = along_x ? (p.sy / 48) : 2 * (p.sx / 48);
    const int v = roll12() + (((row >> bit) & 1u) != 0 ? 18 : 66);
    (along_x ? p.sx : p.sy) = v;
}

bool PedRouter::quad_walkable(const PedPos& p) const {
    if (p.x < 0 || p.y < 0) return false;
    const Cell* c = g_.at(static_cast<std::uint32_t>(p.x), static_cast<std::uint32_t>(p.y));
    if (!c || c->type != 0 || c->shape >= kWalkQuadShapes) return false;
    const int bit = 2 * (p.sx / 48) + p.sy / 48;
    return ((kStockQuadRows[c->shape] >> bit) & 1u) != 0;
}

void PedRouter::quad_align(PedPos& p) {
    if (!pavement(p.x, p.y) || quad_walkable(p)) return;
    const Cell* c = g_.at(static_cast<std::uint32_t>(p.x), static_cast<std::uint32_t>(p.y));
    const std::uint8_t row = c->shape < kWalkQuadShapes ? kStockQuadRows[c->shape] : 0;
    for (int qx = 0; qx < 2; ++qx)
        for (int qy = 0; qy < 2; ++qy)
            if ((row >> (2 * qx + qy)) & 1u) {
                p.sx = roll12() + 18 + 48 * qx;
                p.sy = roll12() + 18 + 48 * qy;
                return;
            }
    p.sx = roll12() + 42;
    p.sy = roll12() + 42;
}

// 0x6064C0 (thunk 0x4080C6): the cell's vt+0x20 GetType is 1..11 (a building).
bool PedRouter::building(int x, int y) const {
    if (x < 0 || y < 0) return false;
    const Cell* c = g_.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    return c && c->type >= 1 && c->type <= 11;
}

// 0x609060 (thunk 0x4058A3): a street cell (vt+0x20 == 0) with +0x28 bit 0, shape != 54 and
// any of the four bytes city+4640 + 4 * shape set (a walkable quadrant in the plane).
bool PedRouter::lane_cell(int x, int y) const {
    if (x < 0 || y < 0) return false;
    const Cell* c = g_.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    return c && c->type == 0 && (c->attr & 1u) != 0 && c->shape != 54 &&
           stock_quad_walkable(c->shape);
}

// The block record's +0x64 kind (CityGrid::block_zone) of the block holding fine cell (x, y):
// the block grid word at x / 5 + (y / 5) * the block width (0x404CEB), as 0x608140 @0x6088F1
// and 0x565120 @0x5651BF index it. Off the grid: 58 (no arm takes it).
int PedRouter::block_kind(int x, int y) const {
    if (x < 0 || y < 0) return 58;
    const std::size_t blk = static_cast<std::size_t>(y / 5) * g_.width() +
                            static_cast<std::size_t>(x / 5);
    return static_cast<int>(g_.block_zone(blk));
}

// 0x60C3C0 (thunk 0x406A32): every cell of the box between the two cells (both included) is a
// street cell (vt+0x20 == 0) of shape <= 0x36; a missing cell fails.
bool PedRouter::box_clear(const PedPos& a, const PedPos& b) const {
    for (int x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x)
        for (int y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y) {
            if (x < 0 || y < 0) return false;
            const Cell* c = g_.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type != 0 || c->shape > 0x36u) return false;
        }
    return true;
}

// 0x608B00 (thunk 0x40681B): a square spiral of growing radius v round the copy. Per ring the
// axis points (x, y + v), (x, y - v), (x + v, y), (x - v, y); for t = 1 .. v - 1 the sides'
// eight points (x + t, y + v), (x + t, y - v), (x - t, y + v), (x - t, y - v), (x + v, y + t),
// (x + v, y - t), (x - v, y + t), (x - v, y - t); then the corners (x + v, y + v),
// (x + v, y - v), (x - v, y + v), (x - v, y - v). The first 0x609060 cell is taken with sub
// (48, 48) (0x3030 @0x608B03) and 0x607E80 snaps it; the copy is left as it is once the ring
// lies wholly off the 200 x 160 map.
void PedRouter::snap_ring(PedPos& p) {
    const int x = p.x, y = p.y;
    const auto hit = [&](int c, int r) {
        if (!lane_cell(c, r)) return false;
        PedPos q{c, r, 48, 48};
        quad_align(q);
        p = q;
        return true;
    };
    for (int v = 0;; ++v) {
        if (x - v < 0 && x + v >= 200 && y + v >= 160 && y - v < 0) return;
        if (hit(x, y + v) || hit(x, y - v) || hit(x + v, y) || hit(x - v, y)) return;
        for (int t = 1; t < v; ++t)
            if (hit(x + t, y + v) || hit(x + t, y - v) || hit(x - t, y + v) ||
                hit(x - t, y - v) || hit(x + v, y + t) || hit(x + v, y - t) ||
                hit(x - v, y + t) || hit(x - v, y - t))
                return;
        if (hit(x + v, y + v) || hit(x + v, y - v) || hit(x - v, y + v) || hit(x - v, y - v))
            return;
    }
}

// 0x608090 (thunk 0x40907A) and 0x608140's own lane walks: from the copy's next cell along
// (dx, dy), a cell at a time while it is on the 200 x 160 map, to the first 0x609060 cell;
// 0x607E80 snaps that copy (its sub bytes the end's own) and it replaces the end. Leaving the
// map -> 0x608B00 on the end.
void PedRouter::snap_walk(PedPos& p, int dx, int dy) {
    PedPos q = p;
    q.x += dx;
    q.y += dy;
    while (q.x >= 0 && q.x < 200 && q.y >= 0 && q.y < 160) {
        if (lane_cell(q.x, q.y)) {
            quad_align(q);
            p = q;
            return;
        }
        q.x += dx;
        q.y += dy;
    }
    snap_ring(p);
}

// 0x608140 (060/00608140.txt, 2,285 bytes): the signs of the two deltas in px to the other end
// (v3 on x, v11 on y), then, on a street cell (vt+0x20 == 0), a switch on its shape +0x29.
void PedRouter::snap(PedPos& p, const PedPos& o) {
    const int v3 = sgn(96 * (o.x - p.x) - p.sx + o.sx);
    const int v11 = sgn(96 * (o.y - p.y) - p.sy + o.sy);
    const Cell* c = (p.x >= 0 && p.y >= 0)
                        ? g_.at(static_cast<std::uint32_t>(p.x), static_cast<std::uint32_t>(p.y))
                        : nullptr;
    if (!c || c->type != 0) {   // @0x608A1C / @0x608A0B
        snap_ring(p);
        return;
    }
    switch (c->shape) {
        case 0x00: case 0x08: case 0x24:   // the lane x+
            if (v3 == 1) snap_walk(p, 1, 0);
            else quad_align(p);
            return;
        case 0x01: case 0x09: case 0x21:   // x-
            if (v3 == -1) snap_walk(p, -1, 0);
            else quad_align(p);
            return;
        case 0x02: case 0x0A: case 0x22:   // y+
            if (v11 == 1) snap_walk(p, 0, 1);
            else quad_align(p);
            return;
        case 0x03: case 0x0B: case 0x23:   // y-
            if (v11 == -1) snap_walk(p, 0, -1);
            else quad_align(p);
            return;
        case 0x04: case 0x0C:   // two-way corners: the first axis the signs allow
            if (v3 == 1) snap_walk(p, 1, 0);
            else if (v11 == -1) snap_walk(p, 0, -1);
            else quad_align(p);
            return;
        case 0x05: case 0x0D:
            if (v3 == -1) snap_walk(p, -1, 0);
            else if (v11 == -1) snap_walk(p, 0, -1);
            else quad_align(p);
            return;
        case 0x06: case 0x0E:
            if (v3 == -1) snap_walk(p, -1, 0);
            else if (v11 == 1) snap_walk(p, 0, 1);
            else quad_align(p);
            return;
        case 0x07: case 0x0F:   // x+, else 0x608090(0, 1) when y+
            if (v3 == 1) snap_walk(p, 1, 0);
            else if (v11 == 1) snap_walk(p, 0, 1);
            else quad_align(p);
            return;
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14:
            quad_align(p);
            return;
        case 0x25: case 0x26: case 0x27: case 0x2A: case 0x2B: case 0x2C: case 0x2D:
        case 0x2E: case 0x2F: case 0x30: case 0x31: case 0x32: case 0x33: case 0x34:
        case 0x35: case 0x36:
            // The block's kind (block +100, @0x608934): '"' / ')' -> 0x608090(0, v11 or 1);
            // '#' / '%' -> (v3 or 1, 0); '$' -> (v3 or 1, v11 or 1); else 0x608B00.
            switch (block_kind(p.x, p.y)) {
                case '"': case ')':
                    snap_walk(p, 0, v11 ? v11 : 1);
                    return;
                case '#': case '%':
                    snap_walk(p, v3 ? v3 : 1, 0);
                    return;
                case '$':
                    snap_walk(p, v3 ? v3 : 1, v11 ? v11 : 1);
                    return;
                default:
                    snap_ring(p);
                    return;
            }
        default:   // 0x15..0x20, 0x28, 0x29, 0x37 and above
            snap_ring(p);
            return;
    }
}

bool PedRouter::pavement(int x, int y) const {
    if (x < 0 || y < 0) return false;
    const Cell* c = g_.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    return c && c->type == 0 && (c->attr & 1u) != 0;
}

// 0x606700(a6): a type-0 cell whose +0x29 shape is <= 0x36 and whose +0x28
// attr has the pavement bit, or (a6 == 0) the road-net bit 1.
bool PedRouter::crossable(int x, int y, int a6) const {
    if (x < 0 || y < 0) return false;
    const Cell* c = g_.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (!c || c->type != 0 || c->shape > 0x36u) return false;
    return (c->attr & 1u) != 0 || (a6 == 0 && (c->attr & 2u) != 0);
}

// 0x565120 PushLeg(a2 = from, a3 = to, a4 = speed, a5 = flag) (056/00565120.txt): the axis
// order v6 in world px with the sub bytes (@0x565182-@0x5652AF):
//   to in a building (0x6064C0) -> v6 = |dy| > |dx|;
//   to on a walkable quadrant and from not (0x606450) -> from's block kind (block +100):
//     '"' / ')' -> v6 = 1, '#' / '%' -> v6 = 0, else the default;
//   from on one and to not -> '"' / ')' -> 0, '#' / '%' -> 1, else the default;
//   the default |dy| <= |dx|.
// v6: push (dx, 0) ending at `to`, then (0, dy) ending at (from.x, to.y) with (from.sx,
// to.sy) - the y leg walks first; !v6: push (0, dy) ending at `to`, then (dx, 0) ending at
// (to.x, from.y) with (to.sx, from.sy) - x first. An axis with no distance pushes nothing.
// Each goal's +4 is a5.
std::vector<PedGoal> PedRouter::leg(const PedPos& f, const PedPos& t, bool flag) const {
    std::vector<PedGoal> out;
    const int ddx = 96 * (t.x - f.x) + t.sx - f.sx;
    const int ddy = 96 * (t.y - f.y) + t.sy - f.sy;
    bool v6 = std::abs(ddy) <= std::abs(ddx);
    if (building(t.x, t.y)) {
        v6 = std::abs(ddy) > std::abs(ddx);
    } else {
        const bool wt = quad_walkable(t), wf = quad_walkable(f);
        if (wt != wf) {
            const int k = block_kind(f.x, f.y);
            if (k == '"' || k == ')') v6 = wt;
            else if (k == '#' || k == '%') v6 = !wt;
        }
    }
    if (v6) {
        if (ddx) out.push_back({t.x, t.y, sgn(ddx), 0, t.sx, t.sy, flag});
        if (ddy) out.push_back({f.x, t.y, 0, sgn(ddy), f.sx, t.sy, flag});
    } else {
        if (ddy) out.push_back({t.x, t.y, 0, sgn(ddy), t.sx, t.sy, flag});
        if (ddx) out.push_back({t.x, f.y, sgn(ddx), 0, t.sx, f.sy, flag});
    }
    return out;
}

void PedRouter::push_leg(const PedPos& f, const PedPos& t, bool flag) {
    for (const PedGoal& g : leg(f, t, flag)) push(g);
}

// 0x564850 (056/00564850.txt L1-L400; disasm 0x564850-0x5650C4) from F =
// a2 to T = a3: the crawler walks BACKWARDS from T emitting a Walk goal at
// every corner. Read field by field:
//   +0x10 band = an end on the river band (0x606540 == 0 for T or F);
//   the first axis: T on a bank or F on the band → probe the cell one step
//   back from T along x (or y when x is level) for GetType 0 + pavement;
//   T on the band and F on a bank → walk y toward the band (-side(F));
//   a step is "good" when 0x606700(a6) holds there AND at the cell one
//   further along the pending other axis (v48, v45), with the band rule
//   (on-band cells pass through unrecorded unless +0x10); a failed
//   0x606700 at the step blocks the leg; passing level with F on the leg's
//   axis turns it (the corner = the last good cell before, else the
//   current); a leg blocked with no good cell re-tries from the same corner
//   along the other axis with a random sign.
bool PedRouter::pavement_leg(int fx, int fy, int tx, int ty, int a6) {
    return pavement_leg(PedPos{fx, fy, 48, 48}, PedPos{tx, ty, 48, 48}, a6);
}

bool PedRouter::pavement_leg(const PedPos& from, const PedPos& to, int a6) {
    const int fx = from.x, fy = from.y, tx = to.x, ty = to.y;
    const bool band = !(side(tx, ty) && side(fx, fy));
    PedGoal cur{tx, ty, 0, 0, to.sx, to.sy};
    int v47 = sgn(tx - fx), v46 = sgn(ty - fy);
    int v45 = 0, v48 = 0;
    if (side(tx, ty) != 0 || side(fx, fy) == 0) {
        if (v47) {
            if (!pavement(tx - v47, ty)) {
                cur.dy = v46 ? v46 : 1;
                v45 = 0;
                v48 = v47;
            } else {
                v45 = v46;
                cur.dx = v47;
                v48 = 0;
            }
        } else {
            if (!pavement(tx, ty - v46)) {
                cur.dx = 1;
                v48 = 0;
                v45 = v46;
            } else {
                v48 = v47;
                cur.dy = v46;
                v45 = 0;
            }
        }
    } else {
        cur.dy = -side(fx, fy);
        v45 = 0;
        v48 = v47;
    }
    int iter = 0;
    bool done = false;
    while (!done) {
        if (goals_.size() > kGoalCap) return false;
        if (++iter > kIterCap) return false;
        bool have41 = false, have38 = false, v35 = false, v36 = false;
        PedPos p41, p38;   // v41 / v38 with their sub bytes (v42 / v39)
        int px = cur.x, py = cur.y;
        while (!v35) {
            if (v36 || done) break;
            px -= cur.dx;
            py -= cur.dy;
            if (++iter > kIterCap) return false;
            if (px == fx && py == fy) {
                done = true;
            } else if (crossable(px, py, a6)) {
                if ((band || side(px, py)) &&
                    crossable(px - v48, py - v45, a6)) {
                    have41 = have38;
                    p41 = p38;
                    have38 = true;
                    p38 = PedPos{px, py, cur.sx, cur.sy};
                    // The lane roll @0x564BDA (ecx = v38, arg = the
                    // goal in hand).
                    lane_roll(p38, cur.dx != 0);
                    const int v16 = sgn(std::abs(cur.dy) * (py - fy) +
                                        std::abs(cur.dx) * (px - fx));
                    if (v16 != cur.dx + cur.dy && v16 != 0) v35 = true;
                }
            } else {
                v36 = true;
            }
        }
        if (done) break;
        PedGoal ng;
        bool stuck = false;
        if (v35) {
            push(cur);
            const PedPos& c = have41 ? p41 : p38;
            ng.x = c.x;
            ng.y = c.y;
            ng.sx = c.sx;
            ng.sy = c.sy;
        } else {   // v36
            if (!have38) {
                if (!have41) {
                    stuck = true;
                } else {
                    push(cur);
                    ng.x = p41.x;
                    ng.y = p41.y;
                    ng.sx = p41.sx;
                    ng.sy = p41.sy;
                }
            } else {
                push(cur);
                ng.x = p38.x;
                ng.y = p38.y;
                ng.sx = p38.sx;
                ng.sy = p38.sy;
            }
        }
        if (stuck) {
            ng.x = cur.x;
            ng.y = cur.y;
            ng.sx = cur.sx;
            ng.sy = cur.sy;
            if (cur.dx) {
                if (v45) ng.dy = roll2() ? -v45 : v45;
                else ng.dy = roll2() ? -1 : 1;
                ng.dx = 0;
                v45 = 0;
                v48 = v47;
            } else {
                if (v48) ng.dx = roll2() ? -v48 : v48;
                else ng.dx = roll2() ? -1 : 1;
                ng.dy = 0;
                v48 = 0;
                v45 = v46;
            }
        } else {
            v47 = sgn(ng.x - fx);
            v46 = sgn(ng.y - fy);
            if (cur.dx) {
                ng.dy = v46 ? v46 : (roll2() ? 1 : -1);
                v45 = 0;
                v48 = v47;
            } else {
                ng.dx = v47 ? v47 : (roll2() ? 1 : -1);
                v48 = 0;
                v45 = v46;
            }
        }
        cur = ng;
    }
    // LABEL_116: the last goal, then the L connector from F to its corner.
    push(cur);
    push_leg(from, PedPos{cur.x, cur.y, cur.sx, cur.sy}, false);   // 0x565120(a2, goal, speed, 0)
    return true;
}

// 0x5643A0: scan block columns from F's outward — first along the travel
// direction (T - F, 1 when level), then the other way — for a straight
// column (record bit 0 clear) whose block at the river row holds content
// 37 (the avenue bridge, `cmp eax, 25h` @0x56449E). The waypoint is
// cell(5c, 5r + 2) when the bridge lies on the travel side (or in F's own
// column), cell(5c + 4, 5r + 2) otherwise.
bool PedRouter::find_bridge(int fx, int tx, int fy, int& mx, int& my) const {
    (void)fy;
    const int W = static_cast<int>(g_.width());
    const int start = fx / 5;
    int dir = tx - fx ? sgn(tx - fx) : 1;
    const auto hit = [&](int col) {
        if (col < 0 || col >= W) return false;
        const auto ci = static_cast<std::size_t>(col);
        if (ci >= rc_.row.size() || rc_.bend[ci]) return false;
        const int r = rc_.row[ci];
        if (r < 0 || r >= static_cast<int>(g_.height())) return false;
        return g_.block_zone(static_cast<std::size_t>(r) * W + ci) == 37;
    };
    const auto out = [&](int col) {
        const int d = col == start ? 1 : sgn(col - start);
        mx = d == 1 ? 5 * col : 5 * col + 4;
        my = 5 * rc_.row[static_cast<std::size_t>(col)] + 2;
    };
    for (int c = start; c >= 0 && c < W; c += dir)
        if (hit(c)) { out(c); return true; }
    for (int c = start; c >= 0 && c < W; c -= dir)
        if (hit(c)) { out(c); return true; }
    return false;
}

// 0x563DB0: the river band rows over the block columns F..T span (min /
// max of the record row and, on bends, row + delta); F outside [5 lo,
// 5 hi + 5] → the pavement leg directly. Else the crossing cell: from F's
// column stepping toward T, the first PAVEMENT cell (0x606700 with a6 = 1)
// beyond the band edge on the side v20 (0x606540 of F, else of T, else 1),
// scanning away from the band; legs (cross → T) then (F → cross). Retail
// returns 1 whatever its legs return; the recode fails the route instead
// (the caller falls back), and caps the scan (a level column with no
// pavement beyond the band would loop for ever in retail).
bool PedRouter::crossing_leg(const PedPos& f, const PedPos& t, int a6) {
    const int fx = f.x, fy = f.y, tx = t.x;
    const int v30 = sgn(tx - fx);
    const int lo_c = std::min(fx, tx) / 5, hi_c = std::max(fx, tx) / 5;
    int v7 = 39, v6 = 0;
    for (int c = lo_c; c <= hi_c; ++c) {
        if (c < 0 || static_cast<std::size_t>(c) >= rc_.row.size()) continue;
        const auto ci = static_cast<std::size_t>(c);
        if (rc_.bend[ci]) {
            const int v16 = rc_.row[ci] + rc_.delta[ci];
            v7 = std::min(v7, v16);
            v6 = std::max(v6, v16);
        }
        v7 = std::min(v7, rc_.row[ci]);
        v6 = std::max(v6, rc_.row[ci]);
    }
    const int v34 = 5 * v7, v33 = 5 * v6 + 5;
    if (v34 > fy || v33 < fy) return pavement_leg(f, t, a6);
    int v20 = side(fx, fy);
    if (!v20) v20 = side(t.x, t.y);
    if (!v20) v20 = 1;
    const int fw = static_cast<int>(g_.fine_width());
    const int fh = static_cast<int>(g_.fine_height());
    int cx = 0, cy = 0;
    bool found = false;
    for (int v31 = 0, guard = 0; !found && guard < 4096; v31 += v30, ++guard) {
        const int x = fx + v31;
        if (x < 0 || x >= fw) return false;
        for (int v24 = 5 * v20;; v24 += v20) {
            const int y = (v20 == 1 ? v33 : v34) + v24;
            if (y < 0 || y >= fh) break;   // no cell: the next column
            if (crossable(x, y, 1)) {
                cx = x;
                cy = y;
                found = true;
                break;
            }
        }
        if (v30 == 0 && !found) return false;
    }
    if (!found) return false;
    PedPos cross{cx, cy, 48, 48};
    quad_align(cross);   // sub_408274 on v27 at the find
    if (!pavement_leg(cross, t, a6)) return false;
    return pavement_leg(f, cross, a6);
}

// 0x5642C0: same cell → PushLeg; not on opposite banks (0x606670) → the
// crossing leg; else the bridge waypoint and the two halves, (mid → T)
// pushed first. No search beyond that: two banks joined by bridges.
bool PedRouter::segment(const PedPos& f, const PedPos& t, int a6, int depth) {
    if (f.x == t.x && f.y == t.y) {
        push_leg(f, t, true);   // 0x5642C0: 0x565120(a1, a2, a3, 1)
        return true;
    }
    if (!rc_.opposite_banks(f.x, f.y, t.x, t.y)) return crossing_leg(f, t, a6);
    if (depth > 8) return false;
    int mx = 0, my = 0;
    if (!find_bridge(f.x, t.x, f.y, mx, my)) return false;
    PedPos mid{mx, my, 48, 48};
    quad_align(mid);   // sub_408274 on a3 in 0x5643A0 (L140)
    if (!segment(mid, t, a6, depth + 1)) return false;
    return segment(f, mid, a6, depth + 1);
}

// 0x564060 (056/00564060.txt) between two cells. The same cell -> one 0x565120 (flag 0).
// Otherwise each end is copied, and a copy neither in a building (0x6064C0) nor on a walkable
// quadrant (0x606450) is snapped by 0x4083F0 = 0x608140 towards the OTHER end's original Pos6
// (`push ebp` @0x56414F: the start copy towards the destination; `push esi` @0x5641D4: the
// destination copy towards the start), the start first. With neither end in a building, one
// end snapped, both deltas (0x60AC90 / 0x60ACC0, in px) under 480 and 0x60C3C0 holding over
// the two ends, the route is one 0x565120 across (flag 0, @0x564232). Else 0x565120(dest copy
// -> dest, flag 1) when the copy moved (0x609130: any of the four words), 0x5642C0(start copy,
// dest copy), then 0x565120(start -> start copy, flag 1) when it moved; each pushes at the
// head, so the walk runs start leg, route, dest leg. REDUCTION: an end in a building keeps
// its cell (retail's door scan 0x6071E0 / 0x5C4610 on the copy is the callers': the movement
// system sets a walker down at the door point and routes from there, MovementSystem::tick).
bool PedRouter::route(int fx, int fy, int tx, int ty, int a6) {
    return route(PedPos{fx, fy, 48, 48}, PedPos{tx, ty, 48, 48}, a6);
}

bool PedRouter::route(const PedPos& from, const PedPos& to, int a6) {
    goals_.clear();
    rolls_ = 0;
    lane_rolls_ = 0;
    if (from.x == to.x && from.y == to.y) {
        push_leg(from, to, false);
        return true;
    }
    PedPos f = from, t = to;
    const bool bf = building(from.x, from.y), bt = building(to.x, to.y);
    bool sf = false, st = false;
    if (!bf && !quad_walkable(f)) {
        sf = true;
        snap(f, to);
    }
    if (!bt && !quad_walkable(t)) {
        st = true;
        snap(t, from);
    }
    if (!bf && !bt && (sf || st)) {
        const int ddx = 96 * (to.x - from.x) - from.sx + to.sx;
        const int ddy = 96 * (to.y - from.y) - from.sy + to.sy;
        if (std::abs(ddx) < 480 && std::abs(ddy) < 480 && box_clear(from, to)) {
            push_leg(from, to, false);
            return true;
        }
    }
    const auto moved = [](const PedPos& a, const PedPos& b) {
        return a.x != b.x || a.y != b.y || a.sx != b.sx || a.sy != b.sy;
    };
    if (moved(t, to)) push_leg(t, to, true);
    if (!segment(f, t, a6, 0)) return false;
    if (moved(f, from)) push_leg(from, f, true);
    return true;
}

std::vector<std::uint32_t> PedRouter::cells(int fx, int fy) const {
    std::vector<std::uint32_t> out;
    int x = fx, y = fy;
    const auto step = [&](int nx, int ny) {
        x = nx;
        y = ny;
        out.push_back(static_cast<std::uint32_t>(y) << 16 |
                      static_cast<std::uint32_t>(x & 0xFFFF));
    };
    for (auto it = goals_.rbegin(); it != goals_.rend(); ++it) {
        const PedGoal& g = *it;
        // The goal's own axis first, then the other (a corner the crawler
        // emitted is level with the previous one on the off axis).
        if (g.dx != 0) {
            while (x != g.x) step(x + sgn(g.x - x), y);
            while (y != g.y) step(x, y + sgn(g.y - y));
        } else {
            while (y != g.y) step(x, y + sgn(g.y - y));
            while (x != g.x) step(x + sgn(g.x - x), y);
        }
        if (out.size() > 100000) break;
    }
    return out;
}

std::vector<std::uint32_t> PedRouter::steps(const PedPos& from, bool lanes) const {
    std::vector<std::uint32_t> out;
    int x = from.x, y = from.y, sx = from.sx, sy = from.sy;
    for (auto it = goals_.rbegin(); it != goals_.rend(); ++it) {
        const PedGoal& g = *it;
        const bool along_x = g.dx != 0;
        // Retail snaps the cross axis to the goal's own byte on the first
        // step (0x5D2740 L619-627: a level direction against a nonzero sign
        // to the destination). The chain walks it instead, inside the cell.
        if (lanes) {
            if (along_x && sy != g.sy) out.push_back(ped_node(x, y, g.sy, 1));
            if (!along_x && sx != g.sx) out.push_back(ped_node(x, y, g.sx, 0));
        }
        const std::size_t before = out.size();
        // The goal's own axis first, then the other (a corner the crawler
        // emitted is level with the previous one on the off axis).
        const auto go_x = [&] {
            while (x != g.x) {
                x += sgn(g.x - x);
                out.push_back(ped_node(x, y));
            }
        };
        const auto go_y = [&] {
            while (y != g.y) {
                y += sgn(g.y - y);
                out.push_back(ped_node(x, y));
            }
        };
        if (along_x) {
            go_x();
            go_y();
        } else {
            go_y();
            go_x();
        }
        if (lanes) {
            const int sub = along_x ? g.sx : g.sy, axis = along_x ? 0 : 1;
            if (out.size() > before) {
                // The last cell of the leg carries the stop.
                out.back() = ped_node(x, y, sub, axis);
            } else if ((along_x ? sx : sy) != sub) {
                out.push_back(ped_node(x, y, sub, axis));
            }
            sx = g.sx;
            sy = g.sy;
        }
        if (out.size() > 100000) break;
    }
    return out;
}

}  // namespace goc::core
