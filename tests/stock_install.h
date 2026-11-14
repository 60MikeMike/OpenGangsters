// Stock-install guard for the tests that pin per-scene oracle values.
//
// Those pins describe the STOCK 1998 GOG scenarios. An install carrying a
// modified Scene*.dat (map-authoring experiments, height mods) used to show up
// as a cascade of unrelated value mismatches — and once silently became the
// fixture itself. Each pinned test now checks the compressed file
// first and fails with ONE clear line instead.
//
// SHA-256 of the compressed files as shipped (stock GOG install, reinstalled
// 2026-09-23; Scene1/Scene10 match the parent project's backups/
// scenarios_stock copies, Scene2 the old box's Scene2_stock.dat probe record:
// 1,138,816 bytes, 40x32).
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "sha256.h"

namespace goctest {

struct StockScene {
    const char* file;
    const char* sha256;   // of the COMPRESSED .dat as shipped
};

inline constexpr StockScene kStockScenes[] = {
    {"Scene1.dat", "81b6062c8a8eed32e3f3bb371398828ddd1a09ba88118c2cd706ebb0201a1fce"},
    {"Scene2.dat", "1b6813dfd2a1440f35a1d004d044dde90caac66eff49741dd74dfdab22a2a94c"},
    {"Scene3.dat", "51ad0ff3e48295f602724ea117ccdf403fb8ee1786048bf134578fac7524aefc"},
    {"Scene4.dat", "0ecfc62b8631d6081a7a8a80dd4223e92b43df37d3b3ece4d2f994db475433e4"},
    {"Scene5.dat", "3f5ead4bd6606e6b15e9a10a0ad8a8ed73bb73d21ee82a49bed98e54133ecff5"},
    {"Scene6.dat", "e558e275faa962b23d91994a36af87d5696be279f6924932ea3ce5c98f77d625"},
    {"Scene7.dat", "7dfecd0fa6ddcbb5314d872e2a14cc27ef03365f2796863c49632b46e2749e01"},
    {"Scene8.dat", "ab3af51d7fa216bc4e2e47a76997ceff559f1d0b133f6dbee9159815f441f0c1"},
    {"Scene9.dat", "2d95ddecf6fe65b7587ba4eb9943c3a313b0f70e7f81c901af0254ccbb08e42b"},
    {"Scene10.dat", "b8c509dbe5982c8ededca9914a01a0c22b2d2f206cbf2543f9a2273963b9fa6b"},
};

// True when `raw` (the compressed file bytes) is the shipped `file`. Prints
// the restore hint on a mismatch so the caller just EXPECTs and skips.
inline bool scene_is_stock(const char* file,
                           const std::vector<std::uint8_t>& raw) {
    for (const StockScene& s : kStockScenes) {
        if (std::string(s.file) != file) continue;
        if (sha256_hex(raw) == s.sha256) return true;
        std::printf("    [NOT STOCK] Scenarios\\%s is not the shipped 1998 file -"
                    " restore it from the GOG installer (these pins describe"
                    " the stock scenarios)\n",
                    file);
        return false;
    }
    std::printf("    [NOT STOCK] %s has no stock pin\n", file);
    return false;
}

}  // namespace goctest
