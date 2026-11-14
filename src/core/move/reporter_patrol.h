// The tag-25 press walkers of the four class-35 newspaper orgs
// (city+0x44; ctor 0x6EF0A0, reader 0x6EF380, citygen spawn 0x6EFA50: 8 per org, vt 0x781E58).
//
// A violent crime goes on the queue of the org whose area holds its block (0x6EFB60, from
// the crime makers 0x4DB700 / 0x7615F0). The org hands each queued crime to a free walker
// (0x6EFCE0), who walks to it (0x702A30) and works it (0x702B40): a count of 8, 10, 12 or 14,
// on even values one photograph (raise the camera, action 5; shoot, action 7, whose event
// frame is the sound row 0x19 62; back to stand), on odd values a step to another spot in the
// cell. At 1 he walks back to the office. The rollover puts them all back indoors, and
// removes an org, walkers too, whose own cell isn't a newspaper's master (0x660B70 L127-168):
// seen live, all four of Scene1's go at the first rollover. A generated org stands on one.
//
// The walkers are retail's only source of that sound, and have no other sim effect. So their
// rolls stay off the main stream (MovementSystem::press_rng): a crime scene can't shift it.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/move/movement.h"

namespace goc::core {

class ReporterPatrol {
public:
    // The cohort marker (Entity::source_section), appended after the spies.
    static constexpr std::uint8_t kReporterSource = 0xF9;
    static constexpr std::uint8_t kAnimSet = 6;   // 0x702710, 0x702B40 L165

    struct Walker {
        std::uint32_t entity_index = 0;
        std::uint8_t org = 0;
        std::uint8_t mode = 0;       // 0 indoors, 1 to the crime, 2 at work, 3 going back
        std::uint16_t counter = 0;   // the Stop goal's +8
        bool shot = false;           // +122 bit 0: a photograph is in the bag
        bool stepping = false;       // the odd count's walk inside the cell
        std::int8_t step_x = 48, step_y = 48;
        std::uint16_t crime_col = 0, crime_row = 0;   // +116
    };
    struct Org {
        std::int16_t office_col = -1, office_row = -1;   // +0xCC / +0xCE
        std::int16_t home_col = -1, home_row = -1;       // +0x3E / +0x3F, the weekly test
        bool gone = false;                               // off city+0x44
        // +0xBC, the blocks it covers (0x401CC1). Empty in a generated city: reduction, the
        // nearest office takes the crime, because citygen's fill was not read.
        std::uint32_t w = 0, h = 0;
        std::vector<std::uint8_t> area;
        std::vector<std::pair<std::uint16_t, std::uint16_t>> queue;   // +156
        bool covers(int block_col, int block_row) const;
    };

    void clear();
    void add_org(const Org& o) { orgs_.push_back(o); }
    void add_walker(const Walker& w) { walkers_.push_back(w); }
    const std::vector<Org>& orgs() const { return orgs_; }
    std::vector<Org>& orgs_mutable() { return orgs_; }
    const std::vector<Walker>& walkers() const { return walkers_; }
    std::vector<Walker>& walkers_mutable() { return walkers_; }

    // 0x6EFB60: a fresh crime of `order_type` at (col, row). Returns true when queued.
    bool report_crime(int order_type, std::uint16_t col, std::uint16_t row);

    // One heavy pass: 0x6EFCE0's hand-out, then 0x702B40 for each walker. `shot` is called
    // with the walker's entity index at each action 7 event frame (0x4088C8, ++ +123).
    template <typename OnShot>
    void tick(EntityStore& entities, MovementSystem& movement, const CivilianDirector& civ,
              int tick_scale, OnShot&& on_shot) {
        reindex(entities);
        hand_out(entities, movement, civ);
        for (Walker& w : walkers_)
            if (step_walker(w, entities, movement, civ, tick_scale))
                on_shot(static_cast<std::size_t>(w.entity_index));
    }
    // The rollover's person pass (0x4A4380 family): order gone, stand, back at the office.
    void weekly(EntityStore& entities, MovementSystem& movement, const CityGrid& grid);

    // The crimes already looked at (GOCS v59).
    std::uint32_t next_serial = 0;
    std::uint32_t pass = 0;   // 0x6EFCE0's 1-in-128 gate

    // Re-finds the walkers after anything reshuffled the store: they keep their order.
    void reindex(const EntityStore& entities);

private:
    void hand_out(EntityStore& entities, MovementSystem& movement, const CivilianDirector& civ);
    bool step_walker(Walker& w, EntityStore& entities, MovementSystem& movement,
                     const CivilianDirector& civ, int tick_scale);
    void go_home(Walker& w, Entity& e, MovementSystem& movement, const CivilianDirector& civ);

    std::vector<Org> orgs_;
    std::vector<Walker> walkers_;
};

}  // namespace goc::core
