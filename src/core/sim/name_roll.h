// GEN-NAMES (.6): the person-name roll 0x58DD20 (thunk 0x405DF8) and
// its used-pair grids, the nickname roll 0x58DD00 (thunk 0x402E64) and the ethnic table of
// Mobile_init2 0x5A2CD0. Retail's Names.dat object (loader 0x58DB50) keeps a 56-byte record
// per ethnic group: the male / female / surname pools (+0 / +4 / +8), their counts (+12 / +16
// / +20) and two bitmaps (+24 male, +40 female; test 0x411D30 = thunk 0x401CC1, set 0x411E80
// = 0x405420, clear 0x411F40 = 0x40234C) of the (forename, surname) pairs handed out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/rng/rng.h"
#include "data/names/names_dat.h"

namespace goc::core {

class NameRoller {
public:
    explicit NameRoller(const data::NamesDat* names) : names_(names) {
        if (!names_) return;
        grids_.resize(names_->groups().size());
        for (std::size_t g = 0; g < grids_.size(); ++g) {
            const data::NameGroup& ng = names_->groups()[g];
            grids_[g].male.assign(ng.male.size() * ng.surname.size(), 0);
            grids_[g].female.assign(ng.female.size() * ng.surname.size(), 0);
        }
    }

    // 0x58DD20(&+0x3C, &+0x3D, ethnic, female): forename = rand(0x1B5 / 0x1B7) % count,
    // surname = rand(0x1B6 / 0x1B8) % surnames; while the pair is marked, step the forename
    // (wrapping into the next surname, the surname wrapping to 0) and count the steps; past
    // count * surnames steps the grid is cleared (0x411F40) and the next test passes. The
    // pair is marked (0x411E80) and returned. False (no draw) when the group has an empty
    // pool, where retail would divide by zero.
    bool roll(std::uint8_t ethnic, bool female, IRng& rng, std::uint8_t& first,
              std::uint8_t& second) {
        if (!names_ || ethnic >= grids_.size()) return false;
        const data::NameGroup& ng = names_->groups()[ethnic];
        const int count = static_cast<int>(female ? ng.female.size() : ng.male.size());
        const int surn = static_cast<int>(ng.surname.size());
        if (count <= 0 || surn <= 0) return false;
        std::vector<std::uint8_t>& grid = female ? grids_[ethnic].female : grids_[ethnic].male;
        int f = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(count));
        int s = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(surn));
        const int all = count * surn;
        int steps = 0;
        const auto at = [&](int x, int y) -> std::uint8_t& {
            return grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(count) +
                        static_cast<std::size_t>(x)];
        };
        while (at(f, s) != 0) {
            ++steps;
            if (++f >= count) {
                f = 0;
                if (++s >= surn) s = 0;
            }
            if (all < steps) std::fill(grid.begin(), grid.end(), std::uint8_t{0});
        }
        at(f, s) = 1;
        first = static_cast<std::uint8_t>(f);
        second = static_cast<std::uint8_t>(s);
        return true;
    }

    // 0x58DD00: rand(0x1B4) % the nickname count (Names.dat's 216). False without the pool.
    bool roll_nick(IRng& rng, std::uint8_t& nick) const {
        if (!names_ || names_->nicknames().empty()) return false;
        nick = static_cast<std::uint8_t>(
            rng.next_u32() % static_cast<std::uint32_t>(names_->nicknames().size()));
        return true;
    }

    // Mobile_init2 0x5A2CD0 L80-L135: rand(0x1BD) % 29 picks the ethnic group, +0x28 bits
    // 1-4 (0x5A2CD0 never rolls 14, the predefined hoods' pool).
    static std::uint8_t roll_ethnic(IRng& rng) {
        static constexpr std::uint8_t kTable[29] = {0,  0,  8,  8, 9, 9, 10, 10, 11, 11,
                                                    12, 12, 13, 13, 2, 2, 2,  7,  7,  6,
                                                    6,  5,  5,  4, 4, 4, 3,  3,  1};
        return kTable[rng.next_u32() % 29u];
    }

private:
    struct Grids {
        std::vector<std::uint8_t> male, female;
    };
    const data::NamesDat* names_ = nullptr;
    std::vector<Grids> grids_;
};

}  // namespace goc::core
