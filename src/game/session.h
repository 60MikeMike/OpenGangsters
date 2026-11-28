// The session lifecycle — every path that BUILDS the world
// a session plays on, moved out of app.cpp's run(): the table injection, the
// post-load view rebuild, the scenario / retail-save / tutorial loader, the
// procedural New Game generator, the in-session GOCS reload (QA4: the
// boot construction + snapshot), the boot session, and the world half of a
// menu start (the pick dispatch: generated city / native GOCS save /
// scenario). Session is the one owner-side handle of the World outside the
// frame driver and SimCommands (the UI layer holds `const World&`).
//
// The UI half of each path (camera, book, popups, newspaper baselines, the
// app state) stays in run() until the screens are modules.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "core/map/city_gen.h"
#include "core/sim/save_state.h"
#include "game/app_context.h"
#include "present/views/iso_view.h"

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

class Session {
public:
    // The shell's shared services arrive as the one AppContext (the
    // Session is a lifecycle owner: it takes the owner-side sim_world).
    explicit Session(const AppContext& ctx)
        : world_(ctx.sim_world), cmd_(ctx.cmd), vfs_(ctx.vfs),
          assets_(ctx.assets), settings_(ctx.settings), cfg_(ctx.cfg) {}

    // The session's world view (rebuilt with every world build: the grid's
    // cell storage is reallocated on load and the view pre-sorts cell
    // pointers), the loaded scene's title ("New City #<seed>" for generated
    // cities) and the map's iso extent.
    std::unique_ptr<present::IsoView> view;
    std::string scene_name;
    int minx = 0, miny = 0, maxx = 0, maxy = 0;

    // Data-table injection shared by every world-build path.
    void inject_tables();
    // Post-load view rebuild — shared by the scenario loader and the
    // procedural New Game path (both end in the same in-memory World).
    void rebuild_view(const std::string& name);
    // "save:<file>" loads an original savegame, "tutorial:<stem>" a
    // Tutorials\<stem>.dat, anything else Scenarios\<name>.dat (the dialect
    // is sniffed per stream). false = unreadable / corrupt / refused.
    bool load_scene(const std::string& name);
    // Procedural New Game (core/map/city_gen — the 0x5330C0/0x654C50
    // port). `ai_difficulty` = the opponents byte the personality band roll
    // keys on (SG4-04); `ident` = a save's v24 generation identity (nullptr
    // for fresh starts / pre-v24 files).
    bool generate_scene(std::uint32_t seed, int difficulty, int ai_difficulty,
                        const std::string& player_name,
                        const core::SaveGenIdentity* ident = nullptr);
    // G2B (W5.4 (a)): the New Game identity blob a fresh generated city's human command
    // takes (0x6CBE10's named arm); the app sets it from the Change Details page.
    void set_leader_blob(const core::CityGenParams::LeaderIdentity& b) { leader_blob_ = b; }
    // The boot-path AI difficulty: --ai wins over DEFAULT_OPPONENTS.
    int boot_ai_difficulty() const;
    // The one-line "[sim] config" echo of the applied difficulty knobs.
    void echo_sim_config(const char* origin) const;
    // QA4- in-session GOCS loads rebuild the scene from disk like the
    // fresh-boot chain, then apply the snapshot; every refusing gate runs
    // before the teardown (a refused load keeps the live session).
    // `rebuilt` (optional) = the gates passed and the scene rebuild RAN
    // (whatever the snapshot then did): the old timeline is gone and the
    // caller's session UI must reset.
    bool reload_from_save(const std::string& spath, core::SaveView& sv,
                          bool* rebuilt = nullptr);
    // Apply a GOCS snapshot onto the scene just built (the cold menu
    // Continue chain; start_pick / reload_from_save apply their own).
    bool load_snapshot(const std::string& scene, const std::string& path,
                       core::SaveView* sv);
    // The boot session (--new-game / --scene + the settings defaults, the
    // --ai override, the "boot" config echo). false = the app exits 1.
    bool boot();

    // The world half of a menu start: dispatch the pick ("new:<seed>" /
    // "gocsave:<file>" / a scenario, save or tutorial entry).
    struct StartResult {
        bool started = false;
        core::SaveView gsv;            // gocsave loads: the saved view
        bool gsv_loaded = false;       // a native GOCS snapshot applied
        bool scenario_start = false;   // a stock scenario file, not a new city or a save
        std::string load_fail_detail;  // F2: a diagnosed refusal
        std::string restart_pick;      // W19-5 "play this city again"
        // A save's scene was rebuilt and its snapshot then refused.
        // The world behind the menu is a fresh scene nobody asked for and the
        // session that was live is gone: the caller drops it.
        bool rebuilt = false;
    };
    // `economy` = the New Game economy band (0..2), `opponents` the AI
    // difficulty, `leader` the "F. Last" session name (generated cities).
    // The session's two knobs are settled here for every pick: a
    // generated city has the menu's (generate_scene), a scenario the menu's
    // economy and opponents AI 0, a save its own.
    StartResult start_pick(const std::string& pick, int economy,
                           int opponents, const std::string& leader);
    // The GOCS file load every topology shares (the menu's "gocsave:" pick,
    // the cold Continue): the gates that need no world run before
    // the scene is rebuilt; a v62 file brings its own knobs,
    // generator inputs and victory block, an older one takes the menu's
    // (`economy` / `opponents`), as every load did.
    StartResult start_save(const std::string& file, int economy,
                           int opponents, const std::string& leader);

private:
    core::World& world_;
    SimCommands& cmd_;
    const platform::Vfs& vfs_;
    const AppAssets& assets_;
    Settings& settings_;
    const AppConfig& cfg_;
    // Stepped where a build starts replacing the World (load_scene
    // / generate_scene): start_save reads whether its attempt got that far.
    std::uint32_t world_builds_ = 0;
    core::CityGenParams::LeaderIdentity leader_blob_;   // G2B (W5.4 (a))
};

}  // namespace goc::game
