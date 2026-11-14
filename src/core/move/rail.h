// Rail movers for the s14 baked train stock (W19-1; the /F10 +
// L.1/L.4/L.5/L.6 close): the 64 tag-8 median trams and the tag-9
// viaduct train with its 4 tag-10 carriages MOVE as sim entities instead of
// holding their authored pose behind the old view-side line followers.
//
// Retail model (static corpus):
//   - Small-family route movers tick EVERY tick via vt+0x38;
//     rail vehicles follow WAYPOINTS, no route search and no cell test
//     (§rail).
//   - Trams (0x621020 + the generator seeder 0x53A520
//): every line runs EDGE TO EDGE. A tram's waypoint sits one
//     cell off the map (fine col -1 / 5W, row -1 / 5H, travel-axis sub 48);
//     on arrival it switches to the OTHER rail (cross sub 24 <-> 72) and
//     takes the opposite waypoint — N-S trams run south on x=24 and north
//     on x=72, E-W trams west on y=24 and east on y=72 (0x621020 :895-950,
//     :1065-1078). Each line keeps one queue per direction (city+736 /
//     +768 N-S, +1008 / +1040 E-W, 68-B line records): a tram is appended
//     to its new queue at the switch, and while it sits in the off-map
//     cell pointing back in it HOLDS until its queue predecessor is >= 32
//     rows (N-S) / >= 40 cols (E-W) into the map (0x621020 head). The
//     authored +388 byte is the line index = the boulevard's rank within
//     its axis family (stock census: E-W rows 22/42/97/137 -> 0..3, N-S
//     columns -> 0..3). Speed 3 px/tick (typeRec 4).
//   - The viaduct train (0x52B940 per tick + 0x52B680 run start):
//     state {0 dwell, 1 accel, 2 run, 3 brake, 4 crawl}; a run starts at
//     a map edge (top: row 0 sub 0 southbound, bottom: row 5H-1 sub 94
//     northbound) in state 2 at speed 8 with rand%3+2 carriages; it brakes
//     (-2 per 60 ticks) once past the brake point (stop -/+ (rand&31) -
//     616), dwells 100 ticks, crawls at 2 to the stop word when it stopped
//     short, accelerates (+2 per 60 ticks, capped 8) and runs off the far
//     edge; once the head is off the map, the run has stopped and no
//     carriage is on the map, a new run starts from a RANDOM edge
//     (rand&1) — no shuttling. Carriages sit 132 px apart in the head's
//     own 96*row+sub units (southbound head-132k; northbound head+116+132k)
//     and park off the map (row -1) when outside it.
//   - The stop = the Railroad Terminal (civic sub-kind 10 — present in every
//     stock scene per probe_civic_kinds.py, and placed by citygen phase_rail
//     content 38): retail's schedule word this+364 = the station BLOCK row;
//     the recode derives it from the terminal cells (grid query — identical
//     on both map families).
//
// The run-start draws (0x1D direction, 0x20 carriages, 0x1C brake jitter)
// ride a PRIVATE LCG (seeded deterministically, serialized in the GOCS v30
// tail): the mover's tick seam carries no World RNG, and the world stream
// must not shift under the rail model (the wave-13 snitch lesson). Mid-route
// agent state rides the GOCS v26 + v30 tails; run geometry re-derives from
// the grid at bind.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"

namespace goc::core {

class RailSystem {
public:
    // Retail tuning: tram speed = typeRec 4 byte[4]; the train
    // constants are the 0x52B680 / 0x52B940 immediates.
    static constexpr int kTramSpeed = 3;         // px/tick (typeRec 4)
    static constexpr int kTramGapCols = 40;      // E-W re-entry spacing
    static constexpr int kTramGapRows = 32;      // N-S re-entry spacing
    static constexpr int kTramsPerRail = 4;      // 0x53A520: 4 per direction
    static constexpr int kTrainTopSpeed = 8;     // +370 run speed (>8 -> 8)
    static constexpr int kCrawlSpeed = 2;        // state 4
    static constexpr int kSpeedStep = 2;         // 0x52B940: ±2 ...
    static constexpr int kSpeedStepTicks = 60;   // ... every 60 ticks
    static constexpr int kCarPitch = 132;        // v9 -= 132 / v16 += 132
    static constexpr int kCarLeadNorth = 116;    // northbound first carriage
    static constexpr int kStationDwell = 100;    // word +368
    static constexpr int kBrakeLead = 616;       // brake point offset
    static constexpr int kUnits = 5;             // master + 4 carriage slots
    // source_section for RUNTIME-added rail entities (the stock-scene
    // carriages + the generated-city fleet): below the save loader's 0xFE
    // runtime floor like the ambient (0xFD) and police (0xFC) cohorts, so
    // they recreate deterministically at load — and distinct, so a pre-v26
    // save's count deficit can erase exactly this cohort (save_state.cpp).
    static constexpr std::uint8_t kRailSource = 0xFB;
    // Train states (0x52B940 this+372).
    enum TrainState : std::uint8_t {
        kDwell = 0, kAccel = 1, kRun = 2, kBrake = 3, kCrawl = 4,
    };

    // Append the runtime rail cohort (deterministic, RNG-free; must run
    // BEFORE the sim systems bind — finalize_load wiring):
    //   - scenario path (has a placed tag-9 master): the 4 parsed carriages
    //     as tag-10 entities, parked off the map above the line (the head's
    //     authored row-0 pose puts every slot behind it, 0x52B940 v9 < 0);
    //   - `synth_fleet` (the GENERATED-city path only — a degraded scenario
    //     without s14 must stay fleet-less): the 0x52B680(1) run-start pose
    //     (head at row 0 of the rail column, 4 carriage slots off the map)
    //     and the 0x53A520 tram layout (per boulevard: 4 trams per rail at
    //     W/2 + kW / H/2 + kH, eastbound/southbound first).
    // Returns the number of entities appended.
    static std::size_t spawn_stock(EntityStore& entities, const CityGrid& grid,
                                   bool synth_fleet);

    // Build the agent lists over the current store (raw tags 8/9/10).
    // `el_lines` = the authored +388 line bytes in s14 fleet order (empty on
    // the generated path). Run geometry derives from the grid here.
    void bind(EntityStore& entities, const CityGrid& grid,
              const std::vector<std::uint8_t>& el_lines);

    // Move the fleet (small-family cadence: every tick, scaled).
    void tick(EntityStore& entities, const CityGrid& grid, int tick_scale = 1);

    std::size_t tram_count() const { return trams_.size(); }
    bool train_active() const { return train_.entity_index1 != 0; }
    // Test/telemetry: the train head's 0x52B940 state (TrainState) and the
    // per-run consist / stop bookkeeping.
    int train_state() const { return train_.state; }
    int train_carriages() const { return train_.n_carriages; }
    bool train_arrived() const { return train_.arrived != 0; }
    int train_dir() const { return train_.dir; }
    int train_stop_v() const { return train_.stop_v; }
    int train_brake_v() const { return train_.brake_v; }
    int train_speed() const { return train_.speed; }
    int train_flags54() const { return train_.flags54; }
    std::uint32_t train_runs() const { return train_runs_; }

private:
    // GOCS v26/v30 serialization (core/sim/save_state.cpp): the mid-route
    // agent state that a snapshot cannot re-derive — tram direction and
    // queue order, the train state machine, the run's consist/brake/stop
    // words, the private run-start LCG.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);

    struct Tram {
        std::uint32_t entity_index = 0;
        std::uint8_t line = 0;     // authored +388 byte (fidelity carry)
        std::int8_t dir = 0;       // +1/-1 along the run axis (serialized)
        // Queue entry order (0x621020 per-line/direction lists): appended at
        // each rail switch; the hold compares against the predecessor —
        // the same (axis, line, dir) agent with the largest smaller seq.
        std::uint32_t seq = 0;     // serialized (v30)
        // run geometry (re-derived at bind, not serialized)
        bool valid = false;
        bool vertical = false;     // false: E-W run (fixed row), true: N-S
        int fixed = 0;             // median row (E-W) / column (N-S)
        int span = 0;              // fine cells along the axis (5W / 5H)
        int rail = 48;             // cross-axis rail sub (24 / 72)
    };
    struct Train {
        std::uint32_t entity_index1 = 0;          // master (index+1; 0 = none)
        std::vector<std::uint32_t> carriages;     // tag-10 store indices
        std::uint8_t state = kRun;  // TrainState (this+372)
        std::int16_t speed = kTrainTopSpeed;   // speed word (this+370)
        std::int8_t dir = 1;       // +1 southbound (this+376 = 1), -1 north
        std::uint16_t dwell = 0;   // dwell word (this+368)
        std::uint16_t ramp = 60;   // active ramp count-down (+373 / +374)
        std::uint8_t arrived = 0;  // this+380: the run has stopped
        std::uint8_t n_carriages = 4;   // this+400 (2..4 per run)
        std::int32_t brake_v = 0;  // this+356 (96*row + sub)
        std::int32_t stop_v = 0;   // this+360
        // The train's +0x54 flicker bits (0x52B8C0): bit 0 = the
        // draw bob (iso +1 px), bit 7 = set / cleared on
        // alternate ticks (its reader is unread). Cosmetic, not serialized.
        std::uint8_t flags54 = 0;
        // line geometry (re-derived at bind)
        bool valid = false;
        int col = -1;              // the rail fine column (5*city[183]+2)
        int station_row = -1;      // terminal BLOCK row (this+364), -1 none
    };

    void resolve_tram_run(Tram& t, const Entity& e, const CityGrid& grid) const;
    void resolve_line(const CityGrid& grid);
    // 0x52B680: start a through-run from the top (south=true) or bottom edge.
    void start_run(EntityStore& entities, bool south);
    // The per-run stop/brake words (0x52B680 tail) for the current consist.
    void set_run_words(bool south);
    // The private LCG (sub_712500 recurrence; 15-bit draws).
    std::uint32_t draw() {
        rng_ = rng_ * 214013u + 2531011u;
        return (rng_ >> 16) & 0x7FFFu;
    }
    const Tram* queue_pred(const Tram& t) const;
    void tick_tram(Tram& t, std::vector<Entity>& ents);
    void tick_train(EntityStore& entities);
    // Pre-v30 loads (save_state.cpp): directions from the rail each tram is
    // on and queues in store order — the fresh-bind rules, re-applied so an
    // in-session load agrees with a fresh process.
    void legacy_reset_trams();

    std::vector<Tram> trams_;
    Train train_;
    std::uint32_t tram_seq_ = 0;   // queue-entry counter (serialized, v30)
    std::uint32_t rng_ = 1;        // private run-start LCG (serialized, v30)
    // The flicker draws (retail rand(0x2E7) / rand(0x2E8) on the
    // shared stream). Reduction: a third private LCG, so neither the sim
    // stream nor the run-start roll moves; not serialized (cosmetic).
    std::uint32_t flicker_rng_ = 1;
    bool rng_seeded_ = false;      // false until bind seeds / a save restores
    std::uint32_t train_runs_ = 0; // telemetry: run starts since bind
    int fine_h_ = 0;               // map fine height (5H) at bind
};

}  // namespace goc::core
