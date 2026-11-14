// RailSystem — see rail.h for the retail model + reduction ledger.
#include "core/move/rail.h"

#include <algorithm>
#include <cstdlib>

namespace goc::core {

namespace {

// Median-rail membership for the tram lines (probe_wide_roads.py anatomy):
// 37 = E-W avenue median, 38 = N-S avenue median.
bool median_shape(const Cell* c) {
    return c && c->type == 0 && (c->shape == 37 || c->shape == 38);
}

// Facing per run axis (record-7 tram art: 141-148 = the E-W axis,
// 149-156 = N-S — the empirical contact-sheet pin the view used; retail's
// segment-derived facing byte reduces to the same axis parity).
std::uint8_t tram_facing(bool vertical) { return vertical ? 1 : 0; }

// Rail units park OFF the map at -1 / 5W / 5H; the store's u16 words carry
// those two's-complement (0xFFFF = -1), so read them back signed.
inline int sgn16(std::uint16_t v) {
    return static_cast<int>(static_cast<std::int16_t>(v));
}
inline std::uint16_t u16(int v) {
    return static_cast<std::uint16_t>(static_cast<std::int16_t>(v));
}
// World-px axis value -> (cell, sub) with FLOOR semantics — the 0x609170
// normalizer the head runs after each step (96*(cell+200) bias).
inline void split_floor(int v, int& cell, int& sub) {
    cell = (v >= 0) ? v / 96 : -((-v + 95) / 96);
    sub = v - 96 * cell;
}

// The rail -> direction map of the tram switch (0x621020): N-S south on
// x=24 / north on x=72; E-W west on y=24 / east on y=72.
inline std::int8_t tram_dir_for(bool vertical, int rail) {
    if (vertical) return rail == 24 ? 1 : -1;
    return rail == 24 ? -1 : 1;
}

// The boulevard median lines (0x53A520 line records): fine rows carrying an
// E-W median (shape 37) and fine columns carrying a N-S median (38),
// ascending — rank = the authored +388 line byte. A line is a row/column
// whose median covers at least a quarter of the map (stock ~150/200).
void median_lines(const CityGrid& grid, std::vector<int>& rows,
                  std::vector<int>& cols) {
    const int FW = static_cast<int>(grid.fine_width());
    const int FH = static_cast<int>(grid.fine_height());
    std::vector<int> rc(static_cast<std::size_t>(FH), 0);
    std::vector<int> cc(static_cast<std::size_t>(FW), 0);
    for (const Cell& c : grid.cells()) {
        if (c.type != 0) continue;
        if (c.shape == 37) ++rc[c.fine_row];
        else if (c.shape == 38) ++cc[c.fine_col];
    }
    rows.clear();
    cols.clear();
    for (int r = 0; r < FH; ++r)
        if (4 * rc[static_cast<std::size_t>(r)] >= FW) rows.push_back(r);
    for (int c = 0; c < FW; ++c)
        if (4 * cc[static_cast<std::size_t>(c)] >= FH) cols.push_back(c);
}

// The tag-7 overlay lane: dominant ground_overlay fine column + its row
// extent (the view's discovery, shared by the sim). Stock census: the
// column equals 5*city[183]+2 (section-0 d732) on every rail scene.
bool overlay_column(const CityGrid& grid, int& col, int& row_lo, int& row_hi) {
    std::vector<int> count(grid.fine_width(), 0);
    for (const Cell& c : grid.cells())
        if (c.ground_overlay != 0xFF) ++count[c.fine_col];
    int best = 0;
    col = -1;
    for (std::size_t i = 0; i < count.size(); ++i)
        if (count[i] > best) {
            best = count[i];
            col = static_cast<int>(i);
        }
    if (col < 0) return false;
    row_lo = static_cast<int>(grid.fine_height());
    row_hi = -1;
    for (const Cell& c : grid.cells()) {
        if (c.ground_overlay == 0xFF || c.fine_col != col) continue;
        row_lo = std::min(row_lo, static_cast<int>(c.fine_row));
        row_hi = std::max(row_hi, static_cast<int>(c.fine_row));
    }
    return row_hi > row_lo;
}

}  // namespace

// ---------------------------------------------------------------------------
std::size_t RailSystem::spawn_stock(EntityStore& entities,
                                    const CityGrid& grid, bool synth_fleet) {
    std::size_t added = 0;
    // Census of what the store already carries (scenario path: s14 adoption
    // added the master + trams; generated path: nothing).
    std::uint32_t master_idx1 = 0;
    {
        const auto& v = entities.all();
        for (std::size_t i = 0; i < v.size(); ++i) {
            const Entity& e = v[i];
            if (e.kind != EntityKind::Vehicle) continue;
            if (e.raw_tag == 9 && master_idx1 == 0)
                master_idx1 = static_cast<std::uint32_t>(i) + 1;
        }
    }

    int rail_col = -1, row_lo = 0, row_hi = -1;
    const bool have_line = overlay_column(grid, rail_col, row_lo, row_hi);

    const auto add_unit = [&](std::uint8_t tag, int fc, int fr, int sx, int sy,
                              std::uint16_t art, std::uint8_t facing) {
        Entity e;
        e.id = 0;
        e.kind = EntityKind::Vehicle;
        e.raw_tag = tag;
        e.source_section = kRailSource;
        e.gang = -1;
        e.fine_col = u16(fc);
        e.fine_row = u16(fr);
        e.sub_x = static_cast<std::int8_t>(sx);
        e.sub_y = static_cast<std::int8_t>(sy);
        e.sprite_row = art;
        e.facing = facing;
        entities.add(e);
        ++added;
    };

    if (master_idx1 != 0) {
        // Scenario path: the parsed tag-10 carriages carried no authored
        // position (the walk is the master's). The 0x52B940
        // carriage rule from the authored head pose (every stock master
        // sits at row 0 sub 0 = the 0x52B680(1) run-start pose): slot k at
        // head - 132(k+1); behind the top edge (v < 0) parks at row -1.
        const Entity m = entities.all()[master_idx1 - 1];
        const int col = have_line ? rail_col : m.fine_col;
        const int hv = 96 * sgn16(m.fine_row) + m.sub_y;
        for (int k = 1; k < kUnits; ++k) {
            const int v = hv - k * kCarPitch;
            if (v < 0)
                add_unit(10, col, -1, 48, 48, m.sprite_row, 0);
            else
                add_unit(10, col, v / 96, 48, v % 96, m.sprite_row, 0);
        }
        return added;
    }

    // Generated path (train leftover): the equivalent fleet.
    // Everything derives from grid geometry alone — RNG-free, so the store
    // stays a pure function of the generated city (v24 identity contract).
    if (!synth_fleet) return added;
    if (have_line) {
        // 0x52B680(1) (the generator's schedule finalize, B.8):
        // head at row 0 sub 0 of the rail column, the 4 carriage slots
        // behind it above the map (row -1, sub 48).
        add_unit(9, rail_col, 0, 48, 0, 6, 0);
        for (int k = 1; k < kUnits; ++k)
            add_unit(10, rail_col, -1, 48, 48, 6, 0);
    }
    // Trams — 0x53A520: per E-W line L (block width W) 4 eastbound trams at
    // fine col W/2 + kW on the y=72 rail, then 4 westbound on y=24; per N-S
    // line 4 southbound at row H/2 + kH on x=24, then 4 northbound on x=72.
    // Travel-axis sub 48 (the waypoint sub). 4 lines per axis = 64 trams.
    {
        std::vector<int> rows, cols;
        median_lines(grid, rows, cols);
        const int W = static_cast<int>(grid.width());
        const int H = static_cast<int>(grid.height());
        for (std::size_t L = 0; L < rows.size() && L < 4; ++L) {
            for (int k = 0; k < kTramsPerRail; ++k)
                add_unit(8, W / 2 + k * W, rows[L], 48, 72, 7, tram_facing(false));
            for (int k = 0; k < kTramsPerRail; ++k)
                add_unit(8, W / 2 + k * W, rows[L], 48, 24, 7, tram_facing(false));
        }
        for (std::size_t L = 0; L < cols.size() && L < 4; ++L) {
            for (int k = 0; k < kTramsPerRail; ++k)
                add_unit(8, cols[L], H / 2 + k * H, 24, 48, 7, tram_facing(true));
            for (int k = 0; k < kTramsPerRail; ++k)
                add_unit(8, cols[L], H / 2 + k * H, 72, 48, 7, tram_facing(true));
        }
    }
    return added;
}

// ---------------------------------------------------------------------------
// A tram's line: its own cell's median shape gives the axis; off a median
// (a crossing cell, the road beyond a median's end, or the off-map hold
// cell) the row / column carrying the most median cells decides. The run
// spans the whole line (retail waypoints sit one cell past each edge).
void RailSystem::resolve_tram_run(Tram& t, const Entity& e,
                                  const CityGrid& grid) const {
    t.valid = false;
    const int FW = static_cast<int>(grid.fine_width());
    const int FH = static_cast<int>(grid.fine_height());
    if (FW <= 0 || FH <= 0) return;
    const int fc = sgn16(e.fine_col), fr = sgn16(e.fine_row);
    const int pc = std::clamp(fc, 0, FW - 1), pr = std::clamp(fr, 0, FH - 1);
    const Cell* own = (fc == pc && fr == pr)
                          ? grid.at(static_cast<std::uint32_t>(pc),
                                    static_cast<std::uint32_t>(pr))
                          : nullptr;
    bool vertical;
    if (median_shape(own)) {
        vertical = (own->shape == 38);
    } else {
        int row_n = 0, col_n = 0;
        for (int c = 0; c < FW; ++c)
            if (const Cell* x = grid.at(static_cast<std::uint32_t>(c),
                                        static_cast<std::uint32_t>(pr)))
                if (x->type == 0 && x->shape == 37) ++row_n;
        for (int r = 0; r < FH; ++r)
            if (const Cell* x = grid.at(static_cast<std::uint32_t>(pc),
                                        static_cast<std::uint32_t>(r)))
                if (x->type == 0 && x->shape == 38) ++col_n;
        if (row_n == 0 && col_n == 0) return;
        vertical = col_n > row_n;
    }
    t.vertical = vertical;
    t.fixed = vertical ? pc : pr;
    t.span = vertical ? FH : FW;
    const std::int8_t cross = vertical ? e.sub_x : e.sub_y;
    t.rail = (cross <= 48) ? 24 : 72;
    t.valid = true;
}

void RailSystem::resolve_line(const CityGrid& grid) {
    train_.valid = false;
    int col = -1, row_lo = 0, row_hi = -1;
    if (!overlay_column(grid, col, row_lo, row_hi)) return;
    train_.col = col;
    // Station stop: the Railroad Terminal (civic sub-kind 10) on the line;
    // retail's schedule word this+364 is its BLOCK row (0x52B680: 480 *
    // this+364 world px).
    train_.station_row = -1;
    for (const Cell& c : grid.cells()) {
        if (c.type != 8 || c.civic_kind != 10) continue;
        if (c.fine_row < row_lo || c.fine_row > row_hi) continue;
        train_.station_row = c.fine_row / 5;
        break;
    }
    train_.valid = true;
}

// 0x52B680 tail: the run's stop and brake words.
//   southbound: stop = 66*(n-4) + 480*sr; brake = stop - (rand&31) - 616
//   northbound: stop = -66n + 480*sr + 744; brake = stop + (rand&31) + 616
// No terminal on the line (degenerate): the run never brakes (arrived set).
void RailSystem::set_run_words(bool south) {
    const int n = train_.n_carriages;
    if (train_.station_row < 0) {
        train_.stop_v = 0;
        train_.brake_v = 0;
        train_.arrived = 1;
        return;
    }
    const int base = 480 * train_.station_row;
    if (south) {
        train_.stop_v = 66 * (n - 4) + base;
        train_.brake_v =
            train_.stop_v - static_cast<int>(draw() & 0x1Fu) - kBrakeLead;
    } else {
        train_.stop_v = -66 * n + base + 744;
        train_.brake_v =
            train_.stop_v + static_cast<int>(draw() & 0x1Fu) + kBrakeLead;
    }
}

// 0x52B680(a2): state 2 at speed 8, ramps 60, not arrived, rand(0x20)%3+2
// carriages; a2=1 -> row 0 sub 0 southbound (facing 0), a2=0 -> row 5H-1
// sub 94 northbound (facing 5); sub_x 48 on the rail column.
void RailSystem::start_run(EntityStore& entities, bool south) {
    auto& ents = entities.all_mutable();
    train_.state = kRun;
    train_.speed = kTrainTopSpeed;
    train_.ramp = 60;
    train_.arrived = 0;
    train_.dwell = 0;
    train_.n_carriages = static_cast<std::uint8_t>(draw() % 3u + 2u);
    train_.dir = south ? 1 : -1;
    set_run_words(south);
    ++train_runs_;
    if (train_.entity_index1 == 0 || train_.entity_index1 > ents.size()) return;
    Entity& head = ents[train_.entity_index1 - 1];
    head.fine_col = u16(train_.col);
    head.sub_x = 48;
    if (south) {
        head.fine_row = 0;
        head.sub_y = 0;
        head.facing = 0;
    } else {
        head.fine_row = u16(fine_h_ - 1);
        head.sub_y = 94;
        head.facing = 5;
    }
}

void RailSystem::bind(EntityStore& entities, const CityGrid& grid,
                      const std::vector<std::uint8_t>& el_lines) {
    // Preserve mid-route agent state across a rebind (the GOCS loader binds
    // AFTER applying the snapshot; growth rebinds keep live directions).
    std::vector<Tram> old_trams = std::move(trams_);
    const Train old_train = train_;
    trams_.clear();
    train_ = Train{};
    fine_h_ = static_cast<int>(grid.fine_height());
    if (old_trams.empty()) tram_seq_ = 0;

    std::vector<int> line_rows, line_cols;
    if (el_lines.empty()) median_lines(grid, line_rows, line_cols);
    const auto& v = entities.all();
    std::size_t fleet_k = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const Entity& e = v[i];
        if (e.kind != EntityKind::Vehicle) continue;
        if (e.raw_tag == 8) {
            Tram t;
            t.entity_index = static_cast<std::uint32_t>(i);
            if (fleet_k < el_lines.size()) t.line = el_lines[fleet_k];
            ++fleet_k;
            resolve_tram_run(t, e, grid);
            if (t.valid && el_lines.empty()) {
                // Generated fleet: the line byte = the boulevard's rank.
                const auto& ls = t.vertical ? line_cols : line_rows;
                for (std::size_t r = 0; r < ls.size(); ++r)
                    if (ls[r] == t.fixed) t.line = static_cast<std::uint8_t>(r);
            }
            t.dir = t.valid ? tram_dir_for(t.vertical, t.rail) : 0;
            bool kept = false;
            for (const Tram& o : old_trams)
                if (o.entity_index == t.entity_index && o.dir != 0) {
                    t.dir = o.dir;
                    t.seq = o.seq;
                    kept = true;
                    break;
                }
            // Fresh queues follow the store (= s14 record = 0x53A520
            // creation) order — the retail list append order at load.
            if (!kept) t.seq = ++tram_seq_;
            trams_.push_back(t);
        } else if (e.raw_tag == 9 && train_.entity_index1 == 0) {
            train_.entity_index1 = static_cast<std::uint32_t>(i) + 1;
        } else if (e.raw_tag == 10) {
            train_.carriages.push_back(static_cast<std::uint32_t>(i));
        }
    }
    if (train_.entity_index1 != 0) {
        resolve_line(grid);
        if (old_train.entity_index1 == train_.entity_index1) {
            train_.state = old_train.state;
            train_.speed = old_train.speed;
            train_.dir = old_train.dir;
            train_.dwell = old_train.dwell;
            train_.ramp = old_train.ramp;
            train_.arrived = old_train.arrived;
            train_.n_carriages = old_train.n_carriages;
            train_.brake_v = old_train.brake_v;
            train_.stop_v = old_train.stop_v;
        } else {
            // Fresh bind: the authored / generated head pose IS the
            // 0x52B680(1) run start (row 0 sub 0, southbound) — roll the
            // run's consist + brake jitter on the private LCG (seeded per
            // scene, so a fresh process and an in-session load agree).
            rng_ = 0x52B680u ^ grid.rng_seed();
            rng_seeded_ = true;
            train_runs_ = 0;
            train_.state = kRun;
            train_.speed = kTrainTopSpeed;
            train_.ramp = 60;
            train_.arrived = 0;
            train_.dir = 1;
            train_.n_carriages = static_cast<std::uint8_t>(draw() % 3u + 2u);
            if (train_.valid) set_run_words(true);
        }
    }
    if (!rng_seeded_) {
        rng_ = 0x52B680u ^ grid.rng_seed();
        rng_seeded_ = true;
    }
}

void RailSystem::legacy_reset_trams() {
    tram_seq_ = 0;
    for (Tram& t : trams_) {
        if (t.valid) t.dir = tram_dir_for(t.vertical, t.rail);
        t.seq = ++tram_seq_;
    }
}

// ---------------------------------------------------------------------------
// The queue predecessor (0x621020 head walk): the same line + direction
// agent appended just before this one. Retail picks the list by the +388
// line byte and the direction code (city + 68*line + 736/768/1008/1040),
// so the key is (axis, line byte, dir) — one list per line and direction
// even if an authored line byte were shared by two boulevards.
const RailSystem::Tram* RailSystem::queue_pred(const Tram& t) const {
    const Tram* best = nullptr;
    for (const Tram& o : trams_) {
        if (&o == &t || !o.valid) continue;
        if (o.vertical != t.vertical || o.line != t.line || o.dir != t.dir)
            continue;
        if (o.seq >= t.seq) continue;
        if (!best || o.seq > best->seq) best = &o;
    }
    return best;
}

// One tram, one tick (0x621020): the re-entry hold, the 3 px waypoint step,
// and the end-of-line rail switch.
void RailSystem::tick_tram(Tram& t, std::vector<Entity>& ents) {
    Entity& e = ents[t.entity_index];
    const int along_cell = t.vertical ? sgn16(e.fine_row) : sgn16(e.fine_col);
    const int along_sub = t.vertical ? e.sub_y : e.sub_x;
    // Re-entry hold: sitting in the off-map cell pointing back in, wait
    // until the queue predecessor is >= 40 cols / 32 rows into the map
    // (retail compares the cell words; its 200/160 are the stock 5W/5H).
    const bool hold_cell = (t.dir > 0 && along_cell == -1) ||
                           (t.dir < 0 && along_cell == t.span);
    if (hold_cell) {
        if (const Tram* p = queue_pred(t)) {
            if (p->entity_index < ents.size()) {
                const Entity& pe = ents[p->entity_index];
                const int pc = t.vertical ? sgn16(pe.fine_row)
                                          : sgn16(pe.fine_col);
                const int gap = (t.dir > 0) ? pc - along_cell : along_cell - pc;
                if (gap < (t.vertical ? kTramGapRows : kTramGapCols)) return;
            }
        }
    }
    // The waypoint: one cell past the edge, travel-axis sub 48.
    const int target = (t.dir > 0) ? 96 * t.span + 48 : -96 + 48;
    int w = 96 * along_cell + along_sub;
    const int room = (t.dir > 0) ? target - w : w - target;
    if (room <= 0)
        w = target;   // at (or a corrupt pose past) the waypoint: arrive
    else
        w += t.dir * std::min(room, kTramSpeed);
    if (w == target) {
        // Arrival: the other rail, the opposite waypoint, the tail of that
        // direction's queue (0x621020 :895-950 / :1065-1078).
        t.rail = (t.rail == 24) ? 72 : 24;
        t.dir = static_cast<std::int8_t>(-t.dir);
        t.seq = ++tram_seq_;
    }
    int cell = 0, sub = 0;
    split_floor(w, cell, sub);
    if (t.vertical) {
        e.fine_col = u16(t.fixed);
        e.fine_row = u16(cell);
        e.sub_x = static_cast<std::int8_t>(t.rail);
        e.sub_y = static_cast<std::int8_t>(sub);
    } else {
        e.fine_col = u16(cell);
        e.fine_row = u16(t.fixed);
        e.sub_x = static_cast<std::int8_t>(sub);
        e.sub_y = static_cast<std::int8_t>(t.rail);
    }
    e.facing = tram_facing(t.vertical);
}

// The viaduct train, one tick — 0x52B940 in its own order.
void RailSystem::tick_train(EntityStore& entities) {
    auto& ents = entities.all_mutable();
    const std::size_t mi = train_.entity_index1 - 1;
    if (mi >= ents.size()) return;
    Entity& head = ents[mi];
    const bool south = train_.dir > 0;
    const int v = 96 * sgn16(head.fine_row) + head.sub_y;   // pre-move pose

    // Brake trigger: a run that has not stopped yet brakes once it passes
    // the brake word.
    if (!train_.arrived && train_.state == kRun &&
        (south ? v > train_.brake_v : v < train_.brake_v)) {
        train_.state = kBrake;
        train_.ramp = 60;
    }
    // Ramps: ±2 every 60 ticks; accel past 8 -> run at 8; brake to <= 0 ->
    // dwell (arrived, word368 = 100).
    if (train_.state == kAccel) {
        if (train_.ramp > 1) {
            --train_.ramp;
        } else {
            train_.ramp = 60;
            train_.speed = static_cast<std::int16_t>(train_.speed + kSpeedStep);
            if (train_.speed > kTrainTopSpeed) {
                train_.state = kRun;
                train_.speed = kTrainTopSpeed;
            }
        }
    } else if (train_.state == kBrake) {
        if (train_.ramp > 1) {
            --train_.ramp;
        } else {
            train_.ramp = 60;
            train_.speed = static_cast<std::int16_t>(train_.speed - kSpeedStep);
            if (train_.speed <= 0) {
                train_.state = kDwell;
                train_.arrived = 1;
                train_.speed = 0;
                train_.dwell = kStationDwell;
            }
        }
    }
    // Crawl to the stop word when the brake stopped short, then the step.
    if (south) {
        if (train_.state == kDwell && v < train_.stop_v) {
            train_.state = kCrawl;
            train_.speed = kCrawlSpeed;
        } else if (train_.state == kCrawl && v >= train_.stop_v) {
            train_.state = kDwell;
            train_.speed = 0;
        }
    } else {
        if (train_.state == kDwell && v > train_.stop_v) {
            train_.state = kCrawl;
            train_.speed = kCrawlSpeed;
        } else if (train_.state == kCrawl && v <= train_.stop_v) {
            train_.state = kDwell;
            train_.speed = 0;
        }
    }
    const int nv = v + (south ? 1 : -1) * train_.speed;
    int nrow = 0, nsub = 0;
    split_floor(nv, nrow, nsub);   // sub_401613 -> 0x609170

    // Carriages: the consist's slots at the 132 px pitch in the head's
    // units (southbound head-132(k+1), behind the top edge -> row -1;
    // northbound head+116+132k, past the bottom edge -> row -1, div()
    // truncation otherwise); the unused slots stay parked off the map.
    const int map_px = 96 * fine_h_;   // 480 * GetTabTruncateRatio
    bool car_on_map = false;
    for (std::size_t k = 0; k < train_.carriages.size(); ++k) {
        const std::uint32_t ci = train_.carriages[k];
        if (ci >= ents.size()) continue;
        Entity& c = ents[ci];
        c.fine_col = u16(train_.col);
        c.sub_x = 48;
        c.facing = 0;   // 0x725D60: carriage facing 0 both ways
        if (k >= train_.n_carriages) {
            c.fine_row = u16(-1);
            c.sub_y = 48;
            continue;
        }
        const int kk = static_cast<int>(k);
        int crow = -1, csub = 48;
        if (south) {
            const int cv = nv - kCarPitch * (kk + 1);
            if (cv >= 0) {
                crow = cv / 96;
                csub = cv % 96;
            }
        } else {
            const int cv = nv + kCarLeadNorth + kCarPitch * kk;
            if (cv < map_px) {
                crow = cv / 96;
                csub = cv % 96;
            }
        }
        c.fine_row = u16(crow);
        c.sub_y = static_cast<std::int8_t>(csub);
        if (crow >= 0 && crow < fine_h_) car_on_map = true;   // setPos ok
    }

    // Dwell count-down.
    if (train_.state == kDwell) {
        if (train_.dwell > 0) --train_.dwell;
        if (train_.dwell == 0) {
            train_.state = kAccel;
            train_.ramp = 60;
        }
    }

    head.fine_col = u16(train_.col);
    head.sub_x = 48;
    const bool row_changed = nrow != sgn16(head.fine_row);
    head.fine_row = u16(nrow);
    head.sub_y = static_cast<std::int8_t>(nsub);
    // End of the run: the head's setPos failed (off the map), the run has
    // stopped, and no carriage of the consist is on the map -> a new
    // through-run from a random edge (rand(0x1D) & 1).
    const bool head_on_map = nrow >= 0 && nrow < fine_h_;
    if (row_changed && !head_on_map && train_.arrived && !car_on_map)
        start_run(entities, (draw() & 1u) != 0);
}

void RailSystem::tick(EntityStore& entities, const CityGrid& grid,
                      int tick_scale) {
    auto& ents = entities.all_mutable();
    const int scale = std::max(1, tick_scale);
    for (Tram& t : trams_) {
        if (t.entity_index >= ents.size() || t.valid) continue;
        // One retry against the live grid (a moved World re-anchors).
        resolve_tram_run(t, ents[t.entity_index], grid);
        if (t.valid && t.dir == 0) t.dir = tram_dir_for(t.vertical, t.rail);
    }
    if (train_.entity_index1 != 0 && !train_.valid) resolve_line(grid);
    // Small-family cadence: `scale` retail ticks, each a full pass.
    for (int s = 0; s < scale; ++s) {
        for (Tram& t : trams_)
            if (t.valid && t.entity_index < ents.size()) tick_tram(t, ents);
        if (train_.entity_index1 != 0 && train_.valid) {
            tick_train(entities);
            // 0x52B8C0 after the 0x52B940 step - while the train
            // moves (+0x174 state && +0x172 speed): a set bit 7 clears; else
            // bit 7 := rand & 1 and bit 0 := (rand & 7) == 0 (the iso bob).
            if (train_.state != 0 && train_.speed != 0) {
                const auto lcg = [this]() {
                    flicker_rng_ = flicker_rng_ * 214013u + 2531011u;
                    return (flicker_rng_ >> 16) & 0x7FFFu;
                };
                std::uint8_t f = train_.flags54;
                if (f & 0x80u) {
                    f = static_cast<std::uint8_t>(f & 0x7Fu);
                } else {
                    f = static_cast<std::uint8_t>((f & 0x7Fu) | ((lcg() & 1u) << 7));
                    if ((lcg() & 7u) != 0) f = static_cast<std::uint8_t>(f & 0xFEu);
                    else f = static_cast<std::uint8_t>(f | 1u);
                }
                train_.flags54 = f;
            }
            if (train_.entity_index1 - 1 < ents.size())
                ents[train_.entity_index1 - 1].bob =
                    static_cast<std::uint8_t>(train_.flags54 & 1u);
        }
    }
}

}  // namespace goc::core
