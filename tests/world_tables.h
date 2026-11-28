// The tables the app hands a World (game/app_assets.cpp) that a pacing soak needs too.
#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/move/movement.h"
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

// Graphics/Actions.xtx, loaded once: the table that maps a man's action to his animation
// row (game/app_assets.cpp; game/session.cpp hands it to the world). Null without the install.
inline const goc::data::ActionsTable* actions_table_for_tests() {
    static const auto actions = goc::data::ActionsTable::load(
        (std::filesystem::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    return actions ? &*actions : nullptr;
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
    if (hit) w.set_combat_tables(&*hit);
    if (cart) w.set_cart_table(&*cart);
    if (const auto* actions = actions_table_for_tests()) w.set_actions_table(actions);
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

// Data/Crime.xtx, through the loader and from the directory the app's assets use
// (game/app_assets.cpp: data::CrimeTable::load_from_dir on the install's Data). Its
// CrimeTime column prices 0x4917D0's team week and 0x5679E0's Extort fill, so a world
// without it keeps orders the app's refuses. The pinned pacing soaks
// and the s15 tests take it. No-op without the install.
inline void wire_app_crime_table(goc::core::World& w) {
    namespace fs = std::filesystem;
    static const auto crime =
        goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    if (crime) w.set_crime_table(&*crime);
}

// Data/Economics.xtx, read and parsed as the app's assets do (game/app_assets.cpp:
// vfs "Data/Economics.xtx" -> xtx_decode -> EconomicsTable::parse), and handed to the
// world as game/session.cpp does. A world without it never runs the police scene build
// (World::police_scene_build's fixture return), so the mayor's attitude pair, which the
// police chief's weekly pull reads, stays 0. The pinned pacing soaks and
// the s15 tests take it. No-op without the install.
inline void wire_app_economics_table(goc::core::World& w) {
    static const std::optional<goc::data::EconomicsTable> econ =
        []() -> std::optional<goc::data::EconomicsTable> {
        std::ifstream f(std::filesystem::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx",
                        std::ios::binary);
        if (!f) return std::nullopt;
        const std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                            std::istreambuf_iterator<char>()};
        const std::vector<std::uint8_t> dec = goc::data::xtx_decode(raw);
        return goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
    }();
    if (econ) w.set_economics_table(&*econ);
}

// The people bank (Graphics/PeopleSprites.dat): each animation row's frame count and
// per-frame stride bytes, built as the app's assets build them (game/app_assets.cpp,
// "Anim shapes for the movement core") and handed to the world with the Actions table
// that picks a man's row from his action, as game/session.cpp's inject_tables does. A
// world without them steps 2 px a frame on every row (MovementSystem's no-shape stride),
// so Run moves no faster than Walk, and a close-combat bout runs on the no-shape frame
// counts. The pacing harnesses take it so their gates read the game the app runs.
// No-op without the install.
inline void wire_app_people_bank(goc::core::World& w) {
    namespace fs = std::filesystem;
    static const goc::core::AnimBankShape shapes = [] {
        goc::core::AnimBankShape out;
        const auto pal = goc::assets::Palette::load_jasc(
            (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
        if (!pal) return out;
        const auto bank = goc::assets::PeopleBank::load(
            (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(), *pal);
        if (!bank) return out;
        out.resize(bank->anim_count());
        for (std::size_t a = 0; a < bank->anim_count(); ++a) {
            const goc::assets::PeopleAnim& anim = bank->anim(a);
            out[a].resize(anim.size());
            for (std::size_t f = 0; f < anim.size(); ++f) {
                goc::core::AnimFacingShape sh;
                sh.n_frames = static_cast<std::uint8_t>(anim[f].frames.size());
                sh.strides.assign(anim[f].rates.begin(), anim[f].rates.end());
                out[a][f] = std::move(sh);
            }
        }
        return out;
    }();
    if (shapes.empty()) return;
    if (const auto* actions = actions_table_for_tests()) w.set_actions_table(actions);
    w.set_anim_shapes(shapes);
}
