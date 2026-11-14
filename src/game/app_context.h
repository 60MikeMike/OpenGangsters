// The app shell's shared services as ONE explicit context
// struct the extracted modules take, instead of each module reaching into
// run()'s scope (the old `[&]` capture-everything lambdas). Built once in
// run() after the services exist; every member outlives every module.
//
// Purity rule (.3): `world` is the UI's const view; `sim_world` (the
// owner) is for the session lifecycle and the frame driver only — UI-layer
// code writes through `cmd` (SimCommands).
#pragma once

namespace goc::core {
class World;
}
namespace goc::platform {
class Vfs;
}

namespace goc::game {

struct AppAssets;
struct AppConfig;
class Settings;
class SimCommands;

struct AppContext {
    const AppConfig& cfg;          // the command line
    const platform::Vfs& vfs;      // the read-only install
    const AppAssets& assets;       // the scene-independent asset set
    Settings& settings;            // the persistent settings store
    core::World& sim_world;        // the owner (lifecycle + frame driver)
    const core::World& world;      // the UI's const view of it
    SimCommands& cmd;              // the one UI -> sim command seam
};

}  // namespace goc::game
