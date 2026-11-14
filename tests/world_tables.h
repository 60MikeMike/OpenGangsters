// The tables the app hands a World (game/app_assets.cpp) that a pacing soak needs too.
#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"

// Data/Business Suspicion.xtx, decoded once. Null without the install.
inline const goc::data::IntTable* suspicion_table_for_tests() {
    static const std::optional<goc::data::IntTable> table = [] {
        std::ifstream f(std::filesystem::path(GOC_GAME_ROOT) / "Data" / "Business Suspicion.xtx",
                        std::ios::binary);
        if (!f) return std::optional<goc::data::IntTable>{};
        const std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                            std::istreambuf_iterator<char>()};
        const std::vector<std::uint8_t> dec = goc::data::xtx_decode(raw);
        return goc::data::IntTable::parse(std::string(dec.begin(), dec.end()), 15);
    }();
    return table ? &*table : nullptr;
}

// The hit / damage, Cart and Actions tables, wired as the app's session does
// (game/session.cpp). A world without them is not the game the app runs: gunfire
// never resolves and close combat stays on its one-roll path. The pinned pacing
// soaks take them so they measure that game. No-op without the install.
inline void wire_app_combat_tables(goc::core::World& w) {
    namespace fs = std::filesystem;
    static const auto hit =
        goc::data::HitDamageTables::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    static const auto cart =
        goc::data::CartTable::load((fs::path(GOC_GAME_ROOT) / "Data" / "Cart.xtx").string());
    static const auto actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    if (hit) w.set_combat_tables(&*hit);
    if (cart) w.set_cart_table(&*cart);
    if (actions) w.set_actions_table(&*actions);
}

// Data/Character Generation.xtx, as the app's session wires it: the hire pool and
// the AI's recruits roll their skills off the file's rows (0..63) and not off the
// no-table fallback. The pinned pacing soaks and the soak reads take it so their
// gangs hire the men the app's do. No-op without the install.
inline void wire_app_chargen_table(goc::core::World& w) {
    namespace fs = std::filesystem;
    static const auto chargen = goc::data::CharGenTable::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Character Generation.xtx").string());
    if (chargen) w.set_chargen_table(&*chargen);
}
