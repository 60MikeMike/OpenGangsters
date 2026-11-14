// Application shell: loads a scenario, builds the city, and either shows it in an
// interactive SDL window (pan/zoom) or, headless, writes a PNG and exits.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace goc::game {

struct AppConfig {
    std::filesystem::path game_root;       // GOG install dir (asset source)
    std::string scene = "Scene1";          // scenario to load
    int width = 1280;
    int height = 720;
    // True when --width/--height were passed explicitly: the CLI size wins
    // over the persisted DEFAULT_SCREENRES/H restore and the session never
    // auto-persists resizes (QA scripts stay deterministic).
    bool size_from_cli = false;
    int max_frames = 0;                    // >0 : auto-exit after N frames (CI/smoke)
    std::string dump_png;                  // non-empty: render once to this PNG, no window
    int sim_ticks = 0;                     // dump mode: run N sim ticks before rendering
    int focus_col = -1;                    // dump mode: centre camera on this fine cell
    int focus_row = -1;
    float dump_zoom = 1.0f;                // dump mode: camera zoom
    bool dump_cutaway = false;             // dump mode: cut-away view on
    bool no_hud = false;                   // dump mode: pure city, no HUD overlays
    // Popup QA (dump mode): pin the sample business popup to a cell, force a
    // racket binding onto it (display states), open the rate page.
    int popup_col = -1;
    int popup_row = -1;
    int popup_racket_gang = -1;            // >=0: stamp racket_gang for the shot
    int popup_racket_level = 2;
    bool popup_rate = false;               // open the mode-4 rate page
    // Windowed QA driver: a script of synthetic input steps executed on the
    // real frame loop (one per line: "wait N" frames, "click X Y" client px,
    // "shot FILE" writes the presented frame). Desktop-focus independent.
    std::string qa_script;
    std::string dump_menu_png;             // non-empty: render the menu once, no window
    std::string menu_page;                 // dump-menu: "main"|"scenarios"|"load"|"hof"|
                                           // "tutorials[1]"|"briefing[N]"|...
    std::string dump_portraits_png;        // non-empty: portrait contact sheet, no window
    std::string dump_clipboard_png;        // non-empty: management clipboard snapshot
    bool autoplay = false;                 // skip menu/reels straight into the game
    int speed_level = 0;                   // autoplay QA: initial speed level (0..4)
    int shot_after = 0;                    // autoplay QA: auto-F12 after N seconds
    // QA: boot-session AI difficulty override applied after the
    // settings default (--ai passive|normal|aggressive -> 0/1/2; -1 = off).
    int ai_override = -1;
    // Procedural New Game (core/map/city_gen): generate a city instead of
    // loading a scenario. --seed drives the layout LCG; 0 = derive from the
    // clock like the original (whatever LCG state the frontend left behind).
    bool new_game = false;
    std::uint32_t new_game_seed = 0;
    int new_game_w = 40;                   // stock New Game map is 40x32
    int new_game_h = 32;
    std::string dump_citygen;              // write the generated block map here
    // Single-instance guard (wave-13): set by main.cpp when the
    // working-directory named mutex already exists — another live instance
    // shares saves\ + settings.ini (last-writer-wins). Non-fatal: main.cpp
    // logs the warning; parallel QA instances stay legitimate. (The in-game
    // banner that also carried it went  retail shows no
    // such notice; nothing in the app reads the flag now.)
    bool second_instance = false;
    // W19-5: --dump-help N — print Help.dat topic N and exit (the reader
    // surface for the 0x589F90 topic fetch; -1 = off).
    int dump_help_topic = -1;
    // --fixed-dt S — QA-only fixed-step frame clock. When > 0 every
    // main-loop frame feeds this constant dt (seconds) to everything the
    // wall-clock frame delta used to drive (world.advance, fades, toasts,
    // banners, carets, glide, --shot-after), so frame N of a --qa-script
    // always lands on the same sim tick regardless of fps. 0 = off (the
    // wall clock, unchanged). [perf] telemetry keeps the wall clock.
    double fixed_dt = 0.0;
};

int run(const AppConfig& cfg);

}  // namespace goc::game
