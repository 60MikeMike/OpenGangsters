// 9d: the per-vehicle animated part ("aux") phase model.
//
// Retail keeps per vehicle a part count byte +0x18 (the type record
// city+0x940 [16*type + 8]), a PHASE byte array *(+0x1C) and a DIRECTION
// byte array *(+0x20), both new'd by the vehicle init 0x610F50 (L66-79:
// phases 0xFF = -1, directions 0). 0x615240(i) sets dir[i] = +1 (open),
// 0x615260(i) dir[i] = -1 (close), 0x615360(i) tests "fully open"
// (max - phase == 1), 0x6153F0(i) reads the phase (-1 past the count). The
// vehicle update 0x611300 L157-190 (every kind but 8) steps each part:
// phase += dir; below 0 -> phase -1, dir 0; at or past max -> phase max-1,
// dir 0, where max = byte +2 of the type record's part i entry for the
// vehicle's facing +0x0E (city+0x940 [16*type + 12] -> +8*i + 4 -> +8*facing).
// The iso compose (pass 2) draws part i's phase list only when the
// phase is > 0.
//
// The type records live in the asset layer (Furniture.dat); the app hands
// the per-(type, part, facing) phase counts in (set_vehicle_aux_table).
// Recorded scope: the road vehicles (tags 13 / 14) carry the model; the
// rail kinds keep their own draw (their phase writers are unread). The
// phases, directions and door cursor round-trip in the GOCS v56 tail.
//
// The door wait (goal-10 phases 1 and 3, core/move/driving.cpp):
// the boarding person's update opens his door every tick until 0x615360
// reads fully open. Only tags 26 / 27 close it behind them (0x4BF5D0 and
// 0x75E0E0 are the only callers of 0x615260); the gang classes 28 / 29 / 31
// (0x4C3DD0, 0x6F22D0) ride with it open. Nobody closes it on alighting, so
// a door stays open until the weekly re-seat 0x615B90 (dirs 0, phases 0xFF)
// or the next tag-26 / 27 rider.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"

namespace goc::core {

struct VehicleAuxTable {
    // max[type][part][facing] = the phase count (type record byte +2).
    std::vector<std::vector<std::vector<std::uint8_t>>> max;
    // off[type][part][facing] = the part's signed offset bytes +0 / +1 (the
    // side tests of 0x615410). Empty for a table built without them.
    struct Off { std::int8_t x = 0, y = 0; };
    std::vector<std::vector<std::vector<Off>>> off;
    bool ready() const { return !max.empty(); }
    Off off_of(std::uint16_t type, std::size_t part, std::uint8_t facing) const {
        if (type >= off.size() || part >= off[type].size()) return {};
        const auto& f = off[type][part];
        return facing < f.size() ? f[facing] : Off{};
    }
    std::size_t facings(std::uint16_t type) const {
        return type < max.size() && !max[type].empty() ? max[type][0].size() : 0;
    }
    std::size_t parts(std::uint16_t type) const {
        return type < max.size() ? max[type].size() : 0;
    }
    int max_of(std::uint16_t type, std::size_t part, std::uint8_t facing) const {
        if (type >= max.size() || part >= max[type].size()) return 0;
        const auto& f = max[type][part];
        return facing < f.size() ? f[facing] : 0;
    }
};

inline bool aux_vehicle(const Entity& e) {
    return e.kind == EntityKind::Vehicle && (e.raw_tag == 13 || e.raw_tag == 14);
}

// 0x610F50 L66-79: the count from the type record, phases -1, dirs 0.
inline void aux_init(Entity& e, const VehicleAuxTable& t) {
    const std::size_t n = t.parts(e.sprite_row);
    e.aux_n = static_cast<std::uint8_t>(n < kAuxParts ? n : kAuxParts);
    e.aux_phase.fill(-1);
    e.aux_dir.fill(0);
}

// 0x6153F0: -1 past the count (and before the init).
inline int aux_phase(const Entity& e, std::size_t i) {
    if (e.aux_n == 0xFF || i >= e.aux_n) return -1;
    return e.aux_phase[i];
}
inline void aux_open(Entity& e, std::size_t i) {    // 0x615240
    if (e.aux_n != 0xFF && i < e.aux_n) e.aux_dir[i] = 1;
}
inline void aux_close(Entity& e, std::size_t i) {   // 0x615260
    if (e.aux_n != 0xFF && i < e.aux_n) e.aux_dir[i] = -1;
}
// 0x615360: past the count reads true.
inline bool aux_fully_open(const Entity& e, std::size_t i, const VehicleAuxTable& t) {
    if (e.aux_n == 0xFF || i >= e.aux_n) return true;
    return t.max_of(e.sprite_row, i, e.facing) - e.aux_phase[i] == 1;
}

// 0x615410: the part on the person's side of the car, scanning from the
// door cursor +0x24 (which then moves past the pick). The side axis is x
// when the heading +0x4A is 0 or half the heading count, else y. Reduction:
// the recode keeps no +0x4A, so the facing +0x0E stands in for it (the
// vehicle update derives one from the other).
inline std::uint8_t aux_pick_door(Entity& car, const Entity& person,
                                  const VehicleAuxTable& t) {
    if (car.aux_n == 0xFF) aux_init(car, t);
    const std::uint8_t n = car.aux_n;
    if (n == 0) {
        car.aux_cursor = 0;
        return 0;
    }
    const std::size_t half = t.facings(car.sprite_row) / 2;
    const bool x_axis = car.facing == 0 || car.facing == half;
    const int dx = 96 * (static_cast<int>(person.fine_col) - car.fine_col) -
                   car.sub_x + person.sub_x;
    const int dy = 96 * (static_cast<int>(person.fine_row) - car.fine_row) -
                   car.sub_y + person.sub_y;
    const int side = x_axis ? dx : dy;
    for (std::uint8_t k = 0; k < n; ++k) {
        const std::uint8_t i = car.aux_cursor;
        car.aux_cursor = static_cast<std::uint8_t>((i + 1) % n);
        const auto o = t.off_of(car.sprite_row, i, car.facing);
        const int b = x_axis ? o.x : o.y;
        if (side >= 0 ? b > 0 : b < 0) return i;
    }
    // No part on that side: LABEL_10 returns the cursor after one more step.
    car.aux_cursor = static_cast<std::uint8_t>((car.aux_cursor + 1) % n);
    return car.aux_cursor;
}

// 0x615B90 L93-96: the weekly re-seat closes every part.
inline void aux_reseat(Entity& e, const VehicleAuxTable& t) { aux_init(e, t); }

// 0x611300 L157-190, one vehicle update.
inline void aux_step(Entity& e, const VehicleAuxTable& t) {
    if (e.aux_n == 0xFF) aux_init(e, t);
    for (std::size_t i = 0; i < e.aux_n; ++i) {
        const int ph = e.aux_phase[i] + e.aux_dir[i];
        if (static_cast<std::int8_t>(ph) < 0) {
            e.aux_dir[i] = 0;
            e.aux_phase[i] = -1;
            continue;
        }
        e.aux_phase[i] = static_cast<std::int8_t>(ph);
        const int mx = t.max_of(e.sprite_row, i, e.facing);
        if (mx <= ph) {
            e.aux_phase[i] = static_cast<std::int8_t>(mx - 1);
            e.aux_dir[i] = 0;
        }
    }
}

}  // namespace goc::core
